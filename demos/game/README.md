# WCAS game demo

用于 WCAS 截图、窗口捕获、输入注入和多窗口测试的最小 3D 演示程序。

支持：

- OpenGL
- Vulkan
- Direct3D 11
- Direct3D 12

Linux 原生构建使用 OpenGL / Vulkan；Windows 构建使用 OpenGL / Vulkan / D3D11 / D3D12，可通过 Wine/Proton 运行，模拟 Proton 游戏和原生游戏。

## 功能

- 左键点击计数并切换背景色
- 左键拖拽旋转方块
- 右键释放切换鼠标捕获：
  - `cursor=bound`：隐藏光标，鼠标相对移动旋转摄像机（游戏视角，yaw/pitch）
  - `cursor=free`：显示光标，鼠标移动不再控制摄像机
- 启动时为 `cursor=free`；右键一次进入 `bound`，再右键回到 `free`
- 同一时间只绑定一个窗口的鼠标
- WASD：沿摄像机 front/right 向量移动（W/S 前后，A/D 左右）
- 方向键：微调摄像机 yaw/pitch
- 滚轮：调整摄像机 FOV（缩放）
- 手电筒始终从摄像机位置沿 front 方向照射
- Space 切换自动旋转
- R 重置状态
- Esc 关闭当前窗口
- 多窗口：每个窗口独立的相机、模型旋转、点击计数和标题状态
- 手电筒聚光：参考 LearnOpenGL "Light casters"，聚光灯绑定在相机位置/朝向，内锥 12.5°、外锥 17.5°，包含 ambient + diffuse + specular 和距离衰减
- 场景：地面 + 三个不同颜色/位置的方块，便于观察聚光范围

窗口标题会显示：

```text
WCAS demo <api> #<n>  clicks=<n>  pos=(x,y,z)  yaw=... pitch=... fov=...  cursor=bound|free  auto=on|off
```

## Linux

依赖：

- SDL3
- OpenGL
- Vulkan headers + volk（`/usr/include/volk.h`）
- GLAD 生成的 GL 3.3 core loader（已放在 `third_party/glad`）
- GLM（数学库）

demo 是仓库的统一构建子项目，从根目录构建：

```bash
cmake -S . -B build/Release -DCMAKE_BUILD_TYPE=Release -DWCAS_BUILD_DEMOS=ON
cmake --build build/Release -j"$(nproc)"
```

只构建 demo：

```bash
cmake --build build/Release --target wcas-demo-gl wcas-demo-vk -j"$(nproc)"
```

不需要 demo 时：

```bash
cmake -S . -B build/Release -DWCAS_BUILD_DEMOS=OFF
```

运行：

```bash
# 原生 OpenGL
build/Release/demos/game/wcas-demo-gl --api gl --windows 2

# 原生 Vulkan
build/Release/demos/game/wcas-demo-vk --api vk --windows 2
```

## Windows / Proton

使用 Zig 从 Linux 交叉构建，构建目录由根 CMake 管理：

```bash
cmake --build build/Release --target wcas-demo-windows
```

输出在根构建树内：

```text
build/Release/demos/game/windows/SDL3.dll
build/Release/demos/game/windows/wcas-demo-gl.exe
build/Release/demos/game/windows/wcas-demo-vk.exe
build/Release/demos/game/windows/wcas-demo-d3d11.exe
build/Release/demos/game/windows/wcas-demo-d3d12.exe
```

也可以直接从源码树运行 Python 脚本：

```bash
python3 demos/game/tools/build-windows.py --build-dir /tmp/wcas-demo-windows
```

运行示例：

```bash
wine build/Release/demos/game/windows/wcas-demo-gl.exe --api gl --windows 2
wine build/Release/demos/game/windows/wcas-demo-vk.exe --api vk --windows 2
wine build/Release/demos/game/windows/wcas-demo-d3d11.exe --api d3d11 --windows 2
wine build/Release/demos/game/windows/wcas-demo-d3d12.exe --api d3d12 --windows 2
```

Proton 游戏测试时，把对应 `.exe` 和 `SDL3.dll` 放进同一个目录，再通过 WCAS / Proton 启动该 exe。

DX11 / DX12 依赖 Wine/Proton 中的 DXVK / vkd3d 路径；D3DCompile 使用系统 `d3dcompiler_47.dll`。

## CLI

```text
--api gl|vk|d3d11|d3d12   选择渲染后端，必须与 exe 对应
--windows N               窗口数量，默认 2
--frames N                渲染 N 帧后退出，默认 0（一直运行）
```

每个 Windows exe 只包含一个后端：

```text
wcas-demo-gl.exe    -> --api gl
wcas-demo-vk.exe    -> --api vk
wcas-demo-d3d11.exe -> --api d3d11
wcas-demo-d3d12.exe -> --api d3d12
```

## 结构

```text
demos/game/
  main.cpp              CLI 与入口
  app.cpp               窗口/输入/多窗口循环
  platform_sdl.cpp      SDL3 窗口、事件、GL 上下文
  common.h              平台/API 无关类型，使用 GLM 数学
  scene.h               方块网格与帧数据
  render/GL.cpp         OpenGL 3.3 + GLAD
  render/VK.cpp         Vulkan + volk，共享 instance/device
  render/D3D11.cpp      D3D11
  render/D3D12.cpp      D3D12
  shaders/scene.*       Vulkan GLSL
  vk_shaders.h          生成的 SPIR-V 数组
  third_party/glad/     GL 3.3 core loader
  tools/embed_spirv.py  GLSL -> SPIR-V 头文件
  tools/build-windows.py Zig Windows/Proton 构建（Python 3）
```

## 重新生成 GLAD

当前使用 GL 3.3 core、无扩展：

```bash
glad --api gl:core=3.3 --extensions '' \
     --out-path demos/game/third_party/glad --reproducible c
```

## 重新生成 Vulkan shader

```bash
python3 demos/game/tools/embed_spirv.py \
    --vert demos/game/shaders/scene.vert \
    --frag demos/game/shaders/scene.frag \
    --out demos/game/vk_shaders.h
```

## 第三方库选择

当前保留的都是跨平台、低耦合、易交叉编译的库：

- **SDL3**：窗口、输入、GL context、Vulkan surface、D3D HWND
- **GLAD**：GL 3.3 core 函数加载
- **volk**：Vulkan loader 元加载
- **GLM**：向量/矩阵/透视/LookAt/旋转，四个后端共用同一套数学
- **D3DCompile**：D3D11/D3D12 运行时编译 HLSL，不需要 fxc/dxc

暂不引入：

- `vk-bootstrap`：可减少 Vulkan instance/device/swapchain 样板代码，但会增加一个依赖；当前 Vulkan 代码仍有教学价值
- `DirectXMath`：只在 D3D 后端可用，会破坏四个后端共用 GLM 的一致性
- `Dear ImGui`：需要额外交叉编译和字体资源；当前用窗口标题反馈状态
- `stb_image`、`assimp`、`tinyobjloader`：当前是程序化地面/方块场景，没有纹理/模型加载需求
- `CLI11` / `cxxopts`：目前只有 `--api` / `--windows` / `--frames` 三个参数

## 说明

- Vulkan 使用进程内共享的 `VkInstance` / `VkDevice`，每个窗口独立 swapchain 和 surface。
- OpenGL 每个窗口独立 `SDL_GLContext`。
- D3D11 / D3D12 每个窗口独立 device/swapchain，便于同时测试多个被控窗口。
- 不依赖字体/ImGui；交互状态显示在窗口标题，几何和背景色提供直接视觉反馈。
