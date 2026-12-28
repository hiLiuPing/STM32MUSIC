#include "user_AudioTask.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "main.h"
#include "log.h"
#include "mp3dec.h"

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

/* 输入缓冲：一帧最大 1441 字节（MPEG1 320kbps/32kHz），4KB 可同时容纳 2~3 帧，
 * 减少跨读边界的搬移与欠流。放 CCM（CPU 专用，不占 SRAM1，DMA 不访问）。 */
#define AUDIO_IN_BUF_SIZE     4096U
#define AUDIO_PROGRESS_MS     500U
#define AUDIO_MAX_SAMPLES_PER_CH   1152U   /* MPEG1 Layer3 每帧最大 1152 样本/声道 */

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
static HMP3Decoder s_decoder = NULL;

static uint8_t s_in_buf[AUDIO_IN_BUF_SIZE] __attribute__((section(".ccmram")));
static uint8_t *s_in_ptr = s_in_buf;
static int s_in_left = 0;

/* 解码暂存：16bit 立体声交织 PCM（最多 2304 个 int16 = 4.5KB），放 CCM RAM
 * （CPU 专用，不占 SRAM1，也不会被 DMA 访问）。DMA 半区只放打包后的 32bit 帧。 */
static int16_t s_stage[AUDIO_MAX_SAMPLES_PER_CH * 2U] __attribute__((section(".ccmram")));
static uint32_t s_stage_pos = 0U;
static uint32_t s_stage_count = 0U;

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
static audio_cmd_t s_cmd;
static music_event_t s_evt;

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
 * 解码一帧 MP3。参考 Pebby-Player 的做法：
 *  1) 先找同步字并用 MP3GetNextFrameInfo 校验帧头；
 *  2) 计算整帧字节数，确认整帧（含 main data）都在输入缓冲内才调用 MP3Decode；
 *  3) 数据不足时只搬移剩余字节并补数据，不消费帧头。
 * Helix 的 MP3Decode 在返回 ERR_MP3_INDATA_UNDERFLOW 之前已经把 inbuf/bytesLeft
 * 推进过帧头+边信息，若不先保证整帧完整，重试会把 main data 当同步字继续解析，
 * 产生大量假帧 -> 输出噪声/杂音；旧实现正是这样写的。
 */
static int decode_one_frame(int16_t *dst, int *out_samples_per_ch)
{
    for (;;)
    {
        int off;
        uint8_t *p;
        int left;
        int err;
        MP3FrameInfo info;
        int total_samples;
        int frame_bytes;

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

        off = MP3FindSyncWord(s_in_ptr, s_in_left);
        if (off < 0)
        {
            s_in_ptr = s_in_buf;
            s_in_left = 0;
            continue;
        }
        if (off > 0)
        {
            s_in_ptr += off;
            s_in_left -= off;
        }

        /* 帧头至少 4 字节，不足先补数据 */
        if (s_in_left < 4)
        {
            goto need_more;
        }

        if (MP3GetNextFrameInfo(s_decoder, &info, s_in_ptr) != ERR_MP3_NONE ||
            info.layer != 3 || info.nChans <= 0 || info.samprate <= 0 || info.bitrate <= 0)
        {
            /* 假同步字：前进 1 字节继续搜索 */
            s_in_ptr++;
            s_in_left--;
            continue;
        }

        /* 整帧字节数（帧头+CRC+边信息+main data，标准 144/72 公式 + padding） */
        frame_bytes = ((info.version == MPEG1) ? 144 : 72) * info.bitrate / info.samprate +
                      (int)((s_in_ptr[2] >> 1) & 0x01U);
        if (frame_bytes < 24 || s_in_left < frame_bytes)
        {
            goto need_more;
        }

        p = s_in_ptr;
        left = s_in_left;
        err = MP3Decode(s_decoder, &p, &left, dst, 0);
        if (err == ERR_MP3_NONE)
        {
            s_in_ptr = p;
            s_in_left = left;

            MP3GetLastFrameInfo(s_decoder, &info);
            total_samples = info.outputSamps;
            if (total_samples <= 0 || info.nChans <= 0 || info.samprate <= 0)
            {
                continue;
            }

            if ((size_t)total_samples > (sizeof(s_stage) / sizeof(s_stage[0])))
            {
                audio_log_printf("[AUDIO] mp3 output too large samples=%d chans=%d\r\n",
                           total_samples, info.nChans);
                continue;
            }

            if (info.samprate != (int)s_sample_rate)
            {
                s_sample_rate = (uint32_t)info.samprate;
                s_bitrate = (uint32_t)info.bitrate;
            }
            else if (s_bitrate == 0U)
            {
                s_bitrate = (uint32_t)info.bitrate;
            }

            if (info.nChans != 1 && info.nChans != 2)
            {
                audio_log_printf("[AUDIO] unsupported channel count=%d\r\n", info.nChans);
                continue;
            }

            if (info.samprate != (int)s_last_logged_rate || info.nChans != s_last_logged_chans)
            {
                audio_log_printf("[AUDIO] mp3 frame rate=%d chans=%d outputSamps=%d bitrate=%d\r\n",
                           info.samprate, info.nChans, info.outputSamps, info.bitrate);
                s_last_logged_rate = (uint32_t)info.samprate;
                s_last_logged_chans = info.nChans;
            }

            if (info.nChans == 1)
            {
                /* 单声道就地扩展为 L/R 立体声 */
                int i;
                for (i = total_samples - 1; i >= 0; i--)
                {
                    int16_t v = dst[i];
                    dst[2 * i] = v;
                    dst[2 * i + 1] = v;
                }
                *out_samples_per_ch = total_samples;
            }
            else
            {
                if ((total_samples & 1) != 0)
                {
                    audio_log_printf("[AUDIO] invalid stereo outputSamps=%d\r\n", total_samples);
                    continue;
                }
                *out_samples_per_ch = total_samples / 2;
            }
            return DEC_OK;
        }

        if (err == ERR_MP3_INDATA_UNDERFLOW)
        {
            /* 整帧已在缓冲内，正常不应触发；保守地不消费当前帧，等更多数据 */
            goto need_more;
        }

        if (err == ERR_MP3_MAINDATA_UNDERFLOW)
        {
            /* 起始于半帧/比特池未预热：本帧 main data 已被 Helix 收进 mainBuf，
             * 跳过本帧（p/left 已指向下一帧）继续解码 */
            if (p > s_in_buf && p <= s_in_buf + sizeof(s_in_buf) && left >= 0)
            {
                s_in_ptr = p;
                s_in_left = left;
            }
            else if (s_in_left > 1)
            {
                s_in_ptr++;
                s_in_left--;
            }
            else
            {
                s_in_ptr = s_in_buf;
                s_in_left = 0;
            }
            continue;
        }

        /* 其它坏帧错误：丢弃 1 字节重新搜索同步字 */
        if (s_in_left > 1)
        {
            s_in_ptr++;
            s_in_left--;
        }
        else
        {
            s_in_ptr = s_in_buf;
            s_in_left = 0;
        }
        continue;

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
            /* 缓冲已满仍凑不出完整帧（帧头损坏）：丢弃 1 字节重新同步 */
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
 * DAC 保持上电默认最大音量，不写 DAC 寄存器，音量在解码打包时按样本缩放。 */
static int16_t audio_apply_gain(int16_t sample, int32_t gain_q15)
{
    if (gain_q15 >= 32767)
    {
        return sample;
    }
    return (int16_t)(((int32_t)sample * gain_q15) >> 15);
}

/* 填充一个 DMA 半区：AUDIO_BSP_SAMPLES_PER_CH 个立体声 32bit I2S 帧。
 * 每帧 4 个半字：[L_MSB, L_LSB, R_MSB, R_LSB]（STM32F4 I2S 先发 MSB，SPI_DR 只
 * 有 16bit，需两次写入）。16bit 解码样本直接作为高 16 位（左移 16 位），低 16 位补 0。
 * 返回 DEC_OK 表示半区可播放（不足部分已补静音），DEC_NEED_DATA/EOF/ERROR 表示未写入有效音频。 */
static int audio_fill_half(uint16_t *dst)
{
    uint32_t filled = 0U;
    uint32_t vol = DAC_App_GetVolume();
    int32_t gain_q15;

    if (vol > 100U)
    {
        vol = 100U;
    }
    gain_q15 = (int32_t)((vol * vol * 32767UL) / 10000UL);
    if (gain_q15 > 32767)
    {
        gain_q15 = 32767;
    }

    while (filled < AUDIO_BSP_SAMPLES_PER_CH)
    {
        uint32_t avail;
        uint32_t need;
        uint32_t i;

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

        /* 解码后的 MP3 PCM 原样喂给 FFT（取左声道，不受软件音量增益影响） */
        if (s_sample_rate > 0U)
        {
            MusicFFT_Mp3FeedS16(&s_stage[s_stage_pos * 2U], avail, s_sample_rate);
        }

        for (i = 0U; i < avail; i++)
        {
            int16_t raw_l = s_stage[(s_stage_pos + i) * 2U];
            int16_t raw_r = s_stage[(s_stage_pos + i) * 2U + 1U];
            int16_t sl = audio_apply_gain(raw_l, gain_q15);
            int16_t sr = audio_apply_gain(raw_r, gain_q15);
            uint16_t *p = &dst[(filled + i) * AUDIO_BSP_HALFWORDS_PER_SAMPLE];
            uint32_t al = (sl < 0) ? (uint32_t)(-(int32_t)sl) : (uint32_t)sl;
            uint32_t ar = (sr < 0) ? (uint32_t)(-(int32_t)sr) : (uint32_t)sr;
            uint32_t rl = (raw_l < 0) ? (uint32_t)(-(int32_t)raw_l) : (uint32_t)raw_l;
            uint32_t rr = (raw_r < 0) ? (uint32_t)(-(int32_t)raw_r) : (uint32_t)raw_r;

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
            p[0] = (uint16_t)sl;     /* L_MSB */
            p[1] = 0U;               /* L_LSB */
            p[2] = (uint16_t)sr;     /* R_MSB */
            p[3] = 0U;               /* R_LSB */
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
    AudioBsp_Stop();
    MusicFFT_Mp3Stop();
    s_state = AUDIO_STATE_IDLE;
    s_free_mask = 0U;
    s_prefill = 0U;
    s_eof_seen = false;
    s_drain = 0U;
    audio_update_mute();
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
    AudioBsp_Stop();
    MusicFFT_Mp3Stop();

    s_session = cmd->session;
    s_track_id = cmd->track_id;
    s_state = AUDIO_STATE_WAIT_START;
    s_paused = false;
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

    /* 重置 Helix 解码器（静态缓冲模式下会清空全部状态） */
    s_decoder = MP3InitDecoder();
    audio_update_mute();        /* WAIT_START 状态保持静音，直到 DMA 真正启动 */
    audio_log_printf("[AUD] new s=%lu trk=%lu vol=%u ring_s=%lu\r\n",
               (unsigned long)s_session, (unsigned long)s_track_id,
               (unsigned)DAC_App_GetVolume(), (unsigned long)AudioRing_Session());
}

static void audio_stop(void)
{
    AudioBsp_Stop();
    MusicFFT_Mp3Stop();
    s_state = AUDIO_STATE_IDLE;
    s_prefill = 0U;
    s_free_mask = 0U;
    s_eof_seen = false;
    s_drain = 0U;
    s_paused = false;
    audio_update_mute();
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
        uint32_t gain;

        if (vol > 100U)
        {
            vol = 100U;
        }
        gain = ((uint32_t)vol * (uint32_t)vol * 32767UL) / 10000UL;
        if (AudioBsp_Start() != 0)
        {
            audio_log_printf("[AUD] start fail\r\n");
            audio_finish_track(true, -44);
            return;
        }
        s_state = AUDIO_STATE_PLAYING;
        s_free_mask = 0U;
        s_last_hb_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        audio_update_mute();    /* 先启动 I2S DMA 再解除静音（HPEN 拉高），避免启动瞬间杂音与静默错位 */
        audio_log_printf("[AUD] playing s=%lu rate=%lu vol=%u gain=%lu pk=%lu raw=%lu\r\n",
                   (unsigned long)s_session, (unsigned long)s_sample_rate,
                   (unsigned)vol, (unsigned long)gain,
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
        audio_log_printf("[AUDIO] volume=%u gain=%lu\r\n", (unsigned)v,
                   (unsigned long)(((uint32_t)v * (uint32_t)v * 32767UL) / 10000UL));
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
    s_decoder = MP3InitDecoder();
    if (s_decoder == NULL)
    {
        audio_log_printf("[AUDIO] mp3 decoder init failed\r\n");
    }
    else
    {
        audio_log_printf("[AUDIO] task start, decoder ready\r\n");
    }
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
