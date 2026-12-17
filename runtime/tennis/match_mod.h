#pragma once

#include <array>
#include <cstdint>
#include <string_view>

struct TranslatedFunctionInfo;

namespace sportscompiled::tennis {

struct MatchState {
    uint32_t phase = ~0u;
    uint32_t team0_points = 0;
    uint32_t team1_points = 0;
    uint32_t team0_games = 0;
    uint32_t team1_games = 0;
    bool in_play = false;
};

// Optional C++ extension linked by --tennis-mod. The port still owns boot,
// menu navigation, disc access, presentation and the unmodified doubles path.
namespace mod {

enum class Mode { Off, Scripted, Remotes };
enum class Result { Playing, Pause, Rematch, Finished, Quit, Failed };
enum class Setup { Startup, Title, Sport, Players, Court };

struct Options {
    unsigned best_of = 1;
    unsigned players = 6; // Real remotes. Other positions get computer players only on request.
    unsigned minutes = 0; // Scripted rematches until this much active play has been timed.
    bool rotate = false;
    bool check_rematch = false;
    bool rally_csv = false;
    bool match_menu = false;
    bool rumble = true;
    bool show_fps = false;
    std::array<std::string_view, 6> devices{};
};

// Lobby presentation is optional. Headless checks only use the terminal.
using PresentLobby = bool (*)();
// Copy the format chosen on the TV back to the menu driver.
Result Start(Mode mode, Options& options, PresentLobby present);
// Link a completed display copy to the same frame numbers as the input log.
struct MatchFrame {
    unsigned match = 0, point = 0, frame = 0;
};
MatchFrame CurrentFrame();
void SetTiming(double fps, double play_seconds);
Result Loading(Setup step);
// Called between scene draws. The guest and the host sound queue are stopped.
Result WaitForResume();
void InitializeOverlay();
void DrawOverlay();
// Called while building the dispatch table. Entries must live for the
// process lifetime. Return nullptr to leave the stock entry untouched.
const TranslatedFunctionInfo* Lookup(uint32_t address);
// Called once per drawn Tennis frame, including setup and results.
Result Frame(const MatchState& state);

} // namespace mod
} // namespace sportscompiled::tennis
