/*
 * Font roles. Widgets refer to roles, not concrete fonts, so a product can
 * restyle (or drop Flash-heavy fonts) in one place.
 *
 * Roles are tuned for the 384x168 ST7305 monochrome panel.
 */
#ifndef LM_FONTS_H
#define LM_FONTS_H

#include "u8g2.h"

#ifndef LM_FONT_UI
#define LM_FONT_UI     u8g2_font_9x15_tr       /* body text, 15 px        */
#endif
#ifndef LM_FONT_TINY
#define LM_FONT_TINY   u8g2_font_6x10_tr       /* status / labels, 10 px  */
#endif
#ifndef LM_FONT_MID
#define LM_FONT_MID    u8g2_font_logisoso24_tr /* values, percentages     */
#endif
#ifndef LM_FONT_BIG
#define LM_FONT_BIG    u8g2_font_logisoso62_tn /* clock digits            */
#endif
#ifndef LM_FONT_LOGO
#define LM_FONT_LOGO   u8g2_font_logisoso46_tr /* wordmark                */
#endif

#endif
