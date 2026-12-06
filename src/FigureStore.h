// The player's shapes, per world, saved under the home folder like the waypoints.
#pragma once

#include <filesystem>
#include <vector>

#include "render/Figures.h"

namespace lamium {

std::vector<render::Figure> loadFigures(const std::filesystem::path &file);
bool saveFigures(const std::filesystem::path &file, const std::vector<render::Figure> &figures);

} // namespace lamium
