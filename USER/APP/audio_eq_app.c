#include "audio_eq_app.h"

#include <math.h>
#include <string.h>

#define EQ_Q               1.41421356f         /* 1 倍频程带宽 */
#define EQ_CHUNK           64U                 /* 分块处理，浮点缓冲仅 512B */
#define EQ_PI              3.14159265358979f

/* 10 段 ISO 标准中心频率 */
static const uint16_t s_band_hz[AUDIO_EQ_BANDS] = {
    31U, 62U, 125U, 250U, 500U, 1000U, 2000U, 4000U, 8000U, 16000U,
};

/* 预设增益表（dB）：0=Off，1..8 为 8 个主流风格；CUSTOM 行不使用（读 s_custom） */
static const int8_t s_preset_gains[AUDIO_EQ_PRESET_COUNT][AUDIO_EQ_BANDS] = {
    [AUDIO_EQ_OFF]        = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    [AUDIO_EQ_ROCK]       = { 5, 3, 1, 0, -1, -1, 0, 2, 3, 4 },
    [AUDIO_EQ_POP]        = { 0, 1, 2, 2, 0, 0, 1, 2, 2, 2 },
    [AUDIO_EQ_JAZZ]       = { 3, 2, 1, 0, -1, 0, 1, 2, 2, 3 },
    [AUDIO_EQ_CLASSICAL]  = { 4, 3, 2, 1, 0, 0, 0, 1, 2, 3 },
    [AUDIO_EQ_ELECTRONIC] = { 5, 4, 2, 0, 0, 0, 1, 2, 3, 3 },
    [AUDIO_EQ_HIPHOP]     = { 5, 4, 2, 1, 0, 0, 0, 1, 1, 0 },
    [AUDIO_EQ_VOCAL]      = { -1, -1, 0, 1, 2, 3, 3, 2, 1, 0 },
    [AUDIO_EQ_METAL]      = { 4, 3, 1, -1, -2, 0, 2, 3, 4, 4 },
    [AUDIO_EQ_CUSTOM]     = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
};

static const char *const s_preset_names[AUDIO_EQ_PRESET_COUNT] = {
    "Off", "Rock", "Pop", "Jazz", "Classical",
    "Electronic", "Hip-Hop", "Vocal", "Metal", "Custom",
};

static const char *const s_band_names[AUDIO_EQ_BANDS] = {
    "31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k",
};

/* ---- UI 侧状态（仅 UI/初始化任务写，AudioTask 只读版本号触发重算） ---- */
static volatile uint8_t  s_preset = AUDIO_EQ_OFF;
static volatile int8_t   s_custom[AUDIO_EQ_BANDS];
static volatile uint32_t s_req_version = 1U;

/* ---- AudioTask 侧状态 ---- */
static uint32_t s_applied_version;
static uint32_t s_sample_rate = 48000U;
static bool     s_rate_dirty = true;
static bool     s_bypass = true;
static float    s_preamp = 1.f;
static uint8_t  s_on[AUDIO_EQ_BANDS];
static float    s_b0[AUDIO_EQ_BANDS], s_b1[AUDIO_EQ_BANDS], s_b2[AUDIO_EQ_BANDS];
static float    s_a1[AUDIO_EQ_BANDS], s_a2[AUDIO_EQ_BANDS];
static float    s_z1[2][AUDIO_EQ_BANDS], s_z2[2][AUDIO_EQ_BANDS];
static float    s_buf[2][EQ_CHUNK] __attribute__((section(".ccmram")));

void AudioEQ_Init(void)
{
    uint32_t i;

    s_preset = AUDIO_EQ_OFF;
    for (i = 0U; i < AUDIO_EQ_BANDS; i++)
    {
        s_custom[i] = 0;
    }
    s_sample_rate = 48000U;
    s_rate_dirty = true;
    s_req_version++;
    memset(s_z1, 0, sizeof(s_z1));
    memset(s_z2, 0, sizeof(s_z2));
}

void AudioEQ_SetPreset(uint8_t preset)
{
    if (preset >= (uint8_t)AUDIO_EQ_PRESET_COUNT)
    {
        preset = (uint8_t)AUDIO_EQ_OFF;
    }
    if (s_preset != preset)
    {
        s_preset = preset;
        s_req_version++;
    }
}

uint8_t AudioEQ_GetPreset(void)
{
    return s_preset;
}

void AudioEQ_SetCustomGain(uint8_t band, int8_t db)
{
    if (band >= AUDIO_EQ_BANDS)
    {
        return;
    }
    if (db < AUDIO_EQ_GAIN_MIN) db = AUDIO_EQ_GAIN_MIN;
    if (db > AUDIO_EQ_GAIN_MAX) db = AUDIO_EQ_GAIN_MAX;
    if (s_custom[band] != db)
    {
        s_custom[band] = db;
        s_req_version++;
    }
}

int8_t AudioEQ_GetCustomGain(uint8_t band)
{
    return (band < AUDIO_EQ_BANDS) ? s_custom[band] : 0;
}

void AudioEQ_SetSampleRate(uint32_t sample_rate_hz)
{
    if ((sample_rate_hz == 0U) || (sample_rate_hz == s_sample_rate))
    {
        return;
    }
    s_sample_rate = sample_rate_hz;
    s_rate_dirty = true;
}

void AudioEQ_Reset(void)
{
    memset(s_z1, 0, sizeof(s_z1));
    memset(s_z2, 0, sizeof(s_z2));
}

/* 重算 10 段系数（AudioTask 上下文，仅在预设/增益/采样率变化时执行） */
static void eq_recompute(void)
{
    uint8_t preset = s_preset;
    float fs = (float)s_sample_rate;
    float max_gain = 0.f;
    bool any = false;
    uint32_t b;

    if (fs < 8000.f)
    {
        fs = 48000.f;
    }
    memset(s_on, 0, sizeof(s_on));
    for (b = 0U; b < AUDIO_EQ_BANDS; b++)
    {
        int db = (preset == (uint8_t)AUDIO_EQ_CUSTOM)
                     ? (int)s_custom[b]
                     : (int)s_preset_gains[preset][b];
        float f0;
        float w0, sn, cs, alpha, a, inv;

        if (db < AUDIO_EQ_GAIN_MIN) db = AUDIO_EQ_GAIN_MIN;
        if (db > AUDIO_EQ_GAIN_MAX) db = AUDIO_EQ_GAIN_MAX;
        f0 = (float)s_band_hz[b];
        if (2.f * f0 >= fs * 0.95f)
        {
            continue;               /* 采样率过低时该段超出/贴近奈奎斯特，跳过 */
        }
        if (db == 0)
        {
            continue;
        }
        if ((float)db > max_gain)
        {
            max_gain = (float)db;
        }
        /* RBJ Audio EQ Cookbook peaking EQ */
        a = powf(10.f, (float)db / 40.f);
        w0 = 2.f * EQ_PI * f0 / fs;
        sn = sinf(w0);
        cs = cosf(w0);
        alpha = sn / (2.f * EQ_Q);
        inv = 1.f / (1.f + alpha / a);
        s_b0[b] = (1.f + alpha * a) * inv;
        s_b1[b] = (-2.f * cs) * inv;
        s_b2[b] = (1.f - alpha * a) * inv;
        s_a1[b] = (-2.f * cs) * inv;
        s_a2[b] = (1.f - alpha / a) * inv;
        s_on[b] = 1U;
        any = true;
    }

    s_bypass = (preset == (uint8_t)AUDIO_EQ_OFF) || (!any);
    /* 按最大提升量做前级衰减，避免多段提升后 16bit 输出削波 */
    s_preamp = (max_gain > 0.f) ? powf(10.f, -max_gain / 20.f) : 1.f;
    memset(s_z1, 0, sizeof(s_z1));
    memset(s_z2, 0, sizeof(s_z2));
}

void AudioEQ_Process(int16_t *interleaved, uint32_t frames)
{
    uint32_t ver = s_req_version;

    if ((ver != s_applied_version) || s_rate_dirty)
    {
        s_applied_version = ver;
        s_rate_dirty = false;
        eq_recompute();
    }
    if (s_bypass || (interleaved == NULL) || (frames == 0U))
    {
        return;
    }

    while (frames > 0U)
    {
        uint32_t n = (frames > EQ_CHUNK) ? EQ_CHUNK : frames;
        uint32_t i;
        uint32_t b;

        for (i = 0U; i < n; i++)
        {
            s_buf[0][i] = (float)interleaved[2U * i];
            s_buf[1][i] = (float)interleaved[2U * i + 1U];
        }

        for (b = 0U; b < AUDIO_EQ_BANDS; b++)
        {
            float b0, b1, b2, a1, a2;
            int ch;

            if (s_on[b] == 0U)
            {
                continue;
            }
            b0 = s_b0[b];
            b1 = s_b1[b];
            b2 = s_b2[b];
            a1 = s_a1[b];
            a2 = s_a2[b];
            for (ch = 0; ch < 2; ch++)
            {
                float z1 = s_z1[ch][b];
                float z2 = s_z2[ch][b];
                float *x = s_buf[ch];

                for (i = 0U; i < n; i++)
                {
                    float xi = x[i];
                    float y = b0 * xi + z1;

                    z1 = b1 * xi - a1 * y + z2;
                    z2 = b2 * xi - a2 * y;
                    x[i] = y;
                }
                /* 静音后衰减到极小值的历史状态归零，避免次正规数拖慢 FPU */
                if ((z1 > -1e-12f) && (z1 < 1e-12f)) z1 = 0.f;
                if ((z2 > -1e-12f) && (z2 < 1e-12f)) z2 = 0.f;
                s_z1[ch][b] = z1;
                s_z2[ch][b] = z2;
            }
        }

        for (i = 0U; i < n; i++)
        {
            int ch;

            for (ch = 0; ch < 2; ch++)
            {
                float y = s_buf[ch][i] * s_preamp;
                int32_t v;

                if (y > 32767.f) y = 32767.f;
                if (y < -32768.f) y = -32768.f;
                v = (int32_t)(y + ((y >= 0.f) ? 0.5f : -0.5f));
                interleaved[2U * i + (uint32_t)ch] = (int16_t)v;
            }
        }

        interleaved += n * 2U;
        frames -= n;
    }
}

const char *AudioEQ_PresetName(uint8_t preset)
{
    return s_preset_names[(preset < (uint8_t)AUDIO_EQ_PRESET_COUNT) ? preset : 0U];
}

const char *AudioEQ_BandLabel(uint8_t band)
{
    return s_band_names[(band < AUDIO_EQ_BANDS) ? band : 0U];
}
