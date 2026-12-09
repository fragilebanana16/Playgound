#version 430
// ---------------------------------------------------------------------------
//  Noise gallery
//
//  Every function below is short on purpose - the goal is to be able to read
//  it.  u_mode picks which one is drawn, u_scale is the zoom and u_octaves is
//  the number of layers used by fBm / domain warping.
// ---------------------------------------------------------------------------

uniform vec2  u_resolution;
uniform float u_time;
uniform float u_scale;
uniform int   u_octaves;
uniform int   u_mode;
uniform int   u_color;

out vec4 fragColor;

// ---------------------------------------------------------------------------
//  1. hash - turn a lattice point into a random number
// ---------------------------------------------------------------------------
float hash1(vec2 p)
{
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

// random direction in [-1, 1] x [-1, 1]
vec2 hash2(vec2 p)
{
    return vec2(hash1(p), hash1(p + 41.7)) * 2.0 - 1.0;
}

// ---------------------------------------------------------------------------
//  2. value noise
//     One random value per lattice point, smoothly blended in between.
// ---------------------------------------------------------------------------
float valueNoise(vec2 p)
{
    vec2 i = floor(p);                     // cell corner
    vec2 f = fract(p);                     // position inside the cell
    vec2 u = f * f * (3.0 - 2.0 * f);      // smoothstep curve

    float a = hash1(i + vec2(0.0, 0.0));
    float b = hash1(i + vec2(1.0, 0.0));
    float c = hash1(i + vec2(0.0, 1.0));
    float d = hash1(i + vec2(1.0, 1.0));

    return mix(mix(a, b, u.x),            // blend along x
               mix(c, d, u.x), u.y);      // then along y
}

// ---------------------------------------------------------------------------
//  3. gradient noise (Perlin)
//     Same lattice, but every corner gets a random *direction*.  The value is
//     the dot product with the vector from that corner to the sample point.
// ---------------------------------------------------------------------------
float gradientNoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);

    float a = dot(hash2(i + vec2(0.0, 0.0)), f - vec2(0.0, 0.0));
    float b = dot(hash2(i + vec2(1.0, 0.0)), f - vec2(1.0, 0.0));
    float c = dot(hash2(i + vec2(0.0, 1.0)), f - vec2(0.0, 1.0));
    float d = dot(hash2(i + vec2(1.0, 1.0)), f - vec2(1.0, 1.0));

    return mix(mix(a, b, u.x),
               mix(c, d, u.x), u.y);
}

// ---------------------------------------------------------------------------
//  4. cellular noise (Voronoi)
//     Distance to the nearest random point of the 3x3 neighbouring cells.
// ---------------------------------------------------------------------------
float voronoi(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    float d = 1.0;

    for (int y = -1; y <= 1; y++)
    for (int x = -1; x <= 1; x++)
    {
        vec2 g = vec2(float(x), float(y));
        vec2 o = hash2(i + g) * 0.5 + 0.5;   // point inside that cell
        d = min(d, length(g + o - f));
    }

    return d;
}

// ---------------------------------------------------------------------------
//  5. fractal sum (fBm)
//     Add several octaves: big octaves give the shape, small ones the detail.
// ---------------------------------------------------------------------------
float fbm(vec2 p, int gradient)
{
    float sum  = 0.0;
    float amp  = 0.5;
    float freq = 1.0;

    for (int i = 0; i < 8; i++)
    {
        if (i >= u_octaves)
            break;

        if (gradient == 1)
            sum += amp * gradientNoise(p * freq);
        else
            sum += amp * valueNoise(p * freq);

        freq *= 2.0;
        amp  *= 0.5;
    }

    // gradient noise is in [-1,1], value noise is in [0,1]
    return (gradient == 1) ? sum * 0.5 + 0.5 : sum;
}

// ---------------------------------------------------------------------------
//  6. domain warping
//     Use noise to bend the input of another noise - instant organic look.
// ---------------------------------------------------------------------------
float warp(vec2 p)
{
    vec2 q = vec2(fbm(p, 1), fbm(p + vec2(5.2, 1.3), 1));
    return fbm(p + 4.0 * q, 1);
}

// ---------------------------------------------------------------------------
//  main
// ---------------------------------------------------------------------------
// three-stop gradient: deep blue -> teal -> sand
vec3 palette(float t)
{
    vec3 col = mix(vec3(0.03, 0.06, 0.12),
                   vec3(0.10, 0.45, 0.55), smoothstep(0.00, 0.55, t));

    return mix(col,
               vec3(0.95, 0.85, 0.60), smoothstep(0.50, 1.00, t));
}

void main()
{
    // centred coordinates so the pattern is not stretched by the window
    vec2 uv = (gl_FragCoord.xy - 0.5 * u_resolution.xy) / u_resolution.y;
    vec2 p  = uv * u_scale + u_time * 0.2;

    float n = 0.0;

    if      (u_mode == 0) n = valueNoise(p);
    else if (u_mode == 1) n = gradientNoise(p) * 0.5 + 0.5;
    else if (u_mode == 2) n = fbm(p, 1);
    else if (u_mode == 3) n = fbm(p, 0);
    else if (u_mode == 4) n = voronoi(p);
    else if (u_mode == 5) n = warp(p);

    // plain grayscale is best for studying the raw values
    vec3 color = vec3(n);

    if (u_color == 1)
        color = palette(n);

    fragColor = vec4(color, 1.0);
}
