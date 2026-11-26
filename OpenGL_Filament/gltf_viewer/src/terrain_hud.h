// ============================================================================
//  terrain_hud.h —— 地形浏览器自己的 ImGui 层
//
//  为什么不直接复用 ui.cpp 的 UiLayer：
//    UiLayer 的字体图集是"常用汉字 + kPanelGlyphs"烘出来的，kPanelGlyphs 是
//    给 modelviewer / shadowlab 的面板用的清单。地形这里有 19 个地名（骊、
//    潼、阿房宫……），要加字就得改那份共享清单 —— 而改图集会改变所有 exe 的
//    面板 UV，把 shadowlab 那 11 张基线图的 md5 全部弄脏。
//
//    所以这里另建一个 ImGui 上下文 + 自己的字符集（常用汉字 + 本程序的全部
//    文案，运行时收集），和 ui.cpp 完全隔离，互不影响。
// ============================================================================
#pragma once

// windows.h 的 min/max 宏会把 filament 的 <utils/bitset.h> 之类搅烂
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <functional>

namespace filament {
class Engine;
class View;
}

class TerrainHud {
public:
    // glyphText：本程序用到的全部汉字（用于烘字体图集，缺字会在控制台报 U+XXXX）
    bool create(filament::Engine* engine, HWND hwnd, const char* glyphText);
    void destroy(filament::Engine* engine);

    bool ready() const noexcept { return mReady; }

    filament::View* view() const noexcept { return mView; }

    bool wantsMouse() const noexcept;
    bool wantsKeyboard() const noexcept;

    void feedMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void setDisplaySize(int width, int height);

    // 每帧：NewFrame -> draw() -> 转成 Filament 的渲染对象。
    // 调用方随后要 renderer->render(view()) 才会真的画出来。
    void render(float dtSeconds, const std::function<void()>& draw);

private:
    filament::View* mView = nullptr;
    void*          mHelper = nullptr;   // filagui::ImGuiHelper*
    void*          mContext = nullptr;  // ImGuiContext*
    bool           mReady = false;
    int            mWidth = 0;
    int            mHeight = 0;
};
