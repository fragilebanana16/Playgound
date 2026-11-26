// ============================================================================
//  terrain_main.cpp —— modelviewer_terrain.exe：西安 3D 地形浏览器
//
//  目标：把"谷歌地球"的最小可玩内核做出来 —— 一张真实卫星影像铺在真实的
//  DEM 高程上，太阳投影，能环绕、能推拉、能贴地飞。数据全部来自本地文件，
//  运行时不访问网络。
//
//  数据（由 G:\data\xian\XianData.exe 生成，见 tools 说明）：
//    assets/xian/xian_height.r16   2048×1805 的 16 位高度图（0..65535 线性映射）
//    assets/xian/xian_ground.jpg   8192×7219 卫星影像（ESRI World Imagery, z14）
//    assets/xian/xian_meta.json    范围（经纬度）、高程 min/max、实际米跨度
//
//  ★ 单位约定：**1 世界单位 = 10 米**（kUnitsPerMeter = 0.1）。
//    西安框有 138 km × 122 km，若 1 单位 = 1 米：
//      * 深度缓冲 near/far 比值 6 万倍，远处地形会闪；
//      * 相机距离动辄十几万，float 精度也开始抖。
//    缩 10 倍后这些都不再是问题，代价是光照参数（shadowFar / 雾距离）
//    也要按"单位"给，不能按米给 —— 下面每个数值都标了换算。
//
//  为什么不做单块大网格：MeshBuilder 用 uint16 索引（65536 顶点上限），
//  2048×1805 的网格有 370 万顶点。这里按 240×240 四边形切块（每块 241² =
//  58081 顶点，刚好在 uint16 之内），共 9×8 = 72 块。
//
//  材质：materials/terrain.mat（lit + 一张 albedo 贴图 + roughness/metallic）
//  相机：camutils::Manipulator ORBIT —— 和 shadowlab / showroom 同一套手感。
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

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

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
#include <filament/Texture.h>
#include <filament/TextureSampler.h>
#include <filament/VertexBuffer.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <math/mat4.h>
#include <math/norm.h>      // packSnorm16
#include <math/quat.h>      // quatf::fromDirectedRotation
#include <math/vec3.h>
#include <math/vec4.h>

#include <utils/EntityManager.h>

#include "terrain_hud.h"
#include <imgui.h>

using namespace filament;
using namespace filament::math;
using namespace utils;

namespace {

// ---------------------------------------------------------------------------
// 全局（WndProc 是自由函数）
// ---------------------------------------------------------------------------
bool  gRunning   = true;
int   gWidth     = 1280;
int   gHeight    = 720;
bool  gWindowHidden = false;
bool  gShadowsOn = true;
bool  gFogOn     = true;

TerrainHud gHud;          // 独立 ImGui 层（地名/比例尺/面板）
bool       gHudReady = false;
Engine*    gEngine   = nullptr;   // 面板改太阳方向要用
bool       gShowLabels = true;
bool       gShowGrid   = true;
bool       gShowScale  = true;
bool       gShowPanel  = true;
Entity     gSunEntity{};
float      gSunElev = 35.0f;
float      gSunAzim = 35.0f;

camutils::Manipulator<float>* gManipulator = nullptr;
camutils::Bookmark<float>     gHomeBookmark{};
camutils::Bookmark<float>     gPresets[3]{};
bool  gHasPresets = false;
bool  gDragging   = false;

// 1 世界单位 = 10 米
constexpr float kUnitsPerMeter = 0.1f;

// ---------------------------------------------------------------------------
// 窗口
// ---------------------------------------------------------------------------
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 先把消息喂给 ImGui（它只填 IO，不画东西）
    if (gHudReady) {
        gHud.feedMessage(hwnd, msg, wParam, lParam);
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
        if (gHudReady) {
            gHud.setDisplaySize(gWidth, gHeight);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            gRunning = false;
        } else if (wParam == VK_F1) {
            gShowPanel = !gShowPanel;
        } else if (wParam == 'L') {
            gShowLabels = !gShowLabels;
        } else if (wParam == 'G') {
            gShowGrid = !gShowGrid;
        } else if (wParam == 'R' && gManipulator) {
            gManipulator->jumpToBookmark(gHomeBookmark);
        } else if (wParam >= '1' && wParam <= '3' && gManipulator && gHasPresets) {
            gManipulator->jumpToBookmark(gPresets[wParam - '1']);
        } else if (wParam == 'H') {
            gShadowsOn = !gShadowsOn;
        } else if (wParam == 'F') {
            gFogOn = !gFogOn;
        }
        return 0;
    case WM_CLOSE:
        gRunning = false;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    // 左键旋转 / 右键平移 / 滚轮推拉（同 shadowlab）
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (gHudReady && gHud.wantsMouse()) {
            return 0;          // 点在面板上，别让相机跟着转
        }
        if (gManipulator) {
            gManipulator->grabBegin(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
                    /* strafe = */ msg == WM_RBUTTONDOWN);
            gDragging = true;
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
            return 0;    // 自己发的隐式捕获通知，放行（见 shadowlab 的说明）
        }
        if (gManipulator && gDragging) {
            gManipulator->grabEnd();
            gDragging = false;
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (gHudReady && gHud.wantsMouse()) {
            return 0;
        }
        if (gManipulator) {
            const float notches =
                    static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
            gManipulator->scroll(0, 0, -notches);   // 负数 = 拉近
        }
        return 0;
    case WM_CONTEXTMENU:
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND createWindow(HINSTANCE hInstance, const wchar_t* title) {
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"TerrainWndClass";
    RegisterClassExW(&wc);

    RECT r = { 0, 0, gWidth, gHeight };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title,
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
            r.right - r.left, r.bottom - r.top,
            nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        return nullptr;
    }
    if (gWindowHidden) {
        ShowWindow(hwnd, SW_HIDE);
    } else {
        ShowWindow(hwnd, SW_SHOW);
    }
    return hwnd;
}

// ---------------------------------------------------------------------------
// 资源路径：当前目录找不到就切到 exe 目录（同 shadowlab）
// ---------------------------------------------------------------------------
void ensureResourceRoot() {
    if (std::ifstream("materials/terrain.filamat", std::ios::binary)) {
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

camutils::Manipulator<float>* buildManipulator(
        const float3& eye, const float3& target, float zoomSpeed, float fovDegrees) {
    return camutils::Manipulator<float>::Builder()
            .viewport(gWidth, gHeight)
            .targetPosition(target.x, target.y, target.z)
            .orbitHomePosition(eye.x, eye.y, eye.z)
            .upVector(0.0f, 1.0f, 0.0f)
            .zoomSpeed(zoomSpeed)
            .orbitSpeed(0.007f, -0.007f)
            .panning(true)
            .fovDegrees(fovDegrees)
            .build(camutils::Mode::ORBIT);
}

constexpr float kDeg2Rad = 3.14159265358979f / 180.0f;

float3 sunDirectionFromAngles(float elevationDeg, float azimuthDeg) {
    const float e = elevationDeg * kDeg2Rad;
    const float a = azimuthDeg   * kDeg2Rad;
    const float3 d{ std::cos(e) * std::sin(a),
                   -std::sin(e),
                   -std::cos(e) * std::cos(a) };
    const float len = length(d);
    return len > 1.0e-6f ? d / len : float3{ 0.0f, -1.0f, 0.0f };
}

// ---------------------------------------------------------------------------
// 地形数据
// ---------------------------------------------------------------------------
struct TerrainData {
    int    w = 0;
    int    h = 0;
    std::vector<uint16_t> hgt;         // 0..65535
    double minElev = 0.0;              // 米
    double maxElev = 0.0;
    double spanX   = 0.0;              // 米（东西）
    double spanZ   = 0.0;              // 米（南北）
    double spacing = 0.0;              // 米（采样间距，两轴相同）
    double lon0 = 0.0, lat0 = 0.0;     // 西南角
    double lon1 = 0.0, lat1 = 0.0;     // 东北角
};

// 极简 JSON 取值：只认 "key": <number>
bool jsonNumber(const std::string& s, const char* key, double& out) {
    const std::string pat = std::string("\"") + key + "\"";
    size_t p = s.find(pat);
    if (p == std::string::npos) {
        return false;
    }
    p = s.find(':', p);
    if (p == std::string::npos) {
        return false;
    }
    out = std::atof(s.c_str() + p + 1);
    return true;
}

bool loadTerrain(const char* base, TerrainData& t) {
    const std::string metaPath = std::string(base) + "_meta.json";
    std::string metaText;
    {
        std::ifstream f(metaPath);
        if (!f) {
            std::fprintf(stderr, "[fatal] 打不开 %s\n", metaPath.c_str());
            return false;
        }
        metaText.assign(std::istreambuf_iterator<char>(f),
                std::istreambuf_iterator<char>());
    }

    double w = 0, h = 0;
    if (!jsonNumber(metaText, "width", w) || !jsonNumber(metaText, "height", h) ||
        !jsonNumber(metaText, "minElevation", t.minElev) ||
        !jsonNumber(metaText, "maxElevation", t.maxElev) ||
        !jsonNumber(metaText, "spanXMeters", t.spanX) ||
        !jsonNumber(metaText, "spanZMeters", t.spanZ) ||
        !jsonNumber(metaText, "spacingMeters", t.spacing) ||
        !jsonNumber(metaText, "lon0", t.lon0) ||
        !jsonNumber(metaText, "lat0", t.lat0) ||
        !jsonNumber(metaText, "lon1", t.lon1) ||
        !jsonNumber(metaText, "lat1", t.lat1)) {
        std::fprintf(stderr, "[fatal] meta.json 字段不全：%s\n", metaPath.c_str());
        return false;
    }
    t.w = static_cast<int>(w);
    t.h = static_cast<int>(h);

    const std::string hPath = std::string(base) + "_height.r16";
    const std::vector<uint8_t> raw = readFile(hPath.c_str());
    const size_t need = static_cast<size_t>(t.w) * static_cast<size_t>(t.h) * 2u;
    if (raw.size() != need) {
        std::fprintf(stderr, "[fatal] %s 大小不对：%zu != %zu\n",
                hPath.c_str(), raw.size(), need);
        return false;
    }
    t.hgt.resize(static_cast<size_t>(t.w) * t.h);
    std::memcpy(t.hgt.data(), raw.data(), need);

    std::printf("[terrain] %dx%d  %.1f..%.1f m  span %.1fx%.1f km  spacing %.1f m\n",
            t.w, t.h, t.minElev, t.maxElev, t.spanX / 1000.0, t.spanZ / 1000.0, t.spacing);
    return true;
}

// ---------------------------------------------------------------------------
// 网格
// ---------------------------------------------------------------------------
// Filament 没有独立 NORMAL 属性：法线打包进 TANGENTS 四元数（同 shadowlab）
struct TerrainVertex {
    float3 position;   // offset  0
    short4 tangents;   // offset 12  SHORT4 normalized（法线四元数）
    float2 uv;         // offset 20
};
static_assert(sizeof(TerrainVertex) == 28, "顶点布局必须和 attribute offset 一致");

short4 packNormal(float3 n) {
    const quatf q = quatf::fromDirectedRotation(float3{ 0.0f, 0.0f, 1.0f }, n);
    return packSnorm16(float4{ q.x, q.y, q.z, q.w });
}

struct TerrainChunk {
    Entity        entity = {};
    VertexBuffer* vb     = nullptr;
    IndexBuffer*  ib     = nullptr;
};

// 每块 240×240 四边形 -> 241×241 = 58081 顶点（uint16 安全）
constexpr int kChunkQuads = 240;

struct HeightSampler {
    const TerrainData& t;
    float  exag;          // 垂直夸张
    float  cellX;         // 世界单位
    float  cellZ;

    float elevation(int i, int j) const {
        if (i < 0) i = 0;
        if (j < 0) j = 0;
        if (i >= t.w) i = t.w - 1;
        if (j >= t.h) j = t.h - 1;
        const double n = t.hgt[static_cast<size_t>(j) * t.w + i] / 65535.0;
        return static_cast<float>((t.minElev + (t.maxElev - t.minElev) * n - t.minElev) *
                                  kUnitsPerMeter * exag);
    }

    // 东西方向 = +X，南北方向 = +Z（北是 -Z），Y 向上
    float3 position(int i, int j) const {
        return float3{
            (static_cast<float>(i) / static_cast<float>(t.w - 1) - 0.5f) * static_cast<float>(t.spanX) * kUnitsPerMeter,
            elevation(i, j),
            (static_cast<float>(j) / static_cast<float>(t.h - 1) - 0.5f) * static_cast<float>(t.spanZ) * kUnitsPerMeter,
        };
    }

    // 高程差 / 米，转世界单位后法线不变（等比缩放）
    float3 normal(int i, int j) const {
        const float eL = elevation(i - 1, j), eR = elevation(i + 1, j);
        const float eN = elevation(i, j - 1), eS = elevation(i, j + 1);
        // 世界单位 -> 米：除以 kUnitsPerMeter 即乘 10；但 exag 已经在 elevation 里乘过，
        // 这里用"世界单位/世界单位"求斜率，法线直接正确（含夸张后的起伏）
        const float dx = (eR - eL) / (2.0f * cellX);
        const float dz = (eS - eN) / (2.0f * cellZ);
        return normalize(float3{ -dx, 1.0f, -dz });
    }

    float2 uv(int i, int j) const {
        // 影像第 0 行是北 -> 纹理 v=1
        return float2{
            static_cast<float>(i) / static_cast<float>(t.w - 1),
            1.0f - static_cast<float>(j) / static_cast<float>(t.h - 1),
        };
    }
};

void freeBuffer(void* p, size_t, void*) {
    std::free(p);
}

bool buildTerrainChunks(Engine* engine, Scene* scene, MaterialInstance* mi,
        const TerrainData& t, float exag, std::vector<TerrainChunk>& chunks) {
    HeightSampler hs{ t, exag,
            static_cast<float>(t.spanX * kUnitsPerMeter) / static_cast<float>(t.w - 1),
            static_cast<float>(t.spanZ * kUnitsPerMeter) / static_cast<float>(t.h - 1) };

    const int chunksX = (t.w - 1 + kChunkQuads - 1) / kChunkQuads;
    const int chunksZ = (t.h - 1 + kChunkQuads - 1) / kChunkQuads;

    for (int cz = 0; cz < chunksZ; ++cz) {
        for (int cx = 0; cx < chunksX; ++cx) {
            const int i0 = cx * kChunkQuads;
            const int j0 = cz * kChunkQuads;
            const int i1 = std::min(i0 + kChunkQuads, t.w - 1);
            const int j1 = std::min(j0 + kChunkQuads, t.h - 1);
            const int cw = i1 - i0;
            const int ch = j1 - j0;
            if (cw <= 0 || ch <= 0) {
                continue;
            }

            std::vector<TerrainVertex> verts;
            verts.reserve(static_cast<size_t>(cw + 1) * (ch + 1));
            float3 bmin{ 1.0e30f, 1.0e30f, 1.0e30f };
            float3 bmax{ -1.0e30f, -1.0e30f, -1.0e30f };

            for (int j = j0; j <= j1; ++j) {
                for (int i = i0; i <= i1; ++i) {
                    TerrainVertex v;
                    v.position = hs.position(i, j);
                    v.tangents = packNormal(hs.normal(i, j));
                    v.uv       = hs.uv(i, j);
                    bmin = float3{ std::min(bmin.x, v.position.x),
                                   std::min(bmin.y, v.position.y),
                                   std::min(bmin.z, v.position.z) };
                    bmax = float3{ std::max(bmax.x, v.position.x),
                                   std::max(bmax.y, v.position.y),
                                   std::max(bmax.z, v.position.z) };
                    verts.push_back(v);
                }
            }

            Box bounds;
            bounds.center     = (bmin + bmax) * 0.5f;
            bounds.halfExtent = (bmax - bmin) * 0.5f;

            const int rowVerts = cw + 1;
            std::vector<uint16_t> idx;
            idx.reserve(static_cast<size_t>(cw) * ch * 6);
            for (int j = 0; j < ch; ++j) {
                for (int i = 0; i < cw; ++i) {
                    const uint16_t a = static_cast<uint16_t>(j * rowVerts + i);
                    const uint16_t b = static_cast<uint16_t>(a + 1);
                    const uint16_t c = static_cast<uint16_t>(a + rowVerts);
                    const uint16_t d = static_cast<uint16_t>(c + 1);
                    idx.push_back(a); idx.push_back(c); idx.push_back(b);
                    idx.push_back(b); idx.push_back(c); idx.push_back(d);
                }
            }

            TerrainChunk chunk;
            chunk.vb = VertexBuffer::Builder()
                    .vertexCount(static_cast<uint32_t>(verts.size()))
                    .bufferCount(1)
                    .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3,
                               0, sizeof(TerrainVertex))
                    .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4,
                               12, sizeof(TerrainVertex))
                    .normalized(VertexAttribute::TANGENTS)
                    .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2,
                               20, sizeof(TerrainVertex))
                    .build(*engine);

            chunk.ib = IndexBuffer::Builder()
                    .indexCount(static_cast<uint32_t>(idx.size()))
                    .bufferType(IndexBuffer::IndexType::USHORT)
                    .build(*engine);

            const size_t vbBytes = verts.size() * sizeof(TerrainVertex);
            void* vbCopy = std::malloc(vbBytes);
            std::memcpy(vbCopy, verts.data(), vbBytes);
            chunk.vb->setBufferAt(*engine, 0,
                    VertexBuffer::BufferDescriptor(vbCopy, vbBytes, &freeBuffer));

            const size_t ibBytes = idx.size() * sizeof(uint16_t);
            void* ibCopy = std::malloc(ibBytes);
            std::memcpy(ibCopy, idx.data(), ibBytes);
            chunk.ib->setBuffer(*engine,
                    IndexBuffer::BufferDescriptor(ibCopy, ibBytes, &freeBuffer));

            chunk.entity = EntityManager::get().create();
            RenderableManager::Builder(1)
                    .boundingBox(bounds)
                    .material(0, mi)
                    .geometry(0, RenderableManager::PrimitiveType::TRIANGLES,
                              chunk.vb, chunk.ib, 0, static_cast<uint32_t>(idx.size()))
                    .castShadows(true)
                    .receiveShadows(true)
                    .culling(true)
                    .build(*engine, chunk.entity);
            scene->addEntity(chunk.entity);
            chunks.push_back(chunk);
        }
    }
    return true;
}

void destroyTerrainChunks(Engine* engine, Scene* scene, std::vector<TerrainChunk>& chunks) {
    for (TerrainChunk& c : chunks) {
        scene->remove(c.entity);
        engine->destroy(c.entity);
        engine->destroy(c.vb);
        engine->destroy(c.ib);
    }
    chunks.clear();
}

// ---------------------------------------------------------------------------
// 卫星影像贴图
// ---------------------------------------------------------------------------
Texture* loadGroundTexture(Engine* engine, const char* path) {
    int w = 0, h = 0, comp = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* px = stbi_load(path, &w, &h, &comp, 3);
    if (!px) {
        std::fprintf(stderr, "[fatal] 影像加载失败 %s：%s\n", path, stbi_failure_reason());
        return nullptr;
    }
    std::printf("[terrain] 影像 %dx%d（%d 通道）\n", w, h, comp);

    Texture* tex = Texture::Builder()
            .width(static_cast<uint32_t>(w))
            .height(static_cast<uint32_t>(h))
            .levels(0xFF)                       // 全 mip 链，靠 generateMipmaps 填
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::SRGB8)   // ★ JPEG 是 sRGB 编码，必须让
                                                      // Filament 采样时转线性，否则整块地发白
            .usage(Texture::Usage::GEN_MIPMAPPABLE |
                   Texture::Usage::SAMPLEABLE |
                   Texture::Usage::UPLOADABLE)
            .build(*engine);

    // 纹理行序：stb 第 0 行是最上面（北），Filament v=0 在底部 -> 这里不翻转，
    // 用 UV 的 v = 1 - j/(h-1) 来对应（见 HeightSampler::uv）
    tex->setImage(*engine, 0, Texture::PixelBufferDescriptor(
            px, static_cast<size_t>(w) * h * 3,
            backend::PixelDataFormat::RGB,
            backend::PixelDataType::UBYTE,
            [](void* buffer, size_t, void*) { stbi_image_free(buffer); }));
    tex->generateMipmaps(*engine);
    return tex;
}

// ---------------------------------------------------------------------------
// 侧壁：地形块边缘向下延伸 300 m，让它像一块"地形标本"而不是一张浮在空中的纸。
// 四个方向的边各生成一条竖直四边形带，法线朝外，颜色用一张 1×1 深褐色的
// 贴图（复用同一个材质，只是换实例参数）。
// ---------------------------------------------------------------------------
bool buildSkirtMesh(Engine* engine, Scene* scene, MaterialInstance* mi,
        const TerrainData& t, float exag, float baseY,
        Entity& outEntity, VertexBuffer** vbOut, IndexBuffer** ibOut) {
    HeightSampler hs{ t, exag,
            static_cast<float>(t.spanX * kUnitsPerMeter) / static_cast<float>(t.w - 1),
            static_cast<float>(t.spanZ * kUnitsPerMeter) / static_cast<float>(t.h - 1) };

    std::vector<TerrainVertex> verts;
    std::vector<uint16_t> idx;
    constexpr int kStep = 16;    // 每 16 个采样点一段（约 1 km）

    auto addQuad = [&](float3 p0, float3 p1, float3 p2, float3 p3, float3 n) {
        if (dot(cross(p1 - p0, p2 - p0), n) < 0.0f) {
            std::swap(p1, p2);
            std::swap(p0, p3);
        }
        const uint16_t base = static_cast<uint16_t>(verts.size());
        const float2 uvs[4] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
        const float3 ps[4] = { p0, p1, p2, p3 };
        for (int k = 0; k < 4; ++k) {
            TerrainVertex v;
            v.position = ps[k];
            v.tangents = packNormal(n);
            v.uv       = uvs[k];
            verts.push_back(v);
        }
        idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
        idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
    };

    // 四条边：北(j=0)、南(j=h-1)、西(i=0)、东(i=w-1)
    for (int edge = 0; edge < 4; ++edge) {
        const bool alongX = (edge < 2);
        const int  n = alongX ? t.w : t.h;
        for (int k = 0; k + kStep < n; k += kStep) {
            const int k1 = std::min(k + kStep, n - 1);
            auto topAt = [&](int s) {
                if (alongX) {
                    const int j = (edge == 0) ? 0 : t.h - 1;
                    return hs.position(s, j);
                }
                const int i = (edge == 2) ? 0 : t.w - 1;
                return hs.position(i, s);
            };
            const float3 a = topAt(k), b = topAt(k1);
            const float3 a2{ a.x, baseY, a.z }, b2{ b.x, baseY, b.z };
            const float3 nrm = (edge == 0) ? float3{ 0, 0, -1 } :
                               (edge == 1) ? float3{ 0, 0,  1 } :
                               (edge == 2) ? float3{ -1, 0, 0 } : float3{ 1, 0, 0 };
            addQuad(a, b, b2, a2, nrm);
        }
    }

    if (verts.empty()) {
        return false;
    }

    *vbOut = VertexBuffer::Builder()
            .vertexCount(static_cast<uint32_t>(verts.size()))
            .bufferCount(1)
            .attribute(VertexAttribute::POSITION, 0, VertexBuffer::AttributeType::FLOAT3, 0, sizeof(TerrainVertex))
            .attribute(VertexAttribute::TANGENTS, 0, VertexBuffer::AttributeType::SHORT4, 12, sizeof(TerrainVertex))
            .normalized(VertexAttribute::TANGENTS)
            .attribute(VertexAttribute::UV0, 0, VertexBuffer::AttributeType::FLOAT2, 20, sizeof(TerrainVertex))
            .build(*engine);
    *ibOut = IndexBuffer::Builder()
            .indexCount(static_cast<uint32_t>(idx.size()))
            .bufferType(IndexBuffer::IndexType::USHORT)
            .build(*engine);

    const size_t vbBytes = verts.size() * sizeof(TerrainVertex);
    void* vbCopy = std::malloc(vbBytes);
    std::memcpy(vbCopy, verts.data(), vbBytes);
    (*vbOut)->setBufferAt(*engine, 0, VertexBuffer::BufferDescriptor(vbCopy, vbBytes, &freeBuffer));

    const size_t ibBytes = idx.size() * sizeof(uint16_t);
    void* ibCopy = std::malloc(ibBytes);
    std::memcpy(ibCopy, idx.data(), ibBytes);
    (*ibOut)->setBuffer(*engine, IndexBuffer::BufferDescriptor(ibCopy, ibBytes, &freeBuffer));

    Box bounds;
    const float maxY = static_cast<float>(t.maxElev - t.minElev) * kUnitsPerMeter * exag;
    bounds.center     = float3{ 0.0f, (baseY + maxY) * 0.5f, 0.0f };
    bounds.halfExtent = float3{
        static_cast<float>(t.spanX * kUnitsPerMeter) * 0.5f + 1.0f,
        (maxY - baseY) * 0.5f + 1.0f,
        static_cast<float>(t.spanZ * kUnitsPerMeter) * 0.5f + 1.0f };

    outEntity = EntityManager::get().create();
    RenderableManager::Builder(1)
            .boundingBox(bounds)
            .material(0, mi)
            .geometry(0, RenderableManager::PrimitiveType::TRIANGLES,
                      *vbOut, *ibOut, 0, static_cast<uint32_t>(idx.size()))
            .castShadows(false)
            .receiveShadows(true)
            .culling(true)
            .build(*engine, outEntity);
    scene->addEntity(outEntity);
    return true;
}

// 1×1 纯色贴图（侧壁用）
Texture* makeSolidTexture(Engine* engine, uint8_t r, uint8_t g, uint8_t b) {
    static uint8_t px[3];
    px[0] = r; px[1] = g; px[2] = b;
    Texture* tex = Texture::Builder()
            .width(1).height(1).levels(1)
            .sampler(Texture::Sampler::SAMPLER_2D)
            .format(Texture::InternalFormat::SRGB8)
            .build(*engine);
    tex->setImage(*engine, 0, Texture::PixelBufferDescriptor(
            px, 3,
            backend::PixelDataFormat::RGB,
            backend::PixelDataType::UBYTE));
    return tex;
}

// ---------------------------------------------------------------------------
// HUD 数据：地名表 + 坐标换算
// ---------------------------------------------------------------------------
const TerrainData* gTerrain = nullptr;   // main() 里的 terrain（只读）
float  gExag = 1.0f;
float  gFps  = 0.0f;

// ---------------------------------------------------------------------------
// 地名表：i 越大越优先（去重叠时先摆重要的）
//   maxDistKm：相机离得比这个远就不画（遗址之类的细节远远看不见）
// ---------------------------------------------------------------------------
struct Landmark {
    const char* name;
    float       lon;
    float       lat;
    ImU32       color;
    int         prio;
    float       maxDistKm;
};

const Landmark kLandmarks[] = {
    // 城市
    { "西安",          108.9402f, 34.2592f, IM_COL32(255, 255, 255, 255), 100, 1.0e9f },
    { "咸阳",          108.7060f, 34.3330f, IM_COL32(255, 255, 255, 255),  90, 1.0e9f },
    { "临潼",          109.2140f, 34.3670f, IM_COL32(240, 240, 240, 255),  80, 1.0e9f },
    { "渭南",          109.5020f, 34.4990f, IM_COL32(240, 240, 240, 255),  75, 1.0e9f },
    { "长安",          108.9450f, 34.1550f, IM_COL32(225, 225, 225, 255),  65, 1.0e9f },
    { "蓝田",          109.3230f, 34.1510f, IM_COL32(225, 225, 225, 255),  60, 1.0e9f },
    { "户县",          108.6070f, 34.1080f, IM_COL32(225, 225, 225, 255),  55, 1.0e9f },
    { "周至",          108.2220f, 34.1630f, IM_COL32(225, 225, 225, 255),  55, 1.0e9f },
    { "高陵",          109.0880f, 34.5340f, IM_COL32(225, 225, 225, 255),  50, 1.0e9f },
    // 山河
    { "秦岭",          108.9000f, 33.9000f, IM_COL32(185, 205, 225, 255),  95, 1.0e9f },
    { "骊山",          109.2200f, 34.3550f, IM_COL32(185, 205, 225, 255),  70, 1.0e9f },
    { "渭北北山",      109.0000f, 34.7600f, IM_COL32(185, 205, 225, 255),  45, 1.0e9f },
    { "渭河",          108.9000f, 34.4150f, IM_COL32(110, 200, 235, 255),  85, 1.0e9f },
    { "泾河",          108.9500f, 34.5200f, IM_COL32(110, 200, 235, 255),  40, 1.0e9f },
    // 遗址
    { "兵马俑",        109.2730f, 34.3840f, IM_COL32(245, 200, 105, 255),  66, 120.0f },
    { "大雁塔",        108.9640f, 34.2190f, IM_COL32(245, 200, 105, 255),  62, 120.0f },
    { "钟楼",          108.9470f, 34.2610f, IM_COL32(245, 200, 105, 255),  30, 60.0f },
    { "汉长安城遗址",  108.8570f, 34.3030f, IM_COL32(245, 200, 105, 255),  35, 90.0f },
    { "阿房宫遗址",    108.7900f, 34.2570f, IM_COL32(245, 200, 105, 255),  32, 90.0f },
};

constexpr int kLandmarkCount =
        static_cast<int>(sizeof(kLandmarks) / sizeof(kLandmarks[0]));

// 本程序用到的全部汉字（字体图集按它烘；缺字会在启动时打印 U+XXXX）
const char* kHudGlyphText =
        "西安咸阳临潼渭南蓝田户县周至高陵长安骊山秦岭渭北山渭河泾河"
        "兵马俑大雁塔钟楼汉长安城遗址阿房宫"
        "地形浏览器参照系统地名标注经纬网比例尺指北针海拔开关显示隐藏"
        "太阳高度方位阴影雾效果光照信息相机视距帧率面板快捷键当前"
        "垂直夸张关闭开启无数据光标经纬度距离公里米度北东西南方向"
        "透视投影本地离线数据源";

// ---------------------------------------------------------------------------
// 世界坐标 <-> 经纬度 <-> 高程
// ---------------------------------------------------------------------------
constexpr float kTerrainUnitsPerDegLat = 110574.0f * kUnitsPerMeter;

float terrainHalfX(const TerrainData& t) {
    return static_cast<float>(t.spanX) * kUnitsPerMeter * 0.5f;
}

float terrainHalfZ(const TerrainData& t) {
    return static_cast<float>(t.spanZ) * kUnitsPerMeter * 0.5f;
}

// 世界 xz -> 高程（米）。双线性采样高度图。
float sampleElevationMeters(const TerrainData& t, float x, float z) {
    const float u = x / (2.0f * terrainHalfX(t)) + 0.5f;
    const float v = z / (2.0f * terrainHalfZ(t)) + 0.5f;
    float fi = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(t.w - 1);
    float fj = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(t.h - 1);
    const int i0 = static_cast<int>(fi);
    const int j0 = static_cast<int>(fj);
    const int i1 = std::min(i0 + 1, t.w - 1);
    const int j1 = std::min(j0 + 1, t.h - 1);
    const float fx = fi - static_cast<float>(i0);
    const float fz = fj - static_cast<float>(j0);
    auto at = [&](int i, int j) {
        return static_cast<float>(t.hgt[static_cast<size_t>(j) * t.w + i] / 65535.0);
    };
    const float n = (at(i0, j0) * (1.0f - fx) + at(i1, j0) * fx) * (1.0f - fz) +
                    (at(i0, j1) * (1.0f - fx) + at(i1, j1) * fx) * fz;
    return static_cast<float>(t.minElev + (t.maxElev - t.minElev) * n);
}

float worldYFromElevation(const TerrainData& t, float elevMeters, float exag) {
    return static_cast<float>(elevMeters - t.minElev) * kUnitsPerMeter * exag;
}

float3 worldFromLonLat(const TerrainData& t, float lon, float lat, float exag) {
    const float u = (lon - t.lon0) / (t.lon1 - t.lon0);
    const float v = (t.lat1 - lat) / (t.lat1 - t.lat0);
    const float x = (u - 0.5f) * 2.0f * terrainHalfX(t);
    const float z = (v - 0.5f) * 2.0f * terrainHalfZ(t);
    const float e = sampleElevationMeters(t, x, z);
    return float3{ x, worldYFromElevation(t, e, exag), z };
}

void lonLatFromWorld(const TerrainData& t, float x, float z, double& lon, double& lat) {
    const float u = x / (2.0f * terrainHalfX(t)) + 0.5f;
    const float v = z / (2.0f * terrainHalfZ(t)) + 0.5f;
    lon = t.lon0 + (static_cast<double>(u)) * (t.lon1 - t.lon0);
    lat = t.lat1 - (static_cast<double>(v)) * (t.lat1 - t.lat0);
}

// ---------------------------------------------------------------------------
// 投影 + 射线拾取
// ---------------------------------------------------------------------------
struct ScreenPt {
    float x = 0.0f;
    float y = 0.0f;
    bool  ok = false;
};

ScreenPt projectPoint(const mat4& vp, const float3& p, float w, float h) {
    // Camera::getProjectionMatrix()/getViewMatrix() 在 1.77 里是 math::mat4
    // （**double** 矩阵），不是 mat4f —— 用 double4 乘才对得上。
    const double4 c = vp * double4{ p.x, p.y, p.z, 1.0 };
    if (c.w <= 1.0e-6) {
        return {};
    }
    const double nx = c.x / c.w;
    const double ny = c.y / c.w;
    if (nx < -2.5 || nx > 2.5 || ny < -2.5 || ny > 2.5) {
        return {};
    }
    return { static_cast<float>((nx * 0.5 + 0.5) * w),
             static_cast<float>((1.0 - (ny * 0.5 + 0.5)) * h), true };
}

void cameraRay(const Camera* cam, float mx, float my, int w, int h,
               float3& origin, float3& dir) {
    const double3 eyeD = cam->getPosition();
    origin = float3{ static_cast<float>(eyeD.x), static_cast<float>(eyeD.y),
                     static_cast<float>(eyeD.z) };
    const float3 fwd = cam->getForwardVector();
    const float3 up0 = cam->getUpVector();
    const float3 right = normalize(cross(fwd, up0));
    const float3 up = normalize(cross(right, fwd));
    const float tanHalf = std::tan(cam->getFieldOfViewInDegrees(Camera::Fov::VERTICAL) *
                                   0.5f * kDeg2Rad);
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    const float nx = (2.0f * mx / static_cast<float>(w) - 1.0f) * tanHalf * aspect;
    const float ny = (1.0f - 2.0f * my / static_cast<float>(h)) * tanHalf;
    dir = normalize(fwd + right * nx + up * ny);
}

struct RayPick {
    bool    ok = false;
    float3  world{};
    double  lon = 0.0;
    double  lat = 0.0;
    float   elevM = 0.0f;
    float   distUnits = 0.0f;
};

// 射线步进 + 二分：找与高程面的交点
RayPick pickTerrain(const Camera* cam, float mx, float my, int w, int h,
                    const TerrainData& t, float exag) {
    RayPick out;

    float3 eye, dir;
    cameraRay(cam, mx, my, w, h, eye, dir);

    const float hx = terrainHalfX(t);
    const float hz = terrainHalfZ(t);
    const float maxY = worldYFromElevation(t, static_cast<float>(t.maxElev), exag);

    // 与地形包围盒求交，拿到 t 区间
    float t0 = 0.0f;
    float t1 = 1.0e9f;
    const float bbMin[3] = { -hx, 0.0f, -hz };
    const float bbMax[3] = {  hx, maxY, hz };
    const float o[3] = { eye.x, eye.y, eye.z };
    const float d[3] = { dir.x, dir.y, dir.z };
    for (int k = 0; k < 3; ++k) {
        if (std::abs(d[k]) < 1.0e-6f) {
            if (o[k] < bbMin[k] || o[k] > bbMax[k]) {
                return out;
            }
            continue;
        }
        float tA = (bbMin[k] - o[k]) / d[k];
        float tB = (bbMax[k] - o[k]) / d[k];
        if (tA > tB) {
            std::swap(tA, tB);
        }
        t0 = std::max(t0, tA);
        t1 = std::min(t1, tB);
        if (t0 > t1) {
            return out;
        }
    }

    const int steps = 512;
    float prevT = t0;
    auto aboveTerrain = [&](float tt) {
        const float3 p = eye + dir * tt;
        return p.y - worldYFromElevation(t, sampleElevationMeters(t, p.x, p.z), exag);
    };
    float prevF = aboveTerrain(prevT);
    for (int s = 1; s <= steps; ++s) {
        const float tt = t0 + (t1 - t0) * (static_cast<float>(s) / steps);
        const float f = aboveTerrain(tt);
        if (f <= 0.0f && prevF > 0.0f) {
            float a = prevT;
            float b = tt;
            for (int k = 0; k < 14; ++k) {
                const float m = 0.5f * (a + b);
                if (aboveTerrain(m) > 0.0f) {
                    a = m;
                } else {
                    b = m;
                }
            }
            const float th = 0.5f * (a + b);
            out.world = eye + dir * th;
            out.elevM = sampleElevationMeters(t, out.world.x, out.world.z);
            out.world.y = worldYFromElevation(t, out.elevM, exag);
            out.distUnits = th;
            lonLatFromWorld(t, out.world.x, out.world.z, out.lon, out.lat);
            out.ok = true;
            return out;
        }
        prevT = tt;
        prevF = f;
    }
    return out;
}

// ---------------------------------------------------------------------------
// HUD 绘制
// ---------------------------------------------------------------------------
void outlinedText(ImDrawList* dl, const ImVec2& pos, ImU32 col, const char* text) {
    const ImU32 shadow = IM_COL32(0, 0, 0, 200);
    dl->AddText(ImVec2(pos.x + 1.0f, pos.y), shadow, text);
    dl->AddText(ImVec2(pos.x - 1.0f, pos.y), shadow, text);
    dl->AddText(ImVec2(pos.x, pos.y + 1.0f), shadow, text);
    dl->AddText(ImVec2(pos.x, pos.y - 1.0f), shadow, text);
    dl->AddText(pos, col, text);
}

void drawLabels(const Camera* cam, int w, int h, float camDistKm) {
    if (!gTerrain || !gShowLabels) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const mat4 vp = cam->getProjectionMatrix() * cam->getViewMatrix();
    const float W = static_cast<float>(w);
    const float H = static_cast<float>(h);

    ImVector<ImVec4> placed;
    for (int k = 0; k < kLandmarkCount; ++k) {
        const Landmark& lm = kLandmarks[k];
        if (camDistKm > lm.maxDistKm) {
            continue;
        }
        const float3 p = worldFromLonLat(*gTerrain, lm.lon, lm.lat, gExag);
        const ScreenPt s = projectPoint(vp, p, W, H);
        if (!s.ok || s.x < -60.0f || s.x > W + 60.0f || s.y < -40.0f || s.y > H + 40.0f) {
            continue;
        }

        const ImVec2 ts = ImGui::CalcTextSize(lm.name);
        const ImVec4 rect{ s.x + 6.0f, s.y - ts.y * 0.5f,
                           s.x + 10.0f + ts.x, s.y + ts.y * 0.5f };
        bool overlap = false;
        for (int q = 0; q < placed.Size; ++q) {
            const ImVec4& o = placed[q];
            if (!(rect.x > o.z || rect.z < o.x || rect.y > o.w || rect.w < o.y)) {
                overlap = true;
                break;
            }
        }
        if (overlap) {
            continue;
        }
        placed.push_back(rect);

        dl->AddCircleFilled(ImVec2(s.x, s.y), 3.2f, lm.color, 12);
        dl->AddCircle(ImVec2(s.x, s.y), 5.0f, IM_COL32(0, 0, 0, 150), 12, 1.2f);
        outlinedText(dl, ImVec2(s.x + 8.0f, s.y - ts.y * 0.5f), lm.color, lm.name);
    }
}

// 经纬网：0.25° 一条，沿地形表面取样后投影成 2D 折线
void drawGraticule(const Camera* cam, int w, int h) {
    if (!gTerrain || !gShowGrid) {
        return;
    }
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const mat4 vp = cam->getProjectionMatrix() * cam->getViewMatrix();
    const TerrainData& t = *gTerrain;
    const float W = static_cast<float>(w);
    const float H = static_cast<float>(h);

    const ImU32 lineCol = IM_COL32(130, 195, 255, 80);
    const ImU32 textCol = IM_COL32(150, 205, 255, 170);
    constexpr float kStep = 0.25f;
    constexpr int   kSamples = 72;

    // 经线（固定 lon，lat 变化）
    const float lonStart = std::ceil(t.lon0 / kStep) * kStep;
    for (float lon = lonStart; lon <= t.lon1 + 1.0e-4f; lon += kStep) {
        ScreenPt prev;
        for (int s = 0; s <= kSamples; ++s) {
            const float lat = t.lat1 - (t.lat1 - t.lat0) * (s / static_cast<float>(kSamples));
            const ScreenPt cur = projectPoint(vp, worldFromLonLat(t, lon, lat, gExag), W, H);
            if (cur.ok && prev.ok) {
                dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(cur.x, cur.y), lineCol, 1.0f);
            }
            prev = cur;
        }
        // 顶部标经纬度
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f°E", static_cast<double>(lon));
        const ScreenPt top = projectPoint(vp, worldFromLonLat(t, lon, t.lat1, gExag), W, H);
        if (top.ok && top.x > 0.0f && top.x < W) {
            dl->AddText(ImVec2(top.x + 3.0f, top.y + 2.0f), textCol, buf);
        }
    }

    // 纬线（固定 lat，lon 变化）
    const float latStart = std::ceil(t.lat0 / kStep) * kStep;
    for (float lat = latStart; lat <= t.lat1 + 1.0e-4f; lat += kStep) {
        ScreenPt prev;
        for (int s = 0; s <= kSamples; ++s) {
            const float lon = t.lon0 + (t.lon1 - t.lon0) * (s / static_cast<float>(kSamples));
            const ScreenPt cur = projectPoint(vp, worldFromLonLat(t, lon, lat, gExag), W, H);
            if (cur.ok && prev.ok) {
                dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(cur.x, cur.y), lineCol, 1.0f);
            }
            prev = cur;
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f°N", static_cast<double>(lat));
        const ScreenPt left = projectPoint(vp, worldFromLonLat(t, t.lon0, lat, gExag), W, H);
        if (left.ok && left.y > 0.0f && left.y < H) {
            dl->AddText(ImVec2(left.x + 3.0f, left.y + 2.0f), textCol, buf);
        }
    }
}

// 比例尺：按屏幕中心命中点的真实距离算 m/px
void drawScaleBar(int w, int h, float metersPerPixel) {
    if (!gShowScale || metersPerPixel <= 0.0f) {
        return;
    }
    static const float kNice[] = { 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f,
                                   10000.0f, 20000.0f, 50000.0f, 100000.0f, 200000.0f,
                                   500000.0f };
    float best = kNice[0];
    float bestErr = 1.0e30f;
    for (float m : kNice) {
        const float px = m / metersPerPixel;
        if (px < 45.0f || px > 240.0f) {
            continue;
        }
        const float err = std::abs(px - 150.0f);
        if (err < bestErr) {
            bestErr = err;
            best = m;
        }
    }
    const float px = best / metersPerPixel;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float x0 = 34.0f;
    const float y0 = static_cast<float>(h) - 48.0f;
    const ImU32 col = IM_COL32(255, 255, 255, 220);
    const ImU32 line = IM_COL32(0, 0, 0, 160);

    dl->AddRectFilled(ImVec2(x0 - 12.0f, y0 - 26.0f), ImVec2(x0 + px + 14.0f, y0 + 12.0f),
                      IM_COL32(0, 0, 0, 90), 4.0f);
    dl->AddLine(ImVec2(x0, y0 + 1.0f), ImVec2(x0 + px, y0 + 1.0f), line, 3.0f);
    dl->AddLine(ImVec2(x0, y0), ImVec2(x0 + px, y0), col, 1.6f);
    dl->AddLine(ImVec2(x0, y0 - 5.0f), ImVec2(x0, y0 + 5.0f), col, 1.6f);
    dl->AddLine(ImVec2(x0 + px, y0 - 5.0f), ImVec2(x0 + px, y0 + 5.0f), col, 1.6f);

    char buf[32];
    if (best >= 1000.0f) {
        std::snprintf(buf, sizeof(buf), "%g km", static_cast<double>(best / 1000.0f));
    } else {
        std::snprintf(buf, sizeof(buf), "%g m", static_cast<double>(best));
    }
    outlinedText(dl, ImVec2(x0, y0 - 21.0f), col, buf);
}

// 指北针：把世界 -Z 方向投影到屏幕上
void drawNorthArrow(const Camera* cam, int w, int h) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const mat4 vp = cam->getProjectionMatrix() * cam->getViewMatrix();

    const float3 centerWorld{ 0.0f, 0.0f, 0.0f };
    const float3 northWorld{ 0.0f, 0.0f, -300.0f };
    const ScreenPt a = projectPoint(vp, centerWorld, static_cast<float>(w), static_cast<float>(h));
    const ScreenPt b = projectPoint(vp, northWorld, static_cast<float>(w), static_cast<float>(h));
    if (!a.ok || !b.ok) {
        return;
    }
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 2.0f) {
        return;
    }
    dx /= len;
    dy /= len;

    const float cx = static_cast<float>(w) - 62.0f;
    const float cy = static_cast<float>(h) - 66.0f;
    const float r = 26.0f;

    dl->AddCircleFilled(ImVec2(cx, cy), r + 8.0f, IM_COL32(0, 0, 0, 80), 32);
    dl->AddCircle(ImVec2(cx, cy), r, IM_COL32(255, 255, 255, 150), 32, 1.2f);

    // 指针（三角形）+ 固定的"S"端
    const float tipX = cx + dx * r;
    const float tipY = cy + dy * r;
    const float tailX = cx - dx * r;
    const float tailY = cy - dy * r;
    const float px = -dy;
    const float py = dx;
    dl->AddTriangleFilled(ImVec2(tipX, tipY),
                          ImVec2(tailX + px * 7.0f, tailY + py * 7.0f),
                          ImVec2(tailX - px * 7.0f, tailY - py * 7.0f),
                          IM_COL32(235, 90, 80, 235));
    dl->AddLine(ImVec2(cx, cy), ImVec2(tailX, tailY), IM_COL32(255, 255, 255, 200), 2.0f);
    outlinedText(dl, ImVec2(tipX + dx * 6.0f - 5.0f, tipY + dy * 6.0f - 9.0f),
                 IM_COL32(255, 255, 255, 240), "N");
}

// 面板：开关 + 太阳滑杆 + 读数
void drawPanel(const Camera* cam, float camHeightKm, float camDistKm, const RayPick& pick) {
    if (!gShowPanel) {
        return;
    }
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(292.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.84f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_AlwaysAutoResize;

    if (!ImGui::Begin("西安地形", nullptr, flags)) {
        ImGui::End();
        return;
    }

    ImGui::TextDisabled("F1 面板 · L 地名 · G 经纬网 · H 阴影 · F 雾");
    ImGui::Separator();

    ImGui::Checkbox("地名标注", &gShowLabels);
    ImGui::SameLine();
    ImGui::Checkbox("经纬网", &gShowGrid);
    ImGui::SameLine();
    ImGui::Checkbox("比例尺", &gShowScale);

    ImGui::Separator();
    if (gEngine != nullptr) {
        LightManager& lm = gEngine->getLightManager();
        if (ImGui::SliderFloat("太阳高度", &gSunElev, 3.0f, 85.0f, "%.0f°")) {
            lm.setDirection(lm.getInstance(gSunEntity),
                    sunDirectionFromAngles(gSunElev, gSunAzim));
        }
        if (ImGui::SliderFloat("太阳方位", &gSunAzim, 0.0f, 360.0f, "%.0f°")) {
            lm.setDirection(lm.getInstance(gSunEntity),
                    sunDirectionFromAngles(gSunElev, gSunAzim));
        }
    }
    ImGui::Checkbox("阴影", &gShadowsOn);
    ImGui::SameLine();
    ImGui::Checkbox("雾", &gFogOn);

    ImGui::Separator();
    ImGui::TextDisabled("相机高度 %.1f km   视距 %.1f km",
            static_cast<double>(camHeightKm), static_cast<double>(camDistKm));
    if (pick.ok) {
        ImGui::Text("光标  %.4f°E", pick.lon);
        ImGui::Text("      %.4f°N", pick.lat);
        ImGui::Text("      海拔 %.0f m", static_cast<double>(pick.elevM));
    } else {
        ImGui::TextDisabled("光标  不在图幅内");
    }
    ImGui::TextDisabled("%.0f FPS", static_cast<double>(gFps));
    ImGui::End();
}

// 每帧的 HUD 总入口
void drawHud(const Camera* cam, int w, int h, const RayPick& pick, float camDistKm) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    // 屏幕中心命中点的距离用于比例尺（没命中就用视距）
    RayPick centerPick;
    if (gTerrain != nullptr) {
        centerPick = pickTerrain(cam, w * 0.5f, h * 0.5f, w, h, *gTerrain, gExag);
    }
    const float centerDistKm = centerPick.ok
            ? centerPick.distUnits * kUnitsPerMeter / 1000.0f
            : camDistKm;
    const float metersPerPixel = centerDistKm * 1000.0f * 2.0f *
            std::tan(cam->getFieldOfViewInDegrees(Camera::Fov::VERTICAL) * 0.5f * kDeg2Rad) /
            std::max(1.0f, static_cast<float>(h));

    drawGraticule(cam, w, h);
    drawLabels(cam, w, h, camDistKm);
    drawScaleBar(w, h, metersPerPixel);
    drawNorthArrow(cam, w, h);

    // 光标十字 + 读数（跟着鼠标走）
    const ImGuiIO& io = ImGui::GetIO();
    if (pick.ok && io.MousePos.x > 0.0f && io.MousePos.y > 0.0f) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%.4f°E  %.4f°N   %.0f m",
                pick.lon, pick.lat, static_cast<double>(pick.elevM));
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        const ImVec2 pos(io.MousePos.x + 16.0f, io.MousePos.y + 16.0f);
        dl->AddRectFilled(ImVec2(pos.x - 6.0f, pos.y - 3.0f),
                          ImVec2(pos.x + ts.x + 6.0f, pos.y + ts.y + 3.0f),
                          IM_COL32(0, 0, 0, 120), 3.0f);
        outlinedText(dl, pos, IM_COL32(255, 255, 240, 245), buf);

        const ImU32 ch = IM_COL32(255, 255, 255, 190);
        dl->AddLine(ImVec2(io.MousePos.x - 10.0f, io.MousePos.y),
                    ImVec2(io.MousePos.x - 3.0f, io.MousePos.y), ch, 1.5f);
        dl->AddLine(ImVec2(io.MousePos.x + 3.0f, io.MousePos.y),
                    ImVec2(io.MousePos.x + 10.0f, io.MousePos.y), ch, 1.5f);
        dl->AddLine(ImVec2(io.MousePos.x, io.MousePos.y - 10.0f),
                    ImVec2(io.MousePos.x, io.MousePos.y - 3.0f), ch, 1.5f);
        dl->AddLine(ImVec2(io.MousePos.x, io.MousePos.y + 3.0f),
                    ImVec2(io.MousePos.x, io.MousePos.y + 10.0f), ch, 1.5f);
    }

    drawPanel(cam, static_cast<float>(cam->getPosition().y) / kUnitsPerMeter / 1000.0f,
              camDistKm, pick);
}

// ---------------------------------------------------------------------------
// 太阳 / 环境光 / 天空 / 雾
// ---------------------------------------------------------------------------
Entity createSun(Engine* engine, Scene* scene, float elevDeg, float azimDeg, float lux) {
    LightManager::ShadowOptions so;
    so.mapSize        = 4096;
    so.shadowNearHint = 1.0f;                 // 世界单位（10 m）
    so.shadowFarHint  = 8000.0f;              // 80 km
    so.normalBias     = 0.3f;

    const Entity e = EntityManager::get().create();
    LightManager::Builder(LightManager::Type::SUN)
            .color({ 1.0f, 0.97f, 0.92f })
            .intensity(lux)
            .direction(sunDirectionFromAngles(elevDeg, azimDeg))
            .castShadows(true)
            .shadowOptions(so)
            .build(*engine, e);
    scene->addEntity(e);
    return e;
}

} // namespace

// ===========================================================================
int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);

    Screenshot shot;
    int  framesLimit = 0;
    int  shotDelay   = 0;
    bool wantHidden  = false;
    bool wantShow    = false;

    const char* dataBase = "assets/xian/xian";
    int   viewMode  = 0;          // 0=全景 1=西安城区 2=秦岭
    float fovDeg    = 50.0f;
    float sunElev   = 35.0f;
    float sunAzim   = 35.0f;
    float sunLux    = 100000.0f;
    float ambientLux = 12000.0f;
    float exag      = 1.0f;
    float iso       = 160.0f;     // --iso：低角度太阳/夜景时抬曝光
    bool  hasEye    = false, hasTarget = false;
    bool  wantNoHud = false;
    float3 eye{ 1500.0f, 8200.0f, 16000.0f };
    float3 target{ 0.0f, 300.0f, -800.0f };

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--shot") == 0 && i + 1 < argc) {
            shot.path = argv[++i];
        } else if (std::strcmp(a, "--frames") == 0 && i + 1 < argc) {
            framesLimit = std::atoi(argv[++i]);
        } else if (std::strcmp(a, "--shot-delay") == 0 && i + 1 < argc) {
            shotDelay = std::max(0, std::atoi(argv[++i]));
        } else if (std::strcmp(a, "--size") == 0 && i + 1 < argc) {
            const char* s = argv[++i];
            char* end = nullptr;
            const int w = static_cast<int>(std::strtol(s, &end, 10));
            int h = 0;
            if (end != nullptr && (*end == 'x' || *end == 'X')) {
                h = static_cast<int>(std::strtol(end + 1, nullptr, 10));
            }
            if (w > 0 && h > 0) {
                gWidth = w;
                gHeight = h;
            }
        } else if (std::strcmp(a, "--hidden") == 0) {
            wantHidden = true;
        } else if (std::strcmp(a, "--show") == 0) {
            wantShow = true;
        } else if (std::strcmp(a, "--data") == 0 && i + 1 < argc) {
            dataBase = argv[++i];
        } else if (std::strcmp(a, "--view") == 0 && i + 1 < argc) {
            const char* v = argv[++i];
            if      (std::strcmp(v, "all") == 0)     viewMode = 0;
            else if (std::strcmp(v, "city") == 0)    viewMode = 1;
            else if (std::strcmp(v, "qinling") == 0) viewMode = 2;
            else std::fprintf(stderr, "[warn] --view %s（all city qinling）\n", v);
        } else if (std::strcmp(a, "--fov") == 0 && i + 1 < argc) {
            fovDeg = std::clamp(static_cast<float>(std::atof(argv[++i])), 10.0f, 100.0f);
        } else if (std::strcmp(a, "--sun-elev") == 0 && i + 1 < argc) {
            sunElev = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.5f, 90.0f);
        } else if (std::strcmp(a, "--sun-azim") == 0 && i + 1 < argc) {
            sunAzim = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.0f, 360.0f);
        } else if (std::strcmp(a, "--sun") == 0 && i + 1 < argc) {
            sunLux = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--ambient") == 0 && i + 1 < argc) {
            ambientLux = std::max(0.0f, static_cast<float>(std::atof(argv[++i])));
        } else if (std::strcmp(a, "--exag") == 0 && i + 1 < argc) {
            exag = std::clamp(static_cast<float>(std::atof(argv[++i])), 0.2f, 4.0f);
        } else if (std::strcmp(a, "--iso") == 0 && i + 1 < argc) {
            iso = std::clamp(static_cast<float>(std::atof(argv[++i])), 25.0f, 6400.0f);
        } else if (std::strcmp(a, "--eye") == 0 && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%f,%f,%f", &eye.x, &eye.y, &eye.z) == 3) hasEye = true;
        } else if (std::strcmp(a, "--target") == 0 && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%f,%f,%f", &target.x, &target.y, &target.z) == 3) hasTarget = true;
        } else if (std::strcmp(a, "--no-shadows") == 0) {
            gShadowsOn = false;
        } else if (std::strcmp(a, "--no-fog") == 0) {
            gFogOn = false;
        } else if (std::strcmp(a, "--no-hud") == 0) {
            wantNoHud = true;
        } else if (a[0] == '-') {
            std::fprintf(stderr, "[warn] 不认识的参数：%s（忽略）\n", a);
        }
    }

    std::printf(
        "\n========================================================\n"
        " 西安 3D 地形 modelviewer_terrain.exe\n"
        "========================================================\n"
        " [鼠标]  左键旋转  右键平移  滚轮推拉  R 复位\n"
        " [键盘]  1 全景  2 西安城区  3 秦岭  L 地名  G 经纬网  F1 面板\n"
        "         H 阴影  F 雾  ESC 退出\n"
        " [参数]  --view all|city|qinling   --exag 1.0   --fov 50\n"
        "         --sun-elev 35  --sun-azim 35  --sun 100000  --ambient 12000\n"
        "         --eye x,y,z  --target x,y,z  --no-shadows  --no-fog  --no-hud  --iso 160\n"
        "         --shot out.bmp [--shot-delay N] [--size WxH] [--frames N]\n"
        "         --data assets/xian/xian\n"
        "========================================================\n\n");
    std::fflush(stdout);

    gWindowHidden = wantHidden || (shot.path != nullptr && !wantShow);
    ensureResourceRoot();

    HWND hwnd = createWindow(GetModuleHandleW(nullptr), L"ModelViewer - Xi'an 3D Terrain");
    if (!hwnd) {
        std::fprintf(stderr, "[fatal] 创建窗口失败\n");
        return 1;
    }

    Engine*    engine    = Engine::create(Engine::Backend::OPENGL);
    gEngine = engine;
    SwapChain* swapChain = engine->createSwapChain(hwnd);
    Renderer*  renderer  = engine->createRenderer();
    Scene*     scene     = engine->createScene();
    View*      view      = engine->createView();

    utils::Entity cameraEntity = EntityManager::get().create();
    Camera* camera = engine->createCamera(cameraEntity);
    view->setCamera(camera);
    view->setScene(scene);

    view->setPostProcessingEnabled(true);
    view->setAntiAliasing(View::AntiAliasing::FXAA);
    {
        View::MultiSampleAntiAliasingOptions msaa;
        msaa.enabled     = true;
        msaa.sampleCount = 4;
        view->setMultiSampleAntiAliasingOptions(msaa);
    }
    view->setShadowingEnabled(gShadowsOn);

    // 曝光：f/16, 1/125s, ISO 160 —— 比"阳光 16 规则"高半档，卫星影像铺在地形上
    // 才接近原始亮度（正午阳光 35° 入射，平原本来就会暗一些）
    camera->setExposure(16.0f, 1.0f / 125.0f, iso);
    camera->setProjection(fovDeg,
            static_cast<float>(gWidth) / static_cast<float>(gHeight), 2.0f, 90000.0f);

    // ---- HUD：地名 / 比例尺 / 指北针 / 经纬网 / 面板 ----
    //      独立字体图集（见 terrain_hud.h 的说明），不影响别的 exe。
    if (!wantNoHud) {
        gHudReady = gHud.create(engine, hwnd, kHudGlyphText);
        if (gHudReady) {
            gHud.setDisplaySize(gWidth, gHeight);
        }
    }

    // ---- 天空（纯色）+ 环境光 ----
    //   试过渐变 cubemap：Filament 的 Skybox 对 environment() 采样取到的是最高
    //   mip（整片天空变成一块平均灰），补 mip 链也没解决 —— 先用纯色，效果更稳。
    Skybox* sky = Skybox::Builder()
            .color({ 0.30f, 0.45f, 0.68f, 1.0f }).build(*engine);
    scene->setSkybox(sky);

    IndirectLight* ambient = nullptr;
    if (ambientLux > 0.0f) {
        const float3 sh0{ 0.75f, 0.85f, 1.0f };   // 天空略偏蓝
        ambient = IndirectLight::Builder()
                .irradiance(1, &sh0)
                .intensity(ambientLux)
                .build(*engine);
        scene->setIndirectLight(ambient);
    }

    // ---- 雾：大气透视（1 单位 = 10 m，所以这里的数都是"十米"）----
    //   9 km 起雾对 138 km 的框太近，整块地被洗白了 —— 改成 25 km 起、
    //   最高 45% 不透明度，远景只是"发蓝"，不是"消失"。
    View::FogOptions fog;
    fog.distance        = 2500.0f;     // 25 km
    fog.maximumOpacity  = 0.45f;
    fog.height          = 5.0f;        // 50 m 以上雾开始变薄
    fog.heightFalloff   = 1.0f / 500.0f;   // 标高 5 km
    fog.color           = { 0.62f, 0.71f, 0.84f };
    // ★ 截止距离必须有限：默认 +∞ 会把天空盒（在 1e19 处）也雾化，
    //   渐变天空直接被涂成一块死灰 —— 实测这个坑。
    fog.cutOffDistance  = 40000.0f;    // 400 km 之外不再算雾（= 天空盒豁免）
    view->setFogOptions(fog);

    // ---- 太阳 ----
    const Entity sun = createSun(engine, scene, sunElev, sunAzim, sunLux);
    gSunEntity = sun;
    gSunElev   = sunElev;
    gSunAzim   = sunAzim;

    // ---- 地形数据 ----
    TerrainData terrain;
    if (!loadTerrain(dataBase, terrain)) {
        std::fprintf(stderr, "[fatal] 地形数据加载失败，退出\n");
        return 1;
    }
    gTerrain = &terrain;
    gExag    = exag;

    const std::vector<uint8_t> matData = readFile("materials/terrain.filamat");
    if (matData.empty()) {
        std::fprintf(stderr, "[fatal] 找不到 materials/terrain.filamat\n");
        return 1;
    }
    Material* material = Material::Builder()
            .package(matData.data(), matData.size())
            .build(*engine);
    MaterialInstance* mi = material->createInstance();
    mi->setParameter("roughness", 0.92f);
    mi->setParameter("metallic",  0.0f);

    // 影像贴图路径：和 base 同目录
    std::string imgPath(dataBase);
    imgPath += "_ground.jpg";
    Texture* groundTex = loadGroundTexture(engine, imgPath.c_str());
    if (groundTex == nullptr) {
        std::fprintf(stderr, "[fatal] 缺少影像 %s\n", imgPath.c_str());
        return 1;
    }
    TextureSampler sampler(TextureSampler::MinFilter::LINEAR_MIPMAP_LINEAR,
            TextureSampler::MagFilter::LINEAR, TextureSampler::WrapMode::CLAMP_TO_EDGE);
    sampler.setAnisotropy(8.0f);
    mi->setParameter("albedo", groundTex, sampler);

    std::vector<TerrainChunk> chunks;
    const double t0 = nowMs();
    buildTerrainChunks(engine, scene, mi, terrain, exag, chunks);
    std::printf("[terrain] %zu 块，构建耗时 %.0f ms\n", chunks.size(), nowMs() - t0);

    // ---- 侧壁（地形块向下 300 m 的"标本边"）----
    MaterialInstance* miSkirt = material->createInstance();
    miSkirt->setParameter("roughness", 1.0f);
    miSkirt->setParameter("metallic",  0.0f);
    Texture* skirtTex = makeSolidTexture(engine, 74, 64, 54);
    miSkirt->setParameter("albedo", skirtTex, sampler);

    Entity        skirtEntity = {};
    VertexBuffer* skirtVb     = nullptr;
    IndexBuffer*  skirtIb     = nullptr;
    buildSkirtMesh(engine, scene, miSkirt, terrain, exag, -30.0f,
            skirtEntity, &skirtVb, &skirtIb);

    // ---- 相机：三个预设 ----
    // 世界坐标：x 东、z 南、y 上；范围 ±spanX/2*0.1 × ±spanZ/2*0.1
    const float halfX = static_cast<float>(terrain.spanX * kUnitsPerMeter * 0.5);
    const float halfZ = static_cast<float>(terrain.spanZ * kUnitsPerMeter * 0.5);

    // 西安城区（108.94E, 34.26N）在框内的归一化位置
    const float cityX = (108.94f - 108.2f) / 1.5f;
    const float cityZ = (34.8f - 34.26f) / 1.1f;
    const float3 cityPos{ (cityX - 0.5f) * 2.0f * halfX, 0.0f, (cityZ - 0.5f) * 2.0f * halfZ };

    float3 camEye, camTarget;
    switch (viewMode) {
        case 1:   // 西安城区：斜上方俯瞰
            camEye    = cityPos + float3{ -450.0f, 520.0f, 900.0f };
            camTarget = cityPos + float3{ 0.0f, 15.0f, 0.0f };
            break;
        case 2:   // 秦岭：飞在山脊上方，向北俯瞰整条山脉和关中平原
            camEye    = float3{ cityPos.x + 2000.0f, 2100.0f, halfZ * 0.98f };
            camTarget = float3{ cityPos.x - 200.0f, 350.0f, halfZ * 0.30f };
            break;
        default:  // 全景：东南高空，整块地形完整入画
            camEye    = float3{ 2600.0f, 7800.0f, 7600.0f };
            camTarget = float3{ 0.0f, 250.0f, -300.0f };
            break;
    }
    if (hasEye)    camEye    = eye;
    if (hasTarget) camTarget = target;

    delete gManipulator;
    gManipulator = buildManipulator(camEye, camTarget,
            length(camEye - camTarget) * 0.06f, fovDeg);
    gHomeBookmark = gManipulator->getCurrentBookmark();

    // 键盘 1/2/3 预设
    {
        const float3 p2eye = cityPos + float3{ -450.0f, 520.0f, 900.0f };
        const float3 p2tgt = cityPos + float3{ 0.0f, 15.0f, 0.0f };
        const float3 p3eye{ cityPos.x + 2000.0f, 2100.0f, halfZ * 0.98f };
        const float3 p3tgt{ cityPos.x - 200.0f, 350.0f, halfZ * 0.30f };
        const float3 p0eye{ 2600.0f, 7800.0f, 7600.0f };
        const float3 p0tgt{ 0.0f, 250.0f, -300.0f };

        auto makeBookmark = [&](const float3& e, const float3& t) {
            auto* m = buildManipulator(e, t, length(e - t) * 0.06f, fovDeg);
            const camutils::Bookmark<float> bm = m->getCurrentBookmark();
            delete m;
            return bm;
        };
        gPresets[0] = makeBookmark(p0eye, p0tgt);
        gPresets[1] = makeBookmark(p2eye, p2tgt);
        gPresets[2] = makeBookmark(p3eye, p3tgt);
        gHasPresets = true;
    }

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
        const float  dtSeconds  = static_cast<float>((nowFrameMs - lastFrameMs) / 1000.0);
        lastFrameMs = nowFrameMs;
        if (dtSeconds > 1.0e-4f) {
            const float inst = 1.0f / dtSeconds;
            gFps = gFps > 1.0f ? gFps * 0.9f + inst * 0.1f : inst;
        }

        view->setShadowingEnabled(gShadowsOn);
        view->setFogOptions(gFogOn ? fog : View::FogOptions{});

        const uint32_t w = static_cast<uint32_t>(gWidth);
        const uint32_t h = static_cast<uint32_t>(gHeight);
        view->setViewport({ 0, 0, w, h });
        // 窗口可能被拖大/拖小，宽高比每帧跟一次
        camera->setProjection(fovDeg,
                static_cast<float>(w) / static_cast<float>(std::max(1u, h)), 2.0f, 90000.0f);

        float3 camEyeNow, camTargetNow, up;
        gManipulator->getLookAt(&camEyeNow, &camTargetNow, &up);
        camera->lookAt(camEyeNow, camTargetNow, up);

        if (renderer->beginFrame(swapChain)) {
            renderer->render(view);

            if (gHudReady && gHud.view() != nullptr) {
                const float camDistKm =
                        length(camEyeNow - camTargetNow) * kUnitsPerMeter / 1000.0f;
                gHud.render(dtSeconds, [&] {
                    const ImVec2 mp = ImGui::GetIO().MousePos;
                    RayPick mousePick;
                    if (gTerrain != nullptr && mp.x >= 0.0f && mp.y >= 0.0f &&
                        mp.x < static_cast<float>(gWidth) &&
                        mp.y < static_cast<float>(gHeight)) {
                        mousePick = pickTerrain(camera, mp.x, mp.y, gWidth, gHeight,
                                                *gTerrain, gExag);
                    }
                    drawHud(camera, gWidth, gHeight, mousePick, camDistKm);
                });
                renderer->render(gHud.view());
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
        if (shot.path && shot.finished) {
            std::printf("[shot] 完成，直接退出（跳过清理）\n");
            std::fflush(stdout);
            std::_Exit(0);
        }
    }

    // ---- 清理 ----
    ShowWindow(hwnd, SW_HIDE);
    destroyTerrainChunks(engine, scene, chunks);
    if (skirtEntity) {
        scene->remove(skirtEntity);
        engine->destroy(skirtEntity);
        engine->destroy(skirtVb);
        engine->destroy(skirtIb);
        engine->destroy(miSkirt);
        engine->destroy(skirtTex);
    }
    scene->remove(sun);
    engine->destroy(sun);
    engine->destroy(ambient);
    engine->destroy(sky);
    engine->destroy(mi);
    engine->destroy(material);
    engine->destroy(groundTex);
    engine->destroyCameraComponent(cameraEntity);
    EntityManager::get().destroy(cameraEntity);
    if (gHudReady) {
        gHud.destroy(engine);
        gHudReady = false;
    }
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
