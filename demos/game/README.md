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

构建：

```bash
cmake -S demos/game -B demos/game/build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build demos/game/build/linux -j"$(nproc)"
```

运行：

```bash
# 原生 OpenGL
demos/game/build/linux/wcas-demo-gl --api gl --windows 2

# 原生 Vulkan
demos/game/build/linux/wcas-demo-vk --api vk --windows 2
```

## Windows / Proton

使用 Zig 从 Linux 交叉构建：

```bash
cd demos/game
./build-windows.sh
```

输出：

```text
build/windows/SDL3.dll
build/windows/wcas-demo-gl.exe
build/windows/wcas-demo-vk.exe
build/windows/wcas-demo-d3d11.exe
build/windows/wcas-demo-d3d12.exe
```

运行示例：

```bash
wine demos/game/build/windows/wcas-demo-gl.exe --api gl --windows 2
wine demos/game/build/windows/wcas-demo-vk.exe --api vk --windows 2
wine demos/game/build/windows/wcas-demo-d3d11.exe --api d3d11 --windows 2
wine demos/game/build/windows/wcas-demo-d3d12.exe --api d3d12 --windows 2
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
  demo_math.h           最小 vec3/mat4
  scene.h               方块网格与帧数据
  render_gl.cpp         OpenGL 3.3 + GLAD
  render_vk.cpp         Vulkan + volk，共享 instance/device
  render_d3d11.cpp      D3D11
  render_d3d12.cpp      D3D12
  shaders/scene.*       Vulkan GLSL
  vk_shaders.h          生成的 SPIR-V 数组
  third_party/glad/     GL 3.3 core loader
  tools/embed_spirv.py  GLSL -> SPIR-V 头文件
  build-windows.sh      Zig Windows/Proton 构建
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

## 说明

- Vulkan 使用进程内共享的 `VkInstance` / `VkDevice`，每个窗口独立 swapchain 和 surface。
- OpenGL 每个窗口独立 `SDL_GLContext`。
- D3D11 / D3D12 每个窗口独立 device/swapchain，便于同时测试多个被控窗口。
- 不依赖字体/ImGui；交互状态显示在窗口标题，几何和背景色提供直接视觉反馈。
