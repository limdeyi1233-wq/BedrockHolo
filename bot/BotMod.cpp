// BotMod.cpp —— TechKi 假人：用游戏自带的 SimulatedPlayer（GameTest 用的模拟玩家）当假人。
//
// 只在单人 / 自己开的局域网世界里能用（服务器在自己手机上，才挂得到服务器那边的函数）。
// 地址全部只对 1.26.20（build-id 见 kBuildNote）成立，版本对不上一个 hook 都不装。
//
// 用到的接口（libminecraftpe.so 1.26.20 文件 VA）：
//   * ServerNetworkHandler::handle(NetworkIdentifier const&, CommandRequestPacket const&)  0xcbda854
//       NetEventCallback 第 118 个虚函数；SNH 里 NetEventCallback 子对象在 +0x10，
//       vtable 0x13b2de58 槽 118 是 sub x0,#0x10 的跳板 → 0xcbda854（this = SNH）。
//       包 +0x30 = 命令字符串，+0x10 = 子客户端号；SNH+0x248 = MinecraftCommands。
//   * ServerNetworkHandler::_getServerPlayer(NetworkIdentifier const&, SubClientId)  0xcbfb8e0（SNH vtable +0x370）
//   * ServerNetworkHandler::onTick()  0xcbec170（NetEventCallback 槽 5），服务器线程每刻一次 → 连续动作在这里做
//   * SimulatedPlayer::create(name, feetPos, dim, NotNullNonOwnerPtr<SNH> const&, xuid, optional<ActorUniqueID>)
//       0xf428c84；GameTest 的 spawnSimulatedPlayer（0xccdf2f8）就是这样调的：
//       Level vtable +0xa50（sret）拿 {ctrl, sharedCtrl, ptr}，ptr-0x10 = SNH，xuid 传空串
//   * SimulatedPlayer vtable 地址点 0x13c78548；槽 8 = 析构（0xf477070，槽 9 先调它再 delete）
//   * SimulatedPlayer::simulate*：见下面 kSim*
//   * Player::setSelectedSlot(int) 0x102039d4（simulateSetItem 0xf42b5a8 里调的）
//   * Actor+0x1f0 → Level*；*(Actor+0x228) → 位置（玩家是眼睛高度）；*(Actor+0x238) → (pitch, yaw)
//   * Actor::getDimensionId 0xfd8344c；Actor 虚函数槽 22 = teleportTo（SimulatedPlayer 改写成先停导航）
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Patch.hpp>
#include <pl/memory/Vtable.hpp>

#include "bot/BotCommand.h"

namespace {

constexpr const char *kVersion = "1.0.0";
constexpr std::string_view kLib = "libminecraftpe.so";
constexpr const char *kModuleId = "techki.bot";

// ---- 版本保护（和灵魂出窍同一套）----
constexpr std::uintptr_t kBuildNoteVa = 0x14320098;
constexpr std::uint8_t kBuildNote[36] = {
    0x04, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 'G',  'N',  'U',  0x00, 0xe9, 0x6d,
    0xdd, 0x68, 0x54, 0x18, 0x14, 0x92, 0x3c, 0x35, 0x46, 0x0f, 0x8b, 0x99, 0xf2, 0x7a, 0x66, 0xc5, 0x12, 0x32};
struct VersionAnchor {
    std::string_view rtti;
    std::size_t slot;
    std::uintptr_t va;
};
constexpr VersionAnchor kVersionAnchors[] = {
    {"31ClientInputUpdateSystemInternal", 6, 0x9c50cd4},
    {"20LoopbackPacketSender", 3, 0xcc89f38},
    {"14ClientInstance", 24, 0x9b7b418},
};

// ---- 地址 ----
constexpr std::uintptr_t kHandleCommandVa = 0xcbda854;
constexpr std::uintptr_t kGetServerPlayerVa = 0xcbfb8e0;
constexpr std::uintptr_t kOnTickVa = 0xcbec170;
constexpr std::uintptr_t kCreateVa = 0xf428c84;
constexpr std::uintptr_t kSimDtorVa = 0xf477070;
constexpr std::uintptr_t kSimVtableVa = 0x13c78548;  // 地址点
constexpr std::uintptr_t kSetSelectedSlotVa = 0x102039d4;
constexpr std::uintptr_t kGetDimensionIdVa = 0xfd8344c;

constexpr std::uintptr_t kSimJump = 0xf429c00;
constexpr std::uintptr_t kSimLocalMove = 0xf42a284;
constexpr std::uintptr_t kSimStopMoving = 0xf429a84;
constexpr std::uintptr_t kSimAttack = 0xf42ac24;
constexpr std::uintptr_t kSimUseItemInSlot = 0xf42b1e8;
constexpr std::uintptr_t kSimInteract = 0xf42b77c;
constexpr std::uintptr_t kSimStopDestroying = 0xf429918;
constexpr std::uintptr_t kSimStopInteracting = 0xf42bc38;
constexpr std::uintptr_t kSimStopUsingItem = 0xf42b464;
constexpr std::uintptr_t kSimDropSelected = 0xf42b630;
constexpr std::uintptr_t kSimDisconnect = 0xf42c1a0;
constexpr std::uintptr_t kSimRespawn = 0xf42c344;
constexpr std::uintptr_t kSimLookAt = 0xf42bc44;

constexpr std::size_t kSnhLevel = 0x98;
constexpr std::size_t kLevelGetSnhSlot = 0xa50;
constexpr std::size_t kPacketSubClient = 0x10;
constexpr std::size_t kPacketCommand = 0x30;
constexpr std::size_t kActorPos = 0x228;
constexpr std::size_t kActorRot = 0x238;
constexpr std::size_t kTeleportSlot = 22;
constexpr float kEyeHeight = 1.62f;

std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

const char *checkGameVersion() {
    std::uintptr_t base = 0;
    for (const auto &a : kVersionAnchors) {
        const std::uintptr_t fn = pl::memory::resolveVtableFunction(a.rtti, a.slot, kLib);
        if (!fn) return "找不到游戏接口";
        const std::uintptr_t b = fn - a.va;
        if (base && b != base) return "游戏布局不一样";
        base = b;
    }
    const auto note = pl::memory::readBytes(base + kBuildNoteVa, sizeof(kBuildNote));
    if (note.size() != sizeof(kBuildNote) || std::memcmp(note.data(), kBuildNote, sizeof(kBuildNote)) != 0)
        return "游戏版本对不上";
    gBase = base;
    return nullptr;
}

// ---- 屏幕提示（服务器线程写，绘制线程读）----
std::mutex gNoteMutex;
std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> gNotes;

void notice(const std::string &s) {
    std::lock_guard lock(gNoteMutex);
    std::size_t i = 0;
    while (i <= s.size()) {  // 多行拆开
        const std::size_t j = s.find('\n', i);
        const std::size_t end = j == std::string::npos ? s.size() : j;
        gNotes.emplace_back(s.substr(i, end - i), std::chrono::steady_clock::now() + std::chrono::seconds(8));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    while (gNotes.size() > 10) gNotes.pop_front();
}

// ---- 游戏里的小结构 ----
struct Vec3 {
    float x, y, z;
};

Vec3 actorPos(void *actor) {
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + kActorPos);
    return {p[0], p[1], p[2]};
}
// (pitch, yaw)，角度
std::pair<float, float> actorRot(void *actor) {
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + kActorRot);
    return {p[0], p[1]};
}
Vec3 viewDir(float pitchDeg, float yawDeg) {
    const float pr = pitchDeg * 3.14159265f / 180.f, yr = yawDeg * 3.14159265f / 180.f;
    return {-std::sin(yr) * std::cos(pr), -std::sin(pr), std::cos(yr) * std::cos(pr)};
}

// ---- 假人列表：只在服务器线程碰（加锁是为了析构可能从别的地方来）----
struct Bot {
    std::string name;
    void *player = nullptr;  // SimulatedPlayer*；析构后清空
    int attackEvery = 0;     // 0 = 不连续
    int useEvery = 0;
    int jumpEvery = 0;
    int slot = 0;
};
std::recursive_mutex gBotMutex;
std::vector<Bot> gBots;
std::uint64_t gTick = 0;
int gNextAuto = 1;

void pruneDead() {
    std::erase_if(gBots, [](const Bot &b) { return b.player == nullptr; });
}

Bot *findBot(std::string_view name) {
    for (auto &b : gBots)
        if (b.player && b.name == name) return &b;
    return nullptr;
}

// ---- hook ----
using HandleFn = void (*)(void *snh, void *netId, void *packet);
HandleFn gOrigHandle = nullptr;
using TickFn = void (*)(void *snh);
TickFn gOrigTick = nullptr;
using DtorFn = void *(*)(void *self);
DtorFn gOrigDtor = nullptr;
std::atomic<bool> gEnabled{true};

void *simDtorDetour(void *self) {
    {
        std::lock_guard lock(gBotMutex);
        for (auto &b : gBots) {
            if (b.player == self) {
                b.player = nullptr;
                notice("假人 " + b.name + " 离开了");
            }
        }
    }
    return gOrigDtor ? gOrigDtor(self) : self;
}

bool readStdString(const char *base, std::string &out) {
    const auto b0 = static_cast<std::uint8_t>(base[0]);
    if ((b0 & 1) == 0) {
        const std::size_t n = b0 >> 1;
        if (n == 0 || n > 22) return false;
        out.assign(base + 1, n);
        return out.find('\0') == std::string::npos;
    }
    const auto cap = *reinterpret_cast<const std::uint64_t *>(base) & ~1ull;
    const auto size = *reinterpret_cast<const std::uint64_t *>(base + 8);
    const auto *ptr = *reinterpret_cast<const char *const *>(base + 16);
    if (!ptr || size == 0 || size > 512 || cap < size || cap > 8192) return false;
    out.assign(ptr, size);
    return out.find('\0') == std::string::npos;
}

// 游戏要的 NotNullNonOwnerPtr<ServerNetworkHandler>（3 个指针，create 自己会复制）
struct NonOwner {
    void *ctrl;
    void *shared;
    void *ptr;
};

void *spawnBot(void *snh, void *host, const std::string &name) {
    void *level = *reinterpret_cast<void **>(static_cast<char *>(snh) + kSnhLevel);
    if (!level) return nullptr;
    // Level::getServerNetworkHandler：返回 24 字节的结构，按 AAPCS64 走 x8（和游戏自己的调用一样）
    auto **vt = *reinterpret_cast<void ***>(level);
    using GetSnhFn = NonOwner (*)(void *);
    const NonOwner got = reinterpret_cast<GetSnhFn>(vt[kLevelGetSnhSlot / 8])(level);
    // 拿到的引用不还：一次生成漏一个计数，无所谓（GameTest 那边是复制一份再放掉）
    if (!got.ctrl || (*static_cast<std::uint8_t *>(got.ctrl) & 1) == 0 || !got.ptr) return nullptr;
    NonOwner arg{got.ctrl, got.shared, static_cast<char *>(got.ptr) - 0x10};
    if (arg.ptr != snh) return nullptr;  // 不是同一个服务器：不冒险
    if (arg.shared) __atomic_fetch_add(reinterpret_cast<long *>(static_cast<char *>(arg.shared) + 8), 1, __ATOMIC_RELAXED);

    const Vec3 eye = actorPos(host);
    const Vec3 feet{eye.x, eye.y - kEyeHeight, eye.z};
    const int dim = call<int>(kGetDimensionIdVa, host);
    const std::string xuid;
    using CreateFn = void *(*)(const std::string &, const Vec3 &, int, const NonOwner *, const std::string &,
                               std::uint64_t, std::uint64_t);
    return reinterpret_cast<CreateFn>(at(kCreateVa))(name, feet, dim, &arg, xuid, 0, 0);
}

void lookAt(void *bot, const Vec3 &p) { call<void>(kSimLookAt, bot, &p, static_cast<std::uint8_t>(0)); }

void lookLikeHost(void *bot, void *host) {
    const auto [pitch, yaw] = actorRot(host);
    const Vec3 d = viewDir(pitch, yaw);
    const Vec3 e = actorPos(bot);
    lookAt(bot, {e.x + d.x * 8.f, e.y + d.y * 8.f, e.z + d.z * 8.f});
}

void doUse(Bot &b) {
    if (!b.player) return;
    if (call<bool>(kSimInteract, b.player)) return;
    if (b.player) call<bool>(kSimUseItemInSlot, b.player, b.slot);
}

void stopAll(Bot &b) {
    b.attackEvery = b.useEvery = b.jumpEvery = 0;
    if (!b.player) return;
    call<void>(kSimStopMoving, b.player);
    call<void>(kSimStopUsingItem, b.player);
    call<void>(kSimStopInteracting, b.player);
    call<void>(kSimStopDestroying, b.player);
}

std::string repeatText(int every) {
    if (every <= 0) return "一次";
    if (every == 1) return "连续";
    return "每 " + std::to_string(every) + " 刻";
}

// 在一个假人身上做一条指令（Spawn/List/Help 不走这里）
void apply(Bot &b, const lamium::bot::Command &c, void *host) {
    using lamium::bot::Verb;
    void *p = b.player;
    if (!p) return;
    switch (c.verb) {
    case Verb::Kill:
        stopAll(b);
        if (b.player) {
            void *dying = b.player;
            b.player = nullptr;  // 先从列表里拿掉（析构可能马上来，也可能晚一点）
            call<void>(kSimDisconnect, dying);
        }
        notice("假人 " + b.name + " 已删除");
        break;
    case Verb::Tp: {
        if (!host) break;
        const Vec3 eye = actorPos(host);
        auto **vt = *reinterpret_cast<void ***>(p);
        using TpFn = void (*)(void *, const Vec3 *, bool, int, int, bool);
        reinterpret_cast<TpFn>(vt[kTeleportSlot])(p, &eye, true, 0, 1, false);
        notice("假人 " + b.name + " 传送到你这");
        break;
    }
    case Verb::Look:
        if (host) lookLikeHost(p, host);
        break;
    case Verb::LookMe:
        if (host) lookAt(p, actorPos(host));
        break;
    case Verb::Attack:
        b.attackEvery = c.interval;
        if (c.interval == 0) call<bool>(kSimAttack, p);
        notice("假人 " + b.name + "：攻击 " + repeatText(c.interval));
        break;
    case Verb::Use:
        b.useEvery = c.interval;
        if (c.interval == 0) doUse(b);
        notice("假人 " + b.name + "：使用 " + repeatText(c.interval));
        break;
    case Verb::Jump:
        b.jumpEvery = c.interval;
        if (c.interval == 0) call<bool>(kSimJump, p);
        break;
    case Verb::Stop:
        stopAll(b);
        notice("假人 " + b.name + " 停下了");
        break;
    case Verb::Move: {
        const Vec3 dir{c.moveX, 0.f, c.moveZ};
        call<void>(kSimLocalMove, p, &dir, 1.0f);
        break;
    }
    case Verb::Slot:
        b.slot = c.slot;
        call<void *>(kSetSelectedSlotVa, p, c.slot);
        notice("假人 " + b.name + " 拿第 " + std::to_string(c.slot + 1) + " 格");
        break;
    case Verb::Drop:
        call<bool>(kSimDropSelected, p);
        break;
    case Verb::DropAll:
        for (int i = 0; i < 9 && b.player; ++i) {
            call<void *>(kSetSelectedSlotVa, b.player, i);
            if (b.player) call<bool>(kSimDropSelected, b.player);
        }
        if (b.player) call<void *>(kSetSelectedSlotVa, b.player, b.slot);
        notice("假人 " + b.name + " 把快捷栏丢光了");
        break;
    case Verb::Respawn:
        call<bool>(kSimRespawn, p);
        break;
    default:
        break;
    }
}

void runCommand(void *snh, void *host, const lamium::bot::Command &c) {
    using lamium::bot::Verb;
    std::lock_guard lock(gBotMutex);
    pruneDead();
    switch (c.verb) {
    case Verb::Help:
        notice(std::string("TechKi 假人 ") + kVersion + "\n" + lamium::bot::helpText());
        return;
    case Verb::Bad:
        notice("假人：" + c.error);
        return;
    case Verb::List: {
        if (gBots.empty()) {
            notice("假人：一个都没有（/bot spawn 名字）");
            return;
        }
        std::string s = "假人（" + std::to_string(gBots.size()) + "）：";
        for (const auto &b : gBots) s += b.name + "  ";
        notice(s);
        return;
    }
    case Verb::Spawn: {
        if (!host) {
            notice("假人：找不到你自己");
            return;
        }
        std::string name = c.name;
        if (name.empty()) {
            do name = "Bot" + std::to_string(gNextAuto++);
            while (findBot(name));
        } else if (findBot(name)) {
            notice("假人：已经有叫 " + name + " 的了");
            return;
        }
        void *bot = spawnBot(snh, host, name);
        if (!bot || *reinterpret_cast<std::uintptr_t *>(bot) != at(kSimVtableVa)) {
            notice("假人：生成失败（只能在单人或自己开的世界里用）");
            return;
        }
        gBots.push_back({name, bot});
        lookLikeHost(bot, host);
        notice("假人 " + name + " 来了");
        return;
    }
    default:
        break;
    }
    if (c.target == "all") {
        if (gBots.empty()) notice("假人：一个都没有");
        for (std::size_t i = 0; i < gBots.size(); ++i) apply(gBots[i], c, host);
        return;
    }
    Bot *b = findBot(c.target);
    if (!b) {
        notice("假人：没有叫 " + c.target + " 的（/bot list 看看）");
        return;
    }
    apply(*b, c, host);
}

void handleDetour(void *snh, void *netId, void *packet) {
    if (gEnabled.load(std::memory_order_relaxed) && snh && packet) {
        std::string text;
        if (readStdString(static_cast<const char *>(packet) + kPacketCommand, text)) {
            const auto c = lamium::bot::parse(text);
            if (c.verb != lamium::bot::Verb::None) {
                using GetPlayerFn = void *(*)(void *, void *, std::uint8_t);
                const auto sub = *(static_cast<const std::uint8_t *>(packet) + kPacketSubClient);
                void *host = reinterpret_cast<GetPlayerFn>(at(kGetServerPlayerVa))(snh, netId, sub);
                runCommand(snh, host, c);
                return;  // 吞掉：不交给游戏，免得提示「未知命令」
            }
        }
    }
    if (gOrigHandle) gOrigHandle(snh, netId, packet);
}

void tickDetour(void *snh) {
    if (gOrigTick) gOrigTick(snh);
    std::lock_guard lock(gBotMutex);
    ++gTick;
    pruneDead();
    for (std::size_t i = 0; i < gBots.size(); ++i) {
        Bot &b = gBots[i];
        if (b.attackEvery > 0 && b.player && gTick % std::uint64_t(b.attackEvery) == 0) call<bool>(kSimAttack, b.player);
        if (b.useEvery > 0 && b.player && gTick % std::uint64_t(b.useEvery) == 0) doUse(b);
        if (b.jumpEvery > 0 && b.player && gTick % std::uint64_t(b.jumpEvery) == 0) call<bool>(kSimJump, b.player);
    }
}

bool hookAt(std::uintptr_t va, void *detour, void *orig) {
    return pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(at(va)), reinterpret_cast<pl::memory::FuncPtr>(detour),
                            reinterpret_cast<pl::memory::FuncPtr *>(orig)) == 0;
}

class BotMod {
public:
    static BotMod &instance() {
        static BotMod mod;
        return mod;
    }
    BotMod() : mSelf(*ll::mod::NativeMod::current()) {}
    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

    bool load() {
        if (const char *why = checkGameVersion()) {
            mStatus = std::string("TechKi 假人：只支持 1.26.20，") + why + "，没有启用";
        } else {
            const bool a = hookAt(kHandleCommandVa, reinterpret_cast<void *>(&handleDetour), &gOrigHandle);
            const bool b = hookAt(kOnTickVa, reinterpret_cast<void *>(&tickDetour), &gOrigTick);
            const bool c = hookAt(kSimDtorVa, reinterpret_cast<void *>(&simDtorDetour), &gOrigDtor);
            mStatus = a && b && c ? "" : "TechKi 假人：有函数没挂上，可能用不了";
        }
        mSelf.getLogger().info("Bot: {}", mStatus.empty() ? "ok" : mStatus);
        if (!mStatus.empty()) notice(mStatus);
        return true;
    }

    bool enable() {
        const bool registered = pl::modmenu::ModuleBuilder(kModuleId, "TechKi 假人")
            .modId(mSelf.getId())
            .description((mStatus.empty() ? std::string() : mStatus + "\n") +
                         "在单人或自己开的世界里，用聊天指令生成和操控假人。输 /bot 看用法。\n" + lamium::bot::helpText())
            .defaultEnabled(true)
            .onToggle([](std::string_view, bool on) { gEnabled.store(on); })
            .registerModule();
        if (!registered) mSelf.getLogger().warn("Mod Menu module not registered");
        mRunning = true;
        mWorker = std::thread([this] { drawLoop(); });
        return true;
    }

    bool disable() {
        mRunning = false;
        if (mWorker.joinable()) mWorker.join();
        pl::modmenu::unregisterModule(kModuleId);
        return true;
    }

private:
    void drawLoop() {
        using namespace std::chrono;
        bool shown = false;
        while (mRunning) {
            std::vector<std::string> lines;
            {
                std::lock_guard lock(gNoteMutex);
                const auto now = steady_clock::now();
                while (!gNotes.empty() && gNotes.front().second < now) gNotes.pop_front();
                for (const auto &n : gNotes) lines.push_back(n.first);
            }
            if (!lines.empty() || shown) {
                std::vector<pl::modmenu::DrawCommand> cmds;
                if (!lines.empty()) {
                    const auto surface = pl::modmenu::getHudSurfaceSize();
                    const float H = surface.height > 0 ? surface.height : 1080.0f;
                    const float W = surface.width > 0 ? surface.width : 1920.0f;
                    const float y0 = H * 0.42f;
                    pl::modmenu::DrawCommand bg;
                    bg.type = pl::modmenu::DrawCommandType::RectFilled;
                    bg.x = 12;
                    bg.y = y0 - 30;
                    bg.w = std::min(W * 0.6f, 900.0f);
                    bg.h = 30.f * float(lines.size()) + 14.f;
                    bg.color = 0x99000000u;
                    bg.x3 = 10;
                    cmds.push_back(bg);
                    float y = y0;
                    for (auto &l : lines) {
                        pl::modmenu::DrawCommand t;
                        t.type = pl::modmenu::DrawCommandType::Text;
                        t.x = 24;
                        t.y = y;
                        t.text = std::move(l);
                        t.color = 0xFFFFE08Au;
                        t.size = 24;
                        cmds.push_back(std::move(t));
                        y += 30;
                    }
                }
                pl::modmenu::submitDrawCommands(kModuleId, cmds);
                shown = !lines.empty();
            }
            std::this_thread::sleep_for(milliseconds(100));
        }
        pl::modmenu::submitDrawCommands(kModuleId, {});
    }

    ll::mod::NativeMod &mSelf;
    std::string mStatus;
    std::atomic<bool> mRunning{false};
    std::thread mWorker;
};

}  // namespace

PL_REGISTER_MOD(BotMod, BotMod::instance())
