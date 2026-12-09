// ---------------------------------------------------------------------------
// Noise - a small gallery of procedural noise functions
//
//   Everything is drawn by shaders/noise.glsl (fullscreen triangle).
//   The ImGui panel switches the noise type and its parameters, and the
//   shader file is reloaded automatically when it is saved from an editor.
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
static const int SCR_WIDTH  = 1100;
static const int SCR_HEIGHT = 700;

static const char* SHADER_PATH = "shaders/noise.glsl";
static const size_t SOURCE_SIZE = 64 * 1024;

static const char* VERTEX_SHADER =
    "#version 430\n"
    "void main()\n"
    "{\n"
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char* MODE_NAMES[] =
{
    "Value noise",
    "Gradient noise (Perlin)",
    "fBm - gradient",
    "fBm - value",
    "Voronoi (cellular)",
    "Domain warp"
};
static const int MODE_COUNT = 6;

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static GLuint gProgram = 0;
static GLuint gVao = 0;

static GLint gLocResolution = -1;
static GLint gLocTime = -1;
static GLint gLocScale = -1;
static GLint gLocOctaves = -1;
static GLint gLocMode = -1;
static GLint gLocColor = -1;

static float gFbWidth  = (float)SCR_WIDTH;
static float gFbHeight = (float)SCR_HEIGHT;

static char        gSource[SOURCE_SIZE];
static std::string gError;

static int   gMode    = 5;        // start with the prettiest one
static float gScale   = 8.0f;
static int   gOctaves = 5;
static float gSpeed   = 0.6f;
static bool  gPlaying = true;
static bool  gColorize = true;
static float gTime    = 0.0f;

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

// ---------------------------------------------------------------------------
// shader loading
// ---------------------------------------------------------------------------
static GLuint compileProgram(const char* fragmentSrc, std::string& error)
{
    GLuint fragment = glCreateShader(GL_FRAGMENT_SHADER);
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
        error = log;
        return 0;
    }

    GLuint vertex = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(vertex, 1, &VERTEX_SHADER, NULL);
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

// On failure the previous program keeps running.
static void reloadShader()
{
    std::ifstream file(SHADER_PATH, std::ios::binary);
    if (!file.is_open())
    {
        gError = std::string("cannot open ") + SHADER_PATH;
        return;
    }

    std::stringstream ss;
    ss << file.rdbuf();
    std::string source = ss.str();

    gFileStamp = fileStamp(SHADER_PATH);

    // keep a copy for the source viewer
    if (source.size() >= SOURCE_SIZE)
        source.resize(SOURCE_SIZE - 1);
    strcpy(gSource, source.c_str());

    std::string error;
    GLuint program = compileProgram(source.c_str(), error);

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
    gLocScale      = glGetUniformLocation(gProgram, "u_scale");
    gLocOctaves    = glGetUniformLocation(gProgram, "u_octaves");
    gLocMode       = glGetUniformLocation(gProgram, "u_mode");
    gLocColor      = glGetUniformLocation(gProgram, "u_color");

    gError.clear();
}

// ---------------------------------------------------------------------------
// rendering
// ---------------------------------------------------------------------------
static void render()
{
    glViewport(0, 0, (int)gFbWidth, (int)gFbHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (gProgram == 0)
        return;

    glUseProgram(gProgram);

    glUniform2f(gLocResolution, gFbWidth, gFbHeight);
    glUniform1f(gLocTime,  gTime);
    glUniform1f(gLocScale, gScale);
    glUniform1i(gLocOctaves, gOctaves);
    glUniform1i(gLocMode,  gMode);
    glUniform1i(gLocColor, gColorize ? 1 : 0);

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

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 380.0f, 0.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380.0f, io.DisplaySize.y), ImGuiCond_FirstUseEver);
    ImGui::Begin("Noise gallery", NULL, ImGuiWindowFlags_NoCollapse);

    ImGui::PushItemWidth(-90.0f);
    ImGui::Combo("type", &gMode, MODE_NAMES, MODE_COUNT);
    ImGui::SliderFloat("scale", &gScale, 1.0f, 30.0f, "%.1f");
    ImGui::SliderInt("octaves", &gOctaves, 1, 8);
    ImGui::SliderFloat("speed", &gSpeed, 0.0f, 3.0f, "%.2f");
    ImGui::PopItemWidth();

    if (ImGui::Button(gPlaying ? "Pause" : "Play"))
        gPlaying = !gPlaying;
    ImGui::SameLine();
    if (ImGui::Button("Reset time"))
        gTime = 0.0f;
    ImGui::SameLine();
    if (ImGui::Button("Reload shader"))
        reloadShader();

    ImGui::Checkbox("colorize", &gColorize);

    ImGui::Text("resolution %.0f x %.0f", gFbWidth, gFbHeight);
    ImGui::Text("time %.2f   FPS %.0f", gTime, io.Framerate);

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

    if (ImGui::CollapsingHeader("Shader source (shaders/noise.glsl)"))
    {
        ImGui::InputTextMultiline("##source", gSource, SOURCE_SIZE,
                                  ImVec2(-1.0f, 260.0f),
                                  ImGuiInputTextFlags_ReadOnly);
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
                                          "Noise gallery", NULL, NULL);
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
    ImGui::GetIO().IniFilename = NULL;
    ImGui::StyleColorsDark();
    ImGui_ImplGlfwGL3_Init(window, true);

    glGenVertexArrays(1, &gVao);

    reloadShader();

    while (!glfwWindowShouldClose(window))
    {
        glfwPollEvents();

        ImGui_ImplGlfwGL3_NewFrame();

        ImGuiIO& io = ImGui::GetIO();

        if (gPlaying)
            gTime += io.DeltaTime * gSpeed;

        // reload when the file is saved by an external editor
        long long stamp = fileStamp(SHADER_PATH);
        if (stamp != gFileStamp)
            reloadShader();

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
