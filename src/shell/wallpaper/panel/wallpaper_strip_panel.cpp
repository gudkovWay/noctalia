#include "shell/wallpaper/panel/wallpaper_strip_panel.h"

#include "config/config_service.h"
#include "core/random.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "shell/panel/panel_manager.h"
#include "system/process.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <regex>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  // Proportions matched directly to quickshell-dots WallpaperPicker.qml (qs-ref-wallpaper.png)
  constexpr float kThumbW = 288.0F;
  constexpr float kThumbH = 162.0F;
  constexpr float kSideScale = 0.82F;
  constexpr float kGap = 12.0F;
  constexpr float kBottomMargin = 32.0F;
  constexpr float kSideMargin = 28.0F;
  constexpr float kTagWidth = 156.0F;
  constexpr float kTagRowHeight = 36.0F;
  constexpr float kTileRadius = 14.0F;
  constexpr int kThumbDecodeSize = 576;

  std::string lowerExt(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& ch : ext) {
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
  }

  void notifySkwdWallStaticImage(const std::string& imagePath) {
    // If skwd-wall-vk is running a video wallpaper, stop it and update last-applied.json
    // so Noctalia's Wallpaper::syncSkwdWallState() seamlessly renders static image + audio FX.
    const char* xdgCache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path cacheBase;
    if (xdgCache != nullptr && xdgCache[0] != '\0') {
      cacheBase = xdgCache;
    } else if (home != nullptr && home[0] != '\0') {
      cacheBase = std::filesystem::path(home) / ".cache";
    }
    if (cacheBase.empty()) {
      return;
    }
    const auto stateFile = cacheBase / "skwd-wall-v2" / "last-applied.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(stateFile, ec) || ec) {
      return;
    }

    (void)process::runAsync(std::vector<std::string>{"pkill", "-x", "skwd-wall-vk"});

    nlohmann::json doc = nlohmann::json::object();
    doc["any"] = nlohmann::json{
        {"path", imagePath},
        {"type", "image"},
    };
    std::ofstream out(stateFile, std::ios::trunc);
    if (out.is_open()) {
      out << doc.dump(2);
    }
  }

} // namespace

WallpaperStripPanel::WallpaperStripPanel(
    WaylandConnection* wayland, ConfigService* config, std::function<void()> openDesktopEditor
)
    : m_wayland(wayland), m_config(config), m_openDesktopEditor(std::move(openDesktopEditor)) {}

WallpaperStripPanel::~WallpaperStripPanel() = default;

bool WallpaperStripPanel::isImagePath(const std::filesystem::path& p) {
  const auto ext = lowerExt(p);
  return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".webp" || ext == ".jxl" || ext == ".bmp"
      || ext == ".avif";
}

std::string WallpaperStripPanel::prettifyFilename(const std::string& path) {
  std::string stem = std::filesystem::path(path).stem().string();
  static const std::regex kResSuffix(R"([-_.]?\d{3,5}x\d{1,5}([-_.].*)?$)");
  stem = std::regex_replace(stem, kResSuffix, "");
  for (char& ch : stem) {
    if (ch == '-' || ch == '_') {
      ch = ' ';
    }
  }
  while (!stem.empty() && stem.front() == ' ') {
    stem.erase(stem.begin());
  }
  while (!stem.empty() && stem.back() == ' ') {
    stem.pop_back();
  }
  return stem.empty() ? std::filesystem::path(path).stem().string() : stem;
}

void WallpaperStripPanel::create() {
  const float scale = contentScale();
  auto rootNode = ui::node({});

  // Fullscreen dismiss + wheel scroll catcher
  rootNode->addChild(
      ui::inputArea({
          .out = &m_dismissArea,
          .zIndex = 0,
          .onClick = [](const InputArea::PointerData&) { PanelManager::instance().closePanel(); },
          .onAxis =
              [this](const InputArea::PointerData& data) {
                if (data.axisValue > 0.0) {
                  step(1);
                } else if (data.axisValue < 0.0) {
                  step(-1);
                }
              },
      })
  );

  // Left vertical tag folder list (Anime 31, Invertible 1, NSFW 3...)
  rootNode->addChild(
      ui::column({
          .out = &m_tagColumn,
          .align = FlexAlign::Stretch,
          .justify = FlexJustify::Center,
          .gap = 2.0F * scale,
          .width = kTagWidth * scale,
          .configure = [](Flex& f) { f.setZIndex(4); },
      })
  );

  // 7 horizontal carousel tile slots (-3 .. 0 .. +3)
  for (int i = 0; i < kSlotCount; ++i) {
    const int offset = i - kHalfSlots;
    const bool isCenter = (offset == 0);
    TileSlot& slot = m_slots[i];
    slot.offset = offset;

    auto frame = ui::column({
        .out = &slot.frame,
        .align = FlexAlign::Center,
        .justify = FlexJustify::Center,
        .fill = colorSpecFromRole(ColorRole::Surface, 0.65F),
        .radius = kTileRadius * scale,
        .border = isCenter ? std::optional<ColorSpec>(colorSpecFromRole(ColorRole::Primary)) : std::nullopt,
        .borderWidth = isCenter ? 2.5F * scale : 0.0F,
        .visible = false,
        .configure = [isCenter](Flex& f) { f.setZIndex(isCenter ? 3 : 2); },
    });

    frame->addChild(
        ui::image({
            .out = &slot.image,
            .fit = ImageFit::Cover,
            .radius = (kTileRadius - 1.5F) * scale,
            .configure = [](Image& img) {
              img.setAsyncReadyCallback([] { PanelManager::instance().requestLayout(); });
            },
        })
    );

    frame->addChild(
        ui::inputArea({
            .out = &slot.hitArea,
            .cursorShape = 9,
            .zIndex = 6,
            .participatesInLayout = false,
            .onClick =
                [this, offset](const InputArea::PointerData&) {
                  if (offset == 0) {
                    applySelected(true);
                  } else {
                    step(offset);
                  }
                },
            .onAxis =
                [this](const InputArea::PointerData& data) {
                  if (data.axisValue > 0.0) {
                    step(1);
                  } else if (data.axisValue < 0.0) {
                    step(-1);
                  }
                },
        })
    );

    if (isCenter) {
      // Top-right check badge for applied wallpaper
      auto badge = ui::box({
          .out = &slot.appliedBadge,
          .fill = colorSpecFromRole(ColorRole::Primary),
          .radius = 12.0F * scale,
          .width = 24.0F * scale,
          .height = 24.0F * scale,
          .visible = false,
          .participatesInLayout = false,
          .configure = [](Box& b) { b.setZIndex(8); },
      });
      badge->addChild(
          ui::glyph({
              .glyph = "check",
              .glyphSize = 15.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnPrimary),
              .width = 24.0F * scale,
              .height = 24.0F * scale,
          })
      );
      frame->addChild(std::move(badge));

      // Bottom-left customize button (E -> desktop widgets editor)
      frame->addChild(
          ui::button({
              .out = &slot.editButton,
              .glyph = "layout-grid",
              .glyphSize = 14.0F * scale,
              .variant = ButtonVariant::Secondary,
              .tooltip = "Edit desktop widgets (E)",
              .minWidth = 26.0F * scale,
              .minHeight = 26.0F * scale,
              .paddingV = 0.0F,
              .paddingH = 0.0F,
              .radius = 13.0F * scale,
              .participatesInLayout = false,
              .onClick =
                  [this] {
                    applySelected(false);
                    m_keepWindowsHiddenOnClose = true;
                    PanelManager::instance().closePanel();
                    if (m_openDesktopEditor) {
                      m_openDesktopEditor();
                    }
                  },
              .configure = [](Button& b) {
                b.setZIndex(9);
                b.setTabStop(false);
              },
          })
      );
    }

    rootNode->addChild(std::move(frame));
  }

  // Bottom title (centered below selected tile) + right counter (1 / 31)
  rootNode->addChild(
      ui::label({
          .out = &m_titleLabel,
          .text = "",
          .fontSize = 15.0F * scale,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
          .textAlign = TextAlign::Center,
          .configure = [](Label& l) { l.setZIndex(5); },
      })
  );

  rootNode->addChild(
      ui::label({
          .out = &m_counterLabel,
          .text = "",
          .fontSize = 13.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .textAlign = TextAlign::End,
          .configure = [](Label& l) { l.setZIndex(5); },
      })
  );

  setRoot(std::move(rootNode));
}

void WallpaperStripPanel::onOpen(std::string_view /*context*/) {
  m_open = true;
  m_keepWindowsHiddenOnClose = false;
  if (m_config != nullptr) {
    m_currentWallpaper = m_config->getPaletteWallpaperPath();
  }
  scanFolders();
  selectCurrentWallpaper();
  m_tagsDirty = true;
  triggerWindowsFade(true);
}

void WallpaperStripPanel::onClose() {
  if (m_open && !m_keepWindowsHiddenOnClose) {
    triggerWindowsFade(false);
  }
  m_open = false;
  m_keepWindowsHiddenOnClose = false;
}

void WallpaperStripPanel::triggerWindowsFade(bool hide) {
  const char* home = std::getenv("HOME");
  if (home == nullptr || home[0] == '\0') {
    return;
  }
  const auto script = std::filesystem::path(home) / ".config" / "hypr" / "scripts" / "windows-fade.sh";
  std::error_code ec;
  if (std::filesystem::is_regular_file(script, ec) && !ec) {
    (void)process::runAsync(std::vector<std::string>{script.string(), hide ? "hide" : "show"});
  }
}

void WallpaperStripPanel::scanFolders() {
  m_tags.clear();

  std::filesystem::path rootDir;
  if (m_config != nullptr && !m_config->config().wallpaper.directory.empty()) {
    rootDir = m_config->config().wallpaper.directory;
  }
  if (rootDir.empty()) {
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
      rootDir = std::filesystem::path(home) / "Pictures" / "Wallpapers";
    }
  }

  std::error_code ec;
  if (rootDir.empty() || !std::filesystem::is_directory(rootDir, ec) || ec) {
    return;
  }

  std::vector<std::filesystem::path> subdirs;
  std::vector<std::string> rootFiles;

  for (const auto& entry : std::filesystem::directory_iterator(rootDir, ec)) {
    if (ec) {
      break;
    }
    const auto name = entry.path().filename().string();
    if (!name.empty() && name.front() == '.') {
      continue;
    }
    if (entry.is_directory(ec)) {
      subdirs.push_back(entry.path());
    } else if (entry.is_regular_file(ec) && isImagePath(entry.path())) {
      rootFiles.push_back(entry.path().string());
    }
  }

  std::sort(subdirs.begin(), subdirs.end());
  for (const auto& sub : subdirs) {
    TagFolder folder;
    folder.name = sub.filename().string();
    folder.dir = sub;
    for (const auto& f : std::filesystem::directory_iterator(sub, ec)) {
      if (ec) {
        break;
      }
      if (f.is_regular_file(ec) && isImagePath(f.path())) {
        folder.files.push_back(f.path().string());
      }
    }
    if (!folder.files.empty()) {
      std::sort(folder.files.begin(), folder.files.end());
      m_tags.push_back(std::move(folder));
    }
  }

  if (!rootFiles.empty()) {
    std::sort(rootFiles.begin(), rootFiles.end());
    m_tags.push_back(TagFolder{.name = "Wallpapers", .dir = rootDir, .files = std::move(rootFiles)});
  }
}

void WallpaperStripPanel::selectCurrentWallpaper() {
  if (m_tags.empty()) {
    m_tagIndex = 0;
    m_selectedIndex = 0;
    return;
  }
  for (std::size_t t = 0; t < m_tags.size(); ++t) {
    const auto& files = m_tags[t].files;
    for (std::size_t i = 0; i < files.size(); ++i) {
      if (files[i] == m_currentWallpaper) {
        m_tagIndex = t;
        m_selectedIndex = i;
        return;
      }
    }
  }
  m_tagIndex = std::min(m_tagIndex, m_tags.size() - 1);
  m_selectedIndex = 0;
}

void WallpaperStripPanel::step(int delta) {
  if (m_tags.empty() || m_tagIndex >= m_tags.size()) {
    return;
  }
  const auto n = static_cast<int>(m_tags[m_tagIndex].files.size());
  if (n <= 1) {
    return;
  }
  const int cur = static_cast<int>(m_selectedIndex);
  m_selectedIndex = static_cast<std::size_t>(((cur + delta) % n + n) % n);
  PanelManager::instance().requestLayout();
}

void WallpaperStripPanel::switchTag(int delta) {
  if (m_tags.size() < 2) {
    return;
  }
  const int n = static_cast<int>(m_tags.size());
  const int cur = static_cast<int>(m_tagIndex);
  m_tagIndex = static_cast<std::size_t>(((cur + delta) % n + n) % n);
  m_selectedIndex = 0;
  m_tagsDirty = true;
  PanelManager::instance().requestLayout();
}

void WallpaperStripPanel::pickRandom() {
  if (m_tags.empty() || m_tagIndex >= m_tags.size()) {
    return;
  }
  const auto n = m_tags[m_tagIndex].files.size();
  if (n < 2) {
    return;
  }
  const std::size_t offset = 1 + (static_cast<std::size_t>(std::rand()) % (n - 1));
  m_selectedIndex = (m_selectedIndex + offset) % n;
  PanelManager::instance().requestLayout();
}

std::vector<std::string> WallpaperStripPanel::allMonitorConnectors() const {
  std::vector<std::string> connectors;
  if (m_wayland != nullptr) {
    for (const auto& output : m_wayland->outputs()) {
      if (!output.connectorName.empty()) {
        connectors.push_back(output.connectorName);
      }
    }
  }
  return connectors;
}

void WallpaperStripPanel::applySelected(bool closeAfter) {
  if (m_config == nullptr || m_tags.empty() || m_tagIndex >= m_tags.size()) {
    return;
  }
  const auto& files = m_tags[m_tagIndex].files;
  if (m_selectedIndex >= files.size()) {
    return;
  }
  const std::string& path = files[m_selectedIndex];
  m_currentWallpaper = path;
  notifySkwdWallStaticImage(path);
  m_config->applyWallpaperSelection(std::nullopt, path, nullptr, allMonitorConnectors());
  if (closeAfter) {
    PanelManager::instance().closePanel();
  } else {
    PanelManager::instance().requestLayout();
  }
}

bool WallpaperStripPanel::handleGlobalKey(
    std::uint32_t sym, std::uint32_t /*modifiers*/, bool pressed, bool preedit, bool /*repeat*/
) {
  if (!pressed || preedit) {
    return false;
  }
  switch (sym) {
  case XKB_KEY_Escape:
    return false;
  case XKB_KEY_Left:
  case XKB_KEY_h:
    step(-1);
    return true;
  case XKB_KEY_Right:
  case XKB_KEY_l:
    step(1);
    return true;
  case XKB_KEY_Up:
  case XKB_KEY_k:
    switchTag(-1);
    return true;
  case XKB_KEY_Down:
  case XKB_KEY_j:
    switchTag(1);
    return true;
  case XKB_KEY_space:
    applySelected(false);
    return true;
  case XKB_KEY_Return:
  case XKB_KEY_KP_Enter:
    applySelected(true);
    return true;
  case XKB_KEY_r:
  case XKB_KEY_R:
  case XKB_KEY_Cyrillic_ka:
    pickRandom();
    return true;
  case XKB_KEY_e:
  case XKB_KEY_E:
  case XKB_KEY_Cyrillic_u:
    applySelected(false);
    m_keepWindowsHiddenOnClose = true;
    PanelManager::instance().closePanel();
    if (m_openDesktopEditor) {
      m_openDesktopEditor();
    }
    return true;
  default:
    return false;
  }
}

void WallpaperStripPanel::rebuildTagList() {
  m_tagsDirty = false;
  if (m_tagColumn == nullptr) {
    return;
  }
  const float scale = contentScale();
  while (!m_tagColumn->children().empty()) {
    (void)m_tagColumn->removeChild(m_tagColumn->children().back().get());
  }

  for (std::size_t i = 0; i < m_tags.size(); ++i) {
    const bool active = (i == m_tagIndex);
    const auto& tag = m_tags[i];

    auto row = ui::row({
        .align = FlexAlign::Center,
        .gap = 8.0F * scale,
        .paddingV = 4.0F * scale,
        .paddingH = 6.0F * scale,
        .fill = active ? std::optional<ColorSpec>(colorSpecFromRole(ColorRole::Surface, 0.45F))
                       : std::optional<ColorSpec>(colorSpecFromRole(ColorRole::Surface, 0.20F)),
        .radius = 8.0F * scale,
        .minHeight = kTagRowHeight * scale,
    });

    // Left vertical accent indicator bar (matches WallpaperPicker.qml highlight)
    row->addChild(
        ui::box({
            .fill = active ? colorSpecFromRole(ColorRole::Primary) : colorSpecFromRole(ColorRole::OnSurface, 0.0F),
            .radius = 2.0F * scale,
            .width = 3.0F * scale,
            .height = 18.0F * scale,
        })
    );

    row->addChild(
        ui::label({
            .text = tag.name,
            .fontSize = 14.0F * scale,
            .fontWeight = active ? FontWeight::Bold : FontWeight::Normal,
            .color = colorSpecFromRole(active ? ColorRole::OnSurface : ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .flexGrow = 1.0F,
        })
    );

    row->addChild(
        ui::label({
            .text = std::to_string(tag.files.size()),
            .fontSize = 13.0F * scale,
            .fontWeight = active ? FontWeight::Bold : FontWeight::Normal,
            .color = colorSpecFromRole(active ? ColorRole::Primary : ColorRole::OnSurfaceVariant),
        })
    );

    row->addChild(
        ui::button({
            .variant = ButtonVariant::Ghost,
            .width = kTagWidth * scale,
            .height = kTagRowHeight * scale,
            .participatesInLayout = false,
            .onClick =
                [this, i] {
                  m_tagIndex = i;
                  m_selectedIndex = 0;
                  m_tagsDirty = true;
                  PanelManager::instance().requestLayout();
                },
            .configure = [](Button& b) {
              b.setOpacity(0.0F);
              b.setZIndex(10);
              b.setTabStop(false);
            },
        })
    );

    m_tagColumn->addChild(std::move(row));
  }
}

void WallpaperStripPanel::syncSlots(Renderer* renderer) {
  if (m_tags.empty() || m_tagIndex >= m_tags.size() || m_tags[m_tagIndex].files.empty()) {
    for (auto& slot : m_slots) {
      if (slot.frame != nullptr) {
        slot.frame->setVisible(false);
      }
    }
    if (m_titleLabel != nullptr) {
      m_titleLabel->setText("No wallpaper folders found");
    }
    if (m_counterLabel != nullptr) {
      m_counterLabel->setText("");
    }
    return;
  }

  const auto& files = m_tags[m_tagIndex].files;
  const int n = static_cast<int>(files.size());
  const int cur = static_cast<int>(m_selectedIndex % files.size());
  const bool loop = n >= 5;

  for (int i = 0; i < kSlotCount; ++i) {
    TileSlot& slot = m_slots[i];
    if (slot.frame == nullptr || slot.image == nullptr) {
      continue;
    }

    int targetIdx = cur + slot.offset;
    bool visible = true;
    if (loop) {
      targetIdx = ((targetIdx % n) + n) % n;
    } else if (targetIdx < 0 || targetIdx >= n) {
      visible = false;
    }

    slot.frame->setVisible(visible);
    if (!visible) {
      continue;
    }

    const int absOff = std::abs(slot.offset);
    const float alpha = absOff == 0 ? 1.0F : (absOff == 1 ? 0.62F : (absOff == 2 ? 0.30F : 0.12F));
    slot.frame->setOpacity(alpha);

    const std::string& path = files[static_cast<std::size_t>(targetIdx)];
    if (renderer != nullptr && path != slot.loadedPath) {
      slot.loadedPath = path;
      (void)slot.image->setSourceFile(
          *renderer, path, ImageSourceOptions{.targetSize = kThumbDecodeSize, .mipmap = true}
      );
    }

    if (slot.offset == 0 && slot.appliedBadge != nullptr) {
      slot.appliedBadge->setVisible(path == m_currentWallpaper);
    }
  }

  if (m_titleLabel != nullptr) {
    m_titleLabel->setText(prettifyFilename(files[static_cast<std::size_t>(cur)]));
  }
  if (m_counterLabel != nullptr) {
    m_counterLabel->setText(std::format("{} / {}", cur + 1, n));
  }
}

void WallpaperStripPanel::doUpdate(Renderer& renderer) {
  if (m_tagsDirty) {
    rebuildTagList();
  }
  syncSlots(&renderer);
}

void WallpaperStripPanel::doLayout(Renderer& renderer, float width, float height) {
  if (root() == nullptr) {
    return;
  }
  const float scale = contentScale();
  root()->setSize(width, height);

  if (m_tagsDirty) {
    rebuildTagList();
  }

  if (m_dismissArea != nullptr) {
    m_dismissArea->setPosition(0.0F, 0.0F);
    m_dismissArea->setSize(width, height);
  }

  const float mainW = kThumbW * scale;
  const float mainH = kThumbH * scale;
  const float sideW = mainW * kSideScale;
  const float sideH = mainH * kSideScale;
  const float gap = kGap * scale;
  const float stripTop = height - mainH - (kBottomMargin + 36.0F) * scale;
  const float centerX = width * 0.5F;

  // Position all 7 carousel tiles around centerX
  for (int i = 0; i < kSlotCount; ++i) {
    TileSlot& slot = m_slots[i];
    if (slot.frame == nullptr || slot.image == nullptr) {
      continue;
    }
    const int off = slot.offset;
    const bool isCenter = (off == 0);
    const float w = isCenter ? mainW : sideW;
    const float h = isCenter ? mainH : sideH;

    float x = centerX - mainW * 0.5F;
    if (off < 0) {
      const int k = -off;
      x = centerX - mainW * 0.5F - static_cast<float>(k) * (sideW + gap);
    } else if (off > 0) {
      x = centerX + mainW * 0.5F + gap + static_cast<float>(off - 1) * (sideW + gap);
    }
    const float y = stripTop + (mainH - h) * 0.5F;

    slot.frame->setPosition(x, y);
    slot.frame->setSize(w, h);
    const float pad = isCenter ? 2.5F * scale : 0.0F;
    slot.image->setPosition(pad, pad);
    slot.image->setSize(std::max(1.0F, w - pad * 2.0F), std::max(1.0F, h - pad * 2.0F));
    if (slot.hitArea != nullptr) {
      slot.hitArea->setPosition(0.0F, 0.0F);
      slot.hitArea->setSize(w, h);
    }
    if (slot.appliedBadge != nullptr) {
      slot.appliedBadge->setPosition(w - 32.0F * scale, 8.0F * scale);
    }
    if (slot.editButton != nullptr) {
      slot.editButton->setPosition(8.0F * scale, h - 34.0F * scale);
    }
  }

  // Decode slot images after geometry is set
  syncSlots(&renderer);

  // Fade/hide side tiles that would overlap the left tag list (mirrored on right for symmetry)
  const float tagRightEdge = (kSideMargin + kTagWidth + 16.0F) * scale;
  const float rightCutoff = width - tagRightEdge;
  for (auto& slot : m_slots) {
    if (slot.frame != nullptr && slot.frame->visible()) {
      if (slot.offset != 0) {
        const float sx = slot.frame->x();
        const float sw = slot.frame->width();
        if (sx + sw < tagRightEdge + 24.0F * scale || sx > rightCutoff - 24.0F * scale) {
          slot.frame->setVisible(false);
          continue;
        }
        if (sx < tagRightEdge) {
          slot.frame->setOpacity(slot.frame->opacity() * 0.35F);
        } else if (sx + sw > rightCutoff) {
          slot.frame->setOpacity(slot.frame->opacity() * 0.35F);
        }
      }
      slot.frame->layout(renderer);
      if (slot.image != nullptr) {
        slot.image->layout(renderer);
      }
    }
  }

  // Position left tag column vertically centered with the strip
  if (m_tagColumn != nullptr) {
    const float colH = std::min(mainH, static_cast<float>(std::max<std::size_t>(1, m_tags.size())) * kTagRowHeight * scale);
    m_tagColumn->setPosition(kSideMargin * scale, stripTop + (mainH - colH) * 0.5F);
    m_tagColumn->setSize(kTagWidth * scale, colH);
    m_tagColumn->layout(renderer);
  }

  // Position bottom filename label and counter
  const float labelY = stripTop + mainH + 14.0F * scale;
  if (m_titleLabel != nullptr) {
    const float titleW = mainW * 2.0F;
    m_titleLabel->setPosition(centerX - titleW * 0.5F, labelY);
    m_titleLabel->setSize(titleW, 24.0F * scale);
    m_titleLabel->layout(renderer);
  }
  if (m_counterLabel != nullptr) {
    const float cntW = 120.0F * scale;
    m_counterLabel->setPosition(width - kSideMargin * scale - cntW, labelY);
    m_counterLabel->setSize(cntW, 24.0F * scale);
    m_counterLabel->layout(renderer);
  }
}
