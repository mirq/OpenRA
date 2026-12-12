// D2kScript -- what the native world needs to run the map's mission script (plan P7), resolved the way
// OpenRA resolves it: LuaScriptInfo.Scripts in its own iteration order, each file read through
// Map.Open (map package first, then the mod's script folders); the fluent messages the scripts can
// name (every string literal of the scripts that FluentProvider knows), formatted by OpenRA's
// FluentProvider with placeholder arguments; the lobby options (ScriptLobbyDropdown values) and per
// actor the script-visible traits.
//
// "script" SCR5 (SCR5: + the render-only ExternalConditions at the end; SCR4: + the Valued cost table), big-endian; str = u8 length + UTF-8, text = u32 length + UTF-8:
//   u8 version (1)
//   i32 DateTime ticks per second (1000 / the default game speed's Timestep)
//   u8 local player (World.Players order: the harness / game client's slot)
//   u8 playerCount ("world" order); per player: u8 flags: 2 NonCombatant
//   u8 MissionObjectivesInfo.EarlyGameOver (Cooperative is refused)
//   u8 lobby option count; per option: str ID, str Value (ScriptLobbyDropdown)
//   u8 script count; per script: str name, text source
//   u16 message count; per message: str key, text formatted message, in which each argument `name`
//     reads "\u0001name\u0001" (UserInterface.GetFluentMessage substitutes the Lua values)
//   u16 actorCount ("world" order); per actor u16 flags (SCR3; SCR2: u8): 1 ScriptTriggers, 2 Huntable,
//     4 MustBeDestroyed, 8 CombatProperties (AttackBase + IMove: Hunt), 16 AutoTarget, 32 AttackMove,
//     64 MobileProperties (Mobile), 128 HealthProperties (IHealth), 256 RepairableBuildingProperties,
//     512 ProductionProperties (Production: Produce)

//   u8 templateCount ("economy" order); per template: u16 flags; u8 playerCount; per player (as owner)
//     u8 present (AutoTarget and a combatant owner); if 1: u8 AutoTarget.Stance (InitialStanceAI for
//     bots and non-playable owners), u8 n, per active AutoTargetPriority (priority order, with the
//     conditions this owner gives: stance, bot-owned) i32 Priority, u8 n + str ValidTargets,
//     u8 n + str InvalidTargets, u8 ValidRelationships, u8 off while attack-moving (SCR2: the bot-owned
//     ignore-creeps condition). (The "combat" record is the local player's.)
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Scripting;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kScript
	{
		public const uint TypeSCR5 = 0x53435235;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.UTF8.GetBytes(v);
			if (b.Length > 255)
				throw new InvalidDataException("string too long: " + v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static void Text(Stream s, string v)
		{
			var b = Encoding.UTF8.GetBytes(v);
			Be32(s, b.Length);
			s.Write(b, 0, b.Length);
		}

		// The map's scripts in LuaScriptInfo.Scripts order (a FrozenSet: its own order, not the YAML's).
		// HeadlessWorld drops LuaScriptInfo from the world it builds (noLua), so a fresh copy of the map
		// is asked.
		public static List<(string Name, string Source)> Scripts(ModData modData, string mapDir)
		{
			var map = D2kProbe.LoadMap(modData, mapDir);
			var info = map.Rules.Actors[SystemActors.World].TraitInfoOrDefault<LuaScriptInfo>();
			if (info == null)
				return [];
			return info.Scripts.Select(n => (n, map.Open(n).ReadAllText())).ToList();
		}

		static readonly Regex StringLiteral = new("\"([^\"\\\\\\n]*)\"|'([^'\\\\\\n]*)'");
		// Actor.Create("type", ...): also immobile types (Atreides 04's invisibleBlocker, upgrade.barracks).
		static readonly Regex ActorCreate = new("Actor\\.Create\\(\\s*\"([^\"]+)\"");
		static readonly Regex FluentVariable = new(@"\{\s*\$([A-Za-z][A-Za-z0-9_-]*)\s*\}");

		// Actor types the map's own scripts name (string literals that are actor types): the native
		// world creates them at runtime (Reinforcements), so they become economy templates. shortcut:
		// only the scripts inside the map package are scanned (campaign.lua names every unit type of
		// the campaign, most of them without a native port); a mission whose shared script creates
		// other types needs a wider scan.
		public static List<string> ActorTypes(ModData modData, string mapDir, World world)
		{
			var map = D2kProbe.LoadMap(modData, mapDir);
			var info = map.Rules.Actors[SystemActors.World].TraitInfoOrDefault<LuaScriptInfo>();
			if (info == null)
				return [];
			var types = new List<string>();
			foreach (var name in info.Scripts.Where(n => map.Package.Contains(n)))
			{
				var text = map.Open(name).ReadAllText();
				foreach (Match m in StringLiteral.Matches(text))
				{
					var lit = m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value;
					if (world.Map.Rules.Actors.TryGetValue(lit, out var ai) && !lit.StartsWith('^') && ai.HasTraitInfo<IMoveInfo>() && !types.Contains(lit))
						types.Add(lit);
				}

				foreach (Match m in ActorCreate.Matches(text))
				{
					var t = m.Groups[1].Value.ToLowerInvariant(); // Actor's constructor lowercases the type
					if (world.Map.Rules.Actors.ContainsKey(t) && !types.Contains(t))
						types.Add(t);
				}
			}

			return types;
		}

		// key -> the message's variables, from the .ftl sources (Fluent syntax: "key = ..." at the start
		// of a line, continuation lines indented).
		static Dictionary<string, List<string>> FluentVariables(string mapDir)
		{
			var vars = new Dictionary<string, List<string>>();
			var files = Directory.GetFiles("mods", "*.ftl", SearchOption.AllDirectories)
				.Concat(Directory.Exists(mapDir) ? Directory.GetFiles(mapDir, "*.ftl") : []); // an .oramap (zip) has none
			foreach (var file in files)
			{
				string key = null;
				foreach (var line in File.ReadAllLines(file))
				{
					var m = Regex.Match(line, @"^([A-Za-z][A-Za-z0-9_-]*)\s*=");
					if (m.Success)
					{
						key = m.Groups[1].Value;
						if (!vars.ContainsKey(key))
							vars[key] = [];
					}
					else if (line.Length == 0 || !char.IsWhiteSpace(line[0]))
						key = null;
					if (key == null)
						continue;
					foreach (Match v in FluentVariable.Matches(line))
						if (!vars[key].Contains(v.Groups[1].Value))
							vars[key].Add(v.Groups[1].Value);
				}
			}

			return vars;
		}

		static int Flags(ActorInfo ai)
		{
			var f = 0;
			if (ai.HasTraitInfo<ScriptTriggersInfo>())
				f |= 1;
			if (ai.HasTraitInfo<HuntableInfo>())
				f |= 2;
			if (ai.HasTraitInfo<MustBeDestroyedInfo>())
				f |= 4;
			if (ai.TraitInfoOrDefault<MustBeDestroyedInfo>()?.RequiredForShortGame == true)
				f |= 2048; // skirmish: MustBeDestroyed.RequiredForShortGame
			if (ai.HasTraitInfo<AttackBaseInfo>() && ai.HasTraitInfo<IMoveInfo>())
				f |= 8;
			if (ai.HasTraitInfo<AutoTargetInfo>())
				f |= 16;
			if (ai.HasTraitInfo<AttackMoveInfo>())
				f |= 32;
			if (ai.HasTraitInfo<MobileInfo>())
				f |= 64;
			if (ai.HasTraitInfo<IHealthInfo>())
				f |= 128;
			if (ai.HasTraitInfo<RepairableBuildingInfo>())
				f |= 256;
			if (ai.HasTraitInfo<ProductionInfo>())
				f |= 512;
			// UpdatesPlayerStatistics.Killed counts a unit death (PlayerStatistics.UnitsDead: Player.UnitsLost)
			if (ai.HasTraitInfo<UpdatesPlayerStatisticsInfo>() && !ai.HasTraitInfo<BuildingInfo>() && ai.HasTraitInfo<IPositionableInfo>())
				f |= 1024;
			return f;
		}

		public static byte[] Export(ModData modData, string mapDir, World world, List<Actor> actors, List<Actor> templates)
		{
			if (world.WorldActor.Trait<MapOptions>().ShortGame && !D2kSkirmish.Active) // skirmish: the native world reads the lobby option itself (flag 2048)
				throw new InvalidDataException("short game: HasNoRequiredUnits would count RequiredForShortGame only");
			using var s = new MemoryStream();
			s.WriteByte(1);
			var speeds = modData.GetOrCreate<GameSpeeds>();
			Be32(s, 1000 / speeds.Speeds[speeds.DefaultSpeed].Timestep);
			var players = world.Players.ToList();
			s.WriteByte((byte)players.IndexOf(world.LocalPlayer));
			s.WriteByte((byte)players.Count);
			foreach (var p in players)
				s.WriteByte((byte)(p.NonCombatant ? 2 : 0));
			var mo = world.Map.Rules.Actors[SystemActors.Player].TraitInfo<MissionObjectivesInfo>();
			if (mo.Cooperative)
				throw new InvalidDataException("cooperative MissionObjectives not supported");
			s.WriteByte((byte)(mo.EarlyGameOver ? 1 : 0));

			var options = world.WorldActor.TraitsImplementing<ScriptLobbyDropdown>().ToList();
			s.WriteByte((byte)options.Count);
			foreach (var o in options)
			{
				Str(s, o.Info.ID);
				Str(s, o.Value);
			}

			var scripts = Scripts(modData, mapDir);
			s.WriteByte((byte)scripts.Count);
			foreach (var (name, source) in scripts)
			{
				Str(s, name);
				Text(s, source);
			}

			var vars = FluentVariables(mapDir);
			var messages = new List<(string Key, string Text)>();
			foreach (var (_, source) in scripts)
				foreach (Match m in StringLiteral.Matches(source))
				{
					var key = m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value;
					if (key.Length == 0 || messages.Any(x => x.Key == key))
						continue;
					var args = vars.GetValueOrDefault(key, []).SelectMany(v => new object[] { v, "\u0001" + v + "\u0001" }).ToArray();
					if (FluentProvider.TryGetMessage(key, out var text, args))
						messages.Add((key, text));
				}

			Be16(s, messages.Count);
			foreach (var (key, text) in messages)
			{
				Str(s, key);
				Text(s, text);
			}

			// AutoTarget as it is for `owner` (one record of the owners table); asBot: Player.IsBot with a bot type (the skirmish's bot
			// flavour: InitialStanceAI and the bot-owned priorities for a slot the lobby gives a bot).
			static void OwnerRecord(Stream s, World world, Player owner, Actor a, bool asBot = false)
			{
				var wasBot = owner.IsBot;
				var wasType = owner.BotType;
				if (asBot)
				{
					typeof(Player).GetField("IsBot").SetValue(owner, true);
					typeof(Player).GetField("BotType").SetValue(owner, "omnius");
				}

				try
				{
						if (owner.NonCombatant || !a.Info.HasTraitInfo<AutoTargetInfo>())
						{
							s.WriteByte(0);
							return;
						}

						// AutoTarget as it is for this owner: Stance (InitialStanceAI for bots and
						// non-playable owners) and the priorities the conditions then enable (stance,
						// bot-owned). Created outside the world after every other export.
						var variant = world.CreateActor(false, a.Info.Name,
							[new LocationInit(new CPos(0, 0)), new OwnerInit(owner), new FactionInit(owner.Faction.InternalName)]);
						var at = variant.Trait<AutoTarget>();
						var prios = D2kUnits.Priorities(variant);
						s.WriteByte(1);
						s.WriteByte((byte)(int)at.Stance);
						s.WriteByte((byte)prios.Count);
						foreach (var (p, flags) in prios)
						{
							Be32(s, p.Priority);
							s.WriteByte((byte)p.ValidTargets.Count());
							foreach (var t in p.ValidTargets)
								Str(s, t);
							s.WriteByte((byte)p.InvalidTargets.Count());
							foreach (var t in p.InvalidTargets)
								Str(s, t);
							s.WriteByte((byte)(int)p.ValidRelationships);
							s.WriteByte((byte)flags); // D2kUnits.Priorities: bit 0 off while attack-moving, bits 1..5 the stance gating
						}
				}
				finally
				{
					if (asBot)
					{
						typeof(Player).GetField("IsBot").SetValue(owner, wasBot);
						typeof(Player).GetField("BotType").SetValue(owner, wasType);
					}
				}
			}

			Be16(s, actors.Count);
			foreach (var a in actors)
				Be16(s, Flags(a.Info));
			s.WriteByte((byte)templates.Count);
			foreach (var a in templates)
			{
				Be16(s, Flags(a.Info));
				s.WriteByte((byte)players.Count);
				foreach (var owner in players)
					OwnerRecord(s, world, owner, a);
			}

			// SCR4: u16 n; per actor type with Valued (rules order): str name, i32 Cost (ActorGlobal.Cost)
			var valued = world.Map.Rules.Actors.Values.Where(x => x.Name[0] != '^' && x.HasTraitInfo<ValuedInfo>()).ToList();
			Be16(s, valued.Count);
			foreach (var v in valued)
			{
				Str(s, v.Name);
				Be32(s, v.TraitInfo<ValuedInfo>().Cost);
			}

			// SCR5: u16 n; per (actor type, ExternalCondition) read only by render traits (Tooltip*, decorations): str type,
			// str condition -- the script's actor.GrantCondition of one changes nothing the sim sees (harkonnen-05's
			// "modified" outpost); any other condition aborts natively.
			static bool RenderOnly(TraitInfo t) => t.GetType().Name is "TooltipInfo" or "TooltipDescriptionInfo" or
				"WithTextDecorationInfo" or "WithDecorationInfo" or "EditorOnlyTooltipInfo";
			var inert = new List<(string, string)>();
			foreach (var ai in world.Map.Rules.Actors.Values.Where(x => x.Name[0] != '^'))
				foreach (var ec in ai.TraitInfos<ExternalConditionInfo>())
				{
					var readers = ai.TraitInfos<TraitInfo>().Where(t => t.GetType().GetFields().Any(f => f.FieldType == typeof(OpenRA.Support.BooleanExpression) &&
						((OpenRA.Support.BooleanExpression)f.GetValue(t))?.Variables.Contains(ec.Condition) == true)).ToList();
					if (readers.All(RenderOnly))
						inert.Add((ai.Name, ec.Condition));
				}

			Be16(s, inert.Count);
			foreach (var (type, cond) in inert)
			{
				Str(s, type);
				Str(s, cond);
			}

			// SCR5 tail (skirmish packs only): the owners table again, as the lobby's bot slots see it (Player.IsBot): u8 1, then
			// per template, per player the same record -- SimWorld::SkirmishBots marks the bot players, ApplyOwnerAutoTarget picks
			if (D2kSkirmish.Active)
			{
				s.WriteByte(1);
				foreach (var a in templates)
					foreach (var owner in players)
						OwnerRecord(s, world, owner, a, true);
			}

			Console.WriteLine($"  script: {scripts.Count} scripts ({string.Join(", ", scripts.Select(x => x.Name))}), {messages.Count} messages, " +
				$"options {string.Join(", ", options.Select(o => o.Info.ID + "=" + o.Value))}");
			return s.ToArray();
		}
	}
}
