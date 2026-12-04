# AGENTS.md — 头文件与包含顺序约束

## 适用范围

本约束适用于仓库内所有 C/C++ 源文件与头文件，包括 `src/`、`include/`、`tests/`、`demos/`、`tools/` 及各子项目。

## 强制约束

1. **C 语言头一律使用 C 形式（`.h`）**，禁止使用 C++ 的 C 头包装形式：
   - 使用 `<stdint.h>`、`<stddef.h>`、`<stdbool.h>`、`<stdatomic.h>`、`<string.h>`、`<math.h>`、`<assert.h>`、`<time.h>`、`<stdio.h>`、`<stdlib.h>`。
   - 禁止 `<cstdint>`、`<cstddef>`、`<cstring>`、`<cmath>`、`<cassert>`、`<ctime>`、`<cstdio>`、`<cstdlib>`。
2. **固定宽度整数必须来自 `<stdint.h>`**：二进制/ABI/序列化/协议相关数据使用 `int8_t`、`uint8_t`、`int16_t`、`uint16_t`、`int32_t`、`uint32_t`、`int64_t`、`uint64_t`、`intptr_t`、`uintptr_t`、`size_t` 等，禁止用 `long`、`unsigned int` 等宽度不确定的裸类型表达固定宽度语义。需要这些类型时必须显式包含 `<stdint.h>`，不得依赖其他头间接引入。
3. **C 头与 C++ 头之间必须用空行隔离**：C 头单独成组，其后空一行再写 C++ 头，二者不得混排。

## 头文件排列格式

自上而下按下列分组排列，组与组之间**恰好空一行**；组内保持稳定顺序，建议按字典序。

```
C 语言头（.h 形式，如 stdint.h、stddef.h、string.h）
<空行>
C++ 头（无 .h，如 memory、optional、string、vector）
<空行>
平台头（Windows、POSIX、macOS、Linux 等）
<空行>
第三方依赖（ABIX、Boost、OpenCV、fmt、SDL 等）
<空行>
WCAS 公开头
<空行>
WCAS 私有头
```

各分组说明：

| 分组        | 内容与示例                                                                                                                                            |
| ----------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| C 语言头    | `<stdint.h>`、`<stddef.h>`、`<string.h>`、`<assert.h>`                                                                                                |
| C++ 头      | `<algorithm>`、`<memory>`、`<optional>`、`<string>`、`<vector>`                                                                                       |
| 平台头      | Windows：`<windows.h>`、`<winsock2.h>`；POSIX：`<unistd.h>`、`<pthread.h>`、`<sys/mman.h>`；macOS：`<mach/mach.h>`；Linux：`<linux/...>`、`<X11/...>` |
| 第三方依赖  | `"SKL/ABIX/..."`、`"boost/..."`、`"opencv2/..."`、`"fmt/..."`、`"SDL3/..."`                                                                           |
| WCAS 公开头 | `"SKL/WCAS/API.h"`、`"SKL/WCAS/Controller.h"` 等非 `Private/` 路径                                                                                    |
| WCAS 私有头 | `"SKL/WCAS/Private/..."`                                                                                                                              |

补充规则：

- 系统/平台/第三方头使用尖括号，仓库内 WCAS 头使用双引号。
- 平台头内部若存在强制先后关系（例如 `winsock2.h` 必须先于 `windows.h`），以平台要求为准。
- 每个分组只出现一次；不得在后续分组中再次夹入前面分组的头文件。
- `.clang-format` 已设置 `SortIncludes: Never`，顺序由人工维护，不依赖格式化工具自动排序。

## 示例

```cpp
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

#include "SKL/ABIX/Model/ABI.h"
#include "SKL/EPCD/Core/Result.h"
#include "fmt/base.h"
#include "opencv2/core.hpp"

#include "SKL/WCAS/API.h"
#include "SKL/WCAS/Controller.h"

#include "SKL/WCAS/Private/Debug.h"
#include "SKL/WCAS/Private/Proxy/Linux/Conn.h"
```

## 检查清单

提交前逐项确认：

- [ ] 没有 `<cstdint>`、`<cstring>`、`<cmath>` 等 C++ 形式的 C 头。
- [ ] 使用固定宽度整数时已显式包含 `<stdint.h>`。
- [ ] C 头与 C++ 头之间有空行隔离。
- [ ] 分组顺序为：C 头 → C++ 头 → 平台头 → 第三方依赖 → WCAS 公开头 → WCAS 私有头。
- [ ] 分组之间各有一个空行，组内无混排。

## 自动整理

`scripts/repo/normalize_includes.py` 按上述规则批量整理包含块，并自动完成 C++ C 头到 C 头的替换、`std::` 限定符清理和 `<stdint.h>` 补全：

```bash
python3 scripts/repo/normalize_includes.py --check        # 检查
python3 scripts/repo/normalize_includes.py --diff         # 查看差异
python3 scripts/repo/normalize_includes.py --write        # 写入
python3 scripts/repo/normalize_includes.py --write include src tests
python3 scripts/repo/normalize_includes.py --headers-only --write
```

脚本默认跳过 `dependencies/`、`demos/game/third_party/`、`memory/archive/` 和构建目录，不修改第三方源码。

平台头可能定义与项目代码冲突的宏（例如 Xlib 的 `Status`、XInput 的 `COUNT`），此时应在对应平台头分组内用 `#undef` 解除，而不是把平台头移出规定顺序。
