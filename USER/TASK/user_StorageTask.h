#ifndef __USER_STORAGE_TASK_H__
#define __USER_STORAGE_TASK_H__

/*
 * StorageTask：独占 FatFs 访问的存储任务。
 *  - 优先级 tskIDLE_PRIORITY + 4（低于 AudioTask）；
 *  - 内部优先级：MP3 连续读取（环形缓冲填充）> 文件浏览分页/删除 > 索引重建；
 *  - 通过 storage_cmd_queue 接收命令，FB 类命令通过 storage_resp_queue 同步响应；
 *  - U 盘模式切换前由 UI 调用 StorageTask_SuspendForUsb() 握手挂起，退出后 Resume。
 */

#include <stdint.h>
#include <stdbool.h>

/* StorageTask 任务通知位（xTaskNotify eSetBits / ulTaskNotifyWait）：
 *   CMD  : 有模块向 storage_cmd_queue 投递了命令（发送方 xQueueSend 成功后置位）；
 *   RING : AudioTask 消费了环形缓冲、腾出空间，可继续读文件填充。 */
#define STORAGE_NOTIFY_CMD      (1UL << 0)
#define STORAGE_NOTIFY_RING     (1UL << 1)

void StorageTask(void *argument);

/* 进入 U 盘模式前挂起 StorageTask（会停止当前播放流并关闭文件）。
 * 返回 0 成功（已挂起），<0 超时/失败。 */
int StorageTask_SuspendForUsb(uint32_t timeout_ms);

/* 退出 U 盘模式后恢复 StorageTask（重新加载音乐库信息）。 */
void StorageTask_ResumeFromUsb(void);

/* 供 UI 查询的索引状态（由 StorageTask 维护） */
bool StorageTask_IsLibraryValid(void);
uint32_t StorageTask_GetLibrarySongCount(void);
uint32_t StorageTask_GetRebuildScanned(void);

#endif /* __USER_STORAGE_TASK_H__ */
