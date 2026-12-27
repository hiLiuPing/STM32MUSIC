#ifndef __ES9018K2M_REG_H
#define __ES9018K2M_REG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* ==================== 寄存器地址 ==================== */
#define ES9018K2M_REG_SYSTEM            0x00U
#define ES9018K2M_REG_INPUT_CFG         0x01U
#define ES9018K2M_REG_GENERAL           0x07U
#define ES9018K2M_REG_VOLUME1           0x0FU
#define ES9018K2M_REG_VOLUME2           0x10U
/* Register #40(0x40)=CHIP STATUS，Register #42(0x42)=DPLL RATIO（Not 0x5A/0x70） */
#define ES9018K2M_REG_CHIP_STATUS       0x40U
#define ES9018K2M_REG_DPLL_RATIO        0x42U

/* ==================== 位定义 ==================== */
#define ES9018K2M_SYSTEM_SOFT_RESET     0x01U
#define ES9018K2M_MUTE_ENABLE           0x03U
#define ES9018K2M_MUTE_DISABLE          0x00U

/* I2S 字长与格式（写入 INPUT_CFG 高半字节，掩码 0xF0）
 * Register #1 位定义（datasheet）:
 *   [7:6] i2s_length: 2'd0=16bit, 2'd1=24bit, 2'd2/2'd3=32bit
 *   [5:4] i2s_mode  : 2'd0=I2S, 2'd1=LJ（2'd2=I2S, 2'd3=LJ）
 *   [3:0] auto_input_select / input_select 保持不变（默认 0x0C，I2S 输入）
 * 注意：32bit 对应 0x80，不是 0x60（0x60 实际是 24bit + mode=2'b10）。 */
#define ES9018K2M_I2S_16BIT             0x00U
#define ES9018K2M_I2S_24BIT             0x40U
#define ES9018K2M_I2S_32BIT             0x80U
#define ES9018K2M_MODE_I2S              0x00U
#define ES9018K2M_MODE_LJ               0x10U

/* ==================== 声道 ==================== */
typedef enum
{
    ES9018K2M_CHANNEL_LEFT = 0,
    ES9018K2M_CHANNEL_RIGHT
} es9018k2m_channel_t;

/* ==================== 驱动上下文 ==================== */
typedef struct
{
    void *handle;
    uint8_t dev_addr;

    int32_t (*write_reg)(
        void *handle,
        uint8_t reg,
        const uint8_t *data,
        uint16_t len
    );

    int32_t (*read_reg)(
        void *handle,
        uint8_t reg,
        uint8_t *data,
        uint16_t len
    );
} es9018k2m_ctx_t;

/* ==================== 寄存器层接口 ==================== */
int32_t es9018k2m_read_reg(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t *value
);

int32_t es9018k2m_write_reg(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t value
);

int32_t es9018k2m_update_bits(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t mask,
    uint8_t value
);

int32_t es9018k2m_init(es9018k2m_ctx_t *ctx);
int32_t es9018k2m_reset(es9018k2m_ctx_t *ctx);
int32_t es9018k2m_set_i2s_format(
    es9018k2m_ctx_t *ctx,
    uint8_t bit_depth,
    uint8_t format
);
int32_t es9018k2m_set_mute(
    es9018k2m_ctx_t *ctx,
    uint8_t enable
);
int32_t es9018k2m_set_volume(
    es9018k2m_ctx_t *ctx,
    es9018k2m_channel_t channel,
    uint8_t volume
);
int32_t es9018k2m_set_volume_stereo(
    es9018k2m_ctx_t *ctx,
    uint8_t left,
    uint8_t right
);
int32_t es9018k2m_get_status(
    es9018k2m_ctx_t *ctx,
    uint8_t *status
);
int32_t es9018k2m_get_dpll_ratio(
    es9018k2m_ctx_t *ctx,
    uint32_t *ratio
);

#ifdef __cplusplus
}
#endif

#endif /* __ES9018K2M_REG_H */
