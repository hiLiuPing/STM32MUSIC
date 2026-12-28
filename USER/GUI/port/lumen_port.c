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
 *   时间 : 使用片上 RTC（hrtc）；设置项暂不持久化（占位）。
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
#include "font_ext.h"
#include "power_app.h"
#include "lm_config.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "lm_overlay.h"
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

/* ================================================================ RTC 1Hz 唤醒 */
/* MX_RTC_Init 配置的 RTC 唤醒定时器（1Hz）每来一次中断计数 +1；
 * 用于自动息屏计时、定时关机倒计时，后续 Stop 模式下也作为 1s 节拍唤醒源。 */
void HAL_RTCEx_WakeUpTimerEventCallback(RTC_HandleTypeDef *hrtc)
{
    BaseType_t woken = pdFALSE;

    (void)hrtc;
    s_rtc_1hz_count++;

    /* 定时关机到期：即使屏幕已关闭也唤醒 UI 任务执行关机 */
    if (s_timer_armed && ((int32_t)(s_rtc_1hz_count - s_timer_deadline_sec) >= 0))
    {
        s_timer_armed = false;
        s_timer_expired = true;
        if (UITaskHandle != NULL)
        {
            (void)xTaskNotifyFromISR(UITaskHandle, UI_NOTIFY_TIMER_OFF, eSetBits, &woken);
        }
    }

    if (s_ready && (s_ui.power != LM_PWR_OFF) && (UITaskHandle != NULL))
    {
        (void)xTaskNotifyFromISR(UITaskHandle, UI_NOTIFY_RTC_TICK, eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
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

/* 设置项持久化：当前先用空实现（后续可接入 eeprom_app）。 */
static bool port_settings_load(void *ctx, int32_t *v, int n)
{
    (void)ctx;
    (void)v;
    (void)n;
    return false;
}

static void port_settings_save(void *ctx, const int32_t *v, int n)
{
    (void)ctx;
    (void)v;
    (void)n;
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

    s_ready = true;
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
    if (s_ui.power != LM_PWR_OFF)
    {
        /* 动画/转场/亮屏过渡期按帧率推进，静止亮屏时每秒醒来检查时钟与自动息屏 */
        return lm_ui_idle(&s_ui) ? 1000U : LUMEN_TASK_PERIOD_MS;
    }
    /* 息屏：仅在 U 盘模式需要每秒同步一次开关状态，否则等待按键/音乐事件通知 */
    return (lm_setting(&s_ui, S_USB) != 0) ? 1000U : 0xFFFFFFFFUL;
}

void Lumen_Tick(void)
{
    if (!s_ready)
    {
        return;
    }
    /* 先收外置字库回传的字形，保证本帧渲染即可用上新字形 */
    FontExt_Poll();
    /* 定时关机到期：执行关机并退出（Power_App_Off 会切断供电） */
    if (Lumen_TimerOff_TakeExpired())
    {
        log_printf("[PWR] timer off\r\n");
        Power_App_Off();
        return;
    }
    /* 电脑端“安全弹出”后 usb_msc_app 会自动退出 U 盘模式，这里把设置开关同步回关闭并恢复存储任务。 */
    if (s_ui.settings.v[S_USB] != 0 && USB_MSC_App_IsEnabled() == 0)
    {
        lm_setting_set(&s_ui, S_USB, 0);
        StorageTask_ResumeFromUsb();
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
    /* 每秒打印自动息屏倒计时（RTC 1Hz 秒计数变化时输出一次） */
    {
        static bool s_log_valid = false;
        static uint32_t s_last_sec = 0U;
        lm_power_t before = s_ui.power;
        uint32_t rtc_now = s_rtc_1hz_count;

        lm_ui_tick(&s_ui);

        if ((s_ui.power == LM_PWR_ON) && (!s_log_valid || (rtc_now != s_last_sec)))
        {
            int32_t lim = lm_setting(&s_ui, LM_S_AUTOSLEEP);

            s_log_valid = true;
            s_last_sec = rtc_now;
            if (lim > 0)
            {
                long remain = (long)lim - (long)s_ui.idle;

                if (remain < 0)
                {
                    remain = 0;
                }
                log_printf("[LUMEN] sleep in %lds (idle=%lu lim=%ld)\r\n",
                           remain,
                           (unsigned long)s_ui.idle,
                           (long)lim);
            }
            else
            {
                log_printf("[LUMEN] sleep off (idle=%lu)\r\n", (unsigned long)s_ui.idle);
            }
        }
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
}
