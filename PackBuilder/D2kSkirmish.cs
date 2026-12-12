// D2kSkirmish -- the SIMULATION pack of a skirmish map (native/engine/skirmish.h; PORTING-WARPOS.md §1 "Skirmish").
//
//   PackBuilder d2kskirmish MAPDIR CONTENTDIR OUT.pack SUPPORTDIR
//
// A skirmish is chosen in the lobby on the Amiga, so the pack carries what the native world needs for EVERY lobby choice:
//   * per lobby player count P (2 .. number of playable slots): the whole set of simulation entries ("world", "pathing", "combat",
//     "shroud", "economy", "creeps", "script", "units", "bot", "impf.*") exported from a REFERENCE skirmish world with P clients
//     (slot 0 .. P-1, factions atreides / harkonnen / ordos in turn, all teams 0, the default options): entry names get "@P".
//     That world is OpenRA's own (HeadlessWorld.CreateSkirmish): the player actors, the map actors' IDs, the per-player queues
//     are exactly what a P-player game has. The actors owned by the playable players (the starting units) are NOT exported: the
//     native world creates them (SimWorld::SkirmishStart) from the "skirmish" entry, with the lobby's factions / spawns / options.
//   * templates: the union of what the three factions can build and own at the unrestricted tech level, plus the starting units
//     and crates; types whose rules depend on the owner's faction (GrantConditionOnFaction, ProvidesPrerequisite.Factions ...)
//     are exported once per faction (same name appended again, "variants" in the "skirmish" entry).
//   * "skirmish" SKM1 (big-endian; str = u8 length + ASCII), see SimWorld::LoadSkirmishInfo.
// The art / sound entries of the game pack are NOT written here (a later step).
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;
using OpenRA.WorldHarness;

namespace OpenRA.PackBuilder
{
	static class D2kSkirmish
	{
		public static bool Active;
		public static bool IncludeCrates = Environment.GetEnvironmentVariable("SKIRMISH_NOCRATES") == null;
		public static readonly string[] Factions = ["atreides", "harkonnen", "ordos"];
		public const uint TypeSKM1 = 0x534B4D31;

		// (index of the base template, faction) of every faction variant, in template order (the same for every P).
		public static List<(int Base, string Faction)> Variants = [];

		// The actors the native world creates itself: everything the playable players own at tick 0 (the starting units).
		public static bool Excluded(Actor a) => Active && a.Owner != null && a.Owner.PlayerReference.Playable;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v ?? "");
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

		// The start units (every class), the crate's units and the crate itself must be templates.
		public static List<string> ExtraTemplates(World world, List<string> all)
		{
			var names = new List<string>(all);
			void Add(string n)
			{
				n = n.ToLowerInvariant();
				if (!names.Contains(n) && !D2kEconomy.IsUnexported(n))
					names.Add(n);
			}

			foreach (var su in world.WorldActor.Info.TraitInfos<StartingUnitsInfo>())
			{
				if (su.BaseActor != null)
					Add(su.BaseActor);
				foreach (var s in su.SupportActors)
					Add(s);
			}

			// CrateSpawner's crate actors, and what GiveUnitCrateAction can give (a faction's crate unit is a template for every faction)
			foreach (var cs in IncludeCrates ? world.WorldActor.Info.TraitInfos<CrateSpawnerInfo>() : [])
				foreach (var c in cs.CrateActors)
				{
					Add(c);
					foreach (var gu in world.Map.Rules.Actors[c].TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "GiveUnitCrateActionInfo"))
						foreach (var u in (IEnumerable<string>)gu.GetType().GetField("Units").GetValue(gu))
							Add(u);
				}

			return names;
		}

		// Types whose rules read the owner's faction: exported once per faction.
		static bool FactionDependent(ActorInfo info)
		{
			if (info.HasTraitInfo<CrateInfo>()) // a crate's ValidFactions concern its collector, not the crate itself
				return false;
			foreach (var t in info.TraitInfos<TraitInfo>())
			{
				if (t.GetType().Name == "GrantConditionOnFactionInfo")
					return true;
				if (t is ProvidesPrerequisiteInfo p && p.Factions.Count > 0)
					return true;
				foreach (var f in t.GetType().GetFields(BindingFlags.Public | BindingFlags.Instance))
					if ((f.Name == "Factions" || f.Name == "ValidFactions") && f.GetValue(t) is System.Collections.ICollection c && c.Count > 0)
						return true;
			}

			return false;
		}

		public static void AddVariants(World world, List<string> templateNames, List<Actor> templates)
		{
			Variants = [];
			var baseCount = templateNames.Count;
			foreach (var faction in Factions.Skip(1))
				for (var i = 0; i < baseCount; i++)
				{
					if (!FactionDependent(world.Map.Rules.Actors[templateNames[i]]))
						continue;
					var made = D2kEconomy.CreateTemplates(world, [templateNames[i]], faction)[0];
					templateNames.Add(templateNames[i]);
					templates.Add(made);
					Variants.Add((i, faction));
				}

			Console.WriteLine($"  skirmish variants: {string.Join(", ", Variants.Select(v => templateNames[v.Base] + "#" + v.Faction))}");
		}

		static HeadlessWorld.SkirmishCs ReferenceLobby(string map, int players, List<string> colours)
		{
			var l = new HeadlessWorld.SkirmishCs { Map = map, Seed = 0 };
			for (var i = 0; i < players; i++)
				l.Slots.Add(new HeadlessWorld.SkirmishSlotCs
				{
					Index = i, Spawn = 0, Bot = "", Faction = Factions[i % Factions.Length], Colour = Convert.ToUInt32(colours[i % colours.Count], 16), Team = 0
				});
			// the techlevel that grants every prerequisite: the union of what the factions can reach
			l.Options.Add(("techlevel", "unrestricted"));
			// ally build radius (building next to an ally's buildings) is not modelled natively: moot without teams, the lobby sends False with them
			l.Options.Add(("allybuild", "False"));
			return l;
		}

		public static int Run(string mapDir, string contentDir, string outPack, string supportDir)
		{
			Active = true;
			var modData = D2kProbe.LoadModData(supportDir);
			var map = D2kProbe.LoadMap(modData, mapDir);
			var playable = map.PlayerDefinitions.Where(p => p.Value.NodeWithKeyOrDefault("Playable")?.Value.Value?.ToLowerInvariant() == "true")
				.Select(p => p.Key.Split('@')[1]).ToList();
			var colours = new List<string> { "F21818", "184FF2", "44F218", "FFAE00" };
			var entries = new List<(string Name, uint Type, byte[] Data)>();
			var perP = new List<(int P, int MapLoadDraws, uint FirstFreeId, uint LastMapId)>();
			List<string> firstTemplates = null;
			for (var p = 2; p <= playable.Count; p++)
			{
				var lobby = ReferenceLobby(Path.GetFileName(mapDir.TrimEnd('/')), p, colours);
				var world = HeadlessWorld.CreateSkirmish(modData, mapDir, lobby, out _);
				var hooks = HeadlessWorld.LoadHooks;
				var start = hooks.First(h => h.Name == "SpawnStartingUnits");
				var mapActors = HeadlessWorld.MapActors(world);
				var lastMap = mapActors.Values.Max(a => a.ActorID);
				if (start.IdBefore != lastMap + 1)
					throw new InvalidDataException($"IDs: SpawnStartingUnits starts at {start.IdBefore}, the map actors end at {lastMap}");
				perP.Add((p, start.DrawsBefore, start.IdBefore, lastMap));
				var list = new List<(string Name, uint Type, byte[] Data)>();
				D2kWorld.Export(world, list);
				if (firstTemplates == null)
					firstTemplates = D2kWorld.LastTemplateNames.ToList();
				else if (!firstTemplates.SequenceEqual(D2kWorld.LastTemplateNames))
					throw new InvalidDataException($"the template list of {p} players differs from the first");
				foreach (var e in list)
					entries.Add((e.Name + "@" + p, e.Type, e.Data));
				Console.WriteLine($"d2kskirmish: {p} players: {list.Count} entries, map load draws {start.DrawsBefore}, IDs {start.IdBefore - 1 - lastMap + lastMap}");
			}

			// info entry, from the reference world of the smallest game
			{
				var world = HeadlessWorld.CreateSkirmish(modData, mapDir, ReferenceLobby("", 2, colours), out _);
				entries.Add(("skirmish", TypeSKM1, Info(world, map, playable, perP)));
			}

			D2kMap.WritePackPublic(outPack, entries);
			Console.WriteLine($"d2kskirmish: {outPack}: {entries.Count} entries, {new FileInfo(outPack).Length} bytes");
			return 0;
		}

		static byte[] Info(World world, Map map, List<string> playable, List<(int P, int MapLoadDraws, uint FirstFreeId, uint LastMapId)> perP)
		{
			using var s = new MemoryStream();
			s.WriteByte(1);
			Str(s, map.Title);
			s.WriteByte((byte)playable.Count);
			foreach (var n in playable)
				Str(s, n);

			// players that are not playable: name, the faction the map gives it (Player.ResolveFaction draws for a random one), in map order
			var np = new MapPlayers(map.PlayerDefinitions).Players.Where(p => !p.Value.Playable).ToList();
			s.WriteByte((byte)np.Count);
			foreach (var kv in np)
			{
				Str(s, kv.Value.Name);
				Str(s, kv.Value.Faction);
				s.WriteByte((byte)(kv.Value.OwnsWorld ? 1 : 0)); // the world's owner: the crates' owner
			}

			var factions = world.WorldActor.Info.TraitInfos<FactionInfo>().ToList();
			s.WriteByte((byte)factions.Count);
			foreach (var f in factions)
			{
				Str(s, f.InternalName);
				s.WriteByte((byte)(f.Selectable ? 1 : 0));
				Strs(s, f.RandomFactionMembers);
			}

			// mpspawn actors in map order (MapStartingLocations.spawnLocations / MapPreview.SpawnPoints)
			var spawns = map.ActorDefinitions.Where(n => n.Value.Value == "mpspawn")
				.Select(n => new ActorReference(n.Key, n.Value).GetValue<LocationInit, CPos>()).ToList();
			s.WriteByte((byte)spawns.Count);
			foreach (var c in spawns)
			{
				Be16(s, c.X); Be16(s, c.Y);
			}

			var msl = world.WorldActor.Info.TraitInfo<MapStartingLocationsInfo>();
			s.WriteByte((byte)(msl.SeparateTeamSpawnsCheckboxEnabled ? 1 : 0));
			Be32(s, msl.InitialExploreRange.Length);

			// SpawnStartingUnits: the classes
			var ssu = world.WorldActor.Info.TraitInfo<SpawnStartingUnitsInfo>();
			Str(s, ssu.StartingUnitsClass);
			var classes = world.WorldActor.Info.TraitInfos<StartingUnitsInfo>().ToList();
			s.WriteByte((byte)classes.Count);
			foreach (var c in classes)
			{
				Str(s, c.Class);
				Strs(s, c.Factions);
				Str(s, c.BaseActor?.ToLowerInvariant() ?? "");
				Be16(s, c.BaseActorOffset.X); Be16(s, c.BaseActorOffset.Y);
				Be16(s, c.BaseActorFacing?.Angle ?? -1);
				Strs(s, c.SupportActors.Select(x => x.ToLowerInvariant()));
				Be16(s, c.SupportActorsFacing?.Angle ?? -1);
				Be16(s, c.InnerSupportRadius);
				Be16(s, c.OuterSupportRadius);
			}

			// lobby option defaults and what they select
			var pr = world.Map.Rules.Actors[SystemActors.Player];
			Be32(s, pr.TraitInfo<PlayerResourcesInfo>().DefaultCash);
			var mo = world.WorldActor.Info.TraitInfo<MapOptionsInfo>();
			s.WriteByte((byte)(mo.ShortGameCheckboxEnabled ? 1 : 0));
			Str(s, mo.TechLevel);
			var shroud = pr.TraitInfo<ShroudInfo>();
			s.WriteByte((byte)(shroud.ExploredMapCheckboxEnabled ? 1 : 0));
			s.WriteByte((byte)(shroud.FogCheckboxEnabled ? 1 : 0));
			var creeps = world.WorldActor.Info.TraitInfoOrDefault<MapCreepsInfo>();
			s.WriteByte((byte)(creeps != null && creeps.CheckboxEnabled ? 1 : 0));
			var cheats = pr.TraitInfo<DeveloperModeInfo>();
			s.WriteByte((byte)(cheats.CheckboxEnabled ? 1 : 0));

			// the player's prerequisites: ProvidesPrerequisite (per faction) and ProvidesTechPrerequisite (per tech level id)
			// (a conditional one -- the bots' global-auto-concrete -- is not the player's own)
			var pre = pr.TraitInfos<ProvidesPrerequisiteInfo>().Where(p => p.RequiresCondition == null).ToList();
			s.WriteByte((byte)pre.Count);
			foreach (var p in pre)
			{
				Str(s, p.Prerequisite ?? "");
				Strs(s, p.Factions);
			}

			var tech = pr.TraitInfos<ProvidesTechPrerequisiteInfo>().ToList();
			s.WriteByte((byte)tech.Count);
			foreach (var t in tech)
			{
				Str(s, t.Id);
				Strs(s, t.Prerequisites);
			}

			// CrateSpawner: i32 Minimum, Maximum, SpawnInterval, InitialSpawnDelay, WaterChance; strs ValidGround; u8 n + (str actor, i32 share);
			// i32 the crate actor's Crate.Duration (the first crate actor's); u8 CheckboxEnabled
			var cs = world.WorldActor.Info.TraitInfos<CrateSpawnerInfo>().ToList();
			s.WriteByte((byte)cs.Count);
			foreach (var c in cs)
			{
				if (c.DeliveryAircraft != null)
					throw new InvalidDataException("CrateSpawner.DeliveryAircraft not modelled");
				Be32(s, c.Minimum); Be32(s, c.Maximum); Be32(s, c.SpawnInterval); Be32(s, c.InitialSpawnDelay); Be32(s, c.WaterChance);
				Strs(s, c.ValidGround);
				s.WriteByte((byte)c.CrateActors.Length);
				for (var i = 0; i < c.CrateActors.Length; i++)
				{
					Str(s, c.CrateActors[i]);
					Be32(s, c.CrateActorShares[i]);
				}

				Be32(s, world.Map.Rules.Actors[c.CrateActors[0]].TraitInfo<CrateInfo>().Duration);
				s.WriteByte((byte)(c.CheckboxEnabled ? 1 : 0));
			}

			// LobbyPrerequisiteCheckbox (autoconcrete): a lobby checkbox that grants prerequisites
			var lpc = pr.TraitInfos<LobbyPrerequisiteCheckboxInfo>().ToList();
			s.WriteByte((byte)lpc.Count);
			foreach (var c in lpc)
			{
				Str(s, c.ID);
				s.WriteByte((byte)(c.Enabled ? 1 : 0));
				Strs(s, c.Prerequisites);
			}

			// per lobby player count: the map load's SharedRandom draws, the first free ActorID after the map actors
			s.WriteByte((byte)perP.Count);
			foreach (var (p, draws, firstFree, _) in perP)
			{
				s.WriteByte((byte)p);
				Be32(s, draws);
				Be32(s, (int)firstFree);
			}

			// the conquest rules per actor type: MustBeDestroyed (bit 0; bit 1 RequiredForShortGame) and OwnerLostAction
			// (0 none, 1 Kill, 2 Dispose, 3 ChangeOwner; its DeathTypes and Owner)
			var typed = world.Map.Rules.Actors.Values.Where(ai => ai.Name[0] != '^' &&
				(ai.HasTraitInfo<MustBeDestroyedInfo>() || ai.HasTraitInfo<OwnerLostActionInfo>())).ToList();
			Be16(s, typed.Count);
			foreach (var ai in typed)
			{
				Str(s, ai.Name);
				var mbd = ai.TraitInfoOrDefault<MustBeDestroyedInfo>();
				s.WriteByte((byte)(mbd == null ? 0 : 1 | (mbd.RequiredForShortGame ? 2 : 0)));
				var ola = ai.TraitInfoOrDefault<OwnerLostActionInfo>();
				if (ola != null && ola.RequiresCondition != null)
					throw new InvalidDataException($"{ai.Name}: a conditional OwnerLostAction is not modelled");
				s.WriteByte((byte)(ola == null ? 0 : ola.Action == OwnerLostActionType.Kill ? 1 : ola.Action == OwnerLostActionType.Dispose ? 2 : 3));
				Strs(s, ola == null ? [] : ((System.Collections.IEnumerable)ola.DeathTypes).Cast<object>().Select(o => o.ToString()));
				Str(s, ola?.Owner ?? "");
			}

			// faction variants of the templates: (template index of the base, faction)
			Be16(s, Variants.Count);
			foreach (var (b, f) in Variants)
			{
				Be16(s, b);
				Str(s, f);
			}

			return s.ToArray();
		}
	}
}
