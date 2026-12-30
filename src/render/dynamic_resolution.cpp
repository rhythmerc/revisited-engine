#include "render/dynamic_resolution.h"

#include <algorithm>
#include <cmath>

namespace gt3r::render {

namespace {
constexpr double kPauseMs = 250, kQuietMs = 1000, kWindowMs = 500, kLateMs = 2000, kMomentMs = 500;
constexpr double kToldMs = 250; // by when missed frames' own times have come
constexpr double kUpMs = 250, kLongestUpMs = 4000, kUndoneMs = 1000, kUpForgetMs = 10000;
constexpr double kCleanMs = 2000; // untimed
constexpr int kEnough = 12;       // readings within the window, for a step up
constexpr int kLearnFrames = 4;   // either side of a change
constexpr int kTaaFrames = 6;     // either side of a change of TAA Auto's
constexpr double kTaaMeasureMs = 1500; // by when the frames after it have come
constexpr double kTaaLeastMs = 0.2;    // TAA's cost, ms at the headset's own size, at the least

double median(std::array<double, 64>& v, int n) {
    const auto at = v.begin() + n / 2;
    std::nth_element(v.begin(), at, v.begin() + n);
    return *at;
}
} // namespace

void DynamicResolution::set_most(float most, float least_share) {
    if (most == most_ && least_share == least_share_) return;
    const Valve valve = valve_;
    const double now = now_, aim = aim_, full = full_, first = first_fixed_;
    *this = DynamicResolution{};
    aim_ = aim, full_ = full, first_fixed_ = fixed_ = first;
    most_ = size_ = most, least_share_ = least_share;
    least_ = std::min(most, std::max(kLeast, most * least_share));
    now_ = now, valve_ = valve, valve_.room_since = valve_.before_cost = -1;
}

void DynamicResolution::restart() {
    if (most_ <= 0) return;
    const float most = most_, size = size_, least_share = least_share_;
    const double now = now_, aim = aim_, full = full_, first = first_fixed_;
    const Valve valve = valve_;
    *this = DynamicResolution{};
    aim_ = aim, full_ = full, first_fixed_ = fixed_ = first;
    set_most(most, least_share); // (the same, or the next set_most would start again from the size chosen)
    size_ = size, now_ = now, misses_from_ = now + kQuietMs;
    valve_ = valve, valve_.room_since = valve_.before_cost = -1;
}

void DynamicResolution::set_fixed(double fixed) { first_fixed_ = fixed_ = std::clamp(fixed, 0.5, 9.0); }

void DynamicResolution::set_taa_auto(bool on) {
    Valve& v = valve_;
    if (on == v.on) return;
    if (v.on && !v.taa) count_ = next_ = 0, before_size_ = 0; // (frames drawn with TAA again: those without it forgotten)
    v.on = on, v.taa = true, v.changed = -1e9, v.hold_ms = kTaaHoldMs, v.room_since = v.low_since = v.before_cost = -1;
}

const DynamicResolution::Reading& DynamicResolution::reading(int ago) const {
    const int n = int(readings_.size());
    return readings_[size_t((next_ - ago + n) % n)];
}

float DynamicResolution::fitting(double cost) const {
    const double left = aim_ * budget_ms_ / cost - fixed_; // the pixels
    if (left <= 0) return least_;
    return std::clamp(most_ - kStep * std::ceil((most_ - float(std::sqrt(left))) / kStep - 1e-3f), least_, most_);
}

// cost * (fixed + s^2) + taa_ms * s^2 = kAim * budget
float DynamicResolution::taa_fitting(double cost) const {
    const double left = (aim_ * budget_ms_ - cost * fixed_) / (cost + valve_.taa_ms); // the pixels
    if (left <= 0) return least_;
    return std::clamp(most_ - kStep * std::ceil((most_ - float(std::sqrt(left))) / kStep - 1e-3f), least_, most_);
}

bool DynamicResolution::taa_off(float to, double cost) {
    Valve& v = valve_;
    if (!v.on || !v.taa) return false;
    if (to >= kTaaOff * most_ - 1e-4f || v.low_since < 0 || now_ - v.low_since < kTaaLowMs || now_ - v.changed < v.hold_ms) return false;
    taa_change(false);
    v.last = {false, share(), share(), v.taa_ms * size_ * size_, to / most_, v.hold_ms};
    // What a frame at this size costs without TAA, a pixel: down to the size that fits that, if any.
    if (const double without = cost - v.taa_ms * size_ * size_ / pixels(size_); cost > 0 && without > 0)
        if (const float fit = fitting(without); fit < size_) change(fit, "the GPU is full, without TAA");
    before_size_ = 0, v.last.after = share();
    return true;
}

void DynamicResolution::taa_change(bool on) {
    Valve& v = valve_;
    v.hold_ms = kTaaHoldMs;
    // The last frames drawn the way they were: what the change is measured against (taa_measure).
    std::array<double, 64> costs;
    int n = 0;
    for (int i = 1; i <= count_ && n < kTaaFrames && now_ - reading(i).at <= kWindowMs; ++i)
        if (counts(reading(i))) costs[size_t(n++)] = cost(reading(i));
    v.before_cost = n >= 3 ? median(costs, n) : -1;
    v.measure_from = now_, v.measure_size = size_;
    v.taa = on, v.changed = now_, v.room_since = v.low_since = -1;
    ++v.changes;
    // Judged from the frames drawn this way alone (counts), none yet; the frames missed in the next second the change's own.
    changed_ = now_, misses_from_ = now_ + kQuietMs, brake_at_ = 0, before_size_ = 0;
    for (double& t : late_) t = -1e9;
}

// The first frames after the change against the last before it, each as a cost a pixel, at the size of the change.
void DynamicResolution::taa_measure() {
    Valve& v = valve_;
    if (v.before_cost <= 0) return;
    if (now_ - v.measure_from > kTaaMeasureMs) {
        v.before_cost = -1;
        return;
    }
    std::array<double, 64> costs;
    int n = 0;
    for (int i = 1; i <= count_ && reading(i).at >= v.measure_from; ++i)
        if (counts(reading(i))) costs[size_t(n++)] = cost(reading(i));
    if (n < kTaaFrames) return;
    const double after = median(costs, n);
    const double ms = (v.taa ? after - v.before_cost : v.before_cost - after) * pixels(v.measure_size);
    const double s2 = double(v.measure_size) * v.measure_size;
    v.taa_ms = std::max(v.taa_ms + 0.5 * (std::clamp(ms, 0.0, 0.3 * budget_ms_) / s2 - v.taa_ms), kTaaLeastMs);
    v.measured_ms = ms, v.before_cost = -1;
    ++v.measures;
}

void DynamicResolution::change(float to, const char* why) {
    to = std::clamp(to, least_, most_);
    if (to == size_) return;
    before_size_ = std::fabs(to * to - size_ * size_) >= 0.08f ? size_ : 0; // (to learn from)
    if (to > size_) {
        went_up_ = now_;
    } else {
        if (now_ - went_up_ < kUndoneMs) wait_ms_ = std::min(std::max(2 * wait_ms_, 2 * kUpMs), kLongestUpMs);
        else if (now_ - went_up_ > kUpForgetMs) wait_ms_ = kUpMs;
    }
    size_ = to, changed_ = now_, why_ = why;
}

// The last frames at the size before and the first at this one, side by side.
void DynamicResolution::learn() {
    if (before_size_ <= 0 || count_ < 2 * kLearnFrames) return;
    if (now_ - changed_ > kMomentMs) {
        before_size_ = 0;
        return;
    }
    double before = 0, after = 0;
    for (int i = 1; i <= kLearnFrames; ++i) {
        const Reading &to = reading(i), &from = reading(kLearnFrames + i);
        if (!counts(to) || !counts(from)) return;
        if (std::fabs(to.size - size_) > 1e-3f || std::fabs(from.size - before_size_) > 1e-3f) return;
        after += to.ms / kLearnFrames, before += from.ms / kLearnFrames;
    }
    const double a = double(before_size_) * before_size_, b = double(size_) * size_, a_pixel = (before - after) / (a - b);
    before_size_ = 0;
    if (a_pixel <= 0) return; // the scene changed more than the size did
    fixed_ += 0.2 * (std::clamp(before / a_pixel - a, 0.5, 9.0) - fixed_);
}

double DynamicResolution::cost_of_slow() const {
    std::array<double, 64> costs;
    int n = 0;
    for (int i = 1; i <= count_ && now_ - reading(i).at <= kWindowMs; ++i)
        if (counts(reading(i))) costs[size_t(n++)] = cost(reading(i));
    if (n < kEnough) return -1;
    const auto at = costs.begin() + n * 9 / 10;
    std::nth_element(costs.begin(), at, costs.begin() + n);
    return *at;
}

double DynamicResolution::slow_ms() const {
    const double slow = cost_of_slow();
    return slow > 0 ? slow * pixels(size_) : -1;
}

void DynamicResolution::drawn(double gpu_ms, float size, bool taa) {
    if (most_ <= 0 || budget_ms_ <= 0 || now_ < quiet_until_ || gpu_ms <= 0.5 || gpu_ms > 4 * budget_ms_ || size <= 0) return;
    readings_[size_t(next_)] = {gpu_ms, size, now_, taa};
    next_ = (next_ + 1) % int(readings_.size()), count_ = std::min(count_ + 1, int(readings_.size()));
    learn();
    taa_measure();
    // The last five drawn as frames are drawn now, at the size now.
    const double full = full_ * budget_ms_ / pixels(size_);
    std::array<double, 5> over;
    int n = 0;
    for (int i = 1, seen = 0; i <= count_ && seen < 5; ++i)
        if (const Reading& r = reading(i); counts(r)) {
            ++seen;
            if (const double c = cost(r); c > full && now_ - r.at < kWindowMs) over[size_t(n++)] = c;
        }
    if (n < 3) return;
    brake_at_ = 0; // that was why frames were missed (at the least size too: nothing for the brake to hold it at)
    for (double& t : late_) t = -1e9;
    if (size_ <= least_) return;
    std::sort(over.begin(), over.begin() + n);
    const double c = over[size_t(n / 2)];
    if (const float to = std::min(fitting(c), size_ - kStep); !taa_off(to, c)) change(to, "the GPU is full");
}

float DynamicResolution::frame(double ms, double budget_ms, double cpu_ms) {
    if (ms <= 0 || budget_ms <= 0 || most_ <= 0) return share();
    if (budget_ms_ > 0 && std::fabs(budget_ms - budget_ms_) > 0.01 * budget_ms_) restart();
    now_ += ms, budget_ms_ = budget_ms;
    if (ms > kPauseMs) { // a load or a pause
        count_ = next_ = 0, before_size_ = 0;
        valve_.before_cost = valve_.room_since = -1;
        quiet_until_ = now_ + kQuietMs;
        brake_at_ = 0;
        for (double& t : late_) t = -1e9;
    }
    if (now_ < quiet_until_) return share();
    const bool timed = count_ > 0;
    const double slow = cost_of_slow();
    // TAA Auto: since when each frame, at its own cost, would have fitted below kTaaOff with TAA (without the GPU's
    // times: the size has been below it). One that would not starts it again: a spike is not a sustained load.
    if (Valve& v = valve_; v.on && v.taa) {
        const float fit = timed ? fitting(cost(reading(1))) : size_;
        if (fit >= kTaaOff * most_ - 1e-4f) v.low_since = -1;
        else if (v.low_since < 0) v.low_since = now_;
    }
    // (Not the frames a heavy moment made late, for which it has just gone down.)
    if (ms > 1.5 * budget_ms && now_ >= misses_from_ && !(timed && now_ - changed_ < kMomentMs)) {
        late_[0] = late_[1], late_[1] = late_[2], late_[2] = now_;
        const bool gpus = timed ? slow > 0 && slow * pixels(size_) > 0.85 * budget_ms : cpu_ms < 0.8 * budget_ms;
        if (gpus && now_ - late_[0] < kLateMs && brake_at_ <= 0) brake_at_ = now_ + (timed ? kToldMs : 0);
    }
    if (brake_at_ > 0 && now_ >= brake_at_) {
        brake_at_ = 0;
        for (double& t : late_) t = -1e9;
        const double shortest = timed ? 500 : 15000, longest = timed ? 4000 : 60000; //
        hold_ms_ = hold_ms_ > 0 && now_ < ceiling_until_ + 15000 ? std::min(2 * hold_ms_, longest) : shortest;
        ceiling_ = std::max(size_ - 2 * kStep, least_), ceiling_until_ = now_ + hold_ms_;
        if (taa_off(ceiling_, -1)) ceiling_ = size_; // (in place of the step down, held there as long)
        else change(ceiling_, "frames were missed");
    }
    if (ms > 1.5 * budget_ms) {
        if (now_ >= misses_from_) valve_.room_since = -1;
        return share();
    }
    // TAA Auto: off where the size is below kTaaOff already (TAA was held on as it went there); back on where, with its
    // cost, the slow frames would fit at kTaaOn or more for kTaaRoomMs.
    if (Valve& v = valve_; v.on && v.taa) {
        if (share() < kTaaOff - 1e-4f && taa_off(size_, slow)) return share();
    } else if (v.on && timed) {
        const float with = slow > 0 ? taa_fitting(slow) : 0;
        if (with < kTaaOn * most_ - 1e-4f || now_ < ceiling_until_) v.room_since = -1;
        else if (v.room_since < 0) v.room_since = now_;
        if (v.room_since >= 0 && now_ - v.room_since >= kTaaRoomMs && now_ - v.changed >= v.hold_ms) {
            taa_change(true);
            change(with, "TAA came back");
            before_size_ = 0;
            v.last = {true, share(), share(), v.taa_ms * size_ * size_, share(), v.hold_ms};
            return share();
        }
    }
    const float top = now_ < ceiling_until_ ? std::max(ceiling_, size_) : most_;
    if (top <= size_) return share();
    if (timed) {
        if (slow > 0 && now_ - changed_ >= std::max(wait_ms_, kUpMs))
            if (const float to = std::min(fitting(slow), top); to > size_ + 1e-4f) change(to, "there is room");
    } else if (now_ - changed_ >= kCleanMs && now_ - late_[2] >= kCleanMs) {
        change(std::min(size_ + kStep, top), "there is room");
    }
    return share();
}

} // namespace gt3r::render
