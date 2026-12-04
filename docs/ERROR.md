# WCAS Error 架构与 EPCD 选型

> 状态：**2026-12-03 已落地。** WCAS 的公共 `result<T>` 直接使用 `skl::epcd::Result<T>`；失败身份为 `skl::epcd::Error`，成功由 `skl::epcd::Status` / `Result<T>` 表达。

本文沿用 [INTERFACE.md](INTERFACE.md) 的结构：先说明约束，再比较候选方案，最后给出选择理由、代价与使用规则。

## 为什么需要独立的错误系统

WCAS 不是单一进程内的普通库。它同时包含：

- 公共 C++ API（`ComputerUse`、`ControlledApp`、`Controller`）；
- 可替换的 provider（capture、input、window、focus、transport）；
- ABIX Interface 方法表与 module lease；
- 跨线程的 frame pump、FrameBus 和后台 capture；
- 未来可能由独立 DLL / 插件提供的后端；
- 需要跨模块保存、比较、序列化的失败身份。

这些场景对错误系统提出了比“返回一个 int”更高的要求：

1. **身份稳定**：错误值在 provider 卸载、模块重载、跨 DLL 传递后仍然有效；
2. **成功与失败分离**：零初始化、漏赋值和 C ABI 零填充不能变成“成功”；
3. **低层可关闭异常和 RTTI**：ABIX / EPCD 的底层 profile 默认以 `-fno-exceptions -fno-rtti` 构建；
4. **热路径可控**：常见失败路径不能依赖分配、虚函数、字符串或栈展开；
5. **展示可插拔**：错误消息、翻译、条件映射应能由可选 Provider 提供；
6. **生命周期明确**：错误域属于模块实例，模块卸载时不能留下悬空 category 指针；
7. **与 ABIX 配合**：错误 Provider 需要能挂到 ABIX Interface / module lease 上；
8. **可诊断**：既要有稳定的数值身份，也要有可读 fallback 和未来的本地化能力。

WCAS 最终选择 EPCD，是因为它在这些约束上的组合最完整，而不是因为单项性能绝对最快。

## 候选方案

### 1. `errno` / 整数返回码

**优点**

- 成本最低，基本等同于纯函数返回；
- 无分配、无异常、无 RTTI；
- 适合 C ABI 和极底层代码。

**缺点**

- `errno` 是线程局部状态，容易被后续调用覆盖；
- 整数本身没有域、来源和条件语义；
- 无法稳定区分不同模块的同值错误；
- 没有可插拔的消息、翻译和条件映射；
- 失败容易被忽略，成功/失败完全依赖调用约定；
- 跨 DLL / 跨语言传递时没有统一身份。

**结论**：适合作为最底层的错误码，不适合作为 WCAS 公共 API 的失败类型。

### 2. `std::error_code` / `std::error_condition`

**优点**

- C++ 标准库设施，生态熟悉；
- 值语义，支持自定义 `error_category`；
- `error_condition` 提供跨 category 的等价比较；
- 无异常路径，适合库 API。

**缺点**

- `std::error_category` 依赖虚函数和进程内对象生命周期，跨 DLL / 插件边界需要非常小心；
- category 指针、`std::string` 消息和标准库 ABI 让“稳定跨模块身份”变得复杂；
- 成功通常编码为 `value == 0`，仍然存在零值被误判为成功的风险；
- 消息展示与 category 绑死，缺少独立的 Provider / 注册表 / 模块 lease 模型；
- 没有 4 字节 typed status 层，热路径无法在“极轻量”和“带展示”之间分层；
- 不同标准库/编译器的 `error_code` ABI 不是 WCAS 可以依赖的稳定跨 DLL 契约。

**结论**：适合普通 C++ 库，不足以承载 WCAS 的插件化错误域和跨模块生命周期。

### 3. C++ 异常

**优点**

- 语法自然，成功路径几乎零成本；
- 不会强迫每个调用点检查返回值；
- 可以携带任意丰富类型。

**缺点**

- 失败成本随调用栈深度增长，尾部延迟不可控；
- 需要异常处理运行时（通常还涉及 RTTI），和 WCAS/ABIX 的 `-fno-exceptions -fno-rtti` 低层 profile 冲突；
- 跨 C ABI、DLL 边界和插件边界不可移植；
- 控制流隐式，容易在析构、线程和模块卸载路径上出问题；
- 不能作为稳定的 `Error` 身份直接序列化或跨模块保存。

**结论**：不适合作为底层公共错误通道；高层应用可以选择异常，但不能让 WCAS 的核心契约依赖它。

### 4. Boost.Outcome

**优点**

- 显式 value-or-error，支持 monadic 组合；
- 不依赖异常；
- 在 C++ 社区有成熟实践。

**缺点**

- 错误类型 `E` 由调用方决定，本身不提供稳定域、条件、Provider 和注册表；
- `result<T, E>` 的对象尺寸和复制成本取决于 `E` 与实现；
- EPCD benchmark 中，`boost::outcome_v2::result<int, std::error_code>` 的深度传播成本约为纯返回码的 4 倍；
- 需要 Boost 依赖；
- 没有与 ABIX module lease / Provider 生命周期直接对接的模型；
- 跨 DLL 仍需要调用方自行保证 `E` 的 ABI 和展示逻辑一致。

**结论**：是合格的结果容器，但不是完整的错误身份与展示系统。WCAS 曾经使用它，最终把结果容器也替换为 EPCD 的 `Result<T>`。

### 5. `std::expected` / `tl::expected`

**优点**

- 标准方向明确（C++23）或可移植实现；
- 显式 value-or-error，API 简洁；
- 不要求异常。

**缺点**

- 与 Boost.Outcome 类似，只是容器，不提供错误域、条件、Provider 和注册表；
- 错误类型仍是调用方自定义，跨 DLL 需要额外 ABI 约定；
- `std::expected` 的布局和实现随标准库/编译器变化，不适合作为跨模块稳定 ABI；
- 没有模块卸载、Provider 生命周期和本地化接入点；
- C++23 要求会限制部分工具链。

**结论**：适合应用内部，不足以成为 WCAS 的公共错误基础设施。

### 6. Abseil `Status` / `StatusOr`、protobuf `Status`、Folly 等

**优点**

- 生态成熟，常带错误码、消息和可选 payload；
- 适合服务端/大型 C++ 工程；
- 诊断能力通常比裸 `error_code` 强。

**缺点**

- 依赖较重，通常引入字符串、分配、RTTI 或异常策略；
- 错误身份与具体库绑定，跨 DLL / 插件时需要复制整套 ABI 约定；
- 不提供 ABIX module lease 式的 Provider 生命周期；
- 对 `-fno-exceptions`、无 STL 的低层 profile 不友好；
- 消息与错误码的扩展通常不是为“静态表 + 可选 Provider”设计的。

**结论**：适合高层服务，不适合 WCAS 这种需要底层无异常、跨模块、可裁剪的基础层。

### 7. 自研错误码 / 每模块自定义 enum

**优点**

- 完全可控，成本可以做到最低；
- 容易贴合本模块语义。

**缺点**

- 每个模块重复实现消息、条件映射、注册和展示；
- 跨模块比较、翻译和诊断格式不统一；
- Provider 生命周期、线程安全和模块卸载容易各自为政；
- 长期维护成本高，最终仍会收敛出一套“事实标准”。

**结论**：短期简单，长期会重新发明 EPCD，且质量更难保证。

## 横向对比

> “跨 DLL 身份”指错误值本身可以安全保存、复制、序列化，不依赖 Provider 指针或进程内 category 对象。“展示 Provider”指消息/翻译/条件映射可以由可选模块提供。

| 方案                      | 稳定跨 DLL 身份 | 无异常 / 无 RTTI | 展示 Provider | 极轻量 typed | 模块生命周期 |   外部依赖    |
| ------------------------- | :-------------: | :--------------: | :-----------: | :----------: | :----------: | :-----------: |
| `errno` / int             |        ✘        |        ✔         |       ✘       |      ✔       |      ✘       |      无       |
| `std::error_code`         |        ~        |        ✔         |       ~       |      ~       |      ✘       |    标准库     |
| C++ 异常                  |        ✘        |        ✘         |       ✘       |      ✘       |      ✘       |    标准库     |
| Boost.Outcome             |        ~        |        ✔         |       ✘       |      ~       |      ✘       |     Boost     |
| `std::expected` / tl      |        ~        |        ✔         |       ✘       |      ~       |      ✘       | 标准库/第三方 |
| Abseil / protobuf / Folly |        ~        |        ~         |       ~       |      ✘       |      ✘       |     较重      |
| 自研 per-module           |        ~        |        ✔         |       ~       |      ✔       |      ~       |      无       |
| **EPCD**                  |      **✔**      |      **✔**       |     **✔**     |    **✔**     |    **✔**     |    Core 无    |

说明：

- `~` 表示“可以实现，但需要额外 ABI/生命周期约定，或者只能覆盖部分场景”；
- EPCD 的“稳定跨 DLL 身份”来自 16 字节、pointer-free 的 `Error`；
- EPCD 的“展示 Provider”来自固定布局 vtable + `CategoryRegistry`；
- EPCD 的“极轻量 typed”来自 4 字节 `BasicError` / `BasicStatus`；
- EPCD 的“模块生命周期”来自 `EPCD::Interface` 对 ABIX `ModuleLease` 的适配。

## EPCD 的核心设计

### 1. `Error` 永远表示失败

```cpp
struct Error {
    DomainId domain;
    ErrorValue value;
};
```

- `Error` 是稳定的 `{DomainId, ErrorValue}`；
- 不持有 category 指针、字符串或 Provider 对象；
- 默认构造和零初始化都是“未初始化失败”，不是成功；
- `make_error(domain, 0)`、无 domain、`domain::status` 都会归一化为未初始化失败；
- 插件卸载后仍可保存、比较、序列化和跨共享内存传递。

这和 `std::error_code` 的 `value == 0` 成功约定不同：EPCD 把成功从 `Error` 中彻底移走，避免“忘记赋值”或“零填充”被误判为成功。

### 2. 成功属于 `Status` / `Result<T>`

```cpp
Status{};                 // 未初始化失败
Status::success();        // 唯一显式成功
Result<T>{value};         // 成功携带 value
Result<T>{error};         // 失败携带 Error
```

- `Result<void>` 使用保留的 `domain::status` 判别成功；
- `Result<T>` 的失败分支只存 `Error`；
- `Result<T>` 提供 `map` / `and_then`，失败自动传播；
- `BasicStatus<Domain>` 只有 4 字节，适合热路径；
- `Status` / `Error` 是 16 字节，适合跨 DLL 边界。

### 3. 静态错误域：静态表、零分配

WCAS 的 `errc` 域就是这样定义的：

```cpp
#define SKL_WCAS_ERROR_LIST(X) \
    X(no_wayland_session, 0x0001, "No Wayland session is available to proxy into.", \
      ::skl::epcd::GenericCondition::unknown) \
    X(frame_capture_failed, 0x0007, "Reading or decoding the app's rendered frame failed.", \
      ::skl::epcd::GenericCondition::io_error) \
    /* ... */

EPCD_DEFINE_STATIC_DOMAIN(errc, ::skl::epcd::make_skl_domain(0x001, 0x0001),
    "WCAS", SKL_WCAS_ERROR_LIST);
```

生成内容：

- `errc` 枚举；
- `errc_domain` 静态描述；
- 类型安全的 `make_error` / `message` / `to_string` / `find_error`；
- `errc_error`（4 字节 `BasicError`）；
- `errc_status`（4 字节 `BasicStatus`）。

错误表不可变、无分配、任意线程可读；错误消息是未翻译的英文 fallback；未知码映射到 `unknown`，不会静默映射到“无条件”。

### 4. Provider ABI：固定 vtable，失败关闭

EPCD Provider 的必需入口是：

- `descriptor`
- `name`
- `message`
- `default_condition`
- `equivalent`

文本写入调用方提供的 UTF-8 缓冲区，返回所需字节数；缓冲区不足时安全截断。没有 C++ 虚函数、STL 类型或分配器；绑定非法 Provider 时：

- 文本查询返回 0；
- 条件变为 `unknown`；
- 等价比较返回 `false`。

这比 `std::error_category` 的虚函数/对象生命周期模型更适合跨模块边界。

### 5. `CategoryRegistry` 与模块生命周期

`CategoryRegistry<Capacity>` 把稳定 `DomainId` 映射到活动 Provider：

- `add_static` 注册进程级静态域；
- `add` 注册动态 Provider；
- `acquire` 返回带 `ModuleLease` 的句柄；
- `remove` 停止未来查询，但已有句柄继续工作；
- `remove_module` 删除某个 ABIX 模块实例拥有的全部域；
- `describe` 一次性完成 acquire、查询、释放。

EPCD 明确不把注册表当作热更新机制：错误域属于具体模块实例，替换 Provider 意味着卸载并重新加载整个模块。这与 ABIX 的 `begin_unload → wait_for_idle` 排空模型一致，避免“Provider 已卸载但调用仍在进行”的悬空调用。

### 6. 可裁剪的运行时 profile

EPCD 与 ABIX 共享 `SKL_RUNTIME_PROFILE`：

- `stl`：允许 STL 同步/容器/`std::variant`；
- `c`：`Result<T>` 使用自定义 tagged union，不使用 STL 容器/同步；
- 底层默认 `SKL_RUNTIME_NO_EXCEPTIONS=ON`、`SKL_RUNTIME_NO_RTTI=ON`。

WCAS 不需要为了错误系统引入异常、RTTI 或额外运行时。

## 性能证据

EPCD 仓库的 [benchmark](https://github.com/Sukanle/EPCD/blob/main/docs/bench/README.md) 使用同一递归传播链、固定失败、`noinline` 和 `-fno-optimize-sibling-calls`，对比了多种错误机制。以下数据来自其 `docs/bench/README.md`（Intel i7-14700K、GCC 16.2.1、`-O3 -DNDEBUG`、failure 路径、P50）：

| 方案                     | depth 0 | depth 100 | depth 1000 |
| ------------------------ | ------: | --------: | ---------: |
| `plain`（int 返回码）    |    2 ns |     90 ns |     893 ns |
| `errno`                  |    5 ns |     92 ns |     894 ns |
| `std::error_code`        |    2 ns |     89 ns |     892 ns |
| EPCD `BasicStatus`（4B） |    3 ns |     90 ns |     892 ns |
| EPCD `Status`（16B）     |    2 ns |    124 ns |    1184 ns |
| EPCD `Result<T>`         |    3 ns |    185 ns |    2113 ns |
| Boost.Outcome            |    4 ns |    180 ns |    3532 ns |
| C++ 异常                 |  573 ns |  10177 ns |   96472 ns |

关键结论：

- **`BasicStatus` 基本贴着纯返回码**，适合热路径；
- **`Status` 约为纯返回码的 1.3–1.5 倍**，仍保持线性传播；
- **`Result<T>` 是主要成本点**，约 2.2–2.5 倍纯返回码，成本主要来自 24B 返回对象，而不是 `std::variant`；
- **Boost.Outcome 在本次配置下更重**，约 4 倍纯返回码；
- **异常的成本依赖调用栈深度**，失败路径从 573 ns 增长到约 96.5 µs。

边界操作的成本同样在可接受范围：

| 操作                                       |     ns/op |
| ------------------------------------------ | --------: |
| Provider `message`                         |    3–5 ns |
| `CategoryRegistry::describe`（静态）       |  约 15 ns |
| `CategoryRegistry::describe`（动态 lease） |  约 25 ns |
| 无 Provider fallback                       |  约 48 ns |
| `Error` 跨模块复制                         | 约 0.4 ns |

这些数据来自单线程、固定 workload 的微基准，绝对值会受 CPU、编译器、代码布局影响；结论应看斜率、量级和稳定方向，而不是单个数字。WCAS 采用“热路径优先 `BasicStatus`/`Status`，公共 value-or-error 使用 `Result<T>`”的分层策略。

## 为什么最终选择 EPCD

### 1. 它解决的是“错误身份”，不只是“返回结果”

`std::error_code`、Boost.Outcome、`std::expected` 都能表达 value-or-error，但都不定义跨模块的错误身份。EPCD 的 `Error` 是 pointer-free 的 16 字节稳定值，可以跨 DLL、跨共享内存、跨模块持久化；Provider 卸载不会让已保存的错误失效。

### 2. 成功/失败语义更安全

`Error` 没有 `ok()`，也没有成功哨兵；默认值和零填充都是失败。成功必须显式 `Status::success()`。这对 C ABI、共享内存和“忘记赋值”的场景更安全。

### 3. 分层性能满足不同路径

- 热路径：`BasicStatus<Domain>` / `BasicError<Domain>`，4 字节；
- 公共边界：`Status` / `Error`，16 字节；
- value-or-error：`Result<T>`，例如 STL profile 下的 `Result<int>` 约 24 字节。

WCAS 不需要在所有地方都付出 `Result<T>` 的复制成本，也不需要为了性能放弃统一错误模型。

### 4. Provider 模型适合插件化

固定布局 vtable + 调用方缓冲区 + 失败关闭，避免了 `std::error_category` 的虚函数 ABI、对象生命周期和跨 DLL category 指针问题。静态域零分配；动态 Provider 通过 `CategoryRegistry` 和 ABIX `ModuleLease` 管理生命周期。

### 5. 与 ABIX / SKL 生态一致

WCAS 已经用 ABIX Interface 组织 capture、input、window、transport 等 provider。EPCD 的 `EPCD::Interface` 把错误 Provider 适配为 ABIX Interface 方法表，并复用 ABIX 的模块加载/排空机制。错误系统不需要另造一套插件生命周期。

### 6. 构建约束匹配

EPCD Core 不依赖 ABIX 或 SICU，底层默认关闭异常和 RTTI，并提供 `stl` / `c` 两种 profile。它可以在 WCAS 的底层构建约束内工作，而 Abseil/异常/重量级 Status 方案通常要求相反的运行时假设。

### 7. 成本可接受，且有可复现数据

`BasicStatus` 基本贴着纯返回码；`Status` 约 1.3–1.5 倍；`Result<T>` 约 2.2–2.5 倍。Provider 消息和 registry 查询在个位到几十纳秒。对于 WCAS 的调用频率，这些成本可控，并且可以通过分层避免把 `Result<T>` 放进最深的传播链。

## 代价与限制

选择 EPCD 不是没有成本：

1. **不是行业标准** EPCD 是 SKL 生态自有协议，生态和资料少于 `std::error_code` / `std::expected`。新贡献者需要学习 DomainId、静态域宏和 Provider 生命周期。

2. **DomainId 唯一性是约定** EPCD 不维护全局 module ID 注册表；SKL 生态依靠约定分配。WCAS 固定使用 `make_skl_domain(0x001, 0x0001)`，现有数值不能重新编号。

3. **`Result<T>` 不是热路径首选** 在 EPCD benchmark 中 `Result<T>` 约为纯返回码的 2.2–2.5 倍。深层传播应优先 `BasicStatus` / `Status` + out 参数，或把 `Result<T>` 限制在 API 边界。

4. **`Error` 不携带富上下文** 文件、行号、回溯和参数属于 Diagnostic 层；当前 WCAS 只使用稳定错误码和英文 fallback。`ErasedError` 可以承载进程内富 payload，但不是持久化身份。

5. **本地化尚未接入** EPCD 的 `message` 是未翻译英文 fallback，翻译属于 SICU。当前 WCAS 的 `error_message()` 直接使用静态表或数字格式。

6. **注册表不是热更新机制** 替换错误 Provider 需要卸载并重新加载模块。这对稳定性有好处，但不适合“运行时热插拔单个错误类别”。

7. **Benchmark 有边界** 已测数据是单线程微基准，未覆盖 registry 锁竞争、真实 `dlopen`/`dlsym`、SICU 翻译和所有平台；动态 lease 的真实 loader pin/unpin 成本会更高。

8. **Provider 生命周期仍需遵守规则** Provider 对象或拥有它的模块 lease 必须比 proxy 活得更久；保存的 `Error` 不会让 Provider 保持存活。

## WCAS 中的使用规则

### 失败用 `Error`

```cpp
skl::epcd::Error code(errc value) {
    return make_error(value);
}

result<cv::Mat> capture() {
    if (!source) return code(errc::frame_capture_failed);
    return source->capture();
}
```

### 成功用 `Status::success()` 或值

```cpp
result<void> focus() {
    if (!window) return code(errc::unspecified);
    apply_focus(window);
    return skl::epcd::Status::success();
}

result<int> duplicate(int fd) {
    const int copy = ::dup(fd);
    if (copy < 0) return from_std_errc(std::errc::io_error);
    return copy;
}
```

### 公共 API 使用 `result<T>`

```cpp
template<typename T>
using result = skl::epcd::Result<T>;
```

WCAS 不再使用 `boost::outcome_v2::result`。调用方通过 `has_value()` / `operator bool` 判断成功，通过 `value()` 取值，通过 `error()` 取失败身份。

### 错误消息走统一入口

```cpp
std::string error_message(const skl::epcd::Error &error);
```

WCAS 域的 `Error` 使用静态表；std-compat 错误保留原始 OS 错误值；未知域回退为稳定的数字格式。

### 条件映射

静态域通过 `GenericCondition` 提供粗粒度分类：

- `frame_capture_failed` → `io_error`
- `native_wayland_timeout` → `timed_out`
- `feature_not_implemented` → `not_supported`
- `socket_bind_failed` → `address_in_use`

跨域等价比较仍应通过 Provider 的 `equivalent` 能力完成，而不是直接比较 `Error` 与 `ErrorCondition`。

## 决策总结

| 需求             | EPCD 的对应能力                             |
| ---------------- | ------------------------------------------- |
| 跨 DLL 稳定身份  | 16 字节 pointer-free `Error`                |
| 成功/失败防误判  | `Error` 永远失败；显式 `Status::success()`  |
| 热路径低开销     | 4 字节 `BasicError` / `BasicStatus`         |
| value-or-error   | `Result<T>` / `Result<void>`                |
| 零分配静态错误表 | `EPCD_DEFINE_STATIC_DOMAIN`                 |
| 可插拔消息/翻译  | Provider vtable + `CategoryRegistry`        |
| 模块生命周期     | `EPCD::Interface` + ABIX `ModuleLease`      |
| 无异常/无 RTTI   | 底层 profile 默认关闭异常与 RTTI            |
| 跨模块低成本复制 | `Error` 复制约 0.4 ns（benchmark 环境）     |
| 可演进的诊断     | `ErasedError` / Diagnostic / SICU（后续层） |

EPCD 不是“最快的单一方案”，但它是把这些要求同时满足得最完整的方案：错误身份稳定、成功语义安全、热路径可裁剪、Provider 可插拔、模块生命周期与 ABIX 一致。对 WCAS 这种需要长期演进、跨模块组合和可选后端的项目，这比单纯追求某个微基准的绝对延迟更重要。

## 参考资料

- WCAS Interface 架构：[INTERFACE.md](INTERFACE.md)
- WCAS 错误域与注册：[`include/SKL/WCAS/Error.h`](../include/SKL/WCAS/Error.h)、[`src/SKL/WCAS/Error.cpp`](../src/SKL/WCAS/Error.cpp)
- WCAS 结果类型：[`include/SKL/WCAS/Types.h`](../include/SKL/WCAS/Types.h)
- EPCD 项目：<https://github.com/Sukanle/EPCD>
- EPCD 中文 README：<https://github.com/Sukanle/EPCD/blob/main/README_ZH.md>
- EPCD 错误路径 benchmark：<https://github.com/Sukanle/EPCD/blob/main/docs/bench/README.md>
- ABIX 项目：<https://github.com/Sukanle/ABIX>
