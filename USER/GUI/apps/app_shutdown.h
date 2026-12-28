#ifndef __APP_SHUTDOWN_H__
#define __APP_SHUTDOWN_H__

#include <stdbool.h>

#include "lm_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 长按 BACK 关机确认动画（模态 overlay，覆盖任意页面）。
 * 长按 BACK 达到长按阈值后启动；持续按住满确认时长后执行 Power_App_Off()；
 * 中途松开按键则取消动画并恢复原页面。
 */
void Shutdown_Overlay_Start(lm_ui_t *ui);

/* 当前是否正在显示关机确认动画（含取消淡出阶段）。 */
bool Shutdown_Overlay_IsActive(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_SHUTDOWN_H__ */
