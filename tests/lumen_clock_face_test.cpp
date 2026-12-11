#include "render/scene/rect_node.h"
#include "shell/desktop/widgets/lumen_clock_face.h"
#include "tests/test_check.h"

#include <cmath>

int main() {
  LumenClockFace face;
  face.setSize(320, 320);
  const auto badge = [&](int h) -> const RectNode& { return static_cast<const RectNode&>(*face.children()[h % 12]); };
  face.illuminate(352, 263, 282, true);
  for (int h = 2; h <= 7; ++h) {
    TEST_CHECK(!badge(h).visible());
  }
  for (int h = 8; h <= 12; ++h) {
    TEST_CHECK(badge(h).visible());
  }
  face.illuminate(359, 0, 180, true);
  TEST_CHECK(badge(11).visible() && badge(12).visible() && badge(1).visible());
  TEST_CHECK(badge(6).visible() && std::abs(badge(6).style().fill.a - .24F * .85F) < .0001F);
  face.illuminate(359, 0, 180, false);
  TEST_CHECK(!badge(6).visible());
  TEST_CHECK(badge(12).style().fill.b == LumenClockFace::minuteColor.b);
}
