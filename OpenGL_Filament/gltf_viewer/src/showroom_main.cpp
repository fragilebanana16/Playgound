// ============================================================================
//  ModelViewer —— 最小 GLB 模型查看器（Filament）
//
//  当前阶段 3（控制面板）：
//    - 默认用 gltfio 加载 .glb（默认 assets/models/DamagedHelmet.glb）
//    - 相机按模型包围盒自动就位（阶段 1-c）；轨道相机 + 阻尼（阶段 1-d / 1-e）
//    - 把 .glb 拖到窗口上、或者按 F5 重新加载当前文件 —— 两条入口共用同一条
//      重载路径（阶段 2，见下面 gDropPath / gReloadPending 和 resetView()）
//    - 地面网格（阶段 2-b）：接太阳阴影的那块板子，见 materials/groundGrid.mat
//    - PBR 管线：IBL + 天空盒 + 太阳 + ACES tone mapping（阶段 1-a/1-b 的成果）
//    - 传 default|metal|rough 时回退到 PBR 三角形（用来隔离渲染问题）
//    - ImGui 控制面板（阶段 3，F1 开关）：画质开关 / 光照 / 地面参数 / 相机 / 调试
//      信息。面板本身在 src/ui.cpp 里画，这里只负责**把面板上的值落到 Filament**
//      （一个 applyControls 搞定，见帧循环前面那段）。
//
//  和官方 samples/gltf_viewer.cpp 的关系：
//    只取它的核心渲染路径，砍掉 FilamentApp / ViewerGui。
//    ImGui 照用官方那套（third_party/imgui + 从 libs/filagui 考来的胶水层），
//    渲染还是全归 Filament —— filagui 只把 ImGui 的 draw list 翻成
//    VertexBuffer / MaterialInstance。
//    材质一律走 createUbershaderProvider（预编译 ubershader），
//    所以**不需要 filamat**，加载是秒开而不是运行时编 shader ——
//    这也是 third_party 里能省掉 197 MB 的 filamat.lib 的前提。
//
//  三角形那条路的来历（阶段 1-a/1-b）：官方 samples/hellotriangle.cpp
//  是刻意做成最小的，必然不像 PBR：
//    unlit 材质 / 没有法线 / 没有光源 / 没有 IBL / 关掉后处理
//  这里全部补齐，具体对照见 README 第 4 节。
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_Y_LPARAM / GET_WHEEL_DELTA_WPARAM
#include <shellapi.h>   // DragAcceptFiles / DragQueryFileW / DragFinish（阶段 2 的拖放）

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <backend/PixelBufferDescriptor.h>

#include <camutils/Manipulator.h>

#include <filament/Box.h>
#include <filament/Engine.h>
#include <filament/Camera.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialEnums.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/TransformManager.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <gltfio/AssetLoader.h>
#include <gltfio/FilamentAsset.h>
#include <gltfio/FilamentInstance.h>
#include <gltfio/MaterialProvider.h>
#include <gltfio/ResourceLoader.h>
#include <gltfio/TextureProvider.h>
#include <gltfio/materials/uberarchive.h>

#include <image/Ktx1Bundle.h>
#include <ktxreader/Ktx1Reader.h>

#include <math/mat4.h>
#include <math/norm.h>
#include <math/quat.h>
#include <math/vec3.h>
#include <math/vec4.h>
#include <utils/EntityManager.h>

// 阶段 3 的控制面板（ImGui + filagui 都在 ui.cpp 里，这里只要 UiControls / UiLayer）
#include "ui.h"

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

// 定义在下面"资源路径"那一段（WndProc 里处理 WM_DROPFILES 要用，所以先声明）
std::string narrowUtf8(const wchar_t* wide);

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
bool  gRunning = true;
int   gWidth   = 1280;
int   gHeight  = 720;

// 窗口要不要真的显示出来。--shot 默认置 true（见参数解析处）：
// 截图路径必须挂在**真的原生窗口**上（Filament 的 swapchain 没有离屏后端），
// 但没必要把它弹到屏幕上 —— 一轮回归要跑十几遍，屏幕上就会反复闪模型/三角形。
// 隐藏窗口不影响渲染结果（像素是靠 readPixels 从默认帧缓冲读回来的），
// 所以 --shot 的 md5 基线不受影响。
bool  gWindowHidden = false;

// 轨道相机。ORBIT 模式的 update() 是空实现（camutils **自己**不带阻尼、也没有动画），
// 相机只在收到输入时才动 —— 所以 --shot 仍然是确定性的。
// （"拖拽带一点惯性和迟滞"是我们在外面又加的一层显示层平滑，见主循环前面那段注释；
//   它不改变上面这条性质。）
camutils::Manipulator<float>* gManipulator = nullptr;
bool gDragging = false;   // 是否正在拖拽（决定要不要把 WM_MOUSEMOVE 喂给相机）

// ---------------------------------------------------------------------------
// 轨道中心（pivot）的影子副本
//
// OrbitManipulator 把真正的 mPivot 藏在 private 里（camutils/Bookmark.h 那几个
// 参数的字段都只对 manipulator 自己是 friend），外面读不到。好在它对 pivot 的
// **行为是确定的**，照着复刻一份就行：
//
//   * 右键平移：mPivot 和 mEye / mTarget **三者同步平移**（OrbitManipulator.h:104-105），
//     位移量完全一样。所以平移期间把 eye 的位移量加到 pivot 上，和它内部那份精确相等；
//   * 左键旋转：绕 pivot 转，pivot 原地不动；
//   * 滚轮推拉：只有 eye 沿视线走（OrbitManipulator.h:117-119），pivot 不动；
//   * R 键 jumpToBookmark() 会把 mPivot 拉回 props.targetPosition（=模型包围盒中心）。
//
// ★ 这份影子不是锦上添花，是**必需的**：
//   下面那段阻尼插值的是"轨道参数"（方位角 / 仰角 / 距离），它需要一个原点。
//   原点如果写死成模型中心，那么一旦右键平移过，阻尼就会继续绕**旧的**模型中心
//   插值 —— 半径和朝向全错，相机就会从模型里穿过去。这正是"右键拖一下、再左右拖
//   就穿模"的根因（实测：平移 120px 后甩 200px，到*真 pivot* 的半径从 3.309
//   被削到 3.166，平移量越大偏得越狠）。
float3 gTrackedPivot = float3{ 0.0f, 0.0f, 0.0f };   // 当前轨道中心
float3 gPanPivot0    = float3{ 0.0f, 0.0f, 0.0f };   // 右键按下去那一刻的轨道中心
float3 gPanEye0      = float3{ 0.0f, 0.0f, 0.0f };   // 右键按下去那一刻的 eye
bool   gPanning      = false;                        // 右键平移进行中
bool   gPivotReset   = false;                        // R 复位：把轨道中心退回模型中心

// ---------------------------------------------------------------------------
// 拖放加载（阶段 2）
//
// WM_DROPFILES 是在消息泵里来的，而"换内容"要拆 GPU 资源（destroyModel、
// destroy 各种 buffer / 材质）。在 WndProc 里干这个风险太大：消息可以嵌套、
// 可以重入，而且此刻帧循环的相机状态正处在中间态。
//
// 所以 WndProc 只把路径抄下来，真正的加载放在帧循环开头、消息泵之后做 ——
// 那时候上一帧已经完整渲染完，状态是干净的。
// ---------------------------------------------------------------------------
std::string gDropPath;              // 最近一次拖进来的文件（UTF-8）
bool        gDropPending = false;   // 有待处理的拖放

// --view <hero|front|side|rear|low|top>：机位预设（fitCamera 的方向因子用它选）
int gViewPreset = 0;

// F5 = 重新加载当前文件。模型查看器的标准"我改完模型了，重看一眼"键：
// Blender 里导出覆盖同一个 .glb，切回来按 F5 就行，不用重启进程。
// 走的重载路径和拖放完全是同一条，只是文件路径用当前这个。
bool        gReloadPending = false; 

// 加载完那一刻的取景，R 键用它复位。
// 不能改用 Manipulator::getHomeBookmark()：那个是把 phi/theta 硬编码成 0 的
// （OrbitManipulator.h:159-160），复位后镜头会跑到 +Z 正前方，把 3/4 视角丢掉。
camutils::Bookmark<float> gHomeBookmark{};

// ---------------------------------------------------------------------------
// 控制面板（阶段 3）
//
// WndProc 是自由函数，够不到 main() 里的局部量，所以这两个用全局指针转一下：
//   * gUi     —— ImGui 层：转发消息、查 WantCapture*
//   * gUiCtl  —— 面板上的旋钮：F1 要能直接翻 showPanel
// main() 建好后就不再变，退出前才置空。
// ---------------------------------------------------------------------------
ui::UiLayer* gUi    = nullptr;
UiControls*  gUiCtl = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // ---- 先把消息喂给 ImGui（官方 Win32 输入后端）----
    // 它只填 ImGuiIO，**不画东西**（渲染还是 filagui 干的）。下面的分支再按
    // WantCapture* 决定"这条消息要不要同时交给相机 / 快捷键"：
    // 鼠标落在面板上时不该转相机，正在拖滑块时也不该触发 R / F5。
    // 用上一帧的标志是 ImGui 的规矩 —— io.WantCapture* 是在 NewFrame 里更新的。
    // 官方 FilamentApp2.cpp:509-546 就是这个套路。
    const bool uiWantsMouse = gUi != nullptr && gUi->wantsMouse();
    const bool uiWantsKeys  = gUi != nullptr && gUi->wantsKeyboard();
    if (gUi != nullptr) {
        gUi->feedMessage(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_SIZE: {
        const int w = LOWORD(lParam);
        const int h = HIWORD(lParam);
        gWidth  = w > 0 ? w : 1;
        gHeight = h > 0 ? h : 1;
        if (gManipulator) {
            gManipulator->setViewport(gWidth, gHeight);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            // 退出：不管面板要不要键盘都认，免得面板抢焦时"按了没反应"
            gRunning = false;
        } else if (wParam == VK_F1 && gUiCtl != nullptr) {
            // 面板显隐。★ 不能做成面板上的按钮：面板藏起来之后就点不到它了。
            gUiCtl->showPanel = !gUiCtl->showPanel;
        } else if (!uiWantsKeys && wParam == 'R' && gManipulator) {
            // 视角复位：回到刚加载完那个按包围盒算出来的取景。
            // 用我们自己存的那份，见 gHomeBookmark 的注释。
            gManipulator->jumpToBookmark(gHomeBookmark);
            // jumpToBookmark() 会把 mPivot 一起拉回 targetPosition（=模型中心），
            // 影子 pivot 也得跟着回去，否则阻尼会绕一个已经不存在的位置插值。
            gPivotReset = true;
        } else if (!uiWantsKeys && wParam == VK_F5) {
            // 重新加载当前文件（和拖放共用同一条重载路径，见 gReloadPending）
            gReloadPending = true;
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;   // 真正的 DestroyWindow 留到清理那一步
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // ---- 鼠标 → camutils::Manipulator ----
    // 键位照官方 FilamentApp2.cpp:1086-1108：
    //   左键 = 绕 targetPosition 旋转
    //   右键 = 平移（官方那个 strafe 参数写的是 button == 3）
    //   滚轮 = 推拉
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (gManipulator && !uiWantsMouse) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg == WM_RBUTTONDOWN);
            gDragging = true;
            // 捕获鼠标：拖到窗口外面也能继续拖，直到松开按键。
            // ★ 这一句会让 Windows 紧接着给本窗口**自己**发一条 WM_CAPTURECHANGED
            //   （按下鼠标时那份"隐式捕获"被释放又重新获取），见下面那条 case ——
            //   那里专门把它认出来放行，否则拖拽刚开始就会被自己收尾。
            //   ImGui 官方 Win32 后端在同一个消息里也会 SetCapture（imgui_impl_win32.cpp:696），
            //   所以这里其实是第二次；多问一句 GetCapture() 也躲不掉那条通知，
            //   干脆就按"自己发的通知要放行"来处理。
            SetCapture(hwnd);
            // 右键 = 平移。平移期间 mPivot 跟着 mEye 一起走，所以要记下起点，
            // 帧循环里才能把影子 pivot 同步搬过去（见 gTrackedPivot 的注释）。
            // grabBegin() 只记录状态、不动姿态，所以这里读到的 eye 就是平移起点。
            if (msg == WM_RBUTTONDOWN) {
                float3 e, t, u;
                gManipulator->getLookAt(&e, &t, &u);
                gPanPivot0 = gTrackedPivot;
                gPanEye0   = e;
                gPanning   = true;
            }
        }
        return 0;

    case WM_MOUSEMOVE:
        if (gManipulator && gDragging) {
            // 拖拽中途鼠标滑到面板上方也继续跟着走 —— gDragging 是按下时定下的，
            // 这里不再看 uiWantsMouse（否则"从模型上开始拖、拖过面板"会被中途截断）
            gManipulator->grabUpdate(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
            gPanning  = false;
            ReleaseCapture();
        }
        return 0;

    case WM_CAPTURECHANGED:
        // ★ 这是本工程最阴的一个坑（实测日志见 WM_LBUTTONDOWN 里 SetCapture 那段）：
        //   按下鼠标时系统已经给了本窗口一个"隐式捕获"，此时再 SetCapture(hwnd) 同一个
        //   窗口，Windows 会**先释放再重新获取**，然后给本窗口自己发一条
        //   WM_CAPTURECHANGED —— 实测 lParam 就是本 hwnd（lParam 按规矩是"拿到捕获的
        //   那个窗口"，这里就是自己）。
        //   那条通知不是"捕获被别人抢走"。要是当成拖拽结束，拖拽就会在按下的那一瞬间
        //   被自己收尾，用户看到的现象是**鼠标拖拽完全没反应**。
        //   （合成消息测不出来：SendMessage 不产生隐式捕获，所以以前一直没暴露。）
        if (reinterpret_cast<HWND>(lParam) == hwnd) {
            return 0;
        }
        // 真的被抢走捕获（Alt+Tab / 别的进程抢捕获）时要收尾，否则会一直卡在"拖拽中"。
        // （另外在松开按键时系统也会来一条 lParam == 0 的："捕获没了，也没给别人"。
        //   那条会走到这里把拖拽收尾 —— 无害，紧接着就是 WM_*BUTTONUP。）
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
            gPanning  = false;
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (gManipulator && !uiWantsMouse) {
            // 往前滚 GET_WHEEL_DELTA_WPARAM 是 +120。Manipulator.h 的约定是
            // "负数 = 拉近"，所以取反 —— 往前滚就是靠近模型。
            // ORBIT 模式的 scroll() 只用到第三个参数，x/y 传 0 就行
            //（官方也是 scroll(0, 0, x)）。
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);
        }
        return 0;

    // ---- 拖放：把一个 .glb 拖到窗口上就加载它（阶段 2）----
    // 前提是 main() 里调过 DragAcceptFiles(hwnd, TRUE)，否则系统根本不发这条消息。
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        wchar_t path[MAX_PATH] = {};
        // 第二个参数给 0 就是"取第 0 个文件"；返回的是写进去的字符数。
        const UINT n = DragQueryFileW(drop, 0, path, MAX_PATH);
        DragFinish(drop);            // 无论成败都要释放，否则泄的是 shell 的内存
        if (n > 0 && n < MAX_PATH && path[0] != L'\0') {
            gDropPath    = narrowUtf8(path);   // 宽字符 -> UTF-8，gltfio 要的是 UTF-8
            gDropPending = true;
        } else {
            // 只会出现在"自己给自己发 WM_DROPFILES"这类非正常场景：
            // HDROP 是 shell 分配在本进程里的，别人伪造的句柄在这儿是无效的。
            std::fprintf(stderr, "[drop] 拖放里没读到文件名（n=%u），忽略\n", n);
            std::fflush(stderr);
        }
        SetForegroundWindow(hwnd);   // 拖完把焦点还给窗口，免得之后 R / ESC 收不到
        return 0;
    }

    case WM_CONTEXTMENU:
        // 右键是用来平移的，别弹上下文菜单
        return 0;
    }
    // ★ 必须是 W 版！窗口类是用 RegisterClassExW 注册的（Unicode 窗口），
    //   而 UNICODE 宏没定义，裸写 DefWindowProc 会展开成 DefWindowProcA。
    //   DefWindowProcA 处理 WM_NCCREATE 时会把 CREATESTRUCTW::lpszName 这个
    //   UTF-16 指针当 ANSI 字符串读，"M\0o\0d\0..." 到第一个 0 就断，
    //   窗口标题于是只剩 "M"。这个 bug 藏得很深：标题栏看着没错，
    //   但 GetWindowTextLengthW 返回 1，任务栏和 Alt+Tab 显示的都是 "M"。
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ModelViewerWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExW(0, L"ModelViewerWndClass", title,
            WS_OVERLAPPEDWINDOW | (gWindowHidden ? 0 : WS_VISIBLE),
            CW_USEDEFAULT, CW_USEDEFAULT,
            r.right - r.left, r.bottom - r.top,
            nullptr, nullptr, hInstance, nullptr);
}

// UTF-8 -> UTF-16。命令行参数是 UTF-8 字节（main 的 argv），
// 而窗口标题要宽的，中文文件名得真转一次，不能按字节硬塞。
std::wstring widenUtf8(const char* utf8) {
    if (utf8 == nullptr || *utf8 == '\0') {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) {
        return {};
    }
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

// UTF-16 -> UTF-8。拖放拿到的是**宽字符**路径（DragQueryFileW），而 gltfio 和
// 我们自己的 readFile() 吃的都是 UTF-8 字节，所以得倒着转一次。
std::string narrowUtf8(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
    return out;
}

// 只取路径最后的文件名部分（窗口标题用，别把整条路径塞进标题栏）
const char* baseNameOf(const char* path) {
    const char* base = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
    }
    return base;
}

// 窗口标题
std::wstring windowTitle(bool triangleMode, const std::string& path) {
    if (triangleMode) {
        return L"ModelViewer - PBR Triangle";
    }
    return std::wstring(L"ModelViewer - ") + widenUtf8(baseNameOf(path.c_str()));
}

// ---------------------------------------------------------------------------
// 资源路径
//
// 优先用当前工作目录；如果在那儿找不到材质，就切到 exe 所在目录。
// 这样不管是从工程根目录启动、还是双击 exe、还是从别处启动都能跑起来。
// ---------------------------------------------------------------------------
void ensureAssetRoot() {
    if (std::ifstream("materials/litTriangle.filamat", std::ios::binary)) {
        return;
    }
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return;
    }
    const std::wstring exe(buf, n);
    const size_t pos = exe.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return;
    }
    SetCurrentDirectoryW(exe.substr(0, pos).c_str());
}

// ---------------------------------------------------------------------------
// 计时（用来定位关闭时到底慢在哪一步）
// ---------------------------------------------------------------------------
static double nowMs() {
    static const double invFreq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    static const long long t0 = [] {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        return c.QuadPart;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return 1000.0 * static_cast<double>(c.QuadPart - t0) * invFreq;
}

class Stopwatch {
public:
    Stopwatch() {
        QueryPerformanceFrequency(&mFreq);
        QueryPerformanceCounter(&mStart);
    }
    double ms() const {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return 1000.0 * static_cast<double>(now.QuadPart - mStart.QuadPart)
                / static_cast<double>(mFreq.QuadPart);
    }
private:
    LARGE_INTEGER mFreq{};
    LARGE_INTEGER mStart{};
};

// ---------------------------------------------------------------------------
// 工具
// ---------------------------------------------------------------------------
std::vector<uint8_t> readFile(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        return {};
    }
    const auto size = static_cast<size_t>(f.tellg());
    std::vector<uint8_t> buf(size);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
    return buf;
}

// ---------------------------------------------------------------------------
// 环境光照（IBL + 天空盒）
//
// 抄自 libs/filamentapp/src/IBL.cpp 的 loadFromKtx()，去掉 AssetLoader 依赖，
// 直接用 std::ifstream 读文件。三步：
//    1. 读 *_ibl.ktx  /  *_skybox.ktx
//    2. Ktx1Reader::createTexture 上传成 Filament Texture
//    3. IndirectLight（反射 + 球谐辐照度） + Skybox
//
// intensity 用 30000 是 filamentapp 里的常量 IBL_INTENSITY。
// ---------------------------------------------------------------------------
struct Environment {
    std::vector<uint8_t> bytesIbl;      // 保活：Ktx1Bundle 可能引用这段内存
    std::vector<uint8_t> bytesSky;
    Texture*       iblTexture    = nullptr;
    Texture*       skyTexture    = nullptr;
    IndirectLight* indirectLight = nullptr;
    Skybox*        skybox        = nullptr;
    float3         sh[9]         = {};
    bool           hasSh         = false;
};

bool loadEnvironment(Engine* engine, const char* prefix, Environment& env) {
    // ---- IBL 贴图 ----
    env.bytesIbl = readFile((std::string(prefix) + "_ibl.ktx").c_str());
    if (env.bytesIbl.empty()) {
        std::fprintf(stderr, "[warn] 读不到 %s_ibl.ktx\n", prefix);
        return false;
    }
    auto* iblBundle = new image::Ktx1Bundle(env.bytesIbl.data(),
            static_cast<uint32_t>(env.bytesIbl.size()));

    // 球谐系数必须在 createTexture 之前取，因为 createTexture 会接管并销毁 bundle
    env.hasSh = iblBundle->getSphericalHarmonics(env.sh);

    env.iblTexture = ktxreader::Ktx1Reader::createTexture(engine, iblBundle, false);

    // ---- 天空盒贴图 ----
    env.bytesSky = readFile((std::string(prefix) + "_skybox.ktx").c_str());
    if (env.bytesSky.empty()) {
        std::fprintf(stderr, "[warn] 读不到 %s_skybox.ktx\n", prefix);
        return false;
    }
    auto* skyBundle = new image::Ktx1Bundle(env.bytesSky.data(),
            static_cast<uint32_t>(env.bytesSky.size()));
    env.skyTexture = ktxreader::Ktx1Reader::createTexture(engine, skyBundle, false);

    // ---- IndirectLight ----
    // reflections: 镜面反射用的 mipmapped cubemap
    // irradiance : 漫反射用的球谐（3 阶 = 9 个系数），比只给 cubemap 质量好
    IndirectLight::Builder iblBuilder = IndirectLight::Builder()
            .reflections(env.iblTexture)
            .intensity(30000.0f);
    if (env.hasSh) {
        iblBuilder.irradiance(3, env.sh);
    }
    env.indirectLight = iblBuilder.build(*engine);

    // ---- Skybox ----
    // showSun(true) 会在天上画个太阳圆盘（只有场景里有 SUN 光源时才可见）
    env.skybox = Skybox::Builder()
            .environment(env.skyTexture)
            .showSun(true)
            .build(*engine);

    return true;
}

void destroyEnvironment(Engine* engine, Environment& env) {
    engine->destroy(env.indirectLight);
    engine->destroy(env.skybox);
    engine->destroy(env.iblTexture);
    engine->destroy(env.skyTexture);
    env.indirectLight = nullptr;
    env.skybox        = nullptr;
    env.iblTexture    = nullptr;
    env.skyTexture    = nullptr;
}

// ---------------------------------------------------------------------------
// 环境（IBL）列表：扫 assets/ibl/<name>/，只认 cmgen 烘出来的那一对
//     <name>_ibl.ktx     （反射 + 球谐）
//     <name>_skybox.ktx  （天空盒）
//
// 为什么不写死名单：加一套环境只要把烘好的目录丢进 assets/ibl，面板下拉
// 自动就多一项，不用改代码（POST_BUILD 会把整个 assets/ 拷到 exe 旁边）。
// 配对不齐的直接跳过并打一行 warn —— 多半是 cmgen 的 --deploy 目录名写错，
// 生成出来叫 ibl_ibl.ktx 那种（见 tools/make-ibl.ps1 顶部的说明）。
// ---------------------------------------------------------------------------
struct IblEntry {
    std::string name;    // 面板上显示的名字（= 目录名）
    std::string prefix;  // 传给 loadEnvironment 的前缀，不带 _ibl / _skybox
};

std::vector<IblEntry> scanIblDirectories(const char* root) {
    std::vector<IblEntry> out;
    WIN32_FIND_DATAA fd;
    const std::string pattern = std::string(root) + "\\*";
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        std::fprintf(stderr, "[warn] 扫不到环境目录：%s\n", root);
        return out;
    }
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            continue;
        }
        const char* name = fd.cFileName;
        if (name[0] == '.') {
            continue;
        }
        const std::string prefix = std::string(root) + "\\" + name + "\\" + name;
        const std::string iblPath = prefix + "_ibl.ktx";
        const std::string skyPath = prefix + "_skybox.ktx";
        const bool hasIbl = GetFileAttributesA(iblPath.c_str()) != INVALID_FILE_ATTRIBUTES;
        const bool hasSky = GetFileAttributesA(skyPath.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (!hasIbl || !hasSky) {
            std::fprintf(stderr, "[warn] 跳过环境 %s（缺 %s）\n", name,
                    hasIbl ? "_skybox.ktx" : "_ibl.ktx");
            continue;
        }
        out.push_back({ name, prefix });
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    // 名字排序：面板下拉的顺序稳定，不受目录创建顺序影响
    std::sort(out.begin(), out.end(),
            [](const IblEntry& a, const IblEntry& b) { return a.name < b.name; });
    return out;
}

// ---------------------------------------------------------------------------
// glTF 模型（gltfio）
//
// 官方 samples/gltf_viewer.cpp 的最小等价物：只留加载 + 渲染，
// 砍掉 FilamentApp / ViewerGui / 那些面板。
//
// 三步（照 AssetLoader.h 顶部注释里的官方用法）：
//    1. createUbershaderProvider + AssetLoader::create + createAsset(bytes)
//    2. ResourceLoader 注册贴图解码器 + loadResources(asset)
//    3. scene->addEntities(asset->getEntities(), asset->getEntityCount())
//
// 为什么只能用 ubershader：另一条路 createJitShaderProvider 要 filamat 在
// **运行时**编 shader（首次加载慢 1~2 秒），而 filamat.lib 有 197 MB，
// 我们没链它。ubershader 是预编译好的，秒开，代价是渲染时多一点分支。
// 这也是 third_party 能砍掉 197 MB 的前提，两条路是绑在一起的。
//
// 生命周期（照抄 gltf_viewer.cpp:913-950 的 cleanup()）：
//    destroyAsset -> destroyMaterials -> delete materials
//    -> delete resourceLoader -> delete 贴图解码器 -> AssetLoader::destroy
// 顺序不能乱：asset 用着 materials 建的材质，解码器又被 resourceLoader 用着。
// ---------------------------------------------------------------------------
struct Model {
    gltfio::AssetLoader*      assetLoader    = nullptr;
    gltfio::MaterialProvider* materials      = nullptr;
    gltfio::ResourceLoader*   resourceLoader = nullptr;
    gltfio::TextureProvider*  stbDecoder     = nullptr;   // image/png + image/jpeg
    gltfio::TextureProvider*  ktxDecoder     = nullptr;   // image/ktx2
    gltfio::FilamentAsset*    asset          = nullptr;
    Aabb                      bounds         = {};        // 模型空间包围盒
    bool                      ready          = false;
};

// 只负责拆，任何一步失败都能安全地部分调用
void destroyModel(Scene* scene, Model& m) {
    if (scene && m.asset) {
        // 官方 AssetLoader.h 示例的顺序：先把实体移出场景，再销毁 asset
        scene->removeEntities(m.asset->getEntities(), m.asset->getEntityCount());
    }
    if (m.assetLoader && m.asset) {
        m.assetLoader->destroyAsset(m.asset);   // 实体/组件/顶点缓冲/贴图
    }
    if (m.materials) {
        m.materials->destroyMaterials();        // ★ 不会自动调用，必须显式
    }
    delete m.materials;      m.materials      = nullptr;
    delete m.resourceLoader; m.resourceLoader = nullptr;
    delete m.stbDecoder;     m.stbDecoder     = nullptr;
    delete m.ktxDecoder;     m.ktxDecoder     = nullptr;
    if (m.assetLoader) {
        gltfio::AssetLoader::destroy(&m.assetLoader);
    }
    m.asset = nullptr;
    m.ready = false;
}

bool loadModel(Engine* engine, Scene* scene, const char* path, Model& m) {
    std::vector<uint8_t> bytes = readFile(path);
    if (bytes.empty()) {
        std::fprintf(stderr, "[fatal] 读不到模型 %s\n", path);
        return false;
    }

    // ---- 1. ubershader 材质提供者 + AssetLoader ----
    m.materials = gltfio::createUbershaderProvider(engine,
            UBERARCHIVE_DEFAULT_DATA, UBERARCHIVE_DEFAULT_SIZE);
    if (!m.materials) {
        std::fprintf(stderr, "[fatal] createUbershaderProvider 失败\n");
        return false;
    }

    gltfio::AssetConfiguration config = {};
    config.engine    = engine;
    config.materials = m.materials;
    // names 留空：不建 NameComponentManager，我们用不到节点名

    m.assetLoader = gltfio::AssetLoader::create(config);
    if (!m.assetLoader) {
        std::fprintf(stderr, "[fatal] AssetLoader::create 失败\n");
        destroyModel(nullptr, m);
        return false;
    }

    m.asset = m.assetLoader->createAsset(bytes.data(),
            static_cast<uint32_t>(bytes.size()));
    if (!m.asset) {
        std::fprintf(stderr, "[fatal] 解析失败（不是合法的 glTF/GLB？）: %s\n", path);
        destroyModel(nullptr, m);
        return false;
    }
    // 源码字节 AssetLoader 已经解析完了，可以放掉
    bytes.clear();
    bytes.shrink_to_fit();

    // ---- 2. 资源加载（几何 + 贴图）----
    gltfio::ResourceConfiguration resConfig = {};
    resConfig.engine = engine;
    resConfig.normalizeSkinningWeights = true;   // 畸形蒙皮权重也兜住
    // 注意：resConfig.gltfPath 在 1.77 已经标了 UTILS_DEPRECATED，且我们只加载
    // 自包含的 .glb（没有外部 .bin / 贴图 URI 要靠它解析），所以不设它 ——
    // 顺带避免 C4996 弃用警告。

    m.resourceLoader = new gltfio::ResourceLoader(resConfig);
    m.stbDecoder     = gltfio::createStbProvider(engine);
    m.ktxDecoder     = gltfio::createKtx2Provider(engine);
    m.resourceLoader->addTextureProvider("image/png",  m.stbDecoder);
    m.resourceLoader->addTextureProvider("image/jpeg", m.stbDecoder);
    m.resourceLoader->addTextureProvider("image/ktx2", m.ktxDecoder);

    // loadResources 在 1.77 是**同步**的，阻塞到贴图解码完成为止。
    // 官方 Viewer 用 asyncBeginLoad + 每帧 asyncUpdateLoad 是为了加载时还能
    // 显示进度条；我们只加载一个模型，同步反而让后面的代码简单得多 ——
    // 不需要轮询、也不存在"还没加载完就渲染"的中间态。
    if (!m.resourceLoader->loadResources(m.asset)) {
        std::fprintf(stderr, "[fatal] loadResources 失败（贴图/缓冲解码出错）\n");
        destroyModel(nullptr, m);
        return false;
    }

    // ---- 包围盒（相机拟合用）----
    // ★ 必须排在 releaseSourceData() **前面**！
    //   recomputeBoundingBoxes() 要真去读 cgltf 里的顶点数据，而
    //   releaseSourceData() 干的正是把那份源码数据释放掉。顺序反了 Filament
    //   会直接抛 Precondition 并终止进程（错误信息：Do not call
    //   releaseSourceData before recomputeBoundingBoxes）。
    //   官方 gltf_viewer.cpp:573-577 也是这个相对顺序。
    //
    //   getBoundingBox()（asset 级）只反映 glTF accessor 里写的 min/max；
    //   recomputeBoundingBoxes()（instance 级）才是把顶点读一遍算出来的，
    //   节点变换也含在内。拟合相机要用后者。
    if (gltfio::FilamentInstance* instance = m.asset->getInstance()) {
        instance->recomputeBoundingBoxes();
        m.bounds = instance->getBoundingBox();
    }

    // 顶点/贴图已经上 GPU，现在可以释放 CPU 侧的 glTF 源码数据了
    m.asset->releaseSourceData();

    // ---- 3. 进场景 ----
    scene->addEntities(m.asset->getEntities(), m.asset->getEntityCount());

    // ---- 3b. 阴影：glTF 的 renderable 默认 castShadows = false ----
    // RenderableManager.h:388 原话 "Controls if this renderable casts shadows,
    // false by default" —— 所以光开 View 的阴影总开关没用，得每个可绘制对象
    // 显式打开，否则阴影贴图里是空的，画面上一点影子都没有。
    // receiveShadows 默认是 true（同文件 :399），写出来只为自明。
    {
        RenderableManager& rm = engine->getRenderableManager();
        const Entity* renderables = m.asset->getRenderableEntities();
        const size_t  count       = m.asset->getRenderableEntityCount();
        for (size_t i = 0; i < count; ++i) {
            RenderableManager::Instance inst = rm.getInstance(renderables[i]);
            rm.setCastShadows(inst, true);
            rm.setReceiveShadows(inst, true);
        }
    }

    if (m.bounds.isEmpty()) {
        // 兜底：给个 1 单位立方体，别让相机跑到无穷远
        m.bounds = Aabb{ float3{ -0.5f }, float3{ 0.5f } };
        std::fprintf(stderr, "[warn] 模型包围盒为空，用默认 1 单位立方体兜底\n");
    }

    m.ready = true;
    return true;
}

// 加载成功后打的那几行（启动和拖放加载共用，方便核对日志）
void printLoaded(const std::string& path, const Model& m) {
    if (!m.ready || !m.asset) {
        return;
    }
    const float3 mn = m.bounds.min;      // Aabb 直接暴露 min/max（getMin 是 Box 的）
    const float3 mx = m.bounds.max;
    std::printf(" [model]    %s\n", path.c_str());
    std::printf(" [stats]    entity=%zu  renderable=%zu  (glTF 层级节点数 / 可绘制数)\n",
            m.asset->getEntityCount(), m.asset->getRenderableEntityCount());
    std::printf(" [bounds]   min=(%.3f %.3f %.3f)  max=(%.3f %.3f %.3f)\n",
            mn.x, mn.y, mn.z, mx.x, mx.y, mx.z);
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------
// 展厅：镜面地板 + 背景盒（四面墙 + 天花板）
//
//  几何只有一份 **1x1 的单位方片**（局部 xz ∈ [-0.5, 0.5]、y = 0、法线 +Y），
//  地板和墙都用它 —— 墙是同一块方片转 90°。换模型时只改变换矩阵，
//  顶点/索引缓冲和 renderable 一个都不重建。
//
//  两套材质：
//    * 地板 materials/studioFloor.mat —— 低粗糙度 + 清漆 = 镜面；
//      车下的光池、远处的衰减都在着色器里按世界坐标算。
//    * 墙   materials/studioWall.mat  —— 哑光深灰、下亮上暗；
//      别做成纯黑，否则车顶和轮胎的轮廓会糊在背景里。
//
//  ★ 墙是**单面**（culling:none 只是为了让同一块几何能翻过来用），
//    相机被推到盒子外面时会看到背面 —— 这是刻意接受的：
//    展厅的取景半径就那么大，正常操作不会把镜头拉到墙外。
// ---------------------------------------------------------------------------
struct Studio {
    Entity            floor    = {};        // 地板
    Entity            walls[5] = {};        // 0..3 = 四面墙，4 = 天花板
    Material*         floorMat = nullptr;
    MaterialInstance* floorMi  = nullptr;
    Material*         wallMat  = nullptr;
    MaterialInstance* wallMi   = nullptr;
    // 面光板（RectAreaLight 观感）：发光软箱 + 漫反射替身（聚光灯）
    Entity            panel    = {};        // 发光板本体（unlit，双面）
    Entity            spot     = {};        // 板心正下方朝下的聚光灯
    float3            panelPos = {};        // 板心（applyStudioParams 算板面坐标要用）
    Material*         panelMat = nullptr;
    MaterialInstance* panelMi  = nullptr;
    VertexBuffer*     panelVb  = nullptr;    // 面板专用（带 UV0），和地板不共用
    VertexBuffer*     vb       = nullptr;
    IndexBuffer*      ib       = nullptr;
    // 摆好之后的尺度，applyStudioParams() 要用（世界坐标参数）
    float3            center   = {};
    float             half     = 1.0f;      // 墙到中心的距离
    float             height   = 1.0f;      // 天花板高度
    bool              ready    = false;
};

// Filament **没有独立的 normal 属性**：法线是打包进 TANGENTS 的四元数
// （和上面的三角形完全一样：quatf::fromDirectedRotation({0,0,1}, n) -> packSnorm16）。
// 地面的法线全是 +Y，所以四个顶点共用同一个四元数。
struct GroundVertex {
    float3 position;    // offset  0  FLOAT3
    short4 tangents;    // offset 12  SHORT4 normalized（法线四元数）
};
static_assert(sizeof(GroundVertex) == 20, "布局和 attribute offset 必须一致");

// 面光板顶点：没有切线（unlit 用不到法线），多带一组 UV0 给边缘渐隐用。
// ★ 别想着用 getWorldPosition() 在片元里反算板面坐标 —— unlit 的片元拿
//   不到插值过的世界坐标 varying，返回垃圾值，整块板会黑成纯 0（试过）。
struct PanelVertex {
    float3 position;    // offset  0  FLOAT3
    float2 uv;          // offset 12  FLOAT2
};
static_assert(sizeof(PanelVertex) == 20, "布局和 attribute offset 必须一致");

// 地面边长 = 包围球半径 × 这个系数。
// ⚠ 相机远平面必须知道这个数（见帧循环里的 camFar），否则地面会被远平面横切一刀。
constexpr float kGroundSideFactor = 6.0f;

// 展厅盒子的尺度（同样按包围球半径算）：
//   墙到中心的距离 ×3 —— 车（约 4.6 单位长）周围留出足够空地，
//   同时保证整个盒子落在上面那个远平面里面。
//   天花板高度 ×2.6 —— 灯带在 HDR 的"天花板"上，这里只是把背景封起来。
constexpr float kStudioHalfFactor   = 3.0f;
constexpr float kStudioHeightFactor = 2.6f;

// 绕序必须让**朝上**那一面算正面（材质里是 culling : back）：
// 判定法 (b-a) × (c-a) 要指向 +y。反了的话地面从上面看会整块消失。
const uint16_t GROUND_INDICES[6] = { 0, 2, 1,  0, 3, 2 };

// 地面法线（+Y）打包成 Filament 的 TANGENTS 四元数。
// 和三角形的 makeVertex() 里那两行完全一样：从 +Z 转到目标法线。
short4 makeGroundTangents() {
    const quatf q = quatf::fromDirectedRotation(float3{ 0.0f, 0.0f, 1.0f },
                                                float3{ 0.0f, 1.0f, 0.0f });
    return packSnorm16(float4{ q.x, q.y, q.z, q.w });
}

bool createStudio(Engine* engine, Scene* scene, Studio& s) {
    const std::vector<uint8_t> floorData = readFile("materials/studioFloor.filamat");
    const std::vector<uint8_t> wallData  = readFile("materials/studioWall.filamat");
    const std::vector<uint8_t> panelData = readFile("materials/rectLight.filamat");
    if (floorData.empty() || wallData.empty() || panelData.empty()) {
        std::fprintf(stderr, "[警告] 读不到 materials/studio{Floor,Wall}/rectLight.filamat，这一轮没有展厅\n"
                             "       先跑一次 cmake --build --preset release --target modelviewer-materials\n");
        return false;
    }

    s.floorMat = Material::Builder().package(floorData.data(), floorData.size()).build(*engine);
    s.floorMi  = s.floorMat->createInstance();
    s.wallMat  = Material::Builder().package(wallData.data(), wallData.size()).build(*engine);
    s.wallMi   = s.wallMat->createInstance();
    s.panelMat = Material::Builder().package(panelData.data(), panelData.size()).build(*engine);
    s.panelMi  = s.panelMat->createInstance();

    // ★ 顶点数据必须比这条语句活得久。
    //   BufferDescriptor 的第三个参数（释放回调）传的是 nullptr —— 意思是
    //   "这块内存不归你管"，那就得由我们保证它活到 GPU 真的把数据拷走那一刻。
    //   （之前写成局部数组，函数一返回就没了，地面于是变成一堵歪墙 / 干脆消失。）
    static const GroundVertex verts[4] = {
        { float3{ -0.5f, 0.0f, -0.5f }, makeGroundTangents() },
        { float3{  0.5f, 0.0f, -0.5f }, makeGroundTangents() },
        { float3{  0.5f, 0.0f,  0.5f }, makeGroundTangents() },
        { float3{ -0.5f, 0.0f,  0.5f }, makeGroundTangents() },
    };

    s.vb = VertexBuffer::Builder()
            .vertexCount(4)
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(GroundVertex))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(GroundVertex))
            .normalized(VertexAttribute::TANGENTS)
            .build(*engine);
    s.vb->setBufferAt(*engine, 0,
            VertexBuffer::BufferDescriptor(verts, sizeof(verts), nullptr));

    s.ib = IndexBuffer::Builder()
            .indexCount(6)
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);
    s.ib->setBuffer(*engine,
            IndexBuffer::BufferDescriptor(GROUND_INDICES, sizeof(GROUND_INDICES), nullptr));

    TransformManager& tcm = engine->getTransformManager();

    // 地板：单位方片直接铺开（法线 +Y 已由 GROUND_INDICES 的绕序保证是正面）
    s.floor = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox({ { -0.5f, -0.001f, -0.5f }, { 0.5f, 0.001f, 0.5f } })
            .material(0, s.floorMi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, s.vb, s.ib, 0, 6)
            .receiveShadows(true)   // ★ 车在脚下的接触阴影就落在这块板子上
            .castShadows(false)     // 自己不投阴影，也别把阴影贴图的包围盒撑大
            .culling(false)         // 地板是"画框"，别因为包围盒贴着视锥边被剔掉
            .build(*engine, s.floor);
    scene->addEntity(s.floor);
    tcm.create(s.floor);

    // 四面墙 + 天花板：同一份 vb/ib，只是变换不同
    for (int i = 0; i < 5; ++i) {
        s.walls[i] = EntityManager::get().create();
        RenderableManager::Builder(1)
                .boundingBox({ { -0.5f, -0.001f, -0.5f }, { 0.5f, 0.001f, 0.5f } })
                .material(0, s.wallMi)
                .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, s.vb, s.ib, 0, 6)
                .receiveShadows(true)
                .castShadows(false)
                .culling(false)
                .build(*engine, s.walls[i]);
        scene->addEntity(s.walls[i]);
        tcm.create(s.walls[i]);
    }

    // 面光板：车顶上方悬一块发光软箱。Filament 1.77 没有面光源（LightManager
    // 只有 SUN/POINT/SPOT/FOCUSED_SPOT），用三件套凑 RectAreaLight 的观感：
    //   ① 发光板本体（这里，unlit HDR）—— "看得见"的那一半；
    //   ② 板的矩形镜射 —— 地板/车漆的 SSR 自然负责；
    //   ③ 漫反射替身 —— 下面那盏朝下的聚光灯。
    // 板复用同一份单位四片几何；材质 culling : none，不用翻面。
    s.panel = EntityManager::get().create();
    static const PanelVertex panelVerts[4] = {
        { float3{ -0.5f, 0.0f, -0.5f }, float2{ 0.0f, 0.0f } },
        { float3{  0.5f, 0.0f, -0.5f }, float2{ 1.0f, 0.0f } },
        { float3{  0.5f, 0.0f,  0.5f }, float2{ 1.0f, 1.0f } },
        { float3{ -0.5f, 0.0f,  0.5f }, float2{ 0.0f, 1.0f } },
    };
    s.panelVb = VertexBuffer::Builder()
            .vertexCount(4)
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(PanelVertex))
            .attribute(VertexAttribute::UV0,      0, VertexBuffer::AttributeType::FLOAT2, 12, sizeof(PanelVertex))
            .build(*engine);
    s.panelVb->setBufferAt(*engine, 0,
            VertexBuffer::BufferDescriptor(panelVerts, sizeof(panelVerts), nullptr));
    RenderableManager::Builder(1)
            .boundingBox({ { -0.5f, -0.001f, -0.5f }, { 0.5f, 0.001f, 0.5f } })
            .material(0, s.panelMi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, s.panelVb, s.ib, 0, 6)
            .receiveShadows(false)
            .castShadows(false)     // 板自己不投影（聚光灯就在板心，投了也没意义）
            .culling(false)
            .build(*engine, s.panel);
    scene->addEntity(s.panel);
    tcm.create(s.panel);

    // 漫反射替身：位置来自 transform（placeStudio 里摆到板心），方向在
    // 光组件里（-Y 朝下）。开投影 —— 车在正下方，多一层接触阴影。
    s.spot = EntityManager::get().create();
    LightManager::Builder(LightManager::Type::SPOT)
            .color({ 1.0f, 0.98f, 0.94f })
            .intensity(8000.0f)    // 每帧被 applyControls() 按面板/CLI 同步
            .direction(float3{ 0.0f, -1.0f, 0.0f })
            .castShadows(true)
            .build(*engine, s.spot);
    scene->addEntity(s.spot);
    tcm.create(s.spot);
    {
        LightManager& lm = engine->getLightManager();
        lm.setSpotLightCone(lm.getInstance(s.spot), 25.0f, 35.0f);
    }

    s.ready = true;
    return true;
}

void destroyStudio(Engine* engine, Scene* scene, Studio& s) {
    if (!s.ready && !s.floor) {
        return;
    }
    if (scene) {
        for (Entity e : s.walls) {
            if (e) {
                scene->remove(e);
            }
        }
        if (s.floor) {
            scene->remove(s.floor);
        }
        if (s.panel) {
            scene->remove(s.panel);
        }
        if (s.spot) {
            scene->remove(s.spot);
        }
    }
    if (engine) {
        for (Entity e : s.walls) {
            if (e) {
                engine->destroy(e);     // 连变换组件一起
            }
        }
        if (s.floor) {
            engine->destroy(s.floor);
        }
        if (s.panel) {
            engine->destroy(s.panel);
        }
        if (s.spot) {
            engine->destroy(s.spot);
        }
        engine->destroy(s.floorMi);
        engine->destroy(s.floorMat);
        engine->destroy(s.wallMi);
        engine->destroy(s.wallMat);
        engine->destroy(s.panelMi);
        engine->destroy(s.panelMat);
        engine->destroy(s.panelVb);
        engine->destroy(s.vb);
        engine->destroy(s.ib);
    }
    s = Studio{};
}

// ---------------------------------------------------------------------------
// 模型 AABB 线框（面板 "显示 AABB"）
//
// 和地面同一个套路：**几何只有一份单位盒子**（±0.5），换内容时只改变换 ——
//   缩放 = 包围盒尺寸、平移 = 包围盒中心。
// 于是拖放 / F5 换模型都不用重建 buffer，改一次 TransformManager 就完事。
//
// 12 条棱用 LINES 画（24 个索引 = 16 + 8），线宽就是驱动的 1 像素。
// 材质 materials/aabb.mat：unlit + 不写深度（被模型挡住的那几段看不见，
// 但线不会把模型挖掉）。
//
// 默认**不进场景**（面板勾上才加）——所以不带 --aabb 时渲染结果一位不变。
// ---------------------------------------------------------------------------
struct AabbWire {
    Entity            entity   = {};
    Material*         material = nullptr;
    MaterialInstance* mi       = nullptr;
    VertexBuffer*     vb       = nullptr;
    IndexBuffer*      ib       = nullptr;
    bool              ready    = false;
};

// 单位盒子的 8 个角：前 4 个 z = -0.5，后 4 个 z = +0.5
static const float3 AABB_CORNERS[8] = {
    { -0.5f, -0.5f, -0.5f }, {  0.5f, -0.5f, -0.5f },
    {  0.5f,  0.5f, -0.5f }, { -0.5f,  0.5f, -0.5f },
    { -0.5f, -0.5f,  0.5f }, {  0.5f, -0.5f,  0.5f },
    {  0.5f,  0.5f,  0.5f }, { -0.5f,  0.5f,  0.5f },
};

// 12 条棱 = 24 个索引：2 个底面各 4 条 + 6 条立柱
static const uint16_t AABB_EDGES[24] = {
    0, 1,  1, 2,  2, 3,  3, 0,     // 后面（z = -0.5）
    4, 5,  5, 6,  6, 7,  7, 4,     // 前面（z = +0.5）
    0, 4,  1, 5,  2, 6,  3, 7,     // 立柱
};

bool createAabbWire(Engine* engine, AabbWire& a) {
    const std::vector<uint8_t> matData = readFile("materials/aabb.filamat");
    if (matData.empty()) {
        std::fprintf(stderr, "[警告] 读不到 materials/aabb.filamat，这一轮不画 AABB\n");
        return false;
    }

    a.material = Material::Builder()
            .package(matData.data(), matData.size())
            .build(*engine);
    a.mi = a.material->createInstance();
    // 琥珀黄，稍微留一点透明度：压在模型边缘上时不至于糊死轮廓
    a.mi->setParameter("color", float4{ 1.000f, 0.760f, 0.180f, 0.900f });

    // 顶点数据是静态数组，生命周期比这条语句长 ——和三角形那边一样，
    // BufferDescriptor 的释放回调传 nullptr 表示"这块内存不归你管"。
    a.vb = VertexBuffer::Builder()
            .vertexCount(8)
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,
                    0, sizeof(float3))
            .build(*engine);
    a.vb->setBufferAt(*engine, 0,
            VertexBuffer::BufferDescriptor(AABB_CORNERS, sizeof(AABB_CORNERS), nullptr));

    a.ib = IndexBuffer::Builder()
            .indexCount(24)
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);
    a.ib->setBuffer(*engine,
            IndexBuffer::BufferDescriptor(AABB_EDGES, sizeof(AABB_EDGES), nullptr));

    a.entity = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox({ { -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f } })
            .material(0, a.mi)
            .geometry(0, RenderableManager::PrimitiveType::LINES, a.vb, a.ib, 0, 24)
            .culling(false)
            .receiveShadows(false)
            .castShadows(false)     // 别把阴影贴图的包围盒撑大
            .build(*engine, a.entity);

    // 之后靠 setTransform 摆位置（变换组件不会自己出现）
    TransformManager& tcm = engine->getTransformManager();
    tcm.create(a.entity);

    a.ready = true;
    return true;
}

// 把单位盒子摆到包围盒上（缩放 + 居中）
void placeAabbWire(Engine* engine, AabbWire& a, const Aabb& box) {
    if (!a.ready) {
        return;
    }
    const float3 mn = box.min;
    const float3 mx = box.max;
    const float3 size{ std::max(mx.x - mn.x, 1.0e-5f),
                       std::max(mx.y - mn.y, 1.0e-5f),
                       std::max(mx.z - mn.z, 1.0e-5f) };
    const float3 center = (mn + mx) * 0.5f;

    TransformManager& tcm = engine->getTransformManager();
    tcm.setTransform(tcm.getInstance(a.entity),
            mat4f::translation(center) * mat4f::scaling(size));
}

// 显示 / 隐藏：只 add/remove，不动资源（帧循环只在开关**变**的时候调）
void setAabbWireVisible(Scene* scene, AabbWire& a, bool visible) {
    if (!scene || !a.ready || !a.entity) {
        return;
    }
    if (visible) {
        scene->addEntity(a.entity);
    } else {
        scene->remove(a.entity);
    }
}

void destroyAabbWire(Engine* engine, Scene* scene, AabbWire& a) {
    if (scene && a.entity) {
        scene->remove(a.entity);
    }
    if (engine && a.entity) {
        engine->destroy(a.entity);
    }
    if (engine) {
        engine->destroy(a.mi);
        engine->destroy(a.material);
        engine->destroy(a.vb);
        engine->destroy(a.ib);
    }
    a = AabbWire{};
}

// 展厅材质参数（面板"地板 / 背景"那一栏调的就是这几个）。
// placeStudio() 和面板的"脏值应用"共用这一份 —— 分两处写迟早会不一致。
void applyStudioParams(Studio& s, float radius, const UiControls& ctl) {
    if (!s.ready) {
        return;
    }

    // 地板：底色**近黑** —— 暗室里这个地板的亮度大头是漫反射（这轮才定位到）：
    //   albedo 0.02 在 IBL 70000 lux 下漫反射就有 0.5+ 的灰白，把"深色镜面
    //   地台"顶成一片讲不通的白 wash。压到 0.006 后漫反射只剩一层暗托底，
    //   灯带反射条和车影照旧（镜面项走 reflectance / clearCoat，不吃 albedo）。
    const float tint = std::max(ctl.floorTint, 0.0f);
    s.floorMi->setParameter("baseColor", float4{ 0.006f * tint, 0.0062f * tint,
                                                0.0070f * tint, 1.0f });
    s.floorMi->setParameter("roughness", std::max(ctl.floorRoughness, 0.0f));
    // ★ reflectance 压到 0.5：0.95 时和清漆层**叠成两瓣镜面**，灯带的高光条
    //   粗成一片白 flood；0.5 让底层的也是第二瓣弱化，主镜面交给清漆 ——
    //   地板高光只剩一条干净的灯带像。
    s.floorMi->setParameter("reflectance", 0.5f);
    s.floorMi->setParameter("clearCoat", 1.0f);
    s.floorMi->setParameter("clearCoatRoughness", std::max(ctl.floorRoughness * 0.6f, 0.0f));
    s.floorMi->setParameter("center", float3{ s.center.x, s.center.y, s.center.z });
    s.floorMi->setParameter("radius", std::max(radius, 0.001f));
    s.floorMi->setParameter("pool", std::max(ctl.floorPool, 0.0f) * tint);

    // 背景墙：哑光深灰（不是纯黑，否则车的轮廓线会糊掉），底部一圈微亮
    const float wt = std::max(ctl.wallTint, 0.0f);
    s.wallMi->setParameter("baseColor", float4{ 0.055f * wt, 0.056f * wt, 0.060f * wt, 1.0f });
    s.wallMi->setParameter("roughness", 0.88f);
    s.wallMi->setParameter("reflectance", 0.25f);
    s.wallMi->setParameter("floorY", s.center.y);
    s.wallMi->setParameter("height", std::max(s.height, 0.001f));
    s.wallMi->setParameter("bottomGlow", 0.012f * wt);

    // 面光板：HDR 发光（>1 才喂得饱 bloom 和 SSR 镜射）。
    //   边缘渐隐在 shader 里用 UV0 算（面板几何自带 UV；世界坐标反算不可行，
    //   见 rectLight.mat 里的注释）。
    s.panelMi->setParameter("glow", float3{ 6.0f, 5.9f, 5.6f });
    s.panelMi->setParameter("soft", 0.35f);
}

// 把整个展厅摆到 (center.x, floorY, center.z)，尺度取包围球半径的倍数（见 kStudioHalfFactor）。
void placeStudio(Engine* engine, Studio& s, float3 center, float floorY, float radius) {
    if (!s.ready) {
        return;
    }

    const float half   = std::max(radius * kStudioHalfFactor, 0.001f);
    const float height = std::max(radius * kStudioHeightFactor, 0.001f);

    TransformManager& tcm = engine->getTransformManager();

    // 地板：单位方片直接缩放铺开（局部就是 1x1，所以边长直接就是缩放）
    tcm.setTransform(tcm.getInstance(s.floor),
            mat4f::translation(float3{ center.x, floorY, center.z })
            * mat4f::scaling(float3{ half * 2.0f, 1.0f, half * 2.0f }));

    // 墙：把单位方片的局部基映射成 (u, n, up)
    //   局部 X -> u（墙的横向）、局部 Y -> n（朝内的法线）、局部 Z -> 竖直
    // 这样同一块几何转一下就能当四面墙；材质里是 culling:none，绕序无所谓。
    const auto wall = [&](int i, float3 pos, float3 n, float3 up, float w, float h) {
        const float3 u = normalize(cross(n, up));
        mat4f basis;
        basis[0] = float4{ u,  0.0f };   // 局部 X -> 墙的横向
        basis[1] = float4{ n,  0.0f };   // 局部 Y -> 法线
        basis[2] = float4{ up, 0.0f };   // 局部 Z -> 竖直
        basis[3] = float4{ pos, 1.0f };
        tcm.setTransform(tcm.getInstance(s.walls[i]),
                basis * mat4f::scaling(float3{ w, 1.0f, h }));
    };

    const float3 up  = float3{ 0.0f, 1.0f, 0.0f };
    const float  yMid = floorY + height * 0.5f;
    const float  yTop = floorY + height;

    // 背面 / 前面 / 右墙 / 左墙（法线都朝盒子内侧），最后一面是天花板
    wall(0, float3{ center.x, yMid, center.z + half }, float3{ 0.0f, 0.0f, -1.0f }, up,
         half * 2.0f, height);
    wall(1, float3{ center.x, yMid, center.z - half }, float3{ 0.0f, 0.0f,  1.0f }, up,
         half * 2.0f, height);
    wall(2, float3{ center.x + half, yMid, center.z }, float3{ -1.0f, 0.0f, 0.0f }, up,
         half * 2.0f, height);
    wall(3, float3{ center.x - half, yMid, center.z }, float3{  1.0f, 0.0f, 0.0f }, up,
         half * 2.0f, height);
    wall(4, float3{ center.x, yTop, center.z }, float3{ 0.0f, -1.0f, 0.0f },
         float3{ 0.0f, 0.0f, 1.0f }, half * 2.0f, half * 2.0f);

    // 面光板：悬在车顶上方约 0.50 天花板高度，宽 1.6R、深 0.75R，水平放置。
    //   （挂低了才进英雄/侧面机位的画幅 —— 真实车摄柔光箱也就悬在车顶上
    //   一点；挂太高只有俯瞰机位看得见它。尺寸别太大，否则俯瞰位整辆车
    //   都被板挡住。）
    const float  panelY  = floorY + height * 0.50f;
    const float2 panelWH = { radius * 1.6f, radius * 0.75f };
    s.panelPos = float3{ center.x, panelY, center.z };
    tcm.setTransform(tcm.getInstance(s.panel),
            mat4f::translation(s.panelPos)
            * mat4f::scaling(float3{ panelWH.x, 1.0f, panelWH.y }));
    // 聚光灯替身跟着板心走（点/聚光灯的位置 = transform 的平移分量）
    tcm.setTransform(tcm.getInstance(s.spot), mat4f::translation(s.panelPos));

    s.center = float3{ center.x, floorY, center.z };
    s.half   = half;
    s.height = height;
}

// ---------------------------------------------------------------------------
//  车身漆：把 glTF 的 "Body" 材质换成 materials/carPaint.mat
//
//  gltfio 给每个 glTF 材质建一个 MaterialInstance（ubershader），车身的
//  renderable（8 个 primitive）都指着它。这里把那几个槽位**换掉**：
//    * 换的只是 renderable 上挂的材质指针，几何/变换一点没动；
//    * 原实例留在 slots 里，"原厂车漆"模式按原样塞回去；
//    * 换材质需要 gltfio 的顶点布局满足新材质的要求 —— carPaint.mat 只用
//      POSITION + TANGENTS（法线），glTF 的体网格肯定有，所以不会有警告。
//
//  ★ 只看材质名字（glTF 里叫 "Body"）不可靠：不同导出器的命名五花八门。
//    名字对不上就退回到"glTF 材质数组里的第 2 个"（gltfio 是照数组顺序建实例的），
//    并把所有名字打到控制台，方便换模型时一眼看出该改哪个。
// ---------------------------------------------------------------------------
struct CarPaint {
    Material*         material = nullptr;
    MaterialInstance* mi       = nullptr;
    bool              ready    = false;
    bool              bound    = false;

    struct Slot {
        RenderableManager::Instance ri;
        size_t                      prim;
        MaterialInstance*           original;
    };
    std::vector<Slot> slots;

    std::vector<std::string> names;    // 诊断用：材质实例名字
};

bool createCarPaint(Engine* engine, CarPaint& p) {
    const std::vector<uint8_t> matData = readFile("materials/carPaint.filamat");
    if (matData.empty()) {
        std::fprintf(stderr, "[警告] 读不到 materials/carPaint.filamat，车身保持 glTF 原材质\n");
        return false;
    }
    p.material = Material::Builder().package(matData.data(), matData.size()).build(*engine);
    p.mi       = p.material->createInstance();

    // 出厂参数 = "流光溢彩"预设（和 ui.cpp 的 applyPaintPreset(1) 一致）：
    // 深色金属底色 + 珠光蓝紫，变化只随视角，没有时间动画。
    p.mi->setParameter("baseColor", float4{ 0.05f, 0.38f, 0.45f, 1.0f });
    p.mi->setParameter("topColor", float3{ 0.28f, 0.42f, 0.85f });
    p.mi->setParameter("iridescence", 1.0f);
    p.mi->setParameter("iridPower", 1.4f);
    p.mi->setParameter("metallic", 0.95f);
    p.mi->setParameter("roughness", 0.24f);
    p.mi->setParameter("clearCoat", 1.0f);
    p.mi->setParameter("clearCoatRoughness", 0.03f);
    p.mi->setParameter("flake", 0.05f);

    p.ready = true;
    return true;
}

// 找 glTF 里的 Body 材质实例；找不到返回 nullptr（调用方决定退不退回下标）
const MaterialInstance* findBodyInstance(gltfio::FilamentAsset* asset, CarPaint& p) {
    if (!asset) {
        return nullptr;
    }
    auto* inst = asset->getInstance();
    if (!inst) {
        return nullptr;
    }
    const MaterialInstance* const* mis = inst->getMaterialInstances();
    const size_t n = inst->getMaterialInstanceCount();

    p.names.clear();
    p.names.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const char* nm = mis[i] ? mis[i]->getName() : nullptr;
        p.names.push_back(nm ? nm : "");
        if (nm && std::strcmp(nm, "Body") == 0) {
            return mis[i];
        }
    }
    // 名字没对上：退回 glTF 材质顺序（这个模型的 "Body" 是第 2 个）
    if (n > 1) {
        std::fprintf(stderr, "[车漆] glTF 里没有叫 \"Body\" 的材质，退回第 2 个材质实例\n");
        return mis[1];
    }
    return nullptr;
}

void bindCarPaint(Engine* engine, gltfio::FilamentAsset* asset, CarPaint& p) {
    if (!p.ready || !asset) {
        return;
    }
    const MaterialInstance* body = findBodyInstance(asset, p);
    if (!body) {
        std::fprintf(stderr, "[车漆] 找不到可替换的车身材质，保持原样\n");
        return;
    }

    RenderableManager& rm = engine->getRenderableManager();
    p.slots.clear();

    const Entity* ents = asset->getRenderableEntities();
    const size_t  n    = asset->getRenderableEntityCount();
    for (size_t e = 0; e < n; ++e) {
        const RenderableManager::Instance ri = rm.getInstance(ents[e]);
        if (!ri) {
            continue;
        }
        const size_t prims = rm.getPrimitiveCount(ri);
        for (size_t k = 0; k < prims; ++k) {
            MaterialInstance* cur = rm.getMaterialInstanceAt(ri, k);
            if (cur == body) {
                p.slots.push_back({ ri, k, cur });
                rm.setMaterialInstanceAt(ri, k, p.mi);
            }
        }
    }
    p.bound = true;
    std::printf(" [车漆]     接管 %zu 个 Body primitive（共 %zu 个材质实例）\n",
            p.slots.size(), p.names.size());
    if (p.slots.empty()) {
        std::fprintf(stderr, "[车漆] 没有 primitive 用到这个材质，车身保持原样\n");
        p.bound = false;
    }
}

void unbindCarPaint(Engine* engine, CarPaint& p) {
    if (!p.bound) {
        return;
    }
    RenderableManager& rm = engine->getRenderableManager();
    for (const CarPaint::Slot& s : p.slots) {
        rm.setMaterialInstanceAt(s.ri, s.prim, s.original);
    }
    p.slots.clear();
    p.bound = false;
}

// 每帧把面板上的漆面参数落到材质实例上。
// 珠光没有时间项（变色只由视角决定），所以 --shot 第一帧和交互运行完全一致。
void updateCarPaint(CarPaint& p, const UiControls& c) {
    if (!p.ready || !p.bound) {
        return;
    }
    p.mi->setParameter("baseColor", float4{ c.paintColor[0], c.paintColor[1],
                                           c.paintColor[2], 1.0f });
    p.mi->setParameter("topColor", float3{ c.paintTop[0], c.paintTop[1], c.paintTop[2] });
    p.mi->setParameter("iridescence", std::clamp(c.paintIridescence, 0.0f, 1.0f));
    p.mi->setParameter("iridPower", std::clamp(c.paintIridPower, 0.05f, 10.0f));
    p.mi->setParameter("metallic",    std::clamp(c.paintMetallic, 0.0f, 1.0f));
    p.mi->setParameter("roughness",   std::clamp(c.paintRoughness, 0.0f, 1.0f));
    p.mi->setParameter("clearCoat",   std::clamp(c.paintClearCoat, 0.0f, 1.0f));
    p.mi->setParameter("clearCoatRoughness", 0.02f + 0.20f * std::clamp(c.paintRoughness, 0.0f, 1.0f));
    p.mi->setParameter("flake", std::max(c.paintFlake, 0.0f));
}

void destroyCarPaint(Engine* engine, CarPaint& p) {
    if (engine) {
        engine->destroy(p.mi);
        engine->destroy(p.material);
    }
    p = CarPaint{};
}

// ---------------------------------------------------------------------------
// SSAO（环境光遮蔽）选项
//
// ★ 半径必须跟着内容尺度走。Filament 出厂值是 radius = 0.3 **米**、
//   bias = 0.0005 米（Options.h:451,459），那是官方给"1 米量级场景"调的。
//   主程序加载的模型动辄几十上百单位（Echidna 高 182），0.3 在那个尺度下
//   等于"AO 基本没生效"，而屏幕空间噪声一样留着 —— 看起来就是"皮肤上一层灰"。
//
//   官方 sample_full_pbr.cpp:164 对一只 2.5 单位的猴子用的是 radius = 0.01
//   （≈包围盒对角线 0.4%）、bilateralThreshold = radius/2、quality = ULTRA、
//   upsampling = HIGH。这里按同一个**比例**缩放，比例取 0.6%（落在那个区间里，
//   大小模型观感一致）：半径 = 包围盒对角线 × 0.006，bias = 半径 × 0.05
//   （官方那个 bias 就是这个比例），bilateralThreshold = 半径 / 2。
//
//   sceneRadius 传的是包围球半径（camRadius = 半对角线），所以对角线 = 两倍。
// ---------------------------------------------------------------------------
constexpr float kAoRadiusFactor = 0.006f;

float applyAoOptions(View* view, const UiControls& c, float sceneRadius) {
    View::AmbientOcclusionOptions ssao;
    ssao.enabled = c.ssao;
    if (!c.ssao) {
        view->setAmbientOcclusionOptions(ssao);
        return 0.0f;
    }

    const float radius = c.aoAutoRadius
            ? std::clamp(sceneRadius * 2.0f * kAoRadiusFactor, 0.002f, 10.0f)
            : std::clamp(c.aoRadius, 0.002f, 10.0f);

    ssao.radius             = radius;
    ssao.bias               = radius * 0.05f;
    ssao.bilateralThreshold = radius * 0.5f;
    ssao.quality            = View::QualityLevel::HIGH;
    ssao.lowPassFilter      = View::QualityLevel::MEDIUM;
    ssao.upsampling         = static_cast<View::QualityLevel>(c.ssaoQuality);
    // ★ 展厅的材质（carPaint / studioFloor / studioWall）都声明了
    //   specularAmbientOcclusion : bentNormals —— 只有打开这一项，Filament 才会
    //   真的去算 bent normal 给镜面反射做遮蔽；不打开的话那句声明等于白写。
    ssao.bentNormals        = true;
    view->setAmbientOcclusionOptions(ssao);
    return radius;
}

// ---------------------------------------------------------------------------
// 按包围盒摆相机
//
// 把包围盒的半尺寸投影到相机的 right / up 两轴上，得到它在屏幕上占的半宽
// 半高，再反推距离。比"把包围球塞进视锥"紧得多 —— 包围球用的是半对角线，
// DamagedHelmet 实测要远 1.8 倍，模型在画面里小一圈，大模型更明显。
//
// ★ 单位：fovDegrees 是**度**，和 Camera::setProjection 的口径保持一致。
//   （这里踩过一次：按弧度算却传了 45.0f，结果 tan(22.5 弧度) 是垃圾值；
//     更隐蔽的是 min(fovX, fovY) 里的 fovY=45 是个"巨大的弧度数"，
//     永远赢不了 fovX，竖直方向的约束整个变成死代码。）
// ---------------------------------------------------------------------------
struct CameraFit {
    float3 eye    = {};
    float3 target = {};
    float  near   = 0.1f;
    float  far    = 100.0f;
};

// 长方体沿单位方向 u 的支持函数：投影到 u 上能撑多远
float boxSupport(const float3& halfExtent, const float3& u) {
    return std::abs(halfExtent.x * u.x) + std::abs(halfExtent.y * u.y) +
           std::abs(halfExtent.z * u.z);
}

CameraFit fitCamera(const Aabb& aabb, float aspect, float fovDegrees, int viewPreset) {
    CameraFit fit;
    fit.target = aabb.center();

    // 注意：Aabb::extent() 返回的是**半**尺寸 (max-min)/2，不是全长
    float3 half = aabb.extent();
    if (!(length(half) > 0.0f)) {                 // 0 和 NaN 都走这里
        half = float3{ 0.5f };
    }

    // 六个机位（--view，面板上也能切）：
    //   ★ 这台车包围盒：**长度沿 X 轴、车头在 -X（车尾 +X）** —— 曾把方向
    //     表按"头 +X"写，结果 --view front 拍到的是车尾机盖特写。
    //   hero  车头 3/4、front 正对车头、side 正侧面、rear 车尾 3/4、low 贴地、top 俯瞰
    static const float3 kViewDirs[] = {
        normalize(float3{-0.92f, 0.26f, 0.75f }),   // 0 hero  车头 3/4
        normalize(float3{-1.00f, 0.12f, 0.00f }),   // 1 front 正对车头
        normalize(float3{ 0.05f, 0.18f, 1.00f }),   // 2 side  正侧面
        normalize(float3{ 0.95f, 0.26f,-0.60f }),   // 3 rear  车尾 3/4
        normalize(float3{-0.60f, 0.05f, 0.85f }),   // 4 low   贴地 3/4
        normalize(float3{ 0.30f, 0.94f, 0.42f }),   // 5 top   俯瞰
    };
    const float3 dir = kViewDirs[std::clamp(viewPreset, 0, 5)];

    // 相机基：gaze 是视线方向，right / up 是屏幕的两条轴
    const float3 gaze  = -dir;
    const float3 right = normalize(cross(gaze, float3{ 0.0f, 1.0f, 0.0f }));
    const float3 up    = cross(right, gaze);

    // 屏幕两轴的视野半正切：fovDegrees 只就是 Camera::setProjection 的 fovY，
    // 宽屏时 fovX = 2·atan(tanY·aspect) 更大，所以水平不太可能是限制轴。
    const float tanY = std::tan(fovDegrees * 0.5f * static_cast<float>(F_PI) / 180.0f);
    const float tanX = tanY * aspect;

    // 盒子沿视线的半深：近平面别切进模型
    const float halfDepth = boxSupport(half, gaze);

    // 取景距离的严谨解：不是"整盒支撑看 target 平面"——那是近似，
    // 正对机位（盒子沿视线伸 halfDepth）时会怼到脸上，3/4 又偏远。
    // 正确做法 = 逐屏幕轴把"最偏的角点"装进视锥：
    //   对屏幕轴 u：支撑角点 C（分量取 sign(h·u) 的那一头，u 上放松的轴取
    //   最靠近相机的一端，保守)；要求 C·u <= (d - C·gaze)·tan
    //   =>  d >= |C·u|/tan + |C·gaze|（± 两个支撑点各提一条，取 |·| 后合写）。
    // （踩过：旧公式 --view front 相机进了包围盒，全车只剩机盖；
    //   系数版 --view top 相机撞出天花板，画面全黑。）
    const auto fitForAxis = [&](const float3& u, float tanU) {
        float support = 0.0f; // |C·u|
        float depth   = 0.0f; // C·gaze
        for (int a = 0; a < 3; ++a) {
            const float hu = half[a] * u[a];
            if (std::abs(hu) > 1e-6f) {
                support += std::abs(hu);
                depth   += std::copysign(half[a], hu) * gaze[a];
            } else {
                // 该轴在 u 上放松：角点是条边，取**靠相机**那端算保守值
                depth += std::copysign(half[a], -gaze[a]) * gaze[a];
            }
        }
        return support / tanU + std::abs(depth);
    };
    // 12% 留边（原版 5%）：取景公式已按角点逐轴算准，这个系数只是余量。
    float distance = std::max(fitForAxis(up, tanY), fitForAxis(right, tanX)) * 1.12f;

    // C. ★ 相机不能撞出摄影棚：天花板在 aabb 半对角 × kStudioHeightFactor 高，
    //    俯瞰机位 distance 太大会穿出棚顶 —— 然后看到的就是 skybox 的
    //    天顶黑区，整个画面一片黑（踩过）。限一档"保持室内"的距离。
    if (dir.y > 0.3f) {
        const float roomH = length(half) * kStudioHeightFactor;
        const float dRoom = (aabb.min.y + roomH - 0.35f - fit.target.y) /
                std::max(dir.y, 0.05f);
        distance = std::min(distance, std::max(dRoom, 2.0f));
    }

    fit.eye = fit.target + dir * distance;

    fit.near = std::max((distance - halfDepth) * 0.5f, 0.001f);
    fit.far  = distance + halfDepth + length(half) * 2.0f;
    return fit;
}

// ---------------------------------------------------------------------------
// 轨道相机（camutils::Manipulator）
//
// ORBIT 模式：左键绕着 targetPosition 转，右键平移，滚轮推拉。
// 官方的用法见 FilamentApp2.cpp:207-214（Builder）和 :1086-1108（事件转发）。
//
// 起始姿态直接喂上面算出来的取景，所以"刚加载完"和手动取景是同一套参数，
// 不会有"加载完先跳一下"的观感。
//
// 确定性：OrbitManipulator 没有重写 update()，而基类的 update() 是空实现
// （camutils/Manipulator.cpp:326），camutils 的 ORBIT 模式**自带阻尼为 0、也没有
// 动画** —— 相机姿态只在收到输入时改变。所以 --shot 的第 1 帧永远等于 home 姿态。
// （我们在外面又加了一层显示层阻尼，同样不改变这一点 —— 见主循环前面那段注释。）
// ---------------------------------------------------------------------------
camutils::Manipulator<float>* buildManipulator(
        const float3& eye, const float3& target, float zoomSpeed, float fovDegrees) {
    return camutils::Manipulator<float>::Builder()
            .viewport(gWidth, gHeight)
            .targetPosition(target.x, target.y, target.z)
            .orbitHomePosition(eye.x, eye.y, eye.z)
            .upVector(0.0f, 1.0f, 0.0f)
            .zoomSpeed(zoomSpeed)
            // ★ orbitSpeed.y 取负号，把竖直方向翻过来。
            //
            //   官方约定（OrbitManipulator.h:113 起）：
            //       delta_theta = (mGrabWinX - x) * orbitSpeed.x   水平，物体跟着鼠标走
            //       delta_phi   = (mGrabWinY - y) * orbitSpeed.y   竖直，相机跟着鼠标走
            //   Win32/SDL 的 y 轴向下，所以默认那套的效果是"鼠标往上拖 = 相机升高 =
            //   俯视看物体顶面"，和 Blender / three.js OrbitControls 的"抓住物体拖"
            //   正好上下相反。
            //
            //   水平方向 Filament 本来就是"物体跟手"（和 OrbitControls 的
            //   rotateLeft 同号，见 three.js OrbitControls.js），所以**只翻 y**。
            //   如果哪天觉得水平也想反，把 x 也取负即可。
            .orbitSpeed(0.01f, -0.01f)              // 默认值是 (0.01, 0.01)
            // 右键拖拉 = 平移。Manipulator.h:112 的默认值本来就是 true，这里显式写出来，
            // 因为**主循环里那份"影子 pivot"（gTrackedPivot）就是靠"右键=平移"才成立的**：
            // 只有 grabBegin(strafe=true) → mGrabState = PANNING 这条路径会搬动 mPivot
            // （OrbitManipulator.h:100-107）。哪天这里改成 false，右键就退化成旋转，
            // 影子 pivot 的更新条件也得跟着一起改。
            .panning(true)
            // fovDegrees 只影响右键平移的手感（射线求交要用视锥），
            // 设成和实际投影一致，平移速度才和视觉对得上。
            .fovDegrees(fovDegrees)
            .build(camutils::Mode::ORBIT);
}

// ---------------------------------------------------------------------------
// 单位方向 ↔ 球坐标（方位角 theta + 仰角 phi）。
//
// 这套参数和 OrbitManipulator 内部用的**完全相同**：它的
//   jumpToBookmark()     dir = (sin θ·cos φ, sin φ, cos θ·cos φ)     （:176-178）
//   getCurrentBookmark() φ = asin(y),  θ = atan2(x, z)               （:137-138）
// 所以在这两个角上插值 = 直接在 manipulator 自己的参数上插值，得到的是**转台**
// 运动：纯水平拖拽时仰角一点都不动，相机始终在同一高度绕模型转圈。
//
// 为什么不按"最短弧 / 大圆"插方向：大圆在跨大角度时会朝极地方向鼓出去。
// 实测一帧甩 400px（约 229°）时，方向沿大圆走，中途仰角从 20.2° 一路鼓到 33.3°
// （eye.y 从 1.143 抬到 1.818）—— 画面会"往上翻"，那不是游戏里"拖住人物转一圈"。
// ---------------------------------------------------------------------------
void toSpherical(const float3& dir, float* theta, float* phi) {
    *theta = std::atan2(dir.x, dir.z);
    *phi   = std::asin(std::max(-1.0f, std::min(1.0f, dir.y)));
}

float3 fromSpherical(float theta, float phi) {
    const float cp = std::cos(phi);
    return float3{ std::sin(theta) * cp, std::sin(phi), std::cos(theta) * cp };
}

// ---------------------------------------------------------------------------
// 三角形几何
//
// 注意 Filament 的一个关键设计：**法线不是独立顶点属性**，
// 而是把 tangent/bitangent/normal 打包成一个四元数，塞进 VertexAttribute::TANGENTS。
// 所以顶点里没有 "normal"，只有 short4 的 tangents（SHORT4 + normalized）。
//
// 用法就是官方那套：
//     quatf  q = quatf::fromDirectedRotation({0,0,1}, normal);
//     short4 t = packSnorm16(float4{q.x, q.y, q.z, q.w});
// ---------------------------------------------------------------------------
struct Vertex {
    float3 position;    // offset  0  FLOAT3
    short4 tangents;    // offset 12  SHORT4 normalized（法线四元数）
    float4 color;       // offset 20  FLOAT4
};
static_assert(sizeof(Vertex) == 36, "顶点布局和 attribute offset 必须对得上");

// 等边三角形（外接圆半径 1，XY 平面，重心在原点）：
//   v0 (1, 0)  红      v1 (-0.5, 0.866) 绿      v2 (-0.5, -0.866) 蓝
// 法线 = 顶点径向方向 和 +Z 五五开，做成"圆角三角形"的平滑着色观感。
// （纯平面三角形法线全是 +Z，会是一整块死平的颜色，看不出 PBR 的明暗过渡）
Vertex makeVertex(float2 posXy, float4 color) {
    const float3 position{ posXy.x, posXy.y, 0.0f };
    const float3 radial   = normalize(position);          // 平面内径向
    const float3 n        = normalize(radial * 0.5f + float3{ 0.0f, 0.0f, 0.5f });

    const quatf  q = quatf::fromDirectedRotation(float3{ 0.0f, 0.0f, 1.0f }, n);
    const short4 t = packSnorm16(float4{ q.x, q.y, q.z, q.w });

    return Vertex{ position, t, color };
}

constexpr float kSqrt3Over2 = 0.86602540378443864676f;

const Vertex TRIANGLE_VERTICES[3] = {
    makeVertex({  1.0f,         0.0f }, { 1.00f, 0.05f, 0.05f, 1.0f }),
    makeVertex({ -0.5f,  kSqrt3Over2 }, { 0.05f, 0.85f, 0.10f, 1.0f }),
    makeVertex({ -0.5f, -kSqrt3Over2 }, { 0.05f, 0.15f, 1.00f, 1.0f }),
};

constexpr uint16_t TRIANGLE_INDICES[3] = { 0, 1, 2 };

// ---------------------------------------------------------------------------
// 截图（--shot <file.bmp>）
//
// 用 Renderer::readPixels 把当前帧读回 CPU，再手写一个 24 位 BMP。
// 用途：不开窗口也能验证渲染结果（以后可以做离屏回归测试）。
// BMP 零依赖，用任意工具转一下 PNG 就能看。
// ---------------------------------------------------------------------------
void writeBmp24(const char* path, const uint8_t* rgba, uint32_t width, uint32_t height) {
    const uint32_t rowBytes = width * 3;
    const uint32_t pad      = (4u - (rowBytes % 4u)) % 4u;
    const uint32_t dataSize = (rowBytes + pad) * height;

    uint8_t header[54] = {};
    header[0] = 'B';
    header[1] = 'M';
    const uint32_t fileSize = 54u + dataSize;
    std::memcpy(header +  2, &fileSize, 4);
    const uint32_t offset = 54u;
    std::memcpy(header + 10, &offset, 4);
    const uint32_t dibSize = 40u;
    std::memcpy(header + 14, &dibSize, 4);
    const int32_t w32 = static_cast<int32_t>(width);
    const int32_t h32 = static_cast<int32_t>(height);   // 正数 = 自下而上
    std::memcpy(header + 18, &w32, 4);
    std::memcpy(header + 22, &h32, 4);
    const uint16_t planes = 1;
    const uint16_t bpp    = 24;
    std::memcpy(header + 26, &planes, 2);
    std::memcpy(header + 28, &bpp, 2);
    std::memcpy(header + 34, &dataSize, 4);
    const int32_t ppm = 2835;
    std::memcpy(header + 38, &ppm, 4);
    std::memcpy(header + 42, &ppm, 4);

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        std::fprintf(stderr, "[shot] 打不开输出文件 %s\n", path);
        return;
    }
    out.write(reinterpret_cast<const char*>(header), 54);

    std::vector<uint8_t> row(rowBytes + pad, 0);
    for (int32_t y = static_cast<int32_t>(height) - 1; y >= 0; --y) {
        const uint8_t* src = rgba + static_cast<size_t>(y) * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 3 + 0] = src[x * 4 + 2];   // B
            row[x * 3 + 1] = src[x * 4 + 1];   // G
            row[x * 3 + 2] = src[x * 4 + 0];   // R
        }
        out.write(reinterpret_cast<const char*>(row.data()), rowBytes + pad);
    }
    std::printf("[shot] 已保存 %s (%ux%u)\n", path, width, height);
    std::fflush(stdout);
}

struct Screenshot {
    const char* path     = nullptr;
    bool        pending  = true;    // 还没发出 readPixels
    bool        finished = false;   // 回调已落盘

    static void onPixels(void* buffer, size_t, void* user) {
        auto* self = static_cast<Screenshot*>(user);
        writeBmp24(self->path, static_cast<const uint8_t*>(buffer),
                static_cast<uint32_t>(gWidth), static_cast<uint32_t>(gHeight));
        std::free(buffer);
        self->finished = true;
    }
};

void printBanner(bool triangleMode, bool envOk, bool contentOk, bool groundOk,
        const char* envPrefix) {
    std::printf(
        "\n"
        "========================================================\n"
        " ModelViewer —— %s\n"
        "========================================================\n"
        " 窗口 + Engine + 清屏                       [OK]\n"
        " IBL 环境光 + 天空盒                        [%s]\n"
        " 太阳光 (SUN)                              [OK]\n"
        " 后处理 / ACES tone mapping                [OK]\n",
        triangleMode ? "PBR 三角形（调试靶子）" : "GLB 模型查看器",
        envOk ? "OK" : "FAIL");

    if (triangleMode) {
        std::printf(
            " lit 材质 (shadingModel : lit)             [%s]\n"
            " 法线 (TANGENTS 四元数)                     [OK]\n",
            contentOk ? "OK" : "FAIL");
    } else {
        std::printf(
            " gltfio 加载 .glb (ubershader 材质)         [%s]\n"
            " 包围盒自适应相机                            [%s]\n",
            contentOk ? "OK" : "FAIL",
            contentOk ? "OK" : "FAIL");
    }

    const std::string envFiles =
            std::string(envPrefix) + "_ibl.ktx / " + envPrefix + "_skybox.ktx";
    std::printf(
        "--------------------------------------------------------\n"
        " 画质: 4x MSAA / SSAO / Bloom / PCF 阴影     [OK]\n"
        " 地面网格（接阴影的板子）                    [%s]\n"
        " 轨道相机 (camutils::Manipulator, ORBIT)      [OK]\n"
        " 阻尼: 惯性平滑 (--damping K)                [OK]\n"
        " 环境: %s\n"
        "--------------------------------------------------------\n"
        " 鼠标: 左键旋转  右键平移  滚轮推拉  R 复位视角\n"
        " 文件: 拖 .glb 到窗口 / F5 重新加载    ESC 退出\n"
        "========================================================\n\n",
        groundOk ? "OK" : "SKIP",
        envFiles.c_str());
}

} // namespace

// ---------------------------------------------------------------------------
// 面板要的一步换算：高度角 / 方位角 -> 太阳方向
//
// 面板上摆的是"高度角 + 方位角"（人的直觉），LightManager 要的是光的**传播**
// 方向。默认 (45°, 36.87°) 算出来正好是官方 Settings.h:265-274 的
// {0.6, -1.0, -0.8} —— 光从左上前方斜着打下来，左肩亮、右后方落影子。
// ---------------------------------------------------------------------------
float3 sunDirectionFromAngles(float elevationDeg, float azimuthDeg) {
    constexpr float kDeg2Rad = 3.14159265358979f / 180.0f;
    const float e = elevationDeg * kDeg2Rad;
    const float a = azimuthDeg   * kDeg2Rad;
    const float3 d{ std::cos(e) * std::sin(a),
                   -std::sin(e),
                   -std::cos(e) * std::cos(a) };
    const float len = length(d);
    return len > 1.0e-6f ? d / len : float3{ 0.0f, -1.0f, 0.0f };
}

int main(int argc, char** argv) {
    // 源码是 UTF-8（/utf-8），控制台默认按 GBK 解释 -> 中文全是乱码。
    // 把它切到 UTF-8，printf 里的中文才能正常显示。
    SetConsoleOutputCP(CP_UTF8);

    // 参数：
    //      [<model.glb> | default|metal|rough]     位置参数
    //      --shot <file.bmp>   --frames <n>   --verbose   --damping <K>
    //
    // 位置参数有两种含义：
    //      default|metal|rough  -> PBR 三角形（阶段 0/1-a/1-b 留下的调试靶子）
    //      其他 / 不给           -> 当成 .glb 路径加载
    const char* positional  = nullptr;
    Screenshot  shot;
    int         framesLimit = 0;      // >0 时渲染这么多帧后自动退出（便于测量/压测）
    int         shotDelay   = 0;      // --shot-delay N：先跑 N 帧再截图（默认 0 = 第一帧就截）
    bool        shotDelayGiven = false; // 用户显式给过 --shot-delay 吗；截屏默认延帧看下面
    // 窗口显示与否：--hidden 强制隐藏，--show 强制显示（覆盖 --shot 的默认隐藏）。
    bool        wantHidden  = false;
    bool        wantShow    = false;
    std::string wantIbl;              // --ibl <name>：启动时用哪套环境（默认 lightroom_14b）
    std::string wantIbl2;             // --ibl2 <name>：截图时在第 6 帧模拟面板换环境（验证运行中切换）
    int         wantUi      = -1;     // 面板显隐：-1 = 没表态（按是不是截图路径定）

    // 面板上的所有旋钮（阶段 3，实现在 src/ui.cpp）。
    // ★ 这里的默认值就是出厂设置，main() 后面那些初始化用的是同一批数 ——
    //   两边必须一致，否则面板显示的数字会和真实渲染状态对不上（见 src/ui.h）。
    UiControls  uiCtl;

    // ---- 展厅的出厂设置 -----------------------------------------------------
    // 这几项和 modelviewer 的默认值不一样，全部是"摄影棚"这个场景决定的：
    //   * 没有太阳主光：天花板灯带全在环境贴图里，太阳只留一点点做接触阴影；
    //   * IBL 强度就是曝光，30000 是拿 showroom 那张图试出来的起点；
    //   * 车漆默认"流光溢彩"，面板上随时能切回原厂。
    uiCtl.showroom         = true;
    uiCtl.paintMode        = 1;
    uiCtl.iblIntensity     = 70000.0f;   // 灯带烤到 32：漫反射亮度用 IBL 强度补回来
                                          // （110→55→42→32 逐轮压硬高光，见 studio_hdr.cpp 记录）
    uiCtl.sunIntensity     = 3000.0f;    // lux：够让车下有一条淡影子，不抢 IBL 的活
    uiCtl.sunElevationDeg  = 89.0f;      // 几乎正顶：地板反射不到它（正面看是白团），影子却是车底正下方
    uiCtl.sunAzimuthDeg    = 130.0f;
    uiCtl.bloom            = true;
    uiCtl.bloomStrength    = 0.035f;
    // ★ 实测结论（反复开关对照 + 像素 diff）：
    //   * TEMPORAL dithering 和 screenspace 反射的地板一起会显出细十字网纹；
    //   * TAA 会把 SSR 的光栅步进模式"钉"成稳定网纹 —— 反而更明显。
    //   两者都默认关（面板随时可开回）：MSAA 4x + 渐变贴图 + 10bit 输出，
    //   关掉抖动也不会出现可见色带。
    uiCtl.dithering        = false;
    uiCtl.taa              = false;
    uiCtl.ssr              = true;
    uiCtl.floorRoughness   = 0.12f;     // 满亮镜面（0.05）会把 SSR 的步进噪声放大成网纹；
                                        // 0.14 一来哑金属环氧地，二来倒影自带柔化
    uiCtl.floorPool        = 0.025f;
    uiCtl.floorTint        = 1.00f;
    uiCtl.wallTint         = 0.55f;   // 只留一点点灰：黑棚的背景才衬得出车身
    ui::applyPaintPreset(uiCtl.paintMode, uiCtl);

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--shot-delay") == 0 && i + 1 < argc) {
            // 截图前先跑 N 帧。默认 0（第一帧就截）——展厅里会被抬到 8（见下方），
            // 因为 SSR 要第 2 帧起才有上一帧的历史可采样，第 0 帧截出来地板没有车的倒影。
            shotDelay = std::atoi(argv[++i]);
            if (shotDelay < 0) {
                shotDelay = 0;
            }
            shotDelayGiven = true;
        } else if (std::strcmp(argv[i], "--damping") == 0 && i + 1 < argc) {
            // 轨道相机阻尼速率 K（1/秒），默认 15 —— 抄的是官方 Manipulator.h:140
            // 给 flightMoveDamping 的推荐值（"a good default is 15"）。
            // 面板上那个"阻尼 K"滑块改的是同一个字段。
            uiCtl.damping = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            // --size 1600x900：窗口/帧缓冲尺寸。默认 1280x720。
            // 隐藏窗口不受屏幕大小限制，所以拿它截高分辨率（或超长面板）的图很方便。
            // 不用 sscanf —— MSVC 会为它报 C4996（本工程开着 /W3，不留这种噪音）。
            const char* s   = argv[++i];
            char*       end = nullptr;
            const int   w   = static_cast<int>(std::strtol(s, &end, 10));
            int         h   = 0;
            if (end != nullptr && (*end == 'x' || *end == 'X')) {
                h = static_cast<int>(std::strtol(end + 1, nullptr, 10));
            }
            if (w > 0 && h > 0) {
                gWidth  = w;
                gHeight = h;
            }
        } else if (std::strcmp(argv[i], "--hidden") == 0) {
            wantHidden = true;
        } else if (std::strcmp(argv[i], "--show") == 0) {
            wantShow = true;
        } else if (std::strcmp(argv[i], "--ui") == 0) {
            wantUi = 1;               // 截图时也把面板画进去
        } else if (std::strcmp(argv[i], "--no-ui") == 0) {
            wantUi = 0;
        } else if (std::strcmp(argv[i], "--verbose") == 0) {
            uiCtl.logCamera = true;   // 面板上"控制台打印相机姿态"那个勾
        } else if (std::strcmp(argv[i], "--aabb") == 0) {
            // 显示模型包围盒线框（等价于面板上的"显示 AABB"）
            uiCtl.showAabb = true;
            uiCtl.dirty    = true;
        } else if (std::strcmp(argv[i], "--ibl") == 0 && i + 1 < argc) {
            // 启动时用哪套环境：名字 = assets/ibl 下的目录名（不带 _ibl.ktx）
            wantIbl = argv[++i];
        } else if (std::strcmp(argv[i], "--view") == 0 && i + 1 < argc) {
            // 机位预设：hero|front|side|rear|low|top（面板"机位"一节同一份）
            const char* v = argv[++i];
            static const char* kViewNames[] = { "hero", "front", "side", "rear", "low", "top" };
            bool found = false;
            for (int k = 0; k < 6; ++k) {
                if (std::strcmp(v, kViewNames[k]) == 0) {
                    gViewPreset = k;
                    found       = true;
                    break;
                }
            }
            if (!found) {
                std::fprintf(stderr, "[warn] 不认识的机位 \"%s\"（可用：hero front side rear low top）\n", v);
            }
        } else if (std::strcmp(argv[i], "--paint") == 0 && i + 1 < argc) {
            // 从命令行直接选车漆预设（0 原厂 1 流光溢彩 2 极夜黑 3 金属银 4 哑光黑 5 自定义）
            int n = std::atoi(argv[++i]);
            n = std::clamp(n, 0, 5);
            uiCtl.paintMode = n;
            ui::applyPaintPreset(n, uiCtl);
        } else if (std::strcmp(argv[i], "--lux") == 0 && i + 1 < argc) {
            // IBL 强度（= 展厅的"曝光"），和面板"IBL 强度"同一个字段。
            // 拿来调灯带爆发：调好之后顺手写回上面的出厂默认。
            const float v = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            uiCtl.iblIntensity = v;
        } else if (std::strcmp(argv[i], "--wall") == 0 && i + 1 < argc) {
            // 背景亮度（面板"背景亮度"，同 wallTint）
            uiCtl.wallTint = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(argv[i], "--pool") == 0 && i + 1 < argc) {
            // 车下光池（面板"车下光池"，同 floorPool）
            uiCtl.floorPool = std::clamp(std::max(0.0f, static_cast<float>(std::atof(argv[++i]))),
                    0.0f, 0.20f);
        } else if (std::strcmp(argv[i], "--floor") == 0 && i + 1 < argc) {
            // 地板粗糙度（面板"地板粗糙度"，同 floorRoughness）
            uiCtl.floorRoughness = std::clamp(std::max(0.0f, static_cast<float>(std::atof(argv[++i]))),
                    0.0f, 0.6f);
        } else if (std::strcmp(argv[i], "--no-ssr") == 0) {
            // 诊断开关：对比地板里"车的倒影"是谁给的（SSR 还是只剩 IBL 灯带）
            uiCtl.ssr = false;
        } else if (std::strcmp(argv[i], "--no-rect") == 0) {
            // 关掉面光板（发光软箱 + 它的聚光灯替身），回到纯 IBL 布光
            uiCtl.rectLight = false;
        } else if (std::strcmp(argv[i], "--ibl2") == 0 && i + 1 < argc) {
            // 仅供 --shot：跑到第 6 帧时把下拉切到这套环境，验证"运行中换图"那条路
            wantIbl2 = argv[++i];
        } else if (std::strncmp(argv[i], "--no-", 5) == 0) {
            // ------------------------------------------------------------------
            // 诊断开关：把面板上那些渲染开关在**命令行**里关掉。
            //
            // 用途是"无头 bisect"：某个模型渲染不对时，逐项关掉再截图对比，
            // 一眼能看出是谁造成的（比如关掉阴影后花纹消失 = 阴影 acne）。
            // 面板上点也能关，但那要动真鼠标、而且一次只能关一个。
            //
            // ★ 一个都不指定时，uiCtl 保持出厂值 —— --shot 那四个基线仍然不变。
            //   指定了才把 dirty 置上，让帧循环第一帧按这批值落一遍
            //   （applyControls() 用的就是 uiCtl，见那里的注释）。
            // ------------------------------------------------------------------
            const char* what = argv[i] + 5;
            bool known = true;
            if      (std::strcmp(what, "shadows") == 0) uiCtl.shadows        = false;
            else if (std::strcmp(what, "ssao")    == 0) uiCtl.ssao           = false;
            else if (std::strcmp(what, "taa")     == 0) uiCtl.taa            = false;
            else if (std::strcmp(what, "bloom")   == 0) uiCtl.bloom          = false;
            else if (std::strcmp(what, "post")    == 0) uiCtl.postProcessing = false;
            else if (std::strcmp(what, "dither")  == 0) uiCtl.dithering      = false;
            else if (std::strcmp(what, "msaa")    == 0) uiCtl.msaa           = false;
            else if (std::strcmp(what, "aa")      == 0) uiCtl.aaMode         = 0;
            else if (std::strcmp(what, "ibl")     == 0) uiCtl.ibl            = false;
            else if (std::strcmp(what, "sun")     == 0) uiCtl.sunIntensity   = 0.0f;
            else if (std::strcmp(what, "skybox")  == 0) uiCtl.skybox         = false;
            else if (std::strcmp(what, "ground")  == 0) uiCtl.groundVisible  = false;
            else if (std::strcmp(what, "culling") == 0) uiCtl.frustumCulling = false;
            else known = false;

            if (known) {
                uiCtl.dirty = true;
            } else {
                std::fprintf(stderr, "[warn] 不认识的开关：%s（忽略）\n", argv[i]);
            }
        } else if (argv[i][0] != '-') {
            positional = argv[i];
        }
    }

    // ★此处必须在参数解析**之后**：-view 改的是 gViewPreset，这里再喂给面板，
    //   帧循环里"面板改了就重取景"的同步才不会把命令行选的机位抹掉。
    uiCtl.viewPreset = gViewPreset;

    // 展厅默认：截图要等几帧再截。
    //   * SSR 第 0 帧没有上一帧的历史（filament 的 ssr() 直接返回空），地板里
    //     不会出现车的倒影 —— 默认跑 8 帧让历史链建立起来；
    //   * TAA 的时间累积同样需要几帧才能压平噪点。
    // 显式给过 --shot-delay 的用户以自己的数为准（想能截第 0 帧就写 0）。
    if (shot.path && !shotDelayGiven) {
        shotDelay = 8;
    }

    // ★ 面板默认值落进渲染：uiCtl.dirty 出厂是 false，谁碰面板才置真 ——
    //   但 --shot / 首轮交互都得吃到展厅预设（TAA、dithering 关、bloom、
    //   延帧里 SSR 的历史链依赖 options 逐帧一致），首轮强拍一次。
    uiCtl.dirty = true;

    // 面板默认在**交互运行**时打开；截图路径（--shot）默认关掉它 ——
    // 面板是给坐在屏幕前的人用的，而 --shot 是回归基线（那几个 md5 都是在
    // "没有面板"的前提下录的），默认关掉顺带让截图保持干净。
    // 想看带面板的截图就显式加 --ui。
    uiCtl.showPanel = (wantUi >= 0) ? (wantUi != 0) : (shot.path == nullptr);

    // 这两个面板上也能改，直接起个别名指到控件上 ——
    // 这样下面所有读 damping / verbose 的地方一行都不用动，也不会出现两份状态。
    float& damping = uiCtl.damping;
    bool&  verbose = uiCtl.logCamera;

    // --shot 是回归/批处理用的路径：它照样会建真窗口（Filament 的 swapchain 必须
    // 挂在原生窗口上），但默认**不显示**出来 —— 一次验证跑十几遍，屏幕上会反复闪出
    // 模型或三角形。想看着它渲染就加 --show。
    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);

    // 默认内容：展厅里那台 Aventador（本地素材，不在仓库里 —— 13 MB，而且版权
    // 不明）。找不到就退回仓库自带的头盔，保证 clone 下来直接跑也能看见东西。
    const char* kDefaultModel = "G:\\3dmodels\\car\\lamborghini_aventador.glb";
    if (GetFileAttributesA(kDefaultModel) == INVALID_FILE_ATTRIBUTES) {
        std::fprintf(stderr,
                "[warn] 找不到 %s，退回 assets/models/DamagedHelmet.glb\n"
                "       （把任意 .glb 拖到窗口上也能看）\n", kDefaultModel);
        kDefaultModel = "assets/models/DamagedHelmet.glb";
    }
    bool        triangleMode  = false;
    const char* preset        = "default";        // 只在三角形模式里有意义
    // 用 std::string 而不是 const char*：拖放进来的那条路径是运行时拼出来的，
    // 得有人持有它（argv 那份能活到进程结束，拖放那份不能）。
    std::string modelPath     = kDefaultModel;
    if (positional) {
        if (std::strcmp(positional, "default") == 0 ||
            std::strcmp(positional, "metal")   == 0 ||
            std::strcmp(positional, "rough")   == 0) {
            triangleMode = true;
            preset       = positional;
        } else {
            modelPath = positional;
        }
    }

    const std::wstring title = windowTitle(triangleMode, modelPath);

    HWND hwnd = createWindow(GetModuleHandleW(nullptr), title.c_str());
    if (!hwnd) {
        std::fprintf(stderr, "[fatal] 创建窗口失败\n");
        return 1;
    }

    // 登记"这个窗口接受拖放"：不调这一句，系统不会给它发 WM_DROPFILES。（阶段 2）
    DragAcceptFiles(hwnd, TRUE);

    if (verbose) {
        // 读回来的标题必须和想要的一模一样。差一个字符（典型症状：只剩 "M"）
        // 就说明 WndProc 里写成了 DefWindowProcA —— 原因见那里的长注释。
        wchar_t got[256] = {};
        const int n = GetWindowTextW(hwnd, got, 256);
        const bool titleOk = (n == static_cast<int>(title.size())) && (title == got);
        std::printf("[check] 窗口标题 = \"%ls\" 长度 %d（期望 %d）-> %s\n",
                got, n, static_cast<int>(title.size()), titleOk ? "OK" : "FAIL");
        std::fflush(stdout);
    }

    ensureAssetRoot();

    Engine* engine = Engine::create(Engine::Backend::OPENGL);
    if (!engine) {
        std::fprintf(stderr, "[fatal] Engine::create 失败\n");
        DestroyWindow(hwnd);
        return 1;
    }

    // ★ 建 swapchain 之前把客户区尺寸**重新读一遍**，让 gWidth/gHeight 和 swapchain
    //   看到的是同一个数。
    //
    //   原因：Engine::createSwapChain(hwnd) **没有尺寸参数** —— 它自己去问一次窗口
    //   大小。而窗口刚创建出来时未必已经定型（创建过程中送来的那次 WM_SIZE 报的
    //   可能是临时尺寸，窗口真正 show 出来时还会再送一次）。这里如果两边差上几个
    //   像素，就会出两种症状：
    //     · 画面整体平移几像素（swapchain 比视口高几像素 → 内容贴着底边画）；
    //     · --shot 的 md5 偶发抖动（同一个模型、同一个 preset，两次跑出来不一样）
    //       —— 而 md5 是当回归基线用的，这种抖动最要命：它会让人以为改动坏了画面。
    //   取景（resetView 用的 aspect）、投影、视口、readPixels 全都是按 gWidth/gHeight
    //   算的，所以这里统一到"窗口此刻的真实客户区"这一个来源上。
    {
        RECT cr = {};
        if (GetClientRect(hwnd, &cr) && cr.right > 0 && cr.bottom > 0) {
            gWidth  = cr.right;
            gHeight = cr.bottom;
        }
    }

    SwapChain* swapChain = engine->createSwapChain(hwnd);
    Renderer*  renderer  = engine->createRenderer();
    Scene*     scene     = engine->createScene();
    View*      view      = engine->createView();

    Entity cameraEntity = EntityManager::get().create();
    Camera* camera = engine->createCamera(cameraEntity);

    view->setCamera(camera);
    view->setScene(scene);

    // ------------------------------------------------------------------
    // 1. 后处理 —— PBR 的 tone mapping 挂在这上面
    //    关掉它会连 ColorGrading 一起失效，画面立刻变"平"
    // ------------------------------------------------------------------
    view->setPostProcessingEnabled(true);
    view->setAntiAliasing(View::AntiAliasing::FXAA);

    // ------------------------------------------------------------------
    // 1b. 画质开关 —— 逐条抄官方 gltf_viewer 的出厂设置
    //
    //   来源：libs/viewer/src/ViewerGui.cpp:427-453（ViewerGui 构造函数）
    //       mSettings.view.shadowType   = ShadowType::PCF;
    //       mSettings.view.dithering    = Dithering::TEMPORAL;
    //       mSettings.view.antiAliasing = AntiAliasing::FXAA;
    //       mSettings.view.msaa         = { .enabled = true, .sampleCount = 4 };
    //       mSettings.view.ssao.enabled = true;
    //       mSettings.view.bloom.enabled= true;
    //       LightManager::Builder(SUN)...castShadows(true)
    //       view->setAmbientOcclusionOptions({ .upsampling = QualityLevel::HIGH })
    //
    //   ★ 之前那句"这几项默认开着但很贵"是**错的**：Filament 自己的
    //     Options.h 里 bloom / ssao 出厂就是 enabled = false，是官方 viewer
    //     显式打开的。我们照默认关着 = 没阴影、没环境光遮蔽 —— 画面因此
    //     "飘"、不真实。现在按官方口径打开。
    // ------------------------------------------------------------------
    // 4x MSAA：边缘抗锯齿。字段逐个赋值，避开 C++20 指定初始化器的声明顺序约束
    View::MultiSampleAntiAliasingOptions msaa;
    msaa.enabled     = true;
    msaa.sampleCount = 4;
    view->setMultiSampleAntiAliasingOptions(msaa);

    View::AmbientOcclusionOptions ssao;
    ssao.enabled    = true;
    ssao.upsampling = View::QualityLevel::HIGH;      // ViewerGui.cpp:453 也是 HIGH
    view->setAmbientOcclusionOptions(ssao);          // 半径/质量在 resetView() 里按内容尺度重设

    view->setBloomOptions({ .enabled = true });
    view->setDithering(View::Dithering::TEMPORAL);

    // 阴影：总开关在 View，光源那边还要 castShadows(true)，两边缺一不可
    view->setShadowingEnabled(true);
    view->setShadowType(View::ShadowType::PCF);

    // ------------------------------------------------------------------
    // 2. 环境光照
    // ------------------------------------------------------------------
    Environment env;

    // 环境列表：扫 assets/ibl/<name>/，默认用 showroom（天花板灯带那张），
    // --ibl <name> 可以换。名字同时喂给面板下拉（uiCtl.iblNames），两边同一份列表。
    std::vector<IblEntry> iblList = scanIblDirectories("assets/ibl");
    size_t iblCurrent = 0;
    for (size_t i = 0; i < iblList.size(); ++i) {
        if (iblList[i].name == "showroom") {
            iblCurrent = i;
            break;
        }
    }
    if (!wantIbl.empty()) {
        bool found = false;
        for (size_t i = 0; i < iblList.size(); ++i) {
            if (iblList[i].name == wantIbl) {
                iblCurrent = i;
                found      = true;
                break;
            }
        }
        if (!found) {
            std::fprintf(stderr, "[warn] 没有叫 \"%s\" 的环境，可用的有：", wantIbl.c_str());
            for (const IblEntry& e : iblList) {
                std::fprintf(stderr, " %s", e.name.c_str());
            }
            std::fprintf(stderr, "\n");
        }
    }
    uiCtl.iblNames.reserve(iblList.size());
    for (const IblEntry& e : iblList) {
        uiCtl.iblNames.push_back(e.name);
    }
    uiCtl.iblIndex = static_cast<int>(iblCurrent);

    // 一套都没扫到时退回写死的官方路径（assets 被动过也能跑起来）
    const std::string iblPrefix = iblList.empty()
            ? std::string("assets/ibl/showroom/showroom")
            : iblList[iblCurrent].prefix;
    const bool envOk = loadEnvironment(engine, iblPrefix.c_str(), env);
    if (envOk && env.indirectLight) {
        // 展厅的曝光是 IBL 强度决定的（面板 / 预设都能改）
        env.indirectLight->setIntensity(std::max(uiCtl.iblIntensity, 0.0f));
    }
    // 面板上 IBL / 天空盒是能单独关掉的，所以这两个指针得留着
    //（关掉时就是往 scene 上传 nullptr）。没有 IBL 时的兜底天空盒也要记住，
    // 否则"关掉天空盒再打开"会把兜底那个弄丢。
    Skybox* fallbackSkybox = nullptr;
    if (envOk) {
        scene->setIndirectLight(env.indirectLight);
        scene->setSkybox(env.skybox);
    } else {
        // 没有 IBL 也要能看见东西，退化成纯色天空
        fallbackSkybox = Skybox::Builder().color({ 0.1f, 0.125f, 0.25f, 1.0f }).build(*engine);
        scene->setSkybox(fallbackSkybox);
    }
    Skybox* skyboxInUse = envOk ? env.skybox : fallbackSkybox;

    // ------------------------------------------------------------------
    // 环境切换（面板下拉 / 运行中换图）
    //
    // 顺序很重要：先把新的一套**完整建好**，成功了才动场景；失败就继续用旧的。
    // 旧的也不能当场拆 —— Ktx1Reader 是异步上传的，Texture 的 PixelBufferDescriptor
    // 还指着 Environment::bytes* 那块内存，拆早了就是 use-after-free。
    // 所以旧环境先挪进 retiredEnvs 晾两帧，帧循环里再真拆。
    // ------------------------------------------------------------------
    struct RetiredEnv {
        Environment env;
        int         framesLeft;
    };
    std::vector<RetiredEnv> retiredEnvs;

    const auto switchEnvironment = [&](size_t idx) {
        if (idx >= iblList.size() || idx == iblCurrent) {
            return;
        }
        Environment next;
        if (!loadEnvironment(engine, iblList[idx].prefix.c_str(), next)) {
            std::fprintf(stderr, "[warn] 环境 %s 加载失败，继续用 %s\n",
                    iblList[idx].name.c_str(), iblList[iblCurrent].name.c_str());
            destroyEnvironment(engine, next);
            uiCtl.iblIndex = static_cast<int>(iblCurrent);   // 下拉框弹回旧的那项
            return;
        }
        retiredEnvs.push_back({ std::move(env), 2 });
        env         = std::move(next);
        skyboxInUse = env.skybox;
        iblCurrent  = idx;
        uiCtl.iblIndex = static_cast<int>(idx);
        // 新环境是按出厂强度建出来的；面板上的"IBL 强度"要跟着走，
        // 否则每换一次环境曝光就跳一下。
        env.indirectLight->setIntensity(std::max(uiCtl.iblIntensity, 0.0f));
        std::printf(" [env]      %s  (%s_*.ktx)\n",
                iblList[idx].name.c_str(), iblList[idx].prefix.c_str());
    };

    // ------------------------------------------------------------------
    // 3. 太阳光
    //    direction 是光的传播方向；这里光从左上前方打过来
    // ------------------------------------------------------------------
    Entity sunEntity = EntityManager::get().create();
    LightManager::Builder(LightManager::Type::SUN)
            .color({ 1.0f, 0.98f, 0.95f })
            // 展厅里这盏只负责**接触阴影**（IBL 不投影）：强度比官方默认的
            // 100000 lux 低一个数量级，方向几乎正上方，和天花板灯带一致。
            .intensity(std::max(uiCtl.sunIntensity, 0.0f))
            .direction(sunDirectionFromAngles(uiCtl.sunElevationDeg, uiCtl.sunAzimuthDeg))
            .castShadows(true)
            .build(*engine, sunEntity);
    scene->addEntity(sunEntity);

    // ------------------------------------------------------------------
    // 4. 内容：默认加载 .glb；传 default|metal|rough 时回退到 PBR 三角形
    //
    // 两条路共用前面搭好的 IBL / 天空盒 / 太阳 / 后处理，只换几何体和材质来源。
    // 三角形留着当"靶子"：模型渲染不对时切过去，就能立刻分辨问题出在
    // 渲染管线还是模型加载。
    // ------------------------------------------------------------------
    Model model;

    Material*         material   = nullptr;   // 以下都只有三角形模式才非空
    MaterialInstance* mi         = nullptr;
    VertexBuffer*     vb         = nullptr;
    IndexBuffer*      ib         = nullptr;
    Entity            renderable{};
    bool              contentOk  = false;

    if (triangleMode) {
        const std::vector<uint8_t> matData = readFile("materials/litTriangle.filamat");
        if (matData.empty()) {
            std::fprintf(stderr, "[fatal] 读不到 materials/litTriangle.filamat\n");
            std::fprintf(stderr, "        先跑一次 cmake --build build --config Release 让它生成\n");
            return 1;
        }

        material = Material::Builder()
                .package(matData.data(), matData.size())
                .build(*engine);

        mi = material->createInstance();
        // PBR 三件套：粗糙度 / 金属度 / 反射率
        if (std::strcmp(preset, "metal") == 0) {
            mi->setParameter("roughness", 0.20f);
            mi->setParameter("metallic",  1.00f);
        } else if (std::strcmp(preset, "rough") == 0) {
            mi->setParameter("roughness", 0.85f);
            mi->setParameter("metallic",  0.00f);
        } else {
            mi->setParameter("roughness", 0.30f);
            mi->setParameter("metallic",  0.00f);
        }
        mi->setParameter("reflectance", 0.5f);

        vb = VertexBuffer::Builder()
                .vertexCount(3)
                .bufferCount(1)
                .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(Vertex))
                .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(Vertex))
                .attribute(VertexAttribute::COLOR,    0, VertexBuffer::AttributeType::FLOAT4, 20, sizeof(Vertex))
                .normalized(VertexAttribute::TANGENTS)
                .build(*engine);

        vb->setBufferAt(*engine, 0,
                VertexBuffer::BufferDescriptor(TRIANGLE_VERTICES, sizeof(TRIANGLE_VERTICES), nullptr));

        ib = IndexBuffer::Builder()
                .indexCount(3)
                .bufferType(IndexBuffer::IndexType::USHORT)
                .build(*engine);
        ib->setBuffer(*engine,
                IndexBuffer::BufferDescriptor(TRIANGLE_INDICES, sizeof(TRIANGLE_INDICES), nullptr));

        renderable = EntityManager::get().create();
        RenderableManager::Builder(1)
                .boundingBox({ { -1.2f, -1.2f, -0.2f }, { 1.2f, 1.2f, 0.2f } })
                .material(0, mi)
                .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, ib, 0, 3)
                .culling(false)          // 转到背面时也要可见（Filament 会自动翻法线）
                .receiveShadows(false)
                .castShadows(false)
                .build(*engine, renderable);
        scene->addEntity(renderable);

        contentOk = true;
    } else {
        contentOk = loadModel(engine, scene, modelPath.c_str(), model);
    }

    // 展厅（地板 + 背景盒）：跟着内容走，建不起来也不致命（只是没有展厅）
    Studio studio;
    createStudio(engine, scene, studio);

    // 车身漆：材质建不起来时车身保持 glTF 原样（下面的 mode==0 分支同理）
    CarPaint paint;
    createCarPaint(engine, paint);

    // AABB 线框（调试）：**先不进场景**，面板勾上 / --aabb 才加进去
    AabbWire aabbWire;
    createAabbWire(engine, aabbWire);

    printBanner(triangleMode, envOk, contentOk, studio.ready, iblPrefix.c_str());

    if (triangleMode) {
        std::printf(" [preset]  roughness/metallic = %s\n", preset);
    } else if (contentOk) {
        printLoaded(modelPath, model);
    }
    // ------------------------------------------------------------------
    // 6. 轨道相机 + 帧循环
    // ------------------------------------------------------------------
    // 取景：模型用包围盒拟合的结果，三角形用的是原来那个固定机位。
    // 两个模式都交给同一套 Manipulator，下面每帧只用 getLookAt 驱动相机。
    //
    // ★ 这些量都**不是 const**：阶段 2 的拖放加载会在运行时换内容，换完要按新
    //   包围盒重新拟合。整套复位集中在下面 resetView() 里，启动和每次拖放走同一个出口。
    // 视场角默认 45° —— 这个数现在在 UiControls::fovDeg 里，面板上能调（阶段 3）。
    // 面板改完按 R 才会按新角度重新取景（下面 resetView() 读的就是它）。
    float3 camHomeEye{};
    float3 camHomeTarget{};
    float  camHomeDistance = 1.0f;      // 相机到目标的距离，用来定滚轮速度和近/远平面
    float  camRadius       = 2.0f;      // 包围球半径，兜近/远平面（三角形给个常数）

    // 阻尼状态 = "实际喂给相机的姿态"。用轨道参数（方位角 / 仰角 / 距离）表示；
    // 为什么不能直接存世界坐标的两个点、原点为什么必须用真 pivot，见下面那段长注释。
    // 声明在这里（而不是帧循环前面）是为了让 resetView() 能一并复位它们。
    float3 dampEye     = camHomeEye;      // 实际喂给相机的眼睛位置
    float3 dampTarget  = camHomeTarget;   // 实际喂给相机的注视点
    float  dampTheta   = 0.0f;
    float  dampPhi     = 0.0f;
    float  dampDist    = camHomeDistance;

    // 由当前内容重算取景，并把 Manipulator / home bookmark / 影子 pivot / 阻尼状态
    // 全部复位到"刚加载完"那一刻；顺带把**地面**摆到内容脚下（它必须跟内容一起走，
    // 不然换个模型地面就留在原地了）。启动调一次，每次重载成功再调一次。
    const auto resetView = [&]() {
        if (triangleMode) {
            camHomeEye    = float3{ 0.0f, 0.0f, 3.0f };
            camHomeTarget = float3{ 0.0f, 0.0f, 0.0f };
            camRadius     = 2.0f;
        } else {
            const CameraFit fit = fitCamera(model.bounds,
                    static_cast<float>(gWidth) / static_cast<float>(gHeight), uiCtl.fovDeg,
                    gViewPreset);
            camHomeEye    = fit.eye;
            camHomeTarget = fit.target;
            camRadius     = length(model.bounds.extent());
        }
        camHomeDistance = length(camHomeEye - camHomeTarget);

        // 展厅跟内容一起挪：地板铺在包围盒下沿，墙/天花板按包围球半径包一圈。
        // 半径直接用 camRadius —— 和近/远平面用的是同一个数，两个必须一致
        // （远平面就是按它算的，不一致的话墙会被裁）。
        if (triangleMode) {
            placeStudio(engine, studio, float3{ 0.0f, 0.0f, 0.0f }, -1.2f, camRadius);
        } else {
            placeStudio(engine, studio, model.bounds.center(), model.bounds.min.y, camRadius);
        }
        applyStudioParams(studio, camRadius, uiCtl);

        // 屏幕空间反射：地板里能看见车的倒影。
        // ★ 参数全是**世界尺度**，必须跟着内容半径走 —— Filament 的出厂值
        //   （thickness 0.1 / maxDistance 3.0 米）对这台 4.6 单位的车来说太近了，
        //   地板会一条倒影都反射不出来。
        {
            View::ScreenSpaceReflectionsOptions ssr;
            ssr.enabled     = uiCtl.ssr;
            ssr.thickness   = camRadius * 0.05f;   // 0.08 会"透过"车身打到背景，出鬼影
            ssr.bias        = camRadius * 0.0020f;
            ssr.maxDistance = camRadius * 3.0f;
            ssr.stride      = 1.0f;    // 2 会留 2px 周期的 hit/miss 网纹；1 消干净
            view->setScreenSpaceReflectionsOptions(ssr);
        }

        // AABB 线框跟着内容走（三角形模式就套它那个固定盒子，方便对比）
        if (triangleMode) {
            placeAabbWire(engine, aabbWire,
                    Aabb{ float3{ -1.2f, -1.2f, -0.2f }, float3{ 1.2f, 1.2f, 0.2f } });
        } else {
            placeAabbWire(engine, aabbWire, model.bounds);
        }

        // 滚轮一格 ≈ 移动初始距离的 8%，这样大小不同的模型手感一致
        delete gManipulator;
        gManipulator = buildManipulator(camHomeEye, camHomeTarget,
                camHomeDistance * 0.08f, uiCtl.fovDeg);

        // 存下"初始取景"这份 bookmark 给 R 键复位用。
        // 构造完立刻取：这时 mEye / mPivot 正好是 orbitHomePosition / targetPosition，
        // getCurrentBookmark() 反算出的 phi / theta / distance 就是我们要的 3/4 视角。
        gHomeBookmark = gManipulator->getCurrentBookmark();

        // 影子 pivot 的起点：OrbitManipulator 构造完时 mPivot == targetPosition == 目标中心
        gTrackedPivot = camHomeTarget;
        gPanPivot0    = camHomeTarget;
        gPanEye0      = camHomeEye;
        gPanning      = false;
        gPivotReset   = false;

        // 阻尼状态贴着真值：换完内容的第一帧正好落进"已贴合"那一支、bit-exact 照抄，
        // 于是相机**直接**落在新取景上，不会从旧姿态慢慢飘过去。
        dampEye    = camHomeEye;
        dampTarget = camHomeTarget;
        dampDist   = camHomeDistance;
        toSpherical(normalize(camHomeEye - camHomeTarget), &dampTheta, &dampPhi);

        // SSAO 半径按**这次**内容的尺度重算（见 applyAoOptions 上面的说明）
        uiCtl.info.aoRadiusUsed = applyAoOptions(view, uiCtl, camRadius);
        uiCtl.info.aoBiasUsed   = uiCtl.info.aoRadiusUsed * 0.05f;
    };

    resetView();

    // ------------------------------------------------------------------
    // 7. 控制面板（阶段 3）
    //
    // 建不起来（缺 materials/uiBlit.filamat）**不致命**：只是没有面板，
    // 渲染和交互一切照旧 —— 所以这里只打印一行，不退出。
    //
    // 面板要一个**专用 View**：filagui::ImGuiHelper 会把传进去的 View 接管掉
    //（换 camera、setScene(它自己的 UI 场景)、BlendMode::TRANSLUCENT），
    // 这样 UI 才能叠在主画面上而不清屏。官方 FilamentApp2.cpp:205 也是这么干的。
    // ------------------------------------------------------------------
    ui::UiLayer uiLayer;
    const bool   uiOk = uiLayer.create(engine, hwnd);
    if (uiOk) {
        uiLayer.setDisplaySize(gWidth, gHeight);
        gUi    = &uiLayer;   // WndProc 用：转发消息 + 查 WantCapture*
        gUiCtl = &uiCtl;     // WndProc 用：F1 翻面板显隐
    } else {
        uiCtl.showPanel = false;   // 没有面板，帧循环里也不用再问
    }

    // 面板"信息"栏里的内容统计：启动时填一次，每次重载成功再填一次
    const auto updateContentInfo = [&]() {
        UiControls::Info& info = uiCtl.info;
        info.isTriangle = triangleMode;
        info.content    = triangleMode ? "PBR 三角形（调试靶子）" : modelPath;
        if (triangleMode) {
            info.entities    = 1;
            info.renderables = 1;
            info.boundsMin[0] = -1.2f; info.boundsMin[1] = -1.2f; info.boundsMin[2] = -0.2f;
            info.boundsMax[0] =  1.2f; info.boundsMax[1] =  1.2f; info.boundsMax[2] =  0.2f;
        } else if (model.ready && model.asset) {
            info.entities    = model.asset->getEntityCount();
            info.renderables = model.asset->getRenderableEntityCount();
            for (int k = 0; k < 3; ++k) {
                info.boundsMin[k] = model.bounds.min[k];
                info.boundsMax[k] = model.bounds.max[k];
            }
        }
    };
    updateContentInfo();

    // ------------------------------------------------------------------
    // 面板 -> 渲染状态
    //
    // 只在 uiCtl.dirty（面板上动了任何**渲染相关**的控件）时跑一遍。
    // 出厂默认值 = main() 上面那一套，所以 --shot 这条路径一次都进不来 ——
    // 四个基线 md5 一个都不会变。
    // 阻尼 K / 视场角 / 日志开关不在里面：那几个帧循环是直接读的。
    // ------------------------------------------------------------------
    bool groundShown = true;   // 地面此刻在不在场景里（别重复 add/remove）
    bool panelShown  = true;   // 面光板此刻在不在场景里（createStudio 默认加入）
    bool aabbShown   = false;  // AABB 线框此刻在不在场景里（见 applyControls 末尾）
    const auto applyControls = [&]() {
        view->setPostProcessingEnabled(uiCtl.postProcessing);

        View::MultiSampleAntiAliasingOptions msaa;
        msaa.enabled     = uiCtl.msaa;
        msaa.sampleCount = static_cast<uint8_t>(uiCtl.msaaSamples);
        view->setMultiSampleAntiAliasingOptions(msaa);

        // 面板上的 0 = 关、1 = FXAA，正好对上 AntiAliasing 的枚举顺序
        view->setAntiAliasing(uiCtl.aaMode == 0 ? View::AntiAliasing::NONE
                                                : View::AntiAliasing::FXAA);

        // TAA（展厅）：SSR 光线步进是带噪声的采样，MSAA 帮不了它 —— 噪点
        // 会以"斜纹/雪花"的形态留在地板上。TAA 把连续 N 帧合成一张，静止时
        // 噪点全部收敛掉。代价是快速拖动有短拖影，所以给开关放回面板。
        // feedback 0.12 = 默认值（0 最强、1 最弱），SSR 噪点几帧内就压平。
        // 实测：这台机器上把 TAA 打开会让 SSR 的步进采样纹变成稳定网纹，
        // 所以展厅出厂 TAA = 关。
        View::TemporalAntiAliasingOptions taa;
        taa.enabled = uiCtl.taa;
        view->setTemporalAntiAliasingOptions(taa);

        // SSAO：开关 + 半径（自动时按包围球半径算）+ 升采样质量
        uiCtl.info.aoRadiusUsed = applyAoOptions(view, uiCtl, camRadius);
        uiCtl.info.aoBiasUsed   = uiCtl.info.aoRadiusUsed * 0.05f;

        View::BloomOptions bloom;
        bloom.enabled  = uiCtl.bloom;
        bloom.strength = uiCtl.bloomStrength;
        view->setBloomOptions(bloom);

        view->setShadowingEnabled(uiCtl.shadows);
        // 面板上那四项就是按 ShadowType 的枚举顺序排的（见 ui.cpp 的 kShadowTypes）
        view->setShadowType(static_cast<View::ShadowType>(uiCtl.shadowType));
        view->setDithering(uiCtl.dithering ? View::Dithering::TEMPORAL
                                           : View::Dithering::NONE);
        view->setFrustumCullingEnabled(uiCtl.frustumCulling);

        // 面板上换了环境：拆旧建新（失败会自己把下拉框弹回旧项）。
        // 下面两行再把（新的）IBL / 天空盒挂到场景上。
        if (uiCtl.iblIndex >= 0 && static_cast<size_t>(uiCtl.iblIndex) < iblList.size()) {
            switchEnvironment(static_cast<size_t>(uiCtl.iblIndex));
        }
        scene->setIndirectLight(uiCtl.ibl ? env.indirectLight : nullptr);
        scene->setSkybox(uiCtl.skybox ? skyboxInUse : nullptr);

        // 太阳：强度 + 方向
        LightManager& lm = engine->getLightManager();
        const LightManager::Instance sun = lm.getInstance(sunEntity);
        lm.setIntensity(sun, uiCtl.sunIntensity);
        lm.setDirection(sun, sunDirectionFromAngles(uiCtl.sunElevationDeg,
                                                    uiCtl.sunAzimuthDeg));

        // 展厅：显隐 + 材质参数（地板粗糙度 / 光池 / 背景亮度 / 环境反射）
        if (studio.ready) {
            if (uiCtl.groundVisible != groundShown) {
                const auto showEntity = [&](Entity e) {
                    if (!e) {
                        return;
                    }
                    if (uiCtl.groundVisible) {
                        scene->addEntity(e);
                    } else {
                        scene->remove(e);
                    }
                };
                showEntity(studio.floor);
                for (Entity e : studio.walls) {
                    showEntity(e);
                }
                groundShown = uiCtl.groundVisible;
            }
            applyStudioParams(studio, camRadius, uiCtl);

            // 面光板：显隐 + 聚光灯替身的强度（关面板时灯一起灭）
            if (studio.panel && uiCtl.rectLight != panelShown) {
                if (uiCtl.rectLight) {
                    scene->addEntity(studio.panel);
                } else {
                    scene->remove(studio.panel);
                }
                panelShown = uiCtl.rectLight;
            }
            const LightManager::Instance spot = lm.getInstance(studio.spot);
            if (spot) {
                lm.setIntensity(spot, uiCtl.rectLight ? uiCtl.rectIntensity : 0.0f);
            }

            View::ScreenSpaceReflectionsOptions ssr = view->getScreenSpaceReflectionsOptions();
            if (ssr.enabled != uiCtl.ssr) {
                ssr.enabled = uiCtl.ssr;
                view->setScreenSpaceReflectionsOptions(ssr);
            }
        }

        // 环境强度：展厅里 IBL 就是主光（天花板灯带全在环境贴图里）
        if (env.indirectLight) {
            env.indirectLight->setIntensity(std::max(uiCtl.iblIntensity, 0.0f));
        }

        // AABB 线框：只在开关变过的时候 add/remove（不重建任何资源）
        if (uiCtl.showAabb != aabbShown) {
            setAabbWireVisible(scene, aabbWire, uiCtl.showAabb);
            aabbShown = uiCtl.showAabb;
        }
    };

    if (verbose) {
        std::printf("[camera] home eye=(%.3f %.3f %.3f) target=(%.3f %.3f %.3f) 距离=%.3f\n",
                camHomeEye.x, camHomeEye.y, camHomeEye.z,
                camHomeTarget.x, camHomeTarget.y, camHomeTarget.z, camHomeDistance);
    }

    std::printf(" [usage]    modelviewer.exe [<model.glb> | default|metal|rough]\n");
    std::printf("                          [--shot out.bmp] [--frames N] [--verbose] [--damping K]\n");
    std::printf("                          [--shot-delay N]     （先跑 N 帧再截；默认 0）\n");
    std::printf("                          [--show | --hidden]   （--shot 默认隐藏窗口）\n");
    std::printf("                          [--size 1600x900]     （默认 1280x720）\n");
    std::printf("                          [--ui | --no-ui]      （控制面板显隐；--shot 默认关）\n");
    std::printf("                          [--aabb]              （显示模型包围盒线框）\n");
    std::printf("                          [--ibl NAME]          （环境：assets/ibl 下的目录名，见下）\n");
    std::printf("                          [--view NAME]         （机位：hero front side rear low top）\n");
    std::printf("                          [--paint N]           （车漆预设 0..5，同面板\"车身效果\"）\n");
    std::printf("                          [--lux N]             （IBL 强度=曝光，面板\"IBL 强度\"）\n");
    std::printf("                          [--wall N] [--pool N] [--floor N]  （背景/光池/地板粗糙度）\n");
    std::printf("                          [--no-ssr]            （关掉地板里的车倒影，诊断用）\n");
    std::printf("                          [--no-rect]           （关掉面光板：发光软箱 + 聚光灯替身）\n");
    std::printf(" [环境]     ");
    for (size_t i = 0; i < iblList.size(); ++i) {
        std::printf(" %s%s", iblList[i].name.c_str(),
                (i == static_cast<size_t>(uiCtl.iblIndex)) ? "*" : "");
    }
    std::printf("   （* = 当前，面板\"光照 > 环境\"可切）\n");
    std::printf(" [诊断]     --no-shadows --no-ssao --no-bloom --no-post --no-dither\n");
    std::printf("            --no-msaa --no-aa --no-ibl --no-skybox --no-ground --no-culling\n");
    std::printf("            （逐项关掉再截图对比，用来 bisect 某个模型的花纹/瑕疵是谁造成的）\n");
    std::printf(" [鼠标]     左键旋转   右键平移   滚轮推拉   R 键复位视角   ESC 退出\n");
    std::printf(" [键盘]     F5 重新加载当前文件（导出覆盖后重看一眼，不用重启）\n");
    std::printf("            F1 开关左上角控制面板（画质 / 光照 / 地面 / 相机 / 调试）\n");
    if (uiOk) {
        std::printf(" [面板]     %s\n",
                uiCtl.showPanel ? "已打开（点面板上的勾选框即时生效）"
                                : "本轮不显示 —— 加 --ui，或运行时按 F1");
    } else {
        std::printf(" [面板]     不可用（原因见上一行），其余功能不受影响\n");
    }
    std::printf(" [拖放]     把 .glb 拖到窗口上即可加载（要自包含的 .glb，暂不支持外部 .bin/贴图）\n\n");

    if (!contentOk) {
        std::fprintf(stderr, "[fatal] 内容加载失败，退出\n");
        return 1;
    }

    MSG msg = {};
    uint64_t frameCount = 0;
    // --verbose 用：上一次打出来的相机姿态，用来只在真的动了的时候才打日志
    float3 lastCamEye    = float3{ 1e9f };
    float3 lastCamTarget = float3{ 1e9f };

    // ------------------------------------------------------------------
    // 轨道相机的阻尼（惯性平滑）
    //
    // 官方 camutils 的 ORBIT 模式**没有**任何阻尼：Manipulator::update() 是空实现
    // （libs/camutils/src/Manipulator.cpp:326），官方 FilamentApp2 里那句
    // .flightMoveDamping(15.0)（FilamentApp2.cpp:212）只作用于 FREE_FLIGHT。
    // 所以"拖动带一点迟滞、松手还会滑一小段"得我们自己加 —— **不需要额外的库**，
    // 就是下面这一小段指数平滑。
    //
    // 做法：Manipulator 照旧是"输入真值"，它的内部状态一点没动
    // （grabBegin / grabUpdate / scroll 的数学全是官方原装），我们只是把
    // **喂给相机的姿态**平滑一下：
    //      alpha = 1 - exp(-K*dt)      按时间常数收敛，跟帧率无关
    // 不用固定 alpha：帧率一变手感就变了。也不用 alpha = K*dt：dt 稍大就会超过 1，
    // 那会过冲（镜头甩过头再荡回来）。
    //
    // ★ 平滑必须做在**轨道参数**（方向 + 距离）上，不能直接插值世界坐标的
    //   eye / 注视点。两个世界坐标点之间的线性插值走的是**弦**：甩得猛的时候
    //   （一帧之内转 100° 以上）弦从球**里面**抄近路，轨道半径被削掉一大截，
    //   镜头就一头"钻进模型里"—— 这就是"左右晃会穿过模型"的原因
    //   （实测一帧甩 400px ≈ 229°，半径从 3.309 掉到 2.617，-21%，正好穿过模型外圈）。
    //
    //   改成"方位角 / 仰角 + 距离"这套轨道参数插值之后，眼睛恒在半径 dampDist
    //   的球面上，几何上不可能穿模，轨迹也是真正绕 pivot 的圆弧 —— 就是 Blender /
    //   游戏里"拖住人物转一圈"的手感：模型钉在画面正中，永远不翻身。
    //
    // ★ 这个原点必须是**真正的 pivot**，不能写死成模型中心。没平移过时两者恰好相等
    //   （OrbitManipulator.h:46 `mPivot = mTarget = props.targetPosition`，而
    //   targetPosition 喂的就是模型包围盒中心；K=0 时实测半径全程恒等于 3.3090，
    //   一点不差），但**右键平移会把 pivot 从模型中心整个搬走**。搬走之后还拿模型
    //   中心当原点，半径和朝向就全错了 —— "右键拖一下、再左右拖就穿模"正是这么来的。
    //   所以下面一律用主循环里那份影子 pivot（见 gTrackedPivot 的注释）。
    //
    // 为什么不用 camutils 自带的 Bookmark::interpolate()：
    //   Bookmark 的字段是 private，只有几个 manipulator 类是 friend
    //   （camutils/Bookmark.h:57-72），外部既读不到 phi/theta/distance 也写不进去，
    //   没法拿它当"被平滑的中间态"。官方那套插值是给"在两个存好的 bookmark 之间
    //   飞过去"用的，不是给连续拖拽做阻尼的。
    //
    // K 越大跟得越紧；K=0 就是完全 1:1 直接跟手（等于关掉）。
    //
    // dampEye / dampTarget / dampTheta / dampPhi / dampDist 这五个**声明在上面**
    // 第 6 节的开头（resetView() 旁边）：拖放加载换内容时，resetView() 要能顺手
    // 把它们一起复位到新取景，所以不能等到这儿才声明。
    double lastFrameMs = nowMs();         // 上一帧时刻，用来算 dt
    // 面板上显示的帧耗时（指数平滑，见帧循环里那一段）
    float  smoothedFrameMs = 0.0f;
    // 隐藏窗口截图时的等待起点（<0 = 还没开始等），见 beginFrame 失败那一支
    double gHiddenShotWaitStartMs = -1.0;

    while (gRunning) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!gRunning) {
            break;
        }

        // ---- 换环境时退休的旧 IBL：晾够两帧再真拆 ----
        // （Ktx1Reader 的像素上传是异步的，见 switchEnvironment 上面的说明）
        for (size_t i = 0; i < retiredEnvs.size();) {
            if (--retiredEnvs[i].framesLeft <= 0) {
                destroyEnvironment(engine, retiredEnvs[i].env);
                retiredEnvs.erase(retiredEnvs.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }

        // ---- 面板上的按钮（一次性动作）----
        // 都走和键盘完全同一条路，不另开分支：重新加载 == F5，复位视角 == R
        if (uiCtl.requestReload) {
            uiCtl.requestReload = false;
            gReloadPending      = true;
        }
        if (uiCtl.requestReset && gManipulator) {
            uiCtl.requestReset = false;
            gManipulator->jumpToBookmark(gHomeBookmark);
            gPivotReset = true;
        }

        // ---- 截图专用：第 6 帧模拟"面板下拉换环境" ----
        // 走的是和真点击完全相同的路（改 iblIndex + dirty -> applyControls ->
        // switchEnvironment），用来在无头环境下验证运行中换图不会崩、图真的变了。
        if (!wantIbl2.empty() && frameCount == 6) {
            for (size_t i = 0; i < iblList.size(); ++i) {
                if (iblList[i].name == wantIbl2) {
                    uiCtl.iblIndex = static_cast<int>(i);
                    uiCtl.dirty    = true;
                    break;
                }
            }
        }

        // ---- 机位预设：面板上切了 -> 重新取景（home bookmark / 阻尼状态一起复位）----
        if (uiCtl.viewPreset != gViewPreset) {
            gViewPreset = uiCtl.viewPreset;
            resetView();
        }
        if (uiCtl.requestReframe) {
            uiCtl.requestReframe = false;
            resetView();
        }

        // ---- 面板上动过渲染相关的控件：整套设置重新落一遍 ----
        if (uiCtl.dirty) {
            applyControls();
            uiCtl.dirty = false;
        }

        // ------------------------------------------------------------------
        // 重载内容（阶段 2）：拖放加载 + F5 重新加载
        //
        // WndProc 只把路径抄进 gDropPath（F5 只置一个标志），真正换内容放在这里
        // 做（理由见 gDropPath 旁边的注释）：此时上一帧已经完整渲染完，没有
        // "拆到一半被消息打断"的风险。
        //
        // ★ 顺序是"先加载新的、成功了再拆旧的"：loadModel() 只有完全成功之后才
        //   scene->addEntities()（失败路径都在那之前就把 entity 收拾干净了），
        //   所以拿一个临时 Model 去试，失败时当前内容一点没动 —— 拖进来一个坏
        //   文件（或者 F5 时磁盘上的文件被删了），画面保持原样，只多一行报错。
        //   两个模型同时挂在场景里只有这一帧之前的一瞬间，渲染开始前旧的就已经
        //   被移走了，看不见。
        // ------------------------------------------------------------------
        if (gDropPending || gReloadPending) {
            const bool  fromDrop = gDropPending;
            const char* tag      = fromDrop ? "drop" : "reload";
            gDropPending   = false;
            gReloadPending = false;
            const std::string target = fromDrop ? gDropPath : modelPath;

            Model fresh;
            if (loadModel(engine, scene, target.c_str(), fresh)) {
                if (triangleMode) {
                    // 从"三角形调试靶子"切到模型：把三角形那套资源拆掉
                    engine->destroy(renderable);
                    engine->destroy(mi);
                    engine->destroy(material);
                    engine->destroy(vb);
                    engine->destroy(ib);
                    triangleMode = false;
                } else {
                    // ★ 车漆的槽位指着旧模型的 renderable，必须在拆之前丢掉，
                    //   否则 unbindCarPaint() 会去碰已经被销毁的组件。
                    paint.slots.clear();
                    paint.bound = false;
                    destroyModel(scene, model);   // 旧模型的实体/缓冲/材质
                }
                model     = fresh;                // Model 是纯指针结构，直接搬
                modelPath = target;
                updateContentInfo();              // 面板"信息"栏跟着换
                resetView();                      // 相机按新包围盒重新就位

                std::printf("\n[%s] 加载 %s\n", tag, target.c_str());
                printLoaded(modelPath, model);
                if (verbose) {
                    std::printf("[camera] home eye=(%.3f %.3f %.3f) target=(%.3f %.3f %.3f) 距离=%.3f\n",
                            camHomeEye.x, camHomeEye.y, camHomeEye.z,
                            camHomeTarget.x, camHomeTarget.y, camHomeTarget.z, camHomeDistance);
                }
                std::fflush(stdout);

                SetWindowTextW(hwnd, windowTitle(triangleMode, modelPath).c_str());
                // 相机刚被整体搬走，让 --verbose 立刻打一行新的姿态
                lastCamEye    = float3{ 1e9f };
                lastCamTarget = float3{ 1e9f };
            } else {
                std::fprintf(stderr, "[%s] 加载失败，保持当前内容不变：%s\n",
                        tag, target.c_str());
                std::fflush(stderr);
            }
        }

        // ---- 车漆（展厅）----
        // 模式 0 = 原厂：把 glTF 的 Body 材质实例装回去；
        // 其它模式：第一次把 Body 那几个 primitive 换成 carPaint.mat，之后每帧
        // 只更新参数（色相 / 流光相位 / 漆面参数）。
        if (paint.ready && !triangleMode && model.asset) {
            if (uiCtl.paintMode == 0) {
                unbindCarPaint(engine, paint);
            } else if (!paint.bound) {
                bindCarPaint(engine, model.asset, paint);
            }
            updateCarPaint(paint, uiCtl);
        }

        const uint32_t w = static_cast<uint32_t>(gWidth);
        const uint32_t h = static_cast<uint32_t>(gHeight);
        const float aspect = static_cast<float>(w) / static_cast<float>(h);

        view->setViewport({ 0, 0, w, h });

        // 相机姿态来自轨道相机；投影每帧现算，近/远平面跟着推拉距离走
        // （推近了不收近平面会 z-fighting，拉远了不放大远平面会切掉模型）。
        float3 camEye, camTarget, camUp;
        gManipulator->getLookAt(&camEye, &camTarget, &camUp);

        // ---- 轨道中心（影子 pivot）----
        // 见 gTrackedPivot 的注释。只有右键平移会搬动它，而且位移量恰好等于 eye 的
        // 位移量（OrbitManipulator.h:104-105：eye / target / pivot 同步平移）；
        // R 键复位时它跟着 mPivot 一起回到模型中心。
        // 用"起点 + 位移"这种绝对形式，而不是逐帧累加，免得长时间拖拽后攒出漂移。
        if (gPanning) {
            gTrackedPivot = gPanPivot0 + (camEye - gPanEye0);
        } else if (gPivotReset) {
            gTrackedPivot = camHomeTarget;
        }
        gPivotReset = false;
        const float3 pivot = gTrackedPivot;

        // ---- 阻尼：把上面的"输入真值"平滑成实际喂给相机的姿态 ----
        // 见主循环前面那段注释（为什么自己加、为什么不用 Bookmark::interpolate）。
        const double nowFrameMs = nowMs();
        const float  dt = std::max(0.0f,
                static_cast<float>((nowFrameMs - lastFrameMs) * 0.001));
        lastFrameMs = nowFrameMs;

        // 已经贴上了（或者 K=0 关掉了）就**完全照抄**真值。
        // 必须是完全照抄，不能"平滑一下但值几乎一样"：--shot 的第 1 帧就是靠
        // 这条分支和 home 姿态 bit-exact，md5 才能继续当回归基线用。
        if (damping <= 0.0f ||
            length2(dampEye - camEye) + length2(dampTarget - camTarget) < 1e-10f) {
            dampEye    = camEye;
            dampTarget = camTarget;
            // 轨道参数也同步回真值，下次真开始动的时候起点才是对的
            const float3 v = camEye - pivot;
            dampDist = length(v);
            toSpherical(dampDist > 1e-6f ? v / dampDist : float3{ 0.0f, 0.0f, 1.0f },
                    &dampTheta, &dampPhi);
        } else {
            // 卡顿（窗口被拖走 / 长时间被盖住）时 dt 会很大，这时直接贴合，
            // 别让镜头慢悠悠地"飘"过去。
            const float alpha = dt < 0.25f ? 1.0f - std::exp(-damping * dt) : 1.0f;

            // ★ 只在**轨道参数**上平滑：方位角 / 仰角 / 距离
            //   （原因见主循环前面那段注释 —— 直接插值世界坐标的两个点走的是弦，
            //    甩得猛就会抄近路穿进模型里）。
            const float3 vTrue = camEye - pivot;
            const float  dTrue = length(vTrue);
            const float3 uTrue = dTrue > 1e-6f ? vTrue / dTrue
                                               : float3{ 0.0f, 0.0f, 1.0f };
            float thetaTrue, phiTrue;
            toSpherical(uTrue, &thetaTrue, &phiTrue);

            dampDist += (dTrue - dampDist) * alpha;
            dampPhi  += (phiTrue - dampPhi) * alpha;
            // theta 是 2π 周期的：先取离当前值最近的那个代表元，不然跨 ±π
            //（比如从 +179° 转到 -179°）会"绕远路"整整转一圈回去。
            const float kTwoPi = 2.0f * 3.14159265358979f;
            float dTheta = thetaTrue - dampTheta;
            dTheta -= kTwoPi * std::round(dTheta / kTwoPi);
            dampTheta += dTheta * alpha;
            dampTheta -= kTwoPi * std::round(dampTheta / kTwoPi);   // 归一，别越滚越大

            const float3 uDamp = fromSpherical(dampTheta, dampPhi);
            dampEye    = pivot + uDamp * dampDist;
            // 注视点恒在眼睛正前方 1.0 处，和真值同构
            // （OrbitManipulator.h:181: mTarget = mEye + dir * ±1.0）：
            // 相机永远**正对 pivot**，转的过程中模型不会从画面正中跑掉。
            // 滚轮推到"翻过中心"之后真值的符号会反过来（mFlipped），这里跟着它。
            const float flip = dot(camTarget - camEye, uTrue) > 0.0f ? 1.0f : -1.0f;
            dampTarget = dampEye + uDamp * flip;
            // "上"方向跟着平滑后的视线重算，不能用真值那份：竖直方向甩的时候
            // 两者的夹角就是滞后角，混用会让画面在追赶过程中短暂歪一下（roll）。
            const float3 gaze  = normalize(dampTarget - dampEye);
            const float3 right = cross(gaze, float3{ 0.0f, 1.0f, 0.0f });
            if (length2(right) > 1e-8f) {
                camUp = cross(normalize(right), gaze);
            }
        }

        // ★ 别拿 length(camEye - camTarget) 当"距离"！
        //   jumpToBookmark() 故意把 mTarget 放在 mEye 正前方**恰好 1 个单位**
        //   （OrbitManipulator.h:181: mTarget = mEye + dir * ±1.0），所以那个长度
        //   恒等于 1.0，推拉到哪儿都一样。用它算远平面会固定成 1+radius*4 ≈ 7.6，
        //   滚轮往外拉几格模型就被整个裁没了。
        //
        //   也不用 bookmark.orbit.distance —— 那个字段是 private（只有 manipulator
        //   几个类是 friend），API 本来就只开放 getLookAt。
        //
        //   换个思路更直接：**模型不动，动的是相机**。所以拿"相机到模型包围球心
        //   的距离"就能把包围球整个框进近/远平面，跟 pivot 怎么被平移无关。
        const float3 camSphereCenter = camHomeTarget;          // 世界坐标下的包围球心
        const float  centerDist = length(dampEye - camSphereCenter);

        // 最近的面在 centerDist - radius，最远的在 centerDist + radius。
        // 近平面取最近面的一成（推近了也不会切到模型），
        // 远平面留 1.5 倍半径的余量。
        //
        // ★ 远平面还必须把**地面**装进去：地面从相机脚下一直铺到地平线（边长
        //   kGroundSideFactor 倍半径），只按模型算的话会在半路横切一刀，
        //   画面上出现一条莫名其妙的直边（地面被裁掉的地方露出天空盒）。
        //   多出来的这点深度范围对 reversed-Z 的深度精度没有影响。
        const float camNear = std::max((centerDist - camRadius) * 0.1f, camRadius * 0.001f);
        const float camFar  = centerDist + camRadius * 1.5f
                            + camRadius * kGroundSideFactor * 0.5f;
        // 视场角来自面板（默认 45°，和以前一样）。这条路径每帧都跑，
        // 所以拖动"视场角"滑块是即时生效的；要按新角度重新取景再按 R。
        camera->setProjection(uiCtl.fovDeg, aspect, camNear, camFar);
        // 注意这里喂的是 damp*（平滑后的姿态），不是上面的 cam*（Manipulator 真值）。
        // 旋转 / 平移 / 推拉 / R 键复位全都过这一道，所以它们一起变柔和了。
        camera->lookAt(dampEye, dampTarget, camUp);

        // --verbose 时把相机的实际移动打出来。只在姿态真的变了才打 ——
        // 否则每帧一行会刷屏。这是验证鼠标事件确实喂进 Manipulator 的手段。
        if (verbose) {
            if (length2(dampEye - lastCamEye) > 1e-6f ||
                length2(dampTarget - lastCamTarget) > 1e-6f) {
                std::printf("[camera] frame=%llu  eye=(%.3f %.3f %.3f)  raw=(%.3f %.3f %.3f)  到模型=%.3f  near=%.3f far=%.3f\n",
                        static_cast<unsigned long long>(frameCount),
                        dampEye.x, dampEye.y, dampEye.z,
                        camEye.x, camEye.y, camEye.z, centerDist, camNear, camFar);
                std::fflush(stdout);
                lastCamEye    = dampEye;
                lastCamTarget = dampTarget;
            }
        }

        if (triangleMode) {
            // 绕 Y 轴慢慢转，让 IBL 的高光扫过表面。
            // 用**帧号**而不是墙上时间：这样 --shot 永远截在第 1 帧（角度 0），
            // 三角形也就成了可复现的回归基线（时间驱动的旋转每次截图角度都不同，
            // 实测两次跑的 md5 就不一样）。代价是转速随帧率变 —— 调试靶子可以接受，
            // 模型那条路本来就是静态角度。
            auto& tcm = engine->getTransformManager();
            tcm.setTransform(tcm.getInstance(renderable),
                    mat4f::rotation(static_cast<float>(frameCount) * 0.006f,
                            float3{ 0.0f, 1.0f, 0.0f }));
        }

        // ------------------------------------------------------------------
        // 控制面板：先填只读信息，再让它生成这一帧的 ImGui 命令
        //
        // ★ 顺序是"填信息 -> render(生成命令) -> beginFrame -> render(面板 View)"。
        //   官方 FilamentApp2.cpp:572 那句注释说得很清楚：不管 Filament 这一帧
        //   要不要跳过，ImGui 的命令都得先生成一遍。
        // ------------------------------------------------------------------
        if (uiOk && uiCtl.showPanel) {
            // 帧耗时做个指数平滑，不然数字跳得没法看
            const float frameMsNow = static_cast<float>(dt * 1000.0);
            smoothedFrameMs += (frameMsNow - smoothedFrameMs) * 0.1f;

            UiControls::Info& info = uiCtl.info;
            info.frameMs   = smoothedFrameMs;
            info.fps       = smoothedFrameMs > 0.01f ? 1000.0f / smoothedFrameMs : 0.0f;
            info.width     = gWidth;
            info.height    = gHeight;
            info.frameIndex = frameCount;
            // 上一帧视锥内实际画了多少个可绘制对象（用来看剔除的效果）
            info.visibleRenderables = view->getVisibleRenderableCount();

            info.eye[0]    = dampEye.x;    info.eye[1]    = dampEye.y;    info.eye[2]    = dampEye.z;
            info.target[0] = dampTarget.x; info.target[1] = dampTarget.y; info.target[2] = dampTarget.z;
            info.pivot[0]  = pivot.x;      info.pivot[1]  = pivot.y;      info.pivot[2]  = pivot.z;
            info.distToCenter  = centerDist;
            info.nearZ         = camNear;
            info.farZ          = camFar;
            info.radius        = camRadius;
            info.groundReady   = studio.ready;
            info.groundSpacing = uiCtl.groundSpacing;

            uiLayer.setDisplaySize(gWidth, gHeight);
            uiLayer.render(dt, uiCtl);
        }

        if (renderer->beginFrame(swapChain)) {
            renderer->render(view);

            // 控制面板叠在主画面上面。★ 必须是**第二个** view：
            //   ImGuiHelper 把它设成 BlendMode::TRANSLUCENT，它只叠加、不清屏，
            //   主画面的内容原样保留（官方 FilamentApp2.cpp:695-697 也是这个顺序）。
            if (uiOk && uiCtl.showPanel) {
                renderer->render(uiLayer.view());
            }

            // 截图：必须在 beginFrame 之后、endFrame 之前发出。
            // 放在两遍渲染**之后** —— 默认不画面板时和以前逐像素一致，
            // 加 --ui 时能把面板一起截进来。
            if (shot.pending && shot.path && frameCount >= static_cast<uint64_t>(shotDelay)) {
                shot.pending = false;
                const size_t size = static_cast<size_t>(w) * h * 4;
                renderer->readPixels(0, 0, w, h,
                        backend::PixelBufferDescriptor(
                                std::malloc(size), size,
                                backend::PixelDataFormat::RGBA,
                                backend::PixelDataType::UBYTE,
                                &Screenshot::onPixels, &shot));
            }

            renderer->endFrame();
        } else {
            // beginFrame 返回 false = 这一帧被跳过（窗口被遮挡/最小化、有异步读回没完成等）。
            // 此时必须让出 CPU，否则这个循环会以每秒几百万次的速度空转烧满一个核
            // —— 实测过 12ms 里空转 8.7 万次的惨状。
            //
            // ★ 隐藏窗口 + --shot 时加一道保险：个别驱动对"从不显示的窗口"就是不出帧，
            //   那样 --shot 会无声地卡死。等够 10 秒就把窗口显示出来重试，并且**说一声**，
            //   别留下一个查不出原因的挂起。
            if (shot.path && gWindowHidden) {
                if (gHiddenShotWaitStartMs < 0.0) {
                    gHiddenShotWaitStartMs = nowMs();
                } else if (nowMs() - gHiddenShotWaitStartMs > 10000.0) {
                    std::fprintf(stderr,
                            "[shot] 隐藏窗口 10 秒没出帧（驱动不出帧），改成显示窗口重试\n");
                    std::fflush(stderr);
                    ShowWindow(hwnd, SW_SHOW);
                    gWindowHidden = false;
                    gHiddenShotWaitStartMs = -1.0;
                }
            }
            Sleep(1);
            continue;
        }

        ++frameCount;

        if (framesLimit > 0 && frameCount >= framesLimit) {
            // ★ 有截图在等的话不能就这么退出：readPixels 是**异步**的，
            //   帧数到了而读回还没落盘时退出，会走到下面的清理路径 ——
            //   结果要么是挂 8~11 秒的 FENCE 等待，要么回调在拆引擎的过程中才到
            //   （重模型 + --frames 1 实测偶发：进程没了、bmp 也没生成）。
            //   非 --shot 的用法（压测 / 定帧退出）一行行为都没变。
            if (!shot.path || shot.finished) {
                gRunning = false;
            }
        }

        // 截图落盘后立刻退出进程，跳过 Filament 的清理。
        //
        // 原因（实测数据，见 README）：readPixels 是异步的。如果读回在销毁 Renderer
        // 之前就已经完成，Engine::destroy(Renderer*) 里那句 FENCE_WAIT_FOR_EVER 会
        // 卡住 8~11 秒；反过来，如果读回还挂在队列里、让它在 teardown 期间完成，
        // 整个清理只要 ~140ms。与其跟这个行为较劲，不如直接退出：
        // 进程马上就死了，操作系统会回收资源，而且 BMP 早就写完落盘了。
        if (shot.path && shot.finished) {
            std::printf("[shot] 完成于 T=%.1f ms，直接退出（跳过清理）\n", nowMs());
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ------------------------------------------------------------------
    // 7. 清理
    //
    // ★ 第一件事：立刻把窗口隐藏掉。
    //
    //   用户按下 X / ESC 之后，我们还要花时间销毁一堆 GPU 资源。这段时间里
    //   窗口是"活着但不再响应消息"的状态，Windows 会把它画成白板 + 标题栏挂
    //   "未响应"，看起来就像"关不掉、在等清理"。
    //
    //   ShowWindow(SW_HIDE) 是瞬间返回的，而且绝对安全 —— 窗口对象还在，
    //   Filament 内部持有的 HWND 仍然有效，只是不在屏幕上显示了。
    //
    //   这里不能直接 DestroyWindow：后面 destroy(renderer) / destroy(swapChain)
    //   还会用到这个 HWND（销毁 GL context 时要用它的 DC），提前销毁会让
    //   Filament 拿到野指针。真正的 DestroyWindow 放在下面。
    //
    // 销毁顺序抄自官方 FilamentApp2.cpp:744-784 的 shutdown()：
    //     场景资源 -> 相机/View -> Renderer -> SwapChain -> DestroyWindow
    //     -> Scene -> Engine::destroy
    // 也就是官方同样把窗口放在 Engine::destroy 之前销毁。
    // ------------------------------------------------------------------
    Stopwatch sw;
    ShowWindow(hwnd, SW_HIDE);
    const double hiddenAt = sw.ms();

    const auto step = [&sw, verbose](const char* name, auto fn) {
        const double t0 = sw.ms();
        fn();
        if (verbose) {
            std::printf("[shutdown] %-24s %8.1f ms   累计 %8.1f ms\n",
                    name, sw.ms() - t0, sw.ms());
            std::fflush(stdout);
        }
    };

    // ★ 模型资源必须最先拆：它用着 materials 建的材质，而且实体得在
    //   scene 还在的时候就移出去。顺序和 destroyModel() 完全一致，
    //   这里展开写只是为了能用 step() 打出每一步的耗时。
    if (!triangleMode) {
        step("scene entities",    [&] {
            scene->removeEntities(model.asset->getEntities(), model.asset->getEntityCount());
        });
        step("asset",             [&] { model.assetLoader->destroyAsset(model.asset); });
        step("materials",         [&] { model.materials->destroyMaterials(); });
        step("material provider", [&] { delete model.materials;      model.materials      = nullptr; });
        step("resource loader",   [&] { delete model.resourceLoader; model.resourceLoader = nullptr; });
        step("stb decoder",       [&] { delete model.stbDecoder;     model.stbDecoder     = nullptr; });
        step("ktx2 decoder",      [&] { delete model.ktxDecoder;     model.ktxDecoder     = nullptr; });
        step("asset loader",      [&] { gltfio::AssetLoader::destroy(&model.assetLoader); });
    } else {
        step("renderable",        [&] { engine->destroy(renderable); });
        step("material instance", [&] { engine->destroy(mi); });
        step("material",          [&] { engine->destroy(material); });
        step("vertex buffer",     [&] { engine->destroy(vb); });
        step("index buffer",      [&] { engine->destroy(ib); });
    }
    step("studio",            [&] { destroyStudio(engine, scene, studio); });
    step("car paint",         [&] { destroyCarPaint(engine, paint); });
    step("aabb wire",         [&] { destroyAabbWire(engine, scene, aabbWire); });
    step("sun light",         [&] { engine->destroy(sunEntity); });
    step("indirect light",    [&] { engine->destroy(env.indirectLight); });
    step("skybox",            [&] { engine->destroy(env.skybox); });
    step("fallback skybox",   [&] { if (fallbackSkybox) engine->destroy(fallbackSkybox); });
    step("ibl texture",       [&] { engine->destroy(env.iblTexture); });
    step("skybox texture",    [&] { engine->destroy(env.skyTexture); });
    step("manipulator",       [&] { delete gManipulator; gManipulator = nullptr; });
    step("camera",            [&] {
        engine->destroyCameraComponent(cameraEntity);
        EntityManager::get().destroy(cameraEntity);
    });
    // 面板：拆掉 ImGui（上下文/字体/顶点缓冲）+ 它那个专用 View。
    // 排在 main view 前面只是为了顺手，两个 View 之间没有依赖。
    step("ui panel",          [&] {
        gUi    = nullptr;   // 先断开 WndProc 的入口，免得拆到一半还有消息进来
        gUiCtl = nullptr;
        uiLayer.destroy(engine);
    });
    step("view",              [&] { engine->destroy(view); });
    step("renderer",          [&] { engine->destroy(renderer); });
    step("swapchain",         [&] { engine->destroy(swapChain); });

    // ★ 窗口在这里就消失，后面的慢活用户看不见
    step("DestroyWindow",     [&] { DestroyWindow(hwnd); });

    step("scene",             [&] { engine->destroy(scene); });
    step("Engine::destroy",   [&] { Engine::destroy(&engine); });

    std::printf("[shutdown] 清理耗时 %.0f ms（窗口在第 %.0f ms 就消失了）\n",
            sw.ms(), hiddenAt);
    std::fflush(stdout);
    return 0;
}
