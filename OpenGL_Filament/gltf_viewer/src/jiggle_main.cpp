// ============================================================================
//  ModelViewer-Jiggle -- 骨骼注入乳摇最小例子（第四个 exe）
//
//  这个文件只干一件事：加载一个**带蒙皮**的 glb，每帧往里注入两根"乳房骨"的
//  摆动角度，让它们在胸骨的加速度下像摆锤一样晃起来。别的都一样：
//  裸 Win32 窗口 + WGL、Engine / Scene / View / Renderer / Camera、
//  IBL + 天空盒 + 太阳、camutils 轨道相机（左键转 / 右键平移 / 滚轮推拉 / R 复位）、
//  gltfio 加载、ImGui 面板（面板文案在 src/ui.cpp 的 drawJigglePanel）。
//
//  和其他三个 exe 的关系：各编各的 exe，只共用 third_party 和 assets。
//  这里是**新开一个文件 + 新开一个目标**（modelviewer_jiggle），
//  所以怎么折腾都不会碰到已经验证过的 modelviewer / modelviewer_anim / modelviewer_pbr。
//
//  ---------------------------------------------------------------------------
//  为什么走"骨骼注入"（而不是顶点着色器伪形变）
//  ---------------------------------------------------------------------------
//  gltfio 的 AnimatorImpl::updateBoneMatrices() 是**从 TransformManager 现读**
//  关节的世界矩阵来算 boneMatrices 的（libs/gltfio/src/Animator.cpp:614-643）：
//
//      inverseGlobalTransform = inverse(getWorldTransformAccurate(网格节点))
//      boneMatrices[i] = inverseGlobalTransform * getWorldTransformAccurate(关节) * 逆绑定
//      renderableManager->setBones(...)
//
//  也就是说：只要在它之前改掉关节的**局部**变换，蒙皮结果就会跟着变。
//  不用碰 shader、不用碰材质、不用改 gltfio。每帧的次序就三句话：
//
//      animator->applyAnimation(...)        // 有动画时先把基姿态写进去
//      改 b_L / b_R 的局部旋转               // 乳摇（本文件的全部内容）
//      animator->updateBoneMatrices()       // 重算骨骼矩阵 -> 蒙皮
//
//  这里还有一个小机关：我们每帧都往同一根骨头的局部变换上叠旋转，所以下一帧
//  读回来的值是"上一帧我们写进去的那份"，直接再叠就会指数发散。处理办法是
//  记住自己上次写进去的整份矩阵（lastWritten），下一帧读回来逐位比较：
//    * 一模一样 -> 说明这一帧没有别人（动画）写过它，用我们缓存的 base 当基姿态；
//    * 不一样   -> 说明动画刚写过，就把它当成新的基姿态。
//  这样"有动画"和"没动画"两种情况都对：没动画时用缓存（不做反复求逆，不会累积
//  浮点漂移），有动画时自动跟上动画的姿态。
//
//  ---------------------------------------------------------------------------
//  摆锤模型（"乳摇"的全部物理）
//  ---------------------------------------------------------------------------
//  把乳房骨当成一根绕根部转动的摆，质心在离根 r 的地方。驱动它的**有效加速度**：
//
//      a_eff = 重力 - 相对加速度 + 用户脉冲
//      相对加速度 = 胸骨加速度 - 相机参考系加速度 × 视角灵敏度
//
//  第一项是真重力，第二项是"模型在动"带来的惯性力（上下抛动 / 走路都在这里体现），
//  第三项是空格或面板按钮给的冲击。把 a_eff 转到骨头自己的坐标系（a_local），
//  角加速度就是（推导：扭矩 tau = r_com x F，r_com = (0, r, 0)）：
//
//      alpha_x = -w0^2 * theta_x - 2*zeta*w0 * omega_x + a_local.z / r
//      alpha_z = -w0^2 * theta_z - 2*zeta*w0 * omega_z - a_local.x / r
//
//  前两项是弹簧回位 + 阻尼，后一项是驱动力。半隐式欧拉，固定子步长积分。
//  w0 = 2*pi*f（f 是固有频率），zeta 是阻尼比（1 = 临界阻尼，不振荡）。
//  r 是"有效力臂"，越小晃得越猛（同样的加速度，力臂越短扭矩越大）。
//
//  ---------------------------------------------------------------------------
//  视角驱动（拖鼠标 / 甩视角也会晃）—— ★ 这一段不是物理
//  ---------------------------------------------------------------------------
//  上面那套全是"模型真的在动"推出来的。拖视角时模型一动不动，按物理就不该晃。
//  但看的人会本能地觉得"画面在甩，那东西该晃" —— 所以这里额外把**相机也当成
//  一个参考系**：算出相机参考系在胸骨那个位置的加速度
//
//      a_cam = 眼位置加速度 + 角加速度 x rho + 角速度 x (角速度 x rho)
//              （rho = 胸骨世界位置 - 眼位置；模型相对相机不动，没有科氏项）
//
//  ★ 但**光有 a_cam 还不够，直接拿它当驱动力是错的**（第一版就错在这）：
//    a_cam 里有一大半是**状态量**，不是变化量。比如匀速拖视角时，离心项
//    w x (w x rho) 正比于"当时的角速度平方" —— 你只要一直在拖，它就一直挂着，
//    于是"慢慢匀速拖"也会得到一份**恒定偏置力**，手感上就是"慢慢晃它也一直晃、
//    松手才回去"。这跟"晃动程度驱动"是两回事。
//
//    改法：把 a_cam 过一道**高通**（kCamHighPassTau），只留下"变化"那一部分
//    （角加速度、眼部加速度这些突变）。匀速拖 -> 高通后趋近于 0；
//    猛甩一下 -> 一个脉冲，然后自己衰减。正好就是"只有剧烈晃动才晃"。
//    再叠一道**死区**（--cam-thresh）：小于阈值的晃动直接当没动，连抖动都不给。
//
//    * 抛动模型：相机不动 -> 只剩胸骨那一项（纯物理）
//    * 甩视角  ：胸骨不动 -> 只剩相机那一项（凭空加的手感，且只认突变）
//
//  相机静止时这一整块**每一项都正好是零**（角速度对 dR=I 返回 0，眼睛位移差分为 0），
//  所以不甩视角时，结果和加这个功能之前逐位相同 —— 老截图基线不用动。
//  想看效果又不想动鼠标：--cam-shake 6（程序自己绕目标晃视角）。
//
//  积分用固定子步长、驱动只用 dt 和帧号 -- 这是刻意的：--dt 一给，第 N 帧的
//  角度就只由帧号决定，截图回归才能两次跑出逐位相同的图。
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
#include <cctype>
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
#include <filament/TransformManager.h>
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

#include <math/mat3.h>
#include <math/mat4.h>
#include <math/quat.h>
#include <math/vec3.h>
#include <utils/EntityManager.h>
#include <utils/NameComponentManager.h>

#include "ui.h"   // ui::JiggleControls / ui::drawJigglePanel / ui::UiLayer

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

constexpr float kPi    = 3.14159265358979f;
constexpr float kTwoPi = 6.283185307179586f;

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
bool  gRunning      = true;
int   gWidth        = 1280;
int   gHeight       = 720;
bool  gWindowHidden = false;

camutils::Manipulator<float>* gManipulator = nullptr;
bool gDragging = false;
camutils::Bookmark<float> gHomeBookmark{};

ui::UiLayer*         gUi           = nullptr;   // WndProc 用：转发消息 + 查 WantCapture*
ui::JiggleControls*  gUiCtl        = nullptr;   // WndProc 用：F1 翻面板 / 空格发脉冲

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 先把消息喂给 ImGui（官方 Win32 输入后端，只填 ImGuiIO 不画东西），
    // 再按 WantCapture* 决定要不要同时交给相机 / 快捷键。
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
        } else if (wParam == VK_SPACE) {
            // lParam 的 bit30 = "上一次已经是按下状态"（键盘自动重复）。
            // 只在**按下沿**发脉冲，长按才不会每帧都踹一脚。
            if (lParam & (1 << 30)) {
                return 0;   // 键盘自动重复，忽略
            }
            if (gUiCtl != nullptr) {
                gUiCtl->requestImpulse = true;
            }
        } else if (!uiWantsKeys && wParam == 'R' && gManipulator) {
            gManipulator->jumpToBookmark(gHomeBookmark);
        } else if (!uiWantsKeys && wParam == 'J' && gUiCtl != nullptr) {
            gUiCtl->jiggleOn = !gUiCtl->jiggleOn;   // J 开关乳摇（对照用）
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;      // 真正的 DestroyWindow 留到清理那一步
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // ---- 鼠标 -> camutils::Manipulator ----
    //   左键 = 旋转；右键 / 中键 = 平移。
    //   中键是自己加的（官方 FilamentApp2 只有右键平移），两个键都映射到 strafe，
    //   手感一样：只有左键是 grabBegin(strafe=false)。
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (gManipulator && !uiWantsMouse) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg != WM_LBUTTONDOWN);
            gDragging = true;
            // 捕获鼠标；这条 SetCapture 会换来一条"自己发的" WM_CAPTURECHANGED，
            // 下面专门认出来放行（不认的话拖拽刚按下就被自己收尾 -- 见 README 里的坑）。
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
    case WM_MBUTTONUP:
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
            // 往前滚是 +120；Manipulator 的约定是"负数 = 拉近"，所以取反
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);
        }
        return 0;

    case WM_CONTEXTMENU:
        return 0;   // 右键是用来平移的，别弹上下文菜单
    }
    // 必须是 W 版（窗口类用 RegisterClassExW 注册的，而 UNICODE 没定义）
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    // 类名和另外三个 exe 错开，几个 exe 同时跑也不会互相干扰
    wc.lpszClassName = L"ModelViewerJiggleWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExW(0, L"ModelViewerJiggleWndClass", title,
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
// 环境光照（IBL + 天空盒）-- 和 anim_main.cpp 里那份逐字相同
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
// glTF 模型（gltfio）-- 加载部分和 anim_main.cpp 相同
// ---------------------------------------------------------------------------
struct Model {
    gltfio::AssetLoader*      assetLoader    = nullptr;
    gltfio::MaterialProvider* materials      = nullptr;
    gltfio::ResourceLoader*   resourceLoader = nullptr;
    gltfio::TextureProvider*  stbDecoder     = nullptr;
    gltfio::TextureProvider*  ktxDecoder     = nullptr;
    // ★ 节点名（关节名）只有在这个 manager 存在时 gltfio 才会存下来：
    //   AssetLoader 里是 mNameManager(config.names)，不传就根本没有名字组件，
    //   asset->getName() 全返回 nullptr。乳摇要靠名字认 b_L / b_R，所以必须有它。
    //   必须比 asset 活得久（destroyAsset 之后才能删）。
    NameComponentManager*     names          = nullptr;
    gltfio::FilamentAsset*    asset          = nullptr;
    gltfio::FilamentInstance* instance       = nullptr;
    gltfio::Animator*         animator       = nullptr;   // 由 asset 持有，不用我们释放
    Aabb                      bounds         = {};
    bool                      ready          = false;
};

void destroyModel(Scene* scene, Model& m) {
    if (scene && m.asset) {
        scene->removeEntities(m.asset->getEntities(), m.asset->getEntityCount());
    }
    if (m.assetLoader && m.asset) {
        m.assetLoader->destroyAsset(m.asset);    // 里面会连 animator 一起拆
    }
    if (m.materials) {
        m.materials->destroyMaterials();         // 不会自动调用，必须显式
    }
    delete m.materials;      m.materials      = nullptr;
    delete m.resourceLoader; m.resourceLoader = nullptr;
    delete m.stbDecoder;     m.stbDecoder     = nullptr;
    delete m.ktxDecoder;     m.ktxDecoder     = nullptr;
    if (m.assetLoader) {
        gltfio::AssetLoader::destroy(&m.assetLoader);
    }
    if (m.names) {
        m.names->gc();          // destroyAsset 已经把实体都销毁了，回收名字组件
        delete m.names;
        m.names = nullptr;
    }
    m.asset    = nullptr;
    m.instance = nullptr;
    m.animator = nullptr;
    m.ready    = false;
}

bool loadModel(Engine* engine, Scene* scene, const char* path, Model& m) {
    std::vector<uint8_t> bytes = readFile(path);
    if (bytes.empty()) {
        std::fprintf(stderr, "[fatal] 读不到模型 %s\n", path);
        return false;
    }

    // 只能用预编译的 ubershader（另一条 createJitShaderProvider 要链 filamat.lib）。
    // ubershader 自带蒙皮 / morph 变体 -- 乳摇就靠蒙皮这条变体。
    m.materials = gltfio::createUbershaderProvider(engine,
            UBERARCHIVE_DEFAULT_DATA, UBERARCHIVE_DEFAULT_SIZE);
    if (!m.materials) {
        std::fprintf(stderr, "[fatal] createUbershaderProvider 失败\n");
        return false;
    }

    gltfio::AssetConfiguration config = {};
    config.engine    = engine;
    config.materials = m.materials;
    // 名字组件（关节名）：gltfio 只有在给了这个 manager 才会把节点名存进实体
    m.names          = new NameComponentManager(EntityManager::get());
    config.names     = m.names;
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

    // 包围盒（相机拟合用），必须在 releaseSourceData() 之前
    m.instance = m.asset->getInstance();
    if (m.instance) {
        m.instance->recomputeBoundingBoxes();
        m.bounds = m.instance->getBoundingBox();
        // 动画 + 骨骼刷新都在这份 Animator 上（有蒙皮就会有它，没动画也有）
        m.animator = m.instance->getAnimator();
    }

    // 故意不调用 releaseSourceData()：只加载一个模型，多留一份 CPU 侧数据无所谓，
    // 换来的是"绝不可能因为提前释放而播不动动画"。

    scene->addEntities(m.asset->getEntities(), m.asset->getEntityCount());

    // glTF 的 renderable 默认 castShadows = false，得逐个打开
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

// ===========================================================================
//  乳摇：骨骼注入 + 2 自由度阻尼弹簧
// ===========================================================================

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

// mat4f 没有 == 运算符，这里要的是"逐位相同"的比较：
// 用来判断上一帧写进去的那份局部矩阵有没有被别的东西（动画）覆盖掉。
bool sameMatrix(const mat4f& a, const mat4f& b) {
    for (size_t c = 0; c < 4; ++c) {
        const float4& x = a[c];
        const float4& y = b[c];
        if (x.x != y.x || x.y != y.y || x.z != y.z || x.w != y.w) {
            return false;
        }
    }
    return true;
}

// 取矩阵的旋转部分（列向量归一化，丢掉缩放）
mat3f rotationOf(const mat4f& m) {
    return mat3f{ normalize(float3{ m[0].x, m[0].y, m[0].z }),
                  normalize(float3{ m[1].x, m[1].y, m[1].z }),
                  normalize(float3{ m[2].x, m[2].y, m[2].z }) };
}

// 同上，double 版：getWorldTransformAccurate() 返回的是 mat4（双精度）
mat3f rotationOf(const mat4& m) {
    return mat3f{ normalize(float3{ float(m[0].x), float(m[0].y), float(m[0].z) }),
                  normalize(float3{ float(m[1].x), float(m[1].y), float(m[1].z) }),
                  normalize(float3{ float(m[2].x), float(m[2].y), float(m[2].z) }) };
}

float3 translationOf(const mat4& m) {
    return float3{ float(m[3].x), float(m[3].y), float(m[3].z) };
}

bool containsNoCase(const std::string& s, const char* needle) {
    if (needle == nullptr || *needle == '\0') {
        return false;
    }
    std::string a = s;
    std::string b = needle;
    for (char& c : a) { c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }
    for (char& c : b) { c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }
    return a.find(b) != std::string::npos;
}

bool equalsNoCase(const std::string& a, const char* b) {
    if (b == nullptr) {
        return false;
    }
    const size_t n = std::strlen(b);
    if (a.size() != n) {
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// 名字是哪一边的？0 = 认不出，1 = 左，2 = 右。
// 只认这几种写法（宁可认不出也不要认错）：
//   * 结尾是大写 L / R          -- Blender 的 b_L / Boob_R
//   * 名字里有 left / right     -- Mixamo 之类
int sideTagOf(const std::string& n) {
    if (containsNoCase(n, "left"))  { return 1; }
    if (containsNoCase(n, "right")) { return 2; }
    if (!n.empty()) {
        const char c = n.back();
        if (c == 'L') { return 1; }
        if (c == 'R') { return 2; }
    }
    return 0;
}

// 两根骨的名字是不是"只差最后一个 L/R 字母"（b_L vs b_R / Boob_L vs Boob_R）
bool sameExceptSide(const std::string& a, const std::string& b) {
    if (a.size() != b.size() || a.size() < 2) {
        return false;
    }
    if (a.compare(0, a.size() - 1, b, 0, b.size() - 1) != 0) {
        return false;
    }
    const char x = a.back();
    const char y = b.back();
    return (x == 'L' && y == 'R') || (x == 'R' && y == 'L') ||
           (x == 'l' && y == 'r') || (x == 'r' && y == 'l');
}

// ---------------------------------------------------------------------------
// 一根会晃的骨头
// ---------------------------------------------------------------------------
struct SpringBone {
    Entity                      entity{};
    TransformManager::Instance  instance{};
    std::string                 name;
    mat3f    bindLocalRot = mat3f{};   // 绑定姿态下"相对父骨"的旋转（驱动坐标系的静止部分）
    float3   impulseDir   = float3{};  // 脉冲方向（世界空间、单位向量、垂直于骨头轴）
    float    gain         = 1.0f;      // 左右错开用（两个自由度都乘它）
    // 这根骨自己的固有频率倍率（头发链用：梢部 < 1 = 更软更慢 = 拖尾）。
    // 1.0 时积分器走的是原来那两个全局常量，逐位不变。
    float    freqScale    = 1.0f;
    // 这根骨的限位倍率（头发链：1/链长，于是面板上的"限位"= 整条链的总弯曲）
    float    limitScale   = 1.0f;
    float    thetaX       = 0.0f;      // 当前摆角（弧度，绕骨头局部 X）
    float    thetaZ       = 0.0f;      // 当前摆角（弧度，绕骨头局部 Z）
    float    omegaX       = 0.0f;      // 角速度（弧度/秒）
    float    omegaZ       = 0.0f;
    mat4f    baseLocal    = mat4f{};   // 没被我们改过的局部矩阵（基姿态）
    bool     haveBase     = false;
    mat4f    lastOffset   = mat4f{};   // 上一帧写进去的偏移（= 对角度的增量）
    mat4f    lastWritten  = mat4f{};   // 上一帧写进去的整份局部矩阵（比对用）
    bool     haveWritten  = false;
};

struct Jiggle {
    bool                     ready        = false;
    TransformManager::Instance chestInstance{};
    Entity                   chestEntity{};
    std::string              chestName;
    std::vector<SpringBone>  bones;

    TransformManager::Instance rootInstance{};   // 上下抛动就动这个节点
    Entity                   rootEntity{};
    std::string              rootName;
    mat4f   rootBase       = mat4f{};
    bool    rootHaveBase   = false;
    mat4f   rootOffset     = mat4f{};
    mat4f   rootLastWritten = mat4f{};
    bool    rootOffsetActive = false;

    float3  prevChestPos{};
    float3  prevChestVel{};
    float3  filtAccel{};            // 低通之后的胸骨加速度（模型单位/秒^2）
    bool    havePrev = false;

    // 相机（观察系）—— 见 jiggleUpdate 第 2b 步
    //   havePrevCam: 0 = 还没有；1 = 只存了位置/基（第二帧还不能做二阶差分）；
    //                2 = 有速度/角速度了，能算加速度
    int     havePrevCam  = 0;
    float3  prevCamEye{};
    float3  prevCamVel{};           // 眼位置的速度（二阶差分用）
    mat3f   prevCamRot{};           // 上一帧的相机基
    float3  prevCamOmega{};         // 上一帧的相机角速度（算角加速度用）
    float3  filtCamAccel{};         // 低通之后的"相机参考系在胸骨处的加速度"
    float3  camAccelSlow{};         // a_cam 的缓慢分量（高通用：减掉它只剩突变）

    float   impulseAmount = 0.0f;   // 脉冲强度（指数衰减；"有效加速度"的幅值）
    int     impulseCount  = 0;      // 脉冲次数（用来交替方向）
    float   simTime      = 0.0f;

    // 只读输出（面板 / 控制台）
    float   chestAccelMag = 0.0f;
    float   camAccelMag   = 0.0f;
    float   throwOffsetY  = 0.0f;
};

// ---------------------------------------------------------------------------
// 找骨头：皮肤里挑出左右两根乳房骨 + 它们的父骨（胸）
//
// 名字的解析顺序（越靠前越优先）：
//   1. 命令行显式给的 --bone-l / --bone-r / --chest
//   2. 连体骨里的 "xxx_L" / "xxx_R" 配对（只差最后一个字母）
//   3. 名字里有 left / right 的
//   4. 都认不出来：拿前两根关节顶上，并在控制台**说清楚**
// ---------------------------------------------------------------------------
bool jiggleSetup(Engine* engine, Model& m,
        const char* wantL, const char* wantR, const char* wantChest,
        bool hairMode, Jiggle& j) {
    if (m.asset == nullptr || m.instance == nullptr) {
        return false;
    }
    TransformManager& tm = engine->getTransformManager();

    const size_t skinCount = m.instance->getSkinCount();
    if (skinCount == 0) {
        std::printf(" [骨骼]     这个模型没有 skin（不是蒙皮模型），乳摇无从下手\n");
        return false;
    }

    // 收集第 0 张皮肤的关节（这个资产只有一张；多张的情况只用第一张）
    struct Joint { Entity entity; std::string name; };
    std::vector<Joint> joints;
    {
        const size_t   n  = m.instance->getJointCountAt(0);
        const Entity*  es = m.instance->getJointsAt(0);
        for (size_t i = 0; i < n; ++i) {
            const char* nm = m.asset->getName(es[i]);
            joints.push_back({ es[i], nm ? nm : "" });
        }
    }
    if (joints.empty()) {
        std::printf(" [骨骼]     skin[0] 里一根关节都没有\n");
        return false;
    }

    std::printf(" [骨骼]     skin 数 %zu   第 0 张皮肤关节 %zu 根：\n", skinCount, joints.size());
    for (size_t i = 0; i < joints.size(); ++i) {
        const TransformManager::Instance inst = tm.getInstance(joints[i].entity);
        const Entity parentEntity = tm.getParent(inst);
        const char*  parentName   = parentEntity ? m.asset->getName(parentEntity) : nullptr;
        const float3 wpos = translationOf(tm.getWorldTransformAccurate(inst));
        std::printf("              [%zu] %-16s 父=%-16s 世界位置=(%.3f %.3f %.3f)\n",
                i, joints[i].name.c_str(), parentName ? parentName : "(根)",
                wpos.x, wpos.y, wpos.z);
    }

    // ---- 头发模式（--hair）：把"最深的一条关节链"当头发 ----
    //   和乳摇走的是同一套弹簧：每根骨还是两个自由度（绕局部 X / 局部 Z），
    //   区别只在"选哪几根骨"和"每根骨的固有频率"：
    //     * 驱动坐标系统一用链根的父节点（头 / 骨架）-- 和乳摇的胸骨同一个角色；
    //     * 每根骨的 bindLocalRot 存的是"相对驱动坐标系的静止旋转"（整条链累积下来的），
    //       所以父骨自己弯了会带着子骨一起走，链式弧线是自动的；
    //     * 越靠梢部 freqScale 越小：梢部更软、回得更慢，甩起来才有拖尾感。
    //   这个模型（head.glb）里只有一条链：Bone.001 -> .002 -> .003 -> .004。
    if (hairMode) {
        // 每根关节的深度 = 它上面有几层"关节"祖先（中间夹着的非关节节点不算）
        std::vector<int> depth(joints.size(), 0);
        for (size_t i = 0; i < joints.size(); ++i) {
            Entity p = tm.getParent(tm.getInstance(joints[i].entity));
            int    d = 0;
            for (int guard = 0; p && guard < 64; ++guard) {
                int pi = -1;
                for (size_t k = 0; k < joints.size(); ++k) {
                    if (joints[k].entity == p) { pi = static_cast<int>(k); break; }
                }
                if (pi < 0) {
                    break;
                }
                ++d;
                p = tm.getParent(tm.getInstance(p));
            }
            depth[i] = d;
        }

        // 叶子 = 最深的那根；从叶子往上走回链根
        int leaf = 0;
        for (size_t i = 1; i < joints.size(); ++i) {
            if (depth[i] > depth[leaf]) { leaf = static_cast<int>(i); }
        }
        std::vector<int> chain{ leaf };
        for (int guard = 0; guard < 64; ++guard) {
            const Entity p = tm.getParent(tm.getInstance(joints[chain.back()].entity));
            int pi = -1;
            for (size_t k = 0; k < joints.size(); ++k) {
                if (joints[k].entity == p) { pi = static_cast<int>(k); break; }
            }
            if (pi < 0) {
                break;
            }
            chain.push_back(pi);
        }
        std::reverse(chain.begin(), chain.end());     // 根 -> 梢

        if (chain.size() < 2) {
            std::printf(" [头发]     没找到 2 节以上的关节链，这个模型当不了头发\n");
            return false;
        }

        // 驱动坐标系 = 链根的父节点（头 / 骨架）；没有就退化用链根自己
        Entity chestEntity = tm.getParent(tm.getInstance(joints[chain.front()].entity));
        if (!chestEntity || !tm.hasComponent(chestEntity)) {
            chestEntity = joints[chain.front()].entity;
        }
        j.chestEntity   = chestEntity;
        j.chestInstance = tm.getInstance(chestEntity);
        const char* cn  = m.asset->getName(chestEntity);
        j.chestName     = (cn && *cn) ? cn : "";

        // 抛动用的根节点：从链根一路往上找
        Entity rootEntity = chestEntity;
        for (;;) {
            const TransformManager::Instance inst = tm.getInstance(rootEntity);
            const Entity parent = tm.getParent(inst);
            if (!parent || !tm.hasComponent(parent)) {
                break;
            }
            rootEntity = parent;
        }
        j.rootEntity   = rootEntity;
        j.rootInstance = tm.getInstance(rootEntity);
        const char* rn = m.asset->getName(rootEntity);
        j.rootName     = (rn && *rn) ? rn : "(gltfio 根实体)";

        const mat3f chestRest =
                rotationOf(tm.getWorldTransformAccurate(j.chestInstance));

        std::printf(" [头发]     链 %zu 节（根 -> 梢）：", chain.size());
        for (size_t i = 0; i < chain.size(); ++i) {
            SpringBone b;
            b.entity   = joints[chain[i]].entity;
            b.instance = tm.getInstance(b.entity);
            b.name     = joints[chain[i]].name;
            // 相对驱动坐标系的静止旋转（链是累积的，所以不能只取自己那一节）
            b.bindLocalRot = transpose(chestRest) *
                    rotationOf(tm.getWorldTransformAccurate(b.instance));
            const float t = static_cast<float>(i) / static_cast<float>(chain.size() - 1);
            b.freqScale = 1.0f - 0.45f * t;    // 1.00 -> 0.55
            // 限位按链长分：面板上的"限位"于是 = 整条链弯到头一共多少度
            b.limitScale = 1.0f / static_cast<float>(chain.size());
            j.bones.push_back(b);
            std::printf(" %s%s", i == 0 ? "" : " -> ", b.name.c_str());
        }
        std::printf("\n [头发]     驱动坐标系=%s   根节点（抛动用）=%s\n",
                j.chestName.empty() ? "(无)" : j.chestName.c_str(), j.rootName.c_str());
        std::printf(" [头发]     固有频率倍率 %.2f -> %.2f（梢部更软，甩起来有拖尾）\n",
                static_cast<double>(j.bones.front().freqScale),
                static_cast<double>(j.bones.back().freqScale));
        return true;
    }

    // ---- 选左右两根 ----
    int li = -1;
    int ri = -1;
    if (wantL != nullptr) {
        for (size_t i = 0; i < joints.size() && li < 0; ++i) {
            if (equalsNoCase(joints[i].name, wantL)) { li = static_cast<int>(i); }
        }
        if (li < 0) { std::fprintf(stderr, "[warn] 找不到 --bone-l %s\n", wantL); }
    }
    if (wantR != nullptr) {
        for (size_t i = 0; i < joints.size() && ri < 0; ++i) {
            if (equalsNoCase(joints[i].name, wantR)) { ri = static_cast<int>(i); }
        }
        if (ri < 0) { std::fprintf(stderr, "[warn] 找不到 --bone-r %s\n", wantR); }
    }
    if (li < 0 || ri < 0) {
        // 配对：名字只差最后一个 L/R 字母的两根骨
        for (size_t i = 0; i < joints.size() && (li < 0 || ri < 0); ++i) {
            for (size_t k = i + 1; k < joints.size(); ++k) {
                if (!sameExceptSide(joints[i].name, joints[k].name)) {
                    continue;
                }
                const int ti = sideTagOf(joints[i].name);
                const int tk = sideTagOf(joints[k].name);
                if (ti != 0 && tk != 0 && ti != tk) {
                    // 左边那根就是 ti==1 的那个（不管它是 i 还是 k）
                    if (li < 0) { li = static_cast<int>(ti == 1 ? i : k); }
                    if (ri < 0) { ri = static_cast<int>(tk == 2 ? k : i); }
                    break;
                }
            }
        }
    }
    if (li < 0 || ri < 0) {
        // 再退一步：只按 left / right 关键字认
        for (size_t i = 0; i < joints.size(); ++i) {
            const int t = sideTagOf(joints[i].name);
            if (t == 1 && li < 0) { li = static_cast<int>(i); }
            if (t == 2 && ri < 0) { ri = static_cast<int>(i); }
        }
    }
    if (li < 0 || ri < 0 || li == ri) {
        std::fprintf(stderr,
                "[warn] 认不出左右乳房骨，退化成前两根关节（对别的模型多半不对，"
                "请用 --bone-l / --bone-r 指定）\n");
        li = 0;
        ri = joints.size() > 1 ? 1 : 0;
    }

    // ---- 胸（乳房骨的父骨）：驱动坐标系跟着它转 ----
    TransformManager::Instance chestInst = tm.getInstance(joints[li].entity);
    Entity chestEntity = tm.getParent(chestInst);
    std::string chestName;
    if (wantChest != nullptr) {
        for (const Joint& jt : joints) {
            if (equalsNoCase(jt.name, wantChest)) {
                chestEntity = jt.entity;
                break;
            }
        }
    }
    chestName = chestEntity ? (m.asset->getName(chestEntity) ? m.asset->getName(chestEntity) : "") : "";
    if (!chestEntity) {
        // 没有父骨：就用乳房骨自己当驱动坐标系（也能动，只是不跟身体姿态）
        chestEntity = joints[li].entity;
        chestName   = joints[li].name;
        std::fprintf(stderr, "[warn] 乳房骨没有父骨，驱动坐标系退化成它自己\n");
    }

    // ---- 根节点（上下抛动动的就是它）：从胸骨一路往上找到顶 ----
    Entity rootEntity = chestEntity;
    for (;;) {
        const TransformManager::Instance inst = tm.getInstance(rootEntity);
        const Entity parent = tm.getParent(inst);
        if (!parent || !tm.hasComponent(parent)) {
            break;
        }
        rootEntity = parent;
    }

    j.chestEntity   = chestEntity;
    j.chestInstance = tm.getInstance(chestEntity);
    j.chestName     = chestName;
    j.rootEntity    = rootEntity;
    j.rootInstance  = tm.getInstance(rootEntity);
    const char* rootName = m.asset->getName(rootEntity);
    // gltfio 会在所有场景根节点之上再建一个"内部根实体"，它没有名字，
    // 一路往上走最后停的就是它（抛动搬它 = 搬整个模型，正合适）。
    j.rootName      = (rootName && *rootName) ? rootName : "(gltfio 根实体)";

    // ---- 建两根弹簧骨 ----
    const int ids[2] = { li, ri };
    for (int k = 0; k < 2; ++k) {
        SpringBone b;
        b.entity   = joints[ids[k]].entity;
        b.instance = tm.getInstance(b.entity);
        b.name     = joints[ids[k]].name;
        b.bindLocalRot = rotationOf(tm.getTransform(b.instance));
        j.bones.push_back(b);
    }

    std::printf(" [骨骼]     乳房骨： 左=%s   右=%s\n",
            j.bones[0].name.c_str(), j.bones[1].name.c_str());
    std::printf(" [骨骼]     胸（驱动坐标系）=%s   根节点（抛动用）=%s\n",
            j.chestName.c_str(), j.rootName.c_str());
    return true;
}

void jiggleReset(Jiggle& j) {
    for (SpringBone& b : j.bones) {
        b.thetaX = b.thetaZ = 0.0f;
        b.omegaX = b.omegaZ = 0.0f;
    }
    j.impulseAmount = 0.0f;
    j.filtAccel    = float3{};
    j.prevChestVel = float3{};
    j.havePrev     = false;
    j.impulseCount = 0;
    j.filtCamAccel = float3{};
    j.camAccelSlow = float3{};
    j.prevCamVel   = float3{};
    j.prevCamOmega = float3{};
    j.havePrevCam  = 0;
}

// ---------------------------------------------------------------------------
// 相机（观察系）的小工具 —— 视角驱动乳摇用，见下面第 2b 步
// ---------------------------------------------------------------------------

// a_cam 的高通时间常数（秒）。
//   a_cam 里有一半是"当时的状态"（匀速拖动时的离心项），直接拿来当驱动力，
//   慢慢匀着拖也会一直挂着偏置。减掉它的缓慢分量 = 高通 = 只认"变化"。
//   0.15 s 对应拐点约 1.06 Hz：比这慢的动作（慢慢拖）基本被滤掉，
//   比这快的（手一甩 / 抖一下）原样通过。
constexpr float kCamHighPassTau = 0.15f;

// 相机基：列 = 相机局部轴（右 / 上 / 后）在世界空间里的方向。
mat3f cameraBasis(const float3& eye, const float3& target, const float3& up) {
    float3 back = eye - target;                     // Filament 相机朝 -Z 看，所以"后"= eye-target
    if (!(length(back) > 1e-6f)) {
        back = float3{ 0.0f, 0.0f, 1.0f };
    }
    back = normalize(back);
    float3 right = cross(up, back);
    if (!(length(right) > 1e-6f)) {                 // up 和视线平行时的兜底
        right = cross(float3{ 0.0f, 1.0f, 0.0f }, back);
    }
    right = normalize(right);
    return mat3f{ right, cross(back, right), back };
}

// 两帧相机基之间的角速度（轴角提取）：
//   dR = R_now * R_prev^T            世界空间的增量旋转
//   trace(dR) = 1 + 2cos(t)          反对称部分 |v| = 2 sin(t)，方向就是转轴
float3 cameraAngularVelocity(const mat3f& now, const mat3f& prev, float dt) {
    if (!(dt > 0.0f)) {
        return float3{};
    }
    const mat3f  dR = now * transpose(prev);
    const float3 v{ dR[2].y - dR[1].z, dR[0].z - dR[2].x, dR[1].x - dR[0].y };
    const float  s2 = length(v);                                     // 2|sin t|
    if (!(s2 > 1e-5f)) {                                             // 没动 -> 正好是零
        return float3{};
    }
    const float  c2 = 0.5f * (dR[0].x + dR[1].y + dR[2].z - 1.0f);   // cos t
    const float  t  = std::atan2(0.5f * s2, c2);
    return (v / s2) * (t / dt);
}

// ---------------------------------------------------------------------------
// 每帧推进一次乳摇
//
//   1. 上下抛动（可选）：把根节点整体按 A*sin(2*pi*f*t) 上下搬
//   2. 读胸骨的世界位置 -> 差分出速度 / 加速度 -> 一阶低通
//  2b. 相机也在动的话，算出"相机参考系在胸骨处的加速度"（扔视角也会晃）
//   3. a_eff = 重力 - 相对加速度 + 用户脉冲，转到骨头坐标系
//   4. 固定子步长积分 2 个自由度的阻尼弹簧
//   5. 把角度写回关节的局部旋转，让 Animator 重算骨骼矩阵（蒙皮就动了）
// ---------------------------------------------------------------------------
void jiggleUpdate(Engine* engine, Model& m, Jiggle& j,
        const ui::JiggleControls& c, float dt,
        const float3& camEye, const mat3f& camRot) {
    if (!j.ready || dt <= 0.0f) {
        return;
    }
    TransformManager& tm = engine->getTransformManager();

    // ---- 参数（面板改了立刻生效）----
    const float maxAngle = c.maxAngleDeg * kPi / 180.0f;
    const float arm      = std::max(c.armLength, 1e-4f);
    const float w0       = kTwoPi * std::max(c.freqHz, 0.01f);
    const float kSpring  = w0 * w0;
    const float cDamp    = 2.0f * c.damping * w0;
    const int   substeps = std::min(std::max(c.substeps, 1), 16);
    const float h        = dt / static_cast<float>(substeps);

    j.simTime += dt;

    // ---- 1. 上下抛动：搬的是整个模型的根节点 ----
    {
        const mat4f cur = tm.getTransform(j.rootInstance);
        float dy = 0.0f;
        if (c.throwOn) {
            dy = c.throwAmp * std::sin(kTwoPi * c.throwFreq * j.simTime);
            mat4f base;
            if (!j.rootHaveBase || !sameMatrix(cur, j.rootLastWritten)) {
                base = cur;              // 没有别人动过它（或动画刚写过）-> 以当前值为基
                j.rootBase     = base;
                j.rootHaveBase = true;
            } else {
                base = j.rootBase;       // 还是我们上次写的那份 -> 用缓存的基，避免浮点漂移
            }
            const mat4f off  = mat4f::translation(float3{ 0.0f, dy, 0.0f });
            const mat4f next = off * base;
            tm.setTransform(j.rootInstance, next);
            j.rootOffset       = off;
            j.rootLastWritten  = next;
            j.rootOffsetActive = true;
        } else if (j.rootOffsetActive) {
            // 关掉抛动：把模型放回原位
            if (!j.rootHaveBase || sameMatrix(cur, j.rootLastWritten)) {
                tm.setTransform(j.rootInstance, j.rootBase);
            } else {
                tm.setTransform(j.rootInstance, cur * inverse(j.rootOffset));
            }
            j.rootOffsetActive = false;
        }
        j.throwOffsetY = dy;
    }

    // ---- 2. 胸骨的世界位置 -> 速度 -> 加速度 ----
    const mat4 chestWorld = tm.getWorldTransformAccurate(j.chestInstance);
    const float3 chestPos = translationOf(chestWorld);

    if (!j.havePrev) {
        j.prevChestPos = chestPos;
        j.prevChestVel = float3{};
        j.filtAccel    = float3{};
        j.havePrev     = true;
    } else {
        float3 vel = (chestPos - j.prevChestPos) / dt;
        float3 acc = (vel - j.prevChestVel) / dt;
        // 帧长抖动 / 贴图卡顿会让差分炸出很大的尖峰，先夹一下再低通
        const float maxAcc = 500.0f;
        if (length(acc) > maxAcc) {
            acc = normalize(acc) * maxAcc;
        }
        const float tau = 0.03f;                       // 低通时间常数（秒）
        const float k   = dt / (tau + dt);
        j.filtAccel += (acc - j.filtAccel) * k;
        j.prevChestPos = chestPos;
        j.prevChestVel = vel;
    }
    j.chestAccelMag = length(j.filtAccel);

    // ---- 2b. 观察系（相机）也在动 ----
    //
    // 视角也是"参考系"。手一甩，画面里的模型是在加速的 —— 只是它不是真的在动。
    // 想让它跟着甩的方向晃，就得把**相机参考系在胸骨处的加速度**也算进来：
    //
    //     a_cam = 眼位置加速度 + 角加速度 x rho + 角速度 x (角速度 x rho)
    //
    // （rho = 胸骨世界位置 - 眼位置。模型相对相机不动，所以没有科氏项。）
    // 于是"相对加速度" = 胸骨加速度 - a_cam，两种驱动就统一成一句话：
    //   * 抛动模型：相机不动 -> 只剩胸骨那一项（本来是纯物理）
    //   * 甩视角  ：胸骨不动 -> 只剩相机那一项（这是**凭空**加的效果，为的是手感）
    // 相机静止时这一整块的每一项都**正好是零**（角速度提取对 dR=I 返回 0），
    // 所以不甩视角的截图基线和加这个功能之前逐字节相同。
    //
    // 注意这一整块是**二阶差分**，对帧长抖动很敏感：所以
    //   * 前两帧只填状态、不做差分（不然第 2 帧会凭空冒一个很大的起步尖峰）；
    //   * 结果先夹住再低通；
    //   * 用完再过高通（只认突变，见文件头）。
    {
        if (j.havePrevCam == 0) {
            j.prevCamEye   = camEye;
            j.prevCamRot   = camRot;
            j.prevCamVel   = float3{};
            j.prevCamOmega = float3{};
            j.filtCamAccel = float3{};
            j.camAccelSlow = float3{};
            j.havePrevCam  = 1;
        } else {
            const float3 omega   = cameraAngularVelocity(camRot, j.prevCamRot, dt);
            const float3 camVel  = (camEye - j.prevCamEye) / dt;

            // 第 2 帧：只把"真实速度 / 真实角速度"记下来。这一帧还不能做二阶差分
            // （prevCamVel 还是 0，算出来的 eyeAcc = camVel/dt 是个假的巨值）。
            if (j.havePrevCam >= 2) {
                float3 eyeAcc = (camVel - j.prevCamVel) / dt;
                float3 alpha  = (omega - j.prevCamOmega) / dt;

                // 鼠标一甩 / 窗口卡一下都能差分出巨大的尖峰，先夹住再低通
                const float maxCam = 150.0f;               // 真实手速的量级在个位到几十
                if (length(eyeAcc) > maxCam) { eyeAcc = normalize(eyeAcc) * maxCam; }
                if (length(alpha)  > maxCam) { alpha  = normalize(alpha)  * maxCam; }

                const float3 rho = chestPos - camEye;      // 相机 -> 胸骨
                float3 acc = eyeAcc + cross(alpha, rho) + cross(omega, cross(omega, rho));
                if (length(acc) > maxCam) { acc = normalize(acc) * maxCam; }

                // 高通：只留"变化"那部分，把匀速拖动带来的恒定偏置滤掉（见文件头）。
                // 缓慢分量自己也是一个低通，时间常数比它大得多。
                j.camAccelSlow += (acc - j.camAccelSlow) * (dt / (kCamHighPassTau + dt));
                const float3 accTransient = acc - j.camAccelSlow;

                const float tau = 0.03f;                   // 和胸骨那条同款低通
                j.filtCamAccel += (accTransient - j.filtCamAccel) * (dt / (tau + dt));
            } else {
                j.filtCamAccel = float3{};
                j.camAccelSlow = float3{};
            }

            j.prevCamEye   = camEye;
            j.prevCamVel   = camVel;
            j.prevCamOmega = omega;
            j.havePrevCam  = 2;
        }
        j.prevCamRot  = camRot;
        j.camAccelMag = length(j.filtCamAccel);
    }

    // ---- 3. 驱动坐标系（每根骨一份）----
    // 驱动坐标系 = 胸骨当前的世界旋转 * 骨头绑定姿态的局部旋转。
    // 用它（而不是骨头"当前"的旋转）有两个好处：
    //   * 不会形成"自己驱动自己"的反馈；
    //   * 角度小的时候和真实物理几乎没差别。身体转动（动画）照样跟得上。
    const mat3f chestRot = rotationOf(chestWorld);
    std::vector<mat3f> drive(j.bones.size());
    for (size_t i = 0; i < j.bones.size(); ++i) {
        drive[i] = chestRot * j.bones[i].bindLocalRot;
    }

    // ---- 4. 用户脉冲：空格 / 面板按钮 -> 一次"有效加速度"的冲击 ----
    //
    // 方向必须**垂直于骨头本身**：沿骨头轴（局部 +Y）的加速度一点都不产生扭矩
    // （tau = r_com x F，F 与 r_com 平行时叉乘为零）。这具骨架的乳房骨几乎是横着
    // 长的，世界 X 方向的推力大半落在骨头轴上 -- 不投影掉的话"踹一脚"几乎不动。
    if (c.jiggleOn && c.requestImpulse) {
        // 交替左右方向，让 2 个自由度都动起来（纯一个轴看着太"机关"）
        const float  sign  = (j.impulseCount % 2 == 0) ? 1.0f : -1.0f;
        const float3 world = normalize(float3{ sign, 0.0f, sign * 0.35f });
        for (size_t i = 0; i < j.bones.size(); ++i) {
            // 骨头轴（局部 +Y）在世界空间的方向 = 驱动矩阵的第 2 列
            const float3 axis = drive[i][1];
            const float3 perp = world - axis * dot(world, axis);
            const float  len  = length(perp);
            j.bones[i].impulseDir = (len > 1e-4f) ? perp / len : float3{ 1.0f, 0.0f, 0.0f };
        }
        j.impulseAmount += c.impulse;
        ++j.impulseCount;
    }
    // 指数衰减（时间常数 70 ms）：作用得像"推一把"而不是"持续使劲"
    j.impulseAmount *= std::exp(-dt / 0.07f);

    // ---- 5. 有效加速度 -> 骨头坐标系 ----
    // "相对加速度" = 胸骨加速度 - 相机项 x 灵敏度。
    // 相机项先过一道死区（--cam-thresh）：幅值比它小的当"没动"，
    // 免得手抖 / 慢慢拖也给出一点点晃动。
    float3 camTerm = j.filtCamAccel;
    if (c.camThresh > 0.0f) {
        const float mag = length(camTerm);
        camTerm = (mag > c.camThresh) ? camTerm * (1.0f - c.camThresh / mag) : float3{};
    }
    // 灵敏度是 0 时这一项**正好是零**（纯乘法），所以不甩视角 / 不用这个功能时
    // 结果和加它之前逐位相同。
    const float3 relAccel  = j.filtAccel - camTerm * c.camDrive;
    const float3 baseAccel = float3{ 0.0f, -c.gravity, 0.0f } - relAccel;

    std::vector<float3> aLocal(j.bones.size());
    for (size_t i = 0; i < j.bones.size(); ++i) {
        const float3 aeff = baseAccel + j.bones[i].impulseDir * j.impulseAmount;
        aLocal[i] = transpose(drive[i]) * aeff;
    }

    // ---- 6. 固定子步长积分 ----
    //
    // 注意"乳摇关掉了"这一支：这里**不是**直接 return，而是把角度清零后照样走
    // 第 7 步的写回。因为第 7 步写的是"基姿态 * 偏移(0) = 基姿态"，等于把我们
    // 之前注入的旋转干净地撤掉；而抛动（第 1 步）不受影响 -- 于是"乳摇开/关"
    // 就是一组干净的同帧对照：模型照样上下抛，乳房一个晃一个不晃。
    if (!c.jiggleOn) {
        for (SpringBone& b : j.bones) {
            b.thetaX = b.thetaZ = b.omegaX = b.omegaZ = 0.0f;
        }
    } else {
        for (int s = 0; s < substeps; ++s) {
            for (size_t i = 0; i < j.bones.size(); ++i) {
                SpringBone& b = j.bones[i];
                const float3 al = aLocal[i];
                // 这根骨自己的频率（头发链：梢部更软更慢）。
                // freqScale == 1 时 kb/cb 就是原来的 kSpring/cDamp，逐位相同。
                const float wk = w0 * b.freqScale;
                const float kb = (b.freqScale == 1.0f) ? kSpring : wk * wk;
                const float cb = (b.freqScale == 1.0f) ? cDamp   : 2.0f * c.damping * wk;
                // 摆锤：绕局部 X 的角加速度取 a_local.z，绕局部 Z 的取 -a_local.x
                // （r_com = (0, r, 0) 时 tau = r_com x F）
                const float ax = -kb * b.thetaX - cb * b.omegaX
                               + (al.z / arm) * c.gain * b.gain;
                const float az = -kb * b.thetaZ - cb * b.omegaZ
                               - (al.x / arm) * c.gain * b.gain;
                b.omegaX += ax * h;
                b.omegaZ += az * h;
                b.thetaX += b.omegaX * h;
                b.thetaZ += b.omegaZ * h;

                // 限位：越界夹回并把朝外的速度吃掉大半（不然会"贴住限位发抖"）
                // 头发链的 limitScale = 1/链长，于是限位是"整条链的总弯曲"。
                const float lim = maxAngle * b.limitScale;
                if (b.thetaX >  lim) { b.thetaX =  lim; if (b.omegaX > 0.0f) { b.omegaX *= -0.2f; } }
                if (b.thetaX < -lim) { b.thetaX = -lim; if (b.omegaX < 0.0f) { b.omegaX *= -0.2f; } }
                if (b.thetaZ >  lim) { b.thetaZ =  lim; if (b.omegaZ > 0.0f) { b.omegaZ *= -0.2f; } }
                if (b.thetaZ < -lim) { b.thetaZ = -lim; if (b.omegaZ < 0.0f) { b.omegaZ *= -0.2f; } }
            }
        }
    }

    // ---- 7. 写回关节局部旋转 ----
    for (SpringBone& b : j.bones) {
        const mat4f cur = tm.getTransform(b.instance);
        mat4f base;
        if (!b.haveBase || !sameMatrix(cur, b.lastWritten)) {
            // 有动画在写这根骨（或者第一帧）-> 把它当成新的基姿态
            base = cur;
            b.baseLocal = base;
            b.haveBase  = true;
        } else {
            base = b.baseLocal;
        }
        // 偏移 = 绕局部 X 的 thetaX 再绕局部 Z 的 thetaZ（小角度下顺序无所谓）
        const quatf q = quatf::fromAxisAngle(float3{ 1.0f, 0.0f, 0.0f }, b.thetaX) *
                        quatf::fromAxisAngle(float3{ 0.0f, 0.0f, 1.0f }, b.thetaZ);
        const mat4f offset = mat4f(q);
        const mat4f next   = base * offset;
        tm.setTransform(b.instance, next);
        b.lastOffset  = offset;
        b.lastWritten = next;
        b.haveWritten = true;
    }

    // ---- 8. 让 gltfio 重算骨骼矩阵（这一步不做，上面全白改）----
    if (m.animator != nullptr) {
        m.animator->updateBoneMatrices();
    }
}

// ---------------------------------------------------------------------------
// 按包围盒摆相机（和 anim_main.cpp 里那份相同）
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

    float3 half = aabb.extent();      // Aabb::extent() 返回的是**半**尺寸
    if (!(length(half) > 0.0f)) {
        half = float3{ 0.5f };
    }

    const float3 dir   = normalize(float3{ 0.55f, 0.42f, 1.0f });   // 3/4 视角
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
            // 竖直方向用**官方默认值**（+）：鼠标往下拽 = 相机往下走 = 画面里的东西往上走。
            //   （取负号那版是"抓住物体拖"：往下拽物体跟着往下走 —— 主 exe 用的是那版。）
            //   官方约定（OrbitManipulator.h:113 起）：
            //       delta_phi = (mGrabWinY - y) * orbitSpeed.y     竖直，相机跟着鼠标走
            //   Win32 的 y 轴向下，所以**正号** = 相机跟手 = 往下拽画面往上走。
            .orbitSpeed(0.01f, 0.01f)               // 默认值就是 (0.01, 0.01)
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
    const char* positional   = nullptr;
    Screenshot  shot;
    int         framesLimit  = 0;
    bool        wantHidden   = false;
    bool        wantShow     = false;
    int         wantUi       = -1;      // -1 = 没给（默认跟 --shot 走）
    float       fixedDt      = 0.0f;    // >0 = 定步长（秒），物理/动画只由帧号决定
    float       speed        = 1.0f;    // 有动画时的倍速
    const char* iblPrefix    = "assets/ibl/lightroom_14b/lightroom_14b";
    const char* wantL        = nullptr;
    const char* wantR        = nullptr;
    const char* wantChest    = nullptr;
    int         impulseFrame  = -1;     // 第 N 帧自动发一次脉冲（回归用）
    int         impulsePeriod = 0;      // 每 N 帧发一次（0 = 关）
    int         logAngles     = 0;      // 每 N 帧把摆动状态打到控制台（无头验证用）
    bool        hairMode      = false;  // --hair：把最深的一条关节链当头发甩
    bool        limitGiven    = false;  // --limit 给过没有（头发模式要换默认值）
    bool        camDriveGiven = false;  // --cam-drive 给过没有（同上）

    // 面板默认值就在 ui::JiggleControls 里（ui.h），命令行只会去改它 --
    // 这样"面板显示的数字"和"真实生效的参数"永远是同一份。
    ui::JiggleControls ctl;

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(a, "--shot-frame") == 0 && i + 1 < argc) {
            shot.atFrame = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(a, "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--dt") == 0 && i + 1 < argc) {
            // 定步长：第 N 帧的物理时间**永远**是 N*dt，和墙上时间无关。
            // 这是 --shot 能当回归基线的前提（不然两次跑必然不同）。
            fixedDt = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--speed") == 0 && i + 1 < argc) {
            speed = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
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
        } else if (std::strcmp(a, "--ibl") == 0 && i + 1 < argc) {
            iblPrefix = argv[++i];
        } else if (std::strcmp(a, "--bone-l") == 0 && i + 1 < argc) {
            wantL = argv[++i];
        } else if (std::strcmp(a, "--bone-r") == 0 && i + 1 < argc) {
            wantR = argv[++i];
        } else if (std::strcmp(a, "--chest") == 0 && i + 1 < argc) {
            wantChest = argv[++i];
        } else if (std::strcmp(a, "--no-jiggle") == 0) {
            ctl.jiggleOn = false;
        } else if (std::strcmp(a, "--hair") == 0) {
            // 头发模式：不找左右乳房骨，改把"最深的一条关节链"当头发
            hairMode = true;
        } else if (std::strcmp(a, "--jiggle") == 0) {
            ctl.jiggleOn = true;
        } else if (std::strcmp(a, "--freq") == 0 && i + 1 < argc) {
            ctl.freqHz = std::max(0.01f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--damping") == 0 && i + 1 < argc) {
            ctl.damping = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--gain") == 0 && i + 1 < argc) {
            ctl.gain = static_cast<float>(std::atof(argv[++i]));
        } else if (std::strcmp(a, "--arm") == 0 && i + 1 < argc) {
            ctl.armLength = std::max(1e-3f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--limit") == 0 && i + 1 < argc) {
            ctl.maxAngleDeg = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            limitGiven      = true;
        } else if (std::strcmp(a, "--gravity") == 0 && i + 1 < argc) {
            ctl.gravity = static_cast<float>(std::atof(argv[++i]));
        } else if (std::strcmp(a, "--substeps") == 0 && i + 1 < argc) {
            ctl.substeps = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--throw") == 0) {
            ctl.throwOn = true;
        } else if (std::strcmp(a, "--no-throw") == 0) {
            ctl.throwOn = false;
        } else if (std::strcmp(a, "--throw-amp") == 0 && i + 1 < argc) {
            ctl.throwAmp = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--throw-freq") == 0 && i + 1 < argc) {
            ctl.throwFreq = std::max(0.01f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--impulse") == 0 && i + 1 < argc) {
            ctl.impulse = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--impulse-frame") == 0 && i + 1 < argc) {
            impulseFrame = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--impulse-period") == 0 && i + 1 < argc) {
            impulsePeriod = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--log-angles") == 0 && i + 1 < argc) {
            logAngles = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(a, "--skew") == 0 && i + 1 < argc) {
            ctl.skew = static_cast<float>(std::atof(argv[++i]));
        } else if (std::strcmp(a, "--cam-drive") == 0 && i + 1 < argc) {
            ctl.camDrive   = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
            camDriveGiven  = true;
        } else if (std::strcmp(a, "--cam-shake") == 0 && i + 1 < argc) {
            ctl.camShakeOn  = true;
            ctl.camShakeDeg = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--cam-shake-hz") == 0 && i + 1 < argc) {
            ctl.camShakeHz = std::max(0.01f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--cam-thresh") == 0 && i + 1 < argc) {
            ctl.camThresh = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--msaa") == 0 && i + 1 < argc) {
            // Filament 的 MSAA 只认 1/2/4/8，这里 0 或 1 一律当"关"
            const int n = std::atoi(argv[++i]);
            ctl.msaa        = (n > 1);
            ctl.msaaSamples = (n >= 8) ? 8 : 4;
        } else if (std::strcmp(a, "--no-shadow") == 0) {
            ctl.shadows = false;
        } else if (std::strcmp(a, "--shadow") == 0) {
            ctl.shadows = true;
        } else if (std::strcmp(a, "--no-cam-shake") == 0) {
            ctl.camShakeOn = false;
        } else if (a[0] != '-') {
            positional = a;
        }
    }

    // 头发模式：限位在这里是"整条链的总弯曲"，默认给大一点
    //（乳摇那边 22° 是"单根骨"的，量纲不一样）
    if (hairMode && !limitGiven) {
        ctl.maxAngleDeg = 40.0f;
    }
    // 头发是一条链，弯曲会累加；同样的灵敏度看起来比乳摇猛。
    // 这里给个略大的默认值：轻拖 ~8 度、猛甩到 40 度封顶。
    if (hairMode && !camDriveGiven) {
        ctl.camDrive = 0.035f;
    }

    // --shot 默认走定步长（1/60 秒/帧）：截图基线必须是可复现的
    if (shot.path != nullptr && fixedDt <= 0.0f) {
        fixedDt = 1.0f / 60.0f;
        std::printf("[jiggle] --shot 默认用定步长 1/60 秒/帧（可加 --dt <秒> 覆盖）\n");
    }

    // --shot 照样建真窗口（Filament 的 swapchain 必须挂在原生窗口上），但默认不显示
    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);
    ctl.showPanel = (wantUi >= 0) ? (wantUi != 0) : (shot.path == nullptr);

    const char* modelPath = positional ? positional : "assets/models/Boob.glb";
    const std::wstring title = std::wstring(L"ModelViewer-Jiggle - ") +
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

    // ImGui（面板）。建不出来不致命：下面所有 UI 代码都会被 ready() 挡住。
    ui::UiLayer uiLayer;
    const bool uiOk = uiLayer.create(engine, hwnd);
    if (uiOk) {
        gUi    = &uiLayer;
        gUiCtl = &ctl;
        uiLayer.setDisplaySize(gWidth, gHeight);
    } else {
        ctl.showPanel = false;
        std::fprintf(stderr, "[warn] 面板不可用（materials/uiBlit.filamat 没找到？），继续跑\n");
    }

    std::printf("\n========================================================\n");
    std::printf(" ModelViewer-Jiggle -- 骨骼注入乳摇最小例子\n");
    std::printf("========================================================\n");
    std::printf(" 窗口 + Engine                             [OK]\n");
    std::printf(" IBL 环境光 + 天空盒                        [%s]\n", envOk ? "OK" : "FAIL");
    std::printf(" ImGui 控制面板                            [%s]\n", uiOk ? "OK" : "FAIL");

    // 内容
    Model model;
    if (!loadModel(engine, scene, modelPath, model)) {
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

    const size_t animCount = model.animator ? model.animator->getAnimationCount() : 0;
    if (animCount == 0) {
        std::printf(" [anim]     这个模型没有动画（0 条）-- 乳摇的驱动只用"
                    "抛动 / 脉冲，不需要动画\n");
    } else {
        float longest = 0.0f;
        for (size_t i = 0; i < animCount; ++i) {
            longest = std::max(longest, model.animator->getAnimationDuration(i));
        }
        std::printf(" [anim]     有 %zu 条动画，全部一起循环播（最长 %.2f 秒）\n",
                animCount, static_cast<double>(longest));
    }

    // 乳摇：找骨头 + 建状态
    Jiggle jiggle;
    jiggle.ready = jiggleSetup(engine, model, wantL, wantR, wantChest, hairMode, jiggle);
    if (jiggle.ready && !hairMode) {
        // 左右错开：两个自由度乘上 (1 -/+ skew)，看起来更像有机体
        jiggle.bones[0].gain = 1.0f - ctl.skew;
        jiggle.bones[1].gain = 1.0f + ctl.skew;
    } else if (!jiggle.ready) {
        std::printf(" [乳摇]     没有可注入的骨骼，这个 exe 退化成普通查看器\n");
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
    gHomeBookmark = gManipulator->getCurrentBookmark();

    std::printf(" [相机]     eye=(%.3f %.3f %.3f) target=(%.3f %.3f %.3f) 距离=%.3f\n",
            camHomeEye.x, camHomeEye.y, camHomeEye.z,
            camHomeTarget.x, camHomeTarget.y, camHomeTarget.z, camDistance);
    if (jiggle.ready) {
        const char* tag = hairMode ? "[头发]" : "[乳摇]";
        std::printf(" %s     %s   固有频率 %.2f Hz   阻尼比 %.2f   力臂 %.4f\n",
                tag,
                ctl.jiggleOn ? "开" : "关",
                static_cast<double>(ctl.freqHz), static_cast<double>(ctl.damping),
                static_cast<double>(ctl.armLength));
        std::printf("            限位 %.0f 度（%s）   子步 %d   重力 %.2f   增益 %.2f   错开 %.2f\n",
                static_cast<double>(ctl.maxAngleDeg),
                hairMode ? "整条链的总弯曲" : "单根骨",
                ctl.substeps,
                static_cast<double>(ctl.gravity), static_cast<double>(ctl.gain),
                static_cast<double>(ctl.skew));
        std::printf("            抛动 %s（幅度 %.4f，频率 %.2f Hz）   脉冲强度 %.2f\n",
                ctl.throwOn ? "开" : "关", static_cast<double>(ctl.throwAmp),
                static_cast<double>(ctl.throwFreq), static_cast<double>(ctl.impulse));
    }
    std::printf(" [用法]     modelviewer_jiggle.exe [<model.glb>] [--bone-l b_L --bone-r b_R --chest Bone]\n");
    std::printf("                               [--freq F --damping Z --gain G --arm R --limit DEG]\n");
    std::printf("                               [--gravity G --substeps N] [--no-jiggle] [--hair]\n");
    std::printf("                               [--throw --throw-amp A --throw-freq HZ] [--impulse I]\n");
    std::printf("                               [--impulse-frame N | --impulse-period K] [--skew S]\n");
    std::printf("                               [--log-angles K 每 K 帧打印摆动角度] [--dt <秒> 定步长]\n");
    std::printf("                               [--cam-drive G 视角驱动灵敏度] [--cam-shake DEG --cam-shake-hz HZ]\n");
    std::printf("                               [--cam-thresh T 视角晃动死区（小于它当没动）]\n");
    std::printf("                               [--msaa N（0 = 关）--no-shadow]\n");
    std::printf("                               [--shot out.bmp] [--shot-frame N] [--frames N]\n");
    std::printf("                               [--size 900x700] [--show | --hidden] [--ui | --no-ui]\n");
    std::printf(" [鼠标]     左键旋转   右键平移   滚轮推拉   R 复位视角   ESC 退出\n");
    std::printf(" [键盘]     空格 = 踹一脚（脉冲）   J = 开关乳摇   F1 = 面板\n");
    std::printf("========================================================\n\n");
    std::fflush(stdout);

    // ------------------------------------------------------------------
    // 帧循环
    // ------------------------------------------------------------------
    MSG msg = {};
    uint64_t frameCount = 0;
    float    animTime   = 0.0f;
    float    frameMsSmooth = 0.0f;
    int      uiWidth  = gWidth;
    int      uiHeight = gHeight;
    double   lastFrameMs = nowMs();
    double   hiddenShotWaitStartMs = -1.0;
    double   runStartMs = nowMs();

    // 观察系驱动的输入：相机基 / 眼位置。循环里每帧填，stepSimulation 按引用读
    //（lambda 在循环外面定义，所以这两个得先声明在循环外面）。
    float3   camEyeNow{};
    mat3f    camRotNow{};
    float    camShakeTime  = 0.0f;
    uint64_t skippedFrames = 0;   // beginFrame 返回 false 的次数（隐藏窗口下会有，见下面注释）
    // 出帧 / 跳帧各自花掉的墙钟时间（用来把"跳帧等待"从渲染耗时里摘干净）
    double   renderedMsSum = 0.0;
    double   skippedMsSum  = 0.0;

    // 画质：面板 / 命令行改过才重新 apply。初始值就是出厂设置（4x MSAA + PCF 阴影），
    // 所以"没动过"时下面那段一次都不跑 —— `--shot` 的截图基线和以前逐位相同。
    bool     appliedMsaa        = true;
    int      appliedMsaaSamples = 4;
    bool     appliedShadows     = true;

    // ------------------------------------------------------------------
    // 一步仿真（动画 -> 乳摇注入 -> 刷新骨骼矩阵）
    //
    // ★ 这一整块**只在 beginFrame 成功之后**才调用，这是刻意的：
    //   隐藏窗口时 beginFrame 会时不时返回 false（那一帧什么都没画出来），
    //   如果物理放在它前面，那些空转的帧也会推进弹簧，于是"第 N 帧的角度"
    //   就不再只由帧号决定（同一份 --shot 命令两次跑出来的图会飘）。
    //   贴着出帧成功调用之后，一次仿真 == 一张画面，定步长才真的可复现。
    // ------------------------------------------------------------------
    auto stepSimulation = [&](float simDt) {
        if (animCount > 0) {
            if (fixedDt > 0.0f) {
                animTime = static_cast<float>(frameCount) * fixedDt * speed;
            } else {
                animTime += simDt * speed;
            }
        }

        // 脉冲的两个自动触发口（回归 / 演示用）
        if (impulseFrame >= 0 && frameCount == static_cast<uint64_t>(impulseFrame)) {
            ctl.requestImpulse = true;
        }
        if (impulsePeriod > 0 && frameCount > 0 &&
            (frameCount % static_cast<uint64_t>(impulsePeriod)) == 0) {
            ctl.requestImpulse = true;
        }

        if (ctl.requestReset) {
            ctl.requestReset = false;
            jiggleReset(jiggle);
        }

        // 演示用的"晃视角"只在**出帧**的时候推进（一次一帧），
        // 于是相机的位移和物理用的 dt 严格一致（跳帧也不会虚增驱动）。
        if (ctl.camShakeOn && ctl.camShakeDeg > 0.0f) {
            camShakeTime += simDt;
        }

        if (animCount > 0 && model.animator != nullptr) {
            // applyAnimation 的索引约定照抄官方：== 条数 = 全部一起播
            for (size_t i = 0; i < animCount; ++i) {
                model.animator->applyAnimation(i, animTime);
            }
        }

        if (jiggle.ready) {
            // 抛动照跑（跟乳摇开关无关），乳摇开着才真的推弹簧。见 jiggleUpdate 的注释。
            jiggleUpdate(engine, model, jiggle, ctl, simDt, camEyeNow, camRotNow);
        } else if (animCount > 0 && model.animator != nullptr) {
            model.animator->updateBoneMatrices();   // 没找到骨头也要保证蒙皮是新的
        }
        ctl.requestImpulse = false;

        // ---- 无头验证用的数值通道：把摆动状态打到控制台 ----
        if (logAngles > 0 && jiggle.ready && frameCount % static_cast<uint64_t>(logAngles) == 0) {
            const float rad2deg = 180.0f / kPi;
            if (hairMode) {
                std::printf("[hair] 帧 %-4llu t=%.3f", static_cast<unsigned long long>(frameCount),
                        static_cast<double>(jiggle.simTime));
                for (const SpringBone& b : jiggle.bones) {
                    std::printf("  %s=(%+6.2f %+6.2f)", b.name.c_str(),
                            static_cast<double>(b.thetaX * rad2deg),
                            static_cast<double>(b.thetaZ * rad2deg));
                }
                std::printf("  相机加速度=%.3f  抛动=%+.4f\n",
                        static_cast<double>(jiggle.camAccelMag),
                        static_cast<double>(jiggle.throwOffsetY));
            } else {
                std::printf("[jiggle] 帧 %-4llu t=%.3f  左=(%+7.2f %+7.2f) 度  右=(%+7.2f %+7.2f) 度  "
                            "胸加速度=%.3f  相机加速度=%.3f  抛动=%+.4f\n",
                        static_cast<unsigned long long>(frameCount),
                        static_cast<double>(jiggle.simTime),
                        static_cast<double>(jiggle.bones[0].thetaX * rad2deg),
                        static_cast<double>(jiggle.bones[0].thetaZ * rad2deg),
                        static_cast<double>(jiggle.bones[1].thetaX * rad2deg),
                        static_cast<double>(jiggle.bones[1].thetaZ * rad2deg),
                        static_cast<double>(jiggle.chestAccelMag),
                        static_cast<double>(jiggle.camAccelMag),
                        static_cast<double>(jiggle.throwOffsetY));
            }
            std::fflush(stdout);
        }
    };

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

        // ---- 时间步长先算（下面相机的演示晃动也要按它推进）----
        const double nowFrameMs = nowMs();
        const float dt = static_cast<float>((nowFrameMs - lastFrameMs) * 0.001);
        lastFrameMs = nowFrameMs;

        // ------------------------------------------------------------------
        // 本帧仿真步长：给了 --dt 就用定步长（物理只由帧号决定），
        // 否则用真实帧长。卡顿时别让弹簧一步跳太远。
        // ------------------------------------------------------------------
        float simDt = (fixedDt > 0.0f) ? fixedDt : dt;
        if (simDt > 0.25f) {
            simDt = 0.25f;
        }

        // ---- 相机姿态来自轨道操纵器（面板勾了"晃视角"就再叠一层演示晃动）----
        float3 camEye, camTarget, camUp;
        gManipulator->getLookAt(&camEye, &camTarget, &camUp);

        if (ctl.camShakeOn && ctl.camShakeDeg > 0.0f) {
            // 程序自己把视角左右晃起来（绕目标转），等价于手动甩视角。
            // 有这个"自动甩"才能不用鼠标演示 / 回归验证视角驱动。
            //
            // ★ camShakeTime **不在这里**推进：只在"确实出帧了"之后 +simDt
            //   （见下面的 stepSimulation）。因为隐藏窗口会跳帧，而相机块每个
            //   循环都跑、物理只跑出帧的那些帧 —— 在这里推进的话，两次"物理采样"
            //   之间相机会走好几步，可导数的 dt 只有一步，驱动被凭空放大几倍。
            const float rampRaw = std::min(1.0f, camShakeTime / 1.0f);
            // smoothstep 渐入：不然 t=0 时角速度是"跳变"的，会凭空造一个起步尖峰
            // （手拖不会这样 —— 手指也是从静止开始加速的）
            const float ramp = rampRaw * rampRaw * (3.0f - 2.0f * rampRaw);
            const float ang = ctl.camShakeDeg * (kPi / 180.0f) * ramp
                            * std::sin(kTwoPi * ctl.camShakeHz * camShakeTime);
            float3 rel = camEye - camTarget;
            rel = quatf::fromAxisAngle(float3{ 0.0f, 1.0f, 0.0f }, ang) * rel;    // 偏航
            const float3 view      = normalize(-rel);
            const float3 rightAxis = cross(view, float3{ 0.0f, 1.0f, 0.0f });
            if (length(rightAxis) > 1e-4f) {
                rel = quatf::fromAxisAngle(normalize(rightAxis), ang * 0.6f) * rel;  // 俯仰
            }
            camEye = camTarget + rel;
        }

        const float centerDist = length(camEye - camHomeTarget);
        const float camNear = std::max((centerDist - camRadius) * 0.1f, camRadius * 0.001f);
        const float camFar  = centerDist + camRadius * 4.0f;
        camera->setProjection(fovDeg, frameAspect, camNear, camFar);
        camera->lookAt(camEye, camTarget, camUp);

        // 相机基 + 眼位置留给乳摇（观察系驱动的输入，见 jiggleUpdate 第 2b 步）
        camEyeNow = camEye;
        camRotNow = cameraBasis(camEye, camTarget, camUp);

        // ---- 面板信息 ----
        {
            static double lastInfoMs = 0.0;
            const double infoMs = nowMs();
            if (infoMs - lastInfoMs > 200.0) {
                lastInfoMs = infoMs;
                frameMsSmooth = (frameMsSmooth <= 0.0f)
                        ? dt * 1000.0f
                        : frameMsSmooth * 0.8f + dt * 1000.0f * 0.2f;
                ui::JiggleControls::Info& info = ctl.info;
                info.frameMs    = frameMsSmooth;
                info.fps        = frameMsSmooth > 0.0f ? 1000.0f / frameMsSmooth : 0.0f;
                info.width      = gWidth;
                info.height     = gHeight;
                info.frameIndex = frameCount;
                info.joints     = jiggle.ready ? jiggle.bones.size() : 0;
                info.model      = baseNameOf(modelPath);
                info.ready      = jiggle.ready;
                info.boneL      = jiggle.ready ? jiggle.bones[0].name : "";
                info.boneR      = jiggle.ready ? jiggle.bones[1].name : "";
                info.chest      = jiggle.chestName;
                if (jiggle.ready) {
                    const float rad2deg = 180.0f / kPi;
                    info.thetaLx = jiggle.bones[0].thetaX * rad2deg;
                    info.thetaLz = jiggle.bones[0].thetaZ * rad2deg;
                    info.thetaRx = jiggle.bones[1].thetaX * rad2deg;
                    info.thetaRz = jiggle.bones[1].thetaZ * rad2deg;
                    info.omegaL  = std::sqrt(jiggle.bones[0].omegaX * jiggle.bones[0].omegaX +
                                             jiggle.bones[0].omegaZ * jiggle.bones[0].omegaZ) * rad2deg;
                    info.omegaR  = std::sqrt(jiggle.bones[1].omegaX * jiggle.bones[1].omegaX +
                                             jiggle.bones[1].omegaZ * jiggle.bones[1].omegaZ) * rad2deg;
                }
                info.chestAccel = jiggle.chestAccelMag;
                info.camAccel   = jiggle.camAccelMag;
                info.throwY     = jiggle.throwOffsetY;
                info.boundsMin[0] = model.bounds.min.x;
                info.boundsMin[1] = model.bounds.min.y;
                info.boundsMin[2] = model.bounds.min.z;
                info.boundsMax[0] = model.bounds.max.x;
                info.boundsMax[1] = model.bounds.max.y;
                info.boundsMax[2] = model.bounds.max.z;
                info.radius = camRadius;
            }
        }

        // 面板：必须在 beginFrame **之前** 跑完（ImGui 1.92 字体图集是懒烘的，
        // 放进 beginFrame 里提交不上，中文字模会全变灰块 -- 见 README 的坑）。
        if (uiOk && ctl.showPanel) {
            if (uiWidth != gWidth || uiHeight != gHeight) {
                uiWidth  = gWidth;
                uiHeight = gHeight;
                uiLayer.setDisplaySize(gWidth, gHeight);
            }
            uiLayer.render(simDt, [&ctl]() { ui::drawJigglePanel(ctl); });
        }

        // 画质：面板 / 命令行动过才重新 apply。排在这儿（面板之后、beginFrame 之前）
        // 是为了当帧就生效；也正因为"只有动过才 apply"，--shot 的基线一位不变。
        if (ctl.msaa != appliedMsaa || ctl.msaaSamples != appliedMsaaSamples) {
            View::MultiSampleAntiAliasingOptions msaaOpts;
            msaaOpts.enabled     = ctl.msaa;
            msaaOpts.sampleCount = static_cast<uint8_t>(ctl.msaaSamples);
            view->setMultiSampleAntiAliasingOptions(msaaOpts);
            appliedMsaa        = ctl.msaa;
            appliedMsaaSamples = ctl.msaaSamples;
        }
        if (ctl.shadows != appliedShadows) {
            view->setShadowingEnabled(ctl.shadows);
            appliedShadows = ctl.shadows;
        }

        if (renderer->beginFrame(swapChain)) {
            // 确实出帧了 -> 推进一次仿真（一次仿真 == 一张画面，见上面 stepSimulation 的注释）
            stepSimulation(simDt);

            renderer->render(view);

            if (uiOk && ctl.showPanel) {
                renderer->render(uiLayer.view());
            }

            // 截图：beginFrame 之后、endFrame 之前发出（到了 --shot-frame 那一帧）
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
            renderedMsSum += nowMs() - nowFrameMs;
        } else {
            // 这一帧被跳过（隐藏窗口时 beginFrame 会时不时返回 false，实测能到一半）。
            //
            // ★ 这里**不能**用 Sleep(1)：Windows 默认的时钟粒度约 15.6 ms，
            //   Sleep(1) 实际会睡满一整个节拍。跳帧多的时候，"每帧耗时"就被这些
            //   睡眠灌成好几倍 —— 同一份命令实测能在 4.8 ms 和 16.3 ms 之间反复
            //   横跳，全是这个睡眠造成的，跟渲染没关系。
            //   换成"最多等 1 ms，或者等到有消息"：照样让出 CPU，但不再虚增。
            ++skippedFrames;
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
            MsgWaitForMultipleObjectsEx(0, nullptr, 1, QS_ALLINPUT, 0);
            skippedMsSum += nowMs() - nowFrameMs;
            continue;
        }

        ++frameCount;

        if (framesLimit > 0 && frameCount >= framesLimit) {
            gRunning = false;
        }

        // 截图落盘后立刻退出：Filament 的清理里那句 FENCE_WAIT_FOR_EVER 会卡 8~11 秒，
        // 而我们该拿的东西（BMP）早就写完了。进程直接结束，资源交给操作系统回收。
        if (shot.path && shot.finished) {
            const double avg = 1000.0 * static_cast<double>(frameCount) /
                    std::max(1.0, nowMs() - runStartMs);
            const double renderedAvg = renderedMsSum / std::max(1.0, static_cast<double>(frameCount));
            std::printf("[shot] 完成，%llu 帧，平均 %.1f ms/帧（出帧 %.1f ms/帧，跳过 %llu 帧），"
                        "直接退出（跳过清理）\n",
                    static_cast<unsigned long long>(frameCount), avg, renderedAvg,
                    static_cast<unsigned long long>(skippedFrames));
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ------------------------------------------------------------------
    // 跑完的统计。跳帧数单独报：隐藏窗口下跳帧很正常（beginFrame 不出帧），
    // 它和渲染耗时无关，只影响"平均每帧"这个数。
    // ------------------------------------------------------------------
    {
        const double elapsedMs = nowMs() - runStartMs;
        const double renderedAvg = renderedMsSum / std::max(1.0, static_cast<double>(frameCount));
        const double skippedAvg  = (skippedFrames > 0)
                ? skippedMsSum / static_cast<double>(skippedFrames) : 0.0;
        std::printf("[frames] %llu 帧，跳帧 %llu，平均 %.1f ms/帧"
                    "（出帧 %.1f ms/帧，跳帧等待 %.1f ms/次）\n",
                static_cast<unsigned long long>(frameCount),
                static_cast<unsigned long long>(skippedFrames),
                elapsedMs / std::max(1.0, static_cast<double>(frameCount)),
                renderedAvg, skippedAvg);
        std::fflush(stdout);
    }

    // ------------------------------------------------------------------
    // 清理（顺序和 anim_main.cpp 一致：窗口排在 Engine::destroy 之前）
    // ------------------------------------------------------------------
    Stopwatch sw;
    ShowWindow(hwnd, SW_HIDE);

    gUi    = nullptr;
    gUiCtl = nullptr;
    if (uiOk) {
        uiLayer.destroy(engine);
    }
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
