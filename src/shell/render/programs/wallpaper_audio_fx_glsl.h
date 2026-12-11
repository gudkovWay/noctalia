#pragma once

namespace wallpaper_audio_fx {

  // Single-pass GLES2 audio-reactive wallpaper shader ported from quickshell-dots
  // (WallpaperFx.qml + wallfx.frag + GlowOverlay.qml). Runs in one fullscreen draw
  // without auxiliary FBOs or extra Wayland surfaces.
  constexpr char kAudioFxFragment[] = R"(
uniform float u_fxZoom;
uniform vec2 u_fxShake;
uniform float u_fxBlur;
uniform float u_fxPulse;
uniform float u_fxVhs;
uniform float u_fxRgb;
uniform float u_fxHue;
uniform float u_fxHueMix;
uniform float u_fxSat;
uniform float u_fxContrast;
uniform float u_fxTime;
uniform vec2 u_fxCenter;
uniform vec4 u_fxRippleAges;
uniform vec4 u_fxRippleAmps;
uniform float u_fxGlowStrength;
uniform float u_fxGlowSize;
uniform vec4 u_fxGlowColor;

const float kRippleLife = 1.4;

float fxHash(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

vec4 fxSample(vec2 uv) {
    return sampleSource(u_source1, clamp(uv, 0.0, 1.0), u_imageWidth1, u_imageHeight1, u_sourceKind1, u_sourceColor1);
}

void main() {
    vec2 res = max(vec2(u_screenWidth, u_screenHeight), vec2(1.0));
    vec2 px = 1.0 / res;

    // Bass zoom + shake overscan + kick shake displacement
    float scale = max(1.0, 1.0 + u_fxZoom);
    vec2 uv = (v_texcoord - 0.5) / scale + 0.5 + u_fxShake;

    float shine = 0.0;

    // Kick ripples radiating outward from u_fxCenter
    if (dot(abs(u_fxRippleAmps), vec4(1.0)) > 0.0001) {
        vec2 d = (uv - u_fxCenter) * res;
        float dist = length(d);
        vec2 dir = d / max(dist, 1.0);
        float push = 0.0;
        for (int i = 0; i < 4; i++) {
            float age = (i == 0) ? u_fxRippleAges.x :
                        (i == 1) ? u_fxRippleAges.y :
                        (i == 2) ? u_fxRippleAges.z : u_fxRippleAges.w;
            float amp = (i == 0) ? u_fxRippleAmps.x :
                        (i == 1) ? u_fxRippleAmps.y :
                        (i == 2) ? u_fxRippleAmps.z : u_fxRippleAmps.w;
            if (age < 0.0 || age > kRippleLife || amp <= 0.0001) {
                continue;
            }
            float r = age * res.y * 0.9;
            float x = (dist - r) / (res.y * 0.05);
            float env = exp(-x * x * 1.5);
            float fall = pow(1.0 - age / kRippleLife, 2.0) * smoothstep(0.0, 0.08, age);
            push += env * sin(x * 2.5) * amp * fall;
            shine += env * max(0.0, sin(x * 2.5)) * fall * amp / 40.0;
        }
        uv -= dir * push * px;
    }

    // VHS tape horizontal wobble + rolling tracking band
    if (u_fxVhs > 0.0001) {
        float line = floor(uv.y * res.y * 0.5);
        float wob = sin(uv.y * 40.0 + u_fxTime * 6.0) * 0.6 + sin(uv.y * 170.0 - u_fxTime * 11.0) * 0.4;
        float band = fract(uv.y * 0.8 - u_fxTime * 0.09);
        float track = smoothstep(0.0, 0.015, band) * (1.0 - smoothstep(0.015, 0.05, band));
        uv.x += (wob * 1.5 + track * (fxHash(vec2(line, floor(u_fxTime * 30.0))) - 0.5) * 14.0) * u_fxVhs * px.x;
    }

    // Base sample with optional 12-tap Vogel disk kick blur (zero extra FBO)
    vec4 c = fxSample(uv);
    if (u_fxBlur > 0.05) {
        vec4 acc = c;
        float wsum = 1.0;
        for (int i = 0; i < 12; i++) {
            float fi = float(i);
            float r = sqrt((fi + 0.5) / 12.0) * u_fxBlur;
            float a = fi * 2.39996323;
            vec2 off = vec2(cos(a), sin(a)) * r * px;
            float w = 1.0 - (fi / 16.0);
            acc += fxSample(uv + off) * w;
            wsum += w;
        }
        c = acc / wsum;
    }

    if (u_fxVhs > 0.0001) {
        vec2 o = vec2(2.5 * u_fxVhs * px.x, 0.0);
        c.r = fxSample(uv + o).r;
        c.b = fxSample(uv - o).b;
    }

    if (u_fxRgb > 0.0001) {
        vec2 d = uv - 0.5;
        float l = length(d);
        vec2 o = d / max(l, 0.0001) * u_fxRgb * 4.0 * l * l * px;
        c.r = fxSample(uv + o).r;
        c.gb = fxSample(uv - o).gb;
    }

    if (u_fxSat > 0.0001) {
        float l = dot(c.rgb, vec3(0.299, 0.587, 0.114));
        float hi = max(c.r, max(c.g, c.b));
        float s = (hi - min(c.r, min(c.g, c.b))) / max(hi, 0.0001);
        c.rgb = clamp(mix(vec3(l), c.rgb, 1.0 + u_fxSat * 0.7 * (1.0 - s)), 0.0, 1.0);
    }

    if (u_fxContrast > 0.0001) {
        float l = dot(c.rgb, vec3(0.299, 0.587, 0.114));
        float k = u_fxContrast * mix(1.0, 0.3, smoothstep(0.5, 1.0, l));
        float lt = mix(l, l * l * (3.0 - 2.0 * l), k);
        vec3 bright = c.rgb * lt / max(l, 0.0001);
        bright /= max(1.0, max(bright.r, max(bright.g, bright.b)));
        vec3 spread = clamp(mix(c.rgb, c.rgb * c.rgb * (3.0 - 2.0 * c.rgb), k), 0.0, 1.0);
        c.rgb = mix(bright, spread, 0.33);
    }

    c.rgb += shine * 0.25;

    if (u_fxPulse > 0.0001) {
        vec3 f = c.rgb * min(1.0 + u_fxPulse * 0.15, 1.3);
        f /= max(1.0, max(f.r, max(f.g, f.b)));
        float chroma = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
        float l = dot(f, vec3(0.299, 0.587, 0.114));
        c.rgb = clamp(mix(vec3(l), f, 1.0 + min(u_fxPulse, 2.0) * 0.2 * (1.0 - chroma)), 0.0, 1.0);
    }

    if (u_fxHueMix > 0.0001) {
        vec3 k = vec3(0.57735);
        float s = sin(u_fxHue);
        float co = cos(u_fxHue);
        vec3 r = c.rgb * co + cross(k, c.rgb) * s + k * dot(k, c.rgb) * (1.0 - co);
        c.rgb = mix(c.rgb, r, u_fxHueMix);
    }

    if (u_fxVhs > 0.0001) {
        float scan = 0.5 + 0.5 * sin(v_texcoord.y * res.y * 2.094);
        c.rgb *= 1.0 - scan * 0.12 * min(u_fxVhs, 1.5);
        c.rgb += (fxHash(v_texcoord * res + fract(u_fxTime * 7.3) * 91.0) - 0.5) * 0.07 * u_fxVhs;
    }

    // Accent edge glow (matches GlowOverlay "around" four-edge soft gradient)
    if (u_fxGlowStrength > 0.0001) {
        float minDim = min(res.x, res.y);
        float depth = max(1.0, minDim * u_fxGlowSize * 0.5);
        float dx = min(v_texcoord.x * res.x, (1.0 - v_texcoord.x) * res.x);
        float dy = min(v_texcoord.y * res.y, (1.0 - v_texcoord.y) * res.y);
        float gx = clamp(1.0 - dx / depth, 0.0, 1.0);
        float gy = clamp(1.0 - dy / depth, 0.0, 1.0);
        float edge = clamp(gx + gy - gx * gy, 0.0, 1.0);
        float alpha = edge * u_fxGlowStrength * u_fxGlowColor.a;
        c.rgb = mix(c.rgb, u_fxGlowColor.rgb, alpha);
    }

    gl_FragColor = vec4(clamp(c.rgb, 0.0, 1.0), c.a);
}
)";

} // namespace wallpaper_audio_fx
