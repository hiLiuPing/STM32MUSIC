#include "user_UITask.h"

#include "user_TasksInit.h"
#include "lumen_port.h"

/*
 * LUMEN UI 任务。
 * 等待硬件初始化完成后进入 LUMEN 主循环：
 *   - 屏幕：SPI1 + ST7305 单色反射屏 384x168（见 lumen_port.c）
 *   - 按键：KEY_LEFT/KEY_OK/KEY_RIGHT/SW 直接由移植层采样
 * Lumen_Task 内部会按 10ms 节拍刷新页面并等待帧间隔。
 */
void UITask(void *argument)
{
    (void)argument;

    User_Tasks_WaitForHardwareReady();
    Lumen_Task(NULL);
}
