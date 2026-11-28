# Game demo targets, included from the top-level WCAS CMake project.
#
# Build from the repository root:
#   cmake -S . -B build/Release -DWCAS_BUILD_DEMOS=ON
#   cmake --build build/Release --target wcas-demo-gl wcas-demo-vk
#
# Disable with -DWCAS_BUILD_DEMOS=OFF when SDL3/OpenGL/GLM are unavailable.

find_package(SDL3 CONFIG REQUIRED)
find_package(OpenGL REQUIRED)
find_package(glm CONFIG REQUIRED)

set(DEMO_COMMON app.cpp platform_sdl.cpp)

add_executable(wcas-demo-gl ${DEMO_COMMON} render/GL.cpp third_party/glad/src/glad.c)
target_include_directories(
    wcas-demo-gl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glad/include)
target_link_libraries(wcas-demo-gl PRIVATE SDL3::SDL3 OpenGL::GL glm::glm-header-only)
target_compile_definitions(wcas-demo-gl PRIVATE DEMO_DEFAULT_API_GL)

add_executable(wcas-demo-vk ${DEMO_COMMON} render/VK.cpp)
target_include_directories(wcas-demo-vk PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wcas-demo-vk PRIVATE SDL3::SDL3 ${CMAKE_DL_LIBS} glm::glm-header-only)
target_compile_definitions(wcas-demo-vk PRIVATE DEMO_DEFAULT_API_VK)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wcas-demo-gl PRIVATE -Wall -Wextra)
    target_compile_options(wcas-demo-vk PRIVATE -Wall -Wextra)
endif()

install(TARGETS wcas-demo-gl wcas-demo-vk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Optional Windows/Proton cross-build. Output and SDL3 cache live under the
# root build tree, not in the source directory:
#   ${CMAKE_CURRENT_BINARY_DIR}/windows
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_target(
    wcas-demo-windows
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build-windows.py --build-dir
            ${CMAKE_CURRENT_BINARY_DIR}/windows
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Building Windows/Proton demo executables with Zig"
    VERBATIM)
