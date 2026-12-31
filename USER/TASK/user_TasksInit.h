#ifndef __USER_TASKSINIT_H__
#define __USER_TASKSINIT_H__

/*
 * FreeRTOS 启动入口（STM32F407VET6 / Cortex-M4F）。
 * 参考 music_blu_ai 工程的组织方式：任务句柄、消息队列等全局变量在
 * user_TasksInit.c 中集中定义，由 main() 调用 User_Tasks_Init() 统一创建，
 * 其它任务/模块通过 user_TasksInit.h 中的声明引用。
 *
 * 当前已移植并启用：日志（log）、按键（key）、RGB LED（led）、
 * I2C 传感器（LIS3DH / SHT40 / MAX17048）、AppDataTask 数据层与 LUMEN UI。
 */

#ifdef __cplusplus
extern "C" {
#endif

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <stdint.h>

/* 消息队列 */
extern QueueHandle_t Key_Power_queue;   /* KeyTask -> 按键事件（key_event_t） */
extern QueueHandle_t ui_key_queue;      /* KeyManllegeTask -> UITask 页面消费按键（key_event_t） */
extern QueueHandle_t LED_cmd_queue;     /* 按键/应用 -> LED 灯效命令（LED_EVT_t） */
extern QueueHandle_t storage_cmd_queue; /* UI/MusicManager -> StorageTask（storage_cmd_t） */
extern QueueHandle_t storage_resp_queue;/* StorageTask -> UI（storage_resp_t） */
extern QueueHandle_t audio_cmd_queue;   /* MusicManager -> AudioTask（audio_cmd_t） */
extern QueueHandle_t music_evt_queue;   /* AudioTask/StorageTask -> MusicManager（music_event_t） */
extern QueueHandle_t music_cmd_queue;   /* KeyManllegeTask/上层 -> MusicTask（MusicCtrlCmd） */
extern QueueHandle_t font_req_queue;    /* UI -> StorageTask 外置字库字形请求（font_req_t） */
extern QueueHandle_t font_resp_queue;   /* StorageTask -> UI 外置字库字形响应（font_resp_t） */
extern QueueHandle_t sys_evt_queue;     /* ISR/按键任务 -> UI 系统状态事件位掩码（uint32_t） */
extern QueueHandle_t media_cmd_queue;   /* AppDataTask 陀螺仪手势 -> UITask（MediaCtrlCmd_t） */

/* 任务句柄 */
extern TaskHandle_t HardwareInitTaskHandle;
extern TaskHandle_t KeyTaskHandle;
extern TaskHandle_t KeyManllegeTaskHandle;
extern TaskHandle_t LEDTaskHandle;
extern TaskHandle_t AppDataTaskHandle;
extern TaskHandle_t UITaskHandle;
extern TaskHandle_t StorageTaskHandle;
extern TaskHandle_t AudioTaskHandle;
extern TaskHandle_t MusicFFTTaskHandle;
extern TaskHandle_t MusicTaskHandle;

/* 硬件初始化完成标志：业务任务可等待该标志后再访问外设。 */
extern volatile uint8_t g_system_hw_ready;

/* 创建全部队列和任务，并作为调度器启动前的总装配入口。 */
void User_Tasks_Init(void);

/* 硬件初始化任务完成 bring-up 后置位。 */
void User_Tasks_SetHardwareReady(void);

/* 阻塞等待硬件初始化完成。 */
void User_Tasks_WaitForHardwareReady(void);

#ifdef __cplusplus
}
#endif

#endif /* __USER_TASKSINIT_H__ */
