// game/skirmish_flow.cpp -- starting a skirmish game from the lobby's SkirmishSetup (engine/skirmish.h), see
// Game::StartSkirmish in game.h for the contract.
//
// STUB (skirmish-ui agent): logs the setup and fails with a message. The skirmish world agent replaces the body of
// StartSkirmish (load <setup.map>.pack, build the world from the setup, art / sounds / camera like StartMission, set
// skirmishGame_ = true on success is done by the caller) and SkirmishResult (the local player's conquest state).
#include "game.h"

#include <stdio.h>

#include "../engine/log.h"

namespace openra_port {

bool Game::StartSkirmish(const SkirmishSetup& setup, FrameBuffer& fb)
{
    (void)fb;
    LogLine("skirmish: start requested, map %s seed %d, %d slots, %d options", setup.map.c_str(), setup.seed,
            int(setup.slots.size()), int(setup.options.size()));
    for (size_t i = 0; i < setup.slots.size(); ++i)
    {
        const SkirmishSlot& s = setup.slots[i];
        LogLine("skirmish:   slot %d spawn %d %s faction %s colour %06X team %d", int(i), s.spawn,
                s.bot.empty() ? "human" : s.bot.c_str(), s.faction.c_str(), s.colour, s.team);
    }
    for (size_t i = 0; i < setup.options.size(); ++i)
        LogLine("skirmish:   option %s = %s", setup.options[i].first.c_str(), setup.options[i].second.c_str());
    snprintf(status_, sizeof(status_), "Skirmish world not available yet.");
    return false;
}

// 0 undecided, 1 the local player won, 2 lost (conquest: ConquestVictoryConditions via the player's WinState).
int Game::SkirmishResult() const
{
    return 0; // TODO(skirmish world agent)
}

} // namespace openra_port
