#pragma once

#include "render/core/color.h"
#include "render/scene/custom_draw_node.h"

#include <array>
#include <string>

class Renderer;

class LumenClockFace final : public CustomDrawNode {
public:
  static constexpr Color hourColor = rgbHex(0xc5a0bb);
  static constexpr Color minuteColor = rgbHex(0x9fa8de);
  static constexpr Color secondColor = rgbHex(0xa8aabf);

  LumenClockFace();
  void layout(float size, const std::string& fontFamily, Renderer& renderer);
  void illuminate(float hourDegrees, float minuteDegrees, float secondDegrees, bool seconds);
  void draw(RenderBackend& backend, const CustomDrawContext& context) const override;

private:
  std::array<float, 12> m_weights{};
};
