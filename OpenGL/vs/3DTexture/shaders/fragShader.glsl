#version 430

in vec3 originalPosition;
out vec4 fragColor;

layout (binding = 0) uniform sampler3D noiseTex;

void main(void)
{
    // map the cube's [-1, 1] range to texture coordinates [0, 1]
    vec3 coord = originalPosition / 2.0 + 0.5;
    fragColor = texture(noiseTex, coord);
}
