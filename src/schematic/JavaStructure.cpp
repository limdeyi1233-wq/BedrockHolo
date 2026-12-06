#include "schematic/JavaStructure.h"

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <fstream>
#include <unordered_map>

#include "assets/Image.h"
#include "nbt/Nbt.h"
#include "schematic/JavaBlocks.h"

namespace lamium::schematic {

using nbt::Compound;
using nbt::List;
using nbt::Tag;
using nbt::TagType;

namespace {

constexpr std::uint64_t kMaxUnpacked = 512ull << 20;

const Compound *compoundAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asCompound() : nullptr;
}

const List *listAt(const Compound &c, std::string_view name) {
  const Tag *t = c.find(name);
  return t ? t->asList() : nullptr;
}

std::int64_t intAt(const Compound &c, std::string_view name, std::int64_t fallback = 0) {
  const Tag *t = c.find(name);
  return t ? t->asInt(fallback) : fallback;
}

nbt::NamedRoot parseBig(std::span<const std::uint8_t> data, const char *what) {
  try {
    return nbt::parse(data, nbt::Endian::Big);
  } catch (const nbt::ParseError &e) {
    throw LoadError(std::string("不是有效的 ") + what + " 文件：" + e.what());
  }
}

void checkSize(const Size &s) {
  if (s.x <= 0 || s.y <= 0 || s.z <= 0) throw LoadError("结构是空的");
  if (s.volume() > McStructure::kMaxVolume) throw LoadError("结构太大（超过 6400 万格）");
}

/** Turns Java palette entries into Bedrock ones, and tracks the water layer and what did not convert. */
class Builder {
public:
  explicit Builder(McStructure &s) : mS(s) {}

  /** The Bedrock palette index for a Java state; kVoid for blocks with no Bedrock form. */
  std::int32_t add(const JavaBlock &java, bool *wet) {
    const auto c = javaToBedrock(java);
    if (!c) {
      if (std::find(mS.javaUnknown.begin(), mS.javaUnknown.end(), java.name) == mS.javaUnknown.end())
        mS.javaUnknown.push_back(java.name);
      *wet = false;
      return McStructure::kVoid;
    }
    if (!c->exact) mS.javaInexact++;
    *wet = c->waterlogged;
    mS.palette.push_back(c->block);
    return std::int32_t(mS.palette.size() - 1);
  }

  /** Index of still water in the palette, added on first use. */
  std::int32_t water() {
    if (mWater < 0) {
      BlockSpec w;
      w.name = "minecraft:water";
      w.states.emplace("liquid_depth", std::int32_t(0));
      mS.palette.push_back(std::move(w));
      mWater = std::int32_t(mS.palette.size() - 1);
    }
    return mWater;
  }

  void set(std::size_t cell, std::int32_t block, bool wet) {
    mS.blocks[cell] = block;
    if (!wet) return;
    if (mS.waterLayer.empty()) mS.waterLayer.assign(mS.blocks.size(), McStructure::kVoid);
    mS.waterLayer[cell] = water();
  }

private:
  McStructure &mS;
  std::int32_t mWater = -1;
};

JavaBlock javaFromCompound(const Compound &c) {
  JavaBlock b;
  if (const Tag *n = c.find("Name"); n && n->asString()) b.name = *n->asString();
  if (b.name.find(':') == std::string::npos) b.name = "minecraft:" + b.name;
  if (const Compound *props = compoundAt(c, "Properties"))
    for (const auto &[k, v] : props->entries)
      if (const auto *str = v->asString()) b.props.emplace(k, *str);
  return b;
}

std::vector<std::uint8_t> readFile(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw LoadError("打不开 " + path.string());
  in.seekg(0, std::ios::end);
  const auto len = in.tellg();
  if (len <= 0) throw LoadError("文件是空的");
  if (len > std::streamoff(512) * 1024 * 1024) throw LoadError("文件太大");
  in.seekg(0);
  std::vector<std::uint8_t> data(static_cast<std::size_t>(len));
  in.read(reinterpret_cast<char *>(data.data()), len);
  if (!in) throw LoadError("读取失败");
  return data;
}

} // namespace

bool isStructureFile(const std::filesystem::path &path) {
  auto ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  return ext == ".mcstructure" || ext == ".litematic" || ext == ".schem" || ext == ".schematic" || ext == ".nbt";
}

std::vector<std::uint8_t> gunzipIfNeeded(std::vector<std::uint8_t> data) {
  if (data.size() < 18 || data[0] != 0x1f || data[1] != 0x8b) return data;
  if (data[2] != 8) throw LoadError("不支持的压缩方式");
  const std::uint8_t flags = data[3];
  std::size_t pos = 10;
  if (flags & 4) { // FEXTRA
    if (pos + 2 > data.size()) throw LoadError("压缩文件已损坏");
    pos += 2 + (data[pos] | (std::size_t(data[pos + 1]) << 8));
  }
  for (int bit : {8, 16}) // FNAME, FCOMMENT: zero-terminated
    if (flags & bit) {
      while (pos < data.size() && data[pos]) pos++;
      pos++;
    }
  if (flags & 2) pos += 2; // FHCRC
  if (pos + 8 > data.size()) throw LoadError("压缩文件已损坏");
  const std::size_t n = data.size();
  const std::uint32_t isize = data[n - 4] | (std::uint32_t(data[n - 3]) << 8) | (std::uint32_t(data[n - 2]) << 16) |
                              (std::uint32_t(data[n - 1]) << 24);
  auto out = assets::inflateRaw(std::span(data).subspan(pos, n - 8 - pos), isize, kMaxUnpacked);
  if (!out || out->size() != isize) throw LoadError("解压失败（文件损坏或太大）");
  return std::move(*out);
}

McStructure parseLitematic(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".litematic");
  const Compound &top = *root.tag->asCompound();
  const Compound *regions = compoundAt(top, "Regions");
  if (!regions || regions->entries.empty()) throw LoadError("没有选区（Regions）");

  struct Region {
    const Compound *c;
    std::array<int, 3> min, size; // size is positive here
  };
  std::vector<Region> list;
  std::array<std::int64_t, 3> lo{INT_MAX, INT_MAX, INT_MAX}, hi{INT_MIN, INT_MIN, INT_MIN};
  for (const auto &[name, tag] : regions->entries) {
    const Compound *r = tag->asCompound();
    const Compound *pos = r ? compoundAt(*r, "Position") : nullptr;
    const Compound *size = r ? compoundAt(*r, "Size") : nullptr;
    if (!pos || !size) throw LoadError("选区 " + name + " 缺少位置或大小");
    Region g{r, {}, {}};
    const char *axes[] = {"x", "y", "z"};
    for (int a = 0; a < 3; a++) {
      const auto p = intAt(*pos, axes[a]), s = intAt(*size, axes[a]);
      if (s == 0 || s > 100000 || s < -100000) throw LoadError("选区 " + name + " 大小不对");
      g.min[a] = int(s < 0 ? p + s + 1 : p);
      g.size[a] = int(s < 0 ? -s : s);
      lo[a] = std::min<std::int64_t>(lo[a], g.min[a]);
      hi[a] = std::max<std::int64_t>(hi[a], std::int64_t(g.min[a]) + g.size[a]);
    }
    list.push_back(g);
  }

  McStructure s;
  s.javaFormat = "Litematica";
  s.size = {int(hi[0] - lo[0]), int(hi[1] - lo[1]), int(hi[2] - lo[2])};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s);

  for (const auto &g : list) {
    const List *palette = listAt(*g.c, "BlockStatePalette");
    const Tag *statesTag = g.c->find("BlockStates");
    const auto *states = statesTag ? std::get_if<std::vector<std::int64_t>>(&statesTag->value) : nullptr;
    if (!palette || !states || palette->items.empty()) throw LoadError("选区缺少方块数据");
    std::vector<std::int32_t> map(palette->items.size());
    std::vector<bool> wet(palette->items.size());
    for (std::size_t i = 0; i < palette->items.size(); i++) {
      const Compound *c = palette->items[i]->asCompound();
      if (!c) throw LoadError("方块列表已损坏");
      bool w = false;
      map[i] = b.add(javaFromCompound(*c), &w);
      wet[i] = w;
    }
    const int bits = std::max(2, int(std::bit_width(palette->items.size() - 1)));
    const std::uint64_t mask = (1ull << bits) - 1;
    const std::size_t volume = std::size_t(g.size[0]) * g.size[1] * g.size[2];
    if (states->size() * 64 < volume * std::size_t(bits)) throw LoadError("方块数据不完整");
    const auto *words = reinterpret_cast<const std::uint64_t *>(states->data());
    for (int y = 0; y < g.size[1]; y++)
      for (int z = 0; z < g.size[2]; z++)
        for (int x = 0; x < g.size[0]; x++) {
          const std::size_t i = (std::size_t(y) * g.size[2] + z) * g.size[0] + x;
          const std::size_t bit = i * std::size_t(bits), word = bit / 64, off = bit % 64;
          std::uint64_t v = words[word] >> off;
          if (off + bits > 64) v |= words[word + 1] << (64 - off);
          v &= mask;
          if (v >= map.size()) continue;
          const std::size_t cell = s.index(int(g.min[0] - lo[0] + x), int(g.min[1] - lo[1] + y), int(g.min[2] - lo[2] + z));
          b.set(cell, map[v], wet[v]);
        }
  }
  return s;
}

McStructure parseSpongeSchematic(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".schem");
  const Compound *top = root.tag->asCompound();
  if (const Compound *inner = compoundAt(*top, "Schematic")) top = inner; // version 3
  if (top->find("Blocks") && top->find("Materials"))
    throw LoadError("这是旧版数字 ID 的 .schematic（1.12 及以前），暂不支持：请用新版 WorldEdit 或 Litematica 另存为 .schem / .litematic");
  const Compound *blocks = compoundAt(*top, "Blocks"); // version 3 keeps the palette and data here
  const Compound &holder = blocks ? *blocks : *top;
  const Compound *palette = compoundAt(holder, "Palette");
  const Tag *dataTag = holder.find(blocks ? "Data" : "BlockData");
  const auto *bytes = dataTag ? std::get_if<std::vector<std::int8_t>>(&dataTag->value) : nullptr;
  if (!palette || !bytes) throw LoadError("不是有效的 .schem 文件：缺少方块列表");

  McStructure s;
  s.javaFormat = "WorldEdit";
  s.size = {int(std::uint16_t(intAt(*top, "Width"))), int(std::uint16_t(intAt(*top, "Height"))),
            int(std::uint16_t(intAt(*top, "Length")))};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s);

  std::unordered_map<std::int64_t, std::pair<std::int32_t, bool>> map;
  for (const auto &[state, idTag] : palette->entries) {
    bool w = false;
    const auto idx = b.add(parseJavaState(state), &w);
    map[idTag->asInt(-1)] = {idx, w};
  }
  std::size_t pos = 0;
  const std::size_t width = std::size_t(s.size.x), length = std::size_t(s.size.z);
  for (std::size_t i = 0; i < std::size_t(s.size.volume()); i++) {
    std::uint32_t id = 0;
    for (int shift = 0;; shift += 7) { // unsigned varint
      if (pos >= bytes->size() || shift > 28) throw LoadError("方块数据不完整");
      const auto byte = std::uint8_t((*bytes)[pos++]);
      id |= std::uint32_t(byte & 0x7f) << shift;
      if (!(byte & 0x80)) break;
    }
    const auto it = map.find(id);
    if (it == map.end()) continue;
    const int x = int(i % width), z = int((i / width) % length), y = int(i / (width * length));
    b.set(s.index(x, y, z), it->second.first, it->second.second);
  }
  return s;
}

McStructure parseJavaNbtStructure(std::span<const std::uint8_t> data) {
  const auto root = parseBig(data, ".nbt");
  const Compound &top = *root.tag->asCompound();
  const List *size = listAt(top, "size");
  if (!size || size->elementType != TagType::Int || size->ints.size() != 3) throw LoadError("不是有效的 .nbt 结构文件：缺少 size");
  const List *palette = listAt(top, "palette");
  if (!palette)
    if (const List *palettes = listAt(top, "palettes"); palettes && !palettes->items.empty())
      palette = palettes->items[0]->asList(); // random variants (shipwrecks): take the first
  const List *blocks = listAt(top, "blocks");
  if (!palette || !blocks) throw LoadError("不是有效的 .nbt 结构文件：缺少方块列表");

  McStructure s;
  s.javaFormat = "Java 结构方块";
  s.size = {size->ints[0], size->ints[1], size->ints[2]};
  checkSize(s.size);
  s.blocks.assign(std::size_t(s.size.volume()), McStructure::kVoid);
  Builder b(s);

  std::vector<std::int32_t> map(palette->items.size());
  std::vector<bool> wet(palette->items.size());
  for (std::size_t i = 0; i < palette->items.size(); i++) {
    const Compound *c = palette->items[i]->asCompound();
    if (!c) throw LoadError("方块列表已损坏");
    bool w = false;
    map[i] = b.add(javaFromCompound(*c), &w);
    wet[i] = w;
  }
  for (const auto &item : blocks->items) {
    const Compound *c = item->asCompound();
    const List *pos = c ? listAt(*c, "pos") : nullptr;
    if (!pos || pos->elementType != TagType::Int || pos->ints.size() != 3) continue;
    const auto state = intAt(*c, "state", -1);
    const int x = pos->ints[0], y = pos->ints[1], z = pos->ints[2];
    if (state < 0 || std::size_t(state) >= map.size() || x < 0 || y < 0 || z < 0 || x >= s.size.x || y >= s.size.y ||
        z >= s.size.z)
      continue;
    b.set(s.index(x, y, z), map[std::size_t(state)], wet[std::size_t(state)]);
  }
  return s;
}

McStructure loadStructure(const std::filesystem::path &path) {
  auto ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  if (ext == ".mcstructure") return loadMcStructure(path);
  const auto data = gunzipIfNeeded(readFile(path));
  if (ext == ".litematic") return parseLitematic(data);
  if (ext == ".schem" || ext == ".schematic") return parseSpongeSchematic(data);
  if (ext == ".nbt") return parseJavaNbtStructure(data);
  throw LoadError("不认识的文件类型 " + ext);
}

} // namespace lamium::schematic
