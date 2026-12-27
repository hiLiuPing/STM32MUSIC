
#ifndef __ES9018K2M_APP_H
#define __ES9018K2M_APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

#include "i2c_bus.h"
#include "es9018k2m_reg.h"

/* ==================== DAC 地址 ==================== */
/* 注意：这里填写 7-bit I2C 地址，不要左移 1 位 */
#define ES9018K2M_ADDR0              0x48U
#define ES9018K2M_ADDR1              0x49U

/* ==================== DAC 寄存器 ==================== */
#define ES9018K2M_APP_REG_GENERAL    0x07U
#define ES9018K2M_APP_REG_SOFT_START 0x0EU
#define ES9018K2M_APP_REG_VOLUME1    0x0FU
#define ES9018K2M_APP_REG_VOLUME2    0x10U
#define ES9018K2M_APP_REG_SOFT_VOL   0x06U

/* ==================== 配置参数 ==================== */
#define ES9018K2M_VOLUME_MIN         0U
#define ES9018K2M_VOLUME_MAX         100U

#define ES9018K2M_SOFT_START_MIN    0U
#define ES9018K2M_SOFT_START_MAX    20U

#define ES9018K2M_DEFAULT_STEP_MS   10U

/* ==================== 状态定义 ==================== */
typedef enum
{
    ES9018K2M_APP_STATE_OFF = 0,
    ES9018K2M_APP_STATE_STARTING,
    ES9018K2M_APP_STATE_READY,
    ES9018K2M_APP_STATE_STOPPING,
    ES9018K2M_APP_STATE_ERROR

} es9018k2m_app_state_t;

/* ==================== I2S 格式 ==================== */
typedef enum
{
    ES9018K2M_APP_I2S = 0,
    ES9018K2M_APP_LJ  = 1

} es9018k2m_app_i2s_format_t;

/* ==================== RESETB 控制回调 ==================== */
/*
 * level:
 * 0 = RESETB 拉低
 * 1 = RESETB 拉高
 */
typedef void (*es9018k2m_reset_callback_t)(uint8_t level);

/* ==================== APP 配置 ==================== */
typedef struct
{
    uint8_t dev_addr;           /* 7-bit I2C 地址 */

    uint8_t i2s_bit_depth;      /* 16 / 24 / 32 */
    uint8_t i2s_format;         /* I2S / LJ */

    uint8_t startup_volume;     /* 上电目标音量 0~100 */

    uint8_t soft_start_time;    /* 0~20 */

    uint32_t mclk_hz;           /* 软件 soft-start 估算用频率；不控制 I2S MCLK 输出 */

    uint16_t volume_step_ms;    /* 音量渐变间隔 */

    es9018k2m_reset_callback_t reset_pin;

} es9018k2m_app_config_t;

/* ==================== APP 控制对象 ==================== */
typedef struct
{
    I2C_Bus_t *bus;

    es9018k2m_ctx_t reg;

    es9018k2m_app_config_t config;

    es9018k2m_app_state_t state;

    uint8_t current_volume;
    uint8_t target_volume;

    uint8_t muted;

    uint32_t last_volume_tick;

} es9018k2m_app_t;

/* ==================== 对外接口 ==================== */

/* 初始化 APP 对象 */
int32_t es9018k2m_app_init(
    es9018k2m_app_t *app,
    I2C_Bus_t *bus,
    const es9018k2m_app_config_t *config
);

/* DAC 上电启动 */
int32_t es9018k2m_app_start(es9018k2m_app_t *app);

/* DAC 关闭 */
int32_t es9018k2m_app_stop(es9018k2m_app_t *app);

/* 设置目标音量 0~100 */
int32_t es9018k2m_app_set_volume(
    es9018k2m_app_t *app,
    uint8_t volume
);

/* 设置静音 */
int32_t es9018k2m_app_set_mute(
    es9018k2m_app_t *app,
    uint8_t enable
);

/* 周期性调用，执行音量渐变 */
void es9018k2m_app_process(es9018k2m_app_t *app);

/* 获取 DAC 状态 */
es9018k2m_app_state_t es9018k2m_app_get_state(
    const es9018k2m_app_t *app
);

/* 获取当前音量 */
uint8_t es9018k2m_app_get_volume(
    const es9018k2m_app_t *app
);

/* 获取目标音量 */
uint8_t es9018k2m_app_get_target_volume(
    const es9018k2m_app_t *app
);

/* 判断 DAC 是否处于就绪状态 */
uint8_t es9018k2m_app_is_ready(
    const es9018k2m_app_t *app
);

#ifdef __cplusplus
}
#endif

#endif
