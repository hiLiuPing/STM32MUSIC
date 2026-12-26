/*
 * FatFs 底层磁盘驱动适配：把 SD_Driver 绑定到 SD_NAND_* 块读写接口。
 * 替代 CubeMX 生成的 FATFS/Target/sd_diskio.c（后者走轮询 HAL + bsp_driver_sd.c）。
 */
#include "fatfs.h"

#include "sd_nand.h"

#define SD_FATFS_TIMEOUT_MS   500u

static volatile DSTATUS s_stat = STA_NOINIT;

static DSTATUS sd_disk_initialize(BYTE lun)
{
    (void)lun;
    if (SD_NAND_IsReady())
    {
        s_stat = 0u;
        return s_stat;
    }
    s_stat = (SD_NAND_Init() == SD_NAND_OK) ? 0u : (DSTATUS)STA_NOINIT;
    return s_stat;
}

static DSTATUS sd_disk_status(BYTE lun)
{
    (void)lun;
    if (!SD_NAND_IsReady())
    {
        s_stat |= STA_NOINIT;
    }
    return s_stat;
}

static DRESULT sd_disk_read(BYTE lun, BYTE *buff, DWORD sector, UINT count)
{
    (void)lun;
    if ((s_stat & STA_NOINIT) != 0u || buff == NULL) return RES_NOTRDY;
    if (SD_NAND_ReadBlocks((uint8_t *)buff, (uint32_t)sector, (uint32_t)count,
                           SD_FATFS_TIMEOUT_MS) != SD_NAND_OK)
    {
        return RES_ERROR;
    }
    return RES_OK;
}

static DRESULT sd_disk_write(BYTE lun, const BYTE *buff, DWORD sector, UINT count)
{
    (void)lun;
    if ((s_stat & STA_NOINIT) != 0u || buff == NULL) return RES_NOTRDY;
    if (SD_NAND_WriteBlocks((const uint8_t *)buff, (uint32_t)sector, (uint32_t)count,
                            SD_FATFS_TIMEOUT_MS) != SD_NAND_OK)
    {
        return RES_ERROR;
    }
    return RES_OK;
}

static DRESULT sd_disk_ioctl(BYTE lun, BYTE cmd, void *buff)
{
    (void)lun;
    if ((s_stat & STA_NOINIT) != 0u) return RES_NOTRDY;

    switch (cmd)
    {
    case CTRL_SYNC:
        return RES_OK;
    case GET_SECTOR_COUNT:
    {
        uint32_t blocks = 0u;
        if (buff == NULL || SD_NAND_GetInfo(&blocks, NULL) != SD_NAND_OK) return RES_ERROR;
        *(DWORD *)buff = (DWORD)blocks;
        return RES_OK;
    }
    case GET_SECTOR_SIZE:
        if (buff == NULL) return RES_ERROR;
        *(WORD *)buff = 512u;
        return RES_OK;
    case GET_BLOCK_SIZE:
        if (buff == NULL) return RES_ERROR;
        *(DWORD *)buff = 1u;              /* 擦除块大小（扇区数），本驱动不做擦除控制 */
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

const Diskio_drvTypeDef SD_Driver = {
    sd_disk_initialize,
    sd_disk_status,
    sd_disk_read,
    sd_disk_write,
    sd_disk_ioctl,
};
