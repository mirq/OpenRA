// D2kWorld -- the mission's initial simulation state, taken from the REAL OpenRA world at tick 0
// (native/tests/world/csharp/HeadlessWorld.cs, without the mission's Lua), so the native engine
// starts from exactly what OpenRA computes: actor IDs, positions, facings, cells, and every
// locomotor's per-cell movement cost and terrain speed (Locomotor.MovementCostForCell,
// MovementSpeedForCell).
//
// "world" WLD2 (WLD2: + the in-world flag), big-endian; str = u8 length + ASCII:
//   u16 mapW, mapH; i16 boundsX, boundsY, boundsW, boundsH
//   u8 terrain index per cell (mapW*mapH, row-major, CPos = MPos on the rectangular grid)
//   u8 locomotorCount; per locomotor: str name, i16 cost per cell, u16 terrain speed per cell
//   u8 mobileTypeCount; per type: str actor type, u8 locomotor index, i32 Speed, i16 TurnSpeed
//   u8 playerCount; per player (World.Players order): str name, u32 allied mask, u32 enemy mask
//     (bit i = player i; allied includes itself)
//   u16 actorCount; per actor in ActorID order (actors that occupy space):
//     u32 id, str type, str owner, str map name ("" if none), i32 x, y, z, i16 facing (-1: none), i16 cell x, y,
//     u8 sub-cell, i16 mobile type index (-1: none), u8 occupied cell count,
//     per cell i16 x, y, u8 sub-cell (IOccupySpace.OccupiedCells); u8 IsInWorld (0: a map refinery's load
//     delivery, see D2kEconomy.LoadDeliveries)
// "pathing" PTH1: see Pathing below. "combat" CMB2: see D2kCombat.cs. "shroud" SHR1: see D2kShroud.cs.
// "economy" ECO1: see D2kEconomy.cs.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Traits;
using OpenRA.WorldHarness;

namespace OpenRA.PackBuilder
{
	static class D2kWorld
	{
		// The runtime actor types (templates + husks) of the last Export (D2kSounds).
		public static List<string> LastTemplateNames = [];

		const uint TypeWLD2 = 0x574C4432;

		const uint TypePTH1 = 0x50544831;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		// "pathing" PTH1: what PathFinder / HierarchicalPathFinder read beyond the per-cell costs.
		//   u16 heuristic weight (PathFinder: Math.Max(100, HeuristicWeightPercentage)),
		//   u8 Grid.SubCellOffsets.Length, u8 locomotorCount (world entry order),
		//   per locomotor: i16 min TerrainSpeeds cost (PathSearch.DefaultCostEstimator), u8 SharesCell
		static byte[] Pathing(World world, List<dynamic> locomotors)
		{
			if (world.Map.Grid.Type != MapGridType.Rectangular || world.Map.Grid.MaximumTerrainHeight != 0 ||
				((IEnumerable<object>)((dynamic)world.ActorMap).CustomMovementLayers).Any(l => l != null))
				throw new InvalidDataException("the native path finder supports flat rectangular maps without custom movement layers");

			using var ms = new MemoryStream();
			dynamic info = world.WorldActor.Info.TraitInfos<TraitInfo>().First(t => t.GetType().Name == "PathFinderInfo");
			Be16(ms, Math.Max(100, (int)info.HeuristicWeightPercentage));
			ms.WriteByte((byte)world.Map.Grid.SubCellOffsets.Length);
			ms.WriteByte((byte)locomotors.Count);
			foreach (var l in locomotors)
			{
				var cheapest = int.MaxValue;
				foreach (var ti in l.Info.TerrainSpeeds.Values)
					cheapest = Math.Min(cheapest, (int)ti.Cost);
				Be16(ms, cheapest);
				ms.WriteByte((byte)((bool)l.Info.SharesCell ? 1 : 0));
			}

			return ms.ToArray();
		}

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			if (b.Length > 255)
				throw new InvalidDataException("name too long: " + v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		public static void Export(World world, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var map = world.Map;
			int w = map.MapSize.Width, h = map.MapSize.Height;
			using var ms = new MemoryStream();
			Be16(ms, w); Be16(ms, h);
			Be16(ms, map.Bounds.X); Be16(ms, map.Bounds.Y); Be16(ms, map.Bounds.Width); Be16(ms, map.Bounds.Height);
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
					ms.WriteByte(map.GetTerrainIndex(new CPos(x, y)));

			// Mod trait types come from ModData's own copy of the mod assemblies: reached dynamically.
			var locomotors = world.WorldActor.TraitsImplementing<IWorldLoaded>()
				.Where(t => t.GetType().Name == "Locomotor").Cast<dynamic>().ToList();
			ms.WriteByte((byte)locomotors.Count);
			foreach (var l in locomotors)
			{
				Str(ms, (string)l.Info.Name);
				for (var y = 0; y < h; y++)
					for (var x = 0; x < w; x++)
						Be16(ms, (short)l.MovementCostForCell(new CPos(x, y)));
				for (var y = 0; y < h; y++)
					for (var x = 0; x < w; x++)
						Be16(ms, (int)l.MovementSpeedForCell(new CPos(x, y)));
			}

			var names = HeadlessWorld.MapActors(world).ToDictionary(kv => kv.Value, kv => kv.Key);
			// The map refineries' load deliveries: carrier (added at the first tick's frame end) and cargo, not in the
			// world yet, keep their ActorID places (WLD2 flags them).
			var delivered = D2kEconomy.LoadDeliveries(world).SelectMany(d => new[] { d.Carrier, d.Cargo }).ToList();
			var actors = world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null && !D2kSkirmish.Excluded(a)).Concat(delivered).OrderBy(a => a.ActorID).ToList();
			var mobileTypes = new List<string>();
			var mobiles = new Dictionary<Actor, dynamic>();
			foreach (var a in actors)
			{
				var m = a.TraitsImplementing<IOccupySpace>().FirstOrDefault(t => t.GetType().Name == "Mobile");
				if (m == null)
					continue;
				mobiles[a] = m;
				if (!mobileTypes.Contains(a.Info.Name))
					mobileTypes.Add(a.Info.Name);
			}

			ms.WriteByte((byte)mobileTypes.Count);
			foreach (var type in mobileTypes)
			{
				var m = mobiles.First(kv => kv.Key.Info.Name == type).Value;
				Str(ms, type);
				ms.WriteByte((byte)locomotors.FindIndex(l => (string)l.Info.Name == (string)m.Info.Locomotor));
				Be32(ms, (int)m.Info.Speed);
				Be16(ms, ((WAngle)m.Info.TurnSpeed).Angle);
			}

			var players = world.Players.ToList();
			if (players.Count > 32)
				throw new InvalidDataException("more than 32 players");
			ms.WriteByte((byte)players.Count);
			foreach (var pl in players)
			{
				Str(ms, pl.InternalName);
				int allied = 0, enemy = 0;
				for (var i = 0; i < players.Count; i++)
				{
					if (pl.IsAlliedWith(players[i]))
						allied |= 1 << i;
					if (pl.RelationshipWith(players[i]) == PlayerRelationship.Enemy)
						enemy |= 1 << i;
				}

				Be32(ms, allied);
				Be32(ms, enemy);
			}

			Be16(ms, actors.Count);
			foreach (var a in actors)
			{
				Be32(ms, (int)a.ActorID);
				Str(ms, a.Info.Name);
				Str(ms, a.Owner.InternalName);
				Str(ms, names.GetValueOrDefault(a, ""));
				var p = a.CenterPosition;
				Be32(ms, p.X); Be32(ms, p.Y); Be32(ms, p.Z);
				Be16(ms, a.TraitOrDefault<IFacing>()?.Facing.Angle ?? -1);
				Be16(ms, a.Location.X); Be16(ms, a.Location.Y);
				if (mobiles.TryGetValue(a, out var m))
				{
					ms.WriteByte((byte)(SubCell)m.FromSubCell);
					Be16(ms, mobileTypes.IndexOf(a.Info.Name));
				}
				else
				{
					ms.WriteByte(0);
					Be16(ms, -1);
				}

				var cells = a.OccupiesSpace.OccupiedCells();
				ms.WriteByte((byte)cells.Length);
				foreach (var (cell, sub) in cells)
				{
					Be16(ms, cell.X); Be16(ms, cell.Y);
					ms.WriteByte((byte)sub);
				}

				ms.WriteByte((byte)(a.IsInWorld ? 1 : 0));
			}

			entries.Add(("world", TypeWLD2, ms.ToArray()));

			// "camera" CAM1: the viewport centre at game start, as OpenRA resolves it: the local
			// player's HomeLocation (MapStartingLocations.WorldLoaded) or else the map bounds' centre
			// (Viewport ctor). i32 x, i32 y world units, big-endian.
			{
				var local = world.LocalPlayer;
				var centre = world.WorldActor.Info.TraitInfos<TraitInfo>().Any(t => t.GetType().Name == "MapStartingLocationsInfo") &&
					local != null && local.Playable
					? world.Map.CenterOfCell(local.HomeLocation)
					: world.Map.CenterOfCell(new CPos(world.Map.Bounds.Left + world.Map.Bounds.Width / 2, world.Map.Bounds.Top + world.Map.Bounds.Height / 2));
				var cam = new byte[8];
				for (var k = 0; k < 4; k++)
				{
					cam[k] = (byte)(centre.X >> (24 - 8 * k));
					cam[4 + k] = (byte)(centre.Y >> (24 - 8 * k));
				}

				entries.Add(("camera", 0x43414D31, cam));
				Console.WriteLine($"  camera: centre {centre} (home {local?.HomeLocation})");
			}
			entries.Add(("pathing", TypePTH1, Pathing(world, locomotors)));
			// Template actors (created outside the world) change the PackBuilder world's next ActorID
			// and SharedRandom (a carryall delivery queued by the refinery template, the bloom's
			// lifetime): both are read first; nothing else reads them.
			var templateNames = D2kEconomy.Templates(world);
			var mapDir = world.Map.Package.Name;
			// A script literal of an unexported type (05's contraband mcv) is left out: the native world aborts if
			// the script creates one.
			foreach (var t in D2kScript.ActorTypes(Game.ModData, mapDir, world))
				if (!templateNames.Contains(t) && !D2kEconomy.IsUnexported(t))
					templateNames.Add(t);
			// AirstrikePower.SendAirstrike creates its UnitType (the ornithopter) and CameraActor
			foreach (var ap in world.Actors.SelectMany(a => a.Info.TraitInfos<OpenRA.Mods.Common.Traits.AirstrikePowerInfo>()))
				foreach (var t in new[] { ap.UnitType, ap.CameraActor })
					if (t != null && !templateNames.Contains(t.ToLowerInvariant()))
						templateNames.Add(t.ToLowerInvariant());
			D2kEconomy.AddHusks(world, templateNames);
			LastTemplateNames = templateNames.ToList(); // the runtime types: D2kSounds' voices (additive)
			var nextActorId = (uint)typeof(World).GetField("nextAID", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic).GetValue(world);
			var randomDraws = world.SharedRandom.TotalCount;
			var templates = D2kEconomy.CreateTemplates(world, templateNames);
			if (D2kSkirmish.Active)
				D2kSkirmish.AddVariants(world, templateNames, templates); // per-faction records of the faction-dependent types (same names, appended)
			entries.Add(("shroud", D2kShroud.TypeSHR2, D2kShroud.Export(world, actors, templates)));
			entries.Add(("combat", D2kCombat.TypeCMB12, D2kCombat.Export(world, actors, templates, randomDraws)));
			foreach (var (iw, idata) in D2kCombat.LastImpactFilters) // gaps-sim: CreateEffect impact filters (additive)
				entries.Add(("impf." + iw, D2kCombat.TypeIMF1, idata));
			entries.Add(("economy", D2kEconomy.TypeECO10, D2kEconomy.Export(world, actors, templateNames, templates, nextActorId)));
			entries.Add(("creeps", D2kCreeps.TypeCRP1, D2kCreeps.Export(world, actors, templateNames, templates)));
			entries.Add(("script", D2kScript.TypeSCR5, D2kScript.Export(Game.ModData, mapDir, world, actors, templates)));
			entries.Add(("units", D2kUnits.TypeUNT3, D2kUnits.Export(world, actors, templateNames, templates)));
			if (D2kBot3.Wanted(world)) // skirmish bots (ai-economy): BOT3 carries every module; campaign worlds keep BOT2
				entries.Add(("bot3", D2kBot3.TypeBOT3, D2kBot3.Export(world)));
			else
				entries.Add(("bot", D2kBot.TypeBOT2, D2kBot.Export(world)));
			Console.WriteLine($"  world: {w}x{h} cells, {locomotors.Count} locomotors, {mobileTypes.Count} mobile types, {actors.Count} actors");
		}
	}
}
