#ifndef __USB_MSC_APP_H__
#define __USB_MSC_APP_H__

#include <stdint.h>

/*
 * USB MSC（大容量存储 / U 盘模式）应用服务。
 *
 * 架构参考 D:\下载\Pebby-Player-main\framework\services\usb\msc：
 *  - USB 中断里的 STORAGE_Read/Write 只提交请求并返回 MSC_IO_PENDING；
 *  - 独立工作任务在任务上下文完成 SD NAND 块读写（可安全使用 FreeRTOS 信号量/
 *    延时），再在临界区调用 SCSI_CompleteIO 推进 USB 状态机；
 *  - 进入 U 盘模式前先 f_mount(NULL) 卸载本地 FAT 卷，退出时再 f_mount 恢复；
 *  - 块读写与本地 FatFs 共用 FatFs_Lock 大锁，避免读写互斥冲突。
 */

/** 初始化 MSC 工作任务与 USB 设备库（默认断开、不进入 U 盘模式）。返回 0 成功。 */
int USB_MSC_App_Init(void);

/** 打开(1)/关闭(0) U 盘模式：打开时卸载本地卷并连接 USB；关闭时软断开并恢复本地卷。
 *  只能在任务上下文调用（例如设置界面的开关回调）。 */
int USB_MSC_App_SetEnabled(uint8_t enabled);

/** 当前是否处于 U 盘模式。 */
int USB_MSC_App_IsEnabled(void);

/** 主机是否已弹出介质（需要重新使能或复位）。 */
int USB_MSC_App_IsEjected(void);

/* ---- usbd_storage_if.c 使用的底层适配接口（Read/Write 在 USB 中断上下文） ---- */
int USB_MSC_StorageInit(uint8_t lun);
int USB_MSC_StorageIsReady(uint8_t lun);
int USB_MSC_StorageCapacity(uint8_t lun, uint32_t *blocks, uint16_t *block_size);
int USB_MSC_StorageIsWriteProtected(uint8_t lun);
int USB_MSC_StorageRead(uint8_t lun, uint8_t *buf, uint32_t lba, uint16_t blocks);
int USB_MSC_StorageWrite(uint8_t lun, uint8_t *buf, uint32_t lba, uint16_t blocks);

#endif /* __USB_MSC_APP_H__ */
