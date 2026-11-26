// ============================================================================
//  3D 笔记 —— 模型来源
//
//  两个来源：
//      * 内置的环形结（(2,3) torus knot）：不用带任何素材，双击就能看
//      * .glb / .gltf：用 cgltf 解析（只取位置 / 法线 / 第一套三角面 + 底色，
//        不做骨骼和贴图 —— 这是个笔记原型的"内嵌模型"，不是模型查看器）
// ============================================================================
#include "notes_app.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4267 4456 4457 4458 4100 4127 4996 4459)
#endif
#define CGLTF_IMPLEMENTATION
#include "../../third_party/filament-extra-include/cgltf/cgltf.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace notes {
namespace {

// 让 (2,3) 纽结的管子不"拧"：沿曲线平行移动参考法线，最后把一圈下来积累的
// 扭转角平均摊回每一圈，首尾就对上了（不然接缝处会有一条亮线）。
void buildKnotGeometry(std::vector<float>& verts, std::vector<uint32_t>& idx) {
    const int   SEG  = 480;
    const int   SIDE = 20;
    const float R    = 0.30f;
    const float kTau = 6.283185307179586f;

    std::vector<V3> P(static_cast<size_t>(SEG));
    for (int i = 0; i < SEG; ++i) {
        const float t = kTau * static_cast<float>(i) / static_cast<float>(SEG);
        const float r = 2.0f + std::cos(3.0f * t);
        P[static_cast<size_t>(i)] = { r * std::cos(2.0f * t), r * std::sin(2.0f * t),
                                      std::sin(3.0f * t) * 1.35f };
    }

    std::vector<V3> T(static_cast<size_t>(SEG));
    for (int i = 0; i < SEG; ++i) {
        const V3 a = P[static_cast<size_t>((i + SEG - 1) % SEG)];
        const V3 b = P[static_cast<size_t>((i + 1) % SEG)];
        T[static_cast<size_t>(i)] = normalize(b - a);
    }

    // 平行移动
    std::vector<V3> Nf(static_cast<size_t>(SEG));
    Nf[0] = normalize(cross(T[0], V3{ 0.0f, 0.0f, 1.0f }));
    if (dot(Nf[0], Nf[0]) < 1.0e-4f) {
        Nf[0] = normalize(cross(T[0], V3{ 1.0f, 0.0f, 0.0f }));
    }
    for (int i = 1; i < SEG; ++i) {
        const V3 n = Nf[static_cast<size_t>(i - 1)] -
                     T[static_cast<size_t>(i)] * dot(Nf[static_cast<size_t>(i - 1)],
                                                     T[static_cast<size_t>(i)]);
        Nf[static_cast<size_t>(i)] = normalize(n);
    }

    // 闭合修正：最后一段和第一段之间的夹角
    const float twist = std::atan2(dot(cross(Nf[0], Nf[static_cast<size_t>(SEG - 1)]), T[0]),
                                   dot(Nf[0], Nf[static_cast<size_t>(SEG - 1)]));

    auto rotateAround = [](V3 v, V3 axis, float a) {
        const float c = std::cos(a), s = std::sin(a);
        return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
    };

    verts.reserve(static_cast<size_t>(SEG + 1) * static_cast<size_t>(SIDE) * 6u);
    for (int i = 0; i <= SEG; ++i) {
        const int   ii   = i % SEG;
        const V3    Tt   = T[static_cast<size_t>(ii)];
        const float fix  = -twist * static_cast<float>(i) / static_cast<float>(SEG);
        const V3    N    = normalize(rotateAround(Nf[static_cast<size_t>(ii)], Tt, fix));
        const V3    B    = normalize(cross(Tt, N));
        const V3    pos0 = P[static_cast<size_t>(ii)];

        for (int j = 0; j < SIDE; ++j) {
            const float a  = kTau * static_cast<float>(j) / static_cast<float>(SIDE);
            const V3    d  = N * std::cos(a) + B * std::sin(a);
            const V3    p  = pos0 + d * R;
            verts.push_back(p.x);
            verts.push_back(p.y);
            verts.push_back(p.z);
            verts.push_back(d.x);
            verts.push_back(d.y);
            verts.push_back(d.z);
        }
    }

    idx.reserve(static_cast<size_t>(SEG) * static_cast<size_t>(SIDE) * 6u);
    for (int i = 0; i < SEG; ++i) {
        for (int j = 0; j < SIDE; ++j) {
            const uint32_t a = static_cast<uint32_t>(i * SIDE + j);
            const uint32_t b = static_cast<uint32_t>((i + 1) * SIDE + j);
            const uint32_t c = static_cast<uint32_t>((i + 1) * SIDE + (j + 1) % SIDE);
            const uint32_t d = static_cast<uint32_t>(i * SIDE + (j + 1) % SIDE);
            idx.push_back(a);
            idx.push_back(b);
            idx.push_back(c);
            idx.push_back(a);
            idx.push_back(c);
            idx.push_back(d);
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
//  内置模型
// ---------------------------------------------------------------------------
void modelBuildKnot(Renderer& r) {
    std::vector<float>    verts;
    std::vector<uint32_t> idx;
    buildKnotGeometry(verts, idx);

    r.base = { 0.86f, 0.84f, 0.80f };
    rendererSetMesh(r, verts.data(), static_cast<int>(verts.size() / 6), idx.data(),
                    static_cast<int>(idx.size()));
    std::printf("[notes] 内置模型：环形结（%d 顶点 / %d 三角形）\n",
                static_cast<int>(verts.size() / 6), static_cast<int>(idx.size() / 3));
}

// ---------------------------------------------------------------------------
//  glb / gltf
// ---------------------------------------------------------------------------
bool modelLoadGlb(Renderer& r, const char* path, std::string& err) {
    cgltf_options opt{};
    cgltf_data*   data = nullptr;

    cgltf_result res = cgltf_parse_file(&opt, path, &data);
    if (res != cgltf_result_success || data == nullptr) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "打不开文件（cgltf 错误码 %d）", static_cast<int>(res));
        err = buf;
        return false;
    }
    res = cgltf_load_buffers(&opt, data, path);
    if (res != cgltf_result_success) {
        cgltf_free(data);
        err = "读取二进制数据失败";
        return false;
    }

    std::vector<float>    verts;
    std::vector<uint32_t> idx;
    V3                    base{ 0.80f, 0.80f, 0.84f };
    bool                  haveColor = false;

    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node* node = &data->nodes[ni];
        if (node->mesh == nullptr) {
            continue;
        }
        cgltf_float     world[16];
        cgltf_node_transform_world(node, world);

        for (cgltf_size pi = 0; pi < node->mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node->mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles || prim.attributes_count == 0) {
                continue;
            }

            const cgltf_accessor* aPos = nullptr;
            const cgltf_accessor* aNrm = nullptr;
            for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                const cgltf_attribute& at = prim.attributes[ai];
                if (at.type == cgltf_attribute_type_position) {
                    aPos = at.data;
                } else if (at.type == cgltf_attribute_type_normal) {
                    aNrm = at.data;
                }
            }
            if (aPos == nullptr) {
                continue;
            }

            const uint32_t first = static_cast<uint32_t>(verts.size() / 6);
            for (cgltf_size v = 0; v < aPos->count; ++v) {
                float p[3] = { 0, 0, 0 };
                float n[3] = { 0, 0, 0 };
                cgltf_accessor_read_float(aPos, v, p, 3);
                if (aNrm != nullptr) {
                    cgltf_accessor_read_float(aNrm, v, n, 3);
                }

                // 位置：乘节点世界矩阵（列主序）
                const float px = world[0] * p[0] + world[4] * p[1] + world[8] * p[2] + world[12];
                const float py = world[1] * p[0] + world[5] * p[1] + world[9] * p[2] + world[13];
                const float pz = world[2] * p[0] + world[6] * p[1] + world[10] * p[2] + world[14];

                // 法线：3x3 部分，再归一化（模型基本是等比缩放）
                const float nx = world[0] * n[0] + world[4] * n[1] + world[8] * n[2];
                const float ny = world[1] * n[0] + world[5] * n[1] + world[9] * n[2];
                const float nz = world[2] * n[0] + world[6] * n[1] + world[10] * n[2];

                verts.push_back(px);
                verts.push_back(py);
                verts.push_back(pz);
                verts.push_back(nx);
                verts.push_back(ny);
                verts.push_back(nz);
            }

            if (prim.indices != nullptr) {
                for (cgltf_size k = 0; k < prim.indices->count; ++k) {
                    idx.push_back(first + static_cast<uint32_t>(cgltf_accessor_read_index(
                                                  prim.indices, k)));
                }
            } else {
                for (cgltf_size k = 0; k < aPos->count; ++k) {
                    idx.push_back(first + static_cast<uint32_t>(k));
                }
            }

            if (!haveColor && prim.material != nullptr &&
                prim.material->has_pbr_metallic_roughness) {
                const cgltf_float* c = prim.material->pbr_metallic_roughness.base_color_factor;
                base = { c[0], c[1], c[2] };
                // 太暗的材质在深色背景上看不见，提一点
                const float lum = 0.30f * base.x + 0.55f * base.y + 0.15f * base.z;
                if (lum < 0.25f) {
                    const float k = 0.25f / (lum + 1.0e-4f);
                    base = { base.x * k * 0.5f + 0.35f, base.y * k * 0.5f + 0.35f,
                             base.z * k * 0.5f + 0.35f };
                }
                haveColor = true;
            }
        }
    }

    // 没有法线就按面法线补一遍
    bool needNormals = false;
    for (size_t i = 0; i < verts.size(); i += 6) {
        if (verts[i + 3] == 0.0f && verts[i + 4] == 0.0f && verts[i + 5] == 0.0f) {
            needNormals = true;
            break;
        }
    }
    if (needNormals) {
        for (size_t i = 0; i < verts.size(); i += 6) {
            verts[i + 3] = verts[i + 4] = verts[i + 5] = 0.0f;
        }
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            const size_t ia = static_cast<size_t>(idx[t]);
            const size_t ib = static_cast<size_t>(idx[t + 1]);
            const size_t ic = static_cast<size_t>(idx[t + 2]);
            const V3     pa{ verts[ia * 6], verts[ia * 6 + 1], verts[ia * 6 + 2] };
            const V3     pb{ verts[ib * 6], verts[ib * 6 + 1], verts[ib * 6 + 2] };
            const V3     pc{ verts[ic * 6], verts[ic * 6 + 1], verts[ic * 6 + 2] };
            const V3     n = cross(pb - pa, pc - pa);
            for (size_t k : { ia, ib, ic }) {
                verts[k * 6 + 3] += n.x;
                verts[k * 6 + 4] += n.y;
                verts[k * 6 + 5] += n.z;
            }
        }
        for (size_t i = 0; i < verts.size(); i += 6) {
            const V3 n = normalize({ verts[i + 3], verts[i + 4], verts[i + 5] });
            verts[i + 3] = n.x;
            verts[i + 4] = n.y;
            verts[i + 5] = n.z;
        }
    }

    cgltf_free(data);

    if (idx.empty() || idx.size() < 3) {
        err = "模型里没有三角形";
        return false;
    }

    r.base = base;
    rendererSetMesh(r, verts.data(), static_cast<int>(verts.size() / 6), idx.data(),
                    static_cast<int>(idx.size()));
    std::printf("[notes] 已载入 %s（%d 顶点 / %d 三角形）\n", path,
                static_cast<int>(verts.size() / 6), static_cast<int>(idx.size() / 3));
    return true;
}

}  // namespace notes
