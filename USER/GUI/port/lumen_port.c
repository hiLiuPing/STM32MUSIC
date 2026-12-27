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
#include "log.h"
#include "st7305_2p9_bw.h"

#include "apps.h"
#include "lm_config.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "lm_overlay.h"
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

static void port_flush(void *ctx, const uint8_t *fb, uint8_t pages)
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
    return HAL_GetTick();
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
    port.read_keys     = port_keys;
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
    return 0;
}

void Lumen_Tick(void)
{
    if (!s_ready)
    {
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
                char msg[24];
                snprintf(msg, sizeof(msg), "Index failed %d", rr);
                lm_toast(&s_ui, msg, LM_ICON_INFO);
            }
        }
    }
    lm_ui_tick(&s_ui);
}

void Lumen_Task(void *argument)
{
    (void)argument;

    if (!s_ready)
    {
        if (Lumen_PortInit() != 0)
        {
            lumen_log("[LUMEN] st7305 init failed");
        }
    }

    for (;;)
    {
        Lumen_Tick();
        vTaskDelay(pdMS_TO_TICKS(LUMEN_TASK_PERIOD_MS));
    }
}

void lumen_run(void)
{
    Lumen_Task(NULL);
}
