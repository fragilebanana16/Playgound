cmake_minimum_required(VERSION 3.10)
project(shaderlive)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 依赖库统一使用 OpenGL\libraries
set(OPENGL_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

# 可执行文件输出到当前示例目录下的 bin/
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/bin)

# ImGui：共享副本位于 libraries\Include\imgui
set(IMGUI_DIR ${OPENGL_ROOT}/libraries/Include/imgui)

include_directories(
    ${OPENGL_ROOT}/libraries/Include
    ${IMGUI_DIR}
)
link_directories(${OPENGL_ROOT}/libraries/Libs)

# ---------------- shaderlive ----------------
add_executable(shaderlive
    main.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../Demo/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_impl_glfw_gl3.cpp
)

set_property(TARGET shaderlive PROPERTY DEBUG_POSTFIX _d)

target_link_libraries(shaderlive
    glfw3
    opengl32
)
