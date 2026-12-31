/* 中英文菜单翻译表：英文源串 -> 简体中文 UTF-8 字面量（仅中文模式生效）。 */
#include "app_i18n.h"

#include <stddef.h>
#include <string.h>

typedef struct
{
    const char *en;
    const char *zh;
} i18n_pair_t;

static int s_lang = 0;

/* 所有界面可见英文源串（与源码字面量严格一致，区分大小写） */
static const i18n_pair_t s_zh[] = {
    /* ---- 通用 ---- */
    { "Cancel",                         "取消" },
    { "OFF",                            "关" },
    { "Power off",                      "关机" },

    /* ---- 主页 / 应用名 ---- */
    { "Music",                          "音乐" },
    { "Files",                          "文件" },
    { "Settings",                       "设置" },

    /* ---- 设置页 ---- */
    { "Time",                           "时间" },
    { "Timer off",                      "定时关机" },
    { "Auto sleep",                     "自动息屏" },
    { "BT auto off",                    "蓝牙定时关闭" },
    { "Language",                       "语言" },
    { "USB storage",                    "U盘模式" },
    { "Display",                        "显示" },
    { "About",                          "关于" },
    { "Invert",                         "反色" },
    { "Motion",                         "动效" },
    { "Normal",                         "正常" },
    { "Slow",                           "慢" },
    { "Fast",                           "快" },
    { "Power off device?",              "确定要关机吗？" },
    { "Powering off",                   "正在关机" },
    { "Index rebuilding",               "索引重建中" },
    { "Storage busy",                   "存储忙" },
    { "USB storage failed",             "U盘模式开启失败" },
    { "USB storage on",                 "U盘模式已开启" },
    { "USB storage off",                "U盘模式已关闭" },

    /* ---- 时间设置页 ---- */
    { "Set Time",                       "设置时间" },
    { "Year",                           "年" },
    { "Month",                          "月" },
    { "Day",                            "日" },
    { "Hour",                           "时" },
    { "Minute",                         "分" },
    { "Second",                         "秒" },
    { "EDIT",                           "编辑" },
    { "SELECT",                         "选择" },
    { "PREV/NEXT CHANGE   OK DONE",     "左右键调整  OK 完成" },
    { "PREV/NEXT SELECT  OK EDIT  BACK SAVE", "左右选择  OK 编辑  BACK 保存" },
    { "Time saved",                     "时间已保存" },
    { "Time set failed",                "时间设置失败" },

    /* ---- 关于页 ---- */
    { "HIFI MUSIC PLAYER",              "HIFI 音乐播放器" },
    { "Firmware",                       "固件" },
    { "Updated",                        "更新时间" },

    /* ---- 文件浏览 ---- */
    { "Delete folder",                  "删除文件夹" },
    { "Delete file",                    "删除文件" },
    { "Delete folder \"%.28s\"?",       "删除文件夹 \"%.28s\"？" },
    { "Delete file \"%.28s\"?",         "删除文件 \"%.28s\"？" },
    { "Delete",                         "删除" },
    { "Deleting",                       "正在删除" },
    { "Deleted",                        "已删除" },
    { "Folder not empty",               "文件夹非空" },
    { "Delete failed",                  "删除失败" },
    { "Cannot open",                    "无法打开" },
    { "Cannot go up",                   "无法返回上级" },
    { "Cannot read SD card",            "无法读取SD卡" },
    { "Empty folder",                   "空文件夹" },
    { "BACK to return",                 "按 BACK 返回" },
    { "OK:open/del  BACK:up",           "OK:打开/删除  BACK:上级" },

    /* ---- 索引/系统提示 ---- */
    { "Index rebuilt",                  "索引已更新" },
    { "Index failed",                   "索引失败" },

    /* ---- Music 页面 ---- */
    { "Bluetooth Audio",                "蓝牙音频" },
    { "Loading...",                     "加载中..." },
    { "BLUETOOTH INPUT",                "蓝牙输入" },
    { "PLAYBACK ERROR",                 "播放错误" },
    { "BUFFERING...",                   "缓冲中..." },
    { "NO TRACKS - REBUILD INDEX",      "无曲目 - 重建索引" },
    { "EXTERNAL INPUT",                 "外部输入" },
    { "Volume",                         "音量" },
    { "Volume +",                       "音量 +" },
    { "Volume -",                       "音量 -" },
    { "Play",                           "播放" },
    { "Pause",                          "暂停" },
    { "Previous",                       "上一曲" },
    { "Next",                           "下一曲" },

    /* ---- 系统状态弹窗（电源/充电/蓝牙/电池） ---- */
    { "Power connected",                "电源已接入" },
    { "Power removed",                  "电源已断开" },
    { "Charging",                       "正在充电" },
    { "Battery full",                   "电池已充满" },
    { "Low battery",                    "电量低" },
    { "Low battery, power off",         "电量过低，即将关机" },
    { "High temperature",               "温度过高" },
    { "Bluetooth connected",            "蓝牙已连接" },
    { "Bluetooth disconnected",         "蓝牙已断开" },
    { "Bluetooth off",                  "蓝牙已关闭" },

    /* ---- Music 设置面板 ---- */
    { "MUSIC SETTINGS",                 "音乐设置" },
    { "OK SELECT   BACK CLOSE",         "OK 选择   BACK 关闭" },
    { "Source",                         "音源" },
    { "MP3 Volume",                     "MP3 音量" },
    { "Play mode",                      "播放模式" },
    { "Play all",                       "全部播放" },
    { "Rebuild index",                  "重建索引" },
    { "ORDER",                          "顺序" },
    { "REPEAT 1",                       "单曲循环" },
    { "REPEAT ALL",                     "列表循环" },
    { "SHUFFLE",                        "随机" },
    { "Bluetooth input active",         "当前为蓝牙输入" },
    { "No music - rebuild index",       "无歌曲，请重建索引" },
    { "Playing all",                    "开始全部播放" },
    { "Rebuild busy",                   "重建任务忙" },
    { "Rebuilding index",               "正在重建索引" },
    { "Rebuild in progress",            "索引重建中" },
    { "Stop playback and scan SD?",     "停止播放并扫描SD卡？" },
    { "Rebuild",                        "重建" },
    { "Rebuilding",                     "正在重建" },
    { "Bluetooth input",                "蓝牙输入" },
    { "MP3 soft decode",                "MP3 软解" },

    /* ---- 均衡器 ---- */
    { "Equalizer",                      "均衡器" },
    { "Custom EQ",                      "自定义均衡" },
    { "Off",                            "关闭" },
    { "Rock",                           "摇滚" },
    { "Pop",                            "流行" },
    { "Jazz",                           "爵士" },
    { "Classical",                      "古典" },
    { "Electronic",                     "电子" },
    { "Hip-Hop",                        "说唱" },
    { "Vocal",                          "人声" },
    { "Metal",                          "金属" },
    { "Custom",                         "自定义" },
    { "OK CONFIRM  BACK RETURN",        "OK 确认  BACK 返回" },
    { "PREV/NEXT ADJUST  OK DONE",      "左右调整  OK 完成" },
    { "PREV/NEXT SELECT  OK EDIT  BACK RETURN", "左右选择  OK 编辑  BACK 返回" },

    /* ---- 开机 / 关机 ---- */
    { "HI-FI MUSIC PLAYER",             "高保真音乐播放器" },
    { "POWER OFF",                      "关机" },
    { "CANCELING",                      "已取消" },
    { "POWERING OFF",                   "正在关机" },
    { "HOLD TO SHUT DOWN",              "长按关机" },
};

void app_i18n_set_lang(int lang)
{
    s_lang = (lang != 0) ? 1 : 0;
}

int app_i18n_lang(void)
{
    return s_lang;
}

const char *app_i18n(const char *en)
{
    size_t i;

    if ((s_lang == 0) || (en == NULL) || (en[0] == '\0'))
    {
        return en;
    }
    for (i = 0U; i < (sizeof(s_zh) / sizeof(s_zh[0])); i++)
    {
        if ((s_zh[i].en[0] == en[0]) && (strcmp(s_zh[i].en, en) == 0))
        {
            return s_zh[i].zh;
        }
    }
    return en;
}
