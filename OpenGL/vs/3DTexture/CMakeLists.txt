cmake_minimum_required(VERSION 3.10)
project(main)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 依赖库统一使用 OpenGL\libraries
set(OPENGL_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

# 可执行文件输出到当前示例目录下的 bin/
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/bin)

# ImGui：共享副本位于 libraries\Include\imgui
set(IMGUI_DIR ${OPENGL_ROOT}/libraries/Include/imgui)

include_directories(
    ${CMAKE_CURRENT_LIST_DIR}        # 本地 glad/（必须排在 libraries 之前，与 glad/glad.c 配对）
    ${OPENGL_ROOT}/libraries/Include
    ${IMGUI_DIR}
)
link_directories(${OPENGL_ROOT}/libraries/Libs)

# ---------------- main ----------------
add_executable(main
    main.cpp
    ${CMAKE_CURRENT_LIST_DIR}/glad/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_impl_glfw_gl3.cpp
    ${CMAKE_CURRENT_LIST_DIR}/HalfSphere.cpp
)

add_custom_command(TARGET main POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_LIST_DIR}/shaders
        $<TARGET_FILE_DIR:main>/shaders
)

set_property(TARGET main PROPERTY DEBUG_POSTFIX _d)

target_link_libraries(main
    glfw3
    opengl32
)
