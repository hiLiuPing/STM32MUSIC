#include "dac_app.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "main.h"
#include "log.h"
#include "i2c_bus.h"

/*
 * 音频输出通道控制（ES9018K2M + 耳放）：
 *   - 音量走软件数字增益，DAC 保持 0dB；上电时一次性 best-effort I2C 寄存器配置
 *     （见 dac_config_registers_once），失败自动回退纯 GPIO 播放路径；
 *   - 静音策略：I2C 配置成功时，静音先写 DAC 寄存器软静音（0x07[1:0]，带斜坡），
 *     延时等斜坡结束后再拉低 HPEN；解除静音先写回未静音值再拉高 HPEN。
 *     I2C 写失败自动回退为直接切 HPEN（历史纯 GPIO 行为）；
 *   - SYS_CTRL   (PE0)  蓝牙模块开关：低=关闭蓝牙
 *   - DAC_CHOOSE (PE14) DAC 输入通道：低=MP3 软解 I2S，高=蓝牙
 *   - DAC_EN     (PE15) DAC 输出开关：低=工作（有数据输出），高=无输出
 *   - DAC_RST    (PD4)  DAC 硬件复位：低有效，工作时为高
 *   - HPEN       (PD3)  耳放静音/使能：高=有声音，低=静音
 */

/* ES9018K2M I2C 地址与寄存器（datasheet v3.7 默认值见注释） */
#define DAC_I2C_ADDR            0x48U
#define DAC_REG_INPUT_CFG       0x01U   /* 默认 0x8C：32bit I2S + 自动输入选择 */
#define DAC_VAL_INPUT_CFG       0x8CU
#define DAC_REG_GENERAL         0x07U   /* 默认 0x80：fast rolloff、IIR 1.0757fs、未静音 */
#define DAC_VAL_GENERAL         0x80U
#define DAC_REG_SOFT_START      0x0EU   /* 默认 0x8A */
#define DAC_VAL_SOFT_START      0xEAU   /* [7]=1 soft_start, [6]=1 soft_start_on_lock,
                                         * [5]=1 mute_on_lock, [4:0]=10 soft_start_time */
#define DAC_REG_VOL_L           0x0FU   /* 默认 0x00 = 0dB */
#define DAC_REG_VOL_R           0x10U
#define DAC_REG_CHIP_STATUS     0x40U   /* 只读：bit0=DPLL lock_status（读清 GPIO 中断） */
#define DAC_CHIP_STATUS_LOCK    0x01U   /* 1=DPLL 已锁定到输入信号 */

extern I2C_Bus_t i2c_bus_1;

/* 软静音：0x07[1:0] 左右声道软静音（带斜坡），基值来自上电配置 */
#define DAC_REG07_SOFT_MUTE_MASK    0x03U
/* 软静音写入后等斜坡把输出拉到零再切 HPEN 的延时（AudioTask 上下文，非热路径）。
 * 0x06=0x4A 时 vol_rate=2，满幅软静音斜坡约 46ms，这里留 60ms 余量，
 * 确保拉低 HPEN / 停 I2S 时 DAC 输出已经归零，不产生 POP。 */
#define DAC_SOFT_MUTE_RAMP_MS       60U

static bool s_pins_ready = false;
static bool s_source_bt = false;
static uint8_t s_volume = 20U;
static bool s_muted = true;
/* 启动期寄存器配置成功后，运行期才允许走软静音 I2C 路径 */
static bool s_dac_i2c_ok = false;
static uint8_t s_reg07_shadow = DAC_VAL_GENERAL;
static bool s_soft_muted_reg = false;   /* DAC 寄存器当前处于软静音 */

static bool dac_reg_write(uint8_t reg, uint8_t value);
static bool dac_reg_read(uint8_t reg, uint8_t *value);

static void dac_set_hpen(bool enable)
{
    uint32_t rd;

    HAL_GPIO_WritePin(HPEN_GPIO_Port, HPEN_Pin,
                      enable ? GPIO_PIN_SET : GPIO_PIN_RESET);
    rd = (HAL_GPIO_ReadPin(HPEN_GPIO_Port, HPEN_Pin) == GPIO_PIN_SET) ? 1U : 0U;
    s_muted = !enable;
    audio_log_printf("[DAC] HPEN=%u rd=%u mute=%u\r\n",
               enable ? 1U : 0U, (unsigned)rd, s_muted ? 1U : 0U);
}

/*
 * 应用静音/解除静音（仅 MP3 软解通道，任务上下文调用）：
 *   - 静音：先写 DAC 软静音（0x07[1:0]，带斜坡），延时等斜坡结束再拉低 HPEN；
 *   - 解除：先写回未静音值，再拉高 HPEN（DPLL 未锁定时 0x0E 的 mute_on_lock
 *     会强制静音，且 soft_start_on_lock 带斜坡，所以先写寄存器不会出爆音）；
 *   - I2C 未配置成功或写失败：回退为直接切 HPEN（纯 GPIO 行为），保证静音动作
 *     本身不失败。软静音解除失败时 HPEN 仍拉高，下次静音状态变化时自动重试。
 */
static void dac_apply_mute(bool mute)
{
    if (!s_dac_i2c_ok)
    {
        dac_set_hpen(!mute);
        return;
    }

    if (mute)
    {
        if (!s_soft_muted_reg)
        {
            if (dac_reg_write(DAC_REG_GENERAL,
                              (uint8_t)(s_reg07_shadow | DAC_REG07_SOFT_MUTE_MASK)))
            {
                s_soft_muted_reg = true;
                audio_log_printf("[DAC] soft mute on\r\n");
                /* 等软静音斜坡把输出拉到零再切耳放，避免 POP */
                vTaskDelay(pdMS_TO_TICKS(DAC_SOFT_MUTE_RAMP_MS));
            }
            else
            {
                audio_log_printf("[DAC] soft mute write fail, fallback hpen\r\n");
            }
        }
        dac_set_hpen(false);
    }
    else
    {
        if (s_soft_muted_reg)
        {
            if (dac_reg_write(DAC_REG_GENERAL, s_reg07_shadow))
            {
                s_soft_muted_reg = false;
                audio_log_printf("[DAC] soft mute off\r\n");
            }
            else
            {
                audio_log_printf("[DAC] soft mute off fail, will retry\r\n");
            }
        }
        dac_set_hpen(true);
    }
}

/* 单字节寄存器写：失败时恢复一次总线后重试一次，避免偶发 NACK 影响启动 */
static bool dac_reg_write(uint8_t reg, uint8_t value)
{
    uint8_t buf[2];
    HAL_StatusTypeDef st;

    buf[0] = reg;
    buf[1] = value;
    st = I2C_Write(&i2c_bus_1, DAC_I2C_ADDR, buf, 2U);
    if (st != HAL_OK)
    {
        I2C_Bus_Recover(&i2c_bus_1);
        st = I2C_Write(&i2c_bus_1, DAC_I2C_ADDR, buf, 2U);
    }
    return (st == HAL_OK);
}

static bool dac_reg_read(uint8_t reg, uint8_t *value)
{
    HAL_StatusTypeDef st;

    st = I2C_Mem_Read(&i2c_bus_1, DAC_I2C_ADDR, reg, value, 1U);
    if (st != HAL_OK)
    {
        I2C_Bus_Recover(&i2c_bus_1);
        st = I2C_Mem_Read(&i2c_bus_1, DAC_I2C_ADDR, reg, value, 1U);
    }
    return (st == HAL_OK);
}

/*
 * 上电一次性 ES9018K2M 寄存器配置（best-effort，失败自动回退到上电默认值）：
 *   - 0x01 = 0x8C：32bit I2S + 自动输入选择（与上电默认一致，防止被意外改写过）
 *   - 0x07 = 0x80：fast rolloff 线性相位 + IIR 1.0757fs + 解除左右声道软静音
 *   - 0x0E = 0xEA：bit6 soft_start_on_lock=1、bit5 mute_on_lock=1
 *                  —— DPLL 未锁定/失锁（切歌停时钟、换采样率重配 PLLI2S、暂停）时
 *                  强制输出拉低/软静音，消除时钟中断瞬间的杂音和爆音
 *   - 0x0F/0x10 = 0x00：DAC 硬件音量保持 0dB，音量只由软件数字增益控制，避免二次衰减
 * 其余寄存器保持默认：0x06=0x4A（de-emphasis 旁路、vol_rate=2）、0x0C=0x5A（DPLL BW=5）、
 * 0x0D=0x40（THD 补偿旁路）、0x11-0x14=0x7FFFFFFF（master trim 0dB）。
 * 仅在启动阶段调用一次；运行期只有暂停/切歌/关机的静音热路径会写软静音
 * （dac_apply_mute），解码/播放数据流不访问 I2C。
 */
static void dac_config_registers_once(void)
{
    static bool s_tried = false;
    uint8_t v01, v07, v0e, v0f, v10;
    uint8_t old01;

    if (s_tried)
    {
        return;
    }
    s_tried = true;

    /* 先读一次作为总线可用性探测；失败直接跳过，不影响 GPIO 播放 */
    if (!dac_reg_read(DAC_REG_INPUT_CFG, &old01))
    {
        log_printf("[DAC] es9018 i2c probe fail, keep default registers\r\n");
        return;
    }

    if (!dac_reg_write(DAC_REG_INPUT_CFG, DAC_VAL_INPUT_CFG) ||
        !dac_reg_write(DAC_REG_GENERAL, DAC_VAL_GENERAL) ||
        !dac_reg_write(DAC_REG_SOFT_START, DAC_VAL_SOFT_START) ||
        !dac_reg_write(DAC_REG_VOL_L, 0x00U) ||
        !dac_reg_write(DAC_REG_VOL_R, 0x00U))
    {
        log_printf("[DAC] es9018 i2c write fail, keep default registers\r\n");
        return;
    }
    /* 寄存器写入成功，运行期软静音路径可用（读回失败只影响日志校验） */
    s_dac_i2c_ok = true;
    s_reg07_shadow = DAC_VAL_GENERAL;
    (void)HAL_Delay(2U);

    if (!dac_reg_read(DAC_REG_INPUT_CFG, &v01) ||
        !dac_reg_read(DAC_REG_GENERAL, &v07) ||
        !dac_reg_read(DAC_REG_SOFT_START, &v0e) ||
        !dac_reg_read(DAC_REG_VOL_L, &v0f) ||
        !dac_reg_read(DAC_REG_VOL_R, &v10))
    {
        log_printf("[DAC] es9018 i2c readback fail\r\n");
        return;
    }

    /* 启动期日志用 log_printf 输出到串口，便于实机确认 I2C 稳定性 */
    log_printf("[DAC] es9018 regs 01=%02X->%02X 07=%02X 0E=%02X 0F=%02X 10=%02X\r\n",
               (unsigned)old01, (unsigned)v01, (unsigned)v07,
               (unsigned)v0e, (unsigned)v0f, (unsigned)v10);
}

void DAC_App_LogPins(void)
{
    audio_log_printf("[DAC] pins SYS=%u CHS=%u EN=%u RST=%u HP=%u\r\n",
               (unsigned)HAL_GPIO_ReadPin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin),
               (unsigned)HAL_GPIO_ReadPin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin),
               (unsigned)HAL_GPIO_ReadPin(DAC_EN_GPIO_Port, DAC_EN_Pin),
               (unsigned)HAL_GPIO_ReadPin(DAC_RST_GPIO_Port, DAC_RST_Pin),
               (unsigned)HAL_GPIO_ReadPin(HPEN_GPIO_Port, HPEN_Pin));
}

int DAC_App_Init(void)
{
    /* 选择并打开 MP3 软解通道：关蓝牙、选 MP3、打开 DAC 输出、释放复位 */
    HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DAC_EN_GPIO_Port, DAC_EN_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(DAC_RST_GPIO_Port, DAC_RST_Pin, GPIO_PIN_SET);

    /* 耳放先静音，等 I2S DMA 真正启动后由 AudioTask 拉高 HPEN */
    s_source_bt = false;
    s_muted = true;
    dac_set_hpen(false);

    /* 一次性 DAC 寄存器优化（抗切歌/断流爆音；失败自动回退上电默认值） */
    dac_config_registers_once();

    s_pins_ready = true;
    DAC_App_LogPins();
    return 0;
}

/*
 * 切换 DAC 输入通道：
 *   bluetooth=false（内部 MP3 软解）：先软静音（写寄存器 + 拉低 HPEN），再
 *       SYS_CTRL=0 关蓝牙、DAC_CHOOSE=0 选 MP3、DAC_EN=0、DAC_RST=1；
 *       等 I2S DMA 启动后再由 AudioTask 解除静音。
 *   bluetooth=true（外部蓝牙输入）：SYS_CTRL=1 打开蓝牙模块、DAC_CHOOSE=1 选蓝牙、
 *       DAC_EN=0、DAC_RST=1；必须先解除 MP3 停止/暂停时写入的 DAC 寄存器软静音，
 *       再拉高 HPEN，否则蓝牙直通信号仍被软静音挡住导致无声。
 */
int DAC_App_SetSource(bool bluetooth)
{
    if (bluetooth)
    {
        HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_SET);
        HAL_GPIO_WritePin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin, GPIO_PIN_SET);
        HAL_GPIO_WritePin(DAC_EN_GPIO_Port, DAC_EN_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_RST_GPIO_Port, DAC_RST_Pin, GPIO_PIN_SET);
        s_source_bt = true;
        /* 蓝牙通道下 DAC 直通蓝牙 I2S：解除寄存器软静音并打开耳放 */
        dac_apply_mute(false);
    }
    else
    {
        /* 先软静音并拉低耳放，再切回内部 MP3 通道，避免通道切换瞬间 POP */
        dac_apply_mute(true);
        HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_EN_GPIO_Port, DAC_EN_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_RST_GPIO_Port, DAC_RST_Pin, GPIO_PIN_SET);
        s_source_bt = false;
    }

    s_pins_ready = true;
    DAC_App_LogPins();
    return 0;
}

void DAC_App_SetVolume(uint8_t volume)
{
    if (volume > 100U)
    {
        volume = 100U;
    }
    s_volume = volume;
}

uint8_t DAC_App_GetVolume(void)
{
    return s_volume;
}

int DAC_App_SetMute(bool mute)
{
    if (!s_pins_ready)
    {
        audio_log_printf("[DAC] setmute fail: pins not ready\r\n");
        return -1;
    }
    /* 蓝牙通道下耳放必须保持使能：AudioTask 处理停止/切歌时的静音请求直接忽略，
     * 否则会把 HPEN 拉低导致蓝牙音乐无声。 */
    if (s_source_bt)
    {
        return 0;
    }
    if (mute == s_muted)
    {
        audio_log_printf("[DAC] mute=%u unchanged\r\n", mute ? 1U : 0U);
        return 0;
    }
    dac_apply_mute(mute);
    return 0;
}

void DAC_App_Process(void)
{
    /* 软件音量在解码打包时即时生效，无需周期处理 */
}

/*
 * 等待 ES9018K2M DPLL 锁定（轮询寄存器 0x40[0] lock_status）。
 * I2S 刚启动时 DPLL 尚未锁定时，0x0E 的 soft_start_on_lock 会把 DAC 输出强制拉低；
 * 若此时就解除软静音/拉高 HPEN，锁定瞬间输出从强制低电平恢复会产生轻微“哒”声。
 * 先等锁定再解除静音，使切歌/起播路径与暂停恢复的解除时序一致。
 * I2C 不可用（回退默认寄存器）时无法查询锁定状态，退化为一小段固定延时后返回 false。
 */
bool DAC_App_WaitLock(uint32_t timeout_ms)
{
    uint32_t start;
    uint32_t waited;
    uint8_t st = 0U;

    if (!s_dac_i2c_ok)
    {
        vTaskDelay(pdMS_TO_TICKS(15U));
        return false;
    }

    start = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    for (;;)
    {
        if (dac_reg_read(DAC_REG_CHIP_STATUS, &st) && ((st & DAC_CHIP_STATUS_LOCK) != 0U))
        {
            waited = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) - start;
            audio_log_printf("[DAC] dpll lock %lu ms st=%02X\r\n",
                             (unsigned long)waited, (unsigned)st);
            return true;
        }
        waited = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) - start;
        if (waited >= timeout_ms)
        {
            audio_log_printf("[DAC] dpll lock timeout %lu ms st=%02X\r\n",
                             (unsigned long)waited, (unsigned)st);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}

bool DAC_App_IsReady(void)
{
    return s_pins_ready;
}

int DAC_App_Suspend(void)
{
    /* 关机/挂起同样先软静音再切 HPEN，消除关机时的 POP */
    dac_apply_mute(true);
    return 0;
}

int DAC_App_Resume(void)
{
    return 0;
}
