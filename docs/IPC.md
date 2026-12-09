# WCAS IPC 协议

本文说明 `wcasrun --serve` 暴露的本地 IPC：传输方式、消息格式、错误码和全部方法。客户端用法见 [CLI.md](CLI.md)。

## 1. 传输

- Unix domain stream socket（`AF_UNIX` / `SOCK_STREAM`）；
- 默认路径：`$XDG_RUNTIME_DIR/wcas/<pid>.sock`；
- 同目录维护 `latest` 符号链接（不支持符号链接的文件系统上退化为内容为该路径的普通文件）；
- 运行目录权限为 `0700`，连接者必须是同一用户；
- 可用 `--socket PATH` 覆盖路径。

## 2. 消息格式

每条消息由 **4 字节大端长度 + UTF-8 JSON** 组成：

```text
+----------------+------------------------------+
| uint32_be len  | len bytes JSON               |
+----------------+------------------------------+
```

- 长度上限 32 MiB；`len == 0` 视为非法；
- 一个连接可以依次发送多条请求（`wcasctl` 会先发 `hello`，再发实际命令）；
- 每个连接由独立线程处理，服务端 handler 串行执行。

### 请求

```json
{
  "method": "pointer.click",
  "params": { "x": 640, "y": 360 }
}
```

- `method`：必填字符串；
- `params`：可选对象，缺省时按空对象处理；
- 不需要 `id`/`jsonrpc` 字段；响应不携带 id。

### 响应

成功：

```json
{ "result": { "ok": true } }
```

失败：

```json
{ "error": { "code": -32003, "message": "input injection failed" } }
```

## 3. 错误码

| code     | 含义             |
| -------- | ---------------- |
| `-32600` | 缺少 `method`    |
| `-32601` | 未知方法         |
| `-32602` | 缺少或非法的参数 |
| `-32001` | 截图失败         |
| `-32002` | PNG 编码失败     |
| `-32003` | 输入注入失败     |
| `-32004` | 窗口选择失败     |
| `-32006` | SDM 帧写入失败   |

> 输入类失败通常意味着目标 session 已断开、窗口不可聚焦，或当前后端不支持该操作。

## 4. 方法

### 4.1 会话

| 方法     | 参数 | 结果                                                                                                                                  |
| -------- | ---- | ------------------------------------------------------------------------------------------------------------------------------------- |
| `hello`  | 无   | `protocol`, `pid`, `transport`, `socket`, `capabilities[]`, `relative_pointer`, `touch`, 可选 `frame{width,height}`, 可选 `app_id`    |
| `ping`   | 无   | `{}`                                                                                                                                  |
| `status` | 无   | `pid`, `alive`, `transport`, `commit`, `frames`, `windows`（数量）, `socket`, `relative_pointer`, `touch`, 可选 `frame{width,height}` |
| `stop`   | 无   | 停止目标应用，随后服务退出                                                                                                            |

`transport` 取值：`native_wayland` / `xwayland`。  
`capabilities` 目前包含 `capture`、`input`、`pointer`、`keyboard`、`windows`、`stop`、`sdm`、`frames`，并在可用时附加 `relative_pointer`、`touch`。

### 4.2 截图与帧

| 方法                 | 参数                    | 结果                                                                                 |
| -------------------- | ----------------------- | ------------------------------------------------------------------------------------ |
| `capture`            | 无                      | `format:"png"`, `width`, `height`, `backend`（`VK`/`EGL`/...）, `data`（base64 PNG） |
| `capture_sdm`        | 无                      | SDM 元数据（见下），并附带 `backend`                                                 |
| `frames.subscribe`   | `fps`（1–240，默认 30） | SDM 元数据 + `fps`, `running:true`                                                   |
| `frames.unsubscribe` | 无                      | SDM 元数据 + `running:false`                                                         |
| `frames.status`      | 无                      | SDM 元数据                                                                           |

SDM 元数据字段：`running`, `attempts`, `writes`, `errors`, `channel`, `seq`, `slot_count`, `slot_bytes`，有帧时还有 `width`, `height`, `stride`, `format`（`bgr8`/`bgra8`）；已有采样时附带 `backend`（`VK`/`EGL`/`CPU` 等）。

`capture` 返回 base64 编码的 PNG，适合单次截图；`backend` 是实际解码后端，DMA-BUF 路径会显示 `VK` 或 `EGL`，CPU 路径显示 `CPU`。`capture_sdm` 只在请求时采集一帧，MaaFramework 这类截图驱动的控制器应使用它；没有截图请求时 WCAS 不执行像素采集。

`frames.subscribe` 是显式视频流订阅，会按 `fps` 持续在后台采集并写入共享内存。它适合确实需要连续帧的场景，不应作为 MaaFramework 截图的默认路径：这会持续产生 GPU 回读和共享内存拷贝，即使上层没有消费新帧。

SDM 通道正常销毁时会自动 `shm_unlink`。WCAS 启动时还会扫描 `/dev/shm/wcas-sdm-*`，清理创建者 PID 已退出且属于当前用户的遗留段；因此即使 WCAS 被 `SIGKILL`，下一次启动也会回收共享内存。

### 4.3 指针

| 方法               | 参数                                           | 结果                       |
| ------------------ | ---------------------------------------------- | -------------------------- |
| `pointer.move`     | `x`, `y`                                       | `{}`                       |
| `pointer.click`    | `x`, `y`                                       | `{}`                       |
| `pointer.scroll`   | `x`, `y`, `dx`, `dy`                           | `{}`                       |
| `pointer.relative` | `dx`, `dy`                                     | `mode`, `relative_pointer` |
| `pointer.down`     | `x`, `y`, `button?`                            | `{}`                       |
| `pointer.up`       | `button?`                                      | `{}`                       |
| `pointer.drag`     | `from_x`, `from_y`, `to_x`, `to_y`, `hold_ms?` | `{}`                       |

- 坐标为窗口帧坐标；越界会裁剪到窗口范围；
- `button`：`left`（默认）/`right`/`middle`；
- `pointer.relative` 不按任何键，适合 pointer-lock 的 3D 相机；
- `pointer.drag` 等价于“按下 → 分步移动 → 松开”，`hold_ms` 为整个过程时长（默认 0）。

### 4.4 触摸

| 方法         | 参数                 | 结果 |
| ------------ | -------------------- | ---- |
| `touch.down` | `x`, `y`, `contact?` | `{}` |
| `touch.move` | `x`, `y`, `contact?` | `{}` |
| `touch.up`   | `contact?`           | `{}` |

`contact` 默认 0；先 `touch.down`，再 `touch.move`，最后 `touch.up`。

### 4.5 键盘与文本

| 方法       | 参数                | 结果 |
| ---------- | ------------------- | ---- |
| `key`      | `combo`, `hold_ms?` | `{}` |
| `key.down` | `combo`             | `{}` |
| `key.up`   | `combo`             | `{}` |
| `type`     | `text`              | `{}` |

`combo` 用 `+` 或 `-` 分隔，支持：

- 修饰键：`shift`、`ctrl`/`control`、`alt`、`super`/`cmd`/`meta`；
- 普通键可以有多个：`w+a`、`ctrl+w+a`；
- `key` 默认 `hold_ms = 50`，按下后自动释放；
- `key.down` 保持按下，直到匹配的 `key.up`；同一组键可以同时保持多个。

### 4.6 窗口

| 方法            | 参数    | 结果                                                                   |
| --------------- | ------- | ---------------------------------------------------------------------- |
| `window.list`   | 无      | 数组：`index`, `app_id`, `title`, `width`, `height`, `pid`, `selected` |
| `window.select` | `index` | `{}`                                                                   |

## 5. 客户端示例

### Python

```python
import json
import os
import socket
import struct


def connect():
    path = os.path.join(os.environ["XDG_RUNTIME_DIR"], "wcas", "latest")
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.connect(path)
    return sock


def call(sock, method, **params):
    body = json.dumps({"method": method, "params": params}).encode()
    sock.sendall(struct.pack(">I", len(body)) + body)
    header = sock.recv(4)
    size = struct.unpack(">I", header)[0]
    data = b""
    while len(data) < size:
        data += sock.recv(size - len(data))
    return json.loads(data)


sock = connect()
print(call(sock, "hello"))
print(call(sock, "key", combo="w+a"))
print(call(sock, "key.down", combo="w+a"))
call(sock, "key.up", combo="w+a")
```

### 手工调试

```sh
# 先查看 socket
build/Release/wcasctl list

# 用 wcasctl 验证协议是否正常
build/Release/wcasctl hello
build/Release/wcasctl status
```

`wcasctl` 与方法的对应关系：

| `wcasctl` 命令                           | 方法                                                        |
| ---------------------------------------- | ----------------------------------------------------------- |
| `hello` / `status` / `stop`              | 同名方法                                                    |
| `windows` / `select`                     | `window.list` / `window.select`                             |
| `capture` / `capture-sdm`                | `capture` / `capture_sdm`                                   |
| `frames-*`                               | `frames.subscribe` / `frames.unsubscribe` / `frames.status` |
| `move` / `click` / `scroll`              | `pointer.move` / `pointer.click` / `pointer.scroll`         |
| `relative`                               | `pointer.relative`                                          |
| `down` / `up` / `drag`                   | `pointer.down` / `pointer.up` / `pointer.drag`              |
| `touch-down` / `touch-move` / `touch-up` | `touch.down` / `touch.move` / `touch.up`                    |
| `key` / `key-down` / `key-up`            | `key` / `key.down` / `key.up`                               |
| `hold` / `release`                       | `key.down` / `key.up`（别名）                               |
| `type`                                   | `type`                                                      |

## 6. 版本与兼容性

- 当前协议版本：`1`（`hello.protocol`）；
- 新增方法/字段保持向后兼容；不兼容变更会提升版本号；
- 客户端应先调用 `hello` 检查 `protocol` 和 `capabilities`，再使用可选能力（`relative_pointer`、`touch`、`sdm`）。
