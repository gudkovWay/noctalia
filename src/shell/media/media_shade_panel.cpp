#include "shell/media/media_shade_panel.h"

#include "config/config_service.h"
#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "dbus/mpris/mpris_art.h"
#include "dbus/mpris/mpris_service.h"
#include "net/http_client.h"
#include "pipewire/pipewire_spectrum.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "shell/panel/panel_manager.h"
#include "shell/visuals/audio_visualizer.h"
#include "system/process.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/slider.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <nlohmann/json.hpp>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  // Proportions matched directly to quickshell-dots DropShade.qml + MediaShade.qml + TmusView.qml
  // targetSize = 0 decodes backdrop at native cover size (~500x500), so blurRadius 18 computes in <4ms
  // and upscales smoothly across the full screen (equivalent to ~100px blur at 4K).
  constexpr float kBackdropBlurRadius = 18.0F;
  constexpr float kCoverSize = 340.0F;
  constexpr float kCoverRadius = 28.0F;
  constexpr float kVisualizerHeight = 148.0F;
  constexpr float kVisualizerOpacity = 0.35F;
  constexpr float kSeekWidth = 560.0F;
  constexpr float kVolumeWidth = 280.0F;
  constexpr float kTmusCardWidth = 760.0F;
  constexpr float kTmusCardHeight = 680.0F;
  constexpr float kPollIntervalMs = 180.0F;
  constexpr float kSearchDebounceDelayMs = 350.0F;
  constexpr int kSpectrumBands = 48;
  constexpr int kCoverDecodeSize = 512;
  constexpr int kRowThumbDecodeSize = 96;
  constexpr std::size_t kMaxWindowBefore = 24;
  constexpr std::size_t kMaxWindowAfter = 56;
  constexpr std::size_t kMaxRenderedTmusRows = 80;

  std::string joinArtistsJson(const nlohmann::json& artistsField) {
    if (artistsField.is_string()) {
      return artistsField.get<std::string>();
    }
    if (!artistsField.is_array()) {
      return {};
    }
    std::string out;
    for (const auto& item : artistsField) {
      if (!item.is_string()) {
        continue;
      }
      const auto s = item.get<std::string>();
      if (s.empty()) {
        continue;
      }
      if (!out.empty()) {
        out += ", ";
      }
      out += s;
    }
    return out;
  }

  std::string extractTmusId(const nlohmann::json& obj) {
    if (!obj.is_object()) {
      return {};
    }
    const auto it = obj.find("id");
    if (it == obj.end()) {
      return {};
    }
    if (it->is_string()) {
      return it->get<std::string>();
    }
    if (it->is_object()) {
      const std::string prov = it->value("provider", "");
      const std::string id = it->value("id", "");
      if (!prov.empty() && !id.empty()) {
        return prov + ":" + id;
      }
      return id;
    }
    return {};
  }

  std::string_view repeatGlyphFor(const std::string& loopStatus) {
    return loopStatus == "Track" ? "repeat-once" : "repeat";
  }

  std::string_view volumeGlyphFor(double vol) {
    if (vol <= 0.005) {
      return "volume-mute";
    }
    if (vol < 0.5) {
      return "volume-low";
    }
    return "volume-high";
  }

} // namespace

MediaShadePanel::MediaShadePanel(
    MprisService* mpris, HttpClient* httpClient, PipeWireSpectrum* spectrum, ConfigService* config
)
    : m_mpris(mpris), m_httpClient(httpClient), m_spectrum(spectrum), m_config(config) {}

MediaShadePanel::~MediaShadePanel() {
  m_aliveGuard.reset();
  std::scoped_lock lock(m_async->mutex);
  ++m_async->lyricsGeneration;
  ++m_async->tmusGeneration;
}

std::string MediaShadePanel::upgradeArtUrl(std::string_view url) {
  std::string s(url);
  // Upgrade SoundCloud 100x100 "-large.jpg" artwork to crisp 500x500 "-t500x500.jpg"
  if (s.contains("sndcdn.com/")) {
    const auto pos = s.rfind("-large.");
    if (pos != std::string::npos) {
      s.replace(pos, 7, "-t500x500.");
    }
  }
  return s;
}

std::string MediaShadePanel::resolveTmusPath() {
  if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
    const auto cargoBin = std::filesystem::path(home) / ".cargo" / "bin" / "tmus";
    std::error_code ec;
    if (std::filesystem::is_regular_file(cargoBin, ec) && !ec) {
      return cargoBin.string();
    }
  }
  return "tmus";
}

std::string MediaShadePanel::resolveLyricsHelperPath() {
  if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
    const auto localBin = std::filesystem::path(home) / ".local" / "bin" / "noctalia-lyrics";
    std::error_code ec;
    if (std::filesystem::is_regular_file(localBin, ec) && !ec) {
      return localBin.string();
    }
  }
  return "noctalia-lyrics";
}

std::string MediaShadePanel::formatDuration(double seconds) {
  const auto total = static_cast<long long>(std::max(0.0, std::floor(seconds)));
  const long long hours = total / 3600;
  const long long mins = (total % 3600) / 60;
  const long long secs = total % 60;
  if (hours > 0) {
    return std::format("{}:{:02}:{:02}", hours, mins, secs);
  }
  return std::format("{}:{:02}", mins, secs);
}

void MediaShadePanel::create() {
  const float scale = contentScale();
  auto rootNode = ui::node({});

  // Full-screen DropShade dark backdrop (Theme.bg @ 0.88)
  rootNode->addChild(
      ui::box({
          .out = &m_shadeBg,
          .fill = colorSpecFromRole(ColorRole::Surface, 0.90F),
          .radius = 0.0F,
          .configure = [](Box& b) { b.setZIndex(0); },
      })
  );

  // Full-screen blurred album art over the whole shade (MediaShade.qml lines 161-190)
  rootNode->addChild(
      ui::image({
          .out = &m_backdropArt,
          .fit = ImageFit::Cover,
          .radius = 0.0F,
          .visible = false,
          .configure = [](Image& img) {
            img.setZIndex(1);
            img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
          },
      })
  );

  // Click on empty shade backdrop dismisses panel (like DropShade.qml)
  rootNode->addChild(
      ui::inputArea({
          .out = &m_dismissArea,
          .zIndex = 2,
          .onClick =
              [this](const InputArea::PointerData&) {
                if (m_viewMode != ViewMode::NowPlaying) {
                  switchViewMode(ViewMode::NowPlaying, false);
                } else {
                  PanelManager::instance().closePanel();
                }
              },
      })
  );

  // Bottom-edge full-width audio bar visualizer (MediaShade.qml lines 193-215)
  auto visualizer = std::make_unique<AudioVisualizer>();
  visualizer->setWave(false);
  visualizer->setMirrored(false);
  visualizer->setCentered(false);
  visualizer->setOpacity(kVisualizerOpacity);
  visualizer->setGradient(colorSpecFromRole(ColorRole::Primary), colorSpecFromRole(ColorRole::Primary));
  visualizer->setZIndex(3);
  visualizer->setVisible(false);
  m_visualizer = visualizer.get();
  rootNode->addChild(std::move(visualizer));

  // --- Centered Now Playing view ---
  auto nowPlaying = ui::column({
      .out = &m_nowPlayingView,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = 0.0F,
      .configure = [](Flex& flex) { flex.setZIndex(4); },
  });

  auto trackContent = ui::column({
      .out = &m_trackContent,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = 10.0F * scale,
  });

  // Cover art with soft subtle halo frame (340x340, radius 28)
  auto coverWrap = ui::column({
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .padding = 3.0F * scale,
      .fill = colorSpecFromRole(ColorRole::SurfaceContainer, 0.30F),
      .radius = (kCoverRadius + 3.0F) * scale,
      .border = colorSpecFromRole(ColorRole::Primary, 0.28F),
      .borderWidth = 1.5F * scale,
  });
  coverWrap->addChild(
      ui::image({
          .out = &m_coverArt,
          .fit = ImageFit::Cover,
          .radius = kCoverRadius * scale,
          .width = kCoverSize * scale,
          .height = kCoverSize * scale,
          .configure = [](Image& img) {
            img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
          },
      })
  );
  trackContent->addChild(std::move(coverWrap));

  // Title (34px Bold) + Artist (18px)
  trackContent->addChild(
      ui::label({
          .out = &m_titleLabel,
          .text = "",
          .fontSize = 34.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .width = 760.0F * scale,
          .maxLines = 1,
          .textAlign = TextAlign::Center,
      })
  );

  trackContent->addChild(
      ui::label({
          .out = &m_artistLabel,
          .text = "",
          .fontSize = 18.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .width = 760.0F * scale,
          .maxLines = 1,
          .textAlign = TextAlign::Center,
      })
  );

  // Synced lyric line (20px accent, MediaShade.qml lines 341-365)
  trackContent->addChild(
      ui::label({
          .out = &m_lyricLabel,
          .text = "",
          .fontSize = 20.0F * scale,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::Primary),
          .width = 760.0F * scale,
          .height = 42.0F * scale,
          .maxLines = 1,
          .textAlign = TextAlign::Center,
      })
  );

  // Seek bar (560px) + time row
  auto seekCol = ui::column({
      .align = FlexAlign::Stretch,
      .gap = 4.0F * scale,
      .width = kSeekWidth * scale,
  });

  seekCol->addChild(
      ui::slider({
          .out = &m_seekSlider,
          .minValue = 0.0F,
          .maxValue = 100.0F,
          .step = 1.0F,
          .trackHeight = 6.0F * scale,
          .thumbSize = 14.0F * scale,
          .controlHeight = 22.0F * scale,
          .wheelAdjustEnabled = false,
          .onValueChanged =
              [this](double val) {
                if (m_syncingSliders || !m_canSeek) {
                  return;
                }
                m_positionSec = val;
                if (m_elapsedLabel != nullptr) {
                  m_elapsedLabel->setText(formatDuration(val));
                }
              },
          .onDragEnd =
              [this] {
                if (m_syncingSliders || m_seekSlider == nullptr || !m_canSeek) {
                  return;
                }
                commitSeekSeconds(m_seekSlider->value());
              },
      })
  );

  seekCol->addChild(
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .width = kSeekWidth * scale},
          ui::label({
              .out = &m_elapsedLabel,
              .text = "0:00",
              .fontSize = 13.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          }),
          ui::label({
              .out = &m_durationLabel,
              .text = "0:00",
              .fontSize = 13.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          })
      )
  );
  trackContent->addChild(std::move(seekCol));

  // Round transport buttons: 56 / 76 / 104 / 76 / 56 with spacing 28 (MediaShade.qml lines 469-525)
  auto makeRoundBtn = [scale](
                          Button** out, std::string_view glyph, float diameter, float glyphSize, ButtonVariant variant,
                          std::function<void()> onClick
                      ) {
    const float sz = diameter * scale;
    return ui::button({
        .out = out,
        .glyph = std::string(glyph),
        .glyphSize = glyphSize * scale,
        .contentAlign = ButtonContentAlign::Center,
        .variant = variant,
        .minWidth = sz,
        .minHeight = sz,
        .maxWidth = sz,
        .maxHeight = sz,
        .paddingV = 0.0F,
        .paddingH = 0.0F,
        .radius = sz * 0.5F,
        .styleRadius = sz * 0.5F,
        .styleRadiusScale = 1.0F,
        .onClick = std::move(onClick),
        .configure = [](Button& b) {
          b.setAlign(FlexAlign::Center);
          b.setJustify(FlexJustify::Center);
          b.setTabStop(false);
        },
    });
  };

  auto transportRow = ui::row({
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = 28.0F * scale,
      .paddingV = 12.0F * scale,
  });

  transportRow->addChild(makeRoundBtn(&m_repeatButton, "repeat", 56.0F, 24.0F, ButtonVariant::Secondary, [this] {
    if (m_mpris == nullptr) {
      return;
    }
    const auto cur = m_mpris->loopStatusActive().value_or("None");
    const std::string next = cur == "None" ? "Playlist" : (cur == "Playlist" ? "Track" : "None");
    m_mpris->setLoopStatusActive(next);
    PanelManager::instance().refresh();
  }));

  transportRow->addChild(makeRoundBtn(&m_prevButton, "media-prev", 76.0F, 34.0F, ButtonVariant::Secondary, [this] {
    if (m_mpris != nullptr) {
      m_mpris->previousActive();
      PanelManager::instance().refresh();
    }
  }));

  transportRow->addChild(makeRoundBtn(&m_playPauseButton, "media-play", 104.0F, 48.0F, ButtonVariant::Primary, [this] {
    if (m_mpris != nullptr) {
      m_mpris->playPauseActive();
      PanelManager::instance().refresh();
    }
  }));

  transportRow->addChild(makeRoundBtn(&m_nextButton, "media-next", 76.0F, 34.0F, ButtonVariant::Secondary, [this] {
    if (m_mpris != nullptr) {
      m_mpris->nextActive();
      PanelManager::instance().refresh();
    }
  }));

  transportRow->addChild(makeRoundBtn(&m_queueButton, "playlist", 56.0F, 24.0F, ButtonVariant::Secondary, [this] {
    switchViewMode(ViewMode::Queue, true);
  }));

  trackContent->addChild(std::move(transportRow));

  // Centered volume bar below transport
  auto volRow = ui::row({
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = Style::spaceSm * scale,
      .paddingV = 8.0F * scale,
  });
  volRow->addChild(
      ui::button({
          .out = &m_muteButton,
          .glyph = "volume-high",
          .glyphSize = 22.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 36.0F * scale,
          .minHeight = 36.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 18.0F * scale,
          .onClick =
              [this] {
                if (m_volume <= 0.005) {
                  applyVolume(m_restoreVolume > 0.05 ? m_restoreVolume : 0.5);
                } else {
                  m_restoreVolume = m_volume;
                  applyVolume(0.0);
                }
              },
      })
  );
  volRow->addChild(
      ui::slider({
          .out = &m_volumeSlider,
          .minValue = 0.0F,
          .maxValue = 100.0F,
          .step = 1.0F,
          .trackHeight = 6.0F * scale,
          .thumbSize = 14.0F * scale,
          .controlHeight = 24.0F * scale,
          .width = kVolumeWidth * scale,
          .onValueChanged =
              [this](double pct) {
                if (m_syncingSliders) {
                  return;
                }
                applyVolume(std::clamp(pct / 100.0, 0.0, 1.0));
              },
      })
  );
  volRow->addChild(
      ui::label({
          .out = &m_volumeLabel,
          .text = "100%",
          .fontSize = 14.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .width = 44.0F * scale,
      })
  );
  trackContent->addChild(std::move(volRow));

  nowPlaying->addChild(std::move(trackContent));

  // Empty state (MediaShade.qml lines 701-724)
  auto emptyState = ui::column({
      .out = &m_emptyState,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = 16.0F * scale,
      .visible = false,
  });
  emptyState->addChild(
      ui::glyph({
          .glyph = "music",
          .glyphSize = 84.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      })
  );
  emptyState->addChild(
      ui::label({
          .text = "Nothing playing",
          .fontSize = 20.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      })
  );
  emptyState->addChild(
      ui::button({
          .text = "Open tmus library",
          .glyph = "playlist",
          .variant = ButtonVariant::Secondary,
          .onClick = [this] { switchViewMode(ViewMode::Library, true); },
      })
  );
  nowPlaying->addChild(std::move(emptyState));

  rootNode->addChild(std::move(nowPlaying));

  // --- Centered TmusView overlay (matches TmusView.qml: frameless floating list over full blurred cover) ---
  auto tmusCenterHost = ui::column({
      .out = &m_tmusCenterHost,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .visible = false,
      .configure = [](Flex& flex) { flex.setZIndex(4); },
  });

  auto tmusCard = ui::column({
      .out = &m_tmusCard,
      .align = FlexAlign::Stretch,
      .gap = 12.0F * scale,
      .paddingV = 10.0F * scale,
      .paddingH = 12.0F * scale,
      .width = kTmusCardWidth * scale,
      .height = kTmusCardHeight * scale,
  });

  auto tmusHeader = ui::row({
      .align = FlexAlign::Center,
      .gap = 8.0F * scale,
  });

  tmusHeader->addChild(
      ui::button({
          .out = &m_tmusModeButton,
          .glyph = "playlist",
          .glyphSize = 19.0F * scale,
          .variant = ButtonVariant::Secondary,
          .tooltip = "Toggle Queue / Library",
          .minWidth = 38.0F * scale,
          .minHeight = 38.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 19.0F * scale,
          .onClick =
              [this] {
                if (m_searchInput != nullptr && !m_searchInput->value().empty()) {
                  m_searchInput->setValue("");
                }
                if (m_viewMode == ViewMode::PlaylistTracks) {
                  switchViewMode(ViewMode::Library, true);
                } else if (m_viewMode == ViewMode::Library) {
                  switchViewMode(ViewMode::Queue, true);
                } else {
                  switchViewMode(ViewMode::Library, true);
                }
              },
      })
  );

  tmusHeader->addChild(
      ui::input({
          .out = &m_searchInput,
          .placeholder = "Search tmus",
          .fontSize = 15.0F * scale,
          .controlHeight = 38.0F * scale,
          .clearButtonEnabled = true,
          .flexGrow = 1.0F,
          .onChange =
              [this](const std::string& val) {
                m_pendingSearchQuery = val;
                if (val.empty()) {
                  m_searchDebounceMs = -1.0F;
                  if (m_viewMode == ViewMode::Search) {
                    switchViewMode(ViewMode::Queue, true);
                  }
                } else {
                  m_searchDebounceMs = kSearchDebounceDelayMs;
                }
              },
          .onSubmit =
              [this](const std::string& val) {
                if (!val.empty()) {
                  m_searchDebounceMs = -1.0F;
                  m_pendingSearchQuery = val;
                  fetchTmusSearch(val);
                }
              },
      })
  );

  tmusHeader->addChild(
      ui::label({
          .out = &m_tmusCountLabel,
          .text = "",
          .fontSize = 13.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      })
  );

  tmusHeader->addChild(
      ui::button({
          .out = &m_tmusBackButton,
          .glyph = "arrow-left",
          .glyphSize = 19.0F * scale,
          .variant = ButtonVariant::Ghost,
          .tooltip = "Back to Now Playing",
          .minWidth = 38.0F * scale,
          .minHeight = 38.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 19.0F * scale,
          .onClick = [this] { switchViewMode(ViewMode::NowPlaying, false); },
      })
  );

  tmusCard->addChild(std::move(tmusHeader));

  tmusCard->addChild(
      ui::label({
          .out = &m_tmusStatusLabel,
          .text = "",
          .fontSize = 14.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .textAlign = TextAlign::Center,
          .visible = false,
      })
  );

  tmusCard->addChild(
      ui::scrollView({
          .out = &m_tmusScroll,
          .state = &m_tmusScrollState,
          .contentScale = scale,
          .viewportPaddingH = 2.0F * scale,
          .viewportPaddingV = 2.0F * scale,
          .flexGrow = 1.0F,
          .configure =
              [scale](ScrollView& sv) {
                sv.content()->setDirection(FlexDirection::Vertical);
                sv.content()->setAlign(FlexAlign::Stretch);
                sv.content()->setGap(4.0F * scale);
              },
      })
  );

  tmusCard->addChild(
      ui::label({
          .text = "Space play/pause · ←/→ track · Shift+←/→ seek · Tab queue/library · / search · Esc back",
          .fontSize = 12.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .textAlign = TextAlign::Center,
      })
  );

  tmusCenterHost->addChild(std::move(tmusCard));
  rootNode->addChild(std::move(tmusCenterHost));

  setRoot(std::move(rootNode));
}

void MediaShadePanel::onOpen(std::string_view context) {
  m_open = true;
  m_pollAccumMs = 0.0F;
  if (m_spectrum != nullptr && m_spectrumListenerId == 0) {
    m_spectrumListenerId = m_spectrum->addChangeListener(kSpectrumBands, [] {});
  }
  if (context == "queue") {
    switchViewMode(ViewMode::Queue, true);
  } else if (context == "library") {
    switchViewMode(ViewMode::Library, true);
  } else if (context == "search") {
    switchViewMode(ViewMode::Queue, true);
    if (m_searchInput != nullptr) {
      m_pendingFocusArea = m_searchInput->inputArea();
    }
  } else {
    switchViewMode(ViewMode::NowPlaying, false);
  }
  syncMediaState(nullptr);
}

void MediaShadePanel::onClose() {
  if (m_spectrum != nullptr && m_spectrumListenerId != 0) {
    m_spectrum->removeChangeListener(m_spectrumListenerId);
    m_spectrumListenerId = 0;
  }
  m_open = false;
  m_searchDebounceMs = -1.0F;
  m_pendingFocusArea = nullptr;
}

bool MediaShadePanel::isContextActive(std::string_view context) const {
  if (!m_open) {
    return false;
  }
  if (context.empty() || context == "now") {
    return m_viewMode == ViewMode::NowPlaying;
  }
  if (context == "queue") {
    return m_viewMode == ViewMode::Queue;
  }
  if (context == "library") {
    return m_viewMode == ViewMode::Library || m_viewMode == ViewMode::PlaylistTracks;
  }
  return false;
}

InputArea* MediaShadePanel::takePendingFocusArea() {
  InputArea* area = m_pendingFocusArea;
  m_pendingFocusArea = nullptr;
  return area;
}

bool MediaShadePanel::handleGlobalKey(
    std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool /*repeat*/
) {
  if (!pressed || preedit) {
    return false;
  }

  const bool searchFocused =
      m_searchInput != nullptr && m_searchInput->inputArea() != nullptr && m_searchInput->inputArea()->focused();

  if (sym == XKB_KEY_Escape) {
    if (m_viewMode == ViewMode::PlaylistTracks) {
      switchViewMode(ViewMode::Library, true);
      return true;
    }
    if (m_viewMode != ViewMode::NowPlaying) {
      switchViewMode(ViewMode::NowPlaying, false);
      return true;
    }
    return false;
  }

  if (searchFocused) {
    return false;
  }

  const bool shift = (modifiers & KeyMod::Shift) != 0;
  const bool ctrl = (modifiers & KeyMod::Ctrl) != 0;

  if (sym == XKB_KEY_slash) {
    if (m_viewMode == ViewMode::NowPlaying) {
      switchViewMode(ViewMode::Queue, true);
    }
    if (m_searchInput != nullptr) {
      m_pendingFocusArea = m_searchInput->inputArea();
      PanelManager::instance().requestLayout();
    }
    return true;
  }

  if (sym == XKB_KEY_Tab) {
    if (m_viewMode == ViewMode::NowPlaying) {
      switchViewMode(ViewMode::Queue, true);
    } else if (m_viewMode == ViewMode::Queue) {
      switchViewMode(ViewMode::Library, true);
    } else {
      switchViewMode(ViewMode::NowPlaying, false);
    }
    return true;
  }

  if (sym == XKB_KEY_space && m_mpris != nullptr) {
    (void)m_mpris->playPauseActive();
    PanelManager::instance().refresh();
    return true;
  }

  if (ctrl && (sym == XKB_KEY_Up || sym == XKB_KEY_Down)) {
    const double delta = sym == XKB_KEY_Up ? 0.05 : -0.05;
    applyVolume(std::clamp(m_volume + delta, 0.0, 1.0));
    return true;
  }

  if ((sym == XKB_KEY_Left || sym == XKB_KEY_Right) && m_mpris != nullptr) {
    if (shift && m_canSeek && m_durationSec > 0.0) {
      const double target = std::clamp(m_positionSec + (sym == XKB_KEY_Left ? -5.0 : 5.0), 0.0, m_durationSec);
      commitSeekSeconds(target);
    } else if (sym == XKB_KEY_Left) {
      (void)m_mpris->previousActive();
      PanelManager::instance().refresh();
    } else {
      (void)m_mpris->nextActive();
      PanelManager::instance().refresh();
    }
    return true;
  }

  return false;
}

void MediaShadePanel::onFrameTick(float deltaMs, Renderer& renderer) {
  bool gotLyrics = false;
  bool gotTmus = false;
  {
    std::scoped_lock lock(m_async->mutex);
    if (m_async->lyricsDirty) {
      m_lyrics = m_async->lyricsLines;
      m_async->lyricsDirty = false;
      m_activeLyricIndex = -1;
      gotLyrics = true;
    }
    if (m_async->tmusDirty) {
      m_async->tmusDirty = false;
      m_tmusLoading = false;
      m_tmusRows = m_async->tmusRows;
      if (m_async->tmusTargetMode == ViewMode::Queue && m_async->tmusQueueIndex >= 0) {
        m_tmusQueueIndex = m_async->tmusQueueIndex;
      }
      m_tmusStatusText = m_async->tmusError;
      m_tmusRowsDirty = true;
      gotTmus = true;
    }
  }

  if (gotTmus) {
    rebuildTmusRows();
    PanelManager::instance().requestLayout();
  }

  if (m_searchDebounceMs >= 0.0F) {
    m_searchDebounceMs -= deltaMs;
    if (m_searchDebounceMs <= 0.0F) {
      m_searchDebounceMs = -1.0F;
      if (!m_pendingSearchQuery.empty()) {
        fetchTmusSearch(m_pendingSearchQuery);
      }
    }
  }

  if (m_visualizer != nullptr && m_spectrum != nullptr && m_spectrumListenerId != 0) {
    const auto& bands = m_spectrum->values(m_spectrumListenerId);
    if (!bands.empty()) {
      m_visualizer->setValues(bands);
    }
    const bool audioActive = !m_spectrum->idle() && m_playing;
    m_visualizer->setVisible(m_hasTrack && (audioActive || !m_visualizer->converged()));
    m_visualizer->advance(deltaMs, audioActive);
  }

  m_pollAccumMs += deltaMs;
  if (gotLyrics || m_pollAccumMs >= kPollIntervalMs) {
    m_pollAccumMs = 0.0F;
    syncMediaState(&renderer);
  }
}

void MediaShadePanel::doUpdate(Renderer& renderer) {
  syncMediaState(&renderer);
  if (m_tmusRowsDirty) {
    rebuildTmusRows();
  }
}

void MediaShadePanel::doLayout(Renderer& renderer, float width, float height) {
  if (root() == nullptr) {
    return;
  }
  const float scale = contentScale();
  root()->setSize(width, height);

  if (m_shadeBg != nullptr) {
    m_shadeBg->setPosition(0.0F, 0.0F);
    m_shadeBg->setSize(width, height);
    m_shadeBg->layout(renderer);
  }

  if (m_backdropArt != nullptr) {
    const Color topScrim = withAlpha(colorForRole(ColorRole::Surface), 0.52F);
    const Color midScrim = withAlpha(colorForRole(ColorRole::Surface), 0.58F);
    const Color botScrim = withAlpha(colorForRole(ColorRole::Surface), 0.76F);
    m_backdropArt->setPosition(0.0F, 0.0F);
    m_backdropArt->setSize(width, height);
    m_backdropArt->setScrim(
        ImageScrim{
            .direction = GradientDirection::Vertical,
            .stops = {{{0.0F, topScrim}, {0.5F, midScrim}, {1.0F, botScrim}}},
            .enabled = true,
        }
    );
  }

  // Trigger artwork decode after geometry is set so decodeTargetSize sees final bounds
  refreshArtworkTextures(renderer);

  if (m_backdropArt != nullptr) {
    m_backdropArt->setVisible(m_hasTrack && m_backdropArt->hasImage());
    m_backdropArt->layout(renderer);
  }

  if (m_dismissArea != nullptr) {
    m_dismissArea->setPosition(0.0F, 0.0F);
    m_dismissArea->setSize(width, height);
  }

  if (m_visualizer != nullptr) {
    const float visH = kVisualizerHeight * scale;
    m_visualizer->setPosition(0.0F, std::max(0.0F, height - visH));
    m_visualizer->setSize(width, visH);
    m_visualizer->layout(renderer);
  }

  if (m_nowPlayingView != nullptr) {
    m_nowPlayingView->setPosition(0.0F, 0.0F);
    m_nowPlayingView->setSize(width, height);
    m_nowPlayingView->layout(renderer);
  }

  if (m_tmusCenterHost != nullptr) {
    if (m_tmusCard != nullptr) {
      const float cardW = std::min(kTmusCardWidth * scale, std::max(360.0F, width - 64.0F * scale));
      const float cardH = std::min(kTmusCardHeight * scale, std::max(360.0F, height - 110.0F * scale));
      m_tmusCard->setSize(cardW, cardH);
    }
    refreshTmusThumbnails(renderer);
    m_tmusCenterHost->setPosition(0.0F, 0.0F);
    m_tmusCenterHost->setSize(width, std::max(0.0F, height - 48.0F * scale));
    m_tmusCenterHost->layout(renderer);
    for (const auto& entry : m_tmusThumbs) {
      if (entry.row != nullptr && entry.hitArea != nullptr) {
        entry.hitArea->setPosition(0.0F, 0.0F);
        entry.hitArea->setSize(entry.row->width(), entry.row->height());
      }
    }
  }
}

void MediaShadePanel::syncMediaState(Renderer* renderer) {
  std::optional<MprisPlayerInfo> active;
  if (m_mpris != nullptr) {
    active = m_mpris->activePlayer();
  }

  const bool hasTrack = active.has_value() && !active->title.empty();
  m_hasTrack = hasTrack;

  if (m_trackContent != nullptr) {
    m_trackContent->setVisible(hasTrack);
  }
  if (m_emptyState != nullptr) {
    m_emptyState->setVisible(!hasTrack);
  }

  if (!hasTrack) {
    m_playing = false;
    m_canSeek = false;
    if (!m_trackKey.empty()) {
      m_trackKey.clear();
      m_artUrl.clear();
      m_artPath.clear();
      m_loadedArtPath.clear();
      m_lyrics.clear();
      m_activeLyricIndex = -1;
      if (m_lyricLabel != nullptr) {
        m_lyricLabel->setText("");
      }
      if (renderer != nullptr) {
        if (m_coverArt != nullptr) {
          m_coverArt->clear(*renderer);
        }
        if (m_backdropArt != nullptr) {
          m_backdropArt->clear(*renderer);
        }
      }
    }
    return;
  }

  const auto& player = *active;
  m_playing = player.playbackStatus == "Playing";
  m_durationSec = player.lengthUs > 0 ? static_cast<double>(player.lengthUs) / 1'000'000.0 : 0.0;
  m_canSeek = player.canSeek && m_durationSec > 0.0;

  if (m_seekSlider == nullptr || !m_seekSlider->dragging()) {
    m_positionSec = std::clamp(
        static_cast<double>(std::max<std::int64_t>(0, player.positionUs)) / 1'000'000.0, 0.0,
        m_durationSec > 0.0 ? m_durationSec : 1e9
    );
  }

  const std::string artist = mpris::joinArtists(player.artists);
  if (m_titleLabel != nullptr) {
    m_titleLabel->setText(player.title);
  }
  if (m_artistLabel != nullptr) {
    m_artistLabel->setText(artist.empty() ? player.album : artist);
  }

  m_syncingSliders = true;
  if (m_seekSlider != nullptr) {
    m_seekSlider->setEnabled(m_canSeek);
    m_seekSlider->setRange(0.0, std::max(1.0, m_durationSec));
    if (!m_seekSlider->dragging()) {
      m_seekSlider->setValue(m_positionSec);
    }
  }
  if (m_elapsedLabel != nullptr) {
    m_elapsedLabel->setText(formatDuration(m_positionSec));
  }
  if (m_durationLabel != nullptr) {
    m_durationLabel->setText(formatDuration(m_durationSec));
  }

  if (m_volumeSlider != nullptr && !m_volumeSlider->dragging()) {
    m_volume = std::clamp(player.volume, 0.0, 1.0);
    m_volumeSlider->setValue(std::round(m_volume * 100.0));
  }
  if (m_muteButton != nullptr) {
    m_muteButton->setGlyph(volumeGlyphFor(m_volume));
  }
  if (m_volumeLabel != nullptr) {
    m_volumeLabel->setText(std::format("{}%", static_cast<int>(std::round(m_volume * 100.0))));
  }
  m_syncingSliders = false;

  if (m_playPauseButton != nullptr) {
    m_playPauseButton->setGlyph(m_playing ? "media-pause" : "media-play");
    m_playPauseButton->setEnabled(player.canPlay || player.canPause || player.canControl);
  }
  if (m_prevButton != nullptr) {
    m_prevButton->setEnabled(player.canGoPrevious);
  }
  if (m_nextButton != nullptr) {
    m_nextButton->setEnabled(player.canGoNext);
  }
  if (m_repeatButton != nullptr) {
    m_repeatButton->setGlyph(repeatGlyphFor(player.loopStatus));
    m_repeatButton->setVariant(player.loopStatus != "None" ? ButtonVariant::Primary : ButtonVariant::Secondary);
  }

  const std::string nextTrackKey = artist + "\x1f" + player.title;
  if (nextTrackKey != m_trackKey) {
    m_trackKey = nextTrackKey;
    m_lyrics.clear();
    m_activeLyricIndex = -1;
    if (m_lyricLabel != nullptr) {
      m_lyricLabel->setText("");
    }
    startLyricsFetch(artist, player.title, static_cast<int>(std::round(m_durationSec)));
  }

  const std::string rawArt = mpris::effectiveArtUrl(player);
  const std::string effectiveArt = upgradeArtUrl(rawArt);
  if (effectiveArt != m_artUrl || m_artPath.empty()) {
    if (effectiveArt != m_artUrl) {
      m_artUrl = effectiveArt;
      m_loadedArtPath.clear();
    }
    const std::weak_ptr<void> alive = m_aliveGuard;
    m_artPath = mpris::resolveArtworkSource(
        m_httpClient, m_pendingArtDownloads, effectiveArt,
        [this, alive, effectiveArt] {
          if (alive.expired()) {
            return;
          }
          m_artPath = mpris::cachedArtworkPath(effectiveArt);
          m_loadedArtPath.clear();
          PanelManager::instance().requestLayout();
        },
        alive
    );
    // Fallback to raw (non-upgraded) cached art if upgraded URL is still downloading or 404s
    if (m_artPath.empty() && rawArt != effectiveArt) {
      m_artPath = mpris::resolveArtworkSource(
          m_httpClient, m_pendingArtDownloads, rawArt,
          [this, alive, rawArt] {
            if (alive.expired() || !m_artPath.empty()) {
              return;
            }
            m_artPath = mpris::cachedArtworkPath(rawArt);
            m_loadedArtPath.clear();
            PanelManager::instance().requestLayout();
          },
          alive
      );
    }
  }
  if (renderer != nullptr && !m_artPath.empty() && m_artPath != m_loadedArtPath) {
    refreshArtworkTextures(*renderer);
    PanelManager::instance().requestLayout();
  }

  updateCurrentLyric(m_positionSec);
}

void MediaShadePanel::refreshArtworkTextures(Renderer& renderer) {
  if (m_artPath.empty() || m_artPath == m_loadedArtPath) {
    return;
  }
  m_loadedArtPath = m_artPath;
  if (m_coverArt != nullptr) {
    (void)m_coverArt->setSourceFile(
        renderer, m_artPath,
        ImageSourceOptions{.targetSize = kCoverDecodeSize, .mipmap = true, .centerSquareCrop = true}
    );
  }
  if (m_backdropArt != nullptr) {
    (void)m_backdropArt->setSourceFile(
        renderer, m_artPath,
        ImageSourceOptions{.targetSize = 0, .blurRadius = kBackdropBlurRadius}
    );
  }
}

void MediaShadePanel::startLyricsFetch(const std::string& artist, const std::string& title, int durationSec) {
  std::uint64_t generation = 0;
  {
    std::scoped_lock lock(m_async->mutex);
    generation = ++m_async->lyricsGeneration;
    m_async->lyricsDirty = false;
  }

  std::vector<std::string> args = {resolveLyricsHelperPath(), artist, title};
  if (durationSec > 0) {
    args.push_back(std::to_string(durationSec));
  }

  auto state = m_async;
  process::RunOptions opts;
  opts.timeout = std::chrono::milliseconds(10000);
  opts.maxOutputBytes = 512 * 1024;

  (void)process::runAsync(
      args,
      process::RunCallbacks{
          .onExit =
              [state, generation](process::RunResult result) {
                std::vector<LyricLine> parsed;
                if (result.exitCode == 0 && !result.out.empty()) {
                  try {
                    const auto doc = nlohmann::json::parse(result.out);
                    if (doc.is_array()) {
                      parsed.reserve(doc.size());
                      for (const auto& item : doc) {
                        if (!item.is_object() || !item.contains("time") || !item.contains("text")) {
                          continue;
                        }
                        if (!item["time"].is_number() || !item["text"].is_string()) {
                          continue;
                        }
                        parsed.push_back(LyricLine{
                            .timeSec = item["time"].get<double>(),
                            .text = item["text"].get<std::string>(),
                        });
                      }
                    }
                  } catch (...) {
                    parsed.clear();
                  }
                }
                std::scoped_lock lock(state->mutex);
                if (state->lyricsGeneration != generation) {
                  return;
                }
                state->lyricsLines = std::move(parsed);
                state->lyricsDirty = true;
              },
      },
      opts
  );
}

void MediaShadePanel::updateCurrentLyric(double positionSec) {
  if (m_lyricLabel == nullptr) {
    return;
  }
  if (m_lyrics.empty()) {
    if (m_activeLyricIndex != -1) {
      m_activeLyricIndex = -1;
      m_lyricLabel->setText("");
    }
    return;
  }

  int lo = 0;
  int hi = static_cast<int>(m_lyrics.size()) - 1;
  int found = -1;
  while (lo <= hi) {
    const int mid = lo + (hi - lo) / 2;
    if (m_lyrics[static_cast<std::size_t>(mid)].timeSec <= positionSec + 0.15) {
      found = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }

  if (found != m_activeLyricIndex) {
    m_activeLyricIndex = found;
    m_lyricLabel->setText(found >= 0 ? m_lyrics[static_cast<std::size_t>(found)].text : "");
  }
}

void MediaShadePanel::switchViewMode(ViewMode mode, bool fetch) {
  m_viewMode = mode;
  const bool inNowPlaying = (mode == ViewMode::NowPlaying);

  if (m_nowPlayingView != nullptr) {
    m_nowPlayingView->setVisible(inNowPlaying);
  }
  if (m_tmusCenterHost != nullptr) {
    m_tmusCenterHost->setVisible(!inNowPlaying);
  }
  if (m_queueButton != nullptr) {
    m_queueButton->setVariant(!inNowPlaying ? ButtonVariant::Primary : ButtonVariant::Secondary);
  }
  if (m_tmusModeButton != nullptr) {
    if (mode == ViewMode::PlaylistTracks) {
      m_tmusModeButton->setGlyph("arrow-left");
      m_tmusModeButton->setVariant(ButtonVariant::Primary);
    } else if (mode == ViewMode::Library) {
      m_tmusModeButton->setGlyph("heart");
      m_tmusModeButton->setVariant(ButtonVariant::Primary);
    } else {
      m_tmusModeButton->setGlyph("playlist");
      m_tmusModeButton->setVariant(ButtonVariant::Secondary);
    }
  }
  if (m_searchInput != nullptr) {
    if (mode == ViewMode::PlaylistTracks && !m_playlistTitle.empty()) {
      m_searchInput->setPlaceholder(m_playlistTitle);
    } else {
      m_searchInput->setPlaceholder("Search tmus");
    }
  }

  if (fetch && !inNowPlaying) {
    if (mode == ViewMode::Queue) {
      fetchTmusQueue();
    } else if (mode == ViewMode::Library) {
      fetchTmusLibrary();
    }
  }
  PanelManager::instance().requestLayout();
}

void MediaShadePanel::fetchTmusQueue() {
  m_tmusLoading = true;
  m_tmusStatusText = "Loading queue...";
  m_tmusRowsDirty = true;
  runTmusQueryAsync({resolveTmusPath(), "queue", "--json"}, ViewMode::Queue);
}

void MediaShadePanel::fetchTmusLibrary() {
  m_tmusLoading = true;
  m_tmusStatusText = "Loading library...";
  m_tmusRowsDirty = true;
  runTmusQueryAsync({resolveTmusPath(), "library", "--json"}, ViewMode::Library);
}

void MediaShadePanel::fetchTmusPlaylistTracks(const std::string& playlistId, const std::string& playlistTitle) {
  m_playlistId = playlistId;
  m_playlistTitle = playlistTitle;
  switchViewMode(ViewMode::PlaylistTracks, false);
  m_tmusLoading = true;
  m_tmusStatusText = "Loading playlist...";
  m_tmusRowsDirty = true;
  runTmusQueryAsync({resolveTmusPath(), "library-tracks", playlistId, "--json"}, ViewMode::PlaylistTracks);
}

void MediaShadePanel::fetchTmusSearch(const std::string& query) {
  switchViewMode(ViewMode::Search, false);
  m_tmusLoading = true;
  m_tmusStatusText = "Searching tmus...";
  m_tmusRowsDirty = true;
  runTmusQueryAsync({resolveTmusPath(), "search", "--json", "--kind", "tracks", query}, ViewMode::Search);
}

void MediaShadePanel::runTmusQueryAsync(std::vector<std::string> args, ViewMode targetMode) {
  std::uint64_t generation = 0;
  {
    std::scoped_lock lock(m_async->mutex);
    generation = ++m_async->tmusGeneration;
    m_async->tmusDirty = false;
  }

  auto state = m_async;
  process::RunOptions opts;
  opts.timeout = std::chrono::milliseconds(15000);
  opts.maxOutputBytes = 4 * 1024 * 1024;

  (void)process::runAsync(
      args,
      process::RunCallbacks{
          .onExit =
              [state, generation, targetMode](process::RunResult result) {
                std::vector<TmusRow> rows;
                int queueIdx = -1;
                std::string error;

                if (result.exitCode != 0 || result.out.empty()) {
                  error = result.timedOut ? "tmus timed out" : "tmus daemon not running or returned empty";
                } else {
                  try {
                    const auto doc = nlohmann::json::parse(result.out);
                    if (targetMode == ViewMode::Queue && doc.is_object()) {
                      if (doc.contains("index") && doc["index"].is_number_integer()) {
                        queueIdx = doc["index"].get<int>();
                      }
                      if (doc.contains("tracks") && doc["tracks"].is_array()) {
                        std::size_t idx = 0;
                        for (const auto& entry : doc["tracks"]) {
                          const auto& tr = (entry.is_object() && entry.contains("track")) ? entry["track"] : entry;
                          std::string art = tr.value("art_url", "");
                          if (art.empty()) {
                            art = tr.value("art", "");
                          }
                          rows.push_back(TmusRow{
                              .originalIndex = idx++,
                              .id = extractTmusId(tr),
                              .title = tr.value("title", ""),
                              .subtitle = joinArtistsJson(tr.contains("artists") ? tr["artists"] : nlohmann::json{}),
                              .artUrl = std::move(art),
                              .isPlaylist = false,
                          });
                        }
                      }
                    } else if (targetMode == ViewMode::Library && doc.is_array()) {
                      std::size_t idx = 0;
                      for (const auto& entry : doc) {
                        std::string art = entry.value("art_url", "");
                        if (art.empty()) {
                          art = entry.value("art", "");
                        }
                        rows.push_back(TmusRow{
                            .originalIndex = idx++,
                            .id = extractTmusId(entry),
                            .title = entry.value("title", "Playlist"),
                            .subtitle = "Playlist",
                            .artUrl = std::move(art),
                            .isPlaylist = true,
                        });
                      }
                    } else {
                      const auto& arr = doc.is_array()
                          ? doc
                          : (doc.is_object() && doc.contains("tracks") && doc["tracks"].is_array() ? doc["tracks"]
                                                                                                   : nlohmann::json::array());
                      std::size_t idx = 0;
                      for (const auto& entry : arr) {
                        const auto& tr = (entry.is_object() && entry.contains("track")) ? entry["track"] : entry;
                        std::string art = tr.value("art_url", "");
                        if (art.empty()) {
                          art = tr.value("art", "");
                        }
                        rows.push_back(TmusRow{
                            .originalIndex = idx++,
                            .id = extractTmusId(tr),
                            .title = tr.value("title", ""),
                            .subtitle = joinArtistsJson(tr.contains("artists") ? tr["artists"] : nlohmann::json{}),
                            .artUrl = std::move(art),
                            .isPlaylist = false,
                        });
                      }
                    }
                  } catch (...) {
                    error = "Failed to parse tmus JSON response";
                  }
                }

                std::scoped_lock lock(state->mutex);
                if (state->tmusGeneration != generation) {
                  return;
                }
                state->tmusTargetMode = targetMode;
                state->tmusRows = std::move(rows);
                state->tmusQueueIndex = queueIdx;
                state->tmusError = std::move(error);
                state->tmusDirty = true;
              },
      },
      opts
  );
}

void MediaShadePanel::rebuildTmusRows() {
  m_tmusRowsDirty = false;
  if (m_tmusScroll == nullptr) {
    return;
  }
  const float scale = contentScale();

  if (m_tmusCountLabel != nullptr) {
    if (m_tmusRows.empty()) {
      m_tmusCountLabel->setText("");
    } else if (m_viewMode == ViewMode::Queue && m_tmusQueueIndex >= 0) {
      m_tmusCountLabel->setText(std::format("{} / {}", m_tmusQueueIndex + 1, m_tmusRows.size()));
    } else {
      m_tmusCountLabel->setText(std::to_string(m_tmusRows.size()));
    }
  }

  if (m_tmusStatusLabel != nullptr) {
    if (m_tmusLoading || !m_tmusStatusText.empty() || m_tmusRows.empty()) {
      std::string msg = m_tmusStatusText;
      if (msg.empty() && m_tmusRows.empty()) {
        msg = m_viewMode == ViewMode::Search ? "No matching tracks" : "List is empty";
      }
      m_tmusStatusLabel->setText(msg);
      m_tmusStatusLabel->setVisible(!msg.empty());
    } else {
      m_tmusStatusLabel->setVisible(false);
    }
  }

  auto* content = m_tmusScroll->content();
  while (!content->children().empty()) {
    (void)content->removeChild(content->children().back().get());
  }
  m_visibleTmusRows.clear();
  m_tmusThumbs.clear();

  // Window around currently playing queue index so huge 1200+ queues render instantaneously with covers
  std::size_t winStart = 0;
  std::size_t winEnd = std::min(m_tmusRows.size(), kMaxRenderedTmusRows);
  if (m_viewMode == ViewMode::Queue && m_tmusQueueIndex >= 0
      && static_cast<std::size_t>(m_tmusQueueIndex) < m_tmusRows.size()) {
    const auto qIdx = static_cast<std::size_t>(m_tmusQueueIndex);
    winStart = qIdx > kMaxWindowBefore ? qIdx - kMaxWindowBefore : 0;
    winEnd = std::min(m_tmusRows.size(), qIdx + kMaxWindowAfter);
  }

  std::size_t playingVisiblePos = 0;
  for (std::size_t rawIdx = winStart; rawIdx < winEnd; ++rawIdx) {
    const auto& item = m_tmusRows[rawIdx];
    const std::size_t localIdx = m_visibleTmusRows.size();
    m_visibleTmusRows.push_back(item);

    const bool isPlayingRow = (m_viewMode == ViewMode::Queue && static_cast<int>(item.originalIndex) == m_tmusQueueIndex);
    if (isPlayingRow) {
      playingVisiblePos = localIdx;
    }

    // 2-line rich row matching TmusView.qml: number/eq + 40x40 rounded cover + Title / Artist (fits 7+ rows)
    auto rowHost = ui::row({
        .align = FlexAlign::Center,
        .gap = 12.0F * scale,
        .paddingV = 5.0F * scale,
        .paddingH = 12.0F * scale,
        .fill = isPlayingRow ? std::optional<ColorSpec>(colorSpecFromRole(ColorRole::Primary, 0.16F)) : std::nullopt,
        .radius = 10.0F * scale,
        .minHeight = 50.0F * scale,
    });
    rowHost->setFillWidth(true);

    Flex* rowPtr = rowHost.get();

    // Click & hover target layered over the row
    InputArea* clickArea = nullptr;
    rowHost->addChild(
        ui::inputArea({
            .out = &clickArea,
            .cursorShape = 9,
            .zIndex = 10,
            .participatesInLayout = false,
            .onEnter =
                [rowPtr, isPlayingRow](const InputArea::PointerData&) {
                  if (!isPlayingRow) {
                    rowPtr->setFill(colorSpecFromRole(ColorRole::OnSurface, 0.08F));
                  }
                },
            .onLeave =
                [rowPtr, isPlayingRow] {
                  if (!isPlayingRow) {
                    rowPtr->clearFill();
                  }
                },
            .onClick = [this, localIdx](const InputArea::PointerData&) { activateTmusRow(localIdx); },
        })
    );

    // Left track number or playing EQ glyph
    if (isPlayingRow) {
      rowHost->addChild(
          ui::glyph({
              .glyph = "activity",
              .glyphSize = 22.0F * scale,
              .color = colorSpecFromRole(ColorRole::Primary),
              .width = 40.0F * scale,
          })
      );
    } else {
      rowHost->addChild(
          ui::label({
              .text = std::to_string(item.originalIndex + 1),
              .fontSize = 15.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .width = 40.0F * scale,
              .textAlign = TextAlign::End,
          })
      );
    }

    // 40x40 rounded square track cover thumbnail
    Image* thumbImg = nullptr;
    auto thumbBox = ui::column({
        .align = FlexAlign::Center,
        .justify = FlexJustify::Center,
        .fill = colorSpecFromRole(ColorRole::SurfaceContainer, 0.65F),
        .radius = 7.0F * scale,
        .width = 40.0F * scale,
        .height = 40.0F * scale,
    });
    thumbBox->addChild(
        ui::image({
            .out = &thumbImg,
            .fit = ImageFit::Cover,
            .radius = 7.0F * scale,
            .width = 40.0F * scale,
            .height = 40.0F * scale,
            .configure = [](Image& img) {
              img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
            },
        })
    );
    rowHost->addChild(std::move(thumbBox));

    m_tmusThumbs.push_back(TmusRowThumb{
        .row = rowPtr,
        .hitArea = clickArea,
        .image = thumbImg,
        .artUrl = item.artUrl,
        .loadedPath = {},
    });

    // Two-line Title + Artist column
    auto textCol = ui::column({
        .align = FlexAlign::Stretch,
        .justify = FlexJustify::Center,
        .gap = 1.0F * scale,
        .flexGrow = 1.0F,
    });
    textCol->addChild(
        ui::label({
            .text = item.title,
            .fontSize = 15.5F * scale,
            .fontWeight = isPlayingRow ? FontWeight::Bold : FontWeight::Medium,
            .color = colorSpecFromRole(isPlayingRow ? ColorRole::Primary : ColorRole::OnSurface),
            .maxLines = 1,
        })
    );
    if (!item.subtitle.empty()) {
      textCol->addChild(
          ui::label({
              .text = item.subtitle,
              .fontSize = 12.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
          })
      );
    }
    rowHost->addChild(std::move(textCol));

    content->addChild(std::move(rowHost));
  }

  m_tmusScroll->requestScrollToOffset(
      m_viewMode == ViewMode::Queue && playingVisiblePos > 3
          ? static_cast<float>(playingVisiblePos - 3) * (54.0F * scale)
          : 0.0F
  );
}

void MediaShadePanel::refreshTmusThumbnails(Renderer& renderer) {
  if (m_tmusThumbs.empty()) {
    return;
  }
  const std::weak_ptr<void> alive = m_aliveGuard;
  for (auto& thumb : m_tmusThumbs) {
    if (thumb.image == nullptr || thumb.artUrl.empty() || !thumb.loadedPath.empty()) {
      continue;
    }
    const std::string localPath = mpris::resolveArtworkSource(
        m_httpClient, m_pendingThumbDownloads, thumb.artUrl,
        [alive] {
          if (alive.expired()) {
            return;
          }
          PanelManager::instance().requestLayout();
        },
        alive
    );
    if (!localPath.empty()) {
      thumb.loadedPath = localPath;
      (void)thumb.image->setSourceFile(
          renderer, localPath,
          ImageSourceOptions{.targetSize = kRowThumbDecodeSize, .mipmap = true, .centerSquareCrop = true}
      );
    }
  }
}

void MediaShadePanel::activateTmusRow(std::size_t rowIdx) {
  if (rowIdx >= m_visibleTmusRows.size()) {
    return;
  }
  const auto& item = m_visibleTmusRows[rowIdx];
  const std::string bin = resolveTmusPath();

  if (m_viewMode == ViewMode::Library && item.isPlaylist) {
    if (!item.id.empty()) {
      fetchTmusPlaylistTracks(item.id, item.title);
    }
    return;
  }

  if (m_viewMode == ViewMode::Queue) {
    m_tmusQueueIndex = static_cast<int>(item.originalIndex);
    (void)process::runAsync(std::vector<std::string>{bin, "queue-goto", std::to_string(item.originalIndex)});
    rebuildTmusRows();
    return;
  }

  if (m_viewMode == ViewMode::PlaylistTracks && !m_playlistId.empty() && !item.id.empty()) {
    (void)process::runAsync(std::vector<std::string>{bin, "play-playlist", m_playlistId, "--track", item.id});
    return;
  }

  if (m_viewMode == ViewMode::Search) {
    std::string ids;
    int startIdx = -1;
    int validCount = 0;
    for (std::size_t i = 0; i < m_visibleTmusRows.size(); ++i) {
      if (m_visibleTmusRows[i].id.empty()) {
        continue;
      }
      if (i == rowIdx) {
        startIdx = validCount;
      }
      if (!ids.empty()) {
        ids += ",";
      }
      ids += m_visibleTmusRows[i].id;
      ++validCount;
    }
    if (!ids.empty()) {
      if (startIdx < 0) {
        startIdx = 0;
      }
      (void)process::runAsync(std::vector<std::string>{bin, "play-context", ids, "--start", std::to_string(startIdx)});
    }
  }
}

void MediaShadePanel::commitSeekSeconds(double seconds) {
  if (m_mpris == nullptr || !m_canSeek) {
    return;
  }
  const auto clamped = std::clamp(seconds, 0.0, m_durationSec);
  m_positionSec = clamped;
  (void)m_mpris->setPositionActive(static_cast<std::int64_t>(std::llround(clamped * 1'000'000.0)));
  updateCurrentLyric(clamped);
}

void MediaShadePanel::applyVolume(double volume) {
  const double clamped = std::clamp(volume, 0.0, 1.0);
  m_volume = clamped;
  if (m_mpris != nullptr) {
    (void)m_mpris->setVolumeActive(clamped);
  }
  m_syncingSliders = true;
  if (m_volumeSlider != nullptr && !m_volumeSlider->dragging()) {
    m_volumeSlider->setValue(std::round(clamped * 100.0));
  }
  if (m_muteButton != nullptr) {
    m_muteButton->setGlyph(volumeGlyphFor(clamped));
  }
  if (m_volumeLabel != nullptr) {
    m_volumeLabel->setText(std::format("{}%", static_cast<int>(std::round(clamped * 100.0))));
  }
  m_syncingSliders = false;
}
