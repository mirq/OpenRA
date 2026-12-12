// engine/orderfile.h -- OpenRA.WorldHarness order files: read once, applied before each tick.
//   "<tick> <map actor> Move <x> <y>", "<tick> <map actor> Attack|ForceAttack <target map actor>",
//   "<tick> @<player> StartProduction <type> <count>" (every queue that builds the type),
//   "<tick> @<player> PlaceBuilding <type> <x> <y>", "<tick> <building> SetRallyPoint <x> <y>",
//   "<tick> <building> PrimaryProducer" (toggles PrimaryBuilding), "<tick> <unit> AttackMove <x> <y>"
//   (an actor name "#<ActorID>" names an actor created during the run: a delivered harvester, a husk)
//   "<tick> @<player> DevGiveCash|DevGiveCashAll|DevAll [amount]", "@<player> DevFastBuild|DevFastCharge|DevEnableTech|DevUnlimitedPower|
//   DevBuildAnywhere|DevGiveExploration|DevResetExploration" (toggles), "@<player> DevKill|DevHeal|DevDispose <actor>": DeveloperMode
//   "<tick> <actor> PowerDown", "<tick> <actor> SetUnitStance <HoldFire|ReturnFire|Defend|AttackAnything>",
//   "<tick> <actor> ForceAttackCell <x> <y>" (simgaps, engine/simgaps.cpp)
//   "lobby <option id> <value>" (no tick): a lobby option, e.g. "lobby difficulty hard" (ReadLobbyOptions)
// An order given at <tick> takes effect at SimWorld::OrderTick(<tick>), as in the harness. Used by
// --simworld (parity traces) and by the game's --replay (a parity order file played on screen).
#ifndef OPENRA_NATIVE_ENGINE_ORDERFILE_H
#define OPENRA_NATIVE_ENGINE_ORDERFILE_H

#include <stddef.h>
#include <vector>

namespace openra_port {

class SimWorld;
struct SkirmishSetup;

class OrderFile
{
public:
    // Reads `path`; map actor names are resolved against `world` (loaded). False if unreadable.
    bool Load(const char* path, const SimWorld& world);
    // Adds one order line to the list (interactive controllers: --simworld --interactive); false if not an order.
    bool AddLine(const char* line, const SimWorld& world);
    // Issues the orders that take effect at tick `t` (call right before SimWorld::Tick), the bot's included.
    void Apply(SimWorld& world, long t) const;
    // "lobby <option id> <value>" lines (e.g. "lobby difficulty hard"): SimWorld::SetLobbyOption for each.
    // Call after SimWorld::Load, before StartScript.
    static bool ReadLobbyOptions(const char* path, SimWorld& world);
    // "skirmish map|seed|option|slot ..." lines (engine/skirmish.h) into `setup`; true if the file has any.
    static bool ReadSkirmish(const char* path, SkirmishSetup* setup);
    size_t Count() const { return orders_.size(); }

private:
    void ApplyIssued(SimWorld& world, long issued) const;
    struct Order { long tick; char name[48]; char verb[24]; char type[48]; int x, y; int target; long targetId; };
    std::vector<Order> orders_;
};

} // namespace openra_port

#endif
