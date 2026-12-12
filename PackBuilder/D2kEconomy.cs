// D2kEconomy -- what the native world needs for plan P6 (economy and base building), read from the
// REAL OpenRA world at tick 0 (resolved traits and infos, never re-parsed YAML): player cash and
// power, the Building production queue and its items, the tech-tree prerequisites, every actor's
// building / power / storage state, the resource layer, terrain costs per locomotor (concrete and
// spice change cell terrain), and "templates" for the actor types the native world may create
// (the buildings the player can build, the refinery's harvester and its carryall, the spice bloom).
// Template combat records live in the "combat" entry (D2kCombat, CMB2).
//
// Anything the native sim does not model is a hard error, as in D2kCombat.
//
// "economy" ECO10 (ECO10: + the support powers after ProductionBulkAirdrop; ECO9: + the BulkProductionQueue among the queues (a u8 bulk flag + its fields), ProductionBulkAirdrop after the bulk locomotors; ECO8: + the bulk queues' locomotors after Produces; ECO7: + make animation of buildings, Sellable; ECO6: + the Aircraft carrier fields and AutoCarryable; ECO3: + the load deliveries at the end; ECO4: + D2kBuilding.ConcretePrerequisites; ECO5: + the unexported producible types at the end), big-endian; str = u8 length + ASCII:
//   u32 the next ActorID at tick 0 (World.NextAID: actors created later number from here)
//   u8 terrainTypeCount; str name per terrain type (TerrainInfo.TerrainTypes order)
//   u8 per cell: terrain index of the map tile, without custom terrain (mapW*mapH, row-major)
//   u8 locomotorCount ("world" order); per locomotor and terrain type: i16 cost, i32 speed
//     (LocomotorInfo.TerrainSpeeds; 0x7FFF / 0 = impassable)
//   u16 edgeCellCount; per edge cell (Map.AllEdgeCells order) i16 x, y
//   resource: str type, i32 value (PlayerResources.ResourceValues), u8 MaxDensity,
//     u8 resource terrain index, u8 n allowed terrain indices; per cell u8 density (0: none)
//   u8 playerCount ("world" order); per player:
//     i32 Cash, Resources, ResourceCapacity; u8 has PowerManager; i32 PowerProvided, PowerDrained
//     u8 n; str prerequisites the player actor itself provides
//     u8 queueCount: the player's ClassicProductionQueues and BulkProductionQueue in trait order (ECO2; ECO1 had only the
//       Building queue); per queue: str Type; i32 LowPowerModifier; u8 SpeedUp; u8 n; i32 BuildTimeSpeedReduction[n];
//       i32 ItemLimit, QueueLimit, InfiniteBuildLimit; (ECO9) u8 bulk; if 1: i32 MaxCapacity, DeliveryDelay, u8 PayUpFront,
//       RefundUndeliveredActors; u8 itemCount; per item (Producible order, the
//       templates only): u8 template index, i32 cost (GetProductionCost), i32 time (ProductionQueue.GetBuildTime,
//       before the ClassicProductionQueue speed-up), i32 BuildLimit, u8 n, str prerequisite[n]
//   u8 templateCount; per template: str type, then the actor record below
//   u16 actorCount ("world" actor order); per actor the actor record below
//   (ECO3) u8 n load deliveries (a map refinery's FreeActorWithDelivery ran in its constructor while the
//     map loaded: the carrier and its cargo are not in the "world" list, the native world recreates them);
//     per: u16 refinery "world" index, u32 carrier ActorID, u32 cargo ActorID, i16 Fly edge cell x, y
//   (ECO5) u8 n; str producible types not exported (no template, not in the queues: ordering one aborts the native run)
// Actor record (templates: positions relative to a template created at cell 0,0):
//   u8 n, str prerequisites provided (ITechTreePrerequisite); u8 n, str Production.Produces (enabled)
//   i32 Power amount (sum of enabled Power traits, unmodified); u8 ScalePowerWithHealth
//   i32 StoresPlayerResources capacity (0: none)
//   u8 Building; if 1: i16 top-left x, y; i32 CenterOffset x, y, z; i16 Dimensions x, y; u8 n, per Tiles() cell i16 dx, dy, u8 type
//     char; u8 n, per OccupiedTiles() i16 dx, dy; u8 AllowInvalidPlacement; u8 n terrain indices
//     (TerrainTypes); u8 RequiresBuildableArea; if 1: u8 Adjacent, u8 n, str area types;
//     u8 n, str GivesBuildableArea types (enabled)
//     u8 D2kBuilding; if 1: i32 Damage, DamageInterval; u8 n damage terrain indices; i32 DamageThreshold;
//       u8 StartOnThreshold; u8 concrete (ConcretePrerequisites met or none); (ECO4) u8 n; str ConcretePrerequisites[n]
//       (evaluated for the owner when the building is added); u8 PickAny; u8 w, h;
//       u8 n, u8 terrain index per template tile; then state: i32 totalTiles, safeTiles, damageThreshold, damageTicks
//   u8 KillsSelf; if 1: u8 enabled, u8 RemoveInstead, i32 lifetime (remaining), u8 enabled by a
//     GrantConditionOnTerrain; if 1: u8 n terrain indices; u8 has SpawnActorOnDeath,
//     u8 template index of that actor, i32 SpawnActorOnDeath.Probability
//   u8 Refinery; if 1: i32 DockOffset x, y, z; i16 DockAngle; i32 DockWait, MaxQueueLength;
//     u8 FreeActorWithDelivery; if 1: u8 actor template, u8 carrier template, i16 DeliveryOffset x, y,
//     i32 DeliveryRange, i16 SpawnLocation x, y
//   u8 Harvester; if 1: i32 Capacity, BaleLoadDelay, BaleUnloadDelay, BaleUnloadAmount, HarvestFacings,
//     FullyLoadedSpeed, SearchFromProcRadius, SearchFromHarvesterRadius, WaitDuration,
//     ResourceRefineryDirectionPenalty; i16 UnblockCell x, y; i32 SearchForDockDelay;
//     i32 dock sequence length, tick; i32 Carryable.LocalOffset x, y, z
//   mobile type for templates: i16 locomotor index (-1: none); i32 Speed; i16 TurnSpeed, InitialFacing
//   u8 Aircraft; if 1: i32 CruiseAltitude, Speed; i16 TurnSpeed, TurnDeadzone, MaximumPitch;
//     i32 AltitudeVelocity, LandAltitude, LandRange, MinAirborneAltitude; u8 VTOL, CanSlide;
//     u8 n landable terrain indices; i32 Carryall.BeforeUnloadDelay; i32 Carryall.LocalOffset x, y, z;
//     u8 n, str target types airborne (the CMB2 record has the landed ones);
//     (ECO6) u8 CanHover, u8 IdleBehavior (AircraftInfo.IdleBehaviorType), u8 TakeOffOnCreation; u8 carrier kind
//     (0 none: a Cargo transport such as the frigate, 1 Carryall, 2 AutoCarryall); i32 BeforeLoadDelay, DropRange
//   (ECO6) u8 AutoCarryable; if 1: i32 MinDistance (CarriedCondition / LockedCondition pause Mobile: asserted)
//   u8 SpiceBloom; if 1: i32 Lifetime min, max; (ECO5) i32 growTicks, ticks (a map bloom's state; templates 0)
//   (ECO2) u8 exitCount (enabled Exit traits, trait order); per exit: i16 ExitCell x, y; i32 SpawnOffset
//     x, y, z; i16 Facing (-1: none); i32 ExitDelay, Priority; u8 n, str ProductionTypes[n]
//   u8 RallyPoint; if 1: u8 n, per Path cell i16 dx, dy (from the actor's location); u8 PrimaryBuilding;
//     if 1: u8 n, str ProductionQueues[n]
//   u8 RepairableBuilding; if 1: i32 RepairPercent, RepairInterval, RepairStep, sell value (GetSellValue);
//     u8 n, i32 RepairBonuses[n]
//   u8 Cargo; if 1: i32 BeforeUnloadDelay, AfterUnloadDelay, BetweenUnloadDelay; i16 PassengerFacing;
//     u8 EjectOnDeath
//   (ECO3) u8 no IOccupySpace (the upgrades: World.Add without the ActorMap)
//   (ECO4) u8 Transforms; if 1: u8 IntoActor template (255: none); i16 Facing; i16 Offset x, y
//   (ECO4) u8 WithMakeAnimation: 0 none, 1 pausing Mobile, (ECO7) 2 a building's (build-incomplete); if not 0: i32 sequence Length, Tick
//   (ECO7) u8 Sellable; if 1: i32 RefundPercent; u8 SkipMakeAnimation; i32 sell value; u8 INotifySold not modelled;
//     u8 SpawnActorsOnSell; if 1: i32 ValuePercent, MinHpPercent, cost; u8 n + (u8 template, i32 cost) guaranteed, then types
//   (ECO7) u8 RepairsUnits; if 1: i32 ValuePercentage, HpPerStep, Interval
//   (ECO7) u8 Repairable; if 1: u8 n + str RepairActors; i32 HpPerStep; i32 Valued.Cost
//   (ECO5) u8 LineBuild; if 1: i32 Range, u8 n + str NodeTypes; u8 LineBuildNode; if 1: u8 n + str Types;
//     u8 WithWallSpriteBody ("wall")
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Terrain;
using OpenRA.Mods.Common.Traits;
using OpenRA.Mods.Common.Traits.Render;
using OpenRA.Mods.D2k.Traits;
using OpenRA.Mods.D2k.Traits.Buildings;
using OpenRA.Primitives;
using OpenRA.Support;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kEconomy
	{
		public const uint TypeECO10 = 0x45434F41; // ECO10 ('ECOA'): the support powers; ECO9: the BulkProductionQueue (starport) and ProductionBulkAirdrop

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Vec(Stream s, WVec v) { Be32(s, v.X); Be32(s, v.Y); Be32(s, v.Z); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			if (b.Length > 255)
				throw new InvalidDataException("name too long: " + v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static void Strs(Stream s, IEnumerable<string> v)
		{
			var l = v.ToList();
			s.WriteByte((byte)l.Count);
			foreach (var x in l)
				Str(s, x);
		}

		static T Field<T>(object o, string name) =>
			(T)o.GetType().GetField(name, BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).GetValue(o);

		static IEnumerable<object> Traits(Actor a, string typeName) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().Name == typeName);

		// ITick traits with no simulation effect in the supported rules (render, sound, shroud, UI, debug),
		// or modelled by the native world (named in the comment of each group).
		static readonly HashSet<string> KnownTicks =
		[
			// no simulation effect here (cosmetic or player-facing only; checked one by one)
			"RenderSprites", "RevealsShroud", "CaptureManager", "Demolishable", "AmbientSound", "WithDecoration",
			"FloatingSpriteEmitter", "WithDamageOverlay", "ProductionBar", "WithBuildingRepairDecoration",
			"RepairableBuilding", "WithIdleOverlay", "WithDockedOverlay", "WithResourceStoragePipsDecoration",
			"WithResourceLevelSpriteBody", "WithMakeAnimation", "WithCrumbleOverlay", "ExternalCondition",
			"TemporaryOwnerManager", "WithStoresResourcesPipsDecoration", "WithHarvestOverlay", "WithShadow",
			"Contrail", "RenderSpritesEditorOnly", "Health", "ChangesHealth", "Refinery", "Carryall", "AutoCarryall", "DockHost",
			"DockClientManager", "AttractsWorms", "AppearsOnRadar", "HiddenUnderShroud",
			"WithIdleAnimation", "LeavesTrails", "WithAttackOverlay",
			"WithMoveAnimation", "WithMuzzleOverlay", "ThrowsParticle", // ThrowsParticle: CosmeticRandom only
			"WithWallSpriteBody", // adjacency for the sprite frame only
			// Reservable (the repair pad): its Tick only drops a reservation; only aircraft / Resupply reserve,
			// and no order or activity of the native world does (no Repair order exists there).
			"Reservable",
			// ParaDrop (the frigate): its Tick only acts after SetLZ (a paradrop support power); the script's
			// ReinforceWithTransport lands and unloads instead (Target.Invalid is never in range).
			"ParaDrop",

			// Crate: its Tick only disposes the crate after Duration ticks; campaign crates have Duration 0
			// (asserted in WriteActor).
			"Crate",

			// modelled: D2kBuilding (terrain damage), Mobile, Aircraft, KillsSelf (+ the
			// GrantConditionOnTerrain that enables it), SpiceBloom
			"D2kBuilding", "Mobile", "Aircraft", "KillsSelf", "GrantConditionOnTerrain", "SpiceBloom", "Sandworm", "AttackSwallow",

			// modelled by the combat entry (D2kCombat checks their order): the units the mission
			// script creates (plan P7, D2kScript.ActorTypes)
			"WithInfantryBody", "TakeCover", "AttackFrontal", "AutoTarget", "Armament", "Turreted", "AttackTurreted", "Cloak", "AttackBomber",
		];

		// Health / ChangesHealth: only tick while damaged below StartIfBelow (no healing modelled):
		// asserted per template below. RepairableBuilding ticks only while repairing (no repair orders).
		static void CheckTicks(Actor a)
		{
			if (Environment.GetEnvironmentVariable("PACKBUILDER_TRAITS") != null)
				Console.WriteLine($"  traits {a.Info.Name}: tick {string.Join(",", a.TraitsImplementing<ITick>().Select(t => t.GetType().Name))} added {string.Join(",", a.TraitsImplementing<INotifyAddedToWorld>().Select(t => t.GetType().Name))} speed {string.Join(",", a.TraitsImplementing<ISpeedModifier>().Select(t => t.GetType().Name))} idle {string.Join(",", a.TraitsImplementing<INotifyIdle>().Select(t => t.GetType().Name))} becomingIdle {string.Join(",", a.TraitsImplementing<INotifyBecomingIdle>().Select(t => t.GetType().Name))} created {string.Join(",", a.TraitsImplementing<INotifyCreated>().Select(t => t.GetType().Name))} killed {string.Join(",", a.TraitsImplementing<INotifyKilled>().Select(t => t.GetType().Name))} disposing {string.Join(",", a.TraitsImplementing<INotifyActorDisposing>().Select(t => t.GetType().Name))} attack {string.Join(",", a.TraitsImplementing<INotifyAttack>().Select(t => t.GetType().Name))}");
			foreach (var t in a.TraitsImplementing<ITick>())
				if (!KnownTicks.Contains(t.GetType().Name))
					throw new InvalidDataException($"{a.Info.Name}: ITick trait {t.GetType().Name} not modelled");
		}

		static int TerrainIndex(Map map, string type) => map.Rules.TerrainInfo.GetTerrainIndex(type);

		static void TerrainSet(Stream s, Map map, IEnumerable<string> types)
		{
			var idx = types.Where(t => map.Rules.TerrainInfo.TerrainTypes.Any(tt => tt.Type == t)).Select(t => TerrainIndex(map, t)).OrderBy(i => i).ToList();
			s.WriteByte((byte)idx.Count);
			foreach (var i in idx)
				s.WriteByte((byte)i);
		}

		static void WriteActor(Stream s, Actor a, World world, List<string> templateNames, CPos origin)
		{
			var map = world.Map;
			var crate = a.Info.TraitInfoOrDefault<CrateInfo>();
			if (crate != null && crate.Duration != 0 && !D2kSkirmish.Active) // skirmish: the "skirmish" entry carries it (SimWorld crate Duration)
				throw new InvalidDataException($"{a.Info.Name}: Crate.Duration (timed removal) not modelled");
			var prereqs = a.TraitsImplementing<ITechTreePrerequisite>().SelectMany(p => p.ProvidesPrerequisites).Where(p => p != null).ToList();
			Strs(s, prereqs);
			// ProductionBulkAirdrop (the starport) serves only a BulkProductionQueue ("Starport"): its Produces are listed
			// (the queue's Enabled), its delivery in the ECO9 record below. ProductionFromMapEdge (high_tech_factory, Aircraft): left out as well; its items are unexported (Templates).
			var production = a.TraitsImplementing<Production>().Where(p => !p.IsTraitDisabled && p.GetType().Name != "ProductionFromMapEdge").ToList();
			if (a.TraitsImplementing<Production>().Any(p => p.GetType().Name == "ProductionBulkAirdrop" &&
				world.Players.Any(pl => pl.PlayerActor.TraitsImplementing<ClassicProductionQueue>().Any(q => p.Info.Produces.Contains(q.Info.Type)))))
				throw new InvalidDataException($"{a.Info.Name}: ProductionBulkAirdrop for a ClassicProductionQueue not modelled");
			if (production.Any(p => p.IsTraitPaused))
				throw new InvalidDataException($"{a.Info.Name}: paused Production not modelled");
			Strs(s, production.SelectMany(p => p.Info.Produces).Distinct());

			// ECO8: BaseBuilderBotModule.LocomotorsForProducibles also reads the queues the native world does not model
			// (the starport's BulkProductionQueue): u8 n, u8 locomotor index (world order) of their items' Mobile.
			// shortcut: the union over every item of those queues, prerequisites ignored; exact while all of them share
			// the locomotors (d2k starport: vehicle, tank) -- a per-item prerequisite check if that changes.
			var bulkTypes = a.TraitsImplementing<Production>().Where(p => !p.IsTraitDisabled && p.GetType().Name == "ProductionBulkAirdrop")
				.SelectMany(p => p.Info.Produces).ToHashSet();
			var allLocos = world.WorldActor.TraitsImplementing<Locomotor>().ToList();
			var bulkLocos = world.Map.Rules.Actors.Values.Where(x => x.Name[0] != '^' && x.TraitInfoOrDefault<BuildableInfo>()?.Queue.Any(bulkTypes.Contains) == true)
				.Select(x => x.TraitInfoOrDefault<MobileInfo>()?.Locomotor).Where(n => n != null).Distinct()
				.Select(n => allLocos.FindIndex(l => l.Info.Name == n)).Where(i => i >= 0).OrderBy(i => i).ToList();
			s.WriteByte((byte)bulkLocos.Count);
			foreach (var i in bulkLocos)
				s.WriteByte((byte)i);

			// ECO9: ProductionBulkAirdrop: u8 present; if 1: u8 ActorType template, i32 LandOffset x, y, z
			var airdrops = a.TraitsImplementing<Production>().Where(p => !p.IsTraitDisabled && p.GetType().Name == "ProductionBulkAirdrop").ToList();
			if (airdrops.Count > 1)
				throw new InvalidDataException($"{a.Info.Name}: several ProductionBulkAirdrops not modelled");
			s.WriteByte((byte)airdrops.Count);
			if (airdrops.Count == 1)
			{
				var pbi = (ProductionBulkAirdropInfo)airdrops[0].Info;
				var tt = templateNames.IndexOf(pbi.ActorType.ToLowerInvariant());
				if (tt < 0)
					throw new InvalidDataException($"{a.Info.Name}: its delivery transport {pbi.ActorType} is not a template");
				s.WriteByte((byte)tt);
				Vec(s, pbi.LandOffset);
			}

			// ECO10: the support powers a player charges and fires (NukePower, ProduceActorPower; enabled -- the palace's
			// faction conditions): u8 n; per: str OrderName, u8 kind (0 Nuke, 1 ProduceActor), i32 ChargeInterval,
			// u8 StartFullyCharged, u8 paused by "disabled" (low power); u8 n, str Prerequisites; kind 1: str Type,
			// u8 n, u8 actor template. (AirstrikePower: the script's only -- CMB11.)
			var sps = a.TraitsImplementing<SupportPower>().Where(t => !t.IsTraitDisabled &&
				t.GetType().Name is "NukePower" or "ProduceActorPower").ToList();
			s.WriteByte((byte)sps.Count);
			foreach (var sp in sps)
			{
				var spi = sp.Info;
				var pause = spi.PauseOnCondition?.Expression;
				if (spi.OneShot || spi.AllowMultiple || (pause != null && pause != "disabled"))
					throw new InvalidDataException($"{a.Info.Name}: support power {spi.OrderName} settings not modelled");
				Str(s, spi.OrderName);
				var produce = spi as ProduceActorPowerInfo;
				s.WriteByte((byte)(produce != null ? 1 : 0));
				Be32(s, spi.ChargeInterval);
				s.WriteByte((byte)(spi.StartFullyCharged ? 1 : 0));
				s.WriteByte((byte)(pause != null ? 1 : 0));
				Strs(s, spi.Prerequisites);
				if (produce != null)
				{
					Str(s, produce.Type);
					s.WriteByte((byte)produce.Actors.Length);
					foreach (var n in produce.Actors)
					{
						var ti = templateNames.IndexOf(n.ToLowerInvariant());
						if (ti < 0)
							throw new InvalidDataException($"{a.Info.Name}: {spi.OrderName} produces {n}, not a template");
						s.WriteByte((byte)ti);
					}
				}
			}

			var powers = a.TraitsImplementing<Power>().Where(p => !p.IsTraitDisabled).ToList();
			Be32(s, powers.Sum(p => p.Info.Amount));
			var scale = a.Info.HasTraitInfo<ScalePowerWithHealthInfo>();
			// PowerMultiplier@POWERDOWN (^DisableOnLowPowerOrPowerDown): Modifier 0 while "powerdown" is granted by the
			// ToggleConditionOnOrder "PowerDown" order (simgaps: modelled; bit 1 of the byte below).
			if (a.TraitsImplementing<IPowerModifier>().Any(m => m.GetType().Name != "ScalePowerWithHealth" &&
				!(m.GetType().Name == "PowerMultiplier" && ((dynamic)m).Info.RequiresCondition?.Expression == "powerdown" && ((dynamic)m).Info.Modifier == 0)))
				throw new InvalidDataException($"{a.Info.Name}: power modifiers other than ScalePowerWithHealth / the power-down multiplier not modelled");
			// u8: bit 0 ScalePowerWithHealth; bit 2 (gaps-sim) lowpower does not disable it; bit 1 the actor can be powered down (a standard ^DisableOnLowPowerOrPowerDown
			// building: ToggleConditionOnOrder OrderName PowerDown -> "powerdown", with its PowerMultiplier, and the lowpower
			// GrantConditionOnPowerState; a variant without it (atreides-02b's outpostnopower) is not modelled)
			var toggles = a.Info.TraitInfos<ToggleConditionOnOrderInfo>().ToList();
			// gaps-sim: atreides-02b's outpostnopower removes the lowpower grant and makes "disabled" = "powerdown" only: bit 2
			// (lowpower does not disable the actor); its GrantCondition@IDISABLE is checked here, the RevealsShroud pair in D2kShroud
			var lowGrants = a.Info.TraitInfos<GrantConditionOnPowerStateInfo>().Count();
			var noLowPower = lowGrants == 0 && toggles.Count == 1 && a.TraitsImplementing<object>().Where(t => t.GetType().Name == "GrantCondition")
				.Select(t => t.GetType().GetField("Info").GetValue(t)).Where(i => (string)i.GetType().GetField("Condition").GetValue(i) == "disabled")
				.Select(i => (string)((dynamic)i.GetType().GetField("RequiresCondition").GetValue(i)).Expression).SequenceEqual(["powerdown"]);
			var powerDown = toggles.Count == 1 && toggles[0].OrderName == "PowerDown" && toggles[0].Condition == "powerdown" &&
				toggles[0].RequiresCondition == null && toggles[0].PauseOnCondition == null &&
				a.TraitsImplementing<IPowerModifier>().Any(m => m.GetType().Name == "PowerMultiplier") &&
				(lowGrants == 1 || noLowPower);
			if (toggles.Count > 0 && !(toggles.Count == 1 && toggles[0].OrderName == "PowerDown"))
				throw new InvalidDataException($"{a.Info.Name}: ToggleConditionOnOrder other than PowerDown not modelled");
			s.WriteByte((byte)((scale ? 1 : 0) | (powerDown ? 2 : 0) | (powerDown && noLowPower ? 4 : 0)));
			Be32(s, a.Info.TraitInfos<StoresPlayerResourcesInfo>().Sum(i => i.Capacity));

			var building = a.TraitOrDefault<Building>();
			if (building == null)
				s.WriteByte(0);
			else
			{
				var bi = building.Info;
				if (bi.RequiresBaseProvider)
					throw new InvalidDataException($"{a.Info.Name}: RequiresBaseProvider not modelled");
				s.WriteByte(1);
				var tl = building.TopLeft;
				Be16(s, tl.X - origin.X); Be16(s, tl.Y - origin.Y);
				Vec(s, bi.CenterOffset(world));
				Be16(s, bi.Dimensions.X); Be16(s, bi.Dimensions.Y);
				var tiles = new List<(CVec, FootprintCellType)>();
				foreach (var type in new[] { FootprintCellType.OccupiedPassable, FootprintCellType.Occupied, FootprintCellType.OccupiedUntargetable, FootprintCellType.OccupiedPassableTransitOnly })
					foreach (var c in bi.FootprintTiles(tl, type))
						tiles.Add((c - tl, type));
				s.WriteByte((byte)tiles.Count);
				foreach (var (d, type) in tiles)
				{
					Be16(s, d.X); Be16(s, d.Y); s.WriteByte((byte)(char)type);
				}

				var occupied = bi.OccupiedTiles(tl).ToList();
				s.WriteByte((byte)occupied.Count);
				foreach (var c in occupied)
				{
					Be16(s, c.X - tl.X); Be16(s, c.Y - tl.Y);
				}

				// Transit-only cells ('+', the repair pad) are the Tiles of type '+' (ECO6: the native locomotor / HPF know them).
				s.WriteByte((byte)(bi.AllowInvalidPlacement ? 1 : 0));
				TerrainSet(s, map, bi.TerrainTypes);
				var rba = a.Info.TraitInfoOrDefault<RequiresBuildableAreaInfo>();
				s.WriteByte((byte)(rba != null ? 1 : 0));
				if (rba != null)
				{
					s.WriteByte((byte)rba.Adjacent);
					Strs(s, rba.AreaTypes.OrderBy(x => x, StringComparer.Ordinal));
				}

				Strs(s, a.TraitsImplementing<GivesBuildableArea>().Where(g => !g.IsTraitDisabled).SelectMany(g => g.AreaTypes).Distinct().OrderBy(x => x, StringComparer.Ordinal));

				if (building is not D2kBuilding d2k)
					s.WriteByte(0);
				else
				{
					var di = (D2kBuildingInfo)bi;
					s.WriteByte(1);
					Be32(s, di.Damage); Be32(s, di.DamageInterval);
					TerrainSet(s, map, di.DamageTerrainTypes);
					Be32(s, di.DamageThreshold);
					s.WriteByte((byte)(di.StartOnThreshold ? 1 : 0));
					var techTree = a.Owner.PlayerActor.TraitOrDefault<TechTree>();
					var concrete = di.ConcretePrerequisites.Length == 0 || techTree == null || techTree.HasPrerequisites(di.ConcretePrerequisites);
					s.WriteByte((byte)(concrete ? 1 : 0));
					s.WriteByte((byte)di.ConcretePrerequisites.Length);
					foreach (var cp in di.ConcretePrerequisites)
						Str(s, cp);
					var ti = (ITemplatedTerrainInfo)map.Rules.TerrainInfo;
					var template = ti.Templates[di.ConcreteTemplate];
					s.WriteByte((byte)(template.PickAny ? 1 : 0));
					s.WriteByte((byte)template.Size.X); s.WriteByte((byte)template.Size.Y);
					s.WriteByte((byte)template.TilesCount);
					for (var i = 0; i < template.TilesCount; i++)
						s.WriteByte(map.Rules.TerrainInfo.GetTerrainIndex(new TerrainTile(template.Id, (byte)i)));
					if (template.PickAny && template.TilesCount > 0)
					{
						var t0 = map.Rules.TerrainInfo.GetTerrainIndex(new TerrainTile(template.Id, 0));
						for (var i = 1; i < template.TilesCount; i++)
							if (map.Rules.TerrainInfo.GetTerrainIndex(new TerrainTile(template.Id, (byte)i)) != t0)
								throw new InvalidDataException("PickAny concrete with mixed terrain types (CosmeticRandom picks)");
					}

					Be32(s, Field<int>(d2k, "totalTiles")); Be32(s, Field<int>(d2k, "safeTiles"));
					Be32(s, Field<int>(d2k, "damageThreshold")); Be32(s, Field<int>(d2k, "damageTicks"));
				}
			}

			// KillsSelf is internal to Mods.Common: reached through reflection.
			// KillsSelf@MELTDOWN (devastator) needs "overload", never granted (GrantConditionOnDeploy@REACTOR not ported); the
			// saboteur's KillsSelf@SuicideKillCount needs "triggered" (its deploy / the script's ExternalCondition: aborts natively)
			var killsSelf = Traits(a, "KillsSelf").Where(k =>
			{
				var ki = k.GetType().GetField("Info").GetValue(k);
				var rc = (BooleanExpression)ki.GetType().GetField("RequiresCondition").GetValue(ki);
				return rc == null || (rc.Expression != "overload" && rc.Expression != "triggered"); // triggered: the saboteur's deploy / script
			}).ToList();
			if (killsSelf.Count > 1)
				throw new InvalidDataException($"{a.Info.Name}: more than one KillsSelf");
			if (killsSelf.Count == 0)
				s.WriteByte(0);
			else
			{
				var ks = killsSelf[0];
				var kinfo = ks.GetType().GetField("Info").GetValue(ks);
				s.WriteByte(1);
				s.WriteByte((byte)((bool)ks.GetType().GetProperty("IsTraitDisabled").GetValue(ks) ? 0 : 1));
				s.WriteByte((byte)(Field<bool>(kinfo, "RemoveInstead") ? 1 : 0));
				Be32(s, Field<int>(ks, "lifetime"));
				if (Field<string>(kinfo, "GrantsCondition") != null)
					throw new InvalidDataException($"{a.Info.Name}: KillsSelf.GrantsCondition not modelled");

				// Enabled by a GrantConditionOnTerrain (the spice bloom spawn point): its terrain types.
				var requires = (BooleanExpression)kinfo.GetType().GetField("RequiresCondition").GetValue(kinfo);
				var neverFires = false;
				if (requires == null)
					s.WriteByte(0);
				else
				{
					var gcot = a.Info.TraitInfos<GrantConditionOnTerrainInfo>().FirstOrDefault(g => g.Condition == requires.Expression);
					var disabled = (bool)ks.GetType().GetProperty("IsTraitDisabled").GetValue(ks);
					if (gcot != null)
					{
						s.WriteByte(1);
						TerrainSet(s, map, gcot.TerrainTypes);
					}
					else if (disabled)
					{
						// shortcut: stays disabled (e.g. rock_avalanche: cliff avalanches are not modelled)
						s.WriteByte(0);
						neverFires = true;
					}
					else
						throw new InvalidDataException($"{a.Info.Name}: KillsSelf condition {requires.Expression} not modelled");
				}

				// The actor spawned when KillsSelf fires (one that never fires: nothing to export).
				var spawn = neverFires ? [] :
					a.TraitsImplementing<SpawnActorOnDeath>().Where(t => !t.IsTraitDisabled).ToList();
				if (spawn.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one SpawnActorOnDeath");
				s.WriteByte((byte)spawn.Count);
				if (spawn.Count == 1)
				{
					var ti = templateNames.IndexOf(spawn[0].Info.Actor);
					if (ti < 0 || spawn[0].Info.OwnerType != OwnerType.Victim || spawn[0].Info.Offset != CVec.Zero)
						throw new InvalidDataException($"{a.Info.Name}: SpawnActorOnDeath {spawn[0].Info.Actor} not modelled");
					s.WriteByte((byte)ti);
					Be32(s, spawn[0].Info.Probability);
				}
			}

			var refinery = a.Info.TraitInfoOrDefault<RefineryInfo>();
			if (refinery == null)
				s.WriteByte(0);
			else
			{
				if (!refinery.UseStorage || refinery.DiscardExcessResources || a.TraitsImplementing<IResourceValueModifier>().Any())
					throw new InvalidDataException($"{a.Info.Name}: Refinery settings not modelled");
				var docks = a.TraitsImplementing<DockHost>().ToList();
				if (docks.Count != 1 || docks[0].Info.IsDragRequired || a.TraitOrDefault<WithDockingOverlay>() != null)
					throw new InvalidDataException($"{a.Info.Name}: dock host not modelled");
				var dh = docks[0].Info;
				s.WriteByte(1);
				Vec(s, dh.DockOffset); Be16(s, dh.DockAngle.Angle); Be32(s, dh.DockWait); Be32(s, dh.MaxQueueLength);
				var fa = a.Info.TraitInfoOrDefault<FreeActorWithDeliveryInfo>();
				s.WriteByte((byte)(fa != null ? 1 : 0));
				if (fa != null)
				{
					s.WriteByte((byte)templateNames.IndexOf(fa.Actor));
					s.WriteByte((byte)templateNames.IndexOf(fa.DeliveringActor.ToLowerInvariant()));
					Be16(s, fa.DeliveryOffset.X); Be16(s, fa.DeliveryOffset.Y);
					Be32(s, fa.DeliveryRange.Length);
					Be16(s, fa.SpawnLocation.X); Be16(s, fa.SpawnLocation.Y);
				}
			}

			var harv = a.TraitOrDefault<Harvester>();
			if (harv == null)
				s.WriteByte(0);
			else
			{
				var hi = harv.Info;
				var stores = a.Info.TraitInfos<StoresResourcesInfo>().ToList();
				if (stores.Count != 1 || hi.QueueFullLoad || !hi.SearchOnCreation || hi.Resources.Length != 1)
					throw new InvalidDataException($"{a.Info.Name}: Harvester settings not modelled");
				s.WriteByte(1);
				Be32(s, stores[0].Capacity); Be32(s, hi.BaleLoadDelay); Be32(s, hi.BaleUnloadDelay); Be32(s, hi.BaleUnloadAmount);
				Be32(s, hi.HarvestFacings); Be32(s, hi.FullyLoadedSpeed); Be32(s, hi.SearchFromProcRadius);
				Be32(s, hi.SearchFromHarvesterRadius); Be32(s, hi.WaitDuration); Be32(s, hi.ResourceRefineryDirectionPenalty);
				Be16(s, hi.UnblockCell.X); Be16(s, hi.UnblockCell.Y);
				Be32(s, a.Trait<DockClientManager>().Info.SearchForDockDelay);
				var wda = a.Info.TraitInfoOrDefault<WithDockingAnimationInfo>();
				var image = Traits(a, "RenderSprites").Cast<dynamic>().First().GetImage(a);
				var seq = map.Sequences.GetSequence((string)image, wda.DockSequence);
				Be32(s, seq.Length); Be32(s, seq.Tick);
				Vec(s, a.Info.TraitInfo<CarryableInfo>().LocalOffset);
			}

			var mobile = a.TraitOrDefault<Mobile>();
			var locomotors = world.WorldActor.TraitsImplementing<Locomotor>().ToList();
			if (mobile == null)
			{
				Be16(s, -1); Be32(s, 0); Be16(s, 0); Be16(s, 0);
			}
			else
			{
				Be16(s, locomotors.FindIndex(l => l.Info.Name == mobile.Info.Locomotor));
				Be32(s, mobile.Info.Speed);
				Be16(s, mobile.Info.TurnSpeed.Angle);
				Be16(s, mobile.Info.InitialFacing.Angle);
			}

			var aircraft = a.TraitOrDefault<Aircraft>();
			if (aircraft == null)
				s.WriteByte(0);
			else
			{
				var ai = aircraft.Info;
				var carryall = a.TraitOrDefault<Carryall>();
				var cargoTransport = carryall == null && a.Info.HasTraitInfo<CargoInfo>();
				// A plane (not VTOL, no hover, no slide) only as the AttackBomber of an airstrike: created airborne, flies its script
				var bomber = a.Info.HasTraitInfo<AttackBomberInfo>();
				// ... or a plane's husk falling to earth (FallsToEarth; Repulsable: the native world aborts at cruise altitude)
				var falls = a.Info.HasTraitInfo<FallsToEarthInfo>();
				var plane = bomber || falls;
				// (FallToEarth does not look at VTOL / CanSlide: a carryall's husk falls like a plane's)
				if ((ai.Repulsable && !falls) || ai.Pitch != WAngle.Zero || ai.Roll != WAngle.Zero || (ai.VTOL == plane && !falls) || ai.TurnToLand ||
					(carryall == null && !cargoTransport && !plane) || (ai.CanHover && !cargoTransport) ||
					(plane && ((ai.CanSlide && !falls) || ai.IdleBehavior != IdleBehaviorType.None)) || ai.InitialFacing != WAngle.Zero)
					throw new InvalidDataException($"{a.Info.Name}: Aircraft settings not modelled");
				s.WriteByte(1);
				Be32(s, ai.CruiseAltitude.Length); Be32(s, ai.Speed);
				Be16(s, ai.TurnSpeed.Angle); Be16(s, ai.TurnDeadzone.Angle); Be16(s, ai.MaximumPitch.Angle);
				Be32(s, ai.AltitudeVelocity.Length); Be32(s, ai.LandAltitude.Length); Be32(s, ai.LandRange.Length);
				Be32(s, ai.MinAirborneAltitude);
				s.WriteByte((byte)(ai.VTOL ? 1 : 0)); s.WriteByte((byte)(ai.CanSlide ? 1 : 0));
				TerrainSet(s, map, ai.LandableTerrainTypes);
				Be32(s, carryall?.Info.BeforeUnloadDelay ?? 0);
				Vec(s, carryall?.Info.LocalOffset ?? WVec.Zero);
				// The Targetables enabled while airborne: unconditional ones and those requiring exactly the airborne condition
				// (the record's are the landed ones).
				var air = a.Info.TraitInfos<TargetableInfo>()
					.Where(t => t.RequiresCondition == null || (ai.AirborneCondition != null && t.RequiresCondition.Expression == ai.AirborneCondition))
					.SelectMany(t => t.TargetTypes).Distinct().OrderBy(x => x, StringComparer.Ordinal);
				Strs(s, air);
				s.WriteByte((byte)(ai.CanHover ? 1 : 0));
				s.WriteByte((byte)(int)ai.IdleBehavior);
				s.WriteByte((byte)(ai.TakeOffOnCreation ? 1 : 0));
				var auto = carryall as AutoCarryall;
				if (auto != null && (((AutoCarryallInfo)auto.Info).AutoCarryCondition != null || auto.Info.CarryCondition != null ||
					auto.Info.CarryableConditions.Count > 0 || auto.Info.InitialActor != null || auto.Info.RequiresCondition != null))
					throw new InvalidDataException($"{a.Info.Name}: AutoCarryall conditions / InitialActor not modelled");
				if (carryall != null && auto == null && (carryall.Info.CarryCondition != null || carryall.Info.CarryableConditions.Count > 0 || carryall.Info.InitialActor != null))
					throw new InvalidDataException($"{a.Info.Name}: Carryall conditions / InitialActor not modelled");
				s.WriteByte((byte)(carryall == null ? 0 : auto != null ? 2 : 1));
				Be32(s, carryall?.Info.BeforeLoadDelay ?? 0);
				Be32(s, (carryall?.Info.DropRange ?? WDist.Zero).Length);
			}

			// ECO6: AutoCarryable (every d2k vehicle): its carried / locked condition "notmobile" pauses Mobile.
			var autoCarryable = a.TraitOrDefault<AutoCarryable>();
			s.WriteByte((byte)(autoCarryable != null && !autoCarryable.IsTraitDisabled ? 1 : 0));
			if (autoCarryable != null && !autoCarryable.IsTraitDisabled)
			{
				var ci = (AutoCarryableInfo)autoCarryable.Info;
				var pauseExpr = ((BooleanExpression)a.Info.TraitInfo<MobileInfo>().PauseOnCondition)?.Expression;
				if (ci.CarriedCondition != "notmobile" || ci.LockedCondition != "notmobile" || !D2kUnits.Unconditional(ci.RequiresCondition) ||
					(pauseExpr != "notmobile" && pauseExpr != "notmobile || being-demolished") || a.TraitsImplementing<IDelayCarryallPickup>().Any(t => t is not GrantConditionOnDeploy))
					throw new InvalidDataException($"{a.Info.Name}: AutoCarryable conditions not modelled");
				Be32(s, ci.MinDistance.Length);
			}

			var bloom = a.Info.TraitInfoOrDefault<SpiceBloomInfo>();
			s.WriteByte((byte)(bloom != null ? 1 : 0));
			if (bloom != null)
			{
				Be32(s, bloom.Lifetime[0]); Be32(s, bloom.Lifetime[1]);
				// ECO5: the state (a map bloom: growTicks drawn in its constructor while the map loaded; templates 0)
				var sb = a.TraitOrDefault<SpiceBloom>();
				Be32(s, a.IsInWorld && sb != null ? Field<int>(sb, "growTicks") : 0); Be32(s, a.IsInWorld && sb != null ? Field<int>(sb, "ticks") : 0);
			}

			// Production's exits (Exit.cs), RallyPoint, PrimaryBuilding (ECO2).
			var exits = a.TraitsImplementing<Exit>().Where(e => !e.IsTraitDisabled).ToList();
			if (production.Count > 0 && (a.TraitsImplementing<Exit>().Any(e => e.IsTraitDisabled) ||
				production.Any(p => p.GetType() != typeof(Production) && p.GetType().Name != "ProductionBulkAirdrop") || a.Info.TraitInfos<TraitInfo>().Any(t => t.GetType().Name == "ReservableInfo")))
				throw new InvalidDataException($"{a.Info.Name}: conditional exits / Production variants / Reservable not modelled");
			s.WriteByte((byte)exits.Count);
			foreach (var e in exits)
			{
				var ei = e.Info;
				Be16(s, ei.ExitCell.X); Be16(s, ei.ExitCell.Y);
				Vec(s, ei.SpawnOffset);
				Be16(s, ei.Facing?.Angle ?? -1);
				Be32(s, ei.ExitDelay); Be32(s, ei.Priority);
				Strs(s, ei.ProductionTypes);
			}

			var rp = a.TraitOrDefault<RallyPoint>();
			s.WriteByte((byte)(rp != null ? 1 : 0));
			if (rp != null)
			{
				s.WriteByte((byte)rp.Path.Count);
				foreach (var c in rp.Path)
				{
					Be16(s, c.X - a.Location.X); Be16(s, c.Y - a.Location.Y);
				}
			}

			var pb = a.TraitOrDefault<PrimaryBuilding>();
			// the palace: disabled (RequiresCondition atreides || ordos) or without a Production to pick: no effect
			if (pb != null && !pb.IsPrimary && (pb.IsTraitDisabled || (pb.Info.ProductionQueues.Length == 0 && a.TraitOrDefault<Production>() == null)))
				pb = null;
			if (pb != null && (pb.IsTraitDisabled || pb.IsPrimary || pb.Info.ProductionQueues.Length == 0))
				throw new InvalidDataException($"{a.Info.Name}: PrimaryBuilding state not modelled");
			s.WriteByte((byte)(pb != null ? 1 : 0));
			if (pb != null)
				Strs(s, pb.Info.ProductionQueues);

			var rbs = a.TraitsImplementing<RepairableBuilding>().ToList();
			if (rbs.Count > 1 || rbs.Any(r => r.IsTraitDisabled || r.Info.RequiresCondition != null || !r.Info.RepairDamageTypes.IsEmpty))
				throw new InvalidDataException($"{a.Info.Name}: RepairableBuilding settings not modelled");
			s.WriteByte((byte)rbs.Count);
			if (rbs.Count == 1)
			{
				var ri = rbs[0].Info;
				Be32(s, ri.RepairPercent); Be32(s, ri.RepairInterval); Be32(s, ri.RepairStep);
				var csv = a.Info.TraitInfoOrDefault<CustomSellValueInfo>();
				Be32(s, csv != null ? csv.Value : a.Info.TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
				s.WriteByte((byte)ri.RepairBonuses.Length);
				foreach (var b in ri.RepairBonuses)
					Be32(s, b);
			}

			var cargo = a.TraitOrDefault<Cargo>();
			if (cargo != null && (cargo.IsTraitDisabled || cargo.Info.UnloadTerrainTypes.Count > 0 || cargo.Info.InitialUnits.Length > 0 ||
				cargo.Info.LoadingCondition != null || cargo.Info.LoadedCondition != null || cargo.Info.PassengerConditions.Count > 0 ||
				a.TraitsImplementing<Cargo>().Count() > 1))
				throw new InvalidDataException($"{a.Info.Name}: Cargo settings not modelled");
			s.WriteByte((byte)(cargo != null ? 1 : 0));
			if (cargo != null)
			{
				var ci = cargo.Info;
				Be32(s, ci.BeforeUnloadDelay); Be32(s, ci.AfterUnloadDelay); Be32(s, ci.BetweenUnloadDelay);
				Be16(s, ci.PassengerFacing.Angle);
				s.WriteByte((byte)(ci.EjectOnDeath ? 1 : 0));
			}

			// ECO3: no IOccupySpace (upgrade.*: in the world, never in the ActorMap, not targetable)
			s.WriteByte((byte)(a.OccupiesSpace == null ? 1 : 0));

			// ECO4: Transforms (the script's actor.Deploy(): 03b's harvester.debris -> sandworm.script)
			var tr = a.TraitsImplementing<Transforms>().Where(t => !t.IsTraitDisabled).ToList();
			if (tr.Count > 1)
				throw new InvalidDataException($"{a.Info.Name}: several Transforms not modelled");
			s.WriteByte((byte)(tr.Count == 1 ? 1 : 0));
			if (tr.Count == 1)
			{
				var ti = tr[0].Info;
				var into = world.Map.Rules.Actors[ti.IntoActor];
				// Transforms into a building (the mcv deploying, Atreides 06): Transforms.CanDeploy = World.CanPlaceBuilding
				// (the native world: CanPlaceBuildingAt ignoring the actor itself).
				if (a.Info.HasTraitInfo<WithMakeAnimationInfo>() || a.Info.HasTraitInfo<AircraftInfo>() ||
					a.TraitsImplementing<object>().Any(t => t.GetType().GetInterfaces().Any(i => i.Name is "INotifyTransform" or "ITransformActorInitModifier")) ||
					ti.RequiresCondition != null || ti.PauseOnCondition != null || tr[0].IsTraitPaused)
					throw new InvalidDataException($"{a.Info.Name}: Transforms with a make animation / notifications / conditions not modelled");
				var index = templateNames.IndexOf(ti.IntoActor);
				s.WriteByte((byte)(index < 0 ? 255 : index));
				Be16(s, ti.Facing.Angle);
				Be16(s, ti.Offset.X); Be16(s, ti.Offset.Y);
			}

			// ECO4: WithMakeAnimation whose condition pauses Mobile (sandworm.script: "eating" while the mouth plays
			// on creation); its body sequence's length and tick
			var make = a.Info.TraitInfoOrDefault<WithMakeAnimationInfo>();
			var mob = a.Info.TraitInfoOrDefault<MobileInfo>();
			var pauses = make != null && mob?.PauseOnCondition != null && mob.PauseOnCondition.Variables.Contains(make.Condition);
			if (pauses && mob.PauseOnCondition.Expression != make.Condition)
				throw new InvalidDataException($"{a.Info.Name}: Mobile.PauseOnCondition {mob.PauseOnCondition.Expression} not modelled");
			// ECO7: kind 2 = a building's make animation ("build-incomplete": Capturable / Sellable off while it plays;
			// map actors skip it, runtime ones play it forward on creation and backwards when sold)
			var makeBuilding = make != null && !pauses && a.Info.HasTraitInfo<BuildingInfo>();
			if (make != null && !pauses && !makeBuilding)
				throw new InvalidDataException($"{a.Info.Name}: WithMakeAnimation outside a building not modelled");
			if (makeBuilding && make.Condition != "build-incomplete")
				throw new InvalidDataException($"{a.Info.Name}: WithMakeAnimation condition {make.Condition} not modelled");
			s.WriteByte((byte)(pauses ? 1 : makeBuilding ? 2 : 0));
			if (pauses || makeBuilding)
			{
				var image = Traits(a, "RenderSprites").Cast<dynamic>().First().GetImage(a);
				var seq = map.Sequences.GetSequence((string)image, make.Sequence);
				Be32(s, seq.Length); Be32(s, seq.Tick);
			}

			// ECO7: Sellable (enabled unless build-incomplete / being-demolished); the refund's sell value
			var sellable = a.Info.TraitInfoOrDefault<SellableInfo>();
			s.WriteByte((byte)(sellable != null ? 1 : 0));
			if (sellable != null)
			{
				var cond = sellable.RequiresCondition?.Expression;
				if (cond != null && cond != "!build-incomplete && !being-demolished" && cond != "!build-incomplete")
					throw new InvalidDataException($"{a.Info.Name}: Sellable condition {cond} not modelled");
				Be32(s, sellable.RefundPercent);
				s.WriteByte((byte)(sellable.SkipMakeAnimation ? 1 : 0));
				Be32(s, a.GetSellValue());
				// INotifySold with a simulation effect the native world does not model: selling one aborts
				var sold = a.TraitsImplementing<INotifySold>().Select(t => t.GetType().Name)
					.Where(n => n is not "Building" and not "D2kBuilding" and not "ScriptTriggers" and not "ProductionQueue" and not "SpawnActorsOnSell" and not "DockHost"); // DockHost: preventDock + UnreserveAll (SimActor::preventDock)
				if (sold.Any() && Environment.GetEnvironmentVariable("PACKBUILDER_TRAITS") != null)
					Console.WriteLine($"  {a.Info.Name}: INotifySold {string.Join(",", sold)}");
				s.WriteByte((byte)(sold.Any() ? 1 : 0));

				// SpawnActorsOnSell (Emit on Sold): u8 enabled (trait enabled, the owner's faction listed); i32 ValuePercent,
				// MinHpPercent, the building's cost; u8 n + (u8 template, i32 cost) GuaranteedActorTypes, then ActorTypes
				var sas = a.TraitsImplementing<SpawnActorsOnSell>().ToList();
				if (sas.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: several SpawnActorsOnSell not modelled");
				var sai = sas.Count == 1 ? sas[0].Info : null;
				var spawns = sai != null && !sas[0].IsTraitDisabled && sai.RequiresCondition == null &&
					(sai.Factions.Count == 0 || sai.Factions.Contains(a.Owner.Faction.InternalName)) && a.Info.HasTraitInfo<BuildingInfo>();
				if (sai != null && sai.RequiresCondition != null)
					throw new InvalidDataException($"{a.Info.Name}: conditional SpawnActorsOnSell not modelled");
				s.WriteByte((byte)(spawns ? 1 : 0));
				if (spawns)
				{
					Be32(s, sai.ValuePercent); Be32(s, sai.MinHpPercent);
					Be32(s, a.Info.TraitInfoOrDefault<CustomSellValueInfo>()?.Value ?? a.Info.TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
					foreach (var list in new[] { sai.GuaranteedActorTypes, sai.ActorTypes })
					{
						s.WriteByte((byte)list.Length);
						foreach (var t in list)
						{
							var index = templateNames.IndexOf(t);
							s.WriteByte((byte)(index < 0 ? 255 : index));
							Be32(s, world.Map.Rules.Actors[t].TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
						}
					}
				}
			}

			// ECO7: RepairsUnits (the repair pad) and Repairable (the units it repairs; Resupply, engine/resupply.cpp)
			var rus = a.TraitsImplementing<RepairsUnits>().ToList();
			if (rus.Count > 1 || rus.Any(r => r.Info.RequiresCondition != null || r.Info.PauseOnCondition != null))
				throw new InvalidDataException($"{a.Info.Name}: conditional / several RepairsUnits not modelled");
			s.WriteByte((byte)(rus.Count == 1 ? 1 : 0));
			if (rus.Count == 1)
			{
				Be32(s, rus[0].Info.ValuePercentage); Be32(s, rus[0].Info.HpPerStep); Be32(s, rus[0].Info.Interval);
				if (a.TraitsImplementing<object>().Any(t => t.GetType().GetInterfaces().Any(i => i.Name is "INotifyResupply" or "INotifyDockHost") &&
					t.GetType().Name is not "WithRepairOverlay" and not "WithResupplyAnimation"))
					throw new InvalidDataException($"{a.Info.Name}: resupply notifications not modelled");
			}

			var rep = a.Info.TraitInfoOrDefault<RepairableInfo>();
			s.WriteByte((byte)(rep != null ? 1 : 0));
			if (rep != null)
			{
				if (rep.RequireForceMoveCondition != null || a.Info.HasTraitInfo<RepairableNearInfo>() || a.Info.HasTraitInfo<RearmableInfo>())
					throw new InvalidDataException($"{a.Info.Name}: Repairable force-move condition / RepairableNear / Rearmable not modelled");
				Strs(s, rep.RepairActors);
				Be32(s, rep.HpPerStep);
				Be32(s, a.Info.TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
			}

			// ECO5: LineBuild (walls): u8 has; i32 Range; strs NodeTypes. LineBuildNode: u8 has; strs Types (the four
			// default Connections). WithWallSpriteBody of Type "wall": u8 (the UI's connection mask, SimWorld::WallConnections).
			var lb = a.Info.TraitInfoOrDefault<LineBuildInfo>();
			if (lb != null && (lb.SegmentType != null || lb.SegmentsRequireNode || a.Info.HasTraitInfo<ReplacementInfo>()))
				throw new InvalidDataException($"{a.Info.Name}: LineBuild SegmentType / SegmentsRequireNode / Replacement not modelled");
			s.WriteByte((byte)(lb != null ? 1 : 0));
			if (lb != null)
			{
				Be32(s, lb.Range);
				Strs(s, lb.NodeTypes.OrderBy(t => t, StringComparer.Ordinal));
			}

			var node = a.Info.TraitInfoOrDefault<LineBuildNodeInfo>();
			if (node != null && !node.Connections.SequenceEqual([new CVec(1, 0), new CVec(0, 1), new CVec(-1, 0), new CVec(0, -1)]))
				throw new InvalidDataException($"{a.Info.Name}: LineBuildNode.Connections not modelled");
			s.WriteByte((byte)(node != null ? 1 : 0));
			if (node != null)
				Strs(s, node.Types.OrderBy(t => t, StringComparer.Ordinal));

			var wall = a.Info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "WithWallSpriteBodyInfo").Select(t => Field<string>(t, "Type")).ToList();
			if (wall.Any(w => w != "wall") || wall.Count > 1)
				throw new InvalidDataException($"{a.Info.Name}: WithWallSpriteBody types other than one \"wall\" not modelled");
			s.WriteByte((byte)wall.Count);
		}

		// The items of every ClassicProductionQueue reachable in this map, for any player that has queues:
		// every prerequisite is provided by the player actor or by a type the player has or can build
		// (fixed point); items never reachable are left out. Building items first (the ECO1 order).
		// Producible types the native world does not model (their records would be refused): left out of the
		// templates and the queues' items, listed in the ECO5 entry so that ordering one aborts the native run.
		// repair_pad: exported (transit-only cells and Resupply also for one built in the game); the mcv is exported (its Deploy aborts);
		// high_tech_factory: exported (harkonnen-08's Ordos bot builds one); its ProductionFromMapEdge is not (its Aircraft are
		// edge-only, hence unexported; for an Upgrade it finds no spawn cell and the next producer builds it).
		// thumper: its deploy (GrantConditionOnDeploy, WithMakeAnimation) not ported; carryall.starport: an aircraft flies in under
		// its own power from a starport delivery (the carryall is not exported either)
		static readonly string[] Unexported = ["thumper", "carryall.starport"];
		static List<string> unexported = [];
		public static bool IsUnexported(string name) => Unexported.Contains(name);

		public static List<string> Templates(World world)
		{
			var types = world.Players.First(p => p.PlayerReference.Playable).PlayerActor.TraitsImplementing<ProductionQueue>()
				.Where(q => q is ClassicProductionQueue || q is BulkProductionQueue).Select(q => q.Info.Type).ToList();
			var items = world.Map.Rules.Actors.Values.Where(x => x.Name[0] != '^' &&
				x.TraitInfoOrDefault<BuildableInfo>()?.Queue.Any(types.Contains) == true).ToList();
			var reached = new List<string>();
			foreach (var player in world.Players.OrderBy(p => p.PlayerReference.Playable ? 0 : 1))
				if (player.PlayerActor.TraitsImplementing<ProductionQueue>().Any(q => q is ClassicProductionQueue || q is BulkProductionQueue))
					foreach (var r in (D2kSkirmish.Active && player.PlayerReference.Playable
						? D2kSkirmish.Factions.SelectMany(f => Reachable(world, player, items, f)).Distinct().ToList()
						: Reachable(world, player, items)).Where(r => { if (Environment.GetEnvironmentVariable("PACKBUILDER_REACH") != null) Console.WriteLine($"  reach {player.InternalName} {player.Faction.InternalName} {r}"); return true; }))
						if (!reached.Contains(r))
							reached.Add(r);

			// ProductionFromMapEdge (the high tech factory's carryalls) is not modelled: what only it produces is unexported.
			var prod = world.Map.Rules.Actors.Values.Where(x => x.Name[0] != '^').SelectMany(x => x.TraitInfos<ProductionInfo>()).ToList();
			var edgeOnly = prod.Where(pi => pi.GetType().Name == "ProductionFromMapEdgeInfo").SelectMany(pi => pi.Produces)
				.Except(prod.Where(pi => pi.GetType().Name != "ProductionFromMapEdgeInfo").SelectMany(pi => pi.Produces)).ToHashSet();
			bool Skip(string n) => Unexported.Contains(n) || world.Map.Rules.Actors[n].TraitInfo<BuildableInfo>().Queue.All(edgeOnly.Contains);
			unexported = reached.Where(Skip).ToList();
			reached.RemoveAll(Skip);
			var all = reached.Where(n => world.Map.Rules.Actors[n].TraitInfo<BuildableInfo>().Queue.Contains("Building"))
				.Concat(reached.Where(n => !world.Map.Rules.Actors[n].TraitInfo<BuildableInfo>().Queue.Contains("Building"))).ToList();
			return D2kSkirmish.Active ? D2kSkirmish.ExtraTemplates(world, MoreTemplates(world, all)) : MoreTemplates(world, all);
		}

		static List<string> Reachable(World world, Player player, List<ActorInfo> items, string factionOverride = null)
		{
			var faction = factionOverride ?? player.Faction.InternalName;
			var provided = player.PlayerActor.TraitsImplementing<ITechTreePrerequisite>().SelectMany(p => p.ProvidesPrerequisites).ToHashSet();
			if (factionOverride != null) // skirmish: the player prerequisites of another faction (player.<faction>)
			{
				provided.RemoveWhere(x => x != null && x.StartsWith("player.", StringComparison.Ordinal));
				foreach (var ppi in player.PlayerActor.Info.TraitInfos<ProvidesPrerequisiteInfo>())
					if (ppi.Factions.Count == 0 || ppi.Factions.Contains(faction))
						provided.Add(ppi.Prerequisite ?? "player");
			}

			foreach (var a in world.Actors.Where(a => a.Owner == player))
				foreach (var t in a.TraitsImplementing<ITechTreePrerequisite>())
					provided.UnionWith(t.ProvidesPrerequisites.Where(p => p != null));
			// What an owned actor deploys into (Atreides 06a's mcv -> construction_yard) counts as owned.
			var deployed = world.Actors.Where(a => a.Owner == player).SelectMany(a => a.Info.TraitInfos<TransformsInfo>())
				.Select(t => world.Map.Rules.Actors[t.IntoActor]).ToList();
			foreach (var ai in deployed)
				foreach (var ppi in ai.TraitInfos<ProvidesPrerequisiteInfo>())
					if (ppi.Factions.Count == 0 || ppi.Factions.Contains(faction))
						provided.Add(ppi.Prerequisite ?? ai.Name);
			var reachable = new List<string>();
			// A queue needs a producer: an owned actor or a reachable item with Production of its type (fixed point:
			// a player without producers -- Neutral, Creeps, the Smugglers' starport -- reaches nothing).
			var producers = world.Actors.Where(a => a.Owner == player).SelectMany(a => a.Info.TraitInfos<ProductionInfo>())
				.Concat(deployed.SelectMany(ai => ai.TraitInfos<ProductionInfo>())).SelectMany(pi => pi.Produces).ToHashSet();
			for (var changed = true; changed;)
			{
				changed = false;
				foreach (var ai in items.Where(i => !reachable.Contains(i.Name)))
				{
					var ok = ai.TraitInfo<BuildableInfo>().Prerequisites.All(p =>
					{
						var q = p.Replace("~", "");
						return q.StartsWith('!') || provided.Contains(q);
					}) && ai.TraitInfo<BuildableInfo>().Queue.Any(producers.Contains);
					if (!ok)
						continue;
					foreach (var pi in ai.TraitInfos<ProductionInfo>())
						producers.UnionWith(pi.Produces);
					reachable.Add(ai.Name);
					provided.Add(ai.Name);
					foreach (var ppi in ai.TraitInfos<ProvidesPrerequisiteInfo>())
						if (ppi.Factions.Count == 0 || ppi.Factions.Contains(faction))
							provided.Add(ppi.Prerequisite ?? ai.Name);
					changed = true;
				}
			}

			// A queue needs a producer: an owned actor or a reachable item with Production of its type.
			var produced = world.Actors.Where(a => a.Owner == player).SelectMany(a => a.Info.TraitInfos<ProductionInfo>())
				.Concat(deployed.SelectMany(ai => ai.TraitInfos<ProductionInfo>()))
				.Concat(reachable.SelectMany(n => world.Map.Rules.Actors[n].TraitInfos<ProductionInfo>()))
				.SelectMany(pi => pi.Produces).ToHashSet();
			return items.Where(i => reachable.Contains(i.Name) && i.TraitInfo<BuildableInfo>().Queue.Any(produced.Contains))
				.Select(i => i.Name).ToList();
		}

		static List<string> MoreTemplates(World world, List<string> reachable)
		{
			var all = new List<string>(reachable);
			foreach (var name in reachable)
			{
				var fa = world.Map.Rules.Actors[name].TraitInfoOrDefault<FreeActorWithDeliveryInfo>();
				if (fa != null)
				{
					all.Add(fa.Actor);
					all.Add(fa.DeliveringActor.ToLowerInvariant());
				}
			}

			foreach (var a in world.Actors)
				foreach (var s in a.TraitsImplementing<SpawnActorOnDeath>())
					if (a.Info.HasTraitInfo<SpiceBloomInfo>() || a.Info.Name == "spicebloom.spawnpoint")
						all.Add(s.Info.Actor);

			// The bloom's own SpawnActorOnDeath (the spawn point it leaves when it bursts) and the
			// ActorSpawnManager's actors (sandworms): plan P9 (D2kCreeps).
			foreach (var name in all.ToList())
				if (world.Map.Rules.Actors[name].HasTraitInfo<SpiceBloomInfo>())
					all.AddRange(world.Map.Rules.Actors[name].TraitInfos<SpawnActorOnDeathInfo>().Select(s => s.Actor));
			// ... and the bloom that spawn point grows again (a map without a spawn point actor: Atreides 04).
			foreach (var name in all.ToList())
				if (name == "spicebloom.spawnpoint")
					all.AddRange(world.Map.Rules.Actors[name].TraitInfos<SpawnActorOnDeathInfo>().Select(s => s.Actor));
			// What a map actor's Transforms turns it into (the script's Deploy: 03b's debris -> sandworm.script).
			foreach (var a in world.Actors)
				foreach (var t in a.Info.TraitInfos<TransformsInfo>())
					all.Add(t.IntoActor);
			var asm = world.WorldActor.Info.TraitInfoOrDefault<ActorSpawnManagerInfo>();
			if (asm != null)
				all.AddRange(asm.Actors);

			// The transport a starport delivery arrives in (ProductionBulkAirdrop.ActorType: the frigate), for a reachable or
			// a map starport.
			// ... and what a support power produces (ProduceActorPower: the palace's Fremen / saboteur).
			foreach (var name in all.ToList().Concat(world.Actors.Select(a => a.Info.Name)))
			{
				foreach (var pba in world.Map.Rules.Actors[name].TraitInfos<ProductionBulkAirdropInfo>())
					all.Add(pba.ActorType.ToLowerInvariant());
				foreach (var pap in world.Map.Rules.Actors[name].TraitInfos<ProduceActorPowerInfo>())
					all.AddRange(pap.Actors.Select(n => n.ToLowerInvariant()));
				// ... and an AirstrikePower's aircraft and camera (a buildable high tech factory's ornithopter strike)
				foreach (var ap in world.Map.Rules.Actors[name].TraitInfos<AirstrikePowerInfo>())
				{
					all.Add(ap.UnitType.ToLowerInvariant());
					if (ap.CameraActor != null)
						all.Add(ap.CameraActor.ToLowerInvariant());
				}
			}

			// What a template's Transforms turns it into (a delivered mcv -> construction_yard: Ordos 05's frigate).
			foreach (var name in all.ToList())
				foreach (var t in world.Map.Rules.Actors[name].TraitInfos<TransformsInfo>())
					all.Add(t.IntoActor);
			// What selling a building spawns (SpawnActorsOnSell: the conyard's engineers / light infantry ...): sold
			// buildings are those of the world and of every template; a type left out would abort the sale.
			foreach (var name in all.ToList().Concat(world.Actors.Select(a => a.Info.Name)))
				foreach (var sas in world.Map.Rules.Actors[name].TraitInfos<SpawnActorsOnSellInfo>())
					all.AddRange(sas.GuaranteedActorTypes.Concat(sas.ActorTypes).Select(n => n.ToLowerInvariant()));

			return all.Distinct().ToList();
		}

		// The husks a killed unit leaves (SpawnActorOnDeath fired by Killed, D2kUnits), of the world's
		// actors and of every template, transitively (aircraft husks too: FallsToEarth, CMB12; the carryalls' as well:
		// a reinforcement carryall can be shot down in flight).
		// A KillsSelf that can fire (unconditional or enabled by a GrantConditionOnTerrain: the bloom's
		// spawn point); its SpawnActorOnDeath is exported here, not as a husk. A KillsSelf on a condition
		// nothing grants (rock_avalanche: cliff avalanches are not modelled) never fires.
		public static bool KillsSelfFires(ActorInfo info)
		{
			foreach (var ks in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "KillsSelfInfo"))
			{
				var requires = (BooleanExpression)ks.GetType().GetField("RequiresCondition").GetValue(ks);
				if (requires == null || info.TraitInfos<GrantConditionOnTerrainInfo>().Any(g => g.Condition == requires.Expression))
					return true;
			}

			return false;
		}

		public static void AddHusks(World world, List<string> names)
		{
			var types = world.Actors.Select(a => a.Info.Name).Concat(names).Distinct().ToList();
			for (var i = 0; i < types.Count; i++)
			{
				var info = world.Map.Rules.Actors[types[i]];
				if (info.HasTraitInfo<SpiceBloomInfo>() || KillsSelfFires(info))
					continue;
				foreach (var sp in info.TraitInfos<SpawnActorOnDeathInfo>())
				{
					var name = sp.Actor.ToLowerInvariant();
					if (sp.RequiresCondition?.Expression == "being-demolished" || names.Contains(name))
						continue;
					names.Add(name);
					types.Add(name);
				}
			}
		}

		// Template actors, created outside the world (cell 0,0, the playable player) after every other export.
		public static List<Actor> CreateTemplates(World world, List<string> names, string faction = null)
		{
			var player = world.Players.First(p => p.PlayerReference.Playable);
			// RequiresSpecificOwners: the first valid owner (Neutral for the bloom, Creeps for the worm).
			Player Owner(string n)
			{
				var rso = world.Map.Rules.Actors[n].TraitInfoOrDefault<RequiresSpecificOwnersInfo>();
				return rso == null ? player : world.Players.First(p => rso.ValidOwnerNames.Contains(p.InternalName));
			}

			return names.Select(n => world.CreateActor(false, n,
			[
				new LocationInit(new CPos(0, 0)),
				new OwnerInit(Owner(n)),
				new FactionInit(faction ?? player.Faction.InternalName),
			])).ToList();
		}

		public static byte[] Export(World world, List<Actor> actors, List<string> templateNames, List<Actor> templates, uint nextActorId)
		{
			var map = world.Map;
			using var s = new MemoryStream();
			Be32(s, (int)nextActorId);
			var terrain = map.Rules.TerrainInfo.TerrainTypes;
			s.WriteByte((byte)terrain.Length);
			foreach (var t in terrain)
				Str(s, t.Type);
			int w = map.MapSize.Width, h = map.MapSize.Height;
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
					s.WriteByte(map.Rules.TerrainInfo.GetTerrainIndex(map.Tiles[new CPos(x, y)]));

			var locomotors = world.WorldActor.TraitsImplementing<Locomotor>().ToList();
			s.WriteByte((byte)locomotors.Count);
			foreach (var l in locomotors)
				foreach (var t in terrain)
				{
					var ok = l.Info.TerrainSpeeds.TryGetValue(t.Type, out var ti);
					Be16(s, ok ? ti.Cost : short.MaxValue);
					Be32(s, ok ? ti.Speed : 0);
				}

			Be16(s, map.AllEdgeCells.Count);
			foreach (var c in map.AllEdgeCells)
			{
				Be16(s, c.X); Be16(s, c.Y);
			}

			var rl = world.WorldActor.Info.TraitInfo<ResourceLayerInfo>();
			if (rl.ResourceTypes.Count != 1)
				throw new InvalidDataException("exactly one resource type supported");
			var (resName, res) = rl.ResourceTypes.First();
			var values = world.Players[0].PlayerActor.Info.TraitInfo<PlayerResourcesInfo>().ResourceValues;
			Str(s, resName);
			Be32(s, values.GetValueOrDefault(resName));
			s.WriteByte(res.MaxDensity);
			s.WriteByte((byte)TerrainIndex(map, res.TerrainType));
			TerrainSet(s, map, res.AllowedTerrainTypes);
			var layer = world.WorldActor.Trait<IResourceLayer>();
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
				{
					var c = layer.GetResource(new CPos(x, y));
					if (c.Type != null && c.Type != resName)
						throw new InvalidDataException("unknown resource type " + c.Type);
					s.WriteByte(c.Type == null ? (byte)0 : c.Density);
				}

			var mbr = world.WorldActor.TraitOrDefault<MapBuildRadius>();
			if (mbr != null && mbr.AllyBuildRadiusEnabled)
				throw new InvalidDataException("ally build radius not modelled");

			var players = world.Players.ToList();
			s.WriteByte((byte)players.Count);
			foreach (var p in players)
			{
				var pr = p.PlayerActor.Trait<PlayerResources>();
				Be32(s, pr.Cash); Be32(s, pr.Resources); Be32(s, pr.ResourceCapacity);
				var pm = p.PlayerActor.TraitOrDefault<PowerManager>();
				s.WriteByte((byte)(pm != null ? 1 : 0));
				Be32(s, pm?.PowerProvided ?? 0); Be32(s, pm?.PowerDrained ?? 0);
				Strs(s, p.PlayerActor.TraitsImplementing<ITechTreePrerequisite>().SelectMany(t => t.ProvidesPrerequisites).Where(x => x != null));
				var dev = p.PlayerActor.Trait<DeveloperMode>();
				if (dev.AllTech || dev.FastBuild || dev.BuildAnywhere || dev.UnlimitedPower)
					throw new InvalidDataException("developer cheats not modelled");
				// The ClassicProductionQueues and the BulkProductionQueue (the starport; the script's Build only uses the classic
				// ones -- it returns false for starport items, as in OpenRA), in trait order.
				var queues = p.PlayerActor.TraitsImplementing<ProductionQueue>().Where(q => q is ClassicProductionQueue || q is BulkProductionQueue).ToList();
				s.WriteByte((byte)queues.Count);
				foreach (var queue in queues)
					WriteQueue(s, p, queue, templateNames);
			}

			s.WriteByte((byte)templates.Count);
			for (var i = 0; i < templates.Count; i++)
			{
				CheckTicks(templates[i]);
				Str(s, templateNames[i]);
				WriteActor(s, templates[i], world, templateNames, new CPos(0, 0));
			}

			Be16(s, actors.Count);
			foreach (var a in actors)
				WriteActor(s, a, world, templateNames, new CPos(0, 0));

			var deliveries = LoadDeliveries(world);
			s.WriteByte((byte)deliveries.Count);
			foreach (var (refinery, carrier, cargo, edge) in deliveries)
			{
				Be16(s, actors.IndexOf(refinery));
				Be32(s, (int)carrier.ActorID); Be32(s, (int)cargo.ActorID);
				Be16(s, edge.X); Be16(s, edge.Y);
			}

			// ECO5: the producible types left out of the templates (Unexported): the native world aborts if one is ordered.
			Strs(s, unexported);

			Console.WriteLine($"  economy: {templates.Count} templates ({string.Join(", ", templateNames)}); not exported: {string.Join(", ", unexported)}");
			return s.ToArray();
		}

		// FreeActorWithDelivery.TraitEnabled runs in a map refinery's constructor: its carrier (ActorID + 1,
		// added at the load's frame end, in the world at tick 0 with DeliverUnit > Fly(edge) > RemoveSelf) and
		// cargo (+ 2, not in the world). The edge cell was drawn from SharedRandom during the load.
		public static List<(Actor Refinery, Actor Carrier, Actor Cargo, CPos Edge)> LoadDeliveries(World world)
		{
			var list = new List<(Actor, Actor, Actor, CPos)>();
			// The carrier is added at the load's frame end: not in World.Actors yet, but in the trait dictionary.
			foreach (var pair in world.ActorsWithTrait<Carryall>().OrderBy(p => p.Actor.ActorID).ToList())
			{
				var (c, ca) = (pair.Actor, pair.Trait);
				if (ca.State != Carryall.CarryallState.Carrying || c.Disposed)
					continue;
				var refinery = world.ActorsWithTrait<FreeActorWithDelivery>().Select(p => p.Actor).FirstOrDefault(a => a.ActorID == c.ActorID - 1);
				if (refinery != null && !refinery.IsInWorld)
					continue; // a template refinery's delivery (CreateTemplates)
				var cargo = ca.Carryable;
				var deliver = c.CurrentActivity;
				var fly = deliver?.NextActivity;
				if (refinery == null || cargo == null || cargo.ActorID != c.ActorID + 1 || deliver.GetType().Name != "DeliverUnit" ||
					fly == null || fly.GetType().Name != "Fly" || fly.NextActivity?.GetType().Name != "RemoveSelf")
					throw new InvalidDataException($"{c.Info.Name} {c.ActorID}: a carryall carrying at tick 0 that is not a map refinery's delivery");
				var edge = world.Map.CellContaining(Field<Target>(fly, "target").CenterPosition);
				list.Add((refinery, c, cargo, edge));
			}

			return list;
		}

		static void WriteQueue(Stream s, Player p, ProductionQueue queue, List<string> templateNames)
		{
				var qi = queue.Info;
				var bulk = queue as BulkProductionQueue;
				Str(s, qi.Type);
				if ((qi.PayUpFront && bulk == null) || qi.BuildDurationModifier != 100 || qi.Factions.Count > 0 || qi.InfiniteBuildLimit >= 0)
					throw new InvalidDataException($"{qi.Type} queue settings not modelled");
				Be32(s, qi.LowPowerModifier);
				var ci = qi as ClassicProductionQueueInfo;
				s.WriteByte((byte)(ci != null && ci.SpeedUp ? 1 : 0));
				var reduction = ci?.BuildTimeSpeedReduction ?? [];
				s.WriteByte((byte)reduction.Length);
				foreach (var r in reduction)
					Be32(s, r);
				Be32(s, qi.ItemLimit); Be32(s, qi.QueueLimit); Be32(s, qi.InfiniteBuildLimit);
				// ECO9: u8 bulk (BulkProductionQueue); if 1: i32 MaxCapacity, DeliveryDelay; u8 PayUpFront, RefundUndeliveredActors
				s.WriteByte((byte)(bulk != null ? 1 : 0));
				if (bulk != null)
				{
					var bi0 = (BulkProductionQueueInfo)qi;
					Be32(s, bi0.MaxCapacity); Be32(s, bi0.DeliveryDelay);
					s.WriteByte((byte)(bi0.PayUpFront ? 1 : 0));
					s.WriteByte((byte)(bi0.RefundUndeliveredActors ? 1 : 0));
				}
				var producible = Field<System.Collections.IDictionary>(queue, "Producible").Keys.Cast<ActorInfo>()
					.Where(ai => templateNames.Contains(ai.Name)).ToList();
				s.WriteByte((byte)producible.Count);
				foreach (var ai in producible)
				{
					var bi = ai.TraitInfo<BuildableInfo>();
					if (bi.BuildAtProductionType != null || bi.ForceFaction != null)
						throw new InvalidDataException($"{ai.Name}: Buildable settings not modelled");
					s.WriteByte((byte)templateNames.IndexOf(ai.Name));
					Be32(s, queue.GetProductionCost(ai));
					// ProductionQueue.GetBuildTime (the base class's, without ClassicProductionQueue's speed-up)
					var time = bi.BuildDuration == -1 ? queue.GetProductionCost(ai) : bi.BuildDuration;
					var mods = ai.TraitInfos<IProductionTimeModifierInfo>().Select(t => t.GetProductionTimeModifier(p.PlayerActor.Trait<TechTree>(), qi.Type))
						.Append(bi.BuildDurationModifier).Append(qi.BuildDurationModifier);
					Be32(s, Util.ApplyPercentageModifiers(time, mods));
					Be32(s, bi.BuildLimit);
					Strs(s, bi.Prerequisites);
				}
		}
	}
}
