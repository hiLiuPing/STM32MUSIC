#include "internal_flash.h"

#include <string.h>

#include "main.h"
#include "log.h"

#define INTFLASH_FLAGS_CLEAR (FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR | \
                              FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR)

int IntFlash_Read(uint32_t offset, void *dst, uint32_t len)
{
    if ((dst == NULL) || (offset > INTFLASH_PARAM_SIZE) || (len > (INTFLASH_PARAM_SIZE - offset)))
    {
        return -1;
    }
    memcpy(dst, (const void *)(INTFLASH_PARAM_BASE + offset), len);
    return 0;
}

int IntFlash_Program(uint32_t offset, const uint32_t *words, uint32_t nwords)
{
    uint32_t i;
    HAL_StatusTypeDef st = HAL_OK;

    if ((words == NULL) || ((offset & 3U) != 0U) ||
        (nwords > (INTFLASH_PARAM_SIZE / 4U)) || (offset > (INTFLASH_PARAM_SIZE - nwords * 4U)))
    {
        return -1;
    }

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(INTFLASH_FLAGS_CLEAR);
    for (i = 0U; i < nwords; i++)
    {
        st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD,
                               INTFLASH_PARAM_BASE + offset + i * 4U,
                               (uint64_t)words[i]);
        if (st != HAL_OK)
        {
            break;
        }
    }
    HAL_FLASH_Lock();
    if (st != HAL_OK)
    {
        log_printf("[IFLASH] program fail at %lu st=%d\r\n",
                   (unsigned long)(offset + i * 4U), (int)st);
        return -1;
    }
    return 0;
}

int IntFlash_EraseParamSector(void)
{
    FLASH_EraseInitTypeDef init;
    uint32_t sector_err = 0U;
    HAL_StatusTypeDef st;
    uint32_t t0 = HAL_GetTick();

    memset(&init, 0, sizeof(init));
    init.TypeErase = FLASH_TYPEERASE_SECTORS;
    init.Banks = FLASH_BANK_1;
    init.Sector = FLASH_SECTOR_1;               /* 0x08004000 ~ 0x08007FFF (16KB) */
    init.NbSectors = 1U;
    init.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(INTFLASH_FLAGS_CLEAR);
    st = HAL_FLASHEx_Erase(&init, &sector_err);
    HAL_FLASH_Lock();
    if ((st != HAL_OK) || (sector_err != 0xFFFFFFFFU))
    {
        log_printf("[IFLASH] erase fail st=%d err=%lu\r\n", (int)st, (unsigned long)sector_err);
        return -1;
    }
    log_printf("[IFLASH] sector7 erased %lu ms\r\n", (unsigned long)(HAL_GetTick() - t0));
    return 0;
}
