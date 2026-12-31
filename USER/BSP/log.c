#include "log.h"

/*
 * 非阻塞日志输出（环形缓冲 + TXE 中断发送）。
 *
 * 设计目的：
 *   原实现逐字节轮询 TXE 忙等，115200bps 下每字符约 87us，一行 50 字符
 *   会阻塞调用任务 4ms 以上；在弹窗/动画/按键路径上打印日志会直接造成掉帧。
 *   现改为：log_printf 只把格式化后的字符串写入环形缓冲并打开 TXE 中断，
 *   由 USART1 中断把数据逐字节搬进 DR，调用方立即返回（缓冲满则丢弃）。
 *
 * 中断处理：
 *   Core/Src/stm32f4xx_it.c 的 USART1_IRQHandler 调用 log_tx_irq_handler()。
 *   本模块不调用任何 FreeRTOS API，可在任务与中断上下文中安全入队。
 */

#define LOG_TX_BUF_SIZE 512U
#define LOG_TX_BUF_MASK (LOG_TX_BUF_SIZE - 1U)

static UART_HandleTypeDef *log_uart = NULL;
static volatile uint8_t  s_tx_buf[LOG_TX_BUF_SIZE];
static volatile uint16_t s_tx_head = 0U; /* 生产者（任务/中断）写入位置 */
static volatile uint16_t s_tx_tail = 0U; /* 消费者（USART1 中断）读取位置 */
static volatile uint32_t s_tx_dropped = 0U;

/* 提取文件名 */
static const char *log_get_filename(const char *path)
{
    const char *p = path;
    while (*path)
    {
        if (*path == '/' || *path == '\\') p = path + 1;
        path++;
    }
    return p;
}

/* 初始化串口并开启 USART1 发送中断（优先级 6，低于 FreeRTOS syscall 阈值 5 的数字值） */
void log_init(UART_HandleTypeDef *huart)
{
    log_uart = huart;
    s_tx_head = 0U;
    s_tx_tail = 0U;
    s_tx_dropped = 0U;

    if ((huart != NULL) && (huart->Instance == USART1))
    {
        HAL_NVIC_SetPriority(USART1_IRQn, 6, 0);
        HAL_NVIC_EnableIRQ(USART1_IRQn);
    }
}

/*
 * 把一段数据写入环形缓冲（关中断保证多任务/中断上下文下原子），
 * 缓冲满时丢弃后续字节，绝不阻塞调用方。
 */
static void log_tx_push(const char *data, uint16_t len)
{
    UART_HandleTypeDef *huart = log_uart;
    uint32_t primask;
    uint16_t head;
    uint16_t tail;
    uint16_t i;

    if ((huart == NULL) || (data == NULL) || (len == 0U))
    {
        return;
    }

    primask = __get_PRIMASK();
    __disable_irq();

    head = s_tx_head;
    tail = s_tx_tail;
    for (i = 0U; i < len; i++)
    {
        uint16_t next = (uint16_t)((head + 1U) & LOG_TX_BUF_MASK);

        if (next == tail)
        {
            /* 缓冲满：丢弃剩余数据，避免在热路径上等待 */
            s_tx_dropped += (uint32_t)(len - i);
            break;
        }
        s_tx_buf[head] = (uint8_t)data[i];
        head = next;
    }
    s_tx_head = head;

    /* 启动发送：TXE 中断使能后，若 DR 已空会立即进入中断 */
    if ((huart->Instance->CR1 & USART_CR1_TXEIE) == 0U)
    {
        huart->Instance->CR1 |= USART_CR1_TXEIE;
    }

    __set_PRIMASK(primask);
}

/* 非阻塞发送单字符（保留给 printf 重定向等调用） */
void log_putc(char ch)
{
#if LOG_ENABLE
    if (!log_uart) return;
    log_tx_push(&ch, 1U);
#else
    (void)ch;
#endif
}

/* USART1 中断处理：每次 TXE 搬一个字节，缓冲空时关闭 TXEIE */
void log_tx_irq_handler(void)
{
#if LOG_ENABLE
    UART_HandleTypeDef *huart = log_uart;
    USART_TypeDef *uart;

    if (huart == NULL)
    {
        return;
    }
    uart = huart->Instance;

    if (((uart->SR & USART_SR_TXE) != 0U) && ((uart->CR1 & USART_CR1_TXEIE) != 0U))
    {
        if (s_tx_head != s_tx_tail)
        {
            uint16_t tail = s_tx_tail;

            uart->DR = (uint8_t)s_tx_buf[tail];
            s_tx_tail = (uint16_t)((tail + 1U) & LOG_TX_BUF_MASK);
        }
        else
        {
            uart->CR1 &= ~USART_CR1_TXEIE;
        }
    }
#endif
}

/* 日志核心实现 */
void log_printf_impl(const char *file,
                     int line,
                     const char *func,
                     uint8_t auto_newline,
                     uint8_t print_prefix,
                     const char *fmt, ...)
{
#if LOG_ENABLE
    char buf[128];
    uint16_t len = 0;
    va_list args;

#if !LOG_PRINT_PREFIX
    (void)file;
    (void)line;
    (void)func;
    (void)print_prefix;
#endif

#if !LOG_AUTO_NEWLINE
    (void)auto_newline;
#endif

    /* 前缀 */
#if LOG_PRINT_PREFIX
    if (print_prefix)
    {
        len += snprintf(buf + len, sizeof(buf) - len,
                        "[%s:%d %s] ",
                        log_get_filename(file), line, func);
    }
#endif

    /* 格式化字符串 */
    va_start(args, fmt);
    len += vsnprintf(buf + len, sizeof(buf) - len, fmt, args);
    va_end(args);

    if (len >= sizeof(buf))
        len = sizeof(buf) - 1;

    /* 自动换行 */
#if LOG_AUTO_NEWLINE
    if (auto_newline && len < sizeof(buf) - 2)
    {
        buf[len++] = '\r';
        buf[len++] = '\n';
    }
#endif

    /* 整段入队（关中断区间内完成，避免多任务日志交错） */
    log_tx_push(buf, len);
#endif
}

/* 重定向 printf 输出到 UART */
int fputc(int ch, FILE *f)
{
    log_putc((char)ch);
    return ch;
}
