// engine/skirmish.h -- the description of a skirmish game (OpenRA's lobby: Session.Client slots + LobbyOptions),
// shared by the lobby UI (game/), the native world setup (engine/), the order-file / replay header and the C#
// WorldHarness (which builds the same OpenRA LobbyInfo from it). Plain data, no behaviour.
//
// Text form (order files, save games, replays; one line each, no tick):
//   skirmish map <map dir>
//   skirmish slot <index> <spawn 0=random|1..n> human|<bot type: omnius|vidious|gladius> <faction: random|atreides|
//            harkonnen|ordos> <colour RRGGBB> <team 0=none|1..n>
//   skirmish option <id> <value>        (OpenRA lobby option ids: startingcash, techlevel, crates, worms, explored, fog,
//                                        gamespeed, ... -- the values OpenRA's LobbyOptions accept)
//   skirmish seed <n>                   (the shared random seed; OpenRA's Session.GlobalSettings.RandomSeed)
// The local (human) player is the first human slot.
#ifndef OPENRA_NATIVE_ENGINE_SKIRMISH_H
#define OPENRA_NATIVE_ENGINE_SKIRMISH_H

#include <string>
#include <vector>

namespace openra_port {

struct SkirmishSlot
{
    int spawn;            // 0 = random (OpenRA assigns with the shared random), else 1-based spawn point
    std::string bot;      // "" = human, else the ModularBot Type (omnius, vidious, gladius)
    std::string faction;  // "random" or a faction internal name
    unsigned colour;      // 0xRRGGBB
    int team;             // 0 = no team
};

struct SkirmishSetup
{
    std::string map;                                            // map directory name (pack name)
    std::vector<SkirmishSlot> slots;                            // at most 4 in the first release (PORTING-WARPOS.md §1)
    std::vector<std::pair<std::string, std::string> > options;  // lobby option id -> value
    int seed;

    SkirmishSetup() : seed(0) {}
};

// Text form <-> struct (see above). ParseSkirmishLine returns false for a line that is not a "skirmish ..." line or is
// malformed. (Implemented by the skirmish world agent, engine/skirmish.cpp.)
bool ParseSkirmishLine(const char* line, SkirmishSetup* setup);
std::string FormatSkirmish(const SkirmishSetup& setup);

} // namespace openra_port

#endif
