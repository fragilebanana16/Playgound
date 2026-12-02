#include "Utils.h"

#include <stb_image.h>

#include <cstdlib>
#include <cstring>

// glad in OpenGL/libraries is generated for OpenGL 3.3, so the few 4.x
// enum values used by the original sample are provided here explicitly.
#ifndef GL_TESS_CONTROL_SHADER
#define GL_TESS_CONTROL_SHADER        0x8E88
#endif
#ifndef GL_TESS_EVALUATION_SHADER
#define GL_TESS_EVALUATION_SHADER     0x8E87
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

using namespace std;

Utils::Utils() {}

string Utils::readShaderFile(const char *filePath)
{
    ifstream fileStream(filePath, ios::in);
    if (!fileStream.is_open())
    {
        cout << "Could not open shader file: " << filePath << endl;
        return string();
    }

    string content;
    string line;
    while (getline(fileStream, line))
    {
        content.append(line + "\n");
    }
    fileStream.close();
    return content;
}

bool Utils::checkOpenGLError()
{
    bool foundError = false;
    GLint glErr = glGetError();
    while (glErr != GL_NO_ERROR)
    {
        cout << "glError: " << glErr << endl;
        foundError = true;
        glErr = glGetError();
    }
    return foundError;
}

void Utils::printShaderLog(GLuint shader)
{
    GLint len = 0;
    GLint chWrittn = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
    if (len > 0)
    {
        char *log = (char *)malloc(len);
        glGetShaderInfoLog(shader, len, &chWrittn, log);
        cout << "Shader Info Log: " << log << endl;
        free(log);
    }
}

GLuint Utils::prepareShader(GLenum shaderTYPE, const char *shaderPath)
{
    GLint shaderCompiled = 0;
    string shaderStr = readShaderFile(shaderPath);
    const char *shaderSrc = shaderStr.c_str();
    GLuint shaderRef = glCreateShader(shaderTYPE);
    glShaderSource(shaderRef, 1, &shaderSrc, NULL);
    glCompileShader(shaderRef);
    checkOpenGLError();
    glGetShaderiv(shaderRef, GL_COMPILE_STATUS, &shaderCompiled);
    if (shaderCompiled != GL_TRUE)
    {
        switch (shaderTYPE)
        {
            case GL_VERTEX_SHADER:          cout << "Vertex ";          break;
            case GL_TESS_CONTROL_SHADER:    cout << "Tess Control ";    break;
            case GL_TESS_EVALUATION_SHADER: cout << "Tess Eval ";       break;
            case GL_GEOMETRY_SHADER:        cout << "Geometry ";        break;
            case GL_FRAGMENT_SHADER:        cout << "Fragment ";        break;
            default:                        cout << "Unknown ";         break;
        }
        cout << "shader compilation error: " << shaderPath << endl;
        printShaderLog(shaderRef);
    }
    return shaderRef;
}

void Utils::printProgramLog(int prog)
{
    GLint len = 0;
    GLint chWrittn = 0;
    glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
    if (len > 0)
    {
        char *log = (char *)malloc(len);
        glGetProgramInfoLog(prog, len, &chWrittn, log);
        cout << "Program Info Log: " << log << endl;
        free(log);
    }
}

int Utils::finalizeShaderProgram(GLuint sprogram)
{
    GLint linked = 0;
    glLinkProgram(sprogram);
    checkOpenGLError();
    glGetProgramiv(sprogram, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE)
    {
        cout << "linking failed" << endl;
        printProgramLog(sprogram);
    }
    return sprogram;
}

GLuint Utils::createShaderProgram(const char *vp, const char *fp)
{
    GLuint vShader = prepareShader(GL_VERTEX_SHADER, vp);
    GLuint fShader = prepareShader(GL_FRAGMENT_SHADER, fp);
    GLuint vfprogram = glCreateProgram();
    glAttachShader(vfprogram, vShader);
    glAttachShader(vfprogram, fShader);
    finalizeShaderProgram(vfprogram);
    glDeleteShader(vShader);
    glDeleteShader(fShader);
    return vfprogram;
}

GLuint Utils::createShaderProgram(const char *vp, const char *gp, const char *fp)
{
    GLuint vShader = prepareShader(GL_VERTEX_SHADER, vp);
    GLuint gShader = prepareShader(GL_GEOMETRY_SHADER, gp);
    GLuint fShader = prepareShader(GL_FRAGMENT_SHADER, fp);
    GLuint vgfprogram = glCreateProgram();
    glAttachShader(vgfprogram, vShader);
    glAttachShader(vgfprogram, gShader);
    glAttachShader(vgfprogram, fShader);
    finalizeShaderProgram(vgfprogram);
    glDeleteShader(vShader);
    glDeleteShader(gShader);
    glDeleteShader(fShader);
    return vgfprogram;
}

GLuint Utils::createShaderProgram(const char *vp, const char *tCS, const char *tES, const char *fp)
{
    GLuint vShader  = prepareShader(GL_VERTEX_SHADER, vp);
    GLuint tcShader = prepareShader(GL_TESS_CONTROL_SHADER, tCS);
    GLuint teShader = prepareShader(GL_TESS_EVALUATION_SHADER, tES);
    GLuint fShader  = prepareShader(GL_FRAGMENT_SHADER, fp);
    GLuint vtfprogram = glCreateProgram();
    glAttachShader(vtfprogram, vShader);
    glAttachShader(vtfprogram, tcShader);
    glAttachShader(vtfprogram, teShader);
    glAttachShader(vtfprogram, fShader);
    finalizeShaderProgram(vtfprogram);
    glDeleteShader(vShader);
    glDeleteShader(tcShader);
    glDeleteShader(teShader);
    glDeleteShader(fShader);
    return vtfprogram;
}

GLuint Utils::createShaderProgram(const char *vp, const char *tCS, const char *tES, const char *gp, const char *fp)
{
    GLuint vShader  = prepareShader(GL_VERTEX_SHADER, vp);
    GLuint tcShader = prepareShader(GL_TESS_CONTROL_SHADER, tCS);
    GLuint teShader = prepareShader(GL_TESS_EVALUATION_SHADER, tES);
    GLuint gShader  = prepareShader(GL_GEOMETRY_SHADER, gp);
    GLuint fShader  = prepareShader(GL_FRAGMENT_SHADER, fp);
    GLuint vtgfprogram = glCreateProgram();
    glAttachShader(vtgfprogram, vShader);
    glAttachShader(vtgfprogram, tcShader);
    glAttachShader(vtgfprogram, teShader);
    glAttachShader(vtgfprogram, gShader);
    glAttachShader(vtgfprogram, fShader);
    finalizeShaderProgram(vtgfprogram);
    glDeleteShader(vShader);
    glDeleteShader(tcShader);
    glDeleteShader(teShader);
    glDeleteShader(gShader);
    glDeleteShader(fShader);
    return vtgfprogram;
}

static bool hasExtension(const char *extName)
{
    GLint numExtensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &numExtensions);
    for (GLint i = 0; i < numExtensions; ++i)
    {
        const char *ext = (const char *)glGetStringi(GL_EXTENSIONS, i);
        if (ext && strcmp(ext, extName) == 0)
            return true;
    }
    return false;
}

GLuint Utils::loadCubeMap(const char *mapDir)
{
    string base = mapDir;
    string faces[6] = {
        base + "/xp.jpg",
        base + "/xn.jpg",
        base + "/yp.jpg",
        base + "/yn.jpg",
        base + "/zp.jpg",
        base + "/zn.jpg"
    };

    GLuint textureRef = 0;
    glGenTextures(1, &textureRef);
    glBindTexture(GL_TEXTURE_CUBE_MAP, textureRef);

    stbi_set_flip_vertically_on_load(0);

    int w = 0, h = 0, nrChannels = 0;
    for (int i = 0; i < 6; ++i)
    {
        unsigned char *data = stbi_load(faces[i].c_str(), &w, &h, &nrChannels, 0);
        if (data)
        {
            GLenum format = GL_RGB;
            if (nrChannels == 1)
                format = GL_RED;
            else if (nrChannels == 4)
                format = GL_RGBA;

            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, format,
                         w, h, 0, format, GL_UNSIGNED_BYTE, data);
            stbi_image_free(data);
        }
        else
        {
            cout << "didnt find cube map image file: " << faces[i] << endl;
            stbi_image_free(data);
        }
    }

    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    return textureRef;
}

GLuint Utils::loadTexture(const char *texImagePath)
{
    GLuint textureRef = 0;
    glGenTextures(1, &textureRef);
    glBindTexture(GL_TEXTURE_2D, textureRef);

    stbi_set_flip_vertically_on_load(1);

    int w = 0, h = 0, nrChannels = 0;
    unsigned char *data = stbi_load(texImagePath, &w, &h, &nrChannels, 0);
    if (data)
    {
        GLenum format = GL_RGB;
        if (nrChannels == 1)
            format = GL_RED;
        else if (nrChannels == 4)
            format = GL_RGBA;

        glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, data);
        glGenerateMipmap(GL_TEXTURE_2D);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        if (hasExtension("GL_EXT_texture_filter_anisotropic"))
        {
            GLfloat anisoset = 0.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &anisoset);
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, anisoset);
        }

        stbi_image_free(data);
    }
    else
    {
        cout << "didnt find texture file " << texImagePath << endl;
        stbi_image_free(data);
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    return textureRef;
}

// GOLD material - ambient, diffuse, specular, and shininess
float* Utils::goldAmbient()   { static float a[4] = { 0.2473f, 0.1995f, 0.0745f, 1 }; return (float*)a; }
float* Utils::goldDiffuse()   { static float a[4] = { 0.7516f, 0.6065f, 0.2265f, 1 }; return (float*)a; }
float* Utils::goldSpecular()  { static float a[4] = { 0.6283f, 0.5559f, 0.3661f, 1 }; return (float*)a; }
float Utils::goldShininess()  { return 51.2f; }

// SILVER material - ambient, diffuse, specular, and shininess
float* Utils::silverAmbient()  { static float a[4] = { 0.1923f, 0.1923f, 0.1923f, 1 }; return (float*)a; }
float* Utils::silverDiffuse()  { static float a[4] = { 0.5075f, 0.5075f, 0.5075f, 1 }; return (float*)a; }
float* Utils::silverSpecular() { static float a[4] = { 0.5083f, 0.5083f, 0.5083f, 1 }; return (float*)a; }
float Utils::silverShininess() { return 51.2f; }

// BRONZE material - ambient, diffuse, specular, and shininess
float* Utils::bronzeAmbient()  { static float a[4] = { 0.2125f, 0.1275f, 0.0540f, 1 }; return (float*)a; }
float* Utils::bronzeDiffuse()  { static float a[4] = { 0.7140f, 0.4284f, 0.1814f, 1 }; return (float*)a; }
float* Utils::bronzeSpecular() { static float a[4] = { 0.3936f, 0.2719f, 0.1667f, 1 }; return (float*)a; }
float Utils::bronzeShininess() { return 25.6f; }
