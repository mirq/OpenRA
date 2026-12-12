// D2kCombat -- what the native world needs beyond positions and paths to run OpenRA's combat:
// health, hit shapes, armor, target types, auto-target settings, armaments and their weapons,
// TakeCover, terrain damage modifiers, infantry body animation timing (it draws from
// World.SharedRandom), sub-cell offsets and the SharedRandom state. Every value is read from the
// REAL world at tick 0 (resolved traits and infos), never re-parsed from YAML.
//
// Anything the native sim does not model is a hard error here (unsupported projectile, warhead,
// shape, modifier that is not 100%, ...), so a pack never silently describes a different game.
//
// "combat" CMB12 (CMB12: FallsToEarth per actor (aircraft husks), CreateEffect with an Inaccuracy (warhead 8); CMB11: AttackBomber (attack 4), GravityBomb (projectile 5: i32 Velocity x y z, Acceleration x y z), AirstrikePower per actor; CMB10: Cloak, DetectCloaked; CMB9: TemporaryOwnerManager, ExternalConditions, the target types under the Targetable-switching one; CMB8: NukePower per actor, the FireCluster warhead; CMB7: TargetFrozenActors / ForceFireIgnoresActors flags, a Turreted under an AttackFrontal, the turret pause by low power -- Atreides 06; CMB6: AttackTurreted + Turreted, several armaments, Recoil, Bullet.Blockable, BlocksProjectiles,
// Guard / Guardable, ActorMap.LargestBlockingActorRadius -- Atreides 04; CMB5: + the crate actions at the end of each record; CMB2 + projectiles, CreateResource, AttackSwallow, death effects: plan P9; CMB4: DamagesConcrete,
// conditional death effects, SpawnActorOnDeath moved to "units"), big-endian; str = u8 length + ASCII; mask = u32 bit set over the name table:
//   u8 subCellCount; per offset i32 x, y, z; u8 Grid.DefaultSubCell
//   i32 ActorMap.LargestActorRadius; (CMB6) i32 LargestBlockingActorRadius; i32 lobby RandomSeed; i32 SharedRandom.TotalCount at export
//   u8 nameCount; str name (target, damage and armor type names; bit i of a mask = name i)
//   u8 weaponCount; per weapon:
//     str name; i32 Range, MinRange, ReloadDelay, Burst; u8 n, i32 BurstDelays[n]
//     mask ValidTargets, InvalidTargets; u8 CanTargetSelf
//     u8 projectile: 0 none (Impact only through FireWarheadsOnDeath; an armament only notifies);
//       1 InstantHit: i32 Inaccuracy; u8 InaccuracyType (0 Maximum, 1 PerCellIncrement, 2 Absolute);
//       2 Bullet: i32 Speed min, max; i32 LaunchAngle min, max; i32 Inaccuracy; u8 InaccuracyType;
//         i32 BounceCount, BounceRangeModifier, Width; u8 ValidBounceBlockerRelationships; (CMB6) u8 Blockable
//     u8 warheadCount; per warhead: u8 kind
//       kind 1 SpreadDamage: i32 Damage; u8 n; i32 effective range[n]; i32 Falloff[n];
//         mask DamageTypes; u8 DamageCalculationType (0 HitShape, 1 ClosestTargetablePosition,
//         2 CenterPosition); mask ValidTargets, InvalidTargets; u8 ValidRelationships;
//         u8 AffectsParent; u8 n; per versus: u8 armor name index, i32 percent
//       kind 2: no simulation effect here (CreateEffect without Inaccuracy, LeaveSmudge, TargetDamage of
//         a weapon without projectile)
//       kind 3 CreateResource: i32 Size outer, inner; str AddsResourceType
//       kind 4 DamagesConcrete: i32 Damage
//   u16 actorCount (the "world" entry's actors, same order), then u8 templateCount (the "economy"
//   entry's templates, created at cell 0,0: positions are relative to that); per actor, then per template:
//     i32 HP, MaxHP (-1: no Health); u8 hit shape (0 none, 1 circle); i32 circle radius
//     u8 n; per targetable position i32 x, y, z (n = 0: CenterPosition)
//     i16 armor name index (-1: none); mask enabled target types
//     u8 Mobile.AlwaysTurnInPlace; i16 BodyOrientation.QuantizedFacings; i16 CameraPitch;
//     u8 UseClassicPerspectiveFudge
//     u8 AutoTarget; if 1: u8 Stance, u8 allowMovement, u8 AllowTurning, u8 ScanOnIdle,
//       i32 ScanRadius, i32 MinimumScanTimeInterval, MaximumScanTimeInterval;
//       u8 n; per active AutoTargetPriority (priority order): i32 Priority, mask ValidTargets,
//       mask InvalidTargets, u8 ValidRelationships, u8 flags (bit 0 off while attack-moving (AttackMoveCondition); simgaps: bit 1 stance gating present, bit 2 active outside AttackAnything, bit 3 active in AttackAnything, bits 4 / 5 off while attack-moving in those; the list holds both states' priorities)
//     u8 attack (0 none, 1 AttackFrontal, 2 AttackSwallow, 3 AttackTurreted, 4 AttackBomber); if not 0: i16 FacingTolerance; (CMB7) u8 flags
//       (bit 0 TargetFrozenActors, bit 1 ForceFireIgnoresActors);
//       (3: u8 OpportunityFire, PersistentTargeting; i32 RangeMargin; u8 pause: bit 0 build-incomplete, bit 1 low power (CMB7))
//       (2: i32 AttackDelay, ReturnDelay); u8 armamentCount; per armament: u8 weapon index,
//       u8 n, per barrel i32 x, y, z; u8 TargetRelationships; i32 FireDelay; u8 turret (0 none, 1 TakeCover, 2 Turreted);
//       (CMB6) i32 Recoil, RecoilRecovery; turret 2: i32 TurnSpeed, InitialFacing, RealignDelay; i32 Offset x, y, z;
//       i32 QuantizedFacings, LocalOrientation yaw
//     u8 TakeCover; if 1: i32 Duration, SpeedModifier; mask DamageTriggers; u8 n; per modifier:
//       mask damage type, i32 percent; i32 ProneOffset x, y, z; i32 turret Offset x, y, z
//     u8 n; per TerrainModifiesDamage entry: u8 terrain index, i16 percent
//     u8 WithInfantryBody; if 1: i32 MinIdleDelay, MaxIdleDelay; u8 n; per idle sequence i32 length,
//       tick; then the attack sequence standing and prone: u8 exists, i32 length, tick (twice)
//     u8 SpiceBloom; if 1: u8 weapon index, i32 Bursts[2], Range[2], BurstInterval
//     u8 n FireWarheadsOnDeath (can fire); per: u8 truth table (bit harvester-empty + 2 * cruising); u8 weapon, empty weapon (255: none); i32 Chance,
//       LoadedChance; u8 footprint (Footprint on a building); u8 damage source (0 self, 1 killer)
//     u8 n HitShapes; per: u8 type (1 circle: i32 Radius; 2 rectangle: i32 center x, y, quadrant
//       x, y); i32 VerticalTopOffset, VerticalBottomOffset
//     u8 n WithDamageOverlay (enabled); per: u8 Minimum/MaximumDamageState; u8 n, i32 InitialDelay[n];
//       u8 n, i32 LoopCount[n]; Start, Loop, End sequence: u8 exists, i32 length, tick
//     u8 n FireProjectilesOnDeath (can fire); per: u8 truth table; u8 n, u8 weapon index[n]; u8 n, i32 Pieces[n];
//       i32 Range min, max; i32 MinimumDamage, MaximumDamage
//   (CMB5) crate, crate actions, BaseBuilding (see the comment at the crates)
//   (CMB6) u8 BlocksProjectiles; if 1: i32 Height, u8 ValidRelationships; i32 largest HitShape OuterRadius;
//     u8 Guard (with IMove); i32 Guardable.Range (-1: none)
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.GameRules;
using OpenRA.Support;
using OpenRA.Mods.Common.Traits;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kCombat
	{
		public const uint TypeCMB10 = 0x434D4241;
		// The weapons of the last Export, in the native world's index order (D2kSounds' "wsnd.*" entries).
		public static List<(string Name, WeaponInfo Weapon)> LastWeapons = [];

		// gaps-sim: "impf.<weapon>" IMF1 (additive; the native world computes CreateEffectWarhead.IsValidImpact per impact and the
		// game filters the cosmetic impact sounds / explosions with it): u8 n CreateEffect warheads of the weapon (all, in warhead
		// order); per: u8 warhead index, u8 flags (1 ImpactActors, 2 AffectsParent, 4 has ImpactSounds (files that exist), 8 has
		// an explosion (Image + Explosions)), i32 ValidTargets, i32 InvalidTargets (combat type name masks), u8 ValidRelationships,
		// i32 AirThreshold. Only weapons with a sound or an explosion. Written by D2kWorld next to "combat".
		public const uint TypeIMF1 = 0x494D4631;
		public static List<(string Weapon, byte[] Data)> LastImpactFilters = [];
		public const uint TypeCMB12 = 0x434D4243; // CMB12: FallsToEarth, CreateEffect Inaccuracy; CMB11: AttackBomber, GravityBomb, AirstrikePower

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Vec(Stream s, WVec v) { Be32(s, v.X); Be32(s, v.Y); Be32(s, v.Z); }

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			if (b.Length > 255)
				throw new InvalidDataException("name too long: " + v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static T Field<T>(object o, string name) =>
			(T)o.GetType().GetField(name, BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).GetValue(o);

		static IEnumerable<object> Traits(Actor a, string typeName) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().Name == typeName);

		// The value of an explicitly implemented mod interface method (mod interfaces are reached by name).
		static object CallInterface(object trait, string iface, string method, params object[] args)
		{
			var it = trait.GetType().GetInterfaces().First(i => i.Name == iface);
			return it.GetMethod(method).Invoke(trait, args);
		}

		static IEnumerable<object> Implementing(Actor a, string iface) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().GetInterfaces().Any(i => i.Name == iface));

		// ^DisableOnLowPowerOrPowerDown: GrantCondition@IDISABLE "disabled" <- "lowpower || powerdown", lowpower from
		// GrantConditionOnPowerState (Low, Critical); powerdown is never granted (no PowerDown orders, simworld.h).
		static bool DisabledIsLowPower(Actor a)
		{
			static object F(object o, string name) => o?.GetType().GetField(name).GetValue(o);
			var grants = Traits(a, "GrantCondition").Select(t => F(t, "Info")).Where(i => (string)F(i, "Condition") == "disabled").ToList();
			var lowPower = Traits(a, "GrantConditionOnPowerState").Select(t => F(t, "Info")).ToList();
			return grants.Count == 1 && (string)F(F(grants[0], "RequiresCondition"), "Expression") == "lowpower || powerdown" &&
				lowPower.Count == 1 && (string)F(lowPower[0], "Condition") == "lowpower" && F(lowPower[0], "RequiresCondition") == null &&
				F(lowPower[0], "ValidPowerStates").ToString() == "Low, Critical";
		}

		sealed class Names
		{
			public readonly List<string> List = [];

			public int Index(string name)
			{
				var i = List.IndexOf(name);
				if (i < 0)
				{
					List.Add(name);
					i = List.Count - 1;
				}

				if (i >= 32)
					throw new InvalidDataException("more than 32 target/damage/armor type names");
				return i;
			}

			public int Mask(IEnumerable names)
			{
				var m = 0;
				foreach (var n in names)
					m |= 1 << Index((string)n);
				return m;
			}
		}

		// Modifiers the native sim does not model must be neutral (100%) for the whole run: checked at
		// tick 0. The conditional ones (veterancy ranks, damage state) are exported per level and damage
		// state by D2kUnits (probe actors); range modifiers must stay 100% there too.
		static void CheckNeutral(Actor a, string iface, string method, Func<object, object[]> args, params string[] modelled)
		{
			foreach (var t in Implementing(a, iface))
			{
				if (modelled.Contains(t.GetType().Name))
					continue;
				var v = (int)CallInterface(t, iface, method, args(t));
				if (v != 100)
					throw new InvalidDataException($"{a.Info.Name} {a.ActorID}: {t.GetType().Name}.{method} = {v} (not modelled)");
			}
		}

		static void CheckOrder(Actor a, string iface, params string[] order)
		{
			var names = Implementing(a, iface).Select(t => t.GetType().Name).ToList();
			var last = -1;
			foreach (var n in order)
			{
				var i = names.IndexOf(n);
				if (i < 0)
					continue;
				// Several traits of one type (Armament@PRIMARY, @SECONDARY) tick back to back, in trait order.
				var end = names.LastIndexOf(n);
				if (i < last || names.Skip(i).Take(end - i + 1).Any(x => x != n))
					throw new InvalidDataException($"{a.Info.Name}: {iface} trait order differs from the native world's ({string.Join(',', names)})");
				last = end;
			}
		}

		static void WriteStrs(Stream s, IEnumerable<string> v)
		{
			var l = v.ToList();
			s.WriteByte((byte)l.Count);
			foreach (var x in l)
			{
				var b = System.Text.Encoding.ASCII.GetBytes(x);
				s.WriteByte((byte)b.Length);
				s.Write(b, 0, b.Length);
			}
		}

		static int WeaponIndex(List<WeaponInfo> weapons, WeaponInfo w)
		{
			var i = weapons.IndexOf(w);
			if (i < 0)
			{
				weapons.Add(w);
				i = weapons.Count - 1;
			}

			return i;
		}

		// The ruleset's Armor types (Export sets them before the weapons are written).
		static HashSet<string> armorTypes = [];

		static void WriteWeapon(Stream s, string name, WeaponInfo w, Names names, Func<WeaponInfo, int> weaponIndexOf)
		{
			Str(s, name);
			Be32(s, w.Range.Length); Be32(s, w.MinRange.Length); Be32(s, w.ReloadDelay); Be32(s, w.Burst);
			s.WriteByte((byte)w.BurstDelays.Length);
			foreach (var d in w.BurstDelays)
				Be32(s, d);
			Be32(s, names.Mask(w.ValidTargets)); Be32(s, names.Mask(w.InvalidTargets));
			s.WriteByte((byte)(w.CanTargetSelf ? 1 : 0));
			if (w.TargetActorCenter || w.FirstBurstTargetOffset != WVec.Zero || w.FollowingBurstTargetOffset != WVec.Zero)
				throw new InvalidDataException($"weapon {name}: TargetActorCenter / burst target offsets not supported");

			dynamic p = w.Projectile;
			if (p == null)
				s.WriteByte(0); // no projectile: Armament fires nothing (WormJaw); Impact only via FireWarheadsOnDeath
			else if (w.Projectile.GetType().Name == "InstantHitInfo" && !(bool)p.Blockable)
			{
				s.WriteByte(1);
				Be32(s, ((WDist)p.Inaccuracy).Length);
				s.WriteByte((byte)(int)p.InaccuracyType);
			}
			else if (w.Projectile.GetType().Name == "BulletInfo")
			{
				// Bullet: the draws (LaunchAngle, Speed) and the flight length; the arc's height never
				// decides the impact here (pitch 0..255, flat map), so only the end point matters.
				var speed = ((IEnumerable)p.Speed).Cast<WDist>().ToList();
				var angle = ((IEnumerable)p.LaunchAngle).Cast<WAngle>().ToList();
				if (((WDist)p.AirburstAltitude).Length != 0 || ((IEnumerable)p.InvalidBounceTerrain).Cast<object>().Any() ||
					angle.Any(x => x.Angle >= 256) || speed.Count > 2 || angle.Count > 2 ||
					((IEnumerable)p.Sequences).Cast<object>().Count() > 1 || ((IEnumerable)p.TrailSequences).Cast<object>().Count() > 1)
					throw new InvalidDataException($"weapon {name}: Bullet settings not modelled");
				s.WriteByte(2);
				Be32(s, speed[0].Length); Be32(s, speed[^1].Length);
				Be32(s, angle[0].Angle); Be32(s, angle[^1].Angle);
				Be32(s, ((WDist)p.Inaccuracy).Length); s.WriteByte((byte)(int)p.InaccuracyType);
				Be32(s, (int)p.BounceCount); Be32(s, (int)p.BounceRangeModifier); Be32(s, ((WDist)p.Width).Length);
				s.WriteByte((byte)(int)p.ValidBounceBlockerRelationships);
				s.WriteByte((byte)((bool)p.Blockable ? 1 : 0)); // CMB6
			}
			else if (w.Projectile.GetType().Name == "MissileInfo")
			{
				// CMB7: Missile (Projectiles/Missile.cs) on a flat map without JamsMissiles: no terrain height lookahead,
				// no airburst, no terrain binding. Image / TrailImage with one sequence draw nothing (Exts.Random of one).
				if ((bool)p.TerrainHeightAware || ((WDist)p.AirburstAltitude).Length != 0 || !string.IsNullOrEmpty((string)p.BoundToTerrainType) ||
					((IEnumerable)p.Sequences).Cast<object>().Count() > 1 || ((IEnumerable)p.TrailSequences).Cast<object>().Count() > 1)
					throw new InvalidDataException($"weapon {name}: Missile settings not modelled");
				s.WriteByte(3);
				Be32(s, ((WDist)p.Speed).Length); Be32(s, ((WDist)p.MinimumLaunchSpeed).Length); Be32(s, ((WDist)p.MaximumLaunchSpeed).Length);
				Be32(s, ((WAngle)p.MinimumLaunchAngle).Angle); Be32(s, ((WAngle)p.MaximumLaunchAngle).Angle);
				Be32(s, ((WDist)p.Acceleration).Length); Be32(s, (int)p.Arm);
				s.WriteByte((byte)((bool)p.Blockable ? 1 : 0)); Be32(s, ((WDist)p.Width).Length);
				Be32(s, ((WDist)p.Inaccuracy).Length); s.WriteByte((byte)(int)p.InaccuracyType);
				Be32(s, ((WDist)p.LockOnInaccuracy).Length); Be32(s, (int)p.LockOnProbability);
				Be32(s, ((WAngle)p.HorizontalRateOfTurn).Angle); Be32(s, ((WAngle)p.VerticalRateOfTurn).Angle);
				Be32(s, (int)p.Gravity); Be32(s, ((WDist)p.RangeLimit).Length); s.WriteByte((byte)((bool)p.ExplodeWhenEmpty ? 1 : 0));
				Be32(s, ((WDist)p.CruiseAltitude).Length); Be32(s, (int)p.HomingActivationDelay);
				s.WriteByte((byte)((bool)p.AllowSnapping ? 1 : 0)); Be32(s, ((WDist)p.CloseEnough).Length);
			}
			else if (w.Projectile.GetType().Name == "SonicBlastInfo")
			{
				// SonicBlast (OpenRA.Mods.D2k/Projectiles/SonicBlast.cs): a straight blast hitting every DamageInterval ticks
				// with a range falloff; the renderer draws nothing that the sim sees.
				var speed = ((IEnumerable)p.Speed).Cast<WDist>().ToList();
				var falloff = ((IEnumerable)p.Falloff).Cast<int>().ToList();
				var range = ((IEnumerable)p.Range).Cast<WDist>().ToList();
				if (speed.Count > 2 || falloff.Count != range.Count || falloff.Count > 255)
					throw new InvalidDataException($"weapon {name}: SonicBlast settings not modelled");
				s.WriteByte(4);
				s.WriteByte((byte)speed.Count); Be32(s, speed[0].Length); Be32(s, speed[^1].Length);
				Be32(s, (int)p.DamageInterval); Be32(s, ((WDist)p.MinDistance).Length); Be32(s, ((WDist)p.Width).Length);
				Be32(s, ((WDist)p.Inaccuracy).Length); s.WriteByte((byte)(int)p.InaccuracyType);
				s.WriteByte((byte)((bool)p.Blockable ? 1 : 0));
				s.WriteByte((byte)falloff.Count);
				for (var i = 0; i < falloff.Count; i++)
				{
					Be32(s, falloff[i]); Be32(s, range[i].Length);
				}
			}
			else if (w.Projectile.GetType().Name == "GravityBombInfo")
			{
				// CMB11: GravityBomb (Projectiles/GravityBomb.cs): falls by Velocity (+ Acceleration) to the target's height.
				// Image with one sequence draws nothing (Exts.Random of one).
				if (((IEnumerable)p.Sequences).Cast<object>().Count() > 1 || !string.IsNullOrEmpty((string)p.OpenSequence))
					throw new InvalidDataException($"weapon {name}: GravityBomb settings not modelled");
				s.WriteByte(5);
				Vec(s, (WVec)p.Velocity); Vec(s, (WVec)p.Acceleration);
			}
			else
				throw new InvalidDataException($"weapon {name}: projectile {w.Projectile.GetType().Name} not supported");

			s.WriteByte((byte)w.Warheads.Length);
			foreach (var wh in w.Warheads)
			{
				dynamic d = wh;
				// a delay only on cosmetic warheads (DelayedImpact effects without a simulation effect: PlasmaExplosion's smudges)
				if (wh.Delay != 0 && wh.GetType().Name is not "LeaveSmudgeWarhead")
					throw new InvalidDataException($"weapon {name}: delayed warheads not supported");
				switch (wh.GetType().Name)
				{
					case "SpreadDamageWarhead":
					{
						s.WriteByte(1);
						Be32(s, (int)d.Damage);
						var range = Field<IEnumerable>(wh, "effectiveRange").Cast<WDist>().ToList();
						var falloff = ((IEnumerable)d.Falloff).Cast<int>().ToList();
						if (range.Count != falloff.Count)
							throw new InvalidDataException($"weapon {name}: Range/Falloff length mismatch");
						s.WriteByte((byte)range.Count);
						foreach (var r in range)
							Be32(s, r.Length);
						foreach (var f in falloff)
							Be32(s, f);
						Be32(s, names.Mask((IEnumerable)d.DamageTypes));
						s.WriteByte((byte)(int)d.DamageCalculationType);
						Be32(s, names.Mask((IEnumerable)d.ValidTargets)); Be32(s, names.Mask((IEnumerable)d.InvalidTargets));
						s.WriteByte((byte)(int)d.ValidRelationships);
						s.WriteByte((byte)((bool)d.AffectsParent ? 1 : 0));
						// Versus keys are matched to Armor types case-sensitively: a key no armor type has never applies
						// (PlasmaExplosion's "None", "Wood", ...) and is left out
						var versus = ((IEnumerable<KeyValuePair<string, int>>)d.Versus).Where(kv => armorTypes.Contains(kv.Key))
							.OrderBy(kv => kv.Key, StringComparer.Ordinal).ToList();
						s.WriteByte((byte)versus.Count);
						foreach (var kv in versus)
						{
							s.WriteByte((byte)names.Index(kv.Key));
							Be32(s, kv.Value);
						}

						break;
					}

					case "CreateEffectWarhead":
						// Explosions and sounds only (LocalRandom); SharedRandom only with an Inaccuracy (and an explosion to place).
						if (((WDist)d.Inaccuracy).Length == 0 || d.Image == null || !((IEnumerable)d.Explosions).Cast<object>().Any())
						{
							s.WriteByte(2);
							break;
						}

						// CMB12 kind 8: i32 Inaccuracy, u8 ImpactActors, i32 ValidTargets, InvalidTargets, u8 ValidRelationships,
						// u8 AffectsParent, i32 AirThreshold (the impact checks before the draw)
						s.WriteByte(8);
						Be32(s, ((WDist)d.Inaccuracy).Length);
						s.WriteByte((byte)((bool)d.ImpactActors ? 1 : 0));
						Be32(s, names.Mask((IEnumerable)d.ValidTargets)); Be32(s, names.Mask((IEnumerable)d.InvalidTargets));
						s.WriteByte((byte)(int)d.ValidRelationships);
						s.WriteByte((byte)((bool)d.AffectsParent ? 1 : 0));
						Be32(s, ((WDist)d.AirThreshold).Length);
						break;
					case "DestroyResourceWarhead":
					{
						// CMB12 kind 9: i32 Size outer, inner, AirThreshold (every resource type, all of it: d2k's PlasmaExplosion)
						var size = ((IEnumerable)d.Size).Cast<int>().ToList();
						if ((int)(byte)d.ResourceAmount != 0 || ((IEnumerable)d.ResourceTypes).Cast<object>().Any())
							throw new InvalidDataException($"weapon {name}: DestroyResource ResourceAmount / ResourceTypes not modelled");
						s.WriteByte(9);
						Be32(s, size[0]);
						Be32(s, size.Count > 1 && size[1] > 0 ? size[1] : 0);
						Be32(s, ((WDist)d.AirThreshold).Length);
						break;
					}

					case "CreateResourceWarhead":
					{
						var size = ((IEnumerable)d.Size).Cast<int>().ToList();
						s.WriteByte(3);
						Be32(s, size[0]);
						Be32(s, size.Count > 1 && size[1] > 0 ? size[1] : 0);
						Str(s, (string)d.AddsResourceType);
						break;
					}

					case "TargetDamageWarhead" when p == null:
						// never impacts: a weapon without projectile only fires notifications (WormJaw)
						s.WriteByte(2);
						break;
					case "LeaveSmudgeWarhead":
						// SmudgeLayer: LocalRandom / CosmeticRandom only, no simulation effect
						s.WriteByte(2);
						break;
					case "FireClusterWarhead":
					{
						// the Death Hand's DeathHandCluster: projectiles at the footprint's X cells, then RandomClusterCount
						// random x cells (SharedRandom)
						var sub = Field<WeaponInfo>(wh, "weapon");
						var fp = new string(((string)d.Footprint).Where(c => !char.IsWhiteSpace(c)).ToArray());
						var dims = (CVec)d.Dimensions;
						if (fp.Length != dims.X * dims.Y)
							throw new InvalidDataException($"weapon {name}: FireCluster footprint size");
						s.WriteByte(7);
						s.WriteByte((byte)weaponIndexOf(sub));
						Be32(s, (int)d.RandomClusterCount); Be32(s, dims.X); Be32(s, dims.Y);
						Str(s, fp);
						break;
					}

					case "ShakeScreenWarhead":
					case "FlashEffectWarhead":
						s.WriteByte(2); // screen effects only
						break;
					case "DamagesConcreteWarhead":
						s.WriteByte(4);
						Be32(s, (int)d.Damage);
						break;
					case "ChangeOwnerWarhead":
						// the deviator: TemporaryOwnerManager.ChangeOwner (the native world aborts on an impact: not ported yet)
						s.WriteByte(5);
						Be32(s, ((WDist)d.Range).Length); Be32(s, (int)d.Duration);
						Be32(s, names.Mask((IEnumerable)d.ValidTargets)); Be32(s, names.Mask((IEnumerable)d.InvalidTargets));
						s.WriteByte((byte)(int)d.ValidRelationships);
						break;
					case "GrantExternalConditionWarhead":
						s.WriteByte(6);
						Str(s, (string)d.Condition); Be32(s, ((WDist)d.Range).Length); Be32(s, (int)d.Duration);
						Be32(s, names.Mask((IEnumerable)d.ValidTargets)); Be32(s, names.Mask((IEnumerable)d.InvalidTargets));
						s.WriteByte((byte)(int)d.ValidRelationships);
						break;
					default:
						throw new InvalidDataException($"weapon {name}: warhead {wh.GetType().Name} not supported");
				}
			}
		}

		static void WriteSequence(Stream s, OpenRA.Graphics.SequenceSet seqs, string image, string seq)
		{
			if (seq == null || !seqs.HasSequence(image, seq))
			{
				s.WriteByte(0); Be32(s, 0); Be32(s, 0);
				return;
			}

			var sq = seqs.GetSequence(image, seq);
			s.WriteByte(1); Be32(s, sq.Length); Be32(s, sq.Tick);
		}

		// templates: actors created outside the world (D2kEconomy.CreateTemplates) for the types the
		// native world may create; their records follow the world's actors.
		public static byte[] Export(World world, List<Actor> actors, List<Actor> templates, int randomDraws)
		{
			armorTypes = world.Map.Rules.Actors.Values.SelectMany(i => i.TraitInfos<ArmorInfo>()).Select(i => i.Type).Where(t => t != null).ToHashSet();
			var names = new Names();
			var weapons = new List<WeaponInfo>();
			var weaponNames = new List<string>();
			using var body = new MemoryStream();
			var map = world.Map;
			var terrainTypes = map.Rules.TerrainInfo.TerrainTypes;

			Be16(body, actors.Count);
			foreach (var a in actors)
				WriteOne(a);
			body.WriteByte((byte)templates.Count);
			foreach (var a in templates)
				WriteOne(a);

			int Weapon(WeaponInfo w, string wname)
			{
				var wi = WeaponIndex(weapons, w);
				if (wi == weaponNames.Count)
					weaponNames.Add(wname);
				return wi;
			}

			void WriteOne(Actor a)
			{
				var health = a.TraitOrDefault<IHealth>();
				Be32(body, health?.HP ?? -1); Be32(body, health?.MaxHP ?? -1);

				var shapes = Traits(a, "HitShape").ToList();
				// Several shapes (the refinery): written as "other" -- the native world refuses HitShape
				// damage on anything but a single circle.
				if (shapes.Count > 1)
				{
					body.WriteByte(2); Be32(body, 0);
				}
				else if (shapes.Count == 0)
				{
					body.WriteByte(0); Be32(body, 0);
				}
				else
				{
					dynamic shape = ((dynamic)shapes[0]).Info.Type;
					var isCircle = ((object)shape).GetType().Name == "CircleShape";
					body.WriteByte((byte)(isCircle ? 1 : 2));
					Be32(body, isCircle ? ((WDist)shape.Radius).Length : 0);
				}

				// Mobile actors, aircraft and husks target their CenterPosition; others list their (static) positions.
				var mobile = a.TraitsImplementing<IOccupySpace>().FirstOrDefault(t => t.GetType().Name == "Mobile");
				// No IOccupySpace (upgrade.*: produced into the world without a position): nothing targetable.
				var positions = a.OccupiesSpace == null ? [] : a.GetTargetablePositions().ToList();
				// Husks too: Drag moves them (their HitShape follows CenterPosition).
				if (mobile != null || Traits(a, "Aircraft").Any() || Traits(a, "Husk").Any())
				{
					if (positions.Count != 1 || positions[0] != a.CenterPosition)
						throw new InvalidDataException($"{a.Info.Name}: mobile actor with targetable offsets");
					body.WriteByte(0);
				}
				else
				{
					body.WriteByte((byte)positions.Count);
					foreach (var p in positions)
					{
						Be32(body, p.X); Be32(body, p.Y); Be32(body, p.Z);
					}
				}

				var armor = Traits(a, "Armor").Cast<dynamic>().Where(t => !(bool)t.IsTraitDisabled && t.Info.Type != null).ToList();
				if (armor.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one Armor");
				Be16(body, armor.Count == 0 ? -1 : names.Index((string)armor[0].Info.Type));
				Be32(body, names.Mask(a.GetEnabledTargetTypes()));

				if (mobile != null)
				{
					dynamic mi = ((dynamic)mobile).Info;
					if ((bool)mi.TurnsWhileMoving || (bool)mi.CanMoveBackward)
						throw new InvalidDataException($"{a.Info.Name}: TurnsWhileMoving / CanMoveBackward not supported");
					body.WriteByte((byte)((bool)mi.AlwaysTurnInPlace ? 1 : 0));
				}
				else
					body.WriteByte(0);

				var bo = Traits(a, "BodyOrientation").Cast<dynamic>().FirstOrDefault();
				Be16(body, bo != null ? (int)bo.QuantizedFacings : 0);
				Be16(body, bo != null ? ((WAngle)bo.CameraPitch).Angle : 0);
				body.WriteByte((byte)(bo != null && (bool)((dynamic)Field<object>((object)bo, "info")).UseClassicPerspectiveFudge ? 1 : 0));

				// AutoTarget, with the priorities enabled at tick 0 (their conditions follow the stance).
				var at = Traits(a, "AutoTarget").Cast<dynamic>().FirstOrDefault();
				if (at == null || (bool)at.IsTraitDisabled)
					body.WriteByte(0);
				else
				{
					body.WriteByte(1);
					dynamic info = at.Info;
					body.WriteByte((byte)(int)at.Stance);
					body.WriteByte((byte)(Field<bool>((object)at, "allowMovement") ? 1 : 0));
					body.WriteByte((byte)((bool)info.AllowTurning ? 1 : 0));
					body.WriteByte((byte)((bool)info.ScanOnIdle ? 1 : 0));
					Be32(body, (int)info.ScanRadius);
					Be32(body, (int)info.MinimumScanTimeInterval); Be32(body, (int)info.MaximumScanTimeInterval);
					var prios = D2kUnits.Priorities(a);
					body.WriteByte((byte)prios.Count);
					foreach (var (p, flags) in prios)
					{
						Be32(body, p.Priority);
						Be32(body, names.Mask(p.ValidTargets)); Be32(body, names.Mask(p.InvalidTargets));
						body.WriteByte((byte)(int)p.ValidRelationships);
						body.WriteByte((byte)flags); // bit 0 off while attack-moving; bits 1..5 the stance gating (D2kUnits.Priorities)
					}

					if (Implementing(a, "IOverrideAutoTarget").Any(t => t.GetType().Name != "AttackTurreted"))
						throw new InvalidDataException($"{a.Info.Name}: IOverrideAutoTarget not supported");
				}

				// The native engine reads IgnoresCloak (Targetable.TargetableBy) off AttackSwallow: d2k's sandworm has both
				if (Traits(a, "IgnoresCloak").Any() != Traits(a, "AttackSwallow").Any())
					throw new InvalidDataException($"{a.Info.Name}: IgnoresCloak without AttackSwallow (or the reverse) not supported");
				var attacks = Traits(a, "AttackFrontal").Concat(Traits(a, "AttackSwallow")).Concat(Traits(a, "AttackTurreted")).Concat(Traits(a, "AttackBomber")).Cast<dynamic>().ToList();
				if (Implementing(a, "IIssueOrder").Any(t => t.GetType().Name.StartsWith("Attack", StringComparison.Ordinal) && t.GetType().Name is not "AttackFrontal" and not "AttackSwallow" and not "AttackTurreted" and not "AttackBomber" and not "AttackMove"))
					throw new InvalidDataException($"{a.Info.Name}: attack traits other than AttackFrontal not supported");
				if (attacks.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one AttackFrontal");
				var takeCover = Traits(a, "TakeCover").Cast<dynamic>().FirstOrDefault();
				if (attacks.Count == 0)
					body.WriteByte(0);
				else
				{
					var ab = attacks[0];
					var swallow = ((object)ab).GetType().Name == "AttackSwallow";
					var turreted = ((object)ab).GetType().Name == "AttackTurreted";
					var bomber = ((object)ab).GetType().Name == "AttackBomber"; // CMB11: kind 4, the airstrike's ornithopter (no AutoTarget, no orders)
					// AmmoPool without AmmoCondition gates nothing (the ornithopter's: Armament fires on, the count is unused)
					if (bomber && (Traits(a, "AutoTarget").Any() || !a.Info.HasTraitInfo<RejectsOrdersInfo>() ||
						a.Info.TraitInfos<AmmoPoolInfo>().Any(p => p.AmmoCondition != null) || a.Info.HasTraitInfo<ReloadAmmoPoolInfo>()))
						throw new InvalidDataException($"{a.Info.Name}: AttackBomber with AutoTarget / orders not modelled");
					if ((bool)ab.IsTraitDisabled || (bool)ab.Info.AttackRequiresEnteringCell != swallow || (!turreted && (ab.Info.PauseOnCondition != null || ab.Info.RequiresCondition != null)))
						throw new InvalidDataException($"{a.Info.Name}: unsupported AttackFrontal settings");
					body.WriteByte((byte)(swallow ? 2 : turreted ? 3 : bomber ? 4 : 1));
					Be16(body, ((WAngle)ab.Info.FacingTolerance).Angle);
					// CMB7: AttackBase.TargetFrozenActors (bit 0), ForceFireIgnoresActors (bit 1: order targeting only, the UI)
					body.WriteByte((byte)(((bool)ab.Info.TargetFrozenActors ? 1 : 0) | ((bool)ab.Info.ForceFireIgnoresActors ? 2 : 0)));
					if (turreted)
					{
						// CMB6: AttackFollow / AttackTurreted (Attack/AttackFollow.cs). PauseOnCondition only as the
						// make animation's build-incomplete (^Defense): the native world refuses runtime turrets with it.
						dynamic fi = ab.Info;
						var pause = ((BooleanExpression)fi.PauseOnCondition)?.Expression;
						// A template turret (the bot's DefenseTypes) is created with its make animation: paused by
						// build-incomplete; the native world aborts when one is built at runtime.
						// CMB7: "disabled || build-incomplete" (large_gun_turret, ^DisableOnLowPowerOrPowerDown): disabled = lowpower.
						if ((pause != null && pause != "build-incomplete" && !(pause == "disabled || build-incomplete" && DisabledIsLowPower(a))) ||
							fi.RequiresCondition != null || Traits(a, "Rearmable").Any() || ((IEnumerable)fi.Turrets).Cast<string>().Count() != 1)
							throw new InvalidDataException($"{a.Info.Name}: unsupported AttackTurreted settings");
						body.WriteByte((byte)((bool)fi.OpportunityFire ? 1 : 0));
						body.WriteByte((byte)((bool)fi.PersistentTargeting ? 1 : 0));
						Be32(body, ((WDist)fi.RangeMargin).Length);
						// u8 pause: bit 0 build-incomplete, bit 1 disabled (low power)
						body.WriteByte((byte)(pause == null ? 0 : pause == "build-incomplete" ? 1 : 3));
					}
					if (swallow)
					{
						var si = ((object)ab).GetType().GetField("Info").GetValue((object)ab);
						Be32(body, Field<int>(si, "AttackDelay")); Be32(body, Field<int>(si, "ReturnDelay"));
					}

					var arms = ((IEnumerable)ab.Armaments).Cast<dynamic>().ToList();
					body.WriteByte((byte)arms.Count);
					foreach (var arm in arms)
					{
						WeaponInfo w = arm.Weapon;
						var wi = WeaponIndex(weapons, w);
						if (wi == weaponNames.Count)
							weaponNames.Add((string)arm.Info.Weapon);
						body.WriteByte((byte)wi);
						var offsets = ((IEnumerable)arm.Info.LocalOffset).Cast<WVec>().ToList();
						if (((IEnumerable)arm.Info.LocalYaw).Cast<WAngle>().Any(y => y != WAngle.Zero) || ((WDist)arm.Recoil).Length != 0)
							throw new InvalidDataException($"{a.Info.Name}: LocalYaw / recoil at export not supported");
						body.WriteByte((byte)offsets.Count);
						foreach (var o in offsets)
							Vec(body, o);
						body.WriteByte((byte)(int)arm.Info.TargetRelationships);
						Be32(body, (int)arm.Info.FireDelay);
						var turrets = Traits(a, "Turreted").Concat(Traits(a, "TakeCover")).Cast<dynamic>()
							.Where(t => (string)t.Name == (string)arm.Info.Turret).ToList();
						var isTurreted = turrets.Count > 0 && ((object)turrets[0]).GetType().Name == "Turreted";
						// CMB7: a Turreted under an AttackFrontal (siege_tank): Turreted.Tick without an AttackTurreted never turns it.
						if (turrets.Count > 1 || (turrets.Count > 0 && !isTurreted && (takeCover == null || turrets[0] != takeCover)) || (turreted && !isTurreted) ||
							(isTurreted && !turreted && ((object)ab).GetType().Name != "AttackFrontal"))
							throw new InvalidDataException($"{a.Info.Name}: turrets other than TakeCover / the AttackTurreted's Turreted not supported");
						// CMB6: u8 turret (0 none, 1 TakeCover, 2 Turreted); i32 Recoil, RecoilRecovery
						body.WriteByte((byte)(turrets.Count == 0 ? 0 : isTurreted ? 2 : 1));
						Be32(body, ((WDist)arm.Info.Recoil).Length); Be32(body, ((WDist)arm.Info.RecoilRecovery).Length);
						if (isTurreted)
						{
							// Turreted.cs: TurnSpeed, InitialFacing, RealignDelay, Offset; QuantizedFacings (set by
							// WithSpriteTurret: the muzzle's WorldOrientation); LocalOrientation yaw at tick 0.
							var t = turrets[0];
							dynamic tinfo = t.Info;
							if (tinfo.RequiresCondition != null || tinfo.PauseOnCondition != null || (bool)t.IsTraitDisabled ||
								(turreted && !((IEnumerable)((dynamic)ab.Info).Turrets).Cast<string>().Contains((string)t.Name)))
								throw new InvalidDataException($"{a.Info.Name}: unsupported Turreted settings");
							Be32(body, ((WAngle)tinfo.TurnSpeed).Angle); Be32(body, ((WAngle)tinfo.InitialFacing).Angle);
							Be32(body, (int)tinfo.RealignDelay);
							Vec(body, (WVec)tinfo.Offset);
							Be32(body, (int)t.QuantizedFacings);
							Be32(body, ((WAngle)t.LocalOrientation.Yaw).Angle);
						}
					}
				}

				// the saboteur's TakeCover needs "triggered" (its deploy / the script's ExternalCondition: not modelled natively)
				if (takeCover == null || ((bool)takeCover.IsTraitDisabled && ((dynamic)takeCover.Info).RequiresCondition?.Expression == "triggered"))
					body.WriteByte(0);
				else
				{
					dynamic ti = takeCover.Info;
					if ((bool)takeCover.IsTraitDisabled || ((WAngle)takeCover.LocalOrientation.Yaw).Angle != 0)
						throw new InvalidDataException($"{a.Info.Name}: unsupported TakeCover state");
					body.WriteByte(1);
					Be32(body, (int)ti.Duration); Be32(body, (int)ti.SpeedModifier);
					Be32(body, names.Mask((IEnumerable)ti.DamageTriggers));
					var mods = ((IEnumerable<KeyValuePair<string, int>>)ti.DamageModifiers).OrderBy(kv => kv.Key, StringComparer.Ordinal).ToList();
					body.WriteByte((byte)mods.Count);
					foreach (var kv in mods)
					{
						Be32(body, 1 << names.Index(kv.Key));
						Be32(body, kv.Value);
					}

					Vec(body, (WVec)ti.ProneOffset);
					Vec(body, (WVec)ti.Offset);
				}

				var tmd = Traits(a, "TerrainModifiesDamage").Cast<dynamic>().FirstOrDefault();
				var terrainMods = new List<(int Index, int Percent)>();
				if (tmd != null)
					foreach (var kv in (IEnumerable<KeyValuePair<string, int>>)tmd.Info.TerrainModifier)
						for (var i = 0; i < terrainTypes.Length; i++)
							if (terrainTypes[i].Type == kv.Key)
								terrainMods.Add((i, kv.Value));
				body.WriteByte((byte)terrainMods.Count);
				foreach (var (index, percent) in terrainMods.OrderBy(t => t.Index))
				{
					body.WriteByte((byte)index);
					Be16(body, percent);
				}

				var wib = Traits(a, "WithInfantryBody").Cast<dynamic>().FirstOrDefault();
				if (wib == null)
					body.WriteByte(0);
				else
				{
					dynamic wi = wib.Info;
					var image = (string)Traits(a, "RenderSprites").Cast<dynamic>().First().GetImage(a);
					var seqs = map.Sequences;
					body.WriteByte(1);
					Be32(body, (int)wi.MinIdleDelay); Be32(body, (int)wi.MaxIdleDelay);
					var idles = ((IEnumerable)wi.IdleSequences).Cast<string>().ToList();
					body.WriteByte((byte)idles.Count);
					foreach (var seq in idles)
					{
						var sq = seqs.GetSequence(image, seq);
						Be32(body, sq.Length); Be32(body, sq.Tick);
					}

					// WithInfantryBody.Attacking for the (single) armament: NormalizeInfantrySequence.
					if (((IEnumerable)wi.AttackSequences).Cast<object>().Any())
						throw new InvalidDataException($"{a.Info.Name}: per-armament AttackSequences not supported");
					var attack = (string)wi.DefaultAttackSequence;
					var prefix = takeCover != null ? (string)takeCover.Info.ProneSequencePrefix : null;
					WriteSequence(body, seqs, image, string.IsNullOrEmpty(attack) ? null : attack);
					var prone = prefix != null && !string.IsNullOrEmpty(attack) && seqs.HasSequence(image, prefix + attack) ? prefix + attack : attack;
					WriteSequence(body, seqs, image, string.IsNullOrEmpty(attack) ? null : prone);
				}

				// SpiceBloom (plan P9): the weapon its burst fires, Bursts, Range, BurstInterval.
				var bloom = Traits(a, "SpiceBloom").FirstOrDefault();
				if (bloom == null)
					body.WriteByte(0);
				else
				{
					dynamic bi = Field<object>(bloom, "info");
					var bname = ((string)bi.Weapon).ToLowerInvariant();
					if (((IEnumerable)bi.GrowthTerrainTypes).Cast<object>().Any())
						throw new InvalidDataException($"{a.Info.Name}: SpiceBloom.GrowthTerrainTypes not modelled");
					body.WriteByte(1);
					body.WriteByte((byte)Weapon(map.Rules.Weapons[bname], bname));
					var bursts = ((IEnumerable)bi.Bursts).Cast<int>().ToList();
					var brange = ((IEnumerable)bi.Range).Cast<int>().ToList();
					Be32(body, bursts[0]); Be32(body, bursts[1]); Be32(body, brange[0]); Be32(body, brange[1]);
					Be32(body, (int)bi.BurstInterval);
				}

				// FireWarheadsOnDeath (INotifyKilled, in trait order) that can fire: their condition as a truth
				// table over harvester-empty / cruising (D2kUnits.TruthTable).
				var fwods = Traits(a, "FireWarheadsOnDeath").Cast<dynamic>().Where(t => D2kUnits.TruthTable(a, (BooleanExpression)t.Info.RequiresCondition) != 0).ToList();
				body.WriteByte((byte)fwods.Count);
				foreach (var f in fwods)
				{
					dynamic fi = f.Info;
					if (((IEnumerable)fi.DeathTypes).Cast<object>().Any() || (int)fi.DamageThreshold != 0 ||
						(WVec)fi.Offset != WVec.Zero)
						throw new InvalidDataException($"{a.Info.Name}: FireWarheadsOnDeath settings not modelled");
					body.WriteByte((byte)D2kUnits.TruthTable(a, (BooleanExpression)fi.RequiresCondition));
					body.WriteByte((byte)(fi.WeaponInfo == null ? 255 : Weapon((WeaponInfo)fi.WeaponInfo, ((string)fi.Weapon).ToLowerInvariant())));
					body.WriteByte((byte)(fi.EmptyWeaponInfo == null ? 255 : Weapon((WeaponInfo)fi.EmptyWeaponInfo, ((string)fi.EmptyWeapon).ToLowerInvariant())));
					Be32(body, (int)fi.Chance); Be32(body, (int)fi.LoadedChance);
					// ExplosionType.Footprint (0) on a building: one impact per occupied cell
					body.WriteByte((byte)((int)fi.Type == 0 && a.TraitOrDefault<OpenRA.Mods.Common.Traits.Building>() != null ? 1 : 0));
					body.WriteByte((byte)((int)fi.DamageSource == 2 ? 1 : 0)); // 0 Self (Parent: self, no parent here), 1 Killer
				}

				// HitShapes (Bullet bounce checks: AnyValidTargetsInRadius), in trait order.
				body.WriteByte((byte)shapes.Count);
				foreach (var hs in shapes)
				{
					var shape = (object)((dynamic)hs).Info.Type;
					if (((dynamic)hs).Info.Turret != null)
						throw new InvalidDataException($"{a.Info.Name}: turreted HitShape not modelled");
					if (shape.GetType().Name == "CircleShape")
					{
						body.WriteByte(1);
						Be32(body, Field<WDist>(shape, "Radius").Length);
						Be32(body, Field<int>(shape, "VerticalTopOffset")); Be32(body, Field<int>(shape, "VerticalBottomOffset"));
					}
					else if (shape.GetType().Name == "RectangleShape")
					{
						if (Field<WAngle>(shape, "LocalYaw").Angle != 0)
							throw new InvalidDataException($"{a.Info.Name}: rotated rectangle HitShape not modelled");
						body.WriteByte(2);
						var c = Field<int2>(shape, "center");
						var q = Field<int2>(shape, "quadrantSize");
						Be32(body, c.X); Be32(body, c.Y); Be32(body, q.X); Be32(body, q.Y);
						Be32(body, Field<int>(shape, "VerticalTopOffset")); Be32(body, Field<int>(shape, "VerticalBottomOffset"));
					}
					else
						throw new InvalidDataException($"{a.Info.Name}: HitShape {shape.GetType().Name} not modelled");
				}

				// WithDamageOverlay (fire on damaged buildings): its draws. The enabled ones at tick 0 (faction
				// conditions). shortcut: their conditions are assumed not to change during a run.
				var wdos = Traits(a, "WithDamageOverlay").Cast<dynamic>().Where(t => !(bool)t.IsTraitDisabled).ToList();
				if (Environment.GetEnvironmentVariable("PACKBUILDER_TRAITS") != null)
					Console.WriteLine($"  overlays {a.Info.Name}: {wdos.Count} enabled of {Traits(a, "WithDamageOverlay").Count()}");
				body.WriteByte((byte)wdos.Count);
				foreach (var o in wdos)
				{
					dynamic oi = o.Info;
					var oimage = (string)oi.Image;
					body.WriteByte((byte)(int)oi.MinimumDamageState); body.WriteByte((byte)(int)oi.MaximumDamageState);
					var delay = ((IEnumerable)oi.InitialDelay).Cast<int>().ToList();
					var loops = ((IEnumerable)oi.LoopCount).Cast<int>().ToList();
					body.WriteByte((byte)delay.Count);
					foreach (var d in delay)
						Be32(body, d);
					body.WriteByte((byte)loops.Count);
					foreach (var d in loops)
						Be32(body, d);
					WriteSequence(body, map.Sequences, oimage, string.IsNullOrEmpty((string)oi.StartSequence) ? null : (string)oi.StartSequence);
					WriteSequence(body, map.Sequences, oimage, string.IsNullOrEmpty((string)oi.LoopSequence) ? null : (string)oi.LoopSequence);
					WriteSequence(body, map.Sequences, oimage, string.IsNullOrEmpty((string)oi.EndSequence) ? null : (string)oi.EndSequence);
				}

				// FireProjectilesOnDeath (debris) that can fire, in trait order (all before FireWarheadsOnDeath),
				// with their condition's truth table.
				var fpods = Traits(a, "FireProjectilesOnDeath").Cast<dynamic>().Where(t => D2kUnits.TruthTable(a, (BooleanExpression)t.Info.RequiresCondition) != 0).ToList();
				body.WriteByte((byte)fpods.Count);
				foreach (var f in fpods)
				{
					dynamic fi = f.Info;
					if (((IEnumerable)fi.DeathTypes).Cast<object>().Any())
						throw new InvalidDataException($"{a.Info.Name}: FireProjectilesOnDeath settings not modelled");
					body.WriteByte((byte)D2kUnits.TruthTable(a, (BooleanExpression)fi.RequiresCondition));
					var names2 = ((IEnumerable)fi.Weapons).Cast<string>().ToList();
					var infos = ((IEnumerable)fi.WeaponInfos).Cast<WeaponInfo>().ToList();
					body.WriteByte((byte)infos.Count);
					for (var i = 0; i < infos.Count; i++)
						body.WriteByte((byte)Weapon(infos[i], names2[i].ToLowerInvariant()));
					var pieces = ((IEnumerable)fi.Pieces).Cast<int>().ToList();
					body.WriteByte((byte)pieces.Count);
					foreach (var pc in pieces)
						Be32(body, pc);
					var franges = ((IEnumerable)fi.Range).Cast<WDist>().ToList();
					Be32(body, franges[0].Length); Be32(body, franges[1].Length);
					Be32(body, (int)fi.MinimumDamage); Be32(body, (int)fi.MaximumDamage);
				}

				// CMB5: u8 Crate; Crate (Crates/Crate.cs) actions in trait order: u8 n; per action u8 kind (1 GiveCash,
				// 2 Explode, 3 LevelUp, 4 GiveUnit, 5 GiveBaseBuilder, 6 RevealMap (CMB7)), u8 enabled, i32 SelectionShares,
				// TimeDelay, u8 n + str Prerequisites, u8 n + str ExcludedActorTypes; then GiveCash: i32 Amount;
				// Explode: u8 weapon; RevealMap: u8 IncludeAllies; LevelUp: i32 Levels, Range, MaxExtraCollectors; GiveUnit / GiveBaseBuilder:
				// u8 n, per unit u8 template (255: not exported) + i16 locomotor (-1: none), u32 players whose faction is valid (bit per
				// player), and GiveBaseBuilder i32 NoBaseSelectionShares. Then u8 BaseBuilding (the actor has it).
				var crateActions = a.TraitsImplementing<CrateAction>().ToList();
				if (crateActions.Count > 0 && a.TraitOrDefault<Crate>() == null)
					throw new InvalidDataException($"{a.Info.Name}: crate actions without a Crate");
				body.WriteByte((byte)(a.TraitOrDefault<Crate>() != null ? 1 : 0)); // CMB5: is a crate
				static object F(object o, string n) => o.GetType().GetField(n).GetValue(o);
				// left out (they change neither the draw nor the pick): disabled actions of unmodelled kinds, and a
				// GrantExternalConditionCrateAction (campaign crate_script) whose condition no actor type accepts (0 shares)
				crateActions = crateActions.Where(ca => ca.GetType().Name is "GiveCashCrateAction" or "ExplodeCrateAction" or "LevelUpCrateAction" or
					"GiveUnitCrateAction" or "GiveBaseBuilderCrateAction" or "RevealMapCrateAction" || !(ca.IsTraitDisabled ||
					(ca.GetType().Name == "GrantExternalConditionCrateAction" &&
					!map.Rules.Actors.Values.Any(ai => ai.TraitInfos<ExternalConditionInfo>().Any(e => e.Condition == (string)F(ca.Info, "Condition")))))).ToList();
				body.WriteByte((byte)crateActions.Count);
				foreach (var ca in crateActions)
				{
					var ci = ca.Info;
					var kind = ca.GetType().Name switch
					{
						"GiveCashCrateAction" => 1, "ExplodeCrateAction" => 2, "LevelUpCrateAction" => 3,
						"GiveUnitCrateAction" => 4, "GiveBaseBuilderCrateAction" => 5, "RevealMapCrateAction" => 6, "HideMapCrateAction" => 7, _ => 0
					};
					if (kind == 0)
						throw new InvalidDataException($"{a.Info.Name}: crate action {ca.GetType().Name} not modelled");
					body.WriteByte((byte)kind);
					body.WriteByte((byte)(ca.IsTraitDisabled ? 0 : 1));
					Be32(body, ci.SelectionShares); Be32(body, ci.TimeDelay);
					WriteStrs(body, ci.Prerequisites);
					WriteStrs(body, ci.ExcludedActorTypes);
					if (kind == 1)
						Be32(body, (int)F(ci, "Amount"));
					else if (kind == 2)
					{
						var wname = ((string)F(ci, "Weapon")).ToLowerInvariant();
						body.WriteByte((byte)Weapon(map.Rules.Weapons[wname], wname));
					}
					else if (kind == 6 || kind == 7)
						body.WriteByte((byte)((bool)F(ci, "IncludeAllies") ? 1 : 0)); // CMB7 (7: HideMapCrateAction, skirmish)
					else if (kind == 3)
					{
						Be32(body, (int)F(ci, "Levels")); Be32(body, ((WDist)F(ci, "Range")).Length); Be32(body, (int)F(ci, "MaxExtraCollectors"));
					}
					else
					{
						if (F(ci, "Owner") != null)
							throw new InvalidDataException($"{a.Info.Name}: GiveUnitCrateAction.Owner not modelled");
						var units = ((IEnumerable)F(ci, "Units")).Cast<string>().ToList();
						body.WriteByte((byte)units.Count);
						var locos = world.WorldActor.TraitsImplementing<Locomotor>().ToList();
						foreach (var u in units)
						{
							var ti = templates.FindIndex(t => t.Info.Name == u);
							body.WriteByte((byte)(ti < 0 ? 255 : ti));
							var mi = map.Rules.Actors[u].TraitInfoOrDefault<MobileInfo>();
							Be16(body, mi == null ? -1 : locos.FindIndex(l => l.Info.Name == mi.Locomotor));
						}
						var factions = ((IEnumerable)F(ci, "ValidFactions")).Cast<string>().ToList();
						var mask = 0;
						var players = world.Players.ToList();
						if (D2kSkirmish.Active)
						{
							// skirmish: bit i = the i-th faction of the world's FactionInfo list ("skirmish" entry); SimWorld::SkirmishStart maps it
							// onto the lobby players' factions
							var fl = world.WorldActor.Info.TraitInfos<FactionInfo>().ToList();
							for (var i = 0; i < fl.Count; i++)
								if (factions.Count == 0 || factions.Contains(fl[i].InternalName))
									mask |= 1 << i;
						}
						else
							for (var i = 0; i < players.Count; i++)
								if (factions.Count == 0 || factions.Contains(players[i].Faction.InternalName))
									mask |= 1 << i;
						Be32(body, mask);
						if (kind == 5)
							Be32(body, (int)F(ci, "NoBaseSelectionShares"));
					}
				}

				body.WriteByte((byte)(a.Info.HasTraitInfo<BaseBuildingInfo>() ? 1 : 0));

				// CMB6: BlocksProjectiles (walls): u8 has; i32 Height, u8 ValidRelationships; then i32 the largest
				// enabled HitShape OuterRadius (WorldExtensions.FindActorsOnLine's actor width).
				var blocks = Traits(a, "BlocksProjectiles").Cast<dynamic>().ToList();
				if (blocks.Count > 1 || blocks.Any(b => b.Info.RequiresCondition != null))
					throw new InvalidDataException($"{a.Info.Name}: conditional / several BlocksProjectiles not modelled");
				body.WriteByte((byte)blocks.Count);
				if (blocks.Count == 1)
				{
					Be32(body, ((WDist)blocks[0].Info.Height).Length);
					body.WriteByte((byte)(int)blocks[0].Info.ValidRelationships);
				}

				Be32(body, a.EnabledTargetablePositions.OfType<HitShape>().Select(h => h.Info.Type.OuterRadius.Length).DefaultIfEmpty(0).Max());
				// CMB6: u8 Guard (+ IMove: the script's actor.Guard); i32 Guardable.Range (-1: not guardable)
				body.WriteByte((byte)(a.Info.HasTraitInfo<GuardInfo>() && a.Info.HasTraitInfo<IMoveInfo>() ? 1 : 0));
				Be32(body, a.Info.TraitInfoOrDefault<GuardableInfo>()?.Range.Length ?? -1);

				// CMB8: NukePower (the Death Hand; the native world fires it from the Lua ActivateNukePower): u8 present;
				// if 1: u8 MissileWeapon, i32 MissileDelay, FlightDelay, FlightVelocity, the launch offset
				// (BodyOrientation.LocalToWorld(SpawnOffset)) x y z, u8 SkipAscent (or no body), i32 DetonationAltitude,
				// u8 RemoveMissileOnDetonation, u8 trail sequence count (0: no TrailImage), i32 TrailDelay, TrailInterval,
				// i32 CameraRange, CameraSpawnAdvance, CameraRemoveDelay, u8 CameraRelationships.
				var nukes = Traits(a, "NukePower").Where(t => !(bool)((dynamic)t).IsTraitDisabled).ToList();
				if (nukes.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: several NukePowers not modelled");
				body.WriteByte((byte)nukes.Count);
				if (nukes.Count == 1)
				{
					dynamic ni = ((dynamic)nukes[0]).Info;
					var nw = (WeaponInfo)ni.WeaponInfo;
					body.WriteByte((byte)Weapon(nw, ((string)ni.MissileWeapon).ToLowerInvariant()));
					foreach (var wh in nw.Warheads.Where(w => w.GetType().Name == "FireClusterWarhead"))
						Weapon(Field<WeaponInfo>(wh, "weapon"), ((string)((dynamic)wh).Weapon).ToLowerInvariant());
					var orient = a.TraitOrDefault<BodyOrientation>();
					var skip = (bool)ni.SkipAscent || orient == null;
					var off = skip ? WVec.Zero : orient.LocalToWorld((WVec)ni.SpawnOffset);
					Be32(body, (int)ni.MissileDelay); Be32(body, (int)ni.FlightDelay); Be32(body, ((WDist)ni.FlightVelocity).Length);
					Be32(body, off.X); Be32(body, off.Y); Be32(body, off.Z);
					body.WriteByte((byte)(skip ? 1 : 0));
					Be32(body, ((WDist)ni.DetonationAltitude).Length);
					body.WriteByte((byte)((bool)ni.RemoveMissileOnDetonation ? 1 : 0));
					var trail = string.IsNullOrEmpty((string)ni.TrailImage) ? 0 : ((IEnumerable)ni.TrailSequences).Cast<object>().Count();
					body.WriteByte((byte)trail);
					Be32(body, (int)ni.TrailDelay); Be32(body, (int)ni.TrailInterval);
					if (!(bool)ni.RevealGeneratedShroud && ((WDist)ni.CameraRange).Length != 0)
						throw new InvalidDataException($"{a.Info.Name}: NukePower camera with PassiveVisibility not modelled");
					Be32(body, ((WDist)ni.CameraRange).Length); Be32(body, (int)ni.CameraSpawnAdvance); Be32(body, (int)ni.CameraRemoveDelay);
					body.WriteByte((byte)(int)ni.CameraRelationships);
				}

				// CMB11: AirstrikePower: u8 present; if 1: u8 UnitType template, u8 CameraActor template (255: none),
				// i32 SquadSize, SquadOffset x y z, QuantizedFacings, Cordon, CameraRemoveDelay, the unit's CruiseAltitude
				var strikes = a.TraitsImplementing<AirstrikePower>().Where(t => !t.IsTraitDisabled).ToList();
				if (strikes.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: several AirstrikePowers not modelled");
				body.WriteByte((byte)strikes.Count);
				if (strikes.Count == 1)
				{
					var si = (AirstrikePowerInfo)strikes[0].Info;
					var ut = templates.FindIndex(t => t.Info.Name == si.UnitType.ToLowerInvariant());
					var ct = si.CameraActor == null ? 255 : templates.FindIndex(t => t.Info.Name == si.CameraActor.ToLowerInvariant());
					if (ut < 0 || ct < 0)
						throw new InvalidDataException($"{a.Info.Name}: AirstrikePower actors missing from the templates");
					body.WriteByte((byte)ut); body.WriteByte((byte)ct);
					Be32(body, si.SquadSize); Vec(body, si.SquadOffset); Be32(body, si.QuantizedFacings);
					Be32(body, si.Cordon.Length); Be32(body, si.CameraRemoveDelay);
					Be32(body, map.Rules.Actors[si.UnitType.ToLowerInvariant()].TraitInfo<AircraftInfo>().CruiseAltitude.Length);
				}

				// CMB9: u8 TemporaryOwnerManager; u8 n + str the actor's ExternalCondition names; u8 a Targetable-switching
				// one (the deviator's "unit-captured"); if 1: str condition, i32 the enabled TargetTypes while it is granted
				body.WriteByte((byte)(a.TraitOrDefault<TemporaryOwnerManager>() != null ? 1 : 0));
				var externals = a.TraitsImplementing<ExternalCondition>().Select(e => e.Info.Condition).Distinct().ToList();
				WriteStrs(body, externals);
				var switching = externals.Where(c => a.Info.TraitInfos<TargetableInfo>().Any(t => t.RequiresCondition?.Variables.Contains(c) == true)).ToList();
				if (switching.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: several Targetable-switching ExternalConditions not modelled");
				body.WriteByte((byte)switching.Count);
				if (switching.Count == 1)
				{
					var token = a.GrantCondition(switching[0]);
					var captured = names.Mask(a.GetEnabledTargetTypes());
					a.RevokeCondition(token);
					Str(body, switching[0]);
					Be32(body, captured);
				}

				// CMB10: Cloak: u8 present; if 1: i32 InitialDelay, CloakDelay, UncloakOn, u8 damage states pausing it
				// (GrantConditionOnDamageState -> PauseOnCondition). DetectCloaked: u8 present; if 1: i32 Range, u8 gated
				// by "!disabled" (the outpost at low power). Detection types are all "Cloak" in d2k (checked).
				var cloaks = a.TraitsImplementing<Cloak>().ToList();
				if (cloaks.Count > 1 || cloaks.Any(c => c.IsTraitDisabled || c.Info.CloakedCondition != null || c.Info.CloakType != null ||
					c.Info.DetectionTypes != new OpenRA.Primitives.BitSet<DetectionType>("Cloak") || c.Info.UncloakOn.HasFlag(UncloakType.Move) ||
					a.Info.HasTraitInfo<FrozenUnderFogInfo>()))
					throw new InvalidDataException($"{a.Info.Name}: Cloak settings not modelled");
				body.WriteByte((byte)cloaks.Count);
				if (cloaks.Count == 1)
				{
					var ci = cloaks[0].Info;
					Be32(body, ci.InitialDelay); Be32(body, ci.CloakDelay); Be32(body, (int)ci.UncloakOn);
					var pauseStates = 0;
					if (ci.PauseOnCondition != null)
					{
						var pv = ci.PauseOnCondition.Variables.ToList();
						var g = a.Info.TraitInfos<GrantConditionOnDamageStateInfo>().Where(x => pv.Count == 1 && x.Condition == pv[0] && ci.PauseOnCondition.Expression == pv[0]).ToList();
						if (g.Count != 1)
							throw new InvalidDataException($"{a.Info.Name}: Cloak.PauseOnCondition not modelled");
						pauseStates = (int)g[0].ValidDamageStates;
					}

					body.WriteByte((byte)pauseStates);
				}

				var detects = a.TraitsImplementing<DetectCloaked>().ToList();
				if (detects.Count > 1 || detects.Any(d => d.Info.DetectionTypes != new OpenRA.Primitives.BitSet<DetectionType>("Cloak") ||
					(d.Info.RequiresCondition != null && d.Info.RequiresCondition.Expression != "!disabled") ||
					a.TraitsImplementing<IDetectCloakedModifier>().Any()))
					throw new InvalidDataException($"{a.Info.Name}: DetectCloaked settings not modelled");
				body.WriteByte((byte)detects.Count);
				if (detects.Count == 1)
				{
					Be32(body, detects[0].Info.Range.Length);
					body.WriteByte((byte)(detects[0].Info.RequiresCondition != null ? 1 : 0));
				}

				// CMB12: FallsToEarth: u8 present; if 1: u8 Explosion weapon (255: none), i32 MaximumSpinSpeed (-1: no limit),
				// u8 Moves, i32 Velocity
				var fte = a.Info.TraitInfoOrDefault<FallsToEarthInfo>();
				body.WriteByte((byte)(fte != null ? 1 : 0));
				if (fte != null)
				{
					body.WriteByte((byte)(fte.ExplosionWeapon == null ? 255 : Weapon(fte.ExplosionWeapon, fte.Explosion.ToLowerInvariant())));
					Be32(body, fte.MaximumSpinSpeed?.Angle ?? -1);
					body.WriteByte((byte)(fte.Moves ? 1 : 0));
					Be32(body, fte.Velocity.Length);
				}

				// CMB12: Demolishable: u8 flags (0: none; 1 present, 8 its Condition is "being-demolished" (none: the sietch), 2 that
				// pauses Mobile, 4 it disables Sellable); Demolition: u8 present; if 1: i32 DetonationDelay, u8 EnterBehaviour (0 Exit, 1 Suicide,
				// 2 Dispose), i32 DamageTypes, u8 TargetRelationships
				var demolishable = a.TraitsImplementing<Demolishable>().ToList();
				if (demolishable.Count > 1 || demolishable.Any(d => d.IsTraitDisabled || d.Info.RequiresCondition != null || (d.Info.Condition != null && d.Info.Condition != "being-demolished")))
					throw new InvalidDataException($"{a.Info.Name}: Demolishable settings not modelled");
				var demoFlags = demolishable.Count;
				if (demoFlags != 0 && demolishable[0].Info.Condition != null)
					demoFlags |= 8;
				if ((demoFlags & 8) != 0 && a.Info.TraitInfoOrDefault<MobileInfo>()?.PauseOnCondition?.Variables.Contains("being-demolished") == true)
					demoFlags |= 2;
				if ((demoFlags & 8) != 0 && a.Info.TraitInfoOrDefault<SellableInfo>()?.RequiresCondition?.Variables.Contains("being-demolished") == true)
					demoFlags |= 4;
				body.WriteByte((byte)demoFlags);
				// Demolition is internal: read through reflection
				var demolition = Traits(a, "Demolition").ToList();
				object DemoInfo(object t) => Field<object>(t, "Info");
				if (demolition.Count > 1 || demolition.Any(d => (bool)d.GetType().GetProperty("IsTraitDisabled").GetValue(d) ||
					Field<BooleanExpression>(DemoInfo(d), "RequiresCondition") != null))
					throw new InvalidDataException($"{a.Info.Name}: Demolition settings not modelled");
				body.WriteByte((byte)demolition.Count);
				if (demolition.Count == 1)
				{
					var di = DemoInfo(demolition[0]);
					Be32(body, Field<int>(di, "DetonationDelay"));
					body.WriteByte((byte)Convert.ToInt32(Field<object>(di, "EnterBehaviour")));
					Be32(body, names.Mask((IEnumerable)Field<object>(di, "DamageTypes")));
					body.WriteByte((byte)Convert.ToInt32(Field<object>(di, "TargetRelationships")));
				}

				var killedOrder = Implementing(a, "INotifyKilled").Select(t => t.GetType().Name).ToList();
				if (killedOrder.LastIndexOf("FireProjectilesOnDeath") > killedOrder.IndexOf("FireWarheadsOnDeath") && killedOrder.Contains("FireWarheadsOnDeath"))
					throw new InvalidDataException($"{a.Info.Name}: FireProjectilesOnDeath after FireWarheadsOnDeath not modelled");

				// SpawnActorOnDeath of a unit killed by damage (husks): the "units" entry (D2kUnits).

				// The native world calls these traits in a fixed order (SimWorld::TraitTicks, TickIdle,
				// InflictDamage): the actor's trait order must agree.
				CheckOrder(a, "ITick", "RenderSprites", "Mobile", "WithInfantryBody", "TakeCover", "AttackFrontal", "AutoTarget", "Armament");
				CheckOrder(a, "INotifyIdle", "WithInfantryBody", "AutoTarget");
				CheckOrder(a, "INotifyDamage", "TakeCover", "AutoTarget");

				// Modifiers the native sim does not model must be 100% (TakeCover and terrain are modelled).
				CheckNeutral(a, "IDamageModifier", "GetDamageModifier", _ => [a, null], "TakeCover", "TerrainModifiesDamage");
				CheckNeutral(a, "ISpeedModifier", "GetSpeedModifier", _ => [], "TakeCover", "Harvester");
				CheckNeutral(a, "IFirepowerModifier", "GetFirepowerModifier", _ => [], []);
				CheckNeutral(a, "IReloadModifier", "GetReloadModifier", _ => [], []);
				CheckNeutral(a, "IRangeModifier", "GetRangeModifier", _ => [], []);
				CheckNeutral(a, "IInaccuracyModifier", "GetInaccuracyModifier", _ => [], []);
			}

			// Player-level damage modifiers apply to every actor's damage.
			foreach (var p in world.Players)
				CheckNeutral(p.PlayerActor, "IDamageModifier", "GetDamageModifier", _ => [p.PlayerActor, null], []);

			using var ms = new MemoryStream();
			var grid = map.Grid;
			ms.WriteByte((byte)grid.SubCellOffsets.Length);
			foreach (var o in grid.SubCellOffsets)
				Vec(ms, o);
			ms.WriteByte((byte)grid.DefaultSubCell);
			Be32(ms, ((WDist)((dynamic)world.ActorMap).LargestActorRadius).Length);
			Be32(ms, ((WDist)((dynamic)world.ActorMap).LargestBlockingActorRadius).Length); // CMB6
			Be32(ms, world.LobbyInfo.GlobalSettings.RandomSeed);
			Be32(ms, randomDraws);

			// FireCluster's IsValidAgainst(terrain target): the native world takes every terrain type's TargetTypes as "Ground"
			if (map.Rules.TerrainInfo.TerrainTypes.Any(t => t.TargetTypes != new OpenRA.Primitives.BitSet<TargetableType>("Ground")))
				throw new InvalidDataException("terrain TargetTypes other than Ground not modelled");
			names.Index("Ground");

			// Missile homing ignores JamsMissiles (none in d2k; CMB7).
			if (map.Rules.Actors.Values.Any(ai => ai.HasTraitInfo<JamsMissilesInfo>()))
				throw new InvalidDataException("JamsMissiles not modelled");

			// Weapons first add their names to the table; the table is written before them.
			using var weaponStream = new MemoryStream();
			weaponStream.WriteByte((byte)weapons.Count);
			for (var i = 0; i < weapons.Count; i++)
				WriteWeapon(weaponStream, weaponNames[i], weapons[i], names, x => weapons.IndexOf(x));

			// gaps-sim: the CreateEffect warheads' impact filters (type names join the table; it is written below)
			names.Index("Ground");
			names.Index("Air");
			LastImpactFilters = [];
			for (var i = 0; i < weapons.Count; i++)
			{
				using var fs = new MemoryStream();
				var n = 0;
				var any = false;
				for (var wi = 0; wi < weapons[i].Warheads.Length; wi++)
				{
					if (weapons[i].Warheads[wi].GetType().Name != "CreateEffectWarhead")
						continue;
					dynamic d = weapons[i].Warheads[wi];
					var sounds = ((IEnumerable<string>)d.ImpactSounds).Any(s => world.Map.Exists(s));
					var explosion = d.Image != null && ((IEnumerable)d.Explosions).Cast<object>().Any();
					any |= sounds || explosion;
					fs.WriteByte((byte)wi);
					fs.WriteByte((byte)(((bool)d.ImpactActors ? 1 : 0) | ((bool)d.AffectsParent ? 2 : 0) | (sounds ? 4 : 0) | (explosion ? 8 : 0)));
					Be32(fs, names.Mask((IEnumerable)d.ValidTargets));
					Be32(fs, names.Mask((IEnumerable)d.InvalidTargets));
					fs.WriteByte((byte)(int)d.ValidRelationships);
					Be32(fs, ((WDist)d.AirThreshold).Length);
					n++;
				}

				if (any)
				{
					var data = new byte[1 + fs.Length];
					data[0] = (byte)n;
					fs.ToArray().CopyTo(data, 1);
					LastImpactFilters.Add((weaponNames[i], data));
				}
			}

			ms.WriteByte((byte)names.List.Count);
			foreach (var n in names.List)
				Str(ms, n);
			weaponStream.WriteTo(ms);
			body.WriteTo(ms);
			LastWeapons = weapons.Select((x, i) => (weaponNames[i], x)).ToList(); // read by D2kSounds (additive)
			Console.WriteLine($"  combat: {weapons.Count} weapons, {names.List.Count} type names, random draws before tick 0: {randomDraws}");
			return ms.ToArray();
		}
	}
}
