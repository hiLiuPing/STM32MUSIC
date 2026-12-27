#include "dac_app.h"

#include <string.h>

#include "main.h"
#include "i2c.h"
#include "log.h"
#include "i2c_bus.h"
#include "es9018k2m_app.h"
#include "sensors_app.h"

static es9018k2m_app_t s_dac;
static bool s_inited = false;
static bool s_ready = false;
static uint8_t s_volume = 60U;

#define DAC_INIT_ATTEMPTS   3U
#define DAC_INIT_RETRY_MS   20U

/*
 * 单次初始化尝试：探测地址 -> 创建上下文 -> 启动 DAC 写寄存器序列 -> 回读 Reg0x01 校验。
 * 失败时保证 s_inited/s_ready 均为 false，便于上层重试。
 */
static int dac_app_attempt(void)
{
    es9018k2m_app_config_t cfg;
    int32_t rc;
    HAL_StatusTypeDef probe;
    uint8_t selected_addr;

    /*
     * ES9018K2M 的地址脚可能配置为 0x48 或 0x49。
     * 先探测 0x48，不应答再探测 0x49，避免地址脚实际为 0x49 时被误判为失败。
     */
    probe = I2C_IsDeviceReady(&i2c_bus_1, ES9018K2M_ADDR0, 3U, 100U);
    if (probe == HAL_OK)
    {
        selected_addr = ES9018K2M_ADDR0;
    }
    else
    {
        probe = I2C_IsDeviceReady(&i2c_bus_1, ES9018K2M_ADDR1, 3U, 100U);
        if (probe == HAL_OK)
        {
            selected_addr = ES9018K2M_ADDR1;
        }
        else
        {
            log_printf("[DAC] ES9018K2M no ACK at 0x48/0x49, hal=%u err=0x%08lX\r\n",
                       (unsigned)probe,
                       (unsigned long)HAL_I2C_GetError(&hi2c1));
            return -2;
        }
    }

    log_printf("[DAC] ES9018K2M ACK at 7bit addr=0x%02X on I2C1\r\n",
               (unsigned)selected_addr);

    memset(&cfg, 0, sizeof(cfg));
    cfg.dev_addr = selected_addr;
    cfg.i2s_bit_depth = 32U;          /* 与 I2S2 32bit 帧一致：Reg1 i2s_length=2'd2 -> 0x80 */
    cfg.i2s_format = (uint8_t)ES9018K2M_APP_I2S;
    cfg.startup_volume = s_volume;
    cfg.soft_start_time = 2U;
    cfg.mclk_hz = 12288000U;          /* ES9018K2M 软件 soft-start 估算值；实际 XI 为板载外部时钟，I2S2 不输出 MCK */
    cfg.volume_step_ms = 10U;
    cfg.reset_pin = NULL;             /* 上电复位时序由 HardwareInitTask 完成 */

    rc = es9018k2m_app_init(&s_dac, &i2c_bus_1, &cfg);
    if (rc != 0)
    {
        log_printf("[DAC] app init failed rc=%ld\r\n", (long)rc);
        return -1;
    }

    s_inited = true;
    rc = es9018k2m_app_start(&s_dac);
    if (rc != 0)
    {
        s_inited = false;
        s_ready = false;
        log_printf("[DAC] es9018k2m start failed rc=%ld (playback continues muted)\r\n", (long)rc);
        return -2;
    }

    s_ready = true;
    {
        uint8_t in_cfg = 0U;

        if (es9018k2m_read_reg(&s_dac.reg, ES9018K2M_REG_INPUT_CFG, &in_cfg) == 0)
        {
            /* 期望 0x8C = 32bit(10) + I2S(00) + auto_input_select(11) + input_select(00) */
            log_printf("[DAC] es9018k2m ready, vol=%u, reg01=0x%02X (expect 0x8C)\r\n",
                       (unsigned)s_volume, (unsigned)in_cfg);
        }
        else
        {
            log_printf("[DAC] es9018k2m ready, vol=%u (reg01 read fail)\r\n",
                       (unsigned)s_volume);
        }
    }
    return 0;
}

int DAC_App_Init(void)
{
    uint32_t attempt;

    if (s_ready)
    {
        return 0;
    }

    s_inited = false;

    for (attempt = 1U; attempt <= DAC_INIT_ATTEMPTS; attempt++)
    {
        if (dac_app_attempt() == 0)
        {
            return 0;
        }

        s_inited = false;
        s_ready = false;

        if (attempt < DAC_INIT_ATTEMPTS)
        {
            log_printf("[DAC] init retry %lu/%lu (bus recover)\r\n",
                       (unsigned long)attempt,
                       (unsigned long)(DAC_INIT_ATTEMPTS - 1U));
            I2C_Bus_Recover(&i2c_bus_1);
            HAL_Delay(DAC_INIT_RETRY_MS);
        }
    }

    log_printf("[DAC] es9018k2m init failed after %u attempts\r\n",
               (unsigned)DAC_INIT_ATTEMPTS);
    return -2;
}

void DAC_App_SetVolume(uint8_t volume)
{
    if (volume > 100U)
    {
        volume = 100U;
    }
    s_volume = volume;
    if (s_ready)
    {
        (void)es9018k2m_app_set_volume(&s_dac, volume);
    }
}

uint8_t DAC_App_GetVolume(void)
{
    return s_volume;
}

void DAC_App_SetMute(bool mute)
{
    if (s_ready)
    {
        (void)es9018k2m_app_set_mute(&s_dac, mute ? 1U : 0U);
    }
}

void DAC_App_Process(void)
{
    if (s_ready)
    {
        es9018k2m_app_process(&s_dac);
    }
}

bool DAC_App_IsReady(void)
{
    return s_ready;
}

int DAC_App_Suspend(void)
{
    if (s_ready)
    {
        (void)es9018k2m_app_stop(&s_dac);
        s_ready = false;
    }
    return 0;
}

int DAC_App_Resume(void)
{
    if (s_ready)
    {
        return 0;
    }

    if (s_inited)
    {
        if (es9018k2m_app_start(&s_dac) == 0)
        {
            (void)es9018k2m_app_set_volume(&s_dac, s_volume);
            s_ready = true;
            return 0;
        }
        s_inited = false;
    }

    return (DAC_App_Init() == 0) ? 0 : -1;
}
