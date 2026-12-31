#ifndef __SD_NAND_APP_H__
#define __SD_NAND_APP_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/*
 * SD NAND 存储应用层：
 *   - 初始化 SD_NAND 驱动并打印容量、原始块读取结果
 *   - 挂载 FatFs（卷标由 FATFS_LinkDriver 生成，通常是 "0:"）
 */

/**
 * @brief  初始化 SD NAND 与 FatFs，失败只打印日志不影响系统其它任务。
 * @retval 0 成功；负数为 sd_nand_err_t 或 -100 - FRESULT
 */
int SD_App_Init(void);

#ifdef __cplusplus
}
#endif

#endif /* __SD_NAND_APP_H__ */
