/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"

#include "main.h"
#include "usart.h"
#include "log.h"
#include "key.h"
#include "led_app.h"

#include "user_HardwareInitTask.h"
#include "user_KeyTask.h"
#include "user_KeyManllegeTask.h"
#include "user_LEDTask.h"
#include "user_AppDataTask.h"
#include "user_UITask.h"
#include "user_StorageTask.h"
#include "user_AudioTask.h"
#include "user_MusicFFTTask.h"
#include "user_MusicTask.h"
#include "music_app.h"
#include "music_manager.h"
#include "storage_service.h"
#include "audio_service.h"
#include "music_event.h"
#include "font_service.h"

/*
 * FreeRTOS 任务总装配入口（STM32F407VET6 / Cortex-M4F）。
 *
 * 当前阶段只启用：日志（log）、按键（key）、RGB LED（led）。
 * 所有任务句柄、消息队列先集中定义，再到 User_Tasks_Init() 中统一创建；
 * 后续移植数据层、OLED/UI、FFT、音乐等模块时，按同样方式在这里补充。
 */

/* 任务句柄 ----------------------------------------------------------------*/
TaskHandle_t HardwareInitTaskHandle = NULL;
TaskHandle_t KeyTaskHandle = NULL;
TaskHandle_t KeyManllegeTaskHandle = NULL;
TaskHandle_t LEDTaskHandle = NULL;
TaskHandle_t AppDataTaskHandle = NULL;
TaskHandle_t UITaskHandle = NULL;
TaskHandle_t StorageTaskHandle = NULL;
TaskHandle_t AudioTaskHandle = NULL;
TaskHandle_t MusicFFTTaskHandle = NULL;
TaskHandle_t MusicTaskHandle = NULL;

/* 消息队列 ----------------------------------------------------------------*/
QueueHandle_t Key_Power_queue = NULL;
QueueHandle_t ui_key_queue = NULL;
QueueHandle_t LED_cmd_queue = NULL;
QueueHandle_t storage_cmd_queue = NULL;
QueueHandle_t storage_resp_queue = NULL;
QueueHandle_t audio_cmd_queue = NULL;
QueueHandle_t music_evt_queue = NULL;
QueueHandle_t music_cmd_queue = NULL;
QueueHandle_t font_req_queue = NULL;
QueueHandle_t font_resp_queue = NULL;
QueueHandle_t sys_evt_queue = NULL;
QueueHandle_t media_cmd_queue = NULL;

/* 硬件初始化完成标志 ------------------------------------------------------*/
volatile uint8_t g_system_hw_ready = 0U;

/* 私有辅助函数 ------------------------------------------------------------*/
static void User_Tasks_RequireHandle(const void *handle)
{
    if (handle == NULL)
    {
        Error_Handler();
    }
}

static void User_Tasks_RequireStatus(BaseType_t status)
{
    if (status != pdPASS)
    {
        Error_Handler();
    }
}

void User_Tasks_SetHardwareReady(void)
{
    g_system_hw_ready = 1U;
}

void User_Tasks_WaitForHardwareReady(void)
{
    while (g_system_hw_ready == 0U)
    {
        vTaskDelay(pdMS_TO_TICKS(10U));
    }
}

/**
 * @brief  FreeRTOS 初始化入口
 * @note   先创建队列，再创建任务；调度器由 main() 随后启动。
 *         任务优先级采用“硬件初始化最高，其余业务任务并行”的方式。
 * @retval None
 */
void User_Tasks_Init(void)
{
    g_system_hw_ready = 0U;

    /* 1. 创建消息队列 */
    Key_Power_queue = xQueueCreate(5, sizeof(key_event_t));
    ui_key_queue = xQueueCreate(8, sizeof(key_event_t));
    LED_cmd_queue = xQueueCreate(5, sizeof(LED_EVT_t));
    storage_cmd_queue = xQueueCreate(3, sizeof(storage_cmd_t));
    /* 深度 2：允许 1 条超时迟到的旧响应暂存，配合请求 seq 匹配丢弃 */
    storage_resp_queue = xQueueCreate(2, sizeof(storage_resp_t));
    audio_cmd_queue = xQueueCreate(4, sizeof(audio_cmd_t));
    music_evt_queue = xQueueCreate(6, sizeof(music_event_t));
    music_cmd_queue = xQueueCreate(5, sizeof(MusicCtrlCmd));
    font_req_queue = xQueueCreate(32, sizeof(font_req_t));
    font_resp_queue = xQueueCreate(16, sizeof(font_resp_t));
    sys_evt_queue = xQueueCreate(8, sizeof(uint32_t));
    media_cmd_queue = xQueueCreate(4, sizeof(MediaCtrlCmd_t));
    User_Tasks_RequireHandle(Key_Power_queue);
    User_Tasks_RequireHandle(ui_key_queue);
    User_Tasks_RequireHandle(LED_cmd_queue);
    User_Tasks_RequireHandle(storage_cmd_queue);
    User_Tasks_RequireHandle(storage_resp_queue);
    User_Tasks_RequireHandle(audio_cmd_queue);
    User_Tasks_RequireHandle(music_evt_queue);
    User_Tasks_RequireHandle(music_cmd_queue);
    User_Tasks_RequireHandle(font_req_queue);
    User_Tasks_RequireHandle(font_resp_queue);
    User_Tasks_RequireHandle(sys_evt_queue);
    User_Tasks_RequireHandle(media_cmd_queue);

    /* 2. 创建任务（优先级、栈深参考 music_blu_ai） */
    User_Tasks_RequireStatus(xTaskCreate(HardwareInitTask,
                                         "HwInitTask",
                                         128 * 10,
                                         NULL,
                                         tskIDLE_PRIORITY + 5,
                                         &HardwareInitTaskHandle));

    User_Tasks_RequireStatus(xTaskCreate(KeyTask,
                                         "KeyTask",
                                         192,
                                         NULL,
                                         tskIDLE_PRIORITY + 2,
                                         &KeyTaskHandle));

    User_Tasks_RequireStatus(xTaskCreate(KeyManllegeTask,
                                         "KeyManllegeTask",
                                         192,
                                         NULL,
                                         tskIDLE_PRIORITY + 2,
                                         &KeyManllegeTaskHandle));

    User_Tasks_RequireStatus(xTaskCreate(LEDTask,
                                         "LEDTask",
                                         160,
                                         NULL,
                                         tskIDLE_PRIORITY + 2,
                                         &LEDTaskHandle));

    User_Tasks_RequireStatus(xTaskCreate(AppDataTask,
                                         "AppDataTask",
                                         320,
                                         NULL,
                                         tskIDLE_PRIORITY + 2,
                                         &AppDataTaskHandle));

    User_Tasks_RequireStatus(xTaskCreate(UITask,
                                         "UITask",
                                         640,
                                         NULL,
                                         tskIDLE_PRIORITY + 2,
                                         &UITaskHandle));

    /* 存储任务：优先级 4，独占 FatFs（文件浏览/删除、MP3 读流、索引重建） */
    User_Tasks_RequireStatus(xTaskCreate(StorageTask,
                                         "StorageTask",
                                         768,
                                         NULL,
                                         tskIDLE_PRIORITY + 4,
                                         &StorageTaskHandle));

    /* 音频任务：优先级 5，Helix 解码 + I2S DMA 输出 */
    User_Tasks_RequireStatus(xTaskCreate(AudioTask,
                                         "AudioTask",
                                         512,
                                         NULL,
                                         tskIDLE_PRIORITY + 5,
                                         &AudioTaskHandle));

    /* 频谱任务：优先级 3，处理蓝牙 I2S3 RX DMA 半区数据并运行 FFT */
    User_Tasks_RequireStatus(xTaskCreate(MusicFFTTask,
                                         "MusicFFTTask",
                                         384,
                                         NULL,
                                         tskIDLE_PRIORITY + 3,
                                         &MusicFFTTaskHandle));

    /* 音乐控制任务：优先级 3，接收 music_cmd_queue 并模拟蓝牙按键/模块电源 */
    User_Tasks_RequireStatus(xTaskCreate(MusicTask,
                                         "MusicTask",
                                         256,
                                         NULL,
                                         tskIDLE_PRIORITY + 3,
                                         &MusicTaskHandle));
}
