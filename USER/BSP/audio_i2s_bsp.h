#ifndef __AUDIO_I2S_BSP_H__
#define __AUDIO_I2S_BSP_H__

/*
 * I2S2 + DMA1 音频输出 BSP（STM32F407VET6 + ES9018K2M）。
 *
 * 硬件：SPI2/I2S2 Master TX，32bit Philips 标准（I2S 先发 MSB），
 *       三线 I2S：PC3=I2S2_SD，PB10=I2S2_CK，PB12=I2S2_WS；
 *       DAC(ES9018K2M) 的 XI/MCLK 由板上独立晶振提供，不输出 MCK（PC6 不驱动）；
 *       DMA1 Stream4 Channel0（SPI2_TX）循环搬运到 SPI2->DR。
 *
 * 数据布局：
 *  - STM32F4 的 I2S 数据寄存器只有 16bit，32bit 帧每个采样必须写两次 SPI_DR：
 *    先写 MSB 半字、再写 LSB 半字，DMA 数据宽度为 HALFWORD。
 *  - 一个立体声采样帧占 4 个半字：[L_MSB, L_LSB, R_MSB, R_LSB]。
 *  - 解码出的 16bit 样本左移 16 位放进 32bit 帧（并叠加 32bit 精度数字增益）。
 *  - 半区 1024 个立体声帧 = 4096 半字 = 8192 字节，两半区共 16KB，放 SRAM1(.bss)。
 *    44.1kHz 下半区 23.2ms、整缓冲 46.4ms（原 576 帧/半区仅 13ms/半区、26ms 总缓冲，
 *    解码+EQ+FFT 或 SD 读抖动稍大就会欠流；本次扩大到 1024 帧使单次补数时限提高约 78%）。
 *
 * DMA 句柄直接复用 CubeMX 在 i2s.c 中定义的 hdma_spi2_tx：
 *  - stm32f4xx_it.c 的 DMA1_Stream4_IRQHandler 已派发到 &hdma_spi2_tx；
 *  - 本文件不再定义 DMA1_Stream4_IRQHandler，避免重复符号。
 */

#include <stdint.h>
#include <stdbool.h>

#define AUDIO_BSP_SAMPLES_PER_CH        1024U   /* 每个 DMA 半区的每声道采样数 */
#define AUDIO_BSP_HALFWORDS_PER_SAMPLE  4U      /* 32bit L/R：L_MSB,L_LSB,R_MSB,R_LSB */
#define AUDIO_BSP_HALFWORDS_PER_HALF    (AUDIO_BSP_SAMPLES_PER_CH * AUDIO_BSP_HALFWORDS_PER_SAMPLE)

/* 仅供台架验证使用：0=正常 MP3 路径，1..4=测试音频模式（由调用方显式启用）。 */
#define AUDIO_BSP_TEST_PATTERN_DISABLED 0U
#define AUDIO_BSP_TEST_PATTERN_SINE_L   1U
#define AUDIO_BSP_TEST_PATTERN_SINE_LR  2U
#define AUDIO_BSP_TEST_PATTERN_EDGES    3U
#define AUDIO_BSP_TEST_PATTERN_SILENCE  4U

/* 改成上面的某个模式即可让 AudioTask 走固定 PCM 台架测试；默认保持 MP3。 */
#define AUDIO_BSP_ACTIVE_TEST_PATTERN   AUDIO_BSP_TEST_PATTERN_DISABLED

int AudioBsp_Init(void);
int AudioBsp_Config(uint32_t sample_rate_hz);
int AudioBsp_Start(void);
void AudioBsp_Stop(void);
bool AudioBsp_IsRunning(void);
uint16_t *AudioBsp_GetBuffer(uint8_t half);     /* 半区长度 AUDIO_BSP_HALFWORDS_PER_HALF 个半字 */

/* 轮询并记录 I2S underrun；在 AudioTask 任务上下文调用。 */
void AudioBsp_PollErrors(void);
uint32_t AudioBsp_GetDmaErrorCount(void);
uint32_t AudioBsp_GetUnderrunCount(void);
uint32_t AudioBsp_GetHalfIsrCount(void);
uint32_t AudioBsp_GetFullIsrCount(void);
uint32_t AudioBsp_GetIsrIgnoredCount(void);

/* 填充两个 DMA 半区的可重复测试数据，不启动 DMA。 */
void AudioBsp_FillTestPattern(uint8_t pattern, uint32_t sample_rate_hz);

/* 由 AudioTask 提供的 ISR 回调（DMA1_Stream4_IRQHandler 中调用） */
void AudioBsp_DmaHalfIsr(void);
void AudioBsp_DmaFullIsr(void);

#endif /* __AUDIO_I2S_BSP_H__ */
