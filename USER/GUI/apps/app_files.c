/*
 * Files: SD 卡文件浏览器页面（分页列表 + 双缓存 + 删除二次确认）。
 * 交互：
 *   PREV/NEXT : 移动选中项（页尾/页首自动翻页）
 *   OK        : 选中目录进入；选中文件弹出删除确认（lm_dialog）
 *   BACK      : 返回父目录；根目录时由框架返回主页
 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "app_i18n.h"
#include "file_browser.h"
#include "lm_fonts.h"
#include "lm_math.h"
#include "lm_overlay.h"
#include "lm_widgets.h"
#include "lyric_app.h"

#define ROW_H     21.f
#define TOP_Y     34.f
#define VIS       6

typedef struct
{
    lm_page_t base;
    file_browser_t fb;
    bool opened;
    lm_spring_t cur, trail, scroll, press;
    lm_marquee_t path;
    char path_shown[FB_PATH_MAX];     /* 路径显示用 UTF-8（fb.path 仍为 OEM 供 FatFs 使用） */
    const lm_spring_t *probe_s;
    const char *probe_l;
} files_t;

static files_t s_files;
static char s_del_msg[96];

static void fmt_size(uint32_t size, char *out, size_t n)
{
    if (size >= 1024UL * 1024UL)
    {
        snprintf(out, n, "%lu.%luM", (unsigned long)(size / (1024UL * 1024UL)),
                 (unsigned long)((size / 1024UL) % 10UL));
    }
    else if (size >= 1024UL)
    {
        snprintf(out, n, "%luK", (unsigned long)(size / 1024UL));
    }
    else
    {
        snprintf(out, n, "%luB", (unsigned long)size);
    }
}

static void anim_sync(files_t *f, bool snap)
{
    if (snap)
    {
        lm_spring_init(&f->cur, LM_MOTION_SNAPPY, (float)f->fb.sel, ROW_H);
        lm_spring_init(&f->trail, LM_MOTION_FOLLOW, (float)f->fb.sel, ROW_H);
        lm_spring_init(&f->scroll, LM_MOTION_SMOOTH, (float)f->fb.top, ROW_H);
        lm_spring_init(&f->press, LM_MOTION_PRESS, 0, 10);
    }
    else
    {
        lm_spring_set(&f->cur, (float)f->fb.sel);
        lm_spring_set(&f->scroll, (float)f->fb.top);
    }
}

static void path_marquee_reset(files_t *f)
{
    (void)LyricApp_Utf8FromOem(f->fb.path, f->path_shown, sizeof(f->path_shown));
    lm_marquee_init(&f->path, LM_FONT_TINY, f->path_shown, (float)LM_W - 68.f);
}

static void files_enter(lm_page_t *p)
{
    files_t *f = (files_t *)p;

    FileBrowser_Init(&f->fb);
    f->probe_s = &f->cur;
    f->probe_l = "file list cursor  snappy";
    if (FileBrowser_OpenRoot(&f->fb, "0:/") != 0)
    {
        f->opened = false;
        return;
    }
    f->opened = true;
    anim_sync(f, true);
    path_marquee_reset(f);
}

static void delete_confirm(lm_ui_t *ui, int choice, void *ctx)
{
    files_t *f = (files_t *)ctx;
    int rc;

    if (choice != 1)
    {
        return;
    }
    rc = FileBrowser_DeleteSelected(&f->fb);
    if (rc == 0)
    {
        lm_toast(ui, "Deleted", LM_ICON_CHECK);
    }
    else if (rc == -2)
    {
        lm_toast(ui, "Folder not empty", LM_ICON_INFO);
    }
    else
    {
        lm_toast(ui, "Delete failed", LM_ICON_INFO);
    }
    anim_sync(f, false);
}

static void open_delete_dialog(files_t *f, const fb_entry_t *ent)
{
    lm_ui_t *ui = f->base.ui;
    float ry = TOP_Y + ((float)f->fb.sel - (float)f->fb.top) * ROW_H;
    lm_dialog_desc_t d;
    char nm[STORAGE_NAME_MAX];

    (void)LyricApp_Utf8FromOem(ent->name, nm, sizeof(nm));
    /* 消息里 %.28s 按字节截断可能落在多字节字符中间：先按 UTF-8 字符边界截短 */
    {
        size_t n = strlen(nm);
        if (n > 27U)
        {
            n = 27U;
            while ((n > 0U) && ((((uint8_t)nm[n]) & 0xC0U) == 0x80U))
            {
                n--;
            }
            nm[n] = '\0';
        }
    }
    snprintf(s_del_msg, sizeof(s_del_msg),
             app_i18n(ent->is_dir ? "Delete folder \"%.28s\"?" : "Delete file \"%.28s\"?"),
             nm);
    memset(&d, 0, sizeof(d));
    d.title = ent->is_dir ? "Delete folder" : "Delete file";
    d.message = s_del_msg;
    d.buttons[0] = "Cancel";
    d.buttons[1] = "Delete";
    d.default_btn = 0;
    d.busy_btn = 1;
    d.busy_s = 0.5f;
    d.busy_text = "Deleting";
    d.origin_x = (float)LM_W * 0.5f;
    d.origin_y = ry + ROW_H * 0.5f;
    d.cb = delete_confirm;
    d.ctx = f;
    lm_dialog(ui, &d);
}

static bool files_key(lm_page_t *p, lm_event_t e)
{
    files_t *f = (files_t *)p;

    if (!f->opened)
    {
        if (e.key == LM_KEY_OK && e.kind == LM_PRESS)
        {
            files_enter(p);
            return true;
        }
        return false;
    }

    if ((e.key == LM_KEY_PREV || e.key == LM_KEY_NEXT) && lm_ev_step(e))
    {
        int d = (e.key == LM_KEY_PREV) ? -1 : 1;
        lm_spring_poke(&f->press, 0.6f);
        if (FileBrowser_Move(&f->fb, d) == 0)
        {
            lm_spring_set(&f->cur, (float)f->fb.sel);
            lm_spring_set(&f->scroll, (float)f->fb.top);
        }
        lm_haptic(p->ui);
        return true;
    }

    if (e.key == LM_KEY_OK && e.kind == LM_PRESS)
    {
        const fb_entry_t *ent = FileBrowser_Current(&f->fb);
        lm_spring_poke(&f->press, 1.f);
        if (ent == NULL)
        {
            return true;
        }
        if (ent->is_dir)
        {
            int rc = FileBrowser_Enter(&f->fb);
            if (rc == 0)
            {
                anim_sync(f, true);
                path_marquee_reset(f);
                lm_haptic(p->ui);
            }
            else if (rc < 0)
            {
                lm_toast(p->ui, "Cannot open", LM_ICON_INFO);
            }
            return true;
        }
        open_delete_dialog(f, ent);
        return true;
    }

    if (e.key == LM_KEY_BACK && e.kind == LM_PRESS)
    {
        int rc = FileBrowser_Up(&f->fb);
        if (rc == 0)
        {
            anim_sync(f, false);
            path_marquee_reset(f);
            lm_spring_set(&f->trail, (float)f->fb.sel);
            lm_haptic(p->ui);
            return true;
        }
        if (rc == -1)
        {
            return false;       /* 根目录：由框架默认 BACK 返回主页 */
        }
        lm_toast(p->ui, "Cannot go up", LM_ICON_INFO);
        return true;
    }

    return false;
}

static void files_update(lm_page_t *p, float dt)
{
    files_t *f = (files_t *)p;

    lm_spring_set(&f->trail, f->cur.value);
    lm_spring_update(&f->cur, dt);
    lm_spring_update(&f->trail, dt);
    lm_spring_update(&f->scroll, dt);
    lm_spring_update(&f->press, dt);
    lm_marquee_update(&f->path, dt);
}

static void draw_entry_icon(lm_gfx_t *g, const fb_entry_t *ent, float ix, float iy)
{
    if (ent->is_dir)
    {
        lm_capsule(g, ix - 4.f, iy - 4.f, ix, iy - 4.f, 1.6f);
        lm_rframe(g, ix - 5.f, iy - 3.f, 11.f, 8.f, 2.f);
    }
    else
    {
        lm_frame(g, ix - 4.f, iy - 6.f, 9.f, 12.f);
        lm_hline(g, ix - 2.f, iy - 2.f, 5.f);
        lm_hline(g, ix - 2.f, iy + 1.f, 3.f);
    }
}

static void files_render(lm_page_t *p, lm_gfx_t *g)
{
    files_t *f = (files_t *)p;
    const fb_page_cache_t *c = &f->fb.cache[f->fb.cur_cache];

    app_status_bar(p->ui, g, 0.f);

    /* 路径栏（超长自动滚动） */
    lm_gfx_clip_push(g, 8.f, 14.f, (float)LM_W - 16.f, 12.f);
    lm_marquee_draw(&f->path, g, 8.f, 15.f);
    if (f->opened && c->valid)
    {
        char page_txt[16];
        lm_font(g, LM_FONT_TINY);
        snprintf(page_txt, sizeof(page_txt), "%u/%u", (unsigned)(f->fb.sel + 1U),
                 (unsigned)c->count);
        lm_text_right(g, (float)LM_W - 8.f, 15.f, page_txt);
    }
    lm_gfx_clip_pop(g);
    lm_dotted_hline(g, 0.f, 30.f, (float)LM_W, 3);

    if (!f->opened || !c->valid)
    {
        lm_font(g, LM_FONT_TINY);
        lm_text_center(g, (float)LM_W * 0.5f, 74.f, "Cannot read SD card");
        return;
    }
    if (c->count == 0U)
    {
        lm_font(g, LM_FONT_TINY);
        lm_text_center(g, (float)LM_W * 0.5f, 74.f, "Empty folder");
        lm_text_center(g, (float)LM_W * 0.5f, 92.f, "BACK to return");
        return;
    }

    {
        float sc = f->scroll.value;
        uint32_t i;

        lm_gfx_clip_push(g, 0.f, TOP_Y - 2.f, (float)LM_W, ROW_H * (float)VIS + 2.f);
        for (i = 0U; i < (uint32_t)c->count; i++)
        {
            const fb_entry_t *ent = &c->entries[i];
            float ry = TOP_Y + ((float)i - sc) * ROW_H;
            float e;
            float dx;
            char sz[12];

            if (ry < TOP_Y - ROW_H || ry > TOP_Y + ROW_H * (float)VIS)
            {
                continue;
            }
            e = lm_curve(LM_CURVE_DECEL, (p->age - 0.05f - (float)((int)i - (int)f->fb.top) * 0.04f) / 0.35f);
            dx = (1.f - e) * 34.f;
            lm_gfx_alpha(g, lm_clamp01(e * 1.3f));
            lm_gfx_off_push(g, dx, 0.f);

            draw_entry_icon(g, ent, 15.f, ry + ROW_H * 0.5f);
            lm_gfx_clip_push(g, 24.f, ry, (float)LM_W - 24.f - 50.f, ROW_H);
            lm_font(g, LM_FONT_UI);
            {
                char nm[STORAGE_NAME_MAX];
                (void)LyricApp_Utf8FromOem(ent->name, nm, sizeof(nm));
                lm_text(g, 27.f, ry + (ROW_H - 15.f) * 0.5f, nm);
            }
            lm_gfx_clip_pop(g);

            if (!ent->is_dir)
            {
                fmt_size(ent->size, sz, sizeof(sz));
                lm_font(g, LM_FONT_TINY);
                lm_text_right(g, (float)LM_W - 14.f, ry + (ROW_H - 10.f) * 0.5f, sz);
            }

            lm_gfx_off_pop(g);
            lm_gfx_alpha(g, 1.f);
        }

        /* 选中行：XOR 果冻光标（翻转文字/图标形成高亮） */
        {
            float pr = f->press.value;
            float a = lm_minf(f->cur.value, f->trail.value);
            float b = lm_maxf(f->cur.value, f->trail.value);
            float ya = TOP_Y + (a - sc) * ROW_H;
            float yb = TOP_Y + (b - sc) * ROW_H + ROW_H - 2.f;

            lm_gfx_mode(g, LM_XOR);
            lm_rbox(g, 6.f + 2.f * pr, ya + 0.5f * pr,
                    (float)LM_W - 18.f - 4.f * pr, yb - ya - pr, 6.f);
            lm_gfx_mode(g, LM_SET);
        }
        lm_gfx_clip_pop(g);

        /* 近似滚动条：当前页 + 是否有下一页 */
        {
            float pages = (float)f->fb.page + (c->has_more ? 2.f : 1.f);
            float total = pages * (float)FB_PAGE_SIZE;
            float pos = (float)f->fb.page * (float)FB_PAGE_SIZE + (float)f->fb.top;
            lm_draw_scrollbar(g, (float)LM_W - 6.f, TOP_Y + 2.f, ROW_H * (float)VIS - 4.f, pos, (float)VIS, total);
        }

    }
}

static void files_focus(lm_page_t *p, float r[4])
{
    files_t *f = (files_t *)p;
    r[0] = 12.f;
    r[1] = TOP_Y + ((float)f->fb.sel - (float)f->fb.top) * ROW_H;
    r[2] = (float)LM_W - 24.f;
    r[3] = ROW_H;
}

static const lm_spring_t *files_probe(lm_page_t *p, const char **label)
{
    files_t *f = (files_t *)p;
    *label = f->probe_l;
    return f->probe_s;
}

static const lm_page_ops_t FILES_OPS = {
    files_enter, 0, 0, files_key, files_update, files_render, files_focus, files_probe
};

lm_page_t *app_files(void)
{
    s_files.base.ops = &FILES_OPS;
    s_files.base.title = "Files";
    return &s_files.base;
}
