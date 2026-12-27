
#include "es9018k2m_app.h"

#include <string.h>
#include "main.h"
#include "log.h"

/* =========================================================
 * 内部错误码
 * ========================================================= */

#define APP_OK                  0
#define APP_ERROR              -1
#define APP_INVALID_PARAM      -2
#define APP_NOT_READY           -3
#define APP_I2C_ERROR          -4

/* =========================================================
 * 内部函数声明
 * ========================================================= */

static int32_t dac_bus_write(
    void *handle,
    uint8_t reg,
    const uint8_t *data,
    uint16_t len
);

static int32_t dac_bus_read(
    void *handle,
    uint8_t reg,
    uint8_t *data,
    uint16_t len
);

static int32_t dac_write_volume(
    es9018k2m_app_t *app,
    uint8_t volume
);

static int32_t dac_write_mute(
    es9018k2m_app_t *app,
    uint8_t enable
);

static int32_t dac_write_soft_start(
    es9018k2m_app_t *app,
    uint8_t enable
);

static int32_t dac_set_soft_start_time(
    es9018k2m_app_t *app,
    uint8_t time
);

static uint8_t dac_volume_to_attenuation(uint8_t volume);

static uint32_t dac_get_soft_start_time_ms(
    const es9018k2m_app_t *app
);

static int32_t dac_check_bus(es9018k2m_app_t *app);


/* =========================================================
 * I2C 总线适配层
 *
 * 这两个回调只服务于 ES9018K2M。
 * 不修改公共 I2C Bus，不影响其它传感器。
 * ========================================================= */

static int32_t dac_bus_write(
    void *handle,
    uint8_t reg,
    const uint8_t *data,
    uint16_t len
)
{
    es9018k2m_app_t *app = (es9018k2m_app_t *)handle;
    HAL_StatusTypeDef status;
    uint8_t buf[9];

    if (app == NULL || app->bus == NULL || data == NULL || len == 0U)
    {
        return APP_ERROR;
    }

    if (len > (uint16_t)(sizeof(buf) - 1U))
    {
        return APP_INVALID_PARAM;
    }

    /*
     * 与 Arduino Wire 等价的事务：一次 START 内发送 [寄存器地址, 数据...]，STOP 结束。
     * 使用 Master_Transmit 而不是 Mem_Write，避免不同 HAL/时序下存储地址阶段的行为差异。
     */
    buf[0] = reg;
    memcpy(&buf[1], data, len);

    status = I2C_Write(
                 app->bus,
                 app->reg.dev_addr,
                 buf,
                 (uint16_t)(len + 1U)
             );

    if (status != HAL_OK)
    {
        /* 偶发 NACK/总线卡死：恢复总线后重试一次，避免整条启动序列失败 */
        log_printf("[DAC] i2c write reg=0x%02X fail, recover+retry\r\n", (unsigned)reg);
        I2C_Bus_Recover(app->bus);
        HAL_Delay(2U);

        status = I2C_Write(
                     app->bus,
                     app->reg.dev_addr,
                     buf,
                     (uint16_t)(len + 1U)
                 );
    }

    if (status != HAL_OK)
    {
        /* 仍失败则回退到 HAL 寄存器写再试一次，绕过异常的总线状态 */
        log_printf("[DAC] raw write reg=0x%02X fail, try mem-write\r\n", (unsigned)reg);
        status = I2C_Mem_Write(
                     app->bus,
                     app->reg.dev_addr,
                     reg,
                     (uint8_t *)data,
                     len
                 );
    }

    if (status != HAL_OK)
        return APP_I2C_ERROR;

    return APP_OK;
}


static int32_t dac_bus_read(
    void *handle,
    uint8_t reg,
    uint8_t *data,
    uint16_t len
)
{
    es9018k2m_app_t *app = (es9018k2m_app_t *)handle;
    HAL_StatusTypeDef status;

    if (app == NULL || app->bus == NULL || data == NULL)
    {
        return APP_ERROR;
    }

    status = I2C_Mem_Read(
                 app->bus,
                 app->reg.dev_addr,
                 reg,
                 data,
                 len
             );

    if (status != HAL_OK)
    {
        log_printf("[DAC] i2c read reg=0x%02X fail, recover+retry\r\n", (unsigned)reg);
        I2C_Bus_Recover(app->bus);
        HAL_Delay(2U);

        status = I2C_Mem_Read(
                     app->bus,
                     app->reg.dev_addr,
                     reg,
                     data,
                     len
                 );
    }

    if (status != HAL_OK)
        return APP_I2C_ERROR;

    return APP_OK;
}


/* =========================================================
 * 音量转换
 *
 * APP 音量范围：
 * 0   = 最小音量
 * 100 = 最大音量
 *
 * DAC 音量寄存器：
 * 0x00 = 0dB
 * 0xFF = -127.5dB
 * 每步 0.5dB
 * ========================================================= */

static uint8_t dac_volume_to_attenuation(uint8_t volume)
{
    uint32_t steps;

    if (volume > 100U)
    {
        volume = 100U;
    }

    if (volume >= 100U)
    {
        return 0x00U;                 /* 0 dB */
    }
    if (volume == 0U)
    {
        return 0xFFU;                 /* -127.5 dB，静音 */
    }

    /*
     * DAC 音量为 0.5dB/步，线性衰减在音量较小时听感衰减过快（旧映射 60% 约
     * -51dB，几乎听不到）。改为按 dB 线性：每 1% 约 0.8dB，0% -> -80dB，
     * 100% -> 0dB。60% 约 -32dB、80% 约 -16dB，落回常用听音区间。
     */
    steps = ((uint32_t)(100U - volume) * 16U + 5U) / 10U;
    if (steps > 0xFEU)
    {
        steps = 0xFEU;
    }
    return (uint8_t)steps;
}


/* =========================================================
 * 写入左右声道音量
 * ========================================================= */

static int32_t dac_write_volume(
    es9018k2m_app_t *app,
    uint8_t volume
)
{
    uint8_t attenuation;

    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    attenuation = dac_volume_to_attenuation(volume);

    if (es9018k2m_write_reg(
            &app->reg,
            ES9018K2M_APP_REG_VOLUME1,
            attenuation
        ) != 0)
    {
        return APP_I2C_ERROR;
    }

    if (es9018k2m_write_reg(
            &app->reg,
            ES9018K2M_APP_REG_VOLUME2,
            attenuation
        ) != 0)
    {
        return APP_I2C_ERROR;
    }

    return APP_OK;
}


/* =========================================================
 * 静音控制
 *
 * REG07:
 * bit0 = Channel 1 mute
 * bit1 = Channel 2 mute
 *
 * 两个声道同时控制。
 * ========================================================= */

static int32_t dac_write_mute(
    es9018k2m_app_t *app,
    uint8_t enable
)
{
    uint8_t reg_val;

    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    /*
     * Reg0x07: bit7 保留位默认/必须为 1，bit[1:0] = 左右声道 soft mute。
     * 直接整字节写（本工程不改 filter_shape / iir_bw），避免读-改-写中一次
     * I2C 读失败就导致静音/解除静音整体失败。
     */
    reg_val = (uint8_t)(0x80U | (enable ? 0x03U : 0x00U));
    return (es9018k2m_write_reg(
                &app->reg,
                ES9018K2M_APP_REG_GENERAL,
                reg_val
            ) == 0) ? APP_OK : APP_I2C_ERROR;
}


/* =========================================================
 * Soft Start 控制
 *
 * REG0E bit7:
 * 0 = 输出渐变到 Ground
 * 1 = 正常工作模式
 * ========================================================= */

static int32_t dac_write_soft_start(
    es9018k2m_app_t *app,
    uint8_t enable
)
{
    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    return (es9018k2m_update_bits(
                &app->reg,
                ES9018K2M_APP_REG_SOFT_START,
                0x80U,
                enable ? 0x80U : 0x00U
            ) == 0) ? APP_OK : APP_I2C_ERROR;
}


/* =========================================================
 * 配置 Soft Start 时间
 *
 * REG0E bit[4:0]
 * 有效范围 0~20
 * ========================================================= */

static int32_t dac_set_soft_start_time(
    es9018k2m_app_t *app,
    uint8_t time
)
{
    if (app == NULL || time > ES9018K2M_SOFT_START_MAX)
    {
        return APP_INVALID_PARAM;
    }

    return (es9018k2m_update_bits(
                &app->reg,
                ES9018K2M_APP_REG_SOFT_START,
                0x1FU,
                time
            ) == 0) ? APP_OK : APP_I2C_ERROR;
}


/* =========================================================
 * Soft Start 等待时间计算
 *
 * Datasheet:
 * T = 4096 * 2^(soft_start_time + 1) / MCLK
 *
 * 转换成 ms。
 * ========================================================= */

static uint32_t dac_get_soft_start_time_ms(
    const es9018k2m_app_t *app
)
{
    uint64_t clocks;
    uint64_t time_ms;

    if (app == NULL || app->config.mclk_hz == 0U)
    {
        return 0U;
    }

    clocks = 4096ULL << (app->config.soft_start_time + 1U);

    time_ms = (clocks * 1000ULL +
               app->config.mclk_hz - 1U) /
              app->config.mclk_hz;

    return (uint32_t)time_ms;
}


/* =========================================================
 * 检查 I2C 总线
 * ========================================================= */

static int32_t dac_check_bus(es9018k2m_app_t *app)
{
    if (app == NULL || app->bus == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (app->bus->hi2c == NULL)
    {
        return APP_ERROR;
    }

    return APP_OK;
}


/* =========================================================
 * APP 初始化
 * ========================================================= */

int32_t es9018k2m_app_init(
    es9018k2m_app_t *app,
    I2C_Bus_t *bus,
    const es9018k2m_app_config_t *config
)
{
    if (app == NULL || bus == NULL || config == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (config->dev_addr > 0x7FU)
    {
        return APP_INVALID_PARAM;
    }

    if (config->startup_volume > 100U)
    {
        return APP_INVALID_PARAM;
    }

    if (config->soft_start_time > 20U)
    {
        return APP_INVALID_PARAM;
    }

    if (config->i2s_bit_depth != 16U &&
        config->i2s_bit_depth != 24U &&
        config->i2s_bit_depth != 32U)
    {
        return APP_INVALID_PARAM;
    }

    if (config->i2s_format != ES9018K2M_APP_I2S &&
        config->i2s_format != ES9018K2M_APP_LJ)
    {
        return APP_INVALID_PARAM;
    }

    if (bus->hi2c == NULL || bus->hi2c->Instance == NULL)
    {
        return APP_ERROR;
    }

    memset(app, 0, sizeof(es9018k2m_app_t));

    app->bus = bus;
    app->config = *config;

    if (app->config.volume_step_ms == 0U)
    {
        app->config.volume_step_ms = ES9018K2M_DEFAULT_STEP_MS;
    }

    app->state = ES9018K2M_APP_STATE_OFF;

    app->current_volume = 0U;
    app->target_volume = config->startup_volume;

    app->muted = 1U;

    /*
     * 关键：
     * handle 指向 APP 对象，回调通过 app->bus 访问共享 I2C，
     * reg.dev_addr 是寄存器驱动唯一使用的 7-bit 地址。
     */
    app->reg.handle = app;
    app->reg.dev_addr = app->config.dev_addr;

    app->reg.write_reg = dac_bus_write;
    app->reg.read_reg = dac_bus_read;

    return APP_OK;
}


/* =========================================================
 * DAC 上电启动
 * ========================================================= */

int32_t es9018k2m_app_start(es9018k2m_app_t *app)
{
    int32_t ret;
    uint32_t soft_start_ms;
    const char *step = "validate";

    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (dac_check_bus(app) != APP_OK)
    {
        return APP_ERROR;
    }

    if (app->state == ES9018K2M_APP_STATE_READY)
    {
        return APP_OK;
    }

    app->state = ES9018K2M_APP_STATE_STARTING;
    log_printf("[DAC] start addr=0x%02X I2C%u bit=%u fmt=%u\r\n",
               (unsigned)app->reg.dev_addr,
               (unsigned)(app->bus->hi2c->Instance == I2C1 ? 1U : 0U),
               (unsigned)app->config.i2s_bit_depth,
               (unsigned)app->config.i2s_format);

    /*
     * 1. 硬件复位
     */
    if (app->config.reset_pin != NULL)
    {
        app->config.reset_pin(0U);
        HAL_Delay(2U);

        app->config.reset_pin(1U);
        HAL_Delay(10U);
    }

    /*
     * 2. 检查 DAC 是否应答
     */
    step = "address-probe";
    ret = (int32_t)I2C_IsDeviceReady(
            app->bus,
            app->reg.dev_addr,
            3U,
            100U
        );
    if (ret != HAL_OK)
    {
        goto start_error;
    }

    /*
     * 3. 初始化寄存器驱动
     */
    step = "register-context";
    ret = es9018k2m_init(&app->reg);

    if (ret != 0)
    {
        goto start_error;
    }

    /*
     * 4. 读 Reg0x01 验证 I2C 读通路（默认 0x8C = 32bit I2S）
     *
     * 不再先写 Reg0x00 soft_reset：硬件复位已由 HardwareInitTask 的 DAC_RST 脉冲完成，
     * 且写软复位期间芯片可能复位 I2C 状态机，导致本次事务 NACK 使整个初始化中断。
     * 先读后写还能确认当前总线与芯片状态，便于定位是读还是写有问题。
     */
    {
        uint8_t cur_cfg = 0U;

        step = "read-reg01-check";
        if (es9018k2m_read_reg(&app->reg, ES9018K2M_REG_INPUT_CFG, &cur_cfg) != 0)
        {
            ret = APP_I2C_ERROR;
            goto start_error;
        }

        log_printf("[DAC] reg01 initial=0x%02X\r\n", (unsigned)cur_cfg);
    }

    /*
     * 5. 先静音
     */
    step = "mute-read-modify-write-reg07";
    if (dac_write_mute(app, 1U) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    app->muted = 1U;

    /*
     * 6. 配置 Soft Start 时间
     *
     * 必须先写入时间配置，
     * 否则软件等待时间和 DAC 实际渐变时间可能不一致。
     */
    step = "soft-start-time-read-modify-write-reg0e";
    if (dac_set_soft_start_time(
            app,
            app->config.soft_start_time
        ) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    /*
     * 7. 关闭 Soft Start 输出状态，
     * 让 DAC 输出渐变到 Ground。
     */
    step = "soft-start-mode-read-modify-write-reg0e";
    if (dac_write_soft_start(app, 0U) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    /*
     * 8. 配置 I2S 格式
     *
     * APP 的 i2s_format 是枚举（0=I2S, 1=LJ），需要转换成寄存器位定义：
     * I2S -> i2s_mode=2'd0 (0x00)，LJ -> i2s_mode=2'd1 (0x10)。
     */
    {
        uint8_t fmt_bits = (app->config.i2s_format == ES9018K2M_APP_LJ)
                               ? ES9018K2M_MODE_LJ
                               : ES9018K2M_MODE_I2S;

        step = "i2s-format-read-modify-write-reg01";
        ret = es9018k2m_set_i2s_format(
                  &app->reg,
                  app->config.i2s_bit_depth,
                  fmt_bits);
    }

    if (ret != 0)
    {
        goto start_error;
    }

    /*
     * 9. 配置软音量默认值
     *
     * 0x4A 保留默认配置及保留位。
     */
    step = "soft-volume-write-reg06";
    ret = es9018k2m_write_reg(
              &app->reg,
              ES9018K2M_APP_REG_SOFT_VOL,
              0x4AU
          );

    if (ret != 0)
    {
        goto start_error;
    }

    /*
     * 10. 设置初始音量为最小值
     *
     * APP 音量 0 对应 DAC 衰减值 0xFF，
     * 即约 -127.5dB。
     */
    step = "initial-volume-write-reg0f-reg10";
    if (dac_write_volume(app, 0U) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    app->current_volume = 0U;
    app->target_volume = app->config.startup_volume;

    /*
     * 11. 启用 Soft Start
     */
    step = "soft-start-enable-read-modify-write-reg0e";
    if (dac_write_soft_start(app, 1U) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    /*
     * 12. 等待 DAC 软启动时间
     */
    soft_start_ms = dac_get_soft_start_time_ms(app);

    if (soft_start_ms > 0U)
    {
        HAL_Delay(soft_start_ms);
    }

    /*
     * 13. 解除静音
     *
     * 当前音量接近 -127.5dB，
     * 后续由 app_process() 渐变到目标音量。
     */
    step = "unmute-read-modify-write-reg07";
    if (dac_write_mute(app, 0U) != APP_OK)
    {
        ret = APP_I2C_ERROR;
        goto start_error;
    }

    app->muted = 0U;

    app->last_volume_tick = HAL_GetTick();

    app->state = ES9018K2M_APP_STATE_READY;
    log_printf("[DAC] start complete addr=0x%02X soft_start_wait=%lu ms\r\n",
               (unsigned)app->reg.dev_addr,
               (unsigned long)soft_start_ms);

    return APP_OK;

start_error:
    log_printf("[DAC] start failed step=%s addr=0x%02X rc=%ld hal_state=0x%02lX hal_err=0x%08lX\r\n",
               step,
               (unsigned)app->reg.dev_addr,
               (long)ret,
               (unsigned long)HAL_I2C_GetState(app->bus->hi2c),
               (unsigned long)HAL_I2C_GetError(app->bus->hi2c));
    app->state = ES9018K2M_APP_STATE_ERROR;
    return APP_I2C_ERROR;
}


/* =========================================================
 * 设置目标音量
 * ========================================================= */

int32_t es9018k2m_app_set_volume(
    es9018k2m_app_t *app,
    uint8_t volume
)
{
    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (volume > 100U)
    {
        volume = 100U;
    }

    if (app->state != ES9018K2M_APP_STATE_READY)
    {
        return APP_NOT_READY;
    }

    app->target_volume = volume;

    return APP_OK;
}


/* =========================================================
 * 设置静音
 * ========================================================= */

int32_t es9018k2m_app_set_mute(
    es9018k2m_app_t *app,
    uint8_t enable
)
{
    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (app->state != ES9018K2M_APP_STATE_READY)
    {
        return APP_NOT_READY;
    }

    enable = enable ? 1U : 0U;

    if (dac_write_mute(app, enable) != APP_OK)
    {
        app->state = ES9018K2M_APP_STATE_ERROR;
        return APP_I2C_ERROR;
    }

    app->muted = enable;

    return APP_OK;
}


/* =========================================================
 * 音量渐变处理
 *
 * 需要在任务中周期性调用。
 * 不要在中断中调用。
 * ========================================================= */

void es9018k2m_app_process(es9018k2m_app_t *app)
{
    uint32_t now;

    if (app == NULL)
    {
        return;
    }

    if (app->state != ES9018K2M_APP_STATE_READY)
    {
        return;
    }

    now = HAL_GetTick();

    if ((uint32_t)(now - app->last_volume_tick) <
        app->config.volume_step_ms)
    {
        return;
    }

    app->last_volume_tick = now;

    if (app->current_volume == app->target_volume)
    {
        return;
    }

    /*
     * 每次只改变 1 个百分比。
     */
    if (app->current_volume < app->target_volume)
    {
        app->current_volume++;
    }
    else
    {
        app->current_volume--;
    }

    /*
     * 更新左右声道。
     */
    if (dac_write_volume(app, app->current_volume) != APP_OK)
    {
        app->state = ES9018K2M_APP_STATE_ERROR;
    }
}


/* =========================================================
 * DAC 关闭
 * ========================================================= */

int32_t es9018k2m_app_stop(es9018k2m_app_t *app)
{
    uint32_t soft_start_ms;

    if (app == NULL)
    {
        return APP_INVALID_PARAM;
    }

    if (app->state == ES9018K2M_APP_STATE_OFF)
    {
        return APP_OK;
    }

    if (app->state == ES9018K2M_APP_STATE_ERROR)
    {
        /*
         * 错误状态下仍尝试拉低 RESETB。
         */
        if (app->config.reset_pin != NULL)
        {
            app->config.reset_pin(0U);
        }

        app->state = ES9018K2M_APP_STATE_OFF;
        return APP_OK;
    }

    app->state = ES9018K2M_APP_STATE_STOPPING;

    /*
     * 1. 先静音左右声道
     */
    if (dac_write_mute(app, 1U) != APP_OK)
    {
        app->state = ES9018K2M_APP_STATE_ERROR;
        return APP_I2C_ERROR;
    }

    app->muted = 1U;

    /*
     * 2. Soft Start 设置为 Ground 模式
     *
     * DAC 输出渐变到地。
     */
    if (dac_write_soft_start(app, 0U) != APP_OK)
    {
        app->state = ES9018K2M_APP_STATE_ERROR;
        return APP_I2C_ERROR;
    }

    /*
     * 3. 等待输出渐变完成
     */
    soft_start_ms = dac_get_soft_start_time_ms(app);

    if (soft_start_ms > 0U)
    {
        HAL_Delay(soft_start_ms);
    }

    /*
     * 4. 硬件复位
     *
     * RESETB 为低电平有效。
     */
    if (app->config.reset_pin != NULL)
    {
        app->config.reset_pin(0U);
        HAL_Delay(2U);
    }

    app->current_volume = 0U;
    app->target_volume = 0U;

    app->state = ES9018K2M_APP_STATE_OFF;

    return APP_OK;
}


/* =========================================================
 * 获取 DAC 状态
 * ========================================================= */

es9018k2m_app_state_t es9018k2m_app_get_state(
    const es9018k2m_app_t *app
)
{
    if (app == NULL)
    {
        return ES9018K2M_APP_STATE_ERROR;
    }

    return app->state;
}


/* =========================================================
 * 获取当前音量
 * ========================================================= */

uint8_t es9018k2m_app_get_volume(
    const es9018k2m_app_t *app
)
{
    if (app == NULL)
    {
        return 0U;
    }

    return app->current_volume;
}


/* =========================================================
 * 获取目标音量
 * ========================================================= */

uint8_t es9018k2m_app_get_target_volume(
    const es9018k2m_app_t *app
)
{
    if (app == NULL)
    {
        return 0U;
    }

    return app->target_volume;
}


/* =========================================================
 * 判断 DAC 是否就绪
 * ========================================================= */

uint8_t es9018k2m_app_is_ready(
    const es9018k2m_app_t *app
)
{
    if (app == NULL)
    {
        return 0U;
    }

    return (app->state == ES9018K2M_APP_STATE_READY) ? 1U : 0U;
}
