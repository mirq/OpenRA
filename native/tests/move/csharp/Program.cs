// MoveFixture: C# side of the M4 movement parity fixture.
//
// Uses the REAL OpenRA primitives (Util.TickFacing, WPos.Lerp, WAngle.Lerp-free path, WVec.Length,
// WVec.Yaw, CPos) and mirrors the orchestration of Move.MovePart.Tick for straight cell-centre
// legs (TurnsWhileMoving, no arcs, flat terrain): the MovePart class itself is private and needs a
// live Actor/Mobile, so the ~15 lines of orchestration are transcribed here and the arithmetic they
// call is the genuine C#. Native port: native/engine/movestep.*.
// Usage: dotnet run --project native/tests/move/csharp -- OUT.txt
using System;
using System.Collections.Generic;
using System.IO;
using OpenRA;
using OpenRA.Mods.Common;

namespace OpenRA.MoveFixture
{
	static class Program
	{
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static WPos Center(CPos c) => new(1024 * c.X + 512, 1024 * c.Y + 512, 0);

		static WAngle FacingBetween(CPos cell, CPos towards, WAngle fallback)
		{
			var delta = Center(towards) - Center(cell);
			return delta.HorizontalLengthSquared == 0 ? fallback : delta.Yaw;
		}

		static void Run(TextWriter w, string name, CPos[] path, int speed, int turn, int startFacing)
		{
			w.WriteLine($"move {name} legs={path.Length - 1} speed={speed} turn={turn} facing0={startFacing}");
			var turnSpeed = new WAngle(turn);
			var facing = new WAngle(startFacing);
			var pos = Center(path[0]);
			var leg = 1;
			WPos from, to;
			WAngle toFacing;
			int distance;
			var progress = 0;

			void Begin()
			{
				from = Center(path[leg - 1]);
				to = Center(path[leg]);
				toFacing = FacingBetween(path[leg - 1], path[leg], facing);
				distance = (to - from).Length;
			}

			from = default; to = default; toFacing = default; distance = 0;
			Begin();
			for (var t = 0; t < 400; t++)
			{
				var moved = false;
				var done = false;
				while (true)
				{
					if (!moved)
						progress += speed;

					if (progress >= distance)
					{
						pos = to;
						facing = Util.TickFacing(facing, toFacing, turnSpeed);
						moved = true;
						progress -= distance;
						if (leg + 1 >= path.Length)
						{
							done = true;
							break;
						}

						leg++;
						Begin();
						continue;
					}

					pos = WPos.Lerp(from, to, progress, distance);
					facing = Util.TickFacing(facing, toFacing, turnSpeed);
					break;
				}

				w.WriteLine($"t{t} pos={pos.X},{pos.Y},{pos.Z} facing={facing.Angle} leg={leg} done={(done ? 1 : 0)}");
				if (done)
					break;
			}
		}

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "move-expected.txt") { NewLine = "\n" };

			// TickFacing / GetTurnDirection over all angle pairs (step sizes incl. edge values).
			foreach (var step in new[] { 1, 20, 40, 256, 512, 1023 })
				for (var f = 0; f < 1024; f += 37)
					for (var d = 0; d < 1024; d += 53)
					{
						var r = Util.TickFacing(new WAngle(f), new WAngle(d), new WAngle(step));
						w.WriteLine($"tick {f} {d} {step} = {r.Angle} dir={Util.GetTurnDirection(new WAngle(f), new WAngle(d))}");
					}

			CPos[] straight = [new(3, 3), new(4, 3), new(5, 3), new(6, 3)];
			CPos[] diag = [new(3, 3), new(4, 4), new(5, 5), new(6, 6)];
			CPos[] zig = [new(2, 2), new(3, 2), new(4, 3), new(4, 4), new(3, 5), new(2, 5), new(1, 4)];
			var i = 0;
			foreach (var p in new[] { straight, diag, zig })
				foreach (var speed in new[] { 3, 56, 100, 142, 1500, 4000 })
					foreach (var turn in new[] { 20, 64, 512 })
						Run(w, $"p{i++ / 18}s{speed}t{turn}", p, speed, turn, 256);

			lcg = 31337;
			for (var sc = 0; sc < 30; sc++)
			{
				var n = 3 + (int)(NextRand() % 12);
				var path = new List<CPos> { new(20 + (int)(NextRand() % 20), 20 + (int)(NextRand() % 20)) };
				for (var k = 1; k < n; k++)
				{
					var d = CVec.Directions[NextRand() % 8];
					path.Add(path[^1] + d);
				}

				var speeds = new[] { 40, 56, 100, 142, 300 };
				Run(w, $"rnd{sc}", [.. path], speeds[NextRand() % 5], 8 + (int)(NextRand() % 100), (int)(NextRand() % 1024));
			}

			return 0;
		}
	}
}
