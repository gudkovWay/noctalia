#pragma once

#include "ui/controls/button.h"

namespace anserin_style {
  inline constexpr ColorSpec base{.fixed = rgbHex(0x0c0e12)};
  inline constexpr ColorSpec chrome{.fixed = rgbHex(0x1d2026)};
  inline constexpr ColorSpec accent{.fixed = rgbHex(0x96aedf)};
  inline constexpr ColorSpec selected{.fixed = rgbHex(0x383f51)};
  inline constexpr ColorSpec text{.fixed = rgbHex(0xd3d5dd)};
  inline constexpr ColorSpec muted{.fixed = rgbHex(0xa8abba)};

  inline Button::ButtonPalette button(bool solid = false) {
    const Button::ButtonStateColors hot{selected, accent, text};
    return {.borderWidth = solid ? 0.0F : 1.0F,
            .normal = {solid ? accent : clearColorSpec(), clearColorSpec(), solid ? base : muted},
            .hover = hot, .pressed = {accent, accent, base}, .disabled = {chrome, clearColorSpec(), muted},
            .selected = hot};
  }
} // namespace anserin_style
