// engine/supportpower.cpp -- a player's support powers: OpenRA.Mods.Common/Traits/SupportPowers/SupportPowerManager.cs
// (SupportPowerInstance: charging, the tech tree watcher, Activate), NukePower.Activate (the Death Hand: creeps.cpp's
// NukeActivate) and ProduceActorPower.Activate (the palace's Fremen / saboteur through Production.Produce).
#include "simworld.h"

#include <algorithm>

#include "log.h"
#include "../script/mission.h"

namespace openra_port {

namespace {
bool Has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
}

const EcoInfo::SupportPowerDef& SimWorld::PowerDef(const EcoPlayer::PowerInstance& p) const
{
    return ecoInfo_[size_t(p.eco)].powers[size_t(p.power)];
}

// SupportPowerInstance.Disabled (instancesEnabled as of the last Tick; OneShot / AllowMultiple: PackBuilder refuses them)
bool SimWorld::PowerDisabled(int player, const EcoPlayer::PowerInstance& p) const
{
    return (script_ && script_->WinState(player) == MissionScript::WIN_LOST) ||
           (!p.prereqsAvailable && !players_[size_t(player)].devAllTech) || !p.instancesEnabled;
}

// SupportPowerManager.ActorAdded: the actor's powers join their key's instance (created on first sight; with
// prerequisites it joins the TechTree).
void SimWorld::SupportPowersActorAdded(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.eco < 0 || a.ownerIndex < 0 || EcoOf(a).powers.empty())
        return;
    EcoPlayer& pl = players_[size_t(a.ownerIndex)];
    const EcoInfo& e = EcoOf(a);
    for (size_t k = 0; k < e.powers.size(); ++k)
    {
        const EcoInfo::SupportPowerDef& d = e.powers[k];
        EcoPlayer::PowerInstance* inst = NULL;
        for (size_t i = 0; i < pl.powers.size() && !inst; ++i)
            if (pl.powers[i].key == d.orderName)
                inst = &pl.powers[i];
        if (!inst)
        {
            EcoPlayer::PowerInstance n;
            n.key = d.orderName;
            n.eco = a.eco;
            n.power = int(k);
            n.remainingSub = d.startCharged ? 0 : d.chargeInterval * 100;
            n.active = n.instancesEnabled = n.watcherHas = false;
            n.prereqsAvailable = true;
            pl.powers.push_back(n);
            inst = &pl.powers.back();
            if (!d.prerequisites.empty())
                SupportPowersTechUpdate(a.ownerIndex);
        }
        inst->instances.push_back(index);
    }
}

// SupportPowerManager.ActorRemoved: an instance left without actors goes, unless it is Disabled.
void SimWorld::SupportPowersActorRemoved(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.eco < 0 || a.ownerIndex < 0 || EcoOf(a).powers.empty())
        return;
    EcoPlayer& pl = players_[size_t(a.ownerIndex)];
    for (size_t i = 0; i < pl.powers.size();)
    {
        EcoPlayer::PowerInstance& p = pl.powers[i];
        std::vector<int>::iterator it = std::find(p.instances.begin(), p.instances.end(), index);
        if (it != p.instances.end())
            p.instances.erase(it);
        if (p.instances.empty() && !PowerDisabled(a.ownerIndex, p))
        {
            pl.powers.erase(pl.powers.begin() + long(i));
            continue;
        }
        ++i;
    }
}

// TechTree.Update for the powers' watchers: PrerequisitesAvailable when they become met, Unavailable (the timer
// resets) when they are lost; a watcher starts without them, so prerequisites never met never block the power.
void SimWorld::SupportPowersTechUpdate(int player)
{
    EcoPlayer& pl = players_[size_t(player)];
    for (size_t i = 0; i < pl.powers.size(); ++i)
    {
        EcoPlayer::PowerInstance& p = pl.powers[i];
        const EcoInfo::SupportPowerDef& d = PowerDef(p);
        if (d.prerequisites.empty())
            continue;
        const bool now = PlayerHasPrerequisites(player, d.prerequisites);
        if (now && !p.watcherHas)
            p.prereqsAvailable = true;
        else if (!now && p.watcherHas)
        {
            p.prereqsAvailable = false;
            p.remainingSub = d.chargeInterval * 100;
        }
        p.watcherHas = now;
    }
}

bool SimWorld::PowerPaused(const Actor& a, const EcoInfo::SupportPowerDef& d) const
{
    return d.pausable && ActorDisabled(a); // PauseOnCondition "disabled" (low power or powered down)
}

// SupportPowerManager.Tick: every instance's Tick (charging; the notifications are speech and sounds only).
void SimWorld::SupportPowersTick(int player)
{
    EcoPlayer& pl = players_[size_t(player)];
    if (pl.powers.empty())
        return;
    SupportPowersTechUpdate(player);
    for (size_t i = 0; i < pl.powers.size(); ++i)
    {
        EcoPlayer::PowerInstance& p = pl.powers[i];
        const EcoInfo::SupportPowerDef& d = PowerDef(p);
        p.instancesEnabled = !p.instances.empty(); // the exported traits are enabled
        if (!p.instancesEnabled)
            p.remainingSub = d.chargeInterval * 100;
        bool anyUnpaused = false;
        for (size_t k = 0; k < p.instances.size(); ++k)
            anyUnpaused |= !PowerPaused(actors_[size_t(p.instances[k])], d);
        p.active = !PowerDisabled(player, p) && anyUnpaused;
        if (!p.active)
            continue;
        if (pl.devFastCharge && p.remainingSub > 2500)
            p.remainingSub = 2500; // FastCharge
        if (p.remainingSub > 0)
            p.remainingSub = std::max(0, std::min(p.remainingSub - 100, d.chargeInterval * 100));
    }
}

// SupportPowerManager.ResolveOrder (the order string is the power's key) -> SupportPowerInstance.Activate: when Ready,
// the unpaused instance nearest the target (the first without one) fires; the timer restarts.
bool SimWorld::SupportPowerOrder(int player, const char* key, bool hasTarget, CPos cell)
{
    if (player < 0 || player >= int(players_.size()))
        return false;
    EcoPlayer& pl = players_[size_t(player)];
    EcoPlayer::PowerInstance* p = NULL;
    for (size_t i = 0; i < pl.powers.size() && !p; ++i)
        if (pl.powers[i].key == key)
            p = &pl.powers[i];
    if (!p || !p->active || p->remainingSub / 100 != 0)
        return false;
    const EcoInfo::SupportPowerDef d = PowerDef(*p);
    const WPos target = CenterOfCell(cell);
    int power = -1;
    int64_t best = 0;
    for (size_t k = 0; k < p->instances.size(); ++k)
    {
        const Actor& a = actors_[size_t(p->instances[k])];
        if (PowerPaused(a, d))
            continue;
        const int64_t dist = hasTarget && !EcoOf(a).noSpace ? WPos::Diff(a.pos, target).HorizontalLengthSquared() : 0;
        if (power < 0 || dist < best)
        {
            power = p->instances[k];
            best = dist;
        }
    }
    if (power < 0)
        return false;
    if (d.kind == 0)
    {
        if (!hasTarget)
        {
            LogLine("simworld: a NukePower order without a target (not modelled)");
            SimAbort();
        }
        NukeActivate(power, target);
    }
    else
    {
        // ProduceActorPower.Activate: the owner's producers of Type (primary first, then the newest), each actor of the
        // list through Production.Produce; the first producer that produced anything ends it
        const int owner = actors_[size_t(power)].ownerIndex;
        std::vector<int> producers;
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            const Actor& a = actors_[i];
            if (a.ownerIndex == owner && a.eco >= 0 && !a.isDead && a.inWorld && Has(EcoOf(a).produces, d.type))
                producers.push_back(int(i));
        }
        for (size_t i = 1; i < producers.size(); ++i)
            for (size_t j = i; j > 0; --j)
            {
                const Actor& x = actors_[size_t(producers[j - 1])];
                const Actor& y = actors_[size_t(producers[j])];
                if ((y.isPrimary && !x.isPrimary) || (y.isPrimary == x.isPrimary && y.id > x.id))
                    std::swap(producers[j - 1], producers[j]);
                else
                    break;
            }
        bool activated = false;
        for (size_t i = 0; i < producers.size() && !activated; ++i)
            for (size_t k = 0; k < d.actors.size(); ++k)
                activated |= Produce(producers[i], d.actors[k], d.type.c_str(), owner);
    }
    p->remainingSub = d.chargeInterval * 100;
    return true;
}

// The UI: the player's powers (key, charge left in ticks, ready, needs a target).
int SimWorld::SupportPowerCount(int player) const { return int(players_[size_t(player)].powers.size()); }

bool SimWorld::SupportPowerAt(int player, int i, std::string* key, int* ticksLeft, int* total, bool* ready, bool* targeted) const
{
    const EcoPlayer& pl = players_[size_t(player)];
    if (i < 0 || i >= int(pl.powers.size()))
        return false;
    const EcoPlayer::PowerInstance& p = pl.powers[size_t(i)];
    const EcoInfo::SupportPowerDef& d = PowerDef(p);
    *key = p.key;
    *ticksLeft = p.remainingSub / 100;
    *total = d.chargeInterval;
    *ready = p.active && p.remainingSub / 100 == 0;
    *targeted = d.kind == 0;
    return true;
}

} // namespace openra_port
