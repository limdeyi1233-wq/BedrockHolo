// BotMod.cpp —— TechKi 假人：用游戏自带的 SimulatedPlayer（GameTest 用的模拟玩家）当假人。
//
// 只在单人 / 自己开的局域网世界里能用（服务器在自己手机上，才挂得到服务器那边的函数）。
// 地址按版本放在 kBuilds 里（按 build-id 选），对不上的版本一个 hook 都不装。
// 新版本用 tools/port_bot.py 找地址；下面列的是 1.26.66 的。
//
// 用到的接口（libminecraftpe.so 1.26.66 文件 VA）：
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
//   * SimulatedPlayer::simulate*：见 kBuilds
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

constexpr const char *kVersion = "1.0.1";
constexpr std::string_view kLib = "libminecraftpe.so";
constexpr const char *kModuleId = "techki.bot";

// ---- 每个版本的地址表 ----
// 新版本：tools/port_bot.py libminecraftpe.so 会找出全部地址并打印一条 kBuilds 记录，核对后加进来。
// 加载时按 build-id 选一条；一条都对不上就一个 hook 都不装。
struct Anchor {
    std::string_view rtti;  // RTTI 名（带长度前缀），版本里随便哪个稳定的虚函数都行，只用来算基址
    std::size_t slot;
    std::uintptr_t va;
};
struct Build {
    const char *version;
    const char *buildId;  // 40 个十六进制字符
    std::uintptr_t noteVa;  // NT_GNU_BUILD_ID 那条 note 的文件 VA
    Anchor anchors[3];
    std::uintptr_t handle, getServerPlayer, onTick, create, simDtor, simVt, setSelectedSlot, getDim;
    std::uintptr_t jump, localMove, stopMoving, attack, useItemInSlot, interact, stopDestroying, stopInteracting,
        stopUsingItem, dropSelected, disconnect, respawn, lookAt;
    std::size_t snhLevel, levelGetNec, necOff, subOff, cmdOff, pos, rot, teleportSlot;
};

constexpr Build kBuilds[] = {
    {
        "1.26.66",
        "e96ddd68541814923c35460f8b99f27a66c51232",
        0x14320098,
        {{"31ClientInputUpdateSystemInternal", 6, 0x9c50cd4}, {"20LoopbackPacketSender", 3, 0xcc89f38}, {"14ClientInstance", 24, 0x9b7b418}},
        0xcbda854, 0xcbfb8e0, 0xcbec170, 0xf428c84, 0xf477070, 0x13c78548, 0x102039d4, 0xfd8344c, 0xf429c00, 0xf42a284, 0xf429a84, 0xf42ac24, 0xf42b1e8, 0xf42b77c, 0xf429918, 0xf42bc38, 0xf42b464, 0xf42b630, 0xf42c1a0, 0xf42c344, 0xf42bc44,
        0x98, 0xa50, 0x10, 0x10, 0x30, 0x228, 0x238, 22,
    },
};

constexpr float kEyeHeight = 1.62f;

const Build *gB = nullptr;
std::uintptr_t gBase = 0;
std::uintptr_t at(std::uintptr_t va) { return gBase + va; }

template <class R, class... A>
R call(std::uintptr_t va, A... a) {
    return reinterpret_cast<R (*)(A...)>(at(va))(a...);
}

int hexNibble(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

bool matches(const Build &b) {
    std::uintptr_t base = 0;
    for (const auto &a : b.anchors) {
        const std::uintptr_t fn = pl::memory::resolveVtableFunction(a.rtti, a.slot, kLib);
        if (!fn || fn < a.va) return false;
        if (base && fn - a.va != base) return false;
        base = fn - a.va;
    }
    std::uint8_t want[36] = {0x04, 0, 0, 0, 0x14, 0, 0, 0, 0x03, 0, 0, 0, 'G', 'N', 'U', 0};
    for (int i = 0; i < 20; ++i) want[16 + i] = std::uint8_t(hexNibble(b.buildId[2 * i]) << 4 | hexNibble(b.buildId[2 * i + 1]));
    const auto note = pl::memory::readBytes(base + b.noteVa, sizeof want);
    if (note.size() != sizeof want || std::memcmp(note.data(), want, sizeof want) != 0) return false;
    gBase = base;
    return true;
}

std::string supportedList() {
    std::string s;
    for (const auto &b : kBuilds) s += (s.empty() ? "" : "、") + std::string(b.version);
    return s;
}

const char *checkGameVersion() {
    for (const auto &b : kBuilds) {
        if (matches(b)) {
            gB = &b;
            return nullptr;
        }
    }
    return "这个游戏版本还没适配";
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
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + gB->pos);
    return {p[0], p[1], p[2]};
}
// (pitch, yaw)，角度
std::pair<float, float> actorRot(void *actor) {
    const auto *p = *reinterpret_cast<float *const *>(static_cast<char *>(actor) + gB->rot);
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
    void *level = *reinterpret_cast<void **>(static_cast<char *>(snh) + gB->snhLevel);
    if (!level) return nullptr;
    // Level::getServerNetworkHandler：返回 24 字节的结构，按 AAPCS64 走 x8（和游戏自己的调用一样）
    auto **vt = *reinterpret_cast<void ***>(level);
    using GetSnhFn = NonOwner (*)(void *);
    const NonOwner got = reinterpret_cast<GetSnhFn>(vt[gB->levelGetNec / 8])(level);
    // 拿到的引用不还：一次生成漏一个计数，无所谓（GameTest 那边是复制一份再放掉）
    if (!got.ctrl || (*static_cast<std::uint8_t *>(got.ctrl) & 1) == 0 || !got.ptr) return nullptr;
    NonOwner arg{got.ctrl, got.shared, static_cast<char *>(got.ptr) - gB->necOff};
    if (arg.ptr != snh) return nullptr;  // 不是同一个服务器：不冒险
    if (arg.shared) __atomic_fetch_add(reinterpret_cast<long *>(static_cast<char *>(arg.shared) + 8), 1, __ATOMIC_RELAXED);

    const Vec3 eye = actorPos(host);
    const Vec3 feet{eye.x, eye.y - kEyeHeight, eye.z};
    const int dim = call<int>(gB->getDim, host);
    const std::string xuid;
    using CreateFn = void *(*)(const std::string &, const Vec3 &, int, const NonOwner *, const std::string &,
                               std::uint64_t, std::uint64_t);
    return reinterpret_cast<CreateFn>(at(gB->create))(name, feet, dim, &arg, xuid, 0, 0);
}

void lookAt(void *bot, const Vec3 &p) { call<void>(gB->lookAt, bot, &p, static_cast<std::uint8_t>(0)); }

void lookLikeHost(void *bot, void *host) {
    const auto [pitch, yaw] = actorRot(host);
    const Vec3 d = viewDir(pitch, yaw);
    const Vec3 e = actorPos(bot);
    lookAt(bot, {e.x + d.x * 8.f, e.y + d.y * 8.f, e.z + d.z * 8.f});
}

void doUse(Bot &b) {
    if (!b.player) return;
    if (call<bool>(gB->interact, b.player)) return;
    if (b.player) call<bool>(gB->useItemInSlot, b.player, b.slot);
}

void stopAll(Bot &b) {
    b.attackEvery = b.useEvery = b.jumpEvery = 0;
    if (!b.player) return;
    call<void>(gB->stopMoving, b.player);
    call<void>(gB->stopUsingItem, b.player);
    call<void>(gB->stopInteracting, b.player);
    call<void>(gB->stopDestroying, b.player);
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
            call<void>(gB->disconnect, dying);
        }
        notice("假人 " + b.name + " 已删除");
        break;
    case Verb::Tp: {
        if (!host) break;
        // teleportTo 不换维度：你在别的维度时会把它放到它那个维度的同一坐标（可能卡在方块里或掉进虚空）
        if (call<int>(gB->getDim, p) != call<int>(gB->getDim, host)) {
            notice("假人 " + b.name + " 在别的维度，传送不过来：kill 掉再在这边 spawn，或者让它走传送门");
            break;
        }
        const Vec3 eye = actorPos(host);
        auto **vt = *reinterpret_cast<void ***>(p);
        using TpFn = void (*)(void *, const Vec3 *, bool, int, int, bool);
        reinterpret_cast<TpFn>(vt[gB->teleportSlot])(p, &eye, true, 0, 1, false);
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
        if (c.interval == 0) call<bool>(gB->attack, p);
        notice("假人 " + b.name + "：攻击 " + repeatText(c.interval));
        break;
    case Verb::Use:
        b.useEvery = c.interval;
        if (c.interval == 0) doUse(b);
        notice("假人 " + b.name + "：使用 " + repeatText(c.interval));
        break;
    case Verb::Jump:
        b.jumpEvery = c.interval;
        if (c.interval == 0) call<bool>(gB->jump, p);
        break;
    case Verb::Stop:
        stopAll(b);
        notice("假人 " + b.name + " 停下了");
        break;
    case Verb::Move: {
        const Vec3 dir{c.moveX, 0.f, c.moveZ};
        call<void>(gB->localMove, p, &dir, 1.0f);
        break;
    }
    case Verb::Slot:
        b.slot = c.slot;
        call<void *>(gB->setSelectedSlot, p, c.slot);
        notice("假人 " + b.name + " 拿第 " + std::to_string(c.slot + 1) + " 格");
        break;
    case Verb::Drop:
        call<bool>(gB->dropSelected, p);
        break;
    case Verb::DropAll:
        for (int i = 0; i < 9 && b.player; ++i) {
            call<void *>(gB->setSelectedSlot, b.player, i);
            if (b.player) call<bool>(gB->dropSelected, b.player);
        }
        if (b.player) call<void *>(gB->setSelectedSlot, b.player, b.slot);
        notice("假人 " + b.name + " 把快捷栏丢光了");
        break;
    case Verb::Respawn:
        call<bool>(gB->respawn, p);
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
        if (!bot || *reinterpret_cast<std::uintptr_t *>(bot) != at(gB->simVt)) {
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
        if (readStdString(static_cast<const char *>(packet) + gB->cmdOff, text)) {
            const auto c = lamium::bot::parse(text);
            if (c.verb != lamium::bot::Verb::None) {
                using GetPlayerFn = void *(*)(void *, void *, std::uint8_t);
                const auto sub = *(static_cast<const std::uint8_t *>(packet) + gB->subOff);
                void *host = reinterpret_cast<GetPlayerFn>(at(gB->getServerPlayer))(snh, netId, sub);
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
        if (b.attackEvery > 0 && b.player && gTick % std::uint64_t(b.attackEvery) == 0) call<bool>(gB->attack, b.player);
        if (b.useEvery > 0 && b.player && gTick % std::uint64_t(b.useEvery) == 0) doUse(b);
        if (b.jumpEvery > 0 && b.player && gTick % std::uint64_t(b.jumpEvery) == 0) call<bool>(gB->jump, b.player);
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
            mStatus = std::string("TechKi 假人：") + why + "（已适配：" + supportedList() + "），没有启用";
        } else {
            const bool a = hookAt(gB->handle, reinterpret_cast<void *>(&handleDetour), &gOrigHandle);
            const bool b = hookAt(gB->onTick, reinterpret_cast<void *>(&tickDetour), &gOrigTick);
            const bool c = hookAt(gB->simDtor, reinterpret_cast<void *>(&simDtorDetour), &gOrigDtor);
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
