// ============================================================================
//  3D 笔记 —— OpenGL 层
//
//  只干三件事：
//      1. 用 wglGetProcAddress 把 2.0+ 的函数找出来（opengl32.dll 只导出 1.1）
//      2. 一个带两盏灯 + 边缘光的模型 shader，一个渐变背景 shader
//      3. 把模型画进一张 FBO 纹理 —— 这张纹理就是纸上的"内嵌 3D 视口"
// ============================================================================
#include "notes_app.h"

#include <windows.h>
#include <GL/gl.h>

#include <cmath>
#include <cstdio>
#include <cstring>

// --- 1.1 头里没有的常量 ------------------------------------------------------
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_INFO_LOG_LENGTH
#define GL_INFO_LOG_LENGTH 0x8B84
#endif
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

typedef char      GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

namespace notes {
namespace {

// --- 需要 wglGetProcAddress 的函数 ------------------------------------------
#define FL_GL_FN(ret, name, ...)                    \
    typedef ret(APIENTRY* PFN_##name)(__VA_ARGS__); \
    PFN_##name name = nullptr;

FL_GL_FN(void, glGenBuffers, GLsizei, GLuint*)
FL_GL_FN(void, glBindBuffer, GLenum, GLuint)
FL_GL_FN(void, glBufferData, GLenum, GLsizeiptr, const void*, GLenum)
FL_GL_FN(void, glDeleteBuffers, GLsizei, const GLuint*)
FL_GL_FN(void, glGenVertexArrays, GLsizei, GLuint*)
FL_GL_FN(void, glBindVertexArray, GLuint)
FL_GL_FN(void, glDeleteVertexArrays, GLsizei, const GLuint*)
FL_GL_FN(void, glVertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)
FL_GL_FN(void, glEnableVertexAttribArray, GLuint)
FL_GL_FN(GLuint, glCreateShader, GLenum)
FL_GL_FN(void, glShaderSource, GLuint, GLsizei, const GLchar* const*, const GLint*)
FL_GL_FN(void, glCompileShader, GLuint)
FL_GL_FN(void, glGetShaderiv, GLuint, GLenum, GLint*)
FL_GL_FN(void, glGetShaderInfoLog, GLuint, GLsizei, GLsizei*, GLchar*)
FL_GL_FN(GLuint, glCreateProgram, void)
FL_GL_FN(void, glAttachShader, GLuint, GLuint)
FL_GL_FN(void, glLinkProgram, GLuint)
FL_GL_FN(void, glGetProgramiv, GLuint, GLenum, GLint*)
FL_GL_FN(void, glGetProgramInfoLog, GLuint, GLsizei, GLsizei*, GLchar*)
FL_GL_FN(void, glDeleteShader, GLuint)
FL_GL_FN(void, glDeleteProgram, GLuint)
FL_GL_FN(void, glUseProgram, GLuint)
FL_GL_FN(GLint, glGetUniformLocation, GLuint, const GLchar*)
FL_GL_FN(void, glUniform1i, GLint, GLint)
FL_GL_FN(void, glUniform3f, GLint, GLfloat, GLfloat, GLfloat)
FL_GL_FN(void, glUniformMatrix4fv, GLint, GLsizei, GLboolean, const GLfloat*)
FL_GL_FN(void, glGenFramebuffers, GLsizei, GLuint*)
FL_GL_FN(void, glBindFramebuffer, GLenum, GLuint)
FL_GL_FN(void, glFramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)
FL_GL_FN(GLenum, glCheckFramebufferStatus, GLenum)
FL_GL_FN(void, glDeleteFramebuffers, GLsizei, const GLuint*)
FL_GL_FN(void, glGenRenderbuffers, GLsizei, GLuint*)
FL_GL_FN(void, glBindRenderbuffer, GLenum, GLuint)
FL_GL_FN(void, glRenderbufferStorage, GLenum, GLenum, GLsizei, GLsizei)
FL_GL_FN(void, glFramebufferRenderbuffer, GLenum, GLenum, GLenum, GLuint)
FL_GL_FN(void, glDeleteRenderbuffers, GLsizei, const GLuint*)

#undef FL_GL_FN

bool loadGL() {
    HMODULE gl = LoadLibraryA("opengl32.dll");
    if (gl == nullptr) {
        return false;
    }
    const char* missing[64] = {};
    int         missCount  = 0;

    auto get = [&](const char* name) -> void* {
        void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
        if (p == nullptr) {
            p = reinterpret_cast<void*>(GetProcAddress(gl, name));
        }
        if (p == nullptr && missCount < 64) {
            missing[missCount++] = name;
        }
        return p;
    };

#define LOAD(name) name = reinterpret_cast<decltype(name)>(get(#name));
    LOAD(glGenBuffers)
    LOAD(glBindBuffer)
    LOAD(glBufferData)
    LOAD(glDeleteBuffers)
    LOAD(glGenVertexArrays)
    LOAD(glBindVertexArray)
    LOAD(glDeleteVertexArrays)
    LOAD(glVertexAttribPointer)
    LOAD(glEnableVertexAttribArray)
    LOAD(glCreateShader)
    LOAD(glShaderSource)
    LOAD(glCompileShader)
    LOAD(glGetShaderiv)
    LOAD(glGetShaderInfoLog)
    LOAD(glCreateProgram)
    LOAD(glAttachShader)
    LOAD(glLinkProgram)
    LOAD(glGetProgramiv)
    LOAD(glGetProgramInfoLog)
    LOAD(glDeleteShader)
    LOAD(glDeleteProgram)
    LOAD(glUseProgram)
    LOAD(glGetUniformLocation)
    LOAD(glUniform1i)
    LOAD(glUniform3f)
    LOAD(glUniformMatrix4fv)
    LOAD(glGenFramebuffers)
    LOAD(glBindFramebuffer)
    LOAD(glFramebufferTexture2D)
    LOAD(glCheckFramebufferStatus)
    LOAD(glDeleteFramebuffers)
    LOAD(glGenRenderbuffers)
    LOAD(glBindRenderbuffer)
    LOAD(glRenderbufferStorage)
    LOAD(glFramebufferRenderbuffer)
    LOAD(glDeleteRenderbuffers)
#undef LOAD

    if (missCount > 0) {
        std::fprintf(stderr, "[notes] 缺少 %d 个 GL 函数：", missCount);
        for (int i = 0; i < missCount; ++i) {
            std::fprintf(stderr, " %s", missing[i]);
        }
        std::fprintf(stderr, "\n");
        return false;
    }
    return true;
}

// --- shader -----------------------------------------------------------------
unsigned compile(GLenum type, const char* src, const char* tag) {
    const unsigned s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (ok == 0) {
        char log[2048] = {};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "[notes] %s 编译失败：\n%s\n", tag, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

unsigned link(unsigned vs, unsigned fs, const char* tag) {
    const unsigned p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (ok == 0) {
        char log[2048] = {};
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        std::fprintf(stderr, "[notes] %s 链接失败：\n%s\n", tag, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

const char* kModelVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
uniform mat4 uMVP;
uniform mat4 uModel;
out vec3 vN;
out vec3 vW;
void main() {
    vec4 w = uModel * vec4(aPos, 1.0);
    vW = w.xyz;
    vN = mat3(uModel) * aNrm;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kModelFS = R"(#version 330 core
in vec3 vN;
in vec3 vW;
uniform vec3 uBase;
uniform vec3 uCam;
out vec4 o;
void main() {
    vec3 N = normalize(vN);
    vec3 V = normalize(uCam - vW);
    vec3 L1 = normalize(vec3(0.45, 0.80, 0.55));
    vec3 L2 = normalize(vec3(-0.65, 0.20, -0.50));
    float d1 = max(dot(N, L1), 0.0);
    float d2 = max(dot(N, L2), 0.0);
    float s1 = pow(max(dot(N, normalize(L1 + V)), 0.0), 46.0);
    float s2 = pow(max(dot(N, normalize(L2 + V)), 0.0), 14.0);
    float rim = pow(1.0 - max(dot(N, V), 0.0), 3.0);
    vec3 c = uBase * (0.26 + 0.92 * d1 + 0.28 * d2);
    c += vec3(1.00) * 0.55 * s1;
    c += vec3(0.55, 0.72, 1.00) * 0.28 * s2;
    c += vec3(0.40, 0.60, 1.00) * rim * 0.48;
    o = vec4(c, 1.0);
}
)";

const char* kBgVS = R"(#version 330 core
out vec2 vUV;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    vUV = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

const char* kBgFS = R"(#version 330 core
in vec2 vUV;
uniform vec3 uTop;
uniform vec3 uBot;
out vec4 o;
void main() {
    vec3 c = mix(uBot, uTop, clamp(vUV.y * 1.06, 0.0, 1.0));
    vec2 d = vUV - vec2(0.5, 0.54);
    c += vec3(0.30, 0.42, 0.70) * exp(-dot(d, d) * 10.0) * 0.30;
    o = vec4(c, 1.0);
}
)";

}  // namespace

// ---------------------------------------------------------------------------
//  初始化 / 关闭
// ---------------------------------------------------------------------------
bool rendererInit(Renderer& r) {
    if (!loadGL()) {
        return false;
    }
    const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    std::printf("[notes] GL = %s\n", ver != nullptr ? ver : "?");

    const unsigned vs = compile(GL_VERTEX_SHADER, kModelVS, "model.vs");
    const unsigned fs = compile(GL_FRAGMENT_SHADER, kModelFS, "model.fs");
    if (vs == 0 || fs == 0) {
        return false;
    }
    r.prog = link(vs, fs, "model");
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (r.prog == 0) {
        return false;
    }
    r.uMVP   = glGetUniformLocation(r.prog, "uMVP");
    r.uModel = glGetUniformLocation(r.prog, "uModel");
    r.uBase  = glGetUniformLocation(r.prog, "uBase");
    r.uCam   = glGetUniformLocation(r.prog, "uCam");

    const unsigned bvs = compile(GL_VERTEX_SHADER, kBgVS, "bg.vs");
    const unsigned bfs = compile(GL_FRAGMENT_SHADER, kBgFS, "bg.fs");
    if (bvs != 0 && bfs != 0) {
        r.bgProg = link(bvs, bfs, "bg");
        glDeleteShader(bvs);
        glDeleteShader(bfs);
        if (r.bgProg != 0) {
            r.uBgTop = glGetUniformLocation(r.bgProg, "uTop");
            r.uBgBot = glGetUniformLocation(r.bgProg, "uBot");
        }
    }

    // 背景只要一个空 VAO（顶点在 shader 里按 gl_VertexID 生成）
    glGenVertexArrays(1, &r.emptyVao);

    // 模型 VAO：位置 + 法线交错
    glGenVertexArrays(1, &r.vao);
    glGenBuffers(1, &r.vbo);
    glGenBuffers(1, &r.ibo);
    glBindVertexArray(r.vao);
    glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r.ibo);
    auto attrib = [&](GLuint loc, GLint count, GLsizei stride, size_t offset) {
        glVertexAttribPointer(loc, count, GL_FLOAT, GL_FALSE, stride, (const void*) offset);
        glEnableVertexAttribArray(loc);
    };
    attrib(0, 3, 6 * sizeof(float), 0);
    attrib(1, 3, 6 * sizeof(float), 3 * sizeof(float));
    glBindVertexArray(0);

    r.ok = true;
    return true;
}

void rendererShutdown(Renderer& r) {
    if (r.vao != 0) glDeleteVertexArrays(1, &r.vao);
    if (r.vbo != 0) glDeleteBuffers(1, &r.vbo);
    if (r.ibo != 0) glDeleteBuffers(1, &r.ibo);
    if (r.emptyVao != 0) glDeleteVertexArrays(1, &r.emptyVao);
    if (r.fbo != 0) glDeleteFramebuffers(1, &r.fbo);
    if (r.colorTex != 0) glDeleteTextures(1, &r.colorTex);
    if (r.depthRb != 0) glDeleteRenderbuffers(1, &r.depthRb);
    if (r.prog != 0) glDeleteProgram(r.prog);
    if (r.bgProg != 0) glDeleteProgram(r.bgProg);
    r = Renderer{};
}

// ---------------------------------------------------------------------------
//  上传网格（顺便把模型缩放到"单位球半径 1"，相机参数就不用跟着模型变）
// ---------------------------------------------------------------------------
void rendererSetMesh(Renderer& r, const float* verts, int vertexCount, const uint32_t* indices,
                     int indexCount) {
    if (!r.ok || vertexCount <= 0 || indexCount <= 0) {
        return;
    }

    float cx = 0.0f, cy = 0.0f, cz = 0.0f;
    for (int i = 0; i < vertexCount; ++i) {
        cx += verts[i * 6 + 0];
        cy += verts[i * 6 + 1];
        cz += verts[i * 6 + 2];
    }
    cx /= static_cast<float>(vertexCount);
    cy /= static_cast<float>(vertexCount);
    cz /= static_cast<float>(vertexCount);

    // 按"最大半边长"归一化：长条形的模型（比如狐狸）也能撑满视口，
    // 而不是被包围球半径缩成一小坨。
    float ex = 0.0f, ey = 0.0f, ez = 0.0f;
    for (int i = 0; i < vertexCount; ++i) {
        const float dx = std::fabs(verts[i * 6 + 0] - cx);
        const float dy = std::fabs(verts[i * 6 + 1] - cy);
        const float dz = std::fabs(verts[i * 6 + 2] - cz);
        if (dx > ex) ex = dx;
        if (dy > ey) ey = dy;
        if (dz > ez) ez = dz;
    }
    const float half = std::max(ex, std::max(ey, ez));
    const float k    = half > 1.0e-6f ? 1.0f / half : 1.0f;

    std::vector<float> out(static_cast<size_t>(vertexCount) * 6u);
    for (int i = 0; i < vertexCount; ++i) {
        out[static_cast<size_t>(i) * 6u + 0] = (verts[i * 6 + 0] - cx) * k;
        out[static_cast<size_t>(i) * 6u + 1] = (verts[i * 6 + 1] - cy) * k;
        out[static_cast<size_t>(i) * 6u + 2] = (verts[i * 6 + 2] - cz) * k;
        out[static_cast<size_t>(i) * 6u + 3] = verts[i * 6 + 3];
        out[static_cast<size_t>(i) * 6u + 4] = verts[i * 6 + 4];
        out[static_cast<size_t>(i) * 6u + 5] = verts[i * 6 + 5];
    }

    glBindVertexArray(r.vao);
    glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(out.size() * sizeof(float)), out.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(static_cast<size_t>(indexCount) * sizeof(uint32_t)), indices,
                 GL_STATIC_DRAW);
    glBindVertexArray(0);

    r.indexCount = indexCount;
}

// ---------------------------------------------------------------------------
//  FBO（视口的离屏目标）
// ---------------------------------------------------------------------------
bool rendererEnsureFbo(Renderer& r, int w, int h) {
    if (!r.ok || w <= 0 || h <= 0) {
        return false;
    }
    if (r.fbo != 0 && r.fbW == w && r.fbH == h) {
        return true;
    }

    if (r.fbo == 0) {
        glGenFramebuffers(1, &r.fbo);
    }
    if (r.colorTex == 0) {
        glGenTextures(1, &r.colorTex);
    }
    if (r.depthRb == 0) {
        glGenRenderbuffers(1, &r.depthRb);
    }

    glBindTexture(GL_TEXTURE_2D, r.colorTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindRenderbuffer(GL_RENDERBUFFER, r.depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, r.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.colorTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, r.depthRb);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!ok) {
        std::fprintf(stderr, "[notes] FBO 不完整（%dx%d）\n", w, h);
        return false;
    }
    r.fbW = w;
    r.fbH = h;
    return true;
}

// ---------------------------------------------------------------------------
//  渲染一帧内嵌视口
// ---------------------------------------------------------------------------
void rendererView(Renderer& r, int w, int h, float yaw, float pitch, float zoom) {
    if (!r.ok || !rendererEnsureFbo(r, w, h)) {
        return;
    }
    if (zoom < 0.2f) {
        zoom = 0.2f;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, r.fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // 背景（不写深度）
    if (r.bgProg != 0) {
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glUseProgram(r.bgProg);
        glUniform3f(r.uBgTop, 0.150f, 0.170f, 0.215f);
        glUniform3f(r.uBgBot, 0.022f, 0.026f, 0.034f);
        glBindVertexArray(r.emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthMask(GL_TRUE);
    }

    if (r.indexCount > 0) {
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        const Mat4  proj   = matPerspective(32.0f, aspect, 0.05f, 30.0f);
        const V3    eye{ 0.0f, 0.32f, 4.15f };
        const Mat4  view  = matLookAt(eye, { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
        const Mat4  model = matMul(matMul(matRotX(pitch), matRotY(yaw)), matScale(1.0f / zoom));
        const Mat4  mvp   = matMul(proj, matMul(view, model));

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_CULL_FACE);   // 模型可能有反面，双面渲染更省心
        glUseProgram(r.prog);
        glUniformMatrix4fv(r.uMVP, 1, GL_FALSE, mvp.m);
        glUniformMatrix4fv(r.uModel, 1, GL_FALSE, model.m);
        glUniform3f(r.uBase, r.base.x, r.base.y, r.base.z);
        glUniform3f(r.uCam, eye.x, eye.y, eye.z);
        glBindVertexArray(r.vao);
        glDrawElements(GL_TRIANGLES, r.indexCount, GL_UNSIGNED_INT, nullptr);
    }

    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace notes
