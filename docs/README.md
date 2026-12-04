# WCAS 文档

## 本仓库文档

| 文件                                   | 内容                                                                                                  |
| -------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| [INTERFACE.md](INTERFACE.md)           | Interface 架构、契约地图、能力边界、扩展性评估、迁移状态与 provider 接入规则（2026-10 冻结，约 90%）  |
| [ERROR.md](ERROR.md)                   | 错误系统选型：为何使用 EPCD、与 errno / std::error_code / 异常 / Outcome 等方案的对比、代价与使用规则 |
| [STATUS.md](STATUS.md)                 | 开发状态、阶段计划、测试矩阵、关键修复与验证记录                                                      |
| [REFERENCE.md](REFERENCE.md)           | 关键实现决策：启动引导、代理层、采集管线与窗口身份链                                                  |
| [CAPTURE.md](CAPTURE.md)               | DMA-BUF 采集：后端选择（Vulkan / EGL+GBM）、能力协商、合成器回退与计时                                |
| [COMPATIBILITY.md](COMPATIBILITY.md)   | compositor / toolkit 兼容矩阵                                                                         |
| [FRAMES.md](FRAMES.md)                 | FrameSink / FrameBus：push 式帧消费、线程模型、背压策略与帧生命周期                                   |
| [CONTROLLER.md](CONTROLLER.md)         | 非侵入式 Controller 接口：为何选用 ABIX Interface、设备能力拆分、`DeviceInfo`、新增手柄/键盘后端      |
| [MAA-COMPARISON.md](MAA-COMPARISON.md) | WCAS 与 MAA 现有 Linux 控制器（`MaaLinuxControllerCreate`）的差异、优势与局限                         |
| [PROTON.md](PROTON.md)                 | Proton/Wine 游戏自动化集成指南                                                                        |
| [ADVANCED.md](ADVANCED.md)             | 高级启动设置：图形后端、TOML profiles、CLI、DMA-BUF、IPC、已知问题与项目结构                          |
| [CLI.md](CLI.md)                       | 交互式 CLI 命令、输入语义与 `wcasctl` 用法                                                            |
| [IPC.md](IPC.md)                       | 本地 IPC 协议：socket、消息 framing、方法表、错误码与客户端示例                                       |
| [SECURITY.md](SECURITY.md)             | 安全边界与报告方式                                                                                    |
