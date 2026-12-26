#ifndef __SD_NAND_H__
#define __SD_NAND_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

/*
 * SD NAND（SDIO 总线，兼容 TF 卡）块设备驱动。
 * 参考 D:\下载\Pebby-Player-main\board\bsp\bsp_sdio.c 移植：
 *   初始化（卡识别 -> 4-bit 宽总线，失败回退 1-bit -> 切换运行时钟）
 *   + DMA 块读写（同步阻塞接口，仅任务上下文调用）。
 *
 * 硬件：SDIO D0~D3=PC8~PC11, CK=PC12, CMD=PD2
 *       DMA2 Stream3 / Channel4（收发共用，外设时钟 PLLQ=48MHz）
 */

typedef enum {
    SD_NAND_OK            = 0,   /* 成功                                     */
    SD_NAND_ERR_PARAM     = -1,  /* 参数错误                                 */
    SD_NAND_ERR_NOT_READY = -2,  /* 卡未识别 / 未初始化                      */
    SD_NAND_ERR_BUSY      = -3,  /* 卡不在 Transfer 态或总线忙               */
    SD_NAND_ERR_TIMEOUT   = -4,  /* 命令 / 数据传输超时                      */
    SD_NAND_ERR_CRC       = -5,  /* 命令 / 数据 CRC 校验失败                 */
    SD_NAND_ERR_OVERFLOW  = -6,  /* FIFO 上溢 / 下溢                         */
    SD_NAND_ERR_RANGE     = -7,  /* 块地址越界                               */
    SD_NAND_ERR_IO        = -8,  /* 其它 I/O 错误                            */
    SD_NAND_ERR_NO_MEM    = -9,  /* 同步对象创建失败                         */
    SD_NAND_ERR_NOT_SUPPORT = -10, /* 不支持的块大小等                       */
} sd_nand_err_t;

/**
 * @brief  初始化 SDIO 外设与 SD NAND 卡（任务上下文调用，内部使用 FreeRTOS
 *         互斥量/信号量，需在调度器启动后执行）。
 * @retval SD_NAND_OK 成功；其他值为错误码
 */
int SD_NAND_Init(void);

/**
 * @brief  去初始化：关闭 SDIO 外设并复位驱动状态。
 */
int SD_NAND_DeInit(void);

/**
 * @brief  驱动是否已就绪（初始化成功且卡处于 Transfer 态）。
 */
bool SD_NAND_IsReady(void);

/**
 * @brief  查询卡容量。
 * @param  [out] block_count: 总块数（可为 NULL）
 * @param  [out] block_size : 块大小，字节（可为 NULL）
 */
int SD_NAND_GetInfo(uint32_t *block_count, uint32_t *block_size);

/**
 * @brief  读数据块（同步阻塞，任务上下文）。
 * @param  buf:        数据缓冲区（非 4 字节对齐时内部逐块中转）
 * @param  lba:        起始块地址
 * @param  block_cnt:  块数量（0 视为成功且不动作）
 * @param  timeout_ms: 单批 DMA 与卡就绪等待超时（ms）
 */
int SD_NAND_ReadBlocks(uint8_t *buf, uint32_t lba, uint32_t block_cnt, uint32_t timeout_ms);

/**
 * @brief  写数据块（同步阻塞，返回时卡已完成编程）。
 * @param  buf:        数据缓冲区（非 4 字节对齐时内部逐块中转）
 * @param  lba:        起始块地址
 * @param  block_cnt:  块数量（0 视为成功且不动作）
 * @param  timeout_ms: 单批 DMA 与卡就绪等待超时（ms）
 */
int SD_NAND_WriteBlocks(const uint8_t *buf, uint32_t lba, uint32_t block_cnt, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* __SD_NAND_H__ */
