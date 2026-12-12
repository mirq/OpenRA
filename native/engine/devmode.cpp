// engine/devmode.cpp -- OpenRA.Mods.Common/Traits/Player/DeveloperMode.cs: the cheat orders of the player actor.
//
// Campaign maps enable the trait (campaign-rules.yaml: CheckboxEnabled true) and the single-player host has one
// non-bot client, so Enabled is always true here (DeveloperMode.Created: NonBotPlayers.Count() == 1 || the "cheats"
// lobby option); the trait's defaults (Cash 20000, every toggle off) are checked by PackBuilder (D2kShroud.Export).
// The orders resolve like every other order (before Tick, on the net frame, OrderFile::Apply). The notification text
// (TextNotificationsManager.Debug) is chat only.
//
// Readers of the flags: ProductionQueue.GetBuildTime (BuildTime), AllTech (ItemBuildable, StartProductionIn limits,
// SupportPowerInstance.Disabled), SupportPowerInstance.Tick (FastCharge), PowerManager (UnlimitedPower, DevPowerTick),
// BuildingInfo.IsCloseEnoughToBase (BuildAnywhere), BulkProductionQueue.Tick (FastBuild delivery), Shroud.
// Not modelled: DevGrowResources (SeedableResource), DevPlayerExperience / DevLevelUp (PlayerExperience: sync only),
// DevVisibility's Shroud.Disabled (see the order below: it aborts), PathDebug (overlay).
#include "simworld.h"

#include <string.h>

#include "log.h"

namespace openra_port {

// PlayerResources.ChangeCash: GiveCash (clamped at int.MaxValue) / TakeCash (never below zero funds).
void SimWorld::DevChangeCash(int player, long amount)
{
    if (amount >= 0)
    {
        const int64_t sum = int64_t(players_[size_t(player)].cash) + amount;
        players_[size_t(player)].cash = sum > 0x7FFFFFFFLL ? 0x7FFFFFFF : int(sum);
        return;
    }
    const int64_t funds = int64_t(players_[size_t(player)].cash) + players_[size_t(player)].resources;
    TakeCash(player, int(-amount > funds ? funds : -amount));
}

bool SimWorld::DevOrder(int player, const char* order, long extra, int target)
{
    if (player < 0 || player >= int(players_.size()))
        return false;
    EcoPlayer& p = players_[size_t(player)];
    const long amount = extra != 0 ? extra : 20000; // order.ExtraData != 0 ? ExtraData : info.Cash
    if (strcmp(order, "DevAll") == 0)
    {
        p.devEnableAll = !p.devEnableAll;
        p.devAllTech = p.devFastCharge = p.devFastBuild = p.devDisableShroud = p.devUnlimitedPower = p.devBuildAnywhere = p.devEnableAll;
        if (p.devEnableAll)
            DevChangeCash(player, amount);
        if (p.devDisableShroud)
        {
            LogLine("simworld: DevAll / DevVisibility: Shroud.Disabled is not modelled");
            SimAbort();
        }
    }
    else if (strcmp(order, "DevEnableTech") == 0)
        p.devAllTech = !p.devAllTech;
    else if (strcmp(order, "DevFastCharge") == 0)
        p.devFastCharge = !p.devFastCharge;
    else if (strcmp(order, "DevFastBuild") == 0)
        p.devFastBuild = !p.devFastBuild;
    else if (strcmp(order, "DevGiveCash") == 0)
        DevChangeCash(player, amount);
    else if (strcmp(order, "DevGiveCashAll") == 0)
    {
        for (size_t i = 0; i < players_.size(); ++i) // World.Players where p.Playable
            if (shroud_[i].playable)
                DevChangeCash(int(i), amount);
    }
    else if (strcmp(order, "DevVisibility") == 0)
    {
        p.devDisableShroud = !p.devDisableShroud;
        if (p.devDisableShroud)
        {
            LogLine("simworld: DevVisibility: Shroud.Disabled is not modelled");
            SimAbort();
        }
    }
    else if (strcmp(order, "DevGiveExploration") == 0)
        ExploreAll(player);
    else if (strcmp(order, "DevResetExploration") == 0)
        ResetExploration(player);
    else if (strcmp(order, "DevUnlimitedPower") == 0)
        p.devUnlimitedPower = !p.devUnlimitedPower;
    else if (strcmp(order, "DevBuildAnywhere") == 0)
        p.devBuildAnywhere = !p.devBuildAnywhere;
    else if (strcmp(order, "DevHeal") == 0 || strcmp(order, "DevKill") == 0 || strcmp(order, "DevDispose") == 0)
    {
        if (target < 0 || target >= int(actors_.size()))
            return false; // order.Target.Type != TargetType.Actor: ignored
        Actor& a = actors_[size_t(target)];
        // Target.Type: TargetType.Invalid when the actor is not in the world (a carried unit: Carryall.AttachCarryable
        // removed it) or IsDead; DeveloperMode.ResolveOrder then breaks out of the order (OpenRA.Game/Traits/Target.cs).
        if (!a.inWorld || a.isDead)
            return true;
        if (strcmp(order, "DevHeal") == 0)
        {
            if (a.info >= 0 && !a.isDead) // IHealth
                InflictDamage(a, target, -MaxHp(a), 0, true);
        }
        else if (strcmp(order, "DevKill") == 0)
        {
            if (a.info >= 0 && !a.disposing)
                ScriptKill(target); // Actor.Kill(actor, damageTypes): Health.Kill = InflictDamage(MaxHP, ignoreModifiers)
        }
        else
            DisposeActor(a);
    }
    else
        return false; // DevGrowResources, DevPlayerExperience, the path overlay: not modelled
    return true;
}

// PowerManager.Tick: a change of UnlimitedPower resets the totals (zero while it is on, else the sum of the actors'
// power) and re-evaluates the low power state.
void SimWorld::DevPowerTick(int player)
{
    EcoPlayer& p = players_[size_t(player)];
    if (p.devWasHack == p.devUnlimitedPower)
        return;
    p.powerProvided = p.powerDrained = 0;
    if (!p.devUnlimitedPower)
    {
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            const Actor& a = actors_[i];
            if (a.ownerIndex != player || !a.powerTracked)
                continue;
            if (a.powerAmount > 0)
                p.powerProvided += a.powerAmount;
            else if (a.powerAmount < 0)
                p.powerDrained -= a.powerAmount;
        }
    }
    p.devWasHack = p.devUnlimitedPower;
    p.wasLowPower = p.powerProvided - p.powerDrained < 0; // UpdatePowerState
}

} // namespace openra_port
