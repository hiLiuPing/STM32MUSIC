#ifndef __USER_TASKSINIT_H__
#define __USER_TASKSINIT_H__

/*
 * FreeRTOS 启动入口。
 * 参考 music_blu_ai 工程的组织方式：由 main() 调用 User_Tasks_Init()
 * 统一创建同步对象和任务，然后启动调度器。后续移植业务任务时，
 * 在这里集中补充队列、信号量和 xTaskCreate()。
 */

#ifdef __cplusplus
extern "C" {
#endif

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <stdint.h>

/* 硬件初始化完成标志：业务任务可等待该标志后再访问外设。 */
extern volatile uint8_t g_system_hw_ready;

/* 创建任务并完成调度器启动前的总装配。 */
void User_Tasks_Init(void);

/* 硬件初始化任务完成 bring-up 后置位。 */
void User_Tasks_SetHardwareReady(void);

/* 阻塞等待硬件初始化完成。 */
void User_Tasks_WaitForHardwareReady(void);

#ifdef __cplusplus
}
#endif

#endif /* __USER_TASKSINIT_H__ */
