# DMA-BUF 采集

本文说明 WCAS 如何把目标窗口提交的缓冲区变成一张 PNG/`skl::wcas::Image`，重点在 DMA-BUF 的 **后端选择、能力协商与回退**。

> 实现层：`ControlledApp::capture()` 通过 `CaptureInfo` / `CaptureSource` 接口委托给 `AutoCaptureSource`（`src/skl/wcas/harness/capture_source.cpp`）；`CaptureKind` 是公开的后端选择，具体 shm / DMA-BUF / KMS / grim / X11 回退在 source 内部完成。

> DMA-BUF 解码层：`DMABufDecoder`（`src/skl/wcas/proxy/dmabuf_decoder.h`）提供 Auto / Vulkan / EGL / mmap providers；`capture_dmabuf_plane()` 绑定一次 `AutoDecoder`，按 `WCAS_DMABUF_BACKEND` 与格式/modifier 能力选择解码器。

## 两类缓冲区

- **`wl_shm`** —— 客户端共享内存，ARGB8888/XRGB8888，CPU 直接 `mmap` 逐行读。简单、无 GPU 依赖。第四字节对 XRGB 是“don't care”，WCAS 解码时忽略它，输出不透明 BGR。
- **`DMA-BUF`** —— 游戏/合成器路径。真实布局由 **DRM modifier** 描述：可能是厂商 tiled / block-linear，甚至带**帧缓冲压缩**（NVIDIA modifier 的 `c` 字段非零）。**不能**把它当成紧凑线性像素数组来读。

## 后端选择

`WCAS_DMABUF_BACKEND=auto|vulkan|egl`（默认 `auto`）。

| 值       | 行为                                                                                                              |
| -------- | ----------------------------------------------------------------------------------------------------------------- |
| `vulkan` | 只用 Vulkan 导入路径                                                                                              |
| `egl`    | 只用 EGL/GBM 导入路径；失败即失败，不回退                                                                         |
| `auto`   | **EGL 优先**：EGL 广播了格式+modifier → EGL；否则 Vulkan 支持/线性 → Vulkan；再否则线性 mmap；都不支持 → 明确拒绝 |

`auto` 的判定逻辑（`proxy/vulkan_dmabuf.cpp`）：

```text
egl_selected = (backend==egl)
            || (backend==auto && egl 可用 && egl 广播该格式+modifier)

vulkan_legal = (backend==vulkan)
            || (backend==auto && (modifier 线性 || vulkan 声明支持该 modifier))

顺序：
  EGL → Vulkan → 线性 mmap → 明确拒绝
```

EGL 作为截图首选，是因为它和合成器使用同一条 GBM/DRM 导入路径，对厂商压缩 modifier 的覆盖通常更完整；Vulkan 的 modifier 列表按设备/驱动/usage 逐项变化，不能假定“扩展存在 = 布局可用”。

两条路都不满足、且 modifier 非线性时，**明确拒绝**而不是把垃圾当成功截图。

## 能力查询（不是猜测）

- **Vulkan**：`vkGetPhysicalDeviceImageFormatProperties2` + `VkPhysicalDeviceImageDrmFormatModifierInfoEXT`，检查 `(format, modifier, TRANSFER_SRC)` 组合是否被设备支持。
- **EGL**：`eglQueryDmaBufFormatsEXT` / `eglQueryDmaBufModifiersEXT`（来自 `EGL_EXT_image_dma_buf_import_modifiers`），检查该格式与 modifier 是否被广播。

关键认识：**`vkCreateImage` 或 DMA-BUF 导入成功 ≠ 像素正确。** 驱动可以接受一个它并不列出支持的 modifier，然后按错的布局解码，得到“像截图但花屏”的结果。因此 Vulkan 路径对未被声明支持的 modifier 会标 `modifier_supported=NO | pixels=unverified`，而不是谎称“OK”。

### 统一能力表

`Private/Proxy/Linux/DMABUF/Capability.h` 把 EGL 与 Vulkan 的能力合并为：

```cpp
struct SurfaceCapability {
    bool egl_import, egl_sample, egl_convert;
    bool vulkan_import, vulkan_sample;
    bool cpu_convert;
    bool conversion_supported;
};
```

- 以 `(fourcc, plane_count, plane0..3 modifier)` 为键缓存；
- EGL 的 import/sample/convert 与 Vulkan 的 import/sample 分开记录；
- 失败结果也缓存，避免每帧重复查询驱动；
- `auto` 使用能力表选择 EGL → Vulkan → 线性 mmap，而不是每帧临时探测；
- 强制 `WCAS_DMABUF_BACKEND=vulkan` 仍会绕过 EGL 优先，只适合诊断。

### 多 GPU 与 EGL 设备选择

平台设备抽象：

- `Private/NativeBuf/NativeDevice.h`
  - `NativeDeviceKind`（DRM render node / IOSurface device / D3D adapter）
  - `NativeDevice`（id、path、vendor/device id）
  - `DeviceProvider`（`enumerate()` / `device_for(buffer)`）
- `Private/NativeBuf/Linux/DMABufDevice.{h,cpp}`
  - 通过 `drmGetDevices2` 枚举 render node；
  - 通过 `DRM_IOCTL_PRIME_FD_TO_HANDLE` 判断哪些 DRM 设备可以导入该 DMA-BUF；
  - 不把 Linux 细节暴露给 EGL/Vulkan 调用方。

EGL 侧：

- 每个 render node 一个独立的 `EglDevice`（display/context/能力/shader）；
- `NativeBufDesc::device` 记录捕获时解析出的设备；
- `egl_dmabuf_surface_capability()` 会按“提示设备优先，其他 render node 依次尝试”的顺序寻找真正能 import/sample/convert 的设备；
- `egl_read_dmabuf()` 使用同一选择结果，避免固定绑定到第一个 GPU。

Vulkan 侧：

- 仍使用单个默认 discrete physical device；
- 启动时通过 `VK_EXT_physical_device_drm` 记录其 DRM render major/minor；
- `NativeBufDesc::device` 与默认设备不一致时，Vulkan 能力探测直接返回 false，交给 EGL/CPU；
- 尚未实现 Vulkan 多 physical-device 动态绑定。

限制：

- `PRIME_FD_TO_HANDLE` 只能证明“该设备能导入”，不一定能唯一证明“该设备是 producer”；
- 最终仍以 EGL/Vulkan 的实际 import/sample/convert 能力为准；
- 跨厂商 EGL 初始化必须成功（例如 Intel EGL 在某些 GBM/配置下可能没有可用 ES2 config）；
- 仍需要真实的多平面 producer 做像素级校验。

## 为什么需要 EGL 后端

NVIDIA 的帧缓冲压缩 surface（block-linear + `c != 0`）在 **Vulkan** 上： modifier 不在设备列表里，`transfer_src`/`sampled` 能力均为否 —— 于是 `vkCmdCopyImageToBuffer` 在没有受支持保证的布局上解码，产生固定的块状纹理（花屏）。

同一个 surface 走 **EGL/GBM**（合成器自身用的路径）可以被正确解释。这里不是“EGL 更懂压缩”，而是 NVIDIA 对 EGL 导入提供了可用路径，对当前 Vulkan `VK_EXT_image_drm_format_modifier` 组合没有。EGL 后端因此是**兼容性路径**，也是截图场景的默认优先路径。

## 跨厂商后端差异与 EGL 优先

DMA-BUF modifier 由 Linux DRM UAPI 定义，但“能否正确导入/采样/回读”由用户态 GPU 驱动决定。NVIDIA、AMD、Intel 的实现并不对称，因此 `auto` 统一采用 **EGL 优先**。

### NVIDIA

已知最明确的案例是帧缓冲压缩 modifier：

- Gamescope #492 的调试输出中，EGL/Weston 广播 `0x0300000000e08010..15`，而 Vulkan/Gamescope 只广播 `0x...606010..15`；
- NVIDIA 工程师在评论中确认：**“Vulkan doesn't advertise compressed DRM format modifiers”**；
- `0x0300000000e08014` 按 `DRM_FORMAT_MOD_NVIDIA_BLOCK_LINEAR_2D` 解码为 `c=1`（lossless framebuffer compression）、`k=8`（Turing compressed page kind）、`g=2`（Turing+）、`h=4`、`s=1`；
- 本仓库实测该 modifier 在 Vulkan 查询中对 `TRANSFER_SRC`/`SAMPLED`/`COLOR_ATTACHMENT`/`TRANSFER_DST` 全部返回 `VK_ERROR_FORMAT_NOT_SUPPORTED`，但 `vkCreateImage` 仍成功并返回错误像素。

相关公开记录：

- [Gamescope #492](https://github.com/ValveSoftware/gamescope/issues/492)
- [NVIDIA: Request for Gamescope and VK_EXT_image_drm_format_modifier](https://forums.developer.nvidia.com/t/request-for-gamescope-and-the-vk-ext-image-drm-format-modifier/208614)
- [NVIDIA: EGL DMA-BUF export reports incorrect block height](https://forums.developer.nvidia.com/t/615-78-08-rtx-spark-n1x-egl-dma-buf-export-reports-incorrect-block-height-on-aarch64/389828)

### AMD

AMD 的 Vulkan 实现按驱动分化：

- **RADV**（Mesa）实现了 `VK_EXT_image_drm_format_modifier`；
- **AMDVLK**（AMD 官方开源用户态）长期缺少该扩展，见 [AMDVLK #317](https://github.com/GPUOpen-Drivers/AMDVLK/issues/317)；
- RADV 的 DCC/tiled modifier 支持按 GPU 代际和 usage 变化，Mesa 仍在持续修 DCC/导入相关问题（例如 Mesa release notes 中的 RADV DCC 修复）。

目前没有发现与 NVIDIA `0x0300000000e08014` 完全等价的“EGL 有、Vulkan 完全没有”广泛公开案例；但“modifier 支持随驱动/GPU/usage 不同”这一风险同样存在，所以 EGL 优先仍是更稳的截图策略。

### Intel

Intel ANV 也实现了 `VK_EXT_image_drm_format_modifier`，并支持 CCS（Color Control Surface）等压缩 modifier，但相关路径同样有持续修复：

- Mesa 26.1.8 / 26.2.1 release notes：
  - `anv: Refactor check on CCS modifiers`
  - `anv: Set dedicated_only feature bit for CCS modifiers`
  - `iris: Fix an assertion when importing dmabuf`

来源：[Mesa 26.1.8](https://docs.mesa3d.org/relnotes/26.1.8.html)、[Mesa 26.2.1](https://docs.mesa3d.org/relnotes/26.2.1.html)。

这说明 Intel 的 CCS/外部内存导入也存在“格式、modifier、usage、dedicated allocation”组合约束。它不像 NVIDIA 那样普遍缺失压缩 modifier，但不能假设所有 CCS modifier 在所有代际上都可 `TRANSFER_SRC`。

### 统一策略

```text
截图（CPU 读回）：
  EGL/GBM（优先，覆盖合成器同款压缩布局）
    → Vulkan（EGL 不支持时）
    → 线性 mmap（仅线性 RGB）
    → 明确失败 / compositor 回退
```

原则：

1. **EGL 优先，而不是 Vulkan 优先。** 截图是“把合成器已经能显示的 Surface 读回来”，EGL/GBM 与合成器路径一致，厂商压缩布局覆盖通常更完整。
2. **Vulkan 必须逐 modifier/usage 查询。** 扩展存在、`vkCreateImage` 成功都不代表像素正确。
3. **未声明支持的 modifier 不得返回“成功”像素。** 应拒绝或回退 EGL/合成器。
4. **不跨设备复用能力表。** modifier 支持与具体 GPU、驱动版本绑定。

### 两条读回路径

- **Vulkan**：`vkCmdCopyImageToBuffer` → host-visible staging → CPU 解码。
- **EGL**：`eglCreateImageKHR`（带 plane 的 fd/offset/pitch/modifier）→ `glEGLImageTargetTexture2DOES` → FBO → `glReadPixels(GL_RGBA)`。 EGLImage 把源缓冲区首行映射为 GL texel row 0，所以读回**不需要额外上下翻转**；读回是逻辑 RGBA，解码走 `R,G,B,A` 分支。

导入**不复制**整张图（零拷贝导入）；但截图要交给 CPU 则必然有一次 GPU→CPU 读回，两种后端都一样。

### 多平面 YUV

多平面 DMA-BUF 不再走旧的单平面 `DMABufDescriptor`，而是由 `NativeBuf` 保留 per-plane fd/offset/stride/modifier，`decode_native()` 直接选择 EGL：

```text
NativeBuf (NV12/NV21/I420/P010/...)
    → eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT, plane0..planeN)
    → glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES)
    → GLES2 samplerExternalOES shader
    → FBO + glReadPixels(RGBA)
```

- 支持 2–4 plane 的 YUV 格式：NV12/NV21、I420、YUV422、YUV444、P010；
- EGL 转换路径按优先级：
  - **显式 shader 矩阵**：色彩元数据已知且驱动支持单平面导入时，每个 plane 作为独立 `GL_TEXTURE_EXTERNAL_OES` 纹理（R8/RG88/R16/RG32），在 fragment shader 中完成 range、matrix 与 chroma siting；
  - 否则回退到驱动 `samplerExternalOES`，由驱动完成 YUV→RGB；
  - 再回退到 CPU 显式转换（linear/mappable）；
- 本机 NVIDIA 实测：
  - 显式路径 NV12/NV21/I420/YUV422/YUV444 与 CPU 转换逐像素误差 ≤ 1；
  - NV12 的 cosited 与 midpoint 两种 chroma siting 均已覆盖；
  - YUV422 即使驱动未广播组合格式，也能通过单平面 R8 导入解码；
  - P010 显式路径（R16/RG32）已实现，但 GBM 无法分配 P010 源，尚未做像素级验证；
- 显式路径要求 `R8`/`RG88`/`R16`/`RG32` 与 `GL_OES_EGL_image_external` 可用，任一不满足时自动回退；
- 具体格式是否可用由驱动广播与单平面导入能力共同决定。Intel Mesa EGL 广播 NV12/NV21/I420/YUV422/YUV444/P010，但本机 Intel EGL 无可用 ES2 config，未做真机验证；
- WCAS 的 EGL 后端按 render node 注册独立 display/context；`NativeBufDesc::device` 作为提示优先，其他节点按实际 import/sample/convert 能力回退；
- 能力按 `(device.id, fourcc, plane_count, plane0..3.modifier, color_space, color_range, chroma_siting)` 缓存，失败结果也缓存，避免每帧重复查询；显式矩阵能力依赖色彩元数据，因此元数据也是缓存键的一部分；
- Vulkan 多平面路径：使用 `VK_KHR_sampler_ycbcr_conversion` 特性导入 `VkImage`，按 plane copy 到 staging，再走 CPU 显式转换；需要单一共享 fd、色彩元数据和 `samplerYcbcrConversion` 特性；
- CPU 显式转换使用 `NativeBufDesc` 的 `color_space` / `color_range` / `chroma_siting`，支持 BT.601/709/2020、Limited/Full、cosited/midpoint；
- 真实色彩元数据来源是 Wayland `wp_color_representation_v1`（staging）：
  - 客户端通过 `wp_color_representation_surface_v1.set_coefficients_and_range` 声明 matrix coefficients 与 range；
  - `set_chroma_location` 声明 4:2:0 色度位置；
  - 代理在 `wl_surface.commit` 时把这些值快照进 `NativeBufDesc`，与协议的双缓冲语义一致；
  - 只映射显式转换器实际支持的组合：BT.709 / BT.601 / BT.2020、Limited / Full、type_1（midpoint）/ type_2（cosited）；
  - identity、FCC、SMPTE 240、BT.2020-CL、ICtCp 以及混合/垂直偏移 1 的 chroma 布局保持 `Unknown`，不会近似猜测；
  - 该协议为 staging，且需要合成器与客户端同时支持；未声明时字段保持 `Unknown`；
  - DRM/KMS 帧缓冲不携带逐 buffer 的 matrix/range，KMS 回退按 RGB 处理，不能从 FD 反推；
- 环境变量只填充协议未声明的字段，不会覆盖客户端通过协议声明的值：

```text
WCAS_YUV_COLOR_SPACE=bt601|bt709|bt2020
WCAS_YUV_COLOR_RANGE=limited|full
WCAS_YUV_CHROMA_SITING=cosited|midpoint
```

- 未被驱动广播且无法 CPU 映射的格式明确失败，不会回退到错误的单平面读取。

### 色彩元数据的限制

以下几点是当前实现明确暴露的限制，不应被理解为已完整解决：

- **`wp_color_representation_v1` 仍是 Wayland staging 协议。** 只有合成器广播该 global、且客户端主动声明时，WCAS 才能拿到真实元数据；任一方不支持时字段保持 `Unknown`，只能依赖 `WCAS_YUV_COLOR_SPACE` / `WCAS_YUV_COLOR_RANGE` / `WCAS_YUV_CHROMA_SITING` 环境变量手工指定。
- **DRM/KMS 帧缓冲没有逐 buffer 的 matrix/range。** KMS 回退（libdrmtap）只能按 RGB 处理，无法从 DMA-BUF FD 反推色彩空间；KMS 路径不会自动获得正确的 YUV 矩阵。
- **只映射 CPU 显式转换器真正实现的矩阵。** 当前支持 BT.601 / BT.709 / BT.2020。BT.2020-CL、ICtCp、identity、FCC、SMPTE 240 等保持 `Unknown`，不会近似映射；这些 surface 会回退到驱动/CPU 的可用路径或明确失败。
- **没有真实 compositor 的端到端验证。** 本环境没有真实广播 `wp_color_representation_v1` 的合成器，因此该协议目前只做了**协议级集成测试**（fake compositor over socketpair），不是真实桌面环境的端到端验证。真实 compositor + 客户端组合仍需实测。

## 合成器回退（窗口对齐）

窗口自身的缓冲区经 Vulkan 与 EGL 都无法解码时，`auto` 回退到合成结果：

- 多平面 Surface 在尝试导入前先查询 `SurfaceCapability`；`conversion_supported=false` 时直接返回失败，不再每帧重试；
- capture source 随后走 compositor screencopy / KMS / grim 的窗口对齐回退。

1. 取窗口尺寸（`frame_size()`）与标题；
2. 用 `swaymsg` → `hyprctl` → `xdotool` 求窗口矩形（`find_window_position_by_size_and_title`）；
3. `grim -g x,y WxH`（合成器**布局坐标**，输出缩放安全）优先，其次 KMS 裁剪（进程内 libdrmtap）。

回退是**窗口对齐**的：不会返回整屏或多显示器拼接。注意 KMS 裁剪按**物理像素**，缩放非 1:1 时可能与布局矩形不一致，因此 grim 优先。

## 计时（默认关闭）

`WCAS_CAPTURE_TIMING=1` 时，每次成功采集打印：

```
[wcas] capture timing: backend=egl|vulkan|cpu  <ms>  <WxH>
```

直接写 stderr、故意不参与日志去重。用于对比各后端延迟，不代表像素正确性。

## 环境变量

| 变量                           |  默认  | 说明                                                            |
| ------------------------------ | :----: | --------------------------------------------------------------- |
| `WCAS_DMABUF_BACKEND`          | `auto` | `auto` / `vulkan` / `egl`                                       |
| `WCAS_CAPTURE_TIMING`          |   关   | 设 `1` 打开每次采集的计时日志                                   |
| `WCAS_DMABUF_ALLOW_UNVERIFIED` |   关   | 允许强制 Vulkan 返回未声明 modifier 的 `pixels=unverified` 像素 |
| `WCAS_YUV_COLOR_SPACE`         |   空   | 协议未声明时填充：`bt601` / `bt709` / `bt2020`                  |
| `WCAS_YUV_COLOR_RANGE`         |   空   | 协议未声明时填充：`limited` / `full`                            |
| `WCAS_YUV_CHROMA_SITING`       |   空   | 协议未声明时填充：`cosited` / `midpoint`                        |

## 验证状态

- 普通线性 RGB DMA-BUF：EGL/Vulkan/CPU 路径，测试覆盖。
- NV12/NV21/I420/YUV422/YUV444 多平面：EGL 显式 shader 矩阵路径；NVIDIA 上以 GBM 线性测试源与 CPU 转换逐像素校验（误差 ≤1），`wcas-dmabuf-egl-yuv` 覆盖 NV12 cosited/midpoint 与 YUV422。
- P010：EGL external texture 路径可用；显式矩阵路径已实现（R16/RG32），但本机 GBM 无法分配 P010 源，像素校验待补。
- YUV422/YUV444：NVIDIA EGL 未广播组合格式，但单平面 R8 导入可用，显式路径仍能解码；Intel Mesa EGL 广播组合格式，当前环境无可用 ES2 config，未做真机验证。
- NVIDIA 压缩 DMA-BUF：`auto` 路由到 EGL；实测 3D 游戏截图与合成器（`grim`）一致。
- 未被任何后端声明支持的布局：明确拒绝，不输出花屏。
- 窗口缓冲不可解码：窗口对齐回退到合成器截图。

### 实验性：真实 producer 与测试源

真实 producer（尤其是压缩/厂商私有 modifier）的端到端像素校验仍不可移植：

- 需要一个真实产生 NV12/I420/YUV422/YUV444 DMA-BUF 的 producer，或
- 一个可导出 Vulkan/GBM YUV Surface 的测试源，并且该 Surface 的 modifier/plane layout 可被 WCAS 重新导入。

当前 NVIDIA / AMD / Intel 的公开 Vulkan 能力描述中，没有可直接用于构造这类测试源的通用导出/查询特性：

- 没有跨厂商统一的“从 VkImage 导出多平面 YUV DMA-BUF”测试接口；
- 没有可靠方式从 DMA-BUF FD 反查 producer 的 YUV/色彩元数据；
- 各驱动对多平面 modifier、plane layout、`samplerYcbcrConversion` 的支持组合不一致。

因此以下能力标记为 **实验性**：

- Vulkan YCbCr import + plane copy；
- EGL P010 显式矩阵与压缩/厂商私有 modifier；
- 真实多平面 producer 的像素级正确性；
- 真实 compositor 的 `wp_color_representation_v1` 端到端验证。

已完成的验证只覆盖：

- 合成 linear memfd 的 CPU YUV 转换（NV12/I420、颜色矩阵、EGL 失败回退）；
- GBM 线性 NV12/YUV422 的 EGL 显式矩阵与 CPU 转换逐像素对比（NV12 覆盖 cosited/midpoint）；
- `wp_color_representation_v1` 的协议级集成测试（fake compositor over socketpair）；
- 驱动能力查询与安全拒绝/回退路径。

未完成：

- 真实广播 `wp_color_representation_v1` 的合成器 + 客户端端到端验证；
- P010 显式矩阵的真实像素校验；
- 真实 producer / 压缩 Surface 的端到端校验。

生产环境仍应以 `auto`（EGL 优先）+ compositor screencopy 回退为准；不要仅凭“import 成功”认定像素正确。
