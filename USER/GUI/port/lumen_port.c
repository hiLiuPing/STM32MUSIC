/*
 * LUMEN port for STM32F407 + FreeRTOS (HAL F4).
 *
 * 硬件映射（当前工程配置）：
 *   屏幕 : 2.9 寸单色反射屏 ST7305 (384x168 横屏)，SPI1 驱动
 *          SCK=PA5, MOSI=PA7, CS=PC4, DC=PA6, RST=PC5
 *          驱动文件：USER/BSP/st7305_2p9_bw.c / .h
 *   按键 : 4 键布局，低电平有效（CubeMX 已开内部上拉）
 *          KEY_LEFT  (PC0) -> PREV
 *          KEY_RIGHT (PC2) -> NEXT
 *          KEY_OK    (PC1) -> OK
 *          SW        (PA0) -> BACK（WK_UP 按键，按高电平有效处理）
 *   时间 : 使用片上 RTC（hrtc）保持；应用设置项掉电保存于内部 Flash Sector 7
 *          （代码区已限制在 Sector 0~6，见 STM32MUSIC.sct）。
 *
 * LUMEN 画布分辨率已改为 384x168（21 页 x 384 字节页面格式），
 * flush 时直接转换为面板 1bpp 横屏格式并通过 ST7305 驱动整屏刷新。
 */
#include "lumen_port.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "main.h"
#include "rtc.h"
#include "key.h"
#include "log.h"
#include "st7305_2p9_bw.h"

#include "apps.h"
#include "app_i18n.h"
#include "app_shutdown.h"
#include "fw_info.h"
#include "settings_store_app.h"
#include "bt_autooff_app.h"
#include "low_power_bsp.h"
#include "font_ext.h"
#include "power_app.h"
#include "lm_config.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "lm_overlay.h"
#include "audio_source_app.h"
#include "music_fft_app.h"
#include "led_app.h"
#include "sensors_app.h"
#include "sys_state_app.h"
#include "user_TasksInit.h"
#include "user_UITask.h"
#include "user_StorageTask.h"

/* ================================================================ 配置 */

/* 面板反显开关：0 = 正常（黑字白底），1 = 反显 */
#ifndef LUMEN_ST7305_INVERT
#define LUMEN_ST7305_INVERT         0
#endif

/* UI 任务帧周期（ms） */
#ifndef LUMEN_TASK_PERIOD_MS
#define LUMEN_TASK_PERIOD_MS        10U
#endif
/* SW（PA0）按下电平：与 key.c 默认注册保持一致（低电平有效）。
 * 若硬件为高电平有效，改为 1 并同时把 PA0 改为下拉/浮空。 */
#ifndef LUMEN_KEY_SW_ACTIVE_HIGH
#define LUMEN_KEY_SW_ACTIVE_HIGH    0
#endif

/* ================================================================ 状态 */
static lm_ui_t s_ui;
static bool    s_ready;
static bool    s_panel_power_ready;   /* 初始化完成后才允许 0x28/0x29 控制 */
static volatile uint32_t s_rtc_1hz_count;   /* RTC 1Hz 唤醒中断秒计数 */

/* 定时关机：基于 RTC 1Hz 秒计数，息屏（power==OFF）后仍有效；
 * 到期由 RTC 中断通知 UI 任务执行 Power_App_Off()。 */
static volatile uint32_t s_timer_period_sec;
static volatile uint32_t s_timer_deadline_sec;
static volatile bool     s_timer_armed;
static volatile bool     s_timer_expired;

/* 状态引脚（CONNECT/MUSIC_ON/BAT_CHG/PWR_IN）快照：RTC 1Hz 中断里比对，
 * 变化时经 sys_evt_queue 通知 UI 任务重新采样并派生事件。 */
static volatile uint8_t s_pin_snapshot;
static volatile bool    s_pin_snapshot_ready;

/* 当前已下发的 LED 灯效（0xFF = 尚未下发，确保首次同步必发一条） */
static uint8_t s_led_applied = 0xFFU;

/* 蓝牙模式 STOP 睡眠状态（RTC/EXTI 中断与 UI 任务共享的短标志） */
static volatile bool s_stop_active;
static volatile bool s_stop_wake_screen;    /* 按键唤醒或 MUSIC_ON/CONNECT 由高变低：退出 STOP 并亮屏 */
static volatile bool s_stop_need_exit;      /* 定时关机/蓝牙自动关闭等到期：退出 STOP 让 UI 处理 */

/* STOP 期间 RTC 唤醒由 1Hz 临时提高到约 25Hz（DIV16 2048Hz / 82）：
 * 用于 40ms 级轮询 SW(PA0，与 KEY_LEFT 共用 EXTI0 无法配边沿中断) 与引脚状态，
 * 每 25 个子节拍累积为约 1.001s 再执行 1Hz 逻辑，退出 STOP 后恢复 1Hz。 */
#define LUMEN_STOP_SUB_PER_SEC      25U
#define LUMEN_STOP_WUT_COUNTER      81U     /* (81+1)/2048Hz ≈ 40.04ms，25 拍 ≈ 1.001s */
static volatile uint32_t s_stop_subticks;

/* 待显示的界面提示队列：多个状态同时变化（如插入电源+开始充电）时依次弹出，
 * 避免后一条 toast 立即覆盖前一条。 */
#define LUMEN_NOTICE_MAX          4U
#define LUMEN_NOTICE_SPACING_MS   2000U
#define LUMEN_CHARGING_WAKE_MS    50U      /* 充电中：电池动画 250ms 跳格，页面动画保持约 20fps */
#define LUMEN_LOWBAT_WAKE_MS      200U     /* 低电量：电池图标 500ms 闪烁 */
/* 低电量强制关机：以电池电压为主判据（3.55V 为 TPS7A2033 3.3V LDO 的安全关机点，
 * 低于该值 LDO 可能进入压降区导致欠压复位），SoC 作为 VCELL 无效时的兜底；
 * 触发后提示并延时关机，电压回到 3.62V 以上、SoC 回到 8% 以上或开始充电则取消。
 * 仅在未插 USB 且未充电时生效，避免边充边关机。 */
#define LUMEN_LOWBAT_OFF_VOLTAGE  BATTERY_SAFE_OFF_VOLTAGE
#define LUMEN_LOWBAT_OFF_CANCEL_V BATTERY_SAFE_OFF_CANCEL
#define LUMEN_LOWBAT_OFF_SOC      2.0f
#define LUMEN_LOWBAT_OFF_CANCEL   8.0f
#define LUMEN_LOWBAT_OFF_DELAY_MS 2000U

/* 低电量关机倒计时（基于 FreeRTOS tick，tickless 休眠下依然准确） */
static bool       s_lowbat_off_armed;
static TickType_t s_lowbat_off_deadline;

typedef struct
{
    const char *text;
    uint8_t     icon;
} lumen_notice_t;

static lumen_notice_t s_notice_q[LUMEN_NOTICE_MAX];
static uint8_t        s_notice_head;
static uint8_t        s_notice_count;
static uint32_t       s_notice_next_ms;

static void lumen_pin_check_isr(uint8_t pins, BaseType_t *woken);

/* ================================================================ RTC 1Hz 唤醒 */
/* MX_RTC_Init 配置的 RTC 唤醒定时器（1Hz）每来一次中断计数 +1；
 * 用于自动息屏计时、定时关机倒计时、状态引脚电平检查，Stop 模式下也作为 1s 节拍唤醒源。 */
void HAL_RTCEx_WakeUpTimerEventCallback(RTC_HandleTypeDef *hrtc)
{
    BaseType_t woken = pdFALSE;

    (void)hrtc;
    /* STOP 期间 25Hz 子节拍：只检测按键与引脚电平变化，满 25 拍才执行 1Hz 逻辑 */
    if (s_stop_active)
    {
        s_stop_subticks++;
        if (s_stop_subticks < LUMEN_STOP_SUB_PER_SEC)
        {
            uint8_t pins = SysState_ReadPins();

            lumen_pin_check_isr(pins, &woken);
            portYIELD_FROM_ISR(woken);
            return;
        }
        s_stop_subticks = 0U;
    }
    s_rtc_1hz_count++;

    /* 定时关机到期：即使屏幕已关闭也唤醒 UI 任务执行关机 */
    if (s_timer_armed && ((int32_t)(s_rtc_1hz_count - s_timer_deadline_sec) >= 0))
    {
        s_timer_armed = false;
        s_timer_expired = true;
        s_stop_need_exit = true;
        if (UITaskHandle != NULL)
        {
            (void)xTaskNotifyFromISR(UITaskHandle, UI_NOTIFY_TIMER_OFF, eSetBits, &woken);
        }
    }

    if (s_ready)
    {
        uint8_t pins = SysState_ReadPins();

        /* 1Hz 读取 CONNECT/MUSIC_ON/BAT_CHG/PWR_IN 电平，检测到变化时经消息队列上报；
         * STOP 模式下同时检测 MUSIC_ON/CONNECT 由高变低与任意按键按下，退出 STOP 并亮屏。 */
        lumen_pin_check_isr(pins, &woken);

        /* 蓝牙自动关闭倒计时（1Hz，STOP 模式下同样运行）：到期时退出 STOP 让 UI 处理 */
        if (BtAutoOff_1HzIsr(pins, AudioSource_IsBt()))
        {
            s_stop_need_exit = true;
        }

        if (UITaskHandle != NULL)
        {
            /* 每秒唤醒 UI 任务：推进自动息屏/时钟，并刷新电量/温度状态与灯效节拍 */
            (void)xTaskNotifyFromISR(UITaskHandle, UI_NOTIFY_RTC_TICK, eSetBits, &woken);
        }
    }
    portYIELD_FROM_ISR(woken);
}

/* RTC 中断上下文：采样四路状态引脚，与上次快照比较；
 * 有变化时向 sys_evt_queue 投入“请重新采样”事件并唤醒 UI 任务。 */
static void lumen_pin_check_isr(uint8_t pins, BaseType_t *woken)
{
    if (s_stop_active)
    {
        uint8_t prev = s_pin_snapshot;

        /* 蓝牙播放中息屏进入 STOP：MUSIC_ON/CONNECT 任意一个由高变低即退出并亮屏 */
        if ((((prev & SYS_PIN_BT_PLAY) != 0U) && ((pins & SYS_PIN_BT_PLAY) == 0U)) ||
            (((prev & SYS_PIN_BT_CONNECT) != 0U) && ((pins & SYS_PIN_BT_CONNECT) == 0U)))
        {
            s_stop_wake_screen = true;
        }
        /* SW(PA0) 与 KEY_LEFT(PC0) 共用 EXTI0，无法同时做边沿唤醒：
         * SW 在这里通过 STOP 25Hz / 正常 1Hz 轮询兜底 */
        if (LowPower_BspStopAnyKeyPressed())
        {
            s_stop_wake_screen = true;
        }
    }
    if (pins == s_pin_snapshot)
    {
        return;
    }
    s_pin_snapshot = pins;
    if (!s_pin_snapshot_ready)
    {
        return;
    }
    if (sys_evt_queue != NULL)
    {
        uint32_t evt = SYS_STATE_EVT_PIN_POLL;
        BaseType_t qw = pdFALSE;

        if (xQueueSendFromISR(sys_evt_queue, &evt, &qw) == pdPASS)
        {
            if (qw != pdFALSE)
            {
                *woken = pdTRUE;
            }
        }
    }
    if (UITaskHandle != NULL)
    {
        (void)xTaskNotifyFromISR(UITaskHandle, UI_NOTIFY_SYS_EVT, eSetBits, woken);
    }
}

/* ================================================================ 日志 */
static void lumen_log(const char *fmt, ...)
{
    char buf[120];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log_printf("%s", buf);
}

/* ================================================================ 刷屏 */
/* 把 LUMEN 页面格式（21 页 x 384 字节，byte 内 bit0 在页顶）直接转成
 * ST7305 显存格式（192 行 x 42 字节，每字节为 2 列 x 4 行的小块），
 * 一次写入驱动显存缓冲，省掉中间的行主序 1bpp 缓冲（8064 B）和一遍转置。 */
static void build_gram(const uint8_t *fb, uint8_t *gram)
{
    for (uint32_t g = 0; g < ST7305_DATA_WIDTH; g++)
    {
        const uint32_t ly = (uint32_t)(ST7305_LANDSCAPE_HEIGHT - 1) - 4U * g;
        const uint8_t *rb[4];
        uint8_t sh[4];

        for (uint32_t i = 0; i < 4U; i++)
        {
            const uint32_t y = ly - i;
            rb[i] = fb + (y >> 3) * (uint32_t)LM_W;
            sh[i] = (uint8_t)(y & 7U);
        }
        for (uint32_t r = 0; r < ST7305_DATA_HEIGHT; r++)
        {
            const uint32_t x = 2U * r;
            uint8_t out = 0U;

            for (uint32_t i = 0; i < 4U; i++)
            {
                const uint8_t b0 = (uint8_t)((rb[i][x] >> sh[i]) & 1U);
                const uint8_t b1 = (uint8_t)((rb[i][x + 1U] >> sh[i]) & 1U);
                out = (uint8_t)((out << 2) | (b0 << 1) | b1);
            }
            gram[r * ST7305_DATA_WIDTH + g] = out;
        }
    }
}

static void port_flush(void *ctx, const uint8_t *fb, uint32_t pages)
{
    (void)ctx;
    (void)pages;                             /* 整屏重绘，忽略脏页位图 */

    build_gram(fb, ST7305_GetFrameBuffer());
    ST7305_Display();
}

static void port_contrast(void *ctx, uint8_t level)
{
    (void)ctx;
    (void)level;                             /* 反射式单色屏无对比度调节 */
}

static void port_power(void *ctx, bool on)
{
    (void)ctx;
    /* lm_ui_init() 内部会调用一次 set_power(false)（0x28），
     * 若在屏刚初始化完就立即关显示再开，容易让 ST7305 反复进入
     * 关/开显示状态。初始化阶段忽略该调用，等 UI 正式启动后再响应。 */
    if (!s_panel_power_ready)
    {
        return;
    }
    ST7305_DisplayOn(on);
}

/* ================================================================ lm_port_t 硬件回调 */
static uint32_t port_millis(void *ctx)
{
    (void)ctx;
    /* 使用 RTOS tick：tickless idle 期间 HAL 的 TIM6 时基被挂起，
     * FreeRTOS tick 会在退出休眠时补偿，UI 动画时间轴保持连续。 */
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static uint32_t port_seconds(void *ctx)
{
    (void)ctx;
    return s_rtc_1hz_count;
}

static uint8_t port_keys(void *ctx)
{
    uint8_t m = 0U;

    (void)ctx;

    if (HAL_GPIO_ReadPin(KEY_LEFT_GPIO_Port, KEY_LEFT_Pin) == GPIO_PIN_RESET)
    {
        m |= (uint8_t)LM_KEYBIT(LM_KEY_PREV);
    }
    if (HAL_GPIO_ReadPin(KEY_RIGHT_GPIO_Port, KEY_RIGHT_Pin) == GPIO_PIN_RESET)
    {
        m |= (uint8_t)LM_KEYBIT(LM_KEY_NEXT);
    }
    if (HAL_GPIO_ReadPin(KEY_OK_GPIO_Port, KEY_OK_Pin) == GPIO_PIN_RESET)
    {
        m |= (uint8_t)LM_KEYBIT(LM_KEY_OK);
    }
#if LUMEN_KEY_SW_ACTIVE_HIGH
    if (HAL_GPIO_ReadPin(SW_GPIO_Port, SW_Pin) == GPIO_PIN_SET)
#else
    if (HAL_GPIO_ReadPin(SW_GPIO_Port, SW_Pin) == GPIO_PIN_RESET)
#endif
    {
        m |= (uint8_t)LM_KEYBIT(LM_KEY_BACK);
    }
    return m;
}

static bool port_rtc_get(void *ctx, lm_datetime_t *dt)
{
    RTC_TimeTypeDef t = {0};
    RTC_DateTypeDef d = {0};

    (void)ctx;
    if (dt == NULL)
    {
        return false;
    }
    if (HAL_RTC_GetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK)
    {
        return false;
    }
    if (HAL_RTC_GetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK)
    {
        return false;
    }

    dt->year  = (uint16_t)(2000U + d.Year);
    dt->month = d.Month;
    dt->day   = d.Date;
    dt->wday  = (d.WeekDay >= 1U && d.WeekDay <= 7U) ? (uint8_t)(d.WeekDay - 1U) : 0U;
    dt->hour  = t.Hours;
    dt->min   = t.Minutes;
    dt->sec   = t.Seconds;
    dt->ms    = 0U;
    return true;
}

/* 设置项持久化：开机从内部 Flash 末尾扇区读取（无有效记录则保持默认值）；
 * 运行中不写 Flash，统一在关机前比较有差异才保存（避免运行期擦写与掉电写坏）。 */
static bool port_settings_load(void *ctx, int32_t *v, int n)
{
    (void)ctx;
    (void)n;
    return (SettingsStore_Load(v, S_COUNT) > 0);
}

static void port_settings_save(void *ctx, const int32_t *v, int n)
{
    /* 运行期延迟保存由 app_setting_changed -> SettingsStore_RequestSave 调度，
     * AppDataTask 调用 SettingsStore_Service 落盘；此处保留空实现仅作兼容，
     * 关机前仍由 lumen_save_settings_before_off 同步保存兜底。 */
    (void)ctx;
    (void)v;
    (void)n;
}

/* 关机前回调：比较当前设置与上次保存值，有差异才写入内部 Flash 末尾扇区 */
static void lumen_save_settings_before_off(void)
{
    int rc;

    if (!s_ready)
    {
        return;
    }
    rc = SettingsStore_Save(s_ui.settings.v, S_COUNT);
    log_printf("[SET] flush on power off rc=%d\r\n", rc);
}

/* ================================================================ 对外接口 */
lm_ui_t *Lumen_GetUi(void)
{
    return s_ready ? &s_ui : NULL;
}

/*
 * 当前是否处于“可由蓝牙音乐按键接管的界面”：
 * LUMEN 已就绪、顶层页面是 Music，且 Music 设置面板未打开。
 * KeyManllegeTask 在 AudioSource_IsBt() 且此函数为真时，把 OK/左右键
 * 分发为蓝牙控制命令（播放暂停/切歌/长按音量），其余情况照常送 UI。
 */
bool Lumen_IsMusicControlActive(void)
{
    if (!s_ready)
    {
        return false;
    }
    return (lm_top(&s_ui) == app_music()) && !app_music_is_settings_open();
}

/* 屏幕是否已点亮且未处于息屏变暗状态。亮屏过渡（TURNING_ON）也按未唤醒处理，
 * 保证息屏后的第一个按键只负责点亮屏幕，不触发音乐/页面操作。 */
bool Lumen_IsDisplayAwake(void)
{
    if (!s_ready)
    {
        return false;
    }
    return (s_ui.power == LM_PWR_ON) && !s_ui.dimmed;
}

/*
 * 把 KeyTask/KeyManllegeTask 分发来的原始按键事件映射成 LUMEN 事件并投递。
 * 实际消费顺序由 LUMEN 事件链决定：
 *   modal overlay -> 全局手势(BACK LONG) -> 当前页面 ops->key() -> 默认 BACK 返回。
 * 注意：必须在 UI 任务上下文调用（内部只写 LUMEN 事件队列，非阻塞）。
 */
void Lumen_HandleKeyEvent(const key_event_t *evt)
{
    lm_key_t key;
    lm_kind_t kind;

    if ((!s_ready) || (evt == NULL))
    {
        return;
    }

    /* 任意界面长按 BACK：启动关机确认动画（满时长断电，松手取消）。
     * 息屏/变暗状态下长按仅用于唤醒屏幕，不直接进入关机流程。 */
    if ((evt->id == KEY_ID_B) && (evt->type == KEY_EVT_LONG))
    {
        if ((s_ui.power == LM_PWR_ON) && !s_ui.dimmed)
        {
            lm_activity(&s_ui);
            Shutdown_Overlay_Start(&s_ui);
            return;
        }
        if ((s_ui.power == LM_PWR_OFF) || (s_ui.power == LM_PWR_TURNING_OFF) || s_ui.dimmed)
        {
            lm_ui_post(&s_ui, LM_KEY_BACK, LM_LONG);
        }
        return;
    }

    /* 关机动画显示期间：屏蔽长按连发，避免无意义事件堆积；
     * 松开事件（UP）仍需下发以取消动画。 */
    if (Shutdown_Overlay_IsActive() && (evt->id == KEY_ID_B) && (evt->type == KEY_EVT_REPEAT))
    {
        return;
    }

    switch (evt->id)
    {
    case KEY_ID_LEFT:  key = LM_KEY_PREV; break;
    case KEY_ID_RIGHT: key = LM_KEY_NEXT; break;
    case KEY_ID_OK:    key = LM_KEY_OK;   break;
    case KEY_ID_B:     key = LM_KEY_BACK; break;
    default:           return;
    }

    switch (evt->type)
    {
    case KEY_EVT_CLICK:  kind = LM_PRESS;   break;
    case KEY_EVT_LONG:   kind = LM_LONG;    break;
    case KEY_EVT_REPEAT: kind = LM_REPEAT;  break;
    case KEY_EVT_UP:     kind = LM_RELEASE; break;
    default:             return;
    }

    lm_ui_post(&s_ui, key, kind);
}

/* ================================================================ 系统状态/提示/灯效 */
/* 待显示提示入队：息屏/关机过渡期间直接丢弃（状态仍会被记录、灯效仍会更新）。 */
static void lumen_notice_push(const char *text, uint8_t icon)
{
    uint8_t idx;

    if ((text == NULL) || (s_ui.power != LM_PWR_ON))
    {
        return;
    }
    if (s_notice_count >= LUMEN_NOTICE_MAX)
    {
        /* 队列满：丢最旧一条，保留最新提示 */
        s_notice_head = (uint8_t)((s_notice_head + 1U) % LUMEN_NOTICE_MAX);
        s_notice_count--;
    }
    idx = (uint8_t)((s_notice_head + s_notice_count) % LUMEN_NOTICE_MAX);
    s_notice_q[idx].text = text;
    s_notice_q[idx].icon = icon;
    s_notice_count++;
}

/* 提示出队显示：两条提示至少间隔 LUMEN_NOTICE_SPACING_MS，避免互相覆盖。 */
static void lumen_notice_service(void)
{
    lumen_notice_t n;

    if (s_notice_count == 0U)
    {
        return;
    }
    if (s_ui.power != LM_PWR_ON)
    {
        s_notice_head = 0U;
        s_notice_count = 0U;
        return;
    }
    if ((int32_t)(s_ui.ms - s_notice_next_ms) < 0)
    {
        return;
    }
    n = s_notice_q[s_notice_head];
    s_notice_head = (uint8_t)((s_notice_head + 1U) % LUMEN_NOTICE_MAX);
    s_notice_count--;
    lm_toast(&s_ui, n.text, (lm_icon_t)n.icon);
    s_notice_next_ms = s_ui.ms + LUMEN_NOTICE_SPACING_MS;
}

/* 状态/操作事件位 -> 界面弹窗文案（英文源串，由 Lumen 文本层翻译）。 */
static void lumen_notify_events(uint32_t evts)
{
    static const struct
    {
        uint32_t    bit;
        const char *text;
        uint8_t     icon;
    } k_map[] = {
        { SYS_STATE_EVT_USB_IN,        "Power connected",        (uint8_t)LM_ICON_CHECK },
        { SYS_STATE_EVT_USB_OUT,       "Power removed",          (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_CHG_START,     "Charging",               (uint8_t)LM_ICON_CHECK },
        { SYS_STATE_EVT_CHG_FULL,      "Battery full",           (uint8_t)LM_ICON_CHECK },
        { SYS_STATE_EVT_BT_CONNECT,    "Bluetooth connected",    (uint8_t)LM_ICON_CHECK },
        { SYS_STATE_EVT_BT_DISCONNECT, "Bluetooth disconnected", (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_BAT_LOW,       "Low battery",            (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HIGH_TEMP,     "High temperature",       (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_PLAY,     "Play",                   (uint8_t)LM_ICON_CHECK },
        { SYS_STATE_EVT_HINT_PAUSE,    "Pause",                  (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_PREV,     "Previous",               (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_NEXT,     "Next",                   (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_VOL_UP,   "Volume +",               (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_VOL_DOWN, "Volume -",               (uint8_t)LM_ICON_INFO  },
        { SYS_STATE_EVT_HINT_BT_OFF,   "Bluetooth off",          (uint8_t)LM_ICON_INFO  },
    };
    sys_state_t st;
    uint32_t i;

    if (evts == 0U)
    {
        return;
    }
    SysState_Get(&st);
    for (i = 0U; i < (uint32_t)(sizeof(k_map) / sizeof(k_map[0])); i++)
    {
        if ((evts & k_map[i].bit) == 0U)
        {
            continue;
        }
        /* 充电中不提示低电量：电池图标此时显示充电动画 */
        if ((k_map[i].bit == SYS_STATE_EVT_BAT_LOW) && st.battery.charging)
        {
            continue;
        }
        lumen_notice_push(k_map[i].text, k_map[i].icon);
    }
}

/* 消费 sys_evt_queue：处理中断上报的引脚变化与按键提示事件。 */
static void lumen_process_sys_events(void)
{
    uint32_t mask;
    uint32_t evts = 0U;

    while ((sys_evt_queue != NULL) && (xQueueReceive(sys_evt_queue, &mask, 0U) == pdPASS))
    {
        if ((mask & SYS_STATE_EVT_PIN_POLL) != 0U)
        {
            evts |= SysState_ApplyPins();
        }
        evts |= (mask & ~SYS_STATE_EVT_PIN_POLL);
    }
    /* 充电期间低电量提示会被抑制；拔掉电源后若仍处于低电量，补发一次提示 */
    if ((evts & SYS_STATE_EVT_USB_OUT) != 0U)
    {
        sys_state_t st;

        SysState_Get(&st);
        if (st.battery.low && !st.battery.charging)
        {
            evts |= SYS_STATE_EVT_BAT_LOW;
        }
    }
    if (evts != 0U)
    {
        lumen_notify_events(evts);
    }
}

/* 同步 MusicMgr 播放状态与屏幕状态到系统状态结构体。 */
static void lumen_sync_playback_state(void)
{
    static bool s_fft_screen_on = true;
    MusicState_t st;
    bool screen_on = (s_ui.power == LM_PWR_ON);
    /* 睡眠淡出动画期间屏幕仍可见，FFT 到完全 OFF 才暂停；唤醒过渡即恢复 */
    bool fft_on = (s_ui.power != LM_PWR_OFF);

    MusicMgr_GetState(&st);
    SysState_UpdateMp3((st.playing && !st.paused), (st.playing && st.paused));
    SysState_UpdateScreen(screen_on, s_ui.dimmed);
    /* 息屏暂停频谱计算/蓝牙 I2S3 接收，亮屏恢复，减少息屏 CPU 占用 */
    if (fft_on != s_fft_screen_on)
    {
        s_fft_screen_on = fft_on;
        MusicFFT_SetUiActive(fft_on);
        /* 立即唤醒 AppDataTask，让 30ms 运动采样随亮屏恢复/息屏停止 */
        if (AppDataTaskHandle != NULL)
        {
            (void)xTaskNotify(AppDataTaskHandle, 0U, eNoAction);
        }
    }
}

/* 根据状态仲裁目标灯效，仅在变化时通过 LED_cmd_queue 通知 LEDTask 执行。 */
static void lumen_update_led(void)
{
    LED_EVT_t evt = SysState_ComputeLed(AudioSource_IsBt());

    if ((uint8_t)evt == s_led_applied)
    {
        return;
    }
    s_led_applied = (uint8_t)evt;
    if (LED_cmd_queue == NULL)
    {
        return;
    }
    if (xQueueSend(LED_cmd_queue, &evt, 0) != pdPASS)
    {
        LED_EVT_t stale;

        (void)xQueueReceive(LED_cmd_queue, &stale, 0);
        (void)xQueueSend(LED_cmd_queue, &evt, 0);
    }
}

/* 低电量强制关机检查：每秒调用一次（与电量/温度状态刷新同节拍）。
 * 条件：电池读数有效、未插 USB、未充电、SoC ≤ 3%；触发后提示并延时 2 秒关机，
 * 期间插入电源或开始充电则取消，避免边充边关机。 */
static void lumen_check_lowbat_shutdown(void)
{
    sensor_snapshot_t snap;
    sys_state_t st;

    Sensors_GetSnapshot(&snap);
    SysState_Get(&st);
    {
        bool volt_valid = (snap.voltage > 2.5f);
        bool low = volt_valid &&
                   ((snap.voltage <= LUMEN_LOWBAT_OFF_VOLTAGE) ||
                    (snap.soc <= LUMEN_LOWBAT_OFF_SOC));
        bool recovered = volt_valid && (snap.voltage >= LUMEN_LOWBAT_OFF_CANCEL_V);

        if (low && !st.battery.usb_in && !st.battery.charging)
        {
            if (!s_lowbat_off_armed)
            {
                s_lowbat_off_armed = true;
                s_lowbat_off_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(LUMEN_LOWBAT_OFF_DELAY_MS);
                lumen_notice_push("Low battery, power off", (uint8_t)LM_ICON_INFO);
                log_printf("[PWR] low battery soc=%d%% vbat=%dmV -> shutdown in %ums\r\n",
                           (int)(snap.soc + 0.5f),
                           (int)(snap.voltage * 1000.0f + 0.5f),
                           (unsigned)LUMEN_LOWBAT_OFF_DELAY_MS);
            }
        }
        else if (s_lowbat_off_armed &&
                 (st.battery.usb_in || st.battery.charging || recovered ||
                  (snap.soc >= LUMEN_LOWBAT_OFF_CANCEL)))
        {
            s_lowbat_off_armed = false;
            log_printf("[PWR] low battery shutdown cancelled\r\n");
        }
    }
}

/* 任务上下文投递系统提示/事件位掩码到 UI 任务。 */
void Lumen_PostSystemHint(uint32_t evt_mask)
{
    uint32_t stale;

    if ((evt_mask == 0U) || (sys_evt_queue == NULL))
    {
        return;
    }
    if (xQueueSend(sys_evt_queue, &evt_mask, 0U) != pdPASS)
    {
        (void)xQueueReceive(sys_evt_queue, &stale, 0U);
        (void)xQueueSend(sys_evt_queue, &evt_mask, 0U);
    }
    if (UITaskHandle != NULL)
    {
        (void)xTaskNotify(UITaskHandle, UI_NOTIFY_SYS_EVT, eSetBits);
    }
}

int Lumen_PortInit(void)
{
    lm_port_t port = {0};
    uint32_t  t0;

    if (s_ready)
    {
        return 0;
    }

    s_panel_power_ready = false;

    /* 与参考工程 bsp_display_init() 对齐：
     * 复位/初始化 -> 关闭反显 -> 清屏并整屏刷新 -> 确认 Display ON。 */
    t0 = HAL_GetTick();
    ST7305_Init();
    lumen_log("[LUMEN] st7305 init %lu ms",
              (unsigned long)(HAL_GetTick() - t0));
#if LUMEN_ST7305_INVERT
    ST7305_DisplayInversion(true);
#else
    ST7305_DisplayInversion(false);
#endif
    ST7305_ClearDisplay();
    ST7305_Display();
    ST7305_DisplayOn(true);

    port.millis        = port_millis;
    port.seconds       = port_seconds;
    /* 按键统一走 KeyTask -> KeyManllegeTask -> ui_key_queue -> UITask，
     * 这里不再由 LUMEN 直接轮询 GPIO，避免双份扫描/双份事件。 */
    port.read_keys     = NULL;
    port.rtc_get       = port_rtc_get;
    port.settings_load = port_settings_load;
    port.settings_save = port_settings_save;
    port.flush         = port_flush;
    port.set_contrast  = port_contrast;
    port.set_power     = port_power;
    port.key_layout    = LM_LAYOUT_4KEY;

    /* lm_ui_init 里会先 set_power(false)，此时 s_panel_power_ready=false 被忽略 */
    lm_ui_init(&s_ui, &port, app_defaults, S_COUNT);
    s_panel_power_ready = true;
    app_init_hooks(&s_ui);

    /* 启动页面（boot）前先确保显示开，随后 lm_wake 会再发一次 0x29（幂等） */
    ST7305_DisplayOn(true);
    app_start(&s_ui);

    /* 初始化系统状态基线：读取 4 路状态引脚当前电平填充电池/蓝牙状态，不产生提示事件；
     * 同时记录引脚快照供 RTC 1Hz 中断做变化检测。 */
    SysState_Init();
    SysState_InitFromPins();
    taskENTER_CRITICAL();
    s_pin_snapshot = SysState_ReadPins();
    s_pin_snapshot_ready = true;
    taskEXIT_CRITICAL();

    s_ready = true;
    lumen_sync_playback_state();
    lumen_update_led();
    Power_App_SetPreOffHook(lumen_save_settings_before_off);
    lumen_log("[LUMEN] st7305 %dx%d init ok, keys_raw=0x%02X",
              (int)ST7305_LANDSCAPE_WIDTH, (int)ST7305_LANDSCAPE_HEIGHT,
              (unsigned)port_keys(NULL));
    log_printf("[FW] %s build %s %s\r\n", FW_VERSION_STR, FW_BUILD_DATE_STR, FW_BUILD_TIME_STR);
    return 0;
}

/* ================================================================ 定时关机接口 */
void Lumen_TimerOff_SetPeriod(uint32_t seconds)
{
    taskENTER_CRITICAL();
    s_timer_period_sec = seconds;
    s_timer_expired = false;
    if (seconds > 0U)
    {
        s_timer_deadline_sec = s_rtc_1hz_count + seconds;
        s_timer_armed = true;
    }
    else
    {
        s_timer_armed = false;
    }
    taskEXIT_CRITICAL();
}

void Lumen_TimerOff_Activity(void)
{
    uint32_t period = s_timer_period_sec;

    if (period == 0U)
    {
        return;
    }
    taskENTER_CRITICAL();
    s_timer_deadline_sec = s_rtc_1hz_count + period;
    s_timer_armed = true;
    s_timer_expired = false;
    taskEXIT_CRITICAL();
}

uint32_t Lumen_TimerOff_RemainingSec(void)
{
    uint32_t rem = 0U;

    taskENTER_CRITICAL();
    if (s_timer_armed)
    {
        int32_t d = (int32_t)(s_timer_deadline_sec - s_rtc_1hz_count);
        rem = (d > 0) ? (uint32_t)d : 0U;
    }
    taskEXIT_CRITICAL();
    return rem;
}

bool Lumen_TimerOff_TakeExpired(void)
{
    bool expired;

    taskENTER_CRITICAL();
    expired = s_timer_expired;
    s_timer_expired = false;
    taskEXIT_CRITICAL();
    return expired;
}

uint32_t Lumen_PortNextWakeMs(void)
{
    if (!s_ready)
    {
        return 100U;
    }
    /* 低电量强制关机倒计时：按到期剩余时间唤醒（息屏同样生效） */
    if (s_lowbat_off_armed)
    {
        TickType_t now = xTaskGetTickCount();
        int32_t remain = (int32_t)(s_lowbat_off_deadline - now);

        if (remain <= 0)
        {
            return 10U;
        }
        {
            uint32_t ms = (uint32_t)remain * (uint32_t)portTICK_PERIOD_MS;

            return (ms < 100U) ? ms : 100U;
        }
    }
    if (s_ui.power != LM_PWR_OFF)
    {
        /* 转场/弹窗动画进行中：保持满帧 */
        if (s_ui.tr.active || (s_ui.nov > 0U))
        {
            return LUMEN_TASK_PERIOD_MS;
        }
        /* 有待显示提示时按提示间隔唤醒（多条状态提示依次弹出） */
        if ((s_notice_count > 0U) && (s_ui.power == LM_PWR_ON))
        {
            int32_t due = (int32_t)(s_notice_next_ms - s_ui.ms);

            if (due > 0)
            {
                return ((uint32_t)due < LUMEN_NOTICE_SPACING_MS) ? (uint32_t)due : LUMEN_NOTICE_SPACING_MS;
            }
            return 50U;
        }
        /* 充电中：驱动电池充电动画（同时保持页面动画约 20fps） */
        if (SysState_Charging())
        {
            return LUMEN_CHARGING_WAKE_MS;
        }
        /* 低电量：驱动电池图标 500ms 闪烁 */
        if (SysState_BatteryAnimating())
        {
            return LUMEN_LOWBAT_WAKE_MS;
        }
        /* 动画/转场/亮屏过渡期按帧率推进，静止亮屏时每秒醒来检查时钟与自动息屏 */
        return lm_ui_idle(&s_ui) ? 1000U : LUMEN_TASK_PERIOD_MS;
    }
    /* 息屏：仅在 U 盘模式需要每秒同步一次开关状态，否则等待按键/音乐/RTC 通知 */
    return (lm_setting(&s_ui, S_USB) != 0) ? 1000U : 0xFFFFFFFFUL;
}

/* 蓝牙自动关闭定时到期处理（仅 UI 任务）：关闭蓝牙模块并切回 MP3 音源。
 * 通过设置项 S_AUDIO_SRC 的观察者调用 AudioSource_Set(MP3)：
 * 停蓝牙频谱 I2S3、SYS_CTRL 拉低断开蓝牙模块电源、恢复 MP3 通道并静音耳放。 */
static void lumen_apply_bt_auto_off(void)
{
    log_printf("[BT] auto off timeout -> close bluetooth\r\n");
    if (lm_setting(&s_ui, S_AUDIO_SRC) != 0)
    {
        lm_setting_set(&s_ui, S_AUDIO_SRC, 0);
    }
    Lumen_PostSystemHint(SYS_STATE_EVT_HINT_BT_OFF);
}

/* 当前是否满足进入 STOP 的条件：
 *   - 屏幕已完全关闭（LM_PWR_OFF，含自动息屏/手动息屏）；
 *   - 蓝牙音源模式且 MUSIC_ON 引脚为高（蓝牙正在播放音乐）；
 *   - 未处于 U 盘模式/低电量待关机等不能冻结 CPU 的场景。 */
static bool lumen_stop_allowed(void)
{
    sensor_snapshot_t snap;

    if (!s_ready || (s_ui.power != LM_PWR_OFF))
    {
        return false;
    }
    if (!AudioSource_IsBt())
    {
        return false;
    }
    if (HAL_GPIO_ReadPin(MUSIC_ON_GPIO_Port, MUSIC_ON_Pin) != GPIO_PIN_SET)
    {
        return false;
    }
    if ((lm_setting(&s_ui, S_USB) != 0) || (USB_MSC_App_IsEnabled() != 0))
    {
        return false;
    }
    if (s_lowbat_off_armed)
    {
        return false;
    }
    /* 电压已接近安全关机门限时不进 STOP，保留低电量关机保护 */
    Sensors_GetSnapshot(&snap);
    if ((snap.voltage > 2.5f) && (snap.voltage <= LUMEN_LOWBAT_OFF_VOLTAGE))
    {
        return false;
    }
    return true;
}

/* 进入 STOP 低功耗模式并等待唤醒：
 *   - 唤醒源 1：PC0/PC1/PC2（LEFT/OK/RIGHT）下降沿 EXTI，立即退出并亮屏（SW 由 RTC 1Hz 轮询兜底）；
 *   - 唤醒源 2：RTC 1Hz 每拍检测到 MUSIC_ON 或 CONNECT 由高变低，退出并亮屏；
 *   - 唤醒源 3：定时关机/蓝牙自动关闭到期，退出让 UI 任务处理（不点亮屏幕）。 */
static void lumen_enter_stop(void)
{
    bool key_wake = false;

    log_printf("[STOP] enter\r\n");
    s_stop_wake_screen = false;
    s_stop_need_exit = false;

    /* RTC 唤醒临时提高到 ~25Hz 以便 40ms 级轮询 SW 按键与引脚变化 */
    s_stop_subticks = 0U;
    (void)HAL_RTCEx_SetWakeUpTimer_IT(&hrtc, LUMEN_STOP_WUT_COUNTER,
                                      RTC_WAKEUPCLOCK_RTCCLK_DIV16);
    s_stop_active = true;

    LowPower_BspStopBegin();

    /* LED 在 STOP 下 TIM2 PWM 冻结，先熄灭避免常亮耗电；退出后恢复灯效。
     * 放在 StopBegin 之后（SysTick 中断已关闭），避免与 LEDTask 并发操作 PWM。 */
    RGB_Stop(&rgb);
    LED_App_Update();

    for (;;)
    {
        LowPower_BspStopWait();
        if (LowPower_BspStopKeyWakePending())
        {
            key_wake = true;
            s_stop_wake_screen = true;
        }
        if (s_stop_wake_screen || s_stop_need_exit)
        {
            break;
        }
    }
    s_stop_active = false;
    LowPower_BspStopEnd();

    /* 恢复 1Hz RTC 唤醒节拍 */
    s_stop_subticks = 0U;
    (void)HAL_RTCEx_SetWakeUpTimer_IT(&hrtc, 0U, RTC_WAKEUPCLOCK_CK_SPRE_16BITS);

    log_printf("[STOP] exit key=%u pin=%u need=%u\r\n",
               (unsigned)(key_wake ? 1U : 0U),
               (unsigned)(s_stop_wake_screen ? 1U : 0U),
               (unsigned)(s_stop_need_exit ? 1U : 0U));

    /* 恢复 LED 状态（LEDTask 收到命令后重新开始当前灯效） */
    s_led_applied = 0xFFU;
    lumen_update_led();

    if (s_stop_wake_screen)
    {
        lm_wake(&s_ui);
        lm_activity(&s_ui);
    }
}

void Lumen_Tick(void)
{
    if (!s_ready)
    {
        return;
    }
    /* 先收外置字库回传的字形，保证本帧渲染即可用上新字形 */
    FontExt_Poll();
    /* 蓝牙自动关闭定时到期：关闭蓝牙模块并切回 MP3 音源 */
    if (BtAutoOff_TakeExpired())
    {
        lumen_apply_bt_auto_off();
    }
    /* 定时关机到期：执行关机并退出（Power_App_Off 会切断供电） */
    if (Lumen_TimerOff_TakeExpired())
    {
        log_printf("[PWR] timer off\r\n");
        Power_App_Off();
        return;
    }
    /* 低电量强制关机倒计时到期 */
    if (s_lowbat_off_armed &&
        ((int32_t)(xTaskGetTickCount() - s_lowbat_off_deadline) >= 0))
    {
        s_lowbat_off_armed = false;
        log_printf("[PWR] low battery shutdown\r\n");
        Power_App_Off();
        return;
    }
    /* 电脑端“安全弹出”后 usb_msc_app 会自动退出 U 盘模式，这里把设置开关同步回关闭并恢复存储任务。 */
    if (s_ui.settings.v[S_USB] != 0 && USB_MSC_App_IsEnabled() == 0)
    {
        lm_setting_set(&s_ui, S_USB, 0);
        StorageTask_ResumeFromUsb();
    }
    /* 系统状态：处理 RTC 中断上报的引脚变化与按键操作提示（sys_evt_queue） */
    lumen_process_sys_events();
    /* 每秒（RTC 1Hz 计数变化）兜底采样状态引脚并刷新电池/温度状态：
     * 低电量、高温判定与提示事件。息屏期间同样运行（RTC 1Hz 通知唤醒 UI）。 */
    {
        static uint32_t s_last_state_sec = 0xFFFFFFFFUL;
        uint32_t rtc_sec = s_rtc_1hz_count;

        if (rtc_sec != s_last_state_sec)
        {
            uint32_t evts;
            sensor_snapshot_t snap;
            /* 传感器尚未完成首次采样（电压为 0）时用中性电量，避免上电误报低电量 */
            float soc;

            Sensors_GetSnapshot(&snap);
            soc = (snap.voltage > 0.0f) ? snap.soc : 50.0f;

            s_last_state_sec = rtc_sec;
            evts = SysState_ApplyPins();
            evts |= SysState_ApplyEnv(soc, snap.temp);
            if (evts != 0U)
            {
                lumen_notify_events(evts);
            }
            /* 低电量强制关机判定（与状态刷新同节拍，1Hz） */
            lumen_check_lowbat_shutdown();
        }
    }
    /* 消费解码/存储事件，驱动播放状态机（自动下一曲等） */
    MusicMgr_Tick();
    {
        int rr = 0;
        if (MusicMgr_PollRebuildDone(&rr) != 0)
        {
            if (rr == 0)
            {
                lm_toast(&s_ui, "Index rebuilt", LM_ICON_CHECK);
            }
            else
            {
                char msg[32];
                snprintf(msg, sizeof(msg), "%s %d", app_i18n("Index failed"), rr);
                lm_toast(&s_ui, msg, LM_ICON_INFO);
            }
        }
    }
    /* 弹出待显示的系统/操作提示（在 lm_ui_tick 前入队，当帧即可渲染） */
    lumen_notice_service();
    /* 屏幕亮/息屏状态切换时打印一次（每秒倒计时日志已移除，避免热路径日志流量） */
    {
        lm_power_t before = s_ui.power;
        uint32_t rtc_now = s_rtc_1hz_count;

        lm_ui_tick(&s_ui);

        if ((before != LM_PWR_ON) && (s_ui.power == LM_PWR_ON))
        {
            log_printf("[LUMEN] on   lim=%ld rtc=%lu idle=%lu mark=%lu\r\n",
                       (long)lm_setting(&s_ui, LM_S_AUTOSLEEP),
                       (unsigned long)rtc_now,
                       (unsigned long)s_ui.idle,
                       (unsigned long)s_ui.idle_mark);
        }
        if ((before == LM_PWR_ON) && (s_ui.power != LM_PWR_ON))
        {
            log_printf("[LUMEN] sleep idle=%lu lim=%ld rtc=%lu mark=%lu\r\n",
                       (unsigned long)s_ui.idle,
                       (long)lm_setting(&s_ui, LM_S_AUTOSLEEP),
                       (unsigned long)rtc_now,
                       (unsigned long)s_ui.idle_mark);
        }
    }
    /* 同步内部 MP3 播放/屏幕状态，并根据状态变化驱动 LED 灯效（经 LED_cmd_queue 交给 LEDTask） */
    lumen_sync_playback_state();
    lumen_update_led();

    /* 蓝牙播放（MUSIC_ON 高）且息屏后进入 STOP 低功耗模式：
     * 蓝牙音频为模块直通 DAC，MCU 停机不影响继续播放；
     * 唤醒条件见 lumen_enter_stop()。 */
    if (lumen_stop_allowed())
    {
        lumen_enter_stop();
        if (s_stop_need_exit)
        {
            /* STOP 期间到期的事件：退出后立即处理 */
            if (Lumen_TimerOff_TakeExpired())
            {
                log_printf("[PWR] timer off\r\n");
                Power_App_Off();
                return;
            }
            if (BtAutoOff_TakeExpired())
            {
                lumen_apply_bt_auto_off();
            }
        }
    }
}
