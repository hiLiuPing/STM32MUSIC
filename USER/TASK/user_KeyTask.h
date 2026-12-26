#ifndef __USER_KEYTASK_H__
#define __USER_KEYTASK_H__

/* 按键采样任务：扫描实体按键，投递按键事件和 LED 灯效切换命令。 */

#ifdef __cplusplus
extern "C" {
#endif

/* 将 GPIO 按键输入转换为事件消息，投递到业务队列。 */
void KeyTask(void *argument);

#ifdef __cplusplus
}
#endif

#endif /* __USER_KEYTASK_H__ */
