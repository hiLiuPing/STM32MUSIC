#ifndef __SETTINGS_STORE_APP_H__
#define __SETTINGS_STORE_APP_H__

/*
 * 应用配置掉电保存（内部 Flash Sector 1 的 APP 区，日志式追加槽位）：
 *   - Sector 1 与 Bootloader 共用：前 1KB 为 Bootloader 固件描述符槽位，APP 配置从偏移 0x400 开始；
 *   - 每个槽位固定 112 字节：16B 头（magic/version/count/seq/crc32）+ 24 个 int32 值；
 *   - 顺序追加写入，掉电中断只会损坏当前槽位，扫描时跳过并按 CRC 忽略；
 *   - 扇区写满后先擦除再从头写（擦除前备份并回写 Bootloader 描述符区）；
 *     运行期槽满时延迟到关机保存（避免擦除阻塞播放/界面）；
 *   - Save 前与最近一次已保存值比较，相同则不写 Flash（避免无谓擦写）。
 *
 * 延迟保存流程：
 *   app_setting_changed() -> SettingsStore_RequestSave() 记录最新配置并设 3s 截止时间；
 *   AppDataTask 周期调用 SettingsStore_Service()，到期后写 Flash（不阻塞 UI 任务）。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SETTINGS_STORE_MAX_VALUES       24
#define SETTINGS_STORE_SAVE_DELAY_MS    3000U

/* 读取最新有效记录到 vals[0..n-1]（最多 n 个）。
 * 返回 1 已加载，0 尚无有效记录（保持默认值），-1 参数非法。 */
int SettingsStore_Load(int32_t *vals, int n);

/* 与已保存值比较，有差异才追加写入一条新记录（槽满时允许擦除扇区，仅关机等安全时机调用）。
 * 返回 1 已写入，0 无差异未写，<0 失败。 */
int SettingsStore_Save(const int32_t *vals, int n);

/* 尝试保存：槽满时不擦除扇区，返回 -6 表示需延后到关机再保存。
 * 返回 1 已写入，0 无差异未写，-5 忙，-6 槽满延后，其它 <0 失败。 */
int SettingsStore_TrySave(const int32_t *vals, int n);

/* 设置变更后登记延迟保存（可在 UI 任务调用，只拷贝到 RAM 并设截止时间，不写 Flash）。 */
void SettingsStore_RequestSave(const int32_t *vals, int n);

/* 周期调用（AppDataTask）：存在待保存配置且到达截止时间时写 Flash。 */
void SettingsStore_Service(void);

#ifdef __cplusplus
}
#endif

#endif /* __SETTINGS_STORE_APP_H__ */
