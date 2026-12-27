#ifndef __FATFS_SYNC_H__
#define __FATFS_SYNC_H__

#include <stdint.h>

/*
 * FatFs 读写互斥：
 *  1) FatFs 自身 _FS_REENTRANT 的回调（ff_cre_syncobj/ff_req_grant/...）
 *  2) 存储介质大锁：本地文件系统操作与 USB MSC 块读写共用，避免 PC 与 MCU
 *     同时改写同一份 FAT/数据区。
 */

/** 创建全局存储大锁（在 MX_FATFS_Init / 调度器启动前调用即可）。 */
void FatFs_GuardInit(void);

/** 获取存储大锁（timeout_ms: 0xFFFFFFFF = 永久等待）。返回 0 成功，-1 失败。 */
int FatFs_Lock(uint32_t timeout_ms);

/** 释放存储大锁。 */
void FatFs_Unlock(void);

#endif /* __FATFS_SYNC_H__ */
