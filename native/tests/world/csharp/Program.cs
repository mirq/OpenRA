// WorldHarness -- the real OpenRA world, headless, as the parity reference for the native sim.
//
//   OpenRA.WorldHarness SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]   (from the repository root)
//
// nolua removes the map's LuaScript, so the simulation runs without the mission script (the native
// world's --simworld default; with Lua both run the map's scripts, plan P7). For UserInterface.
// SetMissionText the harness provides a stand-in INGAME_ROOT/MISSION_TEXT label (HeadlessWorld).
//
// Builds the world the way OpenRA's shellmap does (OrderManager over an EchoConnection, the
// client in the map's first playable slot), runs every IWorldLoaded hook that does not need a
// renderer, then per logic frame: TickImmediate, TryTick, World.Tick (Game.LogicTick order).
// ORDERS: "lobby <option id> <value>" lines set lobby options before the world exists (e.g. "lobby difficulty
// hard"); every other line is one order, issued before that tick, as the real UI issues them:
//   "<tick> <map actor name> Move <cell x> <cell y>"
//   "<tick> <map actor name> Attack <target map actor name>" (also ForceAttack: force fire; CaptureActor: Captures; Repair: Repairable)
//   "<tick> <actor> Sell" (SellOrderGenerator), "<tick> <actor> PrimaryProducer"
//   "<tick> <actor> PowerDown", "<tick> <actor> SetUnitStance HoldFire|ReturnFire|Defend|AttackAnything",
//   "<tick> <actor> ForceAttackCell <x> <y>" (simgaps: PowerdownOrderButtonLogic, StanceSelectorLogic, Ctrl-click on terrain)
//   (an actor name "#<ActorID>" names an actor created during the run)
//   "<tick> @<player> StartProduction <actor type> <count>"  (Order.StartProduction on the player
//     actor, queued, as ProductionPaletteWidget does)
//   "<tick> @<player> PurchaseOrder <queue type>"  (PurchaseWidgetLogic: the BulkProductionQueue's delivery)
//   "<tick> @<player> SupportPower <key> [<cell x> <cell y>]"  (a support power's order: key = OrderName)
//   "<tick> @<player> PlaceBuilding <actor type> <cell x> <cell y>"  (PlaceBuildingOrderGenerator:
//     subject the player actor, Target.FromCell(top left), TargetString, ExtraData = the queue's
//     actor (the player actor for ClassicProductionQueue), ExtraLocation (0, 0))
// The trace has one line per tick: "T <tick> <World.SyncHash> <World.SharedRandom.TotalCount>", then
// per actor (ActorID order) "A <id> <type> <owner> <x> <y> <z> <facing> <activity chain> <hp>"
// (hp: IHealth.HP, -1 if none; the chain is empty when idle, so the line has a double space),
// then per player "S <player> <visible cells> <explored cells> <hash of the visible cells>" and per
// frozen actor "F <viewer> <actor id> <Visible> <IsValid> <HP>" (see Write), then
// per player with PlayerResources (World.Players order)
//   "P <player> <Cash> <Resources> <ResourceCapacity> <PowerProvided> <PowerDrained>",
// per item of that player's production queues (trait order, queue order)
//   "Q <player> <queue type> <item> <TotalTime> <RemainingTime> <TotalCost> <RemainingCost> <Done>",
// and per resource cell that changed since the last tick (all non-empty cells at tick 0; row-major)
//   "R <x> <y> <type or -> <density>",
// then the mission script's state (WriteScript): "M <prefix>: <text>", "N <player> <notification>",
// "X <text>", "W <player> <WinState>", "O <player> <id> <type> <required> <state>".
//
// Debug aid: with WORLDHARNESS_RNGLOG=FILE the harness runs World.Tick's body step by step
// (InstrumentedTick, same trace) and logs every actor's trait order plus each step that drew from
// SharedRandom -- how the native world's draw order was established.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using OpenRA.Effects;
using OpenRA.Graphics;
using OpenRA.Network;
using OpenRA.Primitives;
using OpenRA.Traits;

namespace OpenRA.WorldHarness
{
	static class Program
	{
		static int Main(string[] args)
		{
			if (args.Length != 5 && !(args.Length == 6 && args[5] == "nolua"))
			{
				Console.Error.WriteLine("usage: OpenRA.WorldHarness SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]");
				return 2;
			}

			Log.AddChannel("debug", null);
			Log.AddChannel("perf", null);
			Log.AddChannel("lua", null);
			Log.AddChannel("sync", null);
			Log.AddChannel("sound", null); // Sound.Play of a clip the content lacks (the fremen's KILLGUY*.AUD, Atreides 04)
			try
			{
				return Run(args[0], args[1], args[2], int.Parse(args[3]), args[4], args.Length == 6);
			}
			finally
			{
				Log.Dispose();
			}
		}

		static int Run(string supportDir, string mapDir, string ordersPath, int ticks, string outPath, bool noLua)
		{
			var lines = File.ReadAllLines(ordersPath)
				.Select(l => l.Trim()).Where(l => l.Length > 0 && !l.StartsWith('#'))
				.Select(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries)).ToList();

			// "lobby <option id> <value>": a lobby option (e.g. "lobby difficulty hard"), set before the world exists.
			var lobby = lines.Where(o => o[0] == "lobby").ToDictionary(o => o[1], o => o[2]);
			traceImpacts = lines.Any(o => o[0] == "trace-impacts"); // gaps-sim: the "I" lines (explosion sprite effects created per tick)
			// "skirmish map|slot|option|seed ...": a skirmish game (native/engine/skirmish.h), built through OpenRA's own lobby
			// start (HeadlessWorld.CreateSkirmish; MAPDIR is the map's path, "skirmish map" the native name). Always without Lua.
			var skirmish = new HeadlessWorld.SkirmishCs();
			var isSkirmish = lines.Where(o => o[0] == "skirmish").Count(o => skirmish.Parse(o)) > 0;
			var orders = lines.Where(o => o[0] != "lobby" && o[0] != "trace-impacts" && o[0] != "skirmish").ToList();

			var modData = HeadlessWorld.LoadModData(supportDir);
			OrderManager om;
			var world = isSkirmish ? HeadlessWorld.CreateSkirmish(modData, mapDir, skirmish, out om)
				: HeadlessWorld.Create(modData, mapDir, noLua, out om, lobby);
			if (isSkirmish)
				noLua = true;
			var map = world.Map;

			var mapActors = HeadlessWorld.MapActors(world);
			if (!noLua)
				InstallSpeechRecorder(world);
			BotTickSwap.Install(world);

			using var trace = new StreamWriter(outPath);
			var resources = new Dictionary<CPos, (string, int)>();

			// Debug aid: WORLDHARNESS_RNGLOG=FILE runs World.Tick's body step by step and logs which
			// actor / trait / effect drew from World.SharedRandom ("<tick> <what> <actor id> <draws> <Last>").
			var rngPath = Environment.GetEnvironmentVariable("WORLDHARNESS_RNGLOG");
			using var rngLog = rngPath != null ? new StreamWriter(rngPath) : null;
			if (rngLog != null)
				foreach (var a in world.Actors.OrderBy(a => a.ActorID))
					rngLog.WriteLine($"traits {a.ActorID} {a.Info.Name} tick:{string.Join(',', a.TraitsImplementing<ITick>().Select(t => t.GetType().Name))}" +
						$" idle:{string.Join(',', a.TraitsImplementing<INotifyIdle>().Select(t => t.GetType().Name))}" +
						$" becomingIdle:{string.Join(',', Implementing(a, "INotifyBecomingIdle"))}" +
						$" damage:{string.Join(',', Implementing(a, "INotifyDamage"))}" +
						$" killed:{string.Join(',', Implementing(a, "INotifyKilled"))}" +
						$" attack:{string.Join(',', Implementing(a, "INotifyAttack"))}" +
						$" dmgmod:{string.Join(',', Implementing(a, "IDamageModifier"))}" +
						$" speedmod:{string.Join(',', Implementing(a, "ISpeedModifier"))}" +
						$" firepower:{string.Join(',', Implementing(a, "IFirepowerModifier"))}" +
						$" blockmove:{string.Join(',', Implementing(a, "INotifyBlockingMove"))}" +
						$" winstate:{string.Join(',', Implementing(a, "INotifyWinStateChanged"))}" +
						$" objectives:{string.Join(',', Implementing(a, "INotifyObjectivesUpdated"))}" +
						$" removed:{string.Join(',', Implementing(a, "INotifyRemovedFromWorld"))}" +
						$" added:{string.Join(',', Implementing(a, "INotifyAddedToWorld"))}");
			var issuedFor = -1;
			for (var tick = 0; tick < ticks;)
			{
				// Once per tick: TryTick may refuse a few times while the order frame is not ready.
				foreach (var o in orders.Where(o => issuedFor != tick && int.Parse(o[0]) == tick))
				{
					if (o[1].StartsWith('@'))
					{
						var player = world.Players.First(p => p.InternalName == o[1][1..]).PlayerActor;
						if (o[2] == "StartProduction")
							world.IssueOrder(Order.StartProduction(player, o[3], int.Parse(o[4])));
						else if (o[2] == "PauseProduction") // ProductionPaletteWidget: Order.PauseProduction(queue actor, item, hold)
							world.IssueOrder(Order.PauseProduction(player, o[3], int.Parse(o[4]) != 0));
						else if (o[2] == "CancelProduction")
							world.IssueOrder(Order.CancelProduction(player, o[3], int.Parse(o[4])));
						else if (o[2] == "PurchaseOrder") // PurchaseWidgetLogic (the starport's Purchase button)
							world.IssueOrder(new Order("PurchaseOrder", player, false) { TargetString = o[3] });
						else if (o[2] == "SupportPower") // SupportPowerManager: ProduceActorPower's order (no target), SelectGenericPowerTarget's
							world.IssueOrder(o.Length > 5 ? new Order(o[3], player, Target.FromCell(world, new CPos(int.Parse(o[4]), int.Parse(o[5]))), false) { SuppressVisualFeedback = true }
								: new Order(o[3], player, false));
						else if (o[2].StartsWith("Dev", StringComparison.Ordinal)) // DeveloperMode.Orders (the campaign rules enable the trait)
						{
							if (o[2] == "DevPlayerExperience") // gaps-sim: the trace then has a "Y" line for the player
								experienceTraced.Add(o[1][1..]);
							// "@<player> DevKill|DevHeal|DevDispose <actor>": a target actor; the others: an optional ExtraData (cash)
							var devTarget = o[2] is "DevKill" or "DevHeal" or "DevDispose";
							var devActor = devTarget ? (o[3].StartsWith('#') ? world.GetActorById(uint.Parse(o[3][1..])) : mapActors[o[3]]) : null;
							world.IssueOrder(devTarget ? new Order(o[2], player, Target.FromActor(devActor), false) { TargetString = "" }
								: new Order(o[2], player, false) { ExtraData = o.Length > 3 ? (uint)int.Parse(o[3]) : 0 });
						}
						else if (o[2] == "PlaceBuilding")
							world.IssueOrder(new Order(world.Map.Rules.Actors[o[3]].TraitInfos<TraitInfo>().Any(t => t.GetType().Name == "LineBuildInfo") ? "LineBuild" : "PlaceBuilding", player, // PlaceBuildingOrderGenerator: walls send LineBuild
								 Target.FromCell(world, new CPos(int.Parse(o[4]), int.Parse(o[5]))), false)
							{
								TargetString = o[3],
								ExtraData = player.ActorID,
								ExtraLocation = new CPos(0, 0),
								SuppressVisualFeedback = true
							});
						else
							throw new InvalidDataException("unknown player order " + o[2]);
						continue;
					}

					// "#<ActorID>" names an actor created during the run (a delivered harvester, a husk).
					Actor ActorRef(string n) => n.StartsWith('#') ? world.GetActorById(uint.Parse(n[1..])) : mapActors[n];
					var subject = ActorRef(o[1]);
					if (o[2] == "RepairBuilding") // RepairOrderGenerator: the local player's order on the building
					{
						world.IssueOrder(new Order("RepairBuilding", subject.Owner.PlayerActor, Target.FromActor(subject), false));
						continue;
					}

					if (o[2] is "PrimaryProducer" or "Sell" or "DeployTransform" or "Stop" or "Scatter")
					{
						// PrimaryBuilding's deploy order / SellOrderGenerator's order / Transforms' deploy order (no target)
						world.IssueOrder(new Order(o[2], subject, false));
						continue;
					}

					// ---- simgaps: PowerDown (PowerdownOrderButtonLogic's order: ToggleConditionOnOrder), SetUnitStance <name>
					// (StanceSelectorLogic: ExtraData = the UnitStance), ForceAttackCell <x> <y> (AttackOrderTargeter.CanTargetLocation
					// with Ctrl: "ForceAttack" on Target.FromCell)
					if (o[2] == "PowerDown")
					{
						world.IssueOrder(new Order("PowerDown", subject, false));
						continue;
					}

					if (o[2] == "SetUnitStance")
					{
						var stances = new[] { "HoldFire", "ReturnFire", "Defend", "AttackAnything" };
						world.IssueOrder(new Order("SetUnitStance", subject, false) { ExtraData = (uint)Array.IndexOf(stances, o[3]) });
						continue;
					}

					if (o[2] == "ForceAttackCell")
					{
						world.IssueOrder(new Order("ForceAttack", subject, Target.FromCell(world, new CPos(int.Parse(o[3]), int.Parse(o[4]))), false));
						continue;
					}
					// ---- end simgaps
					// ---- gaps-sim: "<actor> DevLevelUp [levels]" (GainsExperience.ResolveOrder)
					if (o[2] == "DevLevelUp")
					{
						world.IssueOrder(new Order("DevLevelUp", subject, false) { ExtraData = o.Length > 3 ? (uint)int.Parse(o[3]) : 0 });
						continue;
					}
					// "<actor> AttackFrozen|ForceAttackFrozen|CaptureFrozen <target>": the order's target is the subject owner's
					// FrozenActor of the target actor (Target.FromFrozenActor; Order.FromID is null without one: the harness stops)
					if (o[2] is "AttackFrozen" or "ForceAttackFrozen" or "CaptureFrozen")
					{
						var frozen = subject.Owner.FrozenActorLayer.FromID(ActorRef(o[3]).ActorID)
							?? throw new InvalidDataException("no frozen actor of " + o[3] + " for " + subject.Owner.InternalName);
						world.IssueOrder(new Order(o[2] == "CaptureFrozen" ? "CaptureActor" : o[2] == "AttackFrozen" ? "Attack" : "ForceAttack",
							subject, Target.FromFrozenActor(frozen), false));
						continue;
					}
					// ---- end gaps-sim

					// "SetRallyPoint <x> <y>" (RallyPoint, not force-set) goes through the cell-target branch.
					var target = o[2] is "Attack" or "ForceAttack" or "CaptureActor" or "Repair" or "Guard" ? Target.FromActor(ActorRef(o[3]))
						: Target.FromCell(world, new CPos(int.Parse(o[3]), int.Parse(o[4])));
					world.IssueOrder(new Order(o[2], subject, target, false));
				}

				issuedFor = tick;
				// Debug aid (ai-economy): WORLDHARNESS_BUILDABLE=TICK lists every production queue's BuildableItems() in that tick (stderr).
				if (Environment.GetEnvironmentVariable("WORLDHARNESS_BUILDABLE") is string bt && int.Parse(bt) == tick)
					foreach (var pl in world.Players)
						foreach (dynamic q in pl.PlayerActor.TraitsImplementing<ITick>().Where(x => x.GetType().Name.EndsWith("ProductionQueue", StringComparison.Ordinal)))
							Console.Error.WriteLine($"BUILDABLE {tick} {pl.InternalName} {q.Info.Type}: {string.Join(' ', ((IEnumerable<ActorInfo>)q.BuildableItems()).Select(a => a.Name))}");
				// Debug aid (ai-economy): WORLDHARNESS_BINS=TICK:PLAYER lists HarvesterBotModule's avoidance bins (10-cell radius) as it sees them.
				if (Environment.GetEnvironmentVariable("WORLDHARNESS_BINS") is string bb && bb.Split(':') is var bp && int.Parse(bp[0]) == tick)
				{
					var who = world.Players.First(p => p.InternalName == bp[1]);
					for (var by = 0; by < 6; by++)
						for (var bx = 0; bx < 6; bx++)
						{
							var r = WDist.FromCells(10);
							var vec = new WVec(r, r, WDist.Zero);
							var origin = world.Map.CenterOfCell(new CPos(bx * 10 + 5, by * 10 + 5));
							var threats = world.ActorMap.ActorsInBox(origin - vec, origin + vec).Where(u => !u.IsDead && who.RelationshipWith(u.Owner) == PlayerRelationship.Enemy).Select(u => u.ActorID + ":" + u.Info.Name).ToList();
							if (threats.Count > 0)
								Console.Error.WriteLine($"BIN {tick} {bx} {by} {threats.Count} {string.Join(',', threats)}");
						}
				}
				om.TickImmediate();
				if (!om.TryTick())
					continue;
				// ScreenShaker (ShakeScreenWarhead: the Death Hand) only scrolls the viewport, which the headless
				// world lacks: its effects are dropped before each tick.
				var shaker = world.WorldActor.TraitsImplementing<ITick>().FirstOrDefault(t => t.GetType().Name == "ScreenShaker");
				if (shaker != null)
					((System.Collections.IList)shaker.GetType().GetField("shakeEffects", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(shaker)).Clear();
				if (rngLog != null)
					InstrumentedTick(world, rngLog, tick);
				else
					world.Tick();
				Write(trace, world, tick++, resources);
			}

			Console.WriteLine($"worldharness: {ticks} ticks of {map.Title}, {world.Actors.Count()} actors, last sync {world.SyncHash()}");
			return 0;
		}

		// Trait class names of `a` implementing the interface `name` (mod interfaces are reached by name).
		static string Implementing(Actor a, string name) =>
			string.Join(',', a.TraitsImplementing<object>().Where(t => t.GetType().GetInterfaces().Any(i => i.Name == name)).Select(t => t.GetType().Name));

		// World.Tick (not paused, no save game), one step at a time.
		static void InstrumentedTick(World world, StreamWriter log, int tick)
		{
			var rng = world.SharedRandom;
			void Step(string what, uint id, Action a)
			{
				var before = rng.TotalCount;
				var pre = State(world.GetActorById(id));
				var act = Tree(world.GetActorById(id)?.CurrentActivity);
				a();
				if (rng.TotalCount != before || (tick < 4 && id == 7))
					log.WriteLine($"{tick} {what} {id} {rng.TotalCount - before} {rng.Last} {act} [{pre}] ->{State(world.GetActorById(id))}");
			}

			// The activity tree: Name(children)>Next (ChildActivity is protected: reflection).
			static string Tree(Activities.Activity act)
			{
				var s = "";
				for (; act != null; act = act.NextActivity)
				{
					var child = (Activities.Activity)typeof(Activities.Activity).GetProperty("ChildActivity",
						BindingFlags.Instance | BindingFlags.NonPublic).GetValue(act);
					s += (s.Length > 0 ? ">" : "") + act.GetType().Name + (child != null ? "(" + Tree(child) + ")" : "");
				}

				return s;
			}

			static string State(Actor a)
			{
				if (a == null || a.Disposed)
					return "";
				var s = "";
				foreach (var t in a.TraitsImplementing<object>().Where(t => t.GetType().Name is "WithInfantryBody" or "AutoTarget"))
					foreach (var f in new[] { "state", "idleDelay", "idleSequence", "nextScanTime" })
					{
						var fi = t.GetType().GetField(f, BindingFlags.Instance | BindingFlags.NonPublic);
						if (fi != null)
							s += $" {f}={fi.GetValue(t)}";
					}

				return s;
			}

			typeof(World).GetProperty("WorldTick").SetValue(world, world.WorldTick + 1);
			foreach (var a in world.Actors.ToList())
				Step("actor", a.ActorID, a.Tick);
			foreach (var tp in world.ActorsWithTrait<ITick>().ToList())
				if (!tp.Actor.Disposed)
					Step(tp.Trait.GetType().Name, tp.Actor.ActorID, () => tp.Trait.Tick(tp.Actor));
			var effects = (List<IEffect>)typeof(World).GetField("effects", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(world);
			foreach (var e in effects.ToList())
				Step("effect:" + e.GetType().Name, 0, () => e.Tick(world));
			var frameEnd = (Queue<Action<World>>)typeof(World).GetField("frameEndActions", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(world);
			while (frameEnd.Count != 0)
			{
				var f = frameEnd.Dequeue();
				Step("frameend", 0, () => f(world));
			}
		}

		static bool traceImpacts; // gaps-sim
		static HashSet<object> knownSpriteEffects = [];
		static readonly HashSet<string> experienceTraced = []; // gaps-sim: players that were given DevPlayerExperience

		static void Write(StreamWriter t, World world, int tick, Dictionary<CPos, (string Type, int Density)> resources)
		{
			t.WriteLine($"T {tick} {world.SyncHash()} {world.SharedRandom.TotalCount}");

			// Debug aid: WORLDHARNESS_MISSILES=FROM-TO writes every Missile's state to stderr in those ticks (not compared):
			// "MS <tick> <source actor> <ticks> <pos> <hFacing> <vFacing> <speed> <state> <targetPosition> <offset> <lockOn>".
			// Debug aid: WORLDHARNESS_WATCH=ID:FROM-TO writes one actor's activity tree, Mobile.MoveResult and IsBlocking
			// to stderr in those ticks ("WA <tick> <tree> <MoveResult> <IsBlocking>", not compared).
			var watch = Environment.GetEnvironmentVariable("WORLDHARNESS_WATCH");
			if (watch != null)
			{
				var wr = watch.Split(':', '-');
				var wa = world.GetActorById(uint.Parse(wr[0]));
				if (wa != null && tick >= int.Parse(wr[1]) && tick <= int.Parse(wr[2]))
				{
					static string WTree(Activities.Activity act)
					{
						var s = "";
						for (; act != null; act = act.NextActivity)
						{
							var child = (Activities.Activity)typeof(Activities.Activity).GetProperty("ChildActivity", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(act);
							s += (s.Length > 0 ? ">" : "") + act.GetType().Name + (child != null ? "(" + WTree(child) + ")" : "");
						}

						return s;
					}

					var mob = wa.TraitsImplementing<object>().FirstOrDefault(t => t.GetType().Name == "Mobile");
					object P(string n) => mob?.GetType().GetProperty(n).GetValue(mob);
					var mv = "";
					for (var act = wa.CurrentActivity; act != null;)
					{
						if (act.GetType().Name == "MoveOntoAndTurn")
						{
							var adjacent = act.GetType().BaseType.BaseType; // MoveAdjacentTo
							mv += $" lvtl={adjacent.GetField("lastVisibleTargetLocation", BindingFlags.Instance | BindingFlags.NonPublic)?.GetValue(act)}" +
								$" target={adjacent.GetProperty("Target", BindingFlags.Instance | BindingFlags.NonPublic)?.GetValue(act)}";
						}

						if (act.GetType().Name == "Move")
						{
							object MF(string n) => act.GetType().GetField(n, BindingFlags.Instance | BindingFlags.NonPublic).GetValue(act);
							var path = (System.Collections.IList)MF("path");
							mv += $" move#{act.GetHashCode()} hasWaited={MF("hasWaited")} wait={MF("waitTicksRemaining")} path={path?.Count} next={(path != null && path.Count > 0 ? path[path.Count - 1] : null)} dest={MF("destination")}";
							break;
						}

						act = (Activities.Activity)typeof(Activities.Activity).GetProperty("ChildActivity", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(act);
					}

					Console.Error.WriteLine($"WA {tick} {WTree(wa.CurrentActivity)} {P("MoveResult")} {P("IsBlocking")} from={P("FromCell")} to={P("ToCell")}{mv}");
				}
			}

			var ms = Environment.GetEnvironmentVariable("WORLDHARNESS_MISSILES");
			if (ms != null && tick >= int.Parse(ms.Split('-')[0]) && tick <= int.Parse(ms.Split('-')[1]))
				foreach (var e in world.Effects.Where(e => e.GetType().Name == "Missile"))
				{
					object F(string n) => e.GetType().GetField(n, BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Public).GetValue(e);
					var args = (OpenRA.GameRules.ProjectileArgs)F("args");
					Console.Error.WriteLine($"MS {tick} {args.SourceActor.ActorID} {F("ticks")} {F("pos")} {F("hFacing")} {F("vFacing")} {F("speed")} {F("state")} {F("targetPosition")} {F("offset")} {F("lockOn")}");
				}
			foreach (var a in world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null).OrderBy(a => a.ActorID))
			{
				var p = a.CenterPosition;
				var facing = a.TraitOrDefault<IFacing>()?.Facing.Angle ?? -1;
				var chain = new List<string>();
				for (var act = a.CurrentActivity; act != null; act = act.NextActivity)
					chain.Add(act.GetType().Name);
				var hp = a.TraitOrDefault<IHealth>()?.HP ?? -1;
				t.WriteLine($"A {a.ActorID} {a.Info.Name} {a.Owner.InternalName} {p.X} {p.Y} {p.Z} {facing} {string.Join('>', chain)} {hp}");
				SeenActors.Add(a.ActorID);
				foreach (dynamic tu in a.TraitsImplementing<ISync>().Where(x => x.GetType().Name == "Turreted")) // Atreides 04: Turreted.LocalOrientation
					t.WriteLine($"U {a.ActorID} {(int)tu.LocalOrientation.Yaw.Angle}");
			}

			// Per player (World.Players order): Shroud.IsVisible / IsExplored over the map bounds and an
			// FNV-1a hash of the visible cells' indices (v * MapSize.Width + u, row-major); then per frozen
			// actor (FrozenActorLayer.FromID, actor ID order) its Visible, IsValid and HP.
			var map = world.Map;
			foreach (var pl in world.Players)
			{
				int visible = 0, explored = 0;
				var hash = 2166136261u;
				for (var v = map.Bounds.Top; v < map.Bounds.Bottom; v++)
					for (var u = map.Bounds.Left; u < map.Bounds.Right; u++)
					{
						var puv = new PPos(u, v);
						if (pl.Shroud.IsExplored(puv))
							explored++;
						if (pl.Shroud.IsVisible(puv))
						{
							visible++;
							hash = (hash ^ (uint)(v * map.MapSize.Width + u)) * 16777619u;
						}
					}

				t.WriteLine($"S {pl.InternalName} {visible} {explored} {hash}");

				// Debug aid: WORLDHARNESS_CELLS=1 also lists the visible cells ("V <player> u,v ...", not compared).
				if (Environment.GetEnvironmentVariable("WORLDHARNESS_CELLS") != null)
				{
					var cells = new List<string>();
					for (var v = map.Bounds.Top; v < map.Bounds.Bottom; v++)
						for (var u = map.Bounds.Left; u < map.Bounds.Right; u++)
							if (pl.Shroud.IsVisible(new PPos(u, v)))
								cells.Add($"{u},{v}");
					t.WriteLine($"V {pl.InternalName} {string.Join(' ', cells)}");

					// ... and the shroud sources: "VS <player> <actor id or the key's type> <type> <cell count> <first cell>"
					var sources = (System.Collections.IDictionary)typeof(Shroud).GetField("sources",
						System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic).GetValue(pl.Shroud);
					foreach (System.Collections.DictionaryEntry kv in sources)
					{
						var owner = world.Actors.Concat(world.ActorsWithTrait<IOccupySpace>().Select(p => p.Actor)).FirstOrDefault(a => a.TraitsImplementing<object>().Contains(kv.Key));
						var src = kv.Value;
						var srcType = src.GetType().GetProperty("Type").GetValue(src);
						var pc = (PPos[])src.GetType().GetProperty("ProjectedCells").GetValue(src);
						t.WriteLine($"VS {pl.InternalName} {(owner != null ? owner.ActorID + ":" + owner.Info.Name : kv.Key.GetType().Name)} {srcType} {pc.Length} {string.Join(" ", pc.Select(c => c.U + "," + c.V))}");
					}
				}
			}

			foreach (var pl in world.Players)
				foreach (var id in SeenActors)
				{
					var fa = pl.FrozenActorLayer?.FromID(id);
					if (fa != null)
						t.WriteLine($"F {pl.InternalName} {id} {(fa.Visible ? 1 : 0)} {(fa.IsValid ? 1 : 0)} {(fa.IsValid ? fa.HP : -1)}");
				}

			// Mod traits are reached by name (only OpenRA.Game is referenced).
			foreach (var pl in world.Players)
			{
				dynamic pr = pl.PlayerActor.TraitsImplementing<ISync>().FirstOrDefault(x => x.GetType().Name == "PlayerResources");
				if (pr == null)
					continue;
				dynamic pm = pl.PlayerActor.TraitsImplementing<ISync>().FirstOrDefault(x => x.GetType().Name == "PowerManager");
				t.WriteLine($"P {pl.InternalName} {pr.Cash} {pr.Resources} {pr.ResourceCapacity} {(pm != null ? pm.PowerProvided : -1)} {(pm != null ? pm.PowerDrained : -1)}");
				foreach (dynamic q in pl.PlayerActor.TraitsImplementing<ITick>().Where(x => x.GetType().Name.EndsWith("ProductionQueue", StringComparison.Ordinal)))
					foreach (var item in q.AllQueued())
						t.WriteLine($"Q {pl.InternalName} {q.Info.Type} {item.Item} {item.TotalTime} {item.RemainingTime} {item.TotalCost} {item.RemainingCost} {(item.Done ? 1 : 0)}");
			}

			dynamic layer = world.WorldActor.TraitsImplementing<IWorldLoaded>().First(x => x.GetType().GetInterfaces().Any(i => i.Name == "IResourceLayer"));
			var getResource = ((object)layer).GetType().GetInterfaces().First(i => i.Name == "IResourceLayer").GetMethod("GetResource");
			for (var y = 0; y < map.MapSize.Height; y++)
			{
				for (var x = 0; x < map.MapSize.Width; x++)
				{
					var c = new CPos(x, y);
					dynamic content = getResource.Invoke(layer, new object[] { c });
					var now = ((string)content.Type, (int)content.Density);
					if (!resources.TryGetValue(c, out var old))
						old = (null, 0);
					if (now == old)
						continue;
					resources[c] = now;
					t.WriteLine($"R {x} {y} {now.Item1 ?? "-"} {now.Item2}");
				}
			}

			// BuildableTerrainLayer strength per cell that changed since the last tick ("C <x> <y> <strength>",
			// row-major; concrete laid, damaged by DamagesConcreteWarhead, removed), then per actor with
			// GainsExperience and experience (ActorID order) "E <id> <Experience> <Level>".
			var btl = world.WorldActor.TraitsImplementing<object>().FirstOrDefault(x => x.GetType().Name == "BuildableTerrainLayer");
			if (btl != null)
			{
				dynamic strength = btl.GetType().GetField("strength", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(btl);
				for (var y = 0; y < map.MapSize.Height; y++)
					for (var x = 0; x < map.MapSize.Width; x++)
					{
						var c = new CPos(x, y);
						var now = (int)strength[c];
						if (Concrete.GetValueOrDefault(c) == now)
							continue;
						Concrete[c] = now;
						t.WriteLine($"C {x} {y} {now}");
					}
			}

			foreach (var a in world.Actors.Where(a => a.IsInWorld).OrderBy(a => a.ActorID))
			{
				dynamic ge = a.TraitsImplementing<ISync>().FirstOrDefault(x => x.GetType().Name == "GainsExperience");
				if (ge != null && ge.Experience > 0)
					t.WriteLine($"E {a.ActorID} {ge.Experience} {ge.Level}");
			}

			// gaps-sim: "I <n>": the SpriteEffects (CreateEffectWarhead's explosions; level-up sprites left out) added by this tick, when the
			// order file has a "trace-impacts" line -- compared with the native world's count of the impact events' valid explosion
			// warheads (CreateEffectWarhead.IsValidImpact)
			if (traceImpacts)
			{
				var now = new HashSet<object>(ReferenceEqualityComparer.Instance);
				var added = 0;
				foreach (var e in world.Effects)
					if (e.GetType().Name == "SpriteEffect")
					{
						now.Add(e);
						if (!knownSpriteEffects.Contains(e) && (string)((dynamic)e.GetType().GetField("anim", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic).GetValue(e)).Name == "explosion")
							added++;
					}

				knownSpriteEffects = now;
				if (added > 0)
					t.WriteLine($"I {added}");
			}

			// gaps-sim: "Y <player> <PlayerExperience.Experience>" for the players a DevPlayerExperience order was given to
			foreach (var pl in world.Players.Where(p => experienceTraced.Contains(p.InternalName)))
			{
				dynamic pe = pl.PlayerActor.TraitsImplementing<ISync>().FirstOrDefault(x => x.GetType().Name == "PlayerExperience");
				if (pe != null && pe.Experience != 0)
					t.WriteLine($"Y {pl.InternalName} {pe.Experience}");
			}

			WriteScript(t, world);
		}

		static readonly SortedSet<uint> SeenActors = [];
		static readonly Dictionary<CPos, int> Concrete = [];

		// The mission script's speech notifications (Media.PlaySpeechNotification), recorded by a Lua
		// stand-in for the Media table that forwards every member to the real one. The sandbox has no
		// setmetatable, so the members are copied by name. Speech is not part of the simulation
		// (Sound plays it for the local player only); the script's calls are.
		static dynamic luaRuntime;

		static void InstallSpeechRecorder(World world)
		{
			var lua = world.WorldActor.TraitsImplementing<IWorldLoaded>().FirstOrDefault(t => t.GetType().Name == "LuaScript");
			if (lua == null)
				return;
			var context = lua.GetType().GetField("Context").GetValue(lua);
			luaRuntime = context.GetType().GetField("runtime", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(context);
			var members = Game.ModData.ObjectCreator.FindType("MediaGlobal")
				.GetMethods(BindingFlags.Public | BindingFlags.Instance | BindingFlags.DeclaredOnly).Select(m => m.Name).Distinct();
			var copy = string.Join("", members.Where(m => m != "PlaySpeechNotification").Select(m => $"{m} = M.{m}, "));
			using var r = luaRuntime.DoString("HarnessSpeech = {} local M = Media Media = { " + copy +
				"PlaySpeechNotification = function(p, n) table.insert(HarnessSpeech, (p and p.InternalName or '-') .. ' ' .. tostring(n)) return M.PlaySpeechNotification(p, n) end }");
		}

		static string TakeSpeech()
		{
			if (luaRuntime == null)
				return "";
			using var r = luaRuntime.DoString("local t = HarnessSpeech HarnessSpeech = {} return table.concat(t, '\\n')");
			return r[0].ToString();
		}

		static int messagesSeen;
		static string missionText = "";

		// Script-visible state that no actor line shows, appended to each tick's block (all ticks, also
		// nolua): "M <prefix>: <text>" per mission-pool text notification added since the last tick
		// (Media.DisplayMessage), "N <player> <notification>" per speech notification of the script,
		// "X <text>" when the mission text (UserInterface.SetMissionText) changed, then per player with
		// objectives (World.Players order) "W <player> <WinState>" and per objective
		// "O <player> <id> <type> <required 0/1> <state>".
		static void WriteScript(StreamWriter t, World world)
		{
			var notes = TextNotificationsManager.Notifications;
			for (; messagesSeen < notes.Count; messagesSeen++)
				if (notes[messagesSeen].Pool == TextNotificationPool.Mission)
					t.WriteLine($"M {notes[messagesSeen].Prefix}: {notes[messagesSeen].Text}");

			foreach (var n in TakeSpeech().Split('\n', StringSplitOptions.RemoveEmptyEntries))
				t.WriteLine($"N {n}");

			var getText = (Func<string>)HeadlessWorld.MissionText?.GetType().GetField("GetText").GetValue(HeadlessWorld.MissionText);
			var text = getText?.Invoke() ?? "";
			if (text != missionText)
				t.WriteLine($"X {missionText = text}");

			foreach (var pl in world.Players)
			{
				dynamic mo = pl.PlayerActor.TraitsImplementing<ISync>().FirstOrDefault(x => x.GetType().Name == "MissionObjectives");
				if (mo == null || !pl.HasObjectives)
					continue;
				t.WriteLine($"W {pl.InternalName} {pl.WinState}");
				var id = 0;
				foreach (var o in mo.Objectives)
					t.WriteLine($"O {pl.InternalName} {id++} {o.Type} {(o.Required ? 1 : 0)} {o.State}");
			}
		}
	}

	// Bot modules draw from World.LocalRandom, which OpenRA seeds from the clock and shares with cosmetic
	// code (sound variants, explosion sequences, smoke): a bot's choices are not reproducible. The harness
	// gives every IBotTick module of an active ModularBot its own stream, MersenneTwister(BotSeed), in place
	// of World.LocalRandom while the module ticks; a module enabled since its last tick first redoes its
	// TraitEnabled with that stream (BaseBuilderBotModule draws its initial delays there). Nothing else
	// changes: the module's code is OpenRA's. The native world follows the same rule (SimWorld::botRandom_).
	public class BotTickSwap : DispatchProxy
	{
		public const int BotSeed = 0;
		static readonly OpenRA.Support.MersenneTwister BotRandom = new(BotSeed);
		static readonly FieldInfo LocalRandom = typeof(World).GetField("LocalRandom");

		object inner;
		Actor self;
		bool wasEnabled;

		public static void Install(World world)
		{
			foreach (var p in world.Players.Where(p => p.IsBot))
				foreach (var bot in p.PlayerActor.TraitsImplementing<object>().Where(t => t.GetType().Name == "ModularBot"))
				{
					var field = bot.GetType().GetField("tickModules", BindingFlags.Instance | BindingFlags.NonPublic);
					if (field.GetValue(bot) is not Array modules)
						continue; // not activated
					var type = modules.GetType().GetElementType();
					var off = HeadlessWorld.BotOff ?? []; // ai-economy: lobby "botoff" removes modules (a bot package's test aid)
					var kept = new List<object>();
					for (var i = 0; i < modules.Length; i++)
					{
						if (HeadlessWorld.IsBotOff(modules.GetValue(i).GetType().Name))
							continue;
						var proxy = (BotTickSwap)Create(type, typeof(BotTickSwap));
						proxy.inner = modules.GetValue(i);
						proxy.self = p.PlayerActor;
						kept.Add(proxy);
					}

					var filtered = Array.CreateInstance(type, kept.Count);
					for (var i = 0; i < kept.Count; i++)
						filtered.SetValue(kept[i], i);
					field.SetValue(bot, filtered);
					var responseField = bot.GetType().GetField("attackResponseModules", BindingFlags.Instance | BindingFlags.NonPublic);
					if (responseField.GetValue(bot) is Array responders)
					{
						var responderKept = responders.Cast<object>().Where(r => !HeadlessWorld.IsBotOff(r.GetType().Name)).ToList();
						var responderArray = Array.CreateInstance(responders.GetType().GetElementType(), responderKept.Count);
						for (var i = 0; i < responderKept.Count; i++)
							responderArray.SetValue(responderKept[i], i);
						responseField.SetValue(bot, responderArray);
					}
				}
		}

		// IBotTick.BotTick(IBot), called by ModularBot.Tick for every module (the proxy is never disabled).
		protected override object Invoke(MethodInfo method, object[] args)
		{
			if (inner is IDisabledTrait d && d.IsTraitDisabled)
			{
				wasEnabled = false;
				return null;
			}

			var world = self.World;
			var keep = world.LocalRandom;
			LocalRandom.SetValue(world, BotRandom);
			try
			{
				if (!wasEnabled)
					inner.GetType().GetMethod("TraitEnabled", BindingFlags.Instance | BindingFlags.NonPublic)?.Invoke(inner, [self]);
				wasEnabled = true;
				var result = method.Invoke(inner, args);

				// Debug aid: WORLDHARNESS_BOTLOG=1 lists the bot's queued orders and its stream's draw count (stderr).
				if (Environment.GetEnvironmentVariable("WORLDHARNESS_BOTLOG") != null)
				{
					var queue = (Queue<Order>)args[0].GetType().GetField("orders", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(args[0]);
					Console.Error.WriteLine($"bot: tick {world.WorldTick} draws {BotRandom.TotalCount} queued " +
						string.Join(" | ", queue.Select(o => $"{o.OrderString} {o.Subject?.ActorID} {o.TargetString} {(o.Target.Type == TargetType.Terrain ? world.Map.CellContaining(o.Target.CenterPosition).ToString() : "")}")));
				}

				return result;
			}
			finally
			{
				LocalRandom.SetValue(world, keep);
			}
		}
	}
}
