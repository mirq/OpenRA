// D2kUnitArt -- the animation art of units ("package C": infantry, harvester, aircraft, cloak, sandworm).
//
// "uart.<type>" UAR1, one per actor type that has any of it (initial actors and the runtime types of D2kImages):
//   u8 flags (1 WithShadow, 2 Cloak, 4 WithInfantryBody), u8 anims;
//   per anim: u8 role, u16 tick ms, u8 facings, u8 length, facings * length * u16 sprite (facing-major:
//   sprite = SequenceSet.GetSprite(frame, WAngle(facing * 1024 / facings)), as OpenRA's Animation plays it).
// Roles (the game's UnitRole enum, native/game/render_units.cpp):
//   0 stand  1 run  2 attack  3 prone-stand  4 prone-run  5 prone-attack   WithInfantryBody (OpenRA.Mods.Common/
//     Traits/Render/WithInfantryBody.cs): StandSequences[0], MoveSequence, DefaultAttackSequence; the prone ones
//     are NormalizeInfantrySequence(TakeCover.ProneSequencePrefix + sequence) when the image has them, else the base
//   6 dock  7 dock-loop   WithDockingAnimation (DockSequence / DockLoopSequence)
//   8 harvest             WithHarvestOverlay (Sequence, the "effect" palette, half translucent in the sequence)
//   9 / 10                the first / second WithAttackOverlay (sandworm: mouth, sand); 9 is also the make animation
//   12 + i                WithInfantryBody.IdleSequences[i] (i < 8); for non-infantry WithIdleAnimation.Sequences[i] (sandworm lightning)
//   20 body               the body sequence when it has more than one frame (ornithopter): played repeating
// Frames are indexed art (the unit's player ramp kept) or nearest base slots for RGBA sheets (sandworm).
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using OpenRA.Graphics;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kUnitArt
	{
		const uint TypeUAR1 = 0x55415231;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Str(Stream s, string v)
		{
			var b = System.Text.Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static TraitInfo Find(ActorInfo info, string name) => info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == name);

		// Pixels of a sprite (palette indices, 0 = transparent): indexed sheets through the mission's index map,
		// RGBA sheets (DATA.R16 16-bit frames) by the nearest base slot 1..127 (as D2kImages.Icon).
		static byte[] Pixels(Sprite s, byte[] indexMap, byte[] palette)
		{
			int w = s.Bounds.Width, h = s.Bounds.Height;
			if (s.Sheet.Type == SheetType.Indexed)
				return D2kMission.Pixels(s).Select(p => indexMap[p]).ToArray();
			var px = new byte[w * h];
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

		public static void Add(IEnumerable<string> types, World world, string faction, Map spriteMap, byte[] indexMap, byte[] palette,
			List<byte[]> sprites, List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, Dictionary<Sprite, int> spriteOf,
			List<(string Name, uint Type, byte[] Data)> entries)
		{
			int SpriteIndex(Sprite s)
			{
				if (spriteOf.TryGetValue(s, out var index))
					return index;
				index = sprites.Count;
				spriteOf[s] = index;
				sprites.Add(Pixels(s, indexMap, palette));
				spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
				spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
				return index;
			}

			var total = 0;
			var anims = 0;
			foreach (var type in types.Distinct())
			{
				var info = world.Map.Rules.Actors[type];
				dynamic rsi = Find(info, "RenderSpritesInfo");
				if (rsi == null)
					continue;
				var image = (string)rsi.GetImage(info, faction);
				using var body = new MemoryStream();
				var count = 0;
				var flags = 0;

				void Anim(int role, string sequence)
				{
					var seq = spriteMap.Sequences.GetSequence(image, sequence);
					var facings = seq.Facings;
					if (facings < 1 || facings > 255 || seq.Length < 1 || seq.Length > 255)
						throw new InvalidDataException($"{type}: {image}.{sequence}: {facings} facings x {seq.Length} frames not supported");
					body.WriteByte((byte)role);
					Be16(body, seq.Tick);
					body.WriteByte((byte)facings);
					body.WriteByte((byte)seq.Length);
					for (var k = 0; k < facings; k++)
						for (var f = 0; f < seq.Length; f++)
							Be16(body, SpriteIndex(seq.GetSprite(f, new WAngle(k * 1024 / facings))));
					count++;
				}

				bool Has(string sequence) => !string.IsNullOrEmpty(sequence) && spriteMap.Sequences.HasSequence(image, sequence);

				if (Find(info, "WithShadowInfo") != null)
					flags |= 1;
				if (Find(info, "CloakInfo") != null)
					flags |= 2;

				dynamic infantry = Find(info, "WithInfantryBodyInfo");
				if (infantry != null)
				{
					flags |= 4;
					dynamic cover = Find(info, "TakeCoverInfo");
					var prefix = cover == null ? "" : (string)cover.ProneSequencePrefix;
					string Norm(string s) => cover != null && Has(prefix + s) ? prefix + s : s;
					var stand = ((IEnumerable<string>)infantry.StandSequences).First(Has);
					var attack = (string)infantry.DefaultAttackSequence;
					var run = (string)infantry.MoveSequence;
					Anim(0, stand);
					if (Has(run))
						Anim(1, run);
					if (Has(attack))
						Anim(2, attack);
					if (cover != null)
					{
						Anim(3, Norm(stand));
						if (Has(run))
							Anim(4, Norm(run));
						if (Has(attack))
							Anim(5, Norm(attack));
					}

					var idles = ((IEnumerable<string>)infantry.IdleSequences).ToList();
					if (idles.Count > 8)
						throw new InvalidDataException($"{type}: more than 8 idle sequences");
					for (var i = 0; i < idles.Count; i++)
						Anim(12 + i, idles[i]);
				}
				else
				{
					// WithSpriteBody / WithFacingSpriteBody: a body sequence with several frames plays repeating.
					// Only WithFacingSpriteBody (vehicles, aircraft): a WithResourceLevelSpriteBody (silo) shows a
					// frame by level and buildings' WithSpriteBody bodies are not animated here.
					dynamic fsb = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "WithFacingSpriteBodyInfo" && (string)((dynamic)t).Name == "body");
					var bodySeq = fsb == null ? null : (string)fsb.Sequence;
					if (bodySeq != null && Has(bodySeq) && spriteMap.Sequences.GetSequence(image, bodySeq).Length > 1)
						Anim(20, bodySeq);
				}

				dynamic dock = Find(info, "WithDockingAnimationInfo");
				if (dock != null)
				{
					if (Has((string)dock.DockSequence))
						Anim(6, (string)dock.DockSequence);
					if (Has((string)dock.DockLoopSequence))
						Anim(7, (string)dock.DockLoopSequence);
				}

				// WithHarvestOverlayInfo is an internal class: read its fields by reflection (dynamic cannot see it)
				var harvest = Find(info, "WithHarvestOverlayInfo");
				if (harvest != null)
				{
					var hseq = (string)harvest.GetType().GetField("Sequence").GetValue(harvest);
					// shortcut: no LocalOffset (zero for the harvester); the sequence's Alpha is drawn as a 50 % dither
					if (((WVec)harvest.GetType().GetField("LocalOffset").GetValue(harvest)) != WVec.Zero)
						throw new InvalidDataException($"{type}: WithHarvestOverlay.LocalOffset not supported");
					if (Has(hseq))
						Anim(8, hseq);
				}

				// gaps-ui: WithIdleAnimation (the sandworm's lightning): its Sequences as roles 12 + i; the native side
				// plays one every 160 ticks while !attacking, so any other Interval / condition is a hard error.
				var idleAnims = info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "WithIdleAnimationInfo").Cast<dynamic>().ToList();
				if (idleAnims.Count > 1)
					throw new InvalidDataException($"{type}: several WithIdleAnimation not supported");
				foreach (var ia in idleAnims)
				{
					var seqs = ((IEnumerable<string>)ia.Sequences).ToList();
					if (infantry != null || seqs.Count > 8 || ((IEnumerable<int>)ia.Interval).Count() != 1 || ((IEnumerable<int>)ia.Interval).First() != 160 ||
						(string)ia.Body != "body" || ((object)ia.RequiresCondition)?.ToString() != "!attacking" || seqs.Any(q => !Has(q)))
						throw new InvalidDataException($"{type}: this WithIdleAnimation is not modelled (Interval 160, !attacking, <= 8 sequences)");
					for (var i = 0; i < seqs.Count; i++)
						Anim(12 + i, seqs[i]);
				}

				var attackOverlays = info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "WithAttackOverlayInfo").Cast<dynamic>().ToList();
				for (var i = 0; i < attackOverlays.Count && i < 2; i++)
				{
					var o = attackOverlays[i];
					if (((int)o.Delay) != 0 || !Has((string)o.Sequence))
						throw new InvalidDataException($"{type}: WithAttackOverlay with a Delay or a missing sequence not supported");
					Anim(9 + i, (string)o.Sequence);
				}

				if (count == 0 && flags == 0)
					continue;
				using var entry = new MemoryStream();
				entry.WriteByte((byte)flags);
				entry.WriteByte((byte)count);
				body.WriteTo(entry);
				entries.Add(("uart." + type, TypeUAR1, entry.ToArray()));
				total++;
				anims += count;
			}

			Console.WriteLine($"  unit art: {total} types, {anims} animations");
		}
	}
}
