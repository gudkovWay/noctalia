#pragma once

#include "shell/panel/panel.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class Box;
class Button;
class ConfigService;
class Flex;
class Image;
class InputArea;
class Label;
class Renderer;
class WaylandConnection;

class WallpaperStripPanel : public Panel {
public:
  WallpaperStripPanel(
      WaylandConnection* wayland, ConfigService* config, std::function<void()> openDesktopEditor = {}
  );
  ~WallpaperStripPanel() override;

  void create() override;
  void onOpen(std::string_view context) override;
  void onClose() override;
  bool handleGlobalKey(std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool repeat) override;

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

private:
  static constexpr int kHalfSlots = 3;
  static constexpr int kSlotCount = kHalfSlots * 2 + 1;

  struct TagFolder {
    std::string name;
    std::filesystem::path dir;
    std::vector<std::string> files;
  };

  struct TileSlot {
    Flex* frame = nullptr;
    Image* image = nullptr;
    Box* appliedBadge = nullptr;
    Button* editButton = nullptr;
    InputArea* hitArea = nullptr;
    std::string loadedPath;
    int offset = 0;
  };

  void doLayout(Renderer& renderer, float width, float height) override;
  void doUpdate(Renderer& renderer) override;

  void scanFolders();
  void selectCurrentWallpaper();
  void step(int delta);
  void switchTag(int delta);
  void pickRandom();
  void applySelected(bool closeAfter);
  void rebuildTagList();
  void syncSlots(Renderer* renderer);
  void triggerWindowsFade(bool hide);
  std::vector<std::string> allMonitorConnectors() const;

  static std::string prettifyFilename(const std::string& path);
  static bool isImagePath(const std::filesystem::path& p);

  WaylandConnection* m_wayland = nullptr;
  ConfigService* m_config = nullptr;
  std::function<void()> m_openDesktopEditor;

  InputArea* m_dismissArea = nullptr;
  Flex* m_tagColumn = nullptr;
  Label* m_titleLabel = nullptr;
  Label* m_counterLabel = nullptr;
  TileSlot m_slots[kSlotCount];

  std::vector<TagFolder> m_tags;
  std::size_t m_tagIndex = 0;
  std::size_t m_selectedIndex = 0;
  std::string m_currentWallpaper;
  bool m_open = false;
  bool m_tagsDirty = true;
  bool m_keepWindowsHiddenOnClose = false;
};
