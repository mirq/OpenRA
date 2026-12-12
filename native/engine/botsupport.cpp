// engine/botsupport.cpp -- package C: SupportPowerBotModule (SupportPowerDecision: coarse / fine target scans, considerations, the
// support power order). The registry (bot.cpp) calls SupportTraitEnabled before the first tick after the module became enabled
// (TraitEnabled's draws) and SupportTick every tick (IBotTick.BotTick). The order is BOT_SUPPORT (text = the power's key, cell =
// the target; SimWorld::SupportPowerOrder). Stubs: abort with a message.
#include "simworld.h"

#include "log.h"

namespace openra_port {

void SimWorld::SupportTraitEnabled(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s is enabled but not ported (package C)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

void SimWorld::SupportTick(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s ticks but is not ported (package C)", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

} // namespace openra_port
