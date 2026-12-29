#include "settings_store_app.h"

#include <stdbool.h>
#include <string.h>

#include "internal_flash.h"
#include "log.h"

#define STORE_MAGIC         0x53455431UL    /* "SET1" */
#define STORE_VERSION       1U
#define STORE_HDR_WORDS     4U              /* magic / version|count / seq / crc */
#define STORE_CRC_WORD      3U
#define STORE_WORDS         (STORE_HDR_WORDS + SETTINGS_STORE_MAX_VALUES)
#define STORE_BYTES         (STORE_WORDS * 4U)
#define STORE_SLOTS         (INTFLASH_PARAM_SIZE / STORE_BYTES)

static uint32_t s_words[STORE_WORDS];
static int32_t  s_saved[SETTINGS_STORE_MAX_VALUES];
static int      s_count;
static uint32_t s_seq;
static uint32_t s_next_slot;
static bool     s_valid;

/* CRC32(MPEG-2/IEEE) 逐位实现：仅用于 ~112B 记录，代码小无需查表 */
static uint32_t store_crc32(const uint32_t *w)
{
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t i;
    uint32_t b;

    for (i = 0U; i < STORE_WORDS; i++)
    {
        uint32_t x = w[i];
        if (i == STORE_CRC_WORD)
        {
            continue;
        }
        for (b = 0U; b < 4U; b++)
        {
            uint32_t k;
            crc ^= (x >> (8U * b)) & 0xFFU;
            for (k = 0U; k < 8U; k++)
            {
                crc = ((crc & 1U) != 0U) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
            }
        }
    }
    return ~crc;
}

int SettingsStore_Load(int32_t *vals, int n)
{
    uint32_t slot;
    uint32_t version;
    uint32_t count;

    if ((vals == NULL) || (n <= 0) || (n > SETTINGS_STORE_MAX_VALUES))
    {
        return -1;
    }

    s_valid = false;
    s_count = 0;
    s_seq = 0U;
    s_next_slot = STORE_SLOTS;      /* 默认：槽位已满，下次保存先擦除 */

    for (slot = 0U; slot < STORE_SLOTS; slot++)
    {
        if (IntFlash_Read(slot * STORE_BYTES, s_words, STORE_HDR_WORDS * 4U) != 0)
        {
            continue;
        }
        if (s_words[0] == 0xFFFFFFFFUL)
        {
            /* 首个未写入槽位：顺序追加，其后均为空白 */
            s_next_slot = slot;
            break;
        }
        if (s_words[0] != STORE_MAGIC)
        {
            continue;               /* 写坏/掉电残留槽位，跳过 */
        }
        version = s_words[1] & 0xFFFFU;
        count = (s_words[1] >> 16) & 0xFFFFU;
        if ((version != STORE_VERSION) || (count == 0U) || (count > SETTINGS_STORE_MAX_VALUES))
        {
            continue;
        }
        if (IntFlash_Read(slot * STORE_BYTES + STORE_HDR_WORDS * 4U,
                          &s_words[STORE_HDR_WORDS],
                          (STORE_WORDS - STORE_HDR_WORDS) * 4U) != 0)
        {
            continue;
        }
        if (s_words[STORE_CRC_WORD] != store_crc32(s_words))
        {
            log_printf("[SET] bad crc slot=%lu\r\n", (unsigned long)slot);
            continue;
        }
        s_seq = s_words[2];
        s_count = (int)count;
        memcpy(s_saved, &s_words[STORE_HDR_WORDS], (size_t)count * 4U);
        s_valid = true;
    }

    if (!s_valid)
    {
        return 0;
    }
    {
        int m = (s_count < n) ? s_count : n;
        memcpy(vals, s_saved, (size_t)m * 4U);
    }
    return 1;
}

int SettingsStore_Save(const int32_t *vals, int n)
{
    uint32_t version_count;
    uint32_t offset;
    int i;

    if ((vals == NULL) || (n <= 0) || (n > SETTINGS_STORE_MAX_VALUES))
    {
        return -1;
    }
    if (s_valid && (s_count == n) && (memcmp(s_saved, vals, (size_t)n * 4U) == 0))
    {
        return 0;                   /* 与已保存配置一致，不写 Flash */
    }

    if (s_next_slot >= STORE_SLOTS)
    {
        if (IntFlash_EraseParamSector() != 0)
        {
            return -2;
        }
        s_next_slot = 0U;
        s_valid = false;
    }

    memset(s_words, 0, sizeof(s_words));
    version_count = STORE_VERSION | ((uint32_t)n << 16);
    s_words[0] = STORE_MAGIC;
    s_words[1] = version_count;
    s_words[2] = s_seq + 1U;
    memcpy(&s_words[STORE_HDR_WORDS], vals, (size_t)n * 4U);
    s_words[STORE_CRC_WORD] = store_crc32(s_words);

    offset = s_next_slot * STORE_BYTES;
    s_next_slot++;
    if (IntFlash_Program(offset, s_words, STORE_WORDS) != 0)
    {
        return -3;
    }

    /* 回读校验，确认写入完整后才更新内存缓存 */
    {
        uint32_t chk[STORE_WORDS];

        if ((IntFlash_Read(offset, chk, STORE_BYTES) != 0) ||
            (memcmp(chk, s_words, STORE_BYTES) != 0))
        {
            log_printf("[SET] verify fail slot=%lu\r\n", (unsigned long)(s_next_slot - 1U));
            return -4;
        }
    }

    s_seq += 1U;
    s_count = n;
    memcpy(s_saved, vals, (size_t)n * 4U);
    s_valid = true;
    log_printf("[SET] saved slot=%lu seq=%lu n=%d\r\n",
               (unsigned long)(s_next_slot - 1U), (unsigned long)s_seq, n);
    return 1;
}
