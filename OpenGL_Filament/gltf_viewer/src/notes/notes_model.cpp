// ============================================================================
//  3D 笔记 —— 数学 / 文档 / 存盘 / 撤销
// ============================================================================
#include "notes_app.h"

#include <cstdio>
#include <cstring>

namespace notes {
namespace {

constexpr size_t kUndoCap = 64;

// 文本字段里的换行 / 反斜杠要转义，否则一行装不下正文
std::string escapeField(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            // 丢掉
        } else {
            out += c;
        }
    }
    return out;
}

std::string unescapeField(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[++i];
            out += (n == 'n') ? '\n' : n;
        } else {
            out += s[i];
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
//  矩阵
// ---------------------------------------------------------------------------
Mat4 matMul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) {
                s += a.m[k * 4 + row] * b.m[c * 4 + k];
            }
            r.m[c * 4 + row] = s;
        }
    }
    return r;
}

Mat4 matPerspective(float fovYDeg, float aspect, float znear, float zfar) {
    Mat4        r;
    const float f = 1.0f / std::tan(fovYDeg * 0.5f * 3.14159265358979f / 180.0f);
    for (int i = 0; i < 16; ++i) {
        r.m[i] = 0.0f;
    }
    r.m[0]  = f / (aspect > 0.0f ? aspect : 1.0f);
    r.m[5]  = f;
    r.m[10] = (zfar + znear) / (znear - zfar);
    r.m[11] = -1.0f;
    r.m[14] = (2.0f * zfar * znear) / (znear - zfar);
    return r;
}

Mat4 matLookAt(V3 eye, V3 target, V3 up) {
    const V3 f = normalize(target - eye);
    const V3 s = normalize(cross(f, up));
    const V3 u = cross(s, f);

    Mat4 r;
    r.m[0] = s.x;  r.m[1] = u.x;  r.m[2] = -f.x;  r.m[3] = 0.0f;
    r.m[4] = s.y;  r.m[5] = u.y;  r.m[6] = -f.y;  r.m[7] = 0.0f;
    r.m[8] = s.z;  r.m[9] = u.z;  r.m[10] = -f.z; r.m[11] = 0.0f;
    r.m[12] = -dot(s, eye);
    r.m[13] = -dot(u, eye);
    r.m[14] = dot(f, eye);
    r.m[15] = 1.0f;
    return r;
}

Mat4 matRotX(float rad) {
    Mat4 r;
    const float c = std::cos(rad), s = std::sin(rad);
    r.m[0] = 1; r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
    return r;
}

Mat4 matRotY(float rad) {
    Mat4 r;
    const float c = std::cos(rad), s = std::sin(rad);
    r.m[0] = c; r.m[2] = -s; r.m[5] = 1; r.m[8] = s; r.m[10] = c;
    return r;
}

Mat4 matScale(float s) {
    Mat4 r;
    r.m[0] = s;
    r.m[5] = s;
    r.m[10] = s;
    return r;
}

// ---------------------------------------------------------------------------
//  撤销 / 重做（整份笔迹快照）
// ---------------------------------------------------------------------------
void docPushUndo(Doc& doc) {
    doc.undo.push_back(doc.strokes);
    if (doc.undo.size() > kUndoCap) {
        doc.undo.erase(doc.undo.begin());
    }
    doc.redo.clear();
}

bool docCanUndo(const Doc& doc) { return !doc.undo.empty(); }
bool docCanRedo(const Doc& doc) { return !doc.redo.empty(); }

void docUndo(Doc& doc) {
    if (doc.undo.empty()) {
        return;
    }
    doc.redo.push_back(doc.strokes);
    doc.strokes = doc.undo.back();
    doc.undo.pop_back();
}

void docRedo(Doc& doc) {
    if (doc.redo.empty()) {
        return;
    }
    doc.undo.push_back(doc.strokes);
    doc.strokes = doc.redo.back();
    doc.redo.pop_back();
}

// ---------------------------------------------------------------------------
//  存盘 / 读盘
// ---------------------------------------------------------------------------
bool docSave(const Doc& doc, const std::string& path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || f == nullptr) {
        return false;
    }

    std::fprintf(f, "3DNOTE 1\n");
    std::fprintf(f, "TITLE %s\n", escapeField(doc.title).c_str());
    std::fprintf(f, "TEXT %s\n", escapeField(doc.text).c_str());
    for (const Stroke& s : doc.strokes) {
        std::fprintf(f, "STROKE %.2f %08X %d %d", s.width, static_cast<unsigned>(s.color),
                     static_cast<int>(s.pts.size()), s.erase ? 1 : 0);
        for (const V2& p : s.pts) {
            std::fprintf(f, " %.2f %.2f", p.x, p.y);
        }
        std::fprintf(f, "\n");
    }
    std::fprintf(f, "END\n");

    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    return ok;
}

bool docLoad(Doc& doc, const std::string& path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || f == nullptr) {
        return false;
    }

    Doc         out;
    std::string line;
    bool        sawHeader = false;
    bool        sawEnd    = false;
    char        buf[65536];

    while (std::fgets(buf, sizeof(buf), f) != nullptr) {
        line.assign(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
        }

        if (!sawHeader) {
            if (line.rfind("3DNOTE", 0) == 0) {
                sawHeader = true;
            }
            continue;
        }
        if (line.rfind("TITLE ", 0) == 0) {
            out.title = unescapeField(line.substr(6));
        } else if (line.rfind("TEXT ", 0) == 0) {
            out.text = unescapeField(line.substr(5));
        } else if (line.rfind("STROKE ", 0) == 0) {
            Stroke      s;
            unsigned    color  = 0;
            int         count  = 0;
            int         erase  = 0;
            int         offset = 0;
            if (std::sscanf(line.c_str(), "STROKE %f %x %d %d%n", &s.width, &color, &count, &erase,
                            &offset) >= 4) {
                s.color = static_cast<ImU32>(color);
                s.erase = (erase != 0);
                s.pts.reserve(static_cast<size_t>(count > 0 ? count : 0));
                const char* p = line.c_str() + offset;
                for (int i = 0; i < count; ++i) {
                    float x = 0.0f, y = 0.0f;
                    int   used = 0;
                    if (std::sscanf(p, " %f %f%n", &x, &y, &used) < 2) {
                        break;
                    }
                    p += used;
                    s.pts.push_back({ x, y });
                }
                if (!s.pts.empty()) {
                    out.strokes.push_back(std::move(s));
                }
            }
        } else if (line == "END") {
            sawEnd = true;
            break;
        }
    }
    std::fclose(f);

    if (!sawHeader || !sawEnd) {
        return false;
    }
    if (out.title.empty()) {
        out.title = "未命名笔记";
    }
    doc = std::move(out);
    return true;
}

// ---------------------------------------------------------------------------
//  内置示例（第一次打开时看到的东西）
// ---------------------------------------------------------------------------
void docDemo(Doc& doc) {
    doc = Doc{};
    doc.title = "把模型放进笔记里";
    doc.text  =
            "这件纸里嵌着一个 3D 模型：在框里拖动就是转它，滚轮缩放，双击复位。\n"
            "标题、正文、手写都在同一张纸上，写不下就一直往下长 —— 滚轮往下就是。";

    // 示例笔迹不在这里写死 y —— 纸的布局要等第一帧才知道，交给 uiDraw 补（demoStroke）。
}

// ---------------------------------------------------------------------------
//  顶部小提示
// ---------------------------------------------------------------------------
void appToast(App& a, const char* fmt, ...) {
    char    buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    a.toast      = buf;
    a.toastTimer = 2.6f;
}

}  // namespace notes
