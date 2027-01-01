/*
 * 系统状态中心（APP 层）实现：引脚电平解析、状态推导、灯效仲裁、环境状态判定。
 * 本模块只保存状态与做纯逻辑推导，不直接操作 UI / 队列 / 任务。
 */
#include "sys_state_app.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "main.h"

/* 当前状态与上一次引脚快照（仅 UI 任务写，Get 时短临界区读） */
static sys_state_t s_state;
static uint8_t     s_pins;
static bool        s_pins_valid;
/* 充电引脚原始态：BAT_CHG 为低（开漏低有效）= 正在充电 */
static bool        s_pin_chg;
/* SoC 判满锁存（带回差）：达到 SYS_STATE_FULL_SOC_ON 置位，降至 OFF 清除 */
static bool        s_full_soc;
/* 屏幕点亮标志：单字节原子读写，供其它任务在息屏时暂停 UI 相关处理 */
static volatile bool s_screen_on;

/* 由“USB 插入 + BAT_CHG 引脚 + SoC 判满锁存”推导充电中/已充满 */
static void update_charge_state(void)
{
    bool usb = s_state.battery.usb_in;

    s_state.battery.charging = usb && s_pin_chg && !s_full_soc;
    s_state.battery.full     = usb && (!s_pin_chg || s_full_soc);
}

/* 把引脚电平解析出的布尔量写入状态结构体（不产生事件） */
static void apply_pins_state(uint8_t pins)
{
    uint8_t pins_now = pins;

    s_state.battery.usb_in = (pins_now & SYS_PIN_USB_IN) != 0U;
    s_pin_chg              = (pins_now & SYS_PIN_CHG) != 0U;
    update_charge_state();
    s_state.bt.connected   = (pins_now & SYS_PIN_BT_CONNECT) != 0U;
    s_state.bt.playing     = s_state.bt.connected && ((pins_now & SYS_PIN_BT_PLAY) != 0U);
    s_pins       = pins_now;
    s_pins_valid = true;
}

void SysState_Init(void)
{
    memset(&s_state, 0, sizeof(s_state));
    s_state.mp3.stopped = true;
    s_pins       = 0U;
    s_pins_valid = false;
    s_pin_chg    = false;
    s_full_soc   = false;
}

uint8_t SysState_ReadPins(void)
{
    uint8_t v = 0U;

    if (HAL_GPIO_ReadPin(PWR_IN_GPIO_Port, PWR_IN_Pin) == GPIO_PIN_RESET)
    {
        v |= SYS_PIN_USB_IN;
    }
    /* BAT_CHG 为开漏低有效：低电平 = 正在充电（与旧版固件一致） */
    if (HAL_GPIO_ReadPin(BAT_CHG_GPIO_Port, BAT_CHG_Pin) == GPIO_PIN_RESET)
    {
        v |= SYS_PIN_CHG;
    }
    if (HAL_GPIO_ReadPin(CONNECT_GPIO_Port, CONNECT_Pin) == GPIO_PIN_SET)
    {
        v |= SYS_PIN_BT_CONNECT;
    }
    if (HAL_GPIO_ReadPin(MUSIC_ON_GPIO_Port, MUSIC_ON_Pin) == GPIO_PIN_SET)
    {
        v |= SYS_PIN_BT_PLAY;
    }
    return v;
}

void SysState_InitFromPins(void)
{
    apply_pins_state(SysState_ReadPins());
}

uint32_t SysState_ApplyPins(void)
{
    uint8_t  pins = SysState_ReadPins();
    uint32_t evt  = 0U;
    bool     usb;
    bool     chg;
    bool     conn;
    bool     play;
    bool     charging;
    bool     full;
    bool     connected;
    bool     playing;

    if (!s_pins_valid)
    {
        apply_pins_state(pins);
        return 0U;
    }
    if (pins == s_pins)
    {
        return 0U;
    }

    usb       = (pins & SYS_PIN_USB_IN) != 0U;
    chg       = (pins & SYS_PIN_CHG) != 0U;
    conn      = (pins & SYS_PIN_BT_CONNECT) != 0U;
    play      = (pins & SYS_PIN_BT_PLAY) != 0U;
    charging  = usb && chg && !s_full_soc;
    full      = usb && (!chg || s_full_soc);
    connected = conn;
    playing   = conn && play;

    /* 电源插入 / 拔出 */
    if (usb != s_state.battery.usb_in)
    {
        evt |= usb ? SYS_STATE_EVT_USB_IN : SYS_STATE_EVT_USB_OUT;
    }
    /* 充电开始 / 充满 */
    if (charging && !s_state.battery.charging)
    {
        evt |= SYS_STATE_EVT_CHG_START;
    }
    if (full && !s_state.battery.full)
    {
        evt |= SYS_STATE_EVT_CHG_FULL;
    }
    /* 蓝牙连接 / 断开 */
    if (connected != s_state.bt.connected)
    {
        evt |= connected ? SYS_STATE_EVT_BT_CONNECT : SYS_STATE_EVT_BT_DISCONNECT;
    }
    /* 蓝牙播放 / 暂停（断开导致的停止只报断开事件） */
    if (playing != s_state.bt.playing)
    {
        if (playing)
        {
            evt |= SYS_STATE_EVT_BT_PLAY;
        }
        else if (connected)
        {
            evt |= SYS_STATE_EVT_BT_PAUSE;
        }
    }

    apply_pins_state(pins);
    return evt;
}

uint32_t SysState_ApplyEnv(float soc, float temp)
{
    uint32_t evt = 0U;
    bool was_charging = s_state.battery.charging;
    bool was_full     = s_state.battery.full;

    /* SoC 判满（带回差）：充电中达到 98% 视为充满 → 停止充电动画与彩虹灯，
     * 报 CHG_FULL 事件提示“Battery full”；回落到 96% 以下才恢复充电中。 */
    if (!s_full_soc)
    {
        if (soc >= SYS_STATE_FULL_SOC_ON)
        {
            s_full_soc = true;
        }
    }
    else if (soc <= SYS_STATE_FULL_SOC_OFF)
    {
        s_full_soc = false;
    }
    update_charge_state();
    if (s_state.battery.charging && !was_charging)
    {
        evt |= SYS_STATE_EVT_CHG_START;
    }
    if (s_state.battery.full && !was_full)
    {
        evt |= SYS_STATE_EVT_CHG_FULL;
    }

    if (!s_state.battery.low)
    {
        if (soc <= SYS_STATE_LOW_SOC_ON)
        {
            s_state.battery.low = true;
            evt |= SYS_STATE_EVT_BAT_LOW;
        }
    }
    else if (soc >= SYS_STATE_LOW_SOC_OFF)
    {
        s_state.battery.low = false;
    }

    if (!s_state.battery.high_temp)
    {
        if (temp >= SYS_STATE_HIGH_TEMP_ON)
        {
            s_state.battery.high_temp = true;
            evt |= SYS_STATE_EVT_HIGH_TEMP;
        }
    }
    else if (temp <= SYS_STATE_HIGH_TEMP_OFF)
    {
        s_state.battery.high_temp = false;
    }

    return evt;
}

void SysState_UpdateMp3(bool playing, bool paused)
{
    s_state.mp3.playing = playing;
    s_state.mp3.paused  = (!playing) && paused;
    s_state.mp3.stopped = (!playing) && (!paused);
}

void SysState_UpdateScreen(bool on, bool dimmed)
{
    s_state.screen.on     = on;
    s_state.screen.dimmed = dimmed;
    s_screen_on           = on;
}

bool SysState_IsScreenOn(void)
{
    return s_screen_on;
}

bool SysState_BtMusicOn(void)
{
    /* 直接读引脚，供 Music 页动画实时跟随蓝牙播放状态（不等 1Hz 状态刷新） */
    return HAL_GPIO_ReadPin(MUSIC_ON_GPIO_Port, MUSIC_ON_Pin) == GPIO_PIN_SET;
}

void SysState_Get(sys_state_t *out)
{
    if (out == NULL)
    {
        return;
    }
    taskENTER_CRITICAL();
    *out = s_state;
    taskEXIT_CRITICAL();
}

LED_EVT_t SysState_ComputeLed(bool bt_source)
{
    /* 1. 充电中：RGB 彩虹特效（最高优先级） */
    if (s_state.battery.charging)
    {
        return LED_EVT_RAINBOW;
    }

    /* 2. 蓝牙外部音源：断开→红灯快闪，暂停→绿灯快闪，播放→蓝灯呼吸 */
    if (bt_source)
    {
        if (!s_state.bt.connected)
        {
            return LED_EVT_BLINK_RED_FAST;
        }
        if (s_state.bt.playing)
        {
            return LED_EVT_BREATH_BLUE;
        }
        return LED_EVT_BLINK_GREEN_FAST;
    }

    /* 3. 内部 MP3 软解：播放→蓝灯呼吸，暂停→蓝灯慢闪，停止→熄灭 */
    if (s_state.mp3.playing)
    {
        return LED_EVT_BREATH_BLUE;
    }
    if (s_state.mp3.paused)
    {
        return LED_EVT_BLINK_BLUE_SLOW;
    }
    return LED_EVT_STOP;
}

bool SysState_Charging(void)
{
    return s_state.battery.charging;
}

bool SysState_BatteryAnimating(void)
{
    return s_state.battery.charging ||
           (s_state.battery.low && !s_state.battery.charging);
}
