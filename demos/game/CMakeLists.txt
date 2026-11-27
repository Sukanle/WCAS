cmake_minimum_required(VERSION 3.16)
project(wcas-game-demo LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SDL3 CONFIG REQUIRED)
find_package(OpenGL REQUIRED)

set(DEMO_COMMON main.cpp app.cpp platform_sdl.cpp)

add_executable(wcas-demo-gl ${DEMO_COMMON} render_gl.cpp third_party/glad/src/gl.c)
target_include_directories(
    wcas-demo-gl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glad/include)
target_link_libraries(wcas-demo-gl PRIVATE SDL3::SDL3 OpenGL::GL)

add_executable(wcas-demo-vk ${DEMO_COMMON} render_vk.cpp)
target_include_directories(wcas-demo-vk PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wcas-demo-vk PRIVATE SDL3::SDL3 ${CMAKE_DL_LIBS})

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wcas-demo-gl PRIVATE -Wall -Wextra)
    target_compile_options(wcas-demo-vk PRIVATE -Wall -Wextra)
endif()

install(TARGETS wcas-demo-gl wcas-demo-vk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
