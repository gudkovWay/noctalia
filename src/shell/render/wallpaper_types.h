#pragma once

#include "render/core/color.h"
#include "render/core/mat3.h"
#include "render/core/texture_handle.h"

#include <array>
#include <cstdint>

// Config-owned enum, forward-declared so this header does not pull in config_types.
enum class WallpaperTransition : std::uint8_t;

enum class WallpaperSourceKind : std::uint8_t {
  Image = 0,
  Color = 1,
};

struct TransitionParams {
  float direction = 0.0F;     // wipe: 0=left, 1=right, 2=up, 3=down
  float centerX = 0.5F;       // disc, honeycomb
  float centerY = 0.5F;       // disc, honeycomb
  float stripeCount = 12.0F;  // stripes
  float angle = 30.0F;        // stripes (degrees)
  float maxBlockSize = 64.0F; // pixelate
  float cellSize = 0.04F;     // honeycomb
  float smoothness = 0.5F;    // wipe, disc, stripes
  float aspectRatio = 1.777F; // disc, stripes, honeycomb (computed at render time)
};

// Geometry for the Span fill mode: a single wallpaper stretched across the whole
// multi-monitor desktop, with each output showing the portion that matches its
// position. All values are in the compositor's logical coordinate space; offset is
// this output's top-left relative to the desktop bounding-box origin. A zero total
// size means span geometry is unavailable and the shader falls back to Crop.
struct WallpaperSpanParams {
  float offsetX = 0.0F;
  float offsetY = 0.0F;
  float monitorWidth = 0.0F;
  float monitorHeight = 0.0F;
  float totalWidth = 0.0F;
  float totalHeight = 0.0F;

  bool operator==(const WallpaperSpanParams&) const = default;
};

// A source-aligned foreground mask applied after a desktop-widget surface is painted.
// surfaceOffset is the surface's top-left in output logical coordinates. The mask uses
// the same source dimensions and fill projection as its wallpaper.
struct WallpaperMaskDrawParams {
  TextureId texture;
  float surfaceWidth = 0.0F;
  float surfaceHeight = 0.0F;
  float surfaceOffsetX = 0.0F;
  float surfaceOffsetY = 0.0F;
  float outputWidth = 0.0F;
  float outputHeight = 0.0F;
  float imageWidth = 0.0F;
  float imageHeight = 0.0F;
  float fillMode = 0.0F;
  WallpaperSpanParams span{};

  bool operator==(const WallpaperMaskDrawParams&) const = default;
};

// One wallpaper source: either an image texture or a solid color, plus the
// source image's intrinsic size (used for aspect-correct fill modes).
struct WallpaperLayer {
  WallpaperSourceKind kind = WallpaperSourceKind::Image;
  TextureId texture;
  Color color = rgba(0.0F, 0.0F, 0.0F, 1.0F);
  float imageWidth = 0.0F;
  float imageHeight = 0.0F;
};

// Audio-reactive static wallpaper shader state (zoom, kick shake/blur, edge glow,
// ripples, pulse, VHS, RGB split, hue shift). When active is false, WallpaperProgram
// runs the regular transition/static shader with zero extra GPU cost.
struct WallpaperAudioFxParams {
  bool active = false;
  float zoom = 0.0F;
  float shakeX = 0.0F;
  float shakeY = 0.0F;
  float blur = 0.0F;
  float pulse = 0.0F;
  float vhs = 0.0F;
  float rgb = 0.0F;
  float hue = 0.0F;
  float hueMix = 0.0F;
  float sat = 0.0F;
  float contrast = 0.0F;
  float time = 0.0F;
  float centerX = 0.5F;
  float centerY = 0.5F;
  std::array<float, 4> rippleAges = {-1.0F, -1.0F, -1.0F, -1.0F};
  std::array<float, 4> rippleAmps = {0.0F, 0.0F, 0.0F, 0.0F};
  float glowStrength = 0.0F;
  float glowSize = 0.28F;
  Color glowColor = rgba(0.0F, 0.0F, 0.0F, 0.35F);

  bool operator==(const WallpaperAudioFxParams&) const = default;
};

// All inputs for a single wallpaper draw: the two cross-faded layers plus
// geometry, transition state, and fill parameters. fillMode carries the
// WallpaperFillMode value as the float the shader takes.
struct WallpaperDrawParams {
  WallpaperTransition transition{};
  WallpaperLayer from;
  WallpaperLayer to;
  float surfaceWidth = 0.0F;
  float surfaceHeight = 0.0F;
  float quadWidth = 0.0F;
  float quadHeight = 0.0F;
  float progress = 0.0F;
  float fillMode = 0.0F;
  TransitionParams params{};
  Color fillColor = rgba(0.0F, 0.0F, 0.0F, 1.0F);
  Mat3 transform = Mat3::identity();
  WallpaperSpanParams span{};
  WallpaperAudioFxParams audioFx{};
};
