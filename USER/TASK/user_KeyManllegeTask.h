#ifndef __USER_KEYMANLLEGETASK_H__
#define __USER_KEYMANLLEGETASK_H__

/* 输入分发任务：消费 Key_Power_queue 的按键消息，分发到 LED 与 UI（ui_key_queue）。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 消费 Key_Power_queue 中的按键消息并按事件类型分发。 */
void KeyManllegeTask(void *argument);

#ifdef __cplusplus
}
#endif

#endif /* __USER_KEYMANLLEGETASK_H__ */
