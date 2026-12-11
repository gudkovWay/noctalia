#include "shell/desktop/widgets/desktop_clock_widget.h"
#include "shell/desktop/widgets/lumen_clock_face.h"

#include "render/core/color.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "render/scene/ring_node.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <chrono>
#include <cmath>
#include <ctime>
#include <memory>
#include <numbers>
#include <utility>

namespace {

  float clockFontSize(float contentScale) { return Style::fontSizeBody * 4.0F * contentScale; }

  float analogClockSize(float contentScale) { return Style::fontSizeBody * 5.25F * contentScale; }

  struct AnalogDialMetrics {
    float center = 0.0F;
    float scale = 1.0F;
    float dialRadius = 0.0F;
    float borderWidth = 0.0F;
    float faceSize = 0.0F;
    float faceOffset = 0.0F;
    float minuteLength = 0.0F;
    float minuteWidth = 0.0F;
    float hourLength = 0.0F;
    float hourWidth = 0.0F;
  };

  AnalogDialMetrics analogDialMetrics(float size, float scale) {
    const float center = size * 0.5F;
    const float borderWidth = std::max(1.5F, 2.0F * scale);
    const float hourLength = std::max(4.0F, 5.5F * scale);
    const float hourWidth = std::max(1.75F, 2.25F * scale);
    const float edgePadding = std::max(3.0F, 3.5F * scale) + hourWidth * 0.5F;
    const float dialRadius = std::max(1.0F, center - edgePadding - borderWidth * 0.5F);
    const float faceSize = dialRadius * 2.0F;
    return {
        .center = center,
        .scale = scale,
        .dialRadius = dialRadius,
        .borderWidth = borderWidth,
        .faceSize = faceSize,
        .faceOffset = center - dialRadius,
        .minuteLength = std::max(2.5F, 3.0F * scale),
        .minuteWidth = std::max(1.0F, 1.25F * scale),
        .hourLength = hourLength,
        .hourWidth = hourWidth,
    };
  }

  constexpr float kShadowAlpha = 0.6F;
  constexpr float kShadowOffset = 1.5F;
  constexpr float kHourHandReach = 0.54F;
  constexpr float kMinuteHandReach = 0.90F;
  constexpr float kSecondHandReach = 0.84F;

  float degreesToRadians(float degrees) { return degrees * (std::numbers::pi_v<float> / 180.0F); }

  struct LocalTimeParts {
    int hour = 0;
    int minute = 0;
    int second = 0;
  };

  LocalTimeParts currentLocalTimeParts(const std::string& tzName, std::chrono::sys_seconds now) {
    using namespace std::chrono;
    if (tzName.empty()) {
      const std::time_t timestamp = system_clock::to_time_t(now);
      std::tm localTime{};
#ifdef _WIN32
      localtime_s(&localTime, &timestamp);
#else
      ::tzset();
      localtime_r(&timestamp, &localTime);
#endif
      return {
          .hour = localTime.tm_hour,
          .minute = localTime.tm_min,
          .second = localTime.tm_sec,
      };
    }

    const time_zone* tz = nullptr;
    try {
      tz = locate_zone(tzName);
    } catch (...) {
    }

    if (tz == nullptr) {
      return currentLocalTimeParts("", now);
    }

    const auto local = tz->to_local(now);
    const auto localDays = floor<days>(local);
    hh_mm_ss time{floor<seconds>(local - localDays)};
    return {
        .hour = static_cast<int>(time.hours().count()),
        .minute = static_cast<int>(time.minutes().count()),
        .second = static_cast<int>(time.seconds().count()),
    };
  }

  Color resolvedColor(const ColorSpec& spec) { return resolveColorSpec(spec); }

  RectNode* addHand(Node& pivot, float width, float length, const Color& color) {
    auto hand = std::make_unique<RectNode>();
    hand->setSize(width, length);
    hand->setPosition(-width * 0.5F, -length);
    RoundedRectStyle style;
    style.fill = color;
    style.radius = width * 0.5F;
    hand->setStyle(style);
    return static_cast<RectNode*>(pivot.addChild(std::move(hand)));
  }

  Node* addHandPivot(Node& parent, float center, float width, float length, const Color& color) {
    auto pivot = ui::node({});
    pivot->setPosition(center, center);
    pivot->setSize(0.0F, 0.0F);
    pivot->setParticipatesInLayout(false);
    auto* pivotPtr = static_cast<Node*>(parent.addChild(std::move(pivot)));
    addHand(*pivotPtr, width, length, color);
    return pivotPtr;
  }

  void addTickMark(
      Node& parent, float center, float angleRad, float width, float length, float dialRadius, const Color& color
  ) {
    auto pivot = ui::node({});
    pivot->setPosition(center, center);
    pivot->setRotation(angleRad);
    pivot->setParticipatesInLayout(false);
    auto* pivotPtr = parent.addChild(std::move(pivot));

    auto mark = std::make_unique<RectNode>();
    mark->setSize(width, length);
    mark->setPosition(-width * 0.5F, -dialRadius);
    RoundedRectStyle style;
    style.fill = color;
    style.radius = width * 0.5F;
    mark->setStyle(style);
    pivotPtr->addChild(std::move(mark));
  }

  void buildAnalogTicks(Node& ticksRoot, const AnalogDialMetrics& metrics, const Color& color) {
    for (int minute = 0; minute < 60; ++minute) {
      const bool hourMark = (minute % 5) == 0;
      const float angle = degreesToRadians(static_cast<float>(minute) * 6.0F);
      addTickMark(
          ticksRoot, metrics.center, angle, hourMark ? metrics.hourWidth : metrics.minuteWidth,
          hourMark ? metrics.hourLength : metrics.minuteLength, metrics.dialRadius, color
      );
    }
  }

  void layoutAnalogTicks(Node& ticksRoot, const AnalogDialMetrics& metrics, const Color& color) {
    for (std::size_t minute = 0; minute < ticksRoot.children().size(); ++minute) {
      const bool hourMark = (minute % 5) == 0;
      const float width = hourMark ? metrics.hourWidth : metrics.minuteWidth;
      const float length = hourMark ? metrics.hourLength : metrics.minuteLength;
      const float angle = degreesToRadians(static_cast<float>(minute) * 6.0F);

      auto* pivot = ticksRoot.children()[minute].get();
      pivot->setPosition(metrics.center, metrics.center);
      pivot->setRotation(angle);

      auto* mark = static_cast<RectNode*>(pivot->children().front().get());
      mark->setSize(width, length);
      mark->setPosition(-width * 0.5F, -metrics.dialRadius);
      RoundedRectStyle style = mark->style();
      style.fill = color;
      style.radius = width * 0.5F;
      mark->setStyle(style);
    }
  }


  void layoutAnalogFace(RectNode& face, const AnalogDialMetrics& metrics, const Color& borderColor) {
    face.setSize(metrics.faceSize, metrics.faceSize);
    face.setPosition(metrics.faceOffset, metrics.faceOffset);
    RoundedRectStyle faceStyle = face.style();
    faceStyle.border = borderColor;
    faceStyle.borderWidth = metrics.borderWidth;
    faceStyle.radius = metrics.dialRadius;
    face.setStyle(faceStyle);
  }

} // namespace

DesktopClockWidget::Style DesktopClockWidget::styleFromSetting(std::string_view value) {
  if (value == "analog") {
    return Style::Analog;
  }
  return Style::Digital;
}

DesktopClockWidget::DesktopClockWidget(Options options)
    : m_style(options.style), m_faceName(std::move(options.face)), m_format(std::move(options.format)),
      m_color(options.color), m_shadow(options.shadow),
      m_showCircle(options.showCircle), m_showSeconds(options.showSeconds), m_timezone(std::move(options.timezone)),
      m_centerText(options.centerText),
      m_showsSeconds((m_style == Style::Analog && m_showSeconds) || formatShowsSeconds(m_format)) {}

void DesktopClockWidget::create() {
  auto rootNode = ui::node({});

  auto digitalRoot = ui::node({});
  m_digitalRoot = digitalRoot.get();
  auto label = ui::label({
      .out = &m_label,
      .fontSize = clockFontSize(contentScale()),
      .fontWeight = FontWeight::Bold,
      .fontFeatures = "tnum",
      .color = m_color,
  });
  m_digitalRoot->addChild(std::move(label));
  rootNode->addChild(std::move(digitalRoot));

  auto analogRoot = ui::node({});
  m_analogRoot = analogRoot.get();
  m_analogRoot->setVisible(m_style == Style::Analog);

  const float scale = contentScale();
  const float size = analogClockSize(scale);
  m_analogRoot->setSize(size, size);

  const Color handColor = resolvedColor(m_color);
  const Color secondColor = Color(handColor.r, handColor.g, handColor.b, handColor.a * 0.72F);
  const AnalogDialMetrics metrics = analogDialMetrics(size, scale);

  auto face = std::make_unique<RectNode>();
  m_face = face.get();
  RoundedRectStyle faceStyle;
  faceStyle.fill = Color(0.0F, 0.0F, 0.0F, 0.0F);
  faceStyle.border = handColor;
  m_face->setStyle(faceStyle);
  m_analogRoot->addChild(std::move(face));

  std::unique_ptr<Node> ticksRoot;
  if (m_faceName == "petal") {
    auto lumen = std::make_unique<LumenClockFace>();
    m_lumen = lumen.get();
    ticksRoot = std::move(lumen);
  } else {
    ticksRoot = ui::node({});
  }
  m_ticksRoot = ticksRoot.get();
  m_ticksRoot->setParticipatesInLayout(false);
  if (m_faceName == "orbit") {
    auto ring = std::make_unique<RingNode>();
    m_orbit = static_cast<RingNode*>(m_ticksRoot->addChild(std::move(ring)));
  } else if (!m_lumen) {
    buildAnalogTicks(*m_ticksRoot, metrics, handColor);
  }
  m_analogRoot->addChild(std::move(ticksRoot));

  const float hourWidth = std::max(2.2F, 2.65F * scale);
  const float minuteWidth = std::max(1.75F, 2.0F * scale);
  const float secondWidth = std::max(1.0F, 1.25F * scale);
  m_hourPivot = addHandPivot(*m_analogRoot, metrics.center, hourWidth, metrics.dialRadius * kHourHandReach, handColor);
  m_minutePivot =
      addHandPivot(*m_analogRoot, metrics.center, minuteWidth, metrics.dialRadius * kMinuteHandReach, handColor);
  m_secondPivot =
      addHandPivot(*m_analogRoot, metrics.center, secondWidth, metrics.dialRadius * kSecondHandReach, secondColor);

  auto hub = std::make_unique<RectNode>();
  m_hub = hub.get();
  hub->setVisible(!m_lumen);
  const float hubSize = std::max(4.0F, 5.0F * scale);
  hub->setSize(hubSize, hubSize);
  hub->setPosition(metrics.center - hubSize * 0.5F, metrics.center - hubSize * 0.5F);
  RoundedRectStyle hubStyle;
  hubStyle.fill = handColor;
  hubStyle.radius = hubSize * 0.5F;
  hub->setStyle(hubStyle);
  m_analogRoot->addChild(std::move(hub));

  rootNode->addChild(std::move(analogRoot));
  setRoot(std::move(rootNode));
  syncDigitalTextAlign();
  syncStyleVisibility();
  syncCircleVisibility();
  syncSecondHandVisibility();
  applyShadow();
  syncAnalogColors();
  m_paletteConn = paletteChanged().connect([this] {
    syncAnalogColors();
    requestRedraw();
  });
  updateAnalogHands();
}

bool DesktopClockWidget::wantsSecondTicks() const { return m_showsSeconds; }

bool DesktopClockWidget::needsFrameTick() const { return m_lumen && m_style == Style::Analog && m_showSeconds; }

void DesktopClockWidget::onFrameTick(float, Renderer&) {
  if (!needsFrameTick()) return;
  updateAnalogHands();
  requestFrameTick();
}

std::string DesktopClockWidget::formatText() const {
  if (!m_timezone.empty()) {
    return formatTimezoneTime(m_format.c_str(), m_timezone);
  }
  return formatLocalTime(m_format.c_str());
}

void DesktopClockWidget::syncStyleVisibility() {
  if (m_digitalRoot != nullptr) {
    m_digitalRoot->setVisible(m_style == Style::Digital);
  }
  if (m_analogRoot != nullptr) {
    m_analogRoot->setVisible(m_style == Style::Analog);
  }
}

void DesktopClockWidget::syncCircleVisibility() {
  if (m_face != nullptr) {
    m_face->setVisible(m_showCircle && !m_lumen);
  }
  if (m_ticksRoot != nullptr) {
    m_ticksRoot->setVisible(m_showCircle);
  }
}

void DesktopClockWidget::syncSecondHandVisibility() {
  if (m_secondPivot != nullptr) {
    m_secondPivot->setVisible(m_showSeconds);
  }
}

void DesktopClockWidget::syncDigitalTextAlign() {
  if (m_label == nullptr) {
    return;
  }
  m_label->setTextAlign(m_centerText ? TextAlign::Center : TextAlign::Start);
}

void DesktopClockWidget::syncAnalogColors() {
  if (m_face == nullptr || m_analogRoot == nullptr) {
    return;
  }

  const Color handColor = resolvedColor(m_color);
  const Color secondColor = Color(handColor.r, handColor.g, handColor.b, handColor.a * 0.72F);
  const float scale = contentScale();
  const AnalogDialMetrics metrics = analogDialMetrics(m_analogRoot->width(), scale);

  if (!m_lumen) {
    layoutAnalogFace(*m_face, metrics, handColor);
    if (m_orbit) {
      auto surface = m_face->style();
      surface.borderWidth = 0;
      m_face->setStyle(surface);
    }
  }

  const auto applyHandColor = [](Node* pivot, const Color& color) {
    if (pivot == nullptr || pivot->children().empty()) {
      return;
    }
    auto* hand = static_cast<RectNode*>(pivot->children().front().get());
    RoundedRectStyle style = hand->style();
    style.fill = color;
    hand->setStyle(style);
  };
  applyHandColor(m_hourPivot, m_lumen ? LumenClockFace::hourColor : handColor);
  applyHandColor(m_minutePivot, m_lumen ? LumenClockFace::minuteColor : handColor);
  applyHandColor(m_secondPivot, m_lumen ? LumenClockFace::secondColor : secondColor);

  if (m_hub != nullptr) {
    RoundedRectStyle hubStyle = m_hub->style();
    hubStyle.fill = handColor;
    m_hub->setStyle(hubStyle);
  }

  if (m_ticksRoot != nullptr && m_showCircle && m_faceName == "classic") {
    layoutAnalogTicks(*m_ticksRoot, metrics, handColor);
  }
}

void DesktopClockWidget::layoutAnalog(Renderer& renderer, float size) {
  if (m_analogRoot == nullptr || m_face == nullptr) {
    return;
  }

  m_analogRoot->setSize(size, size);

  const float scale = contentScale();
  const AnalogDialMetrics metrics = analogDialMetrics(size, scale);
  const Color handColor = resolvedColor(m_color);

  syncAnalogColors();

  if (m_hourPivot != nullptr) {
    m_hourPivot->setPosition(metrics.center, metrics.center);
  }
  if (m_minutePivot != nullptr) {
    m_minutePivot->setPosition(metrics.center, metrics.center);
  }
  if (m_secondPivot != nullptr) {
    m_secondPivot->setPosition(metrics.center, metrics.center);
  }

  const float hourWidth = std::max(2.2F, 2.65F * scale);
  const float minuteWidth = std::max(1.75F, 2.0F * scale);
  const float secondWidth = std::max(1.0F, 1.25F * scale);
  const auto resizeHand = [this](Node* pivot, float width, float length) {
    if (pivot == nullptr || pivot->children().empty()) {
      return;
    }
    auto* hand = static_cast<RectNode*>(pivot->children().front().get());
    hand->setSize(width, length);
    hand->setPosition(-width * 0.5F, -length + (m_lumen ? width * .5F : 0.F));
    RoundedRectStyle style = hand->style();
    style.radius = width * 0.5F;
    hand->setStyle(style);
  };
  const float lumenWidth = .054F * size;
  resizeHand(
      m_hourPivot, m_lumen ? lumenWidth : hourWidth, m_lumen ? .22F * size : metrics.dialRadius * kHourHandReach
  );
  resizeHand(
      m_minutePivot, m_lumen ? lumenWidth : minuteWidth, m_lumen ? .32F * size : metrics.dialRadius * kMinuteHandReach
  );
  if (m_orbit) {
    const float d = metrics.dialRadius * .13F;
    resizeHand(m_secondPivot, d, d);
    m_secondPivot->children().front()->setPosition(-d * .5F, -metrics.dialRadius);
    m_orbit->setSize(metrics.faceSize, metrics.faceSize);
    m_orbit->setPosition(metrics.faceOffset, metrics.faceOffset);
    auto ring = m_orbit->style();
    ring.fill = handColor;
    ring.track = colorForRole(ColorRole::SurfaceContainerHighest);
    ring.thickness = metrics.dialRadius * .075F;
    m_orbit->setStyle(ring);
  } else {
    resizeHand(
        m_secondPivot, m_lumen ? lumenWidth : secondWidth, m_lumen ? .38F * size : metrics.dialRadius * kSecondHandReach
    );
  }

  if (m_hub != nullptr) {
    const float hubSize = std::max(4.0F, 5.0F * scale);
    m_hub->setSize(hubSize, hubSize);
    m_hub->setPosition(metrics.center - hubSize * 0.5F, metrics.center - hubSize * 0.5F);
    RoundedRectStyle hubStyle = m_hub->style();
    hubStyle.fill = handColor;
    hubStyle.radius = hubSize * 0.5F;
    m_hub->setStyle(hubStyle);
  }

  if (m_lumen) {
    m_lumen->layout(size, m_fontFamily, renderer);
    m_lastFrameSlot = -1;
    updateAnalogHands();
  }
}

void DesktopClockWidget::layoutDigital(Renderer& renderer) {
  if (m_label == nullptr) {
    return;
  }

  m_label->setFontSize(clockFontSize(contentScale()));
  applyShadow();
  update(renderer);
  m_label->measure(renderer);
  // Both alignments use the same stable-width label. The desktop host centers the content root in
  // its tile; TextAlign then controls the text's position within that stable box.
  m_label->setPosition(0.0F, 0.0F);
  if (m_digitalRoot != nullptr) {
    m_digitalRoot->setSize(m_label->width(), m_label->height());
  }
  if (root() != nullptr && m_digitalRoot != nullptr) {
    // Include the shadow offset so a tight widget box fits the shadow instead of clipping it.
    const float shadowPad = m_shadow ? kShadowOffset * contentScale() : 0.0F;
    root()->setSize(m_digitalRoot->width() + shadowPad, m_digitalRoot->height() + shadowPad);
  }
}

void DesktopClockWidget::updateAnalogHands() {
  using namespace std::chrono;
  const auto now = floor<milliseconds>(system_clock::now());
  const auto epoch = floor<seconds>(now);
  const auto slot = needsFrameTick() ? now.time_since_epoch().count() / 40 : epoch.time_since_epoch().count();
  if (slot == m_lastFrameSlot && m_lastHour >= 0) {
    return;
  }
  m_lastFrameSlot = slot;
  if (m_epochSecond != epoch.time_since_epoch().count() || m_lastHour < 0) {
    const auto time = currentLocalTimeParts(m_timezone, epoch);
    m_lastHour = time.hour;
    m_lastMinute = time.minute;
    m_lastSecond = time.second;
    m_epochSecond = epoch.time_since_epoch().count();
  }
  const int second = (m_showSeconds || m_lumen) ? m_lastSecond : 0;

  if (m_orbit) {
    auto ring = m_orbit->style();
    ring.progress = static_cast<float>(m_lastMinute * 60 + second) / 3600.0F;
    m_orbit->setStyle(ring);
  }
  const auto minutes = static_cast<float>(m_lastMinute), secondsPart = static_cast<float>(second);
  const float hourDeg = static_cast<float>(m_lastHour % 12) * 30.F + minutes * .5F + secondsPart / 120.F;
  const float minuteDeg = minutes * 6.F + secondsPart * .1F;
  const float secondDeg = (secondsPart + (needsFrameTick() ? duration<float>(now - epoch).count() : 0.F)) * 6.F;
  const float hourAngle = degreesToRadians(hourDeg), minuteAngle = degreesToRadians(minuteDeg);
  const float secondAngle = degreesToRadians(secondDeg);
  if (m_lumen && m_showCircle) {
    m_lumen->illuminate(hourDeg, minuteDeg, secondDeg, m_showSeconds);
  }

  if (m_hourPivot != nullptr) {
    m_hourPivot->setRotation(hourAngle);
  }
  if (m_minutePivot != nullptr) {
    m_minutePivot->setRotation(minuteAngle);
  }
  if (m_secondPivot != nullptr) {
    m_secondPivot->setRotation(secondAngle);
  }
  if (needsFrameTick()) requestRedraw();
}

bool DesktopClockWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "clock_style") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_style = styleFromSetting(*v);
      m_showsSeconds = (m_style == Style::Analog && m_showSeconds) || formatShowsSeconds(m_format);
      syncStyleVisibility();
      syncCircleVisibility();
      syncSecondHandVisibility();
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      requestLayout();
      (void)allSettings;
      (void)renderer;
      return true;
    }
    return false;
  }
  if (key == "timezone") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_timezone = *v;
      m_lastText.clear();
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      requestUpdate();
      return true;
    }
    return false;
  }
  if (key == "format") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_format = *v;
      m_showsSeconds = (m_style == Style::Analog && m_showSeconds) || formatShowsSeconds(m_format);
      m_lastText.clear();
      requestUpdate();
      return true;
    }
    return false;
  }
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value); v != nullptr) {
      m_color = colorSpecFromConfigString(*v, key);
      if (m_label != nullptr) {
        m_label->setColor(m_color);
      }
      syncAnalogColors();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyShadow();
      syncAnalogColors();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "circle") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showCircle = *v;
      syncCircleVisibility();
      syncAnalogColors();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "show_seconds") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showSeconds = *v;
      m_showsSeconds = (m_style == Style::Analog && m_showSeconds) || formatShowsSeconds(m_format);
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      syncSecondHandVisibility();
      if (needsFrameTick()) requestFrameTick();
      requestUpdate();
      return true;
    }
    return false;
  }
  if (key == "center_text") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_centerText = *v;
      syncDigitalTextAlign();
      m_stableSample.clear();
      requestLayout();
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopClockWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_label != nullptr) {
    m_label->setFontFamily(family);
  }
}

void DesktopClockWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr) {
    return;
  }

  if (m_style == Style::Analog) {
    layoutAnalog(renderer, analogClockSize(contentScale()));
    if (m_analogRoot != nullptr && root() != nullptr) {
      root()->setSize(m_analogRoot->width(), m_analogRoot->height());
    }
    return;
  }

  layoutDigital(renderer);
}

void DesktopClockWidget::updateStableDigitalWidth(Renderer& renderer, const std::string& text) {
  if (m_label == nullptr) {
    return;
  }

  const float fontSize = clockFontSize(contentScale());

  // Re-pick the widest digit only when the font identity (size or family) changes.
  if (fontSize != m_metricsFontSize || m_fontFamily != m_metricsFontFamily) {
    m_metricsFontSize = fontSize;
    m_metricsFontFamily = m_fontFamily;
    float widest = -1.0F;
    for (char digit = '0'; digit <= '9'; ++digit) {
      const std::string glyph(1, digit);
      const float advance = renderer.measureText(glyph, fontSize, {FontWeight::Bold, m_fontFamily, "tnum"}).width;
      if (advance > widest) {
        widest = advance;
        m_widestDigit = digit;
      }
    }
    m_stableSample.clear(); // force a width recompute below
  }

  // Normalize digits to the widest glyph: the result's width is invariant across
  // seconds (and minutes), so the box keeps a constant size and never reflows.
  std::string sample = text;
  for (char& ch : sample) {
    if (ch >= '0' && ch <= '9') {
      ch = m_widestDigit;
    }
  }
  if (sample == m_stableSample) {
    return;
  }
  m_stableSample = sample;

  const float width = renderer.measureText(sample, fontSize, {FontWeight::Bold, m_fontFamily, "tnum"}).width;
  if (std::abs(width - m_stableWidth) > 0.5F) {
    m_stableWidth = width;
    m_label->setMinWidth(m_stableWidth);
    m_label->setMaxWidth(m_stableWidth);
    // Re-arm layout only when the change surfaces outside layout (a non-digit field like the
    // date/AM-PM rolling over on the Update tick). During layout() the new width already
    // apply in this same pass, and its two box-fit passes (base then fitted scale) each measure a
    // different width; re-arming here would loop forever. The nested update() inside doLayout opens
    // an Update phase scope, so guard on isLayingOut() rather than the phase.
    if (!isLayingOut()) {
      requestLayout();
    }
  }
}

void DesktopClockWidget::doUpdate(Renderer& renderer) {
  if (m_style == Style::Analog) {
    updateAnalogHands();
    return;
  }

  if (m_label == nullptr) {
    return;
  }

  m_label->setFontSize(clockFontSize(contentScale()));
  const std::string text = formatText();
  updateStableDigitalWidth(renderer, text);
  if (text == m_lastText) {
    return;
  }

  m_lastText = text;
  m_label->setText(m_lastText);
  m_label->measure(renderer);
}

void DesktopClockWidget::applyShadow() {
  if (m_label == nullptr) {
    return;
  }
  if (m_shadow) {
    const float offset = kShadowOffset * contentScale();
    m_label->setShadow(colorSpecFromRole(ColorRole::Shadow, kShadowAlpha), offset, offset);
  } else {
    m_label->clearShadow();
  }
}
