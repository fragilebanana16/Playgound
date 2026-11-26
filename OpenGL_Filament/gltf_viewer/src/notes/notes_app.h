// ============================================================================
//  3D 笔记 —— 共享类型 / 页面尺寸 / 相机数学
//
//  现在的形态：**一张纸**，纸上从上到下是
//      标题 → 内嵌 3D 模型视口 → 正文 → 手写区
//  纸没有固定高度：正文写长了、手写画到底了，纸就跟着长，外面套一个滚动区。
//  3D 模型不是"场景"，它是这页纸里的一个块，鼠标在里面拖动就是转模型。
// ============================================================================
#pragma once

// windows.h 的 min/max 宏会把 std::min / std::max 弄坏，先关掉
#ifndef NOMINMAX
#define NOMINMAX
#endif

// 这个 exe 是原型，fopen / sscanf 这些"不安全"的老函数够用了
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

namespace notes {

// ---------------------------------------------------------------------------
//  一点点线性代数（只够把模型转起来）
// ---------------------------------------------------------------------------
struct V2 {
    float x = 0.0f, y = 0.0f;
};

struct V3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

inline V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline V3 normalize(V3 a) {
    const float len = std::sqrt(dot(a, a));
    return len > 1.0e-6f ? a * (1.0f / len) : V3{ 0.0f, 0.0f, 0.0f };
}

// 列主序，和 OpenGL 一样：m[col * 4 + row]
struct Mat4 {
    float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
};

Mat4 matMul(const Mat4& a, const Mat4& b);
Mat4 matPerspective(float fovYDeg, float aspect, float znear, float zfar);
Mat4 matLookAt(V3 eye, V3 target, V3 up);
Mat4 matRotX(float rad);
Mat4 matRotY(float rad);
Mat4 matScale(float s);

// ---------------------------------------------------------------------------
//  一张纸的尺寸（单位 = 屏幕像素，1:1）
// ---------------------------------------------------------------------------
namespace page {
constexpr float kWidth   = 880.0f;   // 纸宽
constexpr float kPadX    = 64.0f;    // 左右留白
constexpr float kPadY    = 52.0f;    // 上下留白
constexpr float kTitleH  = 44.0f;    // 标题行高
constexpr float kModelW  = 600.0f;   // 内嵌 3D 视口
constexpr float kModelH  = 300.0f;
constexpr float kGap     = 26.0f;    // 块与块之间
constexpr float kInkMinH = 280.0f;   // 手写区最小高度
constexpr float kMinH    = 840.0f;   // 整张纸最小高度
constexpr float kMaxH    = 8000.0f;  // 上限（墨水纹理也跟着封顶）
constexpr float kInkGrow = 240.0f;   // 手写区超出时按这个粒度长
constexpr float kContentW = kWidth - 2.0f * kPadX;
}  // namespace page

// ---------------------------------------------------------------------------
//  数据
// ---------------------------------------------------------------------------
struct Stroke {
    std::vector<V2> pts;                  // 纸面坐标（像素）
    ImU32           color = IM_COL32(30, 34, 44, 255);
    float           width = 6.0f;
    bool            erase = false;        // 橡皮：把覆盖到的地方的 alpha 清掉
};

enum class Tool {
    Pen = 0,
    Eraser = 1,
    Select = 2,
};

struct Doc {
    std::string         title = "未命名笔记";
    std::string         text;
    std::vector<Stroke> strokes;

    // 撤销 / 重做：整份笔迹的快照（笔迹量不大，简单可靠）
    std::vector<std::vector<Stroke>> undo;
    std::vector<std::vector<Stroke>> redo;
};

// ---------------------------------------------------------------------------
//  App
// ---------------------------------------------------------------------------
struct App {
    Doc  doc;
    Tool tool     = Tool::Pen;
    ImU32 penColor = IM_COL32(28, 32, 42, 255);
    float penWidth = 6.0f;

    // ---- 布局（每帧由 ui 算）----
    ImVec2 pageOrigin{};      // 纸左上角（屏幕坐标）
    float  pageH      = page::kMinH;
    ImVec2 inkOrigin{};       // 手写区左上角
    ImVec2 inkSize{};         // 手写区大小
    ImVec2 bodyOrigin{};      // 正文框左上角（截图时用来点进去打字）
    ImVec2 bodySize{};
    float  inkOriginY = -1.0f;  // 上一帧手写区在纸内的 y（用来处理"正文变长把纸往下推"）

    // ---- 墨迹纹理（和纸一样大，RGB = 墨色，A = 覆盖）----
    unsigned             inkTex    = 0;
    int                  inkAllocH = 0;   // 纹理实际分配高度（按 256 的整数倍长）
    std::vector<uint8_t> ink;
    bool                 inkFullDirty = true;
    bool                 inkNeedsRebuild = false;   // 平移后可能有笔迹被挤出缓冲，等补齐高度后整层重画
    int                  dirtyX0 = 0, dirtyY0 = 0, dirtyX1 = 0, dirtyY1 = 0;

    // ---- 内嵌 3D ----
    unsigned    fbo = 0, fboColor = 0, fboDepth = 0;
    int         fboW = 0, fboH = 0;
    float       modelYaw   = 0.55f;
    float       modelPitch = 0.22f;
    float       modelZoom  = 1.0f;
    bool        modelDrag  = false;
    bool        modelHovered = false;   // 上一帧鼠标在不在模型块里（决定滚轮给谁）
    float       scrollY     = 0.0f;     // 上一帧纸的滚动位置
    bool        autoSpin   = true;      // 没碰的时候慢慢转
    std::string modelName  = "内置 · 环形结";

    // ---- 手里的笔 ----
    bool   drawing = false;
    size_t activeStroke = 0;
    V2     lastPt;

    // ---- 字体（main 里加好之后塞进来）----
    ImFont* fontBig = nullptr;

    // ---- 杂项 ----
    float       dt      = 1.0f / 60.0f;    double      time    = 0.0;
    int         winW    = 1280;
    int         winH    = 800;
    std::string toast;
    float       toastTimer = 0.0f;

    // ---- 截图 / 演示 ----
    std::string shotPath;
    int         shotFrames = 20;
    bool        demoStroke = false;   // 第一帧布局算好后补一条示例笔迹（位置要跟着手写区走）
    std::string typeText;              // --type：截图时点进正文后逐个字符输入
    // --drag 归一化到"手写区"的坐标：从 (x0,y0) 拖到 (x1,y1)
    struct DragTest {
        float x0, y0, x1, y1;
    };
    std::vector<DragTest> drags;
    float dragHoldBegin = 0.0f;   // 每段拖拽之间的等待帧数
};

// ---------------------------------------------------------------------------
//  文档操作（notes_model.cpp）
// ---------------------------------------------------------------------------
void docPushUndo(Doc& doc);
bool docCanUndo(const Doc& doc);
bool docCanRedo(const Doc& doc);
void docUndo(Doc& doc);
void docRedo(Doc& doc);

bool docSave(const Doc& doc, const std::string& path);
bool docLoad(Doc& doc, const std::string& path);
void docDemo(Doc& doc);

void appToast(App& a, const char* fmt, ...);

// ---------------------------------------------------------------------------
//  墨迹（notes_ink.cpp）
//   墨迹纹理按"整页"分配：笔迹坐标就是纸面像素坐标，正文变长时整体平移，
//   所以画在纸上的东西永远贴着纸，不会跟着控件跑。
// ---------------------------------------------------------------------------
void inkEnsure(App& a, int pageW, int pageH);   // 保证纹理/像素缓冲够大
void inkShiftY(App& a, float dy);               // 整页墨迹上/下移（正文变长时用）
void inkRebuild(App& a);                        // 清空重画所有笔迹
void inkAddSegment(App& a, ImU32 color, float radius, V2 p0, V2 p1, bool erase);
void inkUploadDirty(App& a);                    // 有脏矩形就上传
void inkFree(App& a);

// ---------------------------------------------------------------------------
//  OpenGL（notes_gl.cpp）
// ---------------------------------------------------------------------------
struct Renderer {
    unsigned prog   = 0;   // 模型
    unsigned bgProg = 0;   // 视口背景（渐变 + 柔光）
    int      uMVP = -1, uModel = -1, uBase = -1, uCam = -1;
    int      uBgTop = -1, uBgBot = -1;

    unsigned emptyVao = 0;
    unsigned vao = 0, vbo = 0, ibo = 0;
    int      indexCount = 0;
    V3       base{ 0.84f, 0.82f, 0.80f };   // 模型底色

    unsigned fbo = 0, colorTex = 0, depthRb = 0;
    int      fbW = 0, fbH = 0;

    bool ok = false;
};

bool rendererInit(Renderer& r);
void rendererShutdown(Renderer& r);

// 传一组 (pos3, nrm3) 交错顶点 + 索引；会自动归一化到"单位球半径 1"
void rendererSetMesh(Renderer& r, const float* verts, int vertexCount, const uint32_t* indices,
                     int indexCount);

bool rendererEnsureFbo(Renderer& r, int w, int h);

// 把模型画进 FBO（渐变背景 + 两盏灯 + rim）。返回后当前 framebuffer 已经复位成 0。
void rendererView(Renderer& r, int w, int h, float yaw, float pitch, float zoom);

// 内置模型 / glb 载入
void modelBuildKnot(Renderer& r);
bool modelLoadGlb(Renderer& r, const char* path, std::string& err);

}  // namespace notes
