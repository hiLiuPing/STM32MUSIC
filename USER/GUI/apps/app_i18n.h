#ifndef __APP_I18N_H__
#define __APP_I18N_H__

/*
 * 中英文菜单翻译（APP 层）：
 *   - app_i18n() 作为 LUMEN 文本层的翻译钩子（lm_gfx_set_translator），
 *     在 lm_text/lm_text_w 绘制/测量前把英文源串替换为中文；
 *   - 语言由设置项 S_LANGUAGE 控制：0 = English，1 = 中文。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void app_i18n_set_lang(int lang);          /* 0 = English, 1 = 中文 */
int  app_i18n_lang(void);

/* 查表翻译：当前为英文或无匹配项时原样返回 en */
const char *app_i18n(const char *en);

#ifdef __cplusplus
}
#endif

#endif /* __APP_I18N_H__ */
