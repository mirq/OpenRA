// HeadlessWorld -- the real OpenRA d2k world without a window, renderer or sound device.
// Shared by OpenRA.WorldHarness (per-tick parity traces) and PackBuilder (the mission's initial
// state), so the native engine starts from, and is compared against, the same world.
//
// Built the way OpenRA's shellmap is (OrderManager over an EchoConnection), with the client in the
// map's first playable slot. Run from the repository root.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using OpenRA.Graphics;
using OpenRA.Network;
using OpenRA.Primitives;
using OpenRA.Traits;
using OpenRA.Widgets;

namespace OpenRA.WorldHarness
{
	public static class HeadlessWorld
	{
		// supportDir: a PackBuilder d2ksupport directory (indexed DATA.R16 in the patch numbering).
		public static ModData LoadModData(string supportDir)
		{
			Platform.OverrideEngineDir(Directory.GetCurrentDirectory());
			Platform.OverrideSupportDir(Path.GetFullPath(supportDir));
			Game.InitializeSettings(Arguments.Empty);
			var mods = new InstalledMods([Path.Combine(Platform.EngineDir, "mods")], []);
			ReuseLoadedModAssemblies(mods["d2k"]);

			// Trait loaders reach the mod through the Game singleton, as in the real game.
			var modData = Game.ModData = new ModData(mods["d2k"], mods);
			modData.MapCache.LoadMaps(modData); // the world looks its map up in the cache
			Game.Sound ??= new Sound(new SilentPlatform(), Game.Settings.Sound);
			return modData;
		}

		// A caller compiled against a mod assembly (PackBuilder) already has it loaded; ModData would
		// load a second copy from the file's bytes and its trait interfaces would stop matching
		// ("Missing: IResourceLayerInfo"). Seed ObjectCreator's hash cache with the loaded copies.
		static void ReuseLoadedModAssemblies(Manifest manifest)
		{
			var cache = (Dictionary<string, Assembly>)typeof(ObjectCreator)
				.GetField("ResolvedAssemblies", BindingFlags.Static | BindingFlags.NonPublic).GetValue(null);
			foreach (var file in manifest.Assemblies)
			{
				var path = Path.Combine(Platform.BinDir, file);
				var name = Path.GetFileNameWithoutExtension(file);
				var referenced = Assembly.GetEntryAssembly().GetReferencedAssemblies().FirstOrDefault(n => n.Name == name);
				if (referenced == null)
					continue;
				var loaded = Assembly.Load(referenced); // the caller's own copy, loaded now if it was not yet
				using var stream = File.OpenRead(path);
				cache.TryAdd(CryptoUtil.SHA1Hash(stream), loaded);
			}
		}

		public static Map LoadMap(ModData modData, string mapDir) =>
			new(modData, modData.ModFiles.OpenPackage(Path.GetFullPath(mapDir)));

		public static string[] BotOff; // lobby "botoff": bot module trait type names (or prefixes: "SquadManager") removed from the ModularBot (ai-economy)

		public static bool IsBotOff(string typeName) => BotOff != null && BotOff.Any(o => typeName.StartsWith(o, StringComparison.Ordinal));

		// noLua: without the map's LuaScript (PackBuilder and the nolua parity runs; plan P7 runs with it).
		// lobbyOptions: lobby option values (e.g. "difficulty" -> "hard") as the lobby sets them.
		public static World Create(ModData modData, string mapDir, bool noLua, out OrderManager om,
			IReadOnlyDictionary<string, string> lobbyOptions = null)
		{
			var map = LoadMap(modData, mapDir);
			modData.PrepareMap(map);

			om = new OrderManager(new EchoConnection());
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
				State = Session.ClientState.Ready,

				// The single-player host: Game.IsHost, so the map's bot players get their bot (Player.Activate).
				IsAdmin = true
			});
			// ai-economy (additive test scaffolding until the skirmish setup lands): "lobby bot:<PlayerReference name> <bot type>"
			// gives that playable slot a bot client (omnius | vidious | gladius); the slot of the harness client itself gets the bot
			// on that client (AI vs AI). "lobby seed <n>" sets the lobby RandomSeed. Other keys are lobby options.
			var nextClient = 2;
			foreach (var kv in lobbyOptions ?? new Dictionary<string, string>())
			{
				if (kv.Key.StartsWith("bot:", StringComparison.Ordinal))
				{
					var botSlot = kv.Key[4..];
					if (botSlot == slotName)
					{
						// the harness client's own slot: the client becomes an observer (a host needs a human client) and a bot
						// client plays the slot (AI vs AI)
						om.LobbyInfo.Clients.First(c => c.Slot == slotName).Slot = null;
					}
					else
						om.LobbyInfo.Slots[botSlot] = new Session.Slot { PlayerReference = botSlot, AllowBots = true };
					om.LobbyInfo.Clients.Add(new Session.Client
					{
						Index = nextClient++,
						Name = "Bot " + kv.Value,
						Slot = botSlot,
						Faction = "Random",
						Color = Game.Settings.Player.Color,
						PreferredColor = Game.Settings.Player.Color,
						State = Session.ClientState.Ready,
						Bot = kv.Value,
						BotControllerClientIndex = om.Connection.LocalClientId // ValidateOrder: the host sends the bot's orders
					});
				}
				else if (kv.Key == "botoff") // "SquadManagerBotModule+SupportPowerBotModule": modules the harness removes from the bot (a bot package's test aid)
					BotOff = kv.Value.Split('+', StringSplitOptions.RemoveEmptyEntries);
				else if (kv.Key == "seed")
					om.LobbyInfo.GlobalSettings.RandomSeed = int.Parse(kv.Value);
				else if (kv.Key.StartsWith("faction:", StringComparison.Ordinal))
					om.LobbyInfo.Clients.First(c => c.Slot == kv.Key[8..]).Faction = kv.Value;
				else
					om.LobbyInfo.GlobalSettings.LobbyOptions[kv.Key] = new Session.LobbyOptionState { Value = kv.Value };
			}

			// Player construction asks Game.IsHost, which reads the (internal) static OrderManager.
			typeof(Game).GetField("OrderManager", BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, om);
			var world = CreateWorldWithoutRenderer(map, modData, om, noLua);

			// SonicBlast's constructor looks up the world's SonicBlastRenderer (removed above: its constructor needs
			// Game.Renderer) and only keeps the reference: an uninitialised instance stands in for it.
			var sonic = AppDomain.CurrentDomain.GetAssemblies().Select(x => x.GetType("OpenRA.Mods.D2k.Traits.SonicBlastRenderer")).FirstOrDefault(x => x != null);
			if (sonic != null)
			{
				var dict = typeof(World).GetField("TraitDict", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(world);
				dict.GetType().GetMethod("AddTrait").Invoke(dict, [world.WorldActor, System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(sonic)]);
			}

			om.World = world;
			LoadCompleteWithoutRenderer(world);
			om.StartGame();
			return world;
		}

		// ---- skirmish (native/engine/skirmish.h): the real OpenRA lobby, built from the same text lines. Additive.
		public sealed class SkirmishSlotCs
		{
			public int Index, Spawn, Team;
			public string Bot = "", Faction = "random";
			public uint Colour;
		}

		public sealed class SkirmishCs
		{
			public string Map = "";
			public int Seed;
			public List<SkirmishSlotCs> Slots = [];
			public List<(string Id, string Value)> Options = [];

			// "skirmish map|slot|option|seed ..." lines (order files); false if the line is not a skirmish line.
			public bool Parse(string[] w)
			{
				if (w.Length < 2 || w[0] != "skirmish")
					return false;
				switch (w[1])
				{
					case "map": Map = w[2]; return true;
					case "seed": Seed = int.Parse(w[2]); return true;
					case "option": Options.Add((w[2], w[3])); return true;
					case "slot":
						Slots.Add(new SkirmishSlotCs
						{
							Index = int.Parse(w[2]),
							Spawn = int.Parse(w[3]),
							Bot = w[4] == "human" ? "" : w[4],
							Faction = w[5],
							Colour = Convert.ToUInt32(w[6], 16),
							Team = int.Parse(w[7])
						});
						return true;
				}

				return false;
			}
		}

		// EchoConnection for several clients: each order is delivered as sent by the client that owns its subject (what the
		// real clients send; ValidateOrder drops anything else), every client gets a packet for every frame (the empty ones
		// too: OrderManager waits for all of them), in the lobby's client order (ProcessOrders runs them in that order).
		sealed class SplitConnection : IConnection
		{
			public List<int> Clients = [];
			readonly Queue<(int Frame, int Client, OrderPacket Orders)> orders = [];
			readonly Queue<OrderPacket> immediateOrders = [];
			readonly Queue<(int Frame, int SyncHash, ulong DefeatState)> sync = [];
			bool disposed;
			int IConnection.LocalClientId => 1;
			void IConnection.StartGame()
			{
				foreach (var c in Clients)
					orders.Enqueue((0, c, new OrderPacket([])));
			}

			void IConnection.Send(int frame, IEnumerable<Order> o)
			{
				var list = o.ToList();
				foreach (var c in Clients)
					orders.Enqueue((frame, c, new OrderPacket(list.Where(x => (x.Subject?.Owner.ClientIndex is int i && Clients.Contains(i) ? i : 1) == c))));
			}

			void IConnection.SendImmediate(IEnumerable<Order> o) => immediateOrders.Enqueue(new OrderPacket(o));
			void IConnection.SendSync(int frame, int syncHash, ulong defeatState) => sync.Enqueue((frame, syncHash, defeatState));

			void IConnection.Receive(OrderManager orderManager)
			{
				while (immediateOrders.TryDequeue(out var i))
				{
					orderManager.ReceiveImmediateOrders(1, i);
					if (disposed)
						break;
				}

				while (orders.TryDequeue(out var o))
					orderManager.ReceiveOrders(o.Client, (o.Frame + 1, o.Orders));
				while (sync.TryDequeue(out var s))
					orderManager.ReceiveSync(s);
			}

			void IDisposable.Dispose() => disposed = true;
		}

		// The lobby option value as OpenRA stores it: booleans are "True" / "False".
		static string LobbyValue(string v) => v.Equals("true", StringComparison.OrdinalIgnoreCase) ? "True"
			: v.Equals("false", StringComparison.OrdinalIgnoreCase) ? "False" : v;

		// Phase 1 (no AI): a bot slot is a client WITHOUT a Bot (client.Bot == null): the ModularBot of the player actor stays
		// inactive (Player.Activate runs it only for IsBot), so the slot is driven by the order file. Phase 2 sets client.Bot = type.
		public static bool BotSlotsAreHuman = false; // ai-economy (phase 2): the lobby's bot slots are bots

		// The world OpenRA's skirmish start creates for `lobby`: slots = every playable PlayerReference of the map (in map
		// order; slot i of the setup is the i-th), clients only for the setup's slots, LobbyOptions, RandomSeed. Everything
		// else (CreateMapPlayers, faction / spawn resolution with the player random, SpawnStartingUnits, the crate and worm
		// spawners, victory conditions) is OpenRA's own code running in World's constructor / WorldLoaded.
		public static World CreateSkirmish(ModData modData, string mapDir, SkirmishCs lobby, out OrderManager om)
		{
			var map = LoadMap(modData, mapDir);
			modData.PrepareMap(map);

			var connection = new SplitConnection();
			om = new OrderManager(connection);
			var playable = map.PlayerDefinitions.Where(p => p.Value.NodeWithKeyOrDefault("Playable")?.Value.Value?.ToLowerInvariant() == "true")
				.Select(p => p.Key.Split('@')[1]).ToList();
			foreach (var name in playable)
				om.LobbyInfo.Slots[name] = new Session.Slot { PlayerReference = name, AllowBots = true };

			// The local (host) client is the first human slot; a lobby of bots only has an observer host (no slot).
			var local = lobby.Slots.FirstOrDefault(s => s.Bot == "" || BotSlotsAreHuman);
			var nextClient = 2;
			if (local == null)
				om.LobbyInfo.Clients.Add(new Session.Client
				{
					Index = om.Connection.LocalClientId,
					Name = "Observer",
					Slot = null,
					Faction = "Random",
					Color = Game.Settings.Player.Color,
					PreferredColor = Game.Settings.Player.Color,
					State = Session.ClientState.Ready,
					IsAdmin = true
				});
			foreach (var s in lobby.Slots.OrderBy(s => s.Index))
			{
				var slotName = playable[s.Index];
				var faction = s.Faction.Equals("random", StringComparison.OrdinalIgnoreCase) ? "Random" : s.Faction.ToLowerInvariant();
				var color = Color.FromArgb(255, (int)(s.Colour >> 16) & 255, (int)(s.Colour >> 8) & 255, (int)s.Colour & 255);
				var isLocal = s == local;
				var isBot = !BotSlotsAreHuman && s.Bot != "";
				om.LobbyInfo.Clients.Add(new Session.Client
				{
					Index = isLocal ? om.Connection.LocalClientId : nextClient++,
					Name = (s.Bot != "" ? "Bot " + s.Bot : "Player") + s.Index,
					Slot = slotName,
					Faction = faction,
					SpawnPoint = s.Spawn,
					Team = s.Team,
					Color = color,
					PreferredColor = color,
					State = Session.ClientState.Ready,
					Bot = isBot ? s.Bot : null,
					BotControllerClientIndex = om.Connection.LocalClientId, // ValidateOrder: the host sends a bot's orders
					IsAdmin = isLocal
				});
			}

			connection.Clients = om.LobbyInfo.Clients.Where(c => !c.IsBot).Select(c => c.Index).ToList();
			om.LobbyInfo.GlobalSettings.RandomSeed = lobby.Seed;
			foreach (var (id, value) in lobby.Options)
				if (id == "botoff") // ai-economy test aid: "Module+Module" removed from every bot (BotTickSwap; SimWorld::SkirmishBots)
					BotOff = value.Split('+', StringSplitOptions.RemoveEmptyEntries);
				else
					om.LobbyInfo.GlobalSettings.LobbyOptions[id] = new Session.LobbyOptionState { Value = LobbyValue(value) };

			typeof(Game).GetField("OrderManager", BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, om);
			var world = CreateWorldWithoutRenderer(map, modData, om, noLua: true);
			var sonic = AppDomain.CurrentDomain.GetAssemblies().Select(x => x.GetType("OpenRA.Mods.D2k.Traits.SonicBlastRenderer")).FirstOrDefault(x => x != null);
			if (sonic != null)
			{
				var dict = typeof(World).GetField("TraitDict", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(world);
				dict.GetType().GetMethod("AddTrait").Invoke(dict, [world.WorldActor, System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(sonic)]);
			}

			om.World = world;
			LoadCompleteWithoutRenderer(world);
			om.StartGame();
			return world;
		}

		// The map's named actors (SpawnMapActors.Actors), e.g. "Actor0", "AtreidesConyard".
		public static Dictionary<string, Actor> MapActors(World world) =>
			(Dictionary<string, Actor>)((dynamic)world.WorldActor.TraitsImplementing<IWorldLoaded>()
				.First(t => t.GetType().Name == "SpawnMapActors")).Actors;

		// Every trait whose file reads Game.Renderer (grep), all decorations, overlays and renderers.
		static readonly string[] RendererOnlyActorTraits =
		[
			"CustomTerrainDebugOverlayInfo", "WithTextDecorationInfo", "WithNameTagDecorationInfo",
			"WithTextControlGroupDecorationInfo", "RenderDebugStateInfo", "PathFinderOverlayInfo",
			"ExitsDebugOverlayManagerInfo", "CellTriggerOverlayInfo", "SonicBlastRendererInfo",
			"HierarchicalPathFinderOverlayInfo", "WeatherOverlayInfo", "ChronoVortexRendererInfo", "ModelRendererInfo",
			"MenuPostProcessEffectInfo", "FlashPostProcessEffectInfo",
			"ShakeOnDeathInfo" // ScreenShaker (camera shake) reads the WorldRenderer's viewport; no sim effect
		];

		// IWorldLoaded hooks that only set up drawing (checked: TerrainSpriteLayer, palettes, widgets);
		// they get a null WorldRenderer and may fail. Any other hook failing is a harness error.
		// BuildableTerrainLayer keeps a null render layer: AddTile only marks the cell for TickRender
		// (never called here), so concrete works. shortcut: SmudgeLayer too; adding a smudge in the
		// sim would fail -- give it a stand-in layer when craters matter.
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

			// Refinery.ShowTicks only feeds the cash FloatingText (needs Game.Renderer's fonts); its
			// counters are not synced and draw nothing from SharedRandom.
			foreach (var info in map.Rules.Actors.Values)
				foreach (var t in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "RefineryInfo"))
					t.GetType().GetField("ShowTicks").SetValue(t, false);

			// GiveCashCrateAction.UseCashTick: the same FloatingText, after the cash is given.
			foreach (var info in map.Rules.Actors.Values)
				foreach (var t in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "GiveCashCrateActionInfo"))
					t.GetType().GetField("UseCashTick").SetValue(t, false);

			// Sellable.ShowTicks: the same FloatingText, after the refund (Sell.Tick).
			foreach (var info in map.Rules.Actors.Values)
				foreach (var t in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "SellableInfo"))
					t.GetType().GetField("ShowTicks").SetValue(t, false);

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

		// UserInterface.SetMissionText writes to INGAME_ROOT/MISSION_TEXT (the ingame chrome, which
		// needs a renderer; LoadWidgetAtGameStart resets Ui.Root and then fails): a bare container +
		// label stand in for it, (re)installed after each world-loaded hook; the harness reads it back.
		public static Widget MissionText;

		static void InstallMissionTextStandIn(ModData modData)
		{
			if (Ui.Root.GetOrNull("MISSION_TEXT") != null)
				return;
			var ingameRoot = Ui.Root.GetOrNull("INGAME_ROOT");
			if (ingameRoot == null)
				Ui.Root.AddChild(ingameRoot = new ContainerWidget { Id = "INGAME_ROOT" });
			MissionText ??= (Widget)Activator.CreateInstance(modData.ObjectCreator.FindType("LabelWidget"), modData);
			MissionText.Id = "MISSION_TEXT";
			ingameRoot.AddChild(MissionText);
		}

		// skirmish: every IWorldLoaded hook of the last LoadComplete: (name, SharedRandom draws before / after, next ActorID before / after).
		public static List<(string Name, int DrawsBefore, int DrawsAfter, uint IdBefore, uint IdAfter)> LoadHooks = [];

		static uint NextAid(World world) =>
			(uint)typeof(World).GetField("nextAID", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(world);

		// World.LoadComplete minus everything that needs a WorldRenderer (renderers, ScreenMap).
		static void LoadCompleteWithoutRenderer(World world)
		{
			LoadHooks = [];
			var handlers = world.WorldActor.TraitsImplementing<IWorldLoaded>()
				.Concat(world.Players.SelectMany(p => p.PlayerActor.TraitsImplementing<IWorldLoaded>()));
			// ScreenMap (mouse picking, effect culling; not synced) only needs ScreenPxPosition, which
			// reads TileSize and TileScale: a WorldRenderer shell with just those two set.
			var shell = (WorldRenderer)System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(typeof(WorldRenderer));
			typeof(WorldRenderer).GetField("TileSize").SetValue(shell, world.Map.Rules.TerrainInfo.TileSize);
			typeof(WorldRenderer).GetField("TileScale").SetValue(shell, world.Map.Grid.TileScale);
			world.ScreenMap.WorldLoaded(world, shell);

			// Camera.Position (CameraGlobal) moves WorldRenderer.Viewport: the mission script gets the shell
			// with a bare Viewport (only its worldRenderer set), so setting the camera is harmless and
			// changes nothing simulated. The native world records the request for its UI (SimWorld).
			var viewport = System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(typeof(Viewport));
			typeof(Viewport).GetField("worldRenderer", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(viewport, shell);
			typeof(WorldRenderer).GetField("<Viewport>k__BackingField", BindingFlags.Instance | BindingFlags.NonPublic).SetValue(shell, viewport);

			foreach (var h in handlers)
			{
				InstallMissionTextStandIn(Game.ModData);
				if (h == world.ScreenMap)
					continue;
				try
				{
					var before = world.SharedRandom.TotalCount;
					var nextId = NextAid(world);
					h.WorldLoaded(world, h.GetType().Name is "LuaScript" or "MapStartingLocations" ? shell : null); // MapStartingLocations: wr.Viewport.Center (skirmish)
					LoadHooks.Add((h.GetType().Name, before, world.SharedRandom.TotalCount, nextId, NextAid(world))); // skirmish: PackBuilder reads the draws / IDs before SpawnStartingUnits
					if (before != world.SharedRandom.TotalCount && Environment.GetEnvironmentVariable("WORLDHARNESS_RNGLOG") != null)
						Console.Error.WriteLine($"worldharness: {h.GetType().Name}.WorldLoaded drew SharedRandom {before} -> {world.SharedRandom.TotalCount}");
				}
				catch (NullReferenceException e) when (DrawOnlyHooks.Contains(h.GetType().Name))
				{
					Console.Error.WriteLine($"worldharness: skipped {h.GetType().Name}.WorldLoaded (needs a renderer): " +
						string.Join(" <- ", e.StackTrace.Split('\n').Take(3).Select(l => l.Trim().Split(" in ")[0])));
				}
			}

			InstallMissionTextStandIn(Game.ModData);

			// gaps-sim: World.RenderPlayer (DeveloperMode's DevVisibility / DevAll set it) only redraws the shroud: the skipped
			// ShroudRenderer.WorldLoaded left its handler unusable, and nothing else listens (no renderer here).
			typeof(World).GetField("RenderPlayerChanged", BindingFlags.Instance | BindingFlags.NonPublic)?.SetValue(world, null);
		}

	}
}
