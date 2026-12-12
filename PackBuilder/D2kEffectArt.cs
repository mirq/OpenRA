// D2kEffectArt -- the art of the combat effects (package B), cosmetic only: nothing here feeds the simulation.
//
// "fxw.<weapon>"  FXW1  per weapon (lower-case rules name) reachable from the mission's actors that has art:
//     the projectile in flight (Bullet.cs / Missile.cs / GravityBomb.cs: Image, Sequences, Shadow, TrailImage,
//     Contrail*) and the explosions of its CreateEffect warheads (CreateEffectWarhead.cs: Explosions picked with
//     LocalRandom, ExplosionPalette / UsePlayerPalette, ForceDisplayAtGroundLevel).
//       u8 hasProjectile; if 1: SEQ, u8 flags (1 Shadow, 2 player palette), u8 hasTrail; if 1: i16 TrailInterval,
//          i16 TrailDelay, u8 TrailUsePlayerPalette, u8 TrailWhenDeactivated, u8 n, n * SEQ;
//          u8 ContrailLength, u8 ContrailDelay, u8 r, g, b (ContrailStartColor), u8 player colour
//       u8 warheads; per CreateEffect warhead with explosions: u8 flags (1 ForceDisplayAtGroundLevel, 2 player
//          palette, 4 ImpactActors), u8 n, n * SEQ
// "fxa.<type>"    FXA1  per actor type (initial actors + runtime types + husks) with FloatingSpriteEmitter /
//     WithDamageOverlay / WithIdleOverlay "Burns" (decoration conditions) traits:
//       u8 emitters; per: u8 flags (1 heavy damage required, 2 ResetOnDamaged, 4 RandomFacing, 8 !build-incomplete),
//          u8 heavy damage states (GrantConditionOnDamageState "heavy-damage" ValidDamageStates), u8 faction mask
//          (1 atreides, 2 harkonnen, 4 ordos group; 0: any), u8 decoration mask (bit i: decoration(i+1); 0: any),
//          i32 Duration, i16 Offset x, y, z, u8 Lifetime lo, hi, u8 SpawnFrequency lo, hi, u8 n + n * i16 Speed,
//          u8 n + n * i16 Gravity, u8 TurnRate, u8 RandomRate, u8 n, n * SEQ
//       u8 damage overlays (WithDamageOverlay, trait order); per: u8 faction mask, i16 Offset x, y, z,
//          u8 present (1 start, 2 loop, 4 end), the present SEQs
//       u8 burns (WithIdleOverlay with a decoration condition: the husks' fire); per: u8 decoration mask,
//          i16 Offset x, y, z, SEQ
//       u8 trails (LeavesTrails, the sandworm's sand trail); per: u8 flags (1 Type CenterPosition [else the cell
//          centre], 2 TrailWhileMoving, 4 TrailWhileStationary, 8 SpawnAtLastPosition, 16 RequiresCondition
//          !attacking), i16 StartDelay, i16 MovingInterval, i16 StationaryInterval, u8 n + n * str TerrainTypes,
//          u8 n, n * SEQ (one is picked per trail)
// "fxf"           FXF1  u8 n; per player: str name, u8 faction group mask
// SEQ = u8 blend (0 normal, 1 additive, 2 alpha, 3 subtractive), u8 alpha, i16 ZOffset, u16 tick ms, u8 facings,
//       u8 length, facings * length * u16 sprite (facing-major). Subtractive sprites hold the darkening level 0..7
//       (0 = none; level k ~ subtracting 32k) instead of colours; additive ones leave dark pixels transparent.
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Graphics;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kEffectArt
	{
		const uint TypeFXW1 = 0x46585731;
		const uint TypeFXA1 = 0x46584131;
		const uint TypeFXF1 = 0x46584631;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }
		static void Be32(Stream s, int v) { Be16(s, v >> 16); Be16(s, v); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static object Get(object o, string name) =>
			o?.GetType().GetField(name, BindingFlags.Public | BindingFlags.Instance)?.GetValue(o)
			?? o?.GetType().GetProperty(name, BindingFlags.Public | BindingFlags.Instance)?.GetValue(o);

		static List<string> Strings(object o)
		{
			if (o is string s)
				return [s];
			var list = new List<string>();
			try
			{
				if (o is IEnumerable e && o is not string)
					foreach (var x in e)
						if (x is string t)
							list.Add(t);
			}
			catch (InvalidOperationException)
			{
				// an uninitialised ImmutableArray
			}

			return list;
		}

		public static void Add(World world, Map spriteMap, byte[] indexMap, byte[] palette, List<byte[]> sprites,
			List<(int W, int H)> spriteDims, List<(int X, int Y)> spriteOffsets, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var rules = world.Map.Rules;
			var spriteOf = new Dictionary<(Sprite, int), int>();

			byte[] Convert(Sprite s, int blend)
			{
				int w = s.Bounds.Width, h = s.Bounds.Height;
				var px = new byte[w * h];
				if (s.Sheet.Type == SheetType.Indexed)
				{
					var src = D2kMission.Pixels(s);
					for (var i = 0; i < px.Length; i++)
						px[i] = indexMap[src[i]];
					return px;
				}

				var data = s.Sheet.GetData();
				var stride = 4 * s.Sheet.Size.Width;
				for (var y = 0; y < h; y++)
					for (var x = 0; x < w; x++)
					{
						var o = (s.Bounds.Y + y) * stride + 4 * (s.Bounds.X + x); // BGRA, premultiplied
						int a = data[o + 3];
						var i = y * w + x;
						if (a < 64)
							continue;
						int r = data[o + 2] * 255 / a, g = data[o + 1] * 255 / a, b = data[o] * 255 / a;
						var peak = Math.Max(r, Math.Max(g, b));
						if (blend == 3)
						{
							px[i] = (byte)Math.Min(7, (peak + 16) / 32); // darkening level 0..7 (subtracting `peak` from the background)
							continue;
						}

						if (blend == 1 && peak < 90)
							continue;
						int best = 1, bestDistance = int.MaxValue;
						for (var k = 1; k < 128; k++)
						{
							int dr = palette[3 * k] - r, dg = palette[3 * k + 1] - g, db = palette[3 * k + 2] - b;
							var d = dr * dr + dg * dg + db * db;
							if (d < bestDistance)
							{
								best = k;
								bestDistance = d;
							}
						}

						px[i] = (byte)best;
					}

				return px;
			}

			int SpriteIndex(Sprite s, int blend)
			{
				if (spriteOf.TryGetValue((s, blend), out var index))
					return index;
				index = sprites.Count;
				spriteOf[(s, blend)] = index;
				sprites.Add(Convert(s, blend));
				spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
				spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
				return index;
			}

			void Seq(Stream ms, string image, string name)
			{
				var seq = spriteMap.Sequences.GetSequence(image.ToLowerInvariant(), name);
				var first = seq.GetSprite(0, WAngle.Zero);
				var alpha = seq.GetAlpha(0);
				var blend = first.BlendMode switch
				{
					BlendMode.Additive or BlendMode.LowAdditive => 1,
					BlendMode.Subtractive => 3,
					BlendMode.Alpha => alpha < 0.99f ? 2 : 0,
					_ => 0,
				};
				var facings = Math.Max(1, seq.Facings);
				if (seq.Length > 255 || facings > 64)
					throw new InvalidDataException($"effect sequence {image}.{name}: {facings} facings x {seq.Length} frames");
				ms.WriteByte((byte)blend);
				ms.WriteByte((byte)Math.Clamp((int)(alpha * 255 + 0.5f), 0, 255));
				Be16(ms, seq.ZOffset);
				Be16(ms, seq.Tick);
				ms.WriteByte((byte)facings);
				ms.WriteByte((byte)seq.Length);
				for (var f = 0; f < facings; f++)
					for (var k = 0; k < seq.Length; k++)
						Be16(ms, SpriteIndex(seq.GetSprite(k, new WAngle(f * 1024 / facings)), blend));
			}

			// ---- weapons ----
			var types = world.Actors.Select(a => a.Info.Name).ToList();
			var templates = D2kEconomy.Templates(world);
			D2kEconomy.AddHusks(world, templates);
			types = types.Concat(templates).Distinct().ToList();

			var weapons = new List<string>();
			void Reach(object o)
			{
				if (o == null)
					return;
				foreach (var f in o.GetType().GetFields(BindingFlags.Public | BindingFlags.Instance))
				{
					if (f.FieldType != typeof(string) && !typeof(IEnumerable).IsAssignableFrom(f.FieldType))
						continue;
					foreach (var n in Strings(f.GetValue(o)))
					{
						var key = n.ToLowerInvariant();
						if (rules.Weapons.TryGetValue(key, out var w) && !weapons.Contains(key))
						{
							weapons.Add(key);
							foreach (var wh in w.Warheads)
								Reach(wh);
						}
					}
				}
			}

			foreach (var t in types)
				foreach (var ti in rules.Actors[t].TraitInfos<TraitInfo>())
					Reach(ti);
			foreach (var ti in world.WorldActor.Info.TraitInfos<TraitInfo>())
				Reach(ti);
			foreach (var player in world.Players)
				foreach (var ti in player.PlayerActor.Info.TraitInfos<TraitInfo>())
					Reach(ti);

			var weaponCount = 0;
			foreach (var key in weapons.OrderBy(k => k, StringComparer.Ordinal))
			{
				var w = rules.Weapons[key];
				if (key.Length > 58)
					throw new InvalidDataException($"weapon {key}: name too long for a pack entry");
				using var ms = new MemoryStream();
				var p = w.Projectile;
				var pname = p?.GetType().Name ?? "";
				var image = (string)Get(p, "Image");
				var hasProjectile = (pname == "BulletInfo" || pname == "MissileInfo" || pname == "GravityBombInfo") && !string.IsNullOrEmpty(image);
				if (hasProjectile)
				{
					var seqs = Strings(Get(p, "Sequences"));
					if (seqs.Count != 1)
						throw new InvalidDataException($"weapon {key}: projectile with {seqs.Count} sequences (a SharedRandom draw) not supported");
					ms.WriteByte(1);
					Seq(ms, image, seqs[0]);
					ms.WriteByte((byte)(((bool)Get(p, "Shadow") ? 1 : 0) | ((bool)Get(p, "IsPlayerPalette") ? 2 : 0)));
					var trail = (string)Get(p, "TrailImage");
					if (!string.IsNullOrEmpty(trail) && pname != "GravityBombInfo")
					{
						var tseqs = Strings(Get(p, "TrailSequences"));
						if (tseqs.Count != 1)
							throw new InvalidDataException($"weapon {key}: trail with {tseqs.Count} sequences (a SharedRandom draw) not supported");
						ms.WriteByte(1);
						Be16(ms, (int)Get(p, "TrailInterval"));
						var delay = pname == "BulletInfo" ? (int)Get(p, "TrailDelay") : 0;
						Be16(ms, delay);
						ms.WriteByte((byte)((bool)Get(p, "TrailUsePlayerPalette") ? 1 : 0));
						ms.WriteByte((byte)(pname == "MissileInfo" && (bool)Get(p, "TrailWhenDeactivated") ? 1 : 0));
						ms.WriteByte(1);
						Seq(ms, trail, tseqs[0]);
					}
					else
						ms.WriteByte(0);

					var contrail = pname == "GravityBombInfo" ? 0 : (int)Get(p, "ContrailLength");
					ms.WriteByte((byte)Math.Min(contrail, 255));
					if (contrail > 0)
					{
						dynamic color = Get(p, "ContrailStartColor");
						ms.WriteByte((byte)Math.Min((int)Get(p, "ContrailDelay"), 255));
						ms.WriteByte((byte)color.R); ms.WriteByte((byte)color.G); ms.WriteByte((byte)color.B);
						ms.WriteByte((byte)((bool)Get(p, "ContrailStartColorUsePlayerColor") ? 1 : 0));
					}
				}
				else
					ms.WriteByte(0);

				var explosions = new List<byte[]>();
				foreach (var wh in w.Warheads)
				{
					if (wh.GetType().Name != "CreateEffectWarhead")
						continue;
					var list = Strings(Get(wh, "Explosions"));
					var eimage = (string)Get(wh, "Image");
					if (list.Count == 0 || eimage == null)
						continue;
					using var es = new MemoryStream();
					es.WriteByte((byte)(((bool)Get(wh, "ForceDisplayAtGroundLevel") ? 1 : 0) | ((bool)Get(wh, "UsePlayerPalette") ? 2 : 0)
						| ((bool)Get(wh, "ImpactActors") ? 4 : 0)));
					es.WriteByte((byte)list.Count);
					foreach (var e in list)
						Seq(es, eimage, e);
					explosions.Add(es.ToArray());
				}

				ms.WriteByte((byte)explosions.Count);
				foreach (var e in explosions)
					ms.Write(e, 0, e.Length);
				if (!hasProjectile && explosions.Count == 0)
					continue;
				entries.Add(("fxw." + key, TypeFXW1, ms.ToArray()));
				weaponCount++;
			}

			// ---- actor types ----
			byte FactionMask(string condition)
			{
				if (condition.Contains("atreidesVFX")) return 1;
				if (condition.Contains("harkonnenVFX")) return 2;
				if (condition.Contains("ordosVFX")) return 4;
				return 0;
			}

			// "decoration2 || decoration3" -> mask; null if the expression is not that form.
			static int? Decorations(string expression)
			{
				var mask = 0;
				foreach (var term in expression.Split("||", StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
				{
					if (!term.StartsWith("decoration") || !int.TryParse(term.AsSpan(10), out var n) || n < 1 || n > 8)
						return null;
					mask |= 1 << (n - 1);
				}

				return mask == 0 ? null : mask;
			}

			var emitterTypes = 0;
			foreach (var type in types.OrderBy(t => t, StringComparer.Ordinal))
			{
				var info = rules.Actors[type];
				var infos = info.TraitInfos<TraitInfo>().ToList();
				dynamic rsi = infos.FirstOrDefault(t => t.GetType().Name == "RenderSpritesInfo");
				if (rsi == null)
					continue;
				var heavy = 0;
				foreach (dynamic g in infos.Where(t => t.GetType().Name == "GrantConditionOnDamageStateInfo"))
					if ((string)g.Condition == "heavy-damage")
						heavy |= (int)g.ValidDamageStates;

				using var ems = new MemoryStream();
				var emitterCount = 0;
				foreach (dynamic e in infos.Where(t => t.GetType().Name == "FloatingSpriteEmitterInfo"))
				{
					var requires = e.RequiresCondition == null ? "" : (string)e.RequiresCondition.Expression;
					var flags = 0;
					var faction = 0;
					var decor = 0;
					var ok = true;
					if (requires.Contains("||"))
					{
						var d = Decorations(requires);
						if (d == null)
							ok = false;
						else
							decor = d.Value;
					}
					else
						foreach (var term in requires.Split("&&", StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
						{
							if (term == "heavy-damage" && heavy != 0)
								flags |= 1;
							else if (term == "!build-incomplete")
								flags |= 8;
							else if (term.EndsWith("VFX") && FactionMask(term) != 0)
								faction |= FactionMask(term);
							else if (Decorations(term) is int dm)
								decor |= dm;
							else
								ok = false;
						}

					if (!ok || (bool)e.IsPlayerPalette || !(bool)e.EnabledByDefault && string.IsNullOrEmpty(requires))
					{
						Console.WriteLine($"  effects: {type} emitter (RequiresCondition '{requires}') not supported, left out");
						continue;
					}

					var seqs = ((IEnumerable<string>)e.Sequences).ToList();
					var image = (string)e.Image;
					var offs = ((IEnumerable<WVec>)e.Offset).ToList();
					if (offs.Count > 1)
						throw new InvalidDataException($"{type}: emitter Offset range (a SharedRandom draw) not supported");
					var off = offs.Count == 0 ? WVec.Zero : offs[0];
					var life = ((IEnumerable<int>)e.Lifetime).ToList();
					var freq = ((IEnumerable<int>)e.SpawnFrequency).ToList();
					var speed = ((IEnumerable<WDist>)e.Speed).Select(d => d.Length).ToList();
					var grav = ((IEnumerable<WDist>)e.Gravity).Select(d => d.Length).ToList();
					if (life.Count == 0 || life.Max() > 255 || freq.Max() > 255 || speed.Count > 2 || grav.Count > 2)
						throw new InvalidDataException($"{type}: emitter ranges out of range");
					if ((bool)e.ResetOnDamaged)
						flags |= 2;
					if ((bool)e.RandomFacing)
						flags |= 4;
					ems.WriteByte((byte)flags);
					ems.WriteByte((byte)heavy);
					ems.WriteByte((byte)faction);
					ems.WriteByte((byte)decor);
					Be32(ems, (int)e.Duration);
					Be16(ems, off.X); Be16(ems, off.Y); Be16(ems, off.Z);
					ems.WriteByte((byte)life[0]); ems.WriteByte((byte)life[life.Count - 1]);
					ems.WriteByte((byte)freq[0]); ems.WriteByte((byte)freq[freq.Count - 1]);
					ems.WriteByte((byte)speed.Count);
					foreach (var v in speed)
						Be16(ems, v);
					ems.WriteByte((byte)grav.Count);
					foreach (var v in grav)
						Be16(ems, v);
					ems.WriteByte((byte)Math.Clamp((int)e.TurnRate, 0, 255));
					ems.WriteByte((byte)Math.Clamp((int)e.RandomRate, 0, 255));
					ems.WriteByte((byte)seqs.Count);
					foreach (var s in seqs)
						Seq(ems, image, s);
					emitterCount++;
				}

				using var dms = new MemoryStream();
				var overlayCount = 0;
				foreach (dynamic o in infos.Where(t => t.GetType().Name == "WithDamageOverlayInfo"))
				{
					var requires = o.RequiresCondition == null ? "" : (string)o.RequiresCondition.Expression;
					var faction = FactionMask(requires);
					if (faction == 0 && requires != "")
					{
						Console.WriteLine($"  effects: {type} damage overlay (RequiresCondition '{requires}') not supported, left out");
						continue;
					}

					var image = (string)o.Image;
					var off = (WVec)o.Offset;
					dms.WriteByte((byte)faction);
					Be16(dms, off.X); Be16(dms, off.Y); Be16(dms, off.Z);
					var names = new[] { (string)o.StartSequence, (string)o.LoopSequence, (string)o.EndSequence };
					var present = 0;
					for (var k = 0; k < 3; k++)
						if (!string.IsNullOrEmpty(names[k]))
							present |= 1 << k;
					dms.WriteByte((byte)present);
					for (var k = 0; k < 3; k++)
						if ((present & (1 << k)) != 0)
							Seq(dms, image, names[k]);
					overlayCount++;
				}

				using var bms = new MemoryStream();
				var burnCount = 0;
				foreach (dynamic o in infos.Where(t => t.GetType().Name == "WithIdleOverlayInfo"))
				{
					var requires = o.RequiresCondition == null ? "" : (string)o.RequiresCondition.Expression;
					if (!requires.Contains("decoration"))
						continue; // the unconditional ones are D2kImages.OverlayArt's
					var d = Decorations(requires);
					var image = (string)(o.Image ?? rsi.GetImage(info, "atreides"));
					if (d == null)
					{
						Console.WriteLine($"  effects: {type} {o.Sequence} (RequiresCondition '{requires}') not supported, left out");
						continue;
					}

					var off = (WVec)o.Offset;
					bms.WriteByte((byte)d.Value);
					Be16(bms, off.X); Be16(bms, off.Y); Be16(bms, off.Z);
					Seq(bms, image, (string)o.Sequence);
					burnCount++;
				}

				using var tms = new MemoryStream();
				var trailCount = 0;
				foreach (dynamic t in infos.Where(x => x.GetType().Name == "LeavesTrailsInfo"))
				{
					var requires = t.RequiresCondition == null ? "" : (string)t.RequiresCondition.Expression;
					var offsets = ((IEnumerable<WVec>)t.Offsets).ToList();
					if ((requires != "" && requires != "!attacking") || offsets.Count != 1 || offsets[0] != WVec.Zero || (bool)t.VisibleThroughFog)
					{
						Console.WriteLine($"  effects: {type} LeavesTrails (RequiresCondition '{requires}', Offsets, VisibleThroughFog) not supported, left out");
						continue;
					}

					var tseqs = ((IEnumerable<string>)t.Sequences).ToList();
					var terrains = Strings(t.TerrainTypes);
					tms.WriteByte((byte)(((int)t.Type == 1 ? 1 : 0) | ((bool)t.TrailWhileMoving ? 2 : 0) | ((bool)t.TrailWhileStationary ? 4 : 0)
						| ((bool)t.SpawnAtLastPosition ? 8 : 0) | (requires == "!attacking" ? 16 : 0)));
					Be16(tms, (int)t.StartDelay); Be16(tms, (int)t.MovingInterval); Be16(tms, (int)t.StationaryInterval);
					tms.WriteByte((byte)terrains.Count);
					foreach (var tt in terrains)
						Str(tms, tt);
					tms.WriteByte((byte)tseqs.Count);
					foreach (var ts in tseqs)
						Seq(tms, (string)t.Image, ts);
					trailCount++;
				}

				if (emitterCount == 0 && overlayCount == 0 && burnCount == 0 && trailCount == 0)
					continue;
				using var ms = new MemoryStream();
				ms.WriteByte((byte)emitterCount);
				ems.WriteTo(ms);
				ms.WriteByte((byte)overlayCount);
				dms.WriteTo(ms);
				ms.WriteByte((byte)burnCount);
				bms.WriteTo(ms);
				ms.WriteByte((byte)trailCount);
				tms.WriteTo(ms);
				entries.Add(("fxa." + type, TypeFXA1, ms.ToArray()));
				emitterTypes++;
			}

			// ---- players' faction groups (the "<faction>VFX" conditions) ----
			using (var fs = new MemoryStream())
			{
				var players = world.Players.ToList();
				fs.WriteByte((byte)players.Count);
				foreach (var pl in players)
				{
					Str(fs, pl.InternalName);
					var f = pl.Faction.InternalName;
					fs.WriteByte((byte)(f is "atreides" or "fremen" ? 1 : f is "harkonnen" or "corrino" ? 2 : f is "ordos" or "mercenary" or "smuggler" ? 4 : 0));
				}

				entries.Add(("fxf", TypeFXF1, fs.ToArray()));
			}

			Console.WriteLine($"  effect art: {weaponCount} weapons, {emitterTypes} actor types");
		}
	}
}
