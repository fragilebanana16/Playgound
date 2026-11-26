// ============================================================================
//  3D 笔记 —— 主程序
//
//  Win32 窗口 + WGL(OpenGL 3.3 Core) + ImGui(Win32 输入 + GL3 后端)。
//  一屏就是一张纸，纸里嵌着一个 3D 视口（先画进 FBO，再当纹理贴到纸上）。
//
//  每帧顺序：
//      收消息 → dt → 墨迹量一下尺寸 → **把模型画进 FBO**
//             → ImGui NewFrame → 界面 → 上传墨迹 → ImGui::Render
//             → ImGui draw data → SwapBuffers
//
//  另外带截图模式（--shot）：默认隐藏窗口、跑 N 帧、glReadPixels 存 BMP 再退出，
//  和工程里其他查看器一个约定，验证时不会闪窗口。
// ============================================================================
#include "notes_app.h"
#include "notes_ui.h"

#include <windows.h>
#include <GL/gl.h>

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// imgui_impl_win32.h 故意把这条声明包在 #if 0 里（不想让头文件依赖 <windows.h>），
// 官方说明就是让使用方自己抄一行到 .cpp：
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg,
                                                             WPARAM wParam, LPARAM lParam);

// ---------------------------------------------------------------------------
//  WGL 扩展
// ---------------------------------------------------------------------------
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB  0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x0001
#define WGL_DRAW_TO_WINDOW_ARB        0x2001
#define WGL_SUPPORT_OPENGL_ARB        0x2010
#define WGL_DOUBLE_BUFFER_ARB         0x2011
#define WGL_PIXEL_TYPE_ARB            0x2013
#define WGL_TYPE_RGBA_ARB             0x202B
#define WGL_COLOR_BITS_ARB            0x2014
#define WGL_DEPTH_BITS_ARB            0x2022
#define WGL_SAMPLE_BUFFERS_ARB        0x2041
#define WGL_SAMPLES_ARB               0x2042

typedef HGLRC(WINAPI* PFN_wglCreateContextAttribsARB)(HDC, HGLRC, const int*);
typedef BOOL(WINAPI* PFN_wglChoosePixelFormatARB)(HDC, const int*, const float*, UINT, int*, UINT*);
typedef BOOL(WINAPI* PFN_wglSwapIntervalEXT)(int);

namespace {

using namespace notes;

HWND  gHwnd     = nullptr;
HDC   gDC       = nullptr;
HGLRC gRC       = nullptr;
bool  gRunning  = true;
int   gWinW     = 1280, gWinH = 800;
std::string gDroppedModel;   // 拖进来的 .glb 路径（UTF-8），主循环里载入

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(h, msg, wp, lp)) {
        return 1;
    }
    switch (msg) {
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                gWinW = LOWORD(lp);
                gWinH = HIWORD(lp);
            }
            return 0;
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            wchar_t path[MAX_PATH] = {};
            if (DragQueryFileW(drop, 0, path, MAX_PATH) > 0) {
                char utf8[MAX_PATH * 4] = {};
                WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), nullptr, nullptr);
                gDroppedModel = utf8;
            }
            DragFinish(drop);
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_KEYMENU) {   // Alt 弹系统菜单会吃掉键盘
                return 0;
            }
            break;
        case WM_CLOSE:
        case WM_DESTROY:
            gRunning = false;
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

const wchar_t* kClassName = L"NotesGL32Class";

// 临时窗口 + 上下文，只为拿 wglChoosePixelFormatARB / wglCreateContextAttribsARB
// —— 这两个是上下文相关的，而且真正的窗口只能 SetPixelFormat 一次。
struct GLProbe {
    PFN_wglCreateContextAttribsARB createAttribs = nullptr;
    PFN_wglChoosePixelFormatARB    chooseFormat  = nullptr;
    PFN_wglSwapIntervalEXT         swapInterval  = nullptr;
};

GLProbe gProbe;

GLProbe probeExtensions() {
    GLProbe out;

    WNDCLASSW wc = {};
    wc.style         = CS_OWNDC;
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NotesGLProbe";
    RegisterClassW(&wc);

    HWND w = CreateWindowW(wc.lpszClassName, L"probe", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr,
                           nullptr, wc.hInstance, nullptr);
    if (w == nullptr) {
        return out;
    }
    HDC dc = GetDC(w);

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize      = sizeof(pfd);
    pfd.nVersion   = 1;
    pfd.dwFlags    = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    const int pf = ChoosePixelFormat(dc, &pfd);
    SetPixelFormat(dc, pf, &pfd);

    HGLRC rc = wglCreateContext(dc);
    if (rc != nullptr) {
        wglMakeCurrent(dc, rc);
        out.createAttribs = reinterpret_cast<PFN_wglCreateContextAttribsARB>(
                wglGetProcAddress("wglCreateContextAttribsARB"));
        out.chooseFormat = reinterpret_cast<PFN_wglChoosePixelFormatARB>(
                wglGetProcAddress("wglChoosePixelFormatARB"));
        out.swapInterval = reinterpret_cast<PFN_wglSwapIntervalEXT>(
                wglGetProcAddress("wglSwapIntervalEXT"));
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(rc);
    }
    ReleaseDC(w, dc);
    DestroyWindow(w);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return out;
}

bool createWindowAndGL(int wantW, int wantH, bool hidden) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_OWNDC;
    wc.lpfnWndProc   = wndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    RECT r = { 0, 0, wantW, wantH };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    gHwnd = CreateWindowExW(0, kClassName, L"3D 笔记 — 一页纸，里面一个模型", WS_OVERLAPPEDWINDOW,
                            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                            nullptr, nullptr, wc.hInstance, nullptr);
    if (gHwnd == nullptr) {
        std::fprintf(stderr, "[notes] CreateWindow 失败\n");
        return false;
    }
    gDC = GetDC(gHwnd);

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize      = sizeof(pfd);
    pfd.nVersion   = 1;
    pfd.dwFlags    = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;

    bool pfSet = false;
    if (gProbe.createAttribs != nullptr && gProbe.chooseFormat != nullptr) {
        const int attribs[] = { WGL_DRAW_TO_WINDOW_ARB, GL_TRUE,
                                WGL_SUPPORT_OPENGL_ARB, GL_TRUE,
                                WGL_DOUBLE_BUFFER_ARB,  GL_TRUE,
                                WGL_PIXEL_TYPE_ARB,     WGL_TYPE_RGBA_ARB,
                                WGL_COLOR_BITS_ARB,     32,
                                WGL_DEPTH_BITS_ARB,     24,
                                WGL_SAMPLE_BUFFERS_ARB, 1,
                                WGL_SAMPLES_ARB,        4,
                                0 };
        int  pf = 0;
        UINT n  = 0;
        if (gProbe.chooseFormat(gDC, attribs, nullptr, 1, &pf, &n) && n > 0) {
            PIXELFORMATDESCRIPTOR got = {};
            DescribePixelFormat(gDC, pf, sizeof(got), &got);
            pfSet = SetPixelFormat(gDC, pf, &got) != FALSE;
        }
    }
    if (!pfSet) {
        const int pf = ChoosePixelFormat(gDC, &pfd);
        SetPixelFormat(gDC, pf, &pfd);
    }

    if (gProbe.createAttribs != nullptr) {
        const int ctxAttribs[] = { WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
                                   WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                                   WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                                   0 };
        gRC = gProbe.createAttribs(gDC, nullptr, ctxAttribs);
    }
    if (gRC == nullptr) {
        std::fprintf(stderr, "[notes] 建不出 OpenGL 3.3 Core 上下文\n");
        return false;
    }
    wglMakeCurrent(gDC, gRC);
    if (gProbe.swapInterval != nullptr) {
        gProbe.swapInterval(hidden ? 0 : 1);   // 截图模式不要等垂直同步
    }
    ShowWindow(gHwnd, hidden ? SW_HIDE : SW_SHOW);
    if (!hidden) {
        SetForegroundWindow(gHwnd);
    }
    DragAcceptFiles(gHwnd, TRUE);   // 拖个 .glb 进来就换模型
    return true;
}

void destroyWindowAndGL() {
    if (gRC != nullptr) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(gRC);
        gRC = nullptr;
    }
    if (gDC != nullptr) {
        ReleaseDC(gHwnd, gDC);
        gDC = nullptr;
    }
    if (gHwnd != nullptr) {
        DestroyWindow(gHwnd);
        gHwnd = nullptr;
    }
}

double nowSeconds() {
    static LARGE_INTEGER freq  = {};
    static LARGE_INTEGER start = {};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart);
}

// ---------------------------------------------------------------------------
//  截图
// ---------------------------------------------------------------------------
bool captureFrame(const char* path, int w, int h) {
    if (w <= 0 || h <= 0) {
        return false;
    }
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    const int rowBytes = w * 3;
    const int pad      = (4 - (rowBytes % 4)) % 4;
    const int dataSize = (rowBytes + pad) * h;
    const int fileSize = 14 + 40 + dataSize;

    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(fileSize));

    auto put16 = [&](int v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto put32 = [&](int v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };

    out.push_back('B');
    out.push_back('M');
    put32(fileSize);
    put16(0);
    put16(0);
    put32(14 + 40);
    put32(40);
    put32(w);
    put32(h);
    put16(1);
    put16(24);
    put32(0);
    put32(dataSize);
    put32(2835);
    put32(2835);
    put32(0);
    put32(0);

    for (int y = 0; y < h; ++y) {
        const uint8_t* src = px.data() + static_cast<size_t>(y) * w * 4u;
        for (int x = 0; x < w; ++x) {
            out.push_back(src[x * 4 + 2]);
            out.push_back(src[x * 4 + 1]);
            out.push_back(src[x * 4 + 0]);
        }
        for (int i = 0; i < pad; ++i) {
            out.push_back(0);
        }
    }

    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || f == nullptr) {
        return false;
    }
    const size_t written = fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return written == out.size();
}

// ---------------------------------------------------------------------------
//  截图模式里的鼠标：--drag 用"手写区归一化坐标"，这样不用先知道纸在哪
// ---------------------------------------------------------------------------
constexpr int kDragSteps = 12;

struct ShotMouse {
    bool  valid   = false;
    float x       = 0.0f, y = 0.0f;
    bool  down    = false;
    bool  press   = false;
    bool  release = false;
};

bool shotMouseAt(const App& a, int frame, ShotMouse& out) {
    int f = 3;   // 前两帧让布局稳定下来（手写区的位置要等第一帧算完）
    for (const auto& d : a.drags) {
        const int f0   = f;
        const int fEnd = f0 + kDragSteps + 1;
        if (frame >= f0 && frame <= fEnd) {
            const float t = std::min(1.0f, static_cast<float>(frame - f0) /
                                                   static_cast<float>(kDragSteps));
            out.valid   = true;
            out.x       = a.inkOrigin.x + (d.x0 + (d.x1 - d.x0) * t) * a.inkSize.x;
            out.y       = a.inkOrigin.y + (d.y0 + (d.y1 - d.y0) * t) * a.inkSize.y;
            out.down    = (frame <= f0 + kDragSteps);
            out.press   = (frame == f0);
            out.release = (frame == fEnd);
            return true;
        }
        f = fEnd + 3;
    }
    return false;
}

// --type 的字符从哪一帧开始（等所有 --drag 画完）
int shotTypeStart(const App& a) {
    int f = 3;
    for (size_t i = 0; i < a.drags.size(); ++i) {
        f += kDragSteps + 4;
    }
    return f + 2;
}

void usage() {
    std::printf(
            "3D 笔记原型（OpenGL 3.3 + ImGui）\n"
            "\n"
            "  modelviewer_notes [选项]\n"
            "\n"
            "  --model FILE.glb  把 glb / gltf 放进纸里（不写就用内置的环形结）\n"
            "  --size WxH        初始窗口大小（默认 1280x800）\n"
            "  --shot FILE.bmp   截图模式：窗口隐藏、跑 --frames 帧、存 BMP 后退出\n"
            "  --frames N        截图前跑几帧（默认 24）\n"
            "  --drag x0 y0 x1 y1\n"
            "                    截图时在纸的手写区里画一笔（坐标是手写区的 0..1），\n"
            "                    可以写多次，会依次画\n"
            "  --type TEXT       截图时点进正文，把 TEXT 一个字一个字敲进去（只支持 ASCII）\n"
            "  --savetest        不开窗口，只跑一次 存盘→读盘 往返检查\n"
            "  -h, --help        这份说明\n"
            "\n"
            "  数据存当前目录下的 notes_data.txt（没有就打开内置示例）。\n");
}

}  // namespace

// ===========================================================================
int main(int argc, char** argv) {
    using namespace notes;

    App         app;
    bool        hidden    = false;
    std::string modelPath;

    for (int i = 1; i < argc; ++i) {
        const char* s = argv[i];
        if (strcmp(s, "--shot") == 0 && i + 1 < argc) {
            app.shotPath = argv[++i];
            hidden       = true;
        } else if (strcmp(s, "--frames") == 0 && i + 1 < argc) {
            app.shotFrames = atoi(argv[++i]);
        } else if (strcmp(s, "--size") == 0 && i + 1 < argc) {
            int w = 0, h = 0;
            if (sscanf_s(argv[++i], "%dx%d", &w, &h) >= 2 && w > 320 && h > 320) {
                app.winW = w;
                app.winH = h;
            }
        } else if (strcmp(s, "--model") == 0 && i + 1 < argc) {
            modelPath = argv[++i];
        } else if (strcmp(s, "--drag") == 0 && i + 4 < argc) {
            App::DragTest d;
            d.x0 = static_cast<float>(atof(argv[++i]));
            d.y0 = static_cast<float>(atof(argv[++i]));
            d.x1 = static_cast<float>(atof(argv[++i]));
            d.y1 = static_cast<float>(atof(argv[++i]));
            app.drags.push_back(d);
        } else if (strcmp(s, "--type") == 0 && i + 1 < argc) {
            app.typeText = argv[++i];
        } else if (strcmp(s, "--savetest") == 0) {
            Doc a;
            Doc b;
            docDemo(a);
            {   // 造两笔（含一笔橡皮），确认笔迹、颜色、宽度、erase 都能往返
                Stroke s;
                s.width = 6.5f;
                s.color = IM_COL32(196, 74, 58, 255);
                s.pts   = { { 120.0f, 700.0f }, { 380.0f, 726.0f }, { 640.0f, 704.0f } };
                a.strokes.push_back(s);
                Stroke e;
                e.width = 9.0f;
                e.color = IM_COL32(28, 32, 42, 255);
                e.erase = true;
                e.pts   = { { 200.0f, 712.0f }, { 300.0f, 700.0f } };
                a.strokes.push_back(e);
            }
            const std::string path = "notes_data_test.txt";
            if (!docSave(a, path)) {
                std::printf("[savetest] docSave 失败\n");
                return 1;
            }
            if (!docLoad(b, path)) {
                std::printf("[savetest] docLoad 失败\n");
                return 1;
            }
            std::remove(path.c_str());

            int          strokesA = 0, strokesB = 0;
            bool         flagsOk  = (a.strokes.size() == b.strokes.size());
            for (const Stroke& s : a.strokes) strokesA += static_cast<int>(s.pts.size());
            for (const Stroke& s : b.strokes) strokesB += static_cast<int>(s.pts.size());
            if (flagsOk) {
                for (size_t i = 0; i < a.strokes.size(); ++i) {
                    if (a.strokes[i].erase != b.strokes[i].erase ||
                        std::fabs(a.strokes[i].width - b.strokes[i].width) > 0.01f ||
                        a.strokes[i].color != b.strokes[i].color) {
                        flagsOk = false;
                        break;
                    }
                }
            }
            const bool ok = flagsOk && strokesA == strokesB && strokesA > 0 &&
                            a.title == b.title && a.text == b.text;
            std::printf("[savetest] %s：笔迹 %d/%d，点数 %d/%d，属性一致 %s，标题一致 %s\n",
                        ok ? "OK" : "FAIL", static_cast<int>(a.strokes.size()),
                        static_cast<int>(b.strokes.size()), strokesA, strokesB,
                        flagsOk ? "yes" : "no", (a.title == b.title) ? "yes" : "no");
            return ok ? 0 : 1;
        } else if (strcmp(s, "-h") == 0 || strcmp(s, "--help") == 0) {
            usage();
            return 0;
        } else {
            std::fprintf(stderr, "[notes] 不认识的参数：%s（用 -h 看说明）\n", s);
            return 2;
        }
    }

    const bool shot = !app.shotPath.empty();
    gWinW           = app.winW;
    gWinH           = app.winH;

    gProbe = probeExtensions();
    if (!createWindowAndGL(app.winW, app.winH, hidden)) {
        return 1;
    }

    Renderer renderer;
    if (!rendererInit(renderer)) {
        std::fprintf(stderr, "[notes] 渲染器初始化失败\n");
        destroyWindowAndGL();
        return 1;
    }

    if (!modelPath.empty()) {
        std::string err;
        if (modelLoadGlb(renderer, modelPath.c_str(), err)) {
            const size_t slash = modelPath.find_last_of("\\/");
            app.modelName = (slash == std::string::npos) ? modelPath : modelPath.substr(slash + 1);
        } else {
            std::fprintf(stderr, "[notes] 载入 %s 失败：%s，改用内置模型\n", modelPath.c_str(),
                         err.c_str());
            modelBuildKnot(renderer);
        }
    } else {
        modelBuildKnot(renderer);
    }

    // 内嵌视口按 2 倍分辨率渲染，贴到纸上时缩一半 —— 相当于免费的 2x 超采样
    app.fboW = static_cast<int>(page::kModelW) * 2;
    app.fboH = static_cast<int>(page::kModelH) * 2;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    uiApplyStyle();

    ImFont* uiFont = io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/msyh.ttc", 17.0f);
    app.fontBig    = io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/msyh.ttc", 30.0f);
    if (uiFont == nullptr) {
        io.Fonts->AddFontDefault();
        app.fontBig = nullptr;
        std::fprintf(stderr, "[notes] 载入 msyh.ttc 失败：界面上的中文会显示不出来\n");
    }

    ImGui_ImplWin32_InitForOpenGL(gHwnd);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    if (!docLoad(app.doc, "notes_data.txt")) {
        docDemo(app.doc);
        app.demoStroke = true;
        std::printf("[notes] 没有 notes_data.txt，用内置示例\n");
    } else {
        std::printf("[notes] 已载入 notes_data.txt（%d 笔）\n",
                    static_cast<int>(app.doc.strokes.size()));
    }

    // 墨迹层：先按最小纸高开一张，再把已有笔迹画进去
    inkEnsure(app, static_cast<int>(page::kWidth), static_cast<int>(app.pageH));
    inkRebuild(app);

    std::printf("[notes] 窗口 %dx%d，内嵌视口 %dx%d\n", app.winW, app.winH, app.fboW, app.fboH);

    int  frameIndex = 0;
    bool shotDone   = false;

    while (gRunning) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!gRunning) {
            break;
        }

        if (shot) {
            app.dt = 1.0f / 60.0f;
            app.time += static_cast<double>(app.dt);
        } else {
            const double t = nowSeconds();
            app.dt         = static_cast<float>(t - app.time);
            app.time       = t;
            app.dt         = std::max(0.001f, std::min(0.1f, app.dt));
        }
        if (app.toastTimer > 0.0f) {
            app.toastTimer -= app.dt;
        }

        // 拖进来的 .glb / .gltf
        if (!gDroppedModel.empty()) {
            std::string err;
            if (modelLoadGlb(renderer, gDroppedModel.c_str(), err)) {
                const size_t slash = gDroppedModel.find_last_of("\\/");
                app.modelName = (slash == std::string::npos) ? gDroppedModel
                                                             : gDroppedModel.substr(slash + 1);
                appToast(app, "换了模型：%s", app.modelName.c_str());
            } else {
                appToast(app, "载入失败：%s", err.c_str());
            }
            gDroppedModel.clear();
        }

        // 墨迹纹理尺寸只看上一帧算出来的纸高 —— 必须在生成 ImGui 绘制命令之前定下来
        inkEnsure(app, static_cast<int>(page::kWidth), static_cast<int>(app.pageH));
        if (app.inkNeedsRebuild) {
            inkRebuild(app);
            app.inkNeedsRebuild = false;
        }

        // 模型：没在拖的时候慢慢转
        if (app.autoSpin && !app.modelDrag) {
            app.modelYaw += app.dt * 0.30f;
        }
        rendererView(renderer, app.fboW, app.fboH, app.modelYaw, app.modelPitch, app.modelZoom);
        app.fboColor = renderer.colorTex;

        // 主窗口：先清一下（ImGui 会盖满整屏，但不清会有上一帧残影）
        // rendererView 结束时会自己把 framebuffer 复位成 0
        glViewport(0, 0, gWinW, gWinH);
        glClearColor(0.098f, 0.104f, 0.118f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplWin32_NewFrame();

        // 截图模式的输入要在后端 NewFrame 之后、ImGui::NewFrame 之前塞进去
        if (shot) {
            ShotMouse m;
            if (shotMouseAt(app, frameIndex, m)) {
                io.AddMousePosEvent(m.x, m.y);
                if (m.press) {
                    io.AddMouseButtonEvent(0, true);
                }
                if (m.release) {
                    io.AddMouseButtonEvent(0, false);
                }
            }

            // --type：先点一下正文把它点成焦点，再一个字一个字敲
            if (!app.typeText.empty()) {
                const int ts = shotTypeStart(app);
                if (frameIndex == ts - 1) {
                    io.AddMousePosEvent(app.bodyOrigin.x + 24.0f, app.bodyOrigin.y + 12.0f);
                    io.AddMouseButtonEvent(0, true);
                } else if (frameIndex == ts) {
                    io.AddMouseButtonEvent(0, false);
                } else if (frameIndex > ts) {
                    const int idx = frameIndex - ts - 1;
                    if (idx >= 0 && idx < static_cast<int>(app.typeText.size())) {
                        io.AddInputCharacter(static_cast<unsigned int>(static_cast<unsigned char>(
                                app.typeText[static_cast<size_t>(idx)])));
                    }
                }
            }
        }

        ImGui::NewFrame();

        app.winW = static_cast<int>(io.DisplaySize.x);
        app.winH = static_cast<int>(io.DisplaySize.y);

        uiDraw(app);

        inkUploadDirty(app);   // 只传脏矩形

        if (shot && (frameIndex == 4 || frameIndex == app.shotFrames)) {
            std::printf("[shot] frame %d  纸 %.0fx%.0f  笔迹 %d  光标 %.0f,%.0f\n", frameIndex,
                        page::kWidth, app.pageH, static_cast<int>(app.doc.strokes.size()),
                        io.MousePos.x, io.MousePos.y);
        }

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        if (shot) {
            if (frameIndex >= app.shotFrames) {
                glFinish();
                if (captureFrame(app.shotPath.c_str(), app.winW, app.winH)) {
                    std::printf("[shot] 已保存 %s（%dx%d）\n", app.shotPath.c_str(), app.winW,
                                app.winH);
                } else {
                    std::fprintf(stderr, "[shot] 保存失败：%s\n", app.shotPath.c_str());
                }
                shotDone = true;
                break;
            }
            ++frameIndex;
        } else {
            SwapBuffers(gDC);
        }
    }

    (void) shotDone;

    inkFree(app);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    rendererShutdown(renderer);
    destroyWindowAndGL();
    return 0;
}
