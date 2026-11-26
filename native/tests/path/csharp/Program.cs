// PathFixture: C# side of the M4 A* parity fixture.
//
// Drives the REAL OpenRA.Mods.Common.Pathfinder.PathSearch (via the public
// ToTargetCellOverGraph) on a synthetic 8-connected grid, and logs every edge the search
// considers (IRecorder) plus the final path. The native port (native/engine/pathsearch.*)
// must reproduce this text exactly. Expected values come from the pinned C# code, never
// from the C++ under test (PORTING-TESTS.md rule 1).
//
// The only world-dependent input is the locomotor's TerrainSpeeds (for the heuristic's
// cheapest cell cost); that is injected by reflection onto an uninitialised Locomotor.
//
// Usage: dotnet run --project native/tests/path/csharp -- OUT.txt
//
// Copyright (c) The OpenRA Developers and Contributors; same GPLv3+ as OpenRA.
using System;
using System.Collections.Frozen;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Text;
using OpenRA;
using OpenRA.Mods.Common.Pathfinder;
using OpenRA.Mods.Common.Traits;

namespace OpenRA.PathFixture
{
	sealed class TraceRecorder : PathSearch.IRecorder
	{
		readonly TextWriter w;
		public TraceRecorder(TextWriter w) { this.w = w; }

		public void Add(CPos source, CPos destination, int costSoFar, int estimatedRemainingCost)
		{
			w.WriteLine($"edge {source.X},{source.Y} {destination.X},{destination.Y} cost={costSoFar} est={estimatedRemainingCost}");
		}
	}

	static class Program
	{
		const short StraightCost = 100;

		// Same LCG as native/engine/pathfixture.cpp (31-bit, glibc constants).
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static Locomotor MakeLocomotor()
		{
			var info = (LocomotorInfo)RuntimeHelpers.GetUninitializedObject(typeof(LocomotorInfo));
			var speeds = new Dictionary<string, LocomotorInfo.TerrainInfo>
			{
				["Clear"] = new LocomotorInfo.TerrainInfo(100, StraightCost),
				["Road"] = new LocomotorInfo.TerrainInfo(120, 120),
			};
			typeof(LocomotorInfo).GetField("TerrainSpeeds", BindingFlags.Public | BindingFlags.Instance)
				.SetValue(info, speeds.ToFrozenDictionary());

			var loco = (Locomotor)RuntimeHelpers.GetUninitializedObject(typeof(Locomotor));
			typeof(Locomotor).GetField("Info", BindingFlags.Public | BindingFlags.Instance).SetValue(loco, info);
			return loco;
		}

		static void RunScenario(TextWriter w, Locomotor loco, string name, int gw, int gh, bool[] blocked, int fx, int fy, int tx, int ty)
		{
			w.WriteLine($"scenario {name} grid={gw}x{gh} from={fx},{fy} to={tx},{ty}");
			var diag = Exts.MultiplyBySqrtTwo(StraightCost);

			List<GraphConnection> Edges(CPos p)
			{
				var list = new List<GraphConnection>();
				foreach (var d in CVec.Directions)
				{
					var n = p + d;
					if (n.X < 0 || n.Y < 0 || n.X >= gw || n.Y >= gh || blocked[n.Y * gw + n.X])
						continue;
					var cost = (d.X != 0 && d.Y != 0) ? diag : StraightCost;
					list.Add(new GraphConnection(n, cost));
				}

				return list;
			}

			using var search = PathSearch.ToTargetCellOverGraph(Edges, loco, new CPos(fx, fy), new CPos(tx, ty), 0, new TraceRecorder(w));
			var path = search.FindPath();
			if (path.Count == 0)
				w.WriteLine("path none");
			else
			{
				var sb = new StringBuilder($"path {path.Count}");
				foreach (var c in path)
					sb.Append($" {c.X},{c.Y}");
				w.WriteLine(sb.ToString());
			}
		}

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "path-expected.txt") { NewLine = "\n" };
			var loco = MakeLocomotor();

			// 1. Open ground.
			RunScenario(w, loco, "open", 12, 12, new bool[144], 0, 0, 11, 11);

			// 2. Ordering probe: a rock with two equally good routes around it.
			var rock = new bool[81];
			rock[4 * 9 + 4] = true;
			RunScenario(w, loco, "rock", 9, 9, rock, 0, 4, 8, 4);

			// 3. Unreachable: a complete wall.
			var wall = new bool[36];
			for (var y = 0; y < 6; y++)
				wall[y * 6 + 3] = true;
			RunScenario(w, loco, "wall", 6, 6, wall, 0, 0, 5, 5);

			// 4. Seeded random mazes.
			lcg = 4242;
			for (var sc = 0; sc < 40; sc++)
			{
				var gw = 8 + (int)(NextRand() % 17);
				var gh = 8 + (int)(NextRand() % 17);
				var blocked = new bool[gw * gh];
				for (var i = 0; i < blocked.Length; i++)
					blocked[i] = NextRand() % 100 < 28;

				int fx, fy, tx, ty;
				do
				{
					fx = (int)(NextRand() % (uint)gw);
					fy = (int)(NextRand() % (uint)gh);
				}
				while (blocked[fy * gw + fx]);

				do
				{
					tx = (int)(NextRand() % (uint)gw);
					ty = (int)(NextRand() % (uint)gh);
				}
				while (blocked[ty * gw + tx]);

				RunScenario(w, loco, $"maze{sc}", gw, gh, blocked, fx, fy, tx, ty);
			}

			return 0;
		}
	}
}
