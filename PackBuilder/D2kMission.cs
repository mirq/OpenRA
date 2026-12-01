// D2kMission -- a map's actors resolved through the REAL d2k rules and sequences (OpenRA ModData
// loaded from a PackBuilder d2ksupport directory). It replaced a fixed table that missed e.g. LocalCenterOffset.
//
// Placement follows OpenRA's spawn code: buildings at CenterOfCell(TopLeft) + Building.CenterOffset,
// mobile actors at CenterOfSubCell(Location, SharesCell ? Grid.DefaultSubCell : FullCell)
// (Mobile ctor), facing from the map's Facing or MobileInfo.InitialFacing; the image from
// RenderSpritesInfo.GetImage(actor, owner faction); the body's idle sequence (WithSpriteBody /
// WithFacingSpriteBody "Sequence", WithInfantryBody first "StandSequences"); the sprite from
// SequenceSet.GetSprite(0, facing), read back out of OpenRA's own indexed sprite sheet.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kMission
	{
		// Bank per player: the mission palette is built with the map's player colours in this order.
		static readonly string[] BankPlayers = ["Atreides", "Harkonnen", "Ordos"];

		static readonly int[] ChannelByte = [2, 1, 0, 3]; // Red, Green, Blue, Alpha

		// The sprite's pixels (original PALETTE.BIN indices, 0 = transparent) from its sheet channel.
		public static byte[] Pixels(Sprite s)
		{
			if (s.Sheet.Type != SheetType.Indexed)
				throw new InvalidDataException("sprite is not indexed (frame with its own palette?)");
			var data = s.Sheet.GetData();
			var stride = 4 * s.Sheet.Size.Width;
			var channel = ChannelByte[(int)s.Channel]; // sheets are BGRA in memory (Util.ChannelMasks)
			var b = s.Bounds;
			var px = new byte[b.Width * b.Height];
			for (var y = 0; y < b.Height; y++)
				for (var x = 0; x < b.Width; x++)
					px[y * b.Width + x] = data[(b.Y + y) * stride + 4 * (b.X + x) + channel];
			return px;
		}

		// ModData loads the mod assemblies from their bytes, so their trait types are not the ones
		// this project compiles against: find traits by type name, read their fields dynamically.
		static dynamic Trait(ActorInfo info, params string[] typeNames) =>
			info.TraitInfos<TraitInfo>().FirstOrDefault(t => typeNames.Contains(t.GetType().Name));

		public static string IdleSequence(ActorInfo info)
		{
			var infantry = Trait(info, "WithInfantryBodyInfo");
			if (infantry != null)
				return (string)infantry.StandSequences[0];
			// The unconditional body (Name "body"); others (e.g. "make") are switched on by conditions.
			var body = info.TraitInfos<TraitInfo>().Cast<dynamic>().FirstOrDefault(t =>
				(t.GetType().Name == "WithSpriteBodyInfo" || t.GetType().Name == "WithFacingSpriteBodyInfo" ||
				 t.GetType().Name == "WithResourceLevelSpriteBodyInfo") &&
				(string)t.Name == "body");
			return body == null ? null : (string)body.Sequence;
		}

		public static void Layout(ModData modData, string mapDir, byte[] indexMap,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int Sprite, int X, int Y, int Player)> layout)
		{
			var map = D2kProbe.LoadMap(modData, mapDir);
			map.Sequences.LoadSprites();
			var tile = map.Rules.TerrainInfo.TileSize;
			var origin = map.Bounds.Location;
			var factions = map.PlayerDefinitions.ToDictionary(
				n => n.Key.Split('@')[1], n => n.Value.NodeWithKeyOrDefault("Faction")?.Value.Value);
			var spriteOf = new Dictionary<Sprite, int>();

			foreach (var a in map.ActorDefinitions)
			{
				var type = a.Value.Value;
				var info = map.Rules.Actors[type];
				var render = Trait(info, "RenderSpritesInfo");
				var sequence = IdleSequence(info);
				if (render == null || sequence == null)
					continue; // draws nothing (waypoints, spawners)

				string F(string k) => a.Value.NodeWithKeyOrDefault(k)?.Value.Value;
				var owner = F("Owner");
				var loc = FieldLoader.GetValue<CPos>("Location", F("Location"));
				var image = (string)render.GetImage(info, factions[owner]);

				WPos pos;
				var mobile = Trait(info, "MobileInfo");
				var building = Trait(info, "BuildingInfo", "D2kBuildingInfo");
				var facing = WAngle.Zero;
				if (building != null)
				{
					var dim = (CVec)building.Dimensions;
					var off = (map.CenterOfCell(new CPos(dim.X, dim.Y)) - map.CenterOfCell(new CPos(1, 1))) / 2;
					pos = map.CenterOfCell(loc) + off - new WVec(0, 0, off.Z) + (WVec)building.LocalCenterOffset;
				}
				else if (mobile != null)
				{
					var sub = (bool)mobile.LocomotorInfo.SharesCell ? map.Grid.DefaultSubCell : SubCell.FullCell;
					pos = map.CenterOfSubCell(loc, sub);
					facing = (WAngle)mobile.InitialFacing;
				}
				else
					pos = map.CenterOfCell(loc);

				if (F("Facing") != null)
					facing = new WAngle(int.Parse(F("Facing")));

				var s = map.Sequences.GetSequence(image, sequence).GetSprite(0, facing);
				if (s.Sheet.Type != SheetType.Indexed)
				{
					// shortcut: RGBA art (harvester.debris, crates) is not in the static scene; give it
					// indexed frames when the renderer needs it.
					Console.WriteLine($"  sprite: {image}.{sequence} is not indexed art, skipped");
					continue;
				}

				if (!spriteOf.TryGetValue(s, out var index))
				{
					index = sprites.Count;
					spriteOf[s] = index;
					sprites.Add(Pixels(s).Select(p => indexMap[p]).ToArray());
					spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
					Console.WriteLine($"  sprite {index}: {image}.{sequence}, {s.Bounds.Width}x{s.Bounds.Height}, offset {s.Offset.X},{s.Offset.Y}");
				}

				// World -> screen px inside the bounds (WorldRenderer: 1024 units per tile of TileSize px).
				var cx = (pos.X - origin.X * 1024) * tile.Width / 1024;
				var cy = (pos.Y - pos.Z - origin.Y * 1024) * tile.Height / 1024;
				var x = cx + (int)s.Offset.X - s.Bounds.Width / 2;
				var y = cy + (int)s.Offset.Y - s.Bounds.Height / 2;
				var bank = Array.IndexOf(BankPlayers, owner);
				layout.Add((index, x, y, bank < 0 ? 255 : bank));
			}
		}
	}
}
