#pragma once
// From open-ac (MIT).
//
// Dynamic resolution for a headset: how large the eyes are drawn, of the size chosen, so that frames keep up. Made for a
// size that may change between two frames at no cost (a part of the same targets drawn: SDL_UseGPURenderPassArea; temporal
// antialiasing's history carries over), so it may move at any frame.
//
// It goes by each frame's own time on the GPU (SDL_TimeGPUCommandBuffer), which comes with the size that frame was drawn at
// a frame or two later: what the headset's runtime tells (XR_META_performance_metrics) is new about once a second, and a
// reading of the old size taken for the new one's took the size down twice. The time is from the frame's start to its end,
// the compositor's work in between included, so it is held against the whole of the time between two frames.
//
// Much of a frame is geometry and does not shrink with the picture: a frame at size s is taken to cost c * (fixed + s^2), c
// being the scene's. Each reading gives c, and c gives the time at any other size. How much is fixed is learned from the
// frames either side of each larger change. Both ways it goes straight to the size expected to fit:
// - down when 3 of the last 5 frames would be over kFull at this size (one alone is a hitch);
// - up when the slow ones of the last half second's frames (the 90th percentile) would fit kAim at a larger one; an up that
//   has to be undone within a second makes the next wait twice as long, to 4 seconds;
// - the brake: frames missed while the GPU is near full and the CPU is not the cause, which the frames' own times do not explain, take it
//   down two steps, and it stays below for half a second, twice as long (to 4 seconds) if that happens again soon.
// Without the GPU's times the brake is all there is, with holds of 15 to 60 seconds, and a small step up after 2 clean seconds.
// Frames shown another way (another refresh rate, space warp, half rate) start it again from the size it is at (restart).
//
// TAA Auto (set_taa_auto): temporal antialiasing given up for 2x MSAA while the GPU is short, in place of the resolution.
// - TAA goes off where, with it, the size would go below kTaaOff of the size chosen (a step down, the brake, or below
//   already once the hold is over), once every frame for kTaaLowMs would have fitted below it with TAA (each at its own
//   cost): a moment's spike (cars spawning) steps the size down with TAA kept, and the size climbs back. The size stays, or goes to what the model expects to fit without TAA's cost.
// - TAA's cost over 2x MSAA's (taa_ms(), ms at the headset's own size, taken as going with the pixels) is learned at
//   each change: the median cost per pixel of up to 6 frames before it and of the first 6 after it, both as the model
//   has them at the size of the change, half way from what it had learned.
// - TAA comes back when the slow frames (the 90th percentile, as for a step up) with taa_ms() added would fit kAim at
//   kTaaOn or more of the size chosen, for kTaaRoomMs on end, and the size goes straight there. Its own relief (the size
//   that climbs once TAA is off) is so not taken for room.
// - Between two changes kTaaHoldMs at least: long enough to measure the change (kTaaFrames after it), no longer. It
//   never grows: changing quickly as a heavy, varying moment comes and goes is the point.
// - Frames are told with whether they were drawn with TAA (they come a frame or two late), and only those drawn as frames
//   are drawn now are judged, so a change starts the window again (as after a load: the readings of the other way
//   left out). The frames missed in the second after a change are taken as the change's own (as for restart), and the
//   fixed share is not learned across it.
//
// kFixed is where the split starts (set_fixed: another): 68% of a frame fixed at the headset's own size.

#include <array>

namespace gt3r::render {

class DynamicResolution {
public:
    static constexpr double kFull = 0.98, kAim = 0.95, kFixed = 2.1;
    static constexpr float kLeast = 0.5f, kStep = 0.025f;
    // TAA Auto: of the size chosen; TAA's cost over 2x MSAA's before one is measured (ms at the headset's own
    // size: about what a Quest 3 took); the holds and the room's time.
    static constexpr float kTaaOff = 0.75f, kTaaOn = 0.8f;
    static constexpr double kTaaMs = 1.8;
    static constexpr double kTaaHoldMs = 1500, kTaaRoomMs = 3000, kTaaLowMs = 500;

    // `most`: the size chosen, of the headset's own a side; it goes from there down to `least_share` of it (the player's
    // Minimum Resolution), never below kLeast of the headset's, in steps of kStep. Another `most` (or share) starts again
    // there. Under a load no size above the floor fits, frames go late at the floor rather than the size lower.
    void set_most(float most, float least_share = 0.5f);
    // How much of the time between two frames the sizes it goes to leave free. The more, the larger a sudden rise that is taken without a missed frame, and the smaller the picture.
    void set_room(double room) { aim_ = 1 - room, full_ = 1 - 0.4 * room; }
    // What the split starts from where the app knows its frames: the part of a frame that does not go with the pixels, over
    // what goes with them at the headset's own size (0.5..9). After set_most; learned from there on, and kept by restart().
    void set_fixed(double fixed);
    // A frame that has been drawn: its time on the GPU, the size it was drawn at, and whether with TAA (TAA Auto's).
    void drawn(double gpu_ms, float size, bool taa = true);
    // A frame begins: `ms` since the last one, `budget_ms` between two that keep up (two refreshes with space warp or at half
    // rate), the CPU's time for the last. Returns the size from now on, of the size chosen, a side (1: all of it). Another
    // budget starts again (restart).
    float frame(double ms, double budget_ms, double cpu_ms);
    // Frames shown another way (another refresh rate, space warp, half rate): all it learned forgotten but the size, and
    // the frames missed in the next second taken as the change's own.
    void restart();
    float share() const { return most_ > 0 ? size_ / most_ : 1.0f; }
    float size() const { return size_; } // of the headset's own
    // The last second's slow frames' time at the size now (below 0: unknown), and why the size last moved, for the log.
    double slow_ms() const;
    const char* why() const { return why_; }
    double fixed() const { return fixed_; } // the part that does not go with the pixels, of that at the headset's own size

    // TAA Auto: whether TAA may be traded for 2x MSAA (with dynamic resolution and TAA both chosen). Turned on, TAA is on.
    void set_taa_auto(bool on);
    bool taa_auto() const { return valve_.on; }
    // Frames are drawn with TAA from the next one on (always without TAA Auto).
    bool taa() const { return !valve_.on || valve_.taa; }
    double taa_ms() const { return valve_.taa_ms; } // TAA's cost over 2x MSAA's, ms at the headset's own size, as learned
    // For the log: the changes so far, and the last; the measures of TAA's cost so far, and the last.
    struct TaaChange {
        bool on = true;
        float share = 1;      // the size of the size chosen as it changed (after it, when TAA came back)
        float after = 1;      // and right after it
        double taa_ms = 0;    // TAA's cost at `share`, ms, as learned then
        float with_taa = 0;   // the size TAA would hold, of the size chosen (going off: as the slow frames had it, 0: unknown)
        double hold_ms = 0;   // the hold from then on
    };
    int taa_changes() const { return valve_.changes; }
    const TaaChange& taa_change() const { return valve_.last; }
    int taa_measures() const { return valve_.measures; }
    double taa_measured_ms() const { return valve_.measured_ms; } // TAA's cost at the change's size, ms

private:
    struct Reading {
        double ms = 0;
        float size = 0;
        double at = 0; // now_ when it came
        bool taa = true;
    };
    // TAA Auto's state: kept through restart() and set_most().
    struct Valve {
        bool on = false, taa = true;
        double taa_ms = kTaaMs;
        double changed = -1e9, hold_ms = kTaaHoldMs;
        double room_since = -1;      // since when TAA would have fitted at kTaaOn (below 0: it would not)
        double low_since = -1;       // since when each frame would have fitted below kTaaOff with TAA (below 0: one did not)
        double before_cost = -1;     // the frames' before the change, a pixel (below 0: nothing to measure)
        double measure_from = 0;     // when the change was
        float measure_size = 0;      // and at what size
        int changes = 0, measures = 0;
        double measured_ms = 0;
        TaaChange last;
    };
    const Reading& reading(int ago) const; // 1: the last
    double pixels(float size) const { return fixed_ + double(size) * size; }
    double cost(const Reading& r) const { return r.ms / pixels(r.size); }
    float fitting(double cost) const; // the largest size expected at kAim
    void change(float to, const char* why);
    void learn();
    double cost_of_slow() const; // below 0: too few readings
    bool counts(const Reading& r) const { return !valve_.on || r.taa == valve_.taa; } // drawn as frames are drawn now
    float taa_fitting(double cost) const; // the largest size at kAim with TAA's cost added to a frame without it
    bool taa_off(float to, double cost); // TAA off in place of a size below kTaaOff (true: done)
    void taa_change(bool on);
    void taa_measure();
    float most_ = 0, least_ = 0, size_ = 0, least_share_ = 0;
    double budget_ms_ = 0, now_ = 0;
    std::array<Reading, 64> readings_{};
    int count_ = 0, next_ = 0;
    double quiet_until_ = 0;                // not judged: after a load or a pause
    double misses_from_ = 0;                // missed frames not counted before (restart)
    double changed_ = -1e9;                 // when the size last moved
    double first_fixed_ = kFixed, fixed_ = kFixed, aim_ = kAim, full_ = kFull;
    float before_size_ = 0;                 // and from where (0: nothing to learn from it)
    double went_up_ = -1e9, wait_ms_ = 0;   // the last step up, and the wait before the next
    double late_[3] = {-1e9, -1e9, -1e9};   // when the last frames were missed
    double ceiling_until_ = 0, hold_ms_ = 0; // the brake's
    double brake_at_ = 0;                    // when it acts, unless the frames' times explain the misses first (0: not to)
    float ceiling_ = 0;
    const char* why_ = "";
    Valve valve_;
};

} // namespace gt3r::render
