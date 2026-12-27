/*
 * FatFs 线程安全与存储访问互斥（参考 Pebby-Player 的 fs_svc_fatfs 互斥设计）。
 *
 * - _FS_REENTRANT=1 后，FatFs 通过 ff_cre_syncobj / ff_req_grant /
 *   ff_rel_grant / ff_del_syncobj 对同一个卷的 API 调用加锁；
 * - FatFs_Lock / FatFs_Unlock 是存储介质级大锁：本地文件读写期间持有，
 *   USB MSC 工作任务的 SD NAND 块读写也持有同一把锁，配合 MSC 启停时的
 *   卸载/重新挂载，保证 PC 与本地应用不会同时写同一片 FAT/数据区。
 */
#include "fatfs_sync.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "ff.h"

static SemaphoreHandle_t s_guard;

void FatFs_GuardInit(void)
{
    if (s_guard == NULL)
    {
        s_guard = xSemaphoreCreateMutex();
    }
}

int FatFs_Lock(uint32_t timeout_ms)
{
    TickType_t wait;

    if (s_guard == NULL)
    {
        s_guard = xSemaphoreCreateMutex();
        if (s_guard == NULL) return -1;
    }
    wait = (timeout_ms == 0xFFFFFFFFu) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return (xSemaphoreTake(s_guard, wait) == pdTRUE) ? 0 : -1;
}

void FatFs_Unlock(void)
{
    if (s_guard != NULL)
    {
        (void)xSemaphoreGive(s_guard);
    }
}

/* ================================================================
 *  FatFs R0.12c _FS_REENTRANT 同步回调（每个卷一个互斥量）
 * ================================================================ */

int ff_cre_syncobj(BYTE vol, _SYNC_t *sobj)
{
    SemaphoreHandle_t mutex;

    (void)vol;
    if (sobj == NULL) return 0;
    mutex = xSemaphoreCreateMutex();
    if (mutex == NULL) return 0;
    *sobj = (void *)mutex;
    return 1;
}

int ff_req_grant(_SYNC_t sobj)
{
    if (sobj == NULL) return 0;
    return (xSemaphoreTake((SemaphoreHandle_t)sobj,
                           pdMS_TO_TICKS(_FS_TIMEOUT)) == pdTRUE) ? 1 : 0;
}

void ff_rel_grant(_SYNC_t sobj)
{
    if (sobj != NULL)
    {
        (void)xSemaphoreGive((SemaphoreHandle_t)sobj);
    }
}

int ff_del_syncobj(_SYNC_t sobj)
{
    if (sobj != NULL)
    {
        vSemaphoreDelete((SemaphoreHandle_t)sobj);
    }
    return 1;
}
