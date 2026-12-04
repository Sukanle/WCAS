# Game demo targets, included from the top-level WCAS CMake project.
#
# Build from the repository root:
#   cmake -S . -B build/Release -DWCAS_BUILD_TEST_DEMOS=ON
#   cmake --build build/Release --target wcas-demo-gl wcas-demo-vk
#
# Disable with -DWCAS_BUILD_TEST_DEMOS=OFF when SDL3/OpenGL/GLM are unavailable.

find_package(SDL3 CONFIG REQUIRED)
find_package(OpenGL REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

find_program(GLSLc_EXECUTABLE NAMES glslc)
if(NOT GLSLc_EXECUTABLE)
    message(FATAL_ERROR "glslc (shaderc) is required to build the Vulkan demo")
endif()

set(DEMO_COMMON app.cpp platform_sdl.cpp)

# Compile GLSL at build time and keep the generated header in the build tree.
set(DEMO_VK_SHADER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/vk_shaders.h)
add_custom_command(
    OUTPUT ${DEMO_VK_SHADER_HEADER}
    COMMAND
        ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py
        --glslc
        ${GLSLc_EXECUTABLE}
        --vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.vert
        --frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.frag
        --out
        ${DEMO_VK_SHADER_HEADER}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.vert ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.frag
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_spirv.py
    COMMENT "Generating Vulkan SPIR-V header"
    VERBATIM)
set_source_files_properties(${DEMO_VK_SHADER_HEADER} PROPERTIES GENERATED TRUE)

add_executable(wcas-demo-gl ${DEMO_COMMON} render/GL.cpp third_party/glad/src/glad.c)
target_include_directories(
    wcas-demo-gl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glad/include)
target_link_libraries(wcas-demo-gl PRIVATE SDL3::SDL3 OpenGL::GL glm::glm-header-only)

add_executable(wcas-demo-vk ${DEMO_COMMON} render/VK.cpp ${DEMO_VK_SHADER_HEADER})
target_include_directories(wcas-demo-vk PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wcas-demo-vk PRIVATE SDL3::SDL3 ${CMAKE_DL_LIBS} glm::glm-header-only)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wcas-demo-gl PRIVATE -Wall -Wextra)
    target_compile_options(wcas-demo-vk PRIVATE -Wall -Wextra)
endif()

install(TARGETS wcas-demo-gl wcas-demo-vk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Optional Windows/Proton cross-build. Output and SDL3 cache live under the
# root build tree, not in the source directory:
#   ${CMAKE_CURRENT_BINARY_DIR}/windows
#
# On Linux with zig available, the cross-build is part of the default target so
# a normal demo build also produces the Windows/Proton executables.
set(WCAS_DEMO_WINDOWS_ALL)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(ZIG_EXECUTABLE NAMES zig)
    if(ZIG_EXECUTABLE)
        set(WCAS_DEMO_WINDOWS_ALL ALL)
        message(STATUS "Windows/Proton demos: automatic cross-build enabled (zig: ${ZIG_EXECUTABLE})")
    else()
        message(STATUS "Windows/Proton demos: zig not found; target stays manual")
    endif()
endif()

set(WCAS_DEMO_WINDOWS_DIR "${CMAKE_CURRENT_BINARY_DIR}/windows")
set(WCAS_DEMO_WINDOWS_OUTPUTS
    "${WCAS_DEMO_WINDOWS_DIR}/wcas-demo-gl.exe" "${WCAS_DEMO_WINDOWS_DIR}/wcas-demo-vk.exe"
    "${WCAS_DEMO_WINDOWS_DIR}/wcas-demo-d3d11.exe" "${WCAS_DEMO_WINDOWS_DIR}/wcas-demo-d3d12.exe"
    "${WCAS_DEMO_WINDOWS_DIR}/SDL3.dll")
file(
    GLOB_RECURSE
    WCAS_DEMO_WINDOWS_DEPS
    CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.vert"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.frag"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.py")

add_custom_command(
    OUTPUT ${WCAS_DEMO_WINDOWS_OUTPUTS}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build-windows.py --build-dir
            ${WCAS_DEMO_WINDOWS_DIR}
    DEPENDS ${WCAS_DEMO_WINDOWS_DEPS}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Building Windows/Proton demo executables with Zig"
    VERBATIM)

add_custom_target(wcas-demo-windows ${WCAS_DEMO_WINDOWS_ALL} DEPENDS ${WCAS_DEMO_WINDOWS_OUTPUTS})
