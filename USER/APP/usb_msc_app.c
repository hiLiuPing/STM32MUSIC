/*
 * USB MSC（大容量存储 / U 盘模式）服务。
 *
 * 参考 D:\下载\Pebby-Player-main\framework\services\usb\msc\usb_msc_svc.c 的
 * 异步块传输模型移植，OS 原语替换为本工程 FreeRTOS：
 *  - USB 中断（OTG_FS, 优先级 6）里的 STORAGE_Read/Write 仅提交 512B 请求，
 *    返回 MSC_IO_PENDING，不在中断里跑 SDIO DMA 阻塞流程；
 *  - 工作任务拷贝到本地对齐缓冲后执行 SD_NAND_ReadBlocks / WriteBlocks，
 *    在 taskENTER_CRITICAL() 内回调 SCSI_CompleteIO() 推进 BOT 状态机；
 *  - 进入 U 盘模式前卸载本地 FatFs 卷，退出时重新挂载；
 *  - SD 块读写与本地 FatFs 操作共用 FatFs_Lock 大锁，满足读写互斥。
 */
#include "usb_msc_app.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "main.h"
#include "log.h"
#include "sd_nand.h"
#include "fatfs.h"
#include "fatfs_sync.h"
#include "usb_device.h"
#include "usbd_msc.h"

/* usb_device.c 中定义的 MSC 设备句柄 */
extern USBD_HandleTypeDef hUsbDeviceFS;

/* ================================================================ 配置 */
#define USB_MSC_LUN                  0u
#define USB_MSC_REQ_MAX_BYTES        512u
#define USB_MSC_IO_TIMEOUT_MS        1000u
#define USB_MSC_WORKER_STACK_WORDS   512u
#define USB_MSC_WORKER_PRIO          (tskIDLE_PRIORITY + 3)
#define USB_MSC_LOCK_TIMEOUT_MS      2000u

/* ================================================================ 状态 */
typedef struct {
    uint8_t  *buf;
    void    (*complete)(int result);
    uint32_t  lba;
    uint32_t  media_gen;
    uint16_t  blocks;
    uint16_t  bytes;
    uint8_t   write;
    uint8_t   valid;
} msc_request_t;

static SemaphoreHandle_t s_api_lock;       /* 串行化启停 */
static SemaphoreHandle_t s_wake;           /* 唤醒工作任务（请求/弹出事件） */
static TaskHandle_t      s_task;

static volatile uint8_t  s_inited;
static volatile uint8_t  s_enabled;        /* U 盘模式已打开，本地卷已卸载 */
static volatile uint8_t  s_ready;          /* 介质可被 USB 主机访问 */
static volatile uint8_t  s_ejected;        /* 主机已弹出介质 */
static volatile uint8_t  s_eject_pending;  /* 弹出事件等待工作任务处理 */
static volatile uint8_t  s_worker_busy;    /* 工作任务正在处理一个请求 */
static volatile uint32_t s_blocks;
static volatile uint16_t s_block_size;
static volatile uint32_t s_usb_gen;        /* BOT 复位/取消计数，丢弃过期完成 */
static volatile uint32_t s_media_gen;      /* 启停/介质切换计数 */
static msc_request_t     s_req;

/* ================================================================ 协议完成回调 */
/* 在临界区（USB 中断已屏蔽）内由工作任务调用，对应参考实现 storage_complete。 */
static void usb_msc_complete(int result)
{
    uint32_t saved_class = hUsbDeviceFS.classId;

    hUsbDeviceFS.classId = 0u;             /* 当前仅注册 MSC 一个类 */
    SCSI_CompleteIO(&hUsbDeviceFS, result);
    hUsbDeviceFS.classId = saved_class;
}

/* ================================================================ 工作任务 */
static void usb_msc_worker(void *arg)
{
    uint32_t scratch[USB_MSC_REQ_MAX_BYTES / sizeof(uint32_t)];
    (void)arg;

    for (;;)
    {
        msc_request_t job;
        uint32_t usb_gen = 0u;
        int rc = -1;
        uint8_t have_job = 0u;
        uint8_t active = 0u;

        (void)xSemaphoreTake(s_wake, portMAX_DELAY);

        /* 主机弹出事件：在任务上下文关闭 U 盘模式并恢复本地 FAT 卷。 */
        if (s_eject_pending)
        {
            s_eject_pending = 0u;
            log_printf("[USB] MSC media ejected by host, restore local fs");
            (void)USB_MSC_App_SetEnabled(0u);
            continue;
        }

        taskENTER_CRITICAL();
        job = s_req;
        s_req.valid = 0u;
        s_req.buf = NULL;
        usb_gen = s_usb_gen;
        have_job = (job.valid && job.buf != NULL) ? 1u : 0u;
        if (have_job && s_enabled && s_ready && !s_ejected &&
            job.media_gen == s_media_gen)
        {
            active = 1u;
            s_worker_busy = 1u;
            if (job.write)
            {
                memcpy(scratch, job.buf, job.bytes);
            }
        }
        taskEXIT_CRITICAL();

        if (active)
        {
            /* 与本地 FatFs 操作互斥；DMA 缓冲 scratch 4 字节对齐。 */
            if (FatFs_Lock(USB_MSC_LOCK_TIMEOUT_MS) == 0)
            {
                if (job.write)
                {
                    rc = SD_NAND_WriteBlocks((const uint8_t *)scratch, job.lba,
                                             job.blocks, USB_MSC_IO_TIMEOUT_MS);
                }
                else
                {
                    rc = SD_NAND_ReadBlocks((uint8_t *)scratch, job.lba,
                                            job.blocks, USB_MSC_IO_TIMEOUT_MS);
                }
                FatFs_Unlock();
            }
            if (rc != SD_NAND_OK)
            {
                log_printf("[USB] %s lba=%lu blocks=%u failed rc=%d",
                           job.write ? "write" : "read",
                           (unsigned long)job.lba, (unsigned)job.blocks, rc);
            }
        }

        taskENTER_CRITICAL();
        if (have_job)
        {
            /* USB 已复位/取消或介质已切换：丢弃过期完成，避免写错主机的缓冲。 */
            if (usb_gen == s_usb_gen)
            {
                if (!s_ready || s_ejected || job.media_gen != s_media_gen)
                {
                    rc = -1;
                }
                if (!job.write && rc == SD_NAND_OK)
                {
                    memcpy(job.buf, scratch, job.bytes);
                }
                if (job.complete != NULL)
                {
                    job.complete((rc == SD_NAND_OK) ? 0 : rc);
                }
            }
            if (active)
            {
                s_worker_busy = 0u;
            }
        }
        taskEXIT_CRITICAL();
    }
}

/* ================================================================ 启停 */
static int usb_msc_disable_locked(void);

static int usb_msc_enable_locked(void)
{
    uint32_t blocks = 0u;
    uint32_t block_size = 0u;
    FRESULT fr;

    if (!SD_NAND_IsReady()) return -1;
    if (SD_NAND_GetInfo(&blocks, &block_size) != SD_NAND_OK ||
        blocks == 0u || block_size != USB_MSC_REQ_MAX_BYTES)
    {
        return -1;
    }

    /* 卸载本地 FAT 卷（与本地 FatFs 使用者互斥），再对主机开放介质。 */
    if (FatFs_Lock(USB_MSC_LOCK_TIMEOUT_MS) != 0) return -1;
    fr = f_mount(NULL, SDPath, 0);
    FatFs_Unlock();
    if (fr != FR_OK)
    {
        log_printf("[USB] unmount %s failed fr=%d", SDPath, (int)fr);
        return -1;
    }

    taskENTER_CRITICAL();
    s_blocks = blocks;
    s_block_size = (uint16_t)block_size;
    ++s_media_gen;
    ++s_usb_gen;
    s_req.valid = 0u;
    s_req.buf = NULL;
    s_ejected = 0u;
    s_ready = 1u;
    s_enabled = 1u;
    taskEXIT_CRITICAL();

    /* 接通 USB：设备库在启动时已初始化但保持软断开，这里重新连接让主机枚举出 U 盘。 */
    if (hUsbDeviceFS.pData == NULL)
    {
        MX_USB_DEVICE_Init();               /* PostTreatment 会因 s_enabled=1 保持连接 */
    }
    else if (USBD_Start(&hUsbDeviceFS) != USBD_OK)
    {
        log_printf("[USB] device connect failed");
        (void)usb_msc_disable_locked();
        return -1;
    }
    return 0;
}

static int usb_msc_disable_locked(void)
{
    FRESULT fr;

    /* 先撤销主机访问并作废挂起请求，再断开 USB、等待块传输收尾。 */
    taskENTER_CRITICAL();
    s_enabled = 0u;
    s_ready = 0u;
    s_ejected = 0u;
    ++s_media_gen;
    ++s_usb_gen;
    s_req.valid = 0u;
    s_req.buf = NULL;
    taskEXIT_CRITICAL();

    if (hUsbDeviceFS.pData != NULL)
    {
        (void)USBD_Stop(&hUsbDeviceFS);     /* 软断开，主机看到设备被拔出 */
    }

    while (s_worker_busy)
    {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    /* 恢复本地 FAT 卷挂载（重新创建卷同步对象）。 */
    if (FatFs_Lock(USB_MSC_LOCK_TIMEOUT_MS) != 0) return -1;
    fr = f_mount(&SDFatFS, SDPath, 1);
    FatFs_Unlock();
    if (fr != FR_OK)
    {
        log_printf("[USB] remount %s failed fr=%d", SDPath, (int)fr);
        return -1;
    }
    return 0;
}

int USB_MSC_App_SetEnabled(uint8_t enabled)
{
    int rc;

    if (!s_inited || s_api_lock == NULL) return -1;
    if (__get_IPSR() != 0u) return -1;     /* 仅任务上下文 */

    if (xSemaphoreTake(s_api_lock, portMAX_DELAY) != pdTRUE) return -1;
    if (enabled)
    {
        rc = s_enabled ? 0 : usb_msc_enable_locked();
    }
    else
    {
        rc = s_enabled ? usb_msc_disable_locked() : 0;
    }
    (void)xSemaphoreGive(s_api_lock);
    return rc;
}

int USB_MSC_App_IsEnabled(void)
{
    return s_enabled ? 1 : 0;
}

int USB_MSC_App_IsEjected(void)
{
    return s_ejected ? 1 : 0;
}

int USB_MSC_App_Init(void)
{
    if (s_inited) return 0;

    s_api_lock = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    if (s_api_lock == NULL || s_wake == NULL)
    {
        log_printf("[USB] msc sync object create failed");
        return -1;
    }

    if (xTaskCreate(usb_msc_worker, "usb_msc", USB_MSC_WORKER_STACK_WORDS,
                    NULL, USB_MSC_WORKER_PRIO, &s_task) != pdPASS)
    {
        log_printf("[USB] msc worker create failed");
        return -1;
    }
    s_inited = 1u;

    /* 默认关闭 U 盘模式（由设置里的 USB 存储开关控制）：这里不初始化 USB 设备库，
       避免在 RTOS 任务启动前/上电阶段触碰 USB 导致启动卡死；打开开关时再在任务
       上下文中调用 MX_USB_DEVICE_Init() 或 USBD_Start() 接通主机。 */
    log_printf("[USB] MSC service ready (U-disk off)");
    return 0;
}

/* ================================================================ 请求提交 */
static int usb_msc_submit(uint8_t write, uint8_t *buf, uint32_t lba,
                          uint16_t blocks, void (*complete)(int result))
{
    uint32_t bytes;
    BaseType_t woken = pdFALSE;

    if (!s_inited || !s_ready || s_ejected) return -1;
    if (buf == NULL || complete == NULL || blocks == 0u) return -1;

    bytes = (uint32_t)blocks * (uint32_t)s_block_size;
    if (bytes == 0u || bytes > USB_MSC_REQ_MAX_BYTES) return -1;
    if (lba >= s_blocks || (uint32_t)blocks > (s_blocks - lba)) return -1;
    if (s_req.valid) return -1;

    s_req.buf = buf;
    s_req.complete = complete;
    s_req.lba = lba;
    s_req.media_gen = s_media_gen;
    s_req.blocks = blocks;
    s_req.bytes = (uint16_t)bytes;
    s_req.write = write ? 1u : 0u;
    s_req.valid = 1u;

    (void)xSemaphoreGiveFromISR(s_wake, &woken);
    if (woken != pdFALSE)
    {
        portYIELD_FROM_ISR(woken);
    }
    return 0;
}

/* ================================================================ 存储适配层接口 */
int USB_MSC_StorageInit(uint8_t lun)
{
    return (lun == USB_MSC_LUN) ? 0 : -1;
}

int USB_MSC_StorageIsReady(uint8_t lun)
{
    return (lun == USB_MSC_LUN && s_ready && !s_ejected) ? 0 : -1;
}

int USB_MSC_StorageCapacity(uint8_t lun, uint32_t *blocks, uint16_t *block_size)
{
    if (lun != USB_MSC_LUN || blocks == NULL || block_size == NULL) return -1;
    if (!s_ready || s_ejected) return -1;
    *blocks = s_blocks;
    *block_size = s_block_size;
    return 0;
}

int USB_MSC_StorageIsWriteProtected(uint8_t lun)
{
    (void)lun;
    return 0;                              /* SD NAND 无写保护检测 */
}

int USB_MSC_StorageRead(uint8_t lun, uint8_t *buf, uint32_t lba, uint16_t blocks)
{
    if (lun != USB_MSC_LUN) return -1;
    return usb_msc_submit(0u, buf, lba, blocks, usb_msc_complete);
}

int USB_MSC_StorageWrite(uint8_t lun, uint8_t *buf, uint32_t lba, uint16_t blocks)
{
    if (lun != USB_MSC_LUN) return -1;
    return usb_msc_submit(1u, buf, lba, blocks, usb_msc_complete);
}

/* ================================================================ MSC 类回调（USB 中断上下文） */
/* 对应参考实现：BOT 复位/反初始化时作废挂起请求，不再向主机旧缓冲回写。 */
void USBD_MSC_CancelIO(void)
{
    if (!s_inited) return;
    ++s_usb_gen;
    s_req.valid = 0u;
    s_req.buf = NULL;
}

/* 主机发送 START STOP UNIT（弹出）且 CSW 已送出后触发。 */
void USBD_MSC_MediaEjectCallback(uint8_t lun)
{
    BaseType_t woken = pdFALSE;

    if (lun != USB_MSC_LUN || !s_inited) return;
    s_ejected = 1u;
    s_eject_pending = 1u;
    (void)xSemaphoreGiveFromISR(s_wake, &woken);
    if (woken != pdFALSE)
    {
        portYIELD_FROM_ISR(woken);
    }
}
