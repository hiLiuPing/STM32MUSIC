# 项目设计规范入口

修改本工程（STM32MUSIC）前，必须先阅读并严格遵守根目录 `AGENT.md`。

核心约定摘要：
- 用户代码统一放在 `USER/`，按层放置：`BSP/`（板级驱动）、`APP/`（业务服务）、`TASK/`（FreeRTOS 任务）、`GUI/`（`apps/` 页面 + `port/` 移植层）、`Middle/`（通用中间件）。
- 任务之间传递命令/事件必须使用 FreeRTOS 消息队列；句柄集中在 `USER/TASK/user_TasksInit.c/.h` 管理；耗时操作不得放在 ISR/UI 中。
- `USER/Middle/LUMEN/` 只保留纯内核（core/widget/fonts/third_party）；项目页面和移植层在 `USER/GUI/`。
- `USB_DEVICE/`、`FATFS/` 等 CubeMX 生成目录不要移动；生成文件只改 `USER CODE` 区，自定义覆盖放 `USER/Middle/`。
- 新增/移动源文件或 include 目录要同步更新 `.eide/eide.yml` 与 `build/STM32MUSIC/builder.params`，并全量编译验证。
