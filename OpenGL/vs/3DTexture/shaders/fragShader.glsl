#version 430

in vec3 originalPosition;
out vec4 fragColor;

uniform mat4 mv_matrix;	 
uniform mat4 proj_matrix;
uniform float uTime;
layout (binding=0) uniform sampler3D s;

void main(void)
{	
                vec3 coord = (originalPosition/2.0+.5 )+ vec3(uTime * 0.01, uTime * 0.007, uTime * 0.013);
	fragColor = texture(s, coord);
}
