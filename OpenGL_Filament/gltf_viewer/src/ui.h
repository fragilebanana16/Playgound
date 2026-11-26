// ============================================================================
//  ui.h —— 阶段 3：ImGui 控制面板
//
//  分工（这是本文件存在的全部理由）：
//    * ui.cpp 只负责**画面板**和 ImGui 的生命周期，一行渲染代码都不碰；
//    * main.cpp 每帧读下面的 UiControls，自己决定要不要把它落到 View / Scene /
//      Light / 地面材质上。
//
//  面板改值 -> UiControls 里的字段变了 -> main.cpp 发现 ctl.dirty 就把整套
//  设置重新应用一遍。用一个 dirty 布尔而不是逐字段比较，是因为 ImGui 的每个
//  控件本来就会返回"这一帧被改过没有"，顺手或一下最省事。
//
//  ★ UiControls 的**默认值必须和 main.cpp 的出厂设置逐字一致**（都是照官方
//    gltf_viewer 抄的那一套）。因为脏值只由"用户动了控件"触发，默认值对不上
//    的话，面板显示的数字就和真实渲染状态不符。
//
//  为什么单独一个 View：filagui::ImGuiHelper 会**接管**传给它的那个 View ——
//  换掉它的 camera、setScene(自己的 UI 场景)、setBlendMode(TRANSLUCENT)，
//  好让 UI 叠在已经画好的主画面上。官方 FilamentApp2.cpp:205 也是专门建了一个
//  "UI View"，然后每帧 render(主 View) 之后再 render(UI View)。
// ============================================================================
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace filament { class Engine; class View; }
namespace filagui { class ImGuiHelper; }
struct ImGuiContext;

// ---------------------------------------------------------------------------
// 面板上的旋钮 + 面板显示的只读信息
// ---------------------------------------------------------------------------
struct UiControls {
    // ===== 画质（对应 View 上那批 set*）=====
    // 默认值来源：libs/viewer/src/ViewerGui.cpp:427-453（官方 gltf_viewer 构造函数）
    bool  postProcessing  = true;     // 后处理。★ ACES tone mapping 挂在这上面，关掉画面会"平"
    bool  msaa            = true;
    int   msaaSamples     = 4;       // 4 / 8
    int   aaMode          = 1;       // 0 = 关, 1 = FXAA（和 MSAA 可以叠加）
    bool  ssao            = true;
    int   ssaoQuality     = 2;       // 0..3 = LOW / MEDIUM / HIGH / ULTRA（官方是 HIGH）
    bool  aoAutoRadius    = true;    // 半径 = 包围盒对角线 × kAoRadiusFactor（见 main.cpp）
    float aoRadius        = 0.30f;   // 取消自动后生效（世界单位）—— 出厂值就是 0.3
    bool  bloom           = true;
    float bloomStrength   = 0.10f;   // BloomOptions::strength 的出厂值
    bool  taa             = false;   // 时域抗锯齿：只有展厅在用（SSR 的噪点靠它收敛）
    bool  shadows         = true;
    int   shadowType      = 0;       // 0=PCF 1=PCSS 2=VSM 3=DPCF
    bool  dithering       = true;    // TEMPORAL（官方默认）
    bool  frustumCulling  = true;

    // ===== 光照 =====
    bool  ibl             = true;    // ⚠ 关掉 = 只剩太阳直接光，画面会黑一大截（调试用）
    bool  skybox          = true;    // 天空盒（也是 IBL 的可视化）

    // 环境（IBL）下拉。名字是 main.cpp 扫 assets/ibl/* 填进来的（只认
    // <dir>/<dir>_{ibl,skybox}.ktx 配对齐全的），这里只存"选中第几个"。
    // 换选 -> dirty -> main.cpp 拆旧建新（见那里的 switchEnvironment）。
    std::vector<std::string> iblNames;
    int   iblIndex        = 0;
    float sunIntensity    = 100000.0f;   // lux（SUN 就是这个量级）
    // 太阳方向用高度角 / 方位角给，比直接摆 xyz 向量直观。
    // 默认 (45°, 36.87°) 反算出来正是官方 Settings.h:265-274 的 {0.6,-1,-0.8}。
    float sunElevationDeg = 45.0f;
    float sunAzimuthDeg   = 36.87f;

    // ===== 地面网格（阶段 2 那块板子）=====
    // 默认值来源：main.cpp 的 placeGround()（阶段 2 调出来的那套）
    bool  groundVisible   = true;
    bool  groundAutoSpacing = true;  // 勾上 = 格距按模型半径吸附到 2 的整数次幂
    float groundSpacing   = 0.25f;   // 取消自动时生效（世界单位）
    float groundBaseAlpha = 0.72f;   // 底色不透明度（太透就看不清阴影）
    float groundLineAlpha = 0.95f;   // 网格线不透明度
    float groundFadeScale = 3.0f;    // 淡出半径 = 包围球半径 × 这个
    float groundFadeStart = 0.25f;   // 从哪一个比例开始淡出
    float groundRoughness = 0.85f;

    // ===== 展厅（modelviewer_showroom.exe 专用，别的 exe 一个字段都不看）=====
    //
    //  showroom = true 时 drawPanel() 会把"地面网格"那一节换成"车身 / 环境"：
    //  地面不再是 groundGrid.mat 那块网格板，而是 materials/studioFloor.mat
    //  （镜面地板），车身则是 materials/carPaint.mat 挂在 glTF 的 Body 材质上。
    //  所以这里的字段只对 showroom_main.cpp 有意义。
    bool  showroom          = false;
    // 珠光车身漆（SU7 那种"流光漆"）：
    //   * 正视是一种颜色（paintColor），斜着看顺着车身曲率过渡到另一种（paintTop）；
    //   * 没有时间动画、没有发光亮带 —— 变色只由**视角**决定，本身就是"流"的。
    int   paintMode         = 1;      // 0 原厂 1 流光溢彩 2 极夜黑 3 金属银 4 哑光黑 5 自定义
    float paintColor[3]     = { 0.05f, 0.38f, 0.45f };  // 正视 · 主体色
    float paintTop[3]       = { 0.28f, 0.42f, 0.85f };  // 掠射 · 珠光偏移色
    float paintIridescence  = 1.00f;   // 珠光强度（变色幅度）
    float paintIridPower    = 1.40f;   // 变色曲线：小 = 还没到侧面就变色，大 = 只在侧缘变
    float paintMetallic     = 0.95f;   // 金属度：≈1 时变色直接作用在镜面反射色上
    float paintRoughness    = 0.24f;
    float paintClearCoat    = 1.00f;   // 清漆层
    float paintFlake        = 0.05f;   // 金属漆的碎亮片感
    float iblIntensity      = 30000.0f;// 间接光强度 —— 展厅里 IBL 就是主光
    bool  ssr               = true;    // 屏幕空间反射（地板里能看见车的倒影）
    float floorRoughness    = 0.05f;   // 地板粗糙度（越小越像镜子）
    float floorPool         = 0.030f;  // 车下那圈光池的亮度
    float floorTint         = 1.00f;   // 地板整体亮度
    float wallTint          = 1.00f;   // 背景墙亮度
    bool  rectLight         = true;    // 展场面光板（发光软箱 + 聚光灯替身）
    float rectIntensity     = 8000.0f; // 面光板聚光灯强度（cd，近似面光源漫反射）
    int   viewPreset        = 0;       // 展厅机位（0 英雄 1 正前 2 正侧 3 车尾 4 贴地 5 俯瞰）

    // ===== 相机 / 交互 =====
    float damping         = 15.0f;   // 阻尼速率 K（--damping）；0 = 完全手跟手
    float fovDeg          = 45.0f;   // 视场角。改了**不会**自动重新取景，按 R 才重算
    bool  requestReset    = false;   // 「复位视角」按钮（等价于按 R）
    bool  requestReload   = false;   // 「重新加载」按钮（等价于按 F5）
    bool  requestReframe  = false;   // 「回到上个机位」按钮（展厅 --view 预设变了之后重取景）

    // ===== 面板自身 / 调试 =====
    bool  showPanel       = true;    // F1 切换；--shot 默认关（见 main.cpp 的参数解析）
    bool  showAabb        = false;   // 模型包围盒线框（--aabb）；默认关 -> 渲染结果不变
    bool  logCamera       = false;   // 等价于 --verbose：把每帧相机姿态打到控制台
    bool  dirty           = false;   // 面板动过任何控件 -> main.cpp 重新应用整套设置

    // ===== 只读信息（main.cpp 每帧填，面板只显示）=====
    struct Info {
        float  frameMs      = 0.0f;      // 平滑后的每帧耗时
        float  fps          = 0.0f;
        int    width        = 0;
        int    height       = 0;
        const char* backend = "OpenGL";
        uint64_t frameIndex = 0;

        std::string content;             // 模型路径，或 "PBR 三角形（调试靶子）"
        bool   isTriangle   = false;
        size_t entities     = 0;
        size_t renderables  = 0;
        int    visibleRenderables = 0;   // View::getVisibleRenderableCount()（上一帧）
        float  boundsMin[3] = { 0, 0, 0 };
        float  boundsMax[3] = { 0, 0, 0 };

        float  eye[3]       = { 0, 0, 0 };
        float  target[3]    = { 0, 0, 0 };
        float  pivot[3]     = { 0, 0, 0 };
        float  distToCenter = 0.0f;
        float  nearZ        = 0.0f;
        float  farZ         = 0.0f;
        float  radius       = 0.0f;

        bool   groundReady  = false;
        float  groundSpacing = 0.0f;     // 实际生效的格距（自动时是算出来的那个）

        float  aoRadiusUsed = 0.0f;      // 实际生效的 SSAO 半径（自动时是算出来的）
        float  aoBiasUsed   = 0.0f;
    } info;
};

namespace ui {

// 面板宽度（像素）。固定侧边栏：位置/大小每帧都强制设一遍，
// 于是 ImGui 的布局持久化（.ini）对它没有任何影响，截图可复现。
constexpr float kPanelWidth = 340.0f;

// 画面板。只读 / 写 UiControls，不接触 Filament。
void drawPanel(UiControls& c);

// 车身效果的预设（展厅）。点面板上的效果下拉、或者启动时初始化都走这一支，
// 保证"面板显示的数字"和"实际喂给材质的参数"是同一份。
//   mode: 0 原厂 1 流光溢彩 2 极夜黑 3 金属银 4 哑光黑 5 自定义（不动任何字段）
void applyPaintPreset(int mode, UiControls& c);

// ---------------------------------------------------------------------------
//  PBR 沙盒面板（modelviewer_pbr.exe 用，见 src/pbr_main.cpp）
//
//  和上面 UiControls 完全分开：那个是 GLB 查看器的旋钮，这个是 PbrFull
//  材质（materials/pbrFull.mat）逐层开关 + 参数。放在本文件里的理由是那套
//  "面板汉字必须出现在 kPanelGlyphs 里" 的纪律（以及构建期体检脚本）只认
//  src/ui.cpp —— 面板文案放别处就会静默画成 "?"。
//
//  默认值必须和 pbr_main.cpp 里 applyMaterial() 的出厂设置逐字一致，
//  不然面板显示的数字和真实渲染状态对不上。
// ---------------------------------------------------------------------------
struct PbrControls {
    // ===== 场景里显示什么 =====
    bool  showChart       = true;    // 16 个球的参数图表（金属度 × 粗糙度）
    bool  showHelmet      = true;    // DamagedHelmet（带贴图的真实资产）
    bool  showGround      = true;    // 接太阳阴影的地面网格

    // ===== 头盔的贴图层（逐层开关，用来"看见"每一层贡献了什么）=====
    bool  colorMapOn      = true;
    bool  normalMapOn     = true;
    bool  roughnessMapOn  = true;
    bool  metallicMapOn   = true;
    bool  aoMapOn         = true;
    bool  heightMapOn     = true;    // 高度图视差（POM）
    bool  emissiveMapOn   = true;
    float heightScale     = 0.035f;  // 视差深度（0 = 关掉效果）

    // ===== 贴图关掉时用的常数（球阵的基础色也在这里）=====
    float baseColor[3]    = { 0.62f, 0.63f, 0.66f };   // 球阵 / 头盔的无贴图底色
    float roughness       = 0.35f;
    float metallic        = 0.00f;
    float reflectance     = 0.50f;

    // ===== 附加的材料层（球阵 + 头盔一起受作用）=====
    float clearCoat          = 0.0f;
    float clearCoatRoughness = 0.2f;
    float anisotropy         = 0.0f;
    float sheenColor[3]      = { 0.35f, 0.38f, 0.45f };
    float sheenRoughness     = 0.5f;

    // ===== 画质 =====
    bool  ibl             = true;    // 关掉只剩太阳直接光，画面会黑一大截（对照用）
    bool  skybox          = true;
    bool  shadows         = true;
    bool  ssao            = true;
    int   aoType          = 1;       // 0 = SAO（Filament 出厂值）, 1 = GTAO（默认用这个）
    bool  aoAutoRadius    = true;    // 半径 = 包围盒对角线 × kAoRadiusFactor
    float aoRadius        = 0.10f;   // 取消自动后生效（世界单位）
    bool  aoBentNormals   = true;    // 引擎从 AO 现算 bent normal（specular AO 用）
    float iblIntensity    = 30000.0f;
    float sunIntensity    = 100000.0f;
    bool  postProcessing  = true;    // ACES tone mapping 挂在这上面
    bool  msaa            = true;
    int   aaMode          = 1;       // 0 = 关, 1 = FXAA

    // ===== 面板自身 =====
    bool  showPanel       = true;    // F1 切换
    bool  dirty           = false;

    // ===== 只读信息（pbr_main.cpp 每帧填）=====
    struct Info {
        float  frameMs      = 0.0f;
        float  fps          = 0.0f;
        int    width        = 0;
        int    height       = 0;
        uint64_t frameIndex = 0;
        size_t entities     = 0;     // 场景里所有实体
        size_t renderables  = 0;
        int    visibleRenderables = 0;
        float  boundsMin[3] = { 0, 0, 0 };
        float  boundsMax[3] = { 0, 0, 0 };
        float  radius       = 0.0f;
        float  aoRadiusUsed = 0.0f;  // 真正生效的 AO 半径（自动时是算出来的）
        float  aoBiasUsed   = 0.0f;
    } info;
};

// 画 PBR 沙盒面板
void drawPbrPanel(PbrControls& c);

// ---------------------------------------------------------------------------
//  乳摇面板（modelviewer_jiggle.exe 用，见 src/jiggle_main.cpp）
//
//  和上面两个面板一样：这里只管读写字段，一行渲染 / 物理代码都不碰。
//  jiggle_main.cpp 每帧把这些字段当成"当前参数"直接喂进弹簧积分器
//  （不是脏值机制：物理参数每帧读一次，面板一改立刻生效）。
//
//  默认值必须和 jiggle_main.cpp 启动时打印的那套逐字一致。
// ---------------------------------------------------------------------------
struct JiggleControls {
    // ===== 弹簧本体 =====
    bool  jiggleOn    = true;      // J 键 / 面板开关（关掉就是原样的静态模型）
    float freqHz      = 2.2f;      // 固有频率（Hz）：越大回弹越快、越"紧"
    float damping     = 0.12f;     // 阻尼比 zeta：1 = 临界阻尼（不振荡），0.1 左右最有弹性
    float gain        = 1.0f;      // 驱动力增益（整体放大 / 缩小惯性力的作用）
    float armLength   = 0.05f;     // 有效力臂 r（模型单位）：越小晃得越猛
    float maxAngleDeg = 22.0f;     // 摆动限位（度）
    float gravity     = 0.0f;      // 额外重力（模型单位/秒^2）。0 = 不额外加
    int   substeps    = 4;         // 每个渲染帧的固定子步数（1..16）

    // ===== 驱动 =====
    bool  throwOn     = false;     // 自动上下抛动整个模型（惯性力的来源；和乳摇开关独立）
    float throwAmp    = 0.03f;     // 抛动幅度（模型单位）
    float throwFreq   = 1.0f;      // 抛动频率（Hz）
    float impulse     = 2.5f;      // 空格 / 按钮的脉冲强度（模型单位/秒^2）
    float skew        = 0.0f;      // 左右错开：两根骨的增益分别乘 (1-s)/(1+s)
    bool  requestImpulse = false;  // 面板按钮 / WndProc 置位，主循环取走
    bool  requestReset   = false;  // 「复位摆动」

    // ===== 视角驱动（甩鼠标 / 拖视角也会晃）=====
    //    见 jiggle_main.cpp 的 jiggleUpdate 第 2b 步：把相机也当成一个参考系，
    //    驱动力用「胸骨 - 相机参考系」的相对加速度。
    //    ★ 这不是物理：相机一动，模型本身一点都不受力。是特意加的手感。
    float camDrive    = 0.02f;     // 灵敏度。0 = 关；越大越敏感（见 README 的实测表）
    float camThresh   = 0.50f;     // 死区：相机加速度小于它 = 当没动（模型单位/秒^2）
    bool  camShakeOn  = false;     // 演示：程序自己晃视角（等价于 --cam-shake）
    float camShakeDeg = 6.0f;      // 晃的幅度（度，绕目标转）
    float camShakeHz  = 1.2f;      // 晃的频率（Hz）

    // ===== 画质（最费 GPU 的两项；默认值 == 出厂值，见 jiggle_main.cpp）=====
    bool  msaa        = true;      // 多重采样抗锯齿总开关
    int   msaaSamples = 4;         // 4 / 8
    bool  shadows     = true;      // 太阳阴影（PCF）

    // ===== 面板自身 =====
    bool  showPanel   = true;      // F1 切换；--shot 默认关
    bool  dirty       = false;     // 保留字段（物理参数不用脏值机制，见上面的说明）

    // ===== 只读信息（jiggle_main.cpp 每帧填，面板只显示）=====
    struct Info {
        float  frameMs      = 0.0f;
        float  fps          = 0.0f;
        int    width        = 0;
        int    height       = 0;
        uint64_t frameIndex = 0;
        bool   ready        = false;     // 有没有找到可注入的骨骼
        std::string model;               // 模型文件名
        std::string boneL, boneR, chest; // 实际选中的骨头
        size_t joints       = 0;
        float  thetaLx = 0.0f, thetaLz = 0.0f;   // 左乳当前摆角（度）
        float  thetaRx = 0.0f, thetaRz = 0.0f;   // 右乳
        float  omegaL  = 0.0f, omegaR  = 0.0f;   // 角速度模长（度/秒）
        float  chestAccel   = 0.0f;      // 胸骨加速度模长（模型单位/秒^2）
        float  camAccel     = 0.0f;      // 相机参考系加速度模长（模型单位/秒^2）
        float  throwY       = 0.0f;      // 当前抛动位移
        float  boundsMin[3] = { 0, 0, 0 };
        float  boundsMax[3] = { 0, 0, 0 };
        float  radius       = 0.0f;
    } info;
};

// 画乳摇面板
void drawJigglePanel(JiggleControls& c);

// ---------------------------------------------------------------------------
//  阴影实验室面板（modelviewer_shadowlab.exe 用，见 src/shadowlab_main.cpp）
//
//  和上面两个面板同一条规矩：文案必须留在 src/ui.cpp 里（kPanelGlyphs 体检
//  只扫那个文件），默认值必须和 shadowlab_main.cpp 的出厂设置逐字一致。
//
//  这个面板的每一项都对应阴影贴图的一个"问题/解法"对照：
//    * 光源类型      —— 方向光=正交阴影图，聚光=透视阴影图，
//                       点光=全向阴影（要 4~6 张图，实测 1.77.3 真会投影，
//                       头文件 LightManager.h:85 "只有方向光/聚光"的说法滞后了）
//    * 偏置三件套    —— constantBias / normalBias / polygonOffsetSlope，
//                       治"条纹"(shadow acne)。1.77.3 实测：normalBias 是主药；
//                       constantBias 0→2m 无效（采样端不消费）；
//                       三个全推满也复现不了 peter-panning（影子不脱底）
//    * 分辨率        —— 低了锯齿块，高了闪烁（配合 stable）
//    * 软阴影算法    —— PCF（硬边）/ VSM（模糊+漏光）/ PCSS（接触硬化）
// ---------------------------------------------------------------------------
// 灯型切换时的强度出厂值（drawShadowLabPanel 换型时重置，--light 同步用）：
// 聚光/点光挂 6 米高，想要和正午太阳（100000 lux）同量级的**照度**，
// 得 I = E·d² ≈ 3.6e6 cd —— 否则 100000 cd 在 6 米外只剩 ~2800 lux，
// 比环境光还暗 5 倍，影子整个被淹没（"点光没影子"的假象）。
constexpr float kShadowLabSunLux = 100000.0f;
constexpr float kShadowLabLampCd = 3600000.0f;

struct ShadowLabControls {
    // ===== 光源 =====
    int   lightType      = 0;        // 0=方向光(SUN) 1=聚光(SPOT) 2=点光(POINT)
    float intensity      = 100000.0f;// 方向光 lux / 聚光·点光 cd（面板按类型换标签）
    int   lastLightType  = 0;        // 面板内部：检测灯型切换 -> 重置强度出厂值
    float elevationDeg   = 35.0f;    // 方向光高度角（低角才看得到地面条纹）
    float azimuthDeg     = 38.0f;
    float spotInnerDeg   = 30.0f;    // 聚光内锥
    float spotOuterDeg   = 40.0f;    // 聚光外锥（6 米高时半径 ~5 米，罩住全场）
    float lampHeight     = 6.0f;     // 聚光/点光的挂高
    bool  lightCast      = true;     // 光源的 castShadows
    bool  showFrustum    = true;     // 阴影视锥线框（黄线：影子从哪"拍"出来）

    // ===== 阴影贴图 =====
    int   mapSizeIndex   = 3;        // 0..4 = 256/512/1024/2048/4096
    bool  stable         = false;    // 方向光：抗相机移动闪烁（牺牲有效分辨率）
    bool  lispsm         = true;     // 方向光：LiSPSM 提高有效分辨率

    // ===== 偏置（Acne 的解药；1.77.3 实测推不出 peter-panning）=====
    float constantBias   = 0.001f;   // 世界单位，沿光方向把影子"推离"表面
    float normalBias     = 1.0f;     // 沿法线的偏置缩放（头号 acne 解药）
    float polySlope      = 2.0f;     // 斜率缩放深度偏置（polygonOffsetSlope）

    // ===== 软阴影算法（View::ShadowType 枚举顺序）=====
    int   softType       = 0;        // 0=PCF 1=VSM 2=DPCF(废弃) 3=PCSS
    float vsmBlur        = 18.0f;    // VSM：blurWidth（texel，0 = 不模糊；核钳在 31）
    float lightBleed     = 0.15f;    // VSM：漏光削减 0..1
    bool  elvsm          = false;    // VSM：ELVSM（显存翻倍，大模糊时用）
    float bulbRadius     = 0.06f;    // PCSS：灯泡半径（米，A19 默认）
    float penumbraScale  = 1.0f;     // PCSS：半影整体缩放

    // ===== 场景 =====
    float ambientLux     = 15000.0f; // 均匀环境光（SH 第 0 阶），让阴影里不是纯黑
    bool  shadowsOn      = true;     // View::setShadowingEnabled 总开关
    bool  objCast        = true;     // 物体投射阴影
    bool  objReceive     = true;     // 物体接收阴影（关掉 = 球上没有自阴影）
    bool  groundReceive  = true;     // 地面接收阴影
    bool  groundCast     = false;    // ★ 地面参与投射 = 全屏条纹演示开关

    // ===== 面板自身 =====
    bool  showPanel      = true;     // F1 切换；--shot 默认关
    bool  dirty          = false;    // 面板动过任何控件 -> main 重新应用

    // ===== 只读信息（shadowlab_main.cpp 每帧填，面板只显示）=====
    struct Info {
        float  frameMs      = 0.0f;
        float  fps          = 0.0f;
        int    width        = 0;
        int    height       = 0;
        uint64_t frameIndex = 0;
        int    mapSizeInUse = 0;       // 实际生效的阴影贴图边长
        const char* lightTypeName  = "方向光";
        const char* shadowTypeName = "PCF";
    } info;
};

// 画阴影实验室面板
void drawShadowLabPanel(ShadowLabControls& c);

// ---------------------------------------------------------------------------
// ImGui 那一套生命周期 + 输入，封装成一个对象
//
// 用法（见 main.cpp）：
//      UiLayer ui;
//      if (ui.create(engine, hwnd)) { ... }
//      // WndProc 里：gUi->feedMessage(hwnd, msg, wParam, lParam);
//      // 每帧：     ui.setDisplaySize(w, h);  ui.render(dt, ctl);
//      // 渲染：     renderer->render(mainView);  renderer->render(ui.view());
//      // 退出：     ui.destroy(engine);
// ---------------------------------------------------------------------------
class UiLayer {
public:
    // 建 ImGui 上下文 + 字体 + 专用 View + Win32 后端。
    // 读不到 materials/uiBlit.filamat 时返回 false（并在 stderr 说明原因），
    // 此时 ready() 为 false，调用方跳过所有 UI 代码即可 —— 不致命。
    bool create(filament::Engine* engine, HWND hwnd);

    // 必须排在 Engine::destroy 之前（和 View 同一条规矩）
    void destroy(filament::Engine* engine);

    bool  ready() const noexcept { return mReady; }

    // 交给 renderer->render() 叠在主画面上的那个 View
    filament::View* view() const noexcept { return mView; }

    // 鼠标/键盘该给面板还是给相机（官方 FilamentApp2.cpp:509 就是这么用的）
    bool wantsMouse() const noexcept;
    bool wantsKeyboard() const noexcept;

    // WndProc 收到消息后原样转发一份过来（交给官方 Win32 后端翻成 ImGui 事件）
    void feedMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // 窗口尺寸变了要告诉 ImGui（它同时也定 UI View 的正交投影和视口）
    void setDisplaySize(int width, int height);

    // 每帧一次：生成 ImGui 命令 + 把 UI 场景填好，之后 renderer->render(view())
    void render(float dtSeconds, UiControls& c);

    // 同上，但面板内容由调用方给（PBR 沙盒用；ImGui 的生命周期完全一样）
    void render(float dtSeconds, const std::function<void()>& drawPanel);

private:
    filament::Engine*      mEngine   = nullptr;
    filament::View*        mView     = nullptr;
    filagui::ImGuiHelper*  mHelper   = nullptr;
    ImGuiContext*          mContext  = nullptr;   // 本工程自己建的 ImGui 上下文
    bool                   mWin32Ok  = false;
    bool                   mReady    = false;
    int                    mWidth    = 0;
    int                    mHeight   = 0;
};

}  // namespace ui
