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

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include "HalfSphere.h"
// ---------------------------------------------------------------------------
// settings
// ---------------------------------------------------------------------------
static const unsigned int SCR_WIDTH  = 900;
static const unsigned int SCR_HEIGHT = 640;

static const int NOISE_SIZE     = 96;    // 3D texture resolution (N x N x N)
                                         // rebuild cost grows with N^3:
                                         // smooth  ~30 ms, turbulence ~160 ms (Debug)
static const int NOISE_ZOOM_MIN = 1;
static const int NOISE_ZOOM_MAX = 32;

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------
static GLuint shaderProgram = 0;
static GLuint noiseTexture = 0;

static GLint mvLoc = -1, projLoc = -1, dOffsetLoc = -1, tLoc = -1;

static int       fbWidth = SCR_WIDTH, fbHeight = SCR_HEIGHT;
static glm::mat4 pMat(1.0f);

// orbit camera
static float  camYaw = 0.0f, camPitch = 0.0f, camDist = 5.0f;
static bool   mouseDragging = false;
static double lastMouseX = 0.0, lastMouseY = 0.0;
static const float MOUSE_SENSITIVITY = 0.3f;

// noise data: one random value per cell (3D array, indexed [i][j][k])
static double noise[NOISE_SIZE][NOISE_SIZE][NOISE_SIZE];
static std::vector<GLubyte> texelBuffer;   // N^3 * RGBA staging buffer
static unsigned noiseSeed = 1;
static int      noiseZoom = 4;             // ImGui-controlled
static bool     noiseDirty = true;         // rebuild the texture on next frame
static bool     smoothN = true;        
static bool     useTurbulence = false;     // ImGui-controlled

#define numVAOs 1
#define numVBOs 3
HalfSphere halfSphere(48);
int numSphereVertices;
GLuint vao[numVAOs];
GLuint vbo[numVBOs];

float rotAmt = 0.0f;
double prevTime = 0.0;
float depth = 0.01f; // depth for 3rd dimension of 3D noise texture
float threshold = -0.2f;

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
    srand(noiseSeed);

    for (int i = 0; i < NOISE_SIZE; ++i)
        for (int j = 0; j < NOISE_SIZE; ++j)
            for (int k = 0; k < NOISE_SIZE; ++k)
                noise[i][j][k] = (double)(rand() % 256) / 255.0;
}

// Trilinear interpolation of the random noise grid.
// x1/y1/z1 are noise coordinates (already divided by zoom).
static double smoothNoise(double zoom, double x1, double y1, double z1)
{
    // fractional part of x, y and z
    double fractX = x1 - (int)x1;
    double fractY = y1 - (int)y1;
    double fractZ = z1 - (int)z1;

    // neighbour values (wrap around at the edge of the used grid)
    double x2 = x1 - 1; if (x2 < 0) x2 = round(NOISE_SIZE / zoom) - 1.0;
    double y2 = y1 - 1; if (y2 < 0) y2 = round(NOISE_SIZE / zoom) - 1.0;
    double z2 = z1 - 1; if (z2 < 0) z2 = round(NOISE_SIZE / zoom) - 1.0;

    // interpolate the eight surrounding noise values
    double value = 0.0;
    value += fractX       * fractY       * fractZ       * noise[(int)x1][(int)y1][(int)z1];
    value += (1.0 - fractX) * fractY       * fractZ       * noise[(int)x2][(int)y1][(int)z1];
    value += fractX       * (1.0 - fractY) * fractZ       * noise[(int)x1][(int)y2][(int)z1];
    value += (1.0 - fractX) * (1.0 - fractY) * fractZ       * noise[(int)x2][(int)y2][(int)z1];

    value += fractX       * fractY       * (1.0 - fractZ) * noise[(int)x1][(int)y1][(int)z2];
    value += (1.0 - fractX) * fractY       * (1.0 - fractZ) * noise[(int)x2][(int)y1][(int)z2];
    value += fractX       * (1.0 - fractY) * (1.0 - fractZ) * noise[(int)x1][(int)y2][(int)z2];
    value += (1.0 - fractX) * (1.0 - fractY) * (1.0 - fractZ) * noise[(int)x2][(int)y2][(int)z2];

    return value;
}
static double logistic(double x) {
	double k = 0.2;  // tunable haziness of clouds - smaller values are more hazy
	return (1.0 / (1.0 + pow(2.718, -k*x)));
}
// Sum several octaves of smooth noise (each octave is half the size of the
// previous one).  Returns a value in the 0..255 range.
static double turbulence(double x, double y, double z, double maxZoom) {
	double sum = 0.0, zoom = maxZoom, cloudQuant;
	while (zoom >= 0.9) {
		sum = sum + smoothNoise(zoom, x / zoom, y / zoom, z / zoom) * zoom;
		zoom = zoom / 2.0;
	}
	sum = 128.0 * sum / maxZoom;
	cloudQuant = 130.0;  // tunable quantity of clouds
	sum = 256.0 * logistic(sum - cloudQuant);
	return sum;
}

// Rebuild the RGBA texel buffer, sampling the smooth noise with the current zoom.
static void rebuildTexels()
{
    const int N = NOISE_SIZE;
    const double zoom = noiseZoom;

    texelBuffer.resize((size_t)N * N * N * 4);
    GLubyte* dst = texelBuffer.data();

    for (int i = 0; i < N; ++i)
    {
        for (int j = 0; j < N; ++j)
        {
            for (int k = 0; k < N; ++k)
            {
                double value;
                if (useTurbulence)
                {
                    // turbulence() already returns 0..255, so normalise to 0..1
                    value = turbulence((double)i, (double)j, (double)k, zoom) / 128.0;
                    float brightness = 1.0f - (float)value;
                    float redPortion = brightness*255.0f;
                    float greenPortion = brightness*255.0f;
                    float bluePortion = 1.0f*255.0f;
                    *dst++ = (GLubyte)redPortion;    // R
                    *dst++ = (GLubyte)greenPortion;    // G
                    *dst++ = (GLubyte)bluePortion;    // B
                    *dst++ = (GLubyte)0;  // A
                }
                else if (smoothN)
                {
                    value = smoothNoise(zoom,
                                        (double)i / zoom,
                                        (double)j / zoom,
                                        (double)k / zoom);
                    GLubyte c = (GLubyte)(value * 255.0);
                    *dst++ = c;    // R
                    *dst++ = c;    // G
                    *dst++ = c;    // B
                    *dst++ = 255;  // A
                }
                else
                {
                    value = noise[i / (int)zoom][j / (int)zoom][k / (int)zoom];
                    GLubyte c = (GLubyte)(value * 255.0);
                    *dst++ = c;    // R
                    *dst++ = c;    // G
                    *dst++ = c;    // B
                    *dst++ = 255;  // A
                }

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
	std::vector<int> ind = halfSphere.getIndices();
	std::vector<glm::vec3> vert = halfSphere.getVertices();
	std::vector<glm::vec2> tex = halfSphere.getTexCoords();
	std::vector<glm::vec3> norm = halfSphere.getNormals();
	numSphereVertices = halfSphere.getNumIndices();

	std::vector<float> pvalues;
	std::vector<float> tvalues;
	std::vector<float> nvalues;

	for (int i = 0; i < halfSphere.getNumIndices(); i++) {
		pvalues.push_back((vert[ind[i]]).x);
		pvalues.push_back((vert[ind[i]]).y);
		pvalues.push_back((vert[ind[i]]).z);
		tvalues.push_back((tex[ind[i]]).x);
		tvalues.push_back((tex[ind[i]]).y);
		nvalues.push_back((norm[ind[i]]).x);
		nvalues.push_back((norm[ind[i]]).y);
		nvalues.push_back((norm[ind[i]]).z);
	}

	glGenVertexArrays(1, vao);
	glBindVertexArray(vao[0]);
	glGenBuffers(numVBOs, vbo);

	glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
	glBufferData(GL_ARRAY_BUFFER, pvalues.size() * 4, &pvalues[0], GL_STATIC_DRAW);

	glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
	glBufferData(GL_ARRAY_BUFFER, tvalues.size() * 4, &tvalues[0], GL_STATIC_DRAW);

	glBindBuffer(GL_ARRAY_BUFFER, vbo[2]);
	glBufferData(GL_ARRAY_BUFFER, nvalues.size() * 4, &nvalues[0], GL_STATIC_DRAW);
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
    dOffsetLoc = glGetUniformLocation(shaderProgram, "d");
    tLoc = glGetUniformLocation(shaderProgram, "t");
    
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
static void display(GLFWwindow* window, double currentTime)
{
    glClearColor(0.05f, 0.05f, 0.07f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(shaderProgram);

    glm::mat4 view = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -camDist));
    view = glm::rotate(view, glm::radians(camPitch), glm::vec3(1.0f, 0.0f, 0.0f));
    view = glm::rotate(view, glm::radians(camYaw),   glm::vec3(0.0f, 1.0f, 0.0f));
    rotAmt += (float)((currentTime - prevTime) * 0.1);
    view = glm::rotate(view, rotAmt, glm::vec3(0.0f, 1.0f, 0.0f));
    
    depth += (float)((currentTime - prevTime) * 0.003f);// if (depth >= 0.999f) depth = 0.001f;
    prevTime = currentTime;
    threshold = (float)currentTime * 0.1f;
    
    glUniformMatrix4fv(mvLoc,   1, GL_FALSE, glm::value_ptr(view));
    glUniformMatrix4fv(projLoc, 1, GL_FALSE, glm::value_ptr(pMat));
    glUniform1f(dOffsetLoc, depth);
    glUniform1f(tLoc, threshold);
    
	glBindBuffer(GL_ARRAY_BUFFER, vbo[0]);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(0);

	glBindBuffer(GL_ARRAY_BUFFER, vbo[1]);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(1);
    
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noiseTexture);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDrawArrays(GL_TRIANGLES, 0, numSphereVertices);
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

    if (ImGui::Checkbox("useRandomNoise", &smoothN)) {
        noiseDirty = true;
    }

    if (ImGui::Checkbox("useTurbulence", &useTurbulence)) {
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

        display(window, glfwGetTime());

        ImGui::Render();
        ImGui_ImplGlfwGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    ImGui_ImplGlfwGL3_Shutdown();
    ImGui::DestroyContext();

    glDeleteTextures(1, &noiseTexture);
    glDeleteProgram(shaderProgram);
    glDeleteBuffers(1, &vbo[0]);
    glDeleteVertexArrays(1, &vao[0]);

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
