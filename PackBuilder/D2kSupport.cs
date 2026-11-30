// D2kSupport -- an OpenRA support directory whose D2k content OpenRA itself can load, in the
// 8-bit indexed form the Amiga engine draws.
//
//   PackBuilder d2ksupport CONTENTDIR PATCH_DATA.R16 SUPPORTDIR
//
// CONTENTDIR is the CD's files (PackBuilder/extract), PATCH_DATA.R16 the 1.06 patch's DATA.R16
// (OpenRA requires the patch: mods/d2k-content/installer/downloads.yaml "patch106"). Writes
// SUPPORTDIR/Content/d2k/v3/ with a link to every CD file, except DATA.R16, which is rebuilt in
// the patch's frame numbering from indexed frames: the CD's DATA.R8 frame at D2kMap.R8Index where
// one exists (raw bytes, unchanged), else the patch frame mapped to the nearest PALETTE.BIN colour.
// OpenRA's R8Loader reads both bit depths from a file of either name.
using System;
using System.Collections.Generic;
using System.IO;
using OpenRA.Graphics;
using OpenRA.Mods.D2k.SpriteLoaders;

namespace OpenRA.PackBuilder
{
	static class D2kSupport
	{
		// Byte range of every frame record of an R8/R16 file (same walk as R8Loader.Frame).
		static List<(int Start, int End)> FrameRanges(byte[] d)
		{
			var list = new List<(int, int)>();
			var p = 0;
			while (p < d.Length)
			{
				while (p < d.Length && d[p] == 0)
					p++;
				if (p >= d.Length)
					break;
				var start = p;
				var type = d[p++];
				var w = BitConverter.ToInt32(d, p);
				var h = BitConverter.ToInt32(d, p + 4);
				p += 16 + 4;
				var paletteHandle = BitConverter.ToInt32(d, p);
				p += 4;
				var bpp = d[p];
				p += 4 + w * h * (bpp / 8);
				if (type == 1 && paletteHandle != 0)
					p += 8 + 512;
				list.Add((start, p));
			}

			return list;
		}

		static byte Nearest(byte[] rgb, int r, int g, int b)
		{
			int best = 1, bestDistance = int.MaxValue;
			for (var i = 1; i < 256; i++)
			{
				int dr = rgb[3 * i] - r, dg = rgb[3 * i + 1] - g, db = rgb[3 * i + 2] - b;
				var d = dr * dr + dg * dg + db * db;
				if (d < bestDistance)
				{
					best = i;
					bestDistance = d;
				}
			}

			return (byte)best;
		}

		// An 8-bit R8 record for a true-colour patch frame (no embedded palette).
		static void WriteConverted(Stream o, byte[] patch, (int Start, int End) range, ISpriteFrame frame, byte[] palette)
		{
			var header = new byte[29];
			Array.Copy(patch, range.Start, header, 0, 29);
			header[0] = 1;
			BitConverter.GetBytes(0).CopyTo(header, 21); // paletteHandle: none
			header[25] = 8;                              // bpp
			o.Write(header, 0, header.Length);
			var data = frame.Data;
			var n = frame.Size.Width * frame.Size.Height;
			for (var i = 0; i < n; i++)
				o.WriteByte(data[4 * i + 3] < 128 ? (byte)0 : Nearest(palette, data[4 * i + 2], data[4 * i + 1], data[4 * i]));
		}

		public static int Run(string contentDir, string patchData, string supportDir)
		{
			var v3 = Path.Combine(supportDir, "Content", "d2k", "v3");
			Directory.CreateDirectory(v3);
			foreach (var file in Directory.EnumerateFiles(contentDir, "*", SearchOption.AllDirectories))
			{
				var rel = Path.GetRelativePath(contentDir, file);
				if (rel == "DATA.R16")
					continue;
				var target = Path.Combine(v3, rel);
				Directory.CreateDirectory(Path.GetDirectoryName(target));
				if (File.Exists(target) || Directory.Exists(target))
					File.Delete(target);
				File.CreateSymbolicLink(target, Path.GetFullPath(file));
			}

			var r8 = File.ReadAllBytes(Path.Combine(contentDir, "DATA.R8"));
			var patch = File.ReadAllBytes(patchData);
			var r8Ranges = FrameRanges(r8);
			var patchRanges = FrameRanges(patch);
			ISpriteFrame[] patchFrames;
			using (var s = new MemoryStream(patch))
				if (!new R8Loader().TryParseSprite(s, "DATA.R16", out patchFrames, out _))
					throw new InvalidDataException("patch DATA.R16: not an R16 file");
			if (patchFrames.Length != patchRanges.Count)
				throw new InvalidDataException("patch DATA.R16: frame walk disagrees with R8Loader");

			var palette = new byte[768];
			using (var s = File.OpenRead(Path.Combine(contentDir, "PALETTE.BIN")))
			{
				var pal = new ImmutablePalette(s, [], []);
				for (var i = 0; i < 256; i++)
				{
					var c = pal[i];
					palette[3 * i] = (byte)(c >> 16);
					palette[3 * i + 1] = (byte)(c >> 8);
					palette[3 * i + 2] = (byte)c;
				}
			}

			var copied = 0;
			var converted = 0;
			var outPath = Path.Combine(v3, "DATA.R16");
			if (File.Exists(outPath))
				File.Delete(outPath);
			using (var o = File.Create(outPath))
			{
				for (var i = 0; i < patchRanges.Count; i++)
				{
					int j;
					try
					{
						j = D2kMap.R8Index(i);
					}
					catch (InvalidDataException)
					{
						j = -1;
					}

					if (j >= 0 && j < r8Ranges.Count)
					{
						var (a, b) = r8Ranges[j];
						o.Write(r8, a, b - a);
						copied++;
					}
					else
					{
						WriteConverted(o, patch, patchRanges[i], patchFrames[i], palette);
						converted++;
					}
				}
			}

			Console.WriteLine($"d2ksupport: {v3}: DATA.R16 = {copied} CD R8 frames + {converted} converted patch frames");
			return 0;
		}
	}
}
