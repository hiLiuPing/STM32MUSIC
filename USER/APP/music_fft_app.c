#include "music_fft_app.h"

#include <math.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "arm_math.h"
#include "log.h"
#include "i2s3_rx_bsp.h"

/* 参考 music_blu_ai 的 32 列频谱参数（12kHz 显示采样率，bin 宽约 46.9Hz） */
#define MUSIC_FFT_PEAK_DECAY   0.94f
#define MUSIC_FFT_MIN_PEAK     1.0e-6f
#define MUSIC_FFT_ENERGY_EPS   1.0e-12f
#define MUSIC_FFT_LOG_GAIN     2048.0f
#define MUSIC_FFT_SILENCE_RMS  1.0e-5f
#define MUSIC_FFT_TWO_PI       6.28318530717958647692f

#define MUSIC_FFT_PCM16_SCALE  (1.0f / 32768.0f)
/* I2S3 接收 32bit 槽，蓝牙模块输出标准 I2S（Philips，与参考工程 music_blu_ai 的
 * SAI_I2S_STANDARD + 24bit 一致）：MSB 相对 WS 边沿延迟 1 个 BCLK，样本位于槽的
 * bits[30:7]（24bit）或 bits[30:15]（16bit），bit31 为上一帧 LSB/填充。按 2^23
 * 归一化到 [-1,1]，16bit 兼容。 */
#define MUSIC_FFT_BT_SAMPLE_SCALE (1.0f / 8388608.0f)

/* 32 列频谱：与参考工程一致，把 bin 1..127（约 47Hz~6kHz，含中高频段）
 * 按线性均匀分成 32 组，每组约 4 个 bin。相比之前 13 个对数宽频段，
 * 高段不再被宽频带平均掉，各柱能量差异和跳动更明显。 */


typedef struct
{
    bool inited;
    volatile uint8_t source;       /* music_fft_source_t */
    uint32_t sample_rate;
    uint8_t decim_factor;
    uint8_t decim_count;
    uint16_t sample_fill;
    float decim_sum;
    float peak_level;
    uint8_t bars[MUSIC_FFT_BAR_COUNT];
    arm_rfft_fast_instance_f32 fft;
} music_fft_runtime_t;

static music_fft_runtime_t s_fft;
/* 界面活动标志：息屏时停止频谱计算与蓝牙 I2S3 接收，节省 CPU/功耗 */
static volatile bool s_ui_active = true;

/* 大数组放 CCM（CPU 专用，节省 SRAM1；不参与 DMA） */
static float s_window[MUSIC_FFT_SIZE] __attribute__((section(".ccmram")));
static float s_time_domain[MUSIC_FFT_SIZE] __attribute__((section(".ccmram")));
static float s_fft_output[MUSIC_FFT_SIZE] __attribute__((section(".ccmram")));

/* ================================================================ 内部辅助 */
static void fft_clear_bars(void)
{
    taskENTER_CRITICAL();
    memset(s_fft.bars, 0, sizeof(s_fft.bars));
    taskEXIT_CRITICAL();
}

static void fft_runtime_reset(void)
{
    memset(s_time_domain, 0, sizeof(s_time_domain));
    memset(s_fft_output, 0, sizeof(s_fft_output));
    s_fft.sample_fill = 0U;
    s_fft.decim_count = 0U;
    s_fft.decim_sum = 0.0f;
    s_fft.peak_level = MUSIC_FFT_MIN_PEAK;
    fft_clear_bars();
}

static void fft_configure_rate(uint32_t sample_rate_hz)
{
    uint32_t factor = (sample_rate_hz + (MUSIC_FFT_VIS_RATE_HZ / 2U)) / MUSIC_FFT_VIS_RATE_HZ;

    if (factor == 0U)
    {
        factor = 1U;
    }
    if (factor > 16U)
    {
        factor = 16U;
    }
    s_fft.sample_rate = sample_rate_hz;
    s_fft.decim_factor = (uint8_t)factor;
    s_fft.decim_count = 0U;
    s_fft.decim_sum = 0.0f;
}

static void fft_update_bars(const float raw_levels[MUSIC_FFT_BAR_COUNT], float frame_peak)
{
    uint8_t current_bars[MUSIC_FFT_BAR_COUNT];
    uint8_t next_bars[MUSIC_FFT_BAR_COUNT];
    float peak = s_fft.peak_level;
    uint16_t i;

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
    s_fft.peak_level = peak;

    taskENTER_CRITICAL();
    memcpy(current_bars, s_fft.bars, sizeof(current_bars));
    taskEXIT_CRITICAL();

    for (i = 0U; i < MUSIC_FFT_BAR_COUNT; i++)
    {
        float normalized = raw_levels[i] / peak;
        uint8_t target;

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

        /* 与参考工程列处理一致：下降沿每帧只回落 1 级，保证动态平滑 */
        if (target >= current_bars[i])
        {
            next_bars[i] = target;
        }
        else
        {
            uint8_t current = current_bars[i];

            if (current > 0U)
            {
                current--;
            }
            if (target > current)
            {
                current = target;
            }
            next_bars[i] = current;
        }
    }

    taskENTER_CRITICAL();
    memcpy(s_fft.bars, next_bars, sizeof(next_bars));
    taskEXIT_CRITICAL();
}

static void fft_run_frame(void)
{
    float raw_levels[MUSIC_FFT_BAR_COUNT];
    float frame_peak = 0.0f;
    float mean = 0.0f;
    float rms_sum = 0.0f;
    float rms;
    uint16_t i;
    uint16_t bar;

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        mean += s_time_domain[i];
    }
    mean /= (float)MUSIC_FFT_SIZE;

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        float centered = s_time_domain[i] - mean;

        rms_sum += centered * centered;
        s_time_domain[i] = centered * s_window[i];
    }

    rms = sqrtf(rms_sum / (float)MUSIC_FFT_SIZE);
    if (rms < MUSIC_FFT_SILENCE_RMS)
    {
        memset(raw_levels, 0, sizeof(raw_levels));
        fft_update_bars(raw_levels, 0.0f);
        return;
    }

    arm_rfft_fast_f32(&s_fft.fft, s_time_domain, s_fft_output, 0U);

    for (bar = 0U; bar < MUSIC_FFT_BAR_COUNT; bar++)
    {
        /* 与参考工程列划分一致：bin 1..127 线性均分 32 组 */
        uint16_t start_bin = (uint16_t)(1U + (((uint32_t)bar * ((MUSIC_FFT_SIZE / 2U) - 1U)) / MUSIC_FFT_BAR_COUNT));
        uint16_t end_bin = (uint16_t)(((uint32_t)(bar + 1U) * ((MUSIC_FFT_SIZE / 2U) - 1U)) / MUSIC_FFT_BAR_COUNT);
        uint16_t count;
        uint16_t bin;
        float energy = 0.0f;

        if (end_bin < start_bin)
        {
            end_bin = start_bin;
        }
        count = (uint16_t)(end_bin - start_bin + 1U);

        for (bin = start_bin; bin <= end_bin; bin++)
        {
            float real = s_fft_output[bin * 2U];
            float imag = s_fft_output[(bin * 2U) + 1U];

            energy += (real * real) + (imag * imag);
        }

        raw_levels[bar] = 20.0f * log10f(
            1.0f + (sqrtf((energy / (float)count) + MUSIC_FFT_ENERGY_EPS) * MUSIC_FFT_LOG_GAIN));
        if (raw_levels[bar] > frame_peak)
        {
            frame_peak = raw_levels[bar];
        }
    }

    fft_update_bars(raw_levels, frame_peak);
}

static void fft_push_sample(float sample)
{
    s_fft.decim_sum += sample;
    s_fft.decim_count++;

    if (s_fft.decim_count < s_fft.decim_factor)
    {
        return;
    }

    s_time_domain[s_fft.sample_fill++] = s_fft.decim_sum / (float)s_fft.decim_factor;
    s_fft.decim_sum = 0.0f;
    s_fft.decim_count = 0U;

    if (s_fft.sample_fill >= MUSIC_FFT_SIZE)
    {
        fft_run_frame();
        s_fft.sample_fill = 0U;
    }
}

/* ================================================================ 初始化 */
void MusicFFT_Init(void)
{
    uint16_t i;

    if (s_fft.inited)
    {
        return;
    }

    memset(&s_fft, 0, sizeof(s_fft));
    if (arm_rfft_fast_init_f32(&s_fft.fft, MUSIC_FFT_SIZE) != ARM_MATH_SUCCESS)
    {
        log_printf("[FFT] init failed\r\n");
        return;
    }

    for (i = 0U; i < MUSIC_FFT_SIZE; i++)
    {
        s_window[i] = 0.5f - (0.5f * cosf((MUSIC_FFT_TWO_PI * (float)i) / (float)(MUSIC_FFT_SIZE - 1U)));
    }

    s_fft.peak_level = MUSIC_FFT_MIN_PEAK;
    s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
    s_fft.inited = true;
    fft_runtime_reset();
    log_printf("[FFT] init ok size=%u bars=%u\r\n",
               (unsigned)MUSIC_FFT_SIZE, (unsigned)MUSIC_FFT_BAR_COUNT);
}

bool MusicFFT_IsReady(void)
{
    return s_fft.inited;
}

void MusicFFT_Reset(void)
{
    if (!s_fft.inited)
    {
        return;
    }
    fft_runtime_reset();
}

/* ================================================================ MP3 数据源 */
void MusicFFT_Mp3FeedS16(const int16_t *stereo, uint32_t frames, uint32_t sample_rate_hz)
{
    uint32_t i;

    if (!s_ui_active)
    {
        return;
    }
    if (!s_fft.inited || stereo == NULL || frames == 0U || sample_rate_hz == 0U)
    {
        return;
    }

    /* 蓝牙音源激活期间忽略残留的 MP3 解码数据，避免把频谱源抢回 MP3 */
    if (s_fft.source == (uint8_t)MUSIC_FFT_SRC_BT)
    {
        return;
    }

    if ((s_fft.source != (uint8_t)MUSIC_FFT_SRC_MP3) || (s_fft.sample_rate != sample_rate_hz))
    {
        fft_runtime_reset();
        fft_configure_rate(sample_rate_hz);
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_MP3;
    }

    for (i = 0U; i < frames; i++)
    {
        float sample = (float)stereo[i * 2U] * MUSIC_FFT_PCM16_SCALE;

        fft_push_sample(sample);
    }
}

void MusicFFT_Mp3Stop(void)
{
    if (s_fft.source != (uint8_t)MUSIC_FFT_SRC_MP3)
    {
        return;
    }
    s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
    fft_runtime_reset();
}

/* ================================================================ 蓝牙数据源 */
int MusicFFT_BtStart(uint32_t sample_rate_hz)
{
    int rc;

    if (!s_fft.inited)
    {
        return -1;
    }
    if (sample_rate_hz == 0U)
    {
        sample_rate_hz = MUSIC_FFT_BT_DEFAULT_RATE;
    }

    if (s_fft.source == (uint8_t)MUSIC_FFT_SRC_MP3)
    {
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
    }
    I2s3RxBsp_Stop();
    fft_runtime_reset();
    fft_configure_rate(sample_rate_hz);
    s_fft.source = (uint8_t)MUSIC_FFT_SRC_BT;

    if (!s_ui_active)
    {
        /* 息屏时只记录蓝牙数据源，不启动 I2S3 DMA；亮屏后由 SetUiActive(true) 恢复 */
        log_printf("[FFT] bt deferred (screen off)\r\n");
        return 0;
    }

    rc = I2s3RxBsp_Start(sample_rate_hz);
    if (rc != 0)
    {
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
        log_printf("[FFT] bt start failed rc=%d\r\n", rc);
        return -2;
    }

    log_printf("[FFT] bt start rate=%lu\r\n", (unsigned long)sample_rate_hz);
    return 0;
}

void MusicFFT_BtStop(void)
{
    I2s3RxBsp_Stop();
    if (s_fft.source == (uint8_t)MUSIC_FFT_SRC_BT)
    {
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
        fft_runtime_reset();
    }
}

void MusicFFT_BtProcessHalf(uint8_t half_index)
{
    const uint16_t *p;
    uint16_t slots;
    uint16_t slot;

    if (!s_ui_active || !s_fft.inited || half_index > 1U ||
        s_fft.source != (uint8_t)MUSIC_FFT_SRC_BT)
    {
        return;
    }

    p = I2s3RxBsp_GetHalfBuffer(half_index);
    slots = I2s3RxBsp_GetHalfSlots();
    if ((p == NULL) || (slots < 2U))
    {
        return;
    }

    /* 每个立体声帧 = 左右两个 32bit 槽，每个 32bit 槽 = 2 个半字
     * （MSB 半字在前）：[L_MSB,L_LSB,R_MSB,R_LSB]。只取左声道。 */
    for (slot = 0U; (uint16_t)(slot + 1U) < slots; slot += 2U)
    {
        const uint16_t *frame = &p[(uint32_t)slot * 2U];
        uint32_t raw = ((uint32_t)frame[0] << 16) | (uint32_t)frame[1];
        /* Philips 标准 I2S：先左移 1 位把 bit30（样本 MSB）变成符号位，
         * 再算术右移 8 位得到 24bit 有符号样本（16bit 模块同样落在高位）。 */
        int32_t sample24 = (int32_t)(raw << 1) >> 8;

        fft_push_sample((float)sample24 * MUSIC_FFT_BT_SAMPLE_SCALE);
    }
}

void MusicFFT_BtHandleError(void)
{
    if (!s_fft.inited || s_fft.source != (uint8_t)MUSIC_FFT_SRC_BT)
    {
        return;
    }

    I2s3RxBsp_Stop();
    if (!s_ui_active)
    {
        /* 息屏期间不重启 DMA，保留 BT 数据源，亮屏后恢复 */
        return;
    }

    log_printf("[FFT] bt rx error, restart\r\n");
    fft_runtime_reset();
    if (I2s3RxBsp_Start(s_fft.sample_rate) != 0)
    {
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
        log_printf("[FFT] bt restart failed\r\n");
    }
}

/* 息屏/亮屏切换：息屏停止频谱计算与蓝牙 I2S3 接收，亮屏恢复当前数据源。 */
void MusicFFT_SetUiActive(bool active)
{
    bool was_bt;

    if (s_ui_active == active)
    {
        return;
    }
    if (!s_fft.inited)
    {
        s_ui_active = active;
        return;
    }

    taskENTER_CRITICAL();
    was_bt = (s_fft.source == (uint8_t)MUSIC_FFT_SRC_BT);
    s_ui_active = active;
    if (!active && (s_fft.source == (uint8_t)MUSIC_FFT_SRC_MP3))
    {
        /* MP3 频谱在 AudioTask 内计算，置源为 NONE 后 AudioTask 会直接跳过 */
        s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
        fft_runtime_reset();
    }
    taskEXIT_CRITICAL();

    if (!active)
    {
        if (was_bt)
        {
            I2s3RxBsp_Stop();
            taskENTER_CRITICAL();
            fft_runtime_reset();
            taskEXIT_CRITICAL();
        }
        log_printf("[FFT] paused (screen off)\r\n");
    }
    else if (was_bt)
    {
        if (I2s3RxBsp_Start(s_fft.sample_rate) != 0)
        {
            taskENTER_CRITICAL();
            if (s_fft.source == (uint8_t)MUSIC_FFT_SRC_BT)
            {
                s_fft.source = (uint8_t)MUSIC_FFT_SRC_NONE;
            }
            taskEXIT_CRITICAL();
            log_printf("[FFT] bt resume failed\r\n");
        }
        else
        {
            log_printf("[FFT] resumed (screen on)\r\n");
        }
    }
}

bool MusicFFT_IsUiActive(void)
{
    return s_ui_active;
}

/* ================================================================ 查询 */
bool MusicFFT_IsActive(void)
{
    return s_fft.inited && (s_fft.source != (uint8_t)MUSIC_FFT_SRC_NONE);
}

void MusicFFT_GetBars(uint8_t out[MUSIC_FFT_BAR_COUNT])
{
    if (out == NULL)
    {
        return;
    }
    taskENTER_CRITICAL();
    memcpy(out, s_fft.bars, sizeof(s_fft.bars));
    taskEXIT_CRITICAL();
}
