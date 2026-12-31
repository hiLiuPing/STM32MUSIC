/* LRC 歌词解析服务：仅在 StorageTask 上下文调用（内部访问 FatFs）。
 * 共享数据保护：s_lines / s_text / s_offset_ms / s_line_count / s_active 会被 UI 任务
 * 在 LyricApp_Find() 中读取。写者（StorageTask）按行提交，提交与读取均用短临界区保护，
 * 避免切歌/加载过程中 UI 读到半更新的歌词表导致错位或越界。 */
#include "lyric_app.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "fatfs.h"
#include "ff.h"
#include "log.h"

#define LYRIC_MAX_LINES     128U
#define LYRIC_TEXT_BYTES    4096U
#define LYRIC_RAW_LINE      200U

typedef struct
{
    uint32_t time_ms;
    uint16_t off;
    uint16_t len;
} lyric_line_t;

/* 解析结果（CCM RAM：仅 CPU 访问，节省 SRAM1） */
static lyric_line_t s_lines[LYRIC_MAX_LINES] __attribute__((section(".ccmram")));
static char s_text[LYRIC_TEXT_BYTES] __attribute__((section(".ccmram")));
static uint32_t s_line_count;
static uint32_t s_text_used;
static int32_t s_offset_ms;
static bool s_active;
static int s_last_idx = -2;

/* FatFs 读缓冲与路径（必须位于 SRAM 且字对齐：SDIO DMA 不能访问 CCM） */
static FIL s_file;
static uint8_t s_io[512] __attribute__((aligned(4)));
static char s_line[LYRIC_RAW_LINE];
static char s_path[256];
static char s_conv[LYRIC_LINE_BYTES];

/* 是否为合法 UTF-8（含纯 ASCII） */
static bool is_valid_utf8(const char *s, size_t n)
{
    size_t i = 0U;

    while (i < n)
    {
        uint8_t c = (uint8_t)s[i];
        size_t need;
        size_t k;

        if (c < 0x80U)
        {
            i++;
            continue;
        }
        if ((c & 0xE0U) == 0xC0U)
        {
            need = 1U;
        }
        else if ((c & 0xF0U) == 0xE0U)
        {
            need = 2U;
        }
        else if ((c & 0xF8U) == 0xF0U)
        {
            need = 3U;
        }
        else
        {
            return false;
        }
        if ((i + need) >= n)
        {
            return false;
        }
        for (k = 1U; k <= need; k++)
        {
            if ((((uint8_t)s[i + k]) & 0xC0U) != 0x80U)
            {
                return false;
            }
        }
        i += need + 1U;
    }
    return true;
}

/* GBK/ANSI -> UTF-8（借助 FatFs 的 cc936 码表 ff_convert 做 OEM->Unicode）。
 * 很多 LRC 文件是 GBK 编码，这里让中文歌词都能正确显示。 */
static size_t gbk_to_utf8(const char *src, size_t srclen, char *dst, size_t dst_n)
{
    size_t si = 0U;
    size_t di = 0U;

    while ((si < srclen) && ((di + 4U) < dst_n))
    {
        uint8_t c = (uint8_t)src[si];
        uint16_t uni;

        if (c < 0x80U)
        {
            dst[di++] = (char)c;
            si++;
            continue;
        }
        if ((si + 1U) < srclen)
        {
            uni = (uint16_t)ff_convert((WCHAR)(((uint16_t)c << 8) | (uint16_t)(uint8_t)src[si + 1U]), 1U);
            si += 2U;
        }
        else
        {
            uni = 0U;
            si++;
        }
        if (uni == 0U)
        {
            dst[di++] = '?';
        }
        else if (uni < 0x800U)
        {
            dst[di++] = (char)(0xC0U | (uint8_t)(uni >> 6));
            dst[di++] = (char)(0x80U | (uint8_t)(uni & 0x3FU));
        }
        else
        {
            dst[di++] = (char)(0xE0U | (uint8_t)(uni >> 12));
            dst[di++] = (char)(0x80U | (uint8_t)((uni >> 6) & 0x3FU));
            dst[di++] = (char)(0x80U | (uint8_t)(uni & 0x3FU));
        }
    }
    dst[di] = '\0';
    return di;
}

/* OEM/GBK -> UTF-8（对外）：合法 UTF-8 原样拷贝，非法（多为 GBK 文件名）转码，
 * 输出始终按完整字符截断并 NUL 结尾。用于 FatFs 文件名（歌名/文件列表）显示。 */
size_t LyricApp_Utf8FromOem(const char *src, char *dst, size_t dst_n)
{
    size_t slen;
    size_t si = 0U;
    size_t di = 0U;

    if ((src == NULL) || (dst == NULL) || (dst_n == 0U))
    {
        return 0U;
    }
    slen = strlen(src);
    if (!is_valid_utf8(src, slen))
    {
        return gbk_to_utf8(src, slen, dst, dst_n);
    }
    while (si < slen)
    {
        uint8_t c = (uint8_t)src[si];
        size_t clen = (c < 0x80U) ? 1U : (((c & 0xE0U) == 0xC0U) ? 2U :
                     (((c & 0xF0U) == 0xE0U) ? 3U : 4U));

        if ((si + clen) > slen)
        {
            break;                          /* 不完整序列：丢弃尾部 */
        }
        if ((di + clen) >= dst_n)
        {
            break;                          /* 输出容量不足：按完整字符截断 */
        }
        memcpy(dst + di, src + si, clen);
        si += clen;
        di += clen;
    }
    dst[di] = '\0';
    return di;
}

static bool parse_time_tag(const char *tag, uint32_t *out_ms)
{
    const char *p = tag;
    uint32_t min = 0U;
    uint32_t sec;
    uint32_t ms = 0U;
    int digits = 0;
    int frac_digits = 0;
    uint32_t frac = 0U;

    while ((*p >= '0') && (*p <= '9'))
    {
        if (++digits > 3)
        {
            return false;
        }
        min = min * 10U + (uint32_t)(*p - '0');
        p++;
    }
    if ((digits == 0) || (*p != ':'))
    {
        return false;
    }
    p++;
    if ((p[0] < '0') || (p[0] > '9') || (p[1] < '0') || (p[1] > '9'))
    {
        return false;
    }
    sec = (uint32_t)(p[0] - '0') * 10U + (uint32_t)(p[1] - '0');
    p += 2;
    if (sec >= 60U)
    {
        return false;
    }
    if ((*p == '.') || (*p == ':'))
    {
        p++;
        while ((*p >= '0') && (*p <= '9'))
        {
            if (frac_digits < 3)
            {
                frac = frac * 10U + (uint32_t)(*p - '0');
                frac_digits++;
            }
            p++;
        }
        if (frac_digits == 0)
        {
            return false;
        }
        if (frac_digits == 1)
        {
            frac *= 100U;
        }
        else if (frac_digits == 2)
        {
            frac *= 10U;
        }
        ms = frac;
    }
    if (*p != '\0')
    {
        return false;
    }
    *out_ms = min * 60000U + sec * 1000U + ms;
    return true;
}

/* 去掉增强型 LRC 的内联时间标签 <mm:ss.xx> */
static void strip_inline_tags(char *txt)
{
    char *r = txt;
    char *w = txt;

    while (*r != '\0')
    {
        if ((*r == '<') && (r[1] >= '0') && (r[1] <= '9'))
        {
            char *q = r + 1;
            int ok = 0;
            while ((*q >= '0') && (*q <= '9'))
            {
                q++;
            }
            if (*q == ':')
            {
                ok = 1;
                q++;
                while (((*q >= '0') && (*q <= '9')) || (*q == '.') || (*q == ':'))
                {
                    q++;
                }
                if (*q == '>')
                {
                    q++;
                    r = q;
                }
                else
                {
                    ok = 0;
                }
            }
            if (ok != 0)
            {
                continue;
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

static void parse_line(char *line)
{
    char *p = line;
    uint32_t times[8];
    int ntimes = 0;
    size_t tl;
    uint32_t off = 0U;
    uint16_t len;
    int32_t offset_new = s_offset_ms;
    bool offset_changed = false;

    /* UTF-8 BOM */
    if ((((unsigned char)p[0]) == 0xEFU) && (((unsigned char)p[1]) == 0xBBU) &&
        (((unsigned char)p[2]) == 0xBFU))
    {
        p += 3;
    }

    while (*p == '[')
    {
        char *end = strchr(p, ']');
        char tag[16];
        int tlen;

        if (end == NULL)
        {
            break;
        }
        tlen = (int)(end - p - 1);
        if ((tlen <= 0) || (tlen >= (int)sizeof(tag)))
        {
            p = end + 1;
            break;
        }
        memcpy(tag, p + 1, (size_t)tlen);
        tag[tlen] = '\0';

        if (strncmp(tag, "offset:", 7U) == 0)
        {
            const char *q = tag + 7;
            int32_t sign = 1;
            int32_t val = 0;
            int d = 0;
            if ((*q == '+') || (*q == '-'))
            {
                if (*q == '-')
                {
                    sign = -1;
                }
                q++;
            }
            while ((*q >= '0') && (*q <= '9'))
            {
                if (d < 6)
                {
                    val = val * 10 + (int32_t)(*q - '0');
                }
                d++;
                q++;
            }
            if (d > 0)
            {
                offset_new = sign * val;
                offset_changed = true;
            }
        }
        else
        {
            uint32_t t = 0U;
            if (parse_time_tag(tag, &t) && (ntimes < 8))
            {
                times[ntimes++] = t;
            }
            /* 其它 [ti:][ar:] 等元数据标签直接忽略 */
        }
        p = end + 1;
        while ((*p == ' ') || (*p == '\t'))
        {
            p++;
        }
    }
    if (ntimes == 0)
    {
        /* [offset:xxx] 元数据行：单独提交时间偏移 */
        if (offset_changed)
        {
            taskENTER_CRITICAL();
            s_offset_ms = offset_new;
            taskEXIT_CRITICAL();
        }
        return;
    }

    strip_inline_tags(p);
    tl = strlen(p);
    while ((tl > 0U) && ((p[tl - 1U] == ' ') || (p[tl - 1U] == '\t')))
    {
        tl--;
    }
    while ((tl > 0U) && ((*p == ' ') || (*p == '\t')))
    {
        p++;
        tl--;
    }
    if ((tl > 0U) && (!is_valid_utf8(p, tl)))
    {
        /* 非 UTF-8（多为 GBK 编码 LRC）：转成 UTF-8 后再入表 */
        tl = gbk_to_utf8(p, tl, s_conv, sizeof(s_conv));
        p = s_conv;
    }
    if (tl > (LYRIC_LINE_BYTES - 1U))
    {
        tl = LYRIC_LINE_BYTES - 1U;
        while ((tl > 0U) && ((((unsigned char)p[tl]) & 0xC0U) == 0x80U))
        {
            tl--;
        }
    }
    p[tl] = '\0';

    if (tl > 0U)
    {
        if ((s_text_used + (uint32_t)tl + 1U) > LYRIC_TEXT_BYTES)
        {
            return;
        }
    }
    len = (uint16_t)tl;

    /* 提交到共享表：短临界区保证 UI 侧 LyricApp_Find 不会读到半更新状态 */
    taskENTER_CRITICAL();
    if (offset_changed)
    {
        s_offset_ms = offset_new;
    }
    if (tl > 0U)
    {
        off = s_text_used;
        memcpy(&s_text[off], p, tl + 1U);
        s_text_used += (uint32_t)tl + 1U;
    }
    for (int i = 0; i < ntimes; i++)
    {
        if (s_line_count >= LYRIC_MAX_LINES)
        {
            break;
        }
        s_lines[s_line_count].time_ms = times[i];
        s_lines[s_line_count].off = (uint16_t)off;
        s_lines[s_line_count].len = len;
        s_line_count++;
    }
    taskEXIT_CRITICAL();
}

static int parse_stream(void)
{
    bool first_read = true;
    bool overflow = false;
    size_t ll = 0U;

    for (;;)
    {
        UINT br = 0U;
        uint32_t start = 0U;

        if (f_read(&s_file, s_io, (UINT)sizeof(s_io), &br) != FR_OK)
        {
            return -1;
        }
        if (br == 0U)
        {
            break;
        }
        if (first_read)
        {
            first_read = false;
            if ((br >= 3U) && (s_io[0] == 0xEFU) && (s_io[1] == 0xBBU) && (s_io[2] == 0xBFU))
            {
                start = 3U;
            }
        }
        for (uint32_t i = start; i < (uint32_t)br; i++)
        {
            char c = (char)s_io[i];
            if (c == '\r')
            {
                continue;
            }
            if (c == '\n')
            {
                if (!overflow && (ll > 0U))
                {
                    s_line[ll] = '\0';
                    parse_line(s_line);
                }
                ll = 0U;
                overflow = false;
                continue;
            }
            if ((ll + 1U) < sizeof(s_line))
            {
                s_line[ll++] = c;
            }
            else
            {
                overflow = true;
            }
        }
        if ((s_line_count >= LYRIC_MAX_LINES) ||
            (s_text_used >= (LYRIC_TEXT_BYTES - 4U)))
        {
            break;
        }
    }
    if (!overflow && (ll > 0U))
    {
        s_line[ll] = '\0';
        parse_line(s_line);
    }
    return 0;
}

static void sort_lines(void)
{
    taskENTER_CRITICAL();
    for (uint32_t i = 1U; i < s_line_count; i++)
    {
        lyric_line_t key = s_lines[i];
        uint32_t j = i;
        while ((j > 0U) && (s_lines[j - 1U].time_ms > key.time_ms))
        {
            s_lines[j] = s_lines[j - 1U];
            j--;
        }
        s_lines[j] = key;
    }
    taskEXIT_CRITICAL();
}

void LyricApp_Init(void)
{
    LyricApp_Reset();
}

void LyricApp_Reset(void)
{
    taskENTER_CRITICAL();
    s_active = false;
    s_line_count = 0U;
    s_text_used = 0U;
    s_offset_ms = 0;
    s_last_idx = -2;
    taskEXIT_CRITICAL();
}

bool LyricApp_HasLyric(void)
{
    return s_active && (s_line_count > 0U);
}

int LyricApp_Load(const char *audio_path, uint32_t session)
{
    size_t len;
    size_t base_len;
    const char *slash;
    const char *dot;
    static const char *const exts[2] = { ".lrc", ".LRC" };

    (void)session;
    LyricApp_Reset();
    if (audio_path == NULL)
    {
        return -1;
    }
    len = strlen(audio_path);
    if ((len < 5U) || (len >= (sizeof(s_path) - 6U)))
    {
        return -1;
    }
    slash = strrchr(audio_path, '/');
    dot = strrchr(audio_path, '.');
    if ((dot != NULL) && ((slash == NULL) || (dot > slash)))
    {
        base_len = (size_t)(dot - audio_path);
    }
    else
    {
        base_len = len;
    }
    if ((base_len + 5U) >= sizeof(s_path))
    {
        base_len = sizeof(s_path) - 6U;
    }
    memcpy(s_path, audio_path, base_len);

    for (unsigned k = 0U; k < 2U; k++)
    {
        snprintf(&s_path[base_len], sizeof(s_path) - base_len, "%s", exts[k]);
        if (f_open(&s_file, s_path, FA_READ) != FR_OK)
        {
            continue;
        }
        s_line_count = 0U;
        s_text_used = 0U;
        s_offset_ms = 0;
        (void)parse_stream();
        (void)f_close(&s_file);
        if (s_line_count > 0U)
        {
            sort_lines();
            taskENTER_CRITICAL();
            s_active = true;
            s_last_idx = -2;
            taskEXIT_CRITICAL();
            log_printf("[LYRIC] loaded lines=%lu path=%s\r\n",
                       (unsigned long)s_line_count, s_path);
            return 1;
        }
    }
    LyricApp_Reset();
    return 0;
}

int LyricApp_Find(uint32_t position_ms, char *out, int out_n, int *changed)
{
    int found = -1;
    int64_t eff;
    uint32_t lo;
    uint32_t hi;

    if (changed != NULL)
    {
        *changed = 0;
    }
    if ((out != NULL) && (out_n > 0))
    {
        out[0] = '\0';
    }
    if (!LyricApp_HasLyric())
    {
        return -1;
    }

    /* 读取侧临界区：与 StorageTask 的逐行提交互斥，避免读到半更新歌词表 */
    taskENTER_CRITICAL();
    eff = (int64_t)position_ms + (int64_t)s_offset_ms;
    lo = 0U;
    hi = s_line_count;
    while (lo < hi)
    {
        uint32_t mid = (lo + hi) / 2U;
        if ((int64_t)s_lines[mid].time_ms <= eff)
        {
            lo = mid + 1U;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo > 0U)
    {
        found = (int)(lo - 1U);
    }
    if (found != s_last_idx)
    {
        if (changed != NULL)
        {
            *changed = 1;
        }
        s_last_idx = found;
    }
    if ((found >= 0) && (out != NULL) && (out_n > 0))
    {
        uint32_t l = s_lines[found].len;
        uint32_t cap = (uint32_t)(out_n - 1);
        if (l > cap)
        {
            l = cap;
            while ((l > 0U) && ((((unsigned char)s_text[s_lines[found].off + l]) & 0xC0U) == 0x80U))
            {
                l--;
            }
        }
        if (l > 0U)
        {
            memcpy(out, &s_text[s_lines[found].off], l);
        }
        out[l] = '\0';
    }
    taskEXIT_CRITICAL();
    return found;
}
