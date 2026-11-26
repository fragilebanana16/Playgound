// ============================================================================
//  terrain_hud.cpp —— 地形浏览器的 ImGui 层（独立字体图集，见头文件注释）
// ============================================================================
#include "terrain_hud.h"

#include <imgui.h>
#include <imgui_impl_win32.h>

#include <filagui/ImGuiHelper.h>

#include <filament/Engine.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <utils/Path.h>

#include <cstdio>
#include <string>

using namespace filament;

// 这个版本的 imgui_impl_win32.h 里声明被 #if 0 掉了（用 Ex 版本替代），
// 官方 cpp 里仍然导出这个符号 —— ui.cpp 也是自己 extern 一遍，照抄。
// 注意：必须放在匿名 namespace **外面**，否则会变成内部链接（链接期找不到）。
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
        HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

const char* const kCjkFontCandidates[] = {
    "C:/Windows/Fonts/msyh.ttc",     // 微软雅黑
    "C:/Windows/Fonts/simhei.ttf",   // 黑体
    "C:/Windows/Fonts/Deng.ttf",     // 等线
};

ImVector<ImWchar> gFontRanges;

// 逐字检查字体里到底有没有这个字模（缺了 ImGui 会静默画成 "?"）
void verifyCoverage(ImFont* font, const char* text) {
    std::string missing;
    char buf[16];
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p != 0;) {
        unsigned int cp;
        if (p[0] < 0x80)      { cp = p[0];                                     p += 1; }
        else if (p[0] < 0xE0) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);    p += 2; }
        else                  { cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6)
                                     | (p[2] & 0x3Fu);                          p += 3; }
        if (!font->IsGlyphInFont(static_cast<ImWchar>(cp))) {
            std::snprintf(buf, sizeof(buf), "U+%04X ", cp);
            missing += buf;
        }
    }
    if (!missing.empty()) {
        std::printf("[hud] 字体缺这些字模（会显示成 ?）：%s\n", missing.c_str());
        std::fflush(stdout);
    }
}

void addHudFont(ImGuiIO& io, const char* glyphText) {
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    if (glyphText != nullptr) {
        builder.AddText(glyphText);
    }
    builder.BuildRanges(&gFontRanges);

    for (const char* path : kCjkFontCandidates) {
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        ImFont* font = io.Fonts->AddFontFromFileTTF(path, 17.0f, nullptr, gFontRanges.Data);
        if (font != nullptr) {
            std::printf("[hud] 字体：%s（%d 段字模范围）\n", path, gFontRanges.Size / 2);
            std::fflush(stdout);
            verifyCoverage(font, glyphText ? glyphText : "");
            return;
        }
    }
    io.Fonts->AddFontDefault();
    std::printf("[hud] 没找到中文字体，地名会显示成 ?\n");
    std::fflush(stdout);
}

} // namespace

bool TerrainHud::create(Engine* engine, HWND hwnd, const char* glyphText) {
    // 面板材质先探一下：缺 materials/uiBlit.filamat 就干净地放弃 UI
    if (GetFileAttributesA("materials/uiBlit.filamat") == INVALID_FILE_ATTRIBUTES) {
        std::fprintf(stderr,
                "[hud] 读不到 materials/uiBlit.filamat，这一轮不画 HUD\n");
        return false;
    }

    mView = engine->createView();

    ImGui::CreateContext();
    mContext = ImGui::GetCurrentContext();
    ImGuiIO& io = ImGui::GetIO();
    addHudFont(io, glyphText);

    mHelper = new filagui::ImGuiHelper(engine, mView,
            utils::Path("<hud-font-loaded-by-caller>"),
            static_cast<ImGuiContext*>(mContext));

    io.IniFilename = nullptr;   // 不往系统目录写 imgui.ini

    if (!ImGui_ImplWin32_InitForOpenGL(hwnd)) {
        std::fprintf(stderr, "[hud] ImGui_ImplWin32_InitForOpenGL 失败，这一轮不画 HUD\n");
        return false;
    }
    mReady = true;
    return true;
}

void TerrainHud::destroy(Engine* engine) {
    if (mHelper != nullptr) {
        delete static_cast<filagui::ImGuiHelper*>(mHelper);
        mHelper = nullptr;
    }
    if (mContext != nullptr) {
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(mContext));
        ImGui::DestroyContext(static_cast<ImGuiContext*>(mContext));
        mContext = nullptr;
    }
    if (mView != nullptr) {
        engine->destroy(mView);
        mView = nullptr;
    }
    mReady = false;
}

bool TerrainHud::wantsMouse() const noexcept {
    if (!mReady) {
        return false;
    }
    return ImGui::GetIO().WantCaptureMouse;
}

bool TerrainHud::wantsKeyboard() const noexcept {
    if (!mReady) {
        return false;
    }
    return ImGui::GetIO().WantCaptureKeyboard;
}

void TerrainHud::feedMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!mReady) {
        return;
    }
    ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
}

void TerrainHud::setDisplaySize(int width, int height) {
    if (!mReady) {
        return;
    }
    mWidth  = width;
    mHeight = height;
    static_cast<filagui::ImGuiHelper*>(mHelper)->setDisplaySize(width, height, 1.0f, 1.0f);
    mView->setViewport({ 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height) });
}

void TerrainHud::render(float dtSeconds, const std::function<void()>& draw) {
    if (!mReady) {
        return;
    }
    ImGui::SetCurrentContext(static_cast<ImGuiContext*>(mContext));
    ImGui_ImplWin32_NewFrame();
    static_cast<filagui::ImGuiHelper*>(mHelper)->render(dtSeconds,
            [&draw](Engine*, View*) { draw(); });
}
