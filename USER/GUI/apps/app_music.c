/* Music player: real playback state (MusicManager) + vinyl / VU visuals. */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "lm_fonts.h"
#include "lm_math.h"
#include "lm_widgets.h"
#include "music_manager.h"

#define NB 13

typedef struct
{
    lm_page_t base;
    MusicState_t st;
    char shown_title[MUSIC_TITLE_LEN];
    int dir;
    float angle, tick, peaks[NB], peak_v[NB];
    lm_spring_t spin, morph, slide, flash[3], bars[NB];
    const lm_spring_t *probe_s;
    const char *probe_l;
    lm_marquee_t title;
    lm_rng_t rng;
} music_t;

static const char *mode_text(uint8_t mode)
{
    switch ((PlayMode_t)mode)
    {
    case PLAY_MODE_REPEAT_ONE: return "REPEAT 1";
    case PLAY_MODE_REPEAT_ALL: return "REPEAT ALL";
    case PLAY_MODE_SHUFFLE:    return "SHUFFLE";
    case PLAY_MODE_ORDER:
    default:                   return "ORDER";
    }
}

static bool is_active(const music_t *m)
{
    return m->st.playing && !m->st.paused && !m->st.buffering;
}

static void sync_title(music_t *m)
{
    const char *t = (m->st.title[0] != '\0') ? m->st.title : "Music";
    if (strncmp(m->shown_title, t, sizeof(m->shown_title)) != 0)
    {
        snprintf(m->shown_title, sizeof(m->shown_title), "%s", t);
        lm_marquee_set(&m->title, m->shown_title);
    }
}

static void enter(lm_page_t *p)
{
    music_t *m = (music_t *)p;

    m->dir = 1;
    m->angle = m->tick = 0;
    m->shown_title[0] = '\0';
    MusicMgr_GetState(&m->st);
    lm_marquee_init(&m->title, LM_FONT_UI, "Music", 224);
    sync_title(m);

    lm_spring_init(&m->spin, LM_MOTION_PLATTER, 0, 100);
    lm_spring_init(&m->morph, LM_MOTION_TOGGLE, 0, 8);
    lm_spring_init(&m->slide, LM_MOTION_CAROUSEL, 0, 40);
    for (int i = 0; i < 3; i++) lm_spring_init(&m->flash[i], LM_MOTION_PRESS, 0, 4);
    for (int i = 0; i < NB; i++)
    {
        lm_spring_init(&m->bars[i], LM_MOTION_VU_ATTACK, 0, 16);
        m->peaks[i] = m->peak_v[i] = 0;
    }
    m->rng.s = 7;
    m->probe_s = &m->morph;
    m->probe_l = "play/pause morph  toggle";
}

static bool key(lm_page_t *p, lm_event_t e)
{
    music_t *m = (music_t *)p;

    if (e.key == LM_KEY_OK && e.kind == LM_PRESS)
    {
        MusicMgr_Toggle();
        lm_spring_poke(&m->flash[1], 1.f);
        m->probe_s = &m->morph;
        m->probe_l = "play/pause morph  toggle";
        return true;
    }
    if ((e.key == LM_KEY_PREV || e.key == LM_KEY_NEXT) && lm_ev_step(e))
    {
        int d = (e.key == LM_KEY_PREV) ? -1 : 1;
        if (e.key == LM_KEY_PREV)
        {
            MusicMgr_Prev();
        }
        else
        {
            MusicMgr_Next();
        }
        m->dir = d;
        lm_spring_snap(&m->slide, 1.f);
        lm_spring_set(&m->slide, 0.f);
        lm_spring_kick(&m->spin, (float)d * 6.f);
        lm_spring_poke(&m->flash[d < 0 ? 0 : 2], 1.f);
        m->probe_s = &m->slide;
        m->probe_l = "title slide  carousel";
        return true;
    }
    return false;
}

static void update(lm_page_t *p, float dt)
{
    music_t *m = (music_t *)p;
    bool active;

    MusicMgr_GetState(&m->st);
    sync_title(m);
    active = is_active(m);

    lm_spring_set(&m->spin, active ? 1.2f : 0.f);
    lm_spring_update(&m->spin, dt);
    m->angle += m->spin.value * dt * LM_TAU * 0.55f;
    if (m->angle > 1000.f) m->angle -= LM_TAU * 150.f;

    lm_spring_set(&m->morph, (m->st.playing && !m->st.paused) ? 1.f : 0.f);
    lm_spring_update(&m->morph, dt);
    lm_spring_update(&m->slide, dt);
    lm_marquee_update(&m->title, dt);
    for (int i = 0; i < 3; i++) lm_spring_update(&m->flash[i], dt);

    m->tick += dt;
    if (m->tick > 0.09f)
    {
        m->tick = 0;
        float beat = 0.5f + 0.5f * lm_sinf(p->age * LM_TAU * 2.1f);
        for (int i = 0; i < NB; i++)
        {
            float v = 0;
            if (active)
            {
                float shape = 0.9f - 0.45f * (float)i / NB + 0.15f * lm_sinf((float)i * 1.3f + p->age * 3);
                v = lm_clampf(shape * (0.35f + 0.65f * lm_rng_f(&m->rng)) * (0.7f + 0.3f * beat), 0.05f, 1);
            }
            lm_spring_set(&m->bars[i], v);
        }
    }
    for (int i = 0; i < NB; i++)
    {
        lm_spring_t *b = &m->bars[i];
        lm_spring_motion(b, b->target > b->value ? LM_MOTION_VU_ATTACK : LM_MOTION_VU_RELEASE);
        lm_spring_update(b, dt);
        float v = lm_maxf(0, b->value);
        if (v >= m->peaks[i]) { m->peaks[i] = v; m->peak_v[i] = 0; }
        else { m->peak_v[i] += dt * 2.2f; m->peaks[i] = lm_maxf(v, m->peaks[i] - m->peak_v[i] * dt); }
    }
}

static void disc(music_t *m, lm_gfx_t *g, float cx, float cy, float r)
{
    lm_disc(g, cx, cy, r);
    lm_gfx_mode(g, LM_CLEAR);
    lm_ring(g, cx, cy, r - 1.5f, 1);
    lm_ring(g, cx, cy, r - 3.5f, 1);
    lm_ring(g, cx, cy, r - 6, 1);
    for (int k = 0; k < 2; k++)
    {
        float a = m->angle + (float)k * LM_PI;
        for (int j = 0; j < 3; j++)
        {
            float aa = a + (float)(j - 1) * 0.12f;
            lm_line(g, cx + lm_sinf(aa) * r * 0.42f, cy - lm_cosf(aa) * r * 0.42f,
                    cx + lm_sinf(aa) * (r - 2.5f), cy - lm_cosf(aa) * (r - 2.5f));
        }
    }
    lm_disc(g, cx, cy, r * 0.34f);
    lm_gfx_mode(g, LM_SET);
    lm_ring(g, cx, cy, r * 0.34f, 1);
    lm_disc(g, cx, cy, 1.2f);
    lm_disc(g, cx + lm_sinf(m->angle) * r * 0.2f, cy - lm_cosf(m->angle) * r * 0.2f, 0.9f);
}

static void play_pause(lm_gfx_t *g, float cx, float cy, float mo, float flash)
{
    float s = 1 + 0.25f * flash, h = 10.f * s, k = lm_clampf(mo, -0.2f, 1.2f);
    float l[8] = { cx - 7.f * s, cy - h, lm_lerpf(cx + 0.5f, cx - 2.f * s, k), lm_lerpf(cy - h / 2, cy - h, k),
                   lm_lerpf(cx + 0.5f, cx - 2.f * s, k), lm_lerpf(cy + h / 2, cy + h, k), cx - 7.f * s, cy + h };
    float r[8] = { lm_lerpf(cx - 0.5f, cx + 2.f * s, k), lm_lerpf(cy - h / 2, cy - h, k),
                   lm_lerpf(cx + 9.f * s, cx + 7.f * s, k), lm_lerpf(cy, cy - h, k),
                   lm_lerpf(cx + 9.f * s, cx + 7.f * s, k), lm_lerpf(cy, cy + h, k),
                   lm_lerpf(cx - 0.5f, cx + 2.f * s, k), lm_lerpf(cy + h / 2, cy + h, k) };
    lm_poly(g, l, 4);
    lm_poly(g, r, 4);
}

static void skip(lm_gfx_t *g, float cx, float cy, float d, float flash)
{
    float s = 1 + 0.35f * flash, dx = d * 3.f * flash;
    for (int k = 0; k < 2; k++)
    {
        float ox = cx + dx + d * ((float)k * 6.f - 3.f) * s;
        float t[6] = { ox - d * 3.f * s, cy - 5.f * s, ox + d * 4.f * s, cy, ox - d * 3.f * s, cy + 5.f * s };
        lm_poly(g, t, 3);
    }
}

static void fmt_time(uint32_t ms, char *out, size_t n)
{
    uint32_t sec = ms / 1000U;
    snprintf(out, n, "%lu:%02lu", (unsigned long)(sec / 60U), (unsigned long)(sec % 60U));
}

static void render(lm_page_t *p, lm_gfx_t *g)
{
    music_t *m = (music_t *)p;
    const MusicState_t *st = &m->st;
    const float cx = 74, cy = 70, r = 44;

    disc(m, g, cx, cy, r);
    skip(g, cx - 32, 140, -1, m->flash[0].value);
    play_pause(g, cx, 140, m->morph.value, m->flash[1].value);
    skip(g, cx + 32, 140, 1, m->flash[2].value);

    const float rx = 146;
    float sl = m->slide.value;
    lm_gfx_clip_push(g, rx, 8, LM_W - rx - 8, 44);
    lm_gfx_off_push(g, sl * 80.f * (float)m->dir, 0);
    lm_marquee_draw(&m->title, g, rx, 10);
    lm_gfx_off_pop(g);
    lm_gfx_clip_pop(g);

    /* 状态行：播放模式/序号 或 缓冲/错误提示 */
    lm_font(g, LM_FONT_TINY);
    {
        char line[40];
        if (st->error)
        {
            snprintf(line, sizeof(line), "PLAYBACK ERROR");
        }
        else if (st->buffering)
        {
            snprintf(line, sizeof(line), "BUFFERING...");
        }
        else if (st->playlist_count > 0U)
        {
            snprintf(line, sizeof(line), "%s  %lu/%lu", mode_text(st->play_mode),
                     (unsigned long)(st->current_index + 1U),
                     (unsigned long)st->playlist_count);
        }
        else
        {
            snprintf(line, sizeof(line), "NO TRACKS - REBUILD INDEX");
        }
        lm_gfx_clip_push(g, rx, 28, LM_W - rx - 10, 12);
        lm_text(g, rx, 29, line);
        lm_gfx_clip_pop(g);
    }

    const float base = 122, bw = 17, maxh = 44;
    for (int i = 0; i < NB; i++)
    {
        int h = lm_roundi(lm_clampf(m->bars[i].value, 0, 1.1f) * maxh);
        float x = rx + (float)i * bw;
        if (h > 0) lm_box(g, x, base - (float)h, bw - 3, (float)h);
        lm_hline(g, x, base - (float)lm_roundi(m->peaks[i] * maxh) - 3, bw - 3);
    }

    const float py = 140;
    lm_hline(g, rx, py + 2, LM_W - rx - 14);
    {
        float ratio = 0.f;
        if (st->duration_ms > 0U)
        {
            ratio = (float)st->position_ms / (float)st->duration_ms;
            ratio = lm_clampf(ratio, 0.f, 1.f);
        }
        float px = rx + (LM_W - rx - 14) * ratio;
        lm_box(g, rx, py, px - rx, 5);
        lm_disc(g, px, py + 2, 4.f);
    }
    {
        char b[16];
        lm_font(g, LM_FONT_TINY);
        fmt_time(st->position_ms, b, sizeof(b));
        lm_text(g, rx, 150, b);
        if (st->duration_ms > 0U)
        {
            uint32_t rem = (st->duration_ms > st->position_ms) ? (st->duration_ms - st->position_ms) : 0U;
            fmt_time(rem, b, sizeof(b));
        }
        else
        {
            snprintf(b, sizeof(b), "--:--");
        }
        lm_text_right(g, LM_W - 12, 150, b);
    }
}

static const lm_spring_t *probe(lm_page_t *p, const char **label)
{
    music_t *m = (music_t *)p;
    *label = m->probe_l;
    return m->probe_s;
}

static const lm_page_ops_t OPS = { enter, 0, 0, key, update, render, 0, probe };
static music_t s_music = { { &OPS, "Music", 0, 0 } };

lm_page_t *app_music(void) { return &s_music.base; }
