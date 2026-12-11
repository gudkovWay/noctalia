#include "shell/desktop/widgets/desktop_lyrics_widget.h"

#include "dbus/mpris/mpris_service.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "system/process.h"
#include "ui/builders.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>

namespace {

  constexpr float kDefaultWidth = 620.0F;
  constexpr float kShadowAlpha = 0.65F;
  constexpr float kShadowOffset = 1.8F;
  constexpr float kLineGap = 6.0F;
  constexpr float kPollIntervalPlayingMs = 120.0F;
  constexpr float kPollIntervalIdleMs = 750.0F;

  std::string resolveLyricsHelperPath() {
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
      const auto localBin = std::filesystem::path(home) / ".local" / "bin" / "noctalia-lyrics";
      std::error_code ec;
      if (std::filesystem::is_regular_file(localBin, ec) && !ec) {
        return localBin.string();
      }
    }
    return "noctalia-lyrics";
  }

} // namespace

DesktopLyricsWidget::DesktopLyricsWidget(MprisService* mpris, Options options)
    : m_mpris(mpris), m_color(options.color), m_secondaryColor(options.secondaryColor),
      m_fontSize(std::clamp(options.fontSize, 12.0F, 64.0F)), m_shadow(options.shadow),
      m_hideWhenPaused(options.hideWhenPaused) {}

DesktopLyricsWidget::~DesktopLyricsWidget() {
  std::scoped_lock lock(m_fetchState->mutex);
  ++m_fetchState->generation;
}

void DesktopLyricsWidget::create() {
  auto rootNode = ui::node({});

  auto prevLabel = ui::label({
      .out = &m_prevLabel,
      .text = "",
      .fontSize = m_fontSize * 0.78F * contentScale(),
      .color = m_secondaryColor,
      .maxLines = 1,
      .textAlign = TextAlign::Center,
  });
  rootNode->addChild(std::move(prevLabel));

  auto currentLabel = ui::label({
      .out = &m_currentLabel,
      .text = "",
      .fontSize = m_fontSize * 1.15F * contentScale(),
      .fontWeight = FontWeight::Bold,
      .color = m_color,
      .maxLines = 2,
      .textAlign = TextAlign::Center,
  });
  rootNode->addChild(std::move(currentLabel));

  auto nextLabel = ui::label({
      .out = &m_nextLabel,
      .text = "",
      .fontSize = m_fontSize * 0.78F * contentScale(),
      .color = m_secondaryColor,
      .maxLines = 1,
      .textAlign = TextAlign::Center,
  });
  rootNode->addChild(std::move(nextLabel));

  setRoot(std::move(rootNode));
  syncTrackAndPosition();
  applyVisuals();
}

bool DesktopLyricsWidget::needsFrameTick() const {
  if (m_editorPreview) {
    return false;
  }
  {
    std::scoped_lock lock(m_fetchState->mutex);
    if (m_fetchState->dirty) {
      return true;
    }
  }
  return m_playing || (m_mpris != nullptr && m_mpris->activePlayer().has_value());
}

void DesktopLyricsWidget::onFrameTick(float deltaMs, Renderer& /*renderer*/) {
  m_pollAccumMs += deltaMs;
  bool hasFetchResult = false;
  {
    std::scoped_lock lock(m_fetchState->mutex);
    if (m_fetchState->dirty) {
      m_lines = m_fetchState->lines;
      m_fetchState->dirty = false;
      m_activeIndex = -1;
      hasFetchResult = true;
    }
  }

  const float interval = m_playing ? kPollIntervalPlayingMs : kPollIntervalIdleMs;
  if (hasFetchResult || m_pollAccumMs >= interval) {
    m_pollAccumMs = 0.0F;
    syncTrackAndPosition();
  }
}

void DesktopLyricsWidget::doUpdate(Renderer& /*renderer*/) {
  syncTrackAndPosition();
  if (needsFrameTick()) {
    requestFrameTick();
  }
}

void DesktopLyricsWidget::setEditorPreview(bool enabled) noexcept {
  if (m_editorPreview == enabled) {
    return;
  }
  m_editorPreview = enabled;
  applyVisuals();
  requestLayout();
}

bool DesktopLyricsWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_color = colorSpecFromConfigString(*v, key);
      applyVisuals();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "secondary_color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_secondaryColor = colorSpecFromConfigString(*v, key);
      applyVisuals();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "font_size") {
    if (const auto* v = std::get_if<std::int64_t>(&value)) {
      m_fontSize = std::clamp(static_cast<float>(*v), 12.0F, 64.0F);
      requestLayout();
      return true;
    }
    if (const auto* v = std::get_if<double>(&value)) {
      m_fontSize = std::clamp(static_cast<float>(*v), 12.0F, 64.0F);
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyVisuals();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "hide_when_paused") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_hideWhenPaused = *v;
      applyVisuals();
      requestLayout();
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopLyricsWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_prevLabel != nullptr) {
    m_prevLabel->setFontFamily(family);
  }
  if (m_currentLabel != nullptr) {
    m_currentLabel->setFontFamily(family);
  }
  if (m_nextLabel != nullptr) {
    m_nextLabel->setFontFamily(family);
  }
}

void DesktopLyricsWidget::startLyricsFetch(
    const std::string& artist, const std::string& title, const std::string& album, double durationSec
) {
  std::uint64_t gen = 0;
  {
    std::scoped_lock lock(m_fetchState->mutex);
    gen = ++m_fetchState->generation;
    m_fetchState->dirty = false;
  }
  m_lines.clear();
  m_activeIndex = -1;

  if (title.empty()) {
    applyVisuals();
    requestLayout();
    return;
  }

  const std::string helper = resolveLyricsHelperPath();
  const std::vector<std::string> args = {
      helper, artist, title, album, std::to_string(std::max(0, static_cast<int>(std::round(durationSec)))),
  };

  auto state = m_fetchState;
  process::RunCallbacks cbs;
  cbs.onExit = [state, gen](process::RunResult res) {
    std::vector<LyricLine> parsed;
    if (res && !res.out.empty()) {
      try {
        const auto doc = nlohmann::json::parse(res.out);
        if (doc.is_array()) {
          parsed.reserve(doc.size());
          for (const auto& item : doc) {
            if (!item.is_object()) {
              continue;
            }
            const double t = item.value("time", -1.0);
            const std::string txt = item.value("text", std::string{});
            if (t >= 0.0 && !txt.empty()) {
              parsed.push_back({.timeSec = t, .text = txt});
            }
          }
        }
      } catch (...) {
        parsed.clear();
      }
    }
    std::scoped_lock lock(state->mutex);
    if (state->generation == gen) {
      state->lines = std::move(parsed);
      state->dirty = true;
    }
  };
  process::RunOptions opts;
  opts.timeout = std::chrono::seconds(15);
  opts.maxOutputBytes = 512 * 1024;
  (void)process::runAsync(args, std::move(cbs), std::move(opts));
}

void DesktopLyricsWidget::syncTrackAndPosition() {
  if (m_mpris == nullptr) {
    return;
  }
  const auto active = m_mpris->activePlayer();
  if (!active.has_value() || active->title.empty()) {
    const bool hadTrack = !m_trackKey.empty();
    m_trackKey.clear();
    m_lines.clear();
    m_playing = false;
    m_activeIndex = -1;
    if (hadTrack) {
      applyVisuals();
      requestLayout();
    }
    return;
  }

  const std::string artist = joinedArtists(active->artists);
  const std::string key = artist + "\x1f" + active->title + "\x1f" + active->album;
  const bool wasPlaying = m_playing;
  m_playing = (active->playbackStatus == "Playing");

  const auto posUs = m_mpris->position(active->busName).value_or(active->positionUs);
  m_basePositionSec = static_cast<double>(std::max<std::int64_t>(0, posUs)) / 1e6;
  m_positionSampleAt = std::chrono::steady_clock::now();

  if (key != m_trackKey) {
    m_trackKey = key;
    const double durSec = static_cast<double>(std::max<std::int64_t>(0, active->lengthUs)) / 1e6;
    startLyricsFetch(artist, active->title, active->album, durSec);
    applyVisuals();
    requestLayout();
    requestFrameTick();
    return;
  }

  double posSec = m_basePositionSec;
  if (m_playing && m_positionSampleAt.time_since_epoch().count() > 0) {
    posSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - m_positionSampleAt).count();
  }

  int nextIdx = -1;
  if (!m_lines.empty()) {
    for (std::size_t i = 0; i < m_lines.size(); ++i) {
      if (m_lines[i].timeSec <= posSec + 0.15) {
        nextIdx = static_cast<int>(i);
      } else {
        break;
      }
    }
  }

  if (nextIdx != m_activeIndex || wasPlaying != m_playing) {
    m_activeIndex = nextIdx;
    applyVisuals();
    requestLayout();
  }
  if (m_playing) {
    requestFrameTick();
  }
}

void DesktopLyricsWidget::applyVisuals() {
  if (m_prevLabel == nullptr || m_currentLabel == nullptr || m_nextLabel == nullptr) {
    return;
  }

  std::string prevText;
  std::string currText;
  std::string nextText;

  if (m_editorPreview && m_lines.empty()) {
    prevText = "Previous lyric line";
    currText = "Synced lyrics widget";
    nextText = "Next lyric line";
  } else if (!m_lines.empty() && (!m_hideWhenPaused || m_playing)) {
    const int idx = std::max(0, m_activeIndex);
    if (idx > 0 && idx - 1 < static_cast<int>(m_lines.size())) {
      prevText = m_lines[static_cast<std::size_t>(idx - 1)].text;
    }
    if (idx >= 0 && idx < static_cast<int>(m_lines.size())) {
      currText = m_lines[static_cast<std::size_t>(idx)].text;
    }
    if (idx + 1 >= 0 && idx + 1 < static_cast<int>(m_lines.size())) {
      nextText = m_lines[static_cast<std::size_t>(idx + 1)].text;
    }
  }

  const float playAlpha = (m_playing || m_editorPreview) ? 1.0F : 0.45F;
  ColorSpec activeCol = m_color;
  activeCol.alpha *= playAlpha;
  ColorSpec prevCol = m_secondaryColor;
  prevCol.alpha *= 0.38F * playAlpha;
  ColorSpec nextCol = m_secondaryColor;
  nextCol.alpha *= 0.44F * playAlpha;

  m_prevLabel->setText(prevText);
  m_prevLabel->setVisible(!prevText.empty());
  m_prevLabel->setColor(prevCol);

  m_currentLabel->setText(currText);
  m_currentLabel->setVisible(!currText.empty());
  m_currentLabel->setColor(activeCol);

  m_nextLabel->setText(nextText);
  m_nextLabel->setVisible(!nextText.empty());
  m_nextLabel->setColor(nextCol);

  const float offset = kShadowOffset * contentScale();
  const ColorSpec sh = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha * playAlpha);
  for (Label* lbl : {m_prevLabel, m_currentLabel, m_nextLabel}) {
    if (m_shadow) {
      lbl->setShadow(sh, offset, offset);
    } else {
      lbl->clearShadow();
    }
  }
}

void DesktopLyricsWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr || m_prevLabel == nullptr || m_currentLabel == nullptr || m_nextLabel == nullptr) {
    return;
  }

  const float scale = contentScale();
  const float maxWidth = boxInnerWidth() > 0.0F ? boxInnerWidth() : kDefaultWidth * scale;
  const float gap = kLineGap * scale;

  m_prevLabel->setFontSize(m_fontSize * 0.78F * scale);
  m_prevLabel->setMaxWidth(maxWidth);
  m_currentLabel->setFontSize(m_fontSize * 1.15F * scale);
  m_currentLabel->setMaxWidth(maxWidth);
  m_nextLabel->setFontSize(m_fontSize * 0.78F * scale);
  m_nextLabel->setMaxWidth(maxWidth);

  float y = 0.0F;
  float maxW = 0.0F;
  for (Label* lbl : {m_prevLabel, m_currentLabel, m_nextLabel}) {
    if (!lbl->visible()) {
      continue;
    }
    lbl->measure(renderer);
    const float lw = lbl->width();
    const float lh = lbl->height();
    lbl->setPosition((maxWidth - lw) * 0.5F, y);
    maxW = std::max(maxW, lw);
    y += lh + gap;
  }
  if (y > gap) {
    y -= gap;
  }

  const float pad = m_shadow ? kShadowOffset * scale : 0.0F;
  root()->setSize(std::max(maxW, maxWidth) + pad, std::max(1.0F, y) + pad);
  applyVisuals();
}
