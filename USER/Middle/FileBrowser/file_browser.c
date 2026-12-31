#include "file_browser.h"

#include <stdio.h>
#include <string.h>

#include "user_TasksInit.h"
#include "user_StorageTask.h"

#define FB_RESP_TIMEOUT_MS   1200U

/* UI 任务单线程调用，使用静态收发缓冲避免占用 UI 任务栈 */
static storage_cmd_t s_cmd;
static storage_resp_t s_resp;
static uint32_t s_req_seq;      /* 同步请求序号：与响应 seq 匹配，丢弃迟到/错配响应 */

/* 丢弃响应队列里所有过期响应（上一次超时后迟到的回复），避免影响本次等待 */
static void fb_drain_resp(void)
{
    storage_resp_t stale;

    if (storage_resp_queue == NULL)
    {
        return;
    }
    while (xQueueReceive(storage_resp_queue, &stale, 0U) == pdTRUE)
    {
    }
}

/* 等待 req 类型且 seq 匹配的响应；超时返回 false。其它响应直接丢弃。 */
static bool fb_wait_resp(uint8_t req, uint32_t seq, TickType_t start, uint32_t timeout_ms)
{
    TickType_t total = pdMS_TO_TICKS(timeout_ms);

    for (;;)
    {
        TickType_t elapsed = xTaskGetTickCount() - start;
        TickType_t remain;

        if (elapsed >= total)
        {
            return false;
        }
        remain = total - elapsed;
        if (xQueueReceive(storage_resp_queue, &s_resp, remain) != pdTRUE)
        {
            return false;
        }
        if ((s_resp.req == req) && (s_resp.seq == seq))
        {
            return true;
        }
        /* 其它类型/序号的迟到响应：丢弃后继续等待 */
    }
}

static void cache_invalidate(file_browser_t *fb)
{
    fb->cache[0].valid = false;
    fb->cache[1].valid = false;
    fb->cur_cache = 0U;
}

static int fb_fetch_page(file_browser_t *fb, uint32_t page, fb_page_cache_t *out)
{
    uint32_t count;
    uint32_t i;

    out->valid = false;
    out->has_more = false;
    out->page = page;
    out->count = 0U;

    if (storage_cmd_queue == NULL || storage_resp_queue == NULL)
    {
        return -1;
    }

    fb_drain_resp();
    memset(&s_cmd, 0, sizeof(s_cmd));
    s_cmd.type = (uint8_t)STORAGE_CMD_FB_LIST;
    s_cmd.arg32 = page;
    s_cmd.seq = ++s_req_seq;
    snprintf(s_cmd.path, sizeof(s_cmd.path), "%s", fb->path);

    if (xQueueSend(storage_cmd_queue, &s_cmd, pdMS_TO_TICKS(200U)) != pdTRUE)
    {
        return -2;
    }
    if (StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }
    if (!fb_wait_resp((uint8_t)STORAGE_CMD_FB_LIST, s_cmd.seq, xTaskGetTickCount(), FB_RESP_TIMEOUT_MS))
    {
        return -3;
    }
    if (s_resp.status != 0)
    {
        return -5;
    }

    count = s_resp.count;
    if (count > FB_PAGE_SIZE)
    {
        count = FB_PAGE_SIZE;
    }
    out->count = (uint8_t)count;
    out->has_more = (s_resp.has_more != 0U);
    for (i = 0U; i < count; i++)
    {
        out->entries[i] = s_resp.entries[i];
    }
    out->valid = true;
    return 0;
}

/* 取得指定页（先查双缓存；未命中则请求并把下一页预取到另一缓存） */
static int fb_load_page(file_browser_t *fb, uint32_t page)
{
    uint8_t cur = fb->cur_cache;
    uint8_t other = (uint8_t)(cur ^ 1U);

    if (fb->cache[cur].valid && fb->cache[cur].page == page)
    {
        fb->page = page;
        return 0;
    }
    if (fb->cache[other].valid && fb->cache[other].page == page)
    {
        fb->cur_cache = other;
        fb->page = page;
        return 0;
    }

    if (fb_fetch_page(fb, page, &fb->cache[cur]) != 0)
    {
        fb->last_status = -1;
        return -1;
    }
    fb->page = page;

    /* 预读下一页到另一缓存槽，翻页时可立即命中 */
    if (fb->cache[cur].has_more)
    {
        uint32_t next = page + 1U;
        if (!(fb->cache[other].valid && fb->cache[other].page == next))
        {
            (void)fb_fetch_page(fb, next, &fb->cache[other]);
        }
    }
    fb->last_status = 0;
    return 0;
}

static void clamp_selection(file_browser_t *fb)
{
    uint8_t count = fb->cache[fb->cur_cache].count;

    if (count == 0U)
    {
        fb->sel = 0U;
        fb->top = 0U;
        return;
    }
    if (fb->sel >= count)
    {
        fb->sel = (uint8_t)(count - 1U);
    }
    if (fb->sel < fb->top)
    {
        fb->top = fb->sel;
    }
    else if ((uint32_t)fb->sel >= (uint32_t)fb->top + FB_VISIBLE_ROWS)
    {
        fb->top = (uint8_t)(fb->sel - FB_VISIBLE_ROWS + 1U);
    }
}

static void path_join(const char *dir, const char *name, char *out, size_t out_size)
{
    size_t len = strlen(dir);

    if (len > 0U && dir[len - 1U] == '/')
    {
        snprintf(out, out_size, "%s%s", dir, name);
    }
    else
    {
        snprintf(out, out_size, "%s/%s", dir, name);
    }
}

void FileBrowser_Init(file_browser_t *fb)
{
    memset(fb, 0, sizeof(*fb));
    fb->last_status = 0;
}

int FileBrowser_OpenRoot(file_browser_t *fb, const char *root)
{
    const char *r = (root != NULL && root[0] != '\0') ? root : "0:/";
    size_t len;

    FileBrowser_Init(fb);
    snprintf(fb->path, sizeof(fb->path), "%s", r);
    len = strlen(fb->path);
    if (len == 0U || fb->path[len - 1U] != '/')
    {
        if (len + 1U < sizeof(fb->path))
        {
            fb->path[len] = '/';
            fb->path[len + 1U] = '\0';
        }
    }
    fb->depth = 0U;
    fb->page = 0U;
    fb->sel = 0U;
    fb->top = 0U;
    cache_invalidate(fb);
    return fb_load_page(fb, 0U);
}

int FileBrowser_Refresh(file_browser_t *fb)
{
    fb->cache[fb->cur_cache].valid = false;
    fb->cache[fb->cur_cache ^ 1U].valid = false;
    if (fb_load_page(fb, fb->page) != 0)
    {
        /* 当前页可能因删除而变空（总条数减少），回退到上一页 */
        if (fb->page > 0U)
        {
            fb->page--;
            if (fb_load_page(fb, fb->page) != 0)
            {
                return -1;
            }
        }
        else
        {
            return -1;
        }
    }
    clamp_selection(fb);
    return 0;
}

int FileBrowser_Move(file_browser_t *fb, int delta)
{
    int n;

    if (!fb->cache[fb->cur_cache].valid)
    {
        return -1;
    }
    if (fb->cache[fb->cur_cache].count == 0U)
    {
        return -1;
    }

    n = (int)fb->sel + delta;
    if (n >= (int)fb->cache[fb->cur_cache].count)
    {
        if (fb->cache[fb->cur_cache].has_more)
        {
            if (fb_load_page(fb, fb->page + 1U) == 0 && fb->cache[fb->cur_cache].count > 0U)
            {
                fb->sel = 0U;
                fb->top = 0U;
                return 0;
            }
        }
        return -1;
    }
    if (n < 0)
    {
        if (fb->page > 0U)
        {
            if (fb_load_page(fb, fb->page - 1U) == 0 && fb->cache[fb->cur_cache].count > 0U)
            {
                fb->sel = (uint8_t)(fb->cache[fb->cur_cache].count - 1U);
                fb->top = (fb->sel >= FB_VISIBLE_ROWS) ? (uint8_t)(fb->sel - FB_VISIBLE_ROWS + 1U) : 0U;
                return 0;
            }
        }
        return -1;
    }

    fb->sel = (uint8_t)n;
    clamp_selection(fb);
    return 0;
}

int FileBrowser_Enter(file_browser_t *fb)
{
    const fb_entry_t *e = FileBrowser_Current(fb);
    char new_path[FB_PATH_MAX];

    if (e == NULL)
    {
        return -1;
    }
    if (!e->is_dir)
    {
        return 1;       /* 文件：交给调用方（删除确认） */
    }
    if (fb->depth + 1U >= FB_MAX_DEPTH)
    {
        fb->last_status = -1;
        return -2;
    }

    path_join(fb->path, e->name, new_path, sizeof(new_path));
    if (strlen(new_path) >= sizeof(fb->path))
    {
        return -3;
    }

    /* 保存父目录状态用于返回恢复 */
    snprintf(fb->parent_path[fb->depth + 1U], FB_PATH_MAX, "%s", fb->path);
    fb->saved_page[fb->depth + 1U] = fb->page;
    fb->saved_sel[fb->depth + 1U] = fb->sel;
    fb->depth++;

    snprintf(fb->path, sizeof(fb->path), "%s", new_path);
    fb->page = 0U;
    fb->sel = 0U;
    fb->top = 0U;
    cache_invalidate(fb);
    return (fb_load_page(fb, 0U) == 0) ? 0 : -4;
}

int FileBrowser_Up(file_browser_t *fb)
{
    if (fb->depth == 0U)
    {
        return -1;
    }

    fb->depth--;
    snprintf(fb->path, sizeof(fb->path), "%s", fb->parent_path[fb->depth + 1U]);
    fb->page = fb->saved_page[fb->depth + 1U];
    fb->sel = fb->saved_sel[fb->depth + 1U];
    fb->top = (fb->sel >= FB_VISIBLE_ROWS) ? (uint8_t)(fb->sel - FB_VISIBLE_ROWS + 1U) : 0U;
    cache_invalidate(fb);

    if (fb_load_page(fb, fb->page) != 0)
    {
        /* 父目录缓存已变化时退回第 0 页 */
        fb->page = 0U;
        fb->sel = 0U;
        fb->top = 0U;
        if (fb_load_page(fb, 0U) != 0)
        {
            return -2;
        }
    }
    clamp_selection(fb);
    return 0;
}

int FileBrowser_DeleteSelected(file_browser_t *fb)
{
    const fb_entry_t *e = FileBrowser_Current(fb);
    char full[STORAGE_PATH_MAX];
    int rc;

    if (e == NULL)
    {
        return -1;
    }
    if (storage_cmd_queue == NULL || storage_resp_queue == NULL)
    {
        return -2;
    }
    path_join(fb->path, e->name, full, sizeof(full));

    fb_drain_resp();
    memset(&s_cmd, 0, sizeof(s_cmd));
    s_cmd.type = (uint8_t)STORAGE_CMD_FB_DELETE;
    s_cmd.seq = ++s_req_seq;
    snprintf(s_cmd.path, sizeof(s_cmd.path), "%s", full);

    if (xQueueSend(storage_cmd_queue, &s_cmd, pdMS_TO_TICKS(200U)) != pdTRUE)
    {
        return -3;
    }
    if (StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }
    if (!fb_wait_resp((uint8_t)STORAGE_CMD_FB_DELETE, s_cmd.seq, xTaskGetTickCount(), FB_RESP_TIMEOUT_MS))
    {
        return -4;
    }
    rc = (int)s_resp.status;
    if (rc == 0)
    {
        (void)FileBrowser_Refresh(fb);
    }
    return rc;
}

const fb_entry_t *FileBrowser_Current(const file_browser_t *fb)
{
    const fb_page_cache_t *c = &fb->cache[fb->cur_cache];
    if (!c->valid || fb->sel >= c->count)
    {
        return NULL;
    }
    return &c->entries[fb->sel];
}

const fb_entry_t *FileBrowser_VisibleAt(const file_browser_t *fb, uint8_t row)
{
    const fb_page_cache_t *c = &fb->cache[fb->cur_cache];
    uint32_t idx;

    if (!c->valid)
    {
        return NULL;
    }
    idx = (uint32_t)fb->top + (uint32_t)row;
    if (idx >= (uint32_t)c->count)
    {
        return NULL;
    }
    return &c->entries[idx];
}
