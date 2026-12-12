// D2kMap -- real Dune 2000 content -> OPAK pack + expected frames (PORTING-WARPOS.md M3/M5).
//
//   PackBuilder d2kmap MAPDIR CONTENTDIR OUT.pack OUT.render            terrain pack (original palette)
//   PackBuilder d2kmap MAPDIR CONTENTDIR OUT.pack OUT.render banks      M5 scene pack: reads
//       OUT.pack.palette + OUT.pack.palette.map written by `PackBuilder/palette` (128-slot Ward
//       reduction + 8x16 per-player banks from the REAL PlayerColorRemap), remaps terrain and
//       sprite pixels into the reduced slots (ramp 240..255 kept; the ENGINE redirects them into
//       the actor's bank at blit time), adds 8 quads (one per bank) + one conyard.atreides frame
//       as SPR8 "s<N>" + "layout" SLA2 (u16 sprite, i16 x, i16 y, u8 player; 255 = no remap), and
//       writes the expected render: one 640x480 view, the world at scroll (100,50) + layout (placements in WORLD coordinates).
//
// Everything that decodes game data is upstream code: ImmutablePalette (PALETTE.BIN), R8Loader
// (indexed 32x32 terrain frames), MiniYaml (tileset templates), and map.bin read exactly like
// OpenRA.Game/Map/Map.cs (BinaryDataHeader + tiles). The tileset names .R16 images (true colour);
// the same frames exist indexed in the .R8 file of the same name (frame counts checked), which is
// what an 8-bit screen needs.
//
// Pack entries (OPAK v1, big-endian, see Program.cs):
//   "palette" PAL8  768 bytes RGB
//   "t<N>"    TIL8  u16 w, u16 h, pixels
//   "map"     D2KM  u16 cols, u16 rows, u16 tileW, u16 tileH, u16 tileCount, cols*rows u16 slot
//   "s<N>"    SPR8  u16 w, u16 h, i16 ox, i16 oy, w*h indexed pixels
//   "layout"  SLAY  u16 count, count * (u16 sprite, i16 x, i16 y)          [plain d2ksprites]
//   "layout"  SLA2  u16 count, count * (u16 sprite, i16 x, i16 y, u8 player)  [banks scene; x, y = top-left of the sprite in WORLD coordinates]
// Expected renders: two 640x480 frames (plain: scroll 0,0 and centred; banks: the world at scroll 100,50 with the sprites).
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.FileFormats;
using OpenRA.Graphics;
using OpenRA.Mods.D2k.SpriteLoaders;
using OpenRA.Primitives;

namespace OpenRA.PackBuilder
{
	static class D2kMap
	{
		const uint Version = 1;
		const uint TypePAL8 = 0x50414C38;
		const uint TypeTIL8 = 0x54494C38;
		const uint TypeD2KM = 0x44324B4D;
		const uint TypeSPR8 = 0x53505238;
		const uint TypeSLAY = 0x534C4159;
		const uint TypeSLA2 = 0x534C4132;
		const int ViewW = 640, ViewH = 480;

		// The sequences number DATA.R16 frames as patched to 1.06 (OpenRA requires the patch); the CD's
		// DATA.R8 (and CD DATA.R16) lack three blocks the patch inserted. Measured 2026-11-28 by aligning
		// the frame headers of the patch's DATA.R16 (SHA1 of the zip 86f3e468...) with the CD's DATA.R8:
		// equal up to 2518; patch-only 2518..2765, 3618..3622, 4264..4274.
		public static int R8Index(int r16)
		{
			if (r16 < 2518)
				return r16;
			if (r16 >= 2766 && r16 < 3618)
				return r16 - 248;
			if (r16 >= 3623 && r16 < 4264)
				return r16 - 253;
			if (r16 >= 4275)
				return r16 - 264;
			throw new InvalidDataException($"DATA.R16 frame {r16} exists only in the 1.06 patch (no indexed twin)");
		}

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, uint v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Be64(Stream s, ulong v) { Be32(s, (uint)(v >> 32)); Be32(s, (uint)v); }

		static int Fail(string msg)
		{
			Console.Error.WriteLine("d2kmap: " + msg);
			return 1;
		}

		static ISpriteFrame[] LoadR8(string contentDir, string file)
		{
			// OpenRA's own true-colour tiles (mods/d2k/bits/customtiles.r16) have no CD .R8 twin: their pixels are mapped
			// to the nearest PALETTE.BIN index (alpha 0: index 0), as the game draws the indexed tiles.
			var bits = Path.Combine("mods", "d2k", "bits", Path.ChangeExtension(file, ".r16").ToLowerInvariant());
			if (!File.Exists(Path.Combine(contentDir, file)) && File.Exists(bits))
				return IndexR16(contentDir, bits);
			using var s = File.OpenRead(Path.Combine(contentDir, file));
			if (!new R8Loader().TryParseSprite(s, file, out var f, out _))
				throw new InvalidDataException(file + ": not an R8 file");
			return f;
		}

		static ISpriteFrame[] IndexR16(string contentDir, string path)
		{
			ISpriteFrame[] frames;
			using (var s = File.OpenRead(path))
				if (!new R8Loader().TryParseSprite(s, path, out frames, out _))
					throw new InvalidDataException(path + ": not an R8 / R16 file");
			var rgb = LoadPaletteRgb(contentDir);
			var result = new ISpriteFrame[frames.Length];
			for (var n = 0; n < frames.Length; n++)
			{
				var f = (R8Loader.Frame)frames[n];
				if (f.Type == SpriteFrameType.Indexed8)
				{
					result[n] = f;
					continue;
				}

				var px = f.Size.Width * f.Size.Height;
				var data = new byte[px];
				for (var i = 0; i < px; i++)
				{
					int b = f.Data[4 * i], g = f.Data[4 * i + 1], r = f.Data[4 * i + 2], a = f.Data[4 * i + 3];
					if (a == 0)
						continue;
					var best = 1;
					var bestD = int.MaxValue;
					for (var k = 1; k < 256; k++)
					{
						int dr = rgb[3 * k] - r, dg = rgb[3 * k + 1] - g, db = rgb[3 * k + 2] - b;
						var d = dr * dr + dg * dg + db * db;
						if (d < bestD)
						{
							bestD = d;
							best = k;
						}
					}

					data[i] = (byte)best;
				}

				// get-only auto properties: their backing fields
				const System.Reflection.BindingFlags bf = System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic;
				typeof(R8Loader.Frame).GetField("<Data>k__BackingField", bf).SetValue(f, data);
				typeof(R8Loader.Frame).GetField("<Type>k__BackingField", bf).SetValue(f, SpriteFrameType.Indexed8);
				result[n] = f;
			}

			return result;
		}

		// PALETTE.BIN through upstream's palette loading (6-bit VGA values, high bits replicated).
		public static byte[] LoadPaletteRgb(string contentDir)
		{
			var rgb = new byte[768];
			using (var s = File.OpenRead(Path.Combine(contentDir, "PALETTE.BIN")))
			{
				var pal = new ImmutablePalette(s, [], []);
				for (var i = 0; i < 256; i++)
				{
					var c = pal[i];
					rgb[3 * i] = (byte)(c >> 16);
					rgb[3 * i + 1] = (byte)(c >> 8);
					rgb[3 * i + 2] = (byte)c;
				}
			}

			return rgb;
		}

		// map.yaml + map.bin + tileset templates + unique 32x32 tiles over the Bounds area
		// (identical for both variants; tiles keep ORIGINAL palette indices here).
		public static (byte[][] Tiles, int[] Cells, int BW, int BH) LoadTerrain(string mapDir, string contentDir)
		{
			var map = MiniYaml.FromStream(new MemoryStream(File.ReadAllBytes(Path.Combine(mapDir, "map.yaml"))), "map.yaml").ToList();
			string Value(string key) => map.First(n => n.Key == key).Value.Value;
			var size = Value("MapSize").Split(',').Select(int.Parse).ToArray();
			var bounds = Value("Bounds").Split(',').Select(int.Parse).ToArray();
			var tileset = Value("Tileset").ToLowerInvariant();
			var yaml = MiniYaml.FromStream(new MemoryStream(File.ReadAllBytes(Path.Combine("mods", "d2k", "tilesets", tileset + ".yaml"))), "tileset").ToList();
			var templates = new Dictionary<int, (string Image, int[] Frames)>();
			foreach (var n in yaml.First(x => x.Key == "Templates").Value.Nodes)
			{
				string F(string k) => n.Value.Nodes.FirstOrDefault(c => c.Key == k)?.Value.Value;
				var id = F("Id") != null ? int.Parse(F("Id")) : 0;
				var frames = F("Frames")?.Split(',').Select(x => int.Parse(x.Trim())).ToArray();
				templates[id] = (F("Images").Split(',')[0].Trim(), frames);
			}

			var width = size[0];
			var height = size[1];
			var tileInfo = new (ushort Tile, byte Index)[width, height];
			using (var s = File.OpenRead(Path.Combine(mapDir, "map.bin")))
			{
				var format = s.ReadUInt8();
				var w = s.ReadUInt16();
				var h = s.ReadUInt16();
				if (w != width || h != height)
					throw new InvalidDataException("map.bin size does not match map.yaml");
				uint tilesOffset;
				if (format == 1)
					tilesOffset = 5;
				else if (format == 2)
				{
					tilesOffset = s.ReadUInt32();
					s.ReadUInt32();
					s.ReadUInt32();
				}
				else
					throw new InvalidDataException("unknown map.bin format " + format);

				s.Position = tilesOffset;
				for (var i = 0; i < width; i++)
					for (var j = 0; j < height; j++)
					{
						var tile = s.ReadUInt16();
						var index = s.ReadUInt8();
						if (index == byte.MaxValue)
							index = (byte)(i % 4 + j % 4 * 4);
						tileInfo[i, j] = (tile, index);
					}
			}

			var bx = bounds[0]; var by = bounds[1]; var bw = bounds[2]; var bh = bounds[3];
			var slotData = new List<byte[]>();
			var cells = new int[bw * bh];
			var tileSlot = new Dictionary<(int, int), int>();
			var tilesetFrames = new Dictionary<string, ISpriteFrame[]>();
			for (var y = 0; y < bh; y++)
				for (var x = 0; x < bw; x++)
				{
					var (tile, index) = tileInfo[bx + x, by + y];
					if (!tileSlot.TryGetValue((tile, index), out var slot))
					{
						if (!templates.TryGetValue(tile, out var t) || (t.Frames != null && index >= t.Frames.Length))
							throw new InvalidDataException($"unsupported tile {tile}:{index} at {bx + x},{by + y}");
						var r8 = Path.ChangeExtension(t.Image, ".R8");
						if (!tilesetFrames.TryGetValue(r8, out var frames))
						{
							frames = LoadR8(contentDir, r8);
							tilesetFrames[r8] = frames;
						}

						var fr = frames[t.Frames != null ? t.Frames[index] : index];
						if (fr is not R8Loader.Frame f8 || f8.Type != SpriteFrameType.Indexed8 || f8.Size.Width != 32 || f8.Size.Height != 32)
							throw new InvalidDataException($"tile {tile}:{index} is not a 32x32 indexed frame");
						slot = slotData.Count;
						tileSlot[(tile, index)] = slot;
						slotData.Add(f8.Data);
					}

					cells[y * bw + x] = slot;
				}

			if (slotData.Count > 4096)
				throw new InvalidDataException($"{slotData.Count} unique tiles (limit 4096)");
			return (slotData.ToArray(), cells, bw, bh);
		}

		// "concreteart" CON1: u8 count, count * 32x32 palette indices -- the tiles of the D2kBuilding
		// concrete template (ConcreteTemplate, PickAny variants), as LoadTerrain reads terrain tiles.
		public static byte[] ConcreteArt(World world, string contentDir, byte[] indexMap)
		{
			var ids = world.Map.Rules.Actors.Values
				.SelectMany(a => a.TraitInfos<OpenRA.Traits.TraitInfo>().Where(t => t.GetType().Name == "D2kBuildingInfo"))
				.Select(t => (int)(ushort)((dynamic)t).ConcreteTemplate).Distinct().ToList();
			if (ids.Count != 1)
				throw new InvalidDataException("concrete: expected one D2kBuilding.ConcreteTemplate");
			var yaml = MiniYaml.FromStream(new MemoryStream(File.ReadAllBytes(Path.Combine("mods", "d2k", "tilesets",
				world.Map.Tileset.ToLowerInvariant() + ".yaml"))), "tileset").ToList();
			var node = yaml.First(x => x.Key == "Templates").Value.Nodes
				.First(n => n.Value.Nodes.FirstOrDefault(c => c.Key == "Id")?.Value.Value == ids[0].ToString());
			string F(string k) => node.Value.Nodes.FirstOrDefault(c => c.Key == k)?.Value.Value;
			if (F("PickAny")?.ToLowerInvariant() != "true")
				throw new InvalidDataException("concrete template is not PickAny (not supported)");
			var frames = LoadR8(contentDir, Path.ChangeExtension(F("Images").Split(',')[0].Trim(), ".R8"));
			var indices = F("Frames").Split(',').Select(x => int.Parse(x.Trim())).ToArray();
			using var ms = new MemoryStream();
			ms.WriteByte((byte)indices.Length);
			foreach (var i in indices)
			{
				if (frames[i] is not R8Loader.Frame f8 || f8.Type != SpriteFrameType.Indexed8 || f8.Size.Width != 32 || f8.Size.Height != 32)
					throw new InvalidDataException($"concrete tile frame {i} is not a 32x32 indexed frame");
				ms.Write(f8.Data.Select(p => indexMap[p]).ToArray());
			}

			return ms.ToArray();
		}

		// "radar" RDR1 (RadarWidget's colours, as OpenRA resolves them):
		//   u16 w, u16 h (map cells), w*h * (u8 left, u8 right) terrain colour pairs
		//   (Map.GetTerrainColorPair), u8 left, u8 right for resource cells (ResourceRenderer's
		//   TryGetTerrainColorPair: the resource terrain type's colour), u8 left, u8 right for
		//   concrete (BuildableTerrainLayer: the concrete tile's colour), u8 count + count * str: the
		//   actor types with ProvidesRadar. Colours are the nearest base palette slots.
		public static byte[] RadarArt(World world, byte[] palette)
		{
			byte Near(Color c)
			{
				int best = 1, bestDistance = int.MaxValue;
				for (var i = 1; i < 128; i++)
				{
					int dr = palette[3 * i] - c.R, dg = palette[3 * i + 1] - c.G, db = palette[3 * i + 2] - c.B;
					var d = dr * dr + dg * dg + db * db;
					if (d < bestDistance)
					{
						best = i;
						bestDistance = d;
					}
				}

				return (byte)best;
			}

			var map = world.Map;
			using var ms = new MemoryStream();
			Be16(ms, map.MapSize.Width);
			Be16(ms, map.MapSize.Height);
			for (var y = 0; y < map.MapSize.Height; y++)
				for (var x = 0; x < map.MapSize.Width; x++)
				{
					// shortcut: the colours drawn once here; OpenRA picks them with Game.CosmeticRandom too.
					var (l, r) = map.GetTerrainColorPair(new MPos(x, y));
					ms.WriteByte(Near(l));
					ms.WriteByte(Near(r));
				}

			var terrain = map.Rules.TerrainInfo;
			dynamic layer = world.WorldActor.Info.TraitInfos<OpenRA.Traits.TraitInfo>().First(t => t.GetType().Name == "ResourceLayerInfo" || t.GetType().Name == "D2kResourceLayerInfo");
			var resourceTerrain = ((System.Collections.IDictionary)layer.ResourceTypes).Values.Cast<dynamic>().Select(t => (string)t.TerrainType).First();
			var rc = terrain.TerrainTypes[terrain.GetTerrainIndex(resourceTerrain)].Color;
			ms.WriteByte(Near(rc));
			ms.WriteByte(Near(rc));
			var concreteId = world.Map.Rules.Actors.Values
				.SelectMany(a => a.TraitInfos<OpenRA.Traits.TraitInfo>().Where(t => t.GetType().Name == "D2kBuildingInfo"))
				.Select(t => (ushort)((dynamic)t).ConcreteTemplate).First();
			var concreteTile = terrain.GetTerrainInfo(new TerrainTile(concreteId, 0));
			ms.WriteByte(Near(concreteTile.MinColor));
			ms.WriteByte(Near(concreteTile.MaxColor));
			var radarTypes = map.Rules.Actors.Values.Where(a => a.TraitInfos<OpenRA.Traits.TraitInfo>().Any(t => t.GetType().Name == "ProvidesRadarInfo"))
				.Select(a => a.Name).ToList();
			ms.WriteByte((byte)radarTypes.Count);
			foreach (var t in radarTypes)
			{
				var b = Encoding.ASCII.GetBytes(t);
				ms.WriteByte((byte)b.Length);
				ms.Write(b);
			}

			return ms.ToArray();
		}

		public static void WritePackPublic(string outPack, List<(string Name, uint Type, byte[] Data)> entries) => WritePack(outPack, entries);

		static void WritePack(string outPack, List<(string Name, uint Type, byte[] Data)> entries)
		{
			using var o = new FileStream(outPack, FileMode.Create, FileAccess.Write);
			o.Write("OPAK"u8);
			Be32(o, Version);
			Be32(o, (uint)entries.Count);
			var cursor = 12UL + (ulong)entries.Sum(e => 4 + e.Name.Length + 4 + 8 + 8);
			foreach (var e in entries)
			{
				Be32(o, (uint)e.Name.Length);
				o.Write(Encoding.ASCII.GetBytes(e.Name));
				Be32(o, e.Type);
				Be64(o, cursor);
				Be64(o, (ulong)e.Data.Length);
				cursor += (ulong)e.Data.Length;
			}

			foreach (var e in entries)
				o.Write(e.Data, 0, e.Data.Length);
		}

		static void DrawTerrain(byte[] fb, byte[][] tiles, int[] cells, int bw, int bh, int sx, int sy)
		{
			var worldW = bw * 32;
			var worldH = bh * 32;
			for (var y = 0; y < ViewH; y++)
				for (var x = 0; x < ViewW; x++)
				{
					var wx = x + sx;
					var wy = y + sy;
					if (wx >= worldW || wy >= worldH)
						continue;
					fb[y * ViewW + x] = tiles[cells[(wy / 32) * bw + wx / 32]][(wy % 32) * 32 + wx % 32];
				}
		}

		public static int Run(string mapDir, string contentDir, string outPack, string outRender)
		{
			byte[][] tiles;
			int[] cells;
			int bw, bh;
			byte[] palRgb;
			try
			{
				palRgb = LoadPaletteRgb(contentDir);
				(tiles, cells, bw, bh) = LoadTerrain(mapDir, contentDir);
			}
			catch (Exception e)
			{
				return Fail(e.Message);
			}

			var entries = new List<(string Name, uint Type, byte[] Data)> { ("palette", TypePAL8, palRgb) };
			for (var i = 0; i < tiles.Length; i++)
			{
				using var ms = new MemoryStream();
				Be16(ms, 32); Be16(ms, 32);
				ms.Write(tiles[i], 0, tiles[i].Length);
				entries.Add(("t" + i, TypeTIL8, ms.ToArray()));
			}

			using (var ms = new MemoryStream())
			{
				Be16(ms, bw); Be16(ms, bh); Be16(ms, 32); Be16(ms, 32); Be16(ms, tiles.Length);
				foreach (var c in cells)
					Be16(ms, c);
				entries.Add(("map", TypeD2KM, ms.ToArray()));
			}

			WritePack(outPack, entries);

			// expected: two views (scroll 0,0 and centred), index 0 = uncovered background
			using (var o = new FileStream(outRender, FileMode.Create, FileAccess.Write))
			{
				var worldW = bw * 32;
				var worldH = bh * 32;
				foreach (var (sx, sy) in new[] { (0, 0), (Math.Max(0, (worldW - ViewW) / 2), Math.Max(0, (worldH - ViewH) / 2)) })
				{
					var fb = new byte[ViewW * ViewH];
					DrawTerrain(fb, tiles, cells, bw, bh, sx, sy);
					o.Write(fb, 0, fb.Length);
				}
			}

			Console.WriteLine($"d2kmap: {bw}x{bh} cells, {tiles.Length} unique tiles, pack {new FileInfo(outPack).Length} bytes");
			return 0;
		}

		// ---- M5 scene (`d2kmap ... banks`, palette from PackBuilder/palette output) ----
		// mission: the map's actors from the real rules (D2kMission, needs supportDir).
		public static int RunBanks(string mapDir, string contentDir, string outPack, string outRender, bool mission = false,
			string supportDir = null)
		{
			var palFile = Path.ChangeExtension(outPack, ".palette");
			var mapFile = palFile + ".map";
			if (!File.Exists(palFile) || !File.Exists(mapFile))
				return Fail($"missing {palFile} / {mapFile} -- run PackBuilder/palette first");
			var palette = File.ReadAllBytes(palFile);
			var indexMap = File.ReadAllBytes(mapFile);

			byte[][] tiles;
			int[] cells;
			int bw, bh;
			try
			{
				(tiles, cells, bw, bh) = LoadTerrain(mapDir, contentDir);
			}
			catch (Exception e)
			{
				return Fail(e.Message);
			}

			// remap terrain pixels into reduced slots (ramp 240..255 untouched: never in terrain,
			// but guard anyway)
			for (var t = 0; t < tiles.Length; t++)
				for (var i = 0; i < tiles[t].Length; i++)
					tiles[t][i] = indexMap[tiles[t][i]];

			// sprites: 8 quads (one per bank) + the conyard part; non-ramp pixels remapped
			var data = LoadR8(contentDir, "DATA.R8");
			var sprites = new List<byte[]>();
			var spriteDims = new List<(int W, int H)>();
			var spriteOffsets = new List<(int X, int Y)>(); // non-zero only for sprites drawn relative to an actor
			var imageEntries = new List<(string Name, uint Type, byte[] Data)>();
			World world = null;
			var layout = new List<(int Sprite, int X, int Y, int Player)>();
			ModData modData = null;
			if (mission)
			{
				try
				{
					modData = D2kProbe.LoadModData(supportDir);
					D2kMission.Layout(modData, mapDir, indexMap, sprites, spriteDims, layout);
					while (spriteOffsets.Count < sprites.Count)
						spriteOffsets.Add((0, 0));
					// ai-economy: PACKBUILDER_LOBBY="bot:Multi1=omnius,seed=5" gives the world the lobby the order file's
					// "lobby bot:Multi1 omnius" lines give the C# harness (same keys, "key=value" pairs separated by commas).
					var lobbyEnv = Environment.GetEnvironmentVariable("PACKBUILDER_LOBBY");
					var lobbyOptions = lobbyEnv?.Split(',', StringSplitOptions.RemoveEmptyEntries).Select(s => s.Split('=')).ToDictionary(s => s[0], s => s[1]);
					world = WorldHarness.HeadlessWorld.Create(modData, mapDir, noLua: true, out _, lobbyOptions);
					var spriteMap = D2kProbe.LoadMap(modData, mapDir);
					spriteMap.Sequences.LoadSprites();
					D2kImages.Add(world, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, imageEntries);
					D2kShroudArt.Add(world, spriteMap, LoadPaletteRgb(contentDir), imageEntries);
					D2kImages.AddSpice(world, spriteMap, indexMap, palette, imageEntries);
					D2kChromeArt.Add(world, spriteMap, indexMap, palette, imageEntries);
					D2kEffectArt.Add(world, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, imageEntries); // package B
					imageEntries.Add(("concreteart", 0x434F4E31, ConcreteArt(world, contentDir, indexMap)));
					imageEntries.Add(("radar", 0x52445231, RadarArt(world, palette)));
				}
				catch (Exception e)
				{
					return Fail(e.ToString());
				}
			}

			for (var p = 0; !mission && p < 8; p++)
			{
				if (data[1667 + p * 4] is not R8Loader.Frame q || q.Type != SpriteFrameType.Indexed8)
					return Fail($"quad facing {p} is not an indexed frame");
				var px = new byte[q.Data.Length];
				for (var i = 0; i < px.Length; i++)
					px[i] = indexMap[q.Data[i]];
				layout.Add((sprites.Count, 40 + p * 74, 430, p));
				sprites.Add(px);
				spriteDims.Add((q.Size.Width, q.Size.Height));
			}

			if (data[R8Index(2807)] is not R8Loader.Frame cy || cy.Type != SpriteFrameType.Indexed8)
				return Fail("conyard frame is not an indexed frame");
			if (!mission)
			{
				var px = new byte[cy.Data.Length];
				for (var i = 0; i < px.Length; i++)
					px[i] = indexMap[cy.Data[i]];
				layout.Add((sprites.Count, 330, 200, 255));
				sprites.Add(px);
				spriteDims.Add((cy.Size.Width, cy.Size.Height));
			}

			var entries = new List<(string Name, uint Type, byte[] Data)> { ("palette", TypePAL8, palette) };
			for (var i = 0; i < tiles.Length; i++)
			{
				using var ms = new MemoryStream();
				Be16(ms, 32); Be16(ms, 32);
				ms.Write(tiles[i], 0, tiles[i].Length);
				entries.Add(("t" + i, TypeTIL8, ms.ToArray()));
			}

			for (var i = 0; i < sprites.Count; i++)
			{
				using var ms = new MemoryStream();
				var (ox, oy) = i < spriteOffsets.Count ? spriteOffsets[i] : (0, 0);
				Be16(ms, spriteDims[i].W); Be16(ms, spriteDims[i].H); Be16(ms, ox); Be16(ms, oy);
				ms.Write(sprites[i], 0, sprites[i].Length);
				entries.Add(("s" + i, TypeSPR8, ms.ToArray()));
			}

			using (var ms = new MemoryStream())
			{
				Be16(ms, layout.Count);
				foreach (var (sp, x, y, pl) in layout)
				{
					Be16(ms, sp); Be16(ms, x); Be16(ms, y);
					ms.WriteByte((byte)pl);
				}

				entries.Add(("layout", TypeSLA2, ms.ToArray()));
			}

			using (var ms = new MemoryStream())
			{
				Be16(ms, bw); Be16(ms, bh); Be16(ms, 32); Be16(ms, 32); Be16(ms, tiles.Length);
				foreach (var c in cells)
					Be16(ms, c);
				entries.Add(("map", TypeD2KM, ms.ToArray()));
			}

			if (mission)
			{
				try
				{
					D2kCursors.Add(entries, contentDir, palette);
					D2kWorld.Export(world, entries);
					entries.AddRange(imageEntries);
					D2kSounds.Add(modData, world, entries);
				}
				catch (Exception e)
				{
					return Fail(e.ToString());
				}
			}

			WritePack(outPack, entries);

			// expected: the world at scroll (100,50): terrain, then the layout (ramp -> bank redirect)
			var fb = new byte[ViewW * ViewH];
			DrawTerrain(fb, tiles, cells, bw, bh, 100, 50);
			foreach (var (sp, x, y, player) in layout)
			{
				var (w, h) = spriteDims[sp];
				var pix = sprites[sp];
				for (var yy = 0; yy < h; yy++)
					for (var xx = 0; xx < w; xx++)
					{
						var p2 = pix[yy * w + xx];
						var dx = x - 100 + xx; // world -> view at scroll (100,50)
						var dy = y - 50 + yy;
						if (p2 == 0 || dx < 0 || dy < 0 || dx >= ViewW || dy >= ViewH)
							continue;
						if (player != 255 && p2 >= 240)
							p2 = (byte)(128 + player * 16 + (p2 - 240));
						fb[dy * ViewW + dx] = p2;
					}
			}

			File.WriteAllBytes(outRender, fb);
			Console.WriteLine($"d2kmap {(mission ? "mission" : "banks")}: {bw}x{bh} cells, {tiles.Length} tiles, {sprites.Count} sprites, pack {new FileInfo(outPack).Length} bytes");
			return 0;
		}
	}
}
