// D2kBot3 -- the skirmish bots' modules (OpenRA.Mods.Common ModularBot + every BotModule of the Player actor), read
// from the REAL world's player actors at tick 0. "bot3" BOT3, big-endian; str = u16 length + ASCII.
//
// It carries EVERY module's settings (all public fields of its Info, by reflection: no hand-written per-module encoder to
// fall out of date), so the native bot packages (economy / base, combat / squads, support powers) read their parts of one
// self-describing tree instead of a pack entry each.
//
//   u8 player count (World.Players order); per player:
//       u8 an active ModularBot (Player.IsBot), str bot Type ("" none), u16 n + (str condition, i32 tokens) the conditions the
//       player actor has granted at tick 0 (GrantConditionOnBotOwner: enable-omnius-ai, ...; Actor.conditionCache, name order)
//   u16 module count; per module (the player actor's traits implementing any IBot* interface, in trait = tick order):
//       str trait type name (ModularBot modules: "UnitBuilderBotModule", ...), str RequiresCondition expression ("" none),
//       u8 test-off (the harness removed the module from the bot: lobby "botoff"), u32 IBot* interface mask (see Mask),
//       u8 enabled-at-tick-0 for each player, value Info (an object)
//   u16 n; per GrantConditionOnBotOwner of the player actor: str condition, u16 m, str Bots[m]
//   u16 n; per conditional ProvidesPrerequisite of the player actor: str prerequisite, u16 m, str Factions[m], str RequiresCondition
//   u8 the ResourceMapBotModule values the ResourceLayer's types (d2k: 0, "spice" vs "Spice")
//   u16 n; per actor type of the rules (rules order): str name, i32 flags (1 BuildingInfo, 2 ITargetable, 4 Husk, 8 Harvester,
//       16 Transforms, 32 Mobile, 64 Aircraft, 128 Plug / PlaceBuildingVariants (the native world aborts if the bot picks one),
//       256 IMove, 512 AttackBase, 1024 BaseProvider), i32 sum of the EnabledByDefault Power amounts, i32 Valued.Cost
//   per player (World.Players order): u16 n; per production queue (trait order): str Info.Type, u16 n; per Producible key (rules order):
//       str name, u8 n + str Buildable.Prerequisites[n], i32 BuildLimit, i32 Valued.Cost
//
// value := 'N' | 'B' u8 | 'I' i32 | 'S' str | 'L' u16 n value*n | 'D' u16 n (value value)*n (dictionary, enumeration order)
//        | 'O' u16 n (str field, value)*n (a class: its public instance fields). Enums are 'S', WDist 'I' (its Length),
// BitSet<T> 'L' of 'S'. FrozenDictionary / FrozenSet / ImmutableArray keep their enumeration order (what ModularBot sees).
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Mods.Common.Traits;
using OpenRA.Support;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kBot3
	{
		public const uint TypeBOT3 = 0x424F5433;

		// The interface mask: bit 0 IBotTick, 1 IBotRespondToAttack, 2 IBotPositionsUpdated, 3 IBotNotifyIdleBaseUnits,
		// 4 IBotRequestUnitProduction, 5 IBotRequestPauseUnitProduction, 6 IBotEnabled, 7 IBotBaseExpansion,
		// 8 IBotSuggestRefineryProduction, 9 INotifyDamage (the player actor's: ModularBot's dispatch)
		static readonly Type[] Interfaces =
		[
			typeof(IBotTick), typeof(IBotRespondToAttack), typeof(IBotPositionsUpdated), typeof(IBotNotifyIdleBaseUnits),
			typeof(IBotRequestUnitProduction), typeof(IBotRequestPauseUnitProduction), typeof(IBotEnabled), typeof(IBotBaseExpansion),
			typeof(IBotSuggestRefineryProduction)
		];

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			Be16(s, b.Length);
			s.Write(b, 0, b.Length);
		}

		static object InfoOf(object trait)
		{
			var t = trait.GetType();
			return t.GetProperty("Info", BindingFlags.Public | BindingFlags.Instance)?.GetValue(trait)
				?? t.GetField("Info", BindingFlags.Public | BindingFlags.Instance)?.GetValue(trait);
		}

		static void Value(Stream s, object v)
		{
			switch (v)
			{
				case null: s.WriteByte((byte)'N'); return;
				case bool b: s.WriteByte((byte)'B'); s.WriteByte((byte)(b ? 1 : 0)); return;
				case int or uint or short or ushort or byte or sbyte or long:
					s.WriteByte((byte)'I'); Be32(s, checked((int)Convert.ToInt64(v))); return;
				case string str: s.WriteByte((byte)'S'); Str(s, str); return;
				case Enum e: s.WriteByte((byte)'S'); Str(s, e.ToString()); return;
				case WDist d: s.WriteByte((byte)'I'); Be32(s, d.Length); return;
				case BooleanExpression be: s.WriteByte((byte)'S'); Str(s, be.Expression); return;
			}

			var t = v.GetType();
			if (v is IEnumerable en)
			{
				var isDictionary = t.GetInterfaces().Any(i => i.IsGenericType &&
					(i.GetGenericTypeDefinition() == typeof(IReadOnlyDictionary<,>) || i.GetGenericTypeDefinition() == typeof(IDictionary<,>)));
				var items = en.Cast<object>().ToList();
				s.WriteByte((byte)(isDictionary ? 'D' : 'L'));
				Be16(s, items.Count);
				foreach (var item in items)
					if (isDictionary)
					{
						dynamic kv = item;
						Value(s, (object)kv.Key);
						Value(s, (object)kv.Value);
					}
					else
						Value(s, item);
				return;
			}

			if (t.IsClass || t.IsValueType)
			{
				var fields = t.GetFields(BindingFlags.Public | BindingFlags.Instance);
				s.WriteByte((byte)'O');
				Be16(s, fields.Length);
				foreach (var f in fields)
				{
					Str(s, f.Name);
					Value(s, f.GetValue(v));
				}

				return;
			}

			throw new InvalidDataException("BOT3: cannot export a " + t);
		}

		// Info fields declared by the module's own Info class (ConditionalTraitInfo / TraitInfo carry the rest).
		static void InfoObject(Stream s, object info)
		{
			var fields = info.GetType().GetFields(BindingFlags.Public | BindingFlags.Instance | BindingFlags.DeclaredOnly);
			s.WriteByte((byte)'O');
			Be16(s, fields.Length);
			foreach (var f in fields)
			{
				Str(s, f.Name);
				Value(s, f.GetValue(info));
			}
		}

		// A skirmish bot: some bot player has a UnitBuilderBotModule enabled at tick 0 (GrantConditionOnBotOwner's enable-*-ai).
		// A skirmish pack (D2kSkirmish: the reference world has no bots, SimWorld::SkirmishStart activates them) carries the bot
		// modules whenever the player actor has them.
		public static bool Wanted(World world) =>
			D2kSkirmish.Active ? world.Players.Any(p => p.PlayerActor.TraitsImplementing<UnitBuilderBotModule>().Any())
				: world.Players.Any(p => p.IsBot && p.PlayerActor.TraitsImplementing<UnitBuilderBotModule>().Any(t => !t.IsTraitDisabled));

		static string BotType(object bot)
		{
			var info = bot.GetType().GetField("info", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(bot);
			return (string)info.GetType().GetField("Type").GetValue(info);
		}

		public static byte[] Export(World world)
		{
			using var s = new MemoryStream();
			var players = world.Players.ToList();
			s.WriteByte((byte)players.Count);
			var conditionField = typeof(Actor).GetField("conditionCache", BindingFlags.Instance | BindingFlags.NonPublic);
			foreach (var p in players)
			{
				var bot = p.PlayerActor.TraitsImplementing<object>().FirstOrDefault(t => t.GetType().Name == "ModularBot" &&
					(bool)t.GetType().GetField("IsEnabled").GetValue(t)); // the activated one of the personalities
				s.WriteByte((byte)(p.IsBot ? 1 : 0));
				Str(s, bot != null && p.IsBot ? BotType(bot) : "");
				var conditions = ((Dictionary<string, int>)conditionField.GetValue(p.PlayerActor)).Where(kv => kv.Value > 0).OrderBy(kv => kv.Key, StringComparer.Ordinal).ToList();
				Be16(s, conditions.Count);
				foreach (var kv in conditions)
				{
					Str(s, kv.Key);
					Be32(s, kv.Value);
				}
			}

			// The modules: any trait of a player actor that implements an IBot* interface (not ModularBot itself), in trait order.
			bool IsModule(object t) => t.GetType().Name != "ModularBot" && Interfaces.Any(i => i.IsInstanceOfType(t));
			var first = players.First(p => p.IsBot || D2kSkirmish.Active && p.PlayerActor.TraitsImplementing<UnitBuilderBotModule>().Any()).PlayerActor;
			var modules = first.TraitsImplementing<object>().Where(IsModule).ToList();
			var off = HeadlessBotOff();
			Be16(s, modules.Count);
			foreach (var m in modules)
			{
				var info = InfoOf(m);
				var cond = m is IDisabledTrait ? (info as ConditionalTraitInfo)?.RequiresCondition?.Expression ?? "" : ""; // ResourceMapBotModule is no ConditionalTrait: always enabled
				Str(s, m.GetType().Name);
				Str(s, cond);
				s.WriteByte((byte)(WorldHarness.HeadlessWorld.IsBotOff(m.GetType().Name) ? 1 : 0));
				var mask = 0;
				for (var i = 0; i < Interfaces.Length; i++)
					if (Interfaces[i].IsInstanceOfType(m))
						mask |= 1 << i;
				Be32(s, mask);
				foreach (var p in players)
				{
					var mine = p.PlayerActor.TraitsImplementing<object>().Where(IsModule).ToList();
					var same = mine.Count == modules.Count ? mine[modules.IndexOf(m)] : null;
					if (same == null || same.GetType() != m.GetType())
						throw new InvalidDataException("BOT3: players differ in their bot modules");
					s.WriteByte((byte)(same is IDisabledTrait d && d.IsTraitDisabled ? 0 : 1));
				}

				if (info == null)
					throw new InvalidDataException("BOT3: " + m.GetType().Name + " has no Info");
				InfoObject(s, info);
			}

			// GrantConditionOnBotOwner of the player actor (the skirmish AIs' enable-*-ai conditions) and the player actor's
			// conditional ProvidesPrerequisite (global-auto-concrete for bots)
			var grants = first.Info.TraitInfos<GrantConditionOnBotOwnerInfo>().ToList();
			Be16(s, grants.Count);
			foreach (var g in grants)
			{
				Str(s, g.Condition);
				Be16(s, g.Bots.Length);
				foreach (var b in g.Bots)
					Str(s, b);
			}

			var provides = first.Info.TraitInfos<ProvidesPrerequisiteInfo>().Where(i => i.RequiresCondition != null).ToList();
			Be16(s, provides.Count);
			foreach (var pp in provides)
			{
				Str(s, pp.Prerequisite ?? first.Info.Name);
				Be16(s, pp.Factions.Count);
				foreach (var f in pp.Factions)
					Str(s, f);
				Str(s, pp.RequiresCondition.Expression);
			}

			// ResourceMapBotModule.ValuableResourceTypes against the ResourceLayer's type names (case-sensitive: d2k values "spice",
			// its type is "Spice" -- nothing counts, see BOT2)
			var maps = first.TraitsImplementing<ResourceMapBotModule>().Select(m => m.Info).ToList();
			var resourceTypes = world.WorldActor.Info.TraitInfos<ResourceLayerInfo>().SelectMany(r => r.ResourceTypes.Keys).ToList();
			s.WriteByte((byte)(maps.Count == 0 || resourceTypes.All(maps[0].ValuableResourceTypes.Contains) ? 1 : 0));

			// every actor type of the rules (rules order): flags, the building power sum, a Plug / PlaceBuildingVariants
			var types = world.Map.Rules.Actors.Values.ToList();
			Be16(s, types.Count);
			foreach (var a in types)
			{
				Str(s, a.Name);
				var f = 0;
				if (a.HasTraitInfo<BuildingInfo>()) f |= 1;
				if (a.HasTraitInfo<ITargetableInfo>()) f |= 2;       // ActorsHavingTrait<Targetable>
				if (a.HasTraitInfo<HuskInfo>()) f |= 4;
				if (a.HasTraitInfo<HarvesterInfo>()) f |= 8;
				if (a.HasTraitInfo<TransformsInfo>()) f |= 16;
				if (a.HasTraitInfo<MobileInfo>()) f |= 32;
				if (a.HasTraitInfo<AircraftInfo>()) f |= 64;
				if (a.HasTraitInfo<PlugInfo>() || a.TraitInfoOrDefault<PlaceBuildingVariantsInfo>()?.Actors != null) f |= 128;
				if (a.HasTraitInfo<IMoveInfo>()) f |= 256;
				if (a.HasTraitInfo<AttackBaseInfo>()) f |= 512;
				if (a.HasTraitInfo<BaseProviderInfo>()) f |= 1024;
				Be32(s, f);
				Be32(s, a.TraitInfos<PowerInfo>().Where(i => i.EnabledByDefault).Sum(p => p.Amount));
				Be32(s, a.TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
			}

			// every player's production queues (trait order): ProductionQueue.Producible's keys in order -- ModularBot's shuffles
			// run over BuildableItems(), which also holds the types the economy entry does not export (thumper, carryall)
			foreach (var p in players)
			{
				var queues = p.PlayerActor.TraitsImplementing<ProductionQueue>().ToList();
				Be16(s, queues.Count);
				foreach (var q in queues)
				{
					Str(s, q.Info.Type);
					var producible = (System.Collections.IDictionary)typeof(ProductionQueue).GetField("Producible", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).GetValue(q);
					Be16(s, producible.Count);
					foreach (ActorInfo a in producible.Keys)
					{
						var bi = a.TraitInfo<BuildableInfo>();
						Str(s, a.Name);
						s.WriteByte((byte)bi.Prerequisites.Length);
						foreach (var pre in bi.Prerequisites)
							Str(s, pre);
						Be32(s, bi.BuildLimit);
						Be32(s, a.TraitInfoOrDefault<ValuedInfo>()?.Cost ?? 0);
					}
				}
			}

			Console.WriteLine($"  bot3: {modules.Count} bot modules ({string.Join(" ", modules.Select(m => m.GetType().Name))}), {players.Count(p => p.IsBot)} bot players");
			return s.ToArray();
		}

		static HashSet<string> HeadlessBotOff() =>
			(WorldHarness.HeadlessWorld.BotOff ?? []).ToHashSet();
	}
}
