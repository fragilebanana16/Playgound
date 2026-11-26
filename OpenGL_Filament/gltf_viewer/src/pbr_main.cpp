// ============================================================================
//  ModelViewer-PBR —— 全量 PBR 沙盒（第三个 exe）
//
//  目的：把官方 samples/sample_full_pbr.cpp 演示的那套 PBR 完整搬进来，并且
//  **可以逐层开关**，让"每一层到底贡献了什么"看得见。主程序
//  （src/main.cpp + gltfio ubershader）跑的是标准 glTF PBR，这里额外有的是：
//      * 高度图视差（POM）          表面有真的起伏
//      * multiBounceAmbientOcclusion AO 参与间接光，缝隙不再糊成黑块
//      * specularAmbientOcclusion   反射也被遮蔽（最像真的一条）
//      * clearCoat / anisotropy / sheen  清漆、拉丝、布料这些材料层
//      * SSAO 半径按包围盒自适应    官方默认半径 0.3 米是给 1 米场景的，
//                                   大模型上等于没有 AO（主程序里也一样改了）
//
//  和官方 sample 的差别（都是"预编译包没带"逼出来的，逐条记在这里）：
//      1. 官方在**运行时**用 filamat::MaterialBuilder 现拼 GLSL。我们包里只有
//         filamat 的头、没有 filamat.lib，所以材质照工程一贯做法由 matc 离线
//         编译（materials/pbrFull.mat，见 CMakeLists 的 modelviewer-materials）。
//      2. 官方用 assimp 读 monkey.obj。这个版本的 Filament 连 MeshBuilder 都没
//         有（geometry 里只有切线空间那几个），所以球是**手搓**的顶点/索引 ——
//         和官方 samples/procedural_texture_quad.cpp 一样的做法。
//         切线不自己算：交给 geometry::SurfaceOrientation（Filament 自己的
//         Lengyel 实现），输出就是 Filament 要的 short4 四元数，和 gltfio 给
//         模型生成的切线同一套约定（法线贴图因此不用翻绿通道）。
//      3. 官方用 FilamentApp2（窗口 / IBL / UI）。我们的窗口、IBL、太阳、
//         相机都是自己的那套（照 src/main.cpp 抄的），UI 复用 src/ui.cpp 的
//         UiLayer + 一个新面板 drawPbrPanel()。
//      4. 贴图直接从 assets/models/DamagedHelmet.glb 里抽出来（assets/textures/
//         helmet/，见 README）。高度图是拿底色亮度推的（那个模型没自带）。
//
//  场景里有什么：
//      * 球阵 4x4：往上金属度 0 -> 1，往右粗糙度 0.05 -> 0.95（贴图全关，
//        纯参数，这是 PBR 最经典的对照图）
//      * 头盔：DamagedHelmet，贴图全开（真实资产的真实感）
//      * 地面网格：接太阳阴影（和主程序同一块板子）
//
//  用法：
//      modelviewer_pbr.exe [--shot out.bmp] [--frames N] [--size 1280x720]
//                          [--show | --hidden] [--ui | --no-ui]
//                          [--no-maps] [--no-pom] [--coated] [--aniso]
//                          [--no-chart] [--no-helmet] [--no-ground]
//                          [--ibl <前缀>]
//      鼠标：左键旋转  右键平移  滚轮推拉  R 复位  F1 面板  ESC 退出
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_Y_LPARAM / GET_WHEEL_DELTA_WPARAM

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cmath>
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

#include <geometry/SurfaceOrientation.h>

#include <image/Ktx1Bundle.h>
#include <ktxreader/Ktx1Reader.h>

#include <math/mat3.h>
#include <math/mat4.h>
#include <math/norm.h>
#include <math/quat.h>
#include <math/vec2.h>
#include <math/vec3.h>
#include <math/vec4.h>
#include <utils/EntityManager.h>

// 只拿声明：实现体在预编译包的 stb.lib 里（见 CMakeLists 的 stb 那条 + 
// tools/vendor-deps.ps1）。★ 任何地方都不许再 define STB_IMAGE_IMPLEMENTATION，
// 否则和 stb.lib 里的符号重复。
#include <stb_image.h>

#include "ui.h"

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

// ---------------------------------------------------------------------------
// 场景常量（都在这里，改布局只看这一段）
// ---------------------------------------------------------------------------
constexpr float kPi = 3.14159265358979f;

// 球阵：4 列（粗糙度递增）x 4 行（金属度递增）
constexpr int   kChartCols     = 4;
constexpr int   kChartRows     = 4;
constexpr float kChartRadius   = 0.60f;
constexpr float kChartSpacing  = 1.50f;
constexpr int   kSphereSegments = 48;   // 经线（u 方向）分段
constexpr int   kSphereRings    = 24;   // 纬线（v 方向）分段

// 球阵的占位（半宽 / 半高）和地面高度。地面高度 = 球阵最下面那排的最低点，
// 头盔也是摆在这个高度上的。
constexpr float kChartHalfSpanX = (kChartCols - 1) * 0.5f * kChartSpacing + kChartRadius;
constexpr float kChartHalfSpanY = (kChartRows - 1) * 0.5f * kChartSpacing + kChartRadius;
constexpr float kFloorY         = -kChartHalfSpanY;

// 相机视场角（三个 exe 一样：45 度，和官方 gltf_viewer 的出厂值一致）
constexpr float kFovDegrees = 45.0f;

// 头盔：统一缩放到这个高度，摆在球阵左边，底面贴地面
constexpr float kHelmetHeight = 2.60f;
constexpr float kHelmetX      = -4.90f;
constexpr const char* kHelmetPath = "assets/models/DamagedHelmet.glb";

// 地面网格（和主程序同一套参数，见 src/main.cpp 的 applyGroundParams）
constexpr float kGroundSideFactor = 6.0f;

// SSAO 自动半径：官方 sample_full_pbr.cpp:164 对一只 2.5 单位的猴子用的是
// radius = 0.01（约"对角线 0.4%"）、bilateralThreshold = radius/2、
// quality = ULTRA、upsampling = HIGH。我们按对角线比例缩放，比例取 0.6%
// （落在那个区间里，大模型小模型观感一致），质量取 HIGH 而不是 ULTRA —— 
// ULTRA 更贵，而这条通道本来就要跟其它效果抢帧时间。
constexpr float kAoRadiusFactor = 0.006f;

// ---------------------------------------------------------------------------
// 窗口 / 全局
// ---------------------------------------------------------------------------
bool  gRunning      = true;
int   gWidth        = 1280;
int   gHeight       = 720;
bool  gWindowHidden = false;

camutils::Manipulator<float>* gManipulator = nullptr;
bool gDragging = false;
camutils::Bookmark<float> gHomeBookmark{};

ui::UiLayer*      gUi    = nullptr;   // WndProc 用：转发消息 + 查 WantCapture*
ui::PbrControls*  gUiCtl = nullptr;   // WndProc 用：F1 直接翻 showPanel

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // ---- 先把消息喂给 ImGui（官方 Win32 输入后端）----
    // 它只填 ImGuiIO，不画东西（渲染还是 filagui 干的）。下面按 WantCapture*
    // 决定这条消息要不要同时交给相机 / 快捷键 —— 和 src/main.cpp 同一套逻辑。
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
            gRunning = false;
        } else if (wParam == VK_F1 && gUiCtl != nullptr) {
            gUiCtl->showPanel = !gUiCtl->showPanel;
        } else if (!uiWantsKeys && wParam == 'R' && gManipulator) {
            gManipulator->jumpToBookmark(gHomeBookmark);
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // ---- 鼠标 -> camutils::Manipulator（键位和官方 FilamentApp2 一致）----
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (gManipulator && !uiWantsMouse) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg == WM_RBUTTONDOWN);
            gDragging = true;
            // 捕获鼠标；这条 SetCapture 会换来一条"自己发的" WM_CAPTURECHANGED，
            // 下面专门认出来放行（不认的话拖拽刚按下就被自己收尾 —— 见 main.cpp）。
            SetCapture(hwnd);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (gManipulator && gDragging) {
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
        if (reinterpret_cast<HWND>(lParam) == hwnd) {
            return 0;   // 自己发的通知，放行
        }
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (gManipulator && !uiWantsMouse) {
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);
        }
        return 0;

    case WM_CONTEXTMENU:
        return 0;   // 右键是平移，别弹上下文菜单
    }
    // 必须 W 版（窗口类用 RegisterClassExW 注册的，而 UNICODE 没定义）
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ModelViewerPbrWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExW(0, L"ModelViewerPbrWndClass", title,
            WS_OVERLAPPEDWINDOW | (gWindowHidden ? 0 : WS_VISIBLE),
            CW_USEDEFAULT, CW_USEDEFAULT,
            r.right - r.left, r.bottom - r.top,
            nullptr, nullptr, hInstance, nullptr);
}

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

// ---------------------------------------------------------------------------
// 资源路径：优先当前工作目录，找不到就切到 exe 所在目录
// 探针用这个 exe 真正要读的材质文件（和 main.cpp 的 ensureAssetRoot 同目的）
// ---------------------------------------------------------------------------
void ensureAssetRoot() {
    if (std::ifstream("materials/pbrFull.filamat", std::ios::binary)) {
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
// 计时 / 读文件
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
// 环境光照（IBL + 天空盒）—— 和 main.cpp / anim_main.cpp 里那份相同
// ---------------------------------------------------------------------------
struct Environment {
    std::vector<uint8_t> bytesIbl;
    std::vector<uint8_t> bytesSky;
    Texture*       iblTexture    = nullptr;
    Texture*       skyTexture    = nullptr;
    IndirectLight* indirectLight = nullptr;
    Skybox*        skybox        = nullptr;
    float3         sh[9]         = {};
    bool           hasSh         = false;
};

bool loadEnvironment(Engine* engine, const char* prefix, Environment& env) {
    env.bytesIbl = readFile((std::string(prefix) + "_ibl.ktx").c_str());
    if (env.bytesIbl.empty()) {
        std::fprintf(stderr, "[warn] 读不到 %s_ibl.ktx\n", prefix);
        return false;
    }
    auto* iblBundle = new image::Ktx1Bundle(env.bytesIbl.data(),
            static_cast<uint32_t>(env.bytesIbl.size()));

    // 球谐系数必须在 createTexture 之前取（createTexture 会接管并销毁 bundle）
    env.hasSh = iblBundle->getSphericalHarmonics(env.sh);
    env.iblTexture = ktxreader::Ktx1Reader::createTexture(engine, iblBundle, false);

    env.bytesSky = readFile((std::string(prefix) + "_skybox.ktx").c_str());
    if (env.bytesSky.empty()) {
        std::fprintf(stderr, "[warn] 读不到 %s_skybox.ktx\n", prefix);
        return false;
    }
    auto* skyBundle = new image::Ktx1Bundle(env.bytesSky.data(),
            static_cast<uint32_t>(env.bytesSky.size()));
    env.skyTexture = ktxreader::Ktx1Reader::createTexture(engine, skyBundle, false);

    IndirectLight::Builder iblBuilder = IndirectLight::Builder()
            .reflections(env.iblTexture)
            .intensity(30000.0f);                  // filamentapp 的 IBL_INTENSITY
    if (env.hasSh) {
        iblBuilder.irradiance(3, env.sh);
    }
    env.indirectLight = iblBuilder.build(*engine);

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
// 贴图：stbi_load 解码 -> Texture（levels 0xff + generateMipmaps）
//
// 这几行是照 gltfio 的 StbProvider.cpp:99-105 抄的（同一套用法：sRGB 用
// SRGB8_A8，线性用 RGBA8，GEN_MIPMAPPABLE 之后自己调 generateMipmaps）。
// ---------------------------------------------------------------------------
Texture* loadTexture(Engine* engine, const char* path, bool sRGB) {
    int width = 0, height = 0, comp = 0;
    // 强制 4 通道：Filament 那边按 RGBA/UBYTE 上传
    stbi_uc* pixels = stbi_load(path, &width, &height, &comp, 4);
    if (pixels == nullptr) {
        std::fprintf(stderr, "[warn] 读不到贴图 %s（%s）\n", path, stbi_failure_reason());
        return nullptr;
    }

    using InternalFormat = Texture::InternalFormat;
    Texture* texture = Texture::Builder()
            .width(static_cast<uint32_t>(width))
            .height(static_cast<uint32_t>(height))
            .levels(0xff)
            .format(sRGB ? InternalFormat::SRGB8_A8 : InternalFormat::RGBA8)
            .usage(Texture::Usage::DEFAULT | Texture::Usage::GEN_MIPMAPPABLE)
            .build(*engine);
    if (texture == nullptr) {
        stbi_image_free(pixels);
        std::fprintf(stderr, "[warn] 建 Texture 失败：%s\n", path);
        return nullptr;
    }

    const size_t size = static_cast<size_t>(width) * height * 4;
    texture->setImage(*engine, 0,
            Texture::PixelBufferDescriptor(pixels, size,
                    Texture::Format::RGBA, Texture::Type::UBYTE,
                    [](void* buffer, size_t, void*) { stbi_image_free(buffer); }));

    // 视差（POM）要 textureGrad，没有 mip 就是一片闪 —— 必须生成
    texture->generateMipmaps(*engine);
    std::printf("  [tex]  %-46s %4dx%-4d %s\n", path, width, height,
            sRGB ? "sRGB" : "linear");
    return texture;
}

// ---------------------------------------------------------------------------
// 球：手搓 UV 球（官方 samples/procedural_texture_quad.cpp 也是手搓顶点）
//
// ★ 切线不自己算：geometry::SurfaceOrientation（Filament 自己的 Lengyel 实现）
//   直接吐 Filament 要的 short4 四元数，和 gltfio 给 .glb 生成的切线同一套
//   约定 —— 所以 pbrFull.mat 里的法线贴图不用翻绿通道。
// ★ Filament 没有独立的法线属性：法线打包在 TANGENTS 四元数里。
// ---------------------------------------------------------------------------
struct SphereVertex {
    float3 position;   // offset  0  FLOAT3
    short4 tangents;   // offset 12  SHORT4 normalized（切线空间四元数）
    float2 uv0;        // offset 20  FLOAT2
};
static_assert(sizeof(SphereVertex) == 28, "球顶点布局和 attribute offset 必须一致");

struct SphereMesh {
    std::vector<SphereVertex> verts;
    std::vector<uint16_t>     indices;
};

void buildUvSphere(float radius, int segments, int rings, SphereMesh& mesh) {
    const int vertCount = (rings + 1) * (segments + 1);
    mesh.verts.resize(static_cast<size_t>(vertCount));

    std::vector<float3> positions(vertCount);
    std::vector<float3> normals(vertCount);
    std::vector<float2> uvs(vertCount);

    for (int i = 0; i <= rings; ++i) {
        const float v     = static_cast<float>(i) / static_cast<float>(rings);
        const float theta = v * kPi;
        const float sinT  = std::sin(theta);
        const float cosT  = std::cos(theta);
        for (int j = 0; j <= segments; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(segments);
            const float phi = u * 2.0f * kPi;
            const float3 n{ sinT * std::cos(phi), cosT, sinT * std::sin(phi) };
            const size_t k = static_cast<size_t>(i * (segments + 1) + j);
            positions[k] = n * radius;
            normals[k]   = n;
            uvs[k]       = float2{ u, v };
        }
    }

    // 绕序：正面朝外（右手系里 cross(dP/du, dP/dv) 朝外，正好是 CCW）
    mesh.indices.clear();
    mesh.indices.reserve(static_cast<size_t>(rings * segments * 6));
    for (int i = 0; i < rings; ++i) {
        for (int j = 0; j < segments; ++j) {
            const uint16_t a = static_cast<uint16_t>(i * (segments + 1) + j);
            const uint16_t b = static_cast<uint16_t>(a + 1);
            const uint16_t c = static_cast<uint16_t>(a + segments + 1);
            const uint16_t d = static_cast<uint16_t>(c + 1);
            mesh.indices.push_back(a); mesh.indices.push_back(b); mesh.indices.push_back(c);
            mesh.indices.push_back(b); mesh.indices.push_back(d); mesh.indices.push_back(c);
        }
    }

    // 切线：交给 Filament 自己的 SurfaceOrientation（positions + normals + uvs + indices）
    std::vector<uint3> tris(mesh.indices.size() / 3);
    for (size_t t = 0; t < tris.size(); ++t) {
        tris[t] = uint3{ mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2] };
    }

    geometry::SurfaceOrientation* orientation =
            geometry::SurfaceOrientation::Builder()
                    .vertexCount(static_cast<size_t>(vertCount))
                    .normals(normals.data())
                    .uvs(uvs.data())
                    .positions(positions.data())
                    .triangleCount(tris.size())
                    .triangles(tris.data())
                    .build();
    if (orientation == nullptr) {
        std::fprintf(stderr, "[fatal] SurfaceOrientation 生成切线失败（数据组合不完整）\n");
        std::abort();
    }

    std::vector<short4> quats(static_cast<size_t>(vertCount));
    orientation->getQuats(quats.data(), static_cast<size_t>(vertCount));
    delete orientation;

    for (int k = 0; k < vertCount; ++k) {
        mesh.verts[k].position = positions[k];
        mesh.verts[k].tangents = quats[k];
        mesh.verts[k].uv0      = uvs[k];
    }
}

// ---------------------------------------------------------------------------
// 地面网格 —— 照 src/main.cpp 那份抄（同一块板子的理由见那个文件的注释：
// 让太阳阴影有地方落 + 给一个尺度参照）。这里参数写死，不需要面板。
// ---------------------------------------------------------------------------
struct Ground {
    Material*         material = nullptr;
    MaterialInstance* mi       = nullptr;
    VertexBuffer*     vb       = nullptr;
    IndexBuffer*      ib       = nullptr;
    Entity            entity{};
    bool              ready    = false;
};

struct GroundVertex {
    float3 position;    // offset  0  FLOAT3
    short4 tangents;    // offset 12  SHORT4 normalized（法线四元数）
};
static_assert(sizeof(GroundVertex) == 20, "地面顶点布局必须一致");

// 绕序：朝上那面算正面（材质里 culling : back）
const uint16_t GROUND_INDICES[6] = { 0, 2, 1,  0, 3, 2 };

short4 makeGroundTangents() {
    const quatf q = quatf::fromDirectedRotation(float3{ 0.0f, 0.0f, 1.0f },
                                                float3{ 0.0f, 1.0f, 0.0f });
    return packSnorm16(float4{ q.x, q.y, q.z, q.w });
}

bool createGround(Engine* engine, Scene* scene, Ground& g) {
    const std::vector<uint8_t> matData = readFile("materials/groundGrid.filamat");
    if (matData.empty()) {
        std::fprintf(stderr, "[警告] 读不到 materials/groundGrid.filamat，这一轮不画地面\n");
        return false;
    }

    g.material = Material::Builder()
            .package(matData.data(), matData.size())
            .build(*engine);
    g.mi = g.material->createInstance();

    // 顶点数据必须比这条语句活得久（BufferDescriptor 的释放回调是 nullptr）
    static const GroundVertex verts[4] = {
        { float3{ -0.5f, 0.0f, -0.5f }, makeGroundTangents() },
        { float3{  0.5f, 0.0f, -0.5f }, makeGroundTangents() },
        { float3{  0.5f, 0.0f,  0.5f }, makeGroundTangents() },
        { float3{ -0.5f, 0.0f,  0.5f }, makeGroundTangents() },
    };

    g.vb = VertexBuffer::Builder()
            .vertexCount(4)
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(GroundVertex))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(GroundVertex))
            .normalized(VertexAttribute::TANGENTS)
            .build(*engine);
    g.vb->setBufferAt(*engine, 0,
            VertexBuffer::BufferDescriptor(verts, sizeof(verts), nullptr));

    g.ib = IndexBuffer::Builder()
            .indexCount(6)
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);
    g.ib->setBuffer(*engine,
            IndexBuffer::BufferDescriptor(GROUND_INDICES, sizeof(GROUND_INDICES), nullptr));

    g.entity = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox({ { -0.5f, 0.0f, -0.5f }, { 0.5f, 0.0f, 0.5f } })
            .material(0, g.mi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES, g.vb, g.ib, 0, 6)
            .receiveShadows(true)
            .castShadows(false)
            .build(*engine, g.entity);
    scene->addEntity(g.entity);
    engine->getTransformManager().create(g.entity);
    g.ready = true;
    return true;
}

void destroyGround(Engine* engine, Scene* scene, Ground& g) {
    if (scene && g.entity) {
        scene->remove(g.entity);
    }
    if (engine && g.entity) {
        engine->destroy(g.entity);
    }
    if (engine) {
        engine->destroy(g.mi);
        engine->destroy(g.material);
        engine->destroy(g.vb);
        engine->destroy(g.ib);
    }
    g = Ground{};
}

void applyGroundParams(Ground& g, float radius) {
    if (!g.ready) {
        return;
    }
    // 格距吸附到 2 的整数次幂（和主程序的"自动格距"同一个做法）
    const float raw = std::max(radius / 6.0f, 1.0e-4f);
    const float spacing = std::pow(2.0f, std::round(std::log2(raw)));

    g.mi->setParameter("baseColor",   float4{ 0.090f, 0.095f, 0.105f, 0.72f });
    g.mi->setParameter("lineColor",   float4{ 0.300f, 0.320f, 0.350f, 0.95f });
    g.mi->setParameter("gridSpacing", spacing);
    g.mi->setParameter("fadeRadius",  radius * 3.0f);
    g.mi->setParameter("fadeStart",   0.25f);
    g.mi->setParameter("roughness",   0.85f);
}

void placeGround(Engine* engine, Ground& g, float3 center, float floorY, float radius) {
    if (!g.ready) {
        return;
    }
    const float size = radius * kGroundSideFactor;
    TransformManager& tcm = engine->getTransformManager();
    const mat4f xform = mat4f::translation(float3{ center.x, floorY, center.z })
                      * mat4f::scaling(float3{ size, 1.0f, size });
    tcm.setTransform(tcm.getInstance(g.entity), xform);
    applyGroundParams(g, radius);
}

// ---------------------------------------------------------------------------
// 相机（和 main.cpp / anim_main.cpp 里那两份相同）
// ---------------------------------------------------------------------------
struct CameraFit {
    float3 eye    = {};
    float3 target = {};
    float  near   = 0.1f;
    float  far    = 100.0f;
};

float boxSupport(const float3& halfExtent, const float3& u) {
    return std::abs(halfExtent.x * u.x) + std::abs(halfExtent.y * u.y) +
           std::abs(halfExtent.z * u.z);
}

CameraFit fitCamera(const Aabb& aabb, float aspect, float fovDegrees) {
    CameraFit fit;
    fit.target = aabb.center();

    float3 half = aabb.extent();      // Aabb::extent() 是**半**尺寸
    if (!(length(half) > 0.0f)) {
        half = float3{ 0.5f };
    }

    const float3 dir   = normalize(float3{ 0.55f, 0.42f, 1.0f });
    const float3 gaze  = -dir;
    const float3 right = normalize(cross(gaze, float3{ 0.0f, 1.0f, 0.0f }));
    const float3 up    = cross(right, gaze);

    const float halfW = boxSupport(half, right);
    const float halfH = boxSupport(half, up);

    const float tanY = std::tan(fovDegrees * 0.5f * kPi / 180.0f);
    const float tanX = tanY * aspect;
    const float distance = std::max(halfH / tanY, halfW / tanX) * 1.05f;

    fit.eye = fit.target + dir * distance;

    const float halfDepth = boxSupport(half, gaze);
    fit.near = std::max((distance - halfDepth) * 0.5f, 0.001f);
    fit.far  = distance + halfDepth + length(half) * 2.0f;
    return fit;
}

camutils::Manipulator<float>* buildManipulator(
        const float3& eye, const float3& target, float zoomSpeed, float fovDegrees) {
    return camutils::Manipulator<float>::Builder()
            .viewport(gWidth, gHeight)
            .targetPosition(target.x, target.y, target.z)
            .orbitHomePosition(eye.x, eye.y, eye.z)
            .upVector(0.0f, 1.0f, 0.0f)
            .zoomSpeed(zoomSpeed)
            .orbitSpeed(0.01f, -0.01f)      // 竖直取负：Win32 的 y 轴向下
            .panning(true)
            .fovDegrees(fovDegrees)
            .build(camutils::Mode::ORBIT);
}

// 按内容重新框一次相机（启动时 + 面板切换"显示球阵 / 显示头盔"时）。
// 会替换掉 gManipulator，并把 R 键的复位点也更新到新的取景。
void refitCamera(const Aabb& bounds, float aspect) {
    const CameraFit fit = fitCamera(bounds, aspect, kFovDegrees);
    delete gManipulator;
    gManipulator = buildManipulator(fit.eye, fit.target,
            length(fit.eye - fit.target) * 0.08f, kFovDegrees);
    gHomeBookmark = gManipulator->getCurrentBookmark();
}

// ---------------------------------------------------------------------------
// 截图（--shot <file.bmp>）—— 和另外两个 exe 一样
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
    const int32_t h32 = static_cast<int32_t>(height);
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
            row[x * 3 + 0] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 0];
        }
        out.write(reinterpret_cast<const char*>(row.data()), rowBytes + pad);
    }
    std::printf("[shot] 已保存 %s (%ux%u)\n", path, width, height);
    std::fflush(stdout);
}

struct Screenshot {
    const char* path     = nullptr;
    bool        pending  = true;
    bool        finished = false;

    static void onPixels(void* buffer, size_t, void* user) {
        auto* self = static_cast<Screenshot*>(user);
        writeBmp24(self->path, static_cast<const uint8_t*>(buffer),
                static_cast<uint32_t>(gWidth), static_cast<uint32_t>(gHeight));
        std::free(buffer);
        self->finished = true;
    }
};

// ---------------------------------------------------------------------------
// 内容：材质 + 贴图 + 球阵 + 头盔 + 地面
// ---------------------------------------------------------------------------
struct PbrContent {
    // 材质：球阵和头盔**各建一个 Material 对象**（同一份 .filamat）。
    // 这样两个对象各自管自己的实例（半径小、互不干扰），不用去猜
    // "一个材质最多能建多少个实例"。
    Material* materialChart  = nullptr;
    Material* materialHelmet = nullptr;

    // instances: [0, chartCount) 是球阵，后面是头盔
    std::vector<MaterialInstance*> instances;
    size_t                         chartCount = 0;
    std::vector<float>             chartMetallic;
    std::vector<float>             chartRoughness;

    // 贴图（六张，全部实例共享）
    Texture* colorMap    = nullptr;
    Texture* normalMap   = nullptr;
    Texture* mrMap       = nullptr;
    Texture* aoMap       = nullptr;
    Texture* heightMap   = nullptr;
    Texture* emissiveMap = nullptr;

    // 球阵几何（共享一份 VB/IB，每个球一个 renderable + 自己的实例）
    VertexBuffer* sphereVb     = nullptr;
    IndexBuffer*  sphereIb     = nullptr;
    uint32_t      sphereIndexCount = 0;
    std::vector<Entity> chartEntities;

    // 头盔（gltfio）
    gltfio::AssetLoader*      assetLoader    = nullptr;
    gltfio::MaterialProvider* materials      = nullptr;
    gltfio::ResourceLoader*   resourceLoader = nullptr;
    gltfio::TextureProvider*  stbDecoder     = nullptr;
    gltfio::TextureProvider*  ktxDecoder     = nullptr;
    gltfio::FilamentAsset*    asset          = nullptr;
    Entity                    helmetRoot{};
    std::vector<Entity>       helmetRenderables;
    Aabb                      helmetBounds{};      // 摆好之后的（世界坐标）
    bool                      helmetReady = false;

    Ground ground;

    Aabb   bounds{};      // 整个场景的包围盒（相机 + AO 半径用）
    float  radius = 1.0f; // 包围球半径
    bool   ready  = false;
};

// 球阵某一格的参数：往上金属度递增，往右粗糙度递增
float chartMetallicOf(int row) {
    return static_cast<float>(row) / static_cast<float>(kChartRows - 1);
}
float chartRoughnessOf(int col) {
    // 0.05 -> 0.95，四档
    return 0.05f + static_cast<float>(col) * (0.90f / static_cast<float>(kChartCols - 1));
}

bool loadHelmet(Engine* engine, Scene* scene, const char* path, PbrContent& c) {
    const std::vector<uint8_t> bytes = readFile(path);
    if (bytes.empty()) {
        std::fprintf(stderr, "[warn] 读不到头盔模型 %s，这一轮只画球阵\n", path);
        return false;
    }

    // 只能用预编译的 ubershader：另一条 createJitShaderProvider 要运行时编 shader
    c.materials = gltfio::createUbershaderProvider(engine,
            UBERARCHIVE_DEFAULT_DATA, UBERARCHIVE_DEFAULT_SIZE);
    if (c.materials == nullptr) {
        std::fprintf(stderr, "[warn] createUbershaderProvider 失败\n");
        return false;
    }

    gltfio::AssetConfiguration config = {};
    config.engine    = engine;
    config.materials = c.materials;
    c.assetLoader = gltfio::AssetLoader::create(config);
    if (c.assetLoader == nullptr) {
        std::fprintf(stderr, "[warn] AssetLoader::create 失败\n");
        return false;
    }

    c.asset = c.assetLoader->createAsset(bytes.data(), static_cast<uint32_t>(bytes.size()));
    if (c.asset == nullptr) {
        std::fprintf(stderr, "[warn] 头盔模型解析失败：%s\n", path);
        return false;
    }

    gltfio::ResourceConfiguration resConfig = {};
    resConfig.engine = engine;
    c.resourceLoader = new gltfio::ResourceLoader(resConfig);
    c.stbDecoder     = gltfio::createStbProvider(engine);
    c.ktxDecoder     = gltfio::createKtx2Provider(engine);
    c.resourceLoader->addTextureProvider("image/png",  c.stbDecoder);
    c.resourceLoader->addTextureProvider("image/jpeg", c.stbDecoder);
    c.resourceLoader->addTextureProvider("image/ktx2", c.ktxDecoder);

    if (!c.resourceLoader->loadResources(c.asset)) {
        std::fprintf(stderr, "[warn] 头盔资源加载失败\n");
        return false;
    }

    // 包围盒必须在 releaseSourceData() 之前取（这里干脆不释放，见 anim_main.cpp 的说明）
    Aabb local{};
    if (gltfio::FilamentInstance* instance = c.asset->getInstance()) {
        instance->recomputeBoundingBoxes();
        local = instance->getBoundingBox();
    } else {
        local = c.asset->getBoundingBox();
    }
    if (local.isEmpty()) {
        local = Aabb{ float3{ -1.0f }, float3{ 1.0f } };
    }

    scene->addEntities(c.asset->getEntities(), c.asset->getEntityCount());

    // ---- 摆位：缩放到 kHelmetHeight，底面贴地面，中心摆到 kHelmetX ----
    const float3 half   = local.extent();
    const float  maxExt = std::max(half.x, std::max(half.y, half.z));
    const float  scale  = (maxExt > 0.0f) ? (kHelmetHeight * 0.5f / maxExt) : 1.0f;
    const float3 center = local.center();

    const mat4f place = mat4f::translation(float3{ kHelmetX, kFloorY, 0.0f })
                      * mat4f::scaling(float3{ scale, scale, scale })
                      * mat4f::translation(float3{ -center.x, -local.min.y, -center.z });

    c.helmetRoot = c.asset->getRoot();
    TransformManager& tcm = engine->getTransformManager();
    const TransformManager::Instance rootInst = tcm.getInstance(c.helmetRoot);
    tcm.setTransform(rootInst, place * tcm.getTransform(rootInst));

    c.helmetBounds = Aabb{
            float3{ kHelmetX - half.x * scale, kFloorY, -half.z * scale },
            float3{ kHelmetX + half.x * scale, kFloorY + kHelmetHeight, half.z * scale } };

    // ---- 把 gltfio 自己的材质换成我们的 PbrFull ----
    // 顶点属性不用担心：ubershader 那份也用 uv0 + 切线（有法线贴图），
    // 所以 ResourceLoader 已经把我们要的那几样都传上去了。
    RenderableManager& rm = engine->getRenderableManager();
    const Entity* renderables = c.asset->getRenderableEntities();
    const size_t  count       = c.asset->getRenderableEntityCount();
    for (size_t i = 0; i < count; ++i) {
        RenderableManager::Instance inst = rm.getInstance(renderables[i]);
        rm.setCastShadows(inst, true);
        rm.setReceiveShadows(inst, true);

        MaterialInstance* mi = c.materialHelmet->createInstance();
        rm.setMaterialInstanceAt(inst, 0, mi);
        c.instances.push_back(mi);
        c.helmetRenderables.push_back(renderables[i]);
    }
    if (count == 0) {
        std::fprintf(stderr, "[warn] 头盔里没有可绘制实体\n");
        return false;
    }

    c.helmetReady = true;
    std::printf("  [helmet] %s  renderable=%zu  缩放 %.4f  摆到 x=%.2f\n",
            path, count, scale, kHelmetX);
    return true;
}

// 球阵：共享一份球几何，每格一个 renderable + 一个材质实例
bool buildChart(Engine* engine, Scene* scene, PbrContent& c) {
    SphereMesh sphere;
    buildUvSphere(kChartRadius, kSphereSegments, kSphereRings, sphere);
    c.sphereIndexCount = static_cast<uint32_t>(sphere.indices.size());
    std::printf("  [sphere] %d 段 x %d 环  顶点 %zu  三角形 %zu（切线由 SurfaceOrientation 生成）\n",
            kSphereSegments, kSphereRings, sphere.verts.size(), sphere.indices.size() / 3);

    c.sphereVb = VertexBuffer::Builder()
            .vertexCount(static_cast<uint32_t>(sphere.verts.size()))
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,  0, sizeof(SphereVertex))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(SphereVertex))
            .attribute(VertexAttribute::UV0,      0, VertexBuffer::AttributeType::FLOAT2, 20, sizeof(SphereVertex))
            .normalized(VertexAttribute::TANGENTS)
            .build(*engine);
    // ★ BufferDescriptor 的语义是"这块数据交给你了，用完了调这个回调"：传进去的
    //   指针必须在 GPU 真正上传完之后才能释放。上面两个 vector 是**函数局部的**，
    //   所以必须把数据拷进 new[] 出来的一份、把 delete[] 交给回调 —— 直接传
    //   vector.data() 配 nullptr 回调 = 回调永不执行 + 指针悬空（主程序里那些
    //   static const 数组能传 nullptr 正是因为它们活到进程结束）。
    {
        auto* vdata = new SphereVertex[sphere.verts.size()];
        std::memcpy(vdata, sphere.verts.data(), sphere.verts.size() * sizeof(SphereVertex));
        c.sphereVb->setBufferAt(*engine, 0,
                VertexBuffer::BufferDescriptor(vdata,
                        sphere.verts.size() * sizeof(SphereVertex),
                        [](void* buffer, size_t, void*) {
                            delete[] static_cast<SphereVertex*>(buffer);
                        }));
    }

    c.sphereIb = IndexBuffer::Builder()
            .indexCount(static_cast<uint32_t>(sphere.indices.size()))
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);
    {
        auto* idata = new uint16_t[sphere.indices.size()];
        std::memcpy(idata, sphere.indices.data(), sphere.indices.size() * sizeof(uint16_t));
        c.sphereIb->setBuffer(*engine,
                IndexBuffer::BufferDescriptor(idata,
                        sphere.indices.size() * sizeof(uint16_t),
                        [](void* buffer, size_t, void*) {
                            delete[] static_cast<uint16_t*>(buffer);
                        }));
    }

    TransformManager& tcm = engine->getTransformManager();

    const Aabb localBox = Aabb{ float3{ -kChartRadius }, float3{ kChartRadius } };
    for (int row = 0; row < kChartRows; ++row) {
        for (int col = 0; col < kChartCols; ++col) {
            const float x = (static_cast<float>(col) - (kChartCols - 1) * 0.5f) * kChartSpacing;
            const float y = (static_cast<float>(row) - (kChartRows - 1) * 0.5f) * kChartSpacing;

            MaterialInstance* mi = c.materialChart->createInstance();
            if (mi == nullptr) {
                std::fprintf(stderr, "[fatal] 材质实例用完了（球阵第 %d 行第 %d 列）\n", row, col);
                return false;
            }
            c.instances.push_back(mi);
            c.chartMetallic.push_back(chartMetallicOf(row));
            c.chartRoughness.push_back(chartRoughnessOf(col));

            const Entity e = EntityManager::get().create();
            RenderableManager::Builder(1)
                    .boundingBox({ localBox.min, localBox.max })
                    .material(0, mi)
                    .geometry(0, RenderableManager::PrimitiveType::TRIANGLES,
                            c.sphereVb, c.sphereIb, 0, c.sphereIndexCount)
                    .castShadows(true)
                    .receiveShadows(true)
                    .build(*engine, e);
            tcm.create(e);
            tcm.setTransform(tcm.getInstance(e), mat4f::translation(float3{ x, y, 0.0f }));

            c.chartEntities.push_back(e);
        }
    }
    c.chartCount = c.instances.size();
    scene->addEntities(c.chartEntities.data(), c.chartEntities.size());

    const float halfSpan = (kChartCols - 1) * 0.5f * kChartSpacing + kChartRadius;
    const float halfSpanY = (kChartRows - 1) * 0.5f * kChartSpacing + kChartRadius;
    std::printf("  [chart]  %d x %d 个球，半径 %.2f，间距 %.2f（金属度 %.2f~%.2f，粗糙度 %.2f~%.2f）\n",
            kChartCols, kChartRows, kChartRadius, kChartSpacing,
            chartMetallicOf(0), chartMetallicOf(kChartRows - 1),
            chartRoughnessOf(0), chartRoughnessOf(kChartCols - 1));
    std::printf("  [chart]  占位 x +-%.2f  y +-%.2f\n", halfSpan, halfSpanY);
    return true;
}

// 所有材质参数都从这里下发（面板改了就整批重发一遍，不做增量）
void applyMaterial(PbrContent& c, const ui::PbrControls& ctl) {
    const float3 chartColor{ ctl.baseColor[0], ctl.baseColor[1], ctl.baseColor[2] };
    const float3 sheenColor{ ctl.sheenColor[0], ctl.sheenColor[1], ctl.sheenColor[2] };
    const auto to01 = [](bool b) { return b ? 1.0f : 0.0f; };

    for (size_t i = 0; i < c.instances.size(); ++i) {
        MaterialInstance* mi = c.instances[i];
        const bool isChart = i < c.chartCount;

        // ---- 表面 ----
        // 底色两边都用面板那个：球阵永远用它，头盔在关掉基础色贴图之后也用它
        // （这样"逐层关掉"能一路退化成同一个基准球色，对照看得清）。
        mi->setParameter("baseColor", chartColor);
        mi->setParameter("roughness", isChart ? c.chartRoughness[i] : ctl.roughness);
        mi->setParameter("metallic",  isChart ? c.chartMetallic[i]  : ctl.metallic);
        mi->setParameter("reflectance", ctl.reflectance);

        // ---- 逐层开关（球阵永远关掉贴图：球面上的头盔贴图没意义）----
        mi->setParameter("colorMapOn",    isChart ? 0.0f : to01(ctl.colorMapOn));
        mi->setParameter("normalMapOn",   isChart ? 0.0f : to01(ctl.normalMapOn));
        mi->setParameter("roughnessMapOn", isChart ? 0.0f : to01(ctl.roughnessMapOn));
        mi->setParameter("metallicMapOn", isChart ? 0.0f : to01(ctl.metallicMapOn));
        mi->setParameter("aoMapOn",       isChart ? 0.0f : to01(ctl.aoMapOn));
        mi->setParameter("emissiveMapOn", isChart ? 0.0f : to01(ctl.emissiveMapOn));
        mi->setParameter("heightMapOn",   isChart ? 0.0f : to01(ctl.heightMapOn));
        mi->setParameter("heightScale",   ctl.heightScale);

        // ---- 附加层（球阵 + 头盔一起动：这样才能在球上"放大"看清这些层）----
        mi->setParameter("clearCoat",          ctl.clearCoat);
        mi->setParameter("clearCoatRoughness", ctl.clearCoatRoughness);
        mi->setParameter("anisotropy",         ctl.anisotropy);
        mi->setParameter("sheenColor",         sheenColor);
        mi->setParameter("sheenRoughness",     ctl.sheenRoughness);
        mi->setParameter("emissive",           float3{ 0.0f, 0.0f, 0.0f });

        // ---- 贴图（不变量，但一起设免得漏）----
        mi->setParameter("colorMap",    c.colorMap,    TextureSampler{});
        mi->setParameter("normalMap",   c.normalMap,   TextureSampler{});
        mi->setParameter("mrMap",       c.mrMap,       TextureSampler{});
        mi->setParameter("aoMap",       c.aoMap,       TextureSampler{});
        mi->setParameter("heightTex",   c.heightMap,   TextureSampler{});
        mi->setParameter("emissiveMap", c.emissiveMap, TextureSampler{});
    }
}

// ---------------------------------------------------------------------------
// 只框"看得见的东西"：球阵 + 头盔。
//
// 地面**故意不算**：它比内容大 6 倍，算进去相机会被推到很远、主体变一小点。
// 两个都关掉了就返回 false，调用方保持原样。
// ---------------------------------------------------------------------------
bool computeVisibleBounds(const PbrContent& c, const ui::PbrControls& ctl, Aabb* out) {
    const auto min3 = [](float3 a, float3 b) {
        return float3{ std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) };
    };
    const auto max3 = [](float3 a, float3 b) {
        return float3{ std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) };
    };

    bool any = false;
    Aabb b{};
    const auto include = [&](const Aabb& x) {
        if (!any) {
            b   = x;
            any = true;
        } else {
            b.min = min3(b.min, x.min);
            b.max = max3(b.max, x.max);
        }
    };

    if (ctl.showChart) {
        include(Aabb{ float3{ -kChartHalfSpanX, -kChartHalfSpanY, -kChartRadius },
                      float3{  kChartHalfSpanX,  kChartHalfSpanY,  kChartRadius } });
    }
    if (ctl.showHelmet && c.helmetReady) {
        include(c.helmetBounds);
    }
    if (any) {
        *out = b;
    }
    return any;
}

bool createContent(Engine* engine, Scene* scene, const ui::PbrControls& ctl, PbrContent& c) {
    // ---- 材质（同一份 .filamat 建两个 Material 对象）----
    const std::vector<uint8_t> matData = readFile("materials/pbrFull.filamat");
    if (matData.empty()) {
        std::fprintf(stderr, "[fatal] 读不到 materials/pbrFull.filamat\n");
        std::fprintf(stderr, "        先跑一次 cmake --build build --config release 让它生成\n");
        return false;
    }
    c.materialChart = Material::Builder()
            .package(matData.data(), matData.size())
            .build(*engine);
    c.materialHelmet = Material::Builder()
            .package(matData.data(), matData.size())
            .build(*engine);
    if (c.materialChart == nullptr || c.materialHelmet == nullptr) {
        std::fprintf(stderr, "[fatal] PbrFull 材质构建失败\n");
        return false;
    }

    // ---- 贴图 ----
    const char* kTexDir = "assets/textures/helmet/";
    c.colorMap    = loadTexture(engine, (std::string(kTexDir) + "helmet_color.jpg").c_str(),    true);
    c.normalMap   = loadTexture(engine, (std::string(kTexDir) + "helmet_normal.jpg").c_str(),   false);
    c.mrMap       = loadTexture(engine, (std::string(kTexDir) + "helmet_mr.jpg").c_str(),       false);
    c.aoMap       = loadTexture(engine, (std::string(kTexDir) + "helmet_ao.jpg").c_str(),       false);
    c.heightMap   = loadTexture(engine, (std::string(kTexDir) + "helmet_height.png").c_str(),   false);
    c.emissiveMap = loadTexture(engine, (std::string(kTexDir) + "helmet_emissive.jpg").c_str(), true);
    if (c.colorMap == nullptr || c.normalMap == nullptr || c.mrMap == nullptr ||
        c.aoMap == nullptr || c.heightMap == nullptr || c.emissiveMap == nullptr) {
        std::fprintf(stderr, "[fatal] 有贴图没读进来（见上面的警告）\n");
        return false;
    }

    // ---- 球阵 ----
    if (!buildChart(engine, scene, c)) {
        return false;
    }

    // ---- 头盔 ----
    loadHelmet(engine, scene, kHelmetPath, c);

    // ---- 包围盒 / 地面 ----
    Aabb bounds{};
    if (!computeVisibleBounds(c, ctl, &bounds)) {
        // 两个都关掉（--no-chart --no-helmet）：那就照球阵框，画面里至少还有地面
        bounds = Aabb{ float3{ -kChartHalfSpanX, -kChartHalfSpanY, -kChartRadius },
                       float3{  kChartHalfSpanX,  kChartHalfSpanY,  kChartRadius } };
    }
    c.bounds = bounds;
    c.radius = length(c.bounds.extent());
    if (!(c.radius > 0.0f)) {
        c.radius = 1.0f;
    }

    if (!createGround(engine, scene, c.ground)) {
        std::fprintf(stderr, "[warn] 地面没建起来，继续\n");
    } else {
        placeGround(engine, c.ground,
                float3{ c.bounds.center().x, 0.0f, c.bounds.center().z },
                kFloorY, c.radius);
    }

    applyMaterial(c, ctl);
    c.ready = true;
    return true;
}

void destroyContent(Engine* engine, Scene* scene, PbrContent& c) {
    // 头盔：先从场景里摘掉，再交给 AssetLoader 销毁
    if (c.helmetReady) {
        if (scene && c.asset) {
            scene->removeEntities(c.asset->getEntities(), c.asset->getEntityCount());
        }
        if (c.assetLoader && c.asset) {
            c.assetLoader->destroyAsset(c.asset);
        }
        c.asset = nullptr;
    }
    if (c.materials) {
        c.materials->destroyMaterials();     // ★ 必须显式调用
    }
    delete c.materials;      c.materials      = nullptr;
    delete c.resourceLoader; c.resourceLoader = nullptr;
    delete c.stbDecoder;     c.stbDecoder     = nullptr;
    delete c.ktxDecoder;     c.ktxDecoder     = nullptr;
    if (c.assetLoader) {
        gltfio::AssetLoader::destroy(&c.assetLoader);
    }

    if (scene) {
        for (Entity e : c.chartEntities) {
            scene->remove(e);
        }
    }
    for (MaterialInstance* mi : c.instances) {
        engine->destroy(mi);
    }
    c.instances.clear();
    for (Entity e : c.chartEntities) {
        engine->destroy(e);
    }
    c.chartEntities.clear();

    destroyGround(engine, scene, c.ground);

    engine->destroy(c.sphereVb);
    engine->destroy(c.sphereIb);
    engine->destroy(c.colorMap);
    engine->destroy(c.normalMap);
    engine->destroy(c.mrMap);
    engine->destroy(c.aoMap);
    engine->destroy(c.heightMap);
    engine->destroy(c.emissiveMap);
    engine->destroy(c.materialChart);
    engine->destroy(c.materialHelmet);
    c = PbrContent{};
}

// ---------------------------------------------------------------------------
// SSAO 选项：半径按包围盒比例 + 官方 sample 那套质量设置
//
// 为什么必须按尺度缩放：Filament 出厂 radius = 0.3 **米**、bias = 0.0005 米
// （Options.h:451,459），是给"1 米量级场景"调的。主程序加载的模型动辄几十到
// 几百单位（Echidna 高 182），0.3 在那个尺度下等于"AO 基本没生效"，屏幕空间
// 噪声却全留着 —— 看起来就是"皮肤上一层灰"。官方 sample_full_pbr.cpp:164 对
// 一只 2.5 单位的猴子用的是 radius = 0.01（≈对角线 0.4%）、bilateralThreshold
// = radius/2、quality = ULTRA、upsampling = HIGH。这里照那个比例来。
//
// 返回值是真正生效的半径（面板要显示）。
// ---------------------------------------------------------------------------
float applyAoOptions(View* view, const ui::PbrControls& ctl, float sceneRadius) {
    View::AmbientOcclusionOptions ao;
    ao.enabled = ctl.ssao;
    if (!ctl.ssao) {
        view->setAmbientOcclusionOptions(ao);
        return 0.0f;
    }

    const float diagonal = sceneRadius * 2.0f;
    const float radius = ctl.aoAutoRadius
            ? std::clamp(diagonal * kAoRadiusFactor, 0.002f, 10.0f)
            : std::clamp(ctl.aoRadius, 0.002f, 10.0f);

    ao.aoType = (ctl.aoType == 1) ? AmbientOcclusionOptions::AmbientOcclusionType::GTAO
                                  : AmbientOcclusionOptions::AmbientOcclusionType::SAO;
    ao.radius              = radius;
    ao.bias                = radius * 0.05f;    // 官方那份是同比例（0.0005 / 0.01）
    ao.bilateralThreshold  = radius * 0.5f;
    ao.quality             = View::QualityLevel::HIGH;
    ao.lowPassFilter       = View::QualityLevel::HIGH;
    ao.upsampling          = View::QualityLevel::HIGH;
    ao.bentNormals         = ctl.aoBentNormals; // 材质里是 specularAmbientOcclusion : bentNormals
    view->setAmbientOcclusionOptions(ao);
    return radius;
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);   // 源码是 UTF-8，控制台默认 GBK

    // ------------------------------------------------------------------
    // 参数
    // ------------------------------------------------------------------
    Screenshot  shot;
    int         framesLimit = 0;
    bool        wantHidden  = false;
    bool        wantShow    = false;
    int         wantUi      = -1;      // -1 = 自动（--shot 时关），0 / 1 = 强制
    const char* iblPrefix   = "assets/ibl/lightroom_14b/lightroom_14b";
    bool        noMaps      = false;   // 关掉头盔所有贴图层（只看参数）
    bool        noPom       = false;   // 只关视差
    bool        coated      = false;   // 清漆拉满（看第二层高光）
    bool        aniso       = false;   // 各向异性拉满（看拉丝高光）
    bool        noChart     = false;
    bool        noHelmet    = false;
    bool        noGround    = false;
    bool        noSsao      = false;
    bool        ctlAoTao    = false;  // --gtao
    bool        noBent      = false;  // --no-bent
    float       pomScale    = 0.0f;    // --pom <0..0.12>
    bool        havePom     = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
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
            wantUi = 1;
        } else if (std::strcmp(argv[i], "--no-ui") == 0) {
            wantUi = 0;
        } else if (std::strcmp(argv[i], "--no-maps") == 0) {
            noMaps = true;
        } else if (std::strcmp(argv[i], "--no-pom") == 0) {
            noPom = true;
        } else if (std::strcmp(argv[i], "--coated") == 0) {
            coated = true;
        } else if (std::strcmp(argv[i], "--aniso") == 0) {
            aniso = true;
        } else if (std::strcmp(argv[i], "--no-chart") == 0) {
            noChart = true;
        } else if (std::strcmp(argv[i], "--no-helmet") == 0) {
            noHelmet = true;
        } else if (std::strcmp(argv[i], "--no-ground") == 0) {
            noGround = true;
        } else if (std::strcmp(argv[i], "--no-ssao") == 0) {
            noSsao = true;
        } else if (std::strcmp(argv[i], "--gtao") == 0) {
            ctlAoTao = true;
        } else if (std::strcmp(argv[i], "--no-bent") == 0) {
            noBent = true;
        } else if (std::strcmp(argv[i], "--pom") == 0 && i + 1 < argc) {
            pomScale   = static_cast<float>(std::atof(argv[++i]));
            havePom    = true;
        } else if (std::strcmp(argv[i], "--ibl") == 0 && i + 1 < argc) {
            iblPrefix = argv[++i];
        } else if (argv[i][0] != '-') {
            std::fprintf(stderr, "[warn] 这个 exe 不接受位置参数（%s），忽略\n", argv[i]);
        }
    }

    // --shot 默认不显示窗口（驱动照样出帧）；--show 强制显示
    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);

    ui::PbrControls ctl;
    ctl.showPanel = (wantUi >= 0) ? (wantUi != 0) : (shot.path == nullptr);
    ctl.showChart  = !noChart;
    ctl.showHelmet = !noHelmet;
    ctl.showGround = !noGround;
    // 视差默认开、但深度调得很浅：DamagedHelmet 没自带高度图，这张是从 albedo
    // 亮度推的（assets/textures/helmet/helmet_height.png），推深了会把缝隙糊掉
    // —— 0.035 以上肉眼可见拉花，所以出厂取 0.012（面板上可以拉满对照）。
    ctl.heightScale = 0.012f;

    if (noMaps) {
        ctl.colorMapOn = ctl.normalMapOn = ctl.roughnessMapOn = false;
        ctl.metallicMapOn = ctl.aoMapOn = ctl.emissiveMapOn = ctl.heightMapOn = false;
    }
    if (noPom) {
        ctl.heightMapOn = false;
    }
    if (noSsao) {
        ctl.ssao = false;
    }
    if (ctlAoTao) {
        ctl.aoType = 1;
    }
    if (noBent) {
        ctl.aoBentNormals = false;
    }
    if (havePom) {
        ctl.heightScale = pomScale;
        ctl.heightMapOn = pomScale > 0.0f;
    }
    if (coated) {
        ctl.clearCoat = 1.0f;
    }
    if (aniso) {
        ctl.anisotropy = 1.0f;
    }
    ctl.dirty = true;

    HWND hwnd = createWindow(GetModuleHandleW(nullptr), L"ModelViewer-PBR - 全量 PBR 沙盒");
    if (!hwnd) {
        std::fprintf(stderr, "[fatal] 创建窗口失败\n");
        return 1;
    }

    ensureAssetRoot();

    Engine* engine = Engine::create(Engine::Backend::OPENGL);
    if (!engine) {
        std::fprintf(stderr, "[fatal] Engine::create 失败\n");
        DestroyWindow(hwnd);
        return 1;
    }

    // 建 swapchain 之前把客户区尺寸重新读一遍（swapchain 自己去问窗口）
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

    // 后处理（ACES tone mapping）+ 抗锯齿 + 阴影，一套照主程序
    view->setPostProcessingEnabled(true);
    view->setAntiAliasing(View::AntiAliasing::FXAA);
    View::MultiSampleAntiAliasingOptions msaa;
    msaa.enabled     = true;
    msaa.sampleCount = 4;
    view->setMultiSampleAntiAliasingOptions(msaa);
    view->setDithering(View::Dithering::TEMPORAL);
    view->setShadowingEnabled(true);
    view->setShadowType(View::ShadowType::PCF);

    std::printf("\n========================================================\n");
    std::printf(" ModelViewer-PBR -- 全量 PBR 沙盒\n");
    std::printf("========================================================\n");
    std::printf(" 窗口 + Engine                             [OK]\n");

    // ------------------------------------------------------------------
    // 环境光 + 天空盒 + 太阳
    // ------------------------------------------------------------------
    Environment env;
    const bool envOk = loadEnvironment(engine, iblPrefix, env);
    Skybox* fallbackSkybox = nullptr;
    if (envOk) {
        scene->setIndirectLight(env.indirectLight);
        scene->setSkybox(env.skybox);
    } else {
        fallbackSkybox = Skybox::Builder().color({ 0.1f, 0.125f, 0.25f, 1.0f }).build(*engine);
        scene->setSkybox(fallbackSkybox);
    }
    std::printf(" IBL 环境光 + 天空盒                        [%s]\n", envOk ? "OK" : "FAIL");

    Entity sunEntity = EntityManager::get().create();
    LightManager::Builder(LightManager::Type::SUN)
            .color({ 1.0f, 0.98f, 0.92f })
            .intensity(100000.0f)                  // SUN 的单位是 lux
            .direction({ 0.6f, -1.0f, -0.8f })
            .castShadows(true)
            .build(*engine, sunEntity);
    scene->addEntity(sunEntity);

    // ------------------------------------------------------------------
    // 内容
    // ------------------------------------------------------------------
    std::printf("--------------------------------------------------------\n");
    PbrContent content;
    const bool contentOk = createContent(engine, scene, ctl, content);
    if (!contentOk) {
        std::fprintf(stderr, "[fatal] 内容创建失败，退出\n");
        return 1;
    }
    std::printf("--------------------------------------------------------\n");
    std::printf(" [stats]    实体 %zu   可绘制 %zu\n",
            scene->getEntityCount(), scene->getRenderableCount());
    std::printf(" [bounds]   min=(%.2f %.2f %.2f)  max=(%.2f %.2f %.2f)  半径 %.2f\n",
            content.bounds.min.x, content.bounds.min.y, content.bounds.min.z,
            content.bounds.max.x, content.bounds.max.y, content.bounds.max.z,
            content.radius);

    // ------------------------------------------------------------------
    // UI（ImGui + filagui；材质 uiBlit.filamat 读不到就静默跳过）
    // ------------------------------------------------------------------
    ui::UiLayer uiLayer;
    const bool uiOk = uiLayer.create(engine, hwnd);
    if (uiOk) {
        gUi    = &uiLayer;
        gUiCtl = &ctl;
        uiLayer.setDisplaySize(gWidth, gHeight);
    } else {
        ctl.showPanel = false;
    }

    // ------------------------------------------------------------------
    // 相机
    // ------------------------------------------------------------------
    float aspect  = static_cast<float>(gWidth) / static_cast<float>(gHeight);
    const CameraFit fit = fitCamera(content.bounds, aspect, kFovDegrees);
    const float3 camHomeEye    = fit.eye;
    const float3 camHomeTarget = fit.target;
    const float  camDistance   = length(camHomeEye - camHomeTarget);

    gManipulator = buildManipulator(camHomeEye, camHomeTarget, camDistance * 0.08f, kFovDegrees);
    gHomeBookmark = gManipulator->getCurrentBookmark();

    std::printf(" [相机]     eye=(%.2f %.2f %.2f) target=(%.2f %.2f %.2f) 距离=%.2f\n",
            camHomeEye.x, camHomeEye.y, camHomeEye.z,
            camHomeTarget.x, camHomeTarget.y, camHomeTarget.z, camDistance);
    std::printf(" [面板]     %s\n", uiOk ? "已打开（F1 隐藏）" : "不可用");
    std::printf(" [用法]     modelviewer_pbr.exe [--shot out.bmp] [--frames N] [--size WxH]\n");
    std::printf("                               [--show|--hidden] [--ui|--no-ui]\n");
    std::printf("                               [--no-maps] [--no-pom] [--pom <深度>] [--coated] [--aniso]\n");
    std::printf("                               [--no-ssao] [--gtao] [--no-bent]\n");
    std::printf("                               [--no-chart] [--no-helmet] [--no-ground] [--ibl <前缀>]\n");
    std::printf(" [鼠标]     左键旋转   右键平移   滚轮推拉   R 复位   F1 面板   ESC 退出\n");
    std::printf("========================================================\n\n");
    std::fflush(stdout);

    // ------------------------------------------------------------------
    // 帧循环
    // ------------------------------------------------------------------
    MSG msg = {};
    uint64_t frameCount = 0;
    double   lastFrameMs = nowMs();
    double   hiddenShotWaitStartMs = -1.0;
    double   startMs = nowMs();
    float    frameMsSmooth = 0.0f;
    int      uiWidth = gWidth;
    int      uiHeight = gHeight;
    bool     lastShowChart  = ctl.showChart;
    bool     lastShowHelmet = ctl.showHelmet;

    while (gRunning) {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!gRunning) {
            break;
        }

        const uint32_t w = static_cast<uint32_t>(gWidth);
        const uint32_t h = static_cast<uint32_t>(gHeight);
        const float frameAspect = static_cast<float>(w) / static_cast<float>(h);
        view->setViewport({ 0, 0, w, h });

        // ---- 面板改了值：整批重下发（材质 / 光照 / 画质）----
        if (ctl.dirty) {
            ctl.dirty = false;
            applyMaterial(content, ctl);

            // 显示 / 隐藏三块内容
            for (Entity e : content.chartEntities) {
                if (ctl.showChart) {
                    scene->addEntity(e);
                } else {
                    scene->remove(e);
                }
            }
            if (content.asset != nullptr) {
                if (ctl.showHelmet) {
                    scene->addEntities(content.asset->getEntities(),
                            content.asset->getEntityCount());
                } else {
                    scene->removeEntities(content.asset->getEntities(),
                            content.asset->getEntityCount());
                }
            }
            if (content.ground.ready) {
                if (ctl.showGround) {
                    scene->addEntity(content.ground.entity);
                } else {
                    scene->remove(content.ground.entity);
                }
            }

            // 可见集合变了：包围盒 / 地面 / 取景跟着变
            if (ctl.showChart != lastShowChart || ctl.showHelmet != lastShowHelmet) {
                lastShowChart  = ctl.showChart;
                lastShowHelmet = ctl.showHelmet;
                Aabb newBounds{};
                if (computeVisibleBounds(content, ctl, &newBounds)) {
                    content.bounds = newBounds;
                    content.radius = std::max(length(newBounds.extent()), 1.0e-3f);
                    if (content.ground.ready) {
                        placeGround(engine, content.ground,
                                float3{ newBounds.center().x, 0.0f, newBounds.center().z },
                                kFloorY, content.radius);
                    }
                    refitCamera(newBounds, frameAspect);
                }
            }

            // 环境光 / 天空盒 / 阴影 / 太阳强度
            scene->setIndirectLight(ctl.ibl ? env.indirectLight : nullptr);
            if (envOk) {
                scene->setSkybox(ctl.skybox ? env.skybox : nullptr);
            } else {
                scene->setSkybox(ctl.skybox ? fallbackSkybox : nullptr);
            }
            if (env.indirectLight) {
                env.indirectLight->setIntensity(ctl.ibl ? ctl.iblIntensity : 0.0f);
            }
            LightManager& lm = engine->getLightManager();
            lm.setIntensity(lm.getInstance(sunEntity), ctl.sunIntensity);
            view->setShadowingEnabled(ctl.shadows);

            view->setPostProcessingEnabled(ctl.postProcessing);
            view->setAntiAliasing(ctl.aaMode == 1 ? View::AntiAliasing::FXAA
                                                  : View::AntiAliasing::NONE);
            View::MultiSampleAntiAliasingOptions msaaOptions;
            msaaOptions.enabled     = ctl.msaa;
            msaaOptions.sampleCount = 4;
            view->setMultiSampleAntiAliasingOptions(msaaOptions);

            ctl.info.aoRadiusUsed = applyAoOptions(view, ctl, content.radius);
            ctl.info.aoBiasUsed   = ctl.info.aoRadiusUsed * 0.05f;
        }

        // ---- 相机 ----
        float3 camEye, camTarget, camUp;
        gManipulator->getLookAt(&camEye, &camTarget, &camUp);

        const double nowFrameMs = nowMs();
        const float dt = static_cast<float>((nowFrameMs - lastFrameMs) * 0.001);
        lastFrameMs = nowFrameMs;

        const float centerDist = length(camEye - camHomeTarget);
        const float camNear = std::max((centerDist - content.radius) * 0.1f,
                                       content.radius * 0.001f);
        const float camFar  = centerDist + content.radius * 4.0f;
        camera->setProjection(kFovDegrees, frameAspect, camNear, camFar);
        camera->lookAt(camEye, camTarget, camUp);

        // ---- 面板信息 ----
        {
            static double lastInfoMs = 0.0;
            const double infoMs = nowMs();
            if (infoMs - lastInfoMs > 200.0) {
                lastInfoMs = infoMs;
                frameMsSmooth = (frameMsSmooth <= 0.0f)
                        ? static_cast<float>(dt) * 1000.0f
                        : frameMsSmooth * 0.8f + static_cast<float>(dt) * 1000.0f * 0.2f;
                ui::PbrControls::Info& info = ctl.info;
                info.frameMs   = frameMsSmooth;
                info.fps       = frameMsSmooth > 0.0f ? 1000.0f / frameMsSmooth : 0.0f;
                info.width     = gWidth;
                info.height    = gHeight;
                info.frameIndex = frameCount;
                info.entities  = scene->getEntityCount();
                info.renderables = scene->getRenderableCount();
                info.visibleRenderables = view->getVisibleRenderableCount();
                info.boundsMin[0] = content.bounds.min.x;
                info.boundsMin[1] = content.bounds.min.y;
                info.boundsMin[2] = content.bounds.min.z;
                info.boundsMax[0] = content.bounds.max.x;
                info.boundsMax[1] = content.bounds.max.y;
                info.boundsMax[2] = content.bounds.max.z;
                info.radius = content.radius;
            }
        }

        // 面板：和 main.cpp 一样，必须在 beginFrame **之前** 跑完。
        // ImGui 1.92 的字体图集是懒烘的：首次画面板时会新建贴图 + setImage，
        // 而 Filament 的贴图上传是在 beginFrame 提交的。放进 beginFrame 里提交不上，
        // 结果是面板里的中文字模全变成灰块（ASCII 却正常，特别容易误判成缺字）。
        if (uiOk && ctl.showPanel) {
            if (uiWidth != gWidth || uiHeight != gHeight) {
                uiWidth  = gWidth;
                uiHeight = gHeight;
                uiLayer.setDisplaySize(gWidth, gHeight);
            }
            uiLayer.render(dt, [&ctl]() { ui::drawPbrPanel(ctl); });
        }

        if (renderer->beginFrame(swapChain)) {
            renderer->render(view);

            if (uiOk && ctl.showPanel) {
                renderer->render(uiLayer.view());
            }

            // 截图：beginFrame 之后、endFrame 之前读回
            if (shot.pending && shot.path) {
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
            // 这一帧被跳过：让出 CPU。隐藏窗口 + --shot 时再加一道保险。
            if (shot.path && gWindowHidden) {
                if (hiddenShotWaitStartMs < 0.0) {
                    hiddenShotWaitStartMs = nowMs();
                } else if (nowMs() - hiddenShotWaitStartMs > 10000.0) {
                    std::fprintf(stderr,
                            "[shot] 隐藏窗口 10 秒没出帧（驱动不出帧），改成显示窗口重试\n");
                    std::fflush(stderr);
                    ShowWindow(hwnd, SW_SHOW);
                    gWindowHidden = false;
                    hiddenShotWaitStartMs = -1.0;
                }
            }
            Sleep(1);
            continue;
        }

        ++frameCount;

        if (framesLimit > 0 && frameCount >= framesLimit) {
            gRunning = false;
        }

        // 截图落盘后立刻退出（Filament 清理里那句 FENCE_WAIT 会卡 8~11 秒）
        if (shot.path && shot.finished) {
            const double avg = 1000.0 * static_cast<double>(frameCount) /
                    std::max(1.0, nowMs() - startMs);
            std::printf("[shot] 完成，%llu 帧，平均 %.1f ms/帧，直接退出（跳过清理）\n",
                    static_cast<unsigned long long>(frameCount), avg);
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ------------------------------------------------------------------
    // 清理（顺序：内容 -> UI -> 环境光 -> 相机 -> View/Renderer/SwapChain
    //       -> 窗口 -> Scene -> Engine）
    // ------------------------------------------------------------------
    Stopwatch sw;
    ShowWindow(hwnd, SW_HIDE);

    gUi    = nullptr;   // 先断开 WndProc 的入口
    gUiCtl = nullptr;
    if (uiOk) {
        uiLayer.destroy(engine);
    }

    destroyContent(engine, scene, content);
    destroyEnvironment(engine, env);
    if (fallbackSkybox) {
        engine->destroy(fallbackSkybox);
    }
    engine->destroy(sunEntity);
    delete gManipulator;
    gManipulator = nullptr;
    engine->destroyCameraComponent(cameraEntity);
    EntityManager::get().destroy(cameraEntity);
    engine->destroy(view);
    engine->destroy(renderer);
    engine->destroy(swapChain);
    DestroyWindow(hwnd);
    engine->destroy(scene);
    Engine::destroy(&engine);

    std::printf("[shutdown] 清理耗时 %.0f ms\n", sw.ms());
    std::fflush(stdout);
    return 0;
}
