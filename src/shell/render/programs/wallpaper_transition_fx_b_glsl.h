#pragma once

namespace wallpaper_extra {

  inline constexpr char kRippleFragment[] = R"(
const float PI = 3.14159265;
uniform float u_centerX;
uniform float u_centerY;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

float farthestCornerDistance(vec2 p, vec2 extent) {
    return max(max(distance(p, vec2(0.0)), distance(p, vec2(extent.x, 0.0))),
               max(distance(p, vec2(0.0, extent.y)), distance(p, extent)));
}

vec4 rippleColor(vec2 uv) {
    vec2 extent = vec2(u_screenWidth, u_screenHeight);
    vec2 center = vec2(u_centerX, u_centerY) * extent;
    vec2 p = uv * extent;
    float d = distance(p, center);
    vec2 dir = d > 0.0 ? (p - center) / d : vec2(0.0);
    float w = 0.08 * length(extent);
    float farthest = farthestCornerDistance(center, extent);
    float radius = -(cos(PI * u_progress) - 1.0) * 0.5 * farthest + w;
    float x = (radius - d) / w;

    if (x >= 0.0) {
        float bump = x < 1.0 ? sin(x * PI) : 0.0;
        float rings = sin(d * 0.045 - u_progress * 18.0) * 6.0 * (1.0 - u_progress);
        vec2 sampleUv = (p - dir * (bump * 0.4 * w + rings)) / extent;
        vec4 c = texTo(sampleUv);
        float shine = bump * bump * 0.35;
        return vec4(c.rgb + vec3(1.0) * shine * c.a, c.a);
    }

    float y = -x;
    float bump = y < 0.6 ? sin(y / 0.6 * PI) * (1.0 - y / 0.6) * smoothstep(0.0, 0.1, u_progress) : 0.0;
    return texFrom((p + dir * bump * 0.25 * w) / extent);
}

void main() {
    vec4 fromColor = rippleColor(v_texcoord);
    vec4 otherColor = u_progress < 0.5
        ? texTo(v_texcoord)
        : texFrom(v_texcoord);
    gl_FragColor = vec4(clamp(fromColor.rgb + otherColor.rgb * (1.0 - fromColor.a), 0.0, 1.0), 1.0);
}
)";

  inline constexpr char kSignalFragment[] = R"(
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
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

vec4 signalSample(vec2 uv, bool next) {
    return next ? texTo(uv) : texFrom(uv);
}

vec4 signalColor(vec2 uv) {
    float amp = pow(sin(PI * u_progress), 0.8);
    float frame = floor(u_progress * 30.0);
    float y = uv.y * u_screenHeight;
    float line = floor(y / 2.0);
    float r = hash(vec2(line, frame));

    float busy = step(0.62, noise(vec2(uv.y * 55.0, u_progress * 14.0)));
    float jitter = (r - 0.5) * 0.02 * busy;
    float tearBand = step(0.9, noise(vec2(uv.y * 9.0, floor(u_progress * 16.0) * 3.1)));
    float rip = tearBand * (hash(vec2(floor(uv.y * 9.0), frame)) - 0.5) * 0.18;
    vec2 sampleUv = vec2(uv.x + (jitter + rip) * amp, uv.y);

    if (r > 0.9 && amp > 0.2) {
        float run = 1.0 / mix(8.0, 40.0, hash(vec2(line, frame + 1.0)));
        sampleUv.x = floor(sampleUv.x / run) * run;
    }

    float order = hash(vec2(line * 1.7, frame * 0.5)) * 0.35
        + noise(vec2(uv.y * 6.0, floor(u_progress * 10.0))) * 0.65;
    bool next = order < smoothstep(0.08, 0.92, u_progress);
    if (u_progress > 0.97)
        next = true;
    if (u_progress < 0.02)
        next = false;

    vec2 ca = vec2(0.008 + 0.01 * noise(vec2(uv.y * 4.0, u_progress * 9.0)), 0.0015) * amp;
    vec4 g = signalSample(sampleUv, next);
    float red = signalSample(sampleUv + ca, next).r;
    float blue = signalSample(sampleUv - ca, next).b;
    vec4 c = vec4(red * g.a, g.g, blue * g.a, g.a);
    vec4 other = signalSample(sampleUv, !next);

    float grain = (hash(uv * vec2(u_screenWidth, u_screenHeight) + u_progress * 91.0) - 0.5) * 0.14 * amp;
    float scan = 1.0 - 0.1 * amp * step(0.5, fract(y / 2.0));
    float flicker = 1.0 + 0.12 * amp * (hash(vec2(frame, 5.3)) - 0.5);
    c.rgb = c.rgb * scan * flicker + grain * c.a;
    if (r > 0.985)
        c.rgb = mix(c.rgb, vec3(1.0) * c.a, 0.6 * amp);

    return vec4(clamp(c.rgb + other.rgb * (1.0 - c.a), 0.0, 1.0), 1.0);
}

void main() {
    gl_FragColor = signalColor(v_texcoord);
}
)";

  inline constexpr char kDustFragment[] = R"(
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
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

vec2 dustAspect() {
    return vec2(max(u_aspectRatio, 0.001), 1.0);
}

float dustReach(vec2 p) {
    vec2 aspect = dustAspect();
    return max(max(length(p * aspect), length((p - vec2(1.0, 0.0)) * aspect)),
               max(length((p - vec2(0.0, 1.0)) * aspect), length((p - vec2(1.0)) * aspect)));
}

float dustSpread(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 aspect = dustAspect();
    return length((uv - center) * aspect) / max(dustReach(center), 0.0001);
}

vec2 dustOutward(vec2 uv) {
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 aspect = dustAspect();
    vec2 d = (uv - center) * aspect;
    return length(d) > 0.0001 ? normalize(d) / aspect : vec2(0.0, -1.0);
}

float dustTime(vec2 q) {
    return mix(noise(q * dustAspect() * 6.0), dustSpread(q), 0.65) * 0.62;
}

float dustTravel(vec2 q) {
    float age = max(0.0, u_progress - dustTime(q));
    return age * age * 1.6;
}

vec4 blendOver(vec4 top, vec4 bottom) {
    return vec4(top.rgb + bottom.rgb * (1.0 - top.a), top.a + bottom.a * (1.0 - top.a));
}

vec4 dustColor(vec2 uv) {
    float t0 = dustTime(uv);
    vec4 base = u_progress < t0 ? texFrom(uv) : texTo(uv);
    vec2 aspect = dustAspect();
    vec2 wind = normalize(dustOutward(uv) * aspect + vec2(0.0, -0.45)) / aspect;

    vec2 q = uv;
    for (int i = 0; i < 6; i++)
        q = uv - wind * dustTravel(q);

    float age = u_progress - dustTime(q);
    float cell = 2.0;
    vec2 cq = floor(q * vec2(u_screenWidth, u_screenHeight) / cell);
    float grain = hash(cq);
    bool inside = q.x >= 0.0 && q.y >= 0.0 && q.x <= 1.0 && q.y <= 1.0;
    if (age > 0.0 && inside && grain > 0.45 + age * 0.9) {
        vec4 g = texFrom((cq + 0.5) * cell / vec2(u_screenWidth, u_screenHeight));
        float fade = 1.0 - smoothstep(0.15, 0.6, age);
        vec3 col = mix(g.rgb, vec3(1.0) * g.a, smoothstep(0.1, 0.5, age) * 0.25);
        base = blendOver(vec4(col * fade, g.a * fade), base);
    }

    vec4 other = u_progress < t0 ? texTo(uv) : texFrom(uv);
    return vec4(clamp(base.rgb + other.rgb * (1.0 - base.a), 0.0, 1.0), 1.0);
}

void main() {
    gl_FragColor = dustColor(v_texcoord);
}
)";

  inline constexpr char kKaleidoFragment[] = R"(
const float PI = 3.14159265;
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

vec4 kaleidoColor(vec2 uv) {
    vec2 aspect = vec2(max(u_aspectRatio, 0.001), 1.0);
    vec2 center = vec2(u_centerX, u_centerY);
    vec2 v = (uv - center) * aspect;
    float k = smoothstep(0.0, 0.7, sin(PI * u_progress));
    float segment = 2.0 * PI / 6.0;
    float angle = atan(v.y, v.x) + u_progress * 2.0;
    float foldedAngle = abs(mod(angle, segment) - segment * 0.5);
    vec2 kaleidoUv = center + vec2(cos(foldedAngle), sin(foldedAngle)) * length(v) * (1.0 - 0.25 * k) / aspect;
    vec2 sampleUv = clamp(mix(uv, kaleidoUv, k), 0.0, 1.0);
    float mixAmount = smoothstep(0.4, 0.6, u_progress);
    vec4 fromColor = texFrom(sampleUv);
    vec4 toColor = texTo(sampleUv);
    return vec4(mix(fromColor.rgb, toColor.rgb, mixAmount), 1.0);
}

void main() {
    gl_FragColor = kaleidoColor(v_texcoord);
}
)";

  inline constexpr char kRgbSplitFragment[] = R"(
const float PI = 3.14159265;
uniform float u_centerX;
uniform float u_centerY;
uniform float u_aspectRatio;

vec4 texFrom(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

vec4 texTo(vec2 uv) {
    return sampleSource(u_source2, clamp(uv, 0.0, 1.0), u_imageWidth2, u_imageHeight2, u_sourceKind2, u_sourceColor2);
}

vec2 rotate(vec2 v, float angle) {
    float cs = cos(angle);
    float sn = sin(angle);
    return vec2(cs * v.x - sn * v.y, sn * v.x + cs * v.y);
}

vec2 splitDirection(vec2 uv) {
    vec2 aspect = vec2(max(u_aspectRatio, 0.001), 1.0);
    vec2 d = (uv - vec2(u_centerX, u_centerY)) * aspect;
    return length(d) > 0.0 ? normalize(d) : vec2(1.0, 0.0);
}

vec4 rgbSplitColor(vec2 uv) {
    vec2 aspect = vec2(max(u_aspectRatio, 0.001), 1.0);
    float offset = pow(sin(PI * u_progress), 1.5) * 0.16;
    float mixAmount = smoothstep(0.42, 0.58, u_progress);
    vec2 d = splitDirection(uv);
    vec2 dr = d / aspect * offset;
    vec2 dg = rotate(d, 2.094) / aspect * offset;
    vec2 db = rotate(d, 4.189) / aspect * offset;

    vec4 fromRed = texFrom(clamp(uv + dr, 0.0, 1.0));
    vec4 fromGreen = texFrom(clamp(uv + dg, 0.0, 1.0));
    vec4 fromBlue = texFrom(clamp(uv + db, 0.0, 1.0));
    vec4 toRed = texTo(clamp(uv - dr, 0.0, 1.0));
    vec4 toGreen = texTo(clamp(uv - dg, 0.0, 1.0));
    vec4 toBlue = texTo(clamp(uv - db, 0.0, 1.0));

    vec3 fromColor = vec3(fromRed.r, fromGreen.g, fromBlue.b);
    vec3 toColor = vec3(toRed.r, toGreen.g, toBlue.b);
    return vec4(mix(fromColor, toColor, mixAmount), 1.0);
}

void main() {
    gl_FragColor = rgbSplitColor(v_texcoord);
}
)";

} // namespace wallpaper_extra
