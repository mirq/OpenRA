// D2kShroudArt -- the shroud and fog edge art of OpenRA's ShroudRenderer for an 8-bit screen.
//
// ShroudRenderer (OpenRA.Mods.Common/Traits/World/ShroudRenderer.cs) draws, per cell, one of
// Index.Length edge sprites (+ the OverrideFull one) of a cosmetic random variant: the shroud
// sequences with BlendMode Subtractive, the fog ones (D2k ConvertShroudToFog) with Multiply. An
// 8-bit screen cannot blend, so each sprite pixel becomes a brightness level 0..4 (4 = unchanged,
// 0 = black) that the engine applies with darkening tables:
//   shroud (Subtractive: dest - src):                   keep = 1 - luminance(src)
//   fog    (Multiply: dest * src + dest * (1 - alpha)):  keep = luminance(src) + 1 - alpha
// (src premultiplied, as OpenRA's sheets hold it; GL blend functions in Sdl2GraphicsContext.cs)
// Approximation: subtracting src is exact only on a white destination; on darker terrain it
// darkens relatively more than this ratio does.
//
// "shroudart" SHA1, big-endian:
//   u8 version (1), u8 variants, u8 spritesPerVariant, u8 indexCount, indexCount * u8 Index (the
//   corner mask of sprite i), u8 overrideIndex (corner mask drawn with the full sprite), u8
//   useExtendedIndex (always 0: refused otherwise)
//   then for shroud, then fog: variants * spritesPerVariant sprites:
//     i8 x, i8 y (top-left relative to the cell's top-left), u8 w, u8 h, w*h levels
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kShroudArt
	{
		const uint TypeSHA1 = 0x53484131;

		static int Level(double keep) => Math.Clamp((int)Math.Round(keep * 4), 0, 4);

		static void Sprite(MemoryStream ms, Sprite s, byte[] paletteRgb, bool fog, int fullLevel)
		{
			if (s == null || fullLevel >= 0)
			{
				// The override sprites (shroud.png / fog.png) cover the whole cell evenly.
				ms.WriteByte(0); ms.WriteByte(0); ms.WriteByte(32); ms.WriteByte(32);
				for (var i = 0; i < 32 * 32; i++)
					ms.WriteByte((byte)Math.Max(fullLevel, 0));
				return;
			}

			int w = s.Bounds.Width, h = s.Bounds.Height;
			// ShroudRenderer: drawn at the cell centre + Offset - Size / 2.
			var x = 16 + (int)Math.Round(s.Offset.X - s.Size.X / 2);
			var y = 16 + (int)Math.Round(s.Offset.Y - s.Size.Y / 2);
			if (x < -128 || x > 127 || y < -128 || y > 127 || w > 255 || h > 255)
				throw new InvalidDataException("shroud sprite out of range");
			ms.WriteByte((byte)(sbyte)x); ms.WriteByte((byte)(sbyte)y); ms.WriteByte((byte)w); ms.WriteByte((byte)h);
			var indexed = s.Sheet.Type == SheetType.Indexed;
			var data = s.Sheet.GetData();
			var stride = 4 * s.Sheet.Size.Width;
			var px = indexed ? D2kMission.Pixels(s) : null;
			for (var yy = 0; yy < h; yy++)
				for (var xx = 0; xx < w; xx++)
				{
					// Premultiplied source colour and alpha, 0..1.
					double r, g, b, a;
					if (indexed)
					{
						var p = px[yy * w + xx];
						a = p == 0 ? 0 : 1;
						r = a * paletteRgb[3 * p] / 255.0; g = a * paletteRgb[3 * p + 1] / 255.0; b = a * paletteRgb[3 * p + 2] / 255.0;
					}
					else
					{
						var o = (s.Bounds.Y + yy) * stride + 4 * (s.Bounds.X + xx); // BGRA (Util.ChannelMasks)
						b = data[o] / 255.0; g = data[o + 1] / 255.0; r = data[o + 2] / 255.0; a = data[o + 3] / 255.0;
					}

					var lum = 0.299 * r + 0.587 * g + 0.114 * b;
					// Multiply: dst * src + dst * (1 - a); Subtractive: dst - src.
					ms.WriteByte((byte)Level(fog ? lum + 1 - a : 1 - lum));
				}
		}

		static double PngLuminance(string file)
		{
			using var s = File.OpenRead(file);
			var png = new OpenRA.FileFormats.Png(s);
			var bpp = png.Type == SpriteFrameType.Rgba32 ? 4 : png.Type == SpriteFrameType.Rgb24 ? 3 :
				throw new InvalidDataException(file + ": unexpected format");
			for (var i = 0; i < png.Width * png.Height; i++)
				for (var c = 0; c < 3; c++)
					if (png.Data[bpp * i + c] != png.Data[c])
						throw new InvalidDataException(file + ": not a uniform colour (unsupported)");
			return (0.299 * png.Data[0] + 0.587 * png.Data[1] + 0.114 * png.Data[2]) / 255.0;
		}

		public static void Add(World world, Map spriteMap, byte[] paletteRgb, List<(string Name, uint Type, byte[] Data)> entries)
		{
			dynamic info = world.WorldActor.Info.TraitInfos<TraitInfo>().First(t => t.GetType().Name == "ShroudRendererInfo");
			if ((bool)info.UseExtendedIndex)
				throw new InvalidDataException("ShroudRenderer.UseExtendedIndex is not supported");
			string sequence = info.Sequence;
			string[] shroudVariants = ((IEnumerable<string>)info.ShroudVariants).ToArray();
			string[] fogVariants = ((IEnumerable<string>)info.FogVariants).ToArray();
			int[] index = ((IEnumerable<int>)info.Index).ToArray();
			string overrideShroud = info.OverrideFullShroud, overrideFog = info.OverrideFullFog;
			if (overrideShroud == null || overrideFog == null)
				throw new InvalidDataException("ShroudRenderer without full-cell overrides is not supported");
			int overrideIndex = info.OverrideShroudIndex;
			if (index.Any(i => i < 1 || i > 15) || overrideIndex < 1 || overrideIndex > 15)
				throw new InvalidDataException("ShroudRenderer index outside the corner masks");

			// The override sprites: shroud.png drawn subtractively, fog.png multiplied.
			var bits = Path.Combine("mods", "d2k", "bits");
			var shroudFull = Level(1 - PngLuminance(Path.Combine(bits, "shroud.png")));
			var fogFull = Level(PngLuminance(Path.Combine(bits, "fog.png")));

			using var ms = new MemoryStream();
			ms.WriteByte(1);
			ms.WriteByte((byte)shroudVariants.Length);
			ms.WriteByte((byte)(index.Length + 1));
			ms.WriteByte((byte)index.Length);
			foreach (var i in index)
				ms.WriteByte((byte)i);
			ms.WriteByte((byte)overrideIndex);
			ms.WriteByte(0);
			for (var pass = 0; pass < 2; pass++)
			{
				var fog = pass == 1;
				foreach (var variant in fog ? fogVariants : shroudVariants)
				{
					var seq = spriteMap.Sequences.GetSequence(sequence, variant);
					for (var i = 0; i < index.Length; i++)
						Sprite(ms, seq.GetSprite(i), paletteRgb, fog, -1);
					Sprite(ms, null, paletteRgb, fog, fog ? fogFull : shroudFull);
				}
			}

			entries.Add(("shroudart", TypeSHA1, ms.ToArray()));
			Console.WriteLine($"  shroud art: {shroudVariants.Length} variants x {index.Length + 1} sprites, " +
				$"full shroud level {shroudFull}, full fog level {fogFull}");
		}
	}
}
