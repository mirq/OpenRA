// engine/orderfile.cpp -- see orderfile.h (moved from main.cpp's --simworld mode).
#include "orderfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "simworld.h"
#include "skirmish.h"

namespace openra_port {

bool OrderFile::Load(const char* path, const SimWorld& world)
{
    orders_.clear();
    FILE* of = fopen(path, "r");
    if (!of)
        return false;
    char line[160];
    while (fgets(line, sizeof(line), of))
        AddLine(line, world);
    fclose(of);
    return true;
}

// One order line (the file format of orderfile.h); false if it names nothing known or is a comment / lobby line.
bool OrderFile::AddLine(const char* line, const SimWorld& world)
{
    Order o;
    memset(&o, 0, sizeof(o));
    o.target = -1;
    char targetName[48];
    if (line[0] == '#' || strncmp(line, "lobby ", 6) == 0 || strncmp(line, "skirmish ", 9) == 0) // lobby options: ReadLobbyOptions; skirmish lines: ReadSkirmish
        return false;
    if (sscanf(line, "%ld %47s %23s", &o.tick, o.name, o.verb) != 3)
        return false;
    if ((strcmp(o.verb, "Move") == 0 || strcmp(o.verb, "SetRallyPoint") == 0 || strcmp(o.verb, "AttackMove") == 0) &&
        sscanf(line, "%ld %47s %23s %d %d", &o.tick, o.name, o.verb, &o.x, &o.y) == 5)
        orders_.push_back(o);
    else if (strcmp(o.verb, "PrimaryProducer") == 0 || strcmp(o.verb, "Sell") == 0 || strcmp(o.verb, "DeployTransform") == 0 ||
             strcmp(o.verb, "Stop") == 0 || strcmp(o.verb, "RepairBuilding") == 0 || strcmp(o.verb, "Scatter") == 0) // Stop / RepairBuilding / Scatter: package D
        orders_.push_back(o);
    // ---- gaps-sim: "<tick> <actor> DevLevelUp [levels]" (GainsExperience.ResolveOrder, OrderName "DevLevelUp")
    else if (o.name[0] != '@' && strcmp(o.verb, "DevLevelUp") == 0)
    {
        sscanf(line, "%ld %47s %23s %d", &o.tick, o.name, o.verb, &o.x); // optional Order.ExtraData
        orders_.push_back(o);
    }
    // ---- end gaps-sim
    else if (o.name[0] == '@' && strncmp(o.verb, "Dev", 3) == 0) // DeveloperMode.Orders (devmode.cpp)
    {
        if (strcmp(o.verb, "DevKill") == 0 || strcmp(o.verb, "DevHeal") == 0 || strcmp(o.verb, "DevDispose") == 0)
        {
            // "@<player> DevKill <map actor | #id>": the order's target actor
            if (sscanf(line, "%ld %47s %23s %47s", &o.tick, o.name, o.verb, targetName) != 4)
                return false;
            o.target = targetName[0] == '#' ? 0 : world.FindMapActor(targetName);
            o.targetId = targetName[0] == '#' ? atol(targetName + 1) : -1;
            if (o.target < 0)
            {
                fprintf(stderr, "orders: no map actor %s\n", targetName);
                return false;
            }
        }
        else
            sscanf(line, "%ld %47s %23s %d", &o.tick, o.name, o.verb, &o.x); // optional Order.ExtraData (cash amount)
        orders_.push_back(o);
    }
    else if ((strcmp(o.verb, "Attack") == 0 || strcmp(o.verb, "ForceAttack") == 0 || strcmp(o.verb, "CaptureActor") == 0 ||
         strcmp(o.verb, "Repair") == 0 || strcmp(o.verb, "Guard") == 0 ||
         strcmp(o.verb, "AttackFrozen") == 0 || strcmp(o.verb, "ForceAttackFrozen") == 0 || strcmp(o.verb, "CaptureFrozen") == 0) && // gaps-sim: frozen targets
             sscanf(line, "%ld %47s %23s %47s", &o.tick, o.name, o.verb, targetName) == 4)
    {
        // "#<ActorID>": an actor created during the run, resolved when the order is issued
        o.target = targetName[0] == '#' ? 0 : world.FindMapActor(targetName);
        o.targetId = targetName[0] == '#' ? atol(targetName + 1) : -1;
        if (o.target < 0)
        {
            fprintf(stderr, "orders: no map actor %s\n", targetName);
            return false;
        }
        orders_.push_back(o);
    }
    else if ((strcmp(o.verb, "StartProduction") == 0 || strcmp(o.verb, "PauseProduction") == 0 || strcmp(o.verb, "CancelProduction") == 0) &&
             sscanf(line, "%ld %47s %23s %47s %d", &o.tick, o.name, o.verb, o.type, &o.x) == 5)
        orders_.push_back(o);
    else if (strcmp(o.verb, "PurchaseOrder") == 0 && sscanf(line, "%ld %47s %23s %47s", &o.tick, o.name, o.verb, o.type) == 4)
        orders_.push_back(o);
    else if (strcmp(o.verb, "SupportPower") == 0 && sscanf(line, "%ld %47s %23s %47s", &o.tick, o.name, o.verb, o.type) == 4)
    {
        // "@<player> SupportPower <key> [<cell x> <cell y>]": the target cell, if any (o.y = -1: none)
        o.x = o.y = -1;
        sscanf(line, "%ld %47s %23s %47s %d %d", &o.tick, o.name, o.verb, o.type, &o.x, &o.y);
        orders_.push_back(o);
    }
    else if (strcmp(o.verb, "PlaceBuilding") == 0 &&
             sscanf(line, "%ld %47s %23s %47s %d %d", &o.tick, o.name, o.verb, o.type, &o.x, &o.y) == 6)
        orders_.push_back(o);
    // ---- simgaps: PowerDown, SetUnitStance <HoldFire|ReturnFire|Defend|AttackAnything>, ForceAttackCell <x> <y>
    else if (strcmp(o.verb, "PowerDown") == 0)
        orders_.push_back(o);
    else if (strcmp(o.verb, "SetUnitStance") == 0 && sscanf(line, "%ld %47s %23s %47s", &o.tick, o.name, o.verb, o.type) == 4)
    {
        static const char* const kStances[4] = { "HoldFire", "ReturnFire", "Defend", "AttackAnything" };
        o.x = -1;
        for (int i = 0; i < 4; ++i)
            if (strcmp(o.type, kStances[i]) == 0)
                o.x = i;
        if (o.x < 0)
        {
            fprintf(stderr, "orders: unknown stance: %s", line);
            return false;
        }
        orders_.push_back(o);
    }
    else if (strcmp(o.verb, "ForceAttackCell") == 0 && sscanf(line, "%ld %47s %23s %d %d", &o.tick, o.name, o.verb, &o.x, &o.y) == 5)
        orders_.push_back(o);
    // ---- end simgaps
    else
    {
        fprintf(stderr, "orders: unknown order line: %s", line);
        return false;
    }
    return true;
}

// The "skirmish ..." lines of an order file (engine/skirmish.h): true if there is any.
bool OrderFile::ReadSkirmish(const char* path, SkirmishSetup* setup)
{
    FILE* of = fopen(path, "r");
    if (!of)
        return false;
    char line[160];
    bool any = false;
    while (fgets(line, sizeof(line), of))
        any = ParseSkirmishLine(line, setup) || any;
    fclose(of);
    return any;
}

bool OrderFile::ReadLobbyOptions(const char* path, SimWorld& world)
{
    FILE* of = fopen(path, "r");
    if (!of)
        return false;
    char line[160], id[48], value[48];
    while (fgets(line, sizeof(line), of))
        if (sscanf(line, "lobby %47s %47s", id, value) == 2)
            world.SetLobbyOption(id, value);
    fclose(of);
    return true;
}

// The orders of one net frame in OpenRA's order of issue: per issue tick, the bot's (issued during the
// previous tick) before the order file's (issued before this tick), each in queue / file order.
void OrderFile::Apply(SimWorld& world, long t) const
{
    for (long k = t - 6; k <= t; ++k)
        if (k >= 0 && SimWorld::OrderTick(k) == t)
        {
            world.ApplyBotOrders(t, k);
            ApplyIssued(world, k);
        }
}

void OrderFile::ApplyIssued(SimWorld& world, long k) const
{
    for (size_t i = 0; i < orders_.size(); ++i)
    {
        const Order& o = orders_[i];
        if (o.tick != k)
            continue;
        if (o.name[0] == '@')
        {
            const int player = world.PlayerIndex(o.name + 1);
            if (strncmp(o.verb, "Dev", 3) == 0)
            {
                const int tgt = o.targetId >= 0 ? world.FindActorById(uint32_t(o.targetId)) : o.target;
                // OpenRA.WorldHarness gives the order Target.FromActor(world.GetActorById(id)) when it is issued: an actor
                // not in the world then (a carried unit, one created during that tick) is Target.Invalid, and
                // DeveloperMode ignores the order (order.Target.Type != TargetType.Actor).
                if (o.targetId >= 0 && tgt >= 0 && !world.InWorldAtIssue(tgt, k))
                    continue;
                if (!world.DevOrder(player, o.verb, o.x, tgt))
                    fprintf(stderr, "orders: %s %s refused\n", o.name, o.verb);
                continue;
            }
            const bool ok = strcmp(o.verb, "StartProduction") == 0 ? world.StartProduction(player, o.type, o.x)
                : strcmp(o.verb, "PauseProduction") == 0           ? world.PauseProduction(player, o.type, o.x != 0) // package D
                : strcmp(o.verb, "CancelProduction") == 0          ? (world.CancelProduction(player, o.type, o.x), true)
                : strcmp(o.verb, "PurchaseOrder") == 0             ? world.PurchaseOrder(player, o.type)
                : strcmp(o.verb, "SupportPower") == 0              ? world.SupportPowerOrder(player, o.type, o.y >= 0, CPos::Make(o.x, o.y, 0))
                                                                   : world.PlaceBuilding(player, o.type, CPos::Make(o.x, o.y, 0));
            if (!ok)
                fprintf(stderr, "orders: %s %s %s refused\n", o.name, o.verb, o.type);
            continue;
        }
        const int subject = o.name[0] == '#' ? world.FindActorById(uint32_t(atol(o.name + 1))) : world.FindMapActor(o.name);
        const int target = o.targetId >= 0 ? world.FindActorById(uint32_t(o.targetId)) : o.target;
        bool ok;
        if (strcmp(o.verb, "SetRallyPoint") == 0)
            ok = subject >= 0 && world.SetRallyPoint(subject, CPos::Make(o.x, o.y, 0));
        else if (strcmp(o.verb, "AttackMove") == 0)
            ok = subject >= 0 && world.IssueAttackMoveAt(subject, CPos::Make(o.x, o.y, 0));
        else if (strcmp(o.verb, "PrimaryProducer") == 0)
        {
            ok = subject >= 0;
            if (ok)
                world.SetPrimaryBuilding(subject, !world.IsPrimaryBuilding(world.Actors()[size_t(subject)]));
        }
        else if (strcmp(o.verb, "Sell") == 0)
        {
            ok = subject >= 0;
            if (ok)
                world.Sell(subject);
        }
        else if (strcmp(o.verb, "DeployTransform") == 0) // Transforms' deploy order (the mcv), not queued
            ok = subject >= 0 && world.DeployTransform(subject, false);
        else if (strcmp(o.verb, "CaptureActor") == 0)
            ok = subject >= 0 && target >= 0 && world.IssueCaptureAt(subject, target);
        else if (strcmp(o.verb, "Repair") == 0)
            ok = subject >= 0 && target >= 0 && world.IssueRepairAt(subject, target);
        else if (strcmp(o.verb, "Stop") == 0) // package D: Mobile / AttackBase "Stop"
            ok = subject >= 0 && world.IssueStop(subject);
        else if (strcmp(o.verb, "Scatter") == 0)
            ok = subject >= 0 && world.IssueScatter(subject);
        else if (strcmp(o.verb, "Guard") == 0)
            ok = subject >= 0 && target >= 0 && world.IssueGuard(subject, target);
        // ---- simgaps
        else if (strcmp(o.verb, "PowerDown") == 0) // ToggleConditionOnOrder "PowerDown"
            ok = subject >= 0 && world.IssuePowerDown(subject);
        else if (strcmp(o.verb, "SetUnitStance") == 0) // AutoTarget "SetUnitStance" (o.x: the UnitStance)
            ok = subject >= 0 && world.IssueSetStance(subject, o.x);
        else if (strcmp(o.verb, "ForceAttackCell") == 0) // AttackBase "ForceAttack" on Target.FromCell
            ok = subject >= 0 && world.IssueAttackGround(subject, CPos::Make(o.x, o.y, 0));
        // ---- end simgaps
        // ---- gaps-sim
        else if (strcmp(o.verb, "AttackFrozen") == 0 || strcmp(o.verb, "ForceAttackFrozen") == 0) // Target.FromFrozenActor
            ok = subject >= 0 && target >= 0 && world.IssueAttackFrozen(subject, target, o.verb[0] == 'F');
        else if (strcmp(o.verb, "CaptureFrozen") == 0)
            ok = subject >= 0 && target >= 0 && world.IssueCaptureFrozen(subject, target);
        else if (strcmp(o.verb, "DevLevelUp") == 0)
            ok = subject >= 0 && world.DevLevelUp(subject, o.x);
        // ---- end gaps-sim
        else if (strcmp(o.verb, "RepairBuilding") == 0) // AllyRepair: the owner's repair toggle on that building
        {
            ok = subject >= 0;
            if (ok)
                world.RepairBuilding(subject, world.Actors()[size_t(subject)].ownerIndex);
        }
        else
            ok = subject >= 0 && (o.target >= 0 ? target >= 0 && world.IssueAttackAt(subject, target, strcmp(o.verb, "ForceAttack") == 0)
                                                 : world.IssueMoveAt(subject, CPos::Make(o.x, o.y, 0)));
        if (!ok)
            fprintf(stderr, "orders: no map actor %s for its order\n", o.name);
    }
}

} // namespace openra_port
