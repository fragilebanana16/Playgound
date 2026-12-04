// ---------------------------------------------------------------------------
// 3D Texture demo
//
//   A cube textured with a procedurally generated 3D noise texture.
//   The noise is built once, but the "zoom" (how many voxels share one noise
//   value) is exposed through ImGui and re-uploads the texture on change.
// ---------------------------------------------------------------------------

#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#include <imgui_impl_glfw_gl3.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// settings
// ---------------------------------------------------------------------------
static const unsigned int SCR_WIDTH  = 900;
static const unsigned int SCR_HEIGHT = 640;

static const int NOISE_SIZE     = 210;   // 3D texture resolution (N x N x N)
static const int NOISE_ZOOM_MIN = 1;
static const int NOISE_ZOOM_MAX = 32;

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static GLuint shaderProgram = 0;
static GLuint vao = 0, vbo = 0;
static GLuint noiseTexture = 0;

static GLint mvLoc = -1, projLoc = -1;

static int       fbWidth = SCR_WIDTH, fbHeight = SCR_HEIGHT;
static glm::mat4 pMat(1.0f);

// orbit camera
static float  camYaw = 0.0f, camPitch = 0.0f, camDist = 5.0f;
static bool   mouseDragging = false;
static double lastMouseX = 0.0, lastMouseY = 0.0;
static const float MOUSE_SENSITIVITY = 0.3f;

// noise data
static std::vector<GLubyte> noiseVoxels;   // N^3 random bytes (source pattern)
static std::vector<GLubyte> texelBuffer;   // N^3 * RGBA staging buffer
static unsigned noiseSeed = 1;
static int      noiseZoom = 8;             // ImGui-controlled
static bool     noiseDirty = true;         // rebuild the texture on next frame

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static std::string readFile(const char* path)
{
    std::ifstream file(path);
    if (!file.is_open())
    {
        std::cout << "Failed to open file: " << path << std::endl;
        return "";
    }
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

static GLuint compileShader(GLenum type, const std::string& src, const char* debugName)
{
    const char* srcPtr = src.c_str();
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &srcPtr, NULL);
    glCompileShader(shader);

    GLint success = 0;
    char infoLog[512];
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success)
    {
        glGetShaderInfoLog(shader, 512, NULL, infoLog);
        std::cout << "SHADER COMPILE FAILED [" << debugName << "]\n" << infoLog << std::endl;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static void updateProjection(int w, int h)
{
    fbWidth  = w;
    fbHeight = h;
    float aspect = (h > 0) ? (float)w / (float)h : 1.0f;
    pMat = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 1000.0f);
}

// ---------------------------------------------------------------------------
// noise texture
// ---------------------------------------------------------------------------
static void generateNoise()
{
    noiseVoxels.resize((size_t)NOISE_SIZE * NOISE_SIZE * NOISE_SIZE);

    srand(noiseSeed);
    for (int i = 0; i < (int)noiseVoxels.size(); ++i)
        noiseVoxels[i] = (GLubyte)(rand() % 256);
}

// Rebuild the RGBA texel buffer from the noise using the current zoom.
static void rebuildTexels()
{
    const int N = NOISE_SIZE;
    const int zoom = noiseZoom;

    texelBuffer.resize((size_t)N * N * N * 4);

    for (int i = 0; i < N; ++i)
    {
        for (int j = 0; j < N; ++j)
        {
            // which noise cell this voxel belongs to
            int si = i / zoom;
            int sj = j / zoom;
            int srcStart = (si * N + sj) * N;

            for (int k = 0; k < N; ++k)
            {
                GLubyte v = noiseVoxels[srcStart + k / zoom];

                int dst = ((i * N + j) * N + k) * 4;
                texelBuffer[dst + 0] = v;    // R
                texelBuffer[dst + 1] = v;    // G
                texelBuffer[dst + 2] = v;    // B
                texelBuffer[dst + 3] = 255;  // A
            }
        }
    }
}

static void uploadNoiseTexture()
{
    rebuildTexels();

    glBindTexture(GL_TEXTURE_3D, noiseTexture);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0,
                    NOISE_SIZE, NOISE_SIZE, NOISE_SIZE,
                    GL_RGBA, GL_UNSIGNED_BYTE, texelBuffer.data());
}

static void createNoiseTexture()
{
    glGenTextures(1, &noiseTexture);
    glBindTexture(GL_TEXTURE_3D, noiseTexture);

    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);

    // immutable storage; the contents are filled by uploadNoiseTexture()
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA8, NOISE_SIZE, NOISE_SIZE, NOISE_SIZE);
    uploadNoiseTexture();
}

// ---------------------------------------------------------------------------
// geometry / shaders
// ---------------------------------------------------------------------------
static void setupVertices()
{
    static const float vertices[108] =
    {
        -1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,
         1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,  1.0f, -1.0f,
         1.0f, -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f, -1.0f,
         1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,  1.0f,  1.0f, -1.0f,
         1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,  1.0f,
        -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,
         1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f,
        -1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,
         1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f
    };

    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);

    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (void*)0);
    glEnableVertexAttribArray(0);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void init(GLFWwindow* window)
{
    std::string vsSrc = readFile("shaders/vertShader.glsl");
    std::string fsSrc = readFile("shaders/fragShader.glsl");
    if (vsSrc.empty() || fsSrc.empty())
    {
        std::cout << "Shader files missing: run from a folder containing shaders/" << std::endl;
        return;
    }

    GLuint vertexShader   = compileShader(GL_VERTEX_SHADER,   vsSrc, "vertShader.glsl");
    GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fsSrc, "fragShader.glsl");
    if (!vertexShader || !fragmentShader)
        return;

    shaderProgram = glCreateProgram();
    glAttachShader(shaderProgram, vertexShader);
    glAttachShader(shaderProgram, fragmentShader);
    glLinkProgram(shaderProgram);

    GLint success = 0;
    char infoLog[512];
    glGetProgramiv(shaderProgram, GL_LINK_STATUS, &success);
    if (!success)
    {
        glGetProgramInfoLog(shaderProgram, 512, NULL, infoLog);
        std::cout << "LINK FAILED\n" << infoLog << std::endl;
    }
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    mvLoc   = glGetUniformLocation(shaderProgram, "mv_matrix");
    projLoc = glGetUniformLocation(shaderProgram, "proj_matrix");

    int w = 0, h = 0;
    glfwGetFramebufferSize(window, &w, &h);
    updateProjection(w, h);

    setupVertices();

    generateNoise();
    createNoiseTexture();
}

// ---------------------------------------------------------------------------
// rendering
// ---------------------------------------------------------------------------
static void display()
{
    glClearColor(0.05f, 0.05f, 0.07f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(shaderProgram);

    glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -camDist));
    view = glm::rotate(view, glm::radians(camPitch), glm::vec3(1.0f, 0.0f, 0.0f));
    view = glm::rotate(view, glm::radians(camYaw),   glm::vec3(0.0f, 1.0f, 0.0f));

    glUniformMatrix4fv(mvLoc,   1, GL_FALSE, glm::value_ptr(view));
    glUniformMatrix4fv(projLoc, 1, GL_FALSE, glm::value_ptr(pMat));

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noiseTexture);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);

    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
}

// ---------------------------------------------------------------------------
// ImGui
// ---------------------------------------------------------------------------
static void drawImGui()
{
    ImGui::SetNextWindowSize(ImVec2(300, 0), ImGuiCond_FirstUseEver);
    ImGui::Begin("Controls");

    ImGui::Text("3D texture noise");
    if (ImGui::SliderInt("Noise zoom", &noiseZoom, NOISE_ZOOM_MIN, NOISE_ZOOM_MAX))
        noiseDirty = true;

    if (ImGui::Button("Randomize"))
    {
        ++noiseSeed;
        generateNoise();
        noiseDirty = true;
    }

    ImGui::Separator();
    ImGui::Text("Camera");
    ImGui::SliderFloat("Distance", &camDist, 1.5f, 20.0f, "%.2f");
    if (ImGui::Button("Reset view"))
    {
        camYaw = 0.0f;
        camPitch = 0.0f;
        camDist = 5.0f;
    }

    ImGui::Separator();
    ImGui::Text("Drag: orbit    Wheel: zoom");
    ImGui::Text("Noise texture: %d^3", NOISE_SIZE);

    ImGui::End();
}

// ---------------------------------------------------------------------------
// input callbacks
// ---------------------------------------------------------------------------
static void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    (void)window;
    glViewport(0, 0, width, height);
    updateProjection(width, height);
}

static void mouse_button_callback(GLFWwindow* window, int button, int action, int mods)
{
    // ImGui installs its own callbacks first; forward so the UI still works.
    ImGui_ImplGlfw_MouseButtonCallback(window, button, action, mods);
    if (ImGui::GetIO().WantCaptureMouse)
        return;

    if (button == GLFW_MOUSE_BUTTON_LEFT)
    {
        if (action == GLFW_PRESS)
        {
            mouseDragging = true;
            glfwGetCursorPos(window, &lastMouseX, &lastMouseY);
        }
        else if (action == GLFW_RELEASE)
        {
            mouseDragging = false;
        }
    }
}

static void cursor_position_callback(GLFWwindow* window, double xpos, double ypos)
{
    if (!mouseDragging || ImGui::GetIO().WantCaptureMouse)
        return;

    const double dx = xpos - lastMouseX;
    const double dy = ypos - lastMouseY;
    lastMouseX = xpos;
    lastMouseY = ypos;

    camYaw   += (float)dx * MOUSE_SENSITIVITY;
    camPitch += (float)dy * MOUSE_SENSITIVITY;
    camPitch  = glm::clamp(camPitch, -89.0f, 89.0f);
}

static void scroll_callback(GLFWwindow* window, double xoffset, double yoffset)
{
    ImGui_ImplGlfw_ScrollCallback(window, xoffset, yoffset);
    if (ImGui::GetIO().WantCaptureMouse)
        return;

    camDist -= (float)yoffset * 0.5f;
    if (camDist < 1.5f)  camDist = 1.5f;
    if (camDist > 20.0f) camDist = 20.0f;
}

static void processInput(GLFWwindow* window)
{
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        glfwSetWindowShouldClose(window, true);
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

    GLFWwindow* window = glfwCreateWindow(SCR_WIDTH, SCR_HEIGHT, "3D Texture", NULL, NULL);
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
    ImGui_ImplGlfwGL3_Init(window, true);
    ImGui::StyleColorsDark();

    // Install our camera callbacks after ImGui and forward events to it,
    // otherwise ImGui (installed later) would silently replace them.
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetCursorPosCallback(window, cursor_position_callback);
    glfwSetScrollCallback(window, scroll_callback);

    init(window);

    while (!glfwWindowShouldClose(window))
    {
        processInput(window);

        ImGui_ImplGlfwGL3_NewFrame();
        drawImGui();

        if (noiseDirty)
        {
            uploadNoiseTexture();
            noiseDirty = false;
        }

        display();

        ImGui::Render();
        ImGui_ImplGlfwGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    ImGui_ImplGlfwGL3_Shutdown();
    ImGui::DestroyContext();

    glDeleteTextures(1, &noiseTexture);
    glDeleteProgram(shaderProgram);
    glDeleteBuffers(1, &vbo);
    glDeleteVertexArrays(1, &vao);

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
