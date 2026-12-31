/*
 * SD NAND（SDIO 总线）驱动 —— 移植自 D:\下载\Pebby-Player-main\board\bsp\bsp_sdio.c
 *
 * 与参考工程的差异：OS 适配层由项目的 os_svc 替换为 FreeRTOS 原语
 * （xSemaphoreCreateMutex / xSemaphoreGiveFromISR / vTaskDelay 等），
 * 其余时钟计算、4-bit 切换回退、DMA 批处理、异常中止清理逻辑保持一致。
 *
 * 硬件连接（Core/Src/sdio.c 已由 CubeMX 生成 GPIO/AF12 配置）：
 *   D0~D3 = PC8~PC11, CK = PC12, CMD = PD2
 *   SDIO_CK = SDIOCLK / (CLKDIV + 2)，SDIOCLK = PLLQ 输出 = 48MHz
 *   DMA2 Stream3 / Channel4 收发共用
 */
#include "sd_nand.h"

#include <string.h>

#include "main.h"
#include "log.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

/* Core/Src/sdio.c 中 CubeMX 生成的句柄；MX_SDIO_SD_Init() 已设置 Instance=SDIO */
extern SD_HandleTypeDef hsd;

/* ================================================================ 配置 */
#define SD_NAND_DMA_MAX_BLOCKS       8u        /* 单批 DMA 最多块数           */
#define SD_NAND_RUN_CLOCK_HZ         6000000u  /* 传输阶段目标时钟（Hz）      */
#define SD_NAND_SDIO_IRQ_PRIO        7u        /* 需 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5) */
#define SD_NAND_DMA_IRQ_PRIO         6u
#define SD_NAND_SDIOCLK_FALLBACK_HZ  48000000u /* PLL 参数异常时的兜底值      */
#define SD_NAND_BLOCK_SIZE           512u
#define SD_NAND_RECOVER_MIN_MS       2000u     /* 两次异常恢复的最小间隔（ms） */

/* ================================================================ 状态 */
static DMA_HandleTypeDef s_hdma;
static SemaphoreHandle_t s_mutex;          /* 保护总线/中转缓冲区          */
static SemaphoreHandle_t s_done;           /* DMA 完成/错误中断通知        */
static volatile int      s_result;         /* 当前传输结果                 */
static uint32_t          s_bounce[128];    /* 非字对齐缓冲区的中转扇区     */
static volatile bool     s_ready;
static TickType_t        s_last_recover;   /* 上次异常重初始化时刻         */
static bool              s_recover_valid;

static int sd_nand_hw_init_locked(void);   /* 需持有 s_mutex 调用          */

/* ================================================================ 内部辅助 */
/* 读 RCC 推导 SDIOCLK：SDIOCLK = (HSE / PLLM) * PLLN / PLLQ */
static uint32_t sd_nand_sdioclk_hz(void)
{
    uint32_t pllcfgr = RCC->PLLCFGR;
    uint32_t pllm = pllcfgr & RCC_PLLCFGR_PLLM;
    uint32_t plln = (pllcfgr & RCC_PLLCFGR_PLLN) >> RCC_PLLCFGR_PLLN_Pos;
    uint32_t pllq = (pllcfgr & RCC_PLLCFGR_PLLQ) >> RCC_PLLCFGR_PLLQ_Pos;

    if ((RCC->CR & RCC_CR_PLLON) == 0u) return SD_NAND_SDIOCLK_FALLBACK_HZ;
    if (pllm == 0u || plln == 0u || pllq == 0u) return SD_NAND_SDIOCLK_FALLBACK_HZ;

    return (uint32_t)(((uint64_t)HSE_VALUE * plln) / ((uint64_t)pllm * pllq));
}

/* 由目标频率反推分频：向上取整保证不超频（CLKDIV 为 8 位） */
static uint32_t sd_nand_calc_div(uint32_t sdioclk_hz, uint32_t freq_hz)
{
    uint32_t div;

    if (freq_hz == 0u) return 0x76u;
    if (freq_hz >= sdioclk_hz / 2u) return 0u;          /* 已达最高档 */

    div = (sdioclk_hz + freq_hz - 1u) / freq_hz - 2u;
    if (div > 255u) div = 255u;
    return div;
}

/* HAL 错误位翻译为驱动错误码 */
static int sd_nand_map_error(const SD_HandleTypeDef *h)
{
    uint32_t e = h->ErrorCode;

    if (e & (HAL_SD_ERROR_CMD_RSP_TIMEOUT | HAL_SD_ERROR_DATA_TIMEOUT |
             HAL_SD_ERROR_TIMEOUT))                          return SD_NAND_ERR_TIMEOUT;
    if (e & (HAL_SD_ERROR_CMD_CRC_FAIL | HAL_SD_ERROR_DATA_CRC_FAIL)) return SD_NAND_ERR_CRC;
    if (e & (HAL_SD_ERROR_RX_OVERRUN | HAL_SD_ERROR_TX_UNDERRUN))     return SD_NAND_ERR_OVERFLOW;
    if (e & HAL_SD_ERROR_ADDR_MISALIGNED)                    return SD_NAND_ERR_RANGE;
    if (e & HAL_SD_ERROR_PARAM)                              return SD_NAND_ERR_PARAM;
    return SD_NAND_ERR_IO;
}

/* 卡是否处于 Transfer 态：HAL 状态机与卡侧状态都就绪才算可用 */
static bool sd_nand_card_ready(void)
{
    if (hsd.State != HAL_SD_STATE_READY) return false;
    if (hsd.SdCard.LogBlockNbr == 0u) return false;
    return (HAL_SD_GetCardState(&hsd) == HAL_SD_CARD_TRANSFER);
}

/* ================================================================ HAL 回调 */
void HAL_SD_RxCpltCallback(SD_HandleTypeDef *h)
{
    if (h != &hsd) return;
    s_result = (h->ErrorCode != HAL_SD_ERROR_NONE) ? sd_nand_map_error(h) : SD_NAND_OK;
    if (s_done != NULL)
    {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(s_done, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

void HAL_SD_TxCpltCallback(SD_HandleTypeDef *h)
{
    HAL_SD_RxCpltCallback(h);
}

void HAL_SD_ErrorCallback(SD_HandleTypeDef *h)
{
    if (h != &hsd) return;
    s_result = sd_nand_map_error(h);
    if (s_done != NULL)
    {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(s_done, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

/* 中断入口定义在本模块，避免与 Core/Src/stm32f4xx_it.c（CubeMX 未生成 SDIO/
 * DMA2_Stream3 入口）重复；启动文件中的弱符号向量由此覆盖。 */
void SDIO_IRQHandler(void)
{
    if (hsd.Instance != NULL)
    {
        HAL_SD_IRQHandler(&hsd);
    }
}

void DMA2_Stream3_IRQHandler(void)
{
    if (s_hdma.Instance != NULL)
    {
        HAL_DMA_IRQHandler(&s_hdma);
    }
}

/* ================================================================ DMA 批传输 */
/* 持有 s_mutex 时执行一个已对齐的批次。返回前已停止 DMA，不再访问调用方缓冲区。 */
static int sd_nand_dma_batch(uint8_t *data, uint32_t lba, uint32_t blocks,
                             uint32_t timeout_ms, uint8_t write)
{
    const char *phase = "start";
    HAL_StatusTypeDef st;
    /* 必须用 FreeRTOS tick 计时：tickless 休眠期间 HAL_GetTick 会暂停，
     * 若用 HAL_GetTick 判超时，卡忙时等待循环可能永远不超时。 */
    TickType_t start = xTaskGetTickCount();
    uint32_t elapsed_ms;
    TickType_t wait;
    int rc;

    (void)xSemaphoreTake(s_done, 0);       /* 清掉可能残留的完成信号 */
    s_result = SD_NAND_ERR_BUSY;

    /* 先等 HAL 把命令与数据通路启动好，再放开中断，避免完成中断抢跑 */
    HAL_NVIC_DisableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_DisableIRQ(SDIO_IRQn);
    st = write ? HAL_SD_WriteBlocks_DMA(&hsd, data, lba, blocks)
               : HAL_SD_ReadBlocks_DMA(&hsd, data, lba, blocks);
    if (st != HAL_OK)
    {
        rc = (st == HAL_BUSY) ? SD_NAND_ERR_BUSY : sd_nand_map_error(&hsd);
        goto abort;
    }
    HAL_NVIC_EnableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_EnableIRQ(SDIO_IRQn);

    phase = "data";
    elapsed_ms = (uint32_t)(xTaskGetTickCount() - start) * (uint32_t)portTICK_PERIOD_MS;
    wait = (elapsed_ms < timeout_ms) ? pdMS_TO_TICKS(timeout_ms - elapsed_ms) : 0;
    if (xSemaphoreTake(s_done, wait) != pdTRUE)
    {
        rc = SD_NAND_ERR_TIMEOUT;
        goto abort;
    }
    rc = s_result;
    if (rc != SD_NAND_OK) goto abort;

    phase = "ready";
    while (!sd_nand_card_ready())
    {
        if (hsd.ErrorCode != HAL_SD_ERROR_NONE)
        {
            rc = sd_nand_map_error(&hsd);
            goto abort;
        }
        elapsed_ms = (uint32_t)(xTaskGetTickCount() - start) * (uint32_t)portTICK_PERIOD_MS;
        if (elapsed_ms >= timeout_ms)
        {
            rc = SD_NAND_ERR_TIMEOUT;
            goto abort;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return SD_NAND_OK;

abort:
    {
        uint32_t sd_error = hsd.ErrorCode;
        uint32_t dma_error = (s_hdma.Instance != NULL) ? s_hdma.ErrorCode : 0u;
        uint32_t sd_status = SDIO->STA;
        uint32_t remaining = (s_hdma.Instance != NULL) ? s_hdma.Instance->NDTR : 0u;
        uint32_t cmd = SDIO->CMD & SDIO_CMD_CMDINDEX;
        uint32_t resp = SDIO->RESPCMD;
        elapsed_ms = (uint32_t)(xTaskGetTickCount() - start) * (uint32_t)portTICK_PERIOD_MS;

        /* 启动失败和超时均需停止 DMA，防止中断继续写/读调用方缓冲区 */
        __HAL_SD_DISABLE_IT(&hsd, SDIO_IT_DATAEND | SDIO_IT_DCRCFAIL |
                                  SDIO_IT_DTIMEOUT | SDIO_IT_TXUNDERR | SDIO_IT_RXOVERR);
        __HAL_SD_DMA_DISABLE(&hsd);
        (void)HAL_SD_Abort(&hsd);
        if (s_hdma.State == HAL_DMA_STATE_BUSY) (void)HAL_DMA_Abort(&s_hdma);
        HAL_NVIC_ClearPendingIRQ(SDIO_IRQn);
        HAL_NVIC_ClearPendingIRQ(DMA2_Stream3_IRQn);
        HAL_NVIC_EnableIRQ(SDIO_IRQn);
        HAL_NVIC_EnableIRQ(DMA2_Stream3_IRQn);

        log_printf("[SDNAND] %s lba=%lu rc=%d sd=%08lX dma=%08lX sta=%08lX ndtr=%lu phase=%s cmd=%lu resp=%lu ms=%lu",
                   write ? "write" : "read", (unsigned long)lba, rc,
                   (unsigned long)sd_error, (unsigned long)dma_error,
                   (unsigned long)sd_status, (unsigned long)remaining, phase,
                   (unsigned long)cmd, (unsigned long)resp, (unsigned long)elapsed_ms);
    }
    return rc;
}

/* 异常后重新初始化 SDIO/DMA 与卡：仅在持有 s_mutex 时调用。
 * HAL_SD_Abort 只结束当前传输，卡若进入非 Transfer 态或 HAL 状态机残留错误，
 * 后续读写会持续失败；这里做一次完整的 DeInit -> Init 让卡回到可用状态。
 * 带最小间隔限制，避免卡真正损坏时每次读写都重初始化造成长时间阻塞。 */
static int sd_nand_recover_locked(void)
{
    TickType_t now = xTaskGetTickCount();

    if (s_recover_valid &&
        ((uint32_t)(now - s_last_recover) * (uint32_t)portTICK_PERIOD_MS) < SD_NAND_RECOVER_MIN_MS)
    {
        return SD_NAND_ERR_BUSY;
    }
    s_last_recover = now;
    s_recover_valid = true;

    s_ready = false;
    HAL_NVIC_DisableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_DisableIRQ(SDIO_IRQn);
    if (hsd.Instance != NULL && hsd.State != HAL_SD_STATE_RESET)
    {
        (void)HAL_SD_DeInit(&hsd);
    }
    if (s_hdma.Instance != NULL)
    {
        (void)HAL_DMA_DeInit(&s_hdma);
    }
    memset(&hsd.SdCard, 0, sizeof(hsd.SdCard));
    return sd_nand_hw_init_locked();
}

/* ================================================================ 块传输 */
static int sd_nand_transfer(uint8_t *buf, uint32_t lba, uint32_t block_cnt,
                            uint32_t timeout_ms, uint8_t write)
{
    int rc = SD_NAND_OK;

    if (buf == NULL && block_cnt != 0u) return SD_NAND_ERR_PARAM;
    if (block_cnt == 0u) return SD_NAND_OK;
    if (s_mutex == NULL || s_done == NULL) return SD_NAND_ERR_NOT_READY;

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeout_ms + 50u)) != pdTRUE)
    {
        return SD_NAND_ERR_BUSY;
    }

    if (!s_ready || !sd_nand_card_ready())
    {
        /* 卡不在 Transfer 态（例如上次异常后未恢复）：尝试重新初始化，仍失败则报未就绪 */
        if (sd_nand_recover_locked() != SD_NAND_OK || !s_ready || !sd_nand_card_ready())
        {
            rc = SD_NAND_ERR_NOT_READY;
            goto done;
        }
    }

    {
        uint32_t total = hsd.SdCard.LogBlockNbr;
        if (lba >= total || block_cnt > total - lba)
        {
            rc = SD_NAND_ERR_RANGE;
            goto done;
        }
    }

    while (block_cnt != 0u)
    {
        uint32_t blocks = (block_cnt < SD_NAND_DMA_MAX_BLOCKS) ? block_cnt : SD_NAND_DMA_MAX_BLOCKS;
        uint8_t *data = buf;
        bool bounce = (((uintptr_t)buf & 3u) != 0u);
        bool retried = false;

        if (bounce)
        {
            /* SDIO DMA 使用字对齐，非对齐缓冲区逐块经中转扇区搬运 */
            blocks = 1u;
            data = (uint8_t *)s_bounce;
            if (write) memcpy(data, buf, SD_NAND_BLOCK_SIZE);
        }

retry:
        rc = sd_nand_dma_batch(data, lba, blocks, timeout_ms, write);
        if (rc != SD_NAND_OK)
        {
            /* 超时/CRC/溢出/IO 等异常：重新初始化卡后重试一次当前批次 */
            if (!retried &&
                (rc == SD_NAND_ERR_TIMEOUT || rc == SD_NAND_ERR_CRC ||
                 rc == SD_NAND_ERR_OVERFLOW || rc == SD_NAND_ERR_IO ||
                 rc == SD_NAND_ERR_BUSY))
            {
                retried = true;
                if (sd_nand_recover_locked() == SD_NAND_OK)
                {
                    log_printf("[SDNAND] recovered after rc=%d, retry lba=%lu",
                               rc, (unsigned long)lba);
                    goto retry;
                }
            }
            break;
        }

        if (!write && bounce) memcpy(buf, data, SD_NAND_BLOCK_SIZE);

        block_cnt -= blocks;
        lba += blocks;
        buf += blocks * SD_NAND_BLOCK_SIZE;
    }

done:
    (void)xSemaphoreGive(s_mutex);
    return rc;
}

int SD_NAND_ReadBlocks(uint8_t *buf, uint32_t lba, uint32_t block_cnt, uint32_t timeout_ms)
{
    return sd_nand_transfer(buf, lba, block_cnt, timeout_ms, 0u);
}

int SD_NAND_WriteBlocks(const uint8_t *buf, uint32_t lba, uint32_t block_cnt, uint32_t timeout_ms)
{
    return sd_nand_transfer((uint8_t *)buf, lba, block_cnt, timeout_ms, 1u);
}

/* ================================================================ 初始化 */
/* 重新初始化 SDIO 外设、DMA 与卡（需持有 s_mutex）。用于首次初始化与异常恢复。 */
static int sd_nand_hw_init_locked(void)
{
    uint32_t sdioclk;
    uint32_t div;
    int rc = SD_NAND_OK;

    s_ready = false;

    sdioclk = sd_nand_sdioclk_hz();
    div = sd_nand_calc_div(sdioclk, SD_NAND_RUN_CLOCK_HZ);

    __HAL_RCC_SDIO_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();

    /* DMA2 Stream3 / Channel4：SDIO 收发共用，字对齐 + FIFO 突发 */
    memset(&s_hdma, 0, sizeof(s_hdma));
    s_hdma.Instance = DMA2_Stream3;
    s_hdma.Init.Channel = DMA_CHANNEL_4;
    s_hdma.Init.Direction = DMA_PERIPH_TO_MEMORY;
    s_hdma.Init.PeriphInc = DMA_PINC_DISABLE;
    s_hdma.Init.MemInc = DMA_MINC_ENABLE;
    s_hdma.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
    s_hdma.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
    s_hdma.Init.Mode = DMA_PFCTRL;
    s_hdma.Init.Priority = DMA_PRIORITY_HIGH;
    s_hdma.Init.FIFOMode = DMA_FIFOMODE_ENABLE;
    s_hdma.Init.FIFOThreshold = DMA_FIFO_THRESHOLD_FULL;
    s_hdma.Init.MemBurst = DMA_MBURST_INC4;
    s_hdma.Init.PeriphBurst = DMA_PBURST_INC4;
    if (HAL_DMA_Init(&s_hdma) != HAL_OK)
    {
        rc = SD_NAND_ERR_IO;
        goto failed;
    }
    __HAL_LINKDMA(&hsd, hdmarx, s_hdma);
    __HAL_LINKDMA(&hsd, hdmatx, s_hdma);

    HAL_NVIC_SetPriority(DMA2_Stream3_IRQn, SD_NAND_DMA_IRQ_PRIO, 0u);
    HAL_NVIC_EnableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_SetPriority(SDIO_IRQn, SD_NAND_SDIO_IRQ_PRIO, 0u);
    HAL_NVIC_EnableIRQ(SDIO_IRQn);

    /* HAL_SD_Init 仅在句柄为复位态时才执行 MSP 与上电，重复初始化须先收尾 */
    if (hsd.State != HAL_SD_STATE_RESET)
    {
        (void)HAL_SD_DeInit(&hsd);
    }

    hsd.Instance = SDIO;
    hsd.Init.ClockEdge = SDIO_CLOCK_EDGE_RISING;
    hsd.Init.ClockBypass = SDIO_CLOCK_BYPASS_DISABLE;
    hsd.Init.ClockPowerSave = SDIO_CLOCK_POWER_SAVE_DISABLE;
    hsd.Init.BusWide = SDIO_BUS_WIDE_1B;
    hsd.Init.HardwareFlowControl = SDIO_HARDWARE_FLOW_CONTROL_DISABLE;
    hsd.Init.ClockDiv = SDIO_INIT_CLK_DIV;         /* 识别阶段约 400kHz */

    if (HAL_SD_Init(&hsd) != HAL_OK)
    {
        rc = sd_nand_map_error(&hsd);
        goto failed;
    }

    if (hsd.SdCard.LogBlockSize != SD_NAND_BLOCK_SIZE)
    {
        rc = SD_NAND_ERR_NOT_SUPPORT;
        goto failed;
    }

    /* 切 4-bit 宽总线，失败回退 1-bit（部分 SD NAND 仅支持 1-bit） */
    if (HAL_SD_ConfigWideBusOperation(&hsd, SDIO_BUS_WIDE_4B) == HAL_OK)
    {
        hsd.Init.BusWide = SDIO_BUS_WIDE_4B;
    }
    else
    {
        log_printf("[SDNAND] wide bus failed err=%08lX, retry 1-bit", (unsigned long)hsd.ErrorCode);
        hsd.ErrorCode = HAL_SD_ERROR_NONE;
        if (HAL_SD_ConfigWideBusOperation(&hsd, SDIO_BUS_WIDE_1B) != HAL_OK)
        {
            rc = sd_nand_map_error(&hsd);
            goto failed;
        }
        hsd.Init.BusWide = SDIO_BUS_WIDE_1B;
    }

    /* 识卡与线宽切换后再提速，并允许空闲时停钟 */
    hsd.Init.ClockPowerSave = SDIO_CLOCK_POWER_SAVE_ENABLE;
    MODIFY_REG(SDIO->CLKCR, SDIO_CLKCR_CLKDIV | SDIO_CLKCR_PWRSAV,
               div | hsd.Init.ClockPowerSave);
    hsd.Init.ClockDiv = (uint8_t)div;

    s_ready = true;

    log_printf("[SDNAND] init ok: %lu blocks x %lu B, bus=%s, clock=%lu Hz, rca=0x%04lX",
               (unsigned long)hsd.SdCard.LogBlockNbr,
               (unsigned long)hsd.SdCard.LogBlockSize,
               (hsd.Init.BusWide == SDIO_BUS_WIDE_4B) ? "4-bit" : "1-bit",
               (unsigned long)(sdioclk / (div + 2u)),
               (unsigned long)hsd.SdCard.RelCardAdd);
    return SD_NAND_OK;

failed:
    HAL_NVIC_DisableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_DisableIRQ(SDIO_IRQn);
    if (hsd.State != HAL_SD_STATE_RESET) (void)HAL_SD_DeInit(&hsd);
    if (s_hdma.Instance != NULL) (void)HAL_DMA_DeInit(&s_hdma);
    memset(&hsd.SdCard, 0, sizeof(hsd.SdCard));
    log_printf("[SDNAND] init failed rc=%d err=%08lX", rc, (unsigned long)hsd.ErrorCode);
    return rc;
}

int SD_NAND_Init(void)
{
    int rc;

    if (s_mutex == NULL) s_mutex = xSemaphoreCreateMutex();
    if (s_done == NULL)  s_done = xSemaphoreCreateBinary();
    if (s_mutex == NULL || s_done == NULL) return SD_NAND_ERR_NO_MEM;

    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) return SD_NAND_ERR_BUSY;
    rc = sd_nand_hw_init_locked();
    (void)xSemaphoreGive(s_mutex);
    return rc;
}

int SD_NAND_DeInit(void)
{
    if (s_mutex == NULL) return SD_NAND_OK;
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) return SD_NAND_ERR_BUSY;

    s_ready = false;
    HAL_NVIC_DisableIRQ(DMA2_Stream3_IRQn);
    HAL_NVIC_DisableIRQ(SDIO_IRQn);
    if (hsd.Instance != NULL && hsd.State != HAL_SD_STATE_RESET)
    {
        (void)HAL_SD_DeInit(&hsd);
    }
    if (s_hdma.Instance != NULL)
    {
        (void)HAL_DMA_DeInit(&s_hdma);
        s_hdma.Instance = NULL;
    }
    memset(&hsd.SdCard, 0, sizeof(hsd.SdCard));

    (void)xSemaphoreGive(s_mutex);
    return SD_NAND_OK;
}

bool SD_NAND_IsReady(void)
{
    return s_ready && (hsd.State == HAL_SD_STATE_READY) && (hsd.SdCard.LogBlockNbr != 0u);
}

int SD_NAND_GetInfo(uint32_t *block_count, uint32_t *block_size)
{
    if (block_count == NULL && block_size == NULL) return SD_NAND_ERR_PARAM;
    if (!s_ready || hsd.SdCard.LogBlockNbr == 0u) return SD_NAND_ERR_NOT_READY;

    if (block_count != NULL) *block_count = hsd.SdCard.LogBlockNbr;
    if (block_size != NULL)  *block_size = hsd.SdCard.LogBlockSize;
    return SD_NAND_OK;
}
