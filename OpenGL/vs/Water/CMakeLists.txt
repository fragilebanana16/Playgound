cmake_minimum_required(VERSION 3.10)
project(water)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 依赖库统一使用 OpenGL\libraries（与 Standard / Demo 一致）
set(OPENGL_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

# 可执行文件输出到当前示例目录下的 bin/
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/bin)

include_directories(
${CMAKE_CURRENT_LIST_DIR} 
${OPENGL_ROOT}/libraries/Include)
# ImGui 复用 Demo 工程里的源码（其后端已改用 glad）
include_directories(${CMAKE_CURRENT_LIST_DIR}/../Demo/Lighting/imgui)
link_directories(${OPENGL_ROOT}/libraries/Libs)

set(IMGUI_DIR ${CMAKE_CURRENT_LIST_DIR}/../Demo/Lighting/imgui)

# ---------------- water ----------------
add_executable(water
    main.cpp
    Utils.cpp
    stb_image.cpp
    ${CMAKE_CURRENT_LIST_DIR}/glad/glad.c
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/imgui_impl_glfw_gl3.cpp
)

set_target_properties(water PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:water>"
)

# 着色器和天空盒复制到 exe 目录，build.bat 从 bin\Debug 运行即可找到资源。
# 使用 ALL 自定义目标，保证只修改着色器/贴图时也会重新复制。
add_custom_target(water_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders
        $<TARGET_FILE_DIR:water>/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/cubeMap
        $<TARGET_FILE_DIR:water>/cubeMap
    COMMENT "Copying water shaders and cube map"
)

set_property(TARGET water PROPERTY DEBUG_POSTFIX _d)

target_link_libraries(water
    glfw3
    opengl32
)
