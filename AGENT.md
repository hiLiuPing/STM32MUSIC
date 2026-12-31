# AGENT.md — STM32MUSIC 项目设计与开发规范

> 本文件是本工程的最高开发约定。修改代码前必须先阅读并遵守；若用户需求与本规范冲突，先说明并征得确认后再偏离。

## 1. 项目概况

- MCU：STM32F407VET6（Cortex-M4F，128 KB RAM / 512 KB Flash）
- 工程生成：STM32CubeMX（STM32Cube FW_F4 V1.28.3），工程文件 `STM32MUSIC.ioc`
- 构建：EIDE + ARM Compiler 6（AC6，C99），配置在 `.eide/eide.yml` 与 `build/STM32MUSIC/builder.params`
- RTOS：FreeRTOS（`heap_4`，任务/队列集中管理）
- 显示：ST7305 2.9 寸单色反射屏，分辨率 384×168，SPI1 刷屏
- 存储：SD NAND（SDIO）+ FatFs（R0.12c），支持 USB MSC U 盘模式
- UI：LUMEN 界面框架（纯内核）+ 项目页面/移植层
- 构建命令（全量验证）：

```bash
"C:/Users/Administrator/.vscode/extensions/cl.eide-3.27.2/res/tools/win32/unify_builder/unify_builder.exe" \
  -p "D:/STM32/F407/STM32MUSIC/build/STM32MUSIC/builder.params" --rebuild --no-color
```

## 2. 目录结构与文件放置

用户代码统一放在 `USER/` 下，按层次分目录，禁止把业务文件散落到根目录或 CubeMX 生成目录。

```text
USER/
├─ BSP/        # 板级驱动/硬件抽象层（外设、寄存器、存储、显示驱动等）
├─ APP/        # 应用服务/业务逻辑层
├─ TASK/       # FreeRTOS 任务层（任务入口、任务编排、消息队列）
├─ GUI/        # 项目 UI 层
│   ├─ apps/   # LUMEN 页面（app_xxx.c / apps.h）
│   └─ port/   # UI 移植层（屏幕刷屏、按键采样、RTC、设置存取）
└─ Middle/     # 通用中间件/第三方库（FreeRTOS、FatFs 配置、USB MSC、LUMEN 内核、CMSIS-DSP 等）
```

### 各层职责

| 层 | 目录 | 职责 | 禁止事项 |
|---|---|---|---|
| BSP | `USER/BSP/` | 封装 MCU 外设与板级器件：GPIO、I2C 寄存器读写、SD NAND 块读写、ST7305 刷屏、LED、按键扫描、日志等 | 不写业务状态机；不调用 APP/TASK/GUI；不创建任务；不操作 UI |
| APP | `USER/APP/` | 业务服务：初始化、命令处理、状态查询、数据组织；封装对 BSP/中间件的调用 | 不创建页面；不直接刷屏；不直接操作寄存器（应调 BSP）；不阻塞式 `vTaskDelay` 长时间占用（除自测/初始化） |
| TASK | `USER/TASK/` | FreeRTOS 任务入口与调度：从队列收命令/事件，调用 APP 执行；周期性任务按节拍运行 | 任务私有逻辑不暴露给其他任务直接调用；跨任务不共享可变全局状态（走队列/受保护接口） |
| GUI | `USER/GUI/` | `apps/` 放页面；`port/` 放 LUMEN 硬件移植层 | 页面回调不做耗时/阻塞操作；不直接访问 BSP 寄存器；不把项目逻辑放进 LUMEN 内核目录 |
| Middle | `USER/Middle/` | 通用可复用组件/第三方库；`LUMEN` 只保留框架内核 | 不在中间件里写项目业务页面；不把项目 UI 页面放回 `USER/Middle/LUMEN/` |

### 分层依赖方向

```text
GUI ──► APP ──► BSP / 中间件(FatFs、USB、FreeRTOS)
TASK ─► APP ──► BSP / 中间件
TASK ──► (FreeRTOS 队列/信号量/延时)
```

- 允许：`GUI/port` 直接调用 `BSP` 显示驱动和 FreeRTOS 节拍（移植层职责）；`TASK` 调用 `APP` 与 BSP 初始化接口。
- 禁止：BSP 反向依赖 APP/GUI/TASK；APP 直接操作 LUMEN 页面；GUI 页面直接写寄存器或直接做 SD/Flash 耗时操作。

### CubeMX 生成目录

以下目录由 CubeMX 生成，**不要移动、不要整体改写**：

- `Core/`、`Drivers/`、`Middlewares/`、`FATFS/`、`USB_DEVICE/`

修改生成文件时只能写在 `/* USER CODE BEGIN ... */` 与 `/* USER CODE END ... */` 之间；重新生成时用户区会保留。需要覆盖 CubeMX 默认配置且防覆盖的文件，使用 `USER/Middle/` 下的副本并在 include 顺序中优先，例如：

- `USER/Middle/USB_MSC/`：改造版异步 MSC 类库（替换 `Middlewares/ST/.../Class/MSC/`）
- `USER/Middle/FatFs/ffconf.h`：项目 FatFs 配置（包含路径排在 `FATFS/Target` 之前）

## 3. 文件与命名规范

- 文件/目录使用小写蛇形命名（历史保留的 `user_XxxTask` 风格沿用）。
  - BSP 驱动：`<模块名>.c/.h`，如 `key.c/.h`、`st7305_2p9_bw.c/.h`、`sd_nand.c/.h`；传感器寄存器表用 `<sensor>_reg.c/.h`。
  - APP 服务：`<模块>_app.c/.h`，如 `led_app.c/.h`、`usb_msc_app.c/.h`、`sd_nand_app.c/.h`。
  - TASK：`user_<Name>Task.c/.h`，任务入口函数签名为 `void <Name>Task(void *argument)`。
  - GUI 页面：`USER/GUI/apps/app_<页面>.c`，公共声明集中在 `apps.h`；移植层为 `USER/GUI/port/lumen_port.c/.h`。
- 头文件必须使用保护宏（沿用 `__XXX_H__` 风格），需要给 C++ 使用的头文件加 `extern "C"` 保护（参考 `USER/APP/*.h`）。
- 头文件中只放类型、宏和对外接口声明；内部状态/辅助函数在 `.c` 中声明为 `static`。
- 新文件必须放在对应层目录内；不允许为了省事把 `.c` 放到根目录或别的层。
- 新增/移动源文件或 include 目录时，必须同步更新：
  1. `.eide/eide.yml`（对应分组与 `incList`）
  2. `build/STM32MUSIC/builder.params`（`sourceList` 与 `incDirs`）
  3. 编译验证（`--rebuild`）

## 4. 任务与消息队列规范（重点）

**任务之间传递命令/事件统一使用 FreeRTOS 消息队列，禁止直接调用另一个任务的函数或直接共享可变全局变量。**

### 4.1 句柄集中管理

- 所有任务句柄、队列句柄在 `USER/TASK/user_TasksInit.c` 中集中定义。
- 在 `USER/TASK/user_TasksInit.h` 中用 `extern` 声明，供其他任务/APP 引用。
- 在 `User_Tasks_Init()` 中按顺序“先创建队列，再创建任务”，并检查返回值，失败调用 `Error_Handler()`。
- 队列命名：
  - 命令队列：`xxx_cmd_queue`
  - 事件队列：`xxx_evt_queue`
  - 历史队列保留原名：`Key_Power_queue`、`LED_cmd_queue`（新代码不要复制这种无后缀风格）

### 4.2 消息类型

- 队列消息必须是**定长 POD 结构体/枚举**，在发送方可见的头文件中定义，如：
  - `key_event_t`（`USER/BSP/key.h`）
  - `LED_EVT_t`（`USER/APP/led_app.h`）
  - `MusicCtrlCmd`（`USER/APP/music_app.h`）
- 消息内禁止保存指向任务栈或临时缓冲区的指针；如需传较大数据，使用静态/全局缓冲 + 队列传索引/描述符，或在明确生命周期和同步机制后传递。
- 消息结构体新增字段时，需检查所有发送方和接收方（含 `sizeof` 创建队列处）。

### 4.3 发送与接收规则

- 生产者只负责构造消息并 `xQueueSend`，不等待业务完成：
  - 普通任务/UI 上下文：使用 `xQueueSend(queue, &msg, 0)` 非阻塞发送；队列满时按业务决定丢弃策略：
    - 控制类命令（灯光、音乐控制）：允许“丢最旧一条再发最新一条”，保证最新命令生效（参考 `KeyManllegeTask` 中 `KeyMgr_SendLedEvent`、`music_send_cmd`）。
    - 状态/事件类：可丢弃新消息并做限频日志，避免刷屏。
  - 中断上下文：必须使用 `xQueueSendFromISR` / `xQueueSendToFrontFromISR`，正确处理 `pxHigherPriorityTaskWoken`，必要时 `portYIELD_FROM_ISR()`；中断中禁止阻塞和调用耗时接口。
- 消费者在任务上下文处理：
  - 纯命令任务：`xQueueReceive(queue, &msg, portMAX_DELAY)` 阻塞等待，收到后调用对应 APP 执行。
  - 周期刷新任务：使用 `xTaskDelayUntil` 固定节拍，队列用 `xQueueReceive(..., 0)` 非阻塞轮询。
- 任务启动时，非初始化任务必须先调用 `User_Tasks_WaitForHardwareReady()`，等 `HardwareInitTask` 置位 `g_system_hw_ready` 后再访问外设。
- ISR、UI 页面、按键任务中禁止直接执行：SD NAND/FatFs 读写、USB 枚举/软断开、Flash/EEPROM 写、长 `HAL_Delay`、音频切换等耗时操作；必须封装成命令发往对应任务/服务任务执行。
- APP 中对外提供**立即返回**的查询/配置接口可以直接调用；任何可能阻塞的操作应提供队列命令入口或在专属任务中执行。

### 4.4 并发与互斥

- `taskENTER_CRITICAL()` 只用于极短的标志/指针交换，禁止包住阻塞调用、内存拷贝大块数据或外设等待。
- 多任务访问 FatFs/SD NAND 时，必须使用 `USER/BSP/fatfs_sync.h` 的 `FatFs_Lock()/FatFs_Unlock()`；USB MSC 的块读写与本地 FatFs 均需遵守。
- USB MSC 采用异步模型：USB 中断只提交请求并返回 `MSC_IO_PENDING`；实际 SD NAND 块读写在 `usb_msc_app.c` 的工作任务中完成，再调用 `SCSI_CompleteIO()`。
- 从 ISR 调用 FreeRTOS API 的中断优先级必须 `>= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY`（本工程为 5），例如 `OTG_FS_IRQn` 当前优先级为 6，不要改回 0。

## 5. GUI / UI 规范

- `USER/Middle/LUMEN/` 是纯内核框架，只允许保留：`core/`、`widget/`、`fonts/`、`third_party/u8g2/`、`README.md`、`LICENSE`。
- 项目自己的页面、状态栏、移植层必须放：
  - `USER/GUI/apps/`：页面（开机、主页、时钟、音乐、监控、设置、关于等）
  - `USER/GUI/port/`：LUMEN 移植层（ST7305 刷屏、按键、RTC、设置存取）
- 页面文件职责：
  - 页面是静态单例，由 `lm_page_t` 描述，不 `malloc`。
  - 页面回调只做绘制、输入响应和轻量状态更新；不得调用 `vTaskDelay`、SD/FatFs、USB 初始化等阻塞接口。
  - 页面需要触发业务时：调用 APP 提供的队列发送接口（如 `music_send_cmd()`），由对应 TASK 执行；只读查询或立即返回的配置接口可直接调用 APP。
  - 页面设置项使用 `apps.h` 中定义的 `S_*` 枚举，新增设置项需同时更新 `app_common.c` 的默认值表和状态栏/界面绘制。
- 显示资源约束：整屏 1bpp 帧缓冲为 `384×168/8 = 8064 B`，避免在页面/驱动中再额外分配整屏缓冲；UI 任务栈 1024 words，不要放大数组到栈上。
- 历史遗留：设置页 `USB storage` 开关目前直接调用 `USB_MSC_App_SetEnabled()`，后续如改造为异步命令，应通过队列交给负责任务，不要把耗时逻辑留到 UI 节拍中。

## 6. APP 层规范

- 每个服务一组 `xxx_app.c/.h`，对外函数用模块前缀（沿用现有 `LED_App_*`、`USB_MSC_App_*`、`SD_App_*`、`DataApp_*` 风格）。
- 至少提供 `Init`；周期刷新型提供 `Update`；控制型提供命令处理函数（可由 TASK 调用）。
- 状态变量默认 `static`；跨模块只读状态可提供 getter 或 `extern` 常量，不要暴露可变内部状态。
- 返回值约定：成功返回 `0`，失败返回负值或错误码，并在模块内用 `log_printf` 打印关键错误（带模块标签，如 `[USB]`、`[SD]`）。
- APP 内不创建业务任务；确需模块私有异步工作任务（如 USB MSC）时，应在模块内部封装，且初始化接口需在任务上下文调用并返回状态。
- 不直接调用 `printf/puts`，统一使用 `USER/BSP/log.h` 的 `log_printf`。

## 7. BSP 层规范

- 一个外设/器件一个模块；寄存器定义与驱动逻辑分离（`*_reg.c/.h` 只放寄存器地址/位定义或表驱动数据）。
- 对外提供初始化、状态查询和读写接口；块读写/可能阻塞接口必须带超时参数并返回明确错误码。
- 不包含 FreeRTOS 任务、消息队列或 UI 逻辑；不在 BSP 中写业务判断。
- 中断服务函数保持简短，只做标志/数据搬运，耗时处理交给任务。
- 共享外设访问（如 I2C 总线）通过 `USER/Middle/i2s_bus/i2c_bus.c` 等总线封装统一访问，避免多个模块同时操作同一外设。

## 8. 初始化与启动顺序

1. `main()`：HAL/时钟/外设 MX 初始化 → `User_Tasks_Init()`（创建所有队列与任务）→ 启动调度器。
2. `HardwareInitTask`（最高优先级）按顺序完成：
   - 日志 `log_init`
   - LED、按键、I2C 总线
   - 数据中枢、RTC、传感器
   - SD NAND + FatFs 自测（`SD_App_Init()`，带 `FatFs_Lock` 保护）
   - USB MSC 服务初始化（`USB_MSC_App_Init()`，默认不连接 USB）
   - 其他板级上电时序（DAC/功放等）
   - 最后调用 `User_Tasks_SetHardwareReady()` 并删除自身任务。
3. 其他任务入口第一件事调用 `User_Tasks_WaitForHardwareReady()`。
4. USB 设备初始化时机：`MX_USB_DEVICE_Init()` 不得在调度器启动前执行；由 `USB_MSC_App_SetEnabled(1)` 在任务上下文按需初始化/连接，`usb_device.c` 的 `USER CODE` 预检查负责在开关关闭时直接返回。

## 9. 编码风格与资源约束

- 语言标准 C99；格式参考 `.clang-format`（4 空格缩进、不使用 Tab、左大括号 Linux 风格、列宽不限）。
- 变量/函数小写下划线；类型用 `_t` 后缀；宏全大写；避免魔法数字，常量定义在头文件或模块顶部。
- 头文件包含顺序：模块自身头文件 → 标准库 → 项目其他头文件；使用已配置的 include 目录，禁止深层相对路径（如 `../../`）。
- 日志格式：`log_printf("[MOD] msg=%lu\r\n", (unsigned long)val);`，整数统一转为 `unsigned long`/`unsigned` 匹配 `%lu`/`%u`，禁止 `printf`。
- 内存：禁止 `malloc/free`；大缓冲使用 `static`/全局或 FreeRTOS 静态分配；注意整屏缓冲、任务栈和 `configTOTAL_HEAP_SIZE` 限制（当前 RAM 目标保持在 128 KB 内，新增全局变量需评估 map/size）。
- 未使用的参数用 `(void)param;` 消除警告；开启编译警告时保持新增文件零 warning。
- 参数指针使用前判空；错误路径释放锁/资源；不写无限等待循环（初始化重试除外，需有延时和日志）。

## 10. 新增/修改功能检查清单

- [ ] 文件是否放在正确的层（BSP / APP / TASK / GUI / Middle）且命名符合规范？
- [ ] 是否遵守依赖方向（BSP 不调上层；GUI 不直接操作底层；APP 不写页面）？
- [ ] 跨任务命令是否走消息队列？消息是否为定长结构、是否处理了队列满的策略？
- [ ] 是否有耗时/阻塞操作落在 ISR、UI 页面或按键任务中？若有，是否已移入对应任务？
- [ ] 访问硬件前是否等待 `HardwareReady`？多任务访问 FatFs 是否加锁？
- [ ] 新增/移动 .c 或 include 目录是否同步更新 `.eide/eide.yml` 与 `build/STM32MUSIC/builder.params`？
- [ ] CubeMX 生成文件是否只在 `USER CODE` 区修改？自定义覆盖文件是否放在 `USER/Middle`？
- [ ] 是否已全量编译通过且无新增 warning？

## 11. 当前已知历史事项

- `USER/APP/music_app.c`、`USER/APP/es9018k2m_app.c`、`USER/TASK/user_MusicTask.c` 等旧移植文件当前未纳入 EIDE 构建；启用前需补齐依赖（如 `music_fft_app.h`）并同步工程配置。
- 目录 `USER/Middle/i2s_bus/` 内实际为 I2C 总线代码 `i2c_bus.c/.h`（历史命名，暂保留）。
- `USER/Middle/LUMEN/` 下的 `widget/`、`fonts/`、`third_party/u8g2/` 属于框架运行所需，不视为项目页面；项目页面与移植层已全部移至 `USER/GUI/`。

## 12. 音频硬件引脚与电平约定（ES9018K2M + 耳放）

| 宏名 | 引脚 | 作用 | 正常 MP3 软解播放 | 蓝牙通道播放 |
|---|---|---|---|---|
| `SYS_CTRL_Pin` | PE0 | 蓝牙模块开关 | 低（关闭蓝牙） | 高（打开蓝牙） |
| `DAC_CHOOSE_Pin` | PE14 | DAC 输入通道切换 | 低（选择 MP3 软解 I2S） | 高（选择蓝牙信号） |
| `DAC_EN_Pin` | PE15 | DAC 通道输出开关 | 低（工作，有数据输出到 DAC） | 低（工作） |
| `DAC_RST_Pin` | PD4 | DAC 硬件复位（低有效） | 高（工作时） | 高（工作时） |
| `HPEN_Pin` | PD3 | 耳放静音/使能 | 高（有声音），低（静音无声） | 高（有声音） |

约定：

- **MP3 软解播放**：`SYS_CTRL=0`、`DAC_CHOOSE=0`、`DAC_EN=0`、`DAC_RST=1`、`HPEN=1`。
- **蓝牙通道播放**：`DAC_CHOOSE=1`、`SYS_CTRL=1`、`DAC_EN=0`、`DAC_RST=1`、`HPEN=1`。
- 禁止把 `DAC_EN` 拉高播放（拉高后没有数据输出到 DAC）；`HPEN` 拉低即耳放静音、无声音。
- 上电时序（`user_HardwareInitTask.c`）：先 `DAC_CHOOSE=0`、`SYS_CTRL=0`、`DAC_EN=0`，再 `DAC_RST` 拉低 ≥10ms 后拉高完成硬复位，`HPEN` 默认拉低静音，等 I2S DMA 启动后再由 `DAC_App_SetMute(false)` 拉高。
- ES9018K2M 默认最大音量、32bit I2S（Reg0x01=0x8C），**运行期不通过 I2C 配置 DAC**；仅上电时由 `dac_app.c::dac_config_registers_once()` 做一次 best-effort 寄存器配置（失败自动回退默认值）：
  - `0x01=0x8C`（32bit I2S + 自动输入）、`0x07=0x80`（fast rolloff + 未静音）、`0x0E=0xEA`（`soft_start_on_lock=1`、`mute_on_lock=1`，DPLL 失锁/切歌停时钟时强制静音，消除爆音）、`0x0F/0x10=0x00`（DAC 保持 0dB）；
  - 静音/解除静音：`USER/APP/dac_app.c::dac_apply_mute()`（仅 MP3 软解通道、任务上下文）：静音先写 DAC 软静音（0x07[1:0]，带斜坡），延时 ~40ms 等斜坡结束再拉低 `HPEN_Pin`；解除先写回未静音值再拉高 `HPEN_Pin`。启动期寄存器配置失败或运行期 I2C 写失败时自动回退为直接切 `HPEN_Pin`（纯 GPIO 行为），静音动作本身不会失败；
  - 音量调节：解码打包阶段在 `user_AudioTask.c` 里做软件数字增益（0~100 → 线性浮点增益，平方曲线，100=0dB，0=静音）；
  - `DAC_App_Process()` 保持空实现，不做运行期 I2C 音量渐变。
