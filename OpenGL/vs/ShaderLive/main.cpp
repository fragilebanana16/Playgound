// ---------------------------------------------------------------------------
// ShaderLive - real-time GLSL fragment shader previewer
//
//   The editor only holds the fragment shader body (The Book of Shaders
//   style).  This file prepends a small header so that gl_FragColor and
//   "#version 430" work, then recompiles whenever the text changes or
//   shader.glsl is saved by another program.
// ---------------------------------------------------------------------------

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS

// before glad, so APIENTRY is already defined
#include <windows.h>

#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw_gl3.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

// ---------------------------------------------------------------------------
// settings
// ---------------------------------------------------------------------------
static const int SCR_WIDTH  = 1280;
static const int SCR_HEIGHT = 720;

static const char* SHADER_FILE    = "shader.glsl";
static const float COMPILE_DELAY  = 0.4f;   // seconds of idle typing
static const int   HEADER_LINES   = 3;

// Added before the text from the editor.
// The "#define" lets Book of Shaders snippets use gl_FragColor directly.
static const char* SHADER_HEADER =
    "#version 430\n"
    "out vec4 fragColor;\n"
    "#define gl_FragColor fragColor\n";

// Fullscreen triangle generated from gl_VertexID (no VBO needed).
static const char* VERTEX_SHADER =
    "#version 430\n"
    "void main()\n"
    "{\n"
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char* DEFAULT_SHADER =
    "uniform vec2  u_resolution;\n"
    "uniform vec2  u_mouse;\n"
    "uniform float u_time;\n"
    "\n"
    "void main()\n"
    "{\n"
    "    vec2 st = gl_FragCoord.xy / u_resolution.xy;\n"
    "    vec3 color = vec3(st.x, st.y, abs(sin(u_time)));\n"
    "    gl_FragColor = vec4(color, 1.0);\n"
    "}\n";

static const size_t CODE_SIZE = 64 * 1024;

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static GLuint gProgram = 0;
static GLuint gVao = 0;
static GLint  gLocResolution = -1;
static GLint  gLocTime = -1;
static GLint  gLocMouse = -1;

static float gFbWidth  = (float)SCR_WIDTH;
static float gFbHeight = (float)SCR_HEIGHT;

static char        gCode[CODE_SIZE];
static std::string gError;

static bool  gPlaying = true;
static float gTime    = 0.0f;
static float gSpeed   = 1.0f;

static bool     gPendingCompile = false;
static double   gPendingSince = 0.0;
static long long gFileStamp = 0;

// ---------------------------------------------------------------------------
// file helpers
// ---------------------------------------------------------------------------
static long long fileStamp(const char* path)
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &info))
        return -1;

    long long high = (long long)info.ftLastWriteTime.dwHighDateTime;
    long long low  = (long long)info.ftLastWriteTime.dwLowDateTime;
    return (high << 32) | low;
}

static bool readFile(const char* path, std::string& text)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
        return false;

    std::stringstream ss;
    ss << file.rdbuf();
    text = ss.str();
    return true;
}

static void saveFile(const char* path, const char* text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (file.is_open())
        file << text;
}

// ---------------------------------------------------------------------------
// shader compilation
// ---------------------------------------------------------------------------
// The compiler reports line numbers of header + body, so shift them back to
// the editor's line numbers.
static std::string remapErrorLines(const std::string& log, int offset)
{
    std::string out;

    for (size_t i = 0; i < log.size(); )
    {
        if (log[i] == '(')
        {
            size_t j = i + 1;
            while (j < log.size() && isdigit((unsigned char)log[j]))
                ++j;

            if (j > i + 1 && j < log.size() && log[j] == ')')
            {
                int line = atoi(log.substr(i + 1, j - i - 1).c_str());
                int mapped = line - offset;
                if (mapped < 1)
                    mapped = 1;

                out += "(";
                out += std::to_string(mapped);
                out += ")";
                i = j + 1;
                continue;
            }
        }

        out += log[i];
        ++i;
    }

    return out;
}

static GLuint compileProgram(const char* body, std::string& error)
{
    std::string source = std::string(SHADER_HEADER) + body;

    GLuint fragment = glCreateShader(GL_FRAGMENT_SHADER);
    const char* fragmentSrc = source.c_str();
    glShaderSource(fragment, 1, &fragmentSrc, NULL);
    glCompileShader(fragment);

    GLint ok = 0;
    glGetShaderiv(fragment, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[8192];
        log[0] = '\0';
        glGetShaderInfoLog(fragment, sizeof(log), NULL, log);
        glDeleteShader(fragment);
        error = remapErrorLines(log, HEADER_LINES);
        return 0;
    }

    GLuint vertex = glCreateShader(GL_VERTEX_SHADER);
    const char* vertexSrc = VERTEX_SHADER;
    glShaderSource(vertex, 1, &vertexSrc, NULL);
    glCompileShader(vertex);

    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);

    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[8192];
        log[0] = '\0';
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        glDeleteProgram(program);
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        error = log;
        return 0;
    }

    glDeleteShader(vertex);
    glDeleteShader(fragment);
    return program;
}

// Compile the current editor text.  On failure the previous program is kept
// so that the preview never goes black.
static void applyShader()
{
    std::string error;
    GLuint program = compileProgram(gCode, error);

    if (program == 0)
    {
        gError = error;
        return;
    }

    if (gProgram != 0)
        glDeleteProgram(gProgram);

    gProgram = program;

    gLocResolution = glGetUniformLocation(gProgram, "u_resolution");
    gLocTime       = glGetUniformLocation(gProgram, "u_time");
    gLocMouse      = glGetUniformLocation(gProgram, "u_mouse");

    gError.clear();
}

// ---------------------------------------------------------------------------
// editor / file sync
// ---------------------------------------------------------------------------
static void loadFromFile()
{
    std::string text;
    if (!readFile(SHADER_FILE, text))
    {
        gError = "shader.glsl not found";
        return;
    }

    if (text.size() >= CODE_SIZE)
        text.resize(CODE_SIZE - 1);

    strcpy(gCode, text.c_str());
    gFileStamp = fileStamp(SHADER_FILE);

    applyShader();
}

static void saveToFile()
{
    saveFile(SHADER_FILE, gCode);
    gFileStamp = fileStamp(SHADER_FILE);
}

// ---------------------------------------------------------------------------
// rendering
// ---------------------------------------------------------------------------
static void render()
{
    glViewport(0, 0, (int)gFbWidth, (int)gFbHeight);
    glClearColor(0.10f, 0.10f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (gProgram == 0)
        return;

    glUseProgram(gProgram);

    if (gLocResolution >= 0)
        glUniform2f(gLocResolution, gFbWidth, gFbHeight);

    if (gLocTime >= 0)
        glUniform1f(gLocTime, gTime);

    if (gLocMouse >= 0)
    {
        // Book of Shaders uses a bottom-left origin
        ImVec2 mouse = ImGui::GetIO().MousePos;
        glUniform2f(gLocMouse, mouse.x, gFbHeight - mouse.y);
    }

    glBindVertexArray(gVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------------------
// ImGui panel
// ---------------------------------------------------------------------------
static void drawUI()
{
    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 620.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(620.0f, io.DisplaySize.y), ImGuiCond_FirstUseEver);
    ImGui::Begin("ShaderLive", NULL, ImGuiWindowFlags_NoCollapse);

    if (ImGui::Button("Apply (Ctrl+Enter)"))
        applyShader();
    ImGui::SameLine();
    if (ImGui::Button("Reload"))
        loadFromFile();
    ImGui::SameLine();
    if (ImGui::Button("Save (Ctrl+S)"))
        saveToFile();
    ImGui::SameLine();
    if (ImGui::Button(gPlaying ? "Pause" : "Play"))
        gPlaying = !gPlaying;
    ImGui::SameLine();
    if (ImGui::Button("Reset time"))
        gTime = 0.0f;

    ImGui::PushItemWidth(-1.0f);
    ImGui::DragFloat("##speed", &gSpeed, 0.01f, 0.0f, 4.0f, "speed %.2f");
    ImGui::PopItemWidth();

    float editorHeight = ImGui::GetContentRegionAvail().y - 100.0f;
    if (editorHeight < 60.0f)
        editorHeight = 60.0f;

    ImGuiInputTextFlags flags = ImGuiInputTextFlags_AllowTabInput;

    if (ImGui::InputTextMultiline("##code", gCode, CODE_SIZE,
                                  ImVec2(-1.0f, editorHeight), flags))
    {
        gPendingCompile = true;
        gPendingSince   = ImGui::GetTime();
    }

    ImGui::Text("resolution %.0f x %.0f   time %.2f   FPS %.0f",
                gFbWidth, gFbHeight, gTime, io.Framerate);

    if (!gError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::TextWrapped("%s", gError.c_str());
        ImGui::PopStyleColor();
    }
    else
    {
        ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.45f, 1.0f), "compiled OK");
    }

    ImGui::End();
}

// ---------------------------------------------------------------------------
// callbacks
// ---------------------------------------------------------------------------
static void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    (void)window;
    glViewport(0, 0, width, height);
    gFbWidth  = (float)width;
    gFbHeight = (float)height;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main()
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(SCR_WIDTH, SCR_HEIGHT,
                                          "ShaderLive - real-time GLSL", NULL, NULL);
    if (window == NULL)
    {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        return -1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        glfwTerminate();
        return -1;
    }

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = NULL;      // do not leave an imgui.ini behind
    ImGui::StyleColorsDark();
    ImGui_ImplGlfwGL3_Init(window, true);

    // one empty VAO is enough: the fullscreen triangle uses gl_VertexID
    glGenVertexArrays(1, &gVao);

    // load shader.glsl, or start from the built-in example
    strcpy(gCode, DEFAULT_SHADER);
    loadFromFile();
    applyShader();

    while (!glfwWindowShouldClose(window))
    {
        glfwPollEvents();

        ImGui_ImplGlfwGL3_NewFrame();

        ImGuiIO& io = ImGui::GetIO();

        if (gPlaying)
            gTime += io.DeltaTime * gSpeed;

        // Ctrl+Enter: compile now
        if (io.KeyCtrl && ImGui::IsKeyPressed(GLFW_KEY_ENTER, false))
        {
            applyShader();
            gPendingCompile = false;
        }

        // Ctrl+S: save back to shader.glsl
        if (io.KeyCtrl && ImGui::IsKeyPressed(GLFW_KEY_S, false))
            saveToFile();

        // auto compile after the user stops typing
        if (gPendingCompile && ImGui::GetTime() - gPendingSince > COMPILE_DELAY)
        {
            applyShader();
            gPendingCompile = false;
        }

        // pick up changes saved by an external editor
        long long stamp = fileStamp(SHADER_FILE);
        if (stamp != gFileStamp)
        {
            gFileStamp = stamp;
            loadFromFile();
        }

        drawUI();
        render();

        ImGui::Render();
        ImGui_ImplGlfwGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    ImGui_ImplGlfwGL3_Shutdown();
    ImGui::DestroyContext();

    glDeleteProgram(gProgram);
    glDeleteVertexArrays(1, &gVao);

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
