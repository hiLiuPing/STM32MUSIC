/*
 * SD NAND 存储应用：驱动初始化 -> 容量/原始块读验证 -> FatFs 挂载 -> 读写自测。
 * 由 HardwareInitTask 调用；失败仅打印日志，不阻塞其它任务。
 *
 * FatFs 访问统一用 FatFs_Lock/FatFs_Unlock 保护，与 USB MSC 工作任务共用
 * 同一把存储介质锁（见 fatfs_sync.c / usb_msc_app.c）。
 */
#include "sd_nand_app.h"

#include <stdio.h>
#include <string.h>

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

#if SD_APP_RW_TEST
    {
        static const char payload[] = "SD NAND test file, hello STM32F407!\r\n";
        static char rbuf[sizeof(payload) + 4];
        static FILINFO fno;
        char root[8];
        char path[64];
        UINT bw = 0u, br = 0u;
        size_t rl;

        snprintf(root, sizeof(root), "%s", SDPath);
        rl = strlen(root);
        while (rl > 0u && root[rl - 1u] == '/') root[--rl] = '\0';
        snprintf(path, sizeof(path), "%s/test.txt", root);

        /* 判断 test.txt 是否存在：不存在则新建并写入数据，存在则直接读取测试 */
        fr = f_stat(path, &fno);
        if (fr == FR_NO_FILE)
        {
            log_printf("[SDAPP] '%s' not found, create & write", path);
            fr = f_open(&SDFile, path, FA_CREATE_ALWAYS | FA_WRITE);
            if (fr == FR_OK)
            {
                fr = f_write(&SDFile, payload, (UINT)(sizeof(payload) - 1u), &bw);
                {
                    FRESULT fc = f_close(&SDFile);
                    if (fr == FR_OK) fr = fc;
                }
            }
            if (fr != FR_OK || bw != (UINT)(sizeof(payload) - 1u))
            {
                log_printf("[SDAPP] create/write test failed fr=%d bw=%u", (int)fr, (unsigned)bw);
                ret = -100 - (int)fr;
                goto out;
            }
            log_printf("[SDAPP] create/write ok (%u bytes)", (unsigned)bw);
        }
        else if (fr == FR_OK)
        {
            log_printf("[SDAPP] '%s' exists (size=%lu), skip write",
                       path, (unsigned long)fno.fsize);
        }
        else
        {
            log_printf("[SDAPP] stat '%s' failed fr=%d", path, (int)fr);
            ret = -100 - (int)fr;
            goto out;
        }

        /* 读取测试：打开 -> 读取 -> 与写入内容比对 */
        bw = (UINT)(sizeof(payload) - 1u);
        memset(rbuf, 0, sizeof(rbuf));
        fr = f_open(&SDFile, path, FA_READ);
        if (fr == FR_OK)
        {
            fr = f_read(&SDFile, rbuf, bw, &br);
            {
                FRESULT fc = f_close(&SDFile);
                if (fr == FR_OK) fr = fc;
            }
        }
        if (fr == FR_OK && br == bw && memcmp(rbuf, payload, bw) == 0)
        {
            log_printf("[SDAPP] read test ok (%u bytes): %s", (unsigned)br, rbuf);
        }
        else
        {
            log_printf("[SDAPP] read test failed fr=%d br=%u data='%s'", (int)fr, (unsigned)br, rbuf);
            ret = -100 - (int)fr;
            goto out;
        }
    }
#endif

out:
    FatFs_Unlock();
    return ret;
}
