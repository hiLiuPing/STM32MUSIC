#include "user_AudioTask.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "main.h"
#include "log.h"
#include "minimp3.h"

#include "user_TasksInit.h"
#include "user_AudioTask.h"
#include "user_StorageTask.h"
#include "user_UITask.h"
#include "audio_service.h"
#include "music_event.h"
#include "audio_ring_buffer.h"
#include "audio_i2s_bsp.h"
#include "dac_app.h"
#include "music_fft_app.h"
#include "audio_eq_app.h"

/* 输入缓冲：一帧最大 1441 字节（MPEG1 320kbps/32kHz），4KB 可同时容纳 2~3 帧，
 * 减少跨读边界的搬移与欠流。放 CCM（CPU 专用，不占 SRAM1，DMA 不访问）。 */
#define AUDIO_IN_BUF_SIZE     4096U
#define AUDIO_PROGRESS_MS     500U
#define AUDIO_MAX_SAMPLES_PER_CH   1152U   /* MPEG1 Layer3 每帧最大 1152 样本/声道 */
#define AUDIO_MIX_FRAMES      64U          /* 浮点 EQ/增益分块帧数（64 帧 = 512B 交错 float） */
#define AUDIO_VOL_RAMP_MS     25U          /* 音量变化/起播淡入时长（消除拉链噪声与开机 POP） */

/* 每曲响度归一化（ReplayGain 风格，仅衰减）：同一音量下不同母带响度的歌曲
 * 响度差异可达 6~12dB。每曲开头统计约 2s 有效音频的 RMS，对偏响的曲目施加
 * 最多 -12dB 的平滑衰减，让低档位（如 5%）对各曲目表现更一致。 */
#define AUDIO_NORM_TARGET_RMS      4096U   /* 目标有效值 ≈ -18 dBFS（16bit 满刻度 32768） */
#define AUDIO_NORM_MIN_Q15         8192    /* 最小增益 0.25 = -12dB */
#define AUDIO_NORM_WINDOW_S        2U      /* 有效音频测量时长（秒） */
#define AUDIO_NORM_MAX_S           8U      /* 开头静音时的最长测量时长（秒） */
#define AUDIO_NORM_ACTIVE_TH       128     /* 幅度低于该值视为静音，不计入 RMS */
#define AUDIO_NORM_RAMP_MS         60U     /* 归一化增益生效时的平滑过渡时长 */

enum
{
    DEC_OK = 0,
    DEC_NEED_DATA = 1,
    DEC_EOF = 2,
    DEC_ERROR = -1,
};

typedef enum
{
    AUDIO_STATE_IDLE = 0,
    AUDIO_STATE_WAIT_START,
    AUDIO_STATE_PLAYING,
} audio_state_t;

static audio_state_t s_state = AUDIO_STATE_IDLE;
/* minimp3 解码器持久状态（约 6.5KB），放 CCM RAM；暂存区在 minimp3.h 内同样放 CCM */
static mp3dec_t s_decoder __attribute__((section(".ccmram")));

static uint8_t s_in_buf[AUDIO_IN_BUF_SIZE] __attribute__((section(".ccmram")));
static uint8_t *s_in_ptr = s_in_buf;
static int s_in_left = 0;

/* 解码暂存：16bit 立体声交织 PCM（最多 2304 个 int16 = 4.5KB），放 CCM RAM
 * （CPU 专用，不占 SRAM1，也不会被 DMA 访问）。DMA 半区只放打包后的 32bit 帧。 */
static int16_t s_stage[AUDIO_MAX_SAMPLES_PER_CH * 2U] __attribute__((section(".ccmram")));
static uint32_t s_stage_pos = 0U;
static uint32_t s_stage_count = 0U;
/* 浮点混音块：解码 PCM(int16) → float（归一化）→ EQ（原地 float）→ 音量/响度增益
 * → 32bit I2S 打包。全程 float 直到写入 DMA 半区，避免 EQ 结果被截回 int16。 */
static float s_mix[AUDIO_MIX_FRAMES * 2U] __attribute__((section(".ccmram")));

static uint32_t s_session = 0U;
static uint32_t s_track_id = 0U;
static uint8_t s_prefill = 0U;          /* 0..2 已填充的半区数量 */
static bool s_paused = false;
static bool s_eof_seen = false;
static uint8_t s_drain = 0U;
static uint32_t s_free_mask = 0U;       /* bit0/1: 该半区已被 DMA 释放，待填充 */
static uint32_t s_sample_rate = 0U;
static uint32_t s_bitrate = 0U;
static uint32_t s_decoded_samples = 0U; /* 单声道样本数累计（每声道） */
static uint32_t s_last_progress_ms = 0U;
static uint32_t s_ring_min_used = 0xFFFFFFFFUL;
static uint32_t s_ring_underrun_count = 0U;
static uint32_t s_last_ring_log_ms = 0U;
static uint32_t s_last_logged_rate = 0U;
/* 调试统计：peak 为自上次心跳以来输出样本绝对峰值（增益后）；
 * s_last_hb_ms 心跳时间；s_last_wait_log_ms 等待数据日志节流 */
static uint32_t s_peak = 0U;
static uint32_t s_raw_peak = 0U;
static uint32_t s_last_hb_ms = 0U;
static uint32_t s_last_wait_log_ms = 0U;
static int s_last_logged_chans = 0;
/* 每曲响度归一化状态（增益为线性浮点值，1.0 = 0dB；只衰减不提升） */
static uint64_t s_norm_acc = 0U;        /* Σx²（左右声道合计） */
static uint32_t s_norm_cnt = 0U;        /* 参与统计的样本数 */
static uint32_t s_norm_seen = 0U;       /* 已解码样本数（每声道），用于超时 */
static bool s_norm_measuring = true;
static float s_norm_gain_f = 1.0f;      /* 当前生效的曲目增益 */
static float s_norm_from_f = 1.0f;
static float s_norm_to_f = 1.0f;
static float s_norm_step_f = 0.0f;
static uint32_t s_norm_ramp = 0U;
static uint32_t s_norm_ramp_total = 0U;
/* 软件音量增益（0~100 → (vol/100)^2，线性浮点；变化时 25ms 平滑过渡） */
static float s_vol_gain_f = 0.0f;
static float s_vol_from_f = 0.0f;
static float s_vol_to_f = -1.0f;
static float s_vol_step_f = 0.0f;
static uint32_t s_vol_ramp = 0U;
static uint32_t s_vol_ramp_total = 0U;
static audio_cmd_t s_cmd;
static music_event_t s_evt;
static music_event_t s_evt_drop;

/* ================================================================ 事件/通知 */
static void send_event(uint8_t type, uint32_t value, uint32_t aux)
{
    if (music_evt_queue == NULL)
    {
        return;
    }
    memset(&s_evt, 0, sizeof(s_evt));
    s_evt.type = type;
    s_evt.session = s_session;
    s_evt.track_id = s_track_id;
    s_evt.value = value;
    s_evt.aux = aux;

    if (type == (uint8_t)MUSIC_EVT_PROGRESS)
    {
        /* 进度心跳可丢弃：为 TRACK_END/ERROR 等关键事件预留队列空间。
         * 息屏时 UI 不消费进度事件，若不限制，队列会被进度填满，
         * 曲末的 TRACK_END 入队失败 → 无法自动播放下一首。 */
        if (uxQueueSpacesAvailable(music_evt_queue) <= 2U)
        {
            return;
        }
    }
    else if (uxQueueSpacesAvailable(music_evt_queue) == 0U)
    {
        /* 关键事件不允许丢失：队列满时丢弃一条最旧事件腾位 */
        (void)xQueueReceive(music_evt_queue, &s_evt_drop, 0U);
    }

    if (xQueueSend(music_evt_queue, &s_evt, pdMS_TO_TICKS(5U)) == pdTRUE)
    {
        /* 通知 UI 消费音乐事件；500ms 进度心跳不唤醒息屏中的 UI，
         * 亮屏时 UI 本身处于动画帧循环会照常读取进度。 */
        if ((type != (uint8_t)MUSIC_EVT_PROGRESS) && (UITaskHandle != NULL))
        {
            (void)xTaskNotify(UITaskHandle, UI_NOTIFY_MUSIC_EVT, eSetBits);
        }
    }
}

static int ring_read_current(uint8_t *dst, int max_len)
{
    uint32_t n;
    uint32_t used;

    if (AudioRing_Session() != s_session)
    {
        return 0;
    }
    n = AudioRing_Read(dst, (uint32_t)max_len);
    used = AudioRing_Used();
    if (used < s_ring_min_used)
    {
        s_ring_min_used = used;
    }
    if (n > 0U)
    {
        /* 通知 StorageTask 环形缓冲出现空位，继续读文件 */
        if (StorageTaskHandle != NULL)
        {
            (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_RING, eSetBits);
        }
    }
    else if (!AudioRing_IsEof())
    {
        uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        s_ring_underrun_count++;
        if ((uint32_t)(now_ms - s_last_ring_log_ms) >= 500U)
        {
            s_last_ring_log_ms = now_ms;
            audio_log_printf("[AUDIO] compressed ring underrun count=%lu used=%lu min=%lu\r\n",
                       (unsigned long)s_ring_underrun_count,
                       (unsigned long)used,
                       (unsigned long)s_ring_min_used);
        }
    }
    return (int)n;
}

/* ================================================================ MP3 解码 */
/*
 * 使用 minimp3 解码一帧 MP3（16bit 立体声交织输出到 dst）。
 * 流式输入适配：minimp3 的 mp3dec_decode_frame() 要求整帧数据都在缓冲内，
 * 且从帧头起始、长度恰好为一帧时调用可保持位池（bit reservoir）连续。
 * 因此先用 minimp3_find_frame() 校验帧头并算出整帧字节数：
 *   - 返回 1：整帧已齐，交给 mp3dec_decode_frame() 解码，成功后消费整帧；
 *   - 返回 0：找到同步帧但数据不足，搬移剩余数据并补读；
 *   - 返回 -1：无同步帧，丢弃缓冲重新读取。
 * 解码器状态（IMDCT 重叠、QMF 状态、位池）保存在 s_decoder 中，切歌时清零。
 */
static int decode_one_frame(int16_t *dst, int *out_samples_per_ch)
{
    for (;;)
    {
        int off = 0;
        int frame_bytes = 0;
        int found;
        int n;
        int total_samples;
        mp3dec_frame_info_t info;

        if (s_in_left <= 0)
        {
            int got = ring_read_current(s_in_buf, (int)sizeof(s_in_buf));
            if (got <= 0)
            {
                if (AudioRing_Session() != s_session)
                {
                    return DEC_NEED_DATA;
                }
                if (AudioRing_IsEof())
                {
                    return DEC_EOF;
                }
                return DEC_NEED_DATA;
            }
            s_in_ptr = s_in_buf;
            s_in_left = got;
        }

        found = minimp3_find_frame(s_in_ptr, s_in_left, &off, &frame_bytes);
        if (found < 0)
        {
            /* 缓冲内没有合法帧头（标签/垃圾数据）：只保留末尾 3 字节
             * （可能是被截断的下一帧帧头），其余丢弃后补读数据。 */
            memmove(s_in_buf, s_in_ptr + (s_in_left - 3), 3U);
            s_in_ptr = s_in_buf;
            s_in_left = 3;
            goto need_more;
        }
        if (off > 0)
        {
            s_in_ptr += off;
            s_in_left -= off;
        }
        if (found == 0)
        {
            goto need_more;
        }

        memset(&info, 0, sizeof(info));
        n = mp3dec_decode_frame(&s_decoder, s_in_ptr, frame_bytes, dst, &info);
        if (n <= 0 || info.channels < 1 || info.channels > 2 || info.hz <= 0)
        {
            /* 坏帧（帧头合法但边信息/数据损坏）：丢弃整帧后继续搜索 */
            if (s_in_left > frame_bytes)
            {
                s_in_ptr += frame_bytes;
                s_in_left -= frame_bytes;
            }
            else
            {
                s_in_ptr = s_in_buf;
                s_in_left = 0;
            }
            continue;
        }

        /* 消费已解码的整帧 */
        s_in_ptr += frame_bytes;
        s_in_left -= frame_bytes;

        total_samples = n * info.channels;
        if ((size_t)total_samples > (sizeof(s_stage) / sizeof(s_stage[0])))
        {
            audio_log_printf("[AUDIO] mp3 output too large samples=%d chans=%d\r\n",
                       total_samples, info.channels);
            continue;
        }

        if (info.hz != (int)s_sample_rate)
        {
            s_sample_rate = (uint32_t)info.hz;
            s_bitrate = (uint32_t)info.bitrate_kbps * 1000U;
        }
        else if (s_bitrate == 0U)
        {
            s_bitrate = (uint32_t)info.bitrate_kbps * 1000U;
        }

        if (info.hz != (int)s_last_logged_rate || info.channels != s_last_logged_chans)
        {
            audio_log_printf("[AUDIO] mp3 frame rate=%d chans=%d outputSamps=%d bitrate=%d\r\n",
                       info.hz, info.channels, total_samples, info.bitrate_kbps * 1000);
            s_last_logged_rate = (uint32_t)info.hz;
            s_last_logged_chans = info.channels;
        }

        if (info.channels == 1)
        {
            /* 单声道就地扩展为 L/R 立体声（从后往前搬，避免覆盖源数据） */
            int i;
            for (i = n - 1; i >= 0; i--)
            {
                int16_t v = dst[i];
                dst[2 * i] = v;
                dst[2 * i + 1] = v;
            }
            *out_samples_per_ch = n;
        }
        else
        {
            *out_samples_per_ch = n;
        }
        return DEC_OK;

    need_more:
        /* 把候选帧剩余字节搬到缓冲头部，再从环形缓冲补数据 */
        if (s_in_ptr > s_in_buf && s_in_left > 0)
        {
            memmove(s_in_buf, s_in_ptr, (size_t)s_in_left);
        }
        s_in_ptr = s_in_buf;
        if (s_in_left < 0)
        {
            s_in_left = 0;
        }
        if ((int)sizeof(s_in_buf) <= s_in_left)
        {
            /* 缓冲已满仍凑不出完整帧（帧头损坏或单帧超过缓冲）：丢弃 1 字节重新同步 */
            s_in_ptr++;
            s_in_left--;
            continue;
        }
        {
            int got = ring_read_current(s_in_buf + s_in_left,
                                        (size_t)((int)sizeof(s_in_buf) - s_in_left));
            if (got > 0)
            {
                s_in_left += got;
                continue;
            }
        }
        if (AudioRing_Session() != s_session)
        {
            return DEC_NEED_DATA;
        }
        if (AudioRing_IsEof())
        {
            return DEC_EOF;
        }
        return DEC_NEED_DATA;
    }
}

/* 解码下一帧 MP3 到暂存区（16bit 立体声交织），并重置暂存读取位置。 */
static int decode_next_frame(void)
{
    int samp = 0;
    int rc = decode_one_frame(s_stage, &samp);

    if (rc == DEC_OK)
    {
        if (samp <= 0)
        {
            s_stage_pos = 0U;
            s_stage_count = 0U;
            return DEC_OK;
        }
        if ((uint32_t)samp > AUDIO_MAX_SAMPLES_PER_CH)
        {
            samp = (int)AUDIO_MAX_SAMPLES_PER_CH;
        }
        s_stage_pos = 0U;
        s_stage_count = (uint32_t)samp;
    }
    return rc;
}

/* 软件数字音量（Q15 增益，平方曲线：60%≈-8.9dB，80%≈-3.9dB，100%=0dB）。
 * DAC 保持上电默认最大音量，不写 DAC 寄存器，音量在解码打包时按样本缩放。
 * 增益作用在 32bit I2S 样本上（16bit 样本左对齐），低音量下仍保留完整分辨率。 */

/* 整数开方（用于 RMS 计算） */
static uint32_t audio_isqrt_u32(uint32_t x)
{
    uint32_t r = 0U;
    uint32_t bit = 1UL << 30;

    while (bit > x)
    {
        bit >>= 2;
    }
    while (bit != 0U)
    {
        if (x >= r + bit)
        {
            x -= r + bit;
            r = (r >> 1) + bit;
        }
        else
        {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

/* 测量阶段：累计有效样本能量，窗口满（或超时）后算出曲目衰减增益并启动平滑过渡 */
static void audio_norm_measure(int16_t l, int16_t r, uint32_t rate)
{
    int32_t al = (l < 0) ? -(int32_t)l : (int32_t)l;
    int32_t ar = (r < 0) ? -(int32_t)r : (int32_t)r;
    uint32_t win_samples;
    uint32_t max_samples;

    if (rate == 0U)
    {
        rate = 44100U;
    }
    if ((al >= AUDIO_NORM_ACTIVE_TH) || (ar >= AUDIO_NORM_ACTIVE_TH))
    {
        s_norm_acc += (uint64_t)((uint32_t)al * (uint32_t)al);
        s_norm_acc += (uint64_t)((uint32_t)ar * (uint32_t)ar);
        s_norm_cnt += 2U;
    }
    s_norm_seen++;

    win_samples = rate * AUDIO_NORM_WINDOW_S;
    max_samples = rate * AUDIO_NORM_MAX_S;
    if ((s_norm_cnt < win_samples * 2U) && (s_norm_seen < max_samples))
    {
        return;
    }

    s_norm_measuring = false;
    if (s_norm_cnt >= (rate / 2U) * 2U)     /* 至少 0.5s 有效音频才计算 */
    {
        uint32_t mean = (uint32_t)(s_norm_acc / (uint64_t)s_norm_cnt);
        uint32_t rms = audio_isqrt_u32(mean);
        uint32_t gain_milli = 1000U;

        if (rms > AUDIO_NORM_TARGET_RMS)
        {
            float g = (float)AUDIO_NORM_TARGET_RMS / (float)rms;
            float gmin = (float)AUDIO_NORM_MIN_Q15 / 32768.0f;
            if (g < gmin)
            {
                g = gmin;
            }
            s_norm_from_f = s_norm_gain_f;
            s_norm_to_f = g;
            s_norm_ramp = 0U;
            s_norm_ramp_total = (rate * AUDIO_NORM_RAMP_MS) / 1000U;
            if (s_norm_ramp_total == 0U)
            {
                s_norm_ramp_total = 1U;
            }
            s_norm_step_f = (s_norm_to_f - s_norm_from_f) / (float)s_norm_ramp_total;
            gain_milli = (uint32_t)(g * 1000.0f);
        }
        audio_log_printf("[AUD] norm rms=%lu cnt=%lu gain=%lu\r\n",
                   (unsigned long)rms, (unsigned long)s_norm_cnt,
                   (unsigned long)gain_milli);
    }
}

/* 归一化增益平滑过渡（每样本调用一次，约 60ms 完成，线性浮点插值避免音量突变） */
static void audio_norm_step(void)
{
    if (s_norm_ramp < s_norm_ramp_total)
    {
        s_norm_ramp++;
        if (s_norm_ramp >= s_norm_ramp_total)
        {
            s_norm_gain_f = s_norm_to_f;
        }
        else
        {
            s_norm_gain_f += s_norm_step_f;
        }
    }
}

/* 用户音量增益：目标 = (vol/100)^2（与旧 Q15 平方曲线一致：100%=0dB、50%≈-12dB）。
 * 目标变化时从当前实际增益线性过渡到新目标，避免音量调节瞬间跳变（拉链噪声）。 */
static void audio_vol_set_target(uint32_t rate)
{
    uint32_t vol = DAC_App_GetVolume();
    float target;
    uint32_t n;

    if (vol > 100U)
    {
        vol = 100U;
    }
    target = ((float)vol * (float)vol) / 10000.0f;
    if ((target == s_vol_to_f) && (s_vol_ramp_total != 0U))
    {
        return;
    }
    if (rate == 0U)
    {
        rate = 44100U;
    }
    s_vol_to_f = target;
    s_vol_from_f = s_vol_gain_f;
    n = (rate * AUDIO_VOL_RAMP_MS) / 1000U;
    if (n == 0U)
    {
        n = 1U;
    }
    s_vol_step_f = (s_vol_to_f - s_vol_from_f) / (float)n;
    s_vol_ramp = 0U;
    s_vol_ramp_total = n;
}

static void audio_vol_step(void)
{
    if (s_vol_ramp < s_vol_ramp_total)
    {
        s_vol_ramp++;
        if (s_vol_ramp >= s_vol_ramp_total)
        {
            s_vol_gain_f = s_vol_to_f;
        }
        else
        {
            s_vol_gain_f += s_vol_step_f;
        }
    }
}

/* 浮点样本 → 有符号 32bit（满刻度 ±2^31），带饱和保护避免 wrap 爆音 */
static int32_t audio_f32_to_s32(float y)
{
    if (y >= 2147483647.0f)
    {
        return 2147483647;
    }
    if (y <= -2147483648.0f)
    {
        return (-2147483647 - 1);
    }
    return (int32_t)y;
}

/* 填充一个 DMA 半区：AUDIO_BSP_SAMPLES_PER_CH 个立体声 32bit I2S 帧。
 * 处理链：int16 解码样本 → float 归一化(s_mix) → 10 段 EQ（float 原地）→
 * 用户音量×曲目响度增益（逐样本平滑）→ int32 满刻度 → 两个 16bit 半字。
 * 每帧 4 个半字：[L_MSB, L_LSB, R_MSB, R_LSB]（STM32F4 I2S 先发 MSB，SPI_DR 只
 * 有 16bit，需两次写入）。输出直接保留 32bit 精度（低 16 位携带数字增益的小数位），
 * 不再经过 int16 二次量化。
 * 返回 DEC_OK 表示半区可播放（不足部分已补静音），DEC_NEED_DATA/EOF/ERROR 表示未写入有效音频。 */
static int audio_fill_half(uint16_t *dst)
{
    uint32_t filled = 0U;

    audio_vol_set_target(s_sample_rate);

    while (filled < AUDIO_BSP_SAMPLES_PER_CH)
    {
        uint32_t avail;
        uint32_t need;
        uint32_t done;

        if (s_stage_pos >= s_stage_count)
        {
            int rc = decode_next_frame();
            if (rc != DEC_OK)
            {
                if (filled > 0U)
                {
                    /* 已解出的部分照常播放，剩余补静音 */
                    memset(&dst[filled * AUDIO_BSP_HALFWORDS_PER_SAMPLE], 0,
                           (size_t)(AUDIO_BSP_SAMPLES_PER_CH - filled) *
                               AUDIO_BSP_HALFWORDS_PER_SAMPLE * sizeof(uint16_t));
                    return DEC_OK;
                }
                return rc;
            }
            if (s_stage_count == 0U)
            {
                continue;
            }
        }

        avail = s_stage_count - s_stage_pos;
        need = AUDIO_BSP_SAMPLES_PER_CH - filled;
        if (avail > need)
        {
            avail = need;
        }

        /* 解码后的 MP3 PCM 原样喂给 FFT（取左声道，不受 EQ/音量增益影响） */
        if (s_sample_rate > 0U)
        {
            MusicFFT_Mp3FeedS16(&s_stage[s_stage_pos * 2U], avail, s_sample_rate);
            AudioEQ_SetSampleRate(s_sample_rate);
        }

        /* 分块（64 帧）转 float → EQ → 增益 → 打包，浮点块仅 512B（CCM） */
        done = 0U;
        while (done < avail)
        {
            uint32_t n = avail - done;
            const int16_t *src = &s_stage[(s_stage_pos + done) * 2U];
            uint32_t i;

            if (n > AUDIO_MIX_FRAMES)
            {
                n = AUDIO_MIX_FRAMES;
            }
            for (i = 0U; i < n; i++)
            {
                s_mix[i * 2U] = (float)src[i * 2U] * (1.0f / 32768.0f);
                s_mix[i * 2U + 1U] = (float)src[i * 2U + 1U] * (1.0f / 32768.0f);
            }
            if (s_sample_rate > 0U)
            {
                AudioEQ_ProcessF32(s_mix, n);
            }

            for (i = 0U; i < n; i++)
            {
                int16_t raw_l = src[i * 2U];
                int16_t raw_r = src[i * 2U + 1U];
                uint16_t *p = &dst[(filled + done + i) * AUDIO_BSP_HALFWORDS_PER_SAMPLE];
                uint32_t rl = (raw_l < 0) ? (uint32_t)(-(int32_t)raw_l) : (uint32_t)raw_l;
                uint32_t rr = (raw_r < 0) ? (uint32_t)(-(int32_t)raw_r) : (uint32_t)raw_r;
                uint32_t ul;
                uint32_t ur;
                uint32_t al;
                uint32_t ar;
                int32_t sl;
                int32_t sr;
                float gain;

                if (s_norm_measuring)
                {
                    audio_norm_measure(raw_l, raw_r, s_sample_rate);
                }
                else
                {
                    audio_norm_step();
                }
                audio_vol_step();

                /* 总增益 = 用户音量增益 × 曲目响度归一化增益（两者 ≤1，浮点逐样本平滑） */
                gain = s_vol_gain_f * s_norm_gain_f;
                sl = audio_f32_to_s32(s_mix[i * 2U] * gain * 2147483648.0f);
                sr = audio_f32_to_s32(s_mix[i * 2U + 1U] * gain * 2147483648.0f);

                /* 打包用的 ul/ur 必须是补码位模式；只有峰值统计 al/ar 取绝对值。
                 * （此前误把绝对值当补码写进 I2S，导致负半周被翻正 → 全波整流失真） */
                ul = (uint32_t)sl;
                ur = (uint32_t)sr;
                al = ((sl < 0) ? ((uint32_t)(-(sl + 1)) + 1U) : (uint32_t)sl) >> 16;
                ar = ((sr < 0) ? ((uint32_t)(-(sr + 1)) + 1U) : (uint32_t)sr) >> 16;

                if (al > s_peak)
                {
                    s_peak = al;
                }
                if (ar > s_peak)
                {
                    s_peak = ar;
                }
                if (rl > s_raw_peak)
                {
                    s_raw_peak = rl;
                }
                if (rr > s_raw_peak)
                {
                    s_raw_peak = rr;
                }
                p[0] = (uint16_t)(ul >> 16);        /* L_MSB */
                p[1] = (uint16_t)(ul & 0xFFFFU);    /* L_LSB */
                p[2] = (uint16_t)(ur >> 16);        /* R_MSB */
                p[3] = (uint16_t)(ur & 0xFFFFU);    /* R_LSB */
            }
            done += n;
        }

        filled += avail;
        s_stage_pos += avail;
        s_decoded_samples += avail;

        /* 进度事件（约 500ms 一次） */
        {
            uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
            if (s_sample_rate > 0U && (uint32_t)(now_ms - s_last_progress_ms) >= AUDIO_PROGRESS_MS)
            {
                uint32_t pos_ms = (uint32_t)(((uint64_t)s_decoded_samples * 1000ULL) / s_sample_rate);
                s_last_progress_ms = now_ms;
                send_event((uint8_t)MUSIC_EVT_PROGRESS, pos_ms, s_bitrate);
            }
        }
    }
    return DEC_OK;
}

/* ================================================================ 播放控制 */
/* 按当前输出状态同步 DAC 静音：只有 PLAYING 且未暂停才解除静音。
 * DAC 发送失败会把自己标记为未就绪，主循环的 DAC 重试流程恢复后会再次调用本函数。 */
static void audio_update_mute(void)
{
    bool want_mute = !(s_state == AUDIO_STATE_PLAYING && !s_paused);
    int rc = DAC_App_SetMute(want_mute);

    audio_log_printf("[AUD] mute=%u st=%u pz=%u rc=%d\r\n",
               want_mute ? 1U : 0U, (unsigned)s_state,
               s_paused ? 1U : 0U, rc);
    if (rc != 0)
    {
        audio_log_printf("[AUDIO] dac mute=%u failed rc=%d ready=%u\r\n",
                   want_mute ? 1U : 0U, rc, DAC_App_IsReady() ? 1U : 0U);
    }
}

static void audio_finish_track(bool is_error, int code)
{
    /* 顺序：先切到静音状态并让 DAC 软静音（带斜坡）+ 拉低 HPEN，再停 I2S DMA。
     * 反过来会在 DAC 仍输出非零电平时骤停 BCLK，产生曲末/异常退出 POP。 */
    s_state = AUDIO_STATE_IDLE;
    s_free_mask = 0U;
    s_prefill = 0U;
    s_eof_seen = false;
    s_drain = 0U;
    audio_update_mute();
    AudioBsp_Stop();
    MusicFFT_Mp3Stop();
    AudioEQ_Reset();
    audio_log_printf("[AUDIO] track finish s=%lu err=%d code=%d ring_min=%lu ring_und=%lu dma_err=%lu i2s_und=%lu\r\n",
               (unsigned long)s_session, is_error ? 1 : 0, code,
               (unsigned long)s_ring_min_used,
               (unsigned long)s_ring_underrun_count,
               (unsigned long)AudioBsp_GetDmaErrorCount(),
               (unsigned long)AudioBsp_GetUnderrunCount());
    if (is_error)
    {
        send_event((uint8_t)MUSIC_EVT_ERROR, (uint32_t)code, 0U);
    }
    else
    {
        send_event((uint8_t)MUSIC_EVT_TRACK_END, 0U, 0U);
    }
}

static void audio_start_new(const audio_cmd_t *cmd)
{
    s_session = cmd->session;
    s_track_id = cmd->track_id;
    s_state = AUDIO_STATE_WAIT_START;
    s_paused = false;

    /* 切歌关键顺序：先把状态置为 WAIT_START 并让 DAC 软静音（斜坡淡出）+ 拉低 HPEN，
     * 等输出真正静默后再停 I2S DMA。若先停 I2S，BCLK 在输出非零电平时骤停，
     * 即使 0x0E 的 mute_on_lock 生效也需要失锁检测时间，耳放端仍会听到“啪”的切歌 POP。 */
    audio_update_mute();

    AudioBsp_Stop();
    MusicFFT_Mp3Stop();
    AudioEQ_Reset();

    s_prefill = 0U;
    s_eof_seen = false;
    s_drain = 0U;
    s_free_mask = 0U;
    s_sample_rate = 0U;
    s_bitrate = 0U;
    s_decoded_samples = 0U;
    s_peak = 0U;
    s_raw_peak = 0U;
    s_last_progress_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    s_last_hb_ms = s_last_progress_ms;
    s_in_ptr = s_in_buf;
    s_in_left = 0;
    s_stage_pos = 0U;
    s_stage_count = 0U;
    s_ring_min_used = 0xFFFFFFFFUL;
    s_ring_underrun_count = 0U;
    s_last_ring_log_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    s_last_wait_log_ms = s_last_ring_log_ms;
    s_last_logged_rate = 0U;
    s_last_logged_chans = 0;

    /* 重置每曲响度归一化测量状态（新曲从头测量） */
    s_norm_acc = 0U;
    s_norm_cnt = 0U;
    s_norm_seen = 0U;
    s_norm_measuring = true;
    s_norm_gain_f = 1.0f;
    s_norm_from_f = 1.0f;
    s_norm_to_f = 1.0f;
    s_norm_step_f = 0.0f;
    s_norm_ramp = 0U;
    s_norm_ramp_total = 0U;
    /* 音量增益从 0 开始：预填充阶段做 25ms 淡入，DMA 启动瞬间从静音平滑进入，
     * 消除 HPEN 拉高时的开机"啪"声与首帧突变。 */
    s_vol_gain_f = 0.0f;
    s_vol_from_f = 0.0f;
    s_vol_to_f = -1.0f;
    s_vol_step_f = 0.0f;
    s_vol_ramp = 0U;
    s_vol_ramp_total = 0U;

    /* 重置 minimp3 解码器（清除上一曲残留的位池/IMDCT 重叠/QMF 状态） */
    memset(&s_decoder, 0, sizeof(s_decoder));
    mp3dec_init(&s_decoder);
    audio_log_printf("[AUD] new s=%lu trk=%lu vol=%u ring_s=%lu\r\n",
               (unsigned long)s_session, (unsigned long)s_track_id,
               (unsigned)DAC_App_GetVolume(), (unsigned long)AudioRing_Session());
}

static void audio_stop(void)
{
    s_state = AUDIO_STATE_IDLE;
    s_prefill = 0U;
    s_free_mask = 0U;
    s_eof_seen = false;
    s_drain = 0U;
    s_paused = false;
    /* 先静音再停 I2S，避免停时钟 POP */
    audio_update_mute();
    AudioBsp_Stop();
    MusicFFT_Mp3Stop();
    AudioEQ_Reset();
}

/* 预填充两个半区后启动 DMA；等待环形缓冲数据时保持 WAIT_START 状态 */
static void audio_prefill_step(void)
{
    int rc;

#if AUDIO_BSP_ACTIVE_TEST_PATTERN != AUDIO_BSP_TEST_PATTERN_DISABLED
    if (s_prefill == 0U)
    {
        s_sample_rate = 48000U;
        AudioBsp_FillTestPattern(AUDIO_BSP_ACTIVE_TEST_PATTERN, s_sample_rate);
        if (AudioBsp_Config(s_sample_rate) != 0)
        {
            audio_finish_track(true, -46);
            return;
        }
        s_prefill = 2U;
        send_event((uint8_t)MUSIC_EVT_TRACK_STARTED, s_sample_rate, 0U);
    }
#else

    if (s_prefill == 0U)
    {
        uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

        if (AudioRing_Session() != s_session)
        {
            if ((uint32_t)(now_ms - s_last_wait_log_ms) >= 300U)
            {
                s_last_wait_log_ms = now_ms;
                audio_log_printf("[AUD] pre0 wait ring s=%lu ring_s=%lu\r\n",
                           (unsigned long)s_session,
                           (unsigned long)AudioRing_Session());
            }
            return;
        }
        rc = audio_fill_half(AudioBsp_GetBuffer(0U));
        if (rc == DEC_NEED_DATA)
        {
            if ((uint32_t)(now_ms - s_last_wait_log_ms) >= 300U)
            {
                s_last_wait_log_ms = now_ms;
                audio_log_printf("[AUD] pre0 need data s=%lu ring=%lu\r\n",
                           (unsigned long)s_session,
                           (unsigned long)AudioRing_Used());
            }
            return;
        }
        if (rc != DEC_OK)
        {
            audio_log_printf("[AUD] pre0 fail rc=%d ring=%lu\r\n", rc,
                       (unsigned long)AudioRing_Used());
            audio_finish_track(true, -40);
            return;
        }
        if (s_sample_rate == 0U)
        {
            audio_log_printf("[AUD] pre0 no rate rc=%d\r\n", rc);
            audio_finish_track(true, -41);
            return;
        }
        audio_log_printf("[AUD] pre0 ok rate=%lu peak=%lu\r\n",
                   (unsigned long)s_sample_rate, (unsigned long)s_peak);
        if (AudioBsp_Config(s_sample_rate) != 0)
        {
            audio_log_printf("[AUD] cfg fail rate=%lu\r\n", (unsigned long)s_sample_rate);
            audio_finish_track(true, -42);
            return;
        }
        s_prefill = 1U;
    }

    if (s_prefill == 1U)
    {
        uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

        rc = audio_fill_half(AudioBsp_GetBuffer(1U));
        if (rc == DEC_NEED_DATA)
        {
            if ((uint32_t)(now_ms - s_last_wait_log_ms) >= 300U)
            {
                s_last_wait_log_ms = now_ms;
                audio_log_printf("[AUD] pre1 need data s=%lu ring=%lu\r\n",
                           (unsigned long)s_session,
                           (unsigned long)AudioRing_Used());
            }
            return;
        }
        if (rc == DEC_EOF)
        {
            memset(AudioBsp_GetBuffer(1U), 0,
                   (size_t)AUDIO_BSP_HALFWORDS_PER_HALF * sizeof(uint16_t));
            s_eof_seen = true;
            s_drain = 1U;
            audio_log_printf("[AUD] pre1 eof s=%lu\r\n", (unsigned long)s_session);
        }
        else if (rc != DEC_OK)
        {
            audio_log_printf("[AUD] pre1 fail rc=%d\r\n", rc);
            audio_finish_track(true, -43);
            return;
        }
        audio_log_printf("[AUD] pre1 ok rc=%d peak=%lu\r\n", rc, (unsigned long)s_peak);
        s_prefill = 2U;
    }
#endif

    if (s_prefill == 2U)
    {
        uint8_t vol = DAC_App_GetVolume();
        uint32_t gain_milli;

        if (vol > 100U)
        {
            vol = 100U;
        }
        gain_milli = ((uint32_t)vol * (uint32_t)vol * 1000UL) / 10000UL;
        if (AudioBsp_Start() != 0)
        {
            audio_log_printf("[AUD] start fail\r\n");
            audio_finish_track(true, -44);
            return;
        }
        /* 置 PLAYING 并清半区标记后先等 DAC DPLL 对刚启动的 I2S 时钟锁定，再解除静音/拉高 HPEN：
         * 失锁期间 0x0E 的 soft_start_on_lock 把 DAC 输出强制拉低，若耳放已使能（HPEN 高），
         * 锁定瞬间从低电平恢复会产生轻微“哒”声。等待期间 DMA 中断照常记录半区完成
         * （等待时间 < DMA 缓冲 42~46ms），返回主循环后正常补数，不会丢半区。 */
        s_state = AUDIO_STATE_PLAYING;
        s_free_mask = 0U;
        s_last_hb_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        (void)DAC_App_WaitLock(30U);
        audio_update_mute();    /* 锁定后再解除静音（软静音复位 + HPEN 拉高） */
        audio_log_printf("[AUD] playing s=%lu rate=%lu vol=%u gain_milli=%lu pk=%lu raw=%lu\r\n",
                   (unsigned long)s_session, (unsigned long)s_sample_rate,
                   (unsigned)vol, (unsigned long)gain_milli,
                   (unsigned long)s_peak, (unsigned long)s_raw_peak);
        DAC_App_LogPins();
        send_event((uint8_t)MUSIC_EVT_TRACK_STARTED, s_sample_rate, s_bitrate);
    }
}

static void audio_refill_halves(void)
{
    while (s_free_mask != 0U)
    {
        uint8_t half = ((s_free_mask & 1UL) != 0U) ? 0U : 1U;
        uint32_t bit = 1UL << half;
        uint16_t *buf = AudioBsp_GetBuffer(half);

        if (s_eof_seen)
        {
            /* 曲末：静音填充剩余的 DMA 半周期，播完缓冲区里最后一帧后停止 */
            memset(buf, 0, (size_t)AUDIO_BSP_HALFWORDS_PER_HALF * sizeof(uint16_t));
            s_free_mask &= ~bit;
            if (s_drain > 0U)
            {
                s_drain--;
            }
            if (s_drain == 0U)
            {
                audio_finish_track(false, 0);
                break;
            }
            continue;
        }

        {
            int rc = audio_fill_half(buf);
            if (rc == DEC_OK)
            {
                s_free_mask &= ~bit;
            }
            else if (rc == DEC_NEED_DATA)
            {
                /* 环形缓冲暂时为空：保留待填充标记，等新数据通知后重试
                 * （此时 DMA 仍循环旧数据，可能短暂重复） */
                uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
                if ((uint32_t)(now_ms - s_last_wait_log_ms) >= 300U)
                {
                    s_last_wait_log_ms = now_ms;
                    audio_log_printf("[AUD] refill wait s=%lu half=%u fm=%lu ring=%lu\r\n",
                               (unsigned long)s_session, (unsigned)half,
                               (unsigned long)s_free_mask,
                               (unsigned long)AudioRing_Used());
                }
                break;
            }
            else if (rc == DEC_EOF)
            {
                memset(buf, 0, (size_t)AUDIO_BSP_HALFWORDS_PER_HALF * sizeof(uint16_t));
                s_free_mask &= ~bit;
                s_eof_seen = true;
                s_drain = 1U;
                audio_log_printf("[AUD] refill eof s=%lu half=%u\r\n",
                           (unsigned long)s_session, (unsigned)half);
                break;
            }
            else
            {
                audio_log_printf("[AUD] decode error rc=%d half=%u\r\n", rc, (unsigned)half);
                audio_finish_track(true, -45);
                break;
            }
        }
    }
}

/* 返回 true 表示输出通道被重建/停止，调用方应丢弃本轮残留的 DMA 半区通知 */
static bool handle_cmd(const audio_cmd_t *cmd)
{
    bool transport_changed = false;

    switch ((audio_cmd_type_t)cmd->type)
    {
    case AUDIO_CMD_START:
        audio_log_printf("[AUDIO] start session=%lu track=%lu cur=%lu st=%u pz=%u\r\n",
                   (unsigned long)cmd->session, (unsigned long)cmd->track_id,
                   (unsigned long)s_session, (unsigned)s_state,
                   s_paused ? 1U : 0U);
        audio_start_new(cmd);
        transport_changed = true;
        break;
    case AUDIO_CMD_STOP:
        /* 允许 MusicMgr_Stop 使用“递增后的新 session”，但忽略来自旧会话的滞后停止 */
        if (cmd->session != 0U && (int32_t)(cmd->session - s_session) < 0)
        {
            audio_log_printf("[AUDIO] ignore stale stop session=%lu cur=%lu\r\n",
                       (unsigned long)cmd->session, (unsigned long)s_session);
            break;
        }
        audio_log_printf("[AUDIO] stop session=%lu cur=%lu st=%u\r\n",
                   (unsigned long)cmd->session, (unsigned long)s_session,
                   (unsigned)s_state);
        audio_stop();
        transport_changed = true;
        break;
    case AUDIO_CMD_PAUSE:
        if (cmd->session != 0U && cmd->session != s_session)
        {
            audio_log_printf("[AUD] ignore stale pause s=%lu cur=%lu\r\n",
                       (unsigned long)cmd->session, (unsigned long)s_session);
            break;
        }
        if (s_state == AUDIO_STATE_PLAYING || s_state == AUDIO_STATE_WAIT_START)
        {
            if (!s_paused)
            {
                s_paused = true;
                MusicFFT_Mp3Stop();
                audio_log_printf("[AUDIO] pause session=%lu st=%u\r\n",
                           (unsigned long)s_session, (unsigned)s_state);
                audio_update_mute();
            }
        }
        break;
    case AUDIO_CMD_RESUME:
        if (cmd->session != 0U && cmd->session != s_session)
        {
            audio_log_printf("[AUD] ignore stale resume s=%lu cur=%lu\r\n",
                       (unsigned long)cmd->session, (unsigned long)s_session);
            break;
        }
        if (s_paused)
        {
            s_paused = false;
            audio_log_printf("[AUDIO] resume session=%lu state=%d\r\n",
                       (unsigned long)s_session, (int)s_state);
            audio_update_mute();
        }
        else
        {
            audio_log_printf("[AUD] resume ignored: not paused s=%lu\r\n",
                       (unsigned long)s_session);
        }
        break;
    case AUDIO_CMD_SET_VOLUME:
    {
        uint8_t v = (uint8_t)((cmd->arg32 > 100U) ? 100U : cmd->arg32);
        DAC_App_SetVolume(v);
        audio_log_printf("[AUDIO] volume=%u gain_milli=%lu\r\n", (unsigned)v,
                   (unsigned long)(((uint32_t)v * (uint32_t)v * 1000UL) / 10000UL));
        break;
    }
    default:
        break;
    }
    return transport_changed;
}

/* ================================================================ DMA ISR 回调 */
void AudioBsp_DmaHalfIsr(void)
{
    BaseType_t woken = pdFALSE;

    /* 仅播放中且未暂停才唤醒任务补数据；暂停/空闲时 DMA 中断不再唤醒 CPU 任务 */
    if ((AudioTaskHandle != NULL) && (s_state == AUDIO_STATE_PLAYING) && !s_paused)
    {
        (void)xTaskNotifyFromISR(AudioTaskHandle, AUDIO_NOTIFY_HALF0, eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

void AudioBsp_DmaFullIsr(void)
{
    BaseType_t woken = pdFALSE;

    if ((AudioTaskHandle != NULL) && (s_state == AUDIO_STATE_PLAYING) && !s_paused)
    {
        (void)xTaskNotifyFromISR(AudioTaskHandle, AUDIO_NOTIFY_HALF1, eSetBits, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

/* ================================================================ 任务入口 */
void AudioTask(void *argument)
{
    (void)argument;

    User_Tasks_WaitForHardwareReady();

    if (AudioBsp_Init() != 0)
    {
        audio_log_printf("[AUDIO] i2s bsp init failed\r\n");
    }
    /* DAC 已由 HardwareInitTask 完成初始化；仅未就绪时才重试，避免这里重新
     * 切回 MP3 通道覆盖 UI 启动时恢复的蓝牙音源设置。 */
    if (!DAC_App_IsReady())
    {
        if (DAC_App_Init() != 0)
        {
            audio_log_printf("[AUDIO] dac app init failed (will retry)\r\n");
        }
    }
    memset(&s_decoder, 0, sizeof(s_decoder));
    mp3dec_init(&s_decoder);
    audio_log_printf("[AUDIO] task start, decoder ready (minimp3)\r\n");
    DAC_App_LogPins();
    s_last_hb_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

    for (;;)
    {
        uint32_t bits = 0U;
        bool transport_changed = false;

        /* 纯事件驱动：命令发送方置 AUDIO_NOTIFY_CMD，StorageTask 置 AUDIO_NOTIFY_RING，
         * DMA 半区 ISR 置 AUDIO_NOTIFY_HALF0/1；空闲/等待数据时无限期阻塞，无周期轮询。 */
        (void)xTaskNotifyWait(0U, 0xFFFFFFFFUL, &bits, portMAX_DELAY);

        if (audio_cmd_queue != NULL)
        {
            while (xQueueReceive(audio_cmd_queue, &s_cmd, 0U) == pdTRUE)
            {
                if (handle_cmd(&s_cmd))
                {
                    transport_changed = true;
                }
            }
        }

        if (transport_changed)
        {
            /* 切歌/停止前残留的半区完成通知属于旧 DMA 周期，不能用来填充新半区 */
            bits &= ~(AUDIO_NOTIFY_HALF0 | AUDIO_NOTIFY_HALF1);
        }

        DAC_App_Process();

        /* DAC 引脚未就绪（异常路径）时在下次事件唤醒时重试初始化 */
        if (!DAC_App_IsReady())
        {
            if (DAC_App_Init() == 0)
            {
                audio_log_printf("[AUDIO] dac re-init ok, ready\r\n");
                DAC_App_SetVolume(DAC_App_GetVolume());
                audio_update_mute();
            }
        }

        AudioBsp_PollErrors();

        if (s_state == AUDIO_STATE_WAIT_START)
        {
            if (!s_paused)
            {
                audio_prefill_step();
            }
        }
        else if (s_state == AUDIO_STATE_PLAYING)
        {
            if (!s_paused)
            {
                if ((bits & AUDIO_NOTIFY_HALF0) != 0U)
                {
                    s_free_mask |= 1UL;
                }
                if ((bits & AUDIO_NOTIFY_HALF1) != 0U)
                {
                    s_free_mask |= 2UL;
                }
                if (s_free_mask != 0U)
                {
                    audio_refill_halves();
                }
            }
        }

        /* 播放心跳（每 1s）：DMA 半区/全区中断计数、当前输出峰值、环形缓冲余量，
         * 用于确认 DMA 是否真的在循环搬运、输出数据是否非零、以及是否欠流。 */
        if (s_state == AUDIO_STATE_PLAYING && !s_paused)
        {
            uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
            if ((uint32_t)(now_ms - s_last_hb_ms) >= 1000U)
            {
                s_last_hb_ms = now_ms;
                audio_log_printf("[AUD] hb s=%lu h=%lu/%lu ig=%lu pk=%lu raw=%lu r=%lu fm=%lu\r\n",
                           (unsigned long)s_session,
                           (unsigned long)AudioBsp_GetHalfIsrCount(),
                           (unsigned long)AudioBsp_GetFullIsrCount(),
                           (unsigned long)AudioBsp_GetIsrIgnoredCount(),
                           (unsigned long)s_peak,
                           (unsigned long)s_raw_peak,
                           (unsigned long)AudioRing_Used(),
                           (unsigned long)s_free_mask);
                s_peak = 0U;
                s_raw_peak = 0U;
            }
        }
    }
}
