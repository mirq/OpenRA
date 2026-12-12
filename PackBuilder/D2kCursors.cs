// D2kCursors -- the mouse pointers of a mission pack (native/engine/cursor.h).
//
// Names, first frames, lengths and hotspots come from mods/d2k/cursors.yaml; frames are decoded by
// upstream R8Loader and placed like OpenRA.Game/Graphics/CursorManager.cs:
// top-left = mouse + (int)frame.Offset - hotspot - size/2.
// "cur.<name>" CUR8: u16 frames, frames * (i16 ox, i16 oy, u16 w, u16 h, w*h indexed pixels).
// Colours go to the nearest of the palette's base slots 1..127 (0 = transparent); the half-
// transparent shadow is dithered.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Mods.D2k.SpriteLoaders;

namespace OpenRA.PackBuilder
{
	static class D2kCursors
	{
		const uint TypeCUR8 = 0x43555238;
		const int BaseSlots = 128;

		static readonly string[] Names =
		[
			"default",
			"scroll-t", "scroll-tr", "scroll-r", "scroll-br", "scroll-b", "scroll-bl", "scroll-l", "scroll-tl",
			"scroll-t-blocked", "scroll-tr-blocked", "scroll-r-blocked", "scroll-br-blocked",
			"scroll-b-blocked", "scroll-bl-blocked", "scroll-l-blocked", "scroll-tl-blocked",
			"select", "move", "move-blocked", "attack", "generic-blocked",
			"enter", "enter-blocked", "guard", "capture", "deploy", "deploy-blocked", "sell", "sell-blocked", "repair", "repair-blocked"
		];

		// simgaps: cursors of the d2k mod's own SHP-TD (mods/d2k/bits/nopower.shp, cursors.yaml "nopower.shp: d2k": indexed
		// frames through PALETTE.BIN; index 1 is the cursor palette's ShadowIndex, drawn dithered like the half-transparent pixels)
		static readonly string[] ShpNames = ["powerdown", "powerdown-blocked"];

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static byte Nearest(byte[] palette, int r, int g, int b)
		{
			int best = 1, bestDistance = int.MaxValue;
			for (var i = 1; i < BaseSlots; i++)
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

		static void WriteFrame(Stream s, ISpriteFrame f, int hotX, int hotY, byte[] palette)
		{
			if (f.Type != SpriteFrameType.Bgra32)
				throw new InvalidDataException("cursor frame without its own palette (unsupported)");
			int w = f.Size.Width, h = f.Size.Height;
			Be16(s, (int)f.Offset.X - hotX - w / 2);
			Be16(s, (int)f.Offset.Y - hotY - h / 2);
			Be16(s, w);
			Be16(s, h);
			var data = f.Data;
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
				{
					var o = 4 * (y * w + x);
					var a = data[o + 3];
					var visible = a >= 192 || (a >= 64 && ((x + y) & 1) != 0);
					s.WriteByte(visible ? Nearest(palette, data[o + 2], data[o + 1], data[o]) : (byte)0);
				}
		}

		static void AddNoPower(List<(string Name, uint Type, byte[] Data)> entries, string contentDir, byte[] palette, MiniYamlNode mod)
		{
			var shp = mod.Value.Nodes.First(n => n.Key == "nopower.shp").Value;
			ISpriteFrame[] frames;
			using (var s = File.OpenRead(Path.Combine("mods", "d2k", "bits", "nopower.shp")))
				if (!new OpenRA.Mods.Cnc.SpriteLoaders.ShpTDLoader().TryParseSprite(s, "nopower.shp", out frames, out _))
					throw new InvalidDataException("nopower.shp: not a SHP-TD file");
			var pal = new byte[768];
			using (var s = File.OpenRead(Path.Combine(contentDir, "PALETTE.BIN")))
			{
				var ip = new ImmutablePalette(s, [], []);
				for (var i = 0; i < 256; i++)
				{
					var c = ip[i];
					pal[3 * i] = (byte)(c >> 16);
					pal[3 * i + 1] = (byte)(c >> 8);
					pal[3 * i + 2] = (byte)c;
				}
			}

			foreach (var name in ShpNames)
			{
				var node = shp.Nodes.First(n => n.Key == name).Value;
				int Value(string key, int fallback)
				{
					var v = node.Nodes.FirstOrDefault(c => c.Key == key)?.Value.Value;
					return v != null ? int.Parse(v) : fallback;
				}

				int start = Value("Start", 0), length = Value("Length", 1), hotX = Value("X", 0), hotY = Value("Y", 0);
				using var ms = new MemoryStream();
				Be16(ms, length);
				for (var i = 0; i < length; i++)
				{
					var f = frames[start + i];
					if (f.Type != SpriteFrameType.Indexed8)
						throw new InvalidDataException("nopower.shp: expected indexed frames");
					int w = f.Size.Width, h = f.Size.Height;
					Be16(ms, (int)f.Offset.X - hotX - w / 2);
					Be16(ms, (int)f.Offset.Y - hotY - h / 2);
					Be16(ms, w);
					Be16(ms, h);
					for (var y = 0; y < h; y++)
						for (var x = 0; x < w; x++)
						{
							var idx = f.Data[y * w + x];
							if (idx == 0 || (idx == 1 && ((x + y) & 1) == 0))
								ms.WriteByte(0);
							else if (idx == 1)
								ms.WriteByte(Nearest(palette, 0, 0, 0));
							else
								ms.WriteByte(Nearest(palette, pal[3 * idx], pal[3 * idx + 1], pal[3 * idx + 2]));
						}
				}

				entries.Add(("cur." + name, TypeCUR8, ms.ToArray()));
			}
		}

		public static void Add(List<(string Name, uint Type, byte[] Data)> entries, string contentDir, byte[] palette)
		{
			var yaml = MiniYaml.FromStream(
				new MemoryStream(File.ReadAllBytes(Path.Combine("mods", "d2k", "cursors.yaml"))), "cursors.yaml").ToList();
			var mouse = yaml.First(n => n.Key == "Cursors").Value.Nodes.First(n => n.Key == "MOUSE.R16").Value;
			AddNoPower(entries, contentDir, palette, yaml.First(n => n.Key == "Cursors"));
			ISpriteFrame[] frames;
			using (var s = File.OpenRead(Path.Combine(contentDir, "MOUSE.R16")))
				if (!new R8Loader().TryParseSprite(s, "MOUSE.R16", out frames, out _))
					throw new InvalidDataException("MOUSE.R16: not an R8/R16 file");

			foreach (var name in Names)
			{
				var node = mouse.Nodes.First(n => n.Key == name).Value;
				int Value(string key, int fallback)
				{
					var v = node.Nodes.FirstOrDefault(c => c.Key == key)?.Value.Value;
					return v != null ? int.Parse(v) : fallback;
				}

				int start = Value("Start", 0), length = Value("Length", 1);
				using var ms = new MemoryStream();
				Be16(ms, length);
				for (var i = 0; i < length; i++)
					WriteFrame(ms, frames[start + i], Value("X", 0), Value("Y", 0), palette);
				entries.Add(("cur." + name, TypeCUR8, ms.ToArray()));
			}
		}
	}
}
