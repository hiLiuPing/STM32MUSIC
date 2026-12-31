#include "user_MusicFFTTask.h"

#include "FreeRTOS.h"
#include "task.h"

#include "music_fft_app.h"
#include "i2s3_rx_bsp.h"
#include "user_TasksInit.h"

/* 频谱任务纯事件驱动：DMA 半区/错误中断通过任务通知唤醒，无需周期超时，
 * 这样息屏（I2S3 DMA 停止）或静音时任务完全阻塞，不阻止 tickless 休眠。 */
/* ================================================================ DMA ISR 钩子 */
void I2s3RxBsp_DmaHalfIsr(void)
{
    BaseType_t woken = pdFALSE;

    if (MusicFFTTaskHandle != NULL)
    {
        (void)xTaskNotifyFromISR(MusicFFTTaskHandle, MUSIC_FFT_NOTIFY_HALF,
                                 eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

void I2s3RxBsp_DmaFullIsr(void)
{
    BaseType_t woken = pdFALSE;

    if (MusicFFTTaskHandle != NULL)
    {
        (void)xTaskNotifyFromISR(MusicFFTTaskHandle, MUSIC_FFT_NOTIFY_FULL,
                                 eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

void I2s3RxBsp_DmaErrorIsr(void)
{
    BaseType_t woken = pdFALSE;

    if (MusicFFTTaskHandle != NULL)
    {
        (void)xTaskNotifyFromISR(MusicFFTTaskHandle, MUSIC_FFT_NOTIFY_ERROR,
                                 eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

/* ================================================================ 任务入口 */
void MusicFFTTask(void *argument)
{
    (void)argument;

    User_Tasks_WaitForHardwareReady();

    for (;;)
    {
        uint32_t notify_value = 0U;

        if (xTaskNotifyWait(0U, 0xFFFFFFFFUL, &notify_value,
                            portMAX_DELAY) != pdPASS)
        {
            continue;
        }

        if ((notify_value & MUSIC_FFT_NOTIFY_ERROR) != 0U)
        {
            MusicFFT_BtHandleError();
            continue;
        }

        if ((notify_value & MUSIC_FFT_NOTIFY_HALF) != 0U)
        {
            MusicFFT_BtProcessHalf(0U);
        }
        if ((notify_value & MUSIC_FFT_NOTIFY_FULL) != 0U)
        {
            MusicFFT_BtProcessHalf(1U);
        }
    }
}
