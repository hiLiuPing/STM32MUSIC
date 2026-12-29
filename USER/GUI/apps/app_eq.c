/* 均衡器设置页：
 *   1) 预设列表：10 项（Off + 8 个主流风格 + Custom），光标移动即实时试听；
 *      OK 在普通预设上确认返回 Music 页，在 Custom 上进入 10 段自定义编辑页。
 *   2) 自定义页：10 根纵向滑块（±6dB，6px/dB，-6..+6），
 *      PREV/NEXT 选段，OK 进入/退出调节，调节时 PREV/NEXT 改 ±1dB，BACK 返回。
 * 所有设置写入 LUMEN settings（S_EQ_PRESET / S_EQ_BAND0..9），由 AudioEQ 实时生效。 */
#include <stdio.h>

#include "apps.h"
#include "audio_eq_app.h"
#include "lm_fonts.h"
#include "lm_widgets.h"

/* ================================================================ 自定义 EQ 页 */
#define EQC_TOP         41.f
#define EQC_BOT         113.f
#define EQC_MID_Y       77.f
#define EQC_DB_PX       6.f
#define EQC_LABEL_Y     128.f

typedef struct
{
    lm_page_t base;
    uint8_t sel;
    bool editing;
    lm_spring_t cur;        /* 选中频段（以频段序号为单位，动画滑动） */
    lm_spring_t press;
} eq_custom_t;

static void eqc_adjust(lm_ui_t *ui, uint8_t band, int d)
{
    int cur = (int)lm_setting(ui, S_EQ_BAND0 + (int)band);
    int v = cur + d;

    if (v < AUDIO_EQ_GAIN_MIN) v = AUDIO_EQ_GAIN_MIN;
    if (v > AUDIO_EQ_GAIN_MAX) v = AUDIO_EQ_GAIN_MAX;
    if (v == cur)
    {
        return;
    }
    if (lm_setting(ui, S_EQ_PRESET) != AUDIO_EQ_CUSTOM)
    {
        lm_setting_set(ui, S_EQ_PRESET, AUDIO_EQ_CUSTOM);
    }
    lm_setting_set(ui, S_EQ_BAND0 + (int)band, v);
    lm_haptic(ui);
}

static void eqc_enter(lm_page_t *p)
{
    eq_custom_t *c = (eq_custom_t *)p;

    c->editing = false;
    if (c->sel >= AUDIO_EQ_BANDS)
    {
        c->sel = 0U;
    }
    lm_spring_init(&c->cur, LM_MOTION_SNAPPY, (float)c->sel, 35.f);
    lm_spring_init(&c->press, LM_MOTION_PRESS, 0.f, 10.f);
}

static bool eqc_key(lm_page_t *p, lm_event_t e)
{
    eq_custom_t *c = (eq_custom_t *)p;
    lm_ui_t *ui = p->ui;

    if (((e.key == LM_KEY_PREV) || (e.key == LM_KEY_NEXT)) && lm_ev_step(e))
    {
        int d = (e.key == LM_KEY_PREV) ? -1 : 1;

        if (c->editing)
        {
            eqc_adjust(ui, c->sel, d);
        }
        else
        {
            int n = (int)c->sel + d;
            if (n < 0) n = (int)AUDIO_EQ_BANDS - 1;
            if (n >= (int)AUDIO_EQ_BANDS) n = 0;
            c->sel = (uint8_t)n;
            lm_spring_set(&c->cur, (float)n);
        }
        return true;
    }
    if ((e.key == LM_KEY_OK) && (e.kind == LM_PRESS))
    {
        lm_spring_poke(&c->press, 1.f);
        c->editing = !c->editing;
        lm_haptic(ui);
        return true;
    }
    if ((e.key == LM_KEY_BACK) && (e.kind == LM_PRESS))
    {
        if (c->editing)
        {
            c->editing = false;
            return true;
        }
        lm_pop(ui);
        return true;
    }
    return false;
}

static void eqc_update(lm_page_t *p, float dt)
{
    eq_custom_t *c = (eq_custom_t *)p;

    lm_spring_update(&c->cur, dt);
    lm_spring_update(&c->press, dt);
}

static void eqc_render(lm_page_t *p, lm_gfx_t *g)
{
    eq_custom_t *c = (eq_custom_t *)p;
    lm_ui_t *ui = p->ui;
    const float slot = (float)(LM_W - 32) / (float)AUDIO_EQ_BANDS;
    const float cx0 = 16.f + slot * 0.5f;
    char buf[24];

    lm_draw_chevron(g, 6, 14, false, 3);
    lm_font(g, LM_FONT_UI);
    lm_text(g, 24, 4, p->title);
    {
        int gv = (int)lm_setting(ui, S_EQ_BAND0 + (int)c->sel);
        if (gv < AUDIO_EQ_GAIN_MIN) gv = AUDIO_EQ_GAIN_MIN;
        if (gv > AUDIO_EQ_GAIN_MAX) gv = AUDIO_EQ_GAIN_MAX;
        snprintf(buf, sizeof(buf), "%s %s%ddB", AudioEQ_BandLabel(c->sel),
                 (gv >= 0) ? "+" : "", gv);
        lm_font(g, LM_FONT_TINY);
        lm_text_right(g, (float)LM_W - 12.f, 8.f, buf);
    }
    lm_dotted_hline(g, 0, 24, (float)LM_W, 3);

    /* 0dB 基准线 */
    lm_dotted_hline(g, 16.f, EQC_MID_Y, (float)(LM_W - 32), 4);

    for (int i = 0; i < (int)AUDIO_EQ_BANDS; i++)
    {
        float cx = cx0 + (float)i * slot;
        int gv = (int)lm_setting(ui, S_EQ_BAND0 + i);
        float y;

        if (gv < AUDIO_EQ_GAIN_MIN) gv = AUDIO_EQ_GAIN_MIN;
        if (gv > AUDIO_EQ_GAIN_MAX) gv = AUDIO_EQ_GAIN_MAX;
        y = EQC_MID_Y - (float)gv * EQC_DB_PX;

        lm_dotted_vline(g, cx, EQC_TOP, EQC_BOT - EQC_TOP, 4);
        if (gv > 0)
        {
            lm_box(g, cx - 5.f, y, 10.f, EQC_MID_Y - y);
        }
        else if (gv < 0)
        {
            lm_box(g, cx - 5.f, EQC_MID_Y, 10.f, y - EQC_MID_Y);
        }
        else
        {
            lm_box(g, cx - 4.f, EQC_MID_Y - 1.f, 8.f, 2.f);
        }
        lm_font(g, LM_FONT_TINY);
        lm_text_center(g, cx, EQC_LABEL_Y, AudioEQ_BandLabel((uint8_t)i));
    }

    /* 选中频段 XOR 高亮胶囊 */
    {
        float cx = cx0 + c->cur.value * slot;
        float pr = c->press.value;

        lm_gfx_mode(g, LM_XOR);
        lm_rbox(g, cx - 13.f + pr, 36.f + pr, 26.f - 2.f * pr, 82.f - pr, 7.f);
        lm_gfx_mode(g, LM_SET);
    }

    lm_font(g, LM_FONT_TINY);
    lm_text_center(g, (float)LM_W * 0.5f, 151.f,
                   c->editing ? "PREV/NEXT ADJUST  OK DONE"
                              : "PREV/NEXT SELECT  OK EDIT  BACK RETURN");
}

static const lm_page_ops_t EQC_OPS = {
    eqc_enter, 0, 0, eqc_key, eqc_update, eqc_render, 0, 0, 0
};
static eq_custom_t s_eqc = { { &EQC_OPS, "Custom EQ", 0, 0 } };

/* ================================================================ 预设列表页 */
#define EQ_ROW_H        17.f
#define EQ_TOP          30.f
#define EQ_VIS          6

typedef struct
{
    lm_page_t base;
    uint8_t sel;
    uint8_t top;
    lm_spring_t cur, scroll, press;
} eq_list_t;

static void eq_list_enter(lm_page_t *p)
{
    eq_list_t *l = (eq_list_t *)p;
    int32_t cur = lm_setting(p->ui, S_EQ_PRESET);

    if ((cur < 0) || (cur >= (int32_t)AUDIO_EQ_PRESET_COUNT))
    {
        cur = 0;
    }
    l->sel = (uint8_t)cur;
    l->top = (l->sel >= EQ_VIS) ? (uint8_t)(l->sel - (EQ_VIS - 1)) : 0U;
    lm_spring_init(&l->cur, LM_MOTION_SNAPPY, (float)l->sel, 1.f);
    lm_spring_init(&l->scroll, LM_MOTION_SMOOTH, (float)l->top, 1.f);
    lm_spring_init(&l->press, LM_MOTION_PRESS, 0.f, 10.f);
}

static void eq_list_move(eq_list_t *l, int d)
{
    int n = (int)l->sel + d;
    bool wrap = false;
    int top = (int)l->top;

    if (n < 0) { n = (int)AUDIO_EQ_PRESET_COUNT - 1; wrap = true; }
    if (n >= (int)AUDIO_EQ_PRESET_COUNT) { n = 0; wrap = true; }
    l->sel = (uint8_t)n;
    if (n < top) top = n;
    if (n >= top + EQ_VIS) top = n - (EQ_VIS - 1);
    l->top = (uint8_t)top;
    lm_spring_set(&l->cur, (float)n);
    lm_spring_set(&l->scroll, (float)top);
    lm_setting_set(l->base.ui, S_EQ_PRESET, n);     /* 移动即试听 */
    if (wrap)
    {
        lm_haptic(l->base.ui);
    }
}

static bool eq_list_key(lm_page_t *p, lm_event_t e)
{
    eq_list_t *l = (eq_list_t *)p;

    if (((e.key == LM_KEY_PREV) || (e.key == LM_KEY_NEXT)) && lm_ev_step(e))
    {
        eq_list_move(l, (e.key == LM_KEY_PREV) ? -1 : 1);
        return true;
    }
    if ((e.key == LM_KEY_OK) && (e.kind == LM_PRESS))
    {
        lm_spring_poke(&l->press, 1.f);
        lm_haptic(p->ui);
        if (l->sel == (uint8_t)AUDIO_EQ_CUSTOM)
        {
            lm_push(p->ui, &s_eqc.base, LM_TR_SLIDE);
        }
        else
        {
            lm_pop(p->ui);
        }
        return true;
    }
    if ((e.key == LM_KEY_BACK) && (e.kind == LM_PRESS))
    {
        lm_pop(p->ui);
        return true;
    }
    return false;
}

static void eq_list_update(lm_page_t *p, float dt)
{
    eq_list_t *l = (eq_list_t *)p;

    lm_spring_update(&l->cur, dt);
    lm_spring_update(&l->scroll, dt);
    lm_spring_update(&l->press, dt);
}

static void eq_list_render(lm_page_t *p, lm_gfx_t *g)
{
    eq_list_t *l = (eq_list_t *)p;
    lm_ui_t *ui = p->ui;
    int32_t active = lm_setting(ui, S_EQ_PRESET);
    float sc = l->scroll.value;

    lm_draw_chevron(g, 6, 14, false, 3);
    lm_font(g, LM_FONT_UI);
    lm_text(g, 24, 4, p->title);
    lm_font(g, LM_FONT_TINY);
    lm_text_right(g, (float)LM_W - 12.f, 8.f, "SELECT");
    lm_dotted_hline(g, 0, 24, (float)LM_W, 3);

    lm_gfx_clip_push(g, 0.f, EQ_TOP - 2.f, (float)LM_W, (float)EQ_VIS * EQ_ROW_H + 4.f);
    for (int i = 0; i < (int)AUDIO_EQ_PRESET_COUNT; i++)
    {
        float ry = EQ_TOP + ((float)i - sc) * EQ_ROW_H;

        if ((ry < (EQ_TOP - EQ_ROW_H)) || (ry > (EQ_TOP + (float)EQ_VIS * EQ_ROW_H)))
        {
            continue;
        }
        lm_font(g, LM_FONT_UI);
        lm_text(g, 22.f, ry + 1.f, AudioEQ_PresetName((uint8_t)i));
        if (active == i)
        {
            float cx = (float)LM_W - 34.f;
            lm_line(g, cx, ry + 9.f, cx + 3.f, ry + 12.f);
            lm_line(g, cx + 3.f, ry + 12.f, cx + 10.f, ry + 4.f);
        }
        if (i == (int)AUDIO_EQ_CUSTOM)
        {
            lm_draw_chevron(g, (float)LM_W - 18.f, ry + 8.f, true, 4);
        }
    }

    /* 选中行 XOR 胶囊 */
    {
        float y = EQ_TOP + (l->cur.value - sc) * EQ_ROW_H;
        float pr = l->press.value;

        lm_gfx_mode(g, LM_XOR);
        lm_rbox(g, 6.f + 2.f * pr, y + 0.5f * pr, (float)LM_W - 12.f - 4.f * pr,
                EQ_ROW_H - 2.f - pr, 6.f);
        lm_gfx_mode(g, LM_SET);
    }
    lm_gfx_clip_pop(g);

    if ((int)AUDIO_EQ_PRESET_COUNT > EQ_VIS)
    {
        lm_draw_scrollbar(g, (float)LM_W - 5.f, EQ_TOP, (float)EQ_VIS * EQ_ROW_H,
                          l->scroll.value, (float)EQ_VIS, (float)AUDIO_EQ_PRESET_COUNT);
    }

    lm_font(g, LM_FONT_TINY);
    lm_text_center(g, (float)LM_W * 0.5f, 151.f, "OK CONFIRM  BACK RETURN");
}

static const lm_page_ops_t EQ_LIST_OPS = {
    eq_list_enter, 0, 0, eq_list_key, eq_list_update, eq_list_render, 0, 0, 0
};
static eq_list_t s_eq = { { &EQ_LIST_OPS, "Equalizer", 0, 0 } };

lm_page_t *app_eq(void)
{
    return &s_eq.base;
}
