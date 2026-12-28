#include "i2s3_rx_bsp.h"

#include <string.h>

#include "main.h"
#include "i2s.h"
#include "log.h"

/* CubeMX 生成的 SPI3_RX DMA 句柄（Core/Src/i2s.c），DMA1_Stream0_IRQHandler
 * 已派发到该句柄。 */
extern DMA_HandleTypeDef hdma_spi3_rx;

/* 循环缓冲：I2S3_RX_DMA_WORDS 个 32bit 槽 = 2 倍半字数量，共 2KB，放 SRAM1(.bss)。
 * DMA1 不能访问 CCM。 */
static uint16_t s_rx_buf[I2S3_RX_DMA_WORDS * 2U];
static volatile bool s_running = false;
static uint32_t s_half_count = 0U;
static uint32_t s_full_count = 0U;
static uint32_t s_error_count = 0U;

static void dma_force_ready(void)
{
    if (hdma_spi3_rx.State != HAL_DMA_STATE_READY)
    {
        if (hdma_spi3_rx.State == HAL_DMA_STATE_BUSY)
        {
            (void)HAL_DMA_Abort(&hdma_spi3_rx);
        }
        if (hdma_spi3_rx.State != HAL_DMA_STATE_READY)
        {
            CLEAR_BIT(hdma_spi3_rx.Instance->CR, DMA_SxCR_EN);
            hdma_spi3_rx.Lock = HAL_UNLOCKED;
            hdma_spi3_rx.State = HAL_DMA_STATE_READY;
        }
    }
}

static void dma_clear_flags(void)
{
    __HAL_DMA_CLEAR_FLAG(&hdma_spi3_rx,
                         DMA_FLAG_FEIF0_4 | DMA_FLAG_DMEIF0_4 | DMA_FLAG_TEIF0_4 |
                         DMA_FLAG_HTIF0_4 | DMA_FLAG_TCIF0_4);
}

int I2s3RxBsp_Start(uint32_t sample_rate_hz)
{
    HAL_StatusTypeDef status;

    (void)sample_rate_hz;   /* 从机模式下采样率由蓝牙主机的 BCLK/WS 决定 */

    if (s_running)
    {
        I2s3RxBsp_Stop();
    }

    dma_force_ready();
    dma_clear_flags();
    HAL_NVIC_SetPriority(DMA1_Stream0_IRQn, 5U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream0_IRQn);
    HAL_NVIC_SetPriority(SPI3_IRQn, 5U, 0U);
    HAL_NVIC_EnableIRQ(SPI3_IRQn);
    NVIC_ClearPendingIRQ(DMA1_Stream0_IRQn);
    NVIC_ClearPendingIRQ(SPI3_IRQn);

    /* 复位 SPI3 外设寄存器后按 CubeMX 配置重新初始化（GPIO/DMA 已由 MspInit 配好） */
    __HAL_RCC_SPI3_FORCE_RESET();
    __HAL_RCC_SPI3_RELEASE_RESET();
    MX_I2S3_Init();

    memset(s_rx_buf, 0, sizeof(s_rx_buf));

    s_running = true;
    status = HAL_I2S_Receive_DMA(&hi2s3, (uint16_t *)s_rx_buf, I2S3_RX_DMA_WORDS);
    if (status != HAL_OK)
    {
        s_running = false;
        log_printf("[I2S3] rx dma start failed st=%d\r\n", (int)status);
        return -1;
    }

    log_printf("[I2S3] rx start words=%lu slots/half=%lu\r\n",
               (unsigned long)I2S3_RX_DMA_WORDS,
               (unsigned long)I2s3RxBsp_GetHalfSlots());
    return 0;
}

void I2s3RxBsp_Stop(void)
{
    if (!s_running && (hi2s3.State == HAL_I2S_STATE_READY))
    {
        return;
    }

    s_running = false;

    /* 参考 music_blu_ai 的停止顺序：先停 DMA，再清 DMA 请求并关闭 I2S，
     * 最后清 OVR/RXNE（从机模式下主机仍在发 BCLK，需 Flush DR 防止下次启动
     * 读到残留数据）。 */
    dma_force_ready();
    CLEAR_BIT(SPI3->CR2, SPI_CR2_RXDMAEN);
    __HAL_I2S_DISABLE(&hi2s3);
    dma_clear_flags();

    __HAL_I2S_CLEAR_OVRFLAG(&hi2s3);
    __HAL_I2S_FLUSH_RX_DR(&hi2s3);

    NVIC_ClearPendingIRQ(DMA1_Stream0_IRQn);
    NVIC_ClearPendingIRQ(SPI3_IRQn);

    hi2s3.State = HAL_I2S_STATE_READY;
    hi2s3.ErrorCode = HAL_I2S_ERROR_NONE;
}

bool I2s3RxBsp_IsRunning(void)
{
    return s_running;
}

const uint16_t *I2s3RxBsp_GetHalfBuffer(uint8_t half)
{
    uint32_t offset = (half & 1U) * I2S3_RX_DMA_WORDS;

    return &s_rx_buf[offset];
}

uint16_t I2s3RxBsp_GetHalfSlots(void)
{
    return (uint16_t)(I2S3_RX_DMA_WORDS / 2U);
}

uint32_t I2s3RxBsp_GetHalfCount(void)
{
    return s_half_count;
}

uint32_t I2s3RxBsp_GetFullCount(void)
{
    return s_full_count;
}

uint32_t I2s3RxBsp_GetErrorCount(void)
{
    return s_error_count;
}

/* ================================================================ HAL 回调 */
void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if ((hi2s == &hi2s3) && s_running)
    {
        s_half_count++;
        I2s3RxBsp_DmaHalfIsr();
    }
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *hi2s)
{
    if ((hi2s == &hi2s3) && s_running)
    {
        s_full_count++;
        I2s3RxBsp_DmaFullIsr();
    }
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *hi2s)
{
    if (hi2s == &hi2s3)
    {
        s_error_count++;
        s_running = false;
        I2s3RxBsp_DmaErrorIsr();
    }
}
