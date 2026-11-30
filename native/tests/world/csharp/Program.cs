// WorldHarness -- the real OpenRA world, headless, as the parity reference for the native sim.
//
//   OpenRA.WorldHarness SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]   (from the repository root)
//
// nolua removes the map's LuaScript, so the simulation runs without the mission script (the
// native engine has no Lua until plan P7).
//
// Builds the world the way OpenRA's shellmap does (OrderManager over an EchoConnection, the
// client in the map's first playable slot), runs every IWorldLoaded hook that does not need a
// renderer, then per logic frame: TickImmediate, TryTick, World.Tick (Game.LogicTick order).
// ORDERS: one per line, "<tick> <map actor name> Move <cell x> <cell y>", issued before that tick.
// The trace has one line per tick: "T <tick> <World.SyncHash>", then per actor (ActorID order)
// "A <id> <type> <owner> <x> <y> <z> <facing> <activity chain>".
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using OpenRA.Graphics;
using OpenRA.Network;
using OpenRA.Primitives;
using OpenRA.Traits;

namespace OpenRA.WorldHarness
{
	static class Program
	{
		static int Main(string[] args)
		{
			if (args.Length != 5 && !(args.Length == 6 && args[5] == "nolua"))
			{
				Console.Error.WriteLine("usage: OpenRA.WorldHarness SUPPORTDIR MAPDIR ORDERS TICKS OUT.trace [nolua]");
				return 2;
			}

			Log.AddChannel("debug", null);
			Log.AddChannel("perf", null);
			Log.AddChannel("lua", null);
			Log.AddChannel("sync", null);
			try
			{
				return Run(args[0], args[1], args[2], int.Parse(args[3]), args[4], args.Length == 6);
			}
			finally
			{
				Log.Dispose();
			}
		}

		static int Run(string supportDir, string mapDir, string ordersPath, int ticks, string outPath, bool noLua)
		{
			var modData = HeadlessWorld.LoadModData(supportDir);
			var world = HeadlessWorld.Create(modData, mapDir, noLua, out var om);
			var map = world.Map;

			var mapActors = HeadlessWorld.MapActors(world);
			var orders = File.ReadAllLines(ordersPath)
				.Select(l => l.Trim()).Where(l => l.Length > 0 && !l.StartsWith('#'))
				.Select(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries)).ToList();

			using var trace = new StreamWriter(outPath);
			var issuedFor = -1;
			for (var tick = 0; tick < ticks;)
			{
				// Once per tick: TryTick may refuse a few times while the order frame is not ready.
				foreach (var o in orders.Where(o => issuedFor != tick && int.Parse(o[0]) == tick))
				{
					var subject = mapActors[o[1]];
					var target = Target.FromCell(world, new CPos(int.Parse(o[3]), int.Parse(o[4])));
					world.IssueOrder(new Order(o[2], subject, target, false));
				}

				issuedFor = tick;
				om.TickImmediate();
				if (!om.TryTick())
					continue;
				world.Tick();
				Write(trace, world, tick++);
			}

			Console.WriteLine($"worldharness: {ticks} ticks of {map.Title}, {world.Actors.Count()} actors, last sync {world.SyncHash()}");
			return 0;
		}

		static void Write(StreamWriter t, World world, int tick)
		{
			t.WriteLine($"T {tick} {world.SyncHash()}");
			foreach (var a in world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null).OrderBy(a => a.ActorID))
			{
				var p = a.CenterPosition;
				var facing = a.TraitOrDefault<IFacing>()?.Facing.Angle ?? -1;
				var chain = new List<string>();
				for (var act = a.CurrentActivity; act != null; act = act.NextActivity)
					chain.Add(act.GetType().Name);
				t.WriteLine($"A {a.ActorID} {a.Info.Name} {a.Owner.InternalName} {p.X} {p.Y} {p.Z} {facing} {string.Join('>', chain)}");
			}
		}
	}
}
