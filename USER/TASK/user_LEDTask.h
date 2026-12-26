#ifndef __USER_LEDTASK_H__
#define __USER_LEDTASK_H__

/* LED/RGB 动画任务：周期刷新灯效状态机，并接收 LED_cmd_queue 命令。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 持续驱动 LED 和 RGB 动画。 */
void LEDTask(void *argument);

#ifdef __cplusplus
}
#endif

#endif /* __USER_LEDTASK_H__ */
