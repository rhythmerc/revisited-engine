// From open-ac (MIT).
// Dynamic resolution (render/dynamic_resolution.h): driven by a made-up GPU whose time is geometry and pixels, told two
// frames after a frame is drawn, as a command buffer's times are.
#include "test_framework.h"

#include "render/dynamic_resolution.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <tuple>
#include <vector>

using namespace gt3r::render;

namespace {

// Two refreshes at 72 Hz: space warp's budget.
constexpr double kBudget = 1000.0 / 36;

struct Run {
    int late = 0, changes = 0, frames = 0;
    float least = 10, last = 0;
    double size = 0; // the mean
    double full_at = -1; // seconds until it was first at the size chosen
};
// `seconds` of frames of `fixed(t)` ms and `pixels` ms at the headset's own size (the compositor's share included). One that
// does not fit takes twice as long to show.
Run run(DynamicResolution& d, double seconds, const std::function<double(double)>& fixed, double pixels = 6.6, bool tells = true) {
    Run r;
    std::deque<std::pair<double, float>> told;
    for (double t = 0; t < seconds;) {
        const float before = d.size();
        const double gpu = fixed(t) + pixels * before * before, ms = gpu > kBudget ? 2 * kBudget : kBudget;
        told.push_back({gpu, before});
        if (told.size() > 2) {
            if (tells) d.drawn(told.front().first, told.front().second);
            told.pop_front();
        }
        d.frame(ms, kBudget, 5);
        t += ms / 1000;
        r.late += ms > kBudget * 1.5, r.changes += d.size() != before, ++r.frames;
        if (r.full_at < 0 && d.share() == 1.0f) r.full_at = t;
        r.least = std::min(r.least, d.size()), r.last = d.size(), r.size += (d.size() - r.size) / r.frames;
    }
    return r;
}
std::function<double(double)> steady(double ms) {
    return [ms](double) { return ms; };
}

} // namespace

TEST(dynamic_resolution_stays_at_the_size_chosen_while_frames_fit) {
    DynamicResolution d;
    d.set_most(1.2f);
    const Run r = run(d, 60, steady(16)); // 25.5 ms at 1.2
    CHECK(r.changes == 0 && d.share() == 1.0f);
}

TEST(dynamic_resolution_goes_once_to_the_size_that_fits) {
    DynamicResolution d;
    d.set_most(1.2f);
    // 27.7 ms at 1.2, 26.4 at 1.1: the readings of the old size still to come must not take it down again.
    const Run r = run(d, 120, steady(18.2));
    CHECK(r.changes <= 2 && r.least > 1.0f && r.last < 1.15f && r.late == 0);
}

TEST(dynamic_resolution_follows_the_load_along_a_track) {
    DynamicResolution d;
    d.set_most(1.2f);
    // A lap of 60 s with a heavy stretch of 10: 24.5 ms at 1.2, 28 there.
    const Run r = run(d, 600, [](double t) { return 15 + 3.5 * std::clamp(5 - std::fabs(std::fmod(t, 60) - 30), 0.0, 1.0); });
    CHECK(r.late <= 10 && r.size > 1.14 && r.least > 0.9f && d.share() == 1.0f);
}

TEST(dynamic_resolution_leaves_a_single_slow_frame_alone) {
    DynamicResolution d;
    d.set_most(1.2f);
    int n = 0;
    const Run r = run(d, 60, [&](double) { return ++n % 50 == 0 ? 18.1 : 14.0; });
    CHECK(r.changes == 0);
}

TEST(dynamic_resolution_takes_a_sudden_rise_with_room_left) {
    // A flare lit, held nearer, a turn towards the fire: 2 ms more, at once, every five seconds.
    const auto load = [](double t) { return std::fmod(t, 5) < 2 ? 20.0 : 18.0; };
    DynamicResolution tight, roomy;
    tight.set_most(1.2f), roomy.set_most(1.2f), roomy.set_room(0.1);
    const Run a = run(tight, 60, load), b = run(roomy, 60, load);
    std::printf("a sudden rise: %d late at %.3f a side, with room %d at %.3f\n", a.late, a.size, b.late, b.size);
    CHECK(b.late * 3 <= a.late && b.size > a.size - 0.12);
    roomy.restart(), roomy.set_most(1.0f);
    CHECK(run(roomy, 60, load).late * 3 <= a.late);
}

TEST(dynamic_resolution_comes_back_up_when_there_is_room) {
    DynamicResolution d;
    d.set_most(1.2f);
    run(d, 10, steady(21));
    CHECK(d.size() < 1.0f);
    run(d, 10, steady(13));
    CHECK(d.share() == 1.0f);
}

TEST(dynamic_resolution_goes_by_missed_frames_without_the_gpus_time) {
    DynamicResolution d;
    d.set_most(1.2f);
    run(d, 10, steady(19.5), 6.6, false); // 29 ms at 1.2, the budget at 1.12
    CHECK(d.size() < 1.15f);
    // Each step up it tries misses frames for a moment, and it tries less and less often.
    const Run then = run(d, 300, steady(19.5), 6.6, false);
    CHECK(then.late < 300 * 36 / 100);
}

TEST(dynamic_resolution_leaves_frames_the_cpu_misses_alone) {
    DynamicResolution d;
    d.set_most(1.0f);
    for (int i = 0; i < 400; ++i) d.drawn(14, 1.0f), d.frame(2 * kBudget, kBudget, 40); // the GPU has room
    CHECK(d.share() == 1.0f);
    DynamicResolution untimed;
    untimed.set_most(1.0f);
    for (int i = 0; i < 400; ++i) untimed.frame(2 * kBudget, kBudget, 40); // the GPU's time unknown, the CPU's over
    CHECK(untimed.share() == 1.0f);
}

TEST(dynamic_resolution_has_a_least_size_and_sits_out_pauses) {
    DynamicResolution d;
    d.set_most(1.2f);
    run(d, 60, steady(40));
    CHECK(std::fabs(d.size() - 0.6f) < 1e-5f); // (half the size chosen)
    d.set_most(0.8f); // half of it is below the least of the headset's own
    run(d, 60, steady(40));
    CHECK(std::fabs(d.size() - DynamicResolution::kLeast) < 1e-5f);
    d.set_most(0.45f); // chosen below that: no higher, and no lower
    CHECK(d.share() == 1.0f);
    run(d, 60, steady(40));
    CHECK(d.share() == 1.0f);
    d.set_most(1.0f);
    for (int i = 0; i < 100; ++i) d.frame(400, kBudget, 5), d.drawn(60, 1.0f); // loads, and what is told of them
    CHECK(d.share() == 1.0f);
}

// How long after `heavy` seconds of `to` ms (else `from`) it is back at the size chosen; below 0: not within a minute.
static double back_after(DynamicResolution& d, double heavy, double from, double to) {
    run(d, 20, steady(from));
    run(d, heavy, steady(to));
    if (d.share() == 1.0f) return 0;
    const Run r = run(d, 60, steady(from));
    return r.full_at;
}

// Melee and Galaxy Quest both climbed in small steps at first and stayed low long after a heavy moment.
TEST(dynamic_resolution_is_back_soon_after_a_heavy_moment) {
    for (const double heavy : {0.3, 1.0, 5.0}) {
        DynamicResolution d;
        d.set_most(1.2f);
        const double some = back_after(d, heavy, 14, 19.5);
        CHECK(some >= 0 && some < 1.2);
        DynamicResolution e;
        e.set_most(1.2f);
        const double much = back_after(e, heavy, 14, 26); // frames missed at any size
        CHECK(much >= 0 && much < 5);
    }
}

TEST(dynamic_resolution_learns_how_much_the_pixels_cost) {
    // Nearly all geometry, nearly all pixels: 28 ms at 1.2 each, over and over, with 24 between.
    for (const double pixels : {3.0, 6.6, 12.0}) {
        DynamicResolution d;
        d.set_most(1.2f);
        const double fixed = 28 - pixels * 1.44;
        const auto laps = [&](double t) { return fixed - (std::fmod(t, 20) < 10 ? 4 : 0) + 0.2 * std::sin(40 * t); };
        run(d, 200, laps, pixels);
        const Run r = run(d, 200, laps, pixels);
        CHECK(std::fabs(d.fixed() - fixed / pixels) < 0.25 * fixed / pixels);
        // Ten heavy stretches, each there at once: down and up again, five frames late (three to judge by, told two later).
        CHECK(r.changes <= 30 && r.late <= 50);
    }
}

// Frames missed though their times fit (the compositor had more to do): below that size for a while, then back.
TEST(dynamic_resolution_brakes_for_misses_the_times_do_not_explain) {
    DynamicResolution d;
    d.set_most(1.2f);
    const auto frames = [&](double seconds, bool missing) {
        for (int i = 0; i < int(seconds * 36); ++i) d.drawn(25, d.size()), d.frame(missing && i % 12 == 0 ? 2 * kBudget : kBudget, kBudget, 5);
    };
    frames(5, false);
    CHECK(d.share() == 1.0f);
    // Misses: down two steps (and held there half a second, longer as they keep coming), never far.
    float least = 1.2f;
    for (int i = 0; i < 2 * 36; ++i) d.drawn(25, d.size()), d.frame(i % 12 == 0 ? 2 * kBudget : kBudget, kBudget, 5), least = std::min(least, d.size());
    CHECK(least < 1.2f && least > 1.1f);
    frames(5, false);
    CHECK(d.share() == 1.0f);
}

// A long hold after missed frames (the brake's, up to 4 s) is not carried into another way of showing frames.
TEST(dynamic_resolution_starts_again_when_frames_are_shown_another_way) {
    const auto held = [](DynamicResolution& d) {
        d.set_most(1.2f);
        for (int i = 0; i < 5 * 36; ++i) d.drawn(25, d.size()), d.frame(kBudget, kBudget, 5);
        for (int k = 0; k < 3; ++k) // misses the times do not explain: down, and held longer each time
            for (int i = 0; i < 2 * 36; ++i) d.drawn(25, d.size()), d.frame(i % 12 == 0 ? 2 * kBudget : kBudget, kBudget, 5);
        CHECK(d.size() < 1.2f);
    };
    const auto frames = [](DynamicResolution& d, double seconds, double budget, bool missing = false) {
        for (int i = 0; i < int(seconds * 1000 / budget); ++i)
            d.drawn(25 * budget / kBudget, d.size()), d.frame(missing && i < 3 ? 2 * budget : budget, budget, 5);
    };
    DynamicResolution same;
    held(same);
    frames(same, 0.25, kBudget);
    CHECK(same.size() < 1.2f); // (still held)
    DynamicResolution restarted;
    held(restarted);
    restarted.restart();
    frames(restarted, 2, kBudget, true); // the change's own misses
    CHECK(restarted.share() == 1.0f);
    DynamicResolution faster; // another refresh rate: another budget
    held(faster);
    frames(faster, 2, 1000.0 / 40, true);
    CHECK(faster.share() == 1.0f);
}

// TAA Auto: the made-up GPU's frames cost `taa` ms more at the headset's own size with TAA than with 2x MSAA in its place.
namespace {

struct AutoRun {
    int late = 0;
    std::vector<std::pair<double, bool>> flips; // when (seconds into the run), and to TAA (true) or from it
    float least_taa = 10, least = 10;           // the least share with TAA on, and at all after the first flip
    float last = 0;                             // the share at the end
};
AutoRun run_auto(DynamicResolution& d, double seconds, const std::function<double(double)>& fixed, double taa = 2.0, double pixels = 6.6) {
    AutoRun r;
    std::deque<std::tuple<double, float, bool>> told;
    int changes = d.taa_changes();
    for (double t = 0; t < seconds;) {
        const float size = d.size();
        const bool with = d.taa();
        const double gpu = fixed(t) + (pixels + (with ? taa : 0)) * size * size, ms = gpu > kBudget ? 2 * kBudget : kBudget;
        told.push_back({gpu, size, with});
        if (told.size() > 2) {
            const auto [g, s, w] = told.front();
            d.drawn(g, s, w);
            told.pop_front();
        }
        d.frame(ms, kBudget, 5);
        t += ms / 1000;
        r.late += ms > kBudget * 1.5;
        if (d.taa_changes() != changes) changes = d.taa_changes(), r.flips.push_back({t, d.taa()});
        if (d.taa()) r.least_taa = std::min(r.least_taa, d.share());
        if (!r.flips.empty()) r.least = std::min(r.least, d.share());
        r.last = d.share();
    }
    return r;
}

// Chosen 1.2; with TAA a frame at s costs fixed + 8.6 s^2, without it fixed + 6.6 s^2 (kAim: 26.4 ms).
DynamicResolution with_auto() {
    DynamicResolution d;
    d.set_most(1.2f);
    d.set_taa_auto(true);
    return d;
}

} // namespace

TEST(taa_auto_trades_taa_for_msaa_near_75_percent_and_keeps_it_off_as_the_size_climbs) {
    DynamicResolution d = with_auto();
    const AutoRun light = run_auto(d, 20, steady(12)); // 24.4 ms at 1.2 with TAA
    CHECK(light.flips.empty() && d.taa() && d.share() == 1.0f);
    // TAA would hold 0.73 of the size chosen here, 2x MSAA above 0.8.
    const AutoRun heavy = run_auto(d, 120, steady(20.0));
    CHECK(heavy.flips.size() == 1 && !d.taa());
    // TAA went in place of the size below 0.75, after half a second there (kTaaLowMs): the size held no lower than
    // TAA's 0.73 meanwhile.
    CHECK(heavy.least_taa >= 0.729f - 1e-3f);
    CHECK(heavy.least >= 0.729f - 1e-3f && heavy.last > 0.8f);
    CHECK(heavy.late <= 10);
    // What TAA costs, learned from the frames either side of the change: 2 ms at the headset's own size.
    CHECK(std::fabs(d.taa_ms() - 2.0) < 0.6);
}

TEST(taa_auto_brings_taa_back_only_where_it_would_hold_80_percent) {
    DynamicResolution d = with_auto();
    run_auto(d, 20, steady(12));
    run_auto(d, 60, steady(20.0));
    CHECK(!d.taa());
    // TAA would hold 0.77 here: 2x MSAA has room to 0.9, which is not taken for TAA's.
    const AutoRun close = run_auto(d, 120, steady(18.75));
    CHECK(close.flips.empty() && !d.taa() && close.last > 0.86f);
    // Lighter: TAA would hold 0.96. Back after kTaaRoomMs of it, straight at the size it holds.
    const AutoRun lighter = run_auto(d, 120, steady(15));
    CHECK(lighter.flips.size() == 1 && d.taa());
    if (!lighter.flips.empty()) {
        CHECK(lighter.flips[0].first >= DynamicResolution::kTaaRoomMs / 1000 && lighter.flips[0].first < 5);
        CHECK(d.taa_change().share >= DynamicResolution::kTaaOn);
    }
    CHECK(lighter.least_taa >= DynamicResolution::kTaaOn - 1e-3f && lighter.late <= 3);
}

TEST(taa_auto_does_not_flip_back_and_forth_at_the_threshold) {
    // TAA's size about 0.75 (0.71 to 0.75 as the load sways), frame to frame noise.
    DynamicResolution d = with_auto();
    run_auto(d, 20, steady(12));
    unsigned seed = 1;
    const auto noise = [&] { return double((seed = seed * 1103515245u + 12345u) >> 16 & 0x7fff) / 0x7fff - 0.5; };
    const AutoRun r = run_auto(d, 600, [&](double t) { return 19.9 + 0.6 * std::sin(t * 6.283 / 7) + 0.4 * noise(); });
    CHECK(r.flips.size() == 1);
    // A load that swings either side every 8 s: TAA follows it, off in each heavy stretch and back in each light one
    // (the holds never grow), the changes spaced by a hold at least.
    DynamicResolution e = with_auto();
    run_auto(e, 20, steady(12));
    const AutoRun s = run_auto(e, 400, [](double t) { return std::fmod(t, 16) < 8 ? 20.25 : 14.0; });
    CHECK(s.flips.size() >= 40 && s.flips.size() <= 52);
    for (size_t i = 1; i < s.flips.size(); ++i) CHECK(s.flips[i].first - s.flips[i - 1].first >= DynamicResolution::kTaaHoldMs / 1000 - 0.05);
}

TEST(taa_auto_keeps_taa_through_a_moments_spike) {
    // A spike (cars spawning): the size steps down below kTaaOff for less than kTaaLowMs and climbs back, TAA kept.
    DynamicResolution d = with_auto();
    run_auto(d, 20, steady(12));
    const AutoRun spike = run_auto(d, 10, [](double t) { return t < 0.25 ? 30 : 12; });
    CHECK(spike.flips.empty() && d.taa());
    // Heavy for good: off, but not before kTaaLowMs below.
    const AutoRun heavy = run_auto(d, 5, steady(21));
    CHECK(heavy.flips.size() == 1 && !d.taa());
    if (!heavy.flips.empty()) CHECK(heavy.flips[0].first >= DynamicResolution::kTaaLowMs / 1000 - 0.05);
}

TEST(taa_auto_holds_between_changes) {
    DynamicResolution d = with_auto();
    run_auto(d, 20, steady(12));
    const AutoRun off = run_auto(d, 3, steady(21));
    CHECK(off.flips.size() == 1 && !d.taa());
    // At once very light: TAA would fit anywhere, but not before kTaaHoldMs. Run in quarter seconds until it is back.
    double since_off = off.flips.empty() ? 0 : 3 - off.flips[0].first;
    while (!d.taa() && since_off < 30) run_auto(d, 0.25, steady(8)), since_off += 0.25;
    const double hold = DynamicResolution::kTaaHoldMs / 1000, back = std::max(hold, DynamicResolution::kTaaRoomMs / 1000);
    // (back after the room's time, and the brake's own hold where the heavy frames were missed; no TAA hold more)
    CHECK(d.taa() && since_off >= back - 0.05 && since_off < back + 4.5);
    // Heavy at once: TAA held on for the hold, then off; light again after 15 s: back on after the room's time (the
    // hold the same, never longer).
    const AutoRun again = run_auto(d, 60, [&](double t) { return t < 15 ? 21 : 8; });
    CHECK(again.flips.size() == 2);
    if (again.flips.size() == 2) {
        CHECK(!again.flips[0].second && again.flips[0].first >= hold - 0.3 && again.flips[0].first < hold + 0.5);
        CHECK(again.flips[1].second && again.flips[1].first >= 15 && again.flips[1].first < 15 + back + 4.5);
    }
    // Without TAA Auto it is always TAA.
    DynamicResolution plain;
    plain.set_most(1.2f);
    run_auto(plain, 30, steady(21));
    CHECK(plain.taa() && plain.taa_changes() == 0);
}


// A floor of the size chosen (the player's Minimum Resolution; 1.2 of 1.5): under a load no size there fits, frames go
// late at the floor rather than the size lower, and once the load is gone it is back at once: the misses were the frames'
// own times, nothing for the brake to hold.
TEST(dynamic_resolution_holds_a_floor_of_the_size_chosen) {
    DynamicResolution d;
    d.set_most(1.5f, 0.8f);
    // About 32 frames a second: a third shown for three refreshes.
    for (int i = 0; i < 20 * 32; ++i) d.drawn(22 + 6.6 * d.size() * d.size(), d.size()), d.frame(i % 3 == 2 ? 1.5 * kBudget + 0.5 : kBudget, kBudget, 5);
    CHECK(std::fabs(d.size() - 1.2f) < 1e-5f);
    int back = -1;
    for (int i = 0; i < 10 * 36 && back < 0; ++i) {
        d.drawn(10 + 6.6 * d.size() * d.size(), d.size()), d.frame(kBudget, kBudget, 5); // 24.9 ms at 1.5
        if (d.share() == 1.0f) back = i;
    }
    CHECK(back >= 0 && back < 36);
    // Another floor starts again from the size chosen.
    d.set_most(1.5f, 0.6f);
    CHECK(d.share() == 1.0f);
    // Frames shown another way (another refresh rate: another budget) keep the size and the floor.
    for (int i = 0; i < 20 * 32; ++i) d.drawn(22 + 6.6 * d.size() * d.size(), d.size()), d.frame(i % 3 == 2 ? 1.5 * kBudget + 0.5 : kBudget, kBudget, 5);
    CHECK(std::fabs(d.size() - 0.9f) < 1e-5f);
    d.restart();
    d.set_most(1.5f, 0.6f);
    CHECK(std::fabs(d.size() - 0.9f) < 1e-5f);
}

TEST(dynamic_resolution_starts_from_the_split_it_is_given) {
    // A frame of 10 ms and 36 ms of pixels fits 27.8 ms at about 0.675: found at once, and held.
    DynamicResolution d;
    d.set_most(1.2f, 0.5f / 1.2f);
    d.set_fixed(10.0 / 36);
    CHECK(d.fixed() == 0.5); // (the least)
    d.set_fixed(0.6);
    CHECK(d.fixed() == 0.6);
    int changes = 0;
    float was = d.size();
    for (int i = 0; i < 400; i++) {
        const double ms = 0.6 * 36 * 0.5 + 36.0 * double(d.size()) * double(d.size());
        d.drawn(ms, d.size());
        d.frame(ms > kBudget ? 2 * kBudget : kBudget, kBudget, 5);
        if (i > 200) changes += d.size() != was;
        was = d.size();
    }
    CHECK(changes == 0 && d.size() > 0.6f && d.size() < 0.7f);
    d.restart();
    CHECK(d.fixed() == 0.6);
}
