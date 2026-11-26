// SpriteFixture: C# side of the M3 renderer parity fixture (scrolling tile map, clipped sprite
// blits with per-player colour remap, glyph text).
//
// Pinned side: (1) the per-player palette slots are computed by the REAL
// OpenRA.Graphics.PlayerColorRemap (float/HSV maths stays on the host, in the content pipeline);
// (2) the expected frames come from a deliberately naive per-pixel reference of the drawing
// semantics documented in native/engine/render.h. Inputs (tiles, sprites, font, scenes) come from
// the shared LCG so the native side regenerates them without any file but the palette.
// Usage: dotnet run --project native/tests/sprite/csharp -- OUT_PALETTE.bin OUT_EXPECTED.bin
using System;
using System.Collections.Immutable;
using System.IO;
using OpenRA.Graphics;
using OpenRA.Primitives;

namespace OpenRA.SpriteFixture
{
	static class Program
	{
		const int W = 96, H = 64, TW = 16, TH = 16, Cols = 12, Rows = 8;
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static int Main(string[] args)
		{
			// --- palette: base ramp + 8 player colour banks (16 slots each at 32 + 16 * p) ---
			var palette = new byte[768];
			for (var i = 0; i < 256; i++)
			{
				palette[3 * i] = (byte)(i * 7);
				palette[3 * i + 1] = (byte)(i * 3);
				palette[3 * i + 2] = (byte)(255 - i);
			}

			for (var i = 16; i < 32; i++)
			{
				var g = (byte)(40 + (i - 16) * 13);
				palette[3 * i] = palette[3 * i + 1] = palette[3 * i + 2] = g;
			}

			Color[] playerColors =
			[
				Color.FromArgb(255, 200, 30, 30), Color.FromArgb(255, 30, 60, 220), Color.FromArgb(255, 40, 180, 60),
				Color.FromArgb(255, 230, 200, 40), Color.FromArgb(255, 160, 60, 200), Color.FromArgb(255, 240, 130, 20),
				Color.FromArgb(255, 30, 200, 200), Color.FromArgb(255, 220, 220, 220),
			];
			var remapIndices = ImmutableArray.CreateRange(System.Linq.Enumerable.Range(16, 16));
			for (var p = 0; p < 8; p++)
			{
				var remap = new PlayerColorRemap(remapIndices, playerColors[p]);
				for (var i = 0; i < 16; i++)
				{
					var orig = Color.FromArgb(255, palette[3 * (16 + i)], palette[3 * (16 + i) + 1], palette[3 * (16 + i) + 2]);
					var c = remap.GetRemappedColor(orig, 16 + i);
					var slot = 32 + 16 * p + i;
					palette[3 * slot] = c.R;
					palette[3 * slot + 1] = c.G;
					palette[3 * slot + 2] = c.B;
				}
			}

			File.WriteAllBytes(args[0], palette);

			// --- shared deterministic inputs ---
			lcg = 1234;
			var tiles = new byte[6][];
			for (var t = 0; t < 6; t++)
			{
				tiles[t] = new byte[TW * TH];
				for (var i = 0; i < tiles[t].Length; i++)
					tiles[t][i] = (byte)(1 + NextRand() % 15); // opaque terrain: indices 1..15 plus a few zeros
				tiles[t][5] = 0;
			}

			var map = new int[Cols * Rows];
			for (var i = 0; i < map.Length; i++)
				map[i] = (int)(NextRand() % 6);

			var sprites = new byte[3][];
			var spriteW = new[] { 12, 9, 16 };
			var spriteH = new[] { 14, 9, 16 };
			for (var s = 0; s < 3; s++)
			{
				sprites[s] = new byte[spriteW[s] * spriteH[s]];
				for (var i = 0; i < sprites[s].Length; i++)
				{
					var r = NextRand() % 8;
					sprites[s][i] = r < 2 ? (byte)0 : (r < 6 ? (byte)(16 + NextRand() % 16) : (byte)(1 + NextRand() % 15));
				}
			}

			var font = new byte[96 * 8];
			for (var i = 0; i < font.Length; i++)
				font[i] = (byte)(NextRand() & 0xFF);

			using var o = new FileStream(args[1], FileMode.Create);
			var fb = new byte[W * H];
			for (var sc = 0; sc < 40; sc++)
			{
				Array.Fill(fb, (byte)1);
				var sx = (int)(NextRand() % 300) - 60;
				var sy = (int)(NextRand() % 200) - 40;

				// Terrain: opaque copy of the visible part of the scrolled map.
				for (var y = 0; y < H; y++)
					for (var x = 0; x < W; x++)
					{
						var wx = x + sx;
						var wy = y + sy;
						if (wx < 0 || wy < 0 || wx >= Cols * TW || wy >= Rows * TH)
							continue;
						fb[y * W + x] = tiles[map[wy / TH * Cols + wx / TW]][wy % TH * TW + wx % TW];
					}

				// Sprites (index 0 transparent) with per-player remap of indices 16..31, clipped.
				for (var k = 0; k < 5; k++)
				{
					var id = (int)(NextRand() % 3);
					var px = (int)(NextRand() % 140) - 30;
					var py = (int)(NextRand() % 100) - 25;
					var player = (int)(NextRand() % 9); // 8 = no remap
					for (var y = 0; y < spriteH[id]; y++)
						for (var x = 0; x < spriteW[id]; x++)
						{
							var p = sprites[id][y * spriteW[id] + x];
							var dx = px + x;
							var dy = py + y;
							if (p == 0 || dx < 0 || dy < 0 || dx >= W || dy >= H)
								continue;
							if (player < 8 && p >= 16 && p < 32)
								p = (byte)(32 + 16 * player + (p - 16));
							fb[dy * W + dx] = p;
						}
				}

				// Glyph text: 8x8 1bpp, MSB left, ASCII 32..127.
				var len = 3 + (int)(NextRand() % 7);
				var tx = (int)(NextRand() % 120) - 20;
				var ty = (int)(NextRand() % 80) - 10;
				var colour = (byte)(200 + NextRand() % 56);
				for (var c = 0; c < len; c++)
				{
					var ch = 32 + (int)(NextRand() % 96);
					for (var gy = 0; gy < 8; gy++)
						for (var gx = 0; gx < 8; gx++)
						{
							if ((font[(ch - 32) * 8 + gy] & (0x80 >> gx)) == 0)
								continue;
							var dx = tx + c * 8 + gx;
							var dy = ty + gy;
							if (dx >= 0 && dy >= 0 && dx < W && dy < H)
								fb[dy * W + dx] = colour;
						}
				}

				o.Write(fb, 0, fb.Length);
			}

			return 0;
		}
	}
}
