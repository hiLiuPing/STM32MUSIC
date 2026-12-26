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
 * LUMEN 核心固定按 128x64 页面格式（8 页 x 128 字节）渲染；
 * 这里在 flush 时把 128x64 的帧缓冲整数倍（2x）放大后居中映射到
 * 384x168 面板，再通过 ST7305 驱动整屏刷新。
 */
#include "lumen_port.h"

#include <stdarg.h>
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

/* ================================================================ 配置 */
/* UI 帧缓冲放大倍数（整数，保证像素锐利） */
#ifndef LUMEN_UI_SCALE
#define LUMEN_UI_SCALE              2
#endif
#define LUMEN_UI_W                  (LM_W * LUMEN_UI_SCALE)
#define LUMEN_UI_H                  (LM_H * LUMEN_UI_SCALE)
#define LUMEN_UI_OFF_X              ((ST7305_LANDSCAPE_WIDTH - LUMEN_UI_W) / 2)
#define LUMEN_UI_OFF_Y              ((ST7305_LANDSCAPE_HEIGHT - LUMEN_UI_H) / 2)

/* 面板反显开关：0 = 正常（黑字白底），1 = 反显 */
#ifndef LUMEN_ST7305_INVERT
#define LUMEN_ST7305_INVERT         0
#endif

/* UI 任务帧周期（ms） */
#ifndef LUMEN_TASK_PERIOD_MS
#define LUMEN_TASK_PERIOD_MS        10U
#endif
/* SW（PA0/WK_UP）按下电平：1 = 高电平有效（默认），0 = 低电平有效 */
#ifndef LUMEN_KEY_SW_ACTIVE_HIGH
#define LUMEN_KEY_SW_ACTIVE_HIGH    1
#endif

/* 传给 ST7305_BlitMono1 的 1bpp 横屏图像（384x168） */
#define LUMEN_BLIT_STRIDE           (ST7305_LANDSCAPE_WIDTH / 8U)

/* ================================================================ 状态 */
static lm_ui_t s_ui;
static bool    s_ready;
static uint8_t s_blit[LUMEN_BLIT_STRIDE * ST7305_LANDSCAPE_HEIGHT];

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
/* LUMEN 页面格式：byte = 8 个纵向像素，bit0 在最上；
 * 放大 LUMEN_UI_SCALE 倍后放到横屏图像居中位置，1 = 有墨（黑点）。 */
static void build_blit(const uint8_t *fb)
{
    memset(s_blit, 0, sizeof(s_blit));
    for (uint32_t uy = 0; uy < LM_H; uy++) {
        const uint8_t *src_row = fb + (uy >> 3) * LM_W;
        const uint8_t bit_mask = (uint8_t)(1U << (uy & 7U));
        for (uint32_t ux = 0; ux < LM_W; ux++) {
            uint32_t px;
            uint32_t lx;
            if ((src_row[ux] & bit_mask) == 0U) {
                continue;
            }
            px = (uint32_t)LUMEN_UI_OFF_X + ux * LUMEN_UI_SCALE;
            for (uint32_t dy = 0; dy < LUMEN_UI_SCALE; dy++) {
                const uint32_t ly = (uint32_t)LUMEN_UI_OFF_Y + uy * LUMEN_UI_SCALE + dy;
                for (uint32_t dx = 0; dx < LUMEN_UI_SCALE; dx++) {
                    lx = px + dx;
                    s_blit[ly * LUMEN_BLIT_STRIDE + (lx >> 3)] |=
                        (uint8_t)(0x80U >> (lx & 7U));
                }
            }
        }
    }
}

static void port_flush(void *ctx, const uint8_t *fb, uint8_t pages)
{
    (void)ctx;
    (void)pages;                             /* 整屏重绘，忽略脏页位图 */

    build_blit(fb);
    ST7305_BlitMono1(0, 0, ST7305_LANDSCAPE_WIDTH, ST7305_LANDSCAPE_HEIGHT,
                     s_blit, LUMEN_BLIT_STRIDE);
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

    if (s_ready)
    {
        return 0;
    }

    ST7305_Init();
#if LUMEN_ST7305_INVERT
    ST7305_DisplayInversion(true);
#else
    ST7305_DisplayInversion(false);
#endif
    ST7305_ClearDisplay();
    ST7305_Display();

    port.millis        = port_millis;
    port.read_keys     = port_keys;
    port.rtc_get       = port_rtc_get;
    port.settings_load = port_settings_load;
    port.settings_save = port_settings_save;
    port.flush         = port_flush;
    port.set_contrast  = port_contrast;
    port.set_power     = port_power;
    port.key_layout    = LM_LAYOUT_4KEY;

    lm_ui_init(&s_ui, &port, app_defaults, S_COUNT);
    app_start(&s_ui);

    s_ready = true;
    lumen_log("[LUMEN] st7305 %dx%d scale=%d init ok",
              (int)ST7305_LANDSCAPE_WIDTH, (int)ST7305_LANDSCAPE_HEIGHT,
              (int)LUMEN_UI_SCALE);
    return 0;
}

void Lumen_Tick(void)
{
    if (!s_ready)
    {
        return;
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
