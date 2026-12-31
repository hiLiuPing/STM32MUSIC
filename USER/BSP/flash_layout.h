#ifndef __FLASH_LAYOUT_H__
#define __FLASH_LAYOUT_H__

/*
 * STM32F407VET6 内部 Flash（512KB）分区：
 *   Sector 0 (0x08000000, 16KB)             : Bootloader
 *   Sector 1 (0x08004000, 16KB)             : 掉电配置参数区，与 Bootloader 共用但分区：
 *                                               - 偏移 0x0000~0x03FF (1KB)：Bootloader 固件描述符槽位（追加式）
 *                                               - 偏移 0x0400~0x3FFF (15KB)：APP 应用配置日志（settings_store_app）
 *   Sector 2~7 (0x08008000~0x0807FFFF, 480KB): 应用固件（链接脚本 STM32MUSIC.sct）
 *
 * 注意：擦除只能按整个扇区进行；APP 启动时须把 VTOR 指向 FLASH_APP_BASE。
 * 由于整扇区擦除会波及另一方，APP 擦除本扇区前必须备份并回写 Bootloader 描述符区；
 * Bootloader 侧同理（其描述符槽位写满后擦除时需备份 APP 配置区）。
 */
#define FLASH_BOOT_BASE         0x08000000UL
#define FLASH_BOOT_SIZE         0x00004000UL    /* Sector 0 = 16KB */
#define FLASH_PARAM_BASE        0x08004000UL
#define FLASH_PARAM_SIZE        0x00004000UL    /* Sector 1 = 16KB */
#define FLASH_PARAM_BOOT_DESC_OFFSET    0x00000000UL
#define FLASH_PARAM_BOOT_DESC_SIZE      0x00000400UL    /* 1KB：64 x 16B 描述符槽 */
#define FLASH_PARAM_SETTINGS_OFFSET     0x00000400UL
#define FLASH_PARAM_SETTINGS_SIZE       (FLASH_PARAM_SIZE - FLASH_PARAM_SETTINGS_OFFSET)
#define FLASH_APP_BASE          0x08008000UL
#define FLASH_APP_SIZE          0x00078000UL    /* Sector 2~7 = 480KB */

#endif /* __FLASH_LAYOUT_H__ */
