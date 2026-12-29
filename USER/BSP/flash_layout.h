#ifndef __FLASH_LAYOUT_H__
#define __FLASH_LAYOUT_H__

/*
 * STM32F407VET6 内部 Flash（512KB）分区：
 *   Sector 0 (0x08000000, 16KB)             : Bootloader
 *   Sector 1 (0x08004000, 16KB)             : 掉电配置参数区（日志式存储，settings_store_app）
 *   Sector 2~7 (0x08008000~0x0807FFFF, 480KB): 应用固件（链接脚本 STM32MUSIC.sct）
 *
 * 注意：擦除只能按整个扇区进行；APP 启动时须把 VTOR 指向 FLASH_APP_BASE。
 */
#define FLASH_BOOT_BASE         0x08000000UL
#define FLASH_BOOT_SIZE         0x00004000UL    /* Sector 0 = 16KB */
#define FLASH_PARAM_BASE        0x08004000UL
#define FLASH_PARAM_SIZE        0x00004000UL    /* Sector 1 = 16KB */
#define FLASH_APP_BASE          0x08008000UL
#define FLASH_APP_SIZE          0x00078000UL    /* Sector 2~7 = 480KB */

#endif /* __FLASH_LAYOUT_H__ */
