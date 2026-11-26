#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <imgui_impl_glfw_gl3.h>

#include <iostream>
#include <vector>
#include <cmath>

// ---------------------------------------------------------------------------
// Shaders
// ---------------------------------------------------------------------------
static const char* vertexShaderSource = R"(
#version 430
layout (location = 0) in vec3 position;
layout (location = 1) in vec2 texCoord;

uniform mat4  mvp;
uniform float uvRepeat;
uniform float uvOffset;

out vec2 vUV;

void main()
{
    gl_Position = mvp * vec4(position, 1.0);
    vUV = texCoord * uvRepeat + vec2(uvOffset, uvOffset);
}
)";

static const char* fragmentShaderSource = R"(
#version 430
in vec2 vUV;
out vec4 color;

uniform sampler2D tex;

void main()
{
    color = texture(tex, vUV);
}
)";

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static GLuint shaderProgram = 0;
static GLuint VAO = 0, VBO = 0;
static GLuint textureID = 0;
static GLint  mvpLoc = -1, repeatLoc = -1, offsetLoc = -1, texLoc = -1;

static int   gWidth = 960, gHeight = 640;
static float gAspect = 960.0f / 640.0f;

// parameters driven from ImGui
static float gRepeat    = 40.0f;   // how many times the texture repeats on the floor
static float gCamHeight = 2.5f;    // lower camera -> shallower angle -> stronger aliasing
static bool  gAnimate   = true;    // scroll the UVs so the moire pattern crawls
static float gUVOffset  = 0.0f;

static int gMinFilterIdx = 4;      // default: LINEAR_MIPMAP_LINEAR (trilinear)
static int gMagFilterIdx = 1;      // default: LINEAR

static const char*   MIN_FILTER_NAMES[] = {
    "NEAREST  (no mipmap)",
    "LINEAR   (no mipmap)",
    "NEAREST_MIPMAP_NEAREST",
    "LINEAR_MIPMAP_NEAREST",
    "LINEAR_MIPMAP_LINEAR  (trilinear)"
};
static const GLenum MIN_FILTER_VALUES[] = {
    GL_NEAREST,
    GL_LINEAR,
    GL_NEAREST_MIPMAP_NEAREST,
    GL_LINEAR_MIPMAP_NEAREST,
    GL_LINEAR_MIPMAP_LINEAR
};
static const int MIN_FILTER_COUNT = 5;

static const char*   MAG_FILTER_NAMES[] = { "NEAREST", "LINEAR" };
static const GLenum MAG_FILTER_VALUES[] = { GL_NEAREST, GL_LINEAR };
static const int MAG_FILTER_COUNT = 2;

static double gLastTime = 0.0;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
void framebuffer_size_callback(GLFWwindow* window, int width, int height);
void processInput(GLFWwindow* window);

static GLuint compileShader(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);

    GLint ok = 0;
    char log[1024];
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        std::cout << "Shader compile error:\n" << log << std::endl;
    }
    return shader;
}

// A black/white checkerboard. Fine detail is what makes minification alias.
static void createCheckerTexture()
{
    const int SIZE = 256;
    const int CELL = 16;          // 16 x 16 checkers per texture
    std::vector<unsigned char> pixels(SIZE * SIZE * 4);

    for (int y = 0; y < SIZE; ++y)
    {
        for (int x = 0; x < SIZE; ++x)
        {
            bool light = (((x / CELL) + (y / CELL)) & 1) == 0;
            unsigned char c = light ? 235 : 35;
            int i = (y * SIZE + x) * 4;
            pixels[i + 0] = c;
            pixels[i + 1] = c;
            pixels[i + 2] = c;
            pixels[i + 3] = 255;
        }
    }

    glGenTextures(1, &textureID);
    glBindTexture(GL_TEXTURE_2D, textureID);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    // Build the complete mip chain (level 0 .. log2(SIZE)).
    glGenerateMipmap(GL_TEXTURE_2D);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, MIN_FILTER_VALUES[gMinFilterIdx]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, MAG_FILTER_VALUES[gMagFilterIdx]);
}

// A big floor quad, mostly seen at a shallow angle.
static void setupVertices()
{
    // position (x,y,z) + uv
    float vertices[] = {
        //    x       y      z       u     v
        -200.0f, 0.0f, -500.0f,   0.0f, 0.0f,
         200.0f, 0.0f, -500.0f,   1.0f, 0.0f,
         200.0f, 0.0f,   10.0f,   1.0f, 1.0f,

        -200.0f, 0.0f, -500.0f,   0.0f, 0.0f,
         200.0f, 0.0f,   10.0f,   1.0f, 1.0f,
        -200.0f, 0.0f,   10.0f,   0.0f, 1.0f
    };

    glGenVertexArrays(1, &VAO);
    glBindVertexArray(VAO);

    glGenBuffers(1, &VBO);
    glBindBuffer(GL_ARRAY_BUFFER, VBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(1);

    glBindVertexArray(0);
}

static void init(GLFWwindow* window)
{
    GLuint vs = compileShader(GL_VERTEX_SHADER, vertexShaderSource);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragmentShaderSource);

    shaderProgram = glCreateProgram();
    glAttachShader(shaderProgram, vs);
    glAttachShader(shaderProgram, fs);
    glLinkProgram(shaderProgram);

    GLint ok = 0;
    char log[1024];
    glGetProgramiv(shaderProgram, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        glGetProgramInfoLog(shaderProgram, sizeof(log), NULL, log);
        std::cout << "Program link error:\n" << log << std::endl;
    }
    glDeleteShader(vs);
    glDeleteShader(fs);

    mvpLoc    = glGetUniformLocation(shaderProgram, "mvp");
    repeatLoc = glGetUniformLocation(shaderProgram, "uvRepeat");
    offsetLoc = glGetUniformLocation(shaderProgram, "uvOffset");
    texLoc    = glGetUniformLocation(shaderProgram, "tex");

    glfwGetFramebufferSize(window, &gWidth, &gHeight);
    gAspect = (float)gWidth / (float)gHeight;

    createCheckerTexture();
    setupVertices();

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
static void display()
{
    glClearColor(0.05f, 0.06f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(shaderProgram);

    glm::mat4 proj = glm::perspective(glm::radians(55.0f), gAspect, 0.1f, 2000.0f);
    glm::vec3 eye(0.0f, gCamHeight, 14.0f);
    glm::vec3 center(0.0f, 0.0f, -40.0f);
    glm::mat4 view = glm::lookAt(eye, center, glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 mvp = proj * view;

    glUniformMatrix4fv(mvpLoc, 1, GL_FALSE, glm::value_ptr(mvp));
    glUniform1f(repeatLoc, gRepeat);
    glUniform1f(offsetLoc, gUVOffset);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textureID);
    glUniform1i(texLoc, 0);

    glBindVertexArray(VAO);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------------------
// ImGui
// ---------------------------------------------------------------------------
static void drawImGui()
{
    // texture parameter changes below need the texture bound
    glBindTexture(GL_TEXTURE_2D, textureID);

    ImGui::Begin("Mipmap / Trilinear Demo");

    ImGui::Text("Checkerboard floor seen at a shallow angle.");
    ImGui::Text("Far away = heavy minification = aliasing (moire).");
    ImGui::Separator();

    if (ImGui::Combo("Min filter", &gMinFilterIdx,
                     MIN_FILTER_NAMES, MIN_FILTER_COUNT))
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                        MIN_FILTER_VALUES[gMinFilterIdx]);
    }

    if (ImGui::Combo("Mag filter", &gMagFilterIdx,
                     MAG_FILTER_NAMES, MAG_FILTER_COUNT))
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                        MAG_FILTER_VALUES[gMagFilterIdx]);
    }

    ImGui::SliderFloat("UV repeat", &gRepeat, 1.0f, 80.0f, "%.0f");
    ImGui::SliderFloat("Camera height", &gCamHeight, 0.4f, 12.0f, "%.2f");
    ImGui::Checkbox("Animate (scroll UVs)", &gAnimate);

    ImGui::Separator();
    ImGui::Text("Try 'LINEAR (no mipmap)' to see the moire.");
    ImGui::Text("MIPMAP_NEAREST jumps between levels (visible bands).");
    ImGui::Text("MIPMAP_LINEAR blends two levels = trilinear.");

    ImGui::End();
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main()
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    GLFWwindow* window = glfwCreateWindow(gWidth, gHeight, "Mipmap Demo", NULL, NULL);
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
        return -1;
    }

    ImGui::CreateContext();
    ImGui_ImplGlfwGL3_Init(window, true);
    ImGui::StyleColorsDark();

    init(window);

    gLastTime = glfwGetTime();

    while (!glfwWindowShouldClose(window))
    {
        processInput(window);

        double now = glfwGetTime();
        float dt = (float)(now - gLastTime);
        gLastTime = now;
        if (gAnimate)
            gUVOffset += dt * 0.15f;

        ImGui_ImplGlfwGL3_NewFrame();
        drawImGui();

        display();

        ImGui::Render();
        ImGui_ImplGlfwGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    ImGui_ImplGlfwGL3_Shutdown();
    ImGui::DestroyContext();

    glDeleteVertexArrays(1, &VAO);
    glDeleteBuffers(1, &VBO);
    glDeleteTextures(1, &textureID);
    glDeleteProgram(shaderProgram);

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

void processInput(GLFWwindow* window)
{
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        glfwSetWindowShouldClose(window, true);
}

void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    gWidth = width;
    gHeight = height;
    gAspect = (float)width / (float)height;
    glViewport(0, 0, width, height);
}
