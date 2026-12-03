cmake_minimum_required(VERSION 3.10)
project(main)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 依赖库统一使用 OpenGL\libraries（与 Demo 一致），不引用 SuperBible7 的 extern/lib
set(OPENGL_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

# 可执行文件输出到当前示例目录下的 bin/
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/bin)

include_directories(
               ${CMAKE_CURRENT_LIST_DIR}   
               ${OPENGL_ROOT}/libraries/Include
)
link_directories(${OPENGL_ROOT}/libraries/Libs)

# ---------------- main ----------------
add_executable(main
    main.cpp
    ImportedModel.cpp
    ${CMAKE_CURRENT_LIST_DIR}/glad/glad.c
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
