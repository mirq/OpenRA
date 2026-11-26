// ActFixture: C# side of the M4 Move-activity parity fixture.
//
// Real OpenRA arithmetic: WRot.FromYaw + WVec.Rotate (arc maths), WAngle.Lerp, WPos.Lerp,
// int2.Lerp, WVec.Length/HorizontalLength/Yaw, Util.TickFacing, CPos. The Move / MoveFirstHalf /
// MoveSecondHalf / Turn scheduling (Move.cs Tick, PopPath happy path, MovePart.Tick, IsTurn,
// ActivityUtils.RunActivity same-tick chaining) is TRANSCRIBED here because those classes are
// private/need a live Actor+Mobile. Native port: native/engine/moveact.*.
// Usage: dotnet run --project native/tests/act/csharp -- OUT.txt
using System;
using System.Collections.Generic;
using System.IO;
using OpenRA;
using OpenRA.Mods.Common;
using OpenRA.Primitives;

namespace OpenRA.ActFixture
{
	sealed class Part
	{
		public bool FirstHalf;
		public WPos From, To, ArcCenter;
		public WAngle FromFacing, ToFacing, ArcFromAngle, ArcToAngle;
		public bool EnableArc;
		public int ArcFromLength, ArcToLength, Distance, Progress;

		public Part(bool firstHalf, WPos from, WPos to, WAngle fromFacing, WAngle toFacing, int carry, bool shouldArc)
		{
			FirstHalf = firstHalf;
			From = from;
			To = to;
			FromFacing = fromFacing;
			ToFacing = toFacing;
			Progress = carry;
			Distance = (to - from).Length;
			if (shouldArc)
			{
				var u = new WVec(1024, 0, 0).Rotate(WRot.FromYaw(fromFacing));
				var v = new WVec(1024, 0, 0).Rotate(WRot.FromYaw(toFacing));
				if (v.X * u.Y != v.Y * u.X)
				{
					var w = from - to;
					var s = (v.Y * w.X - v.X * w.Y) * 1024 / (v.X * u.Y - v.Y * u.X);
					var x = from.X + s * u.X / 1024;
					var y = from.Y + s * u.Y / 1024;
					ArcCenter = new WPos(x, y, 0);
					ArcFromLength = (ArcCenter - from).HorizontalLength;
					ArcFromAngle = (ArcCenter - from).Yaw;
					ArcToLength = (ArcCenter - to).HorizontalLength;
					ArcToAngle = (ArcCenter - to).Yaw;
					EnableArc = true;
				}
			}
		}
	}

	sealed class Sim
	{
		readonly List<CPos> path = [];
		CPos destination, fromCell, toCell;
		bool destinationSet;
		public WPos Pos;
		public WAngle Facing;
		readonly WAngle turnSpeed;
		WAngle turnTarget;
		readonly bool turnsWhileMoving;
		readonly int speed;
		int carryover, lastCompleted, worldTick;
		int child; // 0 none, 1 turn, 2 part
		Part part;

		public CPos FromCell => fromCell;
		public CPos ToCell => toCell;

		static WPos Center(CPos c) => new(1024 * c.X + 512, 1024 * c.Y + 512, 0);
		static WPos Between(CPos a, CPos b) => WPos.Lerp(Center(a), Center(b), 1, 2);

		static WAngle FacingBetween(CPos cell, CPos towards, WAngle fallback)
		{
			var delta = Center(towards) - Center(cell);
			return delta.HorizontalLengthSquared == 0 ? fallback : delta.Yaw;
		}

		public Sim(CPos[] p, WAngle facing, WAngle turn, bool turns, int speed)
		{
			for (var i = p.Length - 1; i >= 1; i--)
				path.Add(p[i]);
			fromCell = toCell = p[0];
			Pos = Center(p[0]);
			Facing = facing;
			turnSpeed = turn;
			turnsWhileMoving = turns;
			this.speed = speed;
		}

		bool IsTurn(CPos nextCell)
		{
			if (turnsWhileMoving)
				return false;
			var nextFacing = FacingBetween(nextCell, toCell, Facing);
			var currentFacing = FacingBetween(toCell, fromCell, Facing);
			var delta = (nextFacing - currentFacing).Angle;
			return delta != 0 && (delta < 384 || delta > 640);
		}

		bool PartTick(Part p)
		{
			if (lastCompleted < worldTick)
				p.Progress += speed;

			if (p.Progress >= p.Distance)
			{
				Pos = p.To;
				Facing = turnsWhileMoving ? Util.TickFacing(Facing, p.ToFacing, turnSpeed) : p.ToFacing;
				lastCompleted = worldTick;
				return true;
			}

			if (p.EnableArc)
			{
				var angle = WAngle.Lerp(p.ArcFromAngle, p.ArcToAngle, p.Progress, p.Distance);
				var length = int2.Lerp(p.ArcFromLength, p.ArcToLength, p.Progress, p.Distance);
				var height = int2.Lerp(p.From.Z, p.To.Z, p.Progress, p.Distance);
				Pos = p.ArcCenter + new WVec(0, length, height).Rotate(WRot.FromYaw(angle));
			}
			else
				Pos = WPos.Lerp(p.From, p.To, p.Progress, p.Distance);

			Facing = turnsWhileMoving ? Util.TickFacing(Facing, p.ToFacing, turnSpeed)
				: WAngle.Lerp(p.FromFacing, p.ToFacing, p.Progress, p.Distance);
			return false;
		}

		bool RunChild()
		{
			if (child == 0)
				return true;

			if (child == 1)
			{
				if (turnTarget == Facing)
				{
					child = 0;
					return true;
				}

				Facing = Util.TickFacing(Facing, turnTarget, turnSpeed);
				return false;
			}

			while (true)
			{
				if (!PartTick(part))
					return false;

				var old = part;
				if (old.FirstHalf)
				{
					CPos? next = null;
					if (path.Count != 0)
					{
						next = path[^1];
						path.RemoveAt(path.Count - 1);
					}

					if (next != null)
					{
						if (IsTurn(next.Value))
						{
							part = new Part(true, Between(fromCell, toCell), Between(toCell, next.Value), Facing,
								FacingBetween(toCell, next.Value, Facing), old.Progress - old.Distance, true);
							fromCell = toCell;
							toCell = next.Value;
							continue;
						}

						path.Add(next.Value);
					}

					part = new Part(false, Between(fromCell, toCell), Center(toCell), Facing,
						turnsWhileMoving ? FacingBetween(fromCell, toCell, Facing) : Facing, old.Progress - old.Distance, false);
					fromCell = toCell;
					continue;
				}

				Pos = Center(toCell);
				fromCell = toCell;
				carryover = old.Progress - old.Distance;
				child = 0;
				return true;
			}
		}

		bool MoveTick()
		{
			if (destinationSet && destination == toCell)
				return true;

			if (path.Count == 0)
				return true;

			destination = path[0];
			destinationSet = true;
			var next = path[^1];
			path.RemoveAt(path.Count - 1);

			var firstFacing = FacingBetween(fromCell, next, Facing);
			if (!turnsWhileMoving && firstFacing != Facing)
			{
				path.Add(next);
				child = 1;
				turnTarget = firstFacing;
				return false;
			}

			toCell = next;
			part = new Part(true, Center(fromCell), Between(fromCell, toCell), Facing, firstFacing, carryover, false);
			carryover = 0;
			child = 2;
			return false;
		}

		public bool Tick()
		{
			worldTick++;
			if (!RunChild())
				return false;

			if (MoveTick())
				return true;

			if (child != 0)
				RunChild();
			return false;
		}
	}

	static class Program
	{
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static void Run(TextWriter w, string name, CPos[] path, int speed, int turn, int facing0, bool turns)
		{
			w.WriteLine($"act {name} legs={path.Length - 1} speed={speed} turn={turn} facing0={facing0} twm={(turns ? 1 : 0)}");
			var sim = new Sim(path, new WAngle(facing0), new WAngle(turn), turns, speed);
			for (var t = 0; t < 600; t++)
			{
				var done = sim.Tick();
				w.WriteLine($"t{t} pos={sim.Pos.X},{sim.Pos.Y},{sim.Pos.Z} facing={sim.Facing.Angle} cells={sim.FromCell.X},{sim.FromCell.Y}>{sim.ToCell.X},{sim.ToCell.Y} done={(done ? 1 : 0)}");
				if (done)
					break;
			}
		}

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "act-expected.txt") { NewLine = "\n" };

			// yaw-only rotation over the full angle range (the arc maths primitive).
			for (var a = 0; a < 1024; a += 7)
			{
				var r = new WVec(1024, 0, 0).Rotate(WRot.FromYaw(new WAngle(a)));
				var r2 = new WVec(-300, 777, 55).Rotate(WRot.FromYaw(new WAngle(a)));
				w.WriteLine($"rot {a} {r.X},{r.Y},{r.Z} {r2.X},{r2.Y},{r2.Z}");
			}

			CPos[] straight = [new(3, 3), new(4, 3), new(5, 3), new(6, 3)];
			CPos[] diag = [new(3, 3), new(4, 4), new(5, 5), new(6, 6)];
			CPos[] corner = [new(2, 2), new(3, 2), new(4, 2), new(4, 3), new(4, 4)];
			CPos[] zig = [new(2, 2), new(3, 2), new(4, 3), new(4, 4), new(3, 5), new(2, 5), new(1, 4)];
			CPos[] uturn = [new(5, 5), new(6, 5), new(5, 5), new(4, 5)];
			var pi = 0;
			foreach (var p in new[] { straight, diag, corner, zig, uturn })
			{
				foreach (var speed in new[] { 7, 56, 100, 142, 1500 })
					foreach (var turn in new[] { 20, 64, 512 })
						foreach (var twm in new[] { false, true })
							Run(w, $"p{pi}s{speed}t{turn}", p, speed, turn, 256, twm);
				pi++;
			}

			lcg = 90210;
			for (var sc = 0; sc < 40; sc++)
			{
				var n = 3 + (int)(NextRand() % 10);
				var path = new List<CPos> { new(20 + (int)(NextRand() % 20), 20 + (int)(NextRand() % 20)) };
				for (var k = 1; k < n; k++)
					path.Add(path[^1] + CVec.Directions[NextRand() % 8]);
				var speeds = new[] { 40, 56, 100, 142, 300 };
				Run(w, $"rnd{sc}", [.. path], speeds[NextRand() % 5], 8 + (int)(NextRand() % 100),
					(int)(NextRand() % 1024), NextRand() % 4 == 0);
			}

			return 0;
		}
	}
}
