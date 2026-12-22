/* start_analog_config_test — game.toml [controller] start_analog.
 *
 *   1. absent means a DualShock powers on digital, as a real one does;
 *   2. true starts it in analog mode, false spells the default;
 *   3. it is independent of default_mode. */
#include "config_loader.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

static int failures = 0;
static void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}

int main() {
    const auto root = fs::temp_directory_path() /
        ("start-analog-config-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    const auto config = root / "game.toml";
    auto load = [&](const std::string& controller) {
        {
            std::ofstream f(config);
            f << "[game]\nname=\"Test\"\nid=\"SLUS-TEST\"\nexe=\"stock.exe\"\n"
                 "load_address=\"0x80010000\"\nentry_pc=\"0x80010000\"\ntext_size=\"0x1000\"\n"
                 "stack_base=\"0x801ffff0\"\n[recompiler]\nseeds=\"seeds.txt\"\n"
              << controller;
        }
        return PSXRecompV4::load_game_config(config).runtime;
    };

    check(!load("").start_analog, "absent: starts digital");
    check(!load("[controller]\ndefault_mode=\"analog\"\n").start_analog,
          "default_mode alone does not start analog");
    check(!load("[controller]\nstart_analog=false\n").start_analog,
          "false is the default spelled out");
    const auto on = load("[controller]\ndefault_mode=\"digital\"\nstart_analog=true\n");
    check(on.start_analog, "true starts analog");
    check(on.default_p1_mode == PSXRecompV4::PAD_MODE_DIGITAL,
          "default_mode is kept beside it");

    fs::remove(config);
    fs::remove(root);
    if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    std::puts("start_analog_config_test: ok");
    return 0;
}
