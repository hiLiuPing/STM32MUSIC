/*
 * SD NAND 存储应用：驱动初始化 -> 容量/原始块读验证 -> FatFs 挂载。
 * 由 HardwareInitTask 调用；失败仅打印日志，不阻塞其它任务。
 *
 * FatFs 访问统一用 FatFs_Lock/FatFs_Unlock 保护，与 USB MSC 工作任务共用
 * 同一把存储介质锁（见 fatfs_sync.c / usb_msc_app.c）。
 */
#include "sd_nand_app.h"

#include "sd_nand.h"
#include "fatfs.h"
#include "fatfs_sync.h"
#include "log.h"

#define SD_APP_TIMEOUT_MS   500u

static uint8_t s_raw_block[512];

int SD_App_Init(void)
{
    uint32_t blocks = 0u;
    uint32_t bsize = 0u;
    FRESULT fr;
    int rc;
    int ret = 0;

    rc = SD_NAND_Init();
    if (rc != SD_NAND_OK)
    {
        log_printf("[SDAPP] sd nand init failed rc=%d", rc);
        return rc;
    }

    if (SD_NAND_GetInfo(&blocks, &bsize) == SD_NAND_OK)
    {
        uint32_t mb = (uint32_t)(((uint64_t)blocks * bsize) / 1048576u);
        log_printf("[SDAPP] capacity: %lu blocks x %lu B = %lu MB",
                   (unsigned long)blocks, (unsigned long)bsize, (unsigned long)mb);
    }

    /* 原始块读验证：读取 LBA0，打印前 4 字节（MBR 签名一般为 55 AA） */
    rc = SD_NAND_ReadBlocks(s_raw_block, 0u, 1u, SD_APP_TIMEOUT_MS);
    if (rc == SD_NAND_OK)
    {
        log_printf("[SDAPP] raw read lba0 ok: %02X %02X %02X %02X (tail %02X %02X)",
                   s_raw_block[0], s_raw_block[1], s_raw_block[2], s_raw_block[3],
                   s_raw_block[510], s_raw_block[511]);
    }
    else
    {
        log_printf("[SDAPP] raw read lba0 failed rc=%d", rc);
    }

    /* 本地 FAT 操作期间持有存储介质锁，避免与 USB MSC 块读写并发。 */
    if (FatFs_Lock(2000u) != 0)
    {
        log_printf("[SDAPP] fatfs guard lock failed");
        return -1;
    }

    /* 挂载文件系统（立即挂载） */
    fr = f_mount(&SDFatFS, SDPath, 1);
    if (fr != FR_OK)
    {
        log_printf("[SDAPP] f_mount failed fr=%d", (int)fr);
        ret = -100 - (int)fr;
        goto out;
    }
    log_printf("[SDAPP] fatfs mounted on '%s'", SDPath);

out:
    FatFs_Unlock();
    return ret;
}
