/* 外置中文字形提供者：异步字形缓存与 CPU 侧 1bpp 位图绘制。 */
#include "font_ext.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "font_service.h"
#include "lm_config.h"
#include "lm_fonts.h"
#include "lm_gfx.h"
#include "user_TasksInit.h"
#include "user_StorageTask.h"

#define FONT_SLOT_COUNT      64U   /* 128 字节字号下约 40B/槽，放 CCMRAM */
#define FONT_PENDING_RETRY   40U   /* pending 超过若干帧无响应则重新请求 */

enum
{
    FS_EMPTY = 0,
    FS_PENDING,
    FS_READY,
    FS_MISSING
};

typedef struct
{
    uint32_t cp;
    uint8_t  state;
    uint8_t  size_id;
    uint8_t  px;
    uint8_t  retry;
    uint8_t  bitmap[FONT_GLYPH_MAX_BYTES];
} font_slot_t;

/* 仅 UI 任务访问、不经 DMA：放 CCMRAM 节省 SRAM1 */
static font_slot_t s_slots[FONT_SLOT_COUNT] __attribute__((section(".ccmram")));
static uint8_t s_victim;

/* 按当前 u8g2 字体角色选择外置字库字号：TINY(6x10) -> 12px，其余 -> 16px */
static uint8_t size_for(const lm_gfx_t *g)
{
    if (g->u8g2.font == LM_FONT_TINY)
    {
        return (uint8_t)FONT_SIZE_12;
    }
    return (uint8_t)FONT_SIZE_16;
}

static uint8_t px_for(uint8_t size_id)
{
    return (size_id == (uint8_t)FONT_SIZE_12) ? 12U : 16U;
}

static font_slot_t *slot_find(uint32_t cp, uint8_t size_id)
{
    uint32_t i;

    for (i = 0U; i < FONT_SLOT_COUNT; i++)
    {
        font_slot_t *s = &s_slots[i];
        if ((s->state != (uint8_t)FS_EMPTY) && (s->cp == cp) && (s->size_id == size_id))
        {
            return s;
        }
    }
    return NULL;
}

static font_slot_t *slot_alloc(void)
{
    uint32_t i;

    for (i = 0U; i < FONT_SLOT_COUNT; i++)
    {
        if (s_slots[i].state == (uint8_t)FS_EMPTY)
        {
            return &s_slots[i];
        }
    }
    /* 缓存满：轮转替换（被替换的字形下次用到会重新请求） */
    s_victim = (uint8_t)((s_victim + 1U) % FONT_SLOT_COUNT);
    return &s_slots[s_victim];
}

static font_slot_t *slot_get(uint32_t cp, uint8_t size_id)
{
    font_slot_t *s = slot_find(cp, size_id);
    font_req_t req;

    if (s != NULL)
    {
        return s;
    }
    if ((font_req_queue == NULL) || (cp == 0U) || (size_id >= (uint8_t)FONT_SIZE_COUNT))
    {
        return NULL;
    }
    s = slot_alloc();
    memset(s, 0, sizeof(*s));
    s->cp = cp;
    s->size_id = size_id;
    s->px = px_for(size_id);
    req.size_id = size_id;
    req.reserved[0] = 0U;
    req.reserved[1] = 0U;
    req.reserved[2] = 0U;
    req.cp = cp;
    if (xQueueSend(font_req_queue, &req, 0U) != pdTRUE)
    {
        memset(s, 0, sizeof(*s));        /* 队列满：释放槽位，下次绘制再请求 */
        return NULL;
    }
    s->state = (uint8_t)FS_PENDING;
    s->retry = 0U;
    if (StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }
    return s;
}

static int ext_width(lm_gfx_t *g, uint32_t cp)
{
    uint8_t size_id = size_for(g);
    font_slot_t *s = slot_get(cp, size_id);

    return (s != NULL) ? (int)s->px : (int)px_for(size_id);
}

static void ext_draw(lm_gfx_t *g, float x, float y, uint32_t cp)
{
    uint8_t size_id = size_for(g);
    font_slot_t *s = slot_find(cp, size_id);
    int line_h;
    int yoff;

    if (s == NULL)
    {
        s = slot_get(cp, size_id);
    }
    if ((s == NULL) || (s->state != (uint8_t)FS_READY))
    {
        return;
    }
    /* 与外置方框字形在 u8g2 行盒内垂直居中：方字比 6x10/9x15 行高略大/略小 */
    line_h = (int)u8g2_GetAscent(&g->u8g2) - (int)u8g2_GetDescent(&g->u8g2);
    yoff = (line_h - (int)s->px) / 2;
    lm_bitmap_1bpp(g, x, y + (float)yoff, (int)s->px, (int)s->px, s->bitmap);
}

static int ext_height(lm_gfx_t *g)
{
    return (int)px_for(size_for(g));
}

static const lm_text_ext_t s_ext_ops = { ext_width, ext_draw, ext_height };

void FontExt_Init(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    s_victim = 0U;
    lm_gfx_set_ext_text(&s_ext_ops);
}

void FontExt_Poll(void)
{
    font_resp_t r;
    uint32_t i;

    if (font_resp_queue != NULL)
    {
        while (xQueueReceive(font_resp_queue, &r, 0U) == pdTRUE)
        {
            font_slot_t *s;

            if (r.size_id >= (uint8_t)FONT_SIZE_COUNT)
            {
                continue;
            }
            s = slot_find(r.cp, r.size_id);
            if ((s == NULL) || (s->state != (uint8_t)FS_PENDING))
            {
                continue;               /* 槽位已被替换/失效 */
            }
            if (r.status == 0)
            {
                uint32_t bytes;
                uint8_t px = ((r.px == 12U) || (r.px == 16U)) ? r.px : px_for(r.size_id);

                bytes = (((uint32_t)px * (uint32_t)px) + 7U) / 8U;
                if (bytes > FONT_GLYPH_MAX_BYTES)
                {
                    bytes = FONT_GLYPH_MAX_BYTES;
                }
                s->px = px;
                memcpy(s->bitmap, r.bitmap, (size_t)bytes);
                s->state = (uint8_t)FS_READY;
            }
            else
            {
                s->state = (uint8_t)FS_MISSING;
            }
        }
    }
    /* 兜底：请求意外丢失时复位 pending 槽位，下一帧重新发起请求 */
    for (i = 0U; i < FONT_SLOT_COUNT; i++)
    {
        font_slot_t *s = &s_slots[i];
        if (s->state == (uint8_t)FS_PENDING)
        {
            s->retry++;
            if (s->retry >= (uint8_t)FONT_PENDING_RETRY)
            {
                memset(s, 0, sizeof(*s));
            }
        }
    }
}
