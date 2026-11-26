// OccFixture: C# side of the M4 actor-occupancy parity fixture.
//
// Drives the REAL Locomotor.UpdateCellBlocking (private, via reflection) and
// Locomotor.MovementCostToEnterCell -> CanMoveFreelyInto -> IsBlockedBy (slow path included) over
// fake actors: uninitialised Actor/Player/Mobile objects with only the fields these paths read
// injected, ICrushable/IOccupySpace test doubles and a DispatchProxy IActorMap that serves
// GetActorsAt. Native port: native/engine/actormap.*.
// Usage: dotnet run --project native/tests/occ/csharp -- OUT.txt
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Text;
using OpenRA;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Traits;
using OpenRA.Primitives;
using OpenRA.Traits;

namespace OpenRA.OccFixture
{
	class MapProxy : DispatchProxy
	{
		public static List<Actor> Actors = [];

		protected override object Invoke(MethodInfo m, object[] a)
		{
			if (m.Name == "GetActorsAt" && a.Length == 1)
				return new List<Actor>(Actors);
			throw new NotSupportedException(m.Name);
		}
	}

	class OccupyProxy : DispatchProxy
	{
		protected override object Invoke(MethodInfo m, object[] a) => throw new NotSupportedException(m.Name);
	}

	sealed class Crush : ICrushable
	{
		public LongBitSet<PlayerBitMask> Mask;
		public bool Result;
		public bool CrushableBy(Actor self, Actor crusher, BitSet<CrushClass> crushClasses) => Result;
		public LongBitSet<PlayerBitMask> CrushableBy(Actor self, BitSet<CrushClass> crushClasses) => Mask;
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

		static readonly LongBitSet<PlayerBitMask> P0 = new("P0");
		static readonly LongBitSet<PlayerBitMask> P1 = new("P1");
		static readonly LongBitSet<PlayerBitMask> P2 = new("P2");
		static Player[] players;

		static string Bits(LongBitSet<PlayerBitMask> m)
		{
			var sb = new StringBuilder();
			sb.Append(m.Overlaps(P0) ? '0' : '-');
			sb.Append(m.Overlaps(P1) ? '1' : '-');
			sb.Append(m.Overlaps(P2) ? '2' : '-');
			return sb.ToString();
		}

		// kind: 0 moving mobile, 1 stationary mobile, 2 immovable mobile, 3 static (non-mobile)
		// crush: 0 none, 1 crushable by all (CrushableBy true), 2 mask {P2}, CrushableBy false
		static Actor MakeActor(int kind, int owner, int crush)
		{
			var a = Blank<Actor>();
			Set(a, "<Owner>k__BackingField", players[owner]);
			if (kind == 3)
				Set(a, "<OccupiesSpace>k__BackingField", DispatchProxy.Create<IOccupySpace, OccupyProxy>());
			else
			{
				var mob = Blank<Mobile>();
				if (kind == 0)
					Set(mob, "movementTypes", MovementType.Horizontal);
				if (kind == 2)
					Set(mob, "<IsImmovable>k__BackingField", true);
				Set(a, "<OccupiesSpace>k__BackingField", mob);
			}

			ICrushable[] cr = crush == 0 ? [] : [new Crush
			{
				Mask = crush == 1 ? new LongBitSet<PlayerBitMask>("P0", "P1", "P2") : P2,
				Result = crush == 1,
			}];
			Set(a, "crushables", cr);
			return a;
		}

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "occ-expected.txt") { NewLine = "\n" };

			players = [Blank<Player>(), Blank<Player>(), Blank<Player>()];
			var masks = new[] { P0, P1, P2 };
			var allied = new[] { P0.Union(P1), P0.Union(P1), P2 };
			var enemy = new[] { P2, P2, P0.Union(P1) };
			for (var i = 0; i < 3; i++)
			{
				players[i].PlayerMask = masks[i];
				players[i].AlliedPlayersMask = allied[i];
				players[i].EnemyPlayersMask = enemy[i];
			}

			var map = Blank<Map>();
			map.Bounds = new Rectangle(0, 0, 4, 4);
			Set(map, "Grid", Blank<MapGrid>());
			var world = Blank<World>();
			world.AllPlayersMask = new LongBitSet<PlayerBitMask>("P0", "P1", "P2");
			Set(world, "Map", map);
			var proxy = DispatchProxy.Create<IActorMap, MapProxy>();
			Set(world, "ActorMap", proxy);

			var cacheType = typeof(Locomotor).GetNestedType("CellCache", BindingFlags.NonPublic);
			var layerType = typeof(CellLayer<>).MakeGenericType(cacheType);
			var cell = new CPos(1, 1);
			var update = typeof(Locomotor).GetMethod("UpdateCellBlocking", Any);

			var cost = new CellLayer<short>(MapGridType.Rectangular, new Size(4, 4));
			cost[cell] = 100;
			var mover = MakeActor(1, 0, 0);

			void Scenario(string name, List<(int kind, int owner, int crush)> specs, bool crushes)
			{
				var info = Blank<LocomotorInfo>();
				if (crushes)
					Set(info, "Crushes", new BitSet<CrushClass>("c"));
				var loco = Blank<Locomotor>();
				Set(loco, "Info", info);
				Set(loco, "world", world);
				Set(loco, "actorMap", proxy);
				Set(loco, "dirtyCells", new HashSet<CPos>());
				Set(loco, "cellsCost", new[] { cost });
				var layer = Activator.CreateInstance(layerType, MapGridType.Rectangular, new Size(4, 4));
				var arr = Array.CreateInstance(layerType, 1);
				arr.SetValue(layer, 0);
				Set(loco, "blockingCache", arr);

				var actors = new List<Actor>();
				foreach (var (k, o, c) in specs)
					actors.Add(MakeActor(k, o, c));
				MapProxy.Actors = actors;
				update.Invoke(loco, [cell]);

				var cc = layerType.GetProperty("Item", [typeof(CPos)]).GetValue(layer, [cell]);
				var flag = (int)(CellFlag)cacheType.GetProperty("CellFlag").GetValue(cc);
				var imm = (LongBitSet<PlayerBitMask>)cacheType.GetProperty("Immovable").GetValue(cc);
				var cru = (LongBitSet<PlayerBitMask>)cacheType.GetProperty("Crushable").GetValue(cc);
				w.WriteLine($"cache {name} crushes={(crushes ? 1 : 0)} flag={flag} imm={Bits(imm)} crush={Bits(cru)}");

				foreach (var check in new[] { BlockedByActor.None, BlockedByActor.Immovable, BlockedByActor.Stationary, BlockedByActor.All })
					for (var ign = 0; ign < 2; ign++)
					{
						var r = loco.MovementCostToEnterCell(mover, cell, check, ign == 1 && actors.Count > 0 ? actors[0] : null);
						w.WriteLine($"enter {name} crushes={(crushes ? 1 : 0)} check={(int)check} ign={ign} = {(r == short.MaxValue ? "blocked" : "free")}");
					}
			}

			foreach (var crushes in new[] { false, true })
			{
				Scenario("empty", [], crushes);
				for (var k = 0; k < 4; k++)
					for (var o = 0; o < 3; o++)
						for (var c = 0; c < 3; c++)
							Scenario($"s{k}{o}{c}", [(k, o, c)], crushes);
			}

			lcg = 2024;
			for (var sc = 0; sc < 300; sc++)
			{
				var n = 2 + (int)(NextRand() % 3);
				var list = new List<(int, int, int)>();
				var name = new StringBuilder($"r{sc}");
				for (var i = 0; i < n; i++)
				{
					var k = (int)(NextRand() % 4);
					var o = (int)(NextRand() % 3);
					var c = (int)(NextRand() % 3);
					list.Add((k, o, c));
					name.Append($"_{k}{o}{c}");
				}

				Scenario(name.ToString(), list, sc % 2 == 0);
			}

			return 0;
		}
	}
}
