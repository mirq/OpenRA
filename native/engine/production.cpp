// engine/production.cpp -- units leaving their factory (SimWorld members).
//   OpenRA.Mods.Common/Traits/Player/ClassicProductionQueue.cs (BuildUnit), Player/ProductionQueue.cs
//   (the OnComplete frame end task, CancelProduction), Traits/Production.cs (Produce, SelectExit,
//   CanUseExit, DoProduction), Traits/Buildings/Exit.cs (RandomExitOrDefault, NearestExitOrDefault),
//   Traits/Buildings/RallyPoint.cs, Traits/Buildings/PrimaryBuilding.cs, Util.Shuffle,
//   Traits/Mobile.cs (CenterPositionInit, LeaveProductionActivity, ReturnToCellActivity, LocalMove),
//   Traits/World/ActorMap.cs (FreeSubCell).
#include "simworld.h"

#include <algorithm>

#include "ecoact.h"
#include "log.h"
#include "../script/mission.h"

namespace openra_port {

namespace {

bool Has(const std::vector<std::string>& v, const std::string& s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s)
            return true;
    return false;
}

} // namespace

bool SimWorld::IsPrimaryBuilding(const Actor& a) const { return a.isPrimary; }

// PrimaryBuilding.SetPrimaryProducer (the UI's "PrimaryProducer" order toggles it).
void SimWorld::SetPrimaryBuilding(int index, bool primary)
{
    Actor& self = actors_[size_t(index)];
    const EcoInfo& e = EcoOf(self);
    if (!e.primaryBuilding)
        return;
    self.isPrimary = primary;
    if (!primary)
        return;
    // Cancel existing primaries of the same queues (ProductionQueues is never empty: PackBuilder).
    for (size_t q = 0; q < e.primaryQueues.size(); ++q)
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            Actor& b = actors_[i];
            if (int(i) == index || b.ownerIndex != self.ownerIndex || !b.isPrimary || b.eco < 0 || Disposed(b))
                continue;
            if (Has(EcoOf(b).produces, e.primaryQueues[q]))
                SetPrimaryBuilding(int(i), false);
        }
}

// RallyPoint.ResolveOrder "SetRallyPoint" (not queued: the path becomes this one cell).
bool SimWorld::SetRallyPoint(int index, CPos cell)
{
    if (index < 0 || index >= int(actors_.size()) || actors_[size_t(index)].eco < 0 || !EcoOf(actors_[size_t(index)]).rallyPoint)
        return false;
    Actor& a = actors_[size_t(index)];
    a.rallyPath.assign(1, cell);
    return true;
}

// The ProductionItem's OnComplete frame end task for a unit (ProductionQueue.ResolveOrder's lambda):
// nothing when the done item has gone meanwhile, else ClassicProductionQueue.BuildUnit.
void SimWorld::BuildUnitTask(int player, int queue, int tmpl)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    bool any = false;
    for (size_t i = 0; i < q.queue.size() && !any; ++i)
        any = q.queue[i].done && q.queue[i].tmpl == tmpl;
    if (any && q.bulk)
        BulkBuildUnit(player, queue, tmpl); // the starport (starport.cpp)
    else if (any)
        BuildUnit(player, queue, tmpl);
}

// ClassicProductionQueue.BuildUnit: the producers (enabled Production of the queue's type) by
// IsPrimaryBuilding, then ActorID, both descending; the first that produces ends the item.
bool SimWorld::BuildUnit(int player, int queue, int tmpl)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    std::vector<int> producers;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex == player && a.inWorld && a.eco >= 0 && Has(EcoOf(a).produces, q.type))
            producers.push_back(int(i));
    }
    struct Order
    {
        const SimWorld* w;
        bool operator()(int x, int y) const
        {
            const Actor& a = w->actors_[size_t(x)];
            const Actor& b = w->actors_[size_t(y)];
            if (a.isPrimary != b.isPrimary)
                return a.isPrimary;
            return a.id > b.id;
        }
    };
    Order order = { this };
    std::stable_sort(producers.begin(), producers.end(), order);

    for (size_t k = 0; k < producers.size(); ++k)
    {
        // No Production trait is paused in the supported rules (PackBuilder).
        if (Produce(producers[k], tmpl, q.type.c_str(), player))
        {
            for (size_t i = 0; i < q.queue.size(); ++i)
                if (q.queue[i].done && q.queue[i].tmpl == tmpl)
                {
                    q.queue.erase(q.queue.begin() + long(i)); // EndProduction (not Infinite)
                    break;
                }
            return true;
        }
    }

    if (producers.empty())
    {
        // CancelProduction(unit, 1): the last item of that type, refunded
        for (int i = int(q.queue.size()) - 1; i >= 0; --i)
            if (q.queue[size_t(i)].tmpl == tmpl)
            {
                RefundItem(player, q.queue[size_t(i)]);
                q.queue.erase(q.queue.begin() + i);
                break;
            }
    }
    return false;
}

// Production.CanUseExit: NotifyBlocker on the exit cell, then MobileInfo.CanEnterCell(world, self,
// cell, FullCell, ignoreActor: self) for the producee's locomotor.
bool SimWorld::CanUseExit(Actor& factory, int tmpl, const EcoExit& exit)
{
    const CPos cell = factory.cell + exit.exitCell;
    NotifyBlocker(factory, cell);
    const int mt = templateMobileType_[size_t(tmpl)];
    if (mt < 0)
        return true;
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(mt)].locomotor)];
    if (!InMap(cell) || l.cost[CellIndex(cell)] == kUnreachableCellCost)
        return false;
    const CellCache cache = UpdateCellBlocking(l.world, map_, cell, l.sharesCell, subCellCount_);
    return !IsBlockedForEntrySub(l.world, map_, cache, cell, map_.Get(factory.mapSlot), BLOCK_ALL, factory.mapSlot, 0, false);
}

// Production.Produce: SelectExit, then DoProduction.
bool SimWorld::Produce(int factoryIndex, int tmpl, const char* type, int player)
{
    const int chosen = SelectExit(factoryIndex, tmpl, type);
    const EcoInfo& fe = EcoOf(actors_[size_t(factoryIndex)]);
    // exit != null || self.OccupiesSpace == null || !producee.HasTraitInfo<IOccupySpaceInfo>()
    if (chosen < 0 && !fe.noSpace && !ecoInfo_[size_t(templateEcoBase_ + tmpl)].noSpace)
        return false;
    DoProduction(factoryIndex, tmpl, chosen < 0 ? NULL : &fe.exits[size_t(chosen)], type, player);
    return true;
}

// Production.SelectExit (RallyPoint path empty: RandomExitOrDefault, else NearestExitOrDefault to the first rally
// cell) with CanUseExit; the exit's index, -1: none.
int SimWorld::SelectExit(int factoryIndex, int tmpl, const char* type)
{
    Actor& factory = actors_[size_t(factoryIndex)];
    const EcoInfo& fe = EcoOf(factory);
    // Exits(actor, productionType): none unless in the world and not disposed
    std::vector<int> exits;
    if (factory.inWorld && !factory.disposing)
        for (size_t k = 0; k < fe.exits.size(); ++k)
            if (!type || fe.exits[k].types.empty() || Has(fe.exits[k].types, type))
                exits.push_back(int(k));

    int chosen = -1;
    if (factory.rallyPath.empty())
    {
        // RandomExitOrDefault: per Priority group (first-appearance order), a lazy Fisher-Yates shuffle
        // with SharedRandom, the first exit CanUseExit accepts.
        std::vector<int> groups;
        for (size_t k = 0; k < exits.size(); ++k)
            if (std::find(groups.begin(), groups.end(), fe.exits[size_t(exits[k])].priority) == groups.end())
                groups.push_back(fe.exits[size_t(exits[k])].priority);
        for (size_t g = 0; g < groups.size() && chosen < 0; ++g)
        {
            std::vector<int> items;
            for (size_t k = 0; k < exits.size(); ++k)
                if (fe.exits[size_t(exits[k])].priority == groups[g])
                    items.push_back(exits[k]);
            for (size_t i = 0; i < items.size() && chosen < 0; ++i)
            {
                if (i + 1 < items.size())
                {
                    const int j = sharedRandom_.Next(int(items.size() - i));
                    std::swap(items[i], items[i + size_t(j)]);
                }
                if (CanUseExit(factory, tmpl, fe.exits[size_t(items[i])]))
                    chosen = items[i];
            }
        }
    }
    else
    {
        // NearestExitOrDefault(CenterOfCell(Path[0])): Priority descending, then distance (stable)
        const WPos to = CenterOfCell(factory.rallyPath[0]);
        std::vector<int> items(exits);
        for (size_t i = 1; i < items.size(); ++i)
            for (size_t j = i; j > 0; --j)
            {
                const EcoExit& a = fe.exits[size_t(items[j - 1])];
                const EcoExit& b = fe.exits[size_t(items[j])];
                const int64_t da = WPos::Diff(CenterOfCell(factory.cell + a.exitCell), to).LengthSquared();
                const int64_t db = WPos::Diff(CenterOfCell(factory.cell + b.exitCell), to).LengthSquared();
                if (b.priority > a.priority || (b.priority == a.priority && db < da))
                    std::swap(items[j - 1], items[j]);
                else
                    break;
            }
        for (size_t i = 0; i < items.size() && chosen < 0; ++i)
            if (CanUseExit(factory, tmpl, fe.exits[size_t(items[i])]))
                chosen = items[i];
    }

    return chosen;
}

// ProductionProperties.Produce's WaitFor: every Production trait (one per actor here) tries
// Produce(self, actorInfo, productionType ?? BuildAtProductionType (both null), inits, 0).
bool ScriptProduceActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    return w.ScriptProduce(self.index, tmpl_);
}

bool SimWorld::ScriptProduce(int factory, int tmpl)
{
    // shortcut: a disabled / paused Production trait or a Reservable factory is not modelled (PackBuilder
    // refuses paused ones; the campaign's factories have no Reservable).
    return Produce(factory, tmpl, NULL, actors_[size_t(factory)].ownerIndex);
}

// Production.DoProduction: the inits, then a frame end task creates the unit.
void SimWorld::DoProduction(int factoryIndex, int tmpl, const EcoExit* exitp, const char* type, int player)
{
    const Actor& factory = actors_[size_t(factoryIndex)];
    if (!exitp)
    {
        // No exit: only the owner / faction inits (an upgrade, no IOccupySpace).
        PendingUnit u;
        u.factory = factoryIndex;
        u.tmpl = tmpl;
        u.owner = player;
        u.cell = CPos::Make(0, 0, 0);
        u.spawn = WPos::Make(0, 0, 0);
        u.facing = -1;
        u.delay = 0;
        u.noExit = true;
        u.hasType = type != NULL;
        u.type = type ? type : "";
        pendingUnits_.push_back(u);
        QueueFrameTask(FT_PRODUCE, factoryIndex, int(pendingUnits_.size()) - 1);
        return;
    }
    const EcoExit& exit = *exitp;
    const CPos cell = factory.cell + exit.exitCell;
    const WPos spawn = WPos::Add(factory.pos, exit.spawnOffset);
    const WPos to = CenterOfCell(cell);
    int facing = exit.facing;
    if (facing < 0)
    {
        const WVec delta = WPos::Diff(to, spawn);
        facing = delta.HorizontalLengthSquared() == 0 ? ecoInfo_[size_t(templateEcoBase_ + tmpl)].initialFacing : delta.Yaw().angle;
    }
    PendingUnit u;
    u.factory = factoryIndex;
    u.tmpl = tmpl;
    u.owner = player;
    u.cell = cell;
    u.spawn = spawn;
    u.facing = facing;
    u.delay = exit.exitDelay;
    u.rally = factory.rallyPath.empty() ? std::vector<CPos>(1, cell) : factory.rallyPath;
    u.noExit = false;
    u.hasType = type != NULL;
    u.type = type ? type : "";
    pendingUnits_.push_back(u);
    QueueFrameTask(FT_PRODUCE, factoryIndex, int(pendingUnits_.size()) - 1);
}

// DoProduction's frame end task: World.CreateActor (LocationInit, CenterPositionInit, FacingInit,
// CreationActivityDelayInit, RallyPointInit; added to the world), then the factory's INotifyProduction
// and every INotifyOtherProduction (the mission script's triggers).
void SimWorld::ProduceTask(int pending)
{
    const PendingUnit u = pendingUnits_[size_t(pending)];
    const int idx = u.noExit ? CreateActor(u.tmpl, u.owner, u.cell, false, u.spawn, -1)
                             : CreateActor(u.tmpl, u.owner, u.cell, true, u.spawn, u.facing, true);
    Actor& a = actors_[size_t(idx)];
    if (a.mobileType >= 0)
    {
        // Mobile's constructor: CenterPositionInit -> SetCenterPosition (not yet in the world), oldPos;
        // returnToCellOnCreation. ICreationActivity: LeaveProductionActivity before World.Add.
        a.pos = u.spawn;
        a.oldPos = u.spawn;
        // Actor.Initialize: INotifyCreated first (Harvester.Created: SearchOnCreation queues
        // FindAndDeliverResources), then the creation activity is inserted in front of it.
        Activity* created = EcoOf(a).harvester ? Own(a, new FindAndDeliverResourcesActivity()) : NULL;
        a.current = Own(a, new LeaveProductionActivity(u.delay, u.rally));
        if (created)
            a.current->Queue(created);
    }
    AddToWorld(idx);
    if (script_)
        script_->OnProduced(actors_[size_t(u.factory)].isDead ? -1 : u.factory, idx, u.hasType ? u.type.c_str() : NULL, u.factory);
    if (pendingUnits_.size() == size_t(pending) + 1)
        pendingUnits_.clear();
}

// ActorMap.FreeSubCell(cell, preferred, a => a != self)
int SimWorld::FreeSubCell(CPos cell, int preferred, int self) const
{
    if (!InMap(cell))
        return preferred != SUBCELL_ANY ? preferred : 1;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(cell, &ids, &subs);
    struct Any
    {
        static bool At(const std::vector<uint32_t>& ids, const std::vector<int>& subs, int sub, uint32_t self)
        {
            const bool always = sub == SUBCELL_FULL || sub == SUBCELL_ANY;
            for (size_t k = 0; k < ids.size(); ++k)
                if ((always || subs[k] == sub || subs[k] == SUBCELL_FULL) && ids[k] != self)
                    return true;
            return false;
        }
    };
    const uint32_t slot = self >= 0 ? actors_[size_t(self)].mapSlot : 0; // self < 0: no actor excluded
    if (preferred != SUBCELL_ANY && !Any::At(ids, subs, preferred, slot))
        return preferred;
    if (ids.empty())
        return defaultSubCell_;
    for (int i = 1; i < subCellCount_; ++i)
        if (i != preferred && !Any::At(ids, subs, i, slot))
            return i;
    return SUBCELL_INVALID;
}

// ---------------------------------------------------------------- RepairableBuilding.cs

void SimWorld::RepairBuilding(int index, int player)
{
    Actor& self = actors_[size_t(index)];
    if (self.eco < 0 || !EcoOf(self).repairable || Relationship(self.ownerIndex, player) != 4) // AppearsFriendlyTo
        return;
    for (size_t i = 0; i < self.repairers.size(); ++i)
        if (self.repairers[i] == player)
        {
            self.repairers.erase(self.repairers.begin() + long(i)); // the RepairCondition: no simulation effect
            return;
        }
    if (int(self.repairers.size()) >= int(EcoOf(self).repairBonuses.size()) - 1)
        return;
    self.repairers.push_back(player);
}

// RepairableBuildingProperties.StartBuildingRepairs: only when the player is not repairing yet.
void SimWorld::StartBuildingRepairs(int index, int player)
{
    const Actor& self = actors_[size_t(index)];
    if (std::find(self.repairers.begin(), self.repairers.end(), player) == self.repairers.end())
        RepairBuilding(index, player);
}

// RepairableBuilding.Tick (never disabled: PackBuilder)
void SimWorld::RepairTick(Actor& a)
{
    const EcoInfo& e = EcoOf(a);
    if (a.repairTicks != 0)
    {
        --a.repairTicks;
        return;
    }
    // Repairers.RemoveAll(isNotActiveAlly): decided players, players no longer allied
    for (size_t i = 0; i < a.repairers.size();)
    {
        const int p = a.repairers[i];
        const bool decided = WinStateOf(p) != 0;
        if (decided || Relationship(a.ownerIndex, p) != 4)
            a.repairers.erase(a.repairers.begin() + long(i));
        else
            ++i;
    }
    if (a.repairers.empty())
    {
        a.repairActive = false;
        return;
    }
    const int maxHp = MaxHp(a);
    const int hpToRepair = e.repairStep < maxHp - a.hp ? e.repairStep : maxHp - a.hp;
    int64_t c = int64_t(hpToRepair) * e.repairPercent * e.sellValue / (int64_t(maxHp) * 100);
    const int cost = int(c) > 1 ? int(c) : 1;
    int active = 0;
    for (size_t i = 0; i < a.repairers.size(); ++i)
        if (TakeCash(a.repairers[i], cost))
            ++active;
    a.repairActive = active > 0;
    if (!a.repairActive)
    {
        a.repairTicks = 1;
        return;
    }
    InflictDamage(a, a.index, -(hpToRepair * e.repairBonuses[size_t(active - 1)] / 100), 0);
    if (a.hp == maxHp) // DamageState.Undamaged (PlayerExperience: no simulation effect here)
    {
        a.repairers.clear();
        a.repairActive = false;
        return;
    }
    a.repairTicks = e.repairInterval;
}

void SimWorld::ScriptKill(int index)
{
    Actor& a = actors_[size_t(index)];
    InflictDamage(a, index, MaxHp(a), 0, true);
}

// ---------------------------------------------------------------- Cargo.cs

// Cargo.Load (before Created's frame end task: no notifications yet)
void SimWorld::CargoLoad(int transport, int passenger)
{
    Actor& t = actors_[size_t(transport)];
    t.passengers.push_back(passenger);
    if (t.cargoInitialised)
    {
        Actor& p = actors_[size_t(passenger)];
        p.transport = transport;
        if (p.current == NULL && p.mobileType >= 0)
            QueueActivity(p, true, Own(p, new ReturnToCellActivity(0, false)));
    }
}

void SimWorld::QueueCargoInit(int transport) { QueueFrameTask(FT_CARGO_INIT, transport, 0); }

// Cargo.CurrentAdjacentCells: Util.AdjacentCells(Target.FromActor(self)) minus the location
// (the aircraft's one targetable position: its CenterPosition).
void SimWorld::CargoAdjacentCells(const Actor& t, std::vector<CPos>* out) const
{
    out->clear();
    const CPos c = CellContaining(t.pos);
    const int dx[9] = { 0, -1, 1, 0, 0, -1, 1, -1, 1 };
    const int dy[9] = { 0, 0, 0, -1, 1, -1, -1, 1, 1 };
    for (int i = 0; i < 9; ++i)
    {
        const CPos n = CPos::Make(c.X() + dx[i], c.Y() + dy[i], 0);
        if (n.bits != t.cell.bits)
            out->push_back(n);
    }
}

// Cargo.CanUnload(None): not empty, the aircraft can land here, a passenger can enter an adjacent cell.
bool SimWorld::CargoCanUnload(Actor& t)
{
    if (t.passengers.empty())
        return false;
    if (EcoOf(t).aircraft && !CanLand(t, t.cell, false))
        return false;
    std::vector<CPos> cells;
    CargoAdjacentCells(t, &cells);
    for (size_t c = 0; c < cells.size(); ++c)
        for (size_t i = 0; i < t.passengers.size(); ++i)
        {
            const Actor& p = actors_[size_t(t.passengers[i])];
            if (!p.isDead && p.mobileType >= 0 && CanEnterCell(p, cells[c], BLOCK_NONE))
                return true;
        }
    return false;
}

// Cargo.Unload(self): the last passenger out, facing the transport's facing + PassengerFacing.
int SimWorld::CargoUnload(Actor& t)
{
    const int p = t.passengers.back();
    t.passengers.pop_back();
    Actor& a = actors_[size_t(p)];
    if (t.facing >= 0 && a.facing >= 0)
        a.facing = (t.facing + EcoOf(t).passengerFacing) & 1023;
    a.transport = -1; // INotifyExitedCargo: Passenger's cargo conditions only
    return p;
}

void SimWorld::QueueUnloaded(int passenger, CPos cell, int sub, WPos spawn)
{
    FrameTask t;
    t.kind = FT_UNLOADED;
    t.actor = passenger;
    t.arg = sub;
    t.cell = cell;
    t.pos = spawn;
    t.owner = t.facing = -1;
    t.speed = 0;
    frameTasks_.push_back(t);
}

void UnloadCargoActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    // destination = Target.FromCell(self.Location); the aircraft lands there (within the range)
    if (w.EcoOf(self).aircraft)
    {
        QueueChild(w.Own(self, new LandActivity(self.cell, range_)));
        takeOffAfterUnload_ = !w.AtLandAltitude(self);
    }
    QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).beforeUnload, true)));
}

bool UnloadCargoActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling() || self.passengers.empty())
        return true;
    const EcoInfo& e = w.EcoOf(self);
    if (w.CargoCanUnload(self))
    {
        if (delayBetweenUnloads_ > 0)
        {
            delayBetweenUnloads_--;
            return false;
        }
        delayBetweenUnloads_ = e.betweenUnload;
        const int passenger = self.passengers.back(); // Peek
        const WPos spawn = self.pos;
        // ChooseExitSubCell: CurrentAdjacentCells shuffled (lazy Fisher-Yates), the first with a free sub-cell
        std::vector<CPos> cells;
        w.CargoAdjacentCells(self, &cells);
        int found = -1, sub = SimWorld::SUBCELL_INVALID;
        for (size_t i = 0; i < cells.size() && found < 0; ++i)
        {
            if (i + 1 < cells.size())
            {
                const int j = w.SharedRandom().Next(int(cells.size() - i));
                const CPos tmp = cells[i];
                cells[i] = cells[i + size_t(j)];
                cells[i + size_t(j)] = tmp;
            }
            sub = w.GetAvailableSubCell(w.ActorAt(passenger), cells[i], SimWorld::SUBCELL_ANY, BLOCK_ALL);
            if (sub != SimWorld::SUBCELL_INVALID)
                found = int(i);
        }
        if (found < 0)
        {
            // self.NotifyBlocker(BlockedExitCells(actor)): the adjacent cells blocked only by transient actors
            // (CanEnterCell All != None, lazily per cell), then wait 10 ticks (found by 03a hard).
            std::vector<CPos> adjacent;
            w.CargoAdjacentCells(self, &adjacent);
            SimActor& p = w.ActorAt(passenger);
            for (size_t i = 0; i < adjacent.size(); ++i)
                if (w.CanEnterCell(p, adjacent[i], BLOCK_ALL) != w.CanEnterCell(p, adjacent[i], BLOCK_NONE))
                    w.NotifyBlocker(self, adjacent[i]);
            QueueChild(w.Own(self, new WaitActivity(10, true)));
            return false;
        }
        w.CargoUnload(self);
        w.QueueUnloaded(passenger, cells[size_t(found)], sub, spawn);
    }
    if (!w.CargoCanUnload(self)) // unloadAll
    {
        if (e.afterUnload > 0)
            QueueChild(w.Own(self, new WaitActivity(e.afterUnload, false)));
        if (takeOffAfterUnload_)
            QueueChild(w.Own(self, new TakeOffActivity()));
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- Crates/Crate.cs + crate actions

// GiveUnitCrateAction.GetSuitableCells: the 3x3 cells around `near` the unit's info can enter (with the
// crate as `self`) and that a path (Immovable) might reach from `near`.
void SimWorld::CrateSuitableCells(const Actor& crate, CPos near, int locomotor, std::vector<CPos>* out)
{
    out->clear();
    if (locomotor < 0)
    {
        LogLine("simworld: a crate gives a unit without Mobile (not ported)");
        SimAbort();
    }
    const Locomotor& l = locomotors_[size_t(locomotor)];
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j)
        {
            const CPos cell = CPos::Make(near.X() + i, near.Y() + j, 0);
            if (!InMap(cell) || l.cost[CellIndex(cell)] == kUnreachableCellCost) // MobileInfo.CanEnterCell
                continue;
            const CellCache cache = UpdateCellBlocking(l.world, map_, cell, l.sharesCell, subCellCount_);
            if (IsBlockedForEntrySub(l.world, map_, cache, cell, map_.Get(crate.mapSlot), BLOCK_ALL, 0, 0, false))
                continue;
            if (!l.hpfImmovable || !l.hpfImmovable->PathExists(cell, near)) // PathMightExistForLocomotorBlockedByImmovable
                continue;
            out->push_back(cell);
        }
}

// GiveUnitCrateAction.CanGiveTo
bool SimWorld::CrateCanGiveTo(const Actor& crate, const CrateAction& c, const Actor& collector)
{
    if (script_ && script_->players_[size_t(collector.ownerIndex)].nonCombatant)
        return false;
    if (skActive_ && !skCombatant_[size_t(collector.ownerIndex)]) // GiveUnitCrateAction.CanGiveTo: NonCombatant owners
        return false;
    if (!(c.factionPlayers & (uint32_t(1) << collector.ownerIndex)))
        return false;
    std::vector<CPos> cells;
    for (size_t u = 0; u < c.units.size(); ++u)
    {
        CrateSuitableCells(crate, collector.cell, c.unitLocomotors[u], &cells);
        if (cells.empty())
            return false;
    }
    return true;
}

// CrateAction.GetSelectionSharesOuter -> GetSelectionShares
int SimWorld::CrateShares(const Actor& crate, const CrateAction& c, const Actor& collector)
{
    if (!c.enabled || worldTick_ < c.timeDelay)
        return 0;
    for (size_t i = 0; i < c.excluded.size(); ++i)
        if (c.excluded[i] == collector.type)
            return 0;
    if (!c.prerequisites.empty() && !PlayerHasPrerequisites(collector.ownerIndex, c.prerequisites))
        return 0;
    switch (c.kind)
    {
    case 1: // GiveCash
    {
        const EcoPlayer& p = players_[size_t(collector.ownerIndex)];
        return c.amount < 0 && p.cash + p.resources == 0 ? 0 : c.shares;
    }
    case 7: // HideMapCrateAction.GetSelectionShares: none while the explored map option is on
        return skActive_ && skExplored_ ? 0 : c.shares;
    case 3: // LevelUp: GainsExperience.CanGainLevel
        return collector.eco >= 0 && collector.level < int(UnitOf(collector).required.size()) ? c.shares : 0;
    case 4:
        return CrateCanGiveTo(crate, c, collector) ? c.shares : 0;
    case 5: // GiveBaseBuilder
    {
        if (!CrateCanGiveTo(crate, c, collector))
            return 0;
        bool hasBase = false; // ActorsHavingTrait<BaseBuilding>: not disposed
        for (size_t i = 0; i < actors_.size() && !hasBase; ++i)
            hasBase = actors_[i].ownerIndex == collector.ownerIndex && !Disposed(actors_[i]) && CombatOf(actors_[i]).baseBuilding;
        return hasBase ? c.shares : c.noBaseShares;
    }
    default:
        return c.shares;
    }
}

// Crate.OnCrushInner: disposed (frame end), then a weighted SharedRandom choice of the actions.
void SimWorld::CrateCrush(Actor& crate, Actor& collector)
{
    if (crate.crateCollected)
        return;
    QueueFrameTask(FT_REMOVE, crate.index, 0); // self.Dispose()
    crate.crateCollected = true;
    const std::vector<CrateAction>& actions = CombatOf(crate).crateActions;
    if (actions.empty())
        return;
    std::vector<int> shares;
    int total = 0;
    for (size_t i = 0; i < actions.size(); ++i)
    {
        shares.push_back(CrateShares(crate, actions[i], collector));
        total += shares.back();
    }
    int n = sharedRandom_.Next(total);
    for (size_t i = 0; i < actions.size(); ++i)
    {
        if (n >= shares[i])
        {
            n -= shares[i];
            continue;
        }
        const CrateAction& c = actions[i];
        if (c.kind == 1)
            QueueFrameTask(FT_CRATE_CASH, collector.ownerIndex, c.amount);
        else if (c.kind == 2)
            WeaponImpact(c.weapon, collector.pos, collector.index); // ExplodeCrateAction
        else if (c.kind == 7)
        {
            // HideMapCrateAction.Activate: Shroud.ResetExploration of the collector's owner (or its allies) at once
            for (size_t p = 0; p < shroud_.size(); ++p)
                if (c.includeAllies ? (Relationship(collector.ownerIndex, int(p)) & 4) != 0 : int(p) == collector.ownerIndex)
                    ResetExploration(int(p));
        }
        else if (c.kind == 6)
        {
            // RevealMapCrateAction.Activate: Shroud.ExploreAll of the collector's owner (or its allies) at once
            for (size_t p = 0; p < shroud_.size(); ++p)
                if (c.includeAllies ? (Relationship(collector.ownerIndex, int(p)) & 4) != 0 : int(p) == collector.ownerIndex)
                    ExploreAll(int(p));
        }
        else if (c.kind == 3)
        {
            // FindActorsInCircle(crate, Range): the collector's own units that can gain a level, at most
            // MaxExtraCollectors, then the collector.
            std::vector<int> found;
            FindActorsInCircle(crate.pos, c.range, &found);
            int taken = 0;
            for (size_t k = 0; k < found.size(); ++k)
            {
                const Actor& r = actors_[size_t(found[k])];
                if (found[k] == collector.index || r.ownerIndex != collector.ownerIndex || r.eco < 0 ||
                    r.level >= int(UnitOf(r).required.size()))
                    continue;
                if (c.maxExtra > -1 && taken >= c.maxExtra)
                    break;
                ++taken;
                QueueFrameTask(FT_CRATE_LEVEL, found[k], c.levels);
            }
            QueueFrameTask(FT_CRATE_LEVEL, collector.index, c.levels);
        }
        else
        {
            PendingCrate pc;
            pc.crate = crate.index;
            pc.action = int(i);
            pendingCrates_.push_back(pc);
            QueueFrameTask(FT_CRATE_UNITS, collector.index, int(pendingCrates_.size()) - 1);
        }
        return; // base.Activate: sounds, notifications, the sprite effect (no simulation effect)
    }
}

// GiveUnitCrateAction.Activate's frame end task: per unit a random suitable cell near the collector,
// the unit created there (LocationInit, the collector's owner) and IPositionable.SetPosition with a free
// sub-cell (crushing what lies beneath).
void SimWorld::CrateGiveUnits(int collector, int pending)
{
    const PendingCrate pc = pendingCrates_[size_t(pending)];
    const CrateAction c = CombatOf(actors_[size_t(pc.crate)]).crateActions[size_t(pc.action)];
    std::vector<CPos> cells;
    for (size_t u = 0; u < c.units.size(); ++u)
    {
        CrateSuitableCells(actors_[size_t(pc.crate)], actors_[size_t(collector)].cell, c.unitLocomotors[u], &cells);
        if (cells.empty())
            continue;
        if (c.units[u] == 255) // shortcut: e.g. GiveBaseBuilder's mcv (only chosen without a base): add a template then
        {
            LogLine("simworld: a crate gives a unit type that is not exported (not modelled)");
            if (!skActive_)
                SimAbort();
            continue; // skirmish: the thumper crate (its deploy is not ported) gives nothing instead of ending the game -- a deviation from OpenRA
        }
        const CPos location = cells[size_t(sharedRandom_.Next(int(cells.size())))]; // RandomOrDefault
        const int idx = CreateActor(c.units[u], actors_[size_t(collector)].ownerIndex, location, false, WPos::Make(0, 0, 0), -1, true);
        AddToWorld(idx);
        Actor& a = actors_[size_t(idx)];
        SetPosition(a, location, GetAvailableSubCell(a, location, SUBCELL_ANY, BLOCK_ALL));
    }
}

// ---------------------------------------------------------------- activities (Mobile.cs)

void LeaveProductionActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    // ReturnToCell is queued first (it intercepts a cancellation); then attack-moves to the rally cells.
    QueueChild(w.Own(self, new ReturnToCellActivity(delay_, true)));
    for (size_t i = 0; i < rally_.size(); ++i)
        QueueChild(w.Own(self, new AttackMoveActivity(w, self, rally_[i], 1)));
}

bool ReturnToCellActivity::Tick(SimWorld& w, SimActor& self)
{
    const WPos pos = self.pos;
    const CPos cell = self.toCell;
    int sub = self.toSub;
    if (recalculateSubCell_)
        sub = w.SharesCell(self) ? w.FreeSubCell(cell, sub, self.index) : SimWorld::SUBCELL_FULL;
    if (sub == SimWorld::SUBCELL_INVALID)
        sub = w.DefaultSubCell();

    w.SetPosition(self, cell, sub); // reserves the exit cell
    w.SetCenterPosition(self, pos);
    if (delay_ > 0)
        QueueChild(w.Own(self, new WaitActivity(delay_, true)));

    // Mobile.LocalMove(self, pos, CenterOfSubCell(cell, sub)): a Drag over (to - from).Length / speed ticks
    const WPos to = WPos::Add(CenterOfCell(cell), w.OffsetOfSubCell(sub));
    const int speed = w.MovementSpeedForCell(self, self.cell);
    const int length = speed > 0 ? WPos::Diff(to, pos).Length() / speed : 0;
    const WVec delta = WPos::Diff(to, pos);
    const int facing = delta.HorizontalLengthSquared() != 0 ? delta.Yaw().angle : self.facing;
    QueueChild(w.Own(self, new DragActivity(pos, to, length, facing)));
    return true;
}

// ---------------------------------------------------------------- Traits/Transforms.cs, Activities/Transform.cs

// Transforms.CanDeploy: no building to become: true; else World.CanPlaceBuilding(Location + Offset, ignoring self)
bool SimWorld::CanDeployTransform(int index) const
{
    const Actor& a = actors_[size_t(index)];
    const EcoInfo& e = EcoOf(a);
    if (e.transformTmpl == 255 || !TemplateEco(e.transformTmpl).isBuilding)
        return true;
    return CanPlaceBuildingAt(e.transformTmpl, a.cell + e.transformOffset, index);
}

// Transforms.DeployTransform(queued): TransformProperties.Deploy (queued) / the "DeployTransform" order.
bool SimWorld::DeployTransform(int index, bool queued)
{
    Actor& a = actors_[size_t(index)];
    if (a.eco < 0 || !EcoOf(a).hasTransform)
        return false;
    if (!queued && !CanDeployTransform(index))
    {
        LogLine("simworld: DeployTransform of %s %lu where it cannot deploy (ClearBlockersOrders, not ported)", a.type.c_str(),
                (unsigned long)a.id);
        SimAbort();
    }
    QueueActivity(a, queued, Own(a, new TransformActivity(EcoOf(a).transformFacing)));
    return true;
}

void TransformActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.facing < 0) // IFacingInfo (the Husk has one)
        return;
    if (self.facing != facing_ && self.mobileType < 0)
    {
        LogLine("simworld: a Transform turning a non-mobile actor (not ported)");
        SimAbort();
    }
    QueueChild(w.Own(self, new TurnActivity(WAngle::Make(facing_))));
}

// Transform.Tick: CanDeploy (prevent deployment in bogus locations), no INotifyTransform, no make animation
// (PackBuilder): DoTransform's frame end task.
bool TransformActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    if (!w.CanDeployTransform(self.index))
        return true;
    w.QueueFrameTask(SimWorld::FT_TRANSFORM, self.index, 0);
    return true;
}

// DoTransform's frame end task: Dispose, then CreateActor(IntoActor, Location + Offset, Owner, Facing,
// HealthInit(HP * 100 / MaxHP)); the new actor's WithMakeAnimation (Created) grants its condition.
void SimWorld::TransformTask(int index)
{
    Actor& a = actors_[size_t(index)];
    if (a.isDead || a.disposing)
        return;
    // Prevent deployment in bogus locations: the (finished) Transform is cancelled, nothing else happens
    if (!CanDeployTransform(index))
        return;
    const EcoInfo e = EcoOf(a);
    if (e.transformTmpl == 255)
    {
        LogLine("simworld: Transforms into a type the pack does not have");
        SimAbort();
    }
    const int percent = CombatOf(a).maxHp > 0 ? int(int64_t(a.hp) * 100 / CombatOf(a).maxHp) : 100;
    const int owner = a.ownerIndex;
    const CPos cell = a.cell + e.transformOffset;
    DisposeActor(a);
    const int idx = CreateActor(e.transformTmpl, owner, cell, false, WPos::Make(0, 0, 0), e.transformFacing, true);
    Actor& n = actors_[size_t(idx)];
    if (CombatOf(n).maxHp > 0)
        n.hp = int(int64_t(percent) * CombatOf(n).maxHp / 100); // Health: HealthInit percentage of HP
    const EcoInfo& ne = EcoOf(n);
    if (ne.makePause)
    {
        n.mobilePaused = true; // WithMakeAnimation.Forward: GrantCondition, WithSpriteBody.PlayCustomAnimation(Sequence)
        StartBodyMake(n, BODY_MAKE);
    }
    AddToWorld(idx);
}

} // namespace openra_port

namespace openra_port {

// WithSpriteBody.PlayCustomAnimation(make) / PlayCustomAnimationBackwards (same timing): `kind` runs at its last frame.
void SimWorld::StartBodyMake(Actor& n, int kind)
{
    const EcoInfo& ne = EcoOf(n);
    n.body.hasTickFunc = true;
    n.body.then = true;
    n.body.frame = 0;
    n.body.length = ne.makeLength;
    n.body.tick = ne.makeTick;
    n.body.timeUntilNextFrame = ne.makeTick;
    n.bodyAfter = NULL;
    n.bodyAfterKind = kind;
}

} // namespace openra_port
