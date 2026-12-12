// engine/botsquad.cpp -- package B: SquadManagerBotModule (squads, the attack / protection / flee states, AttackOrFleeFuzzy) and
// BuildingRepairBotModule. The registry (bot.cpp) calls these hooks for the player's SquadManager / BuildingRepair modules in trait
// order: SquadTraitEnabled before the first tick after the module became enabled (the TraitEnabled draws), SquadTick every tick,
// SquadRespond / RepairRespond from Health.InflictDamage's player-actor notification, SquadPositions from IBotPositionsUpdated.
// Orders go through BotQueueOrder (BOT_ATTACKMOVE with `group`, BOT_ATTACK, BOT_MOVE, BOT_STOP, BOT_REPAIR); IBotNotifyIdleBaseUnits
// through BotUpdatedIdleBaseUnits; random draws from botRandom_ with the botkit.h helpers. Stubs: abort with a message.
#include "simworld.h"

#include "log.h"

namespace openra_port {

void SimWorld::SquadTraitEnabled(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s is enabled but not ported (package B)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

void SimWorld::SquadTick(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s ticks but is not ported (package B)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

void SimWorld::SquadRespond(int player, int mod, Actor& victim, int attacker, int damage, int oldState, int newState)
{
    (void)player; (void)victim; (void)attacker; (void)damage; (void)oldState; (void)newState;
    LogLine("simworld: bot module %s responds to an attack but is not ported (package B)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

void SimWorld::SquadPositions(int player, int mod, CPos cell, bool defense)
{
    (void)player; (void)mod; (void)cell; (void)defense; // SquadManagerBotModule.UpdatedBaseCenter / UpdatedDefenseCenter: package B
}

void SimWorld::RepairRespond(int player, int mod, Actor& victim, int attacker, int damage, int oldState, int newState)
{
    (void)player; (void)victim; (void)attacker; (void)damage; (void)oldState; (void)newState;
    LogLine("simworld: bot module %s responds to an attack but is not ported (package B)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

} // namespace openra_port
