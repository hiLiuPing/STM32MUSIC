#ifndef __USER_APPDATATASK_H__
#define __USER_APPDATATASK_H__

/* 应用数据任务：刷新传感器与时间数据。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 任务通知位（xTaskNotify eSetBits -> AppDataTask）：
 * KEY_CLICK：任意按键发生单击，开启/刷新陀螺仪手势有效窗口（2s）。 */
#define APPDATA_NOTIFY_KEY_CLICK   (1UL << 0)

/* 陀螺仪手势有效窗口：任意按键单击后 2s 内有效；手势命令成功下发后刷新。
 * 供其它任务发起通知时参考（实际状态在 AppDataTask 内维护）。 */
#define APPDATA_GYRO_WINDOW_MS     2000U

/* 以 30ms/1s 双节拍更新共享数据。 */
void AppDataTask(void *pvParameters);

#ifdef __cplusplus
}
#endif

#endif
