# WCAS 命令行与 wcasctl

本文单独说明 WCAS 的两种控制方式：

- **交互式 CLI**：启动时加 `--cli`，在终端里直接输入命令；
- **IPC 模式**：启动时加 `--serve`，由 `wcasctl`（或任意 JSON 客户端）通过 Unix socket 控制。

协议细节见 [IPC.md](IPC.md)，启动/图形后端见 [ADVANCED.md](ADVANCED.md)。

## 1. 启动

```sh
# 交互式 CLI
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --cli

# IPC 服务（不读 stdin）
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --serve

# 指定 socket
./scripts/wcas/wcasrun.sh ... --serve --socket /tmp/wcas.sock
```

`--serve` 启动后会打印：

```text
IPC listening on /run/user/1000/wcas/12345.sock
```

默认 socket 为 `$XDG_RUNTIME_DIR/wcas/<pid>.sock`，并在同目录维护 `latest` 符号链接。

## 2. 交互式命令

启动后提示符为 `wcas>`。坐标都是**当前窗口的帧坐标（像素）**，原点在左上角。

### 状态与目标

| 命令                       | 说明                                            |
| -------------------------- | ----------------------------------------------- | --------------------------------- |
| `status`                   | 进程、帧尺寸、commit/frame 计数、当前目标窗口   |
| `cursor`, `pxy`            | CLI 光标位置及其来源（设备或注入）              |
| `list`, `windows`, `ls`    | 列出窗口并标出当前目标                          |
| `surfaces`                 | 列出已跟踪的 Wayland surface                    |
| `sessions`                 | 列出已连接的 Wayland session                    |
| `target`, `select <index   | name>`                                          | 按序号、app_id 或标题选择目标窗口 |
| `activation <on            | off>`                                           | 放行/拦截应用的激活请求           |
| `monitor`, `output <name>` | 把目标窗口移动到 Hyprland 显示器（仅 Hyprland） |

### 截图

| 命令               | 说明                                                    |
| ------------------ | ------------------------------------------------------- |
| `screenshot`, `ss` | 等待新帧后保存 PNG，末尾显示 `[VK]` / `[EGL]` / `[CPU]` |
| `ss now`           | 立即保存当前帧                                          |
| `ss raw`           | 保存最近一帧，不等待                                    |

输出文件由 `--output-dir` 控制，文件名自动递增。

### 指针

| 命令                                                 | 说明                                                                 |
| ---------------------------------------------------- | -------------------------------------------------------------------- |
| `move [x y]`                                         | 绝对移动光标，缺省保持当前位置                                       |
| `center`, `c`                                        | 光标移到窗口中心                                                     |
| `up`, `w` / `down`, `s` / `left`, `a` / `right`, `d` | 按窗口尺寸的 8% 微调光标                                             |
| `click [x y]`                                        | 在当前位置或指定坐标点击（左键）                                     |
| `drag <dx> <dy>`                                     | **相对移动视角**，不按任何键；指针锁定的游戏用它转镜头               |
| `click <hold> <dir> [distance]`                      | 按住、沿方向拖动、松开；`dir` = `Top`/`Down`/`Left`/`Right`/`Center` |

`drag` 与 `click <hold> ...` 的区别：

- `drag 300 -120`：只发相对位移，不产生按键事件，适合 3D 相机；
- `click 1s Right 300`：按住左键，沿方向分步移动，再松开，适合滑条/地图/列表。

### 键盘

| 命令                                     | 说明                       |
| ---------------------------------------- | -------------------------- |
| `key`, `press`, `k <combination> [hold]` | 按一次组合键，可带按住时长 |
| `hold <combination>`                     | 按下并保持，不自动释放     |
| `release <combination>`                  | 释放 `hold` 按下的键       |
| `escape`, `esc`                          | 按 Escape                  |
| `type <text>`                            | 输入文本                   |

组合键用 `+` 或 `-` 分隔：

```text
key Enter
key ctrl+s
key Alt-C
key Space 3s          # 按住 3 秒
key w+a               # 两个非修饰键同时按下
key ctrl+w+a          # 修饰键 + 两个普通键
hold w+a              # 持续按住
release w+a           # 释放
type hello world
```

规则：

- `shift`/`ctrl`/`alt`/`super` 等是修饰键；
- 其余 token 都是普通键，**可以同时按多个**（如 `w+a`）；
- `key` 会按下再释放；`hold`/`release` 用于需要保持按键状态的场景（移动、加速、瞄准等）。

### 其它

| 命令                | 说明                          |
| ------------------- | ----------------------------- |
| `testdmabuf [fd]`   | 测试已跟踪或指定的 DMA-BUF fd |
| `help`, `?`         | 显示命令帮助                  |
| `quit`, `exit`, `q` | 停止目标应用并退出            |

## 3. wcasctl

`wcasctl` 是 IPC 模式的命令行客户端，默认自动发现最近的 session：

```sh
build/Release/wcasctl list          # 列出可用 socket
build/Release/wcasctl hello         # 握手并打印能力
build/Release/wcasctl status        # 进程/帧/窗口状态
build/Release/wcasctl windows       # 列出窗口
build/Release/wcasctl select 0      # 选择窗口
```

指定 socket：

```sh
build/Release/wcasctl --socket /run/user/1000/wcas/12345.sock status
```

### 截图

```sh
wcasctl capture --out shot.png
wcasctl capture-sdm --out frame.bgr     # 共享内存原始 BGR 帧
wcasctl frames-subscribe 60             # 以 60 FPS 持续发布
wcasctl frames-status
wcasctl frames-unsubscribe
```

`capture` / `capture-sdm` 成功后会打印实际采样后端，例如 `[VK]`、`[EGL]` 或 `[CPU]`。

### 输入

```sh
wcasctl move 640 360
wcasctl relative 300 -120               # 无按键相对移动（视角）
wcasctl click 640 360
wcasctl down 640 360 left               # 按下左键
wcasctl up left                         # 释放左键
wcasctl drag 640 360 940 360 1000       # 按下、移动到目标、释放（hold_ms）
wcasctl scroll 640 360 0 3
wcasctl touch-down 640 360 0
wcasctl touch-move 700 400 0
wcasctl touch-up 0
```

### 键盘与文本

```sh
wcasctl key ctrl+s
wcasctl key w+a                          # 两个非修饰键同时按
wcasctl key-down w+a                     # 等价于 hold
wcasctl key-up w+a                       # 等价于 release
wcasctl hold w+a
wcasctl release w+a
wcasctl type "hello world"
```

> `wcasctl key` 按下后立即释放（IPC 默认 `hold_ms` 为 50ms）；需要持续按住时用 `key-down`/`hold`，再 `key-up`/`release`。

### 生命周期

```sh
wcasctl stop
```

## 4. 常用组合

```sh
# 启动游戏并进入 CLI
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --cli

# 后台启动，脚本控制
./scripts/wcas/wcasrun.sh --config profiles/game-hypergryph.toml --profile endfield --serve &
wcasctl status
wcasctl key w+a
wcasctl release w+a
wcasctl capture --out state.png
```

坐标超出窗口范围时会被裁剪到窗口边界；窗口尺寸变化后先执行一次 `status` 或 `screenshot` 让 CLI 刷新帧尺寸。
