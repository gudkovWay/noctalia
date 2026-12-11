#pragma once

#include "shell/panel/panel.h"
#include "ui/controls/scroll_view.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class AudioVisualizer;
class Box;
class Button;
class ConfigService;
class Flex;
class HttpClient;
class Image;
class Input;
class Label;
class MprisService;
class PipeWireSpectrum;
class Renderer;
class Slider;

class MediaShadePanel : public Panel {
public:
  MediaShadePanel(
      MprisService* mpris, HttpClient* httpClient, PipeWireSpectrum* spectrum, ConfigService* config
  );
  ~MediaShadePanel() override;

  void create() override;
  void onOpen(std::string_view context) override;
  void onClose() override;
  void onFrameTick(float deltaMs, Renderer& renderer) override;
  bool handleGlobalKey(std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool repeat) override;
  bool isContextActive(std::string_view context) const override;

  float preferredWidth() const override { return scaled(1920.0F); }
  float preferredHeight() const override { return scaled(1080.0F); }
  bool fillsWidth() const noexcept override { return true; }
  bool fillsHeight() const noexcept override { return true; }
  bool hasDecoration() const override { return false; }
  LayerShellLayer layer() const override { return LayerShellLayer::Overlay; }
  LayerShellKeyboard keyboardMode() const override { return LayerShellKeyboard::Exclusive; }
  PanelPlacement panelPlacement() const noexcept override { return PanelPlacement::Floating; }
  std::string panelScreenPosition() const override { return "center"; }
  std::optional<float> detachedBackgroundOpacityOverride() const noexcept override { return 0.0F; }
  InputArea* takePendingFocusArea() override;

private:
  enum class ViewMode : std::uint8_t {
    NowPlaying,
    Queue,
    Library,
    PlaylistTracks,
    Search,
  };

  struct LyricLine {
    double timeSec = 0.0;
    std::string text;
  };

  struct TmusRow {
    std::size_t originalIndex = 0;
    std::string id;
    std::string title;
    std::string subtitle;
    std::string artUrl;
    bool isPlaylist = false;
  };

  struct TmusRowThumb {
    Flex* row = nullptr;
    InputArea* hitArea = nullptr;
    Image* image = nullptr;
    std::string artUrl;
    std::string loadedPath;
  };

  struct AsyncState {
    std::mutex mutex;
    std::uint64_t lyricsGeneration = 0;
    bool lyricsDirty = false;
    std::vector<LyricLine> lyricsLines;

    std::uint64_t tmusGeneration = 0;
    bool tmusDirty = false;
    ViewMode tmusTargetMode = ViewMode::Queue;
    std::vector<TmusRow> tmusRows;
    int tmusQueueIndex = -1;
    std::string tmusError;
  };

  void doLayout(Renderer& renderer, float width, float height) override;
  void doUpdate(Renderer& renderer) override;

  void syncMediaState(Renderer* renderer);
  void refreshArtworkTextures(Renderer& renderer);
  void startLyricsFetch(const std::string& artist, const std::string& title, int durationSec);
  void updateCurrentLyric(double positionSec);

  void switchViewMode(ViewMode mode, bool fetch = true);
  void fetchTmusQueue();
  void fetchTmusLibrary();
  void fetchTmusPlaylistTracks(const std::string& playlistId, const std::string& playlistTitle);
  void fetchTmusSearch(const std::string& query);
  void runTmusQueryAsync(std::vector<std::string> args, ViewMode targetMode);
  void rebuildTmusRows();
  void refreshTmusThumbnails(Renderer& renderer);
  void activateTmusRow(std::size_t rowIdx);

  void commitSeekSeconds(double seconds);
  void applyVolume(double volume);

  static std::string upgradeArtUrl(std::string_view url);
  static std::string resolveTmusPath();
  static std::string resolveLyricsHelperPath();
  static std::string formatDuration(double seconds);

  MprisService* m_mpris = nullptr;
  HttpClient* m_httpClient = nullptr;
  PipeWireSpectrum* m_spectrum = nullptr;
  ConfigService* m_config = nullptr;

  std::shared_ptr<void> m_aliveGuard = std::make_shared<int>(0);
  std::shared_ptr<AsyncState> m_async = std::make_shared<AsyncState>();

  // Scene nodes
  Box* m_shadeBg = nullptr;
  InputArea* m_dismissArea = nullptr;
  Image* m_backdropArt = nullptr;
  AudioVisualizer* m_visualizer = nullptr;

  Flex* m_nowPlayingView = nullptr;
  Flex* m_trackContent = nullptr;
  Flex* m_emptyState = nullptr;
  Box* m_coverGlow = nullptr;
  Image* m_coverArt = nullptr;
  Label* m_titleLabel = nullptr;
  Label* m_artistLabel = nullptr;
  Label* m_lyricLabel = nullptr;
  Slider* m_seekSlider = nullptr;
  Label* m_elapsedLabel = nullptr;
  Label* m_durationLabel = nullptr;
  Button* m_repeatButton = nullptr;
  Button* m_prevButton = nullptr;
  Button* m_playPauseButton = nullptr;
  Button* m_nextButton = nullptr;
  Button* m_queueButton = nullptr;
  Button* m_muteButton = nullptr;
  Slider* m_volumeSlider = nullptr;
  Label* m_volumeLabel = nullptr;

  Flex* m_tmusCenterHost = nullptr;
  Flex* m_tmusCard = nullptr;
  Button* m_tmusModeButton = nullptr;
  Input* m_searchInput = nullptr;
  Label* m_tmusCountLabel = nullptr;
  Button* m_tmusBackButton = nullptr;
  Label* m_tmusStatusLabel = nullptr;
  ScrollView* m_tmusScroll = nullptr;
  ScrollViewState m_tmusScrollState;

  // Media state
  bool m_open = false;
  bool m_hasTrack = false;
  bool m_playing = false;
  bool m_canSeek = false;
  bool m_syncingSliders = false;
  double m_positionSec = 0.0;
  double m_durationSec = 0.0;
  double m_volume = 1.0;
  double m_restoreVolume = 0.5;
  std::string m_trackKey;
  std::string m_artUrl;
  std::string m_artPath;
  std::string m_loadedArtPath;
  std::unordered_set<std::string> m_pendingArtDownloads;

  // Lyrics state
  std::vector<LyricLine> m_lyrics;
  int m_activeLyricIndex = -1;

  // Tmus state
  ViewMode m_viewMode = ViewMode::NowPlaying;
  std::vector<TmusRow> m_tmusRows;
  std::vector<TmusRow> m_visibleTmusRows;
  std::vector<TmusRowThumb> m_tmusThumbs;
  std::unordered_set<std::string> m_pendingThumbDownloads;
  int m_tmusQueueIndex = -1;
  std::string m_playlistId;
  std::string m_playlistTitle;
  std::string m_tmusStatusText;
  bool m_tmusRowsDirty = false;
  bool m_tmusLoading = false;
  std::string m_pendingSearchQuery;
  float m_searchDebounceMs = -1.0F;
  float m_pollAccumMs = 0.0F;
  std::uint64_t m_spectrumListenerId = 0;
  InputArea* m_pendingFocusArea = nullptr;
};
