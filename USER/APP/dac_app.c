#include "dac_app.h"

#include <string.h>

#include "main.h"
#include "log.h"

/*
 * 音频输出通道控制（ES9018K2M + 耳放），只用 GPIO，不再通过 I2C 配置 DAC：
 *   - SYS_CTRL   (PE0)  蓝牙模块开关：低=关闭蓝牙
 *   - DAC_CHOOSE (PE14) DAC 输入通道：低=MP3 软解 I2S，高=蓝牙
 *   - DAC_EN     (PE15) DAC 输出开关：低=工作（有数据输出），高=无输出
 *   - DAC_RST    (PD4)  DAC 硬件复位：低有效，工作时为高
 *   - HPEN       (PD3)  耳放静音/使能：高=有声音，低=静音
 *
 * 项目固定走 MP3 软解通道，DAC 上电默认就是 0dB 最大音量、32bit I2S 格式，
 * 运行期不再写 DAC 寄存器：
 *   - 静音/解除静音 -> HPEN 引脚（拉低即无声，避免依赖 I2C 与 DAC 内部状态机）
 *   - 音量调节      -> AudioTask 解码打包阶段做软件数字增益（见 user_AudioTask.c）
 */

static bool s_pins_ready = false;
static bool s_source_bt = false;
static uint8_t s_volume = 20U;
static bool s_muted = true;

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

    s_pins_ready = true;
    DAC_App_LogPins();
    return 0;
}

/*
 * 切换 DAC 输入通道：
 *   bluetooth=false（内部 MP3 软解）：SYS_CTRL=0 关蓝牙、DAC_CHOOSE=0 选 MP3、
 *       DAC_EN=0 输出开、DAC_RST=1，HPEN 先拉低静音，等 I2S DMA 启动后再解除。
 *   bluetooth=true（外部蓝牙输入）：SYS_CTRL=1 打开蓝牙模块、DAC_CHOOSE=1 选蓝牙、
 *       DAC_EN=0、DAC_RST=1，蓝牙信号经 DAC 直通耳放，HPEN 拉高出声。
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
        dac_set_hpen(true);
    }
    else
    {
        HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_EN_GPIO_Port, DAC_EN_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(DAC_RST_GPIO_Port, DAC_RST_Pin, GPIO_PIN_SET);
        s_source_bt = false;
        dac_set_hpen(false);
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
    dac_set_hpen(!mute);
    return 0;
}

void DAC_App_Process(void)
{
    /* 软件音量在解码打包时即时生效，无需周期处理 */
}

bool DAC_App_IsReady(void)
{
    return s_pins_ready;
}

int DAC_App_Suspend(void)
{
    dac_set_hpen(false);
    return 0;
}

int DAC_App_Resume(void)
{
    return 0;
}
