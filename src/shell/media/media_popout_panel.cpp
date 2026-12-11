#include "shell/media/media_popout_panel.h"

#include "config/config_service.h"
#include "core/input/key_modifiers.h"
#include "dbus/mpris/mpris_art.h"
#include "dbus/mpris/mpris_service.h"
#include "net/http_client.h"
#include "pipewire/pipewire_spectrum.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "shell/panel/panel_manager.h"
#include "shell/visuals/audio_visualizer.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/controls/slider.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  constexpr float kCoverSize = 86.0F;
  constexpr float kVisualizerHeight = 36.0F;
  constexpr float kPollIntervalMs = 250.0F;
  constexpr int kSpectrumBands = 24;

  std::string toUpperAscii(std::string s) {
    for (char& ch : s) {
      ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return s;
  }

} // namespace

MediaPopoutPanel::MediaPopoutPanel(
    MprisService* mpris, HttpClient* httpClient, PipeWireSpectrum* spectrum, ConfigService* config
)
    : m_mpris(mpris), m_httpClient(httpClient), m_spectrum(spectrum), m_config(config) {}

MediaPopoutPanel::~MediaPopoutPanel() { m_aliveGuard.reset(); }

std::string MediaPopoutPanel::upgradeArtUrl(std::string_view url) {
  std::string s(url);
  if (s.contains("sndcdn.com/")) {
    if (const auto pos = s.rfind("-large."); pos != std::string::npos) {
      s.replace(pos, 7, "-t500x500.");
    }
  }
  return s;
}

std::string MediaPopoutPanel::formatDuration(double seconds) {
  const auto total = static_cast<long long>(std::max(0.0, std::floor(seconds)));
  const long long mins = total / 60;
  const long long secs = total % 60;
  return std::format("{}:{:02}", mins, secs);
}

void MediaPopoutPanel::create() {
  const float scale = contentScale();
  auto rootNode = ui::node({});

  // Blurred cover backdrop melting smoothly into the bar above (matches MediaPopout.qml)
  rootNode->addChild(
      ui::image({
          .out = &m_backdropArt,
          .fit = ImageFit::Cover,
          .styleRadius = Style::radiusMd,
          .styleRadiusScale = scale,
          .visible = false,
          .configure = [](Image& img) {
            img.setZIndex(0);
            img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
          },
      })
  );

  // Mirrored bottom spectrum bars
  auto vis = std::make_unique<AudioVisualizer>();
  vis->setWave(false);
  vis->setMirrored(true);
  vis->setCentered(false);
  vis->setOpacity(0.36F);
  vis->setGradient(colorSpecFromRole(ColorRole::Primary), colorSpecFromRole(ColorRole::Primary));
  vis->setZIndex(1);
  vis->setVisible(false);
  m_visualizer = vis.get();
  rootNode->addChild(std::move(vis));

  // Foreground content
  auto content = ui::column({
      .out = &m_content,
      .align = FlexAlign::Stretch,
      .gap = 10.0F * scale,
      .paddingV = 14.0F * scale,
      .paddingH = 16.0F * scale,
      .configure = [](Flex& f) { f.setZIndex(2); },
  });

  // Top row: 86x86 cover + player header + title/artist
  auto topRow = ui::row({
      .align = FlexAlign::Center,
      .gap = 14.0F * scale,
  });

  topRow->addChild(
      ui::image({
          .out = &m_coverArt,
          .fit = ImageFit::Cover,
          .radius = 12.0F * scale,
          .width = kCoverSize * scale,
          .height = kCoverSize * scale,
          .configure = [](Image& img) {
            img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
          },
      })
  );

  auto metaCol = ui::column({
      .align = FlexAlign::Stretch,
      .gap = 3.0F * scale,
      .flexGrow = 1.0F,
  });

  auto headerRow = ui::row({
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = 6.0F * scale,
  });
  headerRow->addChild(
      ui::label({
          .out = &m_playerLabel,
          .text = "TMUS",
          .fontSize = 11.0F * scale,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .flexGrow = 1.0F,
      })
  );
  headerRow->addChild(
      ui::button({
          .glyph = "playlist",
          .glyphSize = 16.0F * scale,
          .variant = ButtonVariant::Ghost,
          .tooltip = "Open tmus queue",
          .minWidth = 28.0F * scale,
          .minHeight = 28.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 8.0F * scale,
          .onClick = [] { PanelManager::instance().openPanel("media-shade", PanelOpenRequest{.context = "queue"}); },
      })
  );
  headerRow->addChild(
      ui::button({
          .glyph = "maximize",
          .glyphSize = 15.0F * scale,
          .variant = ButtonVariant::Ghost,
          .tooltip = "Open full MediaShade",
          .minWidth = 28.0F * scale,
          .minHeight = 28.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 8.0F * scale,
          .onClick = [] { PanelManager::instance().openPanel("media-shade", PanelOpenRequest{}); },
      })
  );
  metaCol->addChild(std::move(headerRow));

  metaCol->addChild(
      ui::label({
          .out = &m_titleLabel,
          .text = "Nothing playing",
          .fontSize = 17.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      })
  );

  metaCol->addChild(
      ui::label({
          .out = &m_artistLabel,
          .text = "",
          .fontSize = 13.5F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
      })
  );

  topRow->addChild(std::move(metaCol));
  content->addChild(std::move(topRow));

  // Seek slider + time labels
  auto seekCol = ui::column({
      .align = FlexAlign::Stretch,
      .gap = 2.0F * scale,
  });
  seekCol->addChild(
      ui::slider({
          .out = &m_seekSlider,
          .minValue = 0.0F,
          .maxValue = 100.0F,
          .step = 1.0F,
          .trackHeight = 5.0F * scale,
          .thumbSize = 12.0F * scale,
          .controlHeight = 18.0F * scale,
          .wheelAdjustEnabled = false,
          .onValueChanged =
              [this](double val) {
                if (m_syncing || !m_canSeek) {
                  return;
                }
                m_positionSec = val;
                if (m_elapsedLabel != nullptr) {
                  m_elapsedLabel->setText(formatDuration(val));
                }
              },
          .onDragEnd =
              [this] {
                if (!m_syncing && m_seekSlider != nullptr && m_canSeek) {
                  commitSeek(m_seekSlider->value());
                }
              },
      })
  );
  seekCol->addChild(
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween},
          ui::label({
              .out = &m_elapsedLabel,
              .text = "0:00",
              .fontSize = 11.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          }),
          ui::label({
              .out = &m_durationLabel,
              .text = "0:00",
              .fontSize = 11.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          })
      )
  );
  content->addChild(std::move(seekCol));

  // Transport row with squircle primary Play/Pause button (matches qs-ref-media-popout.png)
  auto ctrlRow = ui::row({
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .paddingH = 6.0F * scale,
  });

  ctrlRow->addChild(
      ui::button({
          .out = &m_muteButton,
          .glyph = "volume-high",
          .glyphSize = 18.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 34.0F * scale,
          .minHeight = 34.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 10.0F * scale,
          .onClick =
              [this] {
                if (m_mpris == nullptr) {
                  return;
                }
                if (m_volume <= 0.005) {
                  m_volume = m_restoreVolume > 0.05 ? m_restoreVolume : 0.5;
                } else {
                  m_restoreVolume = m_volume;
                  m_volume = 0.0;
                }
                (void)m_mpris->setVolumeActive(m_volume);
              },
      })
  );

  ctrlRow->addChild(
      ui::button({
          .out = &m_shuffleButton,
          .glyph = "shuffle",
          .glyphSize = 18.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 34.0F * scale,
          .minHeight = 34.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 10.0F * scale,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->setShuffleActive(!m_mpris->shuffleActive().value_or(false));
                  PanelManager::instance().refresh();
                }
              },
      })
  );

  ctrlRow->addChild(
      ui::button({
          .out = &m_prevButton,
          .glyph = "media-prev",
          .glyphSize = 22.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 38.0F * scale,
          .minHeight = 38.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 12.0F * scale,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->previousActive();
                  PanelManager::instance().refresh();
                }
              },
      })
  );

  // Signature squircle play/pause button (50x50, radius 16)
  ctrlRow->addChild(
      ui::button({
          .out = &m_playPauseButton,
          .glyph = "media-play",
          .glyphSize = 26.0F * scale,
          .variant = ButtonVariant::Primary,
          .minWidth = 50.0F * scale,
          .minHeight = 50.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 16.0F * scale,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->playPauseActive();
                  PanelManager::instance().refresh();
                }
              },
      })
  );

  ctrlRow->addChild(
      ui::button({
          .out = &m_nextButton,
          .glyph = "media-next",
          .glyphSize = 22.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 38.0F * scale,
          .minHeight = 38.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 12.0F * scale,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->nextActive();
                  PanelManager::instance().refresh();
                }
              },
      })
  );

  ctrlRow->addChild(
      ui::button({
          .out = &m_repeatButton,
          .glyph = "repeat",
          .glyphSize = 18.0F * scale,
          .variant = ButtonVariant::Ghost,
          .minWidth = 34.0F * scale,
          .minHeight = 34.0F * scale,
          .paddingV = 0.0F,
          .paddingH = 0.0F,
          .radius = 10.0F * scale,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  const auto cur = m_mpris->loopStatusActive().value_or("None");
                  const std::string next = cur == "None" ? "Playlist" : (cur == "Playlist" ? "Track" : "None");
                  (void)m_mpris->setLoopStatusActive(next);
                  PanelManager::instance().refresh();
                }
              },
      })
  );

  content->addChild(std::move(ctrlRow));
  rootNode->addChild(std::move(content));
  setRoot(std::move(rootNode));
}

void MediaPopoutPanel::onOpen(std::string_view /*context*/) {
  m_open = true;
  m_pollAccumMs = 0.0F;
  if (m_spectrum != nullptr && m_spectrumListenerId == 0) {
    m_spectrumListenerId = m_spectrum->addChangeListener(kSpectrumBands, [] {});
  }
  syncState(nullptr);
}

void MediaPopoutPanel::onClose() {
  if (m_spectrum != nullptr && m_spectrumListenerId != 0) {
    m_spectrum->removeChangeListener(m_spectrumListenerId);
    m_spectrumListenerId = 0;
  }
  m_open = false;
}

bool MediaPopoutPanel::handleGlobalKey(
    std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool /*repeat*/
) {
  if (!pressed || preedit || m_mpris == nullptr) {
    return false;
  }
  if (sym == XKB_KEY_space) {
    (void)m_mpris->playPauseActive();
    PanelManager::instance().refresh();
    return true;
  }
  if ((modifiers & KeyMod::Shift) != 0 && (sym == XKB_KEY_Left || sym == XKB_KEY_Right) && m_canSeek) {
    commitSeek(std::clamp(m_positionSec + (sym == XKB_KEY_Left ? -5.0 : 5.0), 0.0, m_durationSec));
    return true;
  }
  if ((modifiers & KeyMod::Ctrl) != 0 && sym == XKB_KEY_Left) {
    (void)m_mpris->previousActive();
    return true;
  }
  if ((modifiers & KeyMod::Ctrl) != 0 && sym == XKB_KEY_Right) {
    (void)m_mpris->nextActive();
    return true;
  }
  return false;
}

void MediaPopoutPanel::onFrameTick(float deltaMs, Renderer& renderer) {
  if (m_visualizer != nullptr && m_spectrum != nullptr && m_spectrumListenerId != 0) {
    const auto& bands = m_spectrum->values(m_spectrumListenerId);
    if (!bands.empty()) {
      m_visualizer->setValues(bands);
    }
    const bool active = !m_spectrum->idle() && m_playing;
    m_visualizer->setVisible(m_hasTrack && (active || !m_visualizer->converged()));
    m_visualizer->advance(deltaMs, active);
  }
  m_pollAccumMs += deltaMs;
  if (m_pollAccumMs >= kPollIntervalMs) {
    m_pollAccumMs = 0.0F;
    syncState(&renderer);
  }
}

void MediaPopoutPanel::doUpdate(Renderer& renderer) { syncState(&renderer); }

void MediaPopoutPanel::doLayout(Renderer& renderer, float width, float height) {
  if (root() == nullptr) {
    return;
  }
  const float scale = contentScale();
  root()->setSize(width, height);

  if (m_backdropArt != nullptr) {
    const Color topSolid = withAlpha(colorForRole(ColorRole::Surface), 0.94F);
    const Color midScrim = withAlpha(colorForRole(ColorRole::Surface), 0.62F);
    const Color botScrim = withAlpha(colorForRole(ColorRole::Surface), 0.72F);
    m_backdropArt->setPosition(0.0F, 0.0F);
    m_backdropArt->setSize(width, height);
    m_backdropArt->setScrim(
        ImageScrim{
            .direction = GradientDirection::Vertical,
            .stops = {{{0.0F, topSolid}, {0.35F, midScrim}, {1.0F, botScrim}}},
            .enabled = true,
        }
    );
  }

  refreshArt(renderer);

  if (m_backdropArt != nullptr) {
    m_backdropArt->setVisible(m_hasTrack && m_backdropArt->hasImage());
    m_backdropArt->layout(renderer);
  }

  if (m_visualizer != nullptr) {
    const float vh = kVisualizerHeight * scale;
    m_visualizer->setPosition(0.0F, std::max(0.0F, height - vh));
    m_visualizer->setSize(width, vh);
    m_visualizer->layout(renderer);
  }

  if (m_content != nullptr) {
    m_content->setPosition(0.0F, 0.0F);
    m_content->setSize(width, height);
    m_content->layout(renderer);
  }
}

void MediaPopoutPanel::syncState(Renderer* renderer) {
  std::optional<MprisPlayerInfo> active;
  if (m_mpris != nullptr) {
    active = m_mpris->activePlayer();
  }
  m_hasTrack = active.has_value() && !active->title.empty();
  if (!m_hasTrack) {
    m_playing = false;
    m_canSeek = false;
    if (m_titleLabel != nullptr) {
      m_titleLabel->setText("Nothing playing");
    }
    if (m_artistLabel != nullptr) {
      m_artistLabel->setText("");
    }
    return;
  }

  const auto& p = *active;
  m_playing = p.playbackStatus == "Playing";
  m_durationSec = p.lengthUs > 0 ? static_cast<double>(p.lengthUs) / 1'000'000.0 : 0.0;
  m_canSeek = p.canSeek && m_durationSec > 0.0;
  if (m_seekSlider == nullptr || !m_seekSlider->dragging()) {
    m_positionSec = std::clamp(
        static_cast<double>(std::max<std::int64_t>(0, p.positionUs)) / 1'000'000.0, 0.0,
        m_durationSec > 0.0 ? m_durationSec : 1e9
    );
  }
  m_volume = std::clamp(p.volume, 0.0, 1.0);

  if (m_playerLabel != nullptr) {
    m_playerLabel->setText(toUpperAscii(p.identity.empty() ? "MEDIA" : p.identity));
  }
  if (m_titleLabel != nullptr) {
    m_titleLabel->setText(p.title);
  }
  if (m_artistLabel != nullptr) {
    m_artistLabel->setText(mpris::joinArtists(p.artists));
  }

  m_syncing = true;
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
  m_syncing = false;

  if (m_playPauseButton != nullptr) {
    m_playPauseButton->setGlyph(m_playing ? "media-pause" : "media-play");
  }
  if (m_muteButton != nullptr) {
    m_muteButton->setGlyph(m_volume <= 0.005 ? "volume-mute" : (m_volume < 0.5 ? "volume-low" : "volume-high"));
  }
  if (m_shuffleButton != nullptr) {
    m_shuffleButton->setVariant(p.shuffle ? ButtonVariant::Primary : ButtonVariant::Ghost);
  }
  if (m_repeatButton != nullptr) {
    m_repeatButton->setGlyph(p.loopStatus == "Track" ? "repeat-once" : "repeat");
    m_repeatButton->setVariant(p.loopStatus != "None" ? ButtonVariant::Primary : ButtonVariant::Ghost);
  }

  const std::string rawArt = mpris::effectiveArtUrl(p);
  const std::string upgraded = upgradeArtUrl(rawArt);
  if (upgraded != m_artUrl || m_artPath.empty()) {
    if (upgraded != m_artUrl) {
      m_artUrl = upgraded;
      m_loadedArtPath.clear();
    }
    const std::weak_ptr<void> alive = m_aliveGuard;
    m_artPath = mpris::resolveArtworkSource(
        m_httpClient, m_pendingArt, upgraded,
        [this, alive, upgraded] {
          if (alive.expired()) {
            return;
          }
          m_artPath = mpris::cachedArtworkPath(upgraded);
          m_loadedArtPath.clear();
          PanelManager::instance().requestLayout();
        },
        alive
    );
  }
  if (renderer != nullptr && !m_artPath.empty() && m_artPath != m_loadedArtPath) {
    refreshArt(*renderer);
    PanelManager::instance().requestLayout();
  }
}

void MediaPopoutPanel::refreshArt(Renderer& renderer) {
  if (m_artPath.empty() || m_artPath == m_loadedArtPath) {
    return;
  }
  m_loadedArtPath = m_artPath;
  if (m_coverArt != nullptr) {
    (void)m_coverArt->setSourceFile(
        renderer, m_artPath, ImageSourceOptions{.targetSize = 256, .mipmap = true, .centerSquareCrop = true}
    );
  }
  if (m_backdropArt != nullptr) {
    (void)m_backdropArt->setSourceFile(
        renderer, m_artPath, ImageSourceOptions{.targetSize = 0, .blurRadius = 16.0F}
    );
  }
}

void MediaPopoutPanel::commitSeek(double seconds) {
  if (m_mpris == nullptr || !m_canSeek) {
    return;
  }
  const double clamped = std::clamp(seconds, 0.0, m_durationSec);
  m_positionSec = clamped;
  (void)m_mpris->setPositionActive(static_cast<std::int64_t>(std::llround(clamped * 1'000'000.0)));
}
