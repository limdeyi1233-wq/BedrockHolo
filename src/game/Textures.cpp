#include "game/Textures.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>
#include <pl/ModMenu.hpp>

#include "assets/Image.h"
#include "assets/Zip.h"

namespace lamium::game {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

constexpr int kIconSize = 64;
constexpr std::string_view kPacks = "assets/resource_packs/";

struct Library {
  bool loaded = false;
  std::vector<assets::ZipFile> zips;
  std::vector<std::pair<std::size_t, std::string>> packs; // (zip index, "assets/resource_packs/vanilla/"), search order
  json blocks = json::object();   // merged blocks.json
  json terrain = json::object();  // merged texture_data of terrain_texture.json
  std::unordered_map<std::string, std::string> icons; // block name -> image id ("" = none)
  std::string status = "材质：未加载";
};

std::mutex gMutex;
Library gLib;

/** APK files the process has open or mapped, and split APKs next to them. */
std::vector<fs::path> findApks() {
  std::set<std::string> paths;
  auto consider = [&](std::string p) {
    if (auto sp = p.find(" (deleted)"); sp != std::string::npos) p.resize(sp);
    if (p.find(".apk") != std::string::npos && p.rfind("/", 0) == 0) paths.insert(p);
  };
  if (FILE *f = std::fopen("/proc/self/maps", "re")) {
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
      char *slash = std::strchr(line, '/');
      if (!slash) continue;
      std::string p(slash);
      while (!p.empty() && (p.back() == '\n' || p.back() == '\r')) p.pop_back();
      consider(p);
    }
    std::fclose(f);
  }
  std::error_code ec;
  for (auto it = fs::directory_iterator("/proc/self/fd", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    char buf[1024];
    const ssize_t n = readlink(it->path().c_str(), buf, sizeof(buf) - 1);
    if (n > 0) consider(std::string(buf, std::size_t(n)));
  }
  std::vector<fs::path> out(paths.begin(), paths.end());
  for (const auto &p : std::vector<fs::path>(out)) {
    const auto splits = p.parent_path() / "splits";
    for (auto it = fs::directory_iterator(splits, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
      if (it->path().string().find(".apk") != std::string::npos &&
          std::find(out.begin(), out.end(), it->path()) == out.end())
        out.push_back(it->path());
  }
  return out;
}

void mergeInto(json &dst, const json &src) {
  if (!src.is_object()) return;
  for (auto it = src.begin(); it != src.end(); ++it) dst[it.key()] = it.value();
}

void load(Library &lib) {
  lib.loaded = true;
  for (const auto &apk : findApks()) {
    auto zip = assets::ZipFile::open(apk);
    if (!zip || zip->list(kPacks).empty()) continue;
    lib.zips.push_back(std::move(*zip));
  }
  // Packs: "vanilla" first, then the others (version overlays such as vanilla_1.21.0) in name order,
  // so later ones win when merging and are searched first for files.
  std::vector<std::pair<std::size_t, std::string>> packs;
  for (std::size_t z = 0; z < lib.zips.size(); z++) {
    std::set<std::string> names;
    for (const auto &e : lib.zips[z].list(kPacks)) {
      const auto rest = e.substr(kPacks.size());
      const auto slash = rest.find('/');
      if (slash != std::string::npos) names.insert(rest.substr(0, slash));
    }
    for (const auto &n : names)
      if (n.rfind("vanilla", 0) == 0) packs.emplace_back(z, std::string(kPacks) + n + "/");
  }
  std::sort(packs.begin(), packs.end(), [](const auto &a, const auto &b) {
    const bool av = a.second.ends_with("/vanilla/"), bv = b.second.ends_with("/vanilla/");
    return av != bv ? av : a.second < b.second;
  });
  for (const auto &[z, prefix] : packs) {
    if (auto data = lib.zips[z].read(prefix + "blocks.json")) {
      auto j = json::parse(data->begin(), data->end(), nullptr, false, true);
      mergeInto(lib.blocks, j);
    }
    if (auto data = lib.zips[z].read(prefix + "textures/terrain_texture.json")) {
      auto j = json::parse(data->begin(), data->end(), nullptr, false, true);
      if (j.is_object() && j.contains("texture_data")) mergeInto(lib.terrain, j["texture_data"]);
    }
  }
  lib.packs.assign(packs.rbegin(), packs.rend());
  char buf[200];
  std::snprintf(buf, sizeof(buf), "材质：%zu 个 APK，%zu 个资源包，%zu 个方块，%zu 个贴图", lib.zips.size(), lib.packs.size(),
                lib.blocks.size(), lib.terrain.size());
  lib.status = lib.zips.empty() ? "材质：没找到游戏的资源文件" : buf;
}

/** Texture key of a block's side (or the first face given). */
std::optional<std::string> textureKey(const Library &lib, const std::string &shortName) {
  const json *entry = nullptr;
  for (const auto &k : {shortName, "minecraft:" + shortName})
    if (auto it = lib.blocks.find(k); it != lib.blocks.end() && it->is_object()) entry = &*it;
  if (!entry) return std::nullopt;
  const json *tex = nullptr;
  if (auto it = entry->find("carried_textures"); it != entry->end()) tex = &*it;
  else if (auto it2 = entry->find("textures"); it2 != entry->end()) tex = &*it2;
  if (!tex) return std::nullopt;
  if (tex->is_string()) return tex->get<std::string>();
  if (tex->is_object()) {
    for (const char *face : {"side", "north", "south", "east", "west", "up"})
      if (auto it = tex->find(face); it != tex->end() && it->is_string()) return it->get<std::string>();
    for (auto it = tex->begin(); it != tex->end(); ++it)
      if (it->is_string()) return it->get<std::string>();
  }
  return std::nullopt;
}

/** File path (without extension) of a terrain texture key: first variant. */
std::optional<std::string> texturePath(const Library &lib, const std::string &key) {
  auto it = lib.terrain.find(key);
  if (it == lib.terrain.end() || !it->is_object()) return std::nullopt;
  auto t = it->find("textures");
  if (t == it->end()) return std::nullopt;
  const json *v = &*t;
  if (v->is_array()) {
    if (v->empty()) return std::nullopt;
    v = &(*v)[0];
  }
  if (v->is_string()) return v->get<std::string>();
  if (v->is_object()) {
    if (auto p = v->find("path"); p != v->end() && p->is_string()) return p->get<std::string>();
  }
  return std::nullopt;
}

std::optional<assets::Image> loadTexture(const Library &lib, const std::string &path) {
  for (const auto &[z, prefix] : lib.packs)
    for (const char *ext : {".png", ".tga"})
      if (auto data = lib.zips[z].read(prefix + path + ext))
        if (auto img = assets::decodeImage(*data)) return img;
  return std::nullopt;
}

std::string makeIcon(Library &lib, const std::string &blockName) {
  std::string shortName = blockName;
  if (auto c = shortName.find(':'); c != std::string::npos) shortName.erase(0, c + 1);
  std::optional<assets::Image> img;
  if (auto key = textureKey(lib, shortName))
    if (auto path = texturePath(lib, *key)) img = loadTexture(lib, *path);
  if (!img) img = loadTexture(lib, "textures/blocks/" + shortName); // newer blocks named after their texture
  if (!img) return {};
  auto icon = assets::iconFrom(*img, kIconSize);
  // Android bitmaps take premultiplied alpha.
  for (std::size_t i = 0; i + 3 < icon.rgba.size(); i += 4) {
    const unsigned a = icon.rgba[i + 3];
    for (int c = 0; c < 3; c++) icon.rgba[i + std::size_t(c)] = std::uint8_t(icon.rgba[i + std::size_t(c)] * a / 255);
  }
  const std::string id = "lamium.tex." + shortName;
  if (!pl::modmenu::registerImage(id, icon.rgba, icon.width, icon.height)) return {};
  return id;
}

} // namespace

std::string blockIcon(const std::string &blockName) {
  std::lock_guard lock(gMutex);
  if (!gLib.loaded) load(gLib);
  if (auto it = gLib.icons.find(blockName); it != gLib.icons.end()) return it->second;
  auto id = makeIcon(gLib, blockName);
  gLib.icons.emplace(blockName, id);
  return id;
}

std::string texturesStatus() {
  std::lock_guard lock(gMutex);
  return gLib.status;
}

} // namespace lamium::game
