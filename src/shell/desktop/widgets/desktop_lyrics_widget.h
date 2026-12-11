#pragma once

#include "shell/desktop/desktop_widget.h"
#include "ui/palette.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class Flex;
class Label;
class MprisService;

class DesktopLyricsWidget : public DesktopWidget {
public:
  struct Options {
    ColorSpec color = colorSpecFromRole(ColorRole::Primary);
    ColorSpec secondaryColor = colorSpecFromRole(ColorRole::OnSurface);
    float fontSize = 22.0F;
    bool shadow = true;
    bool hideWhenPaused = false;
  };

  struct LyricLine {
    double timeSec = 0.0;
    std::string text;
  };

  DesktopLyricsWidget(MprisService* mpris, Options options);
  ~DesktopLyricsWidget() override;

  void create() override;
  bool wantsSecondTicks() const override { return true; }
  bool needsFrameTick() const override;
  void onFrameTick(float deltaMs, Renderer& renderer) override;
  void setEditorPreview(bool enabled) noexcept override;
  bool applySetting(
      const std::string& key, const WidgetSettingValue& value,
      const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
  ) override;

private:
  struct SharedFetchState {
    std::mutex mutex;
    std::uint64_t generation = 0;
    bool dirty = false;
    std::vector<LyricLine> lines;
  };

  void doLayout(Renderer& renderer) override;
  void doUpdate(Renderer& renderer) override;
  void onFontFamilyChanged(const std::string& family, Renderer& renderer) override;
  void syncTrackAndPosition();
  void startLyricsFetch(const std::string& artist, const std::string& title, const std::string& album, double durationSec);
  void rebuildActiveWords(const std::string& lineText);
  void applyVisuals();

  MprisService* m_mpris = nullptr;
  ColorSpec m_color;
  ColorSpec m_secondaryColor;
  float m_fontSize = 22.0F;
  bool m_shadow = true;
  bool m_hideWhenPaused = false;
  bool m_editorPreview = false;

  Label* m_prevLabel = nullptr;
  Flex* m_wordRow = nullptr;
  std::vector<Label*> m_wordLabels;
  std::string m_wordsBuiltForText;
  Label* m_nextLabel = nullptr;

  std::shared_ptr<SharedFetchState> m_fetchState = std::make_shared<SharedFetchState>();
  std::vector<LyricLine> m_lines;
  std::string m_trackKey;
  bool m_playing = false;
  double m_basePositionSec = 0.0;
  std::chrono::steady_clock::time_point m_positionSampleAt{};
  float m_pollAccumMs = 0.0F;
  int m_activeIndex = -1;
  int m_activeWordIndex = -1;
};
