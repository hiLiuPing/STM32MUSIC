#ifndef __FW_INFO_H__
#define __FW_INFO_H__

/*
 * 固件版本与构建（更新）时间。
 * 用于 设置 -> 关于 页面显示，以及开机日志。
 * 每次重新编译时 __DATE__ / __TIME__ 自动更新为本次构建时间。
 */
#define FW_VERSION_STR      "V1.0.0"
#define FW_BUILD_DATE_STR   __DATE__
#define FW_BUILD_TIME_STR   __TIME__

#endif /* __FW_INFO_H__ */
