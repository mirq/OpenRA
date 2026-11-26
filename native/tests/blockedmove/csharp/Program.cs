// BlockedMoveFixture: C# side of the M4 blocked-path parity fixture (Move.PopPath branches).
//
// REAL OpenRA code in the loop: Locomotor.MovementCostToEnterCell (costs + CanMoveFreelyInto over
// the injected blocking cache with lazy UpdateCellBlocking), PathSearch.ToTargetCellOverGraph
// for (re)pathing, MersenneTwister for the GetAdjacentEnterableCell pick, Util.TickFacing, WPos /
// WVec / WAngle maths and WRot arcs.
//
// TRANSCRIBED (Move / MoveFirstHalf / MoveSecondHalf / Turn are private and need a live Actor +
// Mobile): the scheduling of Move.Tick, PopPath, EvalPath, UnblockDestination and the move parts.
// The transcription was re-checked statement by statement against Move.cs on 2026-11-26; three
// earlier misreadings are corrected (path cell removed only on success, nearEnough honoured, nudge
// test with the default BlockedByActor.All). Known approximations, identical on the native side:
//  * FindPathToTargetCell (dense graph, directed-neighbour pruning) is replaced by A* over the
//    full 8-neighbour graph with the same cost formula and laneBias false -- ties may resolve to
//    a different equally-priced route than the real pathfinder;
//  * CellIsEvacuating (needs the blocker's activity state) is not modelled;
//  * the mover's influence remove/add around the final repath has no observable effect here.
//
// Usage: dotnet run --project native/tests/blockedmove/csharp -- OUT.txt
using System;
using System.Collections.Frozen;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using OpenRA;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Pathfinder;
using OpenRA.Mods.Common.Traits;
using OpenRA.Primitives;
using OpenRA.Support;
using OpenRA.Traits;

namespace OpenRA.BlockedMoveFixture
{
	class MapProxy : DispatchProxy
	{
		public static List<Actor> Actors = [];
		public static Dictionary<Actor, CPos> Cells = [];

		protected override object Invoke(MethodInfo m, object[] a)
		{
			if (m.Name == "GetActorsAt" && a.Length == 1)
			{
				var cellArg = (CPos)a[0];
				return Actors.Where(ac => Cells.TryGetValue(ac, out var c) && c == cellArg).ToList();
			}

			if (m.Name == "HasFreeSubCell")
				return false;

			throw new NotSupportedException(m.Name);
		}
	}

	class OccupyProxy : DispatchProxy
	{
		protected override object Invoke(MethodInfo m, object[] a) => throw new NotSupportedException(m.Name);
	}

	sealed class Part
	{
		public bool FirstHalf;
		public WPos From, To, ArcCenter;
		public WAngle FromFacing, ToFacing, ArcFromAngle, ArcToAngle;
		public bool EnableArc;
		public int ArcFromLength, ArcToLength, Distance, Progress;

		// MovePart constructor (arc set-up included).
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

	// The Move activity of one actor. Field names follow Move.cs where a field exists there.
	sealed class Sim
	{
		public readonly List<CPos> Path = []; // Move.path: [0] = destination, [^1] = next cell to enter
		public CPos Destination, FromCell, ToCell;
		public bool DestinationSet;
		public WPos Pos;
		public WAngle Facing;
		public int WaitTicks;
		public int Result; // 0 in progress, 1 CompleteDestinationReached, 2 CompleteDestinationBlocked

		readonly TextWriter w;
		readonly MersenneTwister rng;
		readonly int waitAverage;
		readonly int nearCells;
		readonly bool isBlocking;
		readonly int speed;
		bool hasWaited, hadNoPath;
		int carryoverProgress, lastMovePartCompletedTick, worldTick;
		int child; // 0 none, 1 Turn, 2 MovePart
		WAngle turnTarget;
		Part part;

		public Sim(TextWriter w, MersenneTwister rng, int waitAverage, int nearCells, bool isBlocking, int speed)
		{
			this.w = w;
			this.rng = rng;
			this.waitAverage = waitAverage;
			this.nearCells = nearCells;
			this.isBlocking = isBlocking;
			this.speed = speed;
		}

		// Move.OnFirstRun has already evaluated the path: EvalPath truncated it at ToCell.
		public void Start(List<CPos> evaluatedPath, CPos startCell, WAngle facing)
		{
			Path.AddRange(evaluatedPath);
			Destination = Path[0];
			FromCell = ToCell = startCell;
			Pos = Center(startCell);
			Facing = facing;
		}

		static WPos Center(CPos c) => new(1024 * c.X + 512, 1024 * c.Y + 512, 0);

		// Util.BetweenCells (ground layer, rectangular grid)
		static WPos Between(CPos a, CPos b) => WPos.Lerp(Center(a), Center(b), 1, 2);

		// Map.FacingBetween (rectangular grid)
		static WAngle FacingBetween(CPos cell, CPos towards, WAngle fallback)
		{
			var delta = Center(towards) - Center(cell);
			return delta.HorizontalLengthSquared == 0 ? fallback : delta.Yaw;
		}

		static int DistSq(CVec v) => v.X * v.X + v.Y * v.Y;

		// Move.EvalPath(check): getPath(check), then TakeWhile(a => a != mobile.ToCell)
		public void EvalPath(CPos from, CPos target, BlockedByActor check, List<CPos> result, TextWriter trace, string label)
		{
			List<GraphConnection> Edges(CPos p)
			{
				var list = new List<GraphConnection>();
				foreach (var d in CVec.Directions)
				{
					var n = p + d;
					if (!Program.InGrid(n))
						continue;
					var mc = Program.loco.MovementCostToEnterCell(Program.mover, n, check, null);
					if (mc == short.MaxValue)
						continue;
					list.Add(new GraphConnection(n, d.X * d.Y != 0 ? Exts.MultiplyBySqrtTwo(mc) : mc));
				}

				return list;
			}

			using var search = PathSearch.ToTargetCellOverGraph(Edges, Program.loco, from, target, 0, null);
			var path = search.FindPath();
			result.Clear();
			foreach (var c in path)
			{
				if (c == from)
					break;
				result.Add(c);
			}

			if (trace != null)
				trace.WriteLine($"{label} -> {result.Count}");
		}

		// mobile.CanEnterCell(cell, ignoreActor, check)
		static bool CanEnter(CPos cell, BlockedByActor check)
		{
			return Program.loco.MovementCostToEnterCell(Program.mover, cell, check, null) != short.MaxValue;
		}

		// Move.UnblockDestination -> Mobile.GetAdjacentEnterableCell (SharedRandom pick)
		CPos? UnblockDestination()
		{
			var availCells = new List<CPos>();
			foreach (var direction in CVec.Directions)
			{
				var p = ToCell + direction;
				if (CanEnter(p, BlockedByActor.All) && Program.InGrid(p))
					availCells.Add(p);
			}

			if (availCells.Count == 0)
				return null;
			return availCells[rng.Next(availCells.Count)];
		}

		// Move.PopPath. Returns (Next, ShouldTryAgain).
		(CPos?, bool) PopPath()
		{
			if (Path.Count == 0)
				return (null, false);
			var nextCell = Path[^1];

			// Something else might have moved us, so the path is no longer valid.
			var offset = nextCell - ToCell;
			if (Math.Abs(offset.X) >= 2 || Math.Abs(offset.Y) >= 2)
			{
				EvalPath(ToCell, Destination, BlockedByActor.Immovable, Path, w, "repath Immovable");
				return (null, false);
			}

			// Next cell in the move is blocked by another actor (no temporary blockers in the fixture)
			if (!CanEnter(nextCell, BlockedByActor.All))
			{
				// Are we close enough?
				var cellRange = nearCells;
				if (DistSq(ToCell - Destination) <= cellRange * cellRange && Program.InGrid(ToCell))
				{
					// Apply some simple checks to avoid giving up in cases where we can be confident that
					// nudging/waiting/repathing should produce better results.
					if (Path.Count < 2)
					{
						Path.Clear();
						w.WriteLine("clear-path avoid-fight");
						return (null, false);
					}

					var blockerDistSq = DistSq(nextCell - Destination);
					var nudgeOrRepath = CVec.Directions.Select(d => nextCell + d)
						.Any(c => c != ToCell && DistSq(c - Destination) <= blockerDistSq && CanEnter(c, BlockedByActor.All));
					if (!nudgeOrRepath)
					{
						Path.Clear();
						w.WriteLine("clear-path no-nudge");
						return (null, false);
					}
				}

				// There is no point in waiting for the other actor to move if it is incapable of moving.
				if (!CanEnter(nextCell, BlockedByActor.Immovable))
				{
					EvalPath(ToCell, Destination, BlockedByActor.Immovable, Path, w, "repath Immovable");
					return (null, false);
				}

				// See if they will move
				w.WriteLine($"notify {nextCell.X},{nextCell.Y}"); // self.NotifyBlocker(nextCell)

				// Wait a bit to see if they leave
				if (!hasWaited)
				{
					WaitTicks = waitAverage;
					hasWaited = true;
					w.WriteLine($"wait {WaitTicks}");
					return (null, true);
				}

				if (--WaitTicks >= 0)
				{
					w.WriteLine($"wait {WaitTicks}");
					return (null, true);
				}

				hasWaited = false;

				// (CellIsEvacuating is not modelled: the fixture's blockers have no activity state.)

				// Calculate a new path
				EvalPath(ToCell, Destination, BlockedByActor.All, Path, w, "repath All");
				if (Path.Count != 0)
				{
					var newCell = Path[^1];
					Path.RemoveAt(Path.Count - 1);
					return (newCell, true);
				}

				if (isBlocking)
				{
					var newCell = UnblockDestination();
					if (newCell != null)
					{
						w.WriteLine($"unblock {newCell.Value.X},{newCell.Value.Y}");
						return (newCell, true);
					}
				}

				return (null, false);
			}

			hasWaited = false;
			Path.RemoveAt(Path.Count - 1);
			return (nextCell, true);
		}

		// MovePart.Tick (no terrain orientation; flat ground layer)
		bool PartTick(Part p)
		{
			// Only move by a full speed step if we didn't already move this tick.
			if (lastMovePartCompletedTick < worldTick)
				p.Progress += speed;

			if (p.Progress >= p.Distance)
			{
				Pos = p.To;
				Facing = p.ToFacing; // TurnsWhileMoving == false
				lastMovePartCompletedTick = worldTick;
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

			Facing = WAngle.Lerp(p.FromFacing, p.ToFacing, p.Progress, p.Distance);
			return false;
		}

		// MoveFirstHalf.IsTurn (AlwaysTurnInPlace / TurnsWhileMoving / backward modifier off)
		bool IsTurn(CPos nextCell)
		{
			var nextFacing = FacingBetween(nextCell, ToCell, Facing);
			var currentFacing = FacingBetween(ToCell, FromCell, Facing);
			var delta = (nextFacing - currentFacing).Angle;
			return delta != 0 && (delta < 384 || delta > 640);
		}

		// ActivityUtils.RunActivity over the child activity (Turn or a MovePart chain)
		bool RunChild()
		{
			if (child == 0)
				return true;

			if (child == 1) // Turn.Tick
			{
				if (turnTarget == Facing)
				{
					child = 0;
					return true;
				}

				Facing = Util.TickFacing(Facing, turnTarget, new WAngle(64));
				return false;
			}

			while (true)
			{
				if (!PartTick(part))
					return false;

				var old = part;
				if (old.FirstHalf) // MoveFirstHalf.OnComplete
				{
					var (nextCell, _) = PopPath();
					if (nextCell != null && IsTurn(nextCell.Value))
					{
						part = new Part(true, Between(FromCell, ToCell), Between(ToCell, nextCell.Value), Facing,
							FacingBetween(ToCell, nextCell.Value, Facing), old.Progress - old.Distance, true);
						FromCell = ToCell; // SetLocation(ToCell, ToCell, nextCell)
						ToCell = nextCell.Value;
						continue;
					}

					if (nextCell != null)
						Path.Add(nextCell.Value);

					part = new Part(false, Between(FromCell, ToCell), Center(ToCell), Facing, Facing, old.Progress - old.Distance, false);
					FromCell = ToCell; // SetLocation(ToCell, ToCell)
					continue;
				}

				// MoveSecondHalf.OnComplete
				Pos = Center(ToCell); // mobile.SetPosition(self, mobile.ToCell)
				carryoverProgress = old.Progress - old.Distance;
				child = 0;
				return true;
			}
		}

		// Move.Tick
		bool MoveTick()
		{
			if (Destination == ToCell)
			{
				Result = hadNoPath ? 2 : 1;
				w.WriteLine(Result == 2 ? "blocked CompleteDestinationBlocked" : "blocked CompleteDestinationReached");
				return true;
			}

			CPos? nextCell = null;
			var shouldTryAgain = false;
			if (Path.Count != 0)
			{
				// Continue with the path to our destination.
				Destination = Path[0];
				(nextCell, shouldTryAgain) = PopPath();
			}
			else if (isBlocking)
			{
				// We are blocked from our destination, but we're also blocking others. Be productive
				// and move out of their way at least.
				var unblockDestination = UnblockDestination();
				if (unblockDestination != null)
				{
					w.WriteLine($"unblock {unblockDestination.Value.X},{unblockDestination.Value.Y}");
					(nextCell, shouldTryAgain) = (unblockDestination, true);
				}
			}
			else
			{
				// We're blocked and nothing alternative we can do.
				hadNoPath = true;
				Destination = ToCell;
				return false;
			}

			if (nextCell == null)
			{
				if (!shouldTryAgain)
				{
					Result = 2;
					w.WriteLine("blocked CompleteDestinationBlocked");
					return true;
				}

				return false;
			}

			var firstFacing = FacingBetween(FromCell, nextCell.Value, Facing);
			if (firstFacing != Facing) // !TurnsWhileMoving
			{
				Path.Add(nextCell.Value);
				child = 1;
				turnTarget = firstFacing;
				return false;
			}

			ToCell = nextCell.Value; // SetLocation(FromCell, FromCell, nextCell)
			part = new Part(true, Center(FromCell), Between(FromCell, ToCell), Facing, firstFacing, carryoverProgress, false);
			carryoverProgress = 0;
			child = 2;
			return false;
		}

		// Activity.TickOuter for Move (ChildHasPriority) inside one world tick.
		public bool Tick()
		{
			worldTick++;
			if (!RunChild())
				return false; // a child is still running: the parent does not tick

			if (MoveTick())
				return true;

			// Avoid a single tick delay if the child activity was just queued.
			if (child != 0)
				RunChild();
			return false;
		}
	}

	static class Program
	{
		const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
		static int gw, gh;
		static readonly LongBitSet<PlayerBitMask> P0 = new("P0");
		static readonly LongBitSet<PlayerBitMask> P1 = new("P1");
		static readonly LongBitSet<PlayerBitMask> P2 = new("P2");
		static Player[] players;
		internal static Locomotor loco;
		internal static Actor mover;
		static int nextFakeId;

		static void Set(object o, string name, object v)
		{
			var t = o.GetType();
			FieldInfo f = null;
			while (t != null && f == null)
			{
				f = t.GetField(name, Any);
				t = t.BaseType;
			}

			if (f == null)
				throw new MissingFieldException(o.GetType().Name, name);
			f.SetValue(o, v);
		}

		static T Blank<T>() => (T)RuntimeHelpers.GetUninitializedObject(typeof(T));

		// kind: 0 moving mobile, 1 stationary mobile, 2 immovable mobile, 3 static (no Mobile)
		static Actor MakeActor(int kind, int owner)
		{
			var a = Blank<Actor>();

			// Actor.GetHashCode / Equals use ActorID: uninitialised actors would all compare equal
			// (one dictionary key, IndexOf == 0). Give every fake actor its own id.
			Set(a, "ActorID", (uint)nextFakeId++);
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

			Set(a, "crushables", Array.Empty<ICrushable>());
			return a;
		}

		static void Setup(int w, int h, int[][] costs)
		{
			gw = w;
			gh = h;
			if (players == null)
			{
				players = [Blank<Player>(), Blank<Player>(), Blank<Player>()];
				players[0].PlayerMask = P0;
				players[0].AlliedPlayersMask = P0.Union(P1);
				players[0].EnemyPlayersMask = P2;
				players[1].PlayerMask = P1;
				players[1].AlliedPlayersMask = P0.Union(P1);
				players[1].EnemyPlayersMask = P2;
				players[2].PlayerMask = P2;
				players[2].AlliedPlayersMask = P2;
				players[2].EnemyPlayersMask = P0.Union(P1);
			}

			var map = Blank<Map>();
			map.Bounds = new Rectangle(0, 0, gw, gh);
			Set(map, "Grid", Blank<MapGrid>());
			var world = Blank<World>();
			world.AllPlayersMask = new LongBitSet<PlayerBitMask>("P0", "P1", "P2");
			Set(world, "Map", map);
			Set(world, "ActorMap", DispatchProxy.Create<IActorMap, MapProxy>());

			if (loco == null)
			{
				var info = Blank<LocomotorInfo>();
				Set(info, "TerrainSpeeds", new Dictionary<string, LocomotorInfo.TerrainInfo>
				{
					["Clear"] = new LocomotorInfo.TerrainInfo(100, 100),
				}.ToFrozenDictionary());
				Set(info, "WaitAverage", 3); // LocomotorInfo.WaitAverage (default 40) for a short trace
				loco = Blank<Locomotor>();
				Set(loco, "Info", info);
			}

			Set(loco, "world", world);
			Set(loco, "actorMap", world.ActorMap);
			var costLayer = new CellLayer<short>(MapGridType.Rectangular, new Size(gw, gh));
			for (var y = 0; y < gh; y++)
				for (var x = 0; x < gw; x++)
					costLayer[new CPos(x, y)] = (short)costs[y][x];
			Set(loco, "cellsCost", new[] { costLayer });

			var cacheType = typeof(Locomotor).GetNestedType("CellCache", BindingFlags.NonPublic);
			var layerType = typeof(CellLayer<>).MakeGenericType(cacheType);
			var layer = Activator.CreateInstance(layerType, MapGridType.Rectangular, new Size(gw, gh));
			var arr = Array.CreateInstance(layerType, 1);
			arr.SetValue(layer, 0);
			Set(loco, "blockingCache", arr);
		}

		// Mark every cell dirty so the REAL Locomotor.GetCache recomputes UpdateCellBlocking for the
		// current actor placement on its next query.
		static void MarkAllDirty()
		{
			Set(loco, "dirtyCells", new HashSet<CPos>(Enumerable.Range(0, gw * gh).Select(i => new CPos(i % gw, i / gw))));
		}

		internal static bool InGrid(CPos c) => c.X >= 0 && c.Y >= 0 && c.X < gw && c.Y < gh;

		static int[][] Flat(int w, int h)
		{
			var rows = new int[h][];
			for (var y = 0; y < h; y++)
			{
				rows[y] = new int[w];
				Array.Fill(rows[y], 100);
			}

			return rows;
		}

		// (name, w, h, blockers (kind, owner, x, y), mover from, destination, nearEnough cells,
		//  mover IsBlocking, blocker index that leaves at a tick, that tick)
		static void Run(TextWriter w, string name, int gws, int ghs, (int Kind, int Owner, int X, int Y)[] blockers,
			(int X, int Y) from, (int X, int Y) to, int near, bool isBlocking, int leaveIndex = -1, int leaveTick = -1)
		{
			w.WriteLine($"blockedmove {name} wait=3 near={near} from={from.X},{from.Y} to={to.X},{to.Y}");
			Setup(gws, ghs, Flat(gws, ghs));
			var actors = new List<Actor>();
			var cells = new Dictionary<Actor, CPos>();
			var blockerActors = new List<Actor>();
			foreach (var (kind, owner, x, y) in blockers)
			{
				var a = MakeActor(kind, owner);
				actors.Add(a);
				blockerActors.Add(a);
				cells[a] = new CPos(x, y);
			}

			mover = MakeActor(1, 0);
			actors.Add(mover);
			cells[mover] = new CPos(from.X, from.Y);
			MapProxy.Actors = actors;
			MapProxy.Cells = cells;
			MarkAllDirty();

			var startCell = new CPos(from.X, from.Y);
			var target = new CPos(to.X, to.Y);
			var rng = new MersenneTwister(99107); // World.SharedRandom
			var sim = new Sim(w, rng, 3, near, isBlocking, 100);

			// Move.OnFirstRun: PathSearchOrder until a path is found (or already at the destination)
			var path = new List<CPos>();
			foreach (var check in PathSearchOrder)
			{
				sim.EvalPath(startCell, target, check, path, w, "initial " + check);
				if (path.Count > 0)
					break;
			}

			sim.Start(path, startCell, WAngle.Zero);
			for (var t = 0; t < 120; t++)
			{
				if (t == leaveTick)
				{
					// A blocker leaves the map (models "see if they leave").
					var a = blockerActors[leaveIndex];
					var c = cells[a];
					actors.Remove(a);
					cells.Remove(a);
					MapProxy.Actors = actors;
					MapProxy.Cells = cells;
					w.WriteLine($"leave {c.X},{c.Y}");
				}

				MarkAllDirty();
				var done = sim.Tick();
				cells[mover] = sim.ToCell; // SetLocation -> actor map influence
				w.WriteLine($"t{t} pos={sim.Pos.X},{sim.Pos.Y},{sim.Pos.Z} facing={sim.Facing.Angle} cells={sim.FromCell.X},{sim.FromCell.Y}>{sim.ToCell.X},{sim.ToCell.Y}");
				if (done)
					break;
			}
		}

		static readonly BlockedByActor[] PathSearchOrder =
		[
			BlockedByActor.All,
			BlockedByActor.Stationary,
			BlockedByActor.Immovable,
			BlockedByActor.None,
		];

		static int Main(string[] args)
		{
			using var w = new StreamWriter(args.Length > 0 ? args[0] : "blockedmove-expected.txt") { NewLine = "\n" };

			// Positive control: an All-check route around the blockers exists.
			Run(w, "reach-around", 12, 6, [(2, 2, 5, 1), (2, 2, 5, 2), (2, 2, 5, 3)], (1, 2), (10, 2), 0, false);

			// Sealed by immovable actors: the None path leads into the wall; nothing can be done.
			Run(w, "walk-blocked", 12, 6, [(2, 2, 5, 0), (2, 2, 5, 1), (2, 2, 5, 2), (2, 2, 5, 3), (2, 2, 5, 4), (2, 2, 5, 5)], (1, 2), (10, 2), 0, false);

			// nearEnough = 1 cell, destination occupied: avoid fighting over the destination.
			Run(w, "avoid-fight", 8, 4, [(2, 2, 3, 1)], (1, 1), (3, 1), 1, false);

			// nearEnough = 3 cells, blocked one cell away, no free cell next to the blocker that is
			// at least as close to the destination: give up without repathing.
			Run(w, "no-nudge", 8, 4, [(2, 2, 2, 1), (2, 2, 3, 0), (2, 2, 3, 1), (2, 2, 3, 2)], (1, 1), (3, 1), 3, false);

			// Same, but (3,0) is free: nudge or repath -> immovable blocker -> repath fails.
			Run(w, "nudge", 8, 4, [(2, 2, 2, 1), (2, 2, 3, 1), (2, 2, 3, 2)], (1, 1), (3, 1), 3, false);

			// Destination occupied, nearEnough = 0: repath fails, the mover is not blocking.
			Run(w, "dest-fight", 8, 4, [(2, 2, 3, 1)], (1, 1), (3, 1), 0, false);

			// Sealed wall with an ENEMY movable unit in the gap: not pushable under Immovable,
			// repath fails; the mover is blocking others -> UnblockDestination.
			Run(w, "unblock", 12, 6, [(2, 2, 5, 0), (2, 2, 5, 1), (2, 2, 5, 3), (2, 2, 5, 4), (2, 2, 5, 5), (1, 2, 5, 2)], (1, 2), (10, 2), 0, true);

			// Sealed wall with an ALLIED movable unit in the gap (pushable under Immovable):
			// notify, wait WaitAverage ticks, repath fails; the mover is not blocking -> blocked.
			Run(w, "wait-blocked", 12, 6, [(2, 2, 5, 0), (2, 2, 5, 1), (2, 2, 5, 3), (2, 2, 5, 4), (2, 2, 5, 5), (1, 1, 5, 2)], (1, 2), (10, 2), 0, false);

			// Same, mover blocking -> UnblockDestination after the wait.
			Run(w, "wait-unblock", 12, 6, [(2, 2, 5, 0), (2, 2, 5, 1), (2, 2, 5, 3), (2, 2, 5, 4), (2, 2, 5, 5), (1, 1, 5, 2)], (1, 2), (10, 2), 0, true);

			// Same with a second, initially sealed gap at (5,4): that blocker leaves during the wait
			// (tick 33), so the repath after WaitAverage succeeds and the mover goes around it.
			Run(w, "wait-repath", 12, 6, [(2, 2, 5, 0), (2, 2, 5, 1), (2, 2, 5, 3), (2, 2, 5, 5), (1, 1, 5, 2), (2, 2, 5, 4)], (1, 2), (10, 2), 0, false, 5, 33);
			return 0;
		}
	}
}
