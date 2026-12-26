#ifndef __FREERTOS_IT_REDIRECT_H__
#define __FREERTOS_IT_REDIRECT_H__

/*
 * FreeRTOS 接管 Cortex-M 系统异常（STM32F407 / GCC ARM_CM4F）。
 *
 * CubeMX 每次重新生成 stm32f4xx_it.c 都会重新生成空的 SVC_Handler /
 * PendSV_Handler / SysTick_Handler，与 FreeRTOS port.c 中的强符号重复定义
 * （L6200E: multiply defined）。
 *
 * 本头文件只在 stm32f4xx_it.c 的 USER CODE BEGIN Includes 中被包含（该 USER CODE
 * 区域会被 CubeMX 保留），在预处理阶段把这三个生成函数改名，既不产生重复符号，
 * 也不影响向量表最终指向 port.c 中的 FreeRTOS 实现，重新生成代码后无需手工修改。
 */
#define SVC_Handler       CubeMX_Unused_SVC_Handler
#define PendSV_Handler    CubeMX_Unused_PendSV_Handler
#define SysTick_Handler   CubeMX_Unused_SysTick_Handler

#endif /* __FREERTOS_IT_REDIRECT_H__ */
