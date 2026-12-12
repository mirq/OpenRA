# Skirmish AI: shared infrastructure for the bot packages (A done, B / C hook in)

Code: `native/engine/bot.cpp` (registry, ModularBot, BaseBuilder), `botmods.cpp` (UnitBuilder, McvManager, ResourceMap, Harvester), `botsquad.cpp` (package B
stubs), `botsupport.cpp` (package C stubs), `bot_members.inc` (SimWorld's bot members), `botkit.h` (LINQ semantics), `botval.*` (BOT3 value tree).
Pack: `PackBuilder/D2kBot3.cs` (`bot3`, format in its header). C# reference: `OpenRA.Mods.Common/Traits/Player/ModularBot.cs`, `Traits/BotModules`.

## How a module runs
* The registry `botMods_` = the player actor's IBot* traits in trait order (BOT3). `BotKind` per module; `BotMod::info` is the module's whole Info tree
  (`BotVal`: `Int("SquadSize", 8)`, `Strs("ProtectionTypes", &v)`, `StrIntPairs("UnitsToBuild", &v)`, lists / objects for the SupportPower decisions:
  `Field("Decisions")->items[i].Field("Considerations")...`). Parse your module's info once in `LoadBot3` (add a branch next to the other kinds and a typed
  info vector in `bot_members.inc`), state per (player, module) next to `botUnitState_`.
* `BotTick(player)`: for every enabled IBotTick module in order: `was` false -> `BotTraitEnabled` (the TraitEnabled draws; harness = `BotTickSwap`), then
  `BotModuleTick`. Package B / C: fill `SquadTraitEnabled / SquadTick`, `SupportTraitEnabled / SupportTick` (botsquad.cpp / botsupport.cpp; a module not ported
  aborts with a message). `botoff` (skirmish option, e.g. `Squad+Support+BuildingRepair`) removes modules from the bots in BOTH the harness and the native
  world: the fixtures of package A use it, B / C remove their prefix from it.
* Orders: `BotQueueOrder(player, BOT_*, actor)` returns the BotOrder to fill (`cell`, `target`, `group`, `queued`, `text`); ModularBot issues ceil(n/5)
  per tick; `ApplyBotOrders` resolves them at `OrderTick(issued)` (Subject dead -> dropped, as UnitOrders.ResolveOrder). Kinds: START / PLACE / CANCEL / RALLY
  (BaseBuilder), MOVE, DEPLOY, HARVEST, DOCK, ATTACKMOVE (`group` = GroupedActors, `cell`), STOP, ATTACK (`target`), REPAIR (`target` = the building),
  SUPPORT (`text` = the power's key, `cell`).
* Notifications: `BotRespondToAttack` (Health.InflictDamage, after the victim's own INotifyDamage) calls `SquadRespond` / `RepairRespond` for those modules
  with the damage states (`DamageStateOf` bits); `BotPositionsUpdated(player, cell, defense)` reaches `SquadPositions`; `BotUpdatedIdleBaseUnits(player, n)` feeds
  UnitBuilder; `UnitBuilderRequest / UnitBuilderRequested` are IBotRequestUnitProduction; `BotPauseUnitProduction` is BaseBuilder's.
* Random draws: only from `botRandom_` and in the C# order (see the LINQ kit in `botkit.h`; `BotShuffle` consumes lazily). RespondToAttack runs outside the
  harness' BotTickSwap (World.LocalRandom is the clock-seeded one there): a module that draws in RespondToAttack cannot be parity-tested as is (HarvesterBot /
  BaseBuilder do not draw there).
* Dictionaries / sets whose enumeration order decides something: `DotNetSet` (ActorIndex), `DotNetDict` (HarvesterBot's dictionaries); see botkit.h.

## Testing a package
`native/tests/world/skirmish_ai_runner.sh native/tests/world/orders-skirmish-ai-<x>.txt <ticks>`: builds the map's skirmish pack (PackBuilder d2kskirmish, cached),
runs the C# harness (csref.sh) and the native world, `compare_world.py`. Debug: `WORLDHARNESS_BOTLOG=1` (stderr, every module tick: `bot: tick T draws N queued
...`), native `--botlog` + `SIMWORLD_LOG=file`; diff the two (tick, draws) sequences to find the first module that drew differently.
