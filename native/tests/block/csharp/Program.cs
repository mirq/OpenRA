// BlockFixture: C# side of the M4 actor-blocking parity fixture.
//
// Calls the REAL Locomotor.MovementCostToEnterCell (-> CanMoveFreelyInto) with a real blocking
// cache entry (CellFlag, Immovable/Crushable owner masks) injected into an otherwise
// uninitialised Locomotor, an owner Player with a real PlayerMask, and every BlockedByActor
// level. Paths that need the live actor list (the "slow path": ActorMap.GetActorsAt /
// IsBlockedBy) throw on the empty world; those rows are logged as "slow" and the native port
// must reach the same decision point. Native port: native/engine/blocking.*.
// Usage: dotnet run --project native/tests/block/csharp -- OUT.txt
using System;
using System.Collections.Frozen;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using OpenRA;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Traits;
using OpenRA.Primitives;

namespace OpenRA.BlockFixture
{
	static class Program
	{
		const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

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

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "block-expected.txt") { NewLine = "\n" };

			var map = Blank<Map>();
			map.Bounds = new Rectangle(0, 0, 4, 4);
			Set(map, "Grid", Blank<MapGrid>());
			var world = Blank<World>();
			Set(world, "Map", map);
			Set(world, "ActorMap", Blank<ActorMap>());

			var loco = Blank<Locomotor>();
			Set(loco, "world", world);
			Set(loco, "dirtyCells", new HashSet<CPos>());

			var cost = new CellLayer<short>(MapGridType.Rectangular, new Size(4, 4));
			cost[new CPos(1, 1)] = 100;
			cost[new CPos(2, 2)] = short.MaxValue;
			Set(loco, "cellsCost", new[] { cost });

			var cacheType = typeof(Locomotor).GetNestedType("CellCache", BindingFlags.NonPublic);
			var layerType = typeof(CellLayer<>).MakeGenericType(cacheType);
			var layer = Activator.CreateInstance(layerType, MapGridType.Rectangular, new Size(4, 4));
			var indexer = layerType.GetProperty("Item", [typeof(CPos)]);
			Set(loco, "blockingCache", Array.CreateInstance(layerType, 1));
			((Array)loco.GetType().GetField("blockingCache", Any).GetValue(loco)).SetValue(layer, 0);

			var owner = Blank<Player>();
			var mask = new LongBitSet<PlayerBitMask>("P0");
			owner.PlayerMask = mask;
			var actor = Blank<Actor>();
			Set(actor, "<Owner>k__BackingField", owner);

			w.WriteLine($"enum None={(int)BlockedByActor.None} Immovable={(int)BlockedByActor.Immovable} Stationary={(int)BlockedByActor.Stationary} All={(int)BlockedByActor.All}");

			var cell = new CPos(1, 1);
			foreach (var hasActor in new[] { false, true })
				foreach (var check in new[] { BlockedByActor.None, BlockedByActor.Immovable, BlockedByActor.Stationary, BlockedByActor.All })
					foreach (var immovableMine in new[] { false, true })
						foreach (var crushableMine in new[] { false, true })
							for (var flag = 0; flag < 64; flag++)
							{
								var cc = Activator.CreateInstance(cacheType,
									immovableMine ? mask : default(LongBitSet<PlayerBitMask>),
									(CellFlag)flag,
									crushableMine ? mask : default(LongBitSet<PlayerBitMask>));
								indexer.SetValue(layer, cc, [cell]);
								string result;
								try
								{
									var c = loco.MovementCostToEnterCell(hasActor ? actor : null, cell, check, null);
									result = c == short.MaxValue ? "blocked" : "free";
								}
								catch (Exception)
								{
									result = "slow";
								}

								w.WriteLine($"block actor={(hasActor ? 1 : 0)} check={(int)check} immMine={(immovableMine ? 1 : 0)} crushMine={(crushableMine ? 1 : 0)} flag={flag} = {result}");
							}

			// Unreachable terrain cost short-circuits before the blocking logic.
			var c2 = loco.MovementCostToEnterCell(actor, new CPos(2, 2), BlockedByActor.None, null);
			w.WriteLine($"terrain-unreachable = {(c2 == short.MaxValue ? "blocked" : "free")}");
			return 0;
		}
	}
}
