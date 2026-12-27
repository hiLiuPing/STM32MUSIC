#include "gui_icons.h"

#include "lm_math.h"

static float ic_stroke(float s) { return lm_maxf(1.f, s / 11.f); }

/* 文件浏览图标：文件夹 + 滑出的文档卡片（ph 驱动卡片上下滑动、线条滚动） */
void lm_icon_files(lm_gfx_t *g, float cx, float cy, float s, float ph)
{
    float t = ic_stroke(s);
    float w = s * 0.92f;
    float h = s * 0.66f;
    float x0 = cx - w * 0.5f;
    float y0 = cy - h * 0.5f + s * 0.10f;
    float rad = lm_maxf(1.f, s * 0.08f);
    float lift = (0.5f + 0.5f * lm_sinf(ph * LM_TAU * 0.33f)) * s * 0.26f;
    float sw = w * 0.54f;
    float sh = h * 0.86f;
    float sx = cx - sw * 0.5f;
    float sy = y0 - lift - sh * 0.30f;
    lm_mode_t m = g->mode;

    /* 文档卡片（从文件夹里滑出） */
    lm_rframe(g, sx, sy, sw, sh, lm_maxf(1.f, s * 0.05f));
    if (s > 20.f)
    {
        lm_hline(g, sx + sw * 0.20f, sy + sh * 0.34f, sw * 0.58f);
        lm_hline(g, sx + sw * 0.20f, sy + sh * 0.56f, sw * 0.42f);
    }

    /* 文件夹主体：先清空内部遮住卡片下半部分，再画边框与标签 */
    lm_gfx_mode(g, LM_CLEAR);
    lm_rbox(g, x0, y0, w, h, rad);
    lm_gfx_mode(g, m);

    /* 文件夹标签 */
    lm_capsule(g, x0 + t * 0.6f, y0 - t * 0.25f, x0 + w * 0.30f, y0 - t * 0.25f, t * 1.2f);
    lm_capsule(g, x0 + w * 0.30f, y0 - t * 0.25f, x0 + w * 0.38f, y0 + t * 0.1f, t * 1.1f);
    lm_rframe(g, x0, y0, w, h, rad);

    /* 底部装饰线：表示文件条目 */
    if (s > 18.f)
    {
        float bob = lm_absf(lm_sinf(ph * LM_TAU * 0.5f)) * s * 0.03f;
        lm_hline(g, x0 + w * 0.16f, y0 + h * 0.52f + bob, w * 0.68f);
        lm_hline(g, x0 + w * 0.16f, y0 + h * 0.74f - bob, w * 0.46f);
    }
}
