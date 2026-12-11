// D2kBuildingArt -- package A (building rendering): the render traits of a building beyond the idle body, bibs and
// idle overlays (D2kImages): the make animation, damaged body art, crumble / placed / production / docked / delivery /
// repair / support-power overlays, WithDamageOverlay's fire and the low-power darkening.
//
// "bld.<image>"  BLD1  (one per building image: the art of the type as that image's owners get it)
//   u8 version (1)
//   u8 body: 0 none, 1 = VarSet of WithSpriteBody.Sequence by damage state (only when a damaged variant exists)
//   u8 make: 0 none, 1 = VarSet of WithMakeAnimation.Sequence by damage state
//   u8 layers; per layer: u8 kind (1 WithCrumbleOverlay, 2 WithBuildingPlacedOverlay, 3 WithProductionOverlay,
//     4 WithDockedOverlay, 5 WithDeliveryOverlay, 6 WithRepairOverlay, 7 WithSupportPowerActivationOverlay),
//     u8 flags (1: hidden while the damage state is Heavy / Critical, 2: no player remap [a non-player Palette],
//     4: additive art), str queue type (production overlay, else ""), i16 screen dx, dy (the trait Offset), VarSet
//   u8 damage overlays (WithDamageOverlay enabled for the image's faction, in trait order = the simulation's
//     overlays[i]); per overlay u8 flags (4: additive), i16 screen dx, dy (the trait Offset, see ScreenOffset), then
//     Start, Loop, End: u8 frames, frames * u16 sprite
//   u8 colored: 0 none, 1 = WithColoredOverlay@IDISABLE (RequiresCondition "disabled"): u8 r, g, b, a
// VarSet: u16 tick ms, u8 variants, per variant u8 damage state bit (16 Critical, 8 Heavy, 4 Medium, 2 Light, 0 plain;
//   RenderSprites.NormalizeSequence order, the plain one last), u8 frames, frames * u16 sprite.
// Conditions are evaluated for the faction (GrantConditionOnFaction), "!build-incomplete" is the runtime default and
// "!<name>" of a GrantConditionOnDamageState (Heavy | Critical) becomes flag 1; any other term leaves the layer out with a note.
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
	static class D2kBuildingArt
	{
		const uint TypeBLD1 = 0x424C4431;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		// A public field of a trait info by reflection (the infos differ: the crumble overlay has no Offset).
		static T Field<T>(object o, string name, T fallback)
		{
			var f = o.GetType().GetField(name);
			return f == null ? fallback : (T)f.GetValue(o);
		}

		// The Offset of an overlay trait as screen pixels (WithDamageOverlay.cs: body.LocalToWorld(Offset.Rotate(orientation)), the
		// orientation being zero; BodyOrientation.LocalToWorld with the classic perspective fudge; world -> screen as the sprite
		// renderer does: x * 32 / 1024, (y - z) * 32 / 1024).
		static (int X, int Y) ScreenOffset(ActorInfo info, WVec offset)
		{
			if (offset.Equals(WVec.Zero))
				return (0, 0);
			var bo = (OpenRA.Mods.Common.Traits.BodyOrientationInfo)info.TraitInfos<TraitInfo>().First(t => t.GetType().Name == "BodyOrientationInfo");
			var w = bo.LocalToWorld(offset);
			return (w.X * 32 / 1024, (w.Y - w.Z) * 32 / 1024);
		}

		static List<dynamic> Infos(ActorInfo info, string name) =>
			info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == name).Cast<dynamic>().ToList();

		public static void Add(World world, Map spriteMap, byte[] indexMap, byte[] palette, List<byte[]> sprites,
			List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf,
			List<Actor> actors, List<string> templateTypes, string localFaction, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var pairs = new List<(ActorInfo Info, string Image, string Faction, bool Own)>();
			foreach (var a in actors)
			{
				dynamic render = a.TraitsImplementing<IRender>().FirstOrDefault(t => t.GetType().Name == "RenderSprites");
				if (render == null || a.Info.TraitInfoOrDefault<BuildingInfo>() == null)
					continue;
				pairs.Add((a.Info, (string)render.GetImage(a), a.Owner.Faction?.InternalName ?? localFaction, a.Owner == world.LocalPlayer));
			}

			foreach (var type in templateTypes)
			{
				var info = world.Map.Rules.Actors[type];
				dynamic rsi = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
				if (rsi == null || info.TraitInfoOrDefault<BuildingInfo>() == null)
					continue;
				pairs.Add((info, (string)rsi.GetImage(info, localFaction), localFaction, true));
			}

			var done = new HashSet<string>();
			var count = 0;
			var spritesBefore = sprites.Count;
			var bytesBefore = sprites.Sum(p => (long)p.Length);
			// The local player's buildings (and the runtime types) first: only they get the make / crumble / placed art
			// (an enemy's map-start building never plays them unless sold or captured).
			foreach (var (info, image, faction, own) in pairs.OrderByDescending(p => p.Own))
			{
				if (!done.Add(image))
					continue;
				var data = Build(info, image, faction, own, spriteMap, indexMap, palette, sprites, spriteDims, spriteOffsets, spriteOf);
				if (data == null)
					continue;
				entries.Add(("bld." + image, TypeBLD1, data));
				count++;
			}

			Console.WriteLine($"  building art: {count} images ({string.Join(", ", done)}), {sprites.Count - spritesBefore} new sprites, {(sprites.Sum(p => (long)p.Length) - bytesBefore) / 1024} KB");
		}

		// A condition expression for a faction: null = unsupported, else (flags, enabled).
		static (bool Ok, bool Enabled, int Flags) Condition(ActorInfo info, string expression, string faction, bool damageGranted = false)
		{
			var flags = 0;
			if (string.IsNullOrWhiteSpace(expression))
				return (true, true, 0);
			foreach (var raw in expression.Split("&&", StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
			{
				var negated = raw.StartsWith('!');
				var name = negated ? raw.Substring(1) : raw;
				if (name == "build-incomplete")
				{
					if (!negated)
						return (false, false, 0);
					continue; // drawn only once the make animation has finished: the default
				}

				var fg = Infos(info, "GrantConditionOnFactionInfo").FirstOrDefault(t => Field<string>((object)t, "Condition", null) == name);
				if (fg != null)
				{
					var on = Field<IEnumerable<string>>((object)fg, "Factions", null).Contains(faction);
					if (on == negated)
						return (true, false, 0);
					continue;
				}

				var gd = Infos(info, "GrantConditionOnDamageStateInfo").FirstOrDefault(t => Field<string>((object)t, "Condition", null) == name);
				if (gd != null && damageGranted && !negated)
					return (true, false, 0); // a damage condition is not granted at tick 0: the trait is disabled, as the sim's overlay list assumes
				if (gd != null && negated && Field<DamageState>((object)gd, "ValidDamageStates", DamageState.Undamaged) == (DamageState.Heavy | DamageState.Critical))
				{
					flags |= 1;
					continue;
				}

				// A condition no trait of the actor grants is never true (the palace's "harkonnen": its support-power
				// overlay never shows in OpenRA either): the term is false.
				var granted = info.TraitInfos<TraitInfo>().Any(t => Field<string>((object)t, "Condition", null) == name);
				if (!granted)
				{
					if (negated)
						continue;
					return (true, false, 0);
				}

				return (false, false, 0);
			}

			return (true, true, flags);
		}

		static byte[] Build(ActorInfo info, string image, string faction, bool own, Map spriteMap, byte[] indexMap, byte[] palette,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf)
		{
			var seqs = spriteMap.Sequences;

			int SpriteIndex(Sprite s, bool additive)
			{
				if (spriteOf.TryGetValue(s, out var index))
					return index;
				index = sprites.Count;
				spriteOf[s] = index;
				sprites.Add(Pixels(s, additive, indexMap, palette));
				spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
				spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
				return index;
			}

			// Whether the sequence (and all its frames) can be exported as indexed / converted art.
			bool Usable(string sequence) => seqs.HasSequence(image, sequence) && seqs.GetSequence(image, sequence).Length <= 255;

			bool VarSet(Stream ms, string sequence, bool normalize, bool additive)
			{
				var variants = new List<(int State, string Name)>();
				if (normalize)
					foreach (var (state, prefix) in new[] { (16, "critical-"), (8, "damaged-"), (4, "scratched-"), (2, "scuffed-") })
						if (Usable(prefix + sequence))
							variants.Add((state, prefix + sequence));
				if (!Usable(sequence))
					return false;
				variants.Add((0, sequence));
				Be16(ms, seqs.GetSequence(image, sequence).Tick);
				ms.WriteByte((byte)variants.Count);
				foreach (var (state, name) in variants)
				{
					var seq = seqs.GetSequence(image, name);
					ms.WriteByte((byte)state);
					ms.WriteByte((byte)seq.Length);
					for (var f = 0; f < seq.Length; f++)
						Be16(ms, SpriteIndex(seq.GetSprite(f, WAngle.Zero), additive));
				}

				return true;
			}

			using var all = new MemoryStream();
			all.WriteByte(1);
			var useful = false;

			// The body by damage state (RenderSprites.NormalizeSequence of WithSpriteBody.Sequence); walls draw
			// their connection frames themselves.
			var bodies = Infos(info, "WithSpriteBodyInfo").Where(t => (string)t.Name == "body").ToList();
			var wall = Infos(info, "WithWallSpriteBodyInfo").Count > 0;
			var hasBody = false;
			if (bodies.Count == 1 && !wall && Usable((string)bodies[0].Sequence)
				&& (seqs.HasSequence(image, "damaged-" + (string)bodies[0].Sequence) || seqs.HasSequence(image, "critical-" + (string)bodies[0].Sequence)
					|| seqs.HasSequence(image, "scratched-" + (string)bodies[0].Sequence) || seqs.HasSequence(image, "scuffed-" + (string)bodies[0].Sequence)))
			{
				using var b = new MemoryStream();
				if (VarSet(b, (string)bodies[0].Sequence, true, false))
				{
					all.WriteByte(1);
					b.WriteTo(all);
					hasBody = true;
					useful = true;
				}
			}

			if (!hasBody)
				all.WriteByte(0);

			// WithMakeAnimation: the make sequence by damage state.
			var makes = Infos(info, "WithMakeAnimationInfo");
			var hasMake = false;
			if (own && makes.Count > 0 && Infos(info, "WithSpriteBodyInfo").Count > 0)
			{
				using var m = new MemoryStream();
				if (VarSet(m, (string)makes[0].Sequence, true, false))
				{
					all.WriteByte(1);
					m.WriteTo(all);
					hasMake = true;
					useful = true;
				}
			}

			if (!hasMake)
				all.WriteByte(0);

			// Overlay layers.
			using var layers = new MemoryStream();
			var layerCount = 0;
			void Layer(int kind, dynamic o, string queue, bool normalize)
			{
				if (!own && (kind == 1 || kind == 2))
					return; // see Add
				var requires = o.RequiresCondition == null ? "" : (string)o.RequiresCondition.Expression;
				var (ok, enabled, flags) = Condition(info, requires, faction);
				var sequence = (string)o.Sequence;
				if (!ok)
				{
					Console.WriteLine($"  building art: {info.Name} {o.GetType().Name} ({sequence}, RequiresCondition '{requires}') not supported, left out");
					return;
				}

				if (!enabled)
					return;
				var pal = (string)o.Palette;
				var isPlayer = (bool)o.IsPlayerPalette;
				if (pal != null && !isPlayer)
					flags |= 2;
				using var v = new MemoryStream();
				if (!VarSet(v, sequence, normalize, false))
				{
					Console.WriteLine($"  building art: {info.Name} {o.GetType().Name}: sequence {image}.{sequence} missing, left out");
					return;
				}

				layers.WriteByte((byte)kind);
				layers.WriteByte((byte)flags);
				Str(layers, queue);
				var (ox, oy) = ScreenOffset(info, Field<WVec>((object)o, "Offset", WVec.Zero));
				Be16(layers, ox); Be16(layers, oy);
				v.WriteTo(layers);
				layerCount++;
				useful = true;
			}

			foreach (var o in Infos(info, "WithCrumbleOverlayInfo"))
				Layer(1, o, "", false);
			foreach (var o in Infos(info, "WithBuildingPlacedOverlayInfo"))
				Layer(2, o, "", true);
			foreach (var o in Infos(info, "WithProductionOverlayInfo"))
			{
				var queues = ((IEnumerable<string>)o.Queues).ToList();
				if (queues.Count != 1)
				{
					Console.WriteLine($"  building art: {info.Name} WithProductionOverlay with {queues.Count} queues not supported, left out");
					continue;
				}

				Layer(3, o, queues[0], true);
			}

			foreach (var o in Infos(info, "WithDockedOverlayInfo"))
				Layer(4, o, "", false);
			foreach (var o in Infos(info, "WithDeliveryOverlayInfo"))
				Layer(5, o, "", false);
			foreach (var o in Infos(info, "WithRepairOverlayInfo"))
			{
				if (o.StartSequence != null || o.EndSequence != null)
				{
					Console.WriteLine($"  building art: {info.Name} WithRepairOverlay with Start/EndSequence not supported, left out");
					continue;
				}

				Layer(6, o, "", true);
			}

			foreach (var o in Infos(info, "WithSupportPowerActivationOverlayInfo"))
				Layer(7, o, "", false);
			all.WriteByte((byte)layerCount);
			layers.WriteTo(all);

			// WithDamageOverlay: the ones enabled for the faction, in trait order (as the simulation exports them).
			using var dmg = new MemoryStream();
			var dmgCount = 0;
			foreach (var o in Infos(info, "WithDamageOverlayInfo"))
			{
				var requires = o.RequiresCondition == null ? "" : (string)o.RequiresCondition.Expression;
				var (ok, enabled, _) = Condition(info, requires, faction, true);
				if (!ok)
					throw new InvalidDataException($"{info.Name}: WithDamageOverlay RequiresCondition '{requires}' not supported");
				if (!enabled)
				{
					if (requires.Split("&&", StringSplitOptions.TrimEntries).Any(t => Infos(info, "GrantConditionOnDamageStateInfo").Any(g => Field<string>((object)g, "Condition", null) == t.TrimStart('!'))))
						Console.WriteLine($"  building art: {info.Name} WithDamageOverlay {(string)o.Image}/{(string)o.LoopSequence} (RequiresCondition '{requires}') is not enabled at tick 0 (the sim exports only the enabled ones): left out");
					continue;
				}

				var dimage = (string)o.Image;
				if (dimage != image && !seqs.HasSequence(dimage, (string)o.LoopSequence))
					throw new InvalidDataException($"{info.Name}: damage overlay image {dimage} missing");
				dmg.WriteByte(4); // the fire art is additive (BlendMode: Additive)
				var (dx, dy) = ScreenOffset(info, (WVec)o.Offset);
				Be16(dmg, dx); Be16(dmg, dy);
				foreach (var seqName in new[] { (string)o.StartSequence, (string)o.LoopSequence, (string)o.EndSequence })
				{
					if (string.IsNullOrEmpty(seqName) || !seqs.HasSequence(dimage, seqName))
					{
						dmg.WriteByte(0);
						continue;
					}

					var seq = seqs.GetSequence(dimage, seqName);
					dmg.WriteByte((byte)seq.Length);
					for (var f = 0; f < seq.Length; f++)
					{
						var s = seq.GetSprite(f, WAngle.Zero);
						if (!spriteOf.TryGetValue(s, out var index))
						{
							index = sprites.Count;
							spriteOf[s] = index;
							sprites.Add(Pixels(s, true, indexMap, palette));
							spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
							spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
						}

						Be16(dmg, index);
					}
				}

				dmgCount++;
				useful = true;
			}

			all.WriteByte((byte)dmgCount);
			dmg.WriteTo(all);

			// WithColoredOverlay@IDISABLE (^DisableOnLowPower): a tint while "disabled" (low power; powerdown is not ported).
			var colored = Infos(info, "WithColoredOverlayInfo")
				.FirstOrDefault(t => t.RequiresCondition != null && (string)t.RequiresCondition.Expression == "disabled");
			if (colored != null)
			{
				var c = (OpenRA.Primitives.Color)colored.Color;
				all.WriteByte(1);
				all.WriteByte(c.R); all.WriteByte(c.G); all.WriteByte(c.B); all.WriteByte(c.A);
				useful = true;
			}
			else
				all.WriteByte(0);

			return useful ? all.ToArray() : null;
		}

		// Sprite pixels as palette indices (0 = transparent): indexed sheets through the mission's index map (the
		// player-colour range stays), RGBA ones to the nearest base slot 1..127; additive art (fire) drops its dark
		// pixels instead, as an additive blend adds nothing there.
		static byte[] Pixels(Sprite s, bool additive, byte[] indexMap, byte[] palette)
		{
			int w = s.Bounds.Width, h = s.Bounds.Height;
			var px = new byte[w * h];
			if (s.Sheet.Type == SheetType.Indexed)
			{
				var i = 0;
				foreach (var p in D2kMission.Pixels(s))
					px[i++] = indexMap[p];
				return px;
			}

			var data = s.Sheet.GetData();
			var stride = 4 * s.Sheet.Size.Width;
			for (var y = 0; y < h; y++)
				for (var x = 0; x < w; x++)
				{
					var o = (s.Bounds.Y + y) * stride + 4 * (s.Bounds.X + x); // BGRA, premultiplied
					int a = data[o + 3];
					if (a < 128)
						continue;
					int r = data[o + 2] * 255 / a, g = data[o + 1] * 255 / a, b = data[o] * 255 / a;
					if (additive)
					{
						if (Math.Max(r, Math.Max(g, b)) < 56)
							continue;
						// The additive blend brightens what lies behind: an opaque stand-in is drawn lighter.
						r = Math.Min(255, r * 3 / 2); g = Math.Min(255, g * 3 / 2); b = Math.Min(255, b * 3 / 2);
					}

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

					px[y * w + x] = (byte)best;
				}

			return px;
		}
	}
}
