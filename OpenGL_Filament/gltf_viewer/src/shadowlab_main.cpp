// ============================================================================
//  shadowlab_main.cpp —— modelviewer_shadowlab.exe：阴影实验室
//
//  一个**纯净**的阴影贴图研究工具：没有模型加载、没有 IBL 环境贴图、没有
//  展厅布光 —— 场景就是"地面 + 几个几何体"，一盏灯，全部复杂度都留给
//  阴影贴图本身。目的是把"阴影是怎么实现的、会出什么问题、怎么解决"变成
//  面板上一个个可以当场拨动的旋钮。
//
//  Filament 1.77 里阴影的实现（见 LightManager.h / details/ShadowMap）：
//    * 方向光（SUN/DIRECTIONAL）：正交投影一张深度图，视锥自动拟合相机视野；
//    * 聚光（SPOT/FOCUSED_SPOT）：从灯位透视投影一张深度图；
//    * 点光（POINT）：全向阴影 —— 投影包不住 4π 球面，要多张图拼起来。
//      ★ 实测 1.77.3 点光 castShadows(true) 真会投影（影子从灯轴向外辐射），
//        而 LightManager.h:85 "方向光和聚光才能 cast shadows" 的文档滞后了。
//        点光阴影的代价也最大：多张贴图 + 每帧全 builds。
//    * 采样端默认做 PCF（百分比逼近滤波）；VSM/PCSS 是换算法（View::setShadowType）。
//
//  阴影三大经典问题的"病"与"药"（全部能在面板上复现/治好）：
//    * 条纹 / 水波纹（shadow acne）：深度图量化误差让表面"自己挡自己"。
//      药：normalBias（头号）、渲染阴影图时的斜率深度偏置、提高贴图分辨率。
//      ★ 1.77.3 实测：constantBias（头文件自称"世界单位、1mm 默认"）在采样端
//        已不消费 —— 0 到 2 米影子纹丝不动；三个偏置全推满也复现不出
//        peter-panning（影子脱底）。防悬空由引擎的深度量化取整内部解决，
//        bias 在这一版只剩"消 acne 的微量补偿"职能 —— 这本身就是实现知识。
//    * 影子边缘锯齿块：贴图分辨率不够。药：升分辨率 / 方向光开 LiSPSM。
//    * 边缘太硬：换 VSM（模糊）或 PCSS（接触硬化）——顺带引出 VSM 漏光。
//
//  复用关系（和其它 exe 的分工）：
//    * 面板：src/ui.h 的 ui::ShadowLabControls + src/ui.cpp 的 drawShadowLabPanel
//      （汉字体检 kPanelGlyphs 只扫 ui.cpp，面板文案必须放那儿）；
//    * 窗口 / 相机 / 截图：照 showroom_main.cpp 的骨架裁剪 —— 没有拖放、
//      没有 F5 重载、没有阻尼层（轨道相机 1:1 跟手，--shot 保持确定性）。
//
//  单位约定（照 LightManager.h:620 的说明）：
//    * 方向光：intensity = lux（照度）；
//    * 点光/聚光：intensity = lm（流明，光通量），另有一组 **candela** 接口 ——
//      本实验用 candela（setIntensityCandela），因为 cd 不随锥角变，滑块含义稳定。
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_WHEEL_DELTA_WPARAM

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <backend/PixelBufferDescriptor.h>

#include <camutils/Manipulator.h>

#include <filament/Box.h>
#include <filament/Camera.h>
#include <filament/Engine.h>
#include <filament/IndexBuffer.h>
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/Material.h>
#include <filament/MaterialInstance.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <math/mat4.h>
#include <math/norm.h>      // packSnorm16
#include <math/quat.h>      // quatf::fromDirectedRotation
#include <math/vec3.h>
#include <math/vec4.h>

#include <utils/EntityManager.h>

// 控制面板（ImGui + filagui 都在 ui.cpp 里，这里只要 ui::ShadowLabControls / UiLayer）
#include "ui.h"

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
bool  gRunning = true;
int   gWidth   = 1280;
int   gHeight  = 720;

// --shot 默认隐藏窗口（截图回归跑十几遍时屏幕上反复闪，见 showroom 的同款说明）
bool  gWindowHidden = false;

// 轨道相机（camutils ORBIT：update() 是空实现，只有输入才动 —— --shot 确定性）
camutils::Manipulator<float>* gManipulator = nullptr;
bool gDragging = false;

// 相机初始取景（R 键复位用）
camutils::Bookmark<float> gHomeBookmark{};

// ---------------------------------------------------------------------------
// 控制面板：WndProc 是自由函数够不到 main() 的局部量，走全局指针（同 showroom）
// ---------------------------------------------------------------------------
ui::UiLayer*       gUi    = nullptr;
ui::ShadowLabControls* gUiCtl = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 消息先喂 ImGui（官方 Win32 后端），再按 WantCapture* 决定要不要转给相机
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
            // 面板显隐。不能做成面板上的按钮：面板藏起来之后就点不到它了
            gUiCtl->showPanel = !gUiCtl->showPanel;
        } else if (!uiWantsKeys && wParam == 'R' && gManipulator) {
            // 视角复位：回到出厂那个 3/4 机位
            gManipulator->jumpToBookmark(gHomeBookmark);
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // ---- 鼠标 → camutils::Manipulator（键位照官方 FilamentApp2.cpp）----
    //   左键 = 旋转 / 右键 = 平移（strafe）/ 滚轮 = 推拉
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (gManipulator && !uiWantsMouse) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg == WM_RBUTTONDOWN);
            gDragging = true;
            // 捕获鼠标：拖到窗口外面也能继续拖。★ 这一句会让 Windows 紧接着
            // 给本窗口自己发一条 WM_CAPTURECHANGED（隐式捕获被释放又重新获取），
            // 下面那条 case 专门把它认出来放行，否则拖拽刚开始就被自己收尾。
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (gManipulator && gDragging) {
            // 拖拽中途鼠标滑到面板上方也继续走（按下时定下的 gDragging 不再看它）
            gManipulator->grabUpdate(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        // ★ 自己发给自己的通知（lParam == 本 hwnd）必须放行，见上面 SetCapture 处
        if (reinterpret_cast<HWND>(lParam) == hwnd) {
            return 0;
        }
        // 真被抢走捕获（Alt+Tab 等）时要收尾，否则卡在"拖拽中"
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (gManipulator && !uiWantsMouse) {
            // 往前滚是 +120；Manipulator 约定"负数 = 拉近"，所以取反
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);
        }
        return 0;
    case WM_CONTEXTMENU:
        return 0;   // 右键是平移，别弹系统菜单
    }
    // ★ 必须 W 版：窗口类按 Unicode 注册而 UNICODE 宏没定义，
    //   裸写 DefWindowProc 会展开成 A 版把标题栏截成 "M"（showroom 踩过）。
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ShadowLabWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExW(0, L"ShadowLabWndClass", title,
            WS_OVERLAPPEDWINDOW | (gWindowHidden ? 0 : WS_VISIBLE),
            CW_USEDEFAULT, CW_USEDEFAULT,
            r.right - r.left, r.bottom - r.top,
            nullptr, nullptr, hInstance, nullptr);
}

// ---------------------------------------------------------------------------
// 资源路径：先试当前工作目录，找不到材质就切到 exe 所在目录（同 showroom）
// ---------------------------------------------------------------------------
void ensureMaterialRoot() {
    if (std::ifstream("materials/shadowlab.filamat", std::ios::binary)) {
        return;
    }
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return;
    }
    const std::wstring exe(buf, n);
    const size_t pos = exe.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        SetCurrentDirectoryW(exe.substr(0, pos).c_str());
    }
}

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

// 计时（帧耗时 / fps / --shot 看门狗）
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

// ---------------------------------------------------------------------------
// 轨道相机（照 showroom 的 buildManipulator，含 orbitSpeed.y 取负的说明）
// ---------------------------------------------------------------------------
camutils::Manipulator<float>* buildManipulator(
        const float3& eye, const float3& target, float zoomSpeed, float fovDegrees) {
    return camutils::Manipulator<float>::Builder()
            .viewport(gWidth, gHeight)
            .targetPosition(target.x, target.y, target.z)
            .orbitHomePosition(eye.x, eye.y, eye.z)
            .upVector(0.0f, 1.0f, 0.0f)
            .zoomSpeed(zoomSpeed)
            .orbitSpeed(0.01f, -0.01f)   // y 取负：鼠标往上拖 = 相机升高（Blender 手感）
            .panning(true)
            .fovDegrees(fovDegrees)
            .build(camutils::Mode::ORBIT);
}

constexpr float kDeg2Rad = 3.14159265358979f / 180.0f;

// ---------------------------------------------------------------------------
// 高度角 / 方位角 -> 光的传播方向（和 showroom 的 sunDirectionFromAngles 相同）
// ---------------------------------------------------------------------------
float3 sunDirectionFromAngles(float elevationDeg, float azimuthDeg) {
    const float e = elevationDeg * kDeg2Rad;
    const float a = azimuthDeg   * kDeg2Rad;
    const float3 d{ std::cos(e) * std::sin(a),
                   -std::sin(e),
                   -std::cos(e) * std::cos(a) };
    const float len = length(d);
    return len > 1.0e-6f ? d / len : float3{ 0.0f, -1.0f, 0.0f };
}

// ===========================================================================
// 程序化场景：地面 + 几个几何体（全是最普通的参数曲面，不依赖任何模型文件）
//
// 布局专门为"看阴影"设计：
//    * 大球（曲面）     —— 条纹/acne 最好的舞台（曲率让深度量化误差显形）
//    * 立方体（平面）   —— 接触处看自阴影是否贴底（偏置过量的对照基准）
//    * 细高柱（薄几何） —— 一条长影子横穿全场，看跨距上的边缘质量
//    * 环面（凹面）     —— 自阴影 + 凹面里的暗区，检验 normalBias 的副作用
//    * 薄板（贴地）     —— 极浅遮挡物，偏置一大影子就整个消失
// ===========================================================================

// Filament 没有独立 normal 属性：法线打包进 TANGENTS 四元数（同 showroom 的做法）
struct MeshVertex {
    float3 position;    // offset  0  FLOAT3
    short4 tangents;    // offset 12  SHORT4 normalized（法线四元数）
};
static_assert(sizeof(MeshVertex) == 20, "布局和 attribute offset 必须一致");

short4 packTangent(float3 n) {
    const quatf q = quatf::fromDirectedRotation(float3{ 0.0f, 0.0f, 1.0f }, n);
    return packSnorm16(float4{ q.x, q.y, q.z, q.w });
}

// 网格攒 bin：顶点 + 三角形索引。tri() 会**自动定绕序** ——
// 算出面法线，和 orient（这个面应该朝的方向）点积为负就翻过来，从根上杜绝
// "绕序写反 = 从背面看整块消失"。orient 一律用**顶点解析法线的平均**：
// 球面用"球心指向外"没问题，但环面内壁的法线朝洞心 —— 用径向当 orient 就会错。
struct MeshBuilder {
    std::vector<MeshVertex> verts;
    std::vector<uint16_t>   idx;

    uint16_t vertex(float3 p, float3 n) {
        verts.push_back({ p, packTangent(n) });
        return static_cast<uint16_t>(verts.size() - 1);
    }
    void tri(uint16_t a, uint16_t b, uint16_t c, float3 orient) {
        const float3 fn = normalize(cross(verts[b].position - verts[a].position,
                                          verts[c].position - verts[a].position));
        if (dot(fn, orient) < 0.0f) {
            std::swap(b, c);
        }
        idx.push_back(a);
        idx.push_back(b);
        idx.push_back(c);
    }
    void quad(uint16_t a, uint16_t b, uint16_t c, uint16_t d, float3 orient) {
        tri(a, b, c, orient);
        tri(a, c, d, orient);
    }
};

// 球（经纬分段）：acne 的主舞台。极点一排是退化三角形（零面积，画不出东西，无害）
void appendSphere(MeshBuilder& m, float3 center, float r, int slices, int stacks) {
    const int rows = stacks + 1;
    const int cols = slices + 1;
    std::vector<uint16_t> grid(static_cast<size_t>(rows) * cols);
    for (int j = 0; j <= stacks; ++j) {
        const float theta = static_cast<float>(j) * (3.14159265f / stacks);   // 0=北极
        for (int i = 0; i <= slices; ++i) {
            const float phi = static_cast<float>(i) * (2.0f * 3.14159265f / slices);
            const float3 n{ std::sin(theta) * std::cos(phi),
                            std::cos(theta),
                            std::sin(theta) * std::sin(phi) };
            grid[static_cast<size_t>(j) * cols + i] = m.vertex(center + r * n, n);
        }
    }
    for (int j = 0; j < stacks; ++j) {
        for (int i = 0; i < slices; ++i) {
            const uint16_t a = grid[static_cast<size_t>(j) * cols + i];
            const uint16_t b = grid[static_cast<size_t>(j + 1) * cols + i];
            const uint16_t c = grid[static_cast<size_t>(j + 1) * cols + i + 1];
            const uint16_t d = grid[static_cast<size_t>(j) * cols + i + 1];
            m.quad(a, b, c, d, normalize((m.verts[a].position - center)
                                       + (m.verts[c].position - center)));
        }
    }
}

// 盒子（yaw 绕 Y 转）：平面接触阴影的主角（立方体/细高柱/贴地薄板）
void appendBox(MeshBuilder& m, float3 center, float3 half, float yawDeg) {
    const float yaw = yawDeg * (3.14159265f / 180.0f);
    const float ca  = std::cos(yaw);
    const float sa  = std::sin(yaw);
    // 本地 -> 世界：绕 Y 转 yaw，再平移（half 分量就是这个盒子的半边长）
    const auto toWorld = [&](float3 p) {
        return center + float3{ ca * p.x + sa * p.z, p.y, -sa * p.x + ca * p.z };
    };
    // 6 个面：法线 + 两条切向轴（单位轴向量）
    const float3 faces[6][3] = {
        { {  1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },
        { { -1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } },
        { { 0,  1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
        { { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
        { { 0, 0,  1 }, { 1, 0, 0 }, { 0, 1, 0 } },
        { { 0, 0, -1 }, { 1, 0, 0 }, { 0, 1, 0 } },
    };
    for (const auto& f : faces) {
        const float3 n = f[0];
        // 面心 = n∘half（分量积）—— **本地坐标**！center 由 toWorld 统一加，
        // 这里再加一次 = 盒子跑到 2×center 附近（历史 bug：立柱"消失"、
        // 立方体悬空 0.65m、薄板贴到镜头底下，全是它）
        const float3 faceCenter = n * half;
        const float  eu = dot(abs(half), abs(f[1]));
        const float  ev = dot(abs(half), abs(f[2]));
        const float3 U  = f[1] * eu;
        const float3 V  = f[2] * ev;
        const uint16_t a = m.vertex(toWorld(faceCenter - U - V), n);
        const uint16_t b = m.vertex(toWorld(faceCenter + U - V), n);
        const uint16_t c = m.vertex(toWorld(faceCenter + U + V), n);
        const uint16_t d = m.vertex(toWorld(faceCenter - U + V), n);
        m.quad(a, b, c, d, n);
    }
}

// 环面（躺在地上）：凹面自阴影 + 中心洞里的影子
void appendTorus(MeshBuilder& m, float3 center, float R, float r, int tu, int tv) {
    const int rows = tu + 1;
    const int cols = tv + 1;
    std::vector<uint16_t> grid(static_cast<size_t>(rows) * cols);
    for (int i = 0; i <= tu; ++i) {
        const float u = static_cast<float>(i) * (2.0f * 3.14159265f / tu);
        for (int j = 0; j <= tv; ++j) {
            const float v = static_cast<float>(j) * (2.0f * 3.14159265f / tv);
            const float3 n{ std::cos(v) * std::cos(u),
                            std::sin(v),
                            std::cos(v) * std::sin(u) };
            const float3 p = center + float3{ (R + r * std::cos(v)) * std::cos(u),
                                              r * std::sin(v),
                                              (R + r * std::cos(v)) * std::sin(u) };
            grid[static_cast<size_t>(i) * cols + j] = m.vertex(p, n);
        }
    }
    for (int i = 0; i < tu; ++i) {
        for (int j = 0; j < tv; ++j) {
            const uint16_t a = grid[static_cast<size_t>(i) * cols + j];
            const uint16_t b = grid[static_cast<size_t>(i + 1) * cols + j];
            const uint16_t c = grid[static_cast<size_t>(i + 1) * cols + j + 1];
            const uint16_t d = grid[static_cast<size_t>(i) * cols + j + 1];
            // orient 用顶点解析法线的平均 —— 内壁法线朝洞心，用径向会绕反
            m.quad(a, b, c, d, normalize((m.verts[a].position - center)
                                       + (m.verts[c].position - center)));
        }
    }
}

// 地面（一个大四边形）
void appendQuad(MeshBuilder& m, float half) {
    const uint16_t a = m.vertex(float3{ -half, 0, -half }, float3{ 0, 1, 0 });
    const uint16_t b = m.vertex(float3{  half, 0, -half }, float3{ 0, 1, 0 });
    const uint16_t c = m.vertex(float3{  half, 0,  half }, float3{ 0, 1, 0 });
    const uint16_t d = m.vertex(float3{ -half, 0,  half }, float3{ 0, 1, 0 });
    m.quad(a, b, c, d, float3{ 0, 1, 0 });
}

// ---------------------------------------------------------------------------
// "粗线"：一根细长棱柱当线框用。Filament 渲染端只吃三角形，没有 GL_LINES，
// 所有 debug 辅助线都得用这种 2cm 细盒子拼（每个 24 顶点 + 36 索引，很便宜）。
// ---------------------------------------------------------------------------
void appendThickLine(MeshBuilder& m, float3 a, float3 b, float thickness) {
    const float3 d = b - a;
    const float  len = length(d);
    if (len < 1e-4f) return;
    const float3 dir = d / len;
    float3 up{ 0.0f, 1.0f, 0.0f };
    if (std::abs(dot(dir, up)) > 0.99f) up = float3{ 1.0f, 0.0f, 0.0f };
    const float3 p1 = normalize(cross(dir, up));   // 截面横轴
    const float3 p2 = cross(dir, p1);              // 截面纵轴
    const float  ht = thickness * 0.5f;
    const float3 c   = (a + b) * 0.5f;
    const float3 A1  = p1 * ht;
    const float3 A2  = p2 * ht;
    const float3 A3  = dir * (len * 0.5f);

    const float3 corner[8] = {
        c - A1 - A2 - A3, c + A1 - A2 - A3, c + A1 + A2 - A3, c - A1 + A2 - A3,
        c - A1 - A2 + A3, c + A1 - A2 + A3, c + A1 + A2 + A3, c - A1 + A2 + A3,
    };
    struct Face { int i0, i1, i2, i3; float3 n; };
    const Face faces[6] = {
        { 0, 1, 2, 3, -dir }, { 4, 5, 6, 7,  dir },
        { 0, 1, 5, 4, -p2  }, { 3, 2, 6, 7,  p2  },
        { 0, 4, 7, 3, -p1  }, { 1, 5, 6, 2,  p1  },
    };
    for (const Face& f : faces) {
        const uint16_t base = static_cast<uint16_t>(m.verts.size());
        m.vertex(corner[f.i0], f.n);
        m.vertex(corner[f.i1], f.n);
        m.vertex(corner[f.i2], f.n);
        m.vertex(corner[f.i3], f.n);
        m.quad(base, base + 1, base + 2, base + 3, f.n);
    }
}

// ---------------------------------------------------------------------------
// 可渲染体的最薄封装：一份 VB/IB + 一个实体 + 索引数。
// cast/receive 是 RenderableManager 的**构建期**属性（1.77 没有运行时 setter），
// 开关一变就重建实体 —— VB/IB 是独立资源，重建不碰它们，开销可忽略。
// ---------------------------------------------------------------------------
struct MeshRenderable {
    utils::Entity  e{};
    Box            bounds{};    // filament::Box（包围盒，剔除和拾取用）
    size_t         indexCount = 0;
};

Box boxOf(const std::vector<MeshVertex>& verts) {
    float3 lo{  1e30f,  1e30f,  1e30f };
    float3 hi{ -1e30f, -1e30f, -1e30f };
    for (const MeshVertex& v : verts) {
        lo = min(lo, v.position);
        hi = max(hi, v.position);
    }
    return Box{ (lo + hi) * 0.5f, (hi - lo) * 0.5f };
}

// 顶点数据必须活得比 setBufferAt 的拷贝久：filament 的 BufferDescriptor 不带
// 回调时是"立刻拷"还是"延迟读"由后端定 —— 所以照官方样例给一个释放回调，
// 把 std::vector 的所有权一起交出去（驱动用完了才 delete）。
bool uploadMesh(Engine* engine, Scene* scene, MaterialInstance* mi,
        MeshBuilder& mb, MeshRenderable& out,
        VertexBuffer** vbOut, IndexBuffer** ibOut,
        bool cast, bool receive, bool cull) {
    if (mb.verts.size() > 65536 || mb.idx.size() > 65536u * 3u) {
        std::fprintf(stderr, "[fatal] 网格超过 uint16 索引容量\n");
        return false;
    }

    // ★ 包围盒必须在顶点数据被 move 走**之前**算
    out.bounds     = boxOf(mb.verts);
    out.indexCount = mb.idx.size();

    *vbOut = VertexBuffer::Builder()
            .vertexCount(static_cast<uint32_t>(mb.verts.size()))
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(MeshVertex))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(MeshVertex))
            .normalized(VertexAttribute::TANGENTS)
            .build(*engine);
    *ibOut = IndexBuffer::Builder()
            .indexCount(static_cast<uint32_t>(mb.idx.size()))
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);

    // 顶点数据的生命周期：BufferDescriptor 的释放回调签名是
    //   void cb(void* buffer, size_t size, void* user)
    // **第一个参数就是数据指针本身**（user context 排第三）。所以最稳的写法是
    // 把数据拷进一块 malloc 缓冲，回调里 free 那个指针 —— 驱动用完了才还。
    // （本项目其它地方传的都是"活得够久的静态/成员数组"+ nullptr 回调。）
    {
        const size_t vbytes = mb.verts.size() * sizeof(MeshVertex);
        auto* vdata = static_cast<MeshVertex*>(std::malloc(vbytes));
        std::memcpy(vdata, mb.verts.data(), vbytes);
        (*vbOut)->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(
                vdata, vbytes,
                [](void* p, size_t, void*) { std::free(p); }));
    }
    {
        const size_t bytes = out.indexCount * sizeof(uint16_t);
        auto* data = static_cast<uint16_t*>(std::malloc(bytes));
        std::memcpy(data, mb.idx.data(), bytes);
        (*ibOut)->setBuffer(*engine, IndexBuffer::BufferDescriptor(
                data, bytes,
                [](void* p, size_t, void*) { std::free(p); }));
    }

    out.e = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox(out.bounds)
            .material(0, mi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, *vbOut, *ibOut,
                      0, out.indexCount)
            .castShadows(cast)
            .receiveShadows(receive)
            .culling(cull)
            .build(*engine, out.e);
    scene->addEntity(out.e);
    return true;
}

// cast/receive 开关变化时只重建实体（VB/IB 复用）
bool rebuildRenderable(Engine* engine, Scene* scene, MaterialInstance* mi,
        MeshRenderable& mr, VertexBuffer* vb, IndexBuffer* ib,
        bool cast, bool receive, bool cull) {
    scene->remove(mr.e);
    engine->destroy(mr.e);
    mr.e = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox(mr.bounds)
            .material(0, mi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, vb, ib, 0, mr.indexCount)
            .castShadows(cast)
            .receiveShadows(receive)
            .culling(cull)
            .build(*engine, mr.e);
    scene->addEntity(mr.e);
    return true;
}

void destroyMeshRenderable(Engine* engine, Scene* scene, MeshRenderable& mr,
        VertexBuffer* vb, IndexBuffer* ib) {
    if (scene && mr.e) {
        scene->remove(mr.e);
    }
    if (engine) {
        if (mr.e) {
            engine->destroy(mr.e);
        }
        engine->destroy(vb);
        engine->destroy(ib);
    }
    mr = MeshRenderable{};
}

// ---------------------------------------------------------------------------
// 场景内容清单
//
// 全部几何在**世界坐标**里直接生成（不用变换管理器）—— 这是调试工具的取巧：
// 少一层变换，看到什么就是什么。
// ---------------------------------------------------------------------------
struct LabScene {
    Material*         material   = nullptr;
    MaterialInstance* miGround   = nullptr;
    MaterialInstance* miObjects  = nullptr;
    MaterialInstance* miFrustum  = nullptr;   // 阴影视锥线框（亮黄、不受阴影）

    MeshRenderable    ground;
    VertexBuffer*     groundVb   = nullptr;
    IndexBuffer*      groundIb   = nullptr;

    MeshRenderable    objects;
    VertexBuffer*     objectsVb  = nullptr;
    IndexBuffer*      objectsIb  = nullptr;

    MeshRenderable    frustum;                  // 视锥线框（形状随灯重建）
    VertexBuffer*     frustumVb  = nullptr;
    IndexBuffer*      frustumIb  = nullptr;
    // 线框形状的已建状态（这些控件值变了才重建）
    bool  builtFruShow  = false;
    int   builtFruType  = -1;
    float builtFruElev  = -1.0f;
    float builtFruAzim  = -1.0f;
    float builtFruLampH = -1.0f;
    float builtFruInner = -1.0f;
    float builtFruOuter = -1.0f;

    bool ready = false;
};

// 地面尺寸：阴影研究要足够大的"空地"让长影子有地方铺开
constexpr float kGroundHalf = 7.0f;

bool createLabScene(Engine* engine, Scene* scene, LabScene& lab) {
    const std::vector<uint8_t> matData = readFile("materials/shadowlab.filamat");
    if (matData.empty()) {
        std::fprintf(stderr,
                "[fatal] 读不到 materials/shadowlab.filamat\n"
                "        先跑一次 cmake --build build --config Release --target modelviewer-materials\n");
        return false;
    }
    lab.material = Material::Builder().package(matData.data(), matData.size()).build(*engine);

    // 两份实例：地面深一点（影子对比强），物体浅灰（中性观察面）
    lab.miGround = lab.material->createInstance();
    lab.miGround->setParameter("baseColor", float3{ 0.62f, 0.62f, 0.65f });
    lab.miGround->setParameter("roughness", 0.92f);
    lab.miGround->setParameter("metallic",  0.00f);
    lab.miObjects = lab.material->createInstance();
    lab.miObjects->setParameter("baseColor", float3{ 0.80f, 0.36f, 0.16f }); // 陶土橙：条纹在暖色上最显眼
    lab.miObjects->setParameter("roughness", 0.45f);
    lab.miObjects->setParameter("metallic",  0.00f);

    // 视锥线框：亮黄、粗糙度拉满（近似无光照的纯色），receiveShadows=false
    // 让它永远不被阴影"吃掉"——辅助线必须任何时候都看得见
    lab.miFrustum = lab.material->createInstance();
    lab.miFrustum->setParameter("baseColor", float3{ 1.00f, 0.86f, 0.20f });
    lab.miFrustum->setParameter("roughness", 1.00f);
    lab.miFrustum->setParameter("metallic",  0.00f);

    // ---- 地面（画框级别的大四边形，不参与视锥剔除）----
    {
        MeshBuilder mb;
        appendQuad(mb, kGroundHalf);
        if (!uploadMesh(engine, scene, lab.miGround, mb, lab.ground,
                &lab.groundVb, &lab.groundIb,
                /* cast = */ false, /* receive = */ true, /* cull = */ false)) {
            return false;
        }
    }

    // ---- 物体群（一份合并网格：cast/receive 一起开关，够用且最简单）----
    {
        MeshBuilder mb;
        appendSphere(mb, float3{ -2.00f, 0.80f,  0.30f }, 0.80f, 48, 24);   // 大球
        appendSphere(mb, float3{ -0.75f, 0.45f,  1.60f }, 0.45f, 36, 18);   // 小球
        appendBox(mb,    float3{  1.55f, 0.65f, -0.10f },
                         float3{ 0.65f, 0.65f, 0.65f }, 25.0f);             // 立方体
        appendBox(mb,    float3{  3.00f, 1.30f, -1.20f },
                         float3{ 0.18f, 1.30f, 0.18f }, 15.0f);             // 细高柱
        appendTorus(mb,  float3{ -0.25f, 0.30f, -1.85f }, 0.70f, 0.28f, 64, 32);
        appendBox(mb,    float3{  0.90f, 0.11f,  2.10f },
                         float3{ 0.85f, 0.11f, 0.55f }, -10.0f);            // 贴地薄板
        if (!uploadMesh(engine, scene, lab.miObjects, mb, lab.objects,
                &lab.objectsVb, &lab.objectsIb,
                /* cast = */ true, /* receive = */ true, /* cull = */ true)) {
            return false;
        }
    }

    lab.ready = true;
    return true;
}

// ---------------------------------------------------------------------------
// 阴影视锥线框：把"阴影贴图从哪拍"画出来
//   * 方向光：沿光轴的正交光柱（示意 —— 引擎实际按相机视野动态拟合，比这更贴）
//   * 聚光：从灯位出发的四棱锥 + 外锥落地圆 + 内锥落地圆
//   * 点光：三个大圆环 = 全向 cubemap 的示意
// ---------------------------------------------------------------------------
bool buildFrustumMesh(Engine* engine, Scene* scene, LabScene& lab,
        const ui::ShadowLabControls& c) {
    destroyMeshRenderable(engine, scene, lab.frustum, lab.frustumVb, lab.frustumIb);
    if (!c.showFrustum) {
        return true;
    }

    constexpr float kT = 0.03f;   // 线粗 3cm
    MeshBuilder mb;

    if (c.lightType == 0) {
        // ---- 方向光：正交光柱（长方体线框，长轴 = 光传播方向）----
        const float3 L   = sunDirectionFromAngles(c.elevationDeg, c.azimuthDeg);
        float3 up{ 0.0f, 1.0f, 0.0f };
        if (std::abs(dot(L, up)) > 0.99f) up = float3{ 1.0f, 0.0f, 0.0f };
        const float3 p1  = normalize(cross(L, up));   // 截面横轴
        const float3 p2  = cross(L, p1);              // 截面纵轴
        // 截面 18×10（半宽 9 / 半高 5）罩住地面(14×14)和最高物体(2.6)，长 26 沿光轴
        const float  hw  = 9.0f, hh = 5.0f, hl = 13.0f;
        const float3 ctr = float3{ 0.0f, 2.0f, 0.0f };
        const float3 corner[8] = {
            ctr - p1 * hw - p2 * hh - L * hl, ctr + p1 * hw - p2 * hh - L * hl,
            ctr + p1 * hw + p2 * hh - L * hl, ctr - p1 * hw + p2 * hh - L * hl,
            ctr - p1 * hw - p2 * hh + L * hl, ctr + p1 * hw - p2 * hh + L * hl,
            ctr + p1 * hw + p2 * hh + L * hl, ctr - p1 * hw + p2 * hh + L * hl,
        };
        static const int kEdges[12][2] = {
            { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },   // 下截面
            { 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },   // 上截面
            { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },   // 四条纵棱
        };
        for (const auto& e : kEdges) {
            appendThickLine(mb, corner[e[0]], corner[e[1]], kT);
        }
    } else {
        const float3 lamp{ 0.0f, c.lampHeight, 0.0f };
        if (c.lightType == 1) {
            // ---- 聚光：四棱锥 + 内外锥落地圆 ----
            const float ri = c.lampHeight * std::tan(c.spotInnerDeg * kDeg2Rad);
            const float ro = c.lampHeight * std::tan(c.spotOuterDeg * kDeg2Rad);
            for (int k = 0; k < 4; ++k) {   // 四条棱（取 45°+90k 方位，避开设线正对物体）
                const float a = (45.0f + 90.0f * k) * kDeg2Rad;
                appendThickLine(mb, lamp,
                        float3{ ro * std::cos(a), 0.0f, ro * std::sin(a) }, kT);
            }
            for (int k = 0; k < 32; ++k) {  // 外锥落地圆（阴影贴图视锥的底）
                const float a0 = (360.0f * k / 32) * kDeg2Rad;
                const float a1 = (360.0f * (k + 1) / 32) * kDeg2Rad;
                appendThickLine(mb,
                        float3{ ro * std::cos(a0), 0.0f, ro * std::sin(a0) },
                        float3{ ro * std::cos(a1), 0.0f, ro * std::sin(a1) }, kT);
            }
            for (int k = 0; k < 24; ++k) {  // 内锥落地圆（全亮区边界）
                const float a0 = (360.0f * k / 24) * kDeg2Rad;
                const float a1 = (360.0f * (k + 1) / 24) * kDeg2Rad;
                appendThickLine(mb,
                        float3{ ri * std::cos(a0), 0.0f, ri * std::sin(a0) },
                        float3{ ri * std::cos(a1), 0.0f, ri * std::sin(a1) }, kT);
            }
        } else {
            // ---- 点光：三个大圆 = 全向（cubemap 六个 90° 面）的示意 ----
            constexpr float R = 2.5f;
            for (int axis = 0; axis < 3; ++axis) {
                for (int k = 0; k < 32; ++k) {
                    const float a0 = (360.0f * k / 32) * kDeg2Rad;
                    const float a1 = (360.0f * (k + 1) / 32) * kDeg2Rad;
                    float3 p0, p1;
                    switch (axis) {
                        case 0:  // XZ 平面（水平圈）
                            p0 = float3{ R * std::cos(a0), 0.0f, R * std::sin(a0) };
                            p1 = float3{ R * std::cos(a1), 0.0f, R * std::sin(a1) };
                            break;
                        case 1:  // XY 平面
                            p0 = float3{ R * std::cos(a0), R * std::sin(a0), 0.0f };
                            p1 = float3{ R * std::cos(a1), R * std::sin(a1), 0.0f };
                            break;
                        default: // YZ 平面
                            p0 = float3{ 0.0f, R * std::cos(a0), R * std::sin(a0) };
                            p1 = float3{ 0.0f, R * std::cos(a1), R * std::sin(a1) };
                            break;
                    }
                    appendThickLine(mb, lamp + p0, lamp + p1, kT);
                }
            }
        }
    }

    // 线框不投影也不接收阴影：辅助线必须任何时候都看得见
    return uploadMesh(engine, scene, lab.miFrustum, mb, lab.frustum,
            &lab.frustumVb, &lab.frustumIb,
            /* cast = */ false, /* receive = */ false, /* cull = */ false);
}

void destroyLabScene(Engine* engine, Scene* scene, LabScene& lab) {
    destroyMeshRenderable(engine, scene, lab.ground,  lab.groundVb,  lab.groundIb);
    destroyMeshRenderable(engine, scene, lab.objects, lab.objectsVb, lab.objectsIb);
    destroyMeshRenderable(engine, scene, lab.frustum, lab.frustumVb, lab.frustumIb);
    if (engine) {
        engine->destroy(lab.miGround);
        engine->destroy(lab.miObjects);
        engine->destroy(lab.miFrustum);
        engine->destroy(lab.material);
    }
    lab = LabScene{};
}

// ===========================================================================
// 灯：一盏灯演三种类型
//
// 类型 / 投影开关 / 贴图分辨率是 LightManager 的**构建期**属性（ShadowOptions
// 虽有运行时 setter setShadowOptions，但贴图大小涉及显存重分配，统一"拆了重建"
// 最稳）；强度 / 方向 / 锥角 / 位置 / 其余阴影参数走运行时 setter，拖动即时生效。
//
// 单位坑（LightManager.h:620 的说明）：
//    * Builder::intensity() 对点光/聚光来说是 **流明**（光通量）；
//    * 想按"灯泡亮度（cd）"调，用 intensityCandela() —— cd 不随锥角变。
// ===========================================================================
struct LabLight {
    utils::Entity e{};
    int    builtType     = -1;   // 0 方向光 1 聚光 2 点光（-1 = 还没建）
    int    builtMapIndex = -1;
    bool   builtCast     = false;
    // renderable 的构建期开关（上次落进实体的值，用来检测变化）
    bool   builtObjCast    = true;
    bool   builtObjReceive = true;
    bool   builtGroundCast = false;
};

const uint32_t kMapSizeChoices[5] = { 256, 512, 1024, 2048, 4096 };

LightManager::ShadowOptions shadowOptionsFrom(const ui::ShadowLabControls& c) {
    LightManager::ShadowOptions so;
    so.mapSize            = kMapSizeChoices[std::clamp(c.mapSizeIndex, 0, 4)];
    so.constantBias       = c.constantBias;
    so.normalBias         = c.normalBias;
    so.polygonOffsetSlope = c.polySlope;
    // 方向光专属两项（对聚光/点光无副作用）
    so.stable             = c.stable;
    so.lispsm             = c.lispsm;
    // VSM 专属：模糊宽度 + ELVSM
    so.vsm.blurWidth      = c.vsmBlur;
    so.vsm.elvsm          = c.elvsm;
    // PCSS 专属：灯泡物理半径（-1 = 按灯型默认；这里直接给滑块的值）
    so.shadowBulbRadius   = c.bulbRadius;
    return so;
}

void buildLight(Engine* engine, Scene* scene, LabLight& lab,
        const ui::ShadowLabControls& c) {
    if (lab.e) {
        scene->remove(lab.e);
        engine->destroy(lab.e);      // 光组件 + 位置一起走
        lab.e = {};
    }

    const LightManager::Type type = (c.lightType == 0) ? LightManager::Type::SUN
                                  : (c.lightType == 1) ? LightManager::Type::SPOT
                                                       : LightManager::Type::POINT;
    utils::Entity e = EntityManager::get().create();
    LightManager::Builder builder(type);
    builder.color({ 1.0f, 0.98f, 0.95f })
           .castShadows(c.lightCast)
           .shadowOptions(shadowOptionsFrom(c));
    if (c.lightType == 0) {
        // 方向光：照度单位 lux，方向由高度角/方位角合成
        builder.intensity(std::max(c.intensity, 0.0f))
               .direction(sunDirectionFromAngles(c.elevationDeg, c.azimuthDeg));
    } else {
        // 聚光/点光：按 candela 调（滑块含义不随锥角/类型漂移）
        builder.intensityCandela(std::max(c.intensity, 0.0f))
               .position(float3{ 0.0f, c.lampHeight, 0.0f })
               .falloff(120.0f);     // 默认 falloff 只有 1 米！灯下什么都被"截"黑了
        if (c.lightType == 1) {
            builder.direction(float3{ 0.0f, -1.0f, 0.0f });   // 朝下打
        }
    }
    builder.build(*engine, e);
    scene->addEntity(e);

    if (c.lightType == 1) {
        const LightManager::Instance inst = engine->getLightManager().getInstance(e);
        // ★ Builder::spotLightCone 和运行时 setSpotLightCone **都是弧度**
        //   （0.00873 .. pi/2）。传度数会被钳到 90°，聚光直接变泛光。
        engine->getLightManager().setSpotLightCone(inst,
                c.spotInnerDeg * kDeg2Rad, c.spotOuterDeg * kDeg2Rad);
    }

    lab.e             = e;
    lab.builtType     = c.lightType;
    lab.builtMapIndex = std::clamp(c.mapSizeIndex, 0, 4);
    lab.builtCast     = c.lightCast;
}

// 面板 -> 渲染状态（脏值驱动，同 showroom 的 applyControls）
void applyControls(Engine* engine, View* view, Scene* scene,
        IndirectLight* ambient, LabScene& lab, LabLight& labLight,
        ui::ShadowLabControls& c) {
    LightManager& lm = engine->getLightManager();

    // ---- View 级 ----
    view->setShadowingEnabled(c.shadowsOn);
    view->setShadowType(static_cast<View::ShadowType>(std::clamp(c.softType, 0, 3)));
    {
        View::VsmShadowOptions vsm;
        vsm.lightBleedReduction = std::clamp(c.lightBleed, 0.0f, 1.0f);
        // VSM 的模糊走 mipmap 链（高斯 + 各向异性采样）：不开 mipmapping，
        // ShadowOptions.vsm.blurWidth 再大也只是 0 方差 -> 和 PCF 一样硬。
        vsm.mipmapping = true;
        vsm.anisotropy = 3;
        view->setVsmShadowOptions(vsm);
        View::SoftShadowOptions sso;
        sso.penumbraScale = std::max(c.penumbraScale, 0.0f);
        view->setSoftShadowOptions(sso);
    }

    // ---- 灯：构建期属性变了就重建，否则全部走运行时 setter ----
    const bool needRebuild = (labLight.builtType != c.lightType) ||
            (labLight.builtMapIndex != std::clamp(c.mapSizeIndex, 0, 4)) ||
            (labLight.builtCast != c.lightCast);
    if (needRebuild) {
        buildLight(engine, scene, labLight, c);
    }
    if (labLight.e) {
        const LightManager::Instance inst = lm.getInstance(labLight.e);
        if (c.lightType == 0) {
            lm.setIntensity(inst, std::max(c.intensity, 0.0f));          // lux
            lm.setDirection(inst, sunDirectionFromAngles(c.elevationDeg, c.azimuthDeg));
        } else {
            lm.setIntensityCandela(inst, std::max(c.intensity, 0.0f));   // cd
            lm.setPosition(inst, float3{ 0.0f, c.lampHeight, 0.0f });
            if (c.lightType == 1) {
                lm.setSpotLightCone(inst,
                        c.spotInnerDeg * kDeg2Rad, c.spotOuterDeg * kDeg2Rad);   // ★ 弧度
            }
        }
        lm.setShadowOptions(inst, shadowOptionsFrom(c));
    }

    // ---- 阴影视锥线框：形状相关的任一控件变了就整体重建（几何很小，重建免费）----
    if (lab.ready) {
        const bool frustumDirty = (lab.builtFruShow != c.showFrustum) ||
                (lab.builtFruType != c.lightType) ||
                (lab.builtFruElev != c.elevationDeg) ||
                (lab.builtFruAzim != c.azimuthDeg) ||
                (lab.builtFruLampH != c.lampHeight) ||
                (lab.builtFruInner != c.spotInnerDeg) ||
                (lab.builtFruOuter != c.spotOuterDeg);
        if (frustumDirty && buildFrustumMesh(engine, scene, lab, c)) {
            lab.builtFruShow  = c.showFrustum;
            lab.builtFruType  = c.lightType;
            lab.builtFruElev  = c.elevationDeg;
            lab.builtFruAzim  = c.azimuthDeg;
            lab.builtFruLampH = c.lampHeight;
            lab.builtFruInner = c.spotInnerDeg;
            lab.builtFruOuter = c.spotOuterDeg;
        }
    }

    // ---- 场景开关（构建期属性 -> 按需重建实体）----
    if (lab.ready) {
        if (c.objCast != labLight.builtObjCast || c.objReceive != labLight.builtObjReceive) {
            rebuildRenderable(engine, scene, lab.miObjects, lab.objects,
                    lab.objectsVb, lab.objectsIb, c.objCast, c.objReceive, true);
            labLight.builtObjCast    = c.objCast;
            labLight.builtObjReceive = c.objReceive;
        }
        if (c.groundCast != labLight.builtGroundCast) {
            rebuildRenderable(engine, scene, lab.miGround, lab.ground,
                    lab.groundVb, lab.groundIb, c.groundCast, true, false);
            labLight.builtGroundCast = c.groundCast;
        }
    }

    // ---- 环境光（均匀 SH 第 0 阶；强度即 lux；0 = 重新挂上）----
    if (c.ambientLux > 0.0f && !ambient) {
        const float3 sh0{ 1.0f, 1.0f, 1.0f };
        ambient = IndirectLight::Builder()
                .irradiance(1, &sh0)
                .intensity(c.ambientLux)
                .build(*engine);
        scene->setIndirectLight(ambient);
    }
    if (ambient) {
        ambient->setIntensity(std::max(c.ambientLux, 0.0f));
    }

    // ---- 面板只读信息 ----
    c.info.mapSizeInUse = static_cast<int>(kMapSizeChoices[std::clamp(c.mapSizeIndex, 0, 4)]);
    c.info.lightTypeName = (c.lightType == 0) ? "方向光" : (c.lightType == 1) ? "聚光" : "点光";
    static const char* const kLabShadowTypeNames[] = { "PCF", "VSM", "DPCF(→PCSS)", "PCSS" };
    c.info.shadowTypeName = kLabShadowTypeNames[std::clamp(c.softType, 0, 3)];
}

}  // namespace

// ===========================================================================
// main
// ===========================================================================
int main(int argc, char** argv) {
    // 源码是 UTF-8（/utf-8），控制台默认按 GBK 解释 -> 中文全乱码
    SetConsoleOutputCP(CP_UTF8);

    // ---- 参数 ----
    Screenshot shot;
    int  framesLimit = 0;     // >0：渲染这么多帧后自动退出
    int  shotDelay   = 0;     // --shot-delay N：先跑 N 帧再截
    bool wantHidden  = false;
    bool wantShow    = false;
    int  wantUi      = -1;    // 面板显隐：-1 = 没表态（按是不是截图定）
    bool wantNoUi    = false; // --no-ui：连 ImGui 上下文都不建

    ui::ShadowLabControls ctl;    // 出厂默认值 == 面板显示值（见 ui.h）

    auto setDirty = [&ctl]() { ctl.dirty = true; };

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if        (std::strcmp(a, "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(a, "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--shot-delay") == 0 && i + 1 < argc) {
            shotDelay = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(a, "--size") == 0 && i + 1 < argc) {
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
        } else if (std::strcmp(a, "--hidden") == 0) {
            wantHidden = true;
        } else if (std::strcmp(a, "--show") == 0) {
            wantShow = true;
        } else if (std::strcmp(a, "--ui") == 0) {
            wantUi = 1;
        } else if (std::strcmp(a, "--no-ui") == 0) {
            wantUi = 0;
            wantNoUi = true;
        } else if (std::strcmp(a, "--light") == 0 && i + 1 < argc) {
            const char* v = argv[++i];
            int t = -1;
            if      (std::strcmp(v, "sun") == 0)   { t = 0; }
            else if (std::strcmp(v, "spot") == 0)  { t = 1; }
            else if (std::strcmp(v, "point") == 0) { t = 2; }
            else    { std::fprintf(stderr, "[warn] --light %s（可用：sun spot point）\n", v); }
            if (t >= 0) {
                ctl.lightType = t;
                // 换灯型 = 换强度单位（lux ↔ cd），重置到该灯型的出厂值；
                // 后面显式给 --intensity 仍然优先（参数从左到右生效）
                ctl.intensity = (t == 0) ? ui::kShadowLabSunLux : ui::kShadowLabLampCd;
                setDirty();
            }
        } else if (std::strcmp(a, "--elev") == 0 && i + 1 < argc) {
            ctl.elevationDeg = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.0f, 90.0f);
            setDirty();
        } else if (std::strcmp(a, "--azim") == 0 && i + 1 < argc) {
            ctl.azimuthDeg = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.0f, 360.0f);
            setDirty();
        } else if (std::strcmp(a, "--intensity") == 0 && i + 1 < argc) {
            ctl.intensity = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--inner") == 0 && i + 1 < argc) {
            ctl.spotInnerDeg = std::clamp(static_cast<float>(std::atof(argv[++i])), 1.0f, 89.0f);
            setDirty();
        } else if (std::strcmp(a, "--outer") == 0 && i + 1 < argc) {
            ctl.spotOuterDeg = std::clamp(static_cast<float>(std::atof(argv[++i])), 2.0f, 89.0f);
            setDirty();
        } else if (std::strcmp(a, "--lamp") == 0 && i + 1 < argc) {
            ctl.lampHeight = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.5f, 12.0f);
            setDirty();
        } else if (std::strcmp(a, "--mapsize") == 0 && i + 1 < argc) {
            const int v = std::atoi(argv[++i]);
            for (int k = 0; k < 5; ++k) {
                if (kMapSizeChoices[k] == static_cast<uint32_t>(v)) {
                    ctl.mapSizeIndex = k;
                    break;
                }
            }
            setDirty();
        } else if (std::strcmp(a, "--shadow-type") == 0 && i + 1 < argc) {
            const char* v = argv[++i];
            if      (std::strcmp(v, "pcf") == 0)  { ctl.softType = 0; setDirty(); }
            else if (std::strcmp(v, "vsm") == 0)  { ctl.softType = 1; setDirty(); }
            else if (std::strcmp(v, "dpcf") == 0) { ctl.softType = 2; setDirty(); }
            else if (std::strcmp(v, "pcss") == 0) { ctl.softType = 3; setDirty(); }
            else    { std::fprintf(stderr, "[warn] --shadow-type %s（pcf vsm dpcf pcss）\n", v); }
        } else if (std::strcmp(a, "--const-bias") == 0 && i + 1 < argc) {
            ctl.constantBias = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--normal-bias") == 0 && i + 1 < argc) {
            ctl.normalBias = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--poly-slope") == 0 && i + 1 < argc) {
            ctl.polySlope = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--vsm-blur") == 0 && i + 1 < argc) {
            ctl.vsmBlur = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--bleed") == 0 && i + 1 < argc) {
            ctl.lightBleed = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.0f, 1.0f);
            setDirty();
        } else if (std::strcmp(a, "--bulb") == 0 && i + 1 < argc) {
            ctl.bulbRadius = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--penumbra") == 0 && i + 1 < argc) {
            ctl.penumbraScale = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--elvsm") == 0) {
            ctl.elvsm = true;              setDirty();
        } else if (std::strcmp(a, "--ambient") == 0 && i + 1 < argc) {
            ctl.ambientLux = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            setDirty();
        } else if (std::strcmp(a, "--no-shadows") == 0) {
            ctl.shadowsOn = false;         setDirty();
        } else if (std::strcmp(a, "--no-cast") == 0) {
            ctl.lightCast = false;         setDirty();
        } else if (std::strcmp(a, "--no-obj-cast") == 0) {
            ctl.objCast = false;           setDirty();
        } else if (std::strcmp(a, "--no-obj-receive") == 0) {
            ctl.objReceive = false;        setDirty();
        } else if (std::strcmp(a, "--no-ground-receive") == 0) {
            ctl.groundReceive = false;     setDirty();
        } else if (std::strcmp(a, "--ground-cast") == 0) {
            ctl.groundCast = true;         setDirty();   // 全屏条纹演示
        } else if (a[0] == '-') {
            std::fprintf(stderr, "[warn] 不认识的参数：%s（忽略）\n", a);
        }
    }

    // ---- 用法 ----
    std::printf(
        "\n========================================================\n"
        " 阴影实验室 modelviewer_shadowlab.exe\n"
        "========================================================\n"
        " [鼠标]  左键旋转  右键平移  滚轮推拉  R 复位视角  ESC 退出\n"
        " [键盘]  F1 开关右侧面板（光源 / 贴图 / 偏置 / 软阴影 / 场景）\n"
        " [参数]  --light sun|spot|point   --elev 度  --azim 度\n"
        "         --mapsize 256..4096      --shadow-type pcf|vsm|dpcf|pcss\n"
        "         --const-bias X  --normal-bias X  --poly-slope X\n"
        "         --vsm-blur X  --bleed X  --bulb X  --penumbra X\n"
        "         --ambient X  --intensity X  --lamp X  --inner X  --outer X\n"
        "         --no-shadows  --no-cast  --no-obj-cast  --no-obj-receive\n"
        "         --no-ground-receive  --ground-cast（全屏条纹演示）\n"
        "         --shot out.bmp [--shot-delay N] [--ui] [--size WxH] [--frames N]\n"
        "========================================================\n\n");
    std::fflush(stdout);

    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);
    ctl.showPanel = (wantUi >= 0) ? (wantUi != 0) : (shot.path == nullptr);

    ensureMaterialRoot();

    HWND hwnd = createWindow(GetModuleHandleW(nullptr), L"ModelViewer - Shadow Lab");
    if (!hwnd) {
        std::fprintf(stderr, "[fatal] 创建窗口失败\n");
        return 1;
    }

    Engine*    engine    = Engine::create(Engine::Backend::OPENGL);   // 本工程照旧锁 OpenGL
    SwapChain* swapChain = engine->createSwapChain(hwnd);
    Renderer*  renderer  = engine->createRenderer();
    Scene*     scene     = engine->createScene();
    View*      view      = engine->createView();

    utils::Entity cameraEntity = EntityManager::get().create();
    Camera* camera = engine->createCamera(cameraEntity);
    view->setCamera(camera);
    view->setScene(scene);

    // ---- 画质：只留"看阴影"必须的东西 ----
    //   后处理开着 = ACES tone mapping 在（100000 lux 的太阳需要它）；
    //   SSAO / Bloom 一概不碰（出厂就是关）—— 那些是展厅的事，这里任何一层
    //   "额外的暗"都会污染对阴影的判断。抖动保留（TEMPORAL），
    //   否则环境光在地面上的色带会被误认成条纹。
    view->setPostProcessingEnabled(true);
    view->setAntiAliasing(View::AntiAliasing::FXAA);
    {
        View::MultiSampleAntiAliasingOptions msaa;
        msaa.enabled     = true;
        msaa.sampleCount = 4;
        view->setMultiSampleAntiAliasingOptions(msaa);
    }
    view->setShadowingEnabled(ctl.shadowsOn);
    view->setShadowType(static_cast<View::ShadowType>(std::clamp(ctl.softType, 0, 3)));

    // 相机曝光：f/16, 1/125s, ISO 100 —— "阳光 16 规则"，正对 100000 lux 太阳的正确曝光
    camera->setExposure(16.0f, 1.0f / 125.0f, 100.0f);
    camera->setProjection(45.0f,
            static_cast<float>(gWidth) / static_cast<float>(gHeight), 0.1f, 250.0f);

    // ---- 环境光：SH 第 0 阶 = 四方八面均匀的灰。没有它影子里是纯黑， ----
    // ---- peter-panning（影子悬空）就看不出来 —— 悬空需要影子**外面**还有参照。----
    // ambientLux == 0 时干脆不挂 IndirectLight（对比"有均匀环境"和"什么都没有"）
    IndirectLight* ambient = nullptr;
    if (ctl.ambientLux > 0.0f) {
        const float3 sh0{ 1.0f, 1.0f, 1.0f };
        ambient = IndirectLight::Builder()
                .irradiance(1, &sh0)
                .intensity(ctl.ambientLux)
                .build(*engine);
        scene->setIndirectLight(ambient);
    }

    // ---- 天空盒：纯色，别让任何贴图干扰观察 ----
    {
        Skybox* sky = Skybox::Builder()
                .color({ 0.10f, 0.11f, 0.14f, 1.0f }).build(*engine);
        scene->setSkybox(sky);
    }

    // ---- 场景 + 灯 ----
    LabScene lab;
    if (!createLabScene(engine, scene, lab)) {
        std::fprintf(stderr, "[fatal] 场景创建失败，退出\n");
        return 1;
    }
    LabLight labLight;
    buildLight(engine, scene, labLight, ctl);

    // ---- 相机初始取景（FOV 52：把立柱和贴地薄板都收进画面）----
    const float3 camHomeEye    = float3{ 5.6f, 3.4f, 6.4f };
    const float3 camHomeTarget = float3{ 0.0f, 0.9f, 0.0f };
    delete gManipulator;   // delete nullptr 无害
    gManipulator = buildManipulator(camHomeEye, camHomeTarget,
            length(camHomeEye - camHomeTarget) * 0.08f, 52.0f);
    gHomeBookmark = gManipulator->getCurrentBookmark();

    // ---- 控制面板（--no-ui 时连 ImGui 上下文都不建）----
    ui::UiLayer uiLayer;
    if (!wantNoUi && uiLayer.create(engine, hwnd)) {
        uiLayer.setDisplaySize(gWidth, gHeight);
        gUi    = &uiLayer;
        gUiCtl = &ctl;      // F1 翻面板显隐用
    } else {
        ctl.showPanel = false;
    }

    // 首轮把出厂值完整落一遍（--shot 的第一帧也吃到同一套状态）
    applyControls(engine, view, scene, ambient, lab, labLight, ctl);
    ctl.dirty = false;

    // ---- 帧循环 ----
    MSG    msg          = {};
    uint64_t frame      = 0;
    double  lastFrameMs = nowMs();
    double  hiddenWaitStartMs = -1.0;

    while (gRunning) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!gRunning) {
            break;
        }

        const double nowFrameMs = nowMs();
        const float  dt = std::max(0.0f,
                static_cast<float>((nowFrameMs - lastFrameMs) * 0.001));
        lastFrameMs = nowFrameMs;

        // 面板动过 -> 整套设置重新落一遍
        if (ctl.dirty) {
            applyControls(engine, view, scene, ambient, lab, labLight, ctl);
            ctl.dirty = false;
        }

        const uint32_t w = static_cast<uint32_t>(gWidth);
        const uint32_t h = static_cast<uint32_t>(gHeight);
        view->setViewport({ 0, 0, w, h });


        // 相机姿态：ORBIT 模式 1:1 跟手（没有阻尼层，--shot 保持确定性）
        float3 eye, target, up;
        gManipulator->getLookAt(&eye, &target, &up);
        camera->lookAt(eye, target, up);

        // 面板：填信息 + 生成命令
        if (gUi && ctl.showPanel) {
            // 帧耗时用 EMA 平滑（读数稳定，不影响渲染）
            ctl.info.frameMs = ctl.info.frameMs > 0.01f
                    ? ctl.info.frameMs + (dt * 1000.0f - ctl.info.frameMs) * 0.1f
                    : dt * 1000.0f;
            ctl.info.fps        = ctl.info.frameMs > 0.01f ? 1000.0f / ctl.info.frameMs : 0.0f;
            ctl.info.width      = gWidth;
            ctl.info.height     = gHeight;
            ctl.info.frameIndex = frame;

            uiLayer.setDisplaySize(gWidth, gHeight);
            uiLayer.render(dt, [&] { ui::drawShadowLabPanel(ctl); });
        }

        if (renderer->beginFrame(swapChain)) {
            renderer->render(view);
            if (gUi && ctl.showPanel) {
                renderer->render(uiLayer.view());
            }

            if (shot.pending && shot.path && frame >= static_cast<uint64_t>(shotDelay)) {
                shot.pending = false;
                const size_t size = static_cast<size_t>(gWidth) * gHeight * 4;
                renderer->readPixels(0, 0, gWidth, gHeight,
                        backend::PixelBufferDescriptor(
                                std::malloc(size), size,
                                backend::PixelDataFormat::RGBA,
                                backend::PixelDataType::UBYTE,
                                &Screenshot::onPixels, &shot));
            }
            renderer->endFrame();
        } else {
            // 个别驱动对"从不显示的窗口"不出帧：等够 10 秒就把窗口亮出来重试
            if (shot.path && gWindowHidden) {
                if (hiddenWaitStartMs < 0.0) {
                    hiddenWaitStartMs = nowMs();
                } else if (nowMs() - hiddenWaitStartMs > 10000.0) {
                    std::fprintf(stderr, "[shot] 隐藏窗口 10 秒没出帧，改显示窗口重试\n");
                    ShowWindow(hwnd, SW_SHOW);
                    gWindowHidden = false;
                    hiddenWaitStartMs = -1.0;
                }
            }
            Sleep(1);
            continue;
        }

        ++frame;
        if (framesLimit > 0 && frame >= static_cast<uint64_t>(framesLimit)) {
            if (!shot.path || shot.finished) {
                gRunning = false;
            }
        }
        // readPixels 异步：落盘后直接退出，跳过 Filament 的慢清理（同 showroom）
        if (shot.path && shot.finished) {
            std::printf("[shot] 完成，直接退出（跳过清理）\n");
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ---- 清理（顺序照官方 FilamentApp2 shutdown）----
    ShowWindow(hwnd, SW_HIDE);
    if (labLight.e) {
        scene->remove(labLight.e);
    }
    destroyLabScene(engine, scene, lab);
    engine->destroy(labLight.e);
    engine->destroy(ambient);
    engine->destroyCameraComponent(cameraEntity);
    EntityManager::get().destroy(cameraEntity);
    gUi    = nullptr;
    gUiCtl = nullptr;
    uiLayer.destroy(engine);
    engine->destroy(view);
    engine->destroy(renderer);
    engine->destroy(swapChain);
    DestroyWindow(hwnd);
    delete gManipulator;
    gManipulator = nullptr;
    engine->destroy(scene);
    Engine::destroy(&engine);
    return 0;
}
