# Unit, contract and integration tests. Added from the top-level project when
# WCAS_BUILD_TESTS is enabled.

# 辅助函数：注册一个测试可执行文件并加入 CTest。
# 用法：wcas_add_test(<名称> <源文件> [LIBS <额外链接库>...])
# <名称>     → target 名 = wcas-<名称>，测试名同样
# <源文件>   → 相对 tests/ 的测试主源文件
# LIBS ...   → 除 WCAS::CORE 之外需要额外链接的库
function(wcas_add_test name source)
    cmake_parse_arguments(TEST "" "" "LIBS" ${ARGN})

    set(target "wcas-${name}")
    add_executable(${target} ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    wcas_source_output_dir(${target} ${source})
    target_link_libraries(${target} PRIVATE WCAS::CORE ${TEST_LIBS})
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/Support)
    target_compile_options(${target} PRIVATE -UNDEBUG)
    add_test(NAME ${target} COMMAND ${target})
endfunction()

# ---- TOML launch profile parser ----
add_executable(wcas-profile-config Harness/POSIX/profile_config.cpp
               ${PROJECT_SOURCE_DIR}/src/SKL/WCAS/Private/Harness/POSIX/ProfileConfig.cpp)
wcas_source_output_dir(wcas-profile-config Harness/POSIX/profile_config.cpp)
target_link_libraries(wcas-profile-config PRIVATE tomlplusplus::tomlplusplus)
target_include_directories(wcas-profile-config PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_compile_options(wcas-profile-config PRIVATE -UNDEBUG)
add_test(NAME wcas-profile-config COMMAND wcas-profile-config)

# ---- 公共契约与核心 ----
wcas_add_test(unit-tests Core/unit.cpp)
wcas_add_test(interface-contracts Interface/contracts.cpp)

# ---- Harness ----
wcas_add_test(harness-runtime Harness/Linux/runtime.cpp)
wcas_add_test(frame-bus Harness/POSIX/frame_bus.cpp)
wcas_add_test(frame-pump Harness/frame_pump.cpp)
wcas_add_test(process-host Harness/POSIX/process_host.cpp)

# ---- 平台模块 ----
wcas_add_test(window-geometry Geometry/Linux/window_geometry.cpp)
wcas_add_test(dmabuf-probe NativeBuf/Linux/probe.cpp)
wcas_add_test(native-buf NativeBuf/Linux/dmabuf.cpp)
wcas_add_test(native-buf-device NativeBuf/Linux/device.cpp)
wcas_add_test(kms-capture Capture/Linux/kms.cpp)
wcas_add_test(sdm-channel SDM/POSIX/channel.cpp LIBS wcas-sdm)
wcas_add_test(ipc-tests IPC/POSIX/ipc.cpp LIBS wcas-ipc)

# ---- Compositor ----
wcas_add_test(x11-capture Compositor/Linux/x11.cpp)
wcas_add_test(xwayland Compositor/Linux/xwayland.cpp LIBS PkgConfig::WAYLAND)

# ---- Wayland proxy ----
wcas_add_test(proxy-integration Proxy/Linux/proxy_integration.cpp)
wcas_add_test(proxy-input Proxy/Linux/input.cpp LIBS PkgConfig::XKBCOMMON)
wcas_add_test(proxy-capture Proxy/Linux/capture.cpp)
wcas_add_test(dmabuf-capture Proxy/Linux/DMABUF/capture.cpp)
wcas_add_test(dmabuf-decoder Proxy/Linux/DMABUF/decoder.cpp)
wcas_add_test(dmabuf-adapter Proxy/Linux/DMABUF/adapter.cpp)
wcas_add_test(dmabuf-yuv Proxy/Linux/DMABUF/yuv.cpp)
wcas_add_test(dmabuf-egl-yuv Proxy/Linux/DMABUF/egl_yuv.cpp)

# Real-window integration tests launch the demo executables. The demo paths
# are compile-time definitions so CTest works from any build directory.
if(TARGET wcas-demo-gl AND TARGET wcas-demo-vk)
    foreach(_wcas_demo_test x11-capture xwayland)
        target_compile_definitions(
            wcas-${_wcas_demo_test} PRIVATE WCAS_DEMO_GL="$<TARGET_FILE:wcas-demo-gl>"
                                            WCAS_DEMO_VK="$<TARGET_FILE:wcas-demo-vk>")
        add_dependencies(wcas-${_wcas_demo_test} wcas-demo-gl wcas-demo-vk)
    endforeach()
endif()

# ---- 脚本型冒烟测试 ----
if(TARGET wcasrun)
    add_test(NAME wcas-cli-smoke COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/CLI/smoke.sh $<TARGET_FILE:wcasrun>)
endif()

# ---- CLI 输入轮询（应用退出后必须能离开提示符）----
wcas_add_test(cli-key-poll CLI/keypoll.cpp)
# target_include_directories(wcas-cli-key-poll PRIVATE ${PROJECT_SOURCE_DIR}/tools)

# ---- 条件编译/链接（针对已存在的 target 二次追加）----
if(GBM_FOUND)
    target_compile_definitions(wcas-dmabuf-capture PRIVATE WCAS_HAVE_GBM=1)
    target_link_libraries(wcas-dmabuf-capture PRIVATE PkgConfig::GBM)
    target_compile_definitions(wcas-dmabuf-egl-yuv PRIVATE WCAS_HAVE_GBM=1)
    target_link_libraries(wcas-dmabuf-egl-yuv PRIVATE PkgConfig::GBM)
endif()
