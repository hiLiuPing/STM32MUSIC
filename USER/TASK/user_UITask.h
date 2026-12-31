#ifndef __USER_UITASK_H__
#define __USER_UITASK_H__

/*
 * LUMEN UI 任务：等待任务通知驱动，不再 10ms 无条件轮询。
 * 通知位（xTaskNotify eSetBits -> UITask）：
 *   - UI_NOTIFY_KEY      : KeyManllegeTask 已向 ui_key_queue 投递按键；
 *   - UI_NOTIFY_MUSIC_EVT: AudioTask/StorageTask 已向 music_evt_queue 投递播放/重建事件；
 *   - UI_NOTIFY_RTC_TICK : RTC 1Hz 唤醒中断秒计数已递增（驱动自动息屏计时/后续 Stop 唤醒）；
 *   - UI_NOTIFY_TIMER_OFF: 定时关机倒计时到期（息屏状态下也会唤醒 UI 执行关机）；
 *   - UI_NOTIFY_FONT_EVT : StorageTask 已回传外置字库字形（font_resp_queue），需刷新界面；
 *   - UI_NOTIFY_SYS_EVT  : RTC 1Hz 中断采样到状态引脚变化 / 按键任务投递了系统提示事件
 *                          （sys_evt_queue），UI 任务需更新状态结构体、弹窗与 LED 灯效。
 *   - UI_NOTIFY_MEDIA_CMD: AppDataTask 陀螺仪手势已向 media_cmd_queue 投递媒体控制命令。
 * 无事件时按 Lumen_PortNextWakeMs() 决定：动画期 10ms，静止亮屏 1000ms，息屏无限等待。
 */
#define UI_NOTIFY_KEY          (1UL << 0)
#define UI_NOTIFY_MUSIC_EVT    (1UL << 1)
#define UI_NOTIFY_RTC_TICK     (1UL << 2)
#define UI_NOTIFY_TIMER_OFF    (1UL << 3)
#define UI_NOTIFY_FONT_EVT     (1UL << 4)
#define UI_NOTIFY_SYS_EVT      (1UL << 5)
#define UI_NOTIFY_MEDIA_CMD    (1UL << 6)

void UITask(void *argument);

#endif
