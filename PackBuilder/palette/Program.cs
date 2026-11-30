// D2kPalette CONTENTDIR OUT.bin [RRGGBB...] -- the M5 palette (optional colours replace banks 0.. in order) (PORTING-WARPOS.md):
//   slots 0..127   reduced base colours (weighted median cut over the real pixel counts,
//                  split heaviest bucket at half weight, ties by source index),
//   slots 128..255 eight banks of 16 player colours (REAL OpenRA PlayerColorRemap over the
//                  original ramp for each house colour),
// and prints the reduction quality (weighted mean / max distance, 0..255 per channel).
// The pack builder reads this file unchanged into the pack; the engine maps sprite ramp
// indices 240..255 into the actor's bank at blit time.
using System;
using System.Collections.Generic;
using System.Collections.Immutable;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Mods.D2k.SpriteLoaders;
using OpenRA.Primitives;

namespace OpenRA.D2kPalette
{
	static class Program
	{
		const int BaseSlots = 128, RampFirst = 240, RampCount = 16, BankBase = 128;

		static int Fail(string msg)
		{
			Console.Error.WriteLine("d2kpalette: " + msg);
			return 1;
		}

		static int Main(string[] args)
		{
			if (args.Length < 2 || args.Length > 10)
			{
				Console.WriteLine("usage: D2kPalette CONTENTDIR OUT.bin [RRGGBB...]  (colours replace banks 0.. in order)");
				return 2;
			}

			var contentDir = args[0];
			var pal = new ImmutablePalette(File.OpenRead(Path.Combine(contentDir, "PALETTE.BIN")), [], []);
			var src = new int[256][];
			for (var i = 0; i < 256; i++)
			{
				var c = pal[i];
				src[i] = [(int)((c >> 16) & 0xFF), (int)((c >> 8) & 0xFF), (int)(c & 0xFF)];
			}

			var weight = new long[240];
			foreach (var f in new[] { "BLOXBASE.R8", "BLOXBAT.R8", "BLOXBGBS.R8", "BLOXICE.R8", "BLOXTREE.R8", "BLOXWAST.R8", "DATA.R8" })
				using (var s = File.OpenRead(Path.Combine(contentDir, f)))
				{
					if (!new R8Loader().TryParseSprite(s, f, out var frames, out _))
						return Fail(f + ": not an R8 file");
					foreach (var fr in frames)
						if (fr is R8Loader.Frame tf && tf.Type == SpriteFrameType.Indexed8)
							foreach (var p in tf.Data)
								if (p < 240)
									weight[p]++;
				}

			// Ward-style greedy agglomerative reduction: repeatedly merge the pair of colours with
			// the smallest weighted-SSE increase (deterministic: lowest total error, then lowest
			// indices). 240 colours -> <= 128 clusters keeps the worst outlier close to its slot.
			var clusters = new List<List<int>>();
			var mean = new (double R, double G, double B)[240]; // per-cluster weighted mean
			var wsum = new long[240];
			for (var i = 0; i < 240; i++)
			{
				clusters.Add([i]);
				mean[i] = (src[i][0], src[i][1], src[i][2]);
				wsum[i] = weight[i];
			}

			var clusterOf = new int[240];
			for (var i = 0; i < 240; i++)
				clusterOf[i] = i;
			var live = new bool[240];
			for (var i = 0; i < 240; i++)
				live[i] = true;
			var count = 240;
			while (count > BaseSlots)
			{
				var bi = -1;
				var bj = -1;
				var bestCost = double.MaxValue;
				for (var i = 0; i < 240; i++)
				{
					if (!live[i])
						continue;
					for (var j = i + 1; j < 240; j++)
					{
						if (!live[j])
							continue;
						var w = wsum[i] + wsum[j];
						var cost = wsum[i] * wsum[j] / (double)Math.Max(1, w) *
							((mean[i].R - mean[j].R) * (mean[i].R - mean[j].R) +
								(mean[i].G - mean[j].G) * (mean[i].G - mean[j].G) +
								(mean[i].B - mean[j].B) * (mean[i].B - mean[j].B));
						if (cost < bestCost || (cost == bestCost && bi >= 0 && (i < bi || (i == bi && j < bj))))
						{
							bestCost = cost;
							bi = i;
							bj = j;
						}
					}
				}

				// merge j into i
				var wt = wsum[bi] + wsum[bj];
				mean[bi] = (
					(mean[bi].R * wsum[bi] + mean[bj].R * wsum[bj]) / wt,
					(mean[bi].G * wsum[bi] + mean[bj].G * wsum[bj]) / wt,
					(mean[bi].B * wsum[bi] + mean[bj].B * wsum[bj]) / wt);
				wsum[bi] = wt;
				foreach (var idx in clusters[bj])
				{
					clusterOf[idx] = bi;
					clusters[bi].Add(idx);
				}

				clusters[bj].Clear();
				live[bj] = false;
				count--;
			}

			// pack live clusters into slots 0..N-1 in index order (deterministic)
			var liveList = new List<int>();
			for (var i = 0; i < 240; i++)
				if (live[i])
					liveList.Add(i);
			var slotIndex = new int[240];
			for (var s = 0; s < liveList.Count; s++)
				slotIndex[liveList[s]] = s;
			for (var i = 0; i < 240; i++)
				clusterOf[i] = slotIndex[clusterOf[i]];

			var slotOf = clusterOf;
			var palette = new byte[768];
			foreach (var head in liveList) // slot s holds the mean of the cluster whose HEAD is liveList[s]
			{
				var s = slotIndex[head];
				palette[3 * s] = (byte)Math.Round(mean[head].R);
				palette[3 * s + 1] = (byte)Math.Round(mean[head].G);
				palette[3 * s + 2] = (byte)Math.Round(mean[head].B);
			}

			for (var i = liveList.Count; i < BaseSlots; i++)
				for (var k = 0; k < 3; k++)
					palette[3 * i + k] = palette[3 * (liveList.Count - 1) + k];

			// player banks with the real remap
			var remapIndices = ImmutableArray.CreateRange(Enumerable.Range(RampFirst, RampCount));
			Color[] houseColors =
			[
				Color.FromArgb(255, 40, 80, 220),
				Color.FromArgb(255, 220, 40, 40),
				Color.FromArgb(255, 60, 200, 200),
				Color.FromArgb(255, 220, 200, 60),
				Color.FromArgb(255, 40, 180, 60),
				Color.FromArgb(255, 200, 60, 200),
				Color.FromArgb(255, 240, 140, 40),
				Color.FromArgb(255, 130, 130, 130),
			];
			for (var p = 2; p < args.Length; p++)
				if (!Color.TryParse(args[p], out houseColors[p - 2]))
				{
					Console.WriteLine($"d2kpalette: bad colour {args[p]}");
					return 2;
				}

			for (var p = 0; p < 8; p++)
			{
				var remap = new PlayerColorRemap(remapIndices, houseColors[p]);
				for (var i = 0; i < RampCount; i++)
				{
					var c = remap.GetRemappedColor(Color.FromArgb(255, src[RampFirst + i][0], src[RampFirst + i][1], src[RampFirst + i][2]), RampFirst + i);
					var o = 3 * (BankBase + p * RampCount + i);
					palette[o] = c.R;
					palette[o + 1] = c.G;
					palette[o + 2] = c.B;
				}
			}

			long errSum = 0, errW = 0, errMax = 0;
			for (var i = 0; i < 240; i++)
			{
				var s2 = slotOf[i];
				var d = 0;
				for (var k = 0; k < 3; k++)
					d += (src[i][k] - palette[3 * s2 + k]) * (src[i][k] - palette[3 * s2 + k]);
				var dist = (long)Math.Sqrt(d);
				errSum += dist * weight[i];
				errW += weight[i];
				if (weight[i] > 0 && dist > errMax)
					errMax = dist;
			}

			File.WriteAllBytes(args[1], palette);
			// source-index -> slot map (u8): 0..239 via the clusters; the ramp 240..255 stays itself
			var map = new byte[256];
			for (var i = 0; i < 240; i++)
				map[i] = (byte)slotOf[i];
			for (var i = 240; i < 256; i++)
				map[i] = (byte)i;
			File.WriteAllBytes(args[1] + ".map", map);
			Console.WriteLine(
				$"d2kpalette: {liveList.Count} base slots from 240 colours (Ward merge); error weighted mean {(double)errSum / Math.Max(1, errW):F2}, " +
				$"max {errMax} / 255 per channel; wrote {args[1]}");
			return 0;
		}
	}
}
