#include "audio_ring_buffer.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "cmsis_compiler.h"

/* CCM RAM: 仅在 StorageTask/AudioTask 间做内存拷贝，不参与 DMA */
static uint8_t s_buf[AUDIO_RING_SIZE] __attribute__((section(".ccmram")));
static volatile uint32_t s_head = 0U;      /* 写索引（仅 StorageTask 修改） */
static volatile uint32_t s_tail = 0U;      /* 读索引（仅 AudioTask 修改） */
static volatile uint32_t s_session = 0U;
static volatile bool s_eof = true;

void AudioRing_Init(void)
{
    s_head = 0U;
    s_tail = 0U;
    s_session = 0U;
    s_eof = true;
}

void AudioRing_Clear(void)
{
    taskENTER_CRITICAL();
    s_head = 0U;
    s_tail = 0U;
    s_eof = false;
    taskEXIT_CRITICAL();
}

void AudioRing_Begin(uint32_t session)
{
    taskENTER_CRITICAL();
    s_head = 0U;
    s_tail = 0U;
    s_eof = false;
    s_session = session;
    taskEXIT_CRITICAL();
}

uint32_t AudioRing_Session(void)
{
    return s_session;
}

void AudioRing_SetEof(bool eof)
{
    s_eof = eof;
}

bool AudioRing_IsEof(void)
{
    return s_eof;
}

uint32_t AudioRing_Used(void)
{
    uint32_t used;
    taskENTER_CRITICAL();
    used = s_head - s_tail;
    taskEXIT_CRITICAL();
    return used;
}

uint32_t AudioRing_Free(void)
{
    uint32_t used;
    taskENTER_CRITICAL();
    used = s_head - s_tail;
    taskEXIT_CRITICAL();
    return AUDIO_RING_SIZE - used;
}

uint32_t AudioRing_Write(const uint8_t *src, uint32_t len)
{
    uint32_t used;
    uint32_t free_bytes;
    uint32_t head;
    uint32_t first;
    uint32_t written;

    if (src == NULL || len == 0U)
    {
        return 0U;
    }

    taskENTER_CRITICAL();
    head = s_head;
    used = head - s_tail;
    free_bytes = AUDIO_RING_SIZE - used;
    if (len > free_bytes)
    {
        len = free_bytes;
    }
    if (len > 0U)
    {
        first = AUDIO_RING_SIZE - (head % AUDIO_RING_SIZE);
        if (first > len)
        {
            first = len;
        }
        memcpy(&s_buf[head % AUDIO_RING_SIZE], src, first);
        if (len > first)
        {
            memcpy(&s_buf[0], src + first, len - first);
        }
        head += len;
        /* 内存屏障：先完成拷贝再发布 head，防止编译器/乱序提前暴露数据 */
        __DMB();
        s_head = head;
    }
    written = len;
    taskEXIT_CRITICAL();

    return written;
}

uint32_t AudioRing_Read(uint8_t *dst, uint32_t max_len)
{
    uint32_t used;
    uint32_t tail;
    uint32_t first;
    uint32_t read_len;

    if (dst == NULL || max_len == 0U)
    {
        return 0U;
    }

    taskENTER_CRITICAL();
    tail = s_tail;
    used = s_head - tail;
    read_len = (max_len < used) ? max_len : used;
    if (read_len > 0U)
    {
        first = AUDIO_RING_SIZE - (tail % AUDIO_RING_SIZE);
        if (first > read_len)
        {
            first = read_len;
        }
        memcpy(dst, &s_buf[tail % AUDIO_RING_SIZE], first);
        if (read_len > first)
        {
            memcpy(dst + first, &s_buf[0], read_len - first);
        }
        __DMB();
        s_tail = tail + read_len;
    }
    taskEXIT_CRITICAL();

    return read_len;
}
