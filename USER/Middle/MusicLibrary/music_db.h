#ifndef __MUSIC_DB_H__
#define __MUSIC_DB_H__

/*
 * .music_db 索引文件格式定义（小端）。
 * 存放于 SD 根目录 .music_db/ 下：
 *   library.idx  : 音乐索引（MusicIndexEntry_t 数组）
 *   folders.idx  : 文件夹索引（MusicFolderEntry_t 数组）
 *   paths.dat    : 路径字符串数据区（以 '\0' 结尾的完整路径）
 * 每个文件均有 28 字节头（MusicDbHeader_t），记录 Magic/版本/记录数/数据长度/CRC/Generation。
 * 所有 path_offset 相对于文件头之后的数据区起始位置。
 */

#include <stdint.h>

#define MUSIC_DB_MAGIC_LIBRARY   0x4C49424Du  /* "MIBL" */
#define MUSIC_DB_MAGIC_FOLDER    0x4C444F46u  /* "FODL" */
#define MUSIC_DB_MAGIC_PATHS     0x53485450u  /* "PTHS" */
#define MUSIC_DB_VERSION         1U

typedef struct
{
    uint32_t magic;
    uint16_t version;
    uint16_t record_size;
    uint32_t record_count;
    uint32_t data_length;
    uint32_t crc32;
    uint32_t generation;
    uint32_t reserved;
} MusicDbHeader_t;

/* 单曲索引项（12 字节） */
typedef struct
{
    uint32_t path_offset;   /* paths.dat 数据区偏移 */
    uint32_t file_size;     /* 文件字节数，用于估算时长 */
    uint16_t folder_id;
    uint16_t flags;         /* bit0: 预留 */
} MusicIndexEntry_t;

#define MUSIC_FLAG_NONE          0x0000U

/* 文件夹索引项（16 字节） */
typedef struct
{
    uint16_t folder_id;
    uint16_t parent_id;     /* 根文件夹(/Music) 为 0xFFFF */
    uint32_t first_song_id;
    uint32_t song_count;
    uint32_t path_offset;   /* 文件夹路径在 paths.dat 中的偏移 */
} MusicFolderEntry_t;

#define MUSIC_FOLDER_ROOT_ID     0U
#define MUSIC_FOLDER_NO_PARENT   0xFFFFU

#endif /* __MUSIC_DB_H__ */
