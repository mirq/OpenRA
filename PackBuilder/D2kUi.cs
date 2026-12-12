// D2kUi -- the menu art, fonts and strings pack (native/ui/ui.h).
//
//   PackBuilder d2kui PALETTE OUT.pack
//
// PALETTE is a mission palette from PackBuilder/palette; only its 127 base colours (1..127) are
// used, which every mission palette shares, so one ui.pack serves every mission and the menus can
// draw over the live map. Everything is upstream data and code:
//   panels  mods/d2k/chrome.yaml regions of mods/d2k/uibits/*.png (OpenRA's Png loader), 9-slice
//   fonts   mods/d2k/mod.yaml Fonts rendered by OpenRA's FreeTypeFont (same FreeType as the game)
//   strings the mod's FluentMessages resolved by OpenRA's FluentBundle (culture "en"), plus each
//           campaign map's title and briefing (missions.yaml, map.yaml, map.ftl), plus the skirmish map list
//           ("skirmish.<n>" = dir|title|players|bx,by,bw,bh|x,y;x,y;... of every Categories: Conquest map of
//           mods/d2k/maps) and its previews (entries "skp.<dir>", PNL8 of the map.png on the base palette).
//
// Entries (big-endian):
//   "palette"   PAL8  768 bytes (copied from PALETTE)
//   "pnl.<n>"   PNL8  u16 w, h, left, top, right, bottom; w*h indexed pixels (0 = transparent)
//   "fnt.<n>"   FNT8  u16 ascender, size, first char, count; per glyph i16 ox, oy, u16 w, h,
//                     advance, w*h coverage bytes (0..255)
//   "strings"   STRS  u16 count; per string u16 keyLen, key, u16 valueLen, UTF-8 value
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using OpenRA.FileFormats;
using OpenRA.Graphics;
using OpenRA.Platforms.Default;

namespace OpenRA.PackBuilder
{
	static class D2kUi
	{
		const uint TypePAL8 = 0x50414C38;
		const uint TypePNL8 = 0x504E4C38;
		const uint TypeFNT8 = 0x464E5438;
		const uint TypeSTRS = 0x53545253;

		// chrome.yaml PanelRegion entries the menus use: x, y, left, top, centreW, centreH, right, bottom.
		static readonly (string Name, string Image, int[] R)[] Panels =
		[
			("button", "dialog.png", [513, 1, 2, 2, 122, 122, 2, 2]),
			("button-hover", "dialog.png", [513, 129, 2, 2, 122, 122, 2, 2]),
			("button-pressed", "dialog.png", [641, 1, 2, 2, 122, 122, 2, 2]),
			("button-disabled", "dialog.png", [513, 257, 2, 2, 122, 122, 2, 2]),
			("button-highlighted", "dialog.png", [769, 1, 2, 2, 122, 122, 2, 2]),
			("checkbox-hover", "dialog.png", [641, 129, 2, 2, 122, 122, 2, 2]),
			("dialog4", "dialog.png", [512, 387, 6, 6, 52, 52, 6, 6]),
		];

		// chrome.yaml Regions images of the in-game sidebar (ingame-player.yaml), drawn 1:1:
		// name, image, x, y, w, h.
		static readonly (string Name, string Image, int X, int Y, int W, int H)[] Images =
		[
			("sidebar-top", "chrome.png", 0, 0, 226, 295),
			("sidebar-iconrow", "chrome.png", 0, 295, 226, 48),
			("sidebar-bottom", "chrome.png", 0, 343, 226, 28),
			("sidebar-button", "chrome.png", 381, 0, 25, 25),
			("sidebar-button-pressed", "chrome.png", 407, 0, 25, 25),
			("sidebar-button-disabled", "chrome.png", 433, 0, 25, 25),
			("insignia-atreides", "chrome.png", 227, 26, 100, 100),
			("insignia-ordos", "chrome.png", 328, 26, 100, 100),
			("insignia-harkonnen", "chrome.png", 227, 127, 100, 90),
			("power-normal", "glyphs.png", 102, 51, 16, 16),
			("power-critical", "glyphs.png", 119, 51, 16, 16),
			("prod-building", "glyphs.png", 0, 68, 16, 16),
			("prod-building-disabled", "glyphs.png", 0, 85, 16, 16),
			("prod-upgrade", "glyphs.png", 17, 68, 16, 16),
			("prod-upgrade-disabled", "glyphs.png", 17, 85, 16, 16),
			("prod-infantry", "glyphs.png", 34, 68, 16, 16),
			("prod-infantry-disabled", "glyphs.png", 34, 85, 16, 16),
			("prod-vehicle", "glyphs.png", 51, 68, 16, 16),
			("prod-vehicle-disabled", "glyphs.png", 51, 85, 16, 16),
			("prod-armor", "glyphs.png", 68, 68, 16, 16),
			("prod-armor-disabled", "glyphs.png", 68, 85, 16, 16),
			("prod-aircraft", "glyphs.png", 85, 68, 16, 16),
			("prod-aircraft-disabled", "glyphs.png", 85, 85, 16, 16),
			("prod-starport", "glyphs.png", 102, 68, 16, 16),
			("prod-starport-disabled", "glyphs.png", 102, 85, 16, 16),
			// package D: the Repair / Sell buttons (chrome.yaml order-icons)
			("order-repair", "chrome.png", 238, 357, 34, 35),
			("order-repair-disabled", "chrome.png", 238, 393, 34, 35),
			("order-repair-active", "chrome.png", 238, 430, 34, 35),
			("order-sell", "chrome.png", 277, 357, 34, 35),
			("order-sell-disabled", "chrome.png", 277, 393, 34, 35),
			("order-sell-active", "chrome.png", 277, 430, 34, 35),
			// simgaps: the Power (power down) button (chrome.yaml order-icons power / power-disabled / power-active)
			("order-power", "chrome.png", 398, 357, 34, 35),
			("order-power-disabled", "chrome.png", 398, 393, 36, 35),
			("order-power-active", "chrome.png", 398, 430, 36, 35),
			// gaps-ui: the stance bar (chrome.yaml stance-icons: normal and -disabled, stance-icons-highlighted)
			("stance-aa", "chrome.png", 416, 248, 16, 16),
			("stance-aa-d", "chrome.png", 432, 248, 16, 16),
			("stance-aa-h", "chrome.png", 448, 248, 16, 16),
			("stance-df", "chrome.png", 464, 248, 16, 16),
			("stance-df-d", "chrome.png", 480, 248, 16, 16),
			("stance-df-h", "chrome.png", 496, 248, 16, 16),
			("stance-rf", "chrome.png", 416, 264, 16, 16),
			("stance-rf-d", "chrome.png", 432, 264, 16, 16),
			("stance-rf-h", "chrome.png", 448, 264, 16, 16),
			("stance-hf", "chrome.png", 464, 264, 16, 16),
			("stance-hf-d", "chrome.png", 480, 264, 16, 16),
			("stance-hf-h", "chrome.png", 496, 264, 16, 16),
		];

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.UTF8.GetBytes(v);
			Be16(s, b.Length);
			s.Write(b, 0, b.Length);
		}

		static Png LoadPng(string file)
		{
			using var s = File.OpenRead(Path.Combine("mods", "d2k", "uibits", file));
			var png = new Png(s);
			if (png.Type != SpriteFrameType.Rgba32)
				throw new InvalidDataException(file + ": expected RGBA");
			return png;
		}

		// RGBA pixel -> nearest base slot; mostly transparent -> 0.
		static byte Pixel(Png png, int x, int y, byte[] palette)
		{
			var o = 4 * (y * png.Width + x);
			if (png.Data[o + 3] < 128)
				return 0;
			int best = 1, bestDistance = int.MaxValue;
			for (var i = 1; i < 128; i++)
			{
				int dr = palette[3 * i] - png.Data[o], dg = palette[3 * i + 1] - png.Data[o + 1], db = palette[3 * i + 2] - png.Data[o + 2];
				var d = dr * dr + dg * dg + db * db;
				if (d < bestDistance)
				{
					best = i;
					bestDistance = d;
				}
			}

			return (byte)best;
		}

		static byte[] Panel(Png png, byte[] palette, int x, int y, int w, int h, int l, int t, int r, int b)
		{
			using var ms = new MemoryStream();
			Be16(ms, w); Be16(ms, h); Be16(ms, l); Be16(ms, t); Be16(ms, r); Be16(ms, b);
			for (var yy = 0; yy < h; yy++)
				for (var xx = 0; xx < w; xx++)
					ms.WriteByte(Pixel(png, x + xx, y + yy, palette));
			return ms.ToArray();
		}

		// chrome.yaml "dialog" (Regions form): background 478x478 at 1,1, 9 px borders and corners.
		// Composed into one 496x496 9-slice image; the 189 px border strips are tiled.
		static byte[] Dialog(Png png, byte[] palette)
		{
			const int B = 9, C = 478, W = C + 2 * B;
			var px = new byte[W * W];
			void Copy(int sx, int sy, int dx, int dy, int w, int h)
			{
				for (var y = 0; y < h; y++)
					for (var x = 0; x < w; x++)
						px[(dy + y) * W + dx + x] = Pixel(png, sx + x, sy + y, palette);
			}

			Copy(1, 1, B, B, C, C);
			for (var i = 0; i < C; i += 189)
			{
				var n = Math.Min(189, C - i);
				Copy(1, 481, B + i, 0, n, B);       // border-t
				Copy(1, 490, B + i, B + C, n, B);   // border-b
				Copy(481, 1, 0, B + i, B, n);       // border-l
				Copy(490, 1, B + C, B + i, B, n);   // border-r
			}

			Copy(192, 481, 0, 0, B, B);
			Copy(201, 481, B + C, 0, B, B);
			Copy(192, 490, 0, B + C, B, B);
			Copy(201, 490, B + C, B + C, B, B);

			using var ms = new MemoryStream();
			Be16(ms, W); Be16(ms, W); Be16(ms, B); Be16(ms, B); Be16(ms, B); Be16(ms, B);
			ms.Write(px, 0, px.Length);
			return ms.ToArray();
		}

		static byte[] Font(string file, int size, int ascender)
		{
			using var font = new FreeTypeFont(File.ReadAllBytes(file));
			using var ms = new MemoryStream();
			Be16(ms, ascender); Be16(ms, size); Be16(ms, 32); Be16(ms, 95);
			for (var c = 32; c < 127; c++)
			{
				var g = font.CreateGlyph((char)c, size, 1f);
				Be16(ms, g.Offset.X); Be16(ms, g.Offset.Y);
				Be16(ms, g.Size.Width); Be16(ms, g.Size.Height); Be16(ms, (int)g.Advance);
				if (g.Data != null)
					ms.Write(g.Data, 0, g.Size.Width * g.Size.Height);
			}

			return ms.ToArray();
		}

		static string ModPath(string p)
		{
			var parts = p.Split('|');
			return Path.Combine("mods", parts[0], parts[1]);
		}

		// Every message of the mod's FluentMessages that resolves without arguments.
		static void Strings(List<(string, string)> strings)
		{
			var mod = MiniYaml.FromStream(File.OpenRead(Path.Combine("mods", "d2k", "mod.yaml")), "mod.yaml").ToList();
			var files = mod.First(n => n.Key == "FluentMessages").Value.Nodes.Select(n => ModPath(n.Key)).ToList();
			var text = string.Join("\n", files.Select(File.ReadAllText));
			var bundle = new FluentBundle("en", text, e => throw new InvalidDataException(e.Message));
			foreach (var line in text.Split('\n'))
			{
				var eq = line.IndexOf(" =", StringComparison.Ordinal);
				if (eq <= 0 || line.StartsWith(' ') || line.StartsWith('#') || line.StartsWith('-'))
					continue;
				var key = line[..eq].Trim();
				try
				{
					if (bundle.TryGetMessage(key, out var value) && value != null)
						strings.Add((key, value));
				}
				catch (Exception)
				{
					// needs arguments: the engine formats those itself
				}
			}

			// Campaign missions: "mission.<n>" = dir|title|campaign, "briefing.<dir>" = text.
			var missions = MiniYaml.FromStream(File.OpenRead(Path.Combine("mods", "d2k", "missions.yaml")), "missions.yaml").ToList();
			var n2 = 0;
			foreach (var campaign in missions)
				foreach (var m in campaign.Value.Nodes)
				{
					var dir = Path.Combine("mods", "d2k", "maps", m.Key);
					var map = MiniYaml.FromStream(File.OpenRead(Path.Combine(dir, "map.yaml")), "map.yaml").ToList();
					var title = map.First(x => x.Key == "Title").Value.Value;
					strings.Add(("mission." + n2++, m.Key + "|" + title + "|" + campaign.Key));
					var ftl = Path.Combine(dir, "map.ftl");
					if (File.Exists(ftl))
					{
						var mapBundle = new FluentBundle("en", File.ReadAllText(ftl), e => throw new InvalidDataException(e.Message));
						if (mapBundle.TryGetMessage("briefing", out var briefing))
							strings.Add(("briefing." + m.Key, briefing.Trim()));
					}
				}
		}


		// skirmish-ui: the skirmish map list. "skirmish.<n>" = dir|title|players|bx,by,bw,bh|x,y;x,y;... (players = Playable
		// player slots, bounds and the mpspawn cells in map cells, spawn cells relative to the bounds, in map file order =
		// the lobby's spawn numbers 1..n) for every Categories: Conquest map of mods/d2k/maps (directories and .oramap
		// archives), and an entry "skp.<dir>" PNL8 = the map.png preview mapped to the base palette (w, h, 0, 0, 0, 0).
		static void SkirmishMaps(List<(string, string)> strings, List<(string Name, uint Type, byte[] Data)> entries, byte[] palette)
		{
			var root = Path.Combine("mods", "d2k", "maps");
			var n = 0;
			var names = Directory.GetDirectories(root).Concat(Directory.GetFiles(root, "*.oramap")).OrderBy(x => x, StringComparer.Ordinal);
			foreach (var path in names)
			{
				byte[] yamlBytes, pngBytes;
				string dir;
				if (Directory.Exists(path))
				{
					dir = Path.GetFileName(path);
					if (!File.Exists(Path.Combine(path, "map.yaml")) || !File.Exists(Path.Combine(path, "map.png")))
						continue;
					yamlBytes = File.ReadAllBytes(Path.Combine(path, "map.yaml"));
					pngBytes = File.ReadAllBytes(Path.Combine(path, "map.png"));
				}
				else
				{
					dir = Path.GetFileNameWithoutExtension(path);
					using var zip = ZipFile.OpenRead(path);
					byte[] Read(string name)
					{
						var e = zip.GetEntry(name);
						if (e == null)
							return null;
						using var es = e.Open();
						using var m = new MemoryStream();
						es.CopyTo(m);
						return m.ToArray();
					}

					yamlBytes = Read("map.yaml");
					pngBytes = Read("map.png");
					if (yamlBytes == null || pngBytes == null)
						continue;
				}

				var map = MiniYaml.FromStream(new MemoryStream(yamlBytes), "map.yaml").ToList();
				string Val(string key) => map.FirstOrDefault(x => x.Key == key)?.Value.Value;
				var cats = Val("Categories");
				if (cats == null || !cats.Split(',').Select(c => c.Trim()).Contains("Conquest") || Val("Visibility") != "Lobby")
					continue;
				var playable = map.FirstOrDefault(x => x.Key == "Players")?.Value.Nodes
					.Count(p => p.Key.StartsWith("PlayerReference", StringComparison.Ordinal)
						&& p.Value.Nodes.Any(c => c.Key == "Playable" && c.Value.Value == "True")) ?? 0;
				var bounds = Val("Bounds").Split(',').Select(v => int.Parse(v.Trim())).ToArray();
				var spawns = new List<string>();
				foreach (var a in map.FirstOrDefault(x => x.Key == "Actors")?.Value.Nodes ?? [])
					if (a.Value.Value == "mpspawn")
					{
						var loc = a.Value.Nodes.First(c => c.Key == "Location").Value.Value.Split(',').Select(v => int.Parse(v.Trim())).ToArray();
						spawns.Add($"{loc[0] - bounds[0]},{loc[1] - bounds[1]}");
					}

				if (playable < 2 || spawns.Count < 2 || dir.Length > 18)
					continue;
				var png = new Png(new MemoryStream(pngBytes));
				var rgb = new byte[png.Width * png.Height * 3];
				for (var i = 0; i < png.Width * png.Height; i++)
				{
					if (png.Type == SpriteFrameType.Indexed8)
					{
						var c = png.Palette[png.Data[i]];
						rgb[3 * i] = c.R; rgb[3 * i + 1] = c.G; rgb[3 * i + 2] = c.B;
					}
					else
					{
						var st = png.PixelStride;
						rgb[3 * i] = png.Data[st * i]; rgb[3 * i + 1] = png.Data[st * i + 1]; rgb[3 * i + 2] = png.Data[st * i + 2];
					}
				}

				using var ms = new MemoryStream();
				Be16(ms, png.Width); Be16(ms, png.Height); Be16(ms, 0); Be16(ms, 0); Be16(ms, 0); Be16(ms, 0);
				for (var i = 0; i < png.Width * png.Height; i++)
				{
					int best = 1, bestD = int.MaxValue;
					for (var k = 1; k < 128; k++)
					{
						int dr = palette[3 * k] - rgb[3 * i], dg = palette[3 * k + 1] - rgb[3 * i + 1], db = palette[3 * k + 2] - rgb[3 * i + 2];
						var d = dr * dr + dg * dg + db * db;
						if (d < bestD) { best = k; bestD = d; }
					}

					ms.WriteByte((byte)best);
				}

				entries.Add(("skp." + dir, TypePNL8, ms.ToArray()));
				var title = Val("Title");
				strings.Add(("skirmish." + n++, $"{dir}|{title}|{playable}|{bounds[0]},{bounds[1]},{bounds[2]},{bounds[3]}|{string.Join(";", spawns)}"));
			}

			Console.WriteLine($"d2kui: {n} skirmish maps");
		}

		public static int Run(string paletteFile, string outPack)
		{
			NativeLibrary.SetDllImportResolver(typeof(FreeTypeFont).Assembly,
				(name, asm, path) => name == "freetype6" ? NativeLibrary.Load("libfreetype.so.6") : IntPtr.Zero);

			var palette = File.ReadAllBytes(paletteFile);
			if (palette.Length != 768)
			{
				Console.Error.WriteLine("d2kui: palette must be 768 bytes");
				return 1;
			}

			var entries = new List<(string Name, uint Type, byte[] Data)> { ("palette", TypePAL8, palette) };
			var dialogPng = LoadPng("dialog.png");
			entries.Add(("pnl.dialog", TypePNL8, Dialog(dialogPng, palette)));
			foreach (var (name, image, r) in Panels)
			{
				var png = image == "dialog.png" ? dialogPng : LoadPng(image);
				entries.Add(("pnl." + name, TypePNL8,
					Panel(png, palette, r[0], r[1], r[2] + r[4] + r[6], r[3] + r[5] + r[7], r[2], r[3], r[6], r[7])));
			}

			var glyphs = LoadPng("glyphs.png");
			entries.Add(("pnl.checked", TypePNL8, Panel(glyphs, palette, 187, 0, 16, 16, 0, 0, 0, 0)));
			var chrome = LoadPng("chrome.png");
			foreach (var (name, image, x, y, w, h) in Images)
				entries.Add(("pnl." + name, TypePNL8, Panel(image == "chrome.png" ? chrome : glyphs, palette, x, y, w, h, 0, 0, 0, 0)));

			var mod = MiniYaml.FromStream(File.OpenRead(Path.Combine("mods", "d2k", "mod.yaml")), "mod.yaml").ToList();
			foreach (var f in mod.First(n => n.Key == "Fonts").Value.Nodes)
			{
				string V(string k) => f.Value.Nodes.First(c => c.Key == k).Value.Value;
				entries.Add(("fnt." + f.Key, TypeFNT8, Font(ModPath(V("Font")), int.Parse(V("Size")), int.Parse(V("Ascender")))));
			}

			var strings = new List<(string, string)>();
			Strings(strings);
			SkirmishMaps(strings, entries, palette);
			using (var ms = new MemoryStream())
			{
				Be16(ms, strings.Count);
				foreach (var (k, v) in strings)
				{
					Str(ms, k);
					Str(ms, v);
				}

				entries.Add(("strings", TypeSTRS, ms.ToArray()));
			}

			D2kMap.WritePackPublic(outPack, entries);
			Console.WriteLine($"d2kui: {entries.Count} entries, {strings.Count} strings, pack {new FileInfo(outPack).Length} bytes");
			return 0;
		}
	}
}
