#pragma once

// Minimal self-registering test framework.
//
//   TEST(gs_roundtrip) { CHECK(a == b); }
//   TEST(needs_files) { if (!have_files) SKIP("no files"); ... }
//
// Files a test writes go in its process's own folder (temp_path / temp_dir), never in the
// working directory or a fixed path, so several test runs can go at once.

#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace gt3r::test {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry();
int& failures();

// This run's own folder: <temp>/gt3r-tests-<pid>-<random>, made as the run starts and removed
// when it ends (kept, and its path printed, when GT3R_KEEP_TEST_TMP is set). The run also
// points TMPDIR / TMP / TEMP at it and the user data folder of the code under test
// (GT3R_DATA_DIR, game::user_data_dir: saves, replays, mods) at its "user-data" folder.
const std::filesystem::path& temp_root();
// <temp root>/<name> with nothing there (whatever an earlier test left is removed).
std::filesystem::path temp_path(const std::string& name);
// <temp root>/<name> as a new empty folder.
std::filesystem::path temp_dir(const std::string& name);

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

struct Skip {
    const char* reason;
};

} // namespace gt3r::test

#define TEST(name)                                                                           \
    static void test_##name();                                                               \
    static ::gt3r::test::Registrar test_reg_##name(#name, test_##name);                      \
    static void test_##name()

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
            ++::gt3r::test::failures();                                                      \
        }                                                                                    \
    } while (0)

#define SKIP(reason) throw ::gt3r::test::Skip{reason}
