// Mod settings and placements, kept in <mod>/config/projection.json.
#pragma once

#include <filesystem>
#include <string>

#include "schematic/Placement.h"

namespace lamium {

struct Settings {
  schematic::Placement placement; // single placement for now
  bool preview = true;            // rotating preview panel
  int maxBoxes = 300;             // overlay is limited to 4096 lines
  int radius = 16;
  float fovY = 70.0f;
  float lineWidth = 2.0f;
};

Settings loadSettings(const std::filesystem::path &file);
bool saveSettings(const std::filesystem::path &file, const Settings &s);

} // namespace lamium
