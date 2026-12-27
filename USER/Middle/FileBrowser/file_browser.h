#ifndef __FILE_BROWSER_H__
#define __FILE_BROWSER_H__

/*
 * FileBrowser（Middle 层）：SD 卡目录分页浏览状态机，不直接访问 FatFs。
 *  - 每页 8 条（FB_PAGE_SIZE），双缓存保存当前页与预取下一页；
 *  - 路径缓存 256 字节，嵌套目录返回时恢复父目录路径/页码/选中项；
 *  - 通过 StorageTask 消息队列请求目录分页与删除。
 * 所有 API 在 UI 任务上下文中调用（内部会同步等待 StorageTask 响应）。
 */

#include <stdint.h>
#include <stdbool.h>

#include "storage_service.h"

#define FB_PATH_MAX       256
#define FB_MAX_DEPTH      6
#define FB_VISIBLE_ROWS   6

typedef struct
{
    bool valid;
    bool has_more;
    uint32_t page;
    uint8_t count;
    fb_entry_t entries[FB_PAGE_SIZE];
} fb_page_cache_t;

typedef struct
{
    char path[FB_PATH_MAX];
    char parent_path[FB_MAX_DEPTH][FB_PATH_MAX];
    uint32_t saved_page[FB_MAX_DEPTH];
    uint8_t saved_sel[FB_MAX_DEPTH];
    uint8_t depth;

    uint32_t page;
    uint8_t sel;
    uint8_t top;
    uint8_t cur_cache;          /* 0/1：当前页所在缓存槽 */
    fb_page_cache_t cache[2];
    int last_status;
} file_browser_t;

void FileBrowser_Init(file_browser_t *fb);
int FileBrowser_OpenRoot(file_browser_t *fb, const char *root);

/* 刷新当前目录当前页（删除后调用） */
int FileBrowser_Refresh(file_browser_t *fb);

/* 选中项移动（支持跨页：页尾 NEXT 自动翻下一页，页首 PREV 翻上一页） */
int FileBrowser_Move(file_browser_t *fb, int delta);

/* 进入选中目录：0 已进入，1 选中项是文件（未进入），<0 失败 */
int FileBrowser_Enter(file_browser_t *fb);

/* 返回父目录并恢复父目录页码/选中项：0 成功，-1 已在根目录 */
int FileBrowser_Up(file_browser_t *fb);

/* 删除选中项（文件或空目录）：0 成功，负值失败 */
int FileBrowser_DeleteSelected(file_browser_t *fb);

const fb_entry_t *FileBrowser_Current(const file_browser_t *fb);
const fb_entry_t *FileBrowser_VisibleAt(const file_browser_t *fb, uint8_t row);

#endif /* __FILE_BROWSER_H__ */
