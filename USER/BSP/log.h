#ifndef __LOG_H__
#define __LOG_H__

#include "main.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>

#define LOG_AUTO_NEWLINE    1  // 自动换行
#define LOG_PRINT_PREFIX    0   // 打印文件/行号

/* 日志总开关：0 关闭，1 打开 */
#ifndef LOG_ENABLE
#define LOG_ENABLE    1
#endif

/* 日志默认行为宏（防止未定义报错） */
#ifndef LOG_AUTO_NEWLINE
#define LOG_AUTO_NEWLINE    1   // 自动换行
#endif

#ifndef LOG_PRINT_PREFIX
#define LOG_PRINT_PREFIX    1   // 打印文件/行号
#endif

/* 初始化日志串口 */
void log_init(UART_HandleTypeDef *huart);

/* 内部实现函数 */
void log_printf_impl(const char *file,
                     int line,
                     const char *func,
                     uint8_t auto_newline,
                     uint8_t print_prefix,
                     const char *fmt, ...);

/* 逐字发送单字符，用于 printf 重定向（非阻塞，写入环形缓冲） */
void log_putc(char ch);

/* USART1 TX 中断处理入口：由 Core/Src/stm32f4xx_it.c 的 USART1_IRQHandler 调用 */
void log_tx_irq_handler(void);

/* -------------------
 * 对外接口宏
 * ------------------- */
#if LOG_ENABLE

#define log_printf(fmt, ...) \
    log_printf_impl(__FILE__, __LINE__, __func__, \
                    LOG_AUTO_NEWLINE, \
                    LOG_PRINT_PREFIX, \
                    fmt, ##__VA_ARGS__)

/* 可选：直接用 printf 也输出到 UART */
#define printf(...) do { \
    char _buf[100]; \
    int _len = snprintf(_buf, sizeof(_buf), __VA_ARGS__); \
    for (int _i = 0; _i < _len; _i++) log_putc(_buf[_i]); \
} while(0)

#else

#define log_printf(fmt, ...)
#define printf(...)

#endif

/* -------------------
 * 音频播放链路调试日志开关
 * 0：关闭（默认，play/mute/dma/I2S/DAC/ring 等高频排查日志不输出）
 * 1：打开（排查播放问题时改为 1）
 * 关闭时保留 if (0) 分支，编译期消除，同时避免参数变量未使用告警。
 * ------------------- */
#ifndef LOG_AUDIO_ENABLE
#define LOG_AUDIO_ENABLE    0
#endif

#if LOG_AUDIO_ENABLE
#define audio_log_printf(fmt, ...) log_printf(fmt, ##__VA_ARGS__)
#else
#define audio_log_printf(fmt, ...) do { if (0) { log_printf(fmt, ##__VA_ARGS__); } } while (0)
#endif

#endif /* __LOG_H__ */