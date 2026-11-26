// MtTrace: C# side of the M1 RNG determinism fixture.
//
// Generates the expected trace from the PINNED implementation
// (OpenRA.Game/Support/MersenneTwister.cs) per PORTING-TESTS.md rule 1:
// expected values come from the C# reference, never from the C++ code under
// test. The call sequence must stay identical to native/engine/sim.cpp
// (RunSimTicks) -- changing one changes both, with a trace version bump.
//
// Usage: dotnet run --project native/tests/traces/csharp -- <ticks> <seed> <out.bin>
// Output format: see native/engine/trace.h (big-endian, ORT1).
//
// Copyright (c) The OpenRA Developers and Contributors (harness for the
// WarpOS port; same GPLv3+ as OpenRA).
using System;
using System.IO;
using OpenRA.Support;

namespace OpenRA.MtTrace
{
	static class Program
	{
		const uint Version = 1;

		const uint OpNextUint = 1;
		const uint OpNext = 2;
		const uint OpNextRange = 3;
		const uint OpNextUlong = 4;
		const uint OpNextFloat = 5;

		static void Be32(Stream s, uint v)
		{
			s.WriteByte((byte)(v >> 24));
			s.WriteByte((byte)(v >> 16));
			s.WriteByte((byte)(v >> 8));
			s.WriteByte((byte)v);
		}

		static uint FloatBits(float f) => BitConverter.ToUInt32(BitConverter.GetBytes(f), 0);

		static void Record(Stream s, uint tick, uint callIndex, uint op,
			uint a = 0, uint b = 0, uint c = 0, uint d = 0)
		{
			Be32(s, tick);
			Be32(s, callIndex);
			Be32(s, op);
			Be32(s, a);
			Be32(s, b);
			Be32(s, c);
			Be32(s, d);
		}

		static int Main(string[] args)
		{
			var ticks = args.Length > 0 ? int.Parse(args[0]) : 1000;
			var seed = args.Length > 1 ? int.Parse(args[1]) : 42;
			var path = args.Length > 2 ? args[2] : "trace_expected.bin";

			uint callIndex = 0;
			using (var s = new FileStream(path, FileMode.Create, FileAccess.Write))
			{
				s.WriteByte((byte)'O'); s.WriteByte((byte)'R'); s.WriteByte((byte)'T'); s.WriteByte((byte)'1');
				Be32(s, Version);
				Be32(s, (uint)seed);
				Be32(s, 0); // tickCount, patched below
				Be32(s, 0); // eventCount, patched below

				var rng = new MersenneTwister(seed);

				for (var t = 0; t < ticks; t++)
				{
					var tick = (uint)t;

					// 1) NextUint
					{
						var v = rng.NextUint();
						Record(s, tick, callIndex++, OpNextUint, v, (uint)rng.TotalCount);
					}
					// 2) signed path, even ticks
					if (t % 2 == 0)
					{
						var v = rng.Next();
						Record(s, tick, callIndex++, OpNext, (uint)v, (uint)rng.TotalCount);
					}
					// 3) Next(0, 100)
					{
						var v = rng.Next(0, 100);
						Record(s, tick, callIndex++, OpNextRange, 0, 100, (uint)v, (uint)rng.TotalCount);
					}
					// 4) 64-bit path, ticks divisible by 3
					if (t % 3 == 0)
					{
						var v = rng.NextUlong();
						Record(s, tick, callIndex++, OpNextUlong, (uint)(v >> 32), (uint)v, (uint)rng.TotalCount);
					}
					// 5) negative range
					{
						var v = rng.Next(-50, 50);
						Record(s, tick, callIndex++, OpNextRange, unchecked((uint)-50), 50, (uint)v, (uint)rng.TotalCount);
					}
					// 6) float path, ticks divisible by 4
					if (t % 4 == 0)
					{
						var v = rng.NextFloat();
						Record(s, tick, callIndex++, OpNextFloat, FloatBits(v), (uint)rng.TotalCount);
					}
					// 7) Next(high) sugar
					{
						var v = rng.Next(17);
						Record(s, tick, callIndex++, OpNextRange, 0, 17, (uint)v, (uint)rng.TotalCount);
					}
				}

				s.Seek(12, SeekOrigin.Begin);
				Be32(s, (uint)ticks);
				Be32(s, callIndex);
			}

			Console.WriteLine($"{path}: {ticks} ticks, {callIndex} RNG calls, seed {seed}");
			return 0;
		}
	}
}
