// ============================================================================
//  studio_hdr.cpp -- 车展厅用的 equirect HDR 生成器（灯带 + 天花板灯阵补光）
// ----------------------------------------------------------------------------
//  Filament 没有**面光源**（RectAreaLight 的实现只支持反射，不支持照明），
//  所以展厅里的"天花板灯带"只能**烘进环境贴图**：生成一张程序化的"摄影棚"全景图。
//
//      z 轴约定 = 图片顶部是 v = 0（天顶）。
//      天花板：三根长条灯带（垂直车身的展车光）+ 两根短的横向补光
//      左右两根竖向柔光箱（车身侧面一条竖线高光）
//      后方一盏窄背灯（车尾勾一条边）
//
//  写成 Radiance RGBE（.hdr，2:1 equirect），再交给 cmgen 烤成 KTX：
//      studio-hdr assets/ibl/showroom/showroom.hdr 2048
//      powershell -File tools/make-ibl.ps1 -Hdr assets/ibl/showroom/showroom.hdr `
//                 -Name showroom -Size 512
//
//  ★ 生成的 .hdr 只是中间产物（~8 MB），烘焙完了就可以删，仓库里只留 KTX。
//  ★ 注意这是**线性辐射值**（不是 sRGB）：全日制乘 30000 曝光后才闯进人眼的量级。
// ============================================================================

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace {

float smoothstepf(float a, float b, float x) {
    const float t = std::fmin(1.0f, std::fmax(0.0f, (x - a) / (b - a)));
    return t * t * (3.0f - 2.0f * t);
}

// 一块矩形"面灯"（u/v 都是 0..1 的 equirect 坐标）
float boxMask(float u, float v, float u0, float u1, float v0, float v1,
        float featherU, float featherV) {
    const float mu = smoothstepf(u0 - featherU, u0 + featherU, u)
                   * (1.0f - smoothstepf(u1 - featherU, u1 + featherU, u));
    const float mv = smoothstepf(v0 - featherV, v0 + featherV, v)
                   * (1.0f - smoothstepf(v1 - featherV, v1 + featherV, v));
    return mu * mv;
}

struct Strip {
    float u0, u1, v0, v1;      // 位置（equirect 的 0..1 坐标）
    float featherU, featherV;  // 羽边宽度（面灯边缘"发虚"的关键）
    float intensity;           // 辐射亮度
    float r, g, b;             // 颜色
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("用法: studio-hdr <out.hdr> [width=2048] [--png diag.png]\n");
        return 1;
    }
    const char* path = argv[1];
    int W = (argc > 2) ? std::atoi(argv[2]) : 2048;
    if (W < 256) {
        W = 256;
    }
    const int H = W / 2;

    // ---- 面灯清单 ----------------------------------------------------------
    // 注意：equirect 里 u 不是线性的方位角（两极拉伸），但我们的灯全在
    // v < 0.55 的"赤道带"，失真有限，凭视觉调参就行。
    const Strip strips[] = {
        // 天花板三条长灯带（v 很小 = 很靠近天顶）。每条跨 1/3 圆周，
        // 刻意互相对齐车身的"井"字格 —— 车顶会有三条平行高光。
        // ★ 灯带亮度层层递减的踩坑记录（漫反射亏空由 IBL 强度补，110 档配
        //   30000 lux、36 档配 70000 lux，地面漫反射观感不变）：
        //   110 → 白色保险杠整块曝掉（SSR 的倒影还会顶到 RGBA16F 的 65504 饱和）
        //    55 → 仍然曝
        //    42/32 → 保险杠不核爆了，但侧竖条的地面镜射还是一大片白
        //    36 → final。侧竖条/背光压到 8 之后，地板上剩下的白楔就是
        //         天花板灯带自己的镜射 —— 黑环氧摄影棚实拍同款，保留。
        { 0.035f, 0.315f, 0.042f, 0.072f, 0.006f, 0.006f, 36.0f, 1.00f, 0.98f, 0.95f },
        { 0.365f, 0.635f, 0.042f, 0.072f, 0.006f, 0.006f, 36.0f, 1.00f, 0.98f, 0.95f },
        { 0.685f, 0.965f, 0.042f, 0.072f, 0.006f, 0.006f, 36.0f, 1.00f, 0.98f, 0.95f },

        // 第二排：更宽更短的两条，本来想补灯带间的暗缝 —— 实测关掉（0）
        // 之后井字暗缝反而更有展棚的层次感，就保持关。
        { 0.130f, 0.300f, 0.105f, 0.120f, 0.008f, 0.004f,   0.0f, 0.95f, 0.97f, 1.00f },
        { 0.700f, 0.870f, 0.105f, 0.120f, 0.008f, 0.004f,   0.0f, 0.95f, 0.97f, 1.00f },

        // 左右两面柔光箱（窄条），车身侧面要一条竖长高光，就像展车棚里那样。
        // ★ 亮度是地板白 wash 的大头（对地板的镜射贡献远大于天花灯带）：
        //   38 → 14 → 8 final。再低侧面的竖高光就没了。
        { 0.030f, 0.055f, 0.140f, 0.520f, 0.006f, 0.020f,   8.0f, 1.00f, 0.99f, 0.97f },
        { 0.945f, 0.970f, 0.140f, 0.520f, 0.006f, 0.020f,   8.0f, 1.00f, 0.99f, 0.97f },

        // 背光：一盏窄灯（勾车尾/发散气 dar 另一种金属的层次感），同样 30→8
        { 0.470f, 0.530f, 0.230f, 0.270f, 0.010f, 0.010f,   8.0f, 0.92f, 0.96f, 1.00f },
    };

    std::vector<float> img(static_cast<size_t>(W) * H * 3);

    for (int y = 0; y < H; ++y) {
        // v = 0 是天顶（星顶），v = 1 是脚底
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(H);
        for (int x = 0; x < W; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(W);

            // 底色：不是纯黑（纯平的暗色显"死"，像 ISR 缺帧的渲染房），加一点冷调
            float r = 0.0035f;
            float g = 0.0035f;
            float b = 0.0040f;

            // 地平线附近的"远处微光"：低于水平面高度的一个亮得可怜的横带，
            // 让地板的边界不至于截然切开
            const float horizon = std::exp(-((v - 0.52f) * 7.0f) * ((v - 0.52f) * 7.0f));
            r += 0.004f * horizon;
            g += 0.0045f * horizon;
            b += 0.005f * horizon;

            // 地板弹光：脚底方向一抹暖色，模拟环氧地面把光反弹回去
            const float floorBounce = smoothstepf(0.72f, 1.0f, v) * 0.010f;
            r += floorBounce;
            g += floorBounce * 0.96f;
            b += floorBounce * 0.90f;

            // 天花板本身也不全黑（不然天花板刷得更黑了）
            const float ceilGlow = (1.0f - smoothstepf(0.0f, 0.20f, v)) * 0.004f;
            r += ceilGlow;
            g += ceilGlow;
            b += ceilGlow * 1.05f;

            // 面灯逐个叠上（u 坐标接近 0/1 的地方要加羽，不然左右会来不及对齐）
            for (const Strip& s : strips) {
                const float m = boxMask(u, v, s.u0, s.u1, s.v0, s.v1, s.featherU, s.featherV);
                if (m > 0.0f) {
                    r += s.r * s.intensity * m;
                    g += s.g * s.intensity * m;
                    b += s.b * s.intensity * m;
                }
            }

            const size_t i = (static_cast<size_t>(y) * W + x) * 3;
            img[i + 0] = r;
            img[i + 1] = g;
            img[i + 2] = b;
        }
    }

    if (!stbi_write_hdr(path, W, H, 3, img.data())) {
        std::fprintf(stderr, "[studio-hdr] 写不出 %s\n", path);
        return 1;
    }
    std::printf("[studio-hdr] 写出 %s (%dx%d, %zu KB)\n", path, W, H,
            static_cast<size_t>(W) * H * 4 / 1024);

    // ---- 临时诊断：--png out.png 把同一份 HDR 拍成 LDR PNG（除以强度量程）----
    // 检查"哪块光源爆了"用，烘焙流程不依赖它。
    for (int a = 2; a < argc; ++a) {
        if (std::strcmp(argv[a], "--png") == 0 && a + 1 < argc) {
            const char* pngPath = argv[++a];
            std::vector<unsigned char> ldr(static_cast<size_t>(W) * H * 3);
            for (size_t i = 0; i < img.size(); ++i) {
                const float x = img[i] / 60.0f;   // 量程盖住强度 110 的灯带
                const unsigned char c = static_cast<unsigned char>(
                        std::fmin(255.0f, std::pow(std::fmax(0.0f, x), 1.0f / 2.2f) * 255.0f));
                ldr[i] = c;
            }
            stbi_write_png(pngPath, W, H, 3, ldr.data(), 0);
            std::printf("[studio-hdr] 诊断 PNG %s\n", pngPath);
        }
    }
    return 0;
}
