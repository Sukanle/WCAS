# WCAS 高级设置

本文件保存 README 之外的高级使用说明：图形后端、TOML profiles、CLI 参数、DMA-BUF 采集、IPC、已知问题、安全模型和项目结构。README 只保留项目介绍和快速开始。

## 启动与高级设置

### 图形后端怎么选

`graphics`（`--graphics-api`）只控制 Proton 为这条进程树准备的 D3D 转译层，**不影响游戏自己的 Vulkan**：

| 值       | 含义                                             | 典型用途                                    |
| -------- | ------------------------------------------------ | ------------------------------------------- |
| `dxvk`   | D3D9/10/11 → DXVK，D3D12 → VKD3D-Proton          | 只支持 D3D11/D3D12 的游戏，或规避启动器白屏 |
| `vulkan` | 不启用 DXVK，游戏原生 Vulkan 直接走 `winevulkan` | 支持 Vulkan 的游戏（Endfield）              |
| `opengl` | WineD3D / OpenGL                                 | QtWebEngine 启动器、老游戏                  |

因为原生 Vulkan 不经过 D3D，启动器可以使用 `opengl`/WineD3D，而它拉起的游戏仍走原生 Vulkan；前提是游戏命令行**不带** `-force-d3d11`。

### DMA-BUF 解码后端（dmabuf_backend）

`dmabuf_backend` 只控制 **WCAS 宿主进程**如何解码 DMA-BUF，映射到 `WCAS_DMABUF_BACKEND`：

| 值              | 含义                                              |
| --------------- | ------------------------------------------------- |
| `auto`（默认）  | EGL 优先；EGL 不支持时按能力选 Vulkan 或线性 mmap |
| `vulkan` / `vk` | 强制 Vulkan 导入/拷贝路径                         |
| `egl` / `gl`    | 强制 EGL/GBM 路径；适合 NVIDIA 压缩 Surface       |

它不影响 `graphics`（D3D 转译层），也不影响游戏自身是否使用 Vulkan。

TOML 顶层默认值：

```toml
version = 1
dmabuf_backend = "auto"
```

单个 profile 可以覆盖：

```toml
[[profiles]]
id = "endfield"
graphics = "vulkan"
dmabuf_backend = "egl"
```

顶层配置作用于所有 profile；profile 内的值优先。运行后可用 `ss` / `capture` 返回的 `[VK]`、`[EGL]`、`[CPU]` 标签检查实际后端。

### DXVK / VKD3D（DX11 / DX12）

`graphics = "dxvk"`（`--graphics-api dxvk`，默认）让 Proton 为整条进程树启用 D3D 转译：

| D3D 版本       | 转译层       | 说明                        |
| -------------- | ------------ | --------------------------- |
| D3D9 / 10 / 11 | DXVK         | 由 Proton 注入，输出 Vulkan |
| D3D12          | VKD3D-Proton | 由 Proton 提供，输出 Vulkan |

命令行：

```sh
./scripts/wcas/wcasrun.sh /path/to/game.exe --graphics-api dxvk --cli
```

TOML profile：

```toml
graphics = "dxvk"
```

需要“启动器走 WineD3D、游戏走 DXVK/VKD3D”时，使用下一节的 per-exe 方案：启动器相关 exe 设为 builtin，游戏 exe 设为 native。

DX12 补充：

- VKD3D-Proton 通过 prefix 的 `d3d12.dll` / `d3d12core.dll` 工作；per-exe 场景下这两个 DLL 也要设为 native。
- `scripts/wcas/wcas-launcher-dll-overrides.sh` 的 DLL 列表包含 `d3d9 d3d10 d3d10core d3d11 d3d12 d3d12core dxgi`，`apply-native <游戏 exe>` 会一并处理 DX12。
- `graphics = "opengl"` 会设置 `PROTON_USE_WINED3D=1`，此时 DXVK/VKD3D 都不会启用，只适合 WineD3D 能处理的 D3D9/10/11 游戏。

验证当前进程实际加载的转译层：

```sh
pid=$(pgrep -f '/path/to/game.exe' | head -1)
grep -aiE 'd3d11|dxgi|d3d12|vkd3d|vulkan|wined3d' /proc/$pid/maps
```

- DX11 + DXVK：应看到 prefix 的 `d3d11.dll`、`dxgi.dll`，以及 `vulkan-1.dll`/宿主 `libvulkan.so`
- DX12 + VKD3D：应看到 prefix 的 `d3d12.dll`、`d3d12core.dll`，以及 `vulkan-1.dll`/宿主 `libvulkan.so`
- 出现 `wined3d.dll` 说明当前进程走了 WineD3D，检查是否误用了 `graphics = "opengl"` 或残留了 per-exe 覆盖。

### 通过 Proton 包装脚本（推荐）

`scripts/wcas/wcasrun.sh` 会自动设置 `WINEPREFIX`、`WAYLAND_DISPLAY` 指向私有代理，并按目标程序推断匹配规则。常用示例：

明日方舟（手游移植，OpenGL / WineD3D）：

```sh
./scripts/wcas/wcasrun.sh /<Proton游戏容器根路径>/drive_c/Program\ Files/Hypergryph\ Launcher/games/Arknights/Arknights.exe --graphics-api opengl --cli
```

明日方舟：终末地（原生 PC 端，原生 Vulkan；推荐用 profile 直接启动）：

```sh
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --serve
```

Lutris 用 `scripts/wcas/wcasrun-lutris.sh`。

### 原生 Vulkan（Endfield）

Endfield profile 默认使用原生 Vulkan，并通过 `dependencies` 依赖官方启动器 profile 提供的 `Games.exe` 作为父进程链；这是 WCAS 直接启动游戏，需要 helper。

如果只是通过官方启动器进入游戏（Launcher → Games.exe → Endfield.exe），使用 `--profile hypergryph-launcher` 即可，不需要 helper；只有让 WCAS 直接拉起 `Endfield.exe`（`--profile endfield`）时才需要 helper。

```toml
[[profiles]]
id = "endfield"
transport = "wayland"
graphics = "vulkan"
command = '~/Games/hypergryph/drive_c/Program Files/Hypergryph Launcher/games/Arknights Endfield/Endfield.exe'
launch = "parent-spoof"
dependencies = ["hypergryph-launcher"]
```

启动：

```sh
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --serve
```

如果由官方启动器自动拉起游戏，必须在启动器设置中关闭“强制 DX11”。启动器开启该选项时会给游戏附加：

```text
-force-d3d11
```

此时游戏只会走 D3D11（WineD3D 或 DXVK），不会走原生 Vulkan。

验证游戏确实在走 Vulkan：

```sh
pid=$(pgrep -f 'Arknights Endfield/Endfield.exe' | head -1)
grep -aiE 'vulkan|winevulkan|wined3d' /proc/$pid/maps
```

应看到 `winevulkan.dll`、`vulkan-1.dll` 和宿主 `libvulkan.so`，而不是 `wined3d.dll`。`Player.log` 中应满足：

- **没有** `Forcing GfxDevice: Direct3D 11`
- 有 `GfxDevice: creating device client`
- `HGCreateSwapchain` 的 `surface min=2 max=8`（Vulkan swapchain）

日志里仍可能出现：

```text
[Error] Could not load symbol HGSetupCustomVulkan
```

这是游戏 Streamline/DLSS 初始化的一部分，实测不影响原生 Vulkan 启动，可以忽略。

### QtWebEngine 启动器（例如鹰角启动器）

QtWebEngine 启动器可以走 native Wayland，但需要使用 **WineD3D/OpenGL**；当前 DXVK/D3D11 内容经过 WCAS 私有代理会渲染成空白窗口：

```sh
# 推荐：启动器 native Wayland + WineD3D
./scripts/wcas/wcasrun.sh "/path/to/Launcher.exe" --transport wayland --graphics-api opengl

# 回退：启动器及子进程走 XWayland
./scripts/wcas/wcasrun.sh "/path/to/Launcher.exe" --transport xwayland

# 如果仍希望由启动器自己启动游戏，可尝试其他图形后端
./scripts/wcas/wcasrun.sh "/path/to/Launcher.exe" --transport wayland --graphics-api vk
./scripts/wcas/wcasrun.sh "/path/to/Launcher.exe" --transport wayland --graphics-api gl
```

如果想让启动器继续负责启动游戏，可以自行尝试 `vk`（游戏原生 Vulkan）或 `gl`（WineD3D）作为启动后端；**推荐优先尝试 `gl`**，因为大部分游戏厂商的启动器基于 QtWebEngine，而 DXVK/D3D11 内容经过 WCAS 私有代理时容易白屏。某一种后端出现白屏或黑屏时，切换到另一种再试；两者都不行再回退 `--transport xwayland`。

启动器使用 `opengl` 时，它拉起的游戏不会被强制成 WineD3D：D3D 转译层只影响 D3D API，游戏的原生 Vulkan 仍然通过 `winevulkan` 走宿主驱动。需要游戏走 DXVK 时，才需要下面的 per-exe 方案。

### 启动器 WineD3D + 游戏 DXVK（per-exe）

标准 Proton 在 `graphics = "dxvk"` 时会注入全局：

```text
WINEDLLOVERRIDES=...;d3d11=n;d3d10core=n;d3d9=n;dxgi=n;...
```

环境变量优先于 per-exe 的 `AppDefaults`，所以需要自定义 Proton wrapper 把这些全局 D3D 项去掉，同时保留前缀里的 DXVK DLL：

```sh
./scripts/wcas/wcas-proton-per-exe-wrapper.sh
```

然后 launcher profile 使用：

```toml
transport = "wayland"
graphics = "dxvk"
env = { PROTONPATH = '~/.cache/wcas/proton-per-exe', WCAS_PROTON_PER_EXE = '1' }
```

再设置 per-exe：

```sh
WINEPREFIX="$HOME/Games/hypergryph" \
  ./scripts/wcas/wcas-launcher-dll-overrides.sh apply

WINEPREFIX="$HOME/Games/hypergryph" \
  ./scripts/wcas/wcas-launcher-dll-overrides.sh apply-native Endfield.exe
```

效果：

```text
Launcher.exe / QtWebEngineProcess.exe / Games.exe
  → d3d9/d3d10/d3d10core/d3d11/d3d12/d3d12core/dxgi = builtin（WineD3D，启动器正常）

Endfield.exe
  → 这些 DLL = native（前缀里的 DXVK / VKD3D）
```

`apply-native` 是必要的：wrapper 去掉全局 `d3d11=n` 后，Wine 对 system32 DLL 的默认加载顺序可能回退到 builtin，导致游戏也走 WineD3D。游戏 exe 需要显式 native。

恢复：

```sh
WINEPREFIX="$HOME/Games/hypergryph" \
  ./scripts/wcas/wcas-launcher-dll-overrides.sh remove

WINEPREFIX="$HOME/Games/hypergryph" \
  ./scripts/wcas/wcas-launcher-dll-overrides.sh remove-native Endfield.exe
```

启动后用以下命令确认：

```sh
pid=$(pgrep -f 'Arknights Endfield/Endfield.exe' | head -1)
grep -aiE 'd3d11|dxgi' /proc/$pid/maps
```

启动器进程应加载 Proton 的 builtin `d3d11.dll`/`dxgi.dll`，游戏进程应加载：

```text
$WINEPREFIX/drive_c/windows/system32/d3d11.dll
$WINEPREFIX/drive_c/windows/system32/dxgi.dll
```

DX12 游戏还应加载 `d3d12.dll` / `d3d12core.dll`（VKD3D-Proton）。

注意：如果游戏命令行带有 `-force-d3d11`，游戏会走 **D3D11 → DXVK**，而不是游戏原生 Vulkan。per-exe override 只能决定 D3D11 走 WineD3D 还是 DXVK，不能把 `-force-d3d11` 变成原生 Vulkan；要原生 Vulkan，先按上一节关闭“强制 DX11”。

如果希望游戏本体走 native Wayland，不要依赖启动器拉起的子进程（它会继承启动器的环境），而是让 WCAS 直接启动游戏：Arknights 可用 `--profile arknights`，Endfield 可用 `--profile endfield` 直启。启动器只负责登录/更新。

### TOML launch profiles

`profiles/game-hypergryph.toml` 定义了启动器、Arknights、Endfield 的 profile。示例：

```sh
./scripts/wcas/wcasrun.sh \
  --config profiles/game-hypergryph.toml \
  --profile endfield --serve
```

`dependencies` 指向需要的启动器 profile；Endfield 的 `launch = "parent-spoof"` 通过该依赖 profile 解析官方 `Games.exe`，按官方启动器链路启动游戏。该 profile 用于直接启动，需要 helper；通过启动器自动拉起游戏时不需要 helper。

### 直接用 CLI

完整的交互式命令、输入语义与 `wcasctl` 用法见 [CLI.md](CLI.md)，IPC 协议见 [IPC.md](IPC.md)。

```sh
build/Release/tools/wcasrun \
  --program /path/to/app --umu \
  --env WINEPREFIX=/path/to/prefix \
  --capture-backend dmabuf --graphics-api opengl \
  --native-timeout 25 --cli
```

主要启动参数：

| 参数                            | 说明                                                                                               |
| ------------------------------- | -------------------------------------------------------------------------------------------------- |
| `--program, -p`                 | 要启动的可执行文件                                                                                 |
| `--arg, -s` / `--env, -e`       | 传给程序的参数 / 环境变量（可重复）                                                                |
| `--proton` / `--wine` / `--umu` | 启动方式                                                                                           |
| `--graphics-api, -g`            | `dxvk`(默认) 或 `vulkan`(`vk`，游戏原生) 或 `opengl`(`gl`/`wined3d`)                               |
| `--transport`                   | `auto`(默认) / `wayland`(native) / `xwayland`(x11)                                                 |
| `--config FILE`                 | 读取 TOML launch profile                                                                           |
| `--profile ID`                  | 配合 `--config` 选择 profile；缺省用 `default`                                                     |
| `--list-profiles`               | 列出配置中的 profile 和依赖关系                                                                    |
| `--capture-backend, -b`         | `client`(默认) / `shm` / `dmabuf` / `kms`                                                          |
| `--bridge-width/-height, -x/-y` | XWayland 回退桥接分辨率                                                                            |
| `--match-regex, -r`             | 额外的子窗口进程匹配正则（默认取目标程序父目录）                                                   |
| `--output`                      | 启动后把窗口移到指定 Hyprland 显示器（如 `DP-2`）                                                  |
| `--key-delay`                   | 发送 key 前等待秒数（便于手动聚焦）                                                                |
| `--allow-activation`            | native Wayland 下放行选中窗口的激活请求，使其接收键盘（会夺取焦点）；XWayland 焦点在私有 bridge 内 |
| `--debug-all`                   | 打开全部调试类别（等价 `WCAS_DEBUG=1`）                                                            |
| `--debug-capture`               | 采集/截图调试（调度器丢弃、槽超时）                                                                |
| `--debug-dmabuf`                | DMA-BUF 导入/回读诊断（`[wcas:dmabuf]`）                                                           |
| `--debug-harness`               | 启动/native 等待/XWayland 回退（`[wcas:harness]`）                                                 |
| `--debug-proxy`                 | 连接生命周期与消息转发（`[wcas:proxy]`）                                                           |
| `--debug-input`                 | 注入的指针/键盘输入（`[wcas:input]`）                                                              |
| `--debug-xwayland`              | XWayland 桥（`[wcas:xwayland]`）                                                                   |
| `--debug-wire`                  | 逐条 Wayland 消息追踪（`[wcas:wire]`）                                                             |

调试类别可用各自的环境变量单独开启：`WCAS_DEBUG_HARNESS` / `WCAS_DEBUG_PROXY` / `WCAS_DEBUG_INPUT` / `WCAS_DEBUG_CAPTURE` / `WCAS_DEBUG_DMABUF` / `WCAS_DEBUG_XWAYLAND` / `WCAS_DEBUG_WIRE`；`WCAS_DEBUG=1` 打开全部。追踪行格式为 `[wcas:<类别> t=<单调毫秒>] ...`，时间戳与 `WINEDEBUG` 同源，便于对齐时序。

CLI 模式下的命令：

```
screenshot|ss [now]          截图（默认等待新帧；ss now 立即截图）
list|ls                      列出窗口，* 标记当前目标
sessions                     列出全部代理会话（含 kbd/ptr/keymap 诊断）
surfaces                     列出全部 surface（role/parent/toplevel/frame/seq）
target <index|app_id|title>  切换目标窗口
move <x> <y>                 移动到坐标
click [<x> <y>]              在坐标点击（省略坐标则点当前位置）
click <hold> <Top|Down|Left|Right|Center> [px]
                             长按滑动，如 `click 4s R 300`
drag <dx> <dy>               不按键移动视角/光标（旋转相机，不触发点击），如 `drag 300 -120`
up|down|left|right|center    相对移动 / 居中
key|press <combo> [hold]     组合键，如 `key ctrl+s`、`key Alt-C`、`key Enter 3s`
escape|esc / type <text>     单键与文本输入
cursor|pxy                   打印当前光标位置
monitor <DP-1|DP-2|...>      把选中窗口移到指定 Hyprland 显示器
activation on|off            放行/禁止选中窗口的激活请求
status                       进程、transport、commit/frame 计数、窗口尺寸
help|h / quit|exit|q
```

交互模式下命令行由 [cmdly](https://github.com/Sukanle/cmdly) 提供：支持行内编辑（←/→/Home/End 及退格）、↑/↓ 历史、Tab 补全命令名，Ctrl-C / Ctrl-D 退出。stdin 不是终端时（脚本管道）自动退回逐行读取，不输出提示符与回显。

常用工作流：

```
list                 # 看有哪些窗口
target 1             # 选中主窗口
ss                   # 截一张图（等待新帧）
click 4s R 300       # 长按 4 秒并向右滑 300px
drag 300 -120        # 向右上移动视角（旋转相机，不触发点击）
key Alt-C            # 发送 Alt+C
```

### DMA-BUF 采集后端

游戏窗口通常通过 DMA-BUF 提交 `wl_buffer`，其布局由 DRM modifier 描述（可能是厂商 tiled / block-linear，甚至带帧缓冲压缩）。WCAS 用环境变量选择解码后端：

| 变量                           | 取值                            | 说明                                                               |
| ------------------------------ | ------------------------------- | ------------------------------------------------------------------ |
| `WCAS_DMABUF_BACKEND`          | `auto`(默认) / `vulkan` / `egl` | DMA-BUF 解码后端                                                   |
| `WCAS_CAPTURE_TIMING`          | 设 `1` 打开                     | 每次采集打印 `[wcas] capture timing: backend=... <ms>`（默认关闭） |
| `WCAS_DMABUF_ALLOW_UNVERIFIED` | 设 `1` 打开                     | 允许强制 Vulkan 返回未声明 modifier 的 `pixels=unverified` 像素    |

三个后端：

- **`vulkan`** —— `VK_EXT_image_drm_format_modifier` 显式导入 + `vkCmdCopyImageToBuffer` → staging → CPU 解码；只在设备为“该格式 + modifier + `TRANSFER_SRC`”声明支持时可用。
- **`egl`** —— EGL/GBM（`EGL_EXT_image_dma_buf_import[_modifiers]`）导入 → GL 纹理 → FBO → `glReadPixels`。合成器同款路径，能解出 NVIDIA 帧缓冲压缩（modifier `c != 0`）的 surface。
- **`auto`** —— **EGL 优先**：EGL 广播了该格式+modifier → EGL；否则线性或 Vulkan 声明支持 → Vulkan；再否则线性 mmap；两者都不支持则**明确拒绝**，不会把驱动在不支持的布局上解出的花屏当成成功。

原则是“导入成功 ≠ 像素正确”：Vulkan 路径对未被声明支持的 modifier 会标 `modifier_supported=NO | pixels=unverified`，而不是谎称已验证。

当窗口自身的 buffer 两条路径都无法解码时，`auto` 会**窗口对齐**回退到合成器截图：先用 `swaymsg`/`hyprctl`/`xdotool` 求出窗口矩形，再用 `grim -g`（合成器布局坐标，缩放安全）或 KMS 裁剪读取合成结果，不会返回整屏或多显示器拼接。完整判定与能力查询见 [CAPTURE.md](CAPTURE.md)。

### IPC 会话（MAA 接管）

`scripts/wcas/wcasrun.sh` 默认以 `--serve` 启动一个常驻会话，并通过 Unix domain socket 暴露控制接口；这样用户从快捷方式启动游戏后，MAA 等外部程序可以 attach，而不需要自己重新启动游戏。完整命令与 `wcasctl` 用法见 [CLI.md](CLI.md)，消息格式与方法表见 [IPC.md](IPC.md)。

```sh
# 默认：serve 模式（不读 stdin，适合快捷方式）
./scripts/wcas/wcasrun.sh game.exe

# 交互调试；或显式禁用 serve
./scripts/wcas/wcasrun.sh game.exe --cli
./scripts/wcas/wcasrun.sh game.exe --no-serve

# 自定义 socket / 脱离终端
./scripts/wcas/wcasrun.sh game.exe --socket /run/user/1000/wcas/my.sock --detach
```

客户端：

```sh
wcasctl list                               # 列出活动 socket
wcasctl status                             # pid/frame/windows/transport
wcasctl windows                            # 窗口列表
wcasctl capture --out shot.png             # PNG 截图
wcasctl capture-sdm --out frame.bgr        # 共享内存 raw BGR（无 PNG/base64）
wcasctl frames-subscribe 30                # 后台连续写入 SDM ring（30fps）
wcasctl frames-status                      # 查看持续发布状态/seq
wcasctl frames-unsubscribe                 # 停止持续发布
wcasctl click 640 360                      # frame 坐标
wcasctl move 640 360
wcasctl relative 20 -10                    # 无按键相对移动（pointer-locked 视角）
wcasctl down 640 360 left                  # 按下按钮，配合 move/up 做拖拽
wcasctl up left
wcasctl drag 640 360 800 500 100           # 按下、移动、释放；最后一个参数是 hold_ms
wcasctl key ctrl+a
wcasctl key-down Control                   # 保持按下，配合 key-up 做 KeyDown/KeyUp
wcasctl key-up Control
wcasctl type hello
wcasctl stop                               # 结束受控游戏
```

socket 默认位于 `$XDG_RUNTIME_DIR/wcas/<pid>.sock`，`latest` 指向最近会话；连接使用 `SO_PEERCRED` 校验同 UID，目录 0700、socket 0600。协议为长度前缀 JSON。IPC 支持多个客户端同时连接；共享会话状态的 handler 调用会串行执行，避免 `frames.subscribe`、截图、输入和目标切换之间的竞争。

除 `pointer.move` / `pointer.click` / `pointer.scroll` / `key` 外，IPC 还提供面向 MaaFramework 等控制器的**边沿输入**：`pointer.down`、`pointer.up`、`pointer.drag`、`pointer.relative`、`key.down`、`key.up`。`pointer.relative` 发送无按键的相对指针运动，适合 pointer-locked 游戏；目标启用 `zwp_relative_pointer_v1` 时走原生相对事件，未启用时回退到基于最后已知位置的绝对移动。`key.down`/`key.up` 会分别保留和释放对应的修饰键，因此可以同时存在多个独立的 KeyDown。

截图有两种数据面：

- `capture`：PNG + base64，适合低频 OCR；
- `capture-sdm`：按需采集一帧并返回共享内存 channel，客户端直接读取 raw BGR/BGRA，避免 PNG/base64 和 UDS 像素传输；帧带 `width/height/stride/format`，由客户端按 stride 解析。没有截图请求时 WCAS 保持空闲。
- `frames-subscribe`：显式视频流订阅，后台按 FPS 持续捕获并写入同一 ring；`frames-status` 返回 `running/attempts/writes/errors` 与最新 `seq`。它只适合确实需要连续帧的场景，MaaFramework 这类截图驱动控制器应使用 `capture-sdm`，否则空闲时也会持续做 GPU 回读和像素拷贝。

XWayland bridge 的合成器窗口不再固定显示为 `org.freedesktop.Xwayland` / `Xwayland on :N`。WCAS 会把 Xwayland 根 toplevel 的 app_id/title 改写为目标可执行文件名：

```text
class: wcas-<stem>        # 例如 wcas-launcher
title: <filename>         # 例如 Launcher.exe
```

因此可以在 Hyprland 中只对该启动器做规则，例如：

```conf
windowrulev2 = float, class:^(wcas-launcher)$
windowrulev2 = center, class:^(wcas-launcher)$
```

`umu-run` 会使用其第一个游戏参数作为名称来源；普通 `--program` 使用程序路径本身。

键盘注入需要目标窗口获得键盘焦点；若窗口不接收键盘，可在启动时加 `--allow-activation`，或先用 `move/click` 激活目标窗口。

## 已知问题

### 明日方舟（手游移植）按键无效

现象：主窗口（`Arknights.exe` / 明日方舟）**鼠标点击正常，但按键无效**（例如 Esc 不触发返回）。

排查结论：**不是 WCAS 注入层的问题。** 用自建 native 探针验证，注入完全正确：

- `key Enter 1s` → 客户端收到 `wl_keyboard.key key=28`（evdev Return）按下…释放
- `key Alt-C 500ms` → `Alt`(56)↓、`c`(46)↓↑、`Alt`↑

同一套注入在其它游戏、以及 Qt/GTK/Electron 等应用上均正常。明日方舟 PC 端是从手游移植，其键盘处理（很可能走 RawInput / 只认真实前台窗口）比原生 PC 端（如终末地）弱，对合成注入不响应。**这是游戏自身的行为，非 WCAS 缺陷。**

已知缓解手段（均未能让明日方舟响应合成按键，但值得记录）：

- `--allow-activation`：放行选中窗口的 `xdg_activation_v1.activate`，使其被合成器激活；
- `--key-delay N`：发送前等待，手动聚焦窗口；
- `activation on` + 点击窗口后再按键。

后续可能的方向：改走 X11/XWayland 注入（Wine 对 X11 输入处理更成熟），或在合成器层真正激活窗口后再注入。

### 启动器拉起的游戏报 UnityPlayer.dll 缺失/损坏（126）

现象：`hypergryph-launcher` profile 使用 `graphics = "opengl"` 启动官方启动器，启动器拉起游戏后报 `[126] UnityPlayer.dll 缺失或损坏`，游戏在 Unity 初始化前退出。

原因：

- prefix 中残留了 per-exe 覆盖 `HKCU\Software\Wine\AppDefaults\Endfield.exe\DllOverrides`，把 `d3d11`、`dxgi` 等强制为 `native`；
- `graphics = "opengl"` 会设置 `PROTON_USE_WINED3D=1`，Proton 启动时会把 prefix 的 `system32/d3d11.dll`、`dxgi.dll` 替换为 WineD3D builtin；
- `UnityPlayer.dll` 静态导入 `dxgi.dll`，`native` 覆盖会尝试从 prefix 加载这个 builtin PE，加载失败导致 `LoadLibrary(UnityPlayer.dll)` 返回错误 126。

仅使用“启动器 + 游戏原生 Vulkan”时，移除 per-exe 覆盖即可：

```sh
WINEPREFIX=~/Games/hypergryph ./scripts/wcas/wcas-launcher-dll-overrides.sh remove-native Endfield.exe
```

确实需要“启动器 WineD3D + 游戏 DXVK”时，必须使用 per-exe wrapper，并让 launcher profile 使用 `graphics = "dxvk"`：

```toml
transport = "wayland"
graphics = "dxvk"
env = { PROTONPATH = '~/.cache/wcas/proton-per-exe', WCAS_PROTON_PER_EXE = '1' }
```

```sh
./scripts/wcas/wcas-proton-per-exe-wrapper.sh
WINEPREFIX=~/Games/hypergryph ./scripts/wcas/wcas-launcher-dll-overrides.sh apply
WINEPREFIX=~/Games/hypergryph ./scripts/wcas/wcas-launcher-dll-overrides.sh apply-native Endfield.exe
```

两套配置不要混用：`PROTON_USE_WINED3D=1` 与 per-exe 的 `native` 覆盖同时存在时，`dxgi`/`d3d11` 会被解析到 WineD3D builtin，Unity 游戏就会在加载 `UnityPlayer.dll` 时失败。

检查 prefix 中是否还有残留覆盖：

```sh
grep -A6 'AppDefaults\\\\Endfield.exe' ~/Games/hypergryph/user.reg
```

### 终末地启动偶发退出（Exit 222）

现象：经 WCAS 启动《明日方舟：终末地》时，**偶尔**在加载初期（LOGO 之后）进程整体退出，退出码 **222**（腾讯 WeTest CrashSight 致命异常）。

排查结论：**根因是腾讯 ACE 反作弊驱动与 Wine/Proton 的 win32 内核接口不兼容，不是 WCAS 的问题。**

- 游戏日志可见 ACE 驱动调用 Wine 未实现的内核函数，Wine 直接 abort：
  ```
  wine: Call from ... to unimplemented function ntoskrnl.exe.InbvAcquireDisplayOwnership, aborting
  wine: Call from ... to unimplemented function ntoskrnl.exe.SeQueryInformationToken, aborting
  ```
- 这些 abort 在**不经 WCAS、直连 `umu-run`** 时同样出现；直连通常存活，经 WCAS（私有 Wayland 代理）时偶发致命。代理只改变了时序，且逐条消息对比确认**代理没有漏转发或改写消息**——根因不在 WCAS。
- 相关上游：DW-Proton issue #64 曾据此提交 `ntoskrnl` stub 补丁，但被维护者判定为启动参数误判并关闭（stock Proton 可正常启动）。

缓解：换用已验证的 Proton（GE / Experimental / CachyOS），或关注 Wine/DW-Proton 对上述 `ntoskrnl` 函数的支持。WCAS 侧无法修复 Wine 内部未实现的接口。

### 其它已知限制

- **多平面 / YUV DMA-BUF** 不支持，遇到会捕获失败。
- **压缩 surface 依赖 EGL 后端**：NVIDIA 帧缓冲压缩（modifier `c != 0`）在 Vulkan 上既不被列出也不支持 `TRANSFER_SRC`/`SAMPLED`，只能经 EGL/GBM 解出。若某设备两个后端都不广播该布局，WCAS 会明确拒绝而不是输出花屏。
- **KMS 抓取**依赖 libdrmtap 与 `CAP_SYS_ADMIN`；作为合成器回退时其裁剪按物理像素，输出缩放非 1:1 时可能出现偏移（此时 `grim -g` 优先，因为用的是布局坐标）。
- **X11 焦点**：XWayland 使用私有 bridge 的 `XSetInputFocus`，不会影响真实桌面焦点；不支持通过 `_NET_ACTIVE_WINDOW` 激活真实桌面上的 X11 窗口。
- 某些应用（如公告层、CEF）会**泄漏大量 surface** 且从不销毁；WCAS 用提交新近度区分活跃窗口，但历史 surface 仍会累积。
- **激活与不抢焦点天生冲突**：要让 Unity/Wine 收键通常需要窗口被激活，而激活会带走用户焦点。新窗口抢焦点主要是合成器（如 Hyprland 默认聚焦新 toplevel）行为，可用窗口规则缓解：

  ```conf
  misc {
      focus_on_activate = false
      initial_workspace_tracking = 0
  }
  windowrulev2 = noinitialfocus, class:^(arknights\.exe)$
  ```

## 安全模型

WCAS 代理显示协议并合成输入，属于**安全敏感基础设施**。涉及认证、协议过滤、进程归属或清理的改动需要显式评审。核心约束：

- 仅接受**同 UID** 的对端（内核 `SO_PEERCRED`）
- 私有 Wayland socket 权限 `0600`
- 永不向客户端暴露特权（跨客户端）Wayland 接口
- **不实现**环境级全桌面捕获
- 受控子进程设置 `PR_SET_PDEATHSIG` 并被显式回收

WCAS **不**为受控应用提供沙箱：被控应用仍拥有调用方用户的全部文件系统、网络与 D-Bus 权限，除非调用方另行隔离。WCAS 也**不是**用来隐藏窗口的——被控进程对桌面用户依然可见。

## 项目结构

```
CMakeLists.txt            核心库构建、全局选项与 tests/tools/demos 子目录入口
README.md                 项目介绍、构建、安装与启动说明
include/SKL/
  WCAS/                   公共契约（API / WCAS / Controller / Capture / Frame / Window /
                           Transport / Types / Error）
  WCAS/Private/           内部头：按模块/平台分层（Capture、Compositor、NativeBuf、Geometry、
                           Harness、IPC、Proxy、SDM；平台为 Linux、POSIX 等）
src/SKL/WCAS/
  Error.cpp                WCAS EPCD 静态错误域、CategoryRegistry 注册与错误描述
  ControlledApp.cpp        公共 ControlledApp 方法实现
  ComputerUse.cpp          公共 ComputerUse / ComputerUseBuilder 实现
  Controller.cpp           公共 Controller 门面与 provider 选择
  Private/NativeBuf/      平台原生零拷贝缓冲区描述与实现
  Private/NativeBuf/Linux/ DMA-BUF 实现、同步探针与 tracked-fd 诊断
  Private/Capture/         通用截图回退（ScreenBackend / capture_first）
  Private/Capture/Linux/   grim / spectacle / gnome-screenshot / libdrmtap KMS
  Private/Compositor/Linux/ X11/XComposite 抓取与窗口枚举、XWayland bridge
  Private/Geometry/        通用窗口几何查找与进程树 BFS
  Private/Geometry/Linux/  swaymsg / hyprctl / xdotool 解析、/proc 子进程读取
  Private/Harness/POSIX/   FrameBus、ProcessHost、ProfileConfig
  Private/Harness/Linux/   SessionContext、Capture/Window/Focus/Health/Target、
                           LaunchStrategy、Session、X11 XTest 输入
  Private/IPC/POSIX/       Unix domain socket JSON-RPC
  Private/Proxy/Linux/     Wayland 代理：Reactor、wire 翻译、Interfaces、surface 观察、
                           输入、截图槽位/调度
  Private/Proxy/Linux/DMABUF/ DMA-BUF 解码与 Vulkan / EGL+GBM 导入
  Private/SDM/POSIX/       POSIX 共享内存通道
cmake/
  Dependencies.cmake       find_package / FetchContent 依赖引导（EPCD、ABIX、cmdly、libdrmtap）
  Findlibdrmtap.cmake      已安装 libdrmtap 的查找模块
  TargetOutput.cmake       按源文件目录镜像可执行产物
  wcas-config.cmake.in     CMake 包配置模板（find_package(wcas)）
codegen/
  generate_core_wire_meta.py 核心 Wayland 协议元数据生成
  generate_wire_meta.py      扩展 Wayland 协议元数据生成
config/
  games/                   TOML 启动 profile（启动器/游戏依赖、transport、graphics）
demos/
  game/                    SDL3 3D 输入与截图测试 demo（GL / VK / D3D11 / D3D12）
dependencies/              CMake 自动克隆的依赖源码（按仓库名分目录，除 README.md 外 git 忽略）
scripts/
  repo/                    仓库维护脚本
    reflow_markdown.py     Markdown 段落重排
    normalize_includes.py  C/C++ 包含块整理
  wcas/                    WCAS 启动与运行脚本
    wcasrun.sh             Proton / Wine 启动包装
    wcasrun-lutris.sh      Lutris / Steam 预启动包装
    build-wcas-launch-helper.sh、wcas-launcher-dll-overrides.sh、
    wcas-proton-per-exe-wrapper.sh 辅助构建与 per-exe 配置脚本
tests/
  CMakeLists.txt           测试注册、CTest 与产物目录配置
  Core/ Interface/         核心与公共契约测试
  Harness/                 运行时绑定、FrameBus、ProcessHost、profile、frame pump
  Geometry/ DMABUF/ Capture/ Compositor/ 平台模块测试
  IPC/ SDM/ Proxy/         协议、共享内存与 Wayland 代理测试
  CLI/                     脚本型 CLI 冒烟测试
  Support/                 集成测试共享 fixture
tools/
  CMakeLists.txt           工具注册与安装规则
  wcasrun.cpp              启动 / 会话 / 交互式 CLI
  wcasctl.cpp              IPC 控制客户端
  wcas-launch-helper.cpp.age  Windows helper 模板
docs/                      项目文档（ADVANCED / CAPTURE / CLI / COMPATIBILITY / CONTROLLER /
                           FRAMES / INTERFACE / IPC / MAA-COMPARISON / PROTON / REFERENCE /
                           SECURITY / STATUS）
memory/                    设计计划、决策记录与历史归档
.agents/                   仓库内 Agent / Skill 配置
```
