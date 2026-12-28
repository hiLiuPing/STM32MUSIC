#include "user_MusicFFTTask.h"

#include "FreeRTOS.h"
#include "task.h"

#include "music_fft_app.h"
#include "i2s3_rx_bsp.h"
#include "user_TasksInit.h"

#define MUSIC_FFT_TASK_WAIT_MS 100U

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
                            pdMS_TO_TICKS(MUSIC_FFT_TASK_WAIT_MS)) != pdPASS)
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
