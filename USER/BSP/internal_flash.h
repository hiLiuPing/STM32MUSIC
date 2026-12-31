#ifndef __INTERNAL_FLASH_H__
#define __INTERNAL_FLASH_H__

/*
 * STM32F407 内部 Flash 参数区 BSP（Sector 1, 0x08004000~0x08007FFF, 16KB）。
 *
 * 分区见 flash_layout.h：Sector 0 放 Bootloader；Sector 1 为掉电配置参数区，
 * 前 1KB（偏移 0x000~0x3FF）保留给 Bootloader 固件描述符槽位，APP 配置日志
 * 从偏移 0x400 开始；APP 固件从 Sector 2（0x08008000）开始。
 * 擦除粒度为整个 Sector 1（16KB）。
 * 只提供裸读写/擦除，记录格式与掉电安全策略由 APP 层 settings_store_app 负责。
 */

#include <stdint.h>
#include "flash_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

#define INTFLASH_PARAM_BASE     FLASH_PARAM_BASE
#define INTFLASH_PARAM_SIZE     FLASH_PARAM_SIZE    /* Sector 1 = 16KB */

/* 从参数区偏移 offset 处读取 len 字节到 dst。返回 0 成功，-1 参数非法。 */
int IntFlash_Read(uint32_t offset, void *dst, uint32_t len);

/* 以 32bit 字编程（仅能把 1 写为 0，目标区域须已擦除为 0xFF）。返回 0 成功，-1 失败。 */
int IntFlash_Program(uint32_t offset, const uint32_t *words, uint32_t nwords);

/* 擦除整个参数扇区（通常 1~2 秒，期间取指停顿）。返回 0 成功，-1 失败。 */
int IntFlash_EraseParamSector(void);

#ifdef __cplusplus
}
#endif

#endif /* __INTERNAL_FLASH_H__ */
