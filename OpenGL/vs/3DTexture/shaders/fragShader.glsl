#version 430

in vec2 tc;
in vec3 originalPosition;
out vec4 fragColor;
uniform float d;
uniform float t;
layout (binding = 0) uniform sampler3D noiseTex;

void main(void)
{
    //vec3 coord = originalPosition / 2.0 + 0.5;
    //fragColor = texture(noiseTex, coord);
    //fragColor = texture(noiseTex,vec3(tc.x, tc.y, d));
    float noise = texture(noiseTex,originalPosition/2.0+.5).x;
    if (noise > t)
	{ fragColor = texture(noiseTex,vec3(tc.x, tc.y, d));
	}
	else
	{ discard;
	}
}
