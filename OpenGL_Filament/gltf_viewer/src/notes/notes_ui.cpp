// ============================================================================
//  3D 笔记 —— 界面
//
//  一屏就只有一张纸：
//      标题（可编辑）
//      内嵌 3D 视口（拖 = 转模型，滚轮 = 缩放，双击 = 复位）
//      正文（InputTextMultiline，写长了纸跟着长）
//      手写区（墨迹纹理 + 自绘画布，画到底了纸也继续长）
//
//  纸本身放在一个滚动区里，所以内容再多也只是往下滚，不再有"页面写满"这回事。
// ============================================================================
#include "notes_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace notes {
namespace {

const char* const kSavePath = "notes_data.txt";

const ImU32 kInkColors[] = {
    IM_COL32(28, 32, 42, 255),     // 墨黑
    IM_COL32(196, 74, 58, 255),    // 砖红
    IM_COL32(46, 104, 176, 255),   // 靛蓝
    IM_COL32(52, 128, 82, 255),    // 松绿
    IM_COL32(214, 148, 40, 255),   // 土黄
};

// ImGui 的 std::string 输入框回调
int resizeCallback(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(static_cast<size_t>(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}

bool inputString(const char* id, std::string& s, ImGuiInputTextFlags flags = 0) {
    return ImGui::InputText(id, s.data(), s.capacity() + 1,
                            flags | ImGuiInputTextFlags_CallbackResize, resizeCallback, &s);
}

bool inputStringMultiline(const char* id, std::string& s, const ImVec2& size,
                          ImGuiInputTextFlags flags = 0) {
    return ImGui::InputTextMultiline(id, s.data(), s.capacity() + 1, size,
                                     flags | ImGuiInputTextFlags_CallbackResize, resizeCallback,
                                     &s);
}

// 估算正文的高度：按行 + 折行。比让 ImGui 自己量简单，误差一点点无所谓 ——
// 反正下一帧还会重新算。
float measureTextH(const std::string& text, float wrapW) {
    const float lineH = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
    if (text.empty()) {
        return lineH;
    }
    float  h     = 0.0f;
    size_t start = 0;
    while (true) {
        const size_t nl = text.find('\n', start);
        const size_t len = (nl == std::string::npos) ? std::string::npos : nl - start;
        const std::string line = text.substr(start, len);
        float w = ImGui::CalcTextSize(line.c_str()).x;
        int   rows = 1;
        if (wrapW > 1.0f && w > wrapW) {
            rows = static_cast<int>(std::ceil(w / wrapW));
        }
        h += lineH * static_cast<float>(rows);
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1;
    }
    return h;
}

float strokeMaxY(const Doc& d) {
    float m = 0.0f;
    for (const Stroke& s : d.strokes) {
        for (const V2& p : s.pts) {
            if (p.y > m) {
                m = p.y;
            }
        }
    }
    return m;
}

void paperBackdrop(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding) {
    for (int i = 7; i >= 1; --i) {
        const float t = static_cast<float>(i) / 7.0f;
        dl->AddRectFilled(ImVec2(p0.x - i * 2.0f, p0.y - i * 1.0f + 8.0f),
                          ImVec2(p1.x + i * 2.0f, p1.y + i * 2.0f + 8.0f),
                          IM_COL32(0, 0, 0, static_cast<int>(16.0f * (1.0f - t) + 4.0f)),
                          rounding + static_cast<float>(i));
    }
    dl->AddRectFilled(p0, p1, IM_COL32(249, 248, 244, 255), rounding);
}

bool toolButton(const char* label, bool active, const ImVec2& size = ImVec2(0, 0)) {
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.30f, 0.50f, 0.82f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.36f, 0.57f, 0.90f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.28f, 0.46f, 0.76f, 1.0f));
    }
    const bool hit = ImGui::Button(label, size);
    if (active) {
        ImGui::PopStyleColor(3);
    }
    return hit;
}

}  // namespace

// ---------------------------------------------------------------------------
//  主题
// ---------------------------------------------------------------------------
void uiApplyStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding    = 0.0f;
    s.ChildRounding     = 8.0f;
    s.FrameRounding     = 6.0f;
    s.GrabRounding      = 6.0f;
    s.ScrollbarRounding = 8.0f;
    s.WindowBorderSize  = 0.0f;
    s.ChildBorderSize   = 0.0f;
    s.FramePadding      = ImVec2(10, 6);
    s.ItemSpacing       = ImVec2(10, 8);
    s.ScrollbarSize     = 12.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]        = ImVec4(0.098f, 0.104f, 0.118f, 1.0f);
    c[ImGuiCol_ChildBg]         = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_Text]            = ImVec4(0.90f, 0.91f, 0.93f, 1.0f);
    c[ImGuiCol_TextDisabled]    = ImVec4(0.55f, 0.57f, 0.62f, 1.0f);
    c[ImGuiCol_FrameBg]         = ImVec4(0.16f, 0.17f, 0.20f, 1.0f);
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0.21f, 0.23f, 0.28f, 1.0f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0.25f, 0.28f, 0.34f, 1.0f);
    c[ImGuiCol_Button]          = ImVec4(0.18f, 0.19f, 0.23f, 1.0f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0.26f, 0.30f, 0.38f, 1.0f);
    c[ImGuiCol_ButtonActive]    = ImVec4(0.33f, 0.42f, 0.58f, 1.0f);
    c[ImGuiCol_Header]          = ImVec4(0.23f, 0.27f, 0.35f, 1.0f);
    c[ImGuiCol_HeaderHovered]   = ImVec4(0.28f, 0.33f, 0.42f, 1.0f);
    c[ImGuiCol_CheckMark]       = ImVec4(0.60f, 0.78f, 1.00f, 1.0f);
    c[ImGuiCol_SliderGrab]      = ImVec4(0.58f, 0.74f, 1.00f, 1.0f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.66f, 0.82f, 1.00f, 1.0f);
    c[ImGuiCol_ScrollbarBg]     = ImVec4(0.07f, 0.075f, 0.085f, 1.0f);
    c[ImGuiCol_ScrollbarGrab]   = ImVec4(0.26f, 0.28f, 0.33f, 1.0f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.34f, 0.37f, 0.44f, 1.0f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.40f, 0.45f, 0.55f, 1.0f);
    c[ImGuiCol_Separator]       = ImVec4(0.24f, 0.26f, 0.30f, 1.0f);
    c[ImGuiCol_PopupBg]         = ImVec4(0.12f, 0.13f, 0.15f, 1.0f);
    c[ImGuiCol_TextSelectedBg]  = ImVec4(0.30f, 0.48f, 0.80f, 0.55f);
    c[ImGuiCol_NavHighlight]    = ImVec4(0.40f, 0.60f, 0.90f, 1.0f);
}

// ---------------------------------------------------------------------------
//  整页
// ---------------------------------------------------------------------------
void uiDraw(App& a) {
    ImGuiIO& io = ImGui::GetIO();
    a.winW      = static_cast<int>(io.DisplaySize.x);
    a.winH      = static_cast<int>(io.DisplaySize.y);

    const float barH = 50.0f;

    // ---------------- 快捷键 ----------------
    if (!io.WantTextInput) {
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) && docCanUndo(a.doc)) {
            docUndo(a.doc);
            inkRebuild(a);
            appToast(a, "已撤销");
        }
        if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_Y, false) ||
                           (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false))) &&
            docCanRedo(a.doc)) {
            docRedo(a.doc);
            inkRebuild(a);
            appToast(a, "已重做");
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            if (docSave(a.doc, kSavePath)) {
                appToast(a, "已保存到 %s", kSavePath);
            } else {
                appToast(a, "保存失败：%s", kSavePath);
            }
        }
    }

    // ---------------- 工具栏 ----------------
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, barH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 8));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.115f, 0.122f, 0.142f, 1.0f));
    ImGui::Begin("##bar", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);

    if (ImGui::Button("保存")) {
        if (docSave(a.doc, kSavePath)) {
            appToast(a, "已保存到 %s", kSavePath);
        } else {
            appToast(a, "保存失败：%s", kSavePath);
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    if (toolButton("画笔", a.tool == Tool::Pen)) {
        a.tool = Tool::Pen;
    }
    ImGui::SameLine();
    if (toolButton("橡皮", a.tool == Tool::Eraser)) {
        a.tool = Tool::Eraser;
    }
    ImGui::SameLine();
    if (toolButton("只看", a.tool == Tool::Select)) {
        a.tool = Tool::Select;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    for (int i = 0; i < static_cast<int>(sizeof(kInkColors) / sizeof(kInkColors[0])); ++i) {
        ImGui::PushID(i);
        const bool active = (a.penColor == kInkColors[i]);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.55f, 0.78f, 1.0f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        if (ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(kInkColors[i]),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha,
                               ImVec2(22, 22))) {
            a.penColor = kInkColors[i];
            a.tool     = Tool::Pen;
        }
        if (active) {
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
        ImGui::SameLine();
    }

    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130.0f);
    ImGui::SliderFloat("##w", &a.penWidth, 2.0f, 26.0f, "%.0f px");
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    if (!docCanUndo(a.doc)) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button("撤销")) {
        docUndo(a.doc);
        inkRebuild(a);
    }
    if (!docCanUndo(a.doc)) {
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    if (!docCanRedo(a.doc)) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button("重做")) {
        docRedo(a.doc);
        inkRebuild(a);
    }
    if (!docCanRedo(a.doc)) {
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    if (ImGui::Button("清空笔迹")) {
        docPushUndo(a.doc);
        a.doc.strokes.clear();
        inkRebuild(a);
        appToast(a, "笔迹已清空（可撤销）");
    }

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::Checkbox("自转", &a.autoSpin);

    // 右边：统计
    char stats[160];
    std::snprintf(stats, sizeof(stats), "笔迹 %d 笔   ·   纸 %.0f × %.0f   ·   %s",
                  static_cast<int>(a.doc.strokes.size()), page::kWidth, a.pageH,
                  a.modelName.c_str());
    const float statsW = ImGui::CalcTextSize(stats).x;
    ImGui::SameLine(ImGui::GetWindowWidth() - statsW - 24.0f);
    ImGui::TextDisabled("%s", stats);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    // ---------------- 纸（滚动区） ----------------
    ImGui::SetNextWindowPos(ImVec2(0, barH));
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, io.DisplaySize.y - barH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.098f, 0.104f, 0.118f, 1.0f));
    ImGui::Begin("##scroll", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);

    // 滚轮在模型上时是缩放模型，不该顺带把纸也滚走：把这一帧的滚动量还回去
    if (a.modelHovered && io.MouseWheel != 0.0f) {
        ImGui::SetScrollY(a.scrollY);
    }

    // 正文多高 → 手写区跟着走
    // 注意：InputTextMultiline 的折行宽度取的是"当前内容区剩余宽度 - 滚动条宽"，
    // 所以正文外面套一个正好 contentW 宽的子窗口，折行才和控件宽度对得上。
    const float wrapW = page::kContentW - ImGui::GetStyle().ScrollbarSize;
    float textH = std::floor(measureTextH(a.doc.text, wrapW)) + 8.0f;
    if (textH < 34.0f) {
        textH = 34.0f;
    }
    // 就算还没写字，也给一块像样的输入区（不然点都点不中）
    if (textH < 150.0f) {
        textH = 150.0f;
    }

    const float modelY = page::kPadY + page::kTitleH + page::kGap;
    float       inkTop = modelY + page::kModelH + page::kGap + textH + page::kGap;

    // 纸上的东西要跟着纸走：正文变长/变短 → 笔迹整体平移
    if (a.inkOriginY >= 0.0f) {
        const int d = static_cast<int>(std::lround(inkTop - a.inkOriginY));
        if (d != 0) {
            inkShiftY(a, static_cast<float>(d));
            a.inkOriginY += static_cast<float>(d);
            inkTop = a.inkOriginY;
        }
    } else {
        a.inkOriginY = inkTop;
    }

    const float maxY = strokeMaxY(a.doc);
    float       inkH = page::kInkMinH;
    const float need = maxY + 90.0f - inkTop;
    if (need > inkH) {
        inkH = need;
    }
    inkH = std::ceil(inkH);

    float pageH = inkTop + inkH + page::kPadY;
    if (pageH < page::kMinH) {
        pageH = page::kMinH;
    }
    if (pageH > page::kMaxH) {
        pageH = page::kMaxH;
    }
    a.pageH = pageH;

    // 第一次打开时的示例笔迹：位置得跟着手写区走，所以放在这里补
    if (a.demoStroke) {
        a.demoStroke = false;
        Stroke s;
        s.width = 5.0f;
        s.color = IM_COL32(196, 74, 58, 255);
        const float y0 = inkTop + 54.0f;
        const int   n  = 110;
        for (int i = 0; i <= n; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n);
            s.pts.push_back({ 92.0f + t * (page::kWidth - 184.0f),
                              y0 + std::sin(t * 7.5f) * 22.0f });
        }
        a.doc.strokes.push_back(std::move(s));
        const Stroke& cur = a.doc.strokes.back();
        for (size_t i = 1; i < cur.pts.size(); ++i) {
            inkAddSegment(a, cur.color, cur.width * 0.5f, cur.pts[i - 1], cur.pts[i], false);
        }
    }

    // 居中
    const float availW = ImGui::GetContentRegionAvail().x;
    float       pageX  = (availW - page::kWidth) * 0.5f;
    if (pageX < 14.0f) {
        pageX = 14.0f;
    }
    ImGui::SetCursorPos(ImVec2(pageX, 18.0f));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##page", ImVec2(page::kWidth, pageH), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    a.pageOrigin = ImGui::GetWindowPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    paperBackdrop(dl, a.pageOrigin, ImVec2(a.pageOrigin.x + page::kWidth, a.pageOrigin.y + pageH),
                  8.0f);

    // ---- 标题 ----
    const bool bigFont = (a.fontBig != nullptr);
    ImGui::SetCursorScreenPos(ImVec2(a.pageOrigin.x + page::kPadX - 2.0f,
                                     a.pageOrigin.y + page::kPadY - 8.0f));
    if (bigFont) {
        ImGui::PushFont(a.fontBig, 30.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0.03f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0.05f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.11f, 0.13f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
    ImGui::SetNextItemWidth(page::kContentW);
    inputString("##title", a.doc.title);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    if (bigFont) {
        ImGui::PopFont();
    }

    // ---- 内嵌 3D ----
    const ImVec2 modelMin(a.pageOrigin.x + (page::kWidth - page::kModelW) * 0.5f,
                          a.pageOrigin.y + modelY);
    const ImVec2 modelMax(modelMin.x + page::kModelW, modelMin.y + page::kModelH);

    ImGui::SetCursorScreenPos(modelMin);
    ImGui::InvisibleButton("##model", ImVec2(page::kModelW, page::kModelH));
    const bool modelHovered = ImGui::IsItemHovered();
    const bool modelActive  = ImGui::IsItemActive();
    a.modelHovered          = modelHovered;
    a.modelDrag             = modelActive;

    if (modelHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (io.MouseWheel != 0.0f) {
            a.modelZoom *= std::pow(1.12f, io.MouseWheel);
            a.modelZoom = std::max(0.55f, std::min(3.20f, a.modelZoom));
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            a.modelYaw   = 0.55f;
            a.modelPitch = 0.22f;
            a.modelZoom  = 1.0f;
        }
    }
    if (modelActive && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        a.modelYaw += io.MouseDelta.x * 0.011f;
        a.modelPitch += io.MouseDelta.y * 0.009f;
        a.modelPitch = std::max(-1.30f, std::min(1.30f, a.modelPitch));
    }

    if (a.fboColor != 0) {
        dl->AddImageRounded(static_cast<ImTextureID>(a.fboColor), modelMin, modelMax,
                            ImVec2(0, 1), ImVec2(1, 0), IM_COL32_WHITE, 10.0f);
    } else {
        dl->AddRectFilled(modelMin, modelMax, IM_COL32(18, 20, 25, 255), 10.0f);
    }
    dl->AddRect(modelMin, modelMax, IM_COL32(255, 255, 255, 24), 10.0f, 0, 1.0f);
    dl->AddText(ImVec2(modelMin.x + 16.0f, modelMin.y + 14.0f), IM_COL32(255, 255, 255, 110),
                a.modelName.c_str());
    {
        const char*  hint = "拖动旋转 · 滚轮缩放 · 双击复位";
        const ImVec2 hs   = ImGui::CalcTextSize(hint);
        dl->AddText(ImVec2(modelMax.x - hs.x - 16.0f, modelMax.y - hs.y - 14.0f),
                    IM_COL32(255, 255, 255, 105), hint);
    }

    // ---- 正文 ----
    const float textY = modelY + page::kModelH + page::kGap;
    ImGui::SetCursorScreenPos(ImVec2(a.pageOrigin.x + page::kPadX, a.pageOrigin.y + textY));
    a.bodyOrigin = ImVec2(a.pageOrigin.x + page::kPadX, a.pageOrigin.y + textY);
    a.bodySize   = ImVec2(page::kContentW, textH);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0.02f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0.03f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.16f, 0.17f, 0.20f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##textbox", ImVec2(page::kContentW, textH), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::SetCursorPos(ImVec2(0, 0));
    inputStringMultiline("##body", a.doc.text, ImVec2(page::kContentW, textH - 4.0f));
    if (a.doc.text.empty() && !ImGui::IsItemActive()) {
        const ImVec2 hintPos(a.bodyOrigin.x + 2.0f, a.bodyOrigin.y + 2.0f);
        dl->AddText(hintPos, IM_COL32(150, 148, 140, 200), "点这里输入文字…");
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);

    // ---- 手写区 ----
    const ImVec2 inkMin(a.pageOrigin.x, a.pageOrigin.y + inkTop);
    const ImVec2 inkMax(a.pageOrigin.x + page::kWidth, a.pageOrigin.y + inkTop + inkH);
    a.inkOrigin = inkMin;
    a.inkSize   = ImVec2(page::kWidth, inkH);

    dl->AddLine(ImVec2(inkMin.x + page::kPadX, inkMin.y + 0.5f),
                ImVec2(inkMax.x - page::kPadX, inkMin.y + 0.5f), IM_COL32(0, 0, 0, 26), 1.0f);

    if (a.inkTex != 0 && a.inkAllocH > 0) {
        const float v0 = inkTop / static_cast<float>(a.inkAllocH);
        const float v1 = (inkTop + inkH) / static_cast<float>(a.inkAllocH);
        dl->AddImage(static_cast<ImTextureID>(a.inkTex), inkMin, inkMax, ImVec2(0, v0),
                     ImVec2(1, v1));
    }

    if (a.doc.strokes.empty()) {
        const char*  hint = "在这里手写 —— 先在上面选画笔";
        const ImVec2 hs   = ImGui::CalcTextSize(hint);
        dl->AddText(ImVec2(inkMin.x + (page::kWidth - hs.x) * 0.5f, inkMin.y + 44.0f),
                    IM_COL32(150, 148, 140, 170), hint);
    }

    ImGui::SetCursorScreenPos(inkMin);
    ImGui::InvisibleButton("##ink", a.inkSize, ImGuiButtonFlags_MouseButtonLeft);

    // 笔尖预览：一个小圆圈，免得不知道当前笔多粗
    if (ImGui::IsItemHovered() && a.tool != Tool::Select) {
        const float r = (a.tool == Tool::Eraser) ? (a.penWidth * 0.7f) : (a.penWidth * 0.5f);
        dl->AddCircle(io.MousePos, std::max(1.5f, r), IM_COL32(40, 44, 56, 120), 0, 1.2f);
        dl->AddCircle(io.MousePos, std::max(1.5f, r) + 1.0f, IM_COL32(255, 255, 255, 140), 0, 1.0f);
    }

    // 屏幕 → 纸面坐标（限制在手写区里）
    auto toPage = [&](const ImVec2& m) {
        V2 p{ m.x - a.pageOrigin.x, m.y - a.pageOrigin.y };
        // 墨迹纹理这一帧可能还没长到纸尾，先别画到缓冲外面去（下一帧就补上了）
        const float inkBottom = (a.inkAllocH > 0)
                                        ? std::min(inkTop + inkH - 2.0f,
                                                   static_cast<float>(a.inkAllocH) - 60.0f)
                                        : (inkTop + inkH - 2.0f);
        p.x = std::max(4.0f, std::min(page::kWidth - 4.0f, p.x));
        p.y = std::max(inkTop + 2.0f, std::min(inkBottom, p.y));
        return p;
    };

    if (a.tool != Tool::Select && ImGui::IsItemActivated()) {
        docPushUndo(a.doc);
        Stroke s;
        s.color = a.penColor;
        s.width = (a.tool == Tool::Eraser) ? (a.penWidth * 1.4f) : a.penWidth;
        s.erase = (a.tool == Tool::Eraser);

        const V2 p = toPage(io.MousePos);
        s.pts.push_back(p);
        a.doc.strokes.push_back(std::move(s));
        a.activeStroke = a.doc.strokes.size() - 1;
        a.drawing      = true;
        a.lastPt       = p;

        const Stroke& cur = a.doc.strokes[a.activeStroke];
        inkAddSegment(a, cur.color, cur.width * 0.5f, p, p, cur.erase);
    }

    if (a.drawing && ImGui::IsItemActive()) {
        const V2    p  = toPage(io.MousePos);
        const float dx = p.x - a.lastPt.x;
        const float dy = p.y - a.lastPt.y;
        if (dx * dx + dy * dy > 0.30f) {
            Stroke& s = a.doc.strokes[a.activeStroke];
            s.pts.push_back(p);
            inkAddSegment(a, s.color, s.width * 0.5f, a.lastPt, p, s.erase);
            a.lastPt = p;
        }
    }
    if (a.drawing && ImGui::IsItemDeactivated()) {
        a.drawing = false;
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    // 底部留白（不然最后一屏贴边）
    ImGui::Dummy(ImVec2(1, 24));
    a.scrollY = ImGui::GetScrollY();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    // ---------------- toast ----------------
    if (a.toastTimer > 0.0f && !a.toast.empty()) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 ts = ImGui::CalcTextSize(a.toast.c_str());
        const ImVec2 p0(io.DisplaySize.x * 0.5f - ts.x * 0.5f - 18.0f,
                        io.DisplaySize.y - 64.0f);
        const ImVec2 p1(io.DisplaySize.x * 0.5f + ts.x * 0.5f + 18.0f,
                        io.DisplaySize.y - 64.0f + ts.y + 18.0f);
        fg->AddRectFilled(p0, p1, IM_COL32(28, 32, 40, 235), 8.0f);
        fg->AddRect(p0, p1, IM_COL32(255, 255, 255, 28), 8.0f);
        fg->AddText(ImVec2(p0.x + 18.0f, p0.y + 9.0f), IM_COL32(236, 238, 242, 255),
                    a.toast.c_str());
    }
}

}  // namespace notes
