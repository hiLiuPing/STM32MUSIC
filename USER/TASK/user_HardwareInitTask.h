#ifndef __USER_HARDWAREINITTASK_H__
#define __USER_HARDWAREINITTASK_H__

/*
 * 上电初始化任务。
 * 当前阶段负责日志、LED、按键的 bring-up，完成后置位硬件就绪标志并自删除；
 * 后续移植数据层、OLED/UI、FFT 等模块时在此按顺序补充初始化。
 */

#ifdef __cplusplus
extern "C" {
#endif

/* 系统启动后执行一次，完成底层依赖的初始化。 */
void HardwareInitTask(void *argument);

#ifdef __cplusplus
}
#endif

#endif /* __USER_HARDWAREINITTASK_H__ */
