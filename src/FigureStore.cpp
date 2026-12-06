#include "FigureStore.h"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

namespace lamium {

std::vector<render::Figure> loadFigures(const std::filesystem::path &file) {
  std::vector<render::Figure> out;
  std::ifstream in(file);
  if (!in) return out;
  try {
    const auto j = nlohmann::json::parse(in);
    for (const auto &e : j.value("shapes", nlohmann::json::array())) {
      render::Figure f;
      f.name = e.value("name", std::string("形状"));
      f.kind = render::FigureKind(std::clamp(e.value("kind", 2), 0, render::kFigureKindCount - 1));
      f.x = e.value("x", 0);
      f.y = e.value("y", 0);
      f.z = e.value("z", 0);
      f.radius = e.value("radius", 4);
      f.height = e.value("height", 1);
      f.topRadius = e.value("topRadius", 0);
      f.heightRadius = e.value("heightRadius", 0);
      f.axis = std::clamp(e.value("axis", 0), 0, 2);
      f.width = e.value("width", 8);
      f.depth = e.value("depth", 8);
      f.spacing = std::max(1, e.value("spacing", 1));
      f.plane = std::clamp(e.value("plane", 0), 0, 2);
      f.style = std::clamp(e.value("style", 0), 0, 1);
      f.color = std::clamp(e.value("color", 0), 0, render::kFigureColorCount - 1);
      f.visible = e.value("visible", true);
      f.follow = e.value("follow", false);
      f.dimension = e.value("dimension", -1);
      out.push_back(std::move(f));
    }
  } catch (const std::exception &) {
    return {};
  }
  return out;
}

bool saveFigures(const std::filesystem::path &file, const std::vector<render::Figure> &figures) {
  nlohmann::json j;
  j["shapes"] = nlohmann::json::array();
  for (const auto &f : figures)
    j["shapes"].push_back({{"name", f.name},
                           {"kind", int(f.kind)},
                           {"x", f.x},
                           {"y", f.y},
                           {"z", f.z},
                           {"radius", f.radius},
                           {"height", f.height},
                           {"topRadius", f.topRadius},
                           {"heightRadius", f.heightRadius},
                           {"axis", f.axis},
                           {"width", f.width},
                           {"depth", f.depth},
                           {"spacing", f.spacing},
                           {"plane", f.plane},
                           {"style", f.style},
                           {"color", f.color},
                           {"visible", f.visible},
                           {"follow", f.follow},
                           {"dimension", f.dimension}});
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const auto tmp = file.string() + ".tmp";
  {
    std::ofstream out(tmp);
    if (!out) return false;
    out << j.dump(2);
    if (!out) return false;
  }
  std::filesystem::rename(tmp, file, ec);
  return !ec;
}

} // namespace lamium
