// D2kImages -- the sprites the game draws for each actor of the mission's world, by facing.
//
// For every actor at tick 0 that renders (RenderSprites + a body trait): its image
// (RenderSprites.GetImage(actor), e.g. "conyard.atreides") and body sequence (D2kMission's
// idle/stand choice), and for each of the sequence's facings k the sprite
// SequenceSet.GetSprite(0, WAngle(k * 1024 / facings)), read from OpenRA's own sheet. The sprite's
// SPR8 offset is its top-left corner relative to the actor's screen position, as OpenRA draws it
// (SpriteRenderable: position + sprite offset - size / 2).
//
// "img.<image>"  IMG1  u16 facings, facings * u16 sprite index ("s<N>")
// "actimg"       AIM1  str local player (World.LocalPlayer), u16 count, count * (u32 actor ID, str image)
//                      (str = u8 length + ASCII)
// "typeimg"      TIM1  u16 count, count * (str actor type, str image): the types the economy can
//                      create at runtime (D2kEconomy.Templates), images as their owner faction gets them
// "icon.<type>"  ICN1  u16 w, u16 h, w*h palette indices: the production icon (Buildable.Icon)
// "bib.<type>"   BIB1  WithBuildingBib (OpenRA.Mods.Cnc/Traits/Render/WithBuildingBib.cs), see BibArt
// "ovl.<type>"   OVL1  WithIdleOverlay (OpenRA.Mods.Common/Traits/Render/WithIdleOverlay.cs), see OverlayArt
// "bld.<image>"  BLD1  make / damaged / overlay art of a building image (package A), see D2kBuildingArt.cs
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Graphics;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kImages
	{
		const uint TypeIMG1 = 0x494D4731;
		const uint TypeAIM1 = 0x41494D31;
		const uint TypeTIM1 = 0x54494D31;
		const uint TypeICN1 = 0x49434E31;
		const uint TypeSPC1 = 0x53504331;
		const uint TypeDTH1 = 0x44544831;
		const uint TypeCLK1 = 0x434C4B31;
		const uint TypeBIB1 = 0x42494231;
		const uint TypeOVL1 = 0x4F564C31;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		// Sprites are read from a map whose sequences were loaded just before: once the world has
		// loaded its other art (smudges, terrain), OpenRA reuses sheet buffers and the pixels change.
		public static void Add(World world, Map spriteMap, byte[] indexMap, byte[] palette, List<byte[]> sprites,
			List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var spriteOf = D2kSkirmish.SharedSpriteOf ?? new Dictionary<Sprite, int>(); // skirmish: one set of sprites for all faction passes
			var images = new Dictionary<string, byte[]>();

			// IMG1 for an image's body sequence: its sprites by facing (new ones appended to the pack).
			// key: the pack name ("img.<key>"), the image by default. frames: the sequence's frames
			// instead of its facings (WithWallSpriteBody: frame = the connection mask).
			bool AddImage(string image, string sequence, bool allowRgba = false, string key = null, bool frames = false)
			{
				key ??= image;
				if (images.ContainsKey(key))
					return true;
				var seq = spriteMap.Sequences.GetSequence(image, sequence);
				var n = frames ? seq.Length : seq.Facings;
				Sprite SpriteAt(int k) => frames ? seq.GetSprite(k) : seq.GetSprite(0, new WAngle(k * 1024 / seq.Facings));
				for (var k = 0; k < n; k++)
					if (!allowRgba && SpriteAt(k).Sheet.Type != SheetType.Indexed)
						return false;
				using var ms = new MemoryStream();
				Be16(ms, n);
				for (var k = 0; k < n; k++)
				{
					var s = SpriteAt(k);
					if (!spriteOf.TryGetValue(s, out var index))
					{
						index = sprites.Count;
						spriteOf[s] = index;
						// RGBA art (DATA.R16 16-bit frames: the sandworm) takes the nearest base slots.
						sprites.Add(s.Sheet.Type == SheetType.Indexed ? D2kMission.Pixels(s).Select(p => indexMap[p]).ToArray()
							: Icon(s, indexMap, palette).Skip(4).ToArray());
						spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
						spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
					}

					Be16(ms, index);
				}

				images[key] = ms.ToArray();
				return true;
			}

			static bool Has(ActorInfo info, string traitInfo) => info.TraitInfos<TraitInfo>().Any(t => t.GetType().Name == traitInfo);

			// Turreted actors: the WithSpriteTurret art as "img.<image>^turret", typeimg "<type>^turret".
			// shortcut: the default "turret" sequence and no Turreted.Offset (0 for the 04 tanks).
			var turrets = new List<(string Type, string Image)>();
			void AddTurret(ActorInfo info, string image, string type)
			{
				if (!Has(info, "WithSpriteTurretInfo") || turrets.Any(t => t.Type == type)
					|| !spriteMap.Sequences.HasSequence(image, "turret"))
					return;
				if (AddImage(image, "turret", false, image + "^turret"))
					turrets.Add((type, image + "^turret"));
			}

			using var actorImages = new MemoryStream();
			var actors = world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null && !D2kSkirmish.Excluded(a)).OrderBy(a => a.ActorID).ToList();
			var count = 0;
			using var list = new MemoryStream();
			foreach (var a in actors)
			{
				dynamic render = a.TraitsImplementing<IRender>().FirstOrDefault(t => t.GetType().Name == "RenderSprites");
				var sequence = D2kMission.IdleSequence(a.Info);
				if (render == null || sequence == null)
					continue;
				var image = (string)render.GetImage(a);
				// RGBA map actors (harvester.debris, crates): nearest base slots, like the sandworm.
				if (!AddImage(image, sequence, true, null, Has(a.Info, "WithWallSpriteBodyInfo")))
					throw new InvalidDataException($"{image} {sequence}: sprite not indexed");
				AddTurret(a.Info, image, a.Info.Name);
				var b = BitConverter.GetBytes(a.ActorID);
				list.Write([b[3], b[2], b[1], b[0]]);
				var name = Encoding.ASCII.GetBytes(image);
				list.WriteByte((byte)name.Length);
				list.Write(name);
				count++;
			}

			// The types the economy can create at runtime (D2kEconomy.Templates): their image, as
			// RenderSpritesInfo.GetImage(info, owner faction) resolves it, and for buildable ones the
			// production icon (Buildable.Icon of that image, ProductionPaletteWidget).
			var player = world.Players.First(p => p.PlayerReference.Playable);
			var faction = D2kSkirmish.ArtFaction ?? player.Faction.InternalName;
			using var typeImages = new MemoryStream();
			var typeCount = 0;
			var icons = 0;
			var templateTypes = D2kEconomy.Templates(world);
			D2kEconomy.AddHusks(world, templateTypes); // the husks killed units leave (D2kUnits)
			Console.WriteLine($"  images: runtime types {string.Join(", ", templateTypes)}");
			foreach (var type in templateTypes)
			{
				var info = world.Map.Rules.Actors[type];
				dynamic rsi = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
				dynamic bloom = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "SpiceBloomInfo");
				if (rsi != null && bloom != null)
				{
					// SpiceBloom renders its own growth sequences (GrowthSequences) by stage: one image
					// per stage, "<image>@<stage>" (SimWorld::BloomStage picks it).
					var bimage = (string)rsi.GetImage(info, faction);
					var stages = ((IEnumerable<string>)bloom.GrowthSequences).ToList();
					for (var k = 0; k < stages.Count; k++)
						if (AddImage(bimage, stages[k], true, bimage + "@" + k))
						{
							Str(typeImages, type + "@" + k);
							Str(typeImages, bimage + "@" + k);
							typeCount++;
						}

					continue;
				}

				var sequence = D2kMission.IdleSequence(info);
				if (rsi == null || sequence == null)
					continue;
				var image = (string)rsi.GetImage(info, faction);
				// shortcut: RGBA bodies are accepted for unowned (Creeps) art only -- the sandworm; player art
				// must be indexed to keep its colour remap.
				AddTurret(info, image, type);
				if (AddImage(image, sequence, info.TraitInfoOrDefault<RequiresSpecificOwnersInfo>() != null, null,
					Has(info, "WithWallSpriteBodyInfo")))
				{
					Str(typeImages, type);
					Str(typeImages, image);
					typeCount++;
				}
				else
					// shortcut: RGBA bodies (concrete's preview; placed concrete is BuildableTerrainLayer
					// art) get no image; the game draws nothing for them.
					Console.WriteLine($"  images: {type} ({image} {sequence}) is not indexed art, skipped");
				var bi = info.TraitInfoOrDefault<BuildableInfo>();
				if (bi != null && spriteMap.Sequences.HasSequence(image, bi.Icon))
				{
					entries.Add(("icon." + type, TypeICN1, Icon(spriteMap.Sequences.GetSequence(image, bi.Icon).GetSprite(0), indexMap, palette)));
					icons++;
				}
			}

			// Death art per type (initial actors and runtime types): "death.<type>" DTH1, see DeathArt.
			var deathTypes = actors.Select(a => a.Info.Name).Concat(templateTypes).Distinct().ToList();
			var deaths = 0;
			foreach (var type in deathTypes)
			{
				var data = DeathArt(world, world.Map.Rules.Actors[type], faction, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf);
				if (data != null)
				{
					entries.Add(("death." + type, TypeDTH1, data));
					deaths++;
				}
			}

			Console.WriteLine($"  death art: {deaths} types");
			var bibs = 0;
			foreach (var type in deathTypes)
			{
				var data = BibArt(world, world.Map.Rules.Actors[type], faction, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf);
				if (data != null)
				{
					entries.Add(("bib." + type, TypeBIB1, data));
					bibs++;
				}
			}

			Console.WriteLine($"  bibs: {bibs} types");
			var overlays = 0;
			foreach (var type in deathTypes)
			{
				var data = OverlayArt(world.Map.Rules.Actors[type], faction, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf);
				if (data != null)
				{
					entries.Add(("ovl." + type, TypeOVL1, data));
					overlays++;
				}
			}

			Console.WriteLine($"  idle overlays: {overlays} types");
			D2kBuildingArt.Add(world, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf, actors, templateTypes, faction, entries); // package A
			D2kUnitArt.Add(deathTypes, world, faction, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf, entries); // package C
			entries.Add(("clockart", TypeCLK1, ClockArt(spriteMap)));
			foreach (var (image, data) in images)
				entries.Add(("img." + image, TypeIMG1, data));
			var local = Encoding.ASCII.GetBytes(world.LocalPlayer?.InternalName ?? "");
			actorImages.WriteByte((byte)local.Length);
			actorImages.Write(local);
			Be16(actorImages, count);
			list.Position = 0;
			list.CopyTo(actorImages);
			entries.Add(("actimg", TypeAIM1, actorImages.ToArray()));
			foreach (var (type, image) in turrets)
			{
				Str(typeImages, type + "^turret");
				Str(typeImages, image);
				typeCount++;
			}

			using var tim = new MemoryStream();
			Be16(tim, typeCount);
			typeImages.Position = 0;
			typeImages.CopyTo(tim);
			entries.Add(("typeimg", TypeTIM1, tim.ToArray()));
			Console.WriteLine($"  images: {images.Count} ({string.Join(", ", images.Keys)}) for {count} actors and {typeCount} types; {icons} icons");
		}

		// "death.<type>" DTH1: u8 kind; kind 1 = WithDeathAnimation (player palette): u8 count, count *
		// (str damage type, u16 tick ms, u8 frames, frames * u16 sprite) in DeathTypes order; kind 2 =
		// FireWarheadsOnDeath's CreateEffect explosion (effect palette): the same, damage type "".
		// Frames are the sequence at facing 0, as the death Animation plays it.
		static byte[] DeathArt(World world, ActorInfo info, string faction, Map spriteMap, byte[] indexMap, byte[] palette,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf)
		{
			int SpriteIndex(Sprite s)
			{
				if (spriteOf.TryGetValue(s, out var index))
					return index;
				index = sprites.Count;
				spriteOf[s] = index;
				// RGBA effect frames go through the nearest-colour conversion (Icon); indexed ones are remapped.
				var px = Icon(s, indexMap, palette);
				sprites.Add(px.Skip(4).ToArray());
				spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
				spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
				return index;
			}

			void Sequence(MemoryStream ms, string image, string name, string damageType)
			{
				var seq = spriteMap.Sequences.GetSequence(image, name);
				Str(ms, damageType);
				Be16(ms, seq.Tick);
				ms.WriteByte((byte)seq.Length);
				for (var f = 0; f < seq.Length; f++)
					Be16(ms, SpriteIndex(seq.GetSprite(f, WAngle.Zero)));
			}

			dynamic rsi = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
			dynamic wda = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "WithDeathAnimationInfo");
			using var ms = new MemoryStream();
			if (rsi != null && wda != null)
			{
				var image = (string)rsi.GetImage(info, faction);
				var types = ((System.Collections.IEnumerable)wda.DeathTypes).Cast<dynamic>().ToList();
				ms.WriteByte(1);
				ms.WriteByte((byte)types.Count);
				foreach (var kv in types)
				{
					var suffixes = ((IEnumerable<string>)kv.Value).ToList();
					if (suffixes.Count != 1)
						throw new InvalidDataException($"{info.Name}: death type {kv.Key} with several sequences (SharedRandom draw) not supported");
					Sequence(ms, image, (string)wda.DeathSequence + suffixes[0], (string)kv.Key);
				}

				return ms.ToArray();
			}

			dynamic fwd = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "FireWarheadsOnDeathInfo");
			if (fwd == null)
				return null;
			var weapon = world.Map.Rules.Weapons[((string)fwd.Weapon).ToLowerInvariant()];
			dynamic effect = weapon.Warheads.Cast<dynamic>().FirstOrDefault(w => w.GetType().Name == "CreateEffectWarhead");
			if (effect == null)
				return null;
			var explosions = ((IEnumerable<string>)effect.Explosions).ToList();
			if (explosions.Count == 0)
				return null;
			ms.WriteByte(2);
			ms.WriteByte(1);
			// shortcut: CreateEffectWarhead picks among several Explosions with World.LocalRandom; the first.
			Sequence(ms, (string)effect.Image, explosions[0], "");
			return ms.ToArray();
		}

		// "bib.<type>" BIB1, WithBuildingBib.AddedToWorld (OpenRA.Mods.Cnc/Traits/Render/WithBuildingBib.cs):
		// rows (HasMinibib ? 1 : 2) * Building.Dimensions.X cells under the bottom of the footprint, cell i at
		// CVec(i % width, i / width + Dimensions.Y - rows), frame i of the "bib" sequence, or of "bib-<terrain>"
		// when the image has one for the cell's terrain type (D2k: bib-Concrete). Terrain palette (no remap).
		//   u8 cells, cells * (u8 cell dx, u8 cell dy, i16 offset x, i16 offset y [world units: the cell's
		//   centre - the actor's centre, i.e. CenterOfCell(cell) - CenterOfCell(location) - CenterOffset]),
		//   u8 variants, variants * (str terrain type ("" = the default "bib"), cells * u16 sprite)
		static byte[] BibArt(World world, ActorInfo info, string faction, Map spriteMap, byte[] indexMap, byte[] palette,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf)
		{
			dynamic bib = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "WithBuildingBibInfo");
			dynamic rsi = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
			var bi = info.TraitInfoOrDefault<BuildingInfo>();
			if (bib == null || rsi == null || bi == null)
				return null;
			var image = (string)rsi.GetImage(info, faction);
			var sequence = (string)bib.Sequence;
			if (!spriteMap.Sequences.HasSequence(image, sequence))
				throw new InvalidDataException($"{info.Name}: bib sequence {image}.{sequence} missing");
			var rows = (bool)bib.HasMinibib ? 1 : 2;
			var width = bi.Dimensions.X;
			var bibOffset = bi.Dimensions.Y - rows;
			var centerOffset = bi.CenterOffset(world);
			var cells = rows * width;
			if (cells > 255 || bibOffset < 0 || bibOffset + rows > 255)
				throw new InvalidDataException($"{info.Name}: bib footprint out of range");
			using var ms = new MemoryStream();
			ms.WriteByte((byte)cells);
			for (var i = 0; i < cells; i++)
			{
				var cx = i % width;
				var cy = i / width + bibOffset;
				ms.WriteByte((byte)cx);
				ms.WriteByte((byte)cy);
				Be16(ms, cx * 1024 - centerOffset.X);
				Be16(ms, cy * 1024 - centerOffset.Y);
			}

			// The terrain-specific variants the image has (any terrain type of the tileset).
			var variants = new List<(string Terrain, string Sequence)> { ("", sequence) };
			foreach (var t in world.Map.Rules.TerrainInfo.TerrainTypes)
				if (spriteMap.Sequences.HasSequence(image, sequence + "-" + t.Type))
					variants.Add((t.Type, sequence + "-" + t.Type));
			ms.WriteByte((byte)variants.Count);
			foreach (var (terrain, name) in variants)
			{
				var seq = spriteMap.Sequences.GetSequence(image, name);
				if (seq.Length < cells)
					throw new InvalidDataException($"{info.Name}: {image}.{name} has {seq.Length} frames for {cells} bib cells");
				Str(ms, terrain);
				for (var i = 0; i < cells; i++)
				{
					var s = seq.GetSprite(i);
					if (!spriteOf.TryGetValue(s, out var index))
					{
						index = sprites.Count;
						spriteOf[s] = index;
						sprites.Add(Icon(s, indexMap, palette).Skip(4).ToArray());
						spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
						spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
					}

					Be16(ms, index);
				}
			}

			return ms.ToArray();
		}

		// "ovl.<type>" OVL1, WithIdleOverlay (OpenRA.Mods.Common/Traits/Render/WithIdleOverlay.cs): the overlays
		// drawn over the body (ZOffset +1) with the actor's (player) palette, playing their Sequence repeatedly
		// (RenderSprites.NormalizeSequence: the "critical-" / "damaged-" / "scratched-" / "scuffed-" variant
		// once the damage state reaches it).
		//   u8 count; per overlay: u8 flags (1: RequiresCondition !build-incomplete, 2: !severe-damaged
		//   [GrantConditionOnDamageState, Heavy | Critical], 4: PauseOnCondition disabled [^DisableOnLowPower]),
		//   u16 tick ms, u8 variants; per variant u8 damage state (DamageState bit, 0 = the plain sequence,
		//   variants in NormalizeSequence order with the plain one last), u8 frames, frames * u16 sprite
		// Only the condition terms above are understood; overlays needing others (husk fire, thumper,
		// saboteur, devastator) are left out with a note, as are StartSequence, Image, Offset != 0.
		static byte[] OverlayArt(ActorInfo info, string faction, Map spriteMap, byte[] indexMap, byte[] palette,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf)
		{
			dynamic rsi = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
			var all = info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "WithIdleOverlayInfo").Cast<dynamic>().ToList();
			if (rsi == null || all.Count == 0)
				return null;
			var image = (string)rsi.GetImage(info, faction);
			using var ms = new MemoryStream();
			var count = 0;
			using var body = new MemoryStream();
			foreach (var o in all)
			{
				var flags = 0;
				var ok = true;
				var requires = o.RequiresCondition == null ? "" : (string)o.RequiresCondition.Expression;
				foreach (var raw in requires.Split("&&", StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
				{
					if (raw == "!build-incomplete")
						flags |= 1;
					else if (raw == "!severe-damaged")
						flags |= 2;
					else
						ok = false;
				}

				var pause = o.PauseOnCondition == null ? "" : (string)o.PauseOnCondition.Expression;
				if (pause == "disabled")
					flags |= 4;
				else if (pause != "")
					ok = false;
				if (!(bool)o.EnabledByDefault || o.StartSequence != null || o.Image != null || ((WVec)o.Offset) != WVec.Zero)
					ok = false;
				var sequence = (string)o.Sequence;
				if (!ok || !spriteMap.Sequences.HasSequence(image, sequence))
				{
					Console.WriteLine($"  overlays: {info.Name} {sequence} (RequiresCondition '{requires}', PauseOnCondition '{pause}') not supported, left out");
					continue;
				}

				var variants = new List<(int State, string Name)>();
				foreach (var (state, prefix) in new[] { (16, "critical-"), (8, "damaged-"), (4, "scratched-"), (2, "scuffed-") })
					if (spriteMap.Sequences.HasSequence(image, prefix + sequence))
						variants.Add((state, prefix + sequence));
				variants.Add((0, sequence));
				var tick = spriteMap.Sequences.GetSequence(image, sequence).Tick;
				body.WriteByte((byte)flags);
				Be16(body, tick);
				body.WriteByte((byte)variants.Count);
				foreach (var (state, name) in variants)
				{
					var seq = spriteMap.Sequences.GetSequence(image, name);
					if (seq.Length > 255)
						throw new InvalidDataException($"{info.Name}: overlay {image}.{name} too long");
					body.WriteByte((byte)state);
					body.WriteByte((byte)seq.Length);
					for (var f = 0; f < seq.Length; f++)
					{
						var s = seq.GetSprite(f, WAngle.Zero);
						if (!spriteOf.TryGetValue(s, out var index))
						{
							index = sprites.Count;
							spriteOf[s] = index;
							// Player-palette art: indexed sheets keep the 240..255 ramp (Icon remaps through indexMap only).
							sprites.Add(Icon(s, indexMap, palette).Skip(4).ToArray());
							spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
							spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
						}

						Be16(body, index);
					}
				}

				count++;
			}

			if (count == 0)
				return null;
			ms.WriteByte((byte)count);
			body.WriteTo(ms);
			return ms.ToArray();
		}

		// "clockart" CLK1: ProductionPaletteWidget's ClockAnimation "clock" / ClockSequence "idle":
		// u8 frames, per frame u8 w, u8 h, w*h coverage (1 = drawn). The clock is drawn with the
		// translucent "chrome" palette; the game darkens where it covers.
		static byte[] ClockArt(Map spriteMap)
		{
			var seq = spriteMap.Sequences.GetSequence("clock", "idle");
			using var ms = new MemoryStream();
			ms.WriteByte((byte)seq.Length);
			for (var f = 0; f < seq.Length; f++)
			{
				var s = seq.GetSprite(f);
				if (s.Bounds.Width > 255 || s.Bounds.Height > 255)
					throw new InvalidDataException("clock frame too large");
				ms.WriteByte((byte)s.Bounds.Width);
				ms.WriteByte((byte)s.Bounds.Height);
				if (s.Sheet.Type == SheetType.Indexed)
					foreach (var p in D2kMission.Pixels(s))
						ms.WriteByte((byte)(p != 0 ? 1 : 0));
				else
				{
					var data = s.Sheet.GetData();
					var stride = 4 * s.Sheet.Size.Width;
					for (var y = 0; y < s.Bounds.Height; y++)
						for (var x = 0; x < s.Bounds.Width; x++)
							ms.WriteByte((byte)(data[(s.Bounds.Y + y) * stride + 4 * (s.Bounds.X + x) + 3] >= 64 ? 1 : 0));
				}
			}

			return ms.ToArray();
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		// "spiceart" SPC1: the D2kResourceRenderer art of the map's one resource type: u8 version (1),
		// u8 variants, u8 frames; then variants * frames sprites: i8 x, i8 y (top-left relative to
		// the cell's top-left: cell centre + Offset - Size / 2, as TerrainSpriteLayer places them),
		// u8 w, u8 h, w*h palette indices (0 = transparent).
		public static void AddSpice(World world, Map spriteMap, byte[] indexMap, byte[] palette,
			List<(string Name, uint Type, byte[] Data)> entries)
		{
			dynamic info = world.WorldActor.Info.TraitInfos<TraitInfo>().First(t => t.GetType().Name == "D2kResourceRendererInfo");
			var types = (System.Collections.IDictionary)info.ResourceTypes;
			if (types.Count != 1)
				throw new InvalidDataException("D2kResourceRenderer: only one resource type is supported");
			dynamic rt = types.Values.Cast<object>().First();
			string image = rt.Image;
			string[] variants = ((IEnumerable<string>)rt.Sequences).ToArray();
			using var ms = new MemoryStream();
			ms.WriteByte(1);
			ms.WriteByte((byte)variants.Length);
			var frames = spriteMap.Sequences.GetSequence(image, variants[0]).Length;
			ms.WriteByte((byte)frames);
			foreach (var v in variants)
			{
				var seq = spriteMap.Sequences.GetSequence(image, v);
				if (seq.Length != frames)
					throw new InvalidDataException("spice variants differ in length");
				for (var f = 0; f < frames; f++)
				{
					var s = seq.GetSprite(f);
					var x = 16 + (int)Math.Round(s.Offset.X - s.Size.X / 2);
					var y = 16 + (int)Math.Round(s.Offset.Y - s.Size.Y / 2);
					ms.WriteByte((byte)(sbyte)x);
					ms.WriteByte((byte)(sbyte)y);
					var px = Icon(s, indexMap, palette); // u16 w, u16 h, pixels
					if (px[0] != 0 || px[2] != 0)
						throw new InvalidDataException("spice sprite wider than 255");
					ms.WriteByte(px[1]);
					ms.WriteByte(px[3]);
					ms.Write(px, 4, px.Length - 4);
				}
			}

			entries.Add(("spiceart", TypeSPC1, ms.ToArray()));
			Console.WriteLine($"  spice art: {variants.Length} variants x {frames} frames of {image}");
		}

		// ICN1: u16 w, u16 h, w*h palette indices (0 = transparent). Indexed sheets go through the
		// mission's index map; RGBA ones (DATA.R16 16-bit frames) take the nearest base slot (1..127).
		static byte[] Icon(Sprite s, byte[] indexMap, byte[] palette)
		{
			using var ms = new MemoryStream();
			int w = s.Bounds.Width, h = s.Bounds.Height;
			Be16(ms, w); Be16(ms, h);
			if (s.Sheet.Type == SheetType.Indexed)
			{
				foreach (var p in D2kMission.Pixels(s))
					ms.WriteByte(indexMap[p]);
				return ms.ToArray();
			}

			var data = s.Sheet.GetData();
			var stride = 4 * s.Sheet.Size.Width;
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
				{
					var o = (s.Bounds.Y + y) * stride + 4 * (s.Bounds.X + x); // BGRA, premultiplied
					int a = data[o + 3];
					if (a < 128)
					{
						ms.WriteByte(0);
						continue;
					}

					int r = data[o + 2] * 255 / a, g = data[o + 1] * 255 / a, b = data[o] * 255 / a;
					int best = 1, bestDistance = int.MaxValue;
					for (var i = 1; i < 128; i++)
					{
						int dr = palette[3 * i] - r, dg = palette[3 * i + 1] - g, db = palette[3 * i + 2] - b;
						var d = dr * dr + dg * dg + db * db;
						if (d < bestDistance)
						{
							best = i;
							bestDistance = d;
						}
					}

					ms.WriteByte((byte)best);
				}

			return ms.ToArray();
		}
	}
}
