
#include "es9018k2m_reg.h"

/* Check context */
static int32_t es9018k2m_check_ctx(es9018k2m_ctx_t *ctx)
{
    if (ctx == 0)
        return -1;

    if (ctx->write_reg == 0 || ctx->read_reg == 0)
        return -1;

    return 0;
}

/* Read one register */
int32_t es9018k2m_read_reg(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t *value)
{
    if (es9018k2m_check_ctx(ctx) != 0 || value == 0)
        return -1;

    return ctx->read_reg(
        ctx->handle,
        reg,
        value,
        1);
}

/* Write one register */
int32_t es9018k2m_write_reg(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t value)
{
    if (es9018k2m_check_ctx(ctx) != 0)
        return -1;

    return ctx->write_reg(
        ctx->handle,
        reg,
        &value,
        1);
}

/* Update register bits */
int32_t es9018k2m_update_bits(
    es9018k2m_ctx_t *ctx,
    uint8_t reg,
    uint8_t mask,
    uint8_t value)
{
    uint8_t old_value;
    int32_t ret;

    ret = es9018k2m_read_reg(ctx, reg, &old_value);
    if (ret != 0)
        return ret;

    old_value &= (uint8_t)(~mask);
    old_value |= (uint8_t)(value & mask);

    return es9018k2m_write_reg(ctx, reg, old_value);
}

/* Initialize driver */
int32_t es9018k2m_init(es9018k2m_ctx_t *ctx)
{
    if (es9018k2m_check_ctx(ctx) != 0)
        return -1;

    return 0;
}

/* Software reset */
int32_t es9018k2m_reset(es9018k2m_ctx_t *ctx)
{
    uint8_t value = ES9018K2M_SYSTEM_SOFT_RESET;

    return es9018k2m_write_reg(
        ctx,
        ES9018K2M_REG_SYSTEM,
        value);
}

/* Configure I2S format */
int32_t es9018k2m_set_i2s_format(
    es9018k2m_ctx_t *ctx,
    uint8_t bit_depth,
    uint8_t format)
{
    uint8_t value;

    switch (bit_depth)
    {
        case 16:
            value = ES9018K2M_I2S_16BIT;
            break;

        case 24:
            value = ES9018K2M_I2S_24BIT;
            break;

        case 32:
            value = ES9018K2M_I2S_32BIT;
            break;

        default:
            return -1;
    }

    if (format != ES9018K2M_MODE_I2S &&
        format != ES9018K2M_MODE_LJ)
        return -1;

    value |= format;

    /*
     * Preserve AUTO_INPUT_SELECT and INPUT_SELECT.
     * Only modify I2S_LENGTH and I2S_MODE.
     */
    return es9018k2m_update_bits(
        ctx,
        ES9018K2M_REG_INPUT_CFG,
        0xF0,
        value);
}

/* Mute control */
int32_t es9018k2m_set_mute(
    es9018k2m_ctx_t *ctx,
    uint8_t enable)
{
    return es9018k2m_update_bits(
        ctx,
        ES9018K2M_REG_GENERAL,
        ES9018K2M_MUTE_ENABLE,
        enable ? ES9018K2M_MUTE_ENABLE : ES9018K2M_MUTE_DISABLE);
}

/* Set one channel volume */
int32_t es9018k2m_set_volume(
    es9018k2m_ctx_t *ctx,
    es9018k2m_channel_t channel,
    uint8_t volume)
{
    uint8_t reg;

    if (channel == ES9018K2M_CHANNEL_LEFT)
        reg = ES9018K2M_REG_VOLUME1;
    else if (channel == ES9018K2M_CHANNEL_RIGHT)
        reg = ES9018K2M_REG_VOLUME2;
    else
        return -1;

    return es9018k2m_write_reg(ctx, reg, volume);
}

/* Set stereo volume */
int32_t es9018k2m_set_volume_stereo(
    es9018k2m_ctx_t *ctx,
    uint8_t left,
    uint8_t right)
{
    int32_t ret;

    ret = es9018k2m_set_volume(
        ctx,
        ES9018K2M_CHANNEL_LEFT,
        left);

    if (ret != 0)
        return ret;

    return es9018k2m_set_volume(
        ctx,
        ES9018K2M_CHANNEL_RIGHT,
        right);
}

/* Read chip status */
int32_t es9018k2m_get_status(
    es9018k2m_ctx_t *ctx,
    uint8_t *status)
{
    return es9018k2m_read_reg(
        ctx,
        ES9018K2M_REG_CHIP_STATUS,
        status);
}

/* Read DPLL ratio */
int32_t es9018k2m_get_dpll_ratio(
    es9018k2m_ctx_t *ctx,
    uint32_t *ratio)
{
    uint8_t buf[4];
    int32_t ret;

    if (ratio == 0)
        return -1;

    if (es9018k2m_check_ctx(ctx) != 0)
        return -1;

    ret = ctx->read_reg(
        ctx->handle,
        ES9018K2M_REG_DPLL_RATIO,
        buf,
        4);

    if (ret != 0)
        return ret;

    *ratio = ((uint32_t)buf[0] << 24) |
             ((uint32_t)buf[1] << 16) |
             ((uint32_t)buf[2] << 8)  |
             ((uint32_t)buf[3]);

    return 0;
}
