// HpfFixture -- path finder parity reference: the REAL PathFinder.FindPathToTargetCell (adjacent
// shortcut, HierarchicalPathFinder local + guided bidirectional search, PathSearch) on the real
// atreides-01a world at tick 0 (HeadlessWorld, no Lua), as Move's EvalPath calls it.
//
//   OpenRA.HpfFixture SUPPORTDIR MAPDIR OUT.txt   (from the repository root)
//
// Queries, per mobile actor (ActorID order), source = Mobile.ToCell, deduplicated in this order:
//   1. a lattice over the map bounds plus a one-cell ring outside them ((7x + 3y + i) % 13 == 0,
//      i = mobile index): open ground, equal-cost ties, unreachable cliffs and off-map cells;
//   2. every occupied cell of every other actor and its 8 neighbours (next to the construction
//      yard, onto / around other units);
//   3. the source itself and its 8 neighbours (the adjacent-cell shortcut);
//   4. 9,18 (the world parity order "Actor4 Move 9 18").
// Each target with BlockedByActor.Immovable, then BlockedByActor.All (Move.OnFirstRun's first
// check). One line per query, the path as returned (target first):
//   <actor id> <sx>,<sy> <tx>,<ty> <I|A> <count>: x,y x,y ...
// The native --hpftest reads the query part of each line and must write the same file.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using OpenRA.Traits;
using OpenRA.WorldHarness;

namespace OpenRA.HpfFixture
{
	static class Program
	{
		static int Main(string[] args)
		{
			if (args.Length != 3)
			{
				Console.Error.WriteLine("usage: OpenRA.HpfFixture SUPPORTDIR MAPDIR OUT.txt");
				return 2;
			}

			Log.AddChannel("debug", null);
			Log.AddChannel("perf", null);
			Log.AddChannel("lua", null);
			Log.AddChannel("sync", null);
			try
			{
				return Run(args[0], args[1], args[2]);
			}
			finally
			{
				Log.Dispose();
			}
		}

		static readonly CVec[] Around =
		[
			new(-1, -1), new(-1, 0), new(-1, 1), new(0, -1), new(0, 1), new(1, -1), new(1, 0), new(1, 1)
		];

		static int Run(string supportDir, string mapDir, string outPath)
		{
			var modData = HeadlessWorld.LoadModData(supportDir);
			var world = HeadlessWorld.Create(modData, mapDir, noLua: true, out _);
			var bounds = world.Map.Bounds;

			var pathFinder = world.WorldActor.TraitsImplementing<IWorldLoaded>().First(t => t.GetType().Name == "PathFinder");
			var find = pathFinder.GetType().GetMethod("FindPathToTargetCell");
			var checkType = find.GetParameters()[3].ParameterType;
			var checks = new[] { ('I', Enum.ToObject(checkType, 1)), ('A', Enum.ToObject(checkType, 3)) };

			var occupants = world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null).OrderBy(a => a.ActorID).ToList();
			var mobiles = occupants.Where(a => a.OccupiesSpace.GetType().Name == "Mobile").ToList();

			using var output = new StreamWriter(outPath);
			output.NewLine = "\n";
			var queries = 0;
			for (var i = 0; i < mobiles.Count; i++)
			{
				var self = mobiles[i];
				var source = (CPos)((dynamic)self.OccupiesSpace).ToCell;
				var targets = new List<CPos>();
				var seen = new HashSet<CPos>();
				void Add(CPos c)
				{
					if (seen.Add(c))
						targets.Add(c);
				}

				for (var y = bounds.Top - 1; y <= bounds.Bottom; y++)
					for (var x = bounds.Left - 1; x <= bounds.Right; x++)
						if ((x * 7 + y * 3 + i) % 13 == 0)
							Add(new CPos(x, y));

				foreach (var other in occupants.Where(o => o != self))
				{
					foreach (var (cell, _) in other.OccupiesSpace.OccupiedCells())
					{
						Add(cell);
						foreach (var d in Around)
							Add(cell + d);
					}
				}

				Add(source);
				foreach (var d in Around)
					Add(source + d);
				Add(new CPos(9, 18));

				foreach (var target in targets)
				{
					foreach (var (name, check) in checks)
					{
						string result;
						try
						{
							var path = (List<CPos>)find.Invoke(pathFinder, [self, new List<CPos> { source }, target, check, null, null, true]);
							result = $"{path.Count}:" + string.Concat(path.Select(c => $" {c.X},{c.Y}"));
						}
						catch (TargetInvocationException e)
						{
							result = "exception: " + e.InnerException.Message.Split('\n')[0];
						}

						output.WriteLine($"{self.ActorID} {source.X},{source.Y} {target.X},{target.Y} {name} {result}");
						queries++;
					}
				}
			}

			Console.WriteLine($"hpffixture: {queries} queries, {mobiles.Count} mobile actors, {world.Map.Title}");
			return 0;
		}
	}
}
