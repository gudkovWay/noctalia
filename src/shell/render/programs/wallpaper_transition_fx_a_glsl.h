#pragma once

namespace wallpaper_extra {

  inline constexpr char kBurnFragment[] = R"(
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, uv, u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, uv, u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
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
    return mix(
        mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x),
        mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x),
        u.y
    );
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; i++) {
        v += a * noise(p);
        p = p * 2.03 + 17.1;
        a *= 0.5;
    }
    return v;
}

float reach(vec2 p, float aspect) {
    vec2 a = vec2(aspect, 1.0);
    return max(
        max(length(p * a), length((p - vec2(1.0, 0.0)) * a)),
        max(length((p - vec2(0.0, 1.0)) * a), length((p - vec2(1.0)) * a))
    );
}

float spread(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 d = (uv - center) * vec2(u_aspectRatio, 1.0);
    return length(d) / reach(center, u_aspectRatio);
}


void main() {
    vec2 uv = v_texcoord;
    float n = clamp((fbm(uv * vec2(u_aspectRatio, 1.0) * 3.0) - 0.3) / 0.4, 0.0, 1.0);
    n = mix(n, spread(uv), 0.4);
    float th = mix(0.05, 0.95, u_progress) * 1.3 - 0.15;
    float d = th - n;
    float w = 0.04;
    float m = smoothstep(0.0, 0.012, d);
    float charred = d < 0.0 ? (1.0 - smoothstep(0.0, w * 2.0, -d)) * 0.9 : 0.0;
    vec3 oldRgb = texFrom(clamp(uv, 0.0, 1.0)).rgb * (1.0 - charred);
    vec3 rgb = mix(oldRgb, texTo(clamp(uv, 0.0, 1.0)).rgb, m);
    float rim = (1.0 - smoothstep(0.0, w, abs(d - 0.006)))
        * step(0.001, u_progress) * step(u_progress, 0.999);
    vec3 hot = vec3(1.0) * rim * 1.2 + vec3(1.0, 0.95, 0.85) * pow(rim, 6.0) * 0.9;
    gl_FragColor = vec4(rgb + hot, 1.0);
}
)";

  inline constexpr char kGlitchFragment[] = R"(
const float PI = 3.14159265;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, uv, u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, uv, u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float hash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

vec4 glitchSample(vec2 uv, bool next, float ca) {
    vec2 sampleUv = clamp(uv, 0.0, 1.0);
    vec4 g;
    float r;
    float b;
    if (next) {
        g = texTo(sampleUv);
        r = texTo(clamp(sampleUv + vec2(ca, 0.0), 0.0, 1.0)).r;
        b = texTo(clamp(sampleUv - vec2(ca, 0.0), 0.0, 1.0)).b;
    } else {
        g = texFrom(sampleUv);
        r = texFrom(clamp(sampleUv + vec2(ca, 0.0), 0.0, 1.0)).r;
        b = texFrom(clamp(sampleUv - vec2(ca, 0.0), 0.0, 1.0)).b;
    }
    return vec4(r, g.g, b, g.a);
}

void main() {
    vec2 uv = v_texcoord;
    float amp = pow(sin(PI * u_progress), 0.6);
    float k = floor(u_progress * 22.0);
    float rows = mix(6.0, 38.0, hash(vec2(k, 3.7)));
    float band = floor(uv.y * rows);
    float rb = hash(vec2(band, k));
    float shift = (rb - 0.5) * 0.22 * amp * step(0.5, rb);
    vec2 blk = floor(uv * vec2(7.0, 15.0) + k * 1.3);
    float rk = hash(blk + k);
    shift += step(0.88, rk) * (hash(blk * 1.7) - 0.5) * 0.3 * amp;
    bool next = hash(vec2(band * 7.13, k + 0.5)) < smoothstep(0.08, 0.9, u_progress);
    if (rk > 0.94) {
        next = !next;
    }
    if (u_progress > 0.96) {
        next = true;
    }
    if (u_progress < 0.03) {
        next = false;
    }
    vec2 sampleUv = vec2(uv.x + shift, uv.y);
    vec4 c = glitchSample(sampleUv, next, 0.014 * amp);
    float line = step(0.5, fract(uv.y * u_screenHeight / 3.0));
    c.rgb *= 1.0 - 0.18 * amp * line;
    if (rb > 0.93) {
        c.rgb = mix(c.rgb, vec3(1.0), 0.55 * amp);
    }
    gl_FragColor = vec4(c.rgb, 1.0);
}
)";

  inline constexpr char kCurlFragment[] = R"(
uniform float u_direction;

const float PI = 3.14159265;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, uv, u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, uv, u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float easeInOut(float t) {
    return t * t * (3.0 - 2.0 * t);
}

vec3 axisVector() {
    if (u_direction < 0.5) {
        return vec3(1.0, 0.0, 0.0);
    }
    if (u_direction < 1.5) {
        return vec3(-1.0, 0.0, 1.0);
    }
    if (u_direction < 2.5) {
        return vec3(0.0, 1.0, 0.0);
    }
    return vec3(0.0, -1.0, 1.0);
}

bool horizontal() {
    return abs(axisVector().x) > 0.5;
}

float along(vec2 uv) {
    vec3 axis = axisVector();
    return axis.x * uv.x + axis.y * uv.y + axis.z;
}

float across(vec2 uv) {
    return horizontal() ? uv.y : uv.x;
}

vec2 uvAt(float s, float q) {
    vec3 axis = axisVector();
    return horizontal() ? vec2((s - axis.z) / axis.x, q) : vec2(q, (s - axis.z) / axis.y);
}

vec4 dimFrom(vec2 uv, float k) {
    return vec4(texFrom(clamp(uv, 0.0, 1.0)).rgb * (1.0 - k), 1.0);
}

void main() {
    vec2 uv = v_texcoord;
    float q = across(uv);
    float k = 0.25;
    float radius = 0.07;
    float u = along(uv) + k * (q - 0.5);
    float e0 = k * (q - 0.5);
    float c = mix(-k * 0.5, 1.0 + k * 0.5 + radius + 0.02, easeInOut(u_progress));
    vec3 paper = vec3(0.95, 0.95, 0.93);
    vec3 rgb;

    if (u >= c) {
        float sf = 2.0 * c - u - PI * radius;
        if (sf >= e0 && c > e0 + PI * radius) {
            vec2 fu = clamp(uvAt(sf - e0, q), 0.0, 1.0);
            vec3 back = mix(texFrom(fu).rgb, paper, 0.8);
            float edge = smoothstep(0.0, 0.01, sf - e0);
            rgb = mix(dimFrom(uv, 0.4).rgb, back * 0.97, edge);
        } else {
            float uf = 2.0 * c - PI * radius - e0;
            float shadow = u > uf && c > e0 + PI * radius ? 0.35 * exp(-(u - uf) * 40.0) : 0.0;
            rgb = dimFrom(uv, shadow).rgb;
        }
    } else if (u > c - radius) {
        float a = clamp((c - u) / radius, 0.0, 1.0);
        float up = PI - asin(a);
        float su = c - radius * up;
        if (su >= e0) {
            vec2 fu = clamp(uvAt(su - e0, q), 0.0, 1.0);
            vec3 back = mix(texFrom(fu).rgb, paper, 0.8);
            rgb = back * (0.7 - 0.3 * cos(up));
        } else {
            float lo = asin(a);
            float sl = c - radius * lo;
            if (sl >= e0) {
                vec2 fu = clamp(uvAt(sl - e0, q), 0.0, 1.0);
                rgb = texFrom(fu).rgb * (0.55 + 0.45 * cos(lo));
            } else {
                float shadow = 0.5 * exp(-max(0.0, c - radius - u) * 22.0)
                    * step(e0 + 0.001, c) * (1.0 - smoothstep(0.85, 1.0, u_progress));
                rgb = texTo(clamp(uv, 0.0, 1.0)).rgb * (1.0 - shadow);
            }
        }
    } else {
        float shadow = 0.5 * exp(-max(0.0, c - radius - u) * 22.0)
            * step(e0 + 0.001, c) * (1.0 - smoothstep(0.85, 1.0, u_progress));
        rgb = texTo(clamp(uv, 0.0, 1.0)).rgb * (1.0 - shadow);
    }

    gl_FragColor = vec4(rgb, 1.0);
}
)";

  inline constexpr char kTearFragment[] = R"(
uniform float u_direction;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, uv, u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, uv, u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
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
    return mix(
        mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x),
        mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x),
        u.y
    );
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 5; i++) {
        v += a * noise(p);
        p = p * 2.03 + 17.1;
        a *= 0.5;
    }
    return v;
}

vec3 axisVector() {
    if (u_direction < 0.5) {
        return vec3(1.0, 0.0, 0.0);
    }
    if (u_direction < 1.5) {
        return vec3(-1.0, 0.0, 1.0);
    }
    if (u_direction < 2.5) {
        return vec3(0.0, 1.0, 0.0);
    }
    return vec3(0.0, -1.0, 1.0);
}

bool horizontal() {
    return abs(axisVector().x) > 0.5;
}

float along(vec2 uv) {
    vec3 axis = axisVector();
    return axis.x * uv.x + axis.y * uv.y + axis.z;
}

float across(vec2 uv) {
    return horizontal() ? uv.y : uv.x;
}

bool inside(vec2 uv) {
    return uv.x >= 0.0 && uv.y >= 0.0 && uv.x <= 1.0 && uv.y <= 1.0;
}

float tearAt(float q) {
    return 0.5 + 0.05 * (fbm(vec2(q * 5.0, 1.3)) - 0.5)
        + 0.012 * (noise(vec2(q * 90.0, 7.7)) - 0.5);
}

vec4 tearHalf(vec2 p, float side, float e) {
    vec3 axis = axisVector();
    vec2 dir = axis.xy * side;
    vec2 extent = vec2(u_screenWidth, u_screenHeight);
    float len = horizontal() ? extent.x : extent.y;
    vec2 drop = horizontal() ? vec2(0.0, extent.y * 0.25 * e * e) : vec2(0.0);
    vec2 move = dir * 1.1 * e * len + drop;
    float ang = 0.32 * e * ((dir.x + dir.y) >= 0.0 ? 1.0 : -1.0);
    vec2 pivot = extent * 0.5;
    vec2 d = p - pivot - move;
    float cs = cos(-ang);
    float sn = sin(-ang);
    vec2 p0 = vec2(cs * d.x - sn * d.y, sn * d.x + cs * d.y) + pivot;
    vec2 uv0 = p0 / extent;
    float into = (along(uv0) - tearAt(across(uv0))) * side;
    return vec4(uv0, into, inside(uv0) && into >= 0.0 ? 1.0 : -1.0);
}

void main() {
    float e = pow(u_progress, 2.2);
    vec2 extent = vec2(u_screenWidth, u_screenHeight);
    vec2 p = v_texcoord * extent;
    vec3 paper = vec3(0.96, 0.95, 0.92);
    float seam = smoothstep(0.0, 0.04, e);
    vec3 rgb = texTo(clamp(v_texcoord, 0.0, 1.0)).rgb;
    bool foundHalf = false;

    for (int i = 0; i < 2; i++) {
        float side = i == 0 ? -1.0 : 1.0;
        vec4 h = tearHalf(p, side, e);
        if (!foundHalf && h.w > 0.0) {
            float fiber = 0.004 + 0.006 * noise(vec2(across(h.xy) * 220.0, float(i) * 9.0));
            rgb = h.z < fiber * seam ? paper : texFrom(clamp(h.xy, 0.0, 1.0)).rgb;
            foundHalf = true;
        }
    }

    if (!foundHalf) {
        float shadow = 0.0;
        vec2 off = vec2(10.0, 16.0) * e;
        for (int i = 0; i < 2; i++) {
            float side = i == 0 ? -1.0 : 1.0;
            shadow = max(shadow, tearHalf(p - off, side, e).w > 0.0 ? 0.45 : 0.0);
        }
        rgb *= 1.0 - shadow * seam;
    }

    gl_FragColor = vec4(rgb, 1.0);
}
)";

}
