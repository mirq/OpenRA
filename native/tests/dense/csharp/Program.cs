// DensePathFixture: C# side of the M4 dense-graph (GridPathGraph) parity fixture.
//
// Drives the REAL PathSearch.ToTargetCell with a grid, i.e. the internal GridPathGraph /
// DensePathGraph (directed neighbour pruning, lane bias, diagonal cost, per-cell costs from
// Locomotor.MovementCostToEnterCell). World, Map and Locomotor are uninitialised objects
// with only the fields those paths read injected by reflection (no actors: BlockedByActor.None).
// The native port (native/engine/densegraph.*) must reproduce this text exactly.
// Usage: dotnet run --project native/tests/dense/csharp -- OUT.txt
using System;
using System.Collections.Frozen;
using System.Collections.Generic;
using OpenRA.Primitives;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Text;
using OpenRA;
using OpenRA.Mods.Common.Pathfinder;
using OpenRA.Mods.Common.Traits;

namespace OpenRA.DensePathFixture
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
		const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static void Set(object o, string name, object v)
		{
			var t = o.GetType();
			FieldInfo f = null;
			while (t != null && f == null)
			{
				f = t.GetField(name, Any);
				t = t.BaseType;
			}

			f.SetValue(o, v);
		}

		static T Blank<T>() => (T)RuntimeHelpers.GetUninitializedObject(typeof(T));

		static (World, Locomotor) Make(int w, int h, short[] costs)
		{
			var info = Blank<LocomotorInfo>();
			Set(info, "TerrainSpeeds", new Dictionary<string, LocomotorInfo.TerrainInfo>
			{
				["Clear"] = new LocomotorInfo.TerrainInfo(100, 100),
				["Road"] = new LocomotorInfo.TerrainInfo(120, 80),
			}.ToFrozenDictionary());

			var map = Blank<Map>();
			map.Bounds = new Rectangle(0, 0, w, h);
			Set(map, "Grid", Blank<MapGrid>());

			var actorMap = Blank<ActorMap>();
			actorMap.CustomMovementLayers = [null];
			var world = Blank<World>();
			Set(world, "Map", map);
			Set(world, "ActorMap", actorMap);

			var layer = new CellLayer<short>(MapGridType.Rectangular, new Size(w, h));
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
					layer[new CPos(x, y)] = costs[y * w + x];

			var loco = Blank<Locomotor>();
			Set(loco, "Info", info);
			Set(loco, "world", world);
			Set(loco, "cellsCost", new[] { layer });
			return (world, loco);
		}

		static void Run(TextWriter w, string name, int gw, int gh, short[] costs, int fx, int fy, int tx, int ty, bool lane)
		{
			w.WriteLine($"scenario {name} grid={gw}x{gh} from={fx},{fy} to={tx},{ty} lane={(lane ? 1 : 0)}");
			var (world, loco) = Make(gw, gh, costs);
			var grid = new Grid(new CPos(0, 0), new CPos(gw, gh), true);
			var target = new CPos(tx, ty);
			using var search = PathSearch.ToTargetCell(world, loco, null, [new CPos(fx, fy)], target,
				BlockedByActor.None, 100, null, null, lane, false, null, grid, new TraceRecorder(w));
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
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "dense-expected.txt") { NewLine = "\n" };
			var open = new short[144];
			Array.Fill(open, (short)100);
			Run(w, "open", 12, 12, open, 0, 0, 11, 11, true);
			Run(w, "open-nolane", 12, 12, open, 0, 0, 11, 11, false);

			lcg = 777;
			short[] palette = [100, 100, 100, 80, 120, short.MaxValue, short.MaxValue];
			for (var sc = 0; sc < 40; sc++)
			{
				var gw = 8 + (int)(NextRand() % 17);
				var gh = 8 + (int)(NextRand() % 17);
				var costs = new short[gw * gh];
				for (var i = 0; i < costs.Length; i++)
					costs[i] = palette[NextRand() % (uint)palette.Length];

				int fx, fy, tx, ty;
				do
				{
					fx = (int)(NextRand() % (uint)gw);
					fy = (int)(NextRand() % (uint)gh);
				}
				while (costs[fy * gw + fx] == short.MaxValue);

				do
				{
					tx = (int)(NextRand() % (uint)gw);
					ty = (int)(NextRand() % (uint)gh);
				}
				while (costs[ty * gw + tx] == short.MaxValue);

				Run(w, $"map{sc}", gw, gh, costs, fx, fy, tx, ty, sc % 4 != 3);
			}

			return 0;
		}
	}
}
