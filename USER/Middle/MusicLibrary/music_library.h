#ifndef __MUSIC_LIBRARY_H__
#define __MUSIC_LIBRARY_H__

/*
 * 音乐库模块（Middle 层）：索引读取与重建。
 * 约束：
 *  - 本模块内部直接调用 FatFs，必须在 StorageTask 上下文中调用（由 StorageTask 独占）；
 *  - 不提供 UI 接口，UI/业务通过 StorageTask 消息访问；
 *  - 重建索引扫描 SD:/Music 下所有 .mp3（递归），写入临时文件，校验后替换正式索引。
 */

#include <stdint.h>
#include <stdbool.h>

#include "music_db.h"

typedef struct
{
    bool valid;
    uint32_t song_count;
    uint32_t folder_count;
    uint32_t generation;
    uint32_t rebuild_scanned;   /* 重建时已扫描到的曲目数，供进度显示 */
} MusicLibraryInfo_t;

void MusicLibrary_Init(void);

/* 读取 .music_db 索引头并校验。返回 0 成功（valid=true），负值表示缺失/损坏。 */
int MusicLibrary_LoadInfo(void);

const MusicLibraryInfo_t *MusicLibrary_GetInfo(void);

/* 读取单曲元数据/完整路径。返回 0 成功。 */
int MusicLibrary_GetSongMeta(uint32_t song_id, uint32_t *file_size, uint16_t *folder_id);
int MusicLibrary_GetSongPath(uint32_t song_id, char *path, uint16_t path_size);

/* 重建索引（耗时操作，只在 StorageTask 中调用）。返回 0 成功。 */
int MusicLibrary_Rebuild(void);

#endif /* __MUSIC_LIBRARY_H__ */
