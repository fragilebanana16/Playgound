#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <random>

using namespace std;

const unsigned int SCR_WIDTH  = 800;
const unsigned int SCR_HEIGHT = 600;

GLuint VAO[1];
GLuint VBO[1];
GLuint shaderProgram;
GLuint mvLoc, projLoc;

int width, height;
float aspect;
glm::mat4 pMat;

// ---------------- camera (orbit) ----------------
float camYaw   = 0.0f;
float camPitch = 0.0f;
float camDist  = 5.0f;

bool   mouseDragging = false;
double lastMouseX = 0.0;
double lastMouseY = 0.0;

const float MOUSE_SENSITIVITY = 0.3f;

// ------------------------------------------------------------
// read whole file into std::string
// ------------------------------------------------------------
static std::string readFile(const char* path)
{
    std::ifstream file(path);
    if (!file.is_open()) {
        std::cout << "Failed to open file: " << path << std::endl;
        return "";
    }
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// ------------------------------------------------------------
// compile one shader from source string
// ------------------------------------------------------------
static GLuint compileShader(GLenum type, const std::string& src, const char* debugName)
{
    const char* srcPtr = src.c_str();
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &srcPtr, NULL);
    glCompileShader(shader);

    GLint success = 0;
    char infoLog[512];
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        glGetShaderInfoLog(shader, 512, NULL, infoLog);
        std::cout << "SHADER COMPILE FAILED [" << debugName << "]\n" << infoLog << std::endl;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// ------------------------------------------------------------
// forward declarations
// ------------------------------------------------------------
void framebuffer_size_callback(GLFWwindow* window, int width, int height);
void mouse_button_callback(GLFWwindow* window, int button, int action, int mods);
void cursor_position_callback(GLFWwindow* window, double xpos, double ypos);
void scroll_callback(GLFWwindow* window, double xoffset, double yoffset);
void processInput(GLFWwindow* window);
void display(GLFWwindow* window);
void setupVertices(void);
void init(GLFWwindow* window);


// ------------------------------------------------------------
// 3dtextrue
// ------------------------------------------------------------
GLuint stripesTexture;
const int noiseHeight = 210;
const int noiseWidth = 210;
const int noiseDepth = 210;
double noise[noiseHeight][noiseWidth][noiseDepth];

void fillDataArray(GLubyte data[]) {
	for (int i = 0; i<noiseHeight; i++) {
		for (int j = 0; j<noiseWidth; j++) {
			for (int k = 0; k<noiseDepth; k++) {
					data[i*(noiseWidth*noiseHeight * 4) + j*(noiseHeight * 4) + k * 4 + 0] = (GLubyte)(noise[i][j][k] * 255);
					data[i*(noiseWidth*noiseHeight * 4) + j*(noiseHeight * 4) + k * 4 + 1] = (GLubyte)(noise[i][j][k] * 255);
					data[i*(noiseWidth*noiseHeight * 4) + j*(noiseHeight * 4) + k * 4 + 2] = (GLubyte)(noise[i][j][k] * 255);
					data[i*(noiseWidth*noiseHeight * 4) + j*(noiseHeight * 4) + k * 4 + 3] = (GLubyte)255;
			}
		}
	}
}

int build3DTexture() {
	GLuint textureID;
	GLubyte* data = new GLubyte[noiseHeight*noiseWidth*noiseDepth * 4];

	fillDataArray(data);

	glGenTextures(1, &textureID);
	glBindTexture(GL_TEXTURE_3D, textureID);
glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
//glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
//glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
//glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
//glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA8, noiseWidth, noiseHeight, noiseDepth);
	glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, noiseWidth, noiseHeight, noiseDepth, GL_RGBA, GL_UNSIGNED_INT_8_8_8_8_REV, data);

	delete[] data;
	return textureID;
}

void generate3Dpattern() {
	for (int x = 0; x<noiseHeight; x++) {
		for (int y = 0; y<noiseWidth; y++) {
			for (int z = 0; z<noiseDepth; z++) {
					noise[x][y][z] = (double) rand() / (RAND_MAX + 1.0);
			}
		}
	}
}

// ------------------------------------------------------------
// main
// ------------------------------------------------------------
int main()
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(SCR_WIDTH, SCR_HEIGHT, "Cube - Mouse Orbit", NULL, NULL);
    if (window == NULL) { glfwTerminate(); return -1; }
    glfwMakeContextCurrent(window);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetCursorPosCallback(window, cursor_position_callback);
    glfwSetScrollCallback(window, scroll_callback);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        cout << "Failed to initialize GLAD" << endl;
        return -1;
    }

    init(window);

    while (!glfwWindowShouldClose(window))
    {
        processInput(window);
        display(window);
        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    glDeleteVertexArrays(1, &VAO[0]);
    glDeleteBuffers(1, &VBO[0]);
    glDeleteProgram(shaderProgram);

    glfwTerminate();
    return 0;
}

// ------------------------------------------------------------
// init
// ------------------------------------------------------------
void init(GLFWwindow* window)
{
    // ---- load shader sources from files ----
    std::string vsSrc = readFile("shaders/vertShader.glsl");
    std::string fsSrc = readFile("shaders/fragShader.glsl");
    if (vsSrc.empty() || fsSrc.empty()) {
        std::cout << "Shader file missing. Working dir must contain shaders/cube.vert and shaders/cube.frag" << std::endl;
        return;
    }

    GLuint vertexShader   = compileShader(GL_VERTEX_SHADER,   vsSrc, "cube.vert");
    GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fsSrc, "cube.frag");
    if (!vertexShader || !fragmentShader) return;

    // ---- link ----
    shaderProgram = glCreateProgram();
    glAttachShader(shaderProgram, vertexShader);
    glAttachShader(shaderProgram, fragmentShader);
    glLinkProgram(shaderProgram);

    GLint success = 0;
    char infoLog[512];
    glGetProgramiv(shaderProgram, GL_LINK_STATUS, &success);
    if (!success) {
        glGetProgramInfoLog(shaderProgram, 512, NULL, infoLog);
        std::cout << "LINK FAILED\n" << infoLog << std::endl;
    }
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    // ---- projection ----
    glfwGetFramebufferSize(window, &width, &height);
    aspect = (height > 0) ? (float)width / (float)height : 1.0f;
    pMat = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 1000.0f);

    setupVertices();
    
    generate3Dpattern();
	stripesTexture = build3DTexture();
}

// ------------------------------------------------------------
// display
// ------------------------------------------------------------
void display(GLFWwindow* window)
{
    (void)window;

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glUseProgram(shaderProgram);

    mvLoc   = glGetUniformLocation(shaderProgram, "mv_matrix");
    projLoc = glGetUniformLocation(shaderProgram, "proj_matrix");
    GLint timeLoc = glGetUniformLocation(shaderProgram, "uTime");

    glm::mat4 vMat = glm::mat4(1.0f);
    vMat = glm::translate(vMat, glm::vec3(0.0f, 0.0f, -camDist));
    vMat = glm::rotate(vMat, glm::radians(camPitch), glm::vec3(1.0f, 0.0f, 0.0f));
    vMat = glm::rotate(vMat, glm::radians(camYaw),   glm::vec3(0.0f, 1.0f, 0.0f));

    glm::mat4 mMat = glm::mat4(1.0f);
    glm::mat4 mvMat = vMat * mMat;

    glUniformMatrix4fv(mvLoc,   1, GL_FALSE, glm::value_ptr(mvMat));
    glUniformMatrix4fv(projLoc, 1, GL_FALSE, glm::value_ptr(pMat));
    glUniform1f(timeLoc, (float)glfwGetTime());
    
    // ===================================
    glBindVertexArray(VAO[0]);
    
    glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_3D, stripesTexture);
    //    glEnable(GL_CULL_FACE);
	//glFrontFace(GL_CCW);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    

    
    glDrawArrays(GL_TRIANGLES, 0, 36);
}

// ------------------------------------------------------------
// setupVertices
// ------------------------------------------------------------
void setupVertices(void)
{
    float vertexPositions[108] =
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

    glGenVertexArrays(1, VAO);
    glBindVertexArray(VAO[0]);
    glGenBuffers(1, VBO);

    glBindBuffer(GL_ARRAY_BUFFER, VBO[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPositions), vertexPositions, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

// ------------------------------------------------------------
// input / callbacks
// ------------------------------------------------------------
void processInput(GLFWwindow* window)
{
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        glfwSetWindowShouldClose(window, true);
}

void framebuffer_size_callback(GLFWwindow* window, int w, int h)
{
    (void)window;
    glViewport(0, 0, w, h);
    aspect = (h > 0) ? (float)w / (float)h : 1.0f;
    pMat = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 1000.0f);
}

void mouse_button_callback(GLFWwindow* window, int button, int action, int mods)
{
    (void)mods;
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (action == GLFW_PRESS) {
            mouseDragging = true;
            glfwGetCursorPos(window, &lastMouseX, &lastMouseY);
        } else if (action == GLFW_RELEASE) {
            mouseDragging = false;
        }
    }
}

void cursor_position_callback(GLFWwindow* window, double xpos, double ypos)
{
    (void)window;
    if (mouseDragging) {
        double dx = xpos - lastMouseX;
        double dy = ypos - lastMouseY;
        lastMouseX = xpos;
        lastMouseY = ypos;

        camYaw   += (float)dx * MOUSE_SENSITIVITY;
        camPitch += (float)dy * MOUSE_SENSITIVITY;

        if (camPitch >  89.0f) camPitch =  89.0f;
        if (camPitch < -89.0f) camPitch = -89.0f;
    }
}

void scroll_callback(GLFWwindow* window, double xoffset, double yoffset)
{
    (void)window;
    (void)xoffset;
    camDist -= (float)yoffset * 0.5f;
    if (camDist < 0.5f)  camDist = 0.5f;
    if (camDist > 50.0f) camDist = 50.0f;
}