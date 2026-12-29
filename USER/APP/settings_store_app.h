#ifndef __SETTINGS_STORE_APP_H__
#define __SETTINGS_STORE_APP_H__

/*
 * 应用配置掉电保存（内部 Flash Sector 7，日志式追加槽位）：
 *   - 每个槽位固定 112 字节：16B 头（magic/version/count/seq/crc32）+ 24 个 int32 值；
 *   - 顺序追加写入，掉电中断只会损坏当前槽位，扫描时跳过并按 CRC 忽略；
 *   - 扇区写满后先擦除再从头写（上一次有效记录已在 RAM 缓存中，但在擦除瞬间无备份，
 *     仅每 ~1170 次配置变更发生一次）；
 *   - Save 前与最近一次已保存值比较，相同则不写 Flash（避免无谓擦写）。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SETTINGS_STORE_MAX_VALUES   24

/* 读取最新有效记录到 vals[0..n-1]（最多 n 个）。
 * 返回 1 已加载，0 尚无有效记录（保持默认值），-1 参数非法。 */
int SettingsStore_Load(int32_t *vals, int n);

/* 与已保存值比较，有差异才追加写入一条新记录（必要时先擦除扇区）。
 * 返回 1 已写入，0 无差异未写，<0 失败。 */
int SettingsStore_Save(const int32_t *vals, int n);

#ifdef __cplusplus
}
#endif

#endif /* __SETTINGS_STORE_APP_H__ */
