// ============================================================================
//  ui.cpp —— 阶段 3：ImGui 控制面板（实现）
//
//  这里**不出现任何渲染逻辑**：面板只管读写 UiControls（见 ui.h 的分工说明）。
//  唯一碰 Filament 的地方是最下面那个 UiLayer —— 它负责 ImGui 需要的那个
//  专用 View，以及把 ImGui 的 draw list 交给 filagui::ImGuiHelper 去画。
//
//  ImGui 的渲染路径（官方原装，一行没改）：
//      ImGui::Render() 出的 draw list
//        -> filagui::ImGuiHelper 打包成 VertexBuffer / IndexBuffer
//        -> 每个 draw command 一个 MaterialInstance（materials/uiBlit.filamat）
//        -> 挂在 ImGuiHelper 自己的 Scene 上
//        -> 主画面画完后，renderer->render(UI View) 叠上去
// ============================================================================
#include "ui.h"

#include <imgui.h>
#include <imgui_impl_win32.h>

// ★ 官方 1.92 的 imgui_impl_win32.h **只声明了 DPI / alpha 那几个辅助函数**，
//   消息处理函数没在里面（官方的 example_win32_* 也是自己在主程序里声明的），
//   所以这里照着 imgui_impl_win32.cpp:615 的原样再声明一次。
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
        HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

#include <filament/Engine.h>
#include <filament/View.h>
#include <filament/Viewport.h>

#include <filagui/ImGuiHelper.h>

#include <utils/Path.h>

#include <cmath>
#include <cstdio>
#include <string>

using namespace filament;

namespace ui {

namespace {

// ---------------------------------------------------------------------------
// 字体
//
// ImGui 自带的字体（ProggyClean）**只有 ASCII** —— 面板里的中文会显示成一排 "?"。
// 所以从系统字体目录挑一个中文字体来用：
//   * 不往仓库里塞十几 MB 的字体文件，任何 Windows 都自带这几个；
//   * 一个都找不到就退回 ImGui 自带字体（面板照样能用，只是中文看不见），
//     不会因为"少个字体"就跑不起来。
// 字模范围 = 常用汉字（约 2500 个）+ 基本拉丁 + 下面这一串补漏。
// 17px 下一张 2K 贴图就够。
// ---------------------------------------------------------------------------
const char* const kCjkFontCandidates[] = {
    "C:/Windows/Fonts/msyh.ttc",     // 微软雅黑（Win7 起自带）
    "C:/Windows/Fonts/simhei.ttf",   // 黑体
    "C:/Windows/Fonts/Deng.ttf",     // 等线
};

// ★ 面板会用到的 CJK / 全角字符，**全部**列在这里（不只是"常用 2500 汉字"表里没有的）。
//   少一个字的后果是 ImGui 把它画成一个 "?" —— 而且是静默的，所以：
//     * 下面有一道运行时自检（verifyFontCoverage），缺哪个字模就按 U+XXXX 打到控制台；
//     * 构建时还有一道体检（tools\check-ui-glyphs.ps1，POST_BUILD 跑）：
//       它把本文件所有**字符串字面量**里的 CJK / 全角字符抠出来，只要有一个不在这串里
//       就**让构建失败**。所以改了面板文案**必须**重跑一次生成、把这串更新掉。
//
//   生成办法（就是下面这串）：
//     powershell -File tools\check-ui-glyphs.ps1 -Print
//   那个脚本先用状态机把注释剥掉、再抠字面量 —— 不能用正则直接扫：本文件注释里
//   也有引号，一个引号就能把后面的字面量配对全带偏（踩过）。也不要
//   `Get-Content -Raw`：PS 5.1 会按 ANSI 读无 BOM 的 UTF-8，中文直接打碎。
//
//   下面这串是这么抠出来的（按码点排序，含"帧""锥""幂"这类常用表里没有的）。
const char* const kPanelGlyphs        = "、。「」一丁三上下不与世丝丢两严个中串临为主举久么义之乎乘也乳了事二于云些交产亮什介从代令以仰件价任份会但位低住体何作依侧信俯倍倒候值倾偏偿像先光免入全关其具内再写冲决净准减几出函分切利别到制刻剂削前剔剩力加动势勾匀包化区十升半单卖印即厂厅原去参反发取受变叠口另只可台右号吃各合同名后向含启吸告周味命和响哑哪器噪四回围固图圆在地场均坐块坠坡垂型域基填境增声处复外多夜够大天太失头套好如始姿子字存它完官定实室容宽密对导射尊小少就尼局层屏展属左差己已布带帧常幂幅幕干平序应底废度建开异弃引张弦弹强归当形彩影往径很得循微心必快态怎性息悬惯想意感慢懒成或截房所手才打扭找把投抖抗折抛抠报拉拍拖拟拼拽拿持挂指按挡挺换掉掠接控推提搜搬摄摆摇摊撑擎支收改放效敏数整文斑料斜斯新方旋无日时明易映是显晃景暂暗曝曲更替最有期未本术机材条来松板极构枚果染查柱栅标栏样核根格框档棚棱模次止正此步死段每比毛水永汉池沙没治沿法泛泡波注活流浅测消淡深清渡渲源溢滑滚滞满滤漆漏演漫灯灰灵点烁烘然照爆片版物状猛献率环现珠球理生用甩由电画界留疏百的益盏盒盔目直相省看真着瞰知矩短码础硬确碎示离种秒积称移程稳空突窄窗立竖端第等签算管箱簧米类粗糊糙糟系索紧累约级纯纹线组经绑绒绕绘给绷绸编缘缩缺网置翻老考而耗聚背胸能脉脚脱膜臂自致色艺节花英范药落蒙蔽藏行补表被裁装要见观规视角解触认让议设识试话该误说读调负贡责败质贴贵费资走起越跑距跟路踪踹身车转轮软轴轻载辨边过近返还这进远追退适透逐递速造逼遍遮那部都配采里重野量金针钳银铺销错锥键锯镜长闪问间防阳阴阵阶阻附际降限陡除随隐雄集零雾需静非面顶项顺须预频题颜额驱验骨骼高黄黑默鼠齐齿（），：；";

// ★ 这份 ranges 的生命周期要挺到**图集建好**为止：ImGuiHelper 是在它自己的
//   构造函数（也就是下面 AddFontFromFileTTF 返回之后）才调 GetTexDataAsRGBA32()
//   真正去栅格化的，而 ImFontConfig 里存的是这个数组的**指针**。所以放全局。
ImVector<ImWchar> gFontRanges;

// 建完字体逐字查一遍：kPanelGlyphs 里每个字都得有字模。
// 缺字直接在控制台点名（用 U+XXXX，免得被控制台编码吃掉）。
void verifyFontCoverage(ImFont* font) {
    std::string missing;
    char        buf[16];
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(kPanelGlyphs);
            *p != 0; ) {
        unsigned int cp;
        if (p[0] < 0x80)      { cp = p[0];                                     p += 1; }
        else if (p[0] < 0xE0) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);   p += 2; }
        else                  { cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6)
                                     | (p[2] & 0x3Fu);                         p += 3; }
        if (!font->IsGlyphInFont(static_cast<ImWchar>(cp))) {
            std::snprintf(buf, sizeof(buf), "U+%04X ", cp);
            missing += buf;
        }
    }
    if (!missing.empty()) {
        std::printf("[ui] 字体里缺这些字模（会显示成 ?）：%s\n", missing.c_str());
        std::fflush(stdout);
    }
}

void addUiFont(ImGuiIO& io) {
    // 常用汉字 + 基本拉丁，再把手写的那串补漏加进去
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    builder.AddText(kPanelGlyphs);
    builder.BuildRanges(&gFontRanges);

    for (const char* path : kCjkFontCandidates) {
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        ImFont* font = io.Fonts->AddFontFromFileTTF(path, 17.0f, nullptr,
                gFontRanges.Data);
        if (font != nullptr) {
            std::printf("[ui] 面板字体：%s（%d 段字模范围）\n", path, gFontRanges.Size / 2);
            std::fflush(stdout);
            verifyFontCoverage(font);
            return;
        }
    }
    io.Fonts->AddFontDefault();
    std::printf("[ui] 没找到中文字体，面板退回 ImGui 自带字体（中文会显示成 ?）\n");
    std::fflush(stdout);
}

// 顺序必须和 filament::ShadowType 的枚举顺序一致（Options.h: PCF=0, VSM=1,
// DPCF=2(已废弃), PCSS=3）—— 面板存的就是这个整数。
const char* const kSsaoQualities[] = { "LOW", "MEDIUM", "HIGH（官方默认）", "ULTRA" };
const char* const kShadowTypes[]   = {
        "PCF（官方默认）", "VSM", "DPCF（已废弃→PCSS）", "PCSS（软阴影，贵）" };

}  // namespace


// ---------------------------------------------------------------------------
// 面板本体
// ---------------------------------------------------------------------------
void applyPaintPreset(int mode, UiControls& c) {
    c.paintMode = mode;
    switch (mode) {
    case 1:   // 流光溢彩：深色金属底色 -> 珠光蓝紫（SU7 演示里那个"海湾蓝"的路线）
        c.paintColor[0] = 0.05f; c.paintColor[1] = 0.38f; c.paintColor[2] = 0.45f;
        c.paintTop[0]   = 0.22f; c.paintTop[1]   = 0.32f; c.paintTop[2]   = 0.62f;
        c.paintIridescence = 1.00f;
        c.paintIridPower   = 1.80f;
        c.paintMetallic    = 0.95f;
        c.paintRoughness   = 0.24f;
        c.paintClearCoat   = 1.00f;
        c.paintFlake       = 0.05f;
        break;
    case 2:   // 极夜黑：几乎黑的金属底色，侧面泛一抹紫红 —— 夜幕下最显沉稳
        c.paintColor[0] = 0.010f; c.paintColor[1] = 0.012f; c.paintColor[2] = 0.018f;
        c.paintTop[0]   = 0.42f;  c.paintTop[1]   = 0.120f; c.paintTop[2]   = 0.60f;
        c.paintIridescence = 1.00f;
        c.paintIridPower   = 1.80f;
        c.paintMetallic    = 0.90f;
        c.paintRoughness   = 0.20f;
        c.paintClearCoat   = 1.00f;
        c.paintFlake       = 0.03f;
        break;
    case 3:   // 金属银：经典珍珠银，弱珠光 + 碎亮片
        c.paintColor[0] = 0.72f; c.paintColor[1] = 0.74f; c.paintColor[2] = 0.78f;
        c.paintTop[0]   = 0.80f; c.paintTop[1]   = 0.72f; c.paintTop[2]   = 0.88f;
        c.paintIridescence = 0.30f;
        c.paintIridPower   = 2.00f;
        c.paintMetallic    = 1.00f;
        c.paintRoughness   = 0.28f;
        c.paintClearCoat   = 1.00f;
        c.paintFlake       = 0.09f;
        break;
    case 4:   // 哑光黑：几乎没清漆，靠柔光箱在漆面上那层薄高光
        c.paintColor[0] = 0.020f; c.paintColor[1] = 0.020f; c.paintColor[2] = 0.022f;
        c.paintTop[0]   = 0.030f; c.paintTop[1]   = 0.030f; c.paintTop[2]   = 0.034f;
        c.paintIridescence = 0.00f;
        c.paintIridPower   = 1.00f;
        c.paintMetallic    = 0.10f;
        c.paintRoughness   = 0.55f;
        c.paintClearCoat   = 0.15f;
        c.paintFlake       = 0.00f;
        break;
    case 5:   // 自定义：字段原样保留（滑块当前的值就是它）
    case 0:   // 原厂：main.cpp 会把 glTF 原来的材质实例装回去
    default:
        break;
    }
}

void drawPanel(UiControls& c) {
    const ImGuiIO& io = ImGui::GetIO();

    // 固定侧边栏：位置和大小每帧都强制设一遍，ImGui 的 .ini 布局持久化对它
    // 没有任何影响（io.IniFilename 在 create() 里也直接关掉了），截图可复现。
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kPanelWidth, io.DisplaySize.y), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.88f);

    const ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;

    if (!ImGui::Begin("ModelViewer 控制面板", nullptr, flags)) {
        ImGui::End();
        return;
    }

    // 面板改过任何"渲染状态"控件就置一次 dirty（见 ui.h 的说明）。
    // 阻尼 / 视场角 / 面板显隐是主循环直接读的，不算渲染状态，所以不置。
    bool dirty = false;

    // 滑块 / 下拉框的宽度。ImGui 默认给窗口宽度的 65%（340 → 221px），
    // 留给右边标签的位置就不够了 —— "淡出半径（× 半径）"这种会被裁掉半个字。
    // 收窄到 150px，本面板所有标签都能完整显示。
    ImGui::PushItemWidth(150.0f);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.84f, 0.42f, 1.0f));
    ImGui::TextUnformatted("ModelViewer 控制面板");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("(F1 隐藏)");
    ImGui::Separator();

    // =====================================================================
    // 信息（只读）
    // =====================================================================
    if (ImGui::CollapsingHeader("信息", ImGuiTreeNodeFlags_DefaultOpen)) {
        const UiControls::Info& i = c.info;
        if (i.frameMs > 0.01f) {
            ImGui::Text("%.2f ms/帧   %.0f FPS", i.frameMs, i.fps);
        } else {
            // --shot 是在第一帧上截的，那时候还没有"上一帧"可算
            ImGui::TextDisabled("（第 1 帧，还没有帧耗时）");
        }
        ImGui::TextDisabled("%d x %d   第 %llu 帧   %s",
                i.width, i.height,
                static_cast<unsigned long long>(i.frameIndex), i.backend);
        ImGui::Spacing();

        ImGui::TextDisabled("内容");
        ImGui::SameLine();
        if (i.isTriangle) {
            ImGui::TextUnformatted(i.content.c_str());
        } else {
            // 路径可能很长，折行显示，别把面板撑宽
            ImGui::TextWrapped("%s", i.content.c_str());
        }
        ImGui::TextDisabled("实体 %zu   可绘制 %zu（视锥内 %d）",
                i.entities, i.renderables, i.visibleRenderables);
        ImGui::TextDisabled("包围盒 (%.3f %.3f %.3f) ~ (%.3f %.3f %.3f)",
                i.boundsMin[0], i.boundsMin[1], i.boundsMin[2],
                i.boundsMax[0], i.boundsMax[1], i.boundsMax[2]);
        ImGui::Spacing();

        ImGui::TextDisabled("相机");
        ImGui::Text("eye    (%.3f %.3f %.3f)", i.eye[0], i.eye[1], i.eye[2]);
        ImGui::Text("look   (%.3f %.3f %.3f)", i.target[0], i.target[1], i.target[2]);
        ImGui::Text("pivot  (%.3f %.3f %.3f)", i.pivot[0], i.pivot[1], i.pivot[2]);
        ImGui::Text("距离 %.3f   半径 %.3f", i.distToCenter, i.radius);
        ImGui::Text("near %.3f   far %.3f", i.nearZ, i.farZ);
        ImGui::Spacing();

        if (i.groundReady) {
            if (c.showroom) {
                ImGui::TextDisabled("地面  展厅镜面地板");
            } else {
                ImGui::TextDisabled("地面  格距 %.3f", i.groundSpacing);
            }
        } else {
            ImGui::TextDisabled("地面  未启用");
        }

        if (ImGui::Button("重新加载当前文件 (F5)")) {
            c.requestReload = true;
        }
    }

    // =====================================================================
    // 画质
    // =====================================================================
    if (ImGui::CollapsingHeader("画质",
            c.showroom ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::Checkbox("后处理（ACES tone mapping）", &c.postProcessing);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("关掉画面会变\"平\"：ACES 色调映射、Bloom、SSAO、FXAA 全挂在这上面");
        }

        ImGui::SeparatorText("抗锯齿");
        ImGui::RadioButton("关##aa", &c.aaMode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("FXAA", &c.aaMode, 1);
        dirty |= ImGui::Checkbox("MSAA", &c.msaa);
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.msaa);
        dirty |= ImGui::RadioButton("4x", &c.msaaSamples, 4);
        ImGui::SameLine();
        dirty |= ImGui::RadioButton("8x", &c.msaaSamples, 8);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("(FXAA 与 MSAA 可叠加)");

        ImGui::SeparatorText("后处理效果");
        dirty |= ImGui::Checkbox("SSAO（环境光遮蔽）", &c.ssao);
        ImGui::BeginDisabled(!c.ssao);
        dirty |= ImGui::Combo("升采样质量", &c.ssaoQuality, kSsaoQualities, 4);
        dirty |= ImGui::Checkbox("半径按内容自适应", &c.aoAutoRadius);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("半径 = 包围盒对角线 x 0.6%%。\n"
                              "Filament 出厂半径是 0.3 **米** —— 那是给 1 米量级的\n"
                              "场景调的；模型几十上百单位时它等于没生效\n"
                              "（屏幕空间噪声留着，画面反而像蒙了层灰）。");
        }
        ImGui::BeginDisabled(c.aoAutoRadius);
        dirty |= ImGui::SliderFloat("半径##ao", &c.aoRadius, 0.001f, 2.0f, "%.3f");
        ImGui::EndDisabled();
        ImGui::TextDisabled("实际生效 %.4f   偏移 %.5f", c.info.aoRadiusUsed, c.info.aoBiasUsed);
        ImGui::EndDisabled();

        dirty |= ImGui::Checkbox("Bloom（泛光）", &c.bloom);
        ImGui::BeginDisabled(!c.bloom);
        dirty |= ImGui::SliderFloat("强度##bloom", &c.bloomStrength, 0.0f, 1.0f, "%.2f");
        ImGui::EndDisabled();

        ImGui::SeparatorText("阴影");
        dirty |= ImGui::Checkbox("太阳阴影", &c.shadows);
        ImGui::BeginDisabled(!c.shadows);
        dirty |= ImGui::Combo("类型##shadow", &c.shadowType, kShadowTypes, 4);
        ImGui::EndDisabled();
        ImGui::TextDisabled("(阴影还要光源 castShadows，两边缺一不可)");

        ImGui::SeparatorText("其它");
        dirty |= ImGui::Checkbox("抖动 Dithering（消除色带）", &c.dithering);
        dirty |= ImGui::Checkbox("视锥剔除", &c.frustumCulling);
    }

    // =====================================================================
    // 光照
    // =====================================================================
    if (ImGui::CollapsingHeader("光照")) {
        dirty |= ImGui::Checkbox("IBL（环境光）", &c.ibl);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("关掉只剩太阳直接光，背光面会全黑 —— 可以拿它对照看间接光的影响");
        }
        dirty |= ImGui::Checkbox("天空盒", &c.skybox);

        // 环境（IBL）切换：assets/ibl 下每套烘好的环境一个条目。
        // 名字是 main.cpp 扫出来的；这里只改下标，真正换贴图在那边（dirty 触发）。
        if (!c.iblNames.empty()) {
            const int n = static_cast<int>(c.iblNames.size());
            const int cur = (c.iblIndex >= 0 && c.iblIndex < n) ? c.iblIndex : 0;
            if (ImGui::BeginCombo("环境##ibl", c.iblNames[static_cast<size_t>(cur)].c_str())) {
                for (int i = 0; i < n; ++i) {
                    const bool sel = (i == cur);
                    if (ImGui::Selectable(c.iblNames[static_cast<size_t>(i)].c_str(), sel)) {
                        if (i != cur) {
                            c.iblIndex = i;
                            dirty      = true;
                        }
                    }
                    if (sel) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("assets/ibl 下每一套烘好的环境（cmgen 出的 _ibl/_skybox.ktx）。\n"
                                  "换的是间接光 + 天空盒，模型和太阳光都不动。\n"
                                  "要加新环境：tools\\make-ibl.ps1 烘好丢进 assets/ibl 即可。");
            }
        }

        ImGui::SeparatorText("太阳");
        dirty |= ImGui::SliderFloat("强度（lux）", &c.sunIntensity, 1000.0f, 200000.0f, "%.0f");
        dirty |= ImGui::SliderFloat("高度角", &c.sunElevationDeg, 1.0f, 89.0f, "%.1f°");
        dirty |= ImGui::SliderFloat("方位角", &c.sunAzimuthDeg, 0.0f, 360.0f, "%.1f°");
        ImGui::TextDisabled("默认 (45°, 36.87°) = 官方那个 {0.6,-1,-0.8}");
    }

    // =====================================================================
    // 地面：展厅和普通查看器是两套完全不同的东西
    //   * 展厅（showroom）：materials/studioFloor.mat —— 镜面地板 + 背景墙，
    //     参数是粗糙度 / 光池 / SSR，全是 showroom_main.cpp 每帧直接读的；
    //   * 其它 exe：materials/groundGrid.mat 那块网格板，参数走 dirty。
    // =====================================================================
    if (c.showroom) {
        if (ImGui::CollapsingHeader("车身效果（珠光）", ImGuiTreeNodeFlags_DefaultOpen)) {
            static const char* kPaintModes[] = {
                "原厂车漆", "流光溢彩", "极夜黑", "金属银", "哑光黑", "自定义"
            };
            int mode = c.paintMode;
            if (ImGui::Combo("效果##paint", &mode, kPaintModes, 6)) {
                applyPaintPreset(mode, c);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("珠光漆（SU7 那种\"流光漆\"）：\n"
                                  "正视是主体色，斜着看顺着车身曲率\n"
                                  "过渡到另一种颜色 —— 变色只由视角决定，\n"
                                  "没有时间动画，也没有发光亮带。\n"
                                  "原厂 = 把 glTF 自带的 Body 材质装回去。");
            }

            // 动任何滑块都切到"自定义"：不然下次点效果时预设会把这些值覆盖掉，
            // 用户会觉得"我刚调的东西怎么自己变回去了"。
            const auto slider = [&](const char* label, float* v, float lo, float hi,
                                    const char* fmt) {
                if (ImGui::SliderFloat(label, v, lo, hi, fmt) && c.paintMode != 5) {
                    c.paintMode = 5;
                }
            };

            ImGui::SeparatorText("珠光配色");
            ImGui::ColorEdit3("正视色", c.paintColor, ImGuiColorEditFlags_NoInputs);
            if (ImGui::IsItemActive() && c.paintMode != 5) {
                c.paintMode = 5;
            }
            ImGui::ColorEdit3("掠射色", c.paintTop, ImGuiColorEditFlags_NoInputs);
            if (ImGui::IsItemActive() && c.paintMode != 5) {
                c.paintMode = 5;
            }
            slider("珠光强度", &c.paintIridescence, 0.0f, 1.0f, "%.2f");
            slider("变色范围", &c.paintIridPower, 0.5f, 4.0f, "%.2f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("越小 = 还没转到侧面就开始变色（整台车都在变）；\n"
                                  "越大 = 只在侧缘/倒角上变色。1.4 左右最接近珠光漆的观感。");
            }

            ImGui::SeparatorText("漆面");
            slider("金属度##paint", &c.paintMetallic, 0.0f, 1.0f, "%.2f");
            slider("粗糙度##paint", &c.paintRoughness, 0.0f, 1.0f, "%.2f");
            slider("清漆层", &c.paintClearCoat, 0.0f, 1.0f, "%.2f");
            slider("碎亮片", &c.paintFlake, 0.0f, 0.30f, "%.3f");
            ImGui::TextDisabled("颜色作用在镜面反射上（metallic≈1 时），\n"
                                "所以变的是高光的色，不是贴膜那种死色");
        }

        if (ImGui::CollapsingHeader("地板 / 背景", ImGuiTreeNodeFlags_DefaultOpen)) {
            dirty |= ImGui::Checkbox("显示地板与背景", &c.groundVisible);
            dirty |= ImGui::Checkbox("屏幕空间反射（地板里看见车）", &c.ssr);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Filament 没有真正的光线追踪：这是屏幕空间反射。\n"
                                  "车在画面里就能在地板上看见倒影，转到画面外就消失。\n"
                                  "关掉只剩环境贴图的反射（还是一条条灯带，但没有车）。");
            }
            dirty |= ImGui::Checkbox("面光板", &c.rectLight);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("车顶上方的发光软箱。Filament 没有真正的矩形面光源：\n"
                                  "亮板本身负责\"看得见\"和地板/车漆里的矩形镜射（SSR），\n"
                                  "下面一盏聚光灯替它出漫反射光和投影。");
            }
            dirty |= ImGui::Checkbox("时域积累 (TAA)", &c.taa);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("把 SSR 的采样噪点按时间平均掉：多帧叠一起，\n"
                                  "静止时最干净；快速拖动会有短暂拖影。\n"
                                  "screenspace 反射 + TAA 才是 Filament 的正确姿势。");
            }
            dirty |= ImGui::SliderFloat("地板粗糙度", &c.floorRoughness, 0.0f, 0.6f, "%.3f");
            dirty |= ImGui::SliderFloat("地板亮度", &c.floorTint, 0.0f, 3.0f, "%.2f");
            dirty |= ImGui::SliderFloat("车下光池", &c.floorPool, 0.0f, 0.20f, "%.3f");
            dirty |= ImGui::SliderFloat("背景亮度", &c.wallTint, 0.0f, 3.0f, "%.2f");
            ImGui::TextDisabled("地板是镜面 + 清漆：灯带的反射就是那几条长亮条");
        }

        if (ImGui::CollapsingHeader("环境", ImGuiTreeNodeFlags_DefaultOpen)) {
            dirty |= ImGui::SliderFloat("IBL 强度", &c.iblIntensity, 1000.0f, 150000.0f,
                    "%.0f", ImGuiSliderFlags_Logarithmic);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("展厅里没有\"主灯\"：天花板灯带全在环境贴图里，\n"
                                  "这张图的强度就是曝光。太大车漆会曝，太小整个棚发灰。");
            }
            dirty |= ImGui::Checkbox("IBL（环境光）##showroom", &c.ibl);
            dirty |= ImGui::Checkbox("天空盒（背景）##showroom", &c.skybox);
            if (!c.iblNames.empty()) {
                const int n = static_cast<int>(c.iblNames.size());
                const int cur = (c.iblIndex >= 0 && c.iblIndex < n) ? c.iblIndex : 0;
                if (ImGui::BeginCombo("环境贴图", c.iblNames[static_cast<size_t>(cur)].c_str())) {
                    for (int i = 0; i < n; ++i) {
                        const bool sel = (i == cur);
                        if (ImGui::Selectable(c.iblNames[static_cast<size_t>(i)].c_str(), sel)) {
                            if (i != cur) {
                                c.iblIndex = i;
                                dirty      = true;
                            }
                        }
                        if (sel) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
            }
        }

        if (ImGui::CollapsingHeader("机位")) {
            // 机位预设：改的是 gViewPreset（main.cpp 的 resetView 会重新取景）
            static const char* kViewNames[] = {
                "英雄位（车头 3/4）", "车头正前", "正侧面", "左后 3/4", "贴地视角", "俯瞰"
            };
            ImGui::Combo("机位##view", &c.viewPreset, kViewNames, 6);
            ImGui::SameLine();
            if (ImGui::Button("回到机位")) {
                c.requestReframe = true;
            }
            ImGui::TextDisabled("拖拽/推拉之后想回预设，点一下\"回到机位\"");
        }
    } else if (ImGui::CollapsingHeader("地面网格")) {
        dirty |= ImGui::Checkbox("显示地面", &c.groundVisible);
        dirty |= ImGui::Checkbox("格距跟随模型大小（吸附到 2 的幂）", &c.groundAutoSpacing);
        ImGui::BeginDisabled(c.groundAutoSpacing);
        dirty |= ImGui::SliderFloat("格距", &c.groundSpacing, 0.01f, 4.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
        ImGui::EndDisabled();

        dirty |= ImGui::SliderFloat("淡出半径（× 半径）", &c.groundFadeScale, 0.5f, 8.0f, "%.2f");
        dirty |= ImGui::SliderFloat("淡出起点", &c.groundFadeStart, 0.0f, 1.0f, "%.2f");
        dirty |= ImGui::SliderFloat("底面不透明度", &c.groundBaseAlpha, 0.0f, 1.0f, "%.2f");
        dirty |= ImGui::SliderFloat("网格线不透明度", &c.groundLineAlpha, 0.0f, 1.0f, "%.2f");
        dirty |= ImGui::SliderFloat("粗糙度", &c.groundRoughness, 0.0f, 1.0f, "%.2f");
        ImGui::TextDisabled("太透的话太阳阴影会糊在天空盒里看不清");
    }

    // =====================================================================
    // 相机
    // =====================================================================
    if (ImGui::CollapsingHeader("相机", ImGuiTreeNodeFlags_DefaultOpen)) {
        // 这两个是主循环每帧直接读的，不置 dirty
        ImGui::SliderFloat("阻尼 K", &c.damping, 0.0f, 60.0f, "%.1f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("松手后的惯性：越小心越\"重\"，0 = 完全手跟手（等价于 --damping 0）");
        }
        ImGui::SliderFloat("视场角", &c.fovDeg, 20.0f, 90.0f, "%.0f°");
        ImGui::TextDisabled("改视场角不会自动重新取景，按 R 复位才按新角度重算");

        if (ImGui::Button("复位视角 (R)")) {
            c.requestReset = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("左键转 / 右键平移 / 滚轮推拉");
    }

    // =====================================================================
    // 调试
    // =====================================================================
    if (ImGui::CollapsingHeader("调试")) {
        dirty |= ImGui::Checkbox("显示 AABB（模型包围盒）", &c.showAabb);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("套在模型外面的线框盒子：世界空间的轴对齐包围盒（== --aabb）。\n"
                              "换模型 / 拖放 / F5 重新加载时，盒子会跟着新包围盒重新摆。");
        }
        ImGui::Checkbox("控制台打印相机姿态（--verbose）", &c.logCamera);
        ImGui::Checkbox("显示本面板 (F1)", &c.showPanel);
        ImGui::Spacing();
        ImGui::TextDisabled("截图：--shot out.bmp（默认不画面板；");
        ImGui::TextDisabled("加 --ui 把面板一起截进来）");
    }

    if (dirty) {
        c.dirty = true;
    }

    ImGui::PopItemWidth();
    ImGui::End();
}

// ---------------------------------------------------------------------------
// UiLayer
// ---------------------------------------------------------------------------
bool UiLayer::create(Engine* engine, HWND hwnd) {
    mEngine = engine;

    // 面板材质：和 litTriangle / groundGrid 一样走 matc -> materials/*.filamat。
    // 先探一下再建上下文 —— 缺文件时干干净净地放弃 UI，而不是让 ImGuiHelper
    // 在构造函数里 assert。
    if (GetFileAttributesA("materials/uiBlit.filamat") == INVALID_FILE_ATTRIBUTES) {
        std::fprintf(stderr,
                "[ui] 读不到 materials/uiBlit.filamat，这一轮不画控制面板\n"
                "     （先跑一次 cmake --build build --config Release 让 matc 生成它）\n");
        return false;
    }

    mView = engine->createView();

    // 自己建 ImGui 上下文，好把字体（中文）在 filagui 建图集**之前**装进去。
    // ImGuiHelper 的构造函数支持外部传入 context，这是它的公开用法之一。
    ImGui::CreateContext();
    mContext = ImGui::GetCurrentContext();
    ImGuiIO& io = ImGui::GetIO();
    addUiFont(io);

    mHelper = new filagui::ImGuiHelper(engine, mView,
            // 传一个不存在的路径：字体已经由 addUiFont() 装好了，
            // ImGuiHelper 那句 AddFontFromFileTTF 就会跳过（它自己会判断 isFile()）。
            utils::Path("<ui-font-loaded-by-caller>"),
            mContext);

    // 官方把窗口位置/大小存到用户配置目录（Path::getUserSettingsDirectory()）。
    // 我们的面板是固定侧边栏，位置每帧强制设定，存下来的布局没有意义 ——
    // 关掉它还能让工程不往系统里写文件。
    io.IniFilename = nullptr;

    if (!ImGui_ImplWin32_InitForOpenGL(hwnd)) {
        std::fprintf(stderr, "[ui] ImGui_ImplWin32_InitForOpenGL 失败，这一轮不画控制面板\n");
        return false;
    }
    mWin32Ok = true;
    mReady   = true;
    return true;
}

// ---------------------------------------------------------------------------
// PBR 沙盒面板（modelviewer_pbr.exe）
// ---------------------------------------------------------------------------
void drawPbrPanel(PbrControls& c) {
    const ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kPanelWidth, io.DisplaySize.y), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.88f);

    const ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;

    if (!ImGui::Begin("PBR 沙盒控制面板", nullptr, flags)) {
        ImGui::End();
        return;
    }

    bool dirty = false;
    ImGui::PushItemWidth(150.0f);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.84f, 0.42f, 1.0f));
    ImGui::TextUnformatted("PBR 沙盒控制面板");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("(F1 隐藏)");
    ImGui::Separator();

    // ---- 信息 ----
    if (ImGui::CollapsingHeader("信息", ImGuiTreeNodeFlags_DefaultOpen)) {
        const PbrControls::Info& i = c.info;
        if (i.frameMs > 0.0f) {
            ImGui::Text("%.2f ms/帧   %.0f FPS", i.frameMs, i.fps);
        } else {
            ImGui::TextDisabled("（第 1 帧，还没有帧耗时）");
        }
        ImGui::TextDisabled("%d x %d   第 %llu 帧",
                i.width, i.height, static_cast<unsigned long long>(i.frameIndex));
        ImGui::TextDisabled("实体 %zu   可绘制 %zu（视锥内 %d）",
                i.entities, i.renderables, i.visibleRenderables);
        ImGui::TextDisabled("包围盒 (%.2f %.2f %.2f) ~ (%.2f %.2f %.2f)",
                i.boundsMin[0], i.boundsMin[1], i.boundsMin[2],
                i.boundsMax[0], i.boundsMax[1], i.boundsMax[2]);
        ImGui::TextDisabled("半径 %.3f", i.radius);
        ImGui::TextDisabled("SSAO 半径 %.4f   偏移 %.5f",
                i.aoRadiusUsed, i.aoBiasUsed);
    }

    // ---- 场景 ----
    if (ImGui::CollapsingHeader("场景", ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::Checkbox("球阵（金属度 x 粗糙度）", &c.showChart);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("4 x 4 个球：往上金属度递增（0 -> 1），往右粗糙度递增（0.05 -> 0.95）");
        }
        dirty |= ImGui::Checkbox("头盔（DamagedHelmet）", &c.showHelmet);
        ImGui::SameLine();
        ImGui::TextDisabled("(真实资产)");
        dirty |= ImGui::Checkbox("地面网格", &c.showGround);
        ImGui::TextDisabled("(接太阳阴影的那块板子)");
    }

    // ---- 头盔的贴图层 ----
    if (ImGui::CollapsingHeader("头盔贴图层（逐层开关）", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("关掉一层就能看见它原本贡献了什么");
        dirty |= ImGui::Checkbox("基础色贴图", &c.colorMapOn);
        dirty |= ImGui::Checkbox("法线贴图", &c.normalMapOn);
        dirty |= ImGui::Checkbox("粗糙度贴图", &c.roughnessMapOn);
        dirty |= ImGui::Checkbox("金属度贴图", &c.metallicMapOn);
        dirty |= ImGui::Checkbox("遮蔽贴图 AO", &c.aoMapOn);
        dirty |= ImGui::Checkbox("自发光贴图", &c.emissiveMapOn);
        dirty |= ImGui::Checkbox("高度图视差 POM", &c.heightMapOn);
        ImGui::BeginDisabled(!c.heightMapOn);
        dirty |= ImGui::SliderFloat("视差深度##pom", &c.heightScale, 0.0f, 0.12f, "%.3f");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("沿视线在切线空间里逐层搜索，越深越明显；"
                              "头盔没有自带高度图，这张是从底图亮度推出来的");
        }
    }

    // ---- 贴图关掉时用的常数 ----
    if (ImGui::CollapsingHeader("材质常数（贴图关掉时生效）")) {
        dirty |= ImGui::ColorEdit3("底色##halo", c.baseColor);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("球阵永远用这个底色；头盔关掉基础色贴图之后也用它");
        }
        dirty |= ImGui::SliderFloat("粗糙度", &c.roughness, 0.0f, 1.0f, "%.2f");
        dirty |= ImGui::SliderFloat("金属度", &c.metallic, 0.0f, 1.0f, "%.2f");
        dirty |= ImGui::SliderFloat("反射率", &c.reflectance, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("电介质的镜面反射率，0.5 是 4%% 的常规值；金属度拉到 1 之后它就没用了");
        }
    }

    // ---- 附加的材料层 ----
    if (ImGui::CollapsingHeader("附加材料层（清漆 / 各向异性 / 布料）")) {
        dirty |= ImGui::SliderFloat("清漆##coat", &c.clearCoat, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("车漆那样的第二层高光，铺在基础层上面");
        }
        ImGui::BeginDisabled(c.clearCoat <= 0.0f);
        dirty |= ImGui::SliderFloat("清漆粗糙度", &c.clearCoatRoughness, 0.0f, 1.0f, "%.2f");
        ImGui::EndDisabled();
        dirty |= ImGui::SliderFloat("各向异性", &c.anisotropy, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("拉丝金属那种拉长的高光（需要切线，球和头盔都有）");
        }
        dirty |= ImGui::ColorEdit3("布料高光##sheen", c.sheenColor);
        dirty |= ImGui::SliderFloat("布料粗糙度##sheen", &c.sheenRoughness, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("边缘上的绒毛感，绒布 / 丝绸那类材质");
        }
    }

    // ---- 画质 ----
    if (ImGui::CollapsingHeader("画质")) {
        dirty |= ImGui::Checkbox("IBL（环境光）", &c.ibl);
        ImGui::BeginDisabled(!c.ibl);
        dirty |= ImGui::SliderFloat("IBL 强度##ibl", &c.iblIntensity, 0.0f, 100000.0f, "%.0f");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("环境贴图的整体亮度。关掉 IBL 只剩太阳直接光，"
                              "背光面会全黑 —— 可以拿它对照看间接光的影响");
        }
        dirty |= ImGui::Checkbox("天空盒", &c.skybox);
        dirty |= ImGui::Checkbox("太阳阴影", &c.shadows);
        ImGui::BeginDisabled(!c.shadows);
        dirty |= ImGui::SliderFloat("太阳强度##sun", &c.sunIntensity, 0.0f, 200000.0f, "%.0f");
        ImGui::EndDisabled();

        ImGui::SeparatorText("环境光遮蔽");
        dirty |= ImGui::Checkbox("SSAO", &c.ssao);
        ImGui::BeginDisabled(!c.ssao);
        dirty |= ImGui::RadioButton("GTAO", &c.aoType, 1);
        ImGui::SameLine();
        dirty |= ImGui::RadioButton("SAO", &c.aoType, 0);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("两种屏幕空间遮蔽算法：GTAO 是新的那套（默认用这个），\n"
                              "SAO 是 Filament 的老实现（出厂值）。同样半径下 GTAO\n"
                              "噪点更少，大平面上不容易出现云雾状斑块，这里还更快。");
        }
        dirty |= ImGui::Checkbox("半径按包围盒自适应", &c.aoAutoRadius);
        ImGui::BeginDisabled(c.aoAutoRadius);
        dirty |= ImGui::SliderFloat("半径##ao", &c.aoRadius, 0.001f, 2.0f, "%.3f");
        ImGui::EndDisabled();
        dirty |= ImGui::Checkbox("bent normal（反射也遮蔽）", &c.aoBentNormals);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("引擎从 AO 现算 bent normal，让镜面反射也被遮蔽 —— "
                              "材质里写的就是 specularAmbientOcclusion : bentNormals");
        }
        ImGui::EndDisabled();

        ImGui::SeparatorText("后处理");
        dirty |= ImGui::Checkbox("后处理（ACES tone mapping）", &c.postProcessing);
        dirty |= ImGui::RadioButton("关##aa", &c.aaMode, 0);
        ImGui::SameLine();
        dirty |= ImGui::RadioButton("FXAA", &c.aaMode, 1);
        dirty |= ImGui::Checkbox("MSAA", &c.msaa);
    }

    // ---- 调试 ----
    if (ImGui::CollapsingHeader("调试")) {
        ImGui::Checkbox("显示本面板 (F1)", &c.showPanel);
        ImGui::Spacing();
        ImGui::TextDisabled("截图：--shot out.bmp（默认不画面板，");
        ImGui::TextDisabled("加 --ui 把面板一起截进来）");
    }

    if (dirty) {
        c.dirty = true;
    }

    ImGui::PopItemWidth();
    ImGui::End();
}

// ---------------------------------------------------------------------------
// 乳摇面板（modelviewer_jiggle.exe）
//
// 物理参数是"每帧读一次"的，所以这里不需要 dirty 机制：
// 控件改了就改了，jiggle_main.cpp 下一帧自然用新值。
// ---------------------------------------------------------------------------
void drawJigglePanel(JiggleControls& c) {
    const ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kPanelWidth, io.DisplaySize.y), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.88f);

    const ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;

    if (!ImGui::Begin("乳摇控制面板", nullptr, flags)) {
        ImGui::End();
        return;
    }

    ImGui::PushItemWidth(150.0f);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.84f, 0.42f, 1.0f));
    ImGui::TextUnformatted("乳摇控制面板");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("(F1 隐藏)");
    ImGui::Separator();

    // ---- 信息 ----
    if (ImGui::CollapsingHeader("信息", ImGuiTreeNodeFlags_DefaultOpen)) {
        const JiggleControls::Info& i = c.info;
        if (i.frameMs > 0.0f) {
            ImGui::Text("%.2f ms/帧   %.0f FPS", i.frameMs, i.fps);
        } else {
            ImGui::TextDisabled("（第 1 帧，还没有帧耗时）");
        }
        ImGui::TextDisabled("%d x %d   第 %llu 帧", i.width, i.height,
                static_cast<unsigned long long>(i.frameIndex));
        ImGui::TextDisabled("模型 %s", i.model.empty() ? "(无)" : i.model.c_str());
        if (!i.ready) {
            ImGui::TextDisabled("这个模型里没找到可注入的骨骼");
        } else {
            ImGui::TextDisabled("注入 %zu 根骨头   驱动坐标系 %s",
                    i.joints, i.chest.c_str());
            ImGui::TextDisabled("左 %s   右 %s", i.boneL.c_str(), i.boneR.c_str());
            ImGui::Text("左摆角 %+.1f / %+.1f 度", i.thetaLx, i.thetaLz);
            ImGui::Text("右摆角 %+.1f / %+.1f 度", i.thetaRx, i.thetaRz);
            ImGui::TextDisabled("角速度 %.0f / %.0f 度每秒", i.omegaL, i.omegaR);
            ImGui::TextDisabled("胸骨加速度 %.2f   相机加速度 %.2f",
                    i.chestAccel, i.camAccel);
            ImGui::TextDisabled("抛动位移 %+.4f", i.throwY);
        }
        ImGui::TextDisabled("包围盒 (%.2f %.2f %.2f) ~ (%.2f %.2f %.2f)",
                i.boundsMin[0], i.boundsMin[1], i.boundsMin[2],
                i.boundsMax[0], i.boundsMax[1], i.boundsMax[2]);
        ImGui::TextDisabled("半径 %.3f", i.radius);
    }

    // ---- 弹簧本体 ----
    if (ImGui::CollapsingHeader("弹簧", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("开启乳摇 (J)", &c.jiggleOn);
        ImGui::BeginDisabled(!c.jiggleOn);
        ImGui::SliderFloat("固有频率##jig", &c.freqHz, 0.2f, 8.0f, "%.2f Hz");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("弹簧的固有频率。越大回弹越快、越紧绷；"
                              "越小越软、晃得越久。");
        }
        ImGui::SliderFloat("阻尼比##jig", &c.damping, 0.0f, 1.0f, "%.3f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("1 = 临界阻尼（不过冲）；0.1 左右最有弹性；"
                              "0 = 永远晃下去（不真实，但是很好的对照）。");
        }
        ImGui::SliderFloat("增益##jig", &c.gain, 0.0f, 4.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("惯性力的整体放大倍数。0 = 怎么抛都不动。");
        }
        ImGui::SliderFloat("有效力臂##jig", &c.armLength, 0.005f, 0.30f, "%.3f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("质心到骨头根部的距离（模型单位）。同样大的加速度，"
                              "力臂越短扭矩越大、晃得越猛。");
        }
        ImGui::SliderFloat("限位##jig", &c.maxAngleDeg, 1.0f, 60.0f, "%.0f 度");
        ImGui::SliderFloat("重力##jig", &c.gravity, 0.0f, 20.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("额外的重力（模型单位/秒^2）。绑定姿态里已经包含自然"
                              "下垂，所以默认 0；调大就是额外再往下坠一点。\n"
                              "这个单位下 9.8 大约相当于真实米制重力。");
        }
        ImGui::SliderInt("子步##jig", &c.substeps, 1, 16);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("每个渲染帧把固定步长再切几份。频率调高之后"
                              "子步不够会变得不稳定（发抖 / 爆掉）。");
        }
        if (ImGui::Button("复位摆动")) {
            c.requestReset = true;
        }
        ImGui::EndDisabled();
    }

    // ---- 驱动 ----
    if (ImGui::CollapsingHeader("驱动", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("上下抛动模型", &c.throwOn);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("把整个模型的根节点按正弦上下搬。乳房是懒得跟的，"
                              "惯性力就在这一步进了物理。");
        }
        ImGui::BeginDisabled(!c.throwOn);
        ImGui::SliderFloat("抛动幅度##jig", &c.throwAmp, 0.0f, 0.30f, "%.3f");
        ImGui::SliderFloat("抛动频率##jig", &c.throwFreq, 0.1f, 5.0f, "%.2f Hz");
        ImGui::EndDisabled();
        if (ImGui::Button("踹一脚（空格）")) {
            c.requestImpulse = true;
        }
        ImGui::SameLine();
        ImGui::SliderFloat("脉冲强度##jig", &c.impulse, 0.0f, 20.0f, "%.1f");
        ImGui::SliderFloat("左右错开##jig", &c.skew, 0.0f, 0.30f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("两根骨的增益分别乘 (1-s) / (1+s)，"
                              "让左右不完全同步（0 = 完全对称）。");
        }

        ImGui::Separator();
        ImGui::TextDisabled("视角驱动（甩视角 / 拖鼠标）");
        ImGui::SliderFloat("视角灵敏度##jig", &c.camDrive, 0.0f, 0.10f, "%.3f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("把相机也当成一个参考系：驱动力用「胸骨 - 相机」的"
                              "相对加速度，于是拖视角 / 甩鼠标也跟着晃。\n"
                              "0 = 关（只剩抛动和脉冲）。越大越敏感。\n"
                              "只认「突变」：匀速拖视角不会一直挂着偏置力。\n"
                              "★ 这不是物理 —— 相机一动，模型本身一点都不受力。");
        }
        ImGui::SliderFloat("晃动死区##jig", &c.camThresh, 0.0f, 2.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("相机加速度比这个值小就当成「没动」，一点晃动都不给。\n"
                              "慢慢拖视角不该晃、只有甩得够猛才该晃 —— 这个越大"
                              "就是「要多猛才算猛」。\n"
                              "具体有多猛可以看上面「相机加速度」的实时值。");
        }
        ImGui::Checkbox("演示：晃视角##jig", &c.camShakeOn);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("程序自己绕目标左右晃视角（等价于 --cam-shake），"
                              "不用鼠标也能看这个效果。");
        }
        ImGui::BeginDisabled(!c.camShakeOn);
        ImGui::SliderFloat("晃动幅度##jig", &c.camShakeDeg, 0.0f, 30.0f, "%.1f 度");
        ImGui::SliderFloat("晃动频率##jig", &c.camShakeHz, 0.1f, 4.0f, "%.2f Hz");
        ImGui::EndDisabled();
    }

    // ---- 画质（只放最费 GPU 的两项：MSAA 和太阳阴影）----
    //
    // 这里显示的默认值就是出厂值（4x MSAA + PCF 阴影），所以"没在面板上动过"时
    // 帧循环里那个 apply 一次都不跑 —— `--shot` 的截图基线和以前逐位相同。
    if (ImGui::CollapsingHeader("画质", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("MSAA", &c.msaa);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("多重采样抗锯齿 —— 这台机器上最费 GPU 的一项（吃显存带宽）。\n"
                              "关掉边缘会有锯齿，帧率立刻回来。");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.msaa);
        ImGui::RadioButton("4x##msaa", &c.msaaSamples, 4);
        ImGui::SameLine();
        ImGui::RadioButton("8x##msaa", &c.msaaSamples, 8);
        ImGui::EndDisabled();

        ImGui::Checkbox("太阳阴影（PCF）", &c.shadows);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("关掉能省掉一整个 shadow pass（每个物体都要再画一遍深度）。\n"
                              "画面会明显变\"平\"，但帧率会好。");
        }
        ImGui::TextDisabled("默认 4x MSAA + PCF 阴影（和出厂一致）");
    }

    // ---- 调试 ----
    if (ImGui::CollapsingHeader("调试")) {
        ImGui::Checkbox("显示本面板 (F1)", &c.showPanel);
        ImGui::Spacing();
        ImGui::TextDisabled("截图：--shot out.bmp --shot-frame N");
        ImGui::TextDisabled("（默认不画面板，加 --ui 把面板一起截进来）");
        ImGui::TextDisabled("命令行改参数：--freq --damping --gain --arm");
        ImGui::TextDisabled("--limit --gravity --substeps --throw --impulse");
        ImGui::TextDisabled("--cam-drive --cam-shake --cam-shake-hz --cam-thresh");
        ImGui::TextDisabled("--msaa N（0 = 关） --no-shadow");
    }

    ImGui::PopItemWidth();
    ImGui::End();
}

// ---------------------------------------------------------------------------
//  阴影实验室面板（modelviewer_shadowlab.exe）
//
//  每个控件都在讲一件事："这个旋钮治什么病、过量了得什么病"。
//  改任何控件都置 dirty（这些全是渲染状态，见 ui.h 的分工说明）。
// ---------------------------------------------------------------------------
void drawShadowLabPanel(ShadowLabControls& c) {
    const ImGuiIO& io = ImGui::GetIO();

    // 和其他面板一样的固定侧边栏（位置/大小每帧强设，布局持久化对它无效）
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kPanelWidth, io.DisplaySize.y), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.88f);

    const ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings;

    if (!ImGui::Begin("阴影实验室", nullptr, flags)) {
        ImGui::End();
        return;
    }

    bool dirty = false;
    ImGui::PushItemWidth(150.0f);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.84f, 0.42f, 1.0f));
    ImGui::TextUnformatted("阴影实验室");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("(F1 隐藏)");
    ImGui::Separator();

    static const char* const kMapSizes[] = { "256", "512", "1024", "2048", "4096" };
    static const int      kMapSizeValues[] = { 256, 512, 1024, 2048, 4096 };

    // =====================================================================
    // 信息（只读）
    // =====================================================================
    if (ImGui::CollapsingHeader("信息", ImGuiTreeNodeFlags_DefaultOpen)) {
        const ShadowLabControls::Info& i = c.info;
        if (i.frameMs > 0.01f) {
            ImGui::Text("%.2f ms/帧   %.0f FPS", i.frameMs, i.fps);
        } else {
            ImGui::TextDisabled("（第 1 帧，还没有帧耗时）");
        }
        ImGui::TextDisabled("%d x %d   第 %llu 帧", i.width, i.height,
                static_cast<unsigned long long>(i.frameIndex));
        ImGui::TextDisabled("光源 %s   贴图 %d", i.lightTypeName, i.mapSizeInUse);
        ImGui::TextDisabled("算法 %s", i.shadowTypeName);
    }

    // =====================================================================
    // 光源
    // =====================================================================
    if (ImGui::CollapsingHeader("光源", ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::RadioButton("方向光##lt", &c.lightType, 0);
        ImGui::SameLine();
        dirty |= ImGui::RadioButton("聚光##lt",   &c.lightType, 1);
        ImGui::SameLine();
        dirty |= ImGui::RadioButton("点光##lt",   &c.lightType, 2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("方向光用正交阴影图（贴图利用率高），\n"
                              "聚光用透视阴影图（近密远疏），\n"
                              "点光要全向阴影（多张图拼 cubemap，最贵）。\n"
                              "★ 实测 1.77.3 点光 castShadows 也会投影 ——\n"
                              "LightManager.h:85 \"只有方向光/聚光\"已过时。");
        }

        if (c.lightType != c.lastLightType) {
            // 换灯型 = 换强度单位（lux ↔ cd），顺手给新灯型一个影子看得清的
            // 出厂值（灯挂 6 米高，360 万 cd 才有太阳量级的照度，见 ui.h 常量）
            c.intensity = (c.lightType == 0) ? kShadowLabSunLux : kShadowLabLampCd;
            c.lastLightType = c.lightType;
            dirty = true;
        }

        if (c.lightType == 0) {
            dirty |= ImGui::SliderFloat("强度 (lux)##li", &c.intensity,
                    0.0f, 200000.0f, "%.0f");
        } else {
            dirty |= ImGui::SliderFloat("强度 (cd)##li", &c.intensity,
                    0.0f, 8000000.0f, "%.0f");
        }

        if (c.lightType == 0) {
            dirty |= ImGui::SliderFloat("高度角##ele", &c.elevationDeg, 2.0f, 90.0f, "%.0f 度");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("越低（越接近日落）阴影越长，\n"
                                  "阴影贴图上的斜率越陡，条纹越严重。");
            }
            dirty |= ImGui::SliderFloat("方位角##azi", &c.azimuthDeg, 0.0f, 360.0f, "%.0f 度");
            dirty |= ImGui::Checkbox("LiSPSM##lsp", &c.lispsm);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("光空间透视阴影图：把贴图分辨率往近处倾斜，\n"
                                  "有效分辨率大幅提高。但会让模糊核不均匀，\n"
                                  "VSM/PCSS 大模糊时反而出问题，所以可以关。");
            }
            dirty |= ImGui::Checkbox("稳定投影(stable)##stb", &c.stable);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("相机动时阴影贴图会重新拟合视锥，边缘闪烁；\n"
                                  "stable 把分辨率换稳定性（更糊但不抖）。");
            }
        } else {
            if (c.lightType == 1) {
                dirty |= ImGui::SliderFloat("内锥角##sci", &c.spotInnerDeg, 1.0f, 89.0f, "%.0f 度");
                dirty |= ImGui::SliderFloat("外锥角##sco", &c.spotOuterDeg, 2.0f, 89.0f, "%.0f 度");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("阴影图从灯位按外锥张角投影：\n"
                                      "锥越宽，同样的贴图分辨率摊到越大的角度，边缘越糟。");
                }
            }
            dirty |= ImGui::SliderFloat("灯高##lh", &c.lampHeight, 1.5f, 12.0f, "%.1f m");
            if (c.lightType == 2) {
                ImGui::TextDisabled("点光 = 全向阴影：投影要包住 4π 球面，");
                ImGui::TextDisabled("得多张阴影图拼 cubemap，开销最大。");
                ImGui::TextDisabled("★ LightManager.h:85 说点光不投影，1.77.3 实测会 ——");
                ImGui::TextDisabled("文档滞后，以实验为准（这正是实验室存在的意义）。");
            }
        }

        dirty |= ImGui::Checkbox("光源投影 (castShadows)", &c.lightCast);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("关掉 = 不渲染 shadow pass。\n"
                              "画面里物体还在、光照正常，只是没有影子 ——\n"
                              "用来分辨\"这块暗是阴影还是材质\"。");
        }
    }

    // =====================================================================
    // 阴影贴图
    // =====================================================================
    if (ImGui::CollapsingHeader("阴影贴图", ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::Combo("分辨率##msz", &c.mapSizeIndex, kMapSizes, 5);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("一张正方形深度图。分辨率不够 = 阴影边缘锯齿块；\n"
                              "分辨率高 = 更费显存也更闪烁（拟合误差被放大）。");
        }
        ImGui::TextDisabled("实际生效 %d x %d", c.info.mapSizeInUse, c.info.mapSizeInUse);
    }

    // =====================================================================
    // 偏置（治条纹的药）
    // =====================================================================
    if (ImGui::CollapsingHeader("偏置 / 条纹", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextWrapped("条纹 (shadow acne) = 阴影图深度量化后，"
                           "表面自己把自己挡住了。三味药：");
        ImGui::Spacing();

        dirty |= ImGui::SliderFloat("constantBias##cb", &c.constantBias, 0.0f, 0.05f, "%.4f m");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("头文件说\"世界单位、默认 1mm\"，但 1.77.3 实测：\n"
                              "0 → 2 米影子纹丝不动 —— 采样端已不消费它，\n"
                              "防悬空（peter-panning）的活引擎内部干了。留作对照。");
        }
        dirty |= ImGui::SliderFloat("normalBias##nb", &c.normalBias, 0.0f, 8.0f, "%.2f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("头号解药：按表面法线把顶点推离，量正比于阴影图 texel 大小。\n"
                              "对曲面（球/环面）的条纹最有效。归零立刻见条纹；\n"
                              "推到 30 也只是轻微变糊 —— 这个版本复现不出悬空。");
        }
        dirty |= ImGui::SliderFloat("斜率偏置##ps", &c.polySlope, 0.0f, 16.0f, "%.1f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("渲染阴影图时的斜率缩放深度偏置（polygonOffsetSlope）：\n"
                              "光越斜、面越陡推得越多。设 0 对照看条纹。");
        }
        ImGui::TextDisabled("建议顺序：normalBias 从 1 往上调，");
        ImGui::TextDisabled("不够再加斜率偏置。（peter-panning 在 1.77.3 用偏置推不出来，");
        ImGui::TextDisabled("实测 constantBias 2m / normalBias 30 影子都不脱底 —— 见报告）");
    }

    // =====================================================================
    // 软阴影算法
    // =====================================================================
    if (ImGui::CollapsingHeader("软阴影算法", ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::Combo("算法##st", &c.softType, kShadowTypes, 4);
        if (c.softType == 1) {          // VSM
            dirty |= ImGui::SliderFloat("模糊宽度##vb", &c.vsmBlur, 0.0f, 125.0f, "%.0f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("VSM 把深度图存成\"深度均值+方差\"，先模糊再采样。\n"
                                  "模糊大了边缘软，但会漏光（影子变浅/漏亮斑）。\n"
                                  "★ 单位是 texel；2048 贴图 + 14 米地面时 ~10 以下\n"
                                  "  几乎看不出变化。源码把高斯核半径钳在 31 texel，\n"
                                  "  所以 31 以上的值效果不再增长。");
            }
            dirty |= ImGui::SliderFloat("漏光削减##lb", &c.lightBleed, 0.0f, 1.0f, "%.2f");
            dirty |= ImGui::Checkbox("ELVSM##el", &c.elvsm);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("分层指数 VSM：大模糊时不漏光的改进版，显存翻倍。");
            }
        } else if (c.softType == 3) {   // PCSS
            dirty |= ImGui::SliderFloat("灯泡半径##br", &c.bulbRadius, 0.0f, 0.50f, "%.3f m");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("光源的物理半径：越大半影越宽。\n"
                                  "接触点依然硬化（contact hardening）—— 这是 PCSS 的卖点。");
            }
            dirty |= ImGui::SliderFloat("半影缩放##pn", &c.penumbraScale, 0.0f, 4.0f, "%.2f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("非物理的艺术缩放：整体把半影放大/缩小。");
            }
        } else {
            ImGui::TextDisabled("PCF = 固定小核的百分比逼近滤波，边缘硬。");
            if (c.softType == 2) {
                ImGui::TextDisabled("DPCF 已废弃，引擎里直接回落到 PCSS。");
            }
        }
    }

    // =====================================================================
    // 场景
    // =====================================================================
    if (ImGui::CollapsingHeader("场景", ImGuiTreeNodeFlags_DefaultOpen)) {
        dirty |= ImGui::SliderFloat("环境光 (lux)##amb", &c.ambientLux, 0.0f, 60000.0f, "%.0f");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("均匀填光（SH 第 0 阶）。调到 0 = 影子里纯黑（只剩直射），\n"
                              "调大 = 影子被\"填灰\"——对比度下降，影子会显得越来越浅。");
        }
        dirty |= ImGui::Checkbox("物体投射阴影##oc", &c.objCast);
        dirty |= ImGui::Checkbox("物体接收阴影##or", &c.objReceive);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("关掉 = 球面/环面上没有自阴影 ——\n"
                              "对照\"哪些暗是自阴影、哪些是 SSAO/材质\"。");
        }
        dirty |= ImGui::Checkbox("地面接收阴影##gr", &c.groundReceive);
        dirty |= ImGui::Checkbox("地面参与投射##gc", &c.groundCast);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("★ 全屏条纹演示开关。地面默认不进阴影图\n"
                              "（castShadows=false，自阴影 acne 无从产生）；\n"
                              "勾上它 + 偏置全调 0，地面立刻铺满条纹 —— 这就是 acne 本尊。");
        }
        dirty |= ImGui::Checkbox("显示阴影视锥##fv", &c.showFrustum);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("黄线画出阴影贴图的拍摄视锥：\n"
                              "方向光=沿光轴的正交光柱（引擎实际按相机视野拟合，\n"
                              "比这更贴）；聚光=灯位四棱锥+内外锥落地圆；\n"
                              "点光=三个大圆（全向 cubemap 示意）。");
        }
    }

    // =====================================================================
    // 问题速查
    // =====================================================================
    if (ImGui::CollapsingHeader("问题速查")) {
        ImGui::TextWrapped("条纹/水波纹(acne)：normalBias 归零看它出现，回到 1 治好；"
                           "或提分辨率；或勾\"斜率偏置\"。（constantBias 实测无效）");
        ImGui::Separator();
        ImGui::TextWrapped("影子悬空(peter-panning)：1.77.3 复现不出 —— constantBias 2 米、"
                           "normalBias 30 影子都不脱底。现代引擎把 bias 收成了"
                           "深度量化补偿，防悬空是内置的。");
        ImGui::Separator();
        ImGui::TextWrapped("边缘锯齿块：分辨率升到 2048/4096；方向光开 LiSPSM。");
        ImGui::Separator();
        ImGui::TextWrapped("相机动时边缘闪：方向光勾 stable（用分辨率换稳定）。");
        ImGui::Separator();
        ImGui::TextWrapped("影子太硬：换 PCSS（灯泡半径）或 VSM（模糊宽度）。");
        ImGui::Separator();
        ImGui::TextWrapped("影子变浅/漏亮斑(VSM 漏光)：漏光削减上调，或开 ELVSM，"
                           "或减小模糊宽度。");
        ImGui::Separator();
        ImGui::TextWrapped("点光没影子：老版本如此；1.77.3 实测点光 castShadows "
                           "会投影（全向 cubemap，最贵）。");
    }

    ImGui::PopItemWidth();
    ImGui::End();

    c.dirty |= dirty;
}

void UiLayer::destroy(Engine* engine) {
    if (mWin32Ok) {
        // 必须排在 ImGuiHelper 析构（它会 DestroyContext）之前
        ImGui_ImplWin32_Shutdown();
        mWin32Ok = false;
    }
    // ImGuiHelper 析构里会 DestroyContext + 拆掉自己的 Scene / 材质 / 顶点缓冲
    delete mHelper;
    mHelper = nullptr;
    mContext = nullptr;
    if (engine && mView) {
        engine->destroy(mView);   // UI 专用 View（ImGuiHelper 只是借用，不拥有）
    }
    mView  = nullptr;
    mReady = false;
}

// ★ 这两个函数要防一手"上下文已经没了"：ImGui::GetIO() 在没有当前上下文时
//   只会 IM_ASSERT 一句（Release 下 assert 是空的），然后解引用空指针崩掉。
bool UiLayer::wantsMouse() const noexcept {
    return mContext != nullptr && ImGui::GetIO().WantCaptureMouse;
}

bool UiLayer::wantsKeyboard() const noexcept {
    return mContext != nullptr && ImGui::GetIO().WantCaptureKeyboard;
}

void UiLayer::feedMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!mReady) {
        return;
    }
    // 官方 Win32 后端：鼠标位置/按键/滚轮、键盘（扫描码映射）、字符输入、
    // WM_SETCURSOR、DPI 变化，全在里面。它只填 ImGuiIO，不画任何东西。
    ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
}

void UiLayer::setDisplaySize(int width, int height) {
    if (!mReady) {
        return;
    }
    mWidth  = width;
    mHeight = height;

    // setDisplaySize 同时会按尺寸设好 UI 相机的正交投影
    //（flipVertical 用默认的 false —— 官方 FilamentAppGui.cpp:346 也是这么调的）
    mHelper->setDisplaySize(width, height, 1.0f, 1.0f);

    // UI 要和主画面一样铺满整个窗口（官方 FilamentApp2.cpp:1064 每次 resize 都设）
    mView->setViewport({ 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height) });
}

void UiLayer::render(float dtSeconds, UiControls& c) {
    if (!mReady) {
        return;
    }
    ImGui::SetCurrentContext(mContext);

    // 输入状态（鼠标位置 / 按键）—— 官方后端每帧刷新一次，要排在 NewFrame 之前
    ImGui_ImplWin32_NewFrame();

    // ImGuiHelper::render 内部会 NewFrame -> 回调画控件 -> Render -> 翻成 Filament 对象
    mHelper->render(dtSeconds, [&c](Engine*, View*) {
        drawPanel(c);
    });
}

void UiLayer::render(float dtSeconds, const std::function<void()>& drawPanelFn) {
    if (!mReady) {
        return;
    }
    ImGui::SetCurrentContext(mContext);
    ImGui_ImplWin32_NewFrame();
    mHelper->render(dtSeconds, [&drawPanelFn](Engine*, View*) {
        drawPanelFn();
    });
}

}  // namespace ui
