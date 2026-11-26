// ============================================================================
//  3D 笔记 —— 墨迹层
//
//  为什么不用 ImGui 的 AddLine 画笔迹：
//      每条线段单独画一遍、再补两个圆头，抗锯齿边缘会互相叠加，粗笔在拐弯和
//      接缝处会出现一条比笔身浅的细缝（就是"画出来里面有缝隙"）。
//
//  现在改成：一块和纸一样大的 CPU 位图，笔迹用"沿线段打圆点"的方式直接画进
//  位图（圆点有 1px 抗锯齿），画完只把脏矩形上传给 GPU。整层用一张纹理贴在纸
//  上，所以永远是像素级的连续实心 —— 顺带还和存盘数据完全一致。
// ============================================================================
#include "notes_app.h"

#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace notes {
namespace {

// 脏矩形（闭区间）；dirtyX1 < dirtyX0 表示"空的"
void markDirty(App& a, int x0, int y0, int x1, int y1) {
    if (a.dirtyX1 < a.dirtyX0) {
        a.dirtyX0 = x0;
        a.dirtyY0 = y0;
        a.dirtyX1 = x1;
        a.dirtyY1 = y1;
        return;
    }
    if (x0 < a.dirtyX0) a.dirtyX0 = x0;
    if (y0 < a.dirtyY0) a.dirtyY0 = y0;
    if (x1 > a.dirtyX1) a.dirtyX1 = x1;
    if (y1 > a.dirtyY1) a.dirtyY1 = y1;
}

void markFullDirty(App& a) {
    a.inkFullDirty = true;
    a.dirtyX0      = 0;
    a.dirtyY0      = 0;
    a.dirtyX1      = 0;
    a.dirtyY1      = 0;
}

// 一个抗锯齿圆点：中心 (cx,cy)，半径 r
void splat(App& a, float cx, float cy, float r, ImU32 color, bool erase) {
    if (r <= 0.0f) {
        return;
    }
    const int bw = static_cast<int>(page::kWidth);
    const int bh = a.inkAllocH;
    if (bh <= 0) {
        return;
    }

    int x0 = static_cast<int>(std::floor(cx - r - 1.0f));
    int x1 = static_cast<int>(std::ceil(cx + r + 1.0f));
    int y0 = static_cast<int>(std::floor(cy - r - 1.0f));
    int y1 = static_cast<int>(std::ceil(cy + r + 1.0f));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > bw - 1) x1 = bw - 1;
    if (y1 > bh - 1) y1 = bh - 1;
    if (x0 > x1 || y0 > y1) {
        return;
    }

    const float sr = static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF);
    const float sg = static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF);
    const float sb = static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF);

    uint8_t* base = a.ink.data();

    for (int y = y0; y <= y1; ++y) {
        uint8_t* row = base + (static_cast<size_t>(y) * static_cast<size_t>(bw) + x0) * 4u;
        const float dy = static_cast<float>(y) - cy;
        for (int x = x0; x <= x1; ++x, row += 4) {
            const float dx = static_cast<float>(x) - cx;
            float       cov = r - std::sqrt(dx * dx + dy * dy) + 0.5f;
            if (cov <= 0.0f) {
                continue;
            }
            if (cov > 1.0f) {
                cov = 1.0f;
            }

            const float da = static_cast<float>(row[3]) / 255.0f;
            if (erase) {
                const float na = da * (1.0f - cov);
                row[3]         = static_cast<uint8_t>(na * 255.0f + 0.5f);
                if (row[3] == 0) {
                    row[0] = row[1] = row[2] = 0;
                }
            } else {
                const float na = cov + da * (1.0f - cov);
                if (na <= 0.0001f) {
                    continue;
                }
                row[0] = static_cast<uint8_t>((sr * cov + row[0] * da * (1.0f - cov)) / na);
                row[1] = static_cast<uint8_t>((sg * cov + row[1] * da * (1.0f - cov)) / na);
                row[2] = static_cast<uint8_t>((sb * cov + row[2] * da * (1.0f - cov)) / na);
                row[3] = static_cast<uint8_t>(na * 255.0f + 0.5f);
            }
        }
    }

    markDirty(a, x0, y0, x1, y1);
}

}  // namespace

// ---------------------------------------------------------------------------
//  分配 / 扩容
// ---------------------------------------------------------------------------
void inkEnsure(App& a, int pageW, int pageH) {
    (void) pageW;   // 纸宽是常量（page::kWidth）
    const int bw = static_cast<int>(page::kWidth);

    // 除了纸高，还得容得下所有笔迹（正文变长会把笔迹往下推，可能一下超出纸尾）
    float maxY = 0.0f;
    for (const Stroke& s : a.doc.strokes) {
        for (const V2& p : s.pts) {
            if (p.y > maxY) {
                maxY = p.y;
            }
        }
    }

    int wantH = pageH;
    if (static_cast<int>(maxY) + 60 > wantH) {
        wantH = static_cast<int>(maxY) + 60;
    }
    if (wantH < 256) {
        wantH = 256;
    }
    wantH = (wantH + 255) / 256 * 256;   // 按 256 长，避免每写一行就重建
    if (wantH > static_cast<int>(page::kMaxH)) {
        wantH = static_cast<int>(page::kMaxH);
    }

    if (a.inkAllocH == wantH && a.inkTex != 0) {
        return;
    }

    const size_t bytes = static_cast<size_t>(bw) * static_cast<size_t>(wantH) * 4u;
    std::vector<uint8_t> next(bytes, 0);

    // 老内容搬到新缓冲（只搬上面那段）
    if (!a.ink.empty() && a.inkAllocH > 0) {
        const int copyH = std::min(a.inkAllocH, wantH);
        std::memcpy(next.data(), a.ink.data(),
                    static_cast<size_t>(bw) * static_cast<size_t>(copyH) * 4u);
    }
    a.ink      = std::move(next);
    a.inkAllocH = wantH;

    if (a.inkTex == 0) {
        glGenTextures(1, &a.inkTex);
    }
    glBindTexture(GL_TEXTURE_2D, a.inkTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, bw);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, bw, a.inkAllocH, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 a.ink.data());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    markFullDirty(a);
}

void inkFree(App& a) {
    if (a.inkTex != 0) {
        glDeleteTextures(1, &a.inkTex);
        a.inkTex = 0;
    }
    a.ink.clear();
    a.inkAllocH = 0;
}

// ---------------------------------------------------------------------------
//  一段线（带圆头的胶囊）
// ---------------------------------------------------------------------------
void inkAddSegment(App& a, ImU32 color, float radius, V2 p0, V2 p1, bool erase) {
    if (a.ink.empty() || a.inkAllocH <= 0) {
        return;
    }
    const float r = radius < 0.5f ? 0.5f : radius;

    const float dx = p1.x - p0.x;
    const float dy = p1.y - p0.y;
    const float len = std::sqrt(dx * dx + dy * dy);

    // 打点间隔：密到看不出接缝，又别太浪费
    const float step = std::max(0.35f, r * 0.22f);
    const int   n    = static_cast<int>(len / step) + 1;
    for (int i = 0; i <= n; ++i) {
        const float t = (n == 0) ? 0.0f : static_cast<float>(i) / static_cast<float>(n);
        splat(a, p0.x + dx * t, p0.y + dy * t, r, color, erase);
    }
}

// ---------------------------------------------------------------------------
//  整层重画
// ---------------------------------------------------------------------------
void inkRebuild(App& a) {
    if (a.ink.empty()) {
        return;
    }
    std::memset(a.ink.data(), 0, a.ink.size());
    markFullDirty(a);

    for (const Stroke& s : a.doc.strokes) {
        const float r = s.width * 0.5f;
        if (s.pts.empty()) {
            continue;
        }
        if (s.pts.size() == 1) {
            splat(a, s.pts[0].x, s.pts[0].y, r, s.color, false);
            continue;
        }
        for (size_t i = 1; i < s.pts.size(); ++i) {
            inkAddSegment(a, s.color, r, s.pts[i - 1], s.pts[i], false);
        }
    }
    a.inkFullDirty = true;
}

// ---------------------------------------------------------------------------
//  整页上下平移（正文变长 / 变短时，纸上的东西跟着纸走）
// ---------------------------------------------------------------------------
void inkShiftY(App& a, float dy) {
    const int shift = static_cast<int>(std::lround(dy));
    if (shift == 0 || a.ink.empty()) {
        return;
    }

    const int bw = static_cast<int>(page::kWidth);
    const int bh = a.inkAllocH;

    // 缓冲里整块搬（按行）
    if (shift > 0) {
        for (int y = bh - 1; y >= 0; --y) {
            uint8_t* dst = a.ink.data() + static_cast<size_t>(y) * bw * 4u;
            const int src = y - shift;
            if (src >= 0) {
                std::memcpy(dst, a.ink.data() + static_cast<size_t>(src) * bw * 4u,
                            static_cast<size_t>(bw) * 4u);
            } else {
                std::memset(dst, 0, static_cast<size_t>(bw) * 4u);
            }
        }
    } else {
        const int up = -shift;
        for (int y = 0; y < bh; ++y) {
            uint8_t* dst = a.ink.data() + static_cast<size_t>(y) * bw * 4u;
            const int src = y + up;
            if (src < bh) {
                std::memcpy(dst, a.ink.data() + static_cast<size_t>(src) * bw * 4u,
                            static_cast<size_t>(bw) * 4u);
            } else {
                std::memset(dst, 0, static_cast<size_t>(bw) * 4u);
            }
        }
    }

    // 数据也跟着走，否则撤销 / 存盘会错位
    auto shiftStrokes = [shift](std::vector<Stroke>& list) {
        for (Stroke& s : list) {
            for (V2& p : s.pts) {
                p.y += static_cast<float>(shift);
            }
        }
    };
    shiftStrokes(a.doc.strokes);
    for (auto& snap : a.doc.undo) {
        shiftStrokes(snap);
    }
    for (auto& snap : a.doc.redo) {
        shiftStrokes(snap);
    }

    // 搬动是按行做的，如果有的笔迹被推出缓冲区，就在下一帧整层重画
    for (const Stroke& s : a.doc.strokes) {
        for (const V2& p : s.pts) {
            if (p.y + s.width > static_cast<float>(a.inkAllocH)) {
                a.inkNeedsRebuild = true;
                break;
            }
        }
    }

    markFullDirty(a);
}

// ---------------------------------------------------------------------------
//  上传脏矩形
// ---------------------------------------------------------------------------
void inkUploadDirty(App& a) {
    if (a.inkTex == 0 || a.ink.empty() || a.inkAllocH <= 0) {
        return;
    }
    const int bw = static_cast<int>(page::kWidth);
    if (!a.inkFullDirty && a.dirtyX1 < a.dirtyX0) {
        return;
    }

    int x0 = a.inkFullDirty ? 0 : a.dirtyX0;
    int y0 = a.inkFullDirty ? 0 : a.dirtyY0;
    int x1 = a.inkFullDirty ? bw - 1 : a.dirtyX1;
    int y1 = a.inkFullDirty ? a.inkAllocH - 1 : a.dirtyY1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > bw - 1) x1 = bw - 1;
    if (y1 > a.inkAllocH - 1) y1 = a.inkAllocH - 1;
    if (x0 > x1 || y0 > y1) {
        return;
    }

    glBindTexture(GL_TEXTURE_2D, a.inkTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, bw);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, x0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, y0);
    const int w = x1 - x0 + 1;
    const int h = y1 - y0 + 1;
    glTexSubImage2D(GL_TEXTURE_2D, 0, x0, y0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, a.ink.data());
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    a.inkFullDirty = false;
    a.dirtyX0      = 0;
    a.dirtyX1      = -1;
    a.dirtyY0      = 0;
    a.dirtyY1      = -1;
}

}  // namespace notes
