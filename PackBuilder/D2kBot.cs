// D2kBot -- the campaign bot's modules the mission script can switch on (Atreides 03a / 03b above easy:
// player.GrantCondition("base-rebuilder") enables BaseBuilderBotModule@Ordos), read from the REAL world's
// player actor at tick 0. Only BaseBuilderBotModules whose RequiresCondition is one ExternalCondition of
// the player actor are exported; a module enabled at tick 0 or one using a part the native world does not
// model (naval production, refinery selling, plugs, building variants, building delays) is a hard error.
//
// The bot modules draw from World.LocalRandom, which OpenRA seeds from the clock: OpenRA.WorldHarness gives
// them their own MersenneTwister(0) (BotTickSwap), and so does the native world (SimWorld::botRandom_).
//
// "bot" BOT2 (BOT2: + u8 resources valuable after the ResourceMapBotModule interval), big-endian; str = u8 length + ASCII:
//   u8 player count (World.Players order); per player: u8 an active ModularBot (Player.IsBot)
//   i32 ResourceMapBotModule.UpdateResourceMapInverval (-1: none; it ticks for every active bot: one draw)
//   u8 module count; per module:
//     str RequiresCondition (an ExternalCondition of the player actor)
//     u8 n; str BuildingQueues[n] (FrozenSet order), then u8 n; str DefenseQueues[n]
//     7 type sets (ConstructionYard, Refinery, Power, Production, Tech, Silo, Defense): u8 n; str[n]
//     i32 MinBaseRadius, MaxBaseRadius, MinimumExcessPower, MaximumExcessPower, ExcessPowerIncrement,
//       ExcessPowerIncreaseThreshold, InititalMinimumRefineryCount, AdditionalMinimumRefineryCount,
//       StructureProductionInactiveDelay, StructureProductionActiveDelay, StructureProductionRandomBonusDelay,
//       MaximumFailedPlacementAttempts, MaxResourceCellsToCheck, NewProductionCashThreshold,
//       NewProductionChance, RallyPointScanRadius, ProductionMinCashRequirement, AssignRallyPointsInterval,
//       CheckBestResourceLocationInterval, PerExpansionTolerateOnCash
//     u8 n; i32 ExpansionTolerate[n]; u8 n; i32 ForceExpansionTolerate[n]
//     u8 n; per BuildingFractions entry (FrozenDictionary enumeration order): str name, i32 percent
//     u8 n; per BuildingLimits entry: str name, i32 limit
//   u16 n; per actor type with a BuildingInfo (rules order): str name; i32 sum of the EnabledByDefault Power
//     amounts; u8 has a Plug / PlaceBuildingVariants (the native world aborts if the bot picks one)
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kBot
	{
		public const uint TypeBOT2 = 0x424F5432;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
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

		public static byte[] Export(World world)
		{
			using var s = new MemoryStream();
			var players = world.Players.ToList();
			s.WriteByte((byte)players.Count);
			foreach (var p in players)
				s.WriteByte((byte)(p.IsBot ? 1 : 0));

			var playerInfo = world.Map.Rules.Actors[SystemActors.Player];
			var external = playerInfo.TraitInfos<ExternalConditionInfo>().Select(e => e.Condition).ToHashSet();
			var exported = new List<BaseBuilderBotModuleInfo>();
			foreach (var m in playerInfo.TraitInfos<BaseBuilderBotModuleInfo>())
			{
				var vars = m.RequiresCondition?.Variables.ToList() ?? [];
				foreach (var p in players)
					if (p.PlayerActor.TraitsImplementing<BaseBuilderBotModule>().Any(t => t.Info == m && !t.IsTraitDisabled))
						throw new InvalidDataException($"{p.InternalName}: a BaseBuilderBotModule enabled at tick 0 is not modelled");
				if (vars.Count != 1 || m.RequiresCondition.Expression != vars[0] || !external.Contains(vars[0]))
					continue; // never enabled here (the skirmish AIs' enable-*-ai conditions)
				if (m.NavalProductionTypes.Count > 0 || m.SellRefineryInterval >= 0 ||
					m.BuildingDelays != null || m.BuildingFractions == null || m.BuildingLimits == null)
					throw new InvalidDataException("BaseBuilderBotModule: naval production, refinery selling, building delays not modelled");
				exported.Add(m);
			}

			// ResourceMapBotModule is no ConditionalTrait: it ticks for every active bot whatever its
			// RequiresCondition says. Its only effect outside itself is one LocalRandom draw on its first tick
			// (the BaseBuilderBotModule's ResourceMapModule uses only ValuableResourceTypes, checked below).
			var maps = playerInfo.TraitInfos<ResourceMapBotModuleInfo>().ToList();
			if (maps.Count > 1 || maps.Any(r => r.ValuableResourceTypes.Any(t => t != "spice")))
				throw new InvalidDataException("ResourceMapBotModule: only one, valuing spice only, is modelled");
			Be32(s, maps.Count == 1 ? maps[0].UpdateResourceMapInverval : -1);

			// BaseBuilderBotModule's ResourceMapModule (always enabled when present) counts only ValuableResourceTypes, compared
			// with the ResourceLayer's type names case-sensitively: d2k values "spice", its type is "Spice" -- nothing counts.
			var resourceTypes = world.WorldActor.Info.TraitInfos<ResourceLayerInfo>().SelectMany(r => r.ResourceTypes.Keys).ToList();
			s.WriteByte((byte)(maps.Count == 0 || resourceTypes.All(maps[0].ValuableResourceTypes.Contains) ? 1 : 0));

			s.WriteByte((byte)exported.Count);
			foreach (var m in exported)
			{
				Str(s, m.RequiresCondition.Expression);
				Strs(s, m.BuildingQueues);
				Strs(s, m.DefenseQueues);
				Strs(s, m.ConstructionYardTypes);
				Strs(s, m.RefineryTypes);
				Strs(s, m.PowerTypes);
				Strs(s, m.ProductionTypes);
				Strs(s, m.TechTypes);
				Strs(s, m.SiloTypes);
				Strs(s, m.DefenseTypes); // the native world aborts when one is to be placed (PlaceDefenseTowardsEnemyChance)
				foreach (var v in new[]
				{
					m.MinBaseRadius, m.MaxBaseRadius, m.MinimumExcessPower, m.MaximumExcessPower, m.ExcessPowerIncrement,
					m.ExcessPowerIncreaseThreshold, m.InititalMinimumRefineryCount, m.AdditionalMinimumRefineryCount,
					m.StructureProductionInactiveDelay, m.StructureProductionActiveDelay, m.StructureProductionRandomBonusDelay,
					m.MaximumFailedPlacementAttempts, m.MaxResourceCellsToCheck, m.NewProductionCashThreshold,
					m.NewProductionChance, m.RallyPointScanRadius, m.ProductionMinCashRequirement, m.AssignRallyPointsInterval,
					m.CheckBestResourceLocationInterval, m.PerExpansionTolerateOnCash
				})
					Be32(s, v);
				s.WriteByte((byte)m.ExpansionTolerate.Length);
				foreach (var v in m.ExpansionTolerate)
					Be32(s, v);
				s.WriteByte((byte)m.ForceExpansionTolerate.Length);
				foreach (var v in m.ForceExpansionTolerate)
					Be32(s, v);
				s.WriteByte((byte)m.BuildingFractions.Count);
				foreach (var kv in m.BuildingFractions)
				{
					Str(s, kv.Key);
					Be32(s, kv.Value);
				}

				s.WriteByte((byte)m.BuildingLimits.Count);
				foreach (var kv in m.BuildingLimits)
				{
					Str(s, kv.Key);
					Be32(s, kv.Value);
				}
			}

			var buildings = world.Map.Rules.Actors.Values.Where(a => a.HasTraitInfo<BuildingInfo>()).ToList();
			Be16(s, buildings.Count);
			foreach (var a in buildings)
			{
				Str(s, a.Name);
				Be32(s, a.TraitInfos<PowerInfo>().Where(i => i.EnabledByDefault).Sum(p => p.Amount));
				s.WriteByte((byte)(a.HasTraitInfo<PlugInfo>() || a.TraitInfoOrDefault<PlaceBuildingVariantsInfo>()?.Actors != null ? 1 : 0));
			}

			Console.WriteLine($"  bot: {exported.Count} conditional base builder module(s), {buildings.Count} building types");
			return s.ToArray();
		}
	}
}
