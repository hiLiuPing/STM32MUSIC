/* MP3 时长探测：解析首个 MPEG 帧头与 Xing/Info/VBRI 头，仅在 StorageTask 中调用。 */
#include "mp3_probe_app.h"

#include <string.h>

#define PROBE_BUF_SIZE       1024U
#define PROBE_SCAN_LIMIT     (16U * 1024U)

static uint8_t s_buf[PROBE_BUF_SIZE] __attribute__((aligned(4)));

static const uint16_t BR_MPEG1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
static const uint16_t BR_MPEG2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
static const uint32_t SR_MPEG1[3]  = { 44100U, 48000U, 32000U };
static const uint32_t SR_MPEG2[3]  = { 22050U, 24000U, 16000U };
static const uint32_t SR_MPEG25[3] = { 11025U, 12000U, 8000U };

typedef struct
{
    uint32_t frame_len;
    uint32_t bitrate_bps;
    uint32_t sample_rate;
    uint32_t samples_per_frame;
    uint8_t  mpeg1;
    uint8_t  mono;
} mp3_hdr_t;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int parse_header(uint32_t h, mp3_hdr_t *o)
{
    uint32_t version;
    uint32_t layer;
    uint32_t bi;
    uint32_t si;
    uint32_t pad;
    uint32_t kbps;
    uint32_t sr;

    if ((h & 0xFFE00000UL) != 0xFFE00000UL)
    {
        return 0;
    }
    version = (h >> 19) & 3UL;
    layer = (h >> 17) & 3UL;
    if ((version == 1UL) || (layer != 1UL))     /* 仅支持 Layer III，排除保留版本 */
    {
        return 0;
    }
    bi = (h >> 12) & 0xFUL;
    si = (h >> 10) & 3UL;
    pad = (h >> 9) & 1UL;
    if ((bi == 0UL) || (bi == 15UL) || (si >= 3UL))
    {
        return 0;
    }

    if (version == 3UL)
    {
        kbps = (uint32_t)BR_MPEG1[bi];
        sr = SR_MPEG1[si];
    }
    else
    {
        kbps = (uint32_t)BR_MPEG2[bi];
        sr = (version == 2UL) ? SR_MPEG2[si] : SR_MPEG25[si];
    }
    if ((kbps == 0UL) || (sr == 0UL))
    {
        return 0;
    }

    o->mpeg1 = (version == 3UL) ? 1U : 0U;
    o->mono = (((h >> 6) & 3UL) == 3UL) ? 1U : 0U;
    o->bitrate_bps = kbps * 1000UL;
    o->sample_rate = sr;
    o->samples_per_frame = (o->mpeg1 != 0U) ? 1152UL : 576UL;
    o->frame_len = ((o->mpeg1 != 0U) ? 144UL : 72UL) * o->bitrate_bps / sr + pad;
    if ((o->frame_len < 24UL) || (o->frame_len > 1441UL))
    {
        return 0;
    }
    return 1;
}

int Mp3Probe_Analyze(FIL *f, uint32_t file_size, uint32_t start_offset,
                     uint32_t *duration_ms, uint32_t *data_offset)
{
    uint32_t limit;
    uint32_t scanned = 0U;

    if ((f == NULL) || (duration_ms == NULL) || (data_offset == NULL))
    {
        return -1;
    }
    *duration_ms = 0U;
    *data_offset = start_offset;

    if (file_size <= (start_offset + 4U))
    {
        (void)f_lseek(f, (FSIZE_t)start_offset);
        return -1;
    }
    limit = file_size - start_offset;
    if (limit > PROBE_SCAN_LIMIT)
    {
        limit = PROBE_SCAN_LIMIT;
    }

    while ((scanned + 4U) <= limit)
    {
        uint32_t want = limit - scanned;
        UINT br = 0U;
        FRESULT fr;

        if (want > PROBE_BUF_SIZE)
        {
            want = PROBE_BUF_SIZE;
        }
        fr = f_lseek(f, (FSIZE_t)(start_offset + scanned));
        if (fr != FR_OK)
        {
            break;
        }
        fr = f_read(f, s_buf, want, &br);
        if ((fr != FR_OK) || (br < 4U))
        {
            break;
        }

        for (uint32_t i = 0U; (i + 4U) <= (uint32_t)br; i++)
        {
            mp3_hdr_t hd;
            uint32_t word = be32(&s_buf[i]);
            uint32_t frame_off;
            uint32_t xoff;
            uint32_t er = 0U;
            uint8_t extra[64];
            int64_t dur = -1;

            if (parse_header(word, &hd) == 0)
            {
                continue;
            }
            frame_off = start_offset + scanned + i;
            if ((frame_off + 4U) >= file_size)
            {
                continue;
            }
            if (f_lseek(f, (FSIZE_t)frame_off) != FR_OK)
            {
                continue;
            }
            memset(extra, 0, sizeof(extra));
            if ((f_read(f, extra, (UINT)sizeof(extra), &er) != FR_OK) || (er < 4U))
            {
                continue;
            }

            /* Xing / Info 头：总帧数 -> 精确时长 */
            xoff = 4U + ((hd.mpeg1 != 0U) ? (hd.mono ? 17U : 32U) : (hd.mono ? 9U : 17U));
            if ((xoff + 12U) <= (uint32_t)er &&
                ((memcmp(extra + xoff, "Xing", 4) == 0) ||
                 (memcmp(extra + xoff, "Info", 4) == 0)))
            {
                uint32_t flags = be32(extra + xoff + 4U);
                if ((flags & 1UL) != 0UL)
                {
                    uint32_t frames = be32(extra + xoff + 8U);
                    if (frames > 0U)
                    {
                        dur = (int64_t)(((uint64_t)frames * (uint64_t)hd.samples_per_frame * 1000ULL) /
                                        (uint64_t)hd.sample_rate);
                    }
                }
            }
            /* VBRI 头（Fraunhofer）：固定位于帧头后 36 字节处 */
            if ((dur < 0) && (er >= 54U) && (memcmp(extra + 36, "VBRI", 4) == 0))
            {
                uint32_t frames = be32(extra + 50U);
                if (frames > 0U)
                {
                    dur = (int64_t)(((uint64_t)frames * (uint64_t)hd.samples_per_frame * 1000ULL) /
                                    (uint64_t)hd.sample_rate);
                }
            }
            /* 无 VBR 索引：按 CBR 码率估算（文件字节含标签，误差可接受） */
            if (dur < 0)
            {
                uint64_t remain = (uint64_t)(file_size - frame_off);
                dur = (int64_t)((remain * 8ULL * 1000ULL) / (uint64_t)hd.bitrate_bps);
            }
            if (dur <= 0)
            {
                continue;
            }
            if (dur > 0x7FFFFFFFLL)
            {
                dur = 0x7FFFFFFFLL;
            }
            *duration_ms = (uint32_t)dur;
            *data_offset = frame_off;
            (void)f_lseek(f, (FSIZE_t)frame_off);
            return 0;
        }

        scanned += (uint32_t)br;
        if ((uint32_t)br < want)
        {
            break;
        }
    }

    (void)f_lseek(f, (FSIZE_t)start_offset);
    return -1;
}
