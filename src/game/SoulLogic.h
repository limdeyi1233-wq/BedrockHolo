// SoulLogic.h —— 灵魂出窍的纯逻辑（不碰游戏内存，电脑上就能测）。来自 SoulFreecam 0.8.1。
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace soul {

struct Vec3 {
    float x{}, y{}, z{};
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float length(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// 内存布局和游戏 Camera+0x28 一致：x, y, z, w
struct Quat {
    float x{}, y{}, z{}, w{1.f};
};

// 用四元数旋转向量（与游戏 0x11e99cd0 的算法相同：t = 2·(q×v)，v' = v + w·t + q×t）
inline Vec3 rotate(const Quat &q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}

// 游戏里的「前方」是 (0,0,-1) 经相机朝向旋转（常量在 .data 0x14043268）
inline Vec3 forwardOf(const Quat &q) { return rotate(q, {0.f, 0.f, -1.f}); }

// 和游戏自带的飞行相机（CameraAPI vtable 槽 8，0x8a3d730）同一套约定：
// localX / localZ 是相机局部坐标里的水平移动（已取反，前进 = localZ -1），
// vertical 是世界 Y 方向（跳 +1，潜行 -1）
struct Input {
    float localX{};
    float localZ{};
    float vertical{};
    bool sprint{};  // 疾跑（只放大摇杆那部分，上升/下降不变）
};

struct Settings {
    float speed{8.f};         // 格/秒
    float maxDistance{64.f};  // 离身体最远多少格
    float sprintFactor{2.f};  // 疾跑时摇杆移动的倍数
};

// 速度的合法范围（/fc speed N 和菜单共用）
constexpr float kMinSpeed = 1.f;
constexpr float kMaxSpeed = 100.f;
inline float clampSpeed(float v) { return v < kMinSpeed ? kMinSpeed : (v > kMaxSpeed ? kMaxSpeed : v); }

// 疾跑锁存：往前推着摇杆时按下疾跑（上升沿）就开始，松开疾跑键也保持，
// 直到不再往前推为止。游戏自己的「正在疾跑」状态（双击前进等）为真时也算。
class SprintLatch {
public:
    // down = 疾跑键本帧按着；gameSprinting = 游戏的疾跑状态；forward = 是否在往前推
    bool update(bool down, bool gameSprinting, bool forward) {
        if (!forward) {
            mOn = false;
        } else if ((down && !mPrevDown) || gameSprinting) {
            mOn = true;
        }
        mPrevDown = down;
        return mOn;
    }
    void reset() { *this = SprintLatch{}; }
    [[nodiscard]] bool on() const { return mOn; }

private:
    bool mOn{};
    bool mPrevDown{};
};

// /fc 聊天指令。"fc" → 开关；"fc speed 20" → 改速度；其余都不是我们的
struct FcCommand {
    enum Kind { None, Toggle, Speed, BadSpeed } kind{None};
    float value{};
};
inline FcCommand parseFcCommand(const char *s, std::size_t n) {
    auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
    std::size_t a = 0, b = n;
    while (a < b && (s[a] == ' ' || s[a] == '/')) ++a;
    while (b > a && s[b - 1] == ' ') --b;
    if (b - a < 2 || lower(s[a]) != 'f' || lower(s[a + 1]) != 'c') return {};
    a += 2;
    if (a == b) return {FcCommand::Toggle, 0.f};
    if (s[a] != ' ') return {};  // 比如 /fcx
    while (a < b && s[a] == ' ') ++a;
    const char *kw = "speed";
    std::size_t k = 0;
    while (kw[k] && a + k < b && lower(s[a + k]) == kw[k]) ++k;
    if (kw[k] != '\0') return {FcCommand::BadSpeed, 0.f};
    a += k;
    while (a < b && s[a] == ' ') ++a;
    if (a == b) return {FcCommand::BadSpeed, 0.f};
    float v = 0.f, frac = 0.f;
    bool dot = false, digits = false;
    for (std::size_t i = a; i < b; ++i) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            digits = true;
            if (dot) {
                frac *= 0.1f;
                v += static_cast<float>(c - '0') * frac;
            } else {
                v = v * 10.f + static_cast<float>(c - '0');
            }
        } else if (c == '.' && !dot) {
            dot = true;
            frac = 1.f;
        } else {
            return {FcCommand::BadSpeed, 0.f};
        }
    }
    if (!digits || v <= 0.f) return {FcCommand::BadSpeed, 0.f};
    return {FcCommand::Speed, clampSpeed(v)};
}

inline bool plausibleWorldPos(Vec3 v) {
    auto ok = [](float f) { return std::isfinite(f) && std::fabs(f) < 3.0e7f; };
    return ok(v.x) && ok(v.y) && ok(v.z) && v.y > -2048.f && v.y < 4096.f &&
           !(v.x == 0.f && v.y == 0.f && v.z == 0.f);
}

// 校验 Camera+0x18 到底是不是位置：连续 N 帧都是合理世界坐标、帧间移动不超过 5 格，
// 而且同一个相机对象。任意一帧不合格就重新数。
class PosValidator {
public:
    static constexpr int kNeeded = 30;

    void feed(const void *camera, Vec3 v) {
        const bool sameCam = camera == mCamera;
        const bool sane = plausibleWorldPos(v);
        const bool smooth = !mHasLast || length(v - mLast) < 5.f;
        if (sameCam && sane && smooth) {
            if (mGood < kNeeded) ++mGood;
        } else {
            mGood = sane ? 1 : 0;
        }
        mCamera = camera;
        mLast = v;
        mHasLast = true;
    }
    [[nodiscard]] bool ok() const { return mGood >= kNeeded; }
    [[nodiscard]] int progress() const { return mGood; }
    void reset() { *this = PosValidator{}; }

private:
    const void *mCamera{};
    Vec3 mLast{};
    bool mHasLast{};
    int mGood{};
};

// 回到身体的飞回动画：每帧朝目标走「剩余距离的一部分」（指数趋近），
// 但不低于 minSpeed，最多 maxTime 秒，到了就结束。
struct ReturnSettings {
    float rate{10.f};      // 指数趋近速率（1/秒），越大越快
    float minSpeed{6.f};   // 最慢也有这么快（格/秒），避免最后一段磨蹭
    float maxTime{1.5f};   // 超时直接贴回去
    float arriveDist{0.05f};
};

class Soul {
public:
    // active：灵魂在外面（包括正在飞回）；returning：正在飞回
    [[nodiscard]] bool active() const { return mActive; }
    [[nodiscard]] bool returning() const { return mReturning; }
    [[nodiscard]] Vec3 anchor() const { return mAnchor; }
    [[nodiscard]] Vec3 position() const { return mPos; }
    [[nodiscard]] float distance() const { return length(mPos - mAnchor); }

    void start(Vec3 body) {
        mActive = true;
        mReturning = false;
        mAnchor = body;
        mPos = body;
    }
    // 立即结束（换世界等异常情况用）
    void stop() {
        mActive = false;
        mReturning = false;
    }
    // 开始飞回身体；飞回途中再调用 cancelReturn() 可以继续自由飞
    void beginReturn() {
        if (mActive) {
            mReturning = true;
            mReturnTime = 0.f;
        }
    }
    void cancelReturn() { mReturning = false; }

    // 飞回一帧。body = 身体当前的相机（眼睛）位置。
    // 返回 true 表示已经到达（此时 active() 变为 false）。
    bool stepReturn(Vec3 body, float dt, const ReturnSettings &r = {}) {
        if (!mActive || !mReturning) return !mActive;
        mReturnTime += dt;
        const Vec3 off = body - mPos;
        const float d = length(off);
        float move = d * (1.f - std::exp(-r.rate * dt));
        if (move < r.minSpeed * dt) move = r.minSpeed * dt;
        if (d <= r.arriveDist || move >= d || mReturnTime >= r.maxTime) {
            mPos = body;
            stop();
            return true;
        }
        mPos = mPos + off * (move / d);
        return false;
    }

    // 每帧调用：按输入移动灵魂，返回要写进相机的坐标
    Vec3 step(const Quat &look, const Input &in, float dt, const Settings &s) {
        if (!mActive || mReturning) return mPos;
        const Vec3 joy = rotate(look, {in.localX, 0.f, in.localZ});
        Vec3 dir = joy;
        dir.y += in.vertical;
        const float len = length(dir);
        // 摇杆推一半就半速；超过 1 的（斜推 + 上升）归一化
        if (len > 1e-4f) {
            const float scale = s.speed * dt / (len > 1.f ? len : 1.f);
            // 疾跑：只把摇杆那部分放大，上升/下降速度不变
            const float boost = in.sprint ? s.sprintFactor : 1.f;
            mPos = mPos + joy * (scale * boost) + Vec3{0.f, in.vertical * scale, 0.f};
        }

        // 拴在身体上：超出半径就拉回边界
        const Vec3 off = mPos - mAnchor;
        const float d = length(off);
        if (s.maxDistance > 0.f && d > s.maxDistance) {
            mPos = mAnchor + off * (s.maxDistance / d);
        }
        return mPos;
    }

private:
    bool mActive{};
    bool mReturning{};
    float mReturnTime{};
    Vec3 mAnchor{};
    Vec3 mPos{};
};

// 两个角度（弧度）朝目标靠近 frac（0..1）。第一个是偏航，按最短方向绕（处理 ±π 跨界）。
inline float wrapPi(float a) {
    constexpr float kTwoPi = 6.28318530718f;
    a = std::fmod(a + 3.14159265359f, kTwoPi);
    if (a < 0.f) a += kTwoPi;
    return a - 3.14159265359f;
}
inline void approachAngles(float &yaw, float &pitch, float targetYaw, float targetPitch, float frac) {
    yaw = yaw + wrapPi(targetYaw - yaw) * frac;
    pitch = pitch + (targetPitch - pitch) * frac;
}

}  // namespace soul
