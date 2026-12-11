#pragma once

namespace wallpaper_extra {

  inline constexpr char kTilesFragment[] = R"(
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;
const float PI = 3.14159265;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float easeInOut(float t) {
    return t * t * (3.0 - 2.0 * t);
}

float spread(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 aspect = vec2(u_aspectRatio, 1.0);
    vec2 p = (uv - center) * aspect;
    float reach = 0.0;
    reach = max(reach, length(center * aspect));
    reach = max(reach, length((center - vec2(1.0, 0.0)) * aspect));
    reach = max(reach, length((center - vec2(0.0, 1.0)) * aspect));
    reach = max(reach, length((center - vec2(1.0, 1.0)) * aspect));
    return length(p) / max(reach, 0.0001);
}

void main() {
    vec2 uv = v_texcoord;
    vec2 n = vec2(12.0, max(1.0, floor(12.0 / max(u_aspectRatio, 0.001) + 0.5)));
    vec2 cell = floor(uv * n);
    vec2 f = fract(uv * n) - 0.5;
    float delay = spread((cell + 0.5) / n) * 0.6 + hash(cell) * 0.08;
    float lp = easeInOut(clamp((u_progress - delay) / 0.32, 0.0, 1.0));
    float ang = PI * lp;
    float w = abs(cos(ang)) * 0.5;
    float gap = 0.7 * sin(ang);
    vec3 base = mix(texFrom(uv).rgb, texTo(uv).rgb, gap);

    if (abs(f.x) >= w) {
        gl_FragColor = vec4(base, 1.0);
    } else {
        vec2 su = (cell + 0.5 + vec2(f.x * 0.5 / max(w, 0.001), f.y)) / n;
        vec4 c = lp < 0.5 ? texFrom(su) : texTo(su);
        vec3 tile = c.rgb * (0.55 + 0.45 * abs(cos(ang)));
        gl_FragColor = vec4(mix(tile, base, gap), 1.0);
    }
}
)";

  inline constexpr char kSakuraFragment[] = R"(
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;
const float PI = 3.14159265;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

float easeInOut(float t) {
    return t * t * (3.0 - 2.0 * t);
}

float spread(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 aspect = vec2(u_aspectRatio, 1.0);
    vec2 p = (uv - center) * aspect;
    float reach = 0.0;
    reach = max(reach, length(center * aspect));
    reach = max(reach, length((center - vec2(1.0, 0.0)) * aspect));
    reach = max(reach, length((center - vec2(0.0, 1.0)) * aspect));
    reach = max(reach, length((center - vec2(1.0, 1.0)) * aspect));
    return length(p) / max(reach, 0.0001);
}

vec2 outward(vec2 uv) {
    vec2 aspect = vec2(max(u_aspectRatio, 0.001), 1.0);
    vec2 d = (uv - vec2(u_centerX, u_centerY)) * aspect;
    return length(d) > 0.0001 ? normalize(d) / aspect : vec2(0.0, -1.0);
}

void main() {
    vec2 uv = v_texcoord;
    float e = easeInOut(u_progress);
    float s = spread(uv);
    float f = mix(-0.35, 1.35, e);
    float edge = s + (noise(uv * vec2(u_aspectRatio, 1.0) * 8.0) - 0.5) * 0.12;
    vec4 base = edge < f ? texTo(uv) : texFrom(uv);
    vec2 wind = outward(uv) * vec2(u_aspectRatio, 1.0);
    wind = length(wind) > 0.0 ? normalize(wind) : vec2(1.0, 0.0);
    vec2 p = uv * vec2(u_aspectRatio, 1.0) * 7.0 - wind * u_progress * 6.0;
    p.y += sin(u_progress * 6.0 + p.x * 0.5) * 0.3;
    vec2 cell = floor(p);
    vec2 fp = fract(p) - 0.5;
    float h = hash(cell);
    vec2 off = (vec2(hash(cell + 1.3), hash(cell + 2.7)) - 0.5) * 0.5;
    float rotation = hash(cell + 4.1) * 6.28 + u_progress * 5.0 * (h - 0.5);
    float cs = cos(rotation);
    float sn = sin(rotation);
    vec2 lp = vec2(cs * (fp - off).x - sn * (fp - off).y, sn * (fp - off).x + cs * (fp - off).y);
    float size = 0.22 + 0.14 * hash(cell + 5.5);
    vec2 q = lp / vec2(size, size * 0.62);
    float d = length(q);
    float shape = (1.0 - smoothstep(0.85, 1.0, d)) * (1.0 - (1.0 - smoothstep(0.0, 0.2, abs(q.y))) * smoothstep(0.7, 1.0, q.x));
    float dense = exp(-pow((s - f) / 0.3, 2.0)) * pow(max(sin(PI * e), 0.0), 0.5);
    float a = shape * step(1.0 - dense, h);
    vec3 pink = mix(vec3(1.0, 0.8, 0.87), vec3(1.0, 0.56, 0.7), clamp(q.x * 0.5 + 0.5, 0.0, 1.0)) * (0.85 + 0.15 * (1.0 - d));
    gl_FragColor = vec4(mix(base.rgb, pink, clamp(a, 0.0, 1.0)), 1.0);
}
)";

  inline constexpr char kDatamoshFragment[] = R"(
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;
vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

float spread(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 aspect = vec2(u_aspectRatio, 1.0);
    vec2 p = (uv - center) * aspect;
    float reach = 0.0;
    reach = max(reach, length(center * aspect));
    reach = max(reach, length((center - vec2(1.0, 0.0)) * aspect));
    reach = max(reach, length((center - vec2(0.0, 1.0)) * aspect));
    reach = max(reach, length((center - vec2(1.0, 1.0)) * aspect));
    return length(p) / max(reach, 0.0001);
}

void main() {
    vec2 uv = v_texcoord;
    vec2 screen = vec2(u_screenWidth, u_screenHeight);
    vec2 px = uv * screen;
    vec2 blk = floor(px / 16.0);
    float tb = noise(blk * 0.09) * 0.42 + hash(blk * 0.37) * 0.1 + spread((blk + 0.5) * 16.0 / screen) * 0.33 + 0.08;

    if (u_progress > tb + 0.1 || u_progress > 0.97) {
        gl_FragColor = vec4(texTo(uv).rgb, 1.0);
    } else if (u_progress < tb - 0.22 || u_progress < 0.02) {
        gl_FragColor = vec4(texFrom(uv).rgb, 1.0);
    } else {
        vec2 mv = (vec2(noise(blk * 0.12 + 1.7), noise(blk * 0.12 + 9.2)) - 0.5) * 2.0;
        mv = mv / max(length(mv), 0.2) * 0.25;
        float drag = smoothstep(tb - 0.22, tb + 0.1, u_progress);
        vec4 c = vec4(0.0);
        for (int i = 0; i < 4; i++) {
            c += texFrom(uv - mv * drag * (0.4 + 0.2 * float(i)));
        }
        c *= 0.25;
        vec4 n = texTo(uv - mv * drag * 0.1);
        c = mix(c, n, smoothstep(0.35, 1.0, drag) * 0.7);
        c.rgb = floor(c.rgb * 7.0 + 0.5) / 7.0;
        gl_FragColor = vec4(c.rgb, 1.0);
    }
}
)";

  inline constexpr char kCorruptFragment[] = R"(
vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

void main() {
    float frame = floor(u_progress * 14.0);
    float y = v_texcoord.y * u_screenHeight;
    float size = 4.0 * floor(mix(1.0, 10.0, pow(hash(vec2(floor(y / 64.0), frame)), 2.0)));
    float band = floor(y / size);
    float r = u_progress > 0.03 && u_progress < 0.97 ? hash(vec2(band, frame * 1.37)) : 0.0;
    bool next = hash(vec2(band * 3.1, frame)) < smoothstep(0.05, 0.95, u_progress);
    if (u_progress > 0.97) {
        next = true;
    }
    vec2 su = v_texcoord;
    if (r > 0.55) {
        su.x += floor((hash(vec2(band, frame + 9.0)) - 0.5) * 24.0) * 8.0 / u_screenWidth;
    }
    if (r > 0.85) {
        float x = su.x * u_screenWidth;
        su.x = (floor(x / 64.0) * 64.0 + mod(x, 16.0)) / u_screenWidth;
    }
    vec4 c = next ? texTo(su) : texFrom(su);
    float k = hash(vec2(band, frame + 3.0));
    if (r > 0.72) {
        if (k < 0.3) {
            c.rgb = c.brg;
        } else if (k < 0.45) {
            c.rgb = vec3(c.a) - c.rgb;
        } else if (k < 0.65) {
            c.rgb = floor(c.rgb * 3.0 + 0.5) / 3.0;
        }
    }
    if (r > 0.975) {
        float x0 = hash(vec2(band, frame + 5.0));
        if (v_texcoord.x > x0 && v_texcoord.x < x0 + 0.04 + 0.16 * k) {
            c.rgb = mix(vec3(1.0), vec3(0.1, 1.0, 0.45), step(0.6, k));
        }
    }
    gl_FragColor = vec4(c.rgb, 1.0);
}
)";

}
