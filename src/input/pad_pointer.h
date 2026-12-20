#pragma once
// Pointing at things on a picture with a controller's stick or trackpad. The pointer slows down
// near what can be taken hold of, and when the stick is let go close to one, it settles on it.
// Places are in the picture's own pixels, 240 from top to bottom.
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace offroad {

struct PadTarget {
    double x = 0, y = 0;
    double extra = 0;  // added to how far away it is: above 0 for one that should give way
};

struct PadPointer {
    static constexpr double kDead = .15;    // a stick at rest is seldom quite at 0
    static constexpr double kFull = 216;    // pixels a second: across a wide track in two
    static constexpr double kFine = 26;     // the same for the stick that moves things a little
    static constexpr double kSlowIn = 16;   // how near one it slows down
    static constexpr double kCatch = 12;   // and how near it settles on one

    double x = 0, y = 0;

    // How fast for this much of a push, 0 to 1: gentle pushes are for aiming.
    static double speed(double push, double full, double dead = kDead) {
        const double u = std::clamp((push - dead) / (1 - dead), 0.0, 1.0);
        return full * u * u;
    }

    static const PadTarget* nearest(double x, double y, const std::vector<PadTarget>& all, double reach) {
        const PadTarget* got = nullptr;
        for (const PadTarget& t : all)
            if (const double d = std::hypot(t.x - x, t.y - y) + t.extra; d < reach) reach = d, got = &t;
        return got;
    }

    // Slower near one: by how much, for a move toward dx, dy.
    static double ease(double x, double y, double dx, double dy, const std::vector<PadTarget>& targets) {
        const PadTarget* t = nearest(x, y, targets, kSlowIn);
        if (!t) return 1;
        const double tx = t->x - x, ty = t->y - y, d = std::hypot(tx, ty);
        const double least = tx * dx + ty * dy < 0 ? .7 : .4;  // leaving is easier than coming
        return least + (1 - least) * std::min(1.0, d / kSlowIn);
    }

    // Let go: onto one that is close enough, a little more each time, dt seconds.
    void settle(double dt, const std::vector<PadTarget>& targets) {
        if (const PadTarget* t = nearest(x, y, targets, kCatch)) {
            const double k = 1 - std::exp(-dt * 16);
            x += (t->x - x) * k, y += (t->y - y) * k;
        }
    }

    // Moved by a trackpad, dx, dy pixels.
    void slide(double dx, double dy, const std::vector<PadTarget>& targets) {
        const double k = ease(x, y, dx, dy, targets);
        x += dx * k, y += dy * k;
    }

    // The stick at sx, sy for dt seconds. True when it was pushed.
    bool move(double sx, double sy, double dt, const std::vector<PadTarget>& targets) {
        const double push = std::hypot(sx, sy);
        if (push <= kDead) {
            settle(dt, targets);
            return false;
        }
        const double v = speed(push, kFull) * ease(x, y, sx, sy, targets);
        x += sx / push * v * dt, y += sy / push * v * dt;
        return true;
    }
};

// A finger on a trackpad, as the pointer's moves: like a laptop's. Pads are 0 to 1 each way.
// A thumb resting on it, or pressing it down, wobbles a little; that isn't a move.
struct PadSlide {
    static constexpr double kStill = .012;  // of the pad, for a finger only resting
    static constexpr double kPress = .04;   // pressing it down moves the thumb more
    static constexpr double kSlow = 110;    // pixels for the pad's width, moved slowly
    static constexpr double kFast = 300;    // and swept across

    bool down = false;
    bool moving = false;  // past the wobble
    double fx = 0, fy = 0, ax = 0, ay = 0, allow = kStill;
    double dx = 0, dy = 0, pace = 0;  // pad moved since taken; pads a second

    void touch(double x, double y) {
        down = true, moving = false;
        fx = ax = x, fy = ay = y;
        allow = kStill;
    }
    void to(double x, double y) {
        if (!down) return touch(x, y);
        if (!moving) {
            const double ox = x - ax, oy = y - ay, d = std::hypot(ox, oy);
            if (d <= allow) return;
            moving = true;  // from the edge of the wobble, so it doesn't jump
            fx = ax + ox / d * allow, fy = ay + oy / d * allow;
        }
        dx += x - fx, dy += y - fy;
        fx = x, fy = y;
    }
    void press() {  // pressed down or let up: a wobble again
        moving = false;
        ax = fx, ay = fy;
        allow = kPress;
    }
    void lift() { down = moving = false, pace = 0; }

    // What it moved since last time, in pixels, dt seconds on: faster sweeps go further.
    std::pair<double, double> take(double dt) {
        const double d = std::hypot(dx, dy);
        if (dt > 0) pace += (d / dt - pace) * (1 - std::exp(-dt * 25));
        const double gain = kSlow + (kFast - kSlow) * std::clamp((pace - .4) / 2.6, 0.0, 1.0);
        const std::pair<double, double> out{dx * gain, dy * gain};
        dx = dy = 0;
        return out;
    }
};

} // namespace offroad
