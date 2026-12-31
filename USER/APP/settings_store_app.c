#include "settings_store_app.h"

#include <stdbool.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "flash_layout.h"
#include "internal_flash.h"
#include "log.h"

#define STORE_MAGIC         0x53455431UL    /* "SET1" */
#define STORE_VERSION       1U
#define STORE_HDR_WORDS     4U              /* magic / version|count / seq / crc */
#define STORE_CRC_WORD      3U
#define STORE_WORDS         (STORE_HDR_WORDS + SETTINGS_STORE_MAX_VALUES)
#define STORE_BYTES         (STORE_WORDS * 4U)
#define STORE_BASE_OFFSET   FLASH_PARAM_SETTINGS_OFFSET
#define STORE_REGION_SIZE   FLASH_PARAM_SETTINGS_SIZE
#define STORE_SLOTS         (STORE_REGION_SIZE / STORE_BYTES)
#define LEGACY_SLOTS        (FLASH_PARAM_SIZE / STORE_BYTES)
#define BOOT_DESC_WORDS     (FLASH_PARAM_BOOT_DESC_SIZE / 4U)
#define STORE_BUSY_WAIT_MS  1200U
#define STORE_RETRY_MAX     3U      /* 写失败重试次数（每次间隔 5s），之后放弃等待下次变更 */
#define STORE_BUSY_RETRY_MS 100U    /* 忙时重新检查间隔 */
#define STORE_BUSY_RETRY_MAX 20U    /* 忙重试上限（约 2s），避免无限轮询 */

static uint32_t s_words[STORE_WORDS];
static uint32_t s_chk[STORE_WORDS];
static int32_t  s_saved[SETTINGS_STORE_MAX_VALUES];
static int      s_count;
static uint32_t s_seq;
static uint32_t s_next_slot;
static bool     s_valid;
static bool     s_busy;

/* 擦除扇区前备份的 Bootloader 描述符区 */
static uint32_t s_boot_desc[BOOT_DESC_WORDS];

/* 延迟保存请求（RequestSave 写、Service 消费） */
static int32_t  s_pending[SETTINGS_STORE_MAX_VALUES];
static int      s_pending_n;
static TickType_t s_pending_deadline;
static uint32_t s_pending_gen;
static uint32_t s_pending_retries;
static uint32_t s_pending_busy;
static bool     s_pending_valid;
static int32_t  s_service_vals[SETTINGS_STORE_MAX_VALUES];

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

/*
 * 扫描一段追加式槽位区，取 seq 最大的有效记录（不假设槽位连续，兼容写失败留下的空洞）。
 * 返回 true 表示找到有效记录；next_slot_out 返回最后一个非空槽位之后的槽位索引（无则 0）。
 */
static bool store_scan(uint32_t base, uint32_t slots, uint32_t *next_slot_out)
{
    uint32_t slot;
    uint32_t version;
    uint32_t count;
    uint32_t used_slots = 0U;       /* 最后一个非全 FF 槽位索引 + 1 */
    uint32_t best_seq = 0U;
    bool found = false;

    for (slot = 0U; slot < slots; slot++)
    {
        if (IntFlash_Read(base + slot * STORE_BYTES, s_words, STORE_HDR_WORDS * 4U) != 0)
        {
            continue;
        }
        if (s_words[0] == 0xFFFFFFFFUL)
        {
            continue;               /* 空白槽位：继续扫描，避免空洞导致后续有效记录被忽略 */
        }
        used_slots = slot + 1U;
        if (s_words[0] != STORE_MAGIC)
        {
            continue;               /* 写坏/掉电残留/其它数据槽位，跳过 */
        }
        version = s_words[1] & 0xFFFFU;
        count = (s_words[1] >> 16) & 0xFFFFU;
        if ((version != STORE_VERSION) || (count == 0U) || (count > SETTINGS_STORE_MAX_VALUES))
        {
            continue;
        }
        if (IntFlash_Read(base + slot * STORE_BYTES + STORE_HDR_WORDS * 4U,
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
        if (found && ((int32_t)(s_words[2] - best_seq) <= 0))
        {
            continue;               /* 已有更新（seq 更大）的记录 */
        }
        best_seq = s_words[2];
        s_seq = best_seq;
        s_count = (int)count;
        memcpy(s_saved, &s_words[STORE_HDR_WORDS], (size_t)count * 4U);
        found = true;
    }
    *next_slot_out = used_slots;
    return found;
}

int SettingsStore_Load(int32_t *vals, int n)
{
    bool found;

    if ((vals == NULL) || (n <= 0) || (n > SETTINGS_STORE_MAX_VALUES))
    {
        return -1;
    }

    s_valid = false;
    s_count = 0;
    s_seq = 0U;
    s_next_slot = STORE_SLOTS;

    found = store_scan(STORE_BASE_OFFSET, STORE_SLOTS, &s_next_slot);

    /* 兼容旧布局（APP 配置曾从 Sector 1 偏移 0 开始）：新区域无有效记录时尝试迁移旧记录。
     * 注意迁移后仍沿用新区域自己的 next_slot（通常为 0），不能把旧区域的槽位索引带进来，
     * 否则新区域首个槽位留空，下次扫描/写入会错位。 */
    if (!found)
    {
        uint32_t legacy_next = 0U;

        if (store_scan(0U, LEGACY_SLOTS, &legacy_next))
        {
            found = true;
            log_printf("[SET] legacy config migrated\r\n");
        }
        (void)legacy_next;
    }

    s_valid = found;
    if (!found)
    {
        return 0;
    }
    {
        int m = (s_count < n) ? s_count : n;
        memcpy(vals, s_saved, (size_t)m * 4U);
    }
    return 1;
}

/* 擦除 Sector 1 前备份并回写 Bootloader 描述符区（前 1KB） */
static int store_erase_preserve_boot(void)
{
    uint32_t i;
    uint32_t first = 0U;
    uint32_t last = 0U;
    bool any = false;

    if (IntFlash_Read(FLASH_PARAM_BOOT_DESC_OFFSET, s_boot_desc, FLASH_PARAM_BOOT_DESC_SIZE) != 0)
    {
        return -1;
    }
    if (IntFlash_EraseParamSector() != 0)
    {
        return -2;
    }
    for (i = 0U; i < BOOT_DESC_WORDS; i++)
    {
        if (s_boot_desc[i] != 0xFFFFFFFFUL)
        {
            if (!any)
            {
                first = i;
                any = true;
            }
            last = i;
        }
    }
    if (any)
    {
        if (IntFlash_Program(FLASH_PARAM_BOOT_DESC_OFFSET + first * 4U,
                             &s_boot_desc[first], last - first + 1U) != 0)
        {
            log_printf("[SET] boot desc restore fail\r\n");
            return -3;
        }
    }
    return 0;
}

static int store_save_impl(const int32_t *vals, int n, bool allow_erase)
{
    uint32_t version_count;
    uint32_t offset;
    uint32_t slot;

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
        if (!allow_erase)
        {
            return -6;              /* 槽满：运行期不擦除，延迟到关机保存 */
        }
        if (store_erase_preserve_boot() != 0)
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

    slot = s_next_slot;
    offset = STORE_BASE_OFFSET + slot * STORE_BYTES;
    s_next_slot++;
    if (IntFlash_Program(offset, s_words, STORE_WORDS) != 0)
    {
        return -3;
    }

    /* 回读校验，确认写入完整后才更新内存缓存 */
    if ((IntFlash_Read(offset, s_chk, STORE_BYTES) != 0) ||
        (memcmp(s_chk, s_words, STORE_BYTES) != 0))
    {
        log_printf("[SET] verify fail slot=%lu\r\n", (unsigned long)slot);
        return -4;
    }

    s_seq += 1U;
    s_count = n;
    memcpy(s_saved, vals, (size_t)n * 4U);
    s_valid = true;
    log_printf("[SET] saved slot=%lu seq=%lu n=%d\r\n",
               (unsigned long)slot, (unsigned long)s_seq, n);
    return 1;
}

/* 获取保存互斥（仅任务上下文调用）；等待上限 STORE_BUSY_WAIT_MS 避免永久阻塞 */
static bool store_busy_acquire(void)
{
    TickType_t start = xTaskGetTickCount();

    for (;;)
    {
        bool ok = false;

        taskENTER_CRITICAL();
        if (!s_busy)
        {
            s_busy = true;
            ok = true;
        }
        taskEXIT_CRITICAL();
        if (ok)
        {
            return true;
        }
        if ((int32_t)(xTaskGetTickCount() - start) >= (int32_t)pdMS_TO_TICKS(STORE_BUSY_WAIT_MS))
        {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(2U));
    }
}

static void store_busy_release(void)
{
    taskENTER_CRITICAL();
    s_busy = false;
    taskEXIT_CRITICAL();
}

int SettingsStore_Save(const int32_t *vals, int n)
{
    int rc;

    if (!store_busy_acquire())
    {
        return -5;
    }
    rc = store_save_impl(vals, n, true);
    store_busy_release();
    return rc;
}

int SettingsStore_TrySave(const int32_t *vals, int n)
{
    int rc;
    bool ok = false;

    taskENTER_CRITICAL();
    if (!s_busy)
    {
        s_busy = true;
        ok = true;
    }
    taskEXIT_CRITICAL();
    if (!ok)
    {
        return -5;
    }
    rc = store_save_impl(vals, n, false);
    store_busy_release();
    return rc;
}

void SettingsStore_RequestSave(const int32_t *vals, int n)
{
    if ((vals == NULL) || (n <= 0) || (n > SETTINGS_STORE_MAX_VALUES))
    {
        return;
    }
    taskENTER_CRITICAL();
    memcpy(s_pending, vals, (size_t)n * 4U);
    s_pending_n = n;
    s_pending_gen++;
    s_pending_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(SETTINGS_STORE_SAVE_DELAY_MS);
    s_pending_valid = true;
    s_pending_retries = 0U;
    s_pending_busy = 0U;
    taskEXIT_CRITICAL();
}

void SettingsStore_Service(void)
{
    uint32_t gen = 0U;
    int n = 0;
    int rc;
    bool due = false;

    taskENTER_CRITICAL();
    if (s_pending_valid &&
        ((int32_t)(xTaskGetTickCount() - s_pending_deadline) >= 0))
    {
        n = s_pending_n;
        gen = s_pending_gen;
        memcpy(s_service_vals, s_pending, (size_t)n * 4U);
        due = true;
    }
    taskEXIT_CRITICAL();
    if (!due)
    {
        return;
    }

    rc = SettingsStore_TrySave(s_service_vals, n);
    if ((rc == 0) || (rc == 1))
    {
        taskENTER_CRITICAL();
        if (s_pending_gen == gen)
        {
            s_pending_valid = false;
        }
        taskEXIT_CRITICAL();
    }
    else if (rc == -6)
    {
        /* 槽位已满：运行期不擦除（避免阻塞音频/界面），最终由关机前保存兜底 */
        log_printf("[SET] slots full, defer to power off\r\n");
        taskENTER_CRITICAL();
        if (s_pending_gen == gen)
        {
            s_pending_valid = false;
        }
        taskEXIT_CRITICAL();
    }
    else if (rc == -5)
    {
        /* 与关机前保存等并发导致忙：只重新排期，不写 Flash；有上限避免无限轮询 */
        bool give_up = false;

        taskENTER_CRITICAL();
        if (s_pending_gen == gen)
        {
            if (s_pending_busy < STORE_BUSY_RETRY_MAX)
            {
                s_pending_busy++;
                s_pending_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(STORE_BUSY_RETRY_MS);
            }
            else
            {
                s_pending_valid = false;
                give_up = true;
            }
        }
        taskEXIT_CRITICAL();
        if (give_up)
        {
            log_printf("[SET] delayed save busy timeout\r\n");
        }
    }
    else
    {
        log_printf("[SET] delayed save fail rc=%d\r\n", rc);
        taskENTER_CRITICAL();
        if (s_pending_gen == gen)
        {
            if (s_pending_retries < STORE_RETRY_MAX)
            {
                s_pending_retries++;
                s_pending_deadline = xTaskGetTickCount() + pdMS_TO_TICKS(5000U);
            }
            else
            {
                s_pending_valid = false;
            }
        }
        taskEXIT_CRITICAL();
    }
}
