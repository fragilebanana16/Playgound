// ============================================================================
//  ModelViewer-Anim —— 最小"模型动画"查看器（第二个 exe）
//
//  只有一件事：加载一个**带动画**的 glb，循环播放它的动画。
//  和 modelviewer.exe 完全独立（各编各的 exe，共用 third_party），
//  所以这个文件里怎么折腾都不会影响那个已经验证过的东西。
//
//  和 src/main.cpp 相比**故意不要**的部分（这是"最小"的全部含义）：
//      控制面板 / ImGui / filagui、材质 / .filamat、地面网格、太阳阴影接收板、
//      拖放加载、F5 重载、相机阻尼（惯性平滑）、三角形调试靶子、SSAO / Bloom、
//      控制台参数一大堆开关
//  留下的部分：
//      裸 Win32 窗口 + WGL、Engine / Scene / View / Renderer / Camera、
//      IBL + 天空盒 + 太阳、camutils 轨道相机（左键转 / 右键平移 / 滚轮推拉 / R 复位）、
//      gltfio 加载 + Animator 播放、（--shot 截图，用来做无头回归验证）
//
//  动画这块照官方 libs/viewer/src/ViewerGui.cpp:573-609 的 applyAnimation() 抄：
//      Animator& animator = *instance->getAnimator();
//      animator.applyAnimation(index, seconds);
//      animator.updateBoneMatrices();          // 蒙皮必须每帧刷
//  索引约定也照抄官方：index == animationCount 表示"全部动画一起播"。
//  官方那份**不循环**（时间轴由面板滑块给），我们这里自己按 duration 取模做循环。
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
#include <filament/IndirectLight.h>
#include <filament/LightManager.h>
#include <filament/RenderableManager.h>
#include <filament/Renderer.h>
#include <filament/Scene.h>
#include <filament/Skybox.h>
#include <filament/SwapChain.h>
#include <filament/Texture.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <gltfio/Animator.h>
#include <gltfio/AssetLoader.h>
#include <gltfio/FilamentAsset.h>
#include <gltfio/FilamentInstance.h>
#include <gltfio/MaterialProvider.h>
#include <gltfio/ResourceLoader.h>
#include <gltfio/TextureProvider.h>
#include <gltfio/materials/uberarchive.h>

#include <image/Ktx1Bundle.h>
#include <ktxreader/Ktx1Reader.h>

#include <math/vec3.h>
#include <utils/EntityManager.h>

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

constexpr float kPi = 3.14159265358979f;

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
bool  gRunning      = true;
int   gWidth        = 1280;
int   gHeight       = 720;
bool  gWindowHidden = false;

camutils::Manipulator<float>* gManipulator = nullptr;
bool gDragging = false;                       // 是否正在拖拽（决定 WM_MOUSEMOVE 要不要喂相机）
camutils::Bookmark<float> gHomeBookmark{};    // 刚加载完的取景，R 键复位用

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SIZE: {
        // 客户区尺寸变化要同步给相机（投影用的是 gWidth/gHeight，每帧现算）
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
        } else if (wParam == 'R' && gManipulator) {
            // 视角复位：回到刚加载完那个按包围盒算出来的取景
            gManipulator->jumpToBookmark(gHomeBookmark);
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;      // 真正的 DestroyWindow 留到清理那一步
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // ---- 鼠标 → camutils::Manipulator（键位和官方 FilamentApp2.cpp:1086-1108 一致）----
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (gManipulator) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg == WM_RBUTTONDOWN);
            gDragging = true;
            // 捕获鼠标：拖到窗口外面也能继续拖，直到松开按键。
            // ★ 这一句会让 Windows 紧接着给本窗口**自己**发一条 WM_CAPTURECHANGED
            //   （按下鼠标时那份隐式捕获被释放又重新获取），见下面那条 case ——
            //   那里专门把它认出来放行。不认的话拖拽会在按下的瞬间被自己收尾，
            //   现象是"鼠标拖拽完全没反应"（这个坑在 main.cpp 里踩过，见 README §10）。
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
        // lParam == hwnd 是"自己发的通知"（见 WM_LBUTTONDOWN 里的 SetCapture），放行；
        // 只有真的被别的窗口抢走捕获时才收尾，否则会一直卡在"拖拽中"。
        if (reinterpret_cast<HWND>(lParam) == hwnd) {
            return 0;
        }
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
        }
        return 0;

    case WM_MOUSEWHEEL:
        if (gManipulator) {
            // 往前滚是 +120；Manipulator 的约定是"负数 = 拉近"，所以取反
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);
        }
        return 0;

    case WM_CONTEXTMENU:
        return 0;   // 右键是用来平移的，别弹上下文菜单
    }
    // ★ 必须是 W 版（窗口类用 RegisterClassExW 注册的，而 UNICODE 没定义，
    //   裸写 DefWindowProc 会展开成 A 版，窗口标题会只剩第一个字符）。
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    // 类名和 modelviewer 那个错开，两个 exe 同时跑也不会互相干扰
    wc.lpszClassName = L"ModelViewerAnimWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExW(0, L"ModelViewerAnimWndClass", title,
            WS_OVERLAPPEDWINDOW | (gWindowHidden ? 0 : WS_VISIBLE),
            CW_USEDEFAULT, CW_USEDEFAULT,
            r.right - r.left, r.bottom - r.top,
            nullptr, nullptr, hInstance, nullptr);
}

// UTF-8 -> UTF-16（窗口标题要宽的，中文文件名得真转一次）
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

const char* baseNameOf(const char* path) {
    const char* base = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
    }
    return base;
}

// ---------------------------------------------------------------------------
// 资源路径：优先用当前工作目录，找不到就切到 exe 所在目录
// （和 main.cpp 里那个 ensureAssetRoot() 同一个目的，只是探针换成这个 exe
//   真正要读的东西 —— 它不读 materials/*.filamat）
// ---------------------------------------------------------------------------
void ensureAssetRoot() {
    if (std::ifstream("assets/ibl/lightroom_14b/lightroom_14b_ibl.ktx", std::ios::binary)) {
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
// 计时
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
// 环境光照（IBL + 天空盒）—— 和 main.cpp 里那份逐字相同（读 KTX1 那对文件）
// ---------------------------------------------------------------------------
struct Environment {
    std::vector<uint8_t> bytesIbl;      // 保活：Ktx1Bundle 会引用这段内存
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
            .intensity(30000.0f);                      // filamentapp 的 IBL_INTENSITY
    if (env.hasSh) {
        iblBuilder.irradiance(3, env.sh);              // 漫反射：9 个球谐系数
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
// glTF 模型（gltfio）—— 加载部分和 main.cpp 里那份相同，
// 额外多一个 Animator（这就是这个 exe 存在的理由）
// ---------------------------------------------------------------------------
struct Model {
    gltfio::AssetLoader*      assetLoader    = nullptr;
    gltfio::MaterialProvider* materials      = nullptr;
    gltfio::ResourceLoader*   resourceLoader = nullptr;
    gltfio::TextureProvider*  stbDecoder     = nullptr;
    gltfio::TextureProvider*  ktxDecoder     = nullptr;
    gltfio::FilamentAsset*    asset          = nullptr;
    gltfio::Animator*         animator       = nullptr;   // 由 asset 持有，不用我们释放
    Aabb                      bounds         = {};
    bool                      ready          = false;
};

// 只负责拆，任何一步失败都能安全地部分调用
void destroyModel(Scene* scene, Model& m) {
    if (scene && m.asset) {
        scene->removeEntities(m.asset->getEntities(), m.asset->getEntityCount());
    }
    if (m.assetLoader && m.asset) {
        m.assetLoader->destroyAsset(m.asset);    // 里面会连 animator 一起拆
    }
    if (m.materials) {
        m.materials->destroyMaterials();         // ★ 不会自动调用，必须显式
    }
    delete m.materials;      m.materials      = nullptr;
    delete m.resourceLoader; m.resourceLoader = nullptr;
    delete m.stbDecoder;     m.stbDecoder     = nullptr;
    delete m.ktxDecoder;     m.ktxDecoder     = nullptr;
    if (m.assetLoader) {
        gltfio::AssetLoader::destroy(&m.assetLoader);
    }
    m.asset    = nullptr;
    m.animator = nullptr;
    m.ready    = false;
}

bool loadModel(Engine* engine, Scene* scene, const char* path, Model& m) {
    std::vector<uint8_t> bytes = readFile(path);
    if (bytes.empty()) {
        std::fprintf(stderr, "[fatal] 读不到模型 %s\n", path);
        return false;
    }

    // ---- 1. ubershader 材质提供者 + AssetLoader ----
    // 只能用预编译的 ubershader：另一条 createJitShaderProvider 要运行时编 shader，
    // 得链 197 MB 的 filamat.lib，我们没链。ubershader 自带蒙皮 / morph 变体。
    m.materials = gltfio::createUbershaderProvider(engine,
            UBERARCHIVE_DEFAULT_DATA, UBERARCHIVE_DEFAULT_SIZE);
    if (!m.materials) {
        std::fprintf(stderr, "[fatal] createUbershaderProvider 失败\n");
        return false;
    }

    gltfio::AssetConfiguration config = {};
    config.engine    = engine;
    config.materials = m.materials;
    m.assetLoader = gltfio::AssetLoader::create(config);
    if (!m.assetLoader) {
        std::fprintf(stderr, "[fatal] AssetLoader::create 失败\n");
        destroyModel(nullptr, m);
        return false;
    }

    m.asset = m.assetLoader->createAsset(bytes.data(), static_cast<uint32_t>(bytes.size()));
    if (!m.asset) {
        std::fprintf(stderr, "[fatal] 解析失败（不是合法的 glTF/GLB？）: %s\n", path);
        destroyModel(nullptr, m);
        return false;
    }
    bytes.clear();
    bytes.shrink_to_fit();

    // ---- 2. 资源加载（几何 + 贴图）----
    gltfio::ResourceConfiguration resConfig = {};
    resConfig.engine = engine;
    resConfig.normalizeSkinningWeights = true;   // 畸形蒙皮权重也兜住（骨骼模型用得上）
    m.resourceLoader = new gltfio::ResourceLoader(resConfig);
    m.stbDecoder     = gltfio::createStbProvider(engine);
    m.ktxDecoder     = gltfio::createKtx2Provider(engine);
    m.resourceLoader->addTextureProvider("image/png",  m.stbDecoder);
    m.resourceLoader->addTextureProvider("image/jpeg", m.stbDecoder);
    m.resourceLoader->addTextureProvider("image/ktx2", m.ktxDecoder);

    if (!m.resourceLoader->loadResources(m.asset)) {   // 1.77 是同步的
        std::fprintf(stderr, "[fatal] loadResources 失败（贴图/缓冲解码出错）\n");
        destroyModel(nullptr, m);
        return false;
    }

    // ---- 包围盒（相机拟合用），必须在 releaseSourceData() 之前 ----
    if (gltfio::FilamentInstance* instance = m.asset->getInstance()) {
        instance->recomputeBoundingBoxes();
        m.bounds = instance->getBoundingBox();

        // ---- 动画：拿 Animator（官方 ViewerGui 用的是 instance 这份）----
        // ★ 必须在 destroyAsset() 之前拿，之后 asset 连同 animator 一起没了。
        m.animator = instance->getAnimator();
    }

    // ★ 这里**故意不调用** asset->releaseSourceData()。
    //   官方头文件写它会回收 "raw animation data"，虽然官方 viewer 也是加载完就放，
    //   但那是省内存用的；我们只加载一个模型，多留一份 CPU 侧数据无所谓，
    //   换来的是"绝不可能因为提前释放而播不动动画"。

    // ---- 3. 进场景 ----
    scene->addEntities(m.asset->getEntities(), m.asset->getEntityCount());

    // glTF 的 renderable 默认 castShadows = false，得逐个打开（不然模型自己不投影）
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
        m.bounds = Aabb{ float3{ -0.5f }, float3{ 0.5f } };   // 兜底，别让相机跑到无穷远
        std::fprintf(stderr, "[warn] 模型包围盒为空，用默认 1 单位立方体兜底\n");
    }

    m.ready = true;
    return true;
}

// 把动画清单打出来：有几条、叫什么、多长
void printAnimations(const Model& m) {
    if (!m.animator) {
        std::printf(" [anim]     模型没有 Animator（asset 里没有 skin / animation）\n");
        return;
    }
    const size_t count = m.animator->getAnimationCount();
    if (count == 0) {
        std::printf(" [anim]     这个模型**没有动画**（0 条），只会显示静止姿态\n");
        return;
    }
    std::printf(" [anim]     共 %zu 条动画：\n", count);
    for (size_t i = 0; i < count; ++i) {
        const char* name = m.animator->getAnimationName(i);
        std::printf("              [%zu] %-28s %6.2f 秒\n",
                i, (name && *name) ? name : "(无名)",
                static_cast<double>(m.animator->getAnimationDuration(i)));
    }
}

// ---------------------------------------------------------------------------
// 按包围盒摆相机（和 main.cpp 里那份相同：把半尺寸投影到相机两轴上反推距离）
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

    // Aabb::extent() 返回的是**半**尺寸
    float3 half = aabb.extent();
    if (!(length(half) > 0.0f)) {
        half = float3{ 0.5f };
    }

    const float3 dir   = normalize(float3{ 0.55f, 0.42f, 1.0f });   // 3/4 视角
    const float3 gaze  = -dir;
    const float3 right = normalize(cross(gaze, float3{ 0.0f, 1.0f, 0.0f }));
    const float3 up    = cross(right, gaze);

    const float halfW = boxSupport(half, right);
    const float halfH = boxSupport(half, up);

    // ★ fovDegrees 是**度**（踩过：按弧度算却传 45.0f，tan 出来是垃圾）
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
            // 竖直方向取负号：Win32 的 y 轴向下，照默认值拖拽会和 Blender 相反
            .orbitSpeed(0.01f, -0.01f)
            .panning(true)
            .fovDegrees(fovDegrees)
            .build(camutils::Mode::ORBIT);
}

// ---------------------------------------------------------------------------
// 截图（--shot <file.bmp>）：readPixels 读回 + 手写 24 位 BMP，零依赖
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
    int         atFrame  = 0;       // 在第几帧发出 readPixels（0 = 第一帧）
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

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);   // 源码是 UTF-8，控制台默认 GBK -> 中文乱码

    // ------------------------------------------------------------------
    // 参数
    // ------------------------------------------------------------------
    const char* positional  = nullptr;
    Screenshot  shot;
    int         framesLimit = 0;
    bool        wantHidden  = false;
    bool        wantShow    = false;
    float       speed       = 1.0f;      // 播放倍速
    long        animIndex   = 0;         // 0 起；== 条数 表示"全部一起播"
    float       fixedDt     = 0.0f;      // >0 = 定步长（秒），时间只由帧号决定
    const char* iblPrefix   = "assets/ibl/lightroom_14b/lightroom_14b";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--shot-frame") == 0 && i + 1 < argc) {
            // 在第 N 帧截图（默认 0 = 第一帧）。动画是时间驱动的，所以验证
            // "动画真的在动"必须能选帧：定步长下第 N 帧的姿态是确定的，
            // 截两次同一帧必须逐位相同，截不同帧必须不同。
            shot.atFrame = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--speed") == 0 && i + 1 < argc) {
            speed = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(argv[i], "--anim") == 0 && i + 1 < argc) {
            const char* s = argv[++i];
            if (std::strcmp(s, "all") == 0) {
                animIndex = -1;          // 先记 -1，等知道条数之后换算成"全部"
            } else {
                animIndex = std::strtol(s, nullptr, 10);
            }
        } else if (std::strcmp(argv[i], "--dt") == 0 && i + 1 < argc) {
            // 定步长：第 N 帧的动画时间**永远**是 N*dt*speed，和墙上时间无关。
            // 这是 --shot 能当回归基线的前提（时间驱动的动画两次跑必然不同）。
            fixedDt = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(argv[i], "--ibl") == 0 && i + 1 < argc) {
            // 换环境贴图：给的是"前缀"，程序读 <前缀>_ibl.ktx / <前缀>_skybox.ktx
            // （和主程序里写死的那对文件同名同结构，只是路径不同）。
            // 诊断用：同一场景换不同分辨率的 IBL，一眼能看出反射里的方块
            // 到底来自环境贴图还是材质。
            iblPrefix = argv[++i];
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
        } else if (argv[i][0] != '-') {
            positional = argv[i];
        }
    }

    // --shot 默认走定步长（1/60 秒/帧）：截图基线必须是可复现的。
    // 想按墙上时间截就在命令行里显式给 --dt 0 关掉它。
    if (shot.path != nullptr && fixedDt <= 0.0f) {
        fixedDt = 1.0f / 60.0f;
        std::printf("[anim] --shot 默认用定步长 1/60 秒/帧（可加 --dt <秒> 覆盖）\n");
    }

    // --shot 照样建真窗口（Filament 的 swapchain 必须挂在原生窗口上），但默认不显示
    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);

    const char* modelPath = positional ? positional : "assets/models/Fox.glb";
    const std::wstring title = std::wstring(L"ModelViewer-Anim - ") +
            widenUtf8(baseNameOf(modelPath));

    HWND hwnd = createWindow(GetModuleHandleW(nullptr), title.c_str());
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

    // 建 swapchain 之前把客户区尺寸重新读一遍，让 gWidth/gHeight 和 swapchain
    // 看到的是同一个数（Engine::createSwapChain 没有尺寸参数，它自己去问窗口）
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

    // 后处理（PBR 的 tone mapping 挂在这上面）+ 抗锯齿。SSAO / Bloom 这个最小
    // 版本不装 —— 它们是主查看器面板上的画质开关，这里不需要。
    view->setPostProcessingEnabled(true);
    view->setAntiAliasing(View::AntiAliasing::FXAA);
    View::MultiSampleAntiAliasingOptions msaa;
    msaa.enabled     = true;
    msaa.sampleCount = 4;
    view->setMultiSampleAntiAliasingOptions(msaa);
    view->setDithering(View::Dithering::TEMPORAL);
    view->setShadowingEnabled(true);
    view->setShadowType(View::ShadowType::PCF);

    // 环境光 + 天空盒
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

    // 太阳（方向 / 强度照官方 Settings.h 的出厂值）
    Entity sunEntity = EntityManager::get().create();
    LightManager::Builder(LightManager::Type::SUN)
            .color({ 1.0f, 0.98f, 0.92f })
            .intensity(100000.0f)                   // SUN 的单位是 lux
            .direction({ 0.6f, -1.0f, -0.8f })
            .castShadows(true)
            .build(*engine, sunEntity);
    scene->addEntity(sunEntity);

    std::printf("\n========================================================\n");
    std::printf(" ModelViewer-Anim —— 最小动画查看器\n");
    std::printf("========================================================\n");
    std::printf(" 窗口 + Engine                             [OK]\n");
    std::printf(" IBL 环境光 + 天空盒                        [%s]\n", envOk ? "OK" : "FAIL");

    // 内容
    Model model;
    const bool contentOk = loadModel(engine, scene, modelPath, model);
    if (!contentOk) {
        std::fprintf(stderr, "[fatal] 内容加载失败，退出\n");
        return 1;
    }
    std::printf(" gltfio 加载 .glb (ubershader)             [OK]\n");
    std::printf("--------------------------------------------------------\n");
    std::printf(" [model]    %s\n", modelPath);
    std::printf(" [stats]    entity=%zu  renderable=%zu\n",
            model.asset->getEntityCount(), model.asset->getRenderableEntityCount());
    std::printf(" [bounds]   min=(%.3f %.3f %.3f)  max=(%.3f %.3f %.3f)\n",
            model.bounds.min.x, model.bounds.min.y, model.bounds.min.z,
            model.bounds.max.x, model.bounds.max.y, model.bounds.max.z);
    printAnimations(model);

    // 动画选择：--anim all 记的是 -1，这里换算成官方约定的"索引 == 条数"
    const size_t animCount = model.animator ? model.animator->getAnimationCount() : 0;
    if (animCount == 0) {
        animIndex = -2;                       // 没动画可播
    } else if (animIndex == -1) {
        animIndex = static_cast<long>(animCount);   // 官方语义：全部一起播
    } else if (animIndex >= static_cast<long>(animCount)) {
        std::fprintf(stderr, "[warn] --anim %ld 超出范围（共 %zu 条），改用 0\n",
                animIndex, animCount);
        animIndex = 0;
    }
    // 循环时长：选单条就用它的时长；"全部一起播"取各条里最长的（保证每条都绕得回去）
    float animDuration = 0.0f;
    if (model.animator && animCount > 0 && animIndex >= 0) {
        if (animIndex == static_cast<long>(animCount)) {
            for (size_t i = 0; i < animCount; ++i) {
                animDuration = std::max(animDuration, model.animator->getAnimationDuration(i));
            }
        } else {
            animDuration = model.animator->getAnimationDuration(static_cast<size_t>(animIndex));
        }
    }

    // 相机：按包围盒取景 + 轨道操纵器
    const float fovDeg    = 45.0f;
    const float aspect    = static_cast<float>(gWidth) / static_cast<float>(gHeight);
    const CameraFit fit   = fitCamera(model.bounds, aspect, fovDeg);
    const float3 camHomeEye    = fit.eye;
    const float3 camHomeTarget = fit.target;
    const float  camDistance   = length(camHomeEye - camHomeTarget);
    const float  camRadius     = length(model.bounds.extent());

    gManipulator = buildManipulator(camHomeEye, camHomeTarget, camDistance * 0.08f, fovDeg);
    gHomeBookmark = gManipulator->getCurrentBookmark();   // 构造完立刻取 = 初始取景

    std::printf("--------------------------------------------------------\n");
    std::printf(" [相机]     eye=(%.3f %.3f %.3f) target=(%.3f %.3f %.3f) 距离=%.3f\n",
            camHomeEye.x, camHomeEye.y, camHomeEye.z,
            camHomeTarget.x, camHomeTarget.y, camHomeTarget.z, camDistance);
    std::printf(" [用法]     modelviewer_anim.exe [<model.glb>] [--anim <n|all>] [--speed K]\n");
    std::printf("                               [--dt <秒> 定步长] [--shot out.bmp] [--shot-frame N]\n");
    std::printf("                               [--frames N] [--size 1280x720] [--show | --hidden]\n");
    std::printf("                               [--ibl <前缀>]  换环境贴图（诊断反射/方块用）\n");
    std::printf(" [鼠标]     左键旋转   右键平移   滚轮推拉   R 复位视角   ESC 退出\n");
    std::printf("--------------------------------------------------------\n");
    if (animCount > 0 && animIndex >= 0) {
        const char* what;
        char        buf[128];
        if (animIndex == static_cast<long>(animCount)) {
            what = "全部动画一起播";
        } else {
            const char* name = model.animator->getAnimationName(static_cast<size_t>(animIndex));
            std::snprintf(buf, sizeof(buf), "[%ld] %s", animIndex,
                    (name && *name) ? name : "(无名)");
            what = buf;
        }
        std::printf(" [播放]     %s  时长 %.2f 秒  倍速 %.2f  步长 %s\n",
                what, static_cast<double>(animDuration), static_cast<double>(speed),
                fixedDt > 0.0f ? "定步长" : "实时");
    } else {
        std::printf(" [播放]     静止（这个模型没有动画）\n");
    }
    std::printf("========================================================\n\n");
    std::fflush(stdout);

    // ------------------------------------------------------------------
    // 帧循环
    // ------------------------------------------------------------------
    MSG msg = {};
    uint64_t frameCount = 0;
    float    animTime   = 0.0f;        // 实时模式下累加；定步长模式下直接由帧号算
    bool     paused     = false;
    double   lastFrameMs = nowMs();
    double   hiddenShotWaitStartMs = -1.0;
    double   animStartMs = nowMs();    // 只用来打印"平均帧耗时"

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
        // 每帧现算宽高比：窗口被拉伸时投影要跟着变
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        view->setViewport({ 0, 0, w, h });

        // ---- 相机姿态来自轨道操纵器（没有阻尼这一层，直接照抄真值）----
        float3 camEye, camTarget, camUp;
        gManipulator->getLookAt(&camEye, &camTarget, &camUp);

        const double nowFrameMs = nowMs();
        float dt = static_cast<float>((nowFrameMs - lastFrameMs) * 0.001);
        lastFrameMs = nowFrameMs;
        if (dt > 0.25f) {
            dt = 0.25f;       // 卡顿（窗口被拖动等）时别让动画一步跳太远
        }

        // 近/远平面跟着推拉距离走（推近了不收近平面会 z-fighting，拉远了会切掉模型）
        const float centerDist = length(camEye - camHomeTarget);
        const float camNear = std::max((centerDist - camRadius) * 0.1f, camRadius * 0.001f);
        const float camFar  = centerDist + camRadius * 4.0f;
        camera->setProjection(fovDeg, aspect, camNear, camFar);
        camera->lookAt(camEye, camTarget, camUp);

        // ------------------------------------------------------------------
        // 动画：推进时间 -> 写回 Transform / 骨骼
        //
        // 这里就是官方 libs/viewer/src/ViewerGui.cpp:573-609 的两句话，
        // 外加一个"时间到了就绕回开头"（官方那份不循环，时间轴由面板滑块给）。
        // ------------------------------------------------------------------
        if (animCount > 0 && animIndex >= 0) {
            if (fixedDt > 0.0f) {
                // 定步长：第 N 帧的时间**只由帧号决定**，同一帧号永远同一个姿态
                if (!paused) {
                    animTime = static_cast<float>(frameCount) * fixedDt * speed;
                }
            } else if (!paused) {
                animTime += dt * speed;
            }
            if (animDuration > 0.0f) {
                // 取模做循环（对负数也成立，别用 fmod + 判断符号那一套）
                animTime -= animDuration * std::floor(animTime / animDuration);
            }
            if (animIndex == static_cast<long>(animCount)) {
                for (size_t i = 0; i < animCount; ++i) {
                    model.animator->applyAnimation(i, animTime);
                }
            } else {
                model.animator->applyAnimation(static_cast<size_t>(animIndex), animTime);
            }
            // 骨骼顶点矩阵必须每帧重算（官方那句 updateBoneMatrices()）
            model.animator->updateBoneMatrices();
        }

        if (renderer->beginFrame(swapChain)) {
            renderer->render(view);

            // 截图：beginFrame 之后、endFrame 之前发出。
            // 到了 --shot-frame 指定的那一帧才发（默认第 0 帧）。
            if (shot.pending && shot.path &&
                frameCount >= static_cast<uint64_t>(shot.atFrame)) {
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
            // 这一帧被跳过（窗口被遮挡 / 最小化，或有异步读回没完成）：
            // 必须让出 CPU，否则空转烧满一个核。
            // 隐藏窗口 + --shot 时再加一道保险：个别驱动对"从不显示的窗口"就是不出帧。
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

        // 空格暂停 / N 换下一条动画。取"按下沿"：latch 记住上一帧是否按着，
        // 松开才允许下一次触发（否则长按会连续翻转）。
        {
            static bool spaceDown = false;
            static bool nDown     = false;
            const bool spaceNow = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
            const bool nNow     = (GetAsyncKeyState('N') & 0x8000) != 0;

            if (spaceNow && !spaceDown) {
                paused = !paused;
                std::printf("[anim] %s（时间 %.3f 秒）\n", paused ? "暂停" : "继续",
                        static_cast<double>(animTime));
                std::fflush(stdout);
            }
            if (nNow && !nDown && animCount > 1) {
                // 0..animCount-1 是各条动画，animCount 是官方约定的"全部一起播"
                animIndex = (animIndex + 1) % static_cast<long>(animCount + 1);
                animTime  = 0.0f;
                std::printf("[anim] 切到第 %ld 条（0..%zu 是各条，%zu = 全部）\n",
                        animIndex, animCount - 1, animCount);
                std::fflush(stdout);
            }
            spaceDown = spaceNow;
            nDown     = nNow;
        }

        ++frameCount;

        if (framesLimit > 0 && frameCount >= framesLimit) {
            gRunning = false;
        }

        // 截图落盘后立刻退出：Filament 的清理里那句 FENCE_WAIT_FOR_EVER 会卡 8~11 秒，
        // 而我们该拿的东西（BMP）早就写完了。进程直接结束，资源交给操作系统回收。
        if (shot.path && shot.finished) {
            const double avg = 1000.0 * static_cast<double>(frameCount) /
                    std::max(1.0, nowMs() - animStartMs);
            std::printf("[shot] 完成，%llu 帧，平均 %.1f ms/帧，直接退出（跳过清理）\n",
                    static_cast<unsigned long long>(frameCount), avg);
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ------------------------------------------------------------------
    // 清理
    // 顺序：内容 -> 环境光 -> 相机/操纵器 -> View/Renderer/SwapChain -> 窗口
    //       -> Scene -> Engine（和 main.cpp 里那份一致，窗口排在 Engine::destroy 之前）
    // ------------------------------------------------------------------
    Stopwatch sw;
    ShowWindow(hwnd, SW_HIDE);      // 用户按下 X 之后先让窗口消失，别显示"未响应"白板

    destroyModel(scene, model);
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
