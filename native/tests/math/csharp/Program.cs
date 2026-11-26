// MathFixture: C# side of the M4 integer-math parity fixture.
//
// Prints one line per call: "<op> <args> = <result>". The input enumeration is
// part of the contract: native/main.cpp (--mathtest) enumerates the same inputs
// in the same order. Expected values come from the pinned OpenRA.Game, never
// from the C++ code under test (PORTING-TESTS.md rule 1).
//
// Usage: dotnet run --project native/tests/math/csharp -- OUT.txt
//
// Copyright (c) The OpenRA Developers and Contributors; same GPLv3+ as OpenRA.
using System;
using System.IO;
using System.Collections.Generic;
using OpenRA;
using OpenRA.Primitives;

namespace OpenRA.MathFixture
{
	readonly struct PQItem
	{
		public readonly int Priority;
		public readonly int Payload;
		public PQItem(int priority, int payload) { Priority = priority; Payload = payload; }
	}

	// Priority-only comparison: equal priorities exercise the heap's own tie order.
	struct PQComparer : IComparer<PQItem>
	{
		public readonly int Compare(PQItem a, PQItem b) { return a.Priority.CompareTo(b.Priority); }
	}

	static class Program
	{
		// Same LCG as native/engine/mathfixture.cpp (31-bit, glibc constants).
		static uint lcg;

		static uint NextRand()
		{
			lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
			return lcg >> 8;
		}

		static readonly int[] Coords = { -3000, -1000, -167, -5, -1, 0, 1, 5, 167, 1000, 3000 };
		static readonly int[] BigCoords = { 1 << 30, -(1 << 30), 2000000000, -2000000000 };
		static readonly int[] LerpAngles = { 0, 100, 500, 900, 1023 };

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "math-expected.txt") { NewLine = "\n" };

			// Trig on in-range and wrapped angles (the ctor masks with & 1023).
			for (var a = -1030; a <= 2100; a++)
			{
				var wa = new WAngle(a);
				w.WriteLine($"sin {a} = {wa.Sin()}");
				w.WriteLine($"cos {a} = {wa.Cos()}");
				w.WriteLine($"tan {a} = {wa.Tan()}");
			}

			for (var d = -1024; d <= 1024; d++)
			{
				w.WriteLine($"arcsin {d} = {WAngle.ArcSin(d).Angle}");
				w.WriteLine($"arccos {d} = {WAngle.ArcCos(d).Angle}");
			}

			foreach (var y in Coords)
				foreach (var x in Coords)
					w.WriteLine($"arctan {y} {x} = {WAngle.ArcTan(y, x).Angle}");

			foreach (var y in BigCoords)
				foreach (var x in Coords)
				{
					w.WriteLine($"arctan {y} {x} = {WAngle.ArcTan(y, x).Angle}");
					w.WriteLine($"arctan {x} {y} = {WAngle.ArcTan(x, y).Angle}");
				}

			// A dense sweep around the unit circle.
			for (var a = 0; a < 1024; a++)
			{
				var wa = new WAngle(a);
				var y = wa.Sin() * 7;
				var x = wa.Cos() * 7;
				w.WriteLine($"arctan {y} {x} = {WAngle.ArcTan(y, x).Angle}");
			}

			foreach (var a in LerpAngles)
				foreach (var b in LerpAngles)
				{
					w.WriteLine($"lerp {a} {b} 1 3 = {WAngle.Lerp(new WAngle(a), new WAngle(b), 1, 3).Angle}");
					w.WriteLine($"lerp {a} {b} 2 3 = {WAngle.Lerp(new WAngle(a), new WAngle(b), 2, 3).Angle}");
					w.WriteLine($"lerp {a} {b} 7 10 = {WAngle.Lerp(new WAngle(a), new WAngle(b), 7, 10).Angle}");
				}

			for (var n = 0; n <= 2000; n++)
				w.WriteLine($"isqrt {n} = {Exts.ISqrt((ulong)n)}");

			for (var p = 11; p < 63; p++)
			{
				var v = 1UL << p;
				foreach (var n in new[] { v - 1, v, v + 1, v * 3 / 2 })
					w.WriteLine($"isqrt {n} = {Exts.ISqrt(n)}");
			}

			w.WriteLine($"isqrt {ulong.MaxValue} = {Exts.ISqrt(ulong.MaxValue)}");

			foreach (var x in Coords)
				foreach (var y in Coords)
					foreach (var z in new[] { -300, 0, 77 })
					{
						var v = new WVec(x, y, z);
						w.WriteLine($"wvec {x} {y} {z} len={v.Length} hlen={v.HorizontalLength} vlen={v.VerticalLength} yaw={v.Yaw.Angle}");
					}

			var wa0 = new WVec(0, 0, 0);
			var wb0 = new WVec(1024, -2048, 512);
			foreach (var (mul, div) in new[] { (0, 4), (1, 4), (1, 3), (2, 3), (3, 4), (4, 4), (7, 10) })
			{
				var r = WVec.Lerp(wa0, wb0, mul, div);
				w.WriteLine($"wveclerp {mul} {div} = {r.X} {r.Y} {r.Z}");
			}

			// ---- M4 slice 2: WDist, WPos, CVec, CPos, cell<->world ----
			foreach (var c in new[] { -5, 0, 1, 7, 100, 2000000 })
			{
				var d = WDist.FromCells(c);
				w.WriteLine($"wdist {c} len={d.Length} sq={d.LengthSquared}");
			}

			int[] PosVals = { -100000, -1025, -1, 0, 1, 511, 1024, 123456 };
			foreach (var x in PosVals)
				foreach (var y in PosVals)
				{
					var p = new WPos(x, y, x - y);
					var v = new WVec(y, -x, 300);
					var s = p + v;
					var t = p - v;
					var df = p - new WPos(y, x, 5);
					w.WriteLine($"wpos {x} {y} add={s.X},{s.Y},{s.Z} sub={t.X},{t.Y},{t.Z} diff={df.X},{df.Y},{df.Z}");
				}

			var pa = new WPos(1000, -2000, 3000);
			var pb = new WPos(2147483000, 5000, -7);
			var pc = new WPos(-5, 6000000, 123);
			foreach (var (mul, div) in new[] { (0L, 5L), (1L, 3L), (2L, 3L), (999999L, 1000000L), (7L, 10L), (1000000000L, 3L) })
			{
				foreach (var (n1, p1, p2) in new[] { ("ab", pa, pb), ("ac", pa, pc), ("ca", pc, pa) })
				{
					var r = WPos.Lerp(p1, p2, mul, div);
					w.WriteLine($"wposlerp {n1} {mul} {div} = {r.X},{r.Y},{r.Z}");
				}
			}

			int[] CellVals = { -2048, -100, -1, 0, 1, 5, 100, 2047, 4101 };
			foreach (var x in CellVals)
				foreach (var y in CellVals)
					foreach (var l in new[] { 0, 1, 255 })
					{
						var c = new CPos(x, y, (byte)l);
						var shifted = c + new CVec(3, -7);
						var back = c - new CVec(3, -7);
						var dv = shifted - c;
						w.WriteLine($"cpos {x} {y} {l} bits={c.Bits} x={c.X} y={c.Y} layer={c.Layer} add={shifted.X},{shifted.Y} sub={back.X},{back.Y} diff={dv.X},{dv.Y}");
					}

			foreach (var d in CVec.Directions)
				w.WriteLine($"cvecdir {d.X},{d.Y}");

			int[] CV = { -50, -3, -1, 0, 1, 4, 60 };
			foreach (var x in CV)
				foreach (var y in CV)
				{
					var a = new CVec(x, y);
					var b = new CVec(y, x - 1);
					w.WriteLine($"cvec {x} {y} lensq={a.LengthSquared} len={a.Length} dot={CVec.Dot(a, b)} sign={a.Sign().X},{a.Sign().Y} abs={a.Abs().X},{a.Abs().Y}");
				}

			var map = new[] { new CPos(0, 0), new CPos(3, 5), new CPos(-1, 4), new CPos(100, 100), new CPos(2047, -2048) };
			foreach (var c in map)
			{
				// Rectangular grid (D2k): Map.CenterOfCell / CellContaining formulas.
				var wp = new WPos(1024 * c.X + 512, 1024 * c.Y + 512, 0);
				var cc = new CPos(wp.X / 1024, wp.Y / 1024);
				w.WriteLine($"cell {c.X},{c.Y} center={wp.X},{wp.Y},{wp.Z} back={cc.X},{cc.Y}");
			}

			foreach (var (px, py) in new[] { (0, 0), (1023, 1023), (1024, 1024), (-1, -1), (-1025, 2047), (123456, 654321) })
			{
				var cc = new CPos(px / 1024, py / 1024);
				w.WriteLine($"cellcontaining {px} {py} = {cc.X},{cc.Y}");
			}

			// ---- M4 slice 3: PriorityQueue tie ordering ----
			foreach (var (seed, range) in new[] { (1u, 3), (7u, 50), (99u, 100000), (12345u, 1) })
			{
				lcg = seed;
				var q = new OpenRA.Primitives.PriorityQueue<PQItem, PQComparer>(default);
				var payload = 0;
				for (var i = 0; i < 4000; i++)
				{
					if (q.Empty || NextRand() % 10 < 6)
					{
						var pri = (int)(NextRand() % (uint)range);
						q.Add(new PQItem(pri, payload));
						w.WriteLine($"pq {seed} add {pri} {payload}");
						payload++;
					}
					else
					{
						var peek = q.Peek();
						var top = q.Pop();
						w.WriteLine($"pq {seed} pop {top.Priority} {top.Payload} peek={peek.Payload}");
					}
				}

				while (!q.Empty)
				{
					var top = q.Pop();
					w.WriteLine($"pq {seed} drain {top.Priority} {top.Payload}");
				}
			}

			return 0;
		}
	}
}
