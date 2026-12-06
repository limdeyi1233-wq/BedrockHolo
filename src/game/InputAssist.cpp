#include "game/InputAssist.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "game/BlockReader.h"
#include "game/CameraProbe.h"
#include "game/GameModule.h"
#include "game/Memory.h"

namespace lamium::game::input {

namespace {

using Clock = std::chrono::steady_clock;

// InputHandler::tick(this, ClientInstance&, client, context, bool): its first 22 instructions in 1.26.
constexpr std::uint32_t kTickCode[] = {
    0x6DB923E9, 0xA9017BFD, 0xA9026FFC, 0xA90367FA, 0xA9045FF8, 0xA90557F6, 0xA9064FF4, 0x910043FD,
    0xD10703FF, 0xB90097E4, 0xAA0203F6, 0xD10283B8, 0xF90053E3, 0x2A1F03F4, 0xF90047E1, 0xD53BD048,
    0xF9003BE8, 0xF9401508, 0xF81D83A8, 0xF9413C13, 0xF9414015, 0xF90057E0};

// InputHandler: std::multimap<std::uint32_t, ButtonHandler> of the "down" handlers at +0x18 and of the "up" ones at
// +0x30, keyed by the FNV-1a hash of the button name. A libc++ tree: begin node, then the end node (its left child
// is the root), then the size. Node: left, right, parent, colour, key at +0x20, ButtonHandler at +0x30:
// { bool suspendable; std::function<void(FocusImpact, IClientInstance&)> at +0x40, its target pointer at +0x60 }.
constexpr std::size_t kDownMap = 0x18, kUpMap = 0x30;
constexpr std::size_t kNodeKey = 0x20, kNodeFunc = 0x60;
constexpr std::size_t kFuncCallSlot = 6; // std::__function::__base: operator() after the two destructors and the
                                         // __clone / destroy pairs

using TickFn = void (*)(void *self, void *clientInstance, void *client, void *context, std::uint32_t multi);
using CallFn = void (*)(void *func, std::uint8_t *focus, void *client);

constexpr std::uint32_t fnv1a(const char *s) {
  std::uint32_t h = 0x811C9DC5u;
  for (; *s; s++) h = (h ^ std::uint8_t(*s)) * 0x01000193u;
  return h;
}
constexpr std::uint32_t kSprint = fnv1a("button.sprint"), kSneak = fnv1a("button.sneak"),
                        kAttack = fnv1a("button.destroy_or_attack");

std::mutex gMutex; // gStatus, gInstallDone
bool gInstallDone = false;
int gInstallTries = 0;
std::string gStatus = "自动按键：等待游戏加载";
void *gOriginal = nullptr;
std::uintptr_t gCodeLo = 0, gCodeHi = 0;

std::atomic_bool gWantSprint{false}, gWantSneak{false}, gWantAttack{false};
std::atomic_int gAttackTicks{10};

// Game thread only.
struct State {
  void *self = nullptr;          // the InputHandler we press on
  Clock::time_point selfSeen{};  // its last tick
  bool checked = false;          // its handler maps look right
  bool usable = false;
  int counts[3]{};               // handlers found: sprint, sneak, attack
  bool sprintDown = false, sneakDown = false, attackDown = false;
  Clock::time_point sprintAt{}, nextAttack{};
  std::uint64_t lastCamFrame = 0;
  Clock::time_point camChanged{};
  std::uint64_t clicks = 0;
} gState;

bool readable(std::uintptr_t p) { return p >= 0x10000 && (p & 7) == 0; }

/** The handlers registered for `key` in the map at self + mapOff, in order. */
std::vector<std::uintptr_t> handlers(void *self, std::size_t mapOff, std::uint32_t key) {
  std::vector<std::uintptr_t> out;
  const auto end = reinterpret_cast<std::uintptr_t>(self) + mapOff + 8;
  auto node = *reinterpret_cast<const std::uintptr_t *>(end);
  std::uintptr_t found = end;
  for (int depth = 0; node && depth < 64; depth++) { // lower bound
    if (!readable(node)) return out;
    if (*reinterpret_cast<const std::uint32_t *>(node + kNodeKey) < key) {
      node = *reinterpret_cast<const std::uintptr_t *>(node + 8);
    } else {
      found = node;
      node = *reinterpret_cast<const std::uintptr_t *>(node);
    }
  }
  for (int n = 0; found != end && n < 16; n++) {
    if (*reinterpret_cast<const std::uint32_t *>(found + kNodeKey) != key) break;
    out.push_back(found);
    // In-order successor.
    if (auto right = *reinterpret_cast<const std::uintptr_t *>(found + 8)) {
      while (auto left = *reinterpret_cast<const std::uintptr_t *>(right)) right = left;
      found = right;
    } else {
      auto child = found;
      found = *reinterpret_cast<const std::uintptr_t *>(child + 0x10);
      while (found != end && *reinterpret_cast<const std::uintptr_t *>(found) != child) {
        child = found;
        found = *reinterpret_cast<const std::uintptr_t *>(child + 0x10);
      }
    }
  }
  return out;
}

/** Calls the game's handlers for the button, as a press (down) or a release. */
void press(void *self, void *client, std::uint32_t key, bool down, std::uint8_t focus) {
  for (const auto node : handlers(self, down ? kDownMap : kUpMap, key)) {
    const auto func = *reinterpret_cast<const std::uintptr_t *>(node + kNodeFunc);
    if (!func || !readable(func)) continue;
    const auto vtable = *reinterpret_cast<const std::uintptr_t *>(func);
    if (!readable(vtable)) continue;
    const auto call = *reinterpret_cast<const std::uintptr_t *>(vtable + 8 * kFuncCallSlot);
    if (call < gCodeLo || call >= gCodeHi) continue;
    std::uint8_t f = focus;
    reinterpret_cast<CallFn>(call)(reinterpret_cast<void *>(func), &f, client);
  }
}

/** Once per InputHandler: its maps hold the buttons we press (the layout is as expected). */
void check(void *self) {
  gState.checked = true;
  ReadableMap map;
  map.load();
  const auto base = reinterpret_cast<std::uintptr_t>(self);
  if (!map.readable(untag(base), 0x48)) return;
  const auto downSize = *reinterpret_cast<const std::uint64_t *>(base + kDownMap + 0x10);
  const auto upSize = *reinterpret_cast<const std::uint64_t *>(base + kUpMap + 0x10);
  if (downSize < 10 || downSize > 5000 || upSize > 5000) return;
  const std::uint32_t keys[3] = {kSprint, kSneak, kAttack};
  for (int i = 0; i < 3; i++) {
    for (const auto node : handlers(self, kDownMap, keys[i])) {
      if (!map.readable(untag(node), kNodeFunc + 8)) return;
      const auto func = *reinterpret_cast<const std::uintptr_t *>(node + kNodeFunc);
      if (func && !map.readable(untag(func), 8)) return;
      gState.counts[i]++;
    }
  }
  gState.usable = gState.counts[0] + gState.counts[1] + gState.counts[2] > 0;
}

void afterTick(void *self, void *client) {
  auto &st = gState;
  const auto now = Clock::now();
  if (self != st.self) {
    if (st.self && now - st.selfSeen < std::chrono::seconds(1)) return; // another one: keep the first
    st = State{};
    st.self = self;
  }
  st.selfSeen = now;
  if (!st.checked) {
    check(self);
    std::lock_guard lock(gMutex);
    char buf[160];
    std::snprintf(buf, sizeof(buf), st.usable ? "自动按键：可用（疾跑 %d 潜行 %d 攻击 %d）" : "自动按键：按钮表不对（%d %d %d），不可用",
                  st.counts[0], st.counts[1], st.counts[2]);
    gStatus = buf;
  }
  if (!st.usable) return;

  // Only while the world is drawn: menus and loading screens pause everything.
  const auto cam = latestCamera();
  if (cam.frame != st.lastCamFrame) {
    st.lastCamFrame = cam.frame;
    st.camChanged = now;
  }
  const bool live = cam.valid && now - st.camChanged < std::chrono::milliseconds(300);

  const bool sprint = live && gWantSprint.load();
  if (sprint && (!st.sprintDown || now - st.sprintAt > std::chrono::seconds(1))) {
    press(self, client, kSprint, true, 0); // again now and then: the game lets go of every button at times
    st.sprintDown = true;
    st.sprintAt = now;
  } else if (!sprint && st.sprintDown) {
    press(self, client, kSprint, false, 0);
    st.sprintDown = false;
  }

  const bool sneak = live && gWantSneak.load() && edgeState() == 1;
  if (sneak != st.sneakDown) {
    press(self, client, kSneak, sneak, 0);
    st.sneakDown = sneak;
  }

  if (st.attackDown) { // a click is a press and, the next frame, a release
    press(self, client, kAttack, false, 2);
    st.attackDown = false;
  } else if (live && gWantAttack.load() && now >= st.nextAttack) {
    press(self, client, kAttack, true, 2);
    st.attackDown = true;
    st.clicks++;
    st.nextAttack = now + std::chrono::milliseconds(50 * std::clamp(gAttackTicks.load(), 1, 1200));
  }
}

void tickDetour(void *self, void *clientInstance, void *client, void *context, std::uint32_t multi) {
  reinterpret_cast<TickFn>(gOriginal)(self, clientInstance, client, context, multi);
  if (self && client) afterTick(self, client);
}

} // namespace

bool install(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstallDone) {
    status = gStatus;
    return true;
  }
  const auto giveUp = [&](const char *why) {
    gInstallDone = true;
    gStatus = std::string("自动按键：") + why;
    status = gStatus;
    return true;
  };
  auto mod = GameModule::find();
  if (!mod) {
    if (++gInstallTries > 30) return giveUp("没找到游戏库");
    status = gStatus;
    return false;
  }
  std::vector<std::uintptr_t> hits;
  for (const auto &seg : mod->segments()) {
    if (!seg.exec || seg.size < sizeof(kTickCode)) continue;
    gCodeLo = gCodeLo ? std::min(gCodeLo, seg.start) : seg.start;
    gCodeHi = std::max(gCodeHi, seg.start + seg.size);
    const auto *w = reinterpret_cast<const std::uint32_t *>(seg.start);
    const std::size_t n = seg.size / 4 - std::size(kTickCode);
    for (std::size_t i = 0; i < n && hits.size() < 2; i++)
      if (w[i] == kTickCode[0] && std::memcmp(w + i, kTickCode, sizeof(kTickCode)) == 0)
        hits.push_back(seg.start + i * 4);
  }
  if (hits.size() != 1) return giveUp(hits.empty() ? "这个游戏版本里没找到输入处理函数" : "输入处理函数不唯一");
  if (pl::memory::hook(reinterpret_cast<void *>(hits[0]), reinterpret_cast<void *>(&tickDetour), &gOriginal) != 0)
    return giveUp("挂钩失败");
  gInstallDone = true;
  gStatus = "自动按键：已挂钩，等待输入";
  status = gStatus;
  return true;
}

void setSprint(bool on) { gWantSprint = on; }
void setEdgeGuard(bool on) { gWantSneak = on; }
void setAttack(bool on, int intervalTicks) {
  gWantAttack = on;
  gAttackTicks = intervalTicks;
}

std::string status() {
  std::lock_guard lock(gMutex);
  return gStatus;
}

} // namespace lamium::game::input
