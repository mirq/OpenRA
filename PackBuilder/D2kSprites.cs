// D2kSprites -- real Dune 2000 unit + building sprites -> OPAK pack + expected frame.
//
//   PackBuilder d2ksprites CONTENTDIR OUT.pack OUT.render
//
// Sequences (mods/d2k/sequences/vehicles.yaml, structures.yaml):
//   quad               idle  DATA.R16 Start 1667, 32 facings
//   conyard.atreides   idle  DATA.R16 Start 2807, 1 frame, Offset -48,64
// The sequences name the true-colour DATA.R16 as patched to 1.06; the same frames exist indexed in
// the CD's DATA.R8 at D2kMap.R8Index (frame count and every chosen frame's size are CHECKED against
// the CD's R16 twin below). Frames are decoded
// by upstream R8Loader; frames carrying their own embedded palette are rejected (hard error), so
// every exported pixel indexes the global PALETTE.BIN. Index 0 is transparent; 240..255 is the
// D2k player-colour ramp, left untouched here (palette-budget decision: see the porting log).
//
// Pack entries (OPAK v1, big-endian):
//   "palette" PAL8  768 bytes RGB (upstream ImmutablePalette over PALETTE.BIN)
//   "s<N>"    SPR8  u16 w, u16 h, i16 ox, i16 oy (upstream Frame.Offset), w*h indexed pixels
//   "layout"  SLAY  u16 count, count * (u16 sprite, i16 topLeftX, i16 topLeftY)
// Expected render: one 640x480 frame, background index 2, sprites pasted in layout order.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Mods.D2k.SpriteLoaders;

namespace OpenRA.PackBuilder
{
	static class D2kSprites
	{
		const uint TypePAL8 = 0x50414C38;
		const uint TypeSPR8 = 0x53505238;
		const uint TypeSLAY = 0x534C4159;
		const int ViewW = 640, ViewH = 480, Background = 2;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, uint v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Be64(Stream s, ulong v) { Be32(s, (uint)(v >> 32)); Be32(s, (uint)v); }

		static ISpriteFrame[] Load(string contentDir, string file)
		{
			using var s = File.OpenRead(Path.Combine(contentDir, file));
			if (!new R8Loader().TryParseSprite(s, file, out var f, out _))
				throw new InvalidDataException(file + ": not an R8/R16 file");
			return f;
		}

		public static int Run(string contentDir, string outPack, string outRender)
		{
			var r8 = Load(contentDir, "DATA.R8");
			var r16 = Load(contentDir, "DATA.R16");
			if (r8.Length != r16.Length)
			{
				Console.Error.WriteLine($"d2ksprites: DATA.R8 has {r8.Length} frames but DATA.R16 {r16.Length}");
				return 1;
			}

			// (first frame, count, anchor x, anchor y) -- anchors chosen for the test layout
			var groups = new List<(int Start, int Count, int[] Xs, int[] Ys)>();
			var qx = new int[32]; var qy = new int[32];
			for (var k = 0; k < 32; k++) { qx[k] = 80 + (k % 8) * 70; qy[k] = 60 + (k / 8) * 70; }
			groups.Add((1667, 32, qx, qy));
			groups.Add((2807, 1, [320], [400]));

			var frames = new List<(byte[] Data, int W, int H, int Ox, int Oy)>();
			var layout = new List<(int Sprite, int X, int Y)>();
			foreach (var (start, count, xs, ys) in groups)
				for (var i = 0; i < count; i++)
				{
					var f = r8[D2kMap.R8Index(start + i)];
					if (f is not R8Loader.Frame fr || fr.Type != SpriteFrameType.Indexed8)
					{
						Console.Error.WriteLine($"d2ksprites: frame {start + i} carries its own palette / is not indexed (unsupported)");
						return 1;
					}

					if (r16[D2kMap.R8Index(start + i)].Size != fr.Size)
					{
						Console.Error.WriteLine($"d2ksprites: frame {start + i} size differs between R8 and R16");
						return 1;
					}

					// OpenRA places the frame centred on the anchor, shifted by Offset: top-left = anchor + Offset - Size/2
					// (Offset here is upstream's already-derived w/2 - x, h/2 - y vector).
					var ox = (int)fr.Offset.X;
					var oy = (int)fr.Offset.Y;
					layout.Add((frames.Count, xs[i] + ox - fr.Size.Width / 2, ys[i] + oy - fr.Size.Height / 2));
					frames.Add((fr.Data, fr.Size.Width, fr.Size.Height, ox, oy));
				}

			var palRgb = new byte[768];
			using (var s = File.OpenRead(Path.Combine(contentDir, "PALETTE.BIN")))
			{
				var pal = new ImmutablePalette(s, [], []);
				for (var i = 0; i < 256; i++)
				{
					var c = pal[i];
					palRgb[3 * i] = (byte)(c >> 16); palRgb[3 * i + 1] = (byte)(c >> 8); palRgb[3 * i + 2] = (byte)c;
				}
			}

			var entries = new List<(string Name, uint Type, byte[] Data)> { ("palette", TypePAL8, palRgb) };
			for (var i = 0; i < frames.Count; i++)
			{
				using var ms = new MemoryStream();
				Be16(ms, frames[i].W); Be16(ms, frames[i].H); Be16(ms, frames[i].Ox); Be16(ms, frames[i].Oy);
				ms.Write(frames[i].Data, 0, frames[i].Data.Length);
				entries.Add(("s" + i, TypeSPR8, ms.ToArray()));
			}

			using (var ms = new MemoryStream())
			{
				Be16(ms, layout.Count);
				foreach (var (sp, x, y) in layout)
				{
					Be16(ms, sp); Be16(ms, x); Be16(ms, y);
				}

				entries.Add(("layout", TypeSLAY, ms.ToArray()));
			}

			using (var o = new FileStream(outPack, FileMode.Create, FileAccess.Write))
			{
				o.Write("OPAK"u8);
				Be32(o, 1);
				Be32(o, (uint)entries.Count);
				var cursor = 12UL + (ulong)entries.Sum(e => 4 + e.Name.Length + 4 + 8 + 8);
				foreach (var e in entries)
				{
					Be32(o, (uint)e.Name.Length);
					o.Write(System.Text.Encoding.ASCII.GetBytes(e.Name));
					Be32(o, e.Type);
					Be64(o, cursor);
					Be64(o, (ulong)e.Data.Length);
					cursor += (ulong)e.Data.Length;
				}

				foreach (var e in entries)
					o.Write(e.Data, 0, e.Data.Length);
			}

			var fb = new byte[ViewW * ViewH];
			Array.Fill(fb, (byte)Background);
			foreach (var (sp, x, y) in layout)
			{
				var (data, w, h, _, _) = frames[sp];
				for (var yy = 0; yy < h; yy++)
					for (var xx = 0; xx < w; xx++)
					{
						var p = data[yy * w + xx];
						var dx = x + xx; var dy = y + yy;
						if (p != 0 && dx >= 0 && dy >= 0 && dx < ViewW && dy < ViewH)
							fb[dy * ViewW + dx] = p;
					}
			}

			File.WriteAllBytes(outRender, fb);
			Console.WriteLine($"d2ksprites: {frames.Count} frames, pack {new FileInfo(outPack).Length} bytes");
			return 0;
		}
	}
}
