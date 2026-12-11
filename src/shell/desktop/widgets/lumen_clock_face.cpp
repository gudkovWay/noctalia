#include "shell/desktop/widgets/lumen_clock_face.h"

#include "render/backend/render_backend.h"
#include "render/core/shader_program.h"
#include "render/scene/rect_node.h"
#include "ui/builders.h"

#include <array>
#include <cmath>
#include <numbers>

namespace {
  constexpr Color dialColor = rgbHex(0x201f25);
  constexpr Color numeralColor = rgbHex(0xd9d6df);
  constexpr float pi = std::numbers::pi_v<float>;
  constexpr std::array<float, 12> sinHour{0, .5F,  .8660254F,  1,  .8660254F,  .5F,
                                          0, -.5F, -.8660254F, -1, -.8660254F, -.5F};

  // Material Lumen (Anserin): each hour sector expands with its strongest hand beam.
  constexpr char vertex[] = R"(
    attribute vec2 pos; uniform vec2 surface; uniform vec2 size; uniform mat3 transform;
    varying highp vec2 uv;
    void main() { uv = pos - .5; vec2 p = (transform * vec3(pos * size, 1.)).xy / surface;
      gl_Position = vec4(p.x*2.-1., 1.-p.y*2., 0., 1.); })";
  constexpr char fragment[] = R"(
    #extension GL_OES_standard_derivatives : require
    precision highp float;
    varying vec2 uv; uniform vec4 color; uniform vec4 weights[3];
    void main() {
      float sector = mod(atan(uv.x, -uv.y) * 1.9098593171 + 12., 12.);
      int h = int(mod(floor(sector + .5), 12.));
      vec4 w = h < 4 ? weights[0] : (h < 8 ? weights[1] : weights[2]);
      int i = int(mod(float(h), 4.));
      float strength = i == 0 ? w.x : (i == 1 ? w.y : (i == 2 ? w.z : w.w));
      float bump = .5 + .5 * cos(sector * 6.2831853072);
      float d = .435 + .042 * (.28 + .72 * strength) * bump - length(uv);
      float a = color.a * clamp(.5 + d / max(length(vec2(dFdx(d), dFdy(d))), .00001), 0., 1.);
      gl_FragColor = vec4(color.rgb * a, a);
    })";

  class DialProgram final : public RenderExtension {
  public:
    void draw(const CustomDrawContext& ctx, const std::array<float, 12>& weights) {
      if (!program.isValid()) {
        program.create(vertex, fragment);
        auto id = program.id();
        pos = glGetAttribLocation(id, "pos");
        surface = glGetUniformLocation(id, "surface");
        size = glGetUniformLocation(id, "size");
        transform = glGetUniformLocation(id, "transform");
        color = glGetUniformLocation(id, "color");
        beams = glGetUniformLocation(id, "weights[0]");
      }
      constexpr std::array<GLfloat, 8> quad{0, 0, 1, 0, 0, 1, 1, 1};
      glUseProgram(program.id());
      glUniform2f(surface, ctx.surfaceWidth, ctx.surfaceHeight);
      glUniform2f(size, ctx.width, ctx.height);
      glUniformMatrix3fv(transform, 1, GL_FALSE, ctx.transform.m.data());
      glUniform4f(color, dialColor.r, dialColor.g, dialColor.b, ctx.opacity);
      glUniform4fv(beams, 3, weights.data());
      const auto attr = static_cast<GLuint>(pos);
      glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, quad.data());
      glEnableVertexAttribArray(attr);
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glDisableVertexAttribArray(attr);
    }
    void destroy() override { program.destroy(); }
    void abandon() noexcept override { program.abandon(); }

  private:
    ShaderProgram program;
    GLint pos = -1, surface = -1, size = -1, transform = -1, color = -1, beams = -1;
  };

  float beam(float angle, float hour, float spread) {
    const float diff = std::abs(std::remainder(angle - hour, 360.F));
    if (diff >= spread) {
      return 0;
    }
    const float c = std::cos(diff * (pi * .5F / spread));
    return c * c;
  }
} // namespace

LumenClockFace::LumenClockFace() {
  for (int h = 0; h < 12; ++h) {
    auto badge = std::make_unique<RectNode>();
    badge->addChild(ui::label({.text = std::to_string(h ? h : 12), .fontWeight = FontWeight::Bold}));
    addChild(std::move(badge));
  }
}

void LumenClockFace::layout(float size, const std::string& family, Renderer& renderer) {
  setSize(size, size);
  const float diameter = .11F * .92F * size;
  for (auto& child : children()) {
    auto& badge = static_cast<RectNode&>(*child);
    badge.setSize(diameter, diameter);
    auto& label = static_cast<Label&>(*badge.children().front());
    label.setFontFamily(family);
    label.setFontSize(.054F * size);
    label.measure(renderer);
    label.setPosition((diameter - label.width()) * .5F, (diameter - label.height()) * .5F);
  }
}

void LumenClockFace::illuminate(float hourDegrees, float minuteDegrees, float secondDegrees, bool seconds) {
  for (std::size_t h = 0; h < 12; ++h) {
    const float angle = static_cast<float>(h) * 30.F;
    const float hour = beam(hourDegrees, angle, 45), minute = beam(minuteDegrees, angle, 40);
    const float second = seconds ? .85F * beam(secondDegrees, angle, 32) : 0.F;
    const float w = std::max({hour, minute, second});
    m_weights[h] = w;
    auto& badge = static_cast<RectNode&>(*children()[h]);
    badge.setVisible(w > .001F);
    if (w <= .001F) {
      continue;
    }
    const Color tint = second >= hour && second >= minute ? secondColor : (minute >= hour ? minuteColor : hourColor);
    const float radius = width() * (.382F + .028F * w), offset = (width() - badge.width()) * .5F;
    badge.setPosition(offset + radius * sinHour[h], offset - radius * sinHour[(h + 3) % 12]);
    badge.setStyle({.fill = withAlpha(tint, .24F * w), .radius = badge.width() * .5F});
    static_cast<Label&>(*badge.children().front()).setColor(withAlpha(w > .5F ? numeralColor : tint, w));
  }
  markPaintDirty();
}

void LumenClockFace::draw(RenderBackend& backend, const CustomDrawContext& ctx) const {
  backend.extension<DialProgram>().draw(ctx, m_weights);
}
