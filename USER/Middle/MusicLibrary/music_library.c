#include "music_library.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "fatfs.h"
#include "log.h"

#define ML_SCAN_MAX_DEPTH   6U
#define ML_PATH_MAX         256U

static MusicLibraryInfo_t s_info;
static bool s_inited = false;

/* 重建期间的写文件句柄与上下文 */
static FIL s_w_lib;
static FIL s_w_fold;
static FIL s_w_paths;
static bool s_w_lib_open = false;
static bool s_w_fold_open = false;
static bool s_w_paths_open = false;
static uint32_t s_rebuild_gen = 1U;
static uint32_t s_song_count = 0U;
static uint32_t s_folder_count = 0U;
static uint32_t s_path_len = 0U;
static uint32_t s_scan_depth = 0U;
static char s_scan_path[ML_SCAN_MAX_DEPTH + 2U][ML_PATH_MAX] __attribute__((section(".ccmram")));
static char s_read_buf[64];

/* FatFs FIL/DIR/FILINFO 体积较大（FIL 约 550B，FILINFO 约 280B），且递归扫描时
 * 每层都要一份 DIR/FILINFO。这些对象仅在 StorageTask 中串行使用，改为静态存放，
 * 避免在任务栈上分配导致溢出。 */
static DIR s_scan_dirs[ML_SCAN_MAX_DEPTH] __attribute__((section(".ccmram")));
static FILINFO s_scan_fno;
static FIL s_db_file;

/* ================================================================ 基础工具 */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    uint8_t bit;

    for (i = 0; i < len; i++)
    {
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8U; bit++)
        {
            if ((crc & 1U) != 0U)
            {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

static void db_path(char *buf, size_t n, const char *name)
{
    snprintf(buf, n, "%s.music_db/%s", SDPath, name);
}

static void db_tmp_path(char *buf, size_t n, const char *name)
{
    snprintf(buf, n, "%s.music_db/%s.tmp", SDPath, name);
}

static bool is_mp3_name(const char *name)
{
    size_t len = strlen(name);
    const char *ext;

    if (len < 5U)
    {
        return false;
    }
    ext = name + len - 4U;
    return (tolower((unsigned char)ext[0]) == '.') &&
           (tolower((unsigned char)ext[1]) == 'm') &&
           (tolower((unsigned char)ext[2]) == 'p') &&
           (tolower((unsigned char)ext[3]) == '3');
}

static int write_raw(FIL *f, uint32_t offset, const void *data, uint32_t len)
{
    UINT bw = 0U;
    FRESULT fr;

    fr = f_lseek(f, (FSIZE_t)offset);
    if (fr != FR_OK)
    {
        return -1;
    }
    fr = f_write(f, data, (UINT)len, &bw);
    if (fr != FR_OK || bw != len)
    {
        return -1;
    }
    return 0;
}

/* ================================================================ 重建：写入 */
static uint32_t write_path_string(const char *path)
{
    uint32_t offset = s_path_len;
    uint32_t len = (uint32_t)strlen(path) + 1U;

    if (write_raw(&s_w_paths, (uint32_t)sizeof(MusicDbHeader_t) + offset, path, len) != 0)
    {
        return 0xFFFFFFFFUL;
    }
    s_path_len += len;
    return offset;
}

static int write_library_entry(uint32_t song_id, const MusicIndexEntry_t *e)
{
    return write_raw(&s_w_lib,
                     (uint32_t)sizeof(MusicDbHeader_t) + song_id * (uint32_t)sizeof(MusicIndexEntry_t),
                     e,
                     (uint32_t)sizeof(MusicIndexEntry_t));
}

static int write_folder_entry(uint32_t folder_id, const MusicFolderEntry_t *e)
{
    return write_raw(&s_w_fold,
                     (uint32_t)sizeof(MusicDbHeader_t) + folder_id * (uint32_t)sizeof(MusicFolderEntry_t),
                     e,
                     (uint32_t)sizeof(MusicFolderEntry_t));
}

static int scan_dir(uint16_t folder_id, uint16_t parent_id)
{
    DIR *dj = &s_scan_dirs[s_scan_depth];
    FILINFO *fno = &s_scan_fno;
    MusicFolderEntry_t fe;
    FRESULT fr;
    const char *dir = s_scan_path[s_scan_depth];

    memset(&fe, 0, sizeof(fe));
    fe.folder_id = folder_id;
    fe.parent_id = parent_id;
    fe.first_song_id = s_song_count;
    fe.song_count = 0U;
    fe.path_offset = write_path_string(dir);
    if (fe.path_offset == 0xFFFFFFFFUL)
    {
        return -1;
    }
    if (write_folder_entry(folder_id, &fe) != 0)
    {
        return -1;
    }

    fr = f_opendir(dj, dir);
    if (fr != FR_OK)
    {
        log_printf("[LIB] open dir failed fr=%d path=%s\r\n", (int)fr, dir);
        return 0;
    }

    for (;;)
    {
        fr = f_readdir(dj, fno);
        if (fr != FR_OK || fno->fname[0] == 0)
        {
            break;
        }
        if (strcmp(fno->fname, ".") == 0 || strcmp(fno->fname, "..") == 0)
        {
            continue;
        }

        if (s_scan_depth + 1U >= ML_SCAN_MAX_DEPTH)
        {
            continue;   /* 限制目录深度，避免栈/路径溢出 */
        }

        {
            char *child = s_scan_path[s_scan_depth + 1U];
            int n = snprintf(child, ML_PATH_MAX, "%s/%s", dir, fno->fname);
            if (n <= 0 || (uint32_t)n >= ML_PATH_MAX)
            {
                continue;
            }

            if ((fno->fattrib & AM_DIR) != 0U)
            {
                uint16_t fid;
                if (s_folder_count >= 0xFFFFU)
                {
                    continue;
                }
                fid = (uint16_t)s_folder_count;
                s_folder_count++;
                s_scan_depth++;
                if (scan_dir(fid, folder_id) != 0)
                {
                    log_printf("[LIB] scan subdir failed path=%s\r\n", child);
                }
                s_scan_depth--;
            }
            else if (is_mp3_name(fno->fname))
            {
                MusicIndexEntry_t ie;
                uint32_t poff = write_path_string(child);
                if (poff == 0xFFFFFFFFUL)
                {
                    log_printf("[LIB] write path entry failed songs=%lu\r\n",
                               (unsigned long)s_song_count);
                    break;
                }
                memset(&ie, 0, sizeof(ie));
                ie.path_offset = poff;
                ie.file_size = (uint32_t)fno->fsize;
                ie.folder_id = folder_id;
                ie.flags = MUSIC_FLAG_NONE;
                if (write_library_entry(s_song_count, &ie) != 0)
                {
                    log_printf("[LIB] write lib entry failed songs=%lu\r\n",
                               (unsigned long)s_song_count);
                    break;
                }
                s_song_count++;
                s_info.rebuild_scanned = s_song_count;
            }
        }
    }

    (void)f_closedir(dj);

    /* 回填该文件夹的歌曲数量 */
    fe.song_count = s_song_count - fe.first_song_id;
    if (write_folder_entry(folder_id, &fe) != 0)
    {
        log_printf("[LIB] backfill folder failed id=%u\r\n", (unsigned)folder_id);
        return -1;
    }
    return 0;
}

static int finalize_db_file(FIL *f, uint32_t magic, uint16_t record_size, uint32_t record_count)
{
    MusicDbHeader_t h;
    uint8_t buf[128];
    FSIZE_t size;
    uint32_t data_len;
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t remaining;
    UINT br = 0U;
    UINT bw = 0U;
    FRESULT fr;

    size = f_size(f);
    if (size < (FSIZE_t)sizeof(MusicDbHeader_t))
    {
        return -1;
    }
    data_len = (uint32_t)(size - (FSIZE_t)sizeof(MusicDbHeader_t));
    if (data_len > 0U)
    {
        fr = f_lseek(f, (FSIZE_t)sizeof(MusicDbHeader_t));
        if (fr != FR_OK)
        {
            return -1;
        }
        remaining = data_len;
        while (remaining > 0U)
        {
            UINT want = (remaining > sizeof(buf)) ? (UINT)sizeof(buf) : (UINT)remaining;
            fr = f_read(f, buf, want, &br);
            if (fr != FR_OK || br == 0U)
            {
                return -1;
            }
            crc = crc32_update(crc, buf, (uint32_t)br);
            remaining -= (uint32_t)br;
        }
    }

    memset(&h, 0, sizeof(h));
    h.magic = magic;
    h.version = (uint16_t)MUSIC_DB_VERSION;
    h.record_size = record_size;
    h.record_count = record_count;
    h.data_length = data_len;
    h.crc32 = ~crc;
    h.generation = s_rebuild_gen;

    if (write_raw(f, 0U, &h, (uint32_t)sizeof(h)) != 0)
    {
        return -1;
    }
    (void)bw;
    if (f_close(f) != FR_OK)
    {
        return -1;
    }
    return 0;
}

/* 校验索引文件：头合法 + 数据 CRC 匹配。返回 0 成功。 */
static int verify_db_file(const char *path, uint32_t magic, uint32_t *count_out)
{
    FIL *f = &s_db_file;
    MusicDbHeader_t h;
    uint8_t buf[128];
    UINT br = 0U;
    FRESULT fr;
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t remaining;
    FSIZE_t size;

    fr = f_open(f, path, FA_READ);
    if (fr != FR_OK)
    {
        return -1;
    }
    fr = f_read(f, &h, (UINT)sizeof(h), &br);
    if (fr != FR_OK || br != (UINT)sizeof(h) || h.magic != magic ||
        h.version != MUSIC_DB_VERSION)
    {
        (void)f_close(f);
        return -2;
    }
    size = f_size(f);
    if (size < (FSIZE_t)sizeof(h) ||
        (uint32_t)(size - (FSIZE_t)sizeof(h)) != h.data_length)
    {
        (void)f_close(f);
        return -3;
    }
    remaining = h.data_length;
    while (remaining > 0U)
    {
        UINT want = (remaining > sizeof(buf)) ? (UINT)sizeof(buf) : (UINT)remaining;
        fr = f_read(f, buf, want, &br);
        if (fr != FR_OK || br == 0U)
        {
            (void)f_close(f);
            return -4;
        }
        crc = crc32_update(crc, buf, (uint32_t)br);
        remaining -= (uint32_t)br;
    }
    (void)f_close(f);
    if (~crc != h.crc32)
    {
        return -5;
    }
    if (count_out != NULL)
    {
        *count_out = h.record_count;
    }
    return 0;
}

static int replace_file(const char *tmp, const char *final_path)
{
    FILINFO fno;
    FRESULT fr;

    if (f_stat(final_path, &fno) == FR_OK)
    {
        fr = f_unlink(final_path);
        if (fr != FR_OK)
        {
            return -1;
        }
    }
    return (f_rename(tmp, final_path) == FR_OK) ? 0 : -2;
}

/* ================================================================ 对外 API */
void MusicLibrary_Init(void)
{
    memset(&s_info, 0, sizeof(s_info));
    s_inited = true;
}

static int read_and_check_header(const char *path, uint32_t magic, MusicDbHeader_t *h)
{
    FIL *f = &s_db_file;
    UINT br = 0U;
    FRESULT fr;

    fr = f_open(f, path, FA_READ);
    if (fr != FR_OK)
    {
        return -1;
    }
    fr = f_read(f, h, (UINT)sizeof(*h), &br);
    (void)f_close(f);
    if (fr != FR_OK || br != (UINT)sizeof(*h))
    {
        return -1;
    }
    if (h->magic != magic || h->version != MUSIC_DB_VERSION)
    {
        return -2;
    }
    if (magic == MUSIC_DB_MAGIC_LIBRARY &&
        h->record_size != (uint16_t)sizeof(MusicIndexEntry_t))
    {
        return -3;
    }
    if (magic == MUSIC_DB_MAGIC_FOLDER &&
        h->record_size != (uint16_t)sizeof(MusicFolderEntry_t))
    {
        return -3;
    }
    return 0;
}

int MusicLibrary_LoadInfo(void)
{
    char path[64];
    MusicDbHeader_t hl;
    MusicDbHeader_t hf;
    MusicDbHeader_t hp;
    int rc;

    if (!s_inited)
    {
        MusicLibrary_Init();
    }

    memset(&s_info, 0, sizeof(s_info));

    db_path(path, sizeof(path), "library.idx");
    rc = read_and_check_header(path, MUSIC_DB_MAGIC_LIBRARY, &hl);
    if (rc != 0)
    {
        return rc;
    }
    db_path(path, sizeof(path), "folders.idx");
    rc = read_and_check_header(path, MUSIC_DB_MAGIC_FOLDER, &hf);
    if (rc != 0)
    {
        return rc;
    }
    db_path(path, sizeof(path), "paths.dat");
    rc = read_and_check_header(path, MUSIC_DB_MAGIC_PATHS, &hp);
    if (rc != 0)
    {
        return rc;
    }
    if (hl.generation != hf.generation || hl.generation != hp.generation)
    {
        return -4;
    }
    if (hl.record_count > 0xFFFFUL)
    {
        return -5;
    }

    s_info.valid = true;
    s_info.song_count = hl.record_count;
    s_info.folder_count = hf.record_count;
    s_info.generation = hl.generation;
    s_info.rebuild_scanned = 0U;
    return 0;
}

const MusicLibraryInfo_t *MusicLibrary_GetInfo(void)
{
    return &s_info;
}

int MusicLibrary_GetSongMeta(uint32_t song_id, uint32_t *file_size, uint16_t *folder_id)
{
    char path[64];
    FIL *f = &s_db_file;
    MusicIndexEntry_t e;
    UINT br = 0U;
    FRESULT fr;

    if (!s_info.valid || song_id >= s_info.song_count)
    {
        return -1;
    }
    db_path(path, sizeof(path), "library.idx");
    fr = f_open(f, path, FA_READ);
    if (fr != FR_OK)
    {
        return -2;
    }
    fr = f_lseek(f, (FSIZE_t)(sizeof(MusicDbHeader_t) + song_id * (uint32_t)sizeof(MusicIndexEntry_t)));
    if (fr == FR_OK)
    {
        fr = f_read(f, &e, (UINT)sizeof(e), &br);
    }
    (void)f_close(f);
    if (fr != FR_OK || br != (UINT)sizeof(e))
    {
        return -3;
    }
    if (file_size != NULL)
    {
        *file_size = e.file_size;
    }
    if (folder_id != NULL)
    {
        *folder_id = e.folder_id;
    }
    return 0;
}

int MusicLibrary_GetSongPath(uint32_t song_id, char *path, uint16_t path_size)
{
    char dbp[64];
    FIL *f = &s_db_file;
    MusicIndexEntry_t e;
    UINT br = 0U;
    FRESULT fr;
    uint32_t out = 0U;
    uint32_t remain;

    if (path == NULL || path_size < 2U)
    {
        return -1;
    }
    if (!s_info.valid || song_id >= s_info.song_count)
    {
        return -1;
    }

    db_path(dbp, sizeof(dbp), "library.idx");
    fr = f_open(f, dbp, FA_READ);
    if (fr != FR_OK)
    {
        return -2;
    }
    fr = f_lseek(f, (FSIZE_t)(sizeof(MusicDbHeader_t) + song_id * (uint32_t)sizeof(MusicIndexEntry_t)));
    if (fr == FR_OK)
    {
        fr = f_read(f, &e, (UINT)sizeof(e), &br);
    }
    (void)f_close(f);
    if (fr != FR_OK || br != (UINT)sizeof(e))
    {
        return -3;
    }

    db_path(dbp, sizeof(dbp), "paths.dat");
    fr = f_open(f, dbp, FA_READ);
    if (fr != FR_OK)
    {
        return -4;
    }
    fr = f_lseek(f, (FSIZE_t)(sizeof(MusicDbHeader_t) + e.path_offset));
    if (fr != FR_OK)
    {
        (void)f_close(f);
        return -5;
    }

    remain = (uint32_t)path_size - 1U;
    while (out < remain)
    {
        UINT want = (UINT)((remain - out) > sizeof(s_read_buf) ? sizeof(s_read_buf) : (remain - out));
        UINT got = 0U;
        uint32_t i;
        fr = f_read(f, s_read_buf, want, &got);
        if (fr != FR_OK || got == 0U)
        {
            break;
        }
        for (i = 0U; i < got; i++)
        {
            char c = s_read_buf[i];
            path[out++] = c;
            if (c == '\0')
            {
                (void)f_close(f);
                return 0;
            }
        }
    }
    (void)f_close(f);
    path[out] = '\0';
    return (out > 0U) ? 0 : -6;
}

int MusicLibrary_Rebuild(void)
{
    char dir_music[32];
    char dir_db[32];
    char p_lib[64];
    char p_fold[64];
    char p_paths[64];
    char p_lib_tmp[64];
    char p_fold_tmp[64];
    char p_paths_tmp[64];
    FRESULT fr;
    int rc = -1;
    uint32_t crc_check = 0U;

    if (!s_inited)
    {
        MusicLibrary_Init();
    }

    snprintf(dir_music, sizeof(dir_music), "%sMusic", SDPath);
    snprintf(dir_db, sizeof(dir_db), "%s.music_db", SDPath);
    db_path(p_lib, sizeof(p_lib), "library.idx");
    db_path(p_fold, sizeof(p_fold), "folders.idx");
    db_path(p_paths, sizeof(p_paths), "paths.dat");
    db_tmp_path(p_lib_tmp, sizeof(p_lib_tmp), "library.idx");
    db_tmp_path(p_fold_tmp, sizeof(p_fold_tmp), "folders.idx");
    db_tmp_path(p_paths_tmp, sizeof(p_paths_tmp), "paths.dat");

    fr = f_mkdir(dir_music);
    if (fr != FR_OK && fr != FR_EXIST)
    {
        log_printf("[LIB] mkdir failed fr=%d path=%s\r\n", (int)fr, dir_music);
    }
    fr = f_mkdir(dir_db);
    if (fr != FR_OK && fr != FR_EXIST)
    {
        log_printf("[LIB] mkdir failed fr=%d path=%s\r\n", (int)fr, dir_db);
    }

    s_rebuild_gen = (s_info.generation != 0U) ? (s_info.generation + 1U) : 1U;
    s_song_count = 0U;
    s_folder_count = 0U;
    s_path_len = 0U;
    s_scan_depth = 0U;
    s_info.rebuild_scanned = 0U;

    fr = f_open(&s_w_lib, p_lib_tmp, FA_CREATE_ALWAYS | FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        log_printf("[LIB] open tmp failed fr=%d path=%s\r\n", (int)fr, p_lib_tmp);
        rc = -10;
        goto cleanup;
    }
    s_w_lib_open = true;
    fr = f_open(&s_w_fold, p_fold_tmp, FA_CREATE_ALWAYS | FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        log_printf("[LIB] open tmp failed fr=%d path=%s\r\n", (int)fr, p_fold_tmp);
        rc = -10;
        goto cleanup;
    }
    s_w_fold_open = true;
    fr = f_open(&s_w_paths, p_paths_tmp, FA_CREATE_ALWAYS | FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        log_printf("[LIB] open tmp failed fr=%d path=%s\r\n", (int)fr, p_paths_tmp);
        rc = -10;
        goto cleanup;
    }
    s_w_paths_open = true;

    snprintf(s_scan_path[0], ML_PATH_MAX, "%s", dir_music);
    if (scan_dir((uint16_t)MUSIC_FOLDER_ROOT_ID, (uint16_t)MUSIC_FOLDER_NO_PARENT) != 0)
    {
        log_printf("[LIB] scan root failed songs=%lu folders=%lu\r\n",
                   (unsigned long)s_song_count, (unsigned long)s_folder_count);
        rc = -20;
        goto cleanup;
    }
    log_printf("[LIB] scan done songs=%lu folders=%lu paths=%lu\r\n",
               (unsigned long)s_song_count, (unsigned long)s_folder_count,
               (unsigned long)s_path_len);

    if (finalize_db_file(&s_w_lib, MUSIC_DB_MAGIC_LIBRARY,
                         (uint16_t)sizeof(MusicIndexEntry_t), s_song_count) != 0)
    {
        rc = -21;
        goto cleanup;
    }
    s_w_lib_open = false;
    if (finalize_db_file(&s_w_fold, MUSIC_DB_MAGIC_FOLDER,
                         (uint16_t)sizeof(MusicFolderEntry_t), s_folder_count) != 0)
    {
        rc = -22;
        goto cleanup;
    }
    s_w_fold_open = false;
    if (finalize_db_file(&s_w_paths, MUSIC_DB_MAGIC_PATHS,
                         1U, s_path_len) != 0)
    {
        rc = -23;
        goto cleanup;
    }
    s_w_paths_open = false;

    /* 替换前重新校验临时文件完整性（头 + CRC） */
    {
        int v1 = verify_db_file(p_lib_tmp, MUSIC_DB_MAGIC_LIBRARY, &crc_check);
        int v2 = verify_db_file(p_fold_tmp, MUSIC_DB_MAGIC_FOLDER, NULL);
        int v3 = verify_db_file(p_paths_tmp, MUSIC_DB_MAGIC_PATHS, NULL);
        if (v1 != 0 || crc_check != s_song_count || v2 != 0 || v3 != 0)
        {
            log_printf("[LIB] verify failed v1=%d cnt=%lu/%lu v2=%d v3=%d\r\n",
                       v1, (unsigned long)crc_check, (unsigned long)s_song_count, v2, v3);
            rc = -24;
            goto cleanup;
        }
    }

    {
        int r1 = replace_file(p_lib_tmp, p_lib);
        int r2 = (r1 == 0) ? replace_file(p_fold_tmp, p_fold) : 0;
        int r3 = (r1 == 0 && r2 == 0) ? replace_file(p_paths_tmp, p_paths) : 0;
        if (r1 != 0 || r2 != 0 || r3 != 0)
        {
            log_printf("[LIB] replace failed r1=%d r2=%d r3=%d\r\n", r1, r2, r3);
            rc = (r1 != 0) ? -25 : ((r2 != 0) ? -26 : -27);
            goto cleanup;
        }
    }

    s_info.valid = true;
    s_info.song_count = s_song_count;
    s_info.folder_count = s_folder_count;
    s_info.generation = s_rebuild_gen;
    s_info.rebuild_scanned = s_song_count;
    log_printf("[LIB] rebuild ok songs=%lu folders=%lu gen=%lu\r\n",
               (unsigned long)s_song_count, (unsigned long)s_folder_count,
               (unsigned long)s_rebuild_gen);
    return 0;

cleanup:
    if (s_w_lib_open)
    {
        (void)f_close(&s_w_lib);
        s_w_lib_open = false;
    }
    if (s_w_fold_open)
    {
        (void)f_close(&s_w_fold);
        s_w_fold_open = false;
    }
    if (s_w_paths_open)
    {
        (void)f_close(&s_w_paths);
        s_w_paths_open = false;
    }
    (void)f_unlink(p_lib_tmp);
    (void)f_unlink(p_fold_tmp);
    (void)f_unlink(p_paths_tmp);
    log_printf("[LIB] rebuild failed rc=%d\r\n", rc);
    return rc;
}
