// D2kChromeArt -- the in-game UI art and selection / decoration rules (package D, "ui chrome").
//
// "chromeart" CHR1 (big-endian; str = u8 length + ASCII):
//   u8 version (1)
//   u16 imageCount, per image: str name, u8 alpha (sequence alpha 0..255), u8 frames,
//     per frame: i16 ox, i16 oy (Sprite.Offset, rounded: a UISpriteRenderable draws the sprite at
//     screenPos + Offset), u16 w, u16 h, w*h palette indices (0 = transparent; translucent pixels
//     are dithered like the cursors)
//   u16 typeCount, per type: str type, u8 flags, then in this order what the flags announce:
//     1 Bounds   i16 w, h, x, y   (Interactable.Bounds as WDist, 1024 = 1 cell; x, y only when 4 numbers)
//     2 DecorationBounds  the same
//     4 WithSpriteControlGroupDecoration: u8 position, i8 margin x, i8 margin y
//     8 rank WithDecoration (RANK-1..3 / ELITE share one place): u8 position, i8 mx, i8 my
//     16 WithBuildingRepairDecoration: u8 position
//     32 WithTextDecoration "PRIMARY": u8 position, i8 mx, i8 my
//     64 pips (WithStoresResourcesPipsDecoration kind 1 / WithResourceStoragePipsDecoration kind 2):
//        u8 kind, u8 position, i8 mx, i8 my, u8 pipCount
//   position: 0 TopLeft 1 TopRight 2 BottomLeft 3 BottomRight 4 Top 5 centre (SelectionDecorations)
//   i16 flag 1 / 2 carry a u8 count (2 or 4) first.
// Images (from mods/d2k/sequences/misc.yaml): "pips.groups" (10 frames), "pips.pip-empty", "pips.pip-green",
// "rank.rank-veteran-1/2/3", "rank.rank-elite", "allyrepair.repair", "overlay.build-valid" / "build-invalid" /
// "build-unsafe" (D2kActorPreviewPlaceBuildingPreview), "icon.<name>" (the support powers' icons).
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Graphics;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kChromeArt
	{
		const uint TypeCHR1 = 0x43485231;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b);
		}

		static byte Nearest(byte[] palette, int r, int g, int b)
		{
			int best = 1, bestDistance = int.MaxValue;
			for (var i = 1; i < 128; i++)
			{
				int dr = palette[3 * i] - r, dg = palette[3 * i + 1] - g, db = palette[3 * i + 2] - b;
				var d = dr * dr + dg * dg + db * db;
				if (d < bestDistance)
				{
					best = i;
					bestDistance = d;
				}
			}

			return (byte)best;
		}

		// A frame as palette indices: indexed sheets through the mission's index map, RGBA frames to the
		// nearest base slot with translucent pixels dithered.
		static byte[] Pixels(Sprite s, byte[] indexMap, byte[] palette)
		{
			int w = s.Bounds.Width, h = s.Bounds.Height;
			var px = new byte[w * h];
			if (s.Sheet.Type == SheetType.Indexed)
			{
				var raw = D2kMission.Pixels(s);
				for (var i = 0; i < px.Length; i++)
					px[i] = indexMap[raw[i]];
				return px;
			}

			var data = s.Sheet.GetData();
			var stride = 4 * s.Sheet.Size.Width;
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
				{
					var o = (s.Bounds.Y + y) * stride + 4 * (s.Bounds.X + x); // BGRA, premultiplied
					int a = data[o + 3];
					var visible = a >= 192 || (a >= 64 && ((x + y) & 1) != 0);
					px[y * w + x] = visible ? Nearest(palette, data[o + 2] * 255 / a, data[o + 1] * 255 / a, data[o] * 255 / a) : (byte)0;
				}

			return px;
		}

		static int Position(string pos) => pos switch
		{
			"TopLeft" => 0,
			"TopRight" => 1,
			"BottomLeft" => 2,
			"BottomRight" => 3,
			"Top" => 4,
			_ => 5,
		};

		static void Margin(Stream s, dynamic margin)
		{
			s.WriteByte((byte)(sbyte)(int)margin.X);
			s.WriteByte((byte)(sbyte)(int)margin.Y);
		}

		static void Bounds(Stream s, System.Collections.Immutable.ImmutableArray<WDist> b)
		{
			s.WriteByte((byte)b.Length);
			foreach (var d in b)
				Be16(s, d.Length);
		}

		public static void Add(World world, Map spriteMap, byte[] indexMap, byte[] palette,
			List<(string Name, uint Type, byte[] Data)> entries)
		{
			using var ms = new MemoryStream();
			ms.WriteByte(1);
			var images = new List<(string Name, string Image, string Sequence)>
			{
				("pips.groups", "pips", "groups"), ("pips.pip-empty", "pips", "pip-empty"), ("pips.pip-green", "pips", "pip-green"),
				("rank.rank-veteran-1", "rank", "rank-veteran-1"), ("rank.rank-veteran-2", "rank", "rank-veteran-2"),
				("rank.rank-veteran-3", "rank", "rank-veteran-3"), ("rank.rank-elite", "rank", "rank-elite"),
				("allyrepair.repair", "allyrepair", "repair"),
				("poweroff.offline", "poweroff", "offline"), // simgaps: WithDecoration@POWERDOWN

				("overlay.build-valid", "overlay", "build-valid"), ("overlay.build-invalid", "overlay", "build-invalid"),
				("overlay.build-unsafe", "overlay", "build-unsafe"),
			};
			foreach (var icon in new[] { "ornistrike", "fremen", "saboteur", "deathhand" })
				images.Add(("icon." + icon, "icon", icon));

			Be16(ms, images.Count);
			foreach (var (name, image, sequence) in images)
			{
				var seq = spriteMap.Sequences.GetSequence(image, sequence);
				Str(ms, name);
				ms.WriteByte((byte)Math.Clamp((int)Math.Round(seq.GetAlpha(0) * 255), 0, 255));
				ms.WriteByte((byte)seq.Length);
				for (var f = 0; f < seq.Length; f++)
				{
					var s = seq.GetSprite(f);
					Be16(ms, (int)Math.Round(s.Offset.X));
					Be16(ms, (int)Math.Round(s.Offset.Y));
					Be16(ms, s.Bounds.Width);
					Be16(ms, s.Bounds.Height);
					ms.Write(Pixels(s, indexMap, palette));
				}
			}

			var types = world.Actors.Select(a => a.Info.Name).ToList();
			var templates = D2kEconomy.Templates(world);
			D2kEconomy.AddHusks(world, templates);
			types = types.Concat(templates).Distinct().OrderBy(t => t, StringComparer.Ordinal).ToList();
			using var body = new MemoryStream();
			var count = 0;
			foreach (var type in types)
			{
				var info = world.Map.Rules.Actors[type];
				var traits = info.TraitInfos<TraitInfo>().ToList();
				var interactable = traits.OfType<InteractableInfo>().FirstOrDefault();
				var flags = 0;
				using var t = new MemoryStream();
				if (interactable != null && !interactable.Bounds.IsDefault)
				{
					flags |= 1;
					Bounds(t, interactable.Bounds);
				}

				if (interactable != null && !interactable.DecorationBounds.IsDefault)
				{
					flags |= 2;
					Bounds(t, interactable.DecorationBounds);
				}

				dynamic group = traits.FirstOrDefault(x => x.GetType().Name == "WithSpriteControlGroupDecorationInfo");
				if (group != null)
				{
					flags |= 4;
					t.WriteByte((byte)Position((string)group.Position));
					Margin(t, group.Margin);
				}

				// The RANK decorations share Position / Margin in the d2k rules (checked here).
				var ranks = traits.Where(x => x.GetType().Name == "WithDecorationInfo").Cast<dynamic>()
					.Where(x => ((string)x.Sequence).StartsWith("rank-", StringComparison.Ordinal)).ToList();
				if (ranks.Count > 0)
				{
					if (ranks.Any(r => (string)r.Position != (string)ranks[0].Position || (int)r.Margin.X != (int)ranks[0].Margin.X ||
						(int)r.Margin.Y != (int)ranks[0].Margin.Y))
						throw new InvalidDataException($"{type}: rank decorations at different places");
					flags |= 8;
					t.WriteByte((byte)Position((string)ranks[0].Position));
					Margin(t, ranks[0].Margin);
				}

				dynamic repair = traits.FirstOrDefault(x => x.GetType().Name == "WithBuildingRepairDecorationInfo");
				if (repair != null)
				{
					flags |= 16;
					t.WriteByte((byte)Position((string)repair.Position));
				}

				dynamic primary = traits.Where(x => x.GetType().Name == "WithTextDecorationInfo").Cast<dynamic>()
					.FirstOrDefault(x => (string)x.Text == "PRIMARY");
				if (primary != null)
				{
					flags |= 32;
					t.WriteByte((byte)Position((string)primary.Position));
					Margin(t, primary.Margin);
				}

				dynamic pips = traits.FirstOrDefault(x => x.GetType().Name == "WithStoresResourcesPipsDecorationInfo");
				var kind = 1;
				if (pips == null)
				{
					pips = traits.FirstOrDefault(x => x.GetType().Name == "WithResourceStoragePipsDecorationInfo");
					kind = 2;
				}

				if (pips != null)
				{
					if ((int)pips.PipStride.X != 0 || (int)pips.PipStride.Y != 0 || (string)pips.Image != "pips")
						throw new InvalidDataException($"{type}: pips with a custom stride / image");
					flags |= 64;
					t.WriteByte((byte)kind);
					t.WriteByte((byte)Position((string)pips.Position));
					Margin(t, pips.Margin);
					t.WriteByte((byte)(int)pips.PipCount);
				}

				if (flags == 0)
					continue;
				Str(body, type);
				body.WriteByte((byte)flags);
				t.WriteTo(body);
				count++;
			}

			Be16(ms, count);
			body.WriteTo(ms);
			entries.Add(("chromeart", TypeCHR1, ms.ToArray()));
			Console.WriteLine($"  chrome art: {images.Count} images, {count} types with selection bounds / decorations");
		}
	}
}
