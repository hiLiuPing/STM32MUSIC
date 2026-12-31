/*
 * Demo application built on Lumen. Nothing here is platform specific:
 * the same files compile for the simulator and for the MCU.
 */
#ifndef APPS_H
#define APPS_H

#include "lm_ui.h"

/* app-level settings extend the framework ids */
enum {
    S_USB = LM_S_USER,
    S_PLAY_MODE,
    S_VOLUME,
    S_AUDIO_SRC,
    S_TIMER_OFF,
    S_BT_AUTO_OFF,               /* 蓝牙自动关闭时间（秒，30~600，步进 30） */
    S_LANGUAGE,
    S_EQ_PRESET,                 /* 均衡器预设 audio_eq_preset_t */
    S_EQ_BAND0,                  /* 自定义 EQ 10 段增益(dB)，依次 S_EQ_BAND0..S_EQ_BAND0+9 */
    S_EQ_BAND9 = S_EQ_BAND0 + 9,
    S_COUNT
};
extern const int32_t app_defaults[S_COUNT];

/* page factories (each page is a static singleton) */
lm_page_t *app_boot(void);
lm_page_t *app_home(bool intro);
lm_page_t *app_music(void);
lm_page_t *app_files(void);
lm_page_t *app_settings(void);
lm_page_t *app_eq(void);

/* Music 页面设置面板是否打开：打开时按键由面板消费 */
bool app_music_is_settings_open(void);

void app_status_bar(lm_ui_t *ui, lm_gfx_t *g, float y);

/* 应用级初始化钩子：建立设置观察者、初始化 MusicManager（由 Lumen_PortInit 调用） */
void app_init_hooks(lm_ui_t *ui);

/* boot splash -> home */
static inline void app_start(lm_ui_t *ui) { lm_ui_start(ui, app_boot()); }

#endif
