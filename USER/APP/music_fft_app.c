#include "music_fft_app.h"

#include "FreeRTOS.h"
#include "task.h"
#include "arm_math.h"
#include "log.h"
#include "music_app.h"
#include "sai.h"
#include "systemMonitor_app.h"
#include "user_TasksInit.h"

#include <math.h>
#include <string.h>

#define MUSIC_FFT_HALF_WORDS      (MUSIC_FFT_DMA_WORDS / 2U)
#define MUSIC_FFT_FRAME_WORDS     2U
#define MUSIC_FFT_BAR_MAX         18U
#define MUSIC_FFT_COLUMN_MAX      32U
#define MUSIC_FFT_PEAK_DECAY      0.96f
#define MUSIC_FFT_COLUMN_PEAK_DECAY 0.94f
#define MUSIC_FFT_MIN_PEAK        1.0e-6f
#define MUSIC_FFT_ENERGY_EPS      1.0e-12f
#define MUSIC_FFT_LOG_GAIN        2048.0f
#define MUSIC_FFT_SILENCE_RMS     1.0e-5f
#define MUSIC_FFT_TWO_PI          6.28318530717958647692f

typedef struct
{
    uint16_t start_bin;
    uint16_t end_bin;
} MusicFFT_BinRange_t;

typedef struct
{
    uint8_t initialized;
    volatile uint8_t running;
    uint8_t sleep_suspended;
    uint8_t resume_after_sleep;
    uint8_t data_valid;
    uint16_t sample_fill;
    uint8_t decimation_count;
    float peak_level;
    float column_peak_level;
    float decimation_sum;
    arm_rfft_fast_instance_f32 fft;
    uint32_t dma_buffer[MUSIC_FFT_DMA_WORDS];
    float window[MUSIC_FFT_SIZE];
    float time_domain[MUSIC_FFT_SIZE];
    float fft_output[MUSIC_FFT_SIZE];
    uint8_t bars[MUSIC_FFT_BAR_COUNT];
    uint8_t columns[MUSIC_FFT_COLUMN_COUNT];
} MusicFFT_Runtime_t;

static MusicFFT_Runtime_t s_music_fft;

static const MusicFFT_BinRange_t s_music_fft_ranges[MUSIC_FFT_BAR_COUNT] = {
    {1U, 2U},
    {3U, 4U},
    {5U, 7U},
    {8U, 11U},
    {12U, 16U},
    {17U, 24U},
    {25U, 35U},
    {36U, 63U},
};

static void MusicFFT_ClearTaskNotifyState(void)
{
    if (MusicFFTTaskHandle != NULL)
    {
        (void)xTaskNotifyStateClear(MusicFFTTaskHandle);
    }
}

static void MusicFFT_ClearBars(void)
{
    taskENTER_CRITICAL();
    memset(s_music_fft.bars, 0, sizeof(s_music_fft.bars));
    memset(s_music_fft.columns, 0, sizeof(s_music_fft.columns));
    taskEXIT_CRITICAL();
}

static float MusicFFT_WordToFloat(uint32_t raw_word)
{
    int32_t sample = (int32_t)(raw_word & 0x00FFFFFFUL);

    if ((sample & 0x00800000L) != 0L)
    {
        sample |= (int32_t)0xFF000000L;
    }

    return (float)sample / 8388608.0f;
}

static void MusicFFT_UpdateBars(const float raw_levels[MUSIC_FFT_BAR_COUNT], float frame_peak)
{
    uint8_t next_bars[MUSIC_FFT_BAR_COUNT];
    uint8_t i;
    float peak = s_music_fft.peak_level;

    if (frame_peak > peak)
    {
        peak = frame_peak;
    }
    else
    {
        peak *= MUSIC_FFT_PEAK_DECAY;
        if (frame_peak > peak)
        {
            peak = frame_peak;
        }
    }

    if (peak < MUSIC_FFT_MIN_PEAK)
    {
        peak = MUSIC_FFT_MIN_PEAK;
    }

    s_music_fft.peak_level = peak;

    for (i = 0U; i < MUSIC_FFT_BAR_COUNT; i++)
    {
        float normalized = raw_levels[i] / peak;
        uint8_t target;
        uint8_t current;
        uint8_t decay = 1U;

        if (normalized < 0.0f)
        {
            normalized = 0.0f;
        }
        if (normalized > 1.0f)
        {
            normalized = 1.0f;
        }

        target = (uint8_t)((normalized * (float)MUSIC_FFT_BAR_MAX) + 0.5f);
        if (target > MUSIC_FFT_BAR_MAX)
        {
            target = MUSIC_FFT_BAR_MAX;
        }

        current = s_music_fft.bars[i];
        if (target >= current)
        {
            next_bars[i] = target;
            continue;
        }

        if (current > 10U)
        {
            decay = 2U;
        }

        if (current > decay)
        {
            current = (uint8_t)(current - decay);
        }
        else
        {
            current = 0U;
        }

        if (target > current)
        {
            current = target;
        }

        next_bars[i] = current;
    }

    taskENTER_CRITICAL();
    memcpy(s_music_fft.bars, next_bars, sizeof(next_bars));
    taskEXIT_CRITICAL();
}

static void MusicFFT_UpdateColumns(const float raw_levels[MUSIC_FFT_COLUMN_COUNT], float frame_peak)
{
    uint8_t next_columns[MUSIC_FFT_COLUMN_COUNT];
    uint8_t i;
    float peak = s_music_fft.column_peak_level;

    if (frame_peak > peak)
    {
        peak = frame_peak;
    }
    else
    {
        peak *= MUSIC_FFT_COLUMN_PEAK_DECAY;
        if (frame_peak > peak)
        {
            peak = frame_peak;
        }
    }

    if (peak < MUSIC_FFT_MIN_PEAK)
    {
        peak = MUSIC_FFT_MIN_PEAK;
    }

    s_music_fft.column_peak_level = peak;

    for (i = 0U; i < MUSIC_FFT_COLUMN_COUNT; i++)
    {
        float normalized = raw_levels[i] / peak;
        uint8_t target;
        uint8_t current;

        if (normalized < 0.0f)
        {
            normalized = 0.0f;
        }
        if (normalized > 1.0f)
        {
            normalized = 1.0f;
        }

        target = (uint8_t)((normalized * (float)MUSIC_FFT_COLUMN_MAX) + 0.5f);
        if (target > MUSIC_FFT_COLUMN_MAX)
        {
            target = MUSIC_FFT_COLUMN_MAX;
        }

        current = s_music_fft.columns[i];
        if (target >= current)
        {
            next_columns[i] = target;
            continue;
        }

        if (current > 0U)
        {
            current--;
        }

        if (target > current)
        {
            current = target;
        }

        next_columns[i] = current;
    }

    taskENTER_CRITICAL();
    memcpy(s_music_fft.columns, next_columns, sizeof(next_columns));
    taskEXIT_CRITICAL();
}

static void MusicFFT_PushSample(float sample)
{
    s_music_fft.decimation_sum += sample;
    s_music_fft.decimation_count++;

    if (s_music_fft.decimation_count < MUSIC_FFT_DECIMATION_FACTOR)
    {
        return;
    }

    s_music_fft.time_domain[s_music_fft.sample_fill++] =
        s_music_fft.decimation_sum / (float)MUSIC_FFT_DECIMATION_FACTOR;
    s_music_fft.decimation_sum = 0.0f;
    s_music_fft.decimation_count = 0U;
}

static void MusicFFT_RunFrame(void)
{
    float raw_levels[MUSIC_FFT_BAR_COUNT];
    float raw_columns[MUSIC_FFT_COLUMN_COUNT];
    float frame_peak = 0.0f;
    float column_peak = 0.0f;
    float mean = 0.0f;
    float rms_sum = 0.0f;
    float rms;
    uint16_t i;

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        mean += s_music_fft.time_domain[i];
    }
    mean /= (float)MUSIC_FFT_SIZE;

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        float centered = s_music_fft.time_domain[i] - mean;

        rms_sum += centered * centered;
        s_music_fft.time_domain[i] = centered * s_music_fft.window[i];
    }

    rms = sqrtf(rms_sum / (float)MUSIC_FFT_SIZE);
    if (rms < MUSIC_FFT_SILENCE_RMS)
    {
        memset(raw_levels, 0, sizeof(raw_levels));
        memset(raw_columns, 0, sizeof(raw_columns));
        MusicFFT_UpdateBars(raw_levels, 0.0f);
        MusicFFT_UpdateColumns(raw_columns, 0.0f);
        s_music_fft.data_valid = 1U;
        return;
    }

    arm_rfft_fast_f32(&s_music_fft.fft, s_music_fft.time_domain, s_music_fft.fft_output, 0U);

    for (i = 0U; i < MUSIC_FFT_BAR_COUNT; i++)
    {
        const MusicFFT_BinRange_t *range = &s_music_fft_ranges[i];
        float energy = 0.0f;
        uint16_t bin;
        uint16_t count = (uint16_t)(range->end_bin - range->start_bin + 1U);

        for (bin = range->start_bin; bin <= range->end_bin; bin++)
        {
            float real = s_music_fft.fft_output[bin * 2U];
            float imag = s_music_fft.fft_output[(bin * 2U) + 1U];

            energy += (real * real) + (imag * imag);
        }

        raw_levels[i] = 20.0f * log10f(
            1.0f + (sqrtf((energy / (float)count) + MUSIC_FFT_ENERGY_EPS) * MUSIC_FFT_LOG_GAIN));
        if (raw_levels[i] > frame_peak)
        {
            frame_peak = raw_levels[i];
        }
    }

    MusicFFT_UpdateBars(raw_levels, frame_peak);
    for (i = 0U; i < MUSIC_FFT_COLUMN_COUNT; i++)
    {
        uint16_t start_bin = (uint16_t)(1U + (((uint32_t)i * ((MUSIC_FFT_SIZE / 2U) - 1U)) / MUSIC_FFT_COLUMN_COUNT));
        uint16_t end_bin = (uint16_t)((((uint32_t)(i + 1U) * ((MUSIC_FFT_SIZE / 2U) - 1U)) / MUSIC_FFT_COLUMN_COUNT));
        float energy = 0.0f;
        uint16_t bin;
        uint16_t count;

        if (end_bin < start_bin)
        {
            end_bin = start_bin;
        }

        count = (uint16_t)(end_bin - start_bin + 1U);

        for (bin = start_bin; bin <= end_bin; bin++)
        {
            float real = s_music_fft.fft_output[bin * 2U];
            float imag = s_music_fft.fft_output[(bin * 2U) + 1U];

            energy += (real * real) + (imag * imag);
        }

        raw_columns[i] = 20.0f * log10f(
            1.0f + (sqrtf((energy / (float)count) + MUSIC_FFT_ENERGY_EPS) * MUSIC_FFT_LOG_GAIN));
        if (raw_columns[i] > column_peak)
        {
            column_peak = raw_columns[i];
        }
    }

    MusicFFT_UpdateColumns(raw_columns, column_peak);
    s_music_fft.data_valid = 1U;
}

static void MusicFFT_NotifyTaskFromISR(uint32_t notify_mask)
{
    BaseType_t higher_priority_task_woken = pdFALSE;

    if (MusicFFTTaskHandle == NULL)
    {
        return;
    }

    xTaskNotifyFromISR(MusicFFTTaskHandle, notify_mask, eSetBits, &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

static HAL_StatusTypeDef MusicFFT_StartDma(void)
{
    HAL_StatusTypeDef status;

    MusicFFT_Reset();
    MusicFFT_ClearTaskNotifyState();
    status = HAL_SAI_Receive_DMA(&hsai_BlockA1, (uint8_t *)s_music_fft.dma_buffer, MUSIC_FFT_DMA_WORDS);
    if (status == HAL_OK)
    {
        s_music_fft.running = 1U;
    }

    return status;
}

void MusicFFT_AppInit(void)
{
    uint16_t i;
    arm_status status;

    memset(&s_music_fft, 0, sizeof(s_music_fft));
    status = arm_rfft_fast_init_f32(&s_music_fft.fft, MUSIC_FFT_SIZE);
    if (status != ARM_MATH_SUCCESS)
    {
        log_printf("[MusicFFT] FFT init failed: %d\r\n", (int)status);
        return;
    }

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        s_music_fft.window[i] = 0.5f - (0.5f * cosf((MUSIC_FFT_TWO_PI * (float)i) / (float)(MUSIC_FFT_SIZE - 1U)));
    }

    s_music_fft.peak_level = MUSIC_FFT_MIN_PEAK;
    s_music_fft.column_peak_level = MUSIC_FFT_MIN_PEAK;
    s_music_fft.initialized = 1U;
}

HAL_StatusTypeDef MusicFFT_Start(void)
{
    HAL_StatusTypeDef status;

    if (!s_music_fft.initialized)
    {
        return HAL_ERROR;
    }

    if (s_music_fft.running)
    {
        return HAL_OK;
    }

    if (s_music_fft.sleep_suspended)
    {
        return HAL_BUSY;
    }

    status = MusicFFT_StartDma();
    if (status != HAL_OK)
    {
        log_printf("[MusicFFT] SAI DMA start failed: %ld\r\n", (long)status);
    }

    return status;
}

void MusicFFT_Stop(void)
{
    s_music_fft.resume_after_sleep = 0U;
    s_music_fft.sleep_suspended = 0U;

    if (s_music_fft.running)
    {
        s_music_fft.running = 0U;
        (void)HAL_SAI_DMAStop(&hsai_BlockA1);
    }

    MusicFFT_ClearTaskNotifyState();
    MusicFFT_Reset();
}

void MusicFFT_SuspendForSleep(void)
{
    if (!s_music_fft.initialized || s_music_fft.sleep_suspended)
    {
        return;
    }

    s_music_fft.resume_after_sleep = s_music_fft.running;
    s_music_fft.sleep_suspended = 1U;
    s_music_fft.running = 0U;

    if (s_music_fft.resume_after_sleep == 0U)
    {
        return;
    }

    (void)HAL_SAI_DMAStop(&hsai_BlockA1);
    (void)HAL_SAI_DeInit(&hsai_BlockA1);
    HAL_NVIC_DisableIRQ(DMA2_Channel1_IRQn);
    HAL_NVIC_DisableIRQ(SAI1_IRQn);
    NVIC_ClearPendingIRQ(DMA2_Channel1_IRQn);
    NVIC_ClearPendingIRQ(SAI1_IRQn);
    MusicFFT_ClearTaskNotifyState();
    MusicFFT_Reset();
    log_printf("[MusicFFT] suspend for sleep\r\n");
}

void MusicFFT_ResumeAfterSleep(void)
{
    HAL_StatusTypeDef status;
    uint8_t was_running_before_sleep;

    if (!s_music_fft.initialized || !s_music_fft.sleep_suspended)
    {
        return;
    }

    was_running_before_sleep = s_music_fft.resume_after_sleep;
    s_music_fft.sleep_suspended = 0U;
    s_music_fft.resume_after_sleep = g_music_ble_state.music_played ? 1U : 0U;

    if (was_running_before_sleep == 0U)
    {
        return;
    }

    MX_SAI1_Init();
    HAL_NVIC_EnableIRQ(DMA2_Channel1_IRQn);
    HAL_NVIC_EnableIRQ(SAI1_IRQn);
    NVIC_ClearPendingIRQ(DMA2_Channel1_IRQn);
    NVIC_ClearPendingIRQ(SAI1_IRQn);
    MusicFFT_ClearTaskNotifyState();
    MusicFFT_Reset();

    if (s_music_fft.resume_after_sleep == 0U)
    {
        log_printf("[MusicFFT] resume hardware after sleep\r\n");
        return;
    }

    status = MusicFFT_StartDma();
    if (status == HAL_OK)
    {
        s_music_fft.resume_after_sleep = 0U;
        log_printf("[MusicFFT] resume after sleep\r\n");
    }
    else
    {
        log_printf("[MusicFFT] resume failed: %ld\r\n", (long)status);
    }
}

void MusicFFT_HandleRuntimeError(void)
{
    HAL_StatusTypeDef status;

    if (!s_music_fft.initialized || s_music_fft.sleep_suspended)
    {
        return;
    }

    MemDiag_LogSnapshot("fft-error");

    s_music_fft.running = 0U;
    (void)HAL_SAI_DMAStop(&hsai_BlockA1);
    (void)HAL_SAI_DeInit(&hsai_BlockA1);
    HAL_NVIC_DisableIRQ(DMA2_Channel1_IRQn);
    HAL_NVIC_DisableIRQ(SAI1_IRQn);
    NVIC_ClearPendingIRQ(DMA2_Channel1_IRQn);
    NVIC_ClearPendingIRQ(SAI1_IRQn);

    MX_SAI1_Init();
    HAL_NVIC_EnableIRQ(DMA2_Channel1_IRQn);
    HAL_NVIC_EnableIRQ(SAI1_IRQn);
    NVIC_ClearPendingIRQ(DMA2_Channel1_IRQn);
    NVIC_ClearPendingIRQ(SAI1_IRQn);

    MusicFFT_ClearTaskNotifyState();
    MusicFFT_Reset();

    if (!g_music_ble_state.music_played)
    {
        return;
    }

    status = MusicFFT_StartDma();
    if (status != HAL_OK)
    {
        log_printf("[MusicFFT] runtime recover failed: %ld\r\n", (long)status);
    }
    else
    {
        MemDiag_LogSnapshot("fft-recover");
        log_printf("[MusicFFT] runtime recovered\r\n");
    }
}

void MusicFFT_Reset(void)
{
    memset(s_music_fft.dma_buffer, 0, sizeof(s_music_fft.dma_buffer));
    memset(s_music_fft.time_domain, 0, sizeof(s_music_fft.time_domain));
    memset(s_music_fft.fft_output, 0, sizeof(s_music_fft.fft_output));
    s_music_fft.sample_fill = 0U;
    s_music_fft.decimation_count = 0U;
    s_music_fft.decimation_sum = 0.0f;
    s_music_fft.data_valid = 0U;
    s_music_fft.peak_level = MUSIC_FFT_MIN_PEAK;
    s_music_fft.column_peak_level = MUSIC_FFT_MIN_PEAK;
    MusicFFT_ClearBars();
}

void MusicFFT_GetBars(uint8_t out[MUSIC_FFT_BAR_COUNT])
{
    if (out == NULL)
    {
        return;
    }

    taskENTER_CRITICAL();
    memcpy(out, s_music_fft.bars, sizeof(s_music_fft.bars));
    taskEXIT_CRITICAL();
}

void MusicFFT_GetColumns(uint8_t out[MUSIC_FFT_COLUMN_COUNT])
{
    if (out == NULL)
    {
        return;
    }

    taskENTER_CRITICAL();
    memcpy(out, s_music_fft.columns, sizeof(s_music_fft.columns));
    taskEXIT_CRITICAL();
}

uint8_t MusicFFT_IsRunning(void)
{
    return s_music_fft.running;
}

void MusicFFT_ProcessDmaHalf(uint8_t half_index)
{
    uint16_t src_start;
    uint16_t src_end;
    uint16_t src;

    if (!s_music_fft.running || half_index > 1U)
    {
        return;
    }

    src_start = (uint16_t)(half_index * MUSIC_FFT_HALF_WORDS);
    src_end = (uint16_t)(src_start + MUSIC_FFT_HALF_WORDS);

    for (src = src_start; (uint16_t)(src + MUSIC_FFT_FRAME_WORDS) <= src_end; src += MUSIC_FFT_FRAME_WORDS)
    {
        uint16_t left_index = (uint16_t)(src + MUSIC_FFT_LEFT_SLOT_INDEX);
        float left_sample = MusicFFT_WordToFloat(s_music_fft.dma_buffer[left_index]);

        MusicFFT_PushSample(left_sample);

        if (s_music_fft.sample_fill >= MUSIC_FFT_SIZE)
        {
            MusicFFT_RunFrame();
            s_music_fft.sample_fill = 0U;
        }
    }
}

void HAL_SAI_RxHalfCpltCallback(SAI_HandleTypeDef *hsai)
{
    if ((hsai == &hsai_BlockA1) && (MusicFFT_IsRunning() != 0U))
    {
        MusicFFT_NotifyTaskFromISR(MUSIC_FFT_NOTIFY_HALF);
    }
}

void HAL_SAI_RxCpltCallback(SAI_HandleTypeDef *hsai)
{
    if ((hsai == &hsai_BlockA1) && (MusicFFT_IsRunning() != 0U))
    {
        MusicFFT_NotifyTaskFromISR(MUSIC_FFT_NOTIFY_FULL);
    }
}

void HAL_SAI_ErrorCallback(SAI_HandleTypeDef *hsai)
{
    if (hsai == &hsai_BlockA1)
    {
        s_music_fft.running = 0U;
        MusicFFT_NotifyTaskFromISR(MUSIC_FFT_NOTIFY_ERROR);
    }
}
