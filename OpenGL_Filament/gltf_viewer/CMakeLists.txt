# ============================================================================
#  ModelViewer —— 基于 Filament 的最小 GLB 模型查看器
#
#  路线 A：只依赖官方预编译 Release 包（filament 核心 + gltfio），
#          窗口用自己的 Win32。不引入 FilamentApp。
#
#  阶段 3 起多了一个控制面板，用的是官方那一套 **ImGui + filagui**：
#      third_party\imgui\     ImGui 1.92.5 核心 4 个 cpp + Win32 输入后端
#      src\filagui\           从 libs/filagui 拷来的胶水层（ImGui 顶点 -> Filament）
#  渲染仍然全归 Filament：它们只把 ImGui 的 draw list 翻成 VertexBuffer /
#  MaterialInstance，再挂到一个专门的 UI View 上（见 src\ui.cpp）。
#
#  依赖全部在 third_party\ 里（自包含，来源见 third_party\README.md）：
#      third_party\filament-v1.77.3-windows\   官方预编译包（裁剪版，25 个库）
#      third_party\filament-extra-include\     release 包没带的补充头
#      third_party\imgui\                      ImGui 1.92.5 核心（见上面）
#
#  （SDL2 没有放进来 —— 本工程用裸 Win32 建窗口，不链接 SDL2。）
#
#  这个文件里**没有任何绝对路径**，工程可以整个拷到别的机器直接编。
#
#  用法：
#      cmake -G "Visual Studio 17 2022" -A x64 -S . -B build
#      cmake --build build --config Release
#      或直接跑 build.bat
#
#  产出两个 exe（互不影响，各编各的）：
#      modelviewer.exe       主程序：GLB 查看器 + 控制面板（src/main.cpp + src/ui.cpp）
#      modelviewer_anim.exe  最小动画查看器：加载带动画的 glb 循环播放，验证 gltfio
#                            的 Animator（骨骼蒙皮 / morph）。见 src/anim_main.cpp
#      两者共用 configure_viewer() 里那套头目录 / 库 / /MT / assets 拷贝。
#
#  可覆盖的 cache 变量：
#      -DFILAMENT_DIST=<预编译包根目录>         默认 third_party\filament-v1.77.3-windows
#      -DFILAMENT_EXTRA_INCLUDE=<补充头根目录>  默认 third_party\filament-extra-include
# ============================================================================
cmake_minimum_required(VERSION 3.19)

# 本工程只支持 Release / RelWithDebInfo。
#   third_party 里只有 /MT 的 Release 库，Debug(/MTd) 会 LNK2038 链不上。
#   RelWithDebInfo 同样是 /MT、_ITERATOR_DEBUG_LEVEL=0，可以安全链接，
#   需要调试自己代码的时候用它（第三方库保持 Release，跑得快）。
set(CMAKE_CONFIGURATION_TYPES "Release;RelWithDebInfo" CACHE STRING
    "支持的构建配置" FORCE)

project(ModelViewer CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# 1. 定位依赖 —— 全部在本工程 third_party\ 下，不需要任何绝对路径
# ---------------------------------------------------------------------------
set(FILAMENT_DIST "${CMAKE_CURRENT_SOURCE_DIR}/third_party/filament-v1.77.3-windows"
    CACHE PATH "Filament 预编译发行包根目录")

set(FILAMENT_EXTRA_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/filament-extra-include"
    CACHE PATH "release 包未包含的补充头目录（cgltf / filabridge / utils）")

if (NOT EXISTS "${FILAMENT_DIST}/include/filament/Engine.h")
    message(FATAL_ERROR
        "找不到 Filament 发行包：${FILAMENT_DIST}\n"
        "  该目录下应包含 include/filament/Engine.h。\n"
        "  跑一下 tools\\vendor-deps.ps1 重建 third_party。")
endif()
message(STATUS "FILAMENT_DIST = ${FILAMENT_DIST}")

# 只有一套库：mt = Release + /MT（静态）
set(FL_LIBDIR "${FILAMENT_DIST}/lib/x86_64/mt")

# ---------------------------------------------------------------------------
# 2. 依赖库清单
#    ★ 这个清单必须和 tools\vendor-deps.ps1 里的 $Libs 保持一致 ——
#      脚本按它决定往 third_party 里拷哪些 .lib。
#
#    另外：MSVC 只拉取真正被引用到的 .lib 成员，所以这里可以一次性列全，
#          不会让最终 exe 无谓变大。后续阶段如果要砍掉某功能，从这里删即可。
# ---------------------------------------------------------------------------
# --- Filament 核心引擎 ---
set(FL_CORE
    filament            # 引擎主体 Engine/Scene/View/Renderer/Material/...
    backend             # 后端抽象层
    bluegl              # OpenGL 后端
    bluevk              # Vulkan 后端（不用 Vulkan 时可删；删了记得别调 Backend::VULKAN）
    filabridge          # 引擎内部桥接（部分 public API 依赖）
    filaflat            # 材质包 / flatbuffer 读取（运行时解析 .filamat）
    smol-v              # SPIR-V 压缩
    utils               # Path / EntityManager / NameComponentManager / getopt
    geometry            # 切线空间等几何工具
    ibl                 # ibl::Cubemap —— 解析 .ktx 环境贴图
    image               # LinearImage / Ktx1Bundle
    zstd                # 材质包压缩
    abseil
)

# --- glTF / 模型与贴图加载（阶段 1-c 已用上）---
set(FL_GLTF
    gltfio_core         # AssetLoader / ResourceLoader / MaterialProvider
    uberarchive         # 预编译 PBR ubershader 归档（UBERARCHIVE_DEFAULT_DATA）
    uberzlib
    ktxreader           # .ktx2 贴图
    stb                 # png / jpeg 解码
    imageio-lite
    meshoptimizer       # 顶点优化
    mikktspace          # 缺切线时自动生成
    basis_transcoder    # ktx2 里的 basis/uastc 解码
    dracodec            # draco 压缩网格
)

# --- 工具库（阶段 1-d 开始用）---
set(FL_EXTRA
    camutils            # camutils::Manipulator —— 现成的轨道相机，不用自己写
    getopt              # 官方参数解析（暂时没用上，留给后续和官方代码对齐）
)

# --- 体检：缺库就给人话提示，而不是让连接器报 LNK1104 ---
foreach(_l ${FL_CORE} ${FL_GLTF} ${FL_EXTRA})
    if (NOT EXISTS "${FL_LIBDIR}/${_l}.lib")
        message(FATAL_ERROR
            "third_party 里缺少库：${FL_LIBDIR}/${_l}.lib\n"
            "  跑一下 tools\\vendor-deps.ps1 重建 third_party。")
    endif()
endforeach()

set(FL_LIB_PATHS "")
foreach(_l ${FL_CORE} ${FL_GLTF} ${FL_EXTRA})
    list(APPEND FL_LIB_PATHS "${FL_LIBDIR}/${_l}.lib")
endforeach()

# ---------------------------------------------------------------------------
# 3. 头文件搜索路径
# ---------------------------------------------------------------------------
set(FL_INCLUDE_DIRS "${FILAMENT_DIST}/include")

# release 包只装了公共头，这些私有头要从源码树抽出来补上（已放在 third_party 里）
#   cgltf      gltfio 解析 .glb 用
#   filabridge / utils   filament 的公共头会 include 到它们
#   stb        PBR 沙盒读贴图用 stbi_load —— 注意**只拷了头**：实现体在发布包的
#              stb.lib 里，所以任何地方都不许 define STB_IMAGE_IMPLEMENTATION
foreach(_d cgltf filabridge utils stb)
    if (NOT EXISTS "${FILAMENT_EXTRA_INCLUDE}/${_d}")
        message(FATAL_ERROR
            "缺补充头目录：${FILAMENT_EXTRA_INCLUDE}/${_d}\n"
            "  跑一下 tools\\vendor-deps.ps1 重建 third_party。")
    endif()
    list(APPEND FL_INCLUDE_DIRS "${FILAMENT_EXTRA_INCLUDE}/${_d}")
endforeach()

# ---------------------------------------------------------------------------
# 4. 材质编译
#    官方 samples/CMakeLists.txt:68-80 就是这么干的：调 matc 把 .mat 编成 .filamat。
#    我们照抄这个做法，不自己写材质系统。
# ---------------------------------------------------------------------------
set(MATC "${FILAMENT_DIST}/bin/matc.exe")
if (NOT EXISTS "${MATC}")
    message(FATAL_ERROR "找不到 matc.exe: ${MATC}")
endif()

set(MATERIAL_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/materials")
set(MATERIAL_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/materials")
file(MAKE_DIRECTORY "${MATERIAL_OUT_DIR}")

# litTriangle.mat —— 调试三角形用的 lit 材质
# groundGrid.mat  —— 阶段 2 的地面网格（接太阳阴影的那块板子）
# uiBlit.mat      —— 阶段 3 的控制面板：ImGui 的 2D 贴图（filagui 用它画 UI）
# pbrFull.mat     —— 全量 PBR 沙盒（modelviewer_pbr）：逐层可开关的 PBR 材质，
#                    源头是官方 samples/sample_full_pbr.cpp 的运行时材质 ——
#                    那份要 filamat::MaterialBuilder（运行时编 GLSL），而预编译
#                    包里只有 filamat 的头没有 filamat.lib，所以照本工程一贯做法
#                    由 matc 离线编译。
# aabb.mat        —— 模型包围盒线框（面板 "显示 AABB"），unlit + 不写深度
set(MATERIAL_SRCS
    litTriangle.mat
    groundGrid.mat
    uiBlit.mat
    pbrFull.mat
    aabb.mat
    carPaint.mat        # 展厅：车身漆（清漆 + 视角变色 + 流光）
    studioFloor.mat     # 展厅：镜面地板（SSR 反射车身的底子）
    studioWall.mat      # 展厅：哑光背景墙
    rectLight.mat       # 展厅：面光板（发光软箱，RectAreaLight 观感）
    shadowlab.mat       # 阴影实验室：最朴素的 lit 画布（baseColor/roughness/metallic）
    terrain.mat         # 西安地形：lit + 卫星影像 albedo 贴图
)
set(MATERIAL_BINS "")

foreach(_mat ${MATERIAL_SRCS})
    get_filename_component(_name "${_mat}" NAME_WE)
    set(_out "${MATERIAL_OUT_DIR}/${_name}.filamat")
    add_custom_command(
        OUTPUT  "${_out}"
        COMMAND "${MATC}" -a opengl -a vulkan -o "${_out}" "${MATERIAL_SRC_DIR}/${_mat}"
        MAIN_DEPENDENCY "${MATERIAL_SRC_DIR}/${_mat}"
        COMMENT "编译材质 ${_mat} -> ${_name}.filamat"
    )
    list(APPEND MATERIAL_BINS "${_out}")
endforeach()

add_custom_target(modelviewer-materials DEPENDS ${MATERIAL_BINS})

# ---------------------------------------------------------------------------
# 5. 目标
#
#  ImGui 核心：这 4 个 cpp 就是官方要求的最小集合（imgui_demo.cpp 用不到）。
#  imgui_impl_win32.cpp 是官方输入后端，只把 WM_* 翻成 ImGui 事件，**不画东西**；
#  手写键位映射迟早会在字符输入 / IME / 滚轮 / DPI 上翻车，不如直接用官方的。
#  filagui 是 Filament 自己的胶水层：把 ImGui 的 draw list 翻成 Filament 的
#  VertexBuffer + MaterialInstance（见 src/ui.cpp 的注释）。
# ---------------------------------------------------------------------------
set(IMGUI_DIR  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(FILAGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/filagui")

# ImGui 核心 + filagui 的源文件清单：modelviewer 和 modelviewer_pbr 共用
# （两个 exe 都有控制面板）。imgui 的头照官方写法用 <imgui.h> 引用，所以
# IMGUI_DIR 要进搜索路径；ui.cpp 里写的是 <filagui/ImGuiHelper.h>，所以 src\
# 本身也要进搜索路径。
set(UI_SRCS
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/imgui_impl_win32.cpp"

    "${FILAGUI_DIR}/ImGuiHelper.cpp"    # ImGui draw list -> Filament 对象
    "${FILAGUI_DIR}/ImGuiExtensions.cpp"
)
set(UI_INCLUDE_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${IMGUI_DIR}"
)

# ---------------------------------------------------------------------------
# 两个 exe 共用的编译 / 链接设置
#
# 本来这些是写死在 modelviewer 上的；加第二个 exe（modelviewer_anim）之后抽成
# 函数，免得同一套 Filament 头目录、库清单、/MT、外部头降噪要维护两份。
# 目标各自特有的东西（ImGui 头目录、材质依赖、汉字体检）留在调用点。
# ---------------------------------------------------------------------------
function(configure_viewer tgt)
    # 用自己的 main()（控制台子系统），printf 直接可见，方便调试。
    # （若以后改成无控制台窗口，这里设 TRUE；但那会看不到 printf 输出。）
    set_target_properties(${tgt} PROPERTIES WIN32_EXECUTABLE FALSE)

    # 必须与预编译库一致：/MT（Debug 配置已被上面的 CMAKE_CONFIGURATION_TYPES 去掉，
    # 所以这里不需要 $<CONFIG:Debug> 分支）
    set_property(TARGET ${tgt} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

    # SYSTEM：希望把 Filament 头文件当系统头，抑制它们内部的 C4244/C4267 噪音。
    # 注意 CMake 3.22 的 VS 生成器不会把它转成 /external:I，所以要手动补一遍。
    target_include_directories(${tgt} SYSTEM PRIVATE ${FL_INCLUDE_DIRS})

    target_link_libraries(${tgt} PRIVATE
        ${FL_LIB_PATHS}
        opengl32    # OpenGL 后端
        gdi32 user32 shell32
        # shlwapi：gltfio 的 ResourceLoader 用了 utils::Path 解析资源路径，
        # 而 utils::Path::isAbsolute() 调的是 shlwapi 的 PathIsRelativeA。
        # 只画三角形时不会拉进 Path.cpp.obj，接上 gltfio 才会暴露出来（LNK2019）。
        shlwapi
    )

    if (MSVC)
        # source 文件是 UTF-8（含中文注释），不加 /utf-8 会有一堆 C4819
        target_compile_options(${tgt} PRIVATE /utf-8 /W3)

        # CMake 3.22 的 VS 生成器忽略 SYSTEM，手动把 Filament 头目录标成 external，
        # 这样它们内部的模板警告不会糊满输出，而自己代码里的警告照样保留。
        foreach(_d ${FL_INCLUDE_DIRS})
            target_compile_options(${tgt} PRIVATE "/external:I${_d}")
        endforeach()
        target_compile_options(${tgt} PRIVATE /external:anglebrackets /external:W0)

        # RelWithDebInfo 下链接器会为预编译 .lib 里的每个 .obj 找 PDB，而官方包不发布
        # PDB，于是刷出上百条 LNK4099。它只说明第三方没带调试信息，不影响调试自己的
        # 代码，屏蔽掉以保持输出干净。（Release 不开 /DEBUG，本来就不会出现。）
        target_link_options(${tgt} PRIVATE /ignore:4099)
    endif()

    # 把 assets/ 拷到 exe 旁边（模型 + IBL），这样程序里直接用相对路径
    add_custom_command(TARGET ${tgt} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                "$<TARGET_FILE_DIR:${tgt}>/assets"
        COMMENT "复制 assets 到 ${tgt} 的输出目录")
endfunction()

add_executable(modelviewer
    src/main.cpp
    src/ui.cpp                          # 阶段 3：控制面板（只画面板，不碰渲染状态）

    ${UI_SRCS}
)

# 材质必须先编好
add_dependencies(modelviewer modelviewer-materials)

# filagui 是从 libs/filagui 原样考来的：它自带的 C4244 / C4267（窄化转换）和
# fopen 的 C4996 是官方代码里就有的，不去改它，就地压掉，免得把编译输出刷满。
# （/D_CRT_SECURE_NO_WARNINGS 是为我们那处读 .filamat 的改动加的。）
set_source_files_properties(
    "${FILAGUI_DIR}/ImGuiHelper.cpp"
    "${FILAGUI_DIR}/ImGuiExtensions.cpp"
    PROPERTIES COMPILE_OPTIONS "/D_CRT_SECURE_NO_WARNINGS;/wd4244;/wd4267"
)

configure_viewer(modelviewer)

target_include_directories(modelviewer PRIVATE ${UI_INCLUDE_DIRS})

# ---------------------------------------------------------------------------
# 6. 把 assets/ 和编译好的 .filamat 拷到 exe 旁边
#    这样程序里可以直接用 "assets/..." 和 "materials/..." 相对路径，
#    从哪个工作目录启动都不怕。
#    （assets/ 那一半在 configure_viewer 里，这里补材质。）
# ---------------------------------------------------------------------------
add_custom_command(TARGET modelviewer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer>/materials"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer>/materials/"
    COMMENT "复制材质到可执行文件目录")

# ---------------------------------------------------------------------------
# 7. 面板汉字体检（见 tools/check-ui-glyphs.ps1）
#    src/ui.cpp 里的 kPanelGlyphs 必须覆盖面板用到的所有 CJK 字符 —— 漏一个
#    前缀 ImGui 就把它静默画成 "?"（常见 2500 汉字表里没有"帧""锥""幂"这类字，
#    踩过）。所以链接完之后自动跑一遍：缺字就让构建**失败**，不给静默的机会。
#    改了面板文案后重新生成那张表：
#        powershell -File tools\check-ui-glyphs.ps1 -Print
# ---------------------------------------------------------------------------
find_program(POWERSHELL_EXE NAMES powershell pwsh)
if(POWERSHELL_EXE)
    add_custom_command(TARGET modelviewer POST_BUILD
        COMMAND "${POWERSHELL_EXE}" -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-ui-glyphs.ps1"
        COMMENT "面板汉字体检（kPanelGlyphs 覆盖检查）")
else()
    message(WARNING "找不到 powershell，跳过面板汉字体检（tools/check-ui-glyphs.ps1）")
endif()

# ---------------------------------------------------------------------------
# 8. 第二个目标：modelviewer_anim —— 最小"模型动画"查看器
#
#    只干一件事：加载带动画的 glb，循环播放。用来验证 gltfio 的 Animator
#    （骨骼蒙皮 / morph）这条链路，跟 modelviewer 完全独立 —— 它怎么改都不会
#    碰到那个已经验证过的东西，反过来也一样。
#
#    所以它**故意不要**：ImGui / filagui / 材质（.filamat，ubershader 是预编译
#    归档，不需要材质文件）/ 地面网格 / 拖放 / 面板。也因此它不依赖
#    modelviewer-materials，编译和链接都快。
#    共用的是 configure_viewer()（同样的头、库、/MT、assets 拷贝）。
# ---------------------------------------------------------------------------
add_executable(modelviewer_anim
    src/anim_main.cpp
)

configure_viewer(modelviewer_anim)

target_include_directories(modelviewer_anim PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

# ---------------------------------------------------------------------------
# 9. 第三个目标：modelviewer_pbr —— 全量 PBR 沙盒
#
#    把官方 samples/sample_full_pbr.cpp 演示的那套 PBR 完整搬进来（高度图视差、
#    multi-bounce AO、specular AO / bent normal、清漆、各向异性、布料），并且
#    **逐层可开关**。四个 exe 之间的关系和 6 里那条一样：各编各的，只共用
#    third_party 和 assets，改这个不会碰到已经验证过的 modelviewer。
#
#    它需要 ImGui（面板）+ 材质（pbrFull.filamat）+ 和 main.cpp 一样那套
#    include/库，所以走 configure_viewer() + ${UI_SRCS}。
#    汉字体检不用再来一遍：面板文案在 src/ui.cpp 里，modelviewer 那条
#    POST_BUILD 已经把它扫过了。
# ---------------------------------------------------------------------------
add_executable(modelviewer_pbr
    src/pbr_main.cpp
    src/ui.cpp                          # 面板（drawPbrPanel / UiLayer 都在这里）

    ${UI_SRCS}
)

add_dependencies(modelviewer_pbr modelviewer-materials)

set_source_files_properties(
    "${FILAGUI_DIR}/ImGuiHelper.cpp"
    "${FILAGUI_DIR}/ImGuiExtensions.cpp"
    PROPERTIES COMPILE_OPTIONS "/D_CRT_SECURE_NO_WARNINGS;/wd4244;/wd4267"
)

configure_viewer(modelviewer_pbr)

target_include_directories(modelviewer_pbr PRIVATE ${UI_INCLUDE_DIRS})

add_custom_command(TARGET modelviewer_pbr POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_pbr>/materials"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer_pbr>/materials/"
    COMMENT "复制材质到 modelviewer_pbr 的可执行文件目录")

# ---------------------------------------------------------------------------
# 10. 第四个目标：modelviewer_jiggle —— 骨骼注入乳摇最小例子
#
#     每帧读胸骨的世界加速度（惯性力），驱动两根乳房骨绕自身局部 X / Z 做阻尼
#     摆动，再把角度写回关节的**局部旋转**、让 gltfio 的 Animator 重算骨骼矩阵
#     （Animator::updateBoneMatrices 是从 TransformManager 现读关节世界矩阵的，
#     所以这条注入路径不需要碰 shader / 材质 / gltfio）。
#     物理和推导都在 src/jiggle_main.cpp 的文件头注释里，面板在 src/ui.cpp 的
#     drawJigglePanel()。
#
#     和前三个一样：各编各的 exe，只共用 third_party 和 assets。
#     它需要 ImGui（面板）+ materials/uiBlit.filamat，所以走
#     configure_viewer() + ${UI_SRCS} + modelviewer-materials。
#     汉字体检不用再来一遍：面板文案在 src/ui.cpp 里，modelviewer 那条
#     POST_BUILD 已经把它扫过了（新加的面板文案已经补进 kPanelGlyphs）。
# ---------------------------------------------------------------------------
add_executable(modelviewer_jiggle
    src/jiggle_main.cpp
    src/ui.cpp                          # 面板（drawJigglePanel / UiLayer 都在这里）

    ${UI_SRCS}
)

add_dependencies(modelviewer_jiggle modelviewer-materials)

configure_viewer(modelviewer_jiggle)

target_include_directories(modelviewer_jiggle PRIVATE ${UI_INCLUDE_DIRS})

add_custom_command(TARGET modelviewer_jiggle POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_jiggle>/materials"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer_jiggle>/materials/"
    COMMENT "复制材质到 modelviewer_jiggle 的可执行文件目录")

# ---------------------------------------------------------------------------
# 11. 第五个目标：modelviewer_notes —— 3D 笔记工具原型
#
#     **完全独立**：纯 OpenGL 3.3 Core（自己写 loader / shader / 网格）+ ImGui
#     的官方 GL3 后端，**不链接任何 Filament 库**，所以不走 configure_viewer()
#     —— 那个函数会把 Filament 的头目录、二十多个 .lib 和 assets 拷贝一起带进来。
#
#     它也不需要 assets\ 和 .filamat：
#         * 纸上的 3D 视口里是程序生成的环形结（--model 可以换成 .glb / .gltf，
#           用 third_party 里的 cgltf 解析，只取静态网格 + 底色）；
#         * 笔迹用自己写的抗锯齿圆点光栅器画进一张和纸一样大的位图，再上传成
#           纹理贴在纸上（所以笔迹是像素级连续的，不会有接缝）。
#     所以 exe 旁边不需要附带文件，直接跑就行（笔记数据存当前目录
#     notes_data.txt，没有就用内置演示内容）。
#
#     imgui_impl_opengl3.cpp 只有这一个目标用：另外四个 exe 的 2D 都走
#     filagui → Filament，不在 GL 这一层画。
# ---------------------------------------------------------------------------
set(NOTES_SRCS
    src/notes/notes_main.cpp            # Win32 + WGL + 主循环 + 截图 / 演示输入
    src/notes/notes_model.cpp           # 数学 / 文档 / 撤销重做 / 存盘
    src/notes/notes_ink.cpp             # 墨迹位图 + 抗锯齿光栅 + 纹理上传
    src/notes/notes_gl.cpp              # GL loader / shader / FBO / 网格
    src/notes/notes_models.cpp          # 内置环形结 + glb 载入（cgltf）
    src/notes/notes_ui.cpp              # ImGui 界面（工具栏 + 整页纸）
)

add_executable(modelviewer_notes
    ${NOTES_SRCS}

    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/imgui_impl_opengl3.cpp"
)

set_target_properties(modelviewer_notes PROPERTIES WIN32_EXECUTABLE FALSE)
set_property(TARGET modelviewer_notes PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

target_include_directories(modelviewer_notes PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${IMGUI_DIR}"
)

target_link_libraries(modelviewer_notes PRIVATE opengl32 gdi32 user32 dwmapi shell32)

if (MSVC)
    target_compile_options(modelviewer_notes PRIVATE /utf-8 /W3)
endif()

# ---------------------------------------------------------------------------
# 12. 展厅：modelviewer_showroom —— 照片级汽车展厅
#
#     一个**独立 exe**，和 modelviewer 一样用 Filament + gltfio + ImGui，
#     但场景是完全不同的：黑棚、镜面地板、天花板灯带（烘进 IBL）、
#     车身换成自己写的清漆/干涉色材质（materials/carPaint.mat）。
#
#     另外带一个命令行小工具 studio-hdr：生成上面那张 equirect 环境图
#     （Filament 没有区域光，灯带只能进环境贴图，见 tools/studio_hdr.cpp）。
#
#     ★ 不加进默认构建的话 CMake 会报"target 未定义"，所以这里直接把
#       studio-hdr 也挂在 ALL 里 —— 它只依赖 stb，编译不到 1 秒。
# ---------------------------------------------------------------------------
add_executable(studio-hdr tools/studio_hdr.cpp)
target_include_directories(studio-hdr PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/filament-extra-include")
if (MSVC)
    target_compile_options(studio-hdr PRIVATE /utf-8 /W3)
endif()

add_executable(modelviewer_showroom
    src/showroom_main.cpp
    src/ui.cpp                          # 面板（drawUi 里的"展厅"一节）
    ${UI_SRCS}
)

add_dependencies(modelviewer_showroom modelviewer-materials)

set_source_files_properties(
    "${FILAGUI_DIR}/ImGuiHelper.cpp"
    "${FILAGUI_DIR}/ImGuiExtensions.cpp"
    PROPERTIES COMPILE_OPTIONS "/D_CRT_SECURE_NO_WARNINGS;/wd4244;/wd4267"
)

configure_viewer(modelviewer_showroom)
target_include_directories(modelviewer_showroom PRIVATE ${UI_INCLUDE_DIRS})

add_custom_command(TARGET modelviewer_showroom POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_showroom>/materials"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer_showroom>/materials/"
    COMMENT "复制材质到 modelviewer_showroom 的可执行文件目录")

# 汉字体检：面板文案在 src/ui.cpp 里，modelviewer 那条 POST_BUILD 已经扫过；
# 这里再挂一次是为了单独编这个 target 时也能拦住（脚本幂等、很快）。
add_custom_command(TARGET modelviewer_showroom POST_BUILD
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-ui-glyphs.ps1"
    COMMENT "面板汉字体检（kPanelGlyphs 覆盖检查）")

# ---------------------------------------------------------------------------
# 13. 第六个目标：modelviewer_shadowlab —— 阴影实验室
#
#     一个**纯净**的阴影贴图研究工具：没有模型加载、没有 IBL，场景就是
#     "地面 + 球/盒/环面"几个程序化几何体（在 shadowlab_main.cpp 里直接生成
#     顶点数据），一盏灯在 方向光 / 聚光 / 点光 之间切换。面板把阴影贴图的
#     全部旋钮摊开：分辨率、constantBias / normalBias / 斜率偏置（治条纹）、
#     PCF / VSM / PCSS 软阴影算法、稳定投影 —— 每个经典问题（条纹 /
#     peter-panning / 漏光 / 边缘锯齿）都能当场复现和治好。
#
#     和前几个 exe 的分工：面板在 src/ui.cpp 的 drawShadowLabPanel()，
#     汉字体检不用再来一遍（modelviewer 那条 POST_BUILD 已扫过；新加的文案
#     已经补进 kPanelGlyphs）。需要 ImGui + materials/shadowlab.filamat，
#     所以走 configure_viewer() + ${UI_SRCS} + modelviewer-materials。
# ---------------------------------------------------------------------------
add_executable(modelviewer_shadowlab
    src/shadowlab_main.cpp
    src/ui.cpp                          # 面板（drawShadowLabPanel / UiLayer 都在这里）

    ${UI_SRCS}
)

add_dependencies(modelviewer_shadowlab modelviewer-materials)

configure_viewer(modelviewer_shadowlab)

target_include_directories(modelviewer_shadowlab PRIVATE ${UI_INCLUDE_DIRS})

add_custom_command(TARGET modelviewer_shadowlab POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_shadowlab>/materials"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer_shadowlab>/materials/"
    COMMENT "复制材质到 modelviewer_shadowlab 的可执行文件目录")

add_custom_command(TARGET modelviewer_shadowlab POST_BUILD
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-ui-glyphs.ps1"
    COMMENT "面板汉字体检（kPanelGlyphs 覆盖检查）")

# ---------------------------------------------------------------------------
# 14. 第七个目标：modelviewer_terrain —— 西安 3D 地形浏览器
#
#     真实卫星影像 + 真实 DEM 高程，离线数据（assets/xian/），运行时不联网。
#     1 世界单位 = 10 米（138 km 的框缩 10 倍，深度缓冲和 float 精度才够用）。
#     地形按 240×240 四边形切块，绕开 uint16 索引上限。
#
#     数据由 G:\data\xian\XianData.exe 生成（terrarium 高程瓦片 + ESRI 影像瓦片，
#     无需 GDAL）。没有 ImGui 面板，所以不参与汉字体检。
# ---------------------------------------------------------------------------
add_executable(modelviewer_terrain
    src/terrain_main.cpp
    src/terrain_hud.cpp                 # 独立 ImGui 层（地名/比例尺/面板）

    ${UI_SRCS}
)

add_dependencies(modelviewer_terrain modelviewer-materials)

configure_viewer(modelviewer_terrain)

target_include_directories(modelviewer_terrain PRIVATE ${UI_INCLUDE_DIRS})

add_custom_command(TARGET modelviewer_terrain POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_terrain>/materials"
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:modelviewer_terrain>/assets/xian"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${MATERIAL_BINS}
            "$<TARGET_FILE_DIR:modelviewer_terrain>/materials/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xian/xian_meta.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xian/xian_height.r16"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xian/xian_ground.jpg"
            "$<TARGET_FILE_DIR:modelviewer_terrain>/assets/xian/"
    COMMENT "复制材质和西安地形数据到 modelviewer_terrain 目录")
