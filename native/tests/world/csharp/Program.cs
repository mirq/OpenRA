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
			Platform.OverrideEngineDir(Directory.GetCurrentDirectory());
			Platform.OverrideSupportDir(Path.GetFullPath(supportDir));
			Game.InitializeSettings(Arguments.Empty);
			var mods = new InstalledMods([Path.Combine(Platform.EngineDir, "mods")], []);
			var modData = Game.ModData = new ModData(mods["d2k"], mods);
			modData.MapCache.LoadMaps(modData); // the world looks its map up in the cache, as in the game
			var map = new Map(modData, modData.ModFiles.OpenPackage(Path.GetFullPath(mapDir)));
			Game.Sound = new Sound(new SilentPlatform(), Game.Settings.Sound);
			modData.PrepareMap(map);

			var om = new OrderManager(new EchoConnection());
			var slot = map.PlayerDefinitions.First(p => p.Value.NodeWithKeyOrDefault("Playable")?.Value.Value?.ToLowerInvariant() == "true");
			var slotName = slot.Key.Split('@')[1];
			om.LobbyInfo.Slots[slotName] = new Session.Slot { PlayerReference = slotName };
			om.LobbyInfo.Clients.Add(new Session.Client
			{
				Index = om.Connection.LocalClientId,
				Name = "Harness",
				Slot = slotName,
				Faction = slot.Value.NodeWithKeyOrDefault("Faction")?.Value.Value ?? "Random",
				Color = Game.Settings.Player.Color,
				PreferredColor = Game.Settings.Player.Color,
				State = Session.ClientState.Ready
			});

			// Player construction asks Game.IsHost, which reads the (internal) static OrderManager.
			typeof(Game).GetField("OrderManager", BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, om);
			var world = CreateWorldWithoutRenderer(map, modData, om, noLua);
			om.World = world;
			LoadCompleteWithoutRenderer(world);
			om.StartGame();

			var mapActors = (Dictionary<string, Actor>)((dynamic)world.WorldActor.TraitsImplementing<IWorldLoaded>()
				.First(t => t.GetType().Name == "SpawnMapActors")).Actors;
			var orders = File.ReadAllLines(ordersPath)
				.Select(l => l.Trim()).Where(l => l.Length > 0 && !l.StartsWith('#'))
				.Select(l => l.Split(' ', StringSplitOptions.RemoveEmptyEntries)).ToList();

			using var trace = new StreamWriter(outPath);
			for (var tick = 0; tick < ticks;)
			{
				foreach (var o in orders.Where(o => int.Parse(o[0]) == tick))
				{
					var subject = mapActors[o[1]];
					var target = Target.FromCell(world, new CPos(int.Parse(o[3]), int.Parse(o[4])));
					world.IssueOrder(new Order(o[2], subject, target, false));
				}

				om.TickImmediate();
				if (!om.TryTick())
					continue;
				world.Tick();
				Write(trace, world, tick++);
			}

			Console.WriteLine($"worldharness: {ticks} ticks of {map.Title}, {world.Actors.Count()} actors, last sync {world.SyncHash()}");
			return 0;
		}

		// Every trait whose file reads Game.Renderer (grep), all decorations, overlays and renderers.
		static readonly string[] RendererOnlyActorTraits =
		[
			"CustomTerrainDebugOverlayInfo", "WithTextDecorationInfo", "WithNameTagDecorationInfo",
			"WithTextControlGroupDecorationInfo", "RenderDebugStateInfo", "PathFinderOverlayInfo",
			"ExitsDebugOverlayManagerInfo", "CellTriggerOverlayInfo", "SonicBlastRendererInfo",
			"HierarchicalPathFinderOverlayInfo", "WeatherOverlayInfo", "ChronoVortexRendererInfo", "ModelRendererInfo",
			"MenuPostProcessEffectInfo", "FlashPostProcessEffectInfo"
		];

		// IWorldLoaded hooks that only set up drawing (checked: TerrainSpriteLayer, palettes, widgets);
		// they get a null WorldRenderer and may fail. Any other hook failing is a harness error.
		// shortcut: BuildableTerrainLayer/SmudgeLayer keep a null render layer; placing concrete or a
		// smudge in the sim will then fail -- give them a stand-in layer when P6 needs it.
		static readonly string[] DrawOnlyHooks =
		[
			"TerrainRenderer", "ShroudRenderer", "SmudgeLayer", "LoadWidgetAtGameStart",
			"BuildableTerrainLayer", "D2kResourceRenderer"
		];

		// World's ctor is internal. Traits that need Game.Renderer in their constructor (post-process
		// passes, debug overlays) cannot exist here: drop exactly those, one at a time, and say which.
		// They draw; none of them takes part in the simulation or the sync hash.
		static World CreateWorldWithoutRenderer(Map map, ModData modData, OrderManager om, bool noLua)
		{
			var ctor = typeof(World).GetConstructor(BindingFlags.Instance | BindingFlags.NonPublic, null,
				[typeof(Map), typeof(ModData), typeof(OrderManager), typeof(WorldType)], null);
			var traitsField = typeof(ActorInfo).GetField("traits", BindingFlags.Instance | BindingFlags.NonPublic);
			var orderField = typeof(ActorInfo).GetField("constructOrderCache", BindingFlags.Instance | BindingFlags.NonPublic);
			// Actor-level traits that need the renderer: removed up front, because dropping them during
			// SpawnMapActors would shift ActorIDs against the game's.
			foreach (var info in map.Rules.Actors.Values)
				foreach (var t in info.TraitInfos<TraitInfo>().Where(t => RendererOnlyActorTraits.Contains(t.GetType().Name) ||
					(noLua && t.GetType().Name == "LuaScriptInfo")).ToList())
				{
					((TypeDictionary)traitsField.GetValue(info)).Remove(t);
					orderField.SetValue(info, null);
				}

			for (var attempt = 0; attempt < 50; attempt++)
			{
				try
				{
					return (World)ctor.Invoke([map, modData, om, WorldType.Regular]);
				}
				catch (TargetInvocationException e) when (e.InnerException is NullReferenceException)
				{
					var frame = e.InnerException.StackTrace.Split('\n').FirstOrDefault(l => l.Contains("Info.Create(ActorInitializer"));
					var infoName = frame?.Trim()[3..].Split('(')[0].Split('.').Reverse().Skip(1).First();
					var removed = 0;
					foreach (var info in map.Rules.Actors.Values)
						foreach (var t in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == infoName).ToList())
						{
							((TypeDictionary)traitsField.GetValue(info)).Remove(t);
							orderField.SetValue(info, null);
							removed++;
						}

					if (removed == 0)
						throw;
					Console.Error.WriteLine($"worldharness: without {infoName} (needs a renderer), {removed} removed");
				}
			}

			throw new InvalidOperationException("too many renderer-only traits");
		}

		// Only sound is ever created through it here: OpenRA's own DummySoundEngine (internal).
		sealed class SilentPlatform : IPlatform
		{
			public IPlatformWindow CreateWindow(Size size, WindowMode windowMode, float scaleModifier, int vertexBatchSize,
				int indexBatchSize, int videoDisplay, GLProfile profile) => throw new NotSupportedException();

			public ISoundEngine CreateSound(string device) =>
				(ISoundEngine)Activator.CreateInstance(Assembly.LoadFrom(Path.Combine(Platform.BinDir, "OpenRA.Platforms.Default.dll"))
					.GetType("OpenRA.Platforms.Default.DummySoundEngine"), nonPublic: true);

			public IFont CreateFont(byte[] data) => throw new NotSupportedException();
		}

		// World.LoadComplete minus everything that needs a WorldRenderer (renderers, ScreenMap).
		static void LoadCompleteWithoutRenderer(World world)
		{
			var handlers = world.WorldActor.TraitsImplementing<IWorldLoaded>()
				.Concat(world.Players.SelectMany(p => p.PlayerActor.TraitsImplementing<IWorldLoaded>()));
			// ScreenMap (mouse picking, effect culling; not synced) only needs ScreenPxPosition, which
			// reads TileSize and TileScale: a WorldRenderer shell with just those two set.
			var shell = (WorldRenderer)System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(typeof(WorldRenderer));
			typeof(WorldRenderer).GetField("TileSize").SetValue(shell, world.Map.Rules.TerrainInfo.TileSize);
			typeof(WorldRenderer).GetField("TileScale").SetValue(shell, world.Map.Grid.TileScale);
			world.ScreenMap.WorldLoaded(world, shell);

			foreach (var h in handlers)
			{
				if (h == world.ScreenMap)
					continue;
				try
				{
					h.WorldLoaded(world, null);
				}
				catch (NullReferenceException e) when (DrawOnlyHooks.Contains(h.GetType().Name))
				{
					Console.Error.WriteLine($"worldharness: skipped {h.GetType().Name}.WorldLoaded (needs a renderer): " +
						string.Join(" <- ", e.StackTrace.Split('\n').Take(3).Select(l => l.Trim().Split(" in ")[0])));
				}
			}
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
