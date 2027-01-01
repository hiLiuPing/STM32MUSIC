#ifndef __I2S3_RX_BSP_H__
#define __I2S3_RX_BSP_H__

/*
 * I2S3 从机接收 DMA BSP（蓝牙音频输入 -> FFT 频谱）。
 *
 * 硬件：SPI3/I2S3 Slave RX，Philips 标准、32bit 数据格式、CPOL LOW；
 *       PA4=I2S3_WS，PB3=I2S3_CK，PB5=I2S3_SD；
 *       DMA1 Stream0 Channel0（SPI3_RX）循环搬运到内存。
 *
 * 数据布局：STM32F4 的 I2S DR 为 16bit，32bit 帧每个采样需要两次半字读取，
 * 因此 DMA 外设/内存宽度必须是 HALFWORD；一个立体声帧占 4 个半字：
 *   [L_MSB, L_LSB, R_MSB, R_LSB]。
 */

#include <stdint.h>
#include <stdbool.h>

#define I2S3_RX_DMA_WORDS    512U    /* 循环缓冲总 32bit 槽数（L/R 交织），占 2KB */

int  I2s3RxBsp_Start(uint32_t sample_rate_hz);
void I2s3RxBsp_Stop(void);
bool I2s3RxBsp_IsRunning(void);

/* 返回指定半区起始地址（半区长度 I2s3RxBsp_GetHalfSlots() 个 32bit 槽）。 */
const uint16_t *I2s3RxBsp_GetHalfBuffer(uint8_t half);
uint16_t I2s3RxBsp_GetHalfSlots(void);

uint32_t I2s3RxBsp_GetHalfCount(void);
uint32_t I2s3RxBsp_GetFullCount(void);
uint32_t I2s3RxBsp_GetErrorCount(void);

/* 由 MusicFFTTask 提供的 DMA 中断钩子（HAL 回调中调用） */
void I2s3RxBsp_DmaHalfIsr(void);
void I2s3RxBsp_DmaFullIsr(void);
void I2s3RxBsp_DmaErrorIsr(void);

#endif /* __I2S3_RX_BSP_H__ */
