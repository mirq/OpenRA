// D2kProbe -- loads the real d2k ModData and a map from a support directory (PackBuilder
// d2ksupport) and prints what the mission pack builder would take from them.
//
//   PackBuilder d2kprobe SUPPORTDIR MAPDIR
using System;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Mods.Common.Traits.Render;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kProbe
	{
		public static ModData LoadModData(string supportDir)
		{
			// Run from the repository root: the engine (and its mods/) is the checkout itself.
			Platform.OverrideEngineDir(Directory.GetCurrentDirectory());
			Platform.OverrideSupportDir(Path.GetFullPath(supportDir));
			Game.InitializeSettings(Arguments.Empty);
			var mods = new InstalledMods([Path.Combine(Platform.EngineDir, "mods")], []);
			// Trait loaders reach the mod through the Game singleton, as in the real game.
			Game.ModData = new ModData(mods["d2k"], mods);
			return Game.ModData;
		}

		public static Map LoadMap(ModData modData, string mapDir)
		{
			var package = modData.ModFiles.OpenPackage(Path.GetFullPath(mapDir));
			return new Map(modData, package);
		}

		public static int Run(string supportDir, string mapDir)
		{
			var modData = LoadModData(supportDir);
			var map = LoadMap(modData, mapDir);
			Console.WriteLine($"map {map.Title}: {map.Rules.Actors.Count} actor types");
			foreach (var type in new[] { "light_inf", "trike", "construction_yard" })
			{
				var info = map.Rules.Actors[type];
				Console.WriteLine($"{type}: {string.Join(", ", info.TraitInfos<TraitInfo>().Select(t => t.GetType().Name.Replace("Info", "")).Distinct())}");
			}

			map.Sequences.LoadSprites();
			foreach (var (image, sequence) in new[] { ("trike", "idle"), ("light_inf", "stand"), ("conyard.atreides", "idle") })
			{
				var seq = map.Sequences.GetSequence(image, sequence);
				var s = seq.GetSprite(0, WAngle.Zero);
				Console.WriteLine($"{image}.{sequence}: facings {seq.Facings} length {seq.Length}; frame 0 facing 0: " +
					$"size {s.Size.X}x{s.Size.Y} offset {s.Offset.X},{s.Offset.Y},{s.Offset.Z} channel {s.Channel} sheet {s.Sheet.Type}");
			}

			var rs = map.Rules.Actors["construction_yard"].TraitInfo<RenderSpritesInfo>();
			Console.WriteLine($"construction_yard image for atreides: {rs.GetImage(map.Rules.Actors["construction_yard"], "atreides")}");
			return 0;
		}
	}
}
