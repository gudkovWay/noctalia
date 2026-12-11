#pragma once

#include "shell/panel/panel.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>

class AudioVisualizer;
class Button;
class ConfigService;
class Flex;
class HttpClient;
class Image;
class Label;
class MprisService;
class PipeWireSpectrum;
class Renderer;
class Slider;

class MediaPopoutPanel : public Panel {
public:
  MediaPopoutPanel(MprisService* mpris, HttpClient* httpClient, PipeWireSpectrum* spectrum, ConfigService* config);
  ~MediaPopoutPanel() override;

  void create() override;
  void onOpen(std::string_view context) override;
  void onClose() override;
  void onFrameTick(float deltaMs, Renderer& renderer) override;
  bool handleGlobalKey(std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool repeat) override;

  float preferredWidth() const override { return scaled(440.0F); }
  float preferredHeight() const override { return scaled(248.0F); }
  bool hasDecoration() const override { return true; }
  LayerShellKeyboard keyboardMode() const override { return LayerShellKeyboard::OnDemand; }
  PanelPlacement panelPlacement() const noexcept override { return PanelPlacement::Attached; }
  std::string_view preferredAttachedBarPosition() const noexcept override { return "top"; }
  std::string panelScreenPosition() const override { return "top_left"; }
  bool inheritsBarBackgroundOpacity() const noexcept override { return false; }
  float attachedBackgroundOpacityOverride() const noexcept override { return 0.96F; }

private:
  void doLayout(Renderer& renderer, float width, float height) override;
  void doUpdate(Renderer& renderer) override;
  void syncState(Renderer* renderer);
  void refreshArt(Renderer& renderer);
  void commitSeek(double seconds);

  static std::string upgradeArtUrl(std::string_view url);
  static std::string formatDuration(double seconds);

  MprisService* m_mpris = nullptr;
  HttpClient* m_httpClient = nullptr;
  PipeWireSpectrum* m_spectrum = nullptr;
  ConfigService* m_config = nullptr;

  std::shared_ptr<void> m_aliveGuard = std::make_shared<int>(0);

  Image* m_backdropArt = nullptr;
  AudioVisualizer* m_visualizer = nullptr;
  Flex* m_content = nullptr;
  Image* m_coverArt = nullptr;
  Label* m_playerLabel = nullptr;
  Label* m_titleLabel = nullptr;
  Label* m_artistLabel = nullptr;
  Slider* m_seekSlider = nullptr;
  Label* m_elapsedLabel = nullptr;
  Label* m_durationLabel = nullptr;
  Button* m_muteButton = nullptr;
  Button* m_shuffleButton = nullptr;
  Button* m_prevButton = nullptr;
  Button* m_playPauseButton = nullptr;
  Button* m_nextButton = nullptr;
  Button* m_repeatButton = nullptr;

  bool m_open = false;
  bool m_hasTrack = false;
  bool m_playing = false;
  bool m_canSeek = false;
  bool m_syncing = false;
  double m_positionSec = 0.0;
  double m_durationSec = 0.0;
  double m_volume = 1.0;
  double m_restoreVolume = 0.5;
  float m_pollAccumMs = 0.0F;
  std::uint64_t m_spectrumListenerId = 0;

  std::string m_artUrl;
  std::string m_artPath;
  std::string m_loadedArtPath;
  std::unordered_set<std::string> m_pendingArt;
};
