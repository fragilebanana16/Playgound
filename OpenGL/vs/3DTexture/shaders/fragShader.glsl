#version 430

in vec2 tc;
in vec3 originalPosition;
out vec4 fragColor;

layout (binding = 0) uniform sampler3D noiseTex;

void main(void)
{
    // map the cube's [-1, 1] range to texture coordinates [0, 1]

    fragColor = texture(noiseTex,vec3(tc.x, tc.y, 0.5));
}
