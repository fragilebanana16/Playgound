// ShaderLive - fragment shader body
//
// The tool prepends these three lines automatically:
//   #version 430
//   out vec4 fragColor;
//   #define gl_FragColor fragColor
//
// So Book of Shaders snippets can be pasted here unchanged.

uniform vec2  u_resolution;
uniform vec2  u_mouse;
uniform float u_time;

void main()
{
    vec2 st = gl_FragCoord.xy / u_resolution.xy;
    vec3 color = vec3(st.x, st.y, abs(sin(u_time)));
    gl_FragColor = vec4(color, 1.0);
}
