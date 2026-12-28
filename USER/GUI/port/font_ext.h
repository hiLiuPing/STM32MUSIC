#ifndef __FONT_EXT_H__
#define __FONT_EXT_H__

/*
 * 外置中文点阵字形提供者（LUMEN 移植层）：
 *   - 安装 lm_text_ext_t 回调，为非 ASCII 码点提供宽度与 1bpp 位图绘制；
 *   - 字形按需经 font_req_queue 向 StorageTask 异步请求（SD 卡 font 目录），
 *     响应经 font_resp_queue 回传后在 FontExt_Poll 中填入本地缓存；
 *   - 缓存未命中时先用占位宽度排版、跳过绘制，字形到达后的下一帧自动补画。
 * 所有接口只在 UI 任务上下文调用。
 */

#ifdef __cplusplus
extern "C" {
#endif

/* 安装外置字形回调（由 app_init_hooks 在 LUMEN 初始化后调用） */
void FontExt_Init(void);

/* 消费字库响应队列（由 UI 任务每帧调用，Lumen_Tick 内） */
void FontExt_Poll(void);

#ifdef __cplusplus
}
#endif

#endif /* __FONT_EXT_H__ */
