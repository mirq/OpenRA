// D2kUnits -- what a whole game of a mission needs beyond P4..P9 (the rest of 01a / 01b), read from
// the REAL world at tick 0 (resolved traits; conditions evaluated by OpenRA itself):
//   * concrete (BuildableTerrainLayer strength, DamagesConcreteWarhead in "combat" CMB4),
//   * veterancy (GivesExperience, GainsExperience and the modifiers its rank conditions enable),
//     the damage-state speed modifiers (GrantConditionOnDamageState), ChangesHealth,
//   * what a killed unit leaves (SpawnActorOnDeath: husks), the husk itself (Husk, GrantRandomCondition),
//   * crushing (Crushable, Locomotor.Crushes) and Target.RequiresForceFire.
// Modifier lists come from a probe actor of the same type and owner (created outside the world):
// GainsExperience.GiveLevels and the damage-state condition granted by hand, then every
// IDamageModifier / IFirepowerModifier / ISpeedModifier / IReloadModifier / IInaccuracyModifier is
// asked for its value (the ones the native world models itself are left out). Anything not modelled
// is a hard error.
//
// "units" UNT3 (UNT2: + SpawnActorOnDeath.Offset; UNT3: + capturing), big-endian; str = u8 length + ASCII:
//   i32 BuildableTerrainLayer.MaxStrength (0: no layer)
//   u16 n; per cell with concrete at tick 0 (row-major): i16 x, y; i32 strength
//   u8 n crush class names; str name (bit i of a crush mask = name i)
//   u8 locomotorCount ("world" order); per locomotor: u32 Crushes mask
//   u16 actorCount ("world" order), then u8 templateCount ("economy" templates); per record:
//     i32 GivesExperience experience (-1: none); u8 ValidRelationships; i32 ActorExperienceModifier
//     u8 GainsExperience MaxLevel (0: none); i32 RequiredExperience[MaxLevel]; i32 Experience now
//     u8 GrantConditionOnDamageState ValidDamageStates (DamageState flags, 0: none)
//     per level 0..MaxLevel, per damage condition 0..(1 if any): 5 lists (damage, firepower, speed,
//       reload, inaccuracy): u8 n, i32 percent[n] (only values other than 100)
//     u8 n ChangesHealth; per: i32 Step, PercentageStep, Delay, StartIfBelow, DamageCooldown;
//       u32 enabled per level (bit L); i32 ticks, damageTicks now
//     u8 n SpawnActorOnDeath fired by a kill (not the bloom's / KillsSelf's: "economy", "creeps");
//       per: u8 template index (255: not a template, the native world aborts); i32 Probability;
//       u8 OwnerType (0 Victim, 1 Killer, 2 InternalName); u8 InternalOwner player index;
//       u8 SpawnAfterDefeat; u8 enabled truth table, bit (harvester-empty + 2 * cruising); u8 the number
//       of (exported) FireProjectilesOnDeath before it in the INotifyKilled order (its draw sits there); (UNT2) i16 Offset x, y
//     u8 Husk; if 1: u8 locomotor index (DragAndCrush; 255: none); u8 GrantRandomCondition count
//       (0: none; the husk draws SharedRandom.Next(count) when created)
//     u8 Crushable (enabled); if 1: u32 CrushClasses mask; u8 CrushedByFriendlies; i32 WarnProbability
//     u8 Target.RequiresForceFire; u8 Immobile with OccupiesSpace (in the ActorMap at its location)
//     i32 DockClientManager.OccupancyCostModifier (0: none); i32 Aircraft.IdleSpeed (-1: Speed);
//     i16 Aircraft.IdleTurnSpeed (-1: TurnSpeed)
//     (UNT3) u8 CaptureManager; if 1: u8 PreventsAutoTarget; u8 n Captures; per: u32 CaptureTypes mask, u8 ValidRelationships,
//       i32 CaptureDelay, u8 ConsumedByCapture; u8 n Capturable; per: u32 Types mask, u8 RequiresCondition !build-incomplete,
//       u8 CancelActivity; u8 capture not modelled (TransformOnCapture, StoresPlayerResources, DockHost, Cargo, Carryall)
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Mods.Common;
using OpenRA.Mods.Common.Traits;
using OpenRA.Mods.D2k.Traits;
using OpenRA.Primitives;
using OpenRA.Support;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kUnits
	{
		public const uint TypeUNT3 = 0x554E5433;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static T Field<T>(object o, string name) =>
			(T)o.GetType().GetField(name, BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).GetValue(o);

		static IEnumerable<object> Traits(Actor a, string typeName) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().Name == typeName);

		static IEnumerable<object> Implementing(Actor a, string iface) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().GetInterfaces().Any(i => i.Name == iface));

		static object CallInterface(object trait, string iface, string method, params object[] args)
		{
			var it = trait.GetType().GetInterfaces().First(i => i.Name == iface);
			return it.GetMethod(method).Invoke(trait, args);
		}

		static readonly string[] ModIfaces = ["IDamageModifier", "IFirepowerModifier", "ISpeedModifier", "IReloadModifier", "IInaccuracyModifier"];
		static readonly string[] ModMethods = ["GetDamageModifier", "GetFirepowerModifier", "GetSpeedModifier", "GetReloadModifier", "GetInaccuracyModifier"];

		// The native world applies these itself (TakeCover, TerrainModifiesDamage, Harvester's load).
		static readonly string[][] ModModelled = [["TakeCover", "TerrainModifiesDamage"], [], ["TakeCover", "Harvester"], [], []];

		static List<int> Modifiers(Actor a, int kind)
		{
			var r = new List<int>();
			foreach (var t in Implementing(a, ModIfaces[kind]))
			{
				if (ModModelled[kind].Contains(t.GetType().Name))
					continue;
				var v = (int)CallInterface(t, ModIfaces[kind], ModMethods[kind], kind == 0 ? [a, null] : []);
				if (v != 100)
					r.Add(v);
			}

			return r;
		}

		static void WriteList(Stream s, List<int> l)
		{
			s.WriteByte((byte)l.Count);
			foreach (var v in l)
				Be32(s, v);
		}

		// The SpawnActorOnDeath / FireProjectilesOnDeath / FireWarheadsOnDeath condition as a truth table
		// over the conditions the native world tracks (bit 0 harvester-empty, 1 cruising, 2 being-demolished);
		// every other variable keeps the actor's value at export. Shared with D2kCombat.
		// No condition, or one that is always true in the native world: "!overload" / "!meltdown" (the devastator's
		// GrantConditionOnDeploy@REACTOR is not ported, no deploy order reaches it).
		public static bool Unconditional(BooleanExpression expr) =>
			expr == null || expr.Expression is "!overload" or "!meltdown";

		public static int TruthTable(Actor a, BooleanExpression expr)
		{
			if (expr == null)
				return 255;
			foreach (var v in expr.Variables)
				// kamikadze: the saboteur's, granted by its KillsSelf on "triggered" (not modelled natively: never granted)
				if (v is not "harvester-empty" and not "cruising" and not "being-demolished" and not "overload" and not "meltdown" and not "kamikadze")
					throw new InvalidDataException($"{a.Info.Name}: death trait condition {expr.Expression} not modelled");
			var current = Field<Dictionary<string, int>>(a, "conditionCache");
			var table = 0;
			for (var bit = 0; bit < 8; bit++)
			{
				var d = new Dictionary<string, int>(current)
				{
					["harvester-empty"] = bit & 1,
					["cruising"] = (bit >> 1) & 1,
					["being-demolished"] = (bit >> 2) & 1,

					// the devastator's GrantConditionOnDeploy@REACTOR is not ported (no deploy order reaches it)
					["overload"] = 0,
					["meltdown"] = 0
				};
				if (expr.Evaluate(d))
					table |= 1 << bit;
			}

			return table;
		}

		// AutoTarget's active priorities, each with whether AttackMoveActivity's AttackMoveCondition turns
		// it off (GrantCondition@IGNORECREEPS for bot owners: AutoTargetPriority@CREEPS), found by granting
		// the condition on the actor and revoking it again. Shared with D2kCombat and D2kScript.
		// Stance gating (simgaps): the list holds every AutoTargetPriority that is active in the unit's CURRENT stance or
		// in the opposite "attack anything" state (the d2k rules' AutoTargetPriority conditions only read
		// stance-attackanything), each with a flags byte: bit 0 off while attack-moving (as before, at the current
		// stance), bit 1 gating present, bit 2 active outside AttackAnything, bit 3 active in AttackAnything,
		// bit 4 / 5 the same off-while-attack-moving for the two states. Old packs (bit 1 clear) mean "always in the list".
		public static List<(AutoTargetPriorityInfo Priority, int Flags)> Priorities(Actor a)
		{
			var autoTarget = a.Trait<AutoTarget>();
			static List<AutoTargetPriorityInfo> Active(AutoTarget x) =>
				((IEnumerable<AutoTargetPriorityInfo>)typeof(AutoTarget).GetField("activeTargetPriorities",
					BindingFlags.Instance | BindingFlags.NonPublic).GetValue(x)).ToList();
			var cond = a.Info.TraitInfoOrDefault<AttackMoveInfo>()?.AttackMoveCondition;

			// (active, active while attack-moving) of the actor in its current stance
			(List<AutoTargetPriorityInfo> Now, List<AutoTargetPriorityInfo> Moving) State()
			{
				var now = Active(autoTarget);
				if (cond == null)
					return (now, now);
				var token = a.GrantCondition(cond);
				var moving = Active(autoTarget);
				a.RevokeCondition(token);
				if (moving.Any(p => !now.Contains(p)))
					throw new InvalidDataException($"{a.Info.Name}: AutoTargetPriority enabled by attack-move not modelled");
				return (now, moving);
			}

			var initial = autoTarget.Stance;
			var cur = State();
			if (!a.Info.HasTraitInfo<AutoTargetInfo>() || !a.Info.TraitInfo<AutoTargetInfo>().EnableStances ||
				!a.Info.TraitInfo<AutoTargetInfo>().ConditionByStance.Any())
				return cur.Now.Select(p => (p, cur.Moving.Contains(p) ? 0 : 1)).ToList();

			// d2k: only the AttackAnything stance has a condition; the other three share one priority set.
			var otherStance = initial == UnitStance.AttackAnything ? UnitStance.Defend : UnitStance.AttackAnything;
			if (a.Info.TraitInfo<AutoTargetInfo>().ConditionByStance.Keys.Any(k => k != UnitStance.AttackAnything))
				throw new InvalidDataException($"{a.Info.Name}: stance conditions other than AttackAnything not modelled");
			autoTarget.SetStance(a, otherStance);
			var other = State();
			autoTarget.SetStance(a, initial);
			var aa = initial == UnitStance.AttackAnything ? cur : other;
			var non = initial == UnitStance.AttackAnything ? other : cur;

			var all = a.TraitsImplementing<AutoTargetPriority>().OrderByDescending(t => t.Info.Priority).Select(t => t.Info).ToList();
			var result = new List<(AutoTargetPriorityInfo, int)>();
			foreach (var p in all)
			{
				var inNon = non.Now.Contains(p);
				var inAA = aa.Now.Contains(p);
				if (!inNon && !inAA)
					continue;
				var cs = initial == UnitStance.AttackAnything ? aa : non;
				var flags = (cs.Moving.Contains(p) ? 0 : 1) | 2 | (inNon ? 4 : 0) | (inAA ? 8 : 0) |
					(inNon && !non.Moving.Contains(p) ? 16 : 0) | (inAA && !aa.Moving.Contains(p) ? 32 : 0);
				result.Add((p, flags));
			}

			return result;
		}

		public static byte[] Export(World world, List<Actor> actors, List<string> templateNames, List<Actor> templates)
		{
			using var s = new MemoryStream();
			var map = world.Map;
			var btl = world.WorldActor.TraitOrDefault<BuildableTerrainLayer>();
			Be32(s, btl != null ? world.WorldActor.Info.TraitInfo<BuildableTerrainLayerInfo>().MaxStrength : 0);
			var concrete = new List<(CPos Cell, int Strength)>();
			if (btl != null)
			{
				var strength = Field<CellLayer<int>>(btl, "strength");
				for (var y = 0; y < map.MapSize.Height; y++)
					for (var x = 0; x < map.MapSize.Width; x++)
						if (strength[new CPos(x, y)] > 0)
							concrete.Add((new CPos(x, y), strength[new CPos(x, y)]));
			}

			Be16(s, concrete.Count);
			foreach (var (c, v) in concrete)
			{
				Be16(s, c.X); Be16(s, c.Y); Be32(s, v);
			}

			var captureNames = new List<string>();
			int CaptureMask<T>(BitSet<T> types)
				where T : class
			{
				var m = 0;
				foreach (var c in types)
				{
					if (!captureNames.Contains(c))
						captureNames.Add(c);
					m |= 1 << captureNames.IndexOf(c);
				}

				return m;
			}

			var crushNames = new List<string>();
			int CrushMask(IEnumerable<string> classes)
			{
				var m = 0;
				foreach (var c in classes)
				{
					if (!crushNames.Contains(c))
						crushNames.Add(c);
					m |= 1 << crushNames.IndexOf(c);
				}

				return m;
			}

			var locomotors = world.WorldActor.TraitsImplementing<Locomotor>().ToList();
			var locoMasks = locomotors.Select(l => CrushMask(l.Info.Crushes)).ToList();

			using var body = new MemoryStream();
			Be16(body, actors.Count);
			foreach (var a in actors)
				WriteOne(body, a, false);
			body.WriteByte((byte)templates.Count);
			foreach (var a in templates)
				WriteOne(body, a, true);

			void WriteOne(Stream b, Actor a, bool template)
			{
				// GivesExperience (internal: reflection)
				var gives = Traits(a, "GivesExperience").FirstOrDefault();
				if (gives == null)
				{
					Be32(b, -1); b.WriteByte(0); Be32(b, 0);
				}
				else
				{
					var gi = Field<object>(gives, "info");
					if (Implementing(a, "IGivesExperienceModifier").Any() || a.TraitsImplementing<object>().Any(t => t.GetType().GetInterfaces().Any(i => i.Name == "IGainsExperienceModifier")))
						throw new InvalidDataException($"{a.Info.Name}: experience modifiers not modelled");
					// gaps-sim: PlayerExperience.GiveExperience(exp * PlayerExperienceModifier / 100): the native world hard-codes 1
					if (Field<int>(gi, "PlayerExperienceModifier") != 1)
						throw new InvalidDataException($"{a.Info.Name}: GivesExperience.PlayerExperienceModifier other than 1 not modelled");
					Be32(b, Field<int>(gives, "exp"));
					b.WriteByte((byte)(int)Field<PlayerRelationship>(gi, "ValidRelationships"));
					Be32(b, Field<int>(gi, "ActorExperienceModifier"));
				}

				var gains = a.TraitOrDefault<GainsExperience>();
				// the one pausing a Cloak (cloak-force-disabled) is the combat entry's (CMB10)
				var cloakPause = a.TraitsImplementing<Cloak>().Select(c => c.Info.PauseOnCondition?.Expression).FirstOrDefault();
				var damageState = a.TraitsImplementing<GrantConditionOnDamageState>()
					.Where(d => Field<GrantConditionOnDamageStateInfo>(d, "info").Condition != cloakPause).ToList();
				if (damageState.Count > 1 && a.TraitOrDefault<Mobile>() == null)
				{
					// Buildings (the outpost: heavy-damage smoke, severe-damaged dish): their damage-state
					// conditions may only drive rendering, never a modifier the native world reads.
					var conds = damageState.Select(d => Field<GrantConditionOnDamageStateInfo>(d, "info").Condition).ToHashSet();
					foreach (var iface in ModIfaces)
						foreach (var m in Implementing(a, iface))
						{
							var rc = m.GetType().GetField("Info")?.GetValue(m)?.GetType().GetField("RequiresCondition")?.GetValue(m.GetType().GetField("Info").GetValue(m)) as BooleanExpression;
							if (rc != null && rc.Variables.Any(conds.Contains))
								throw new InvalidDataException($"{a.Info.Name}: a modifier on a damage-state condition not modelled");
						}

					damageState.Clear();
				}

				if (damageState.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one GrantConditionOnDamageState");
				var gcds = damageState.Count == 1 ? Field<GrantConditionOnDamageStateInfo>(damageState[0], "info") : null;
				if (gcds != null && gcds.GrantPermanently)
					throw new InvalidDataException($"{a.Info.Name}: GrantConditionOnDamageState.GrantPermanently not modelled");
				var maxLevel = gains?.MaxLevel ?? 0;
				b.WriteByte((byte)maxLevel);
				if (gains != null)
				{
					var next = Field<IList>(gains, "nextLevel");
					foreach (var n in next)
						Be32(b, (int)n.GetType().GetField("Item1").GetValue(n));
				}

				Be32(b, gains?.Experience ?? 0);
				if (gains != null && gains.Level != 0)
					throw new InvalidDataException($"{a.Info.Name}: a promoted unit at tick 0 not modelled");
				b.WriteByte((byte)(gcds != null ? (int)gcds.ValidDamageStates : 0));

				// The probe: the same type and owner, outside the world (only when a condition can change).
				var probe = gains != null || gcds != null
					? world.CreateActor(false, a.Info.Name, [new LocationInit(new CPos(0, 0)), new OwnerInit(a.Owner), new FactionInit(a.Owner.Faction.InternalName)])
					: a;
				var probeGains = probe.TraitOrDefault<GainsExperience>();
				var changes = Traits(a, "ChangesHealth").ToList();
				var enabled = new int[changes.Count];
				for (var level = 0; level <= maxLevel; level++)
				{
					for (var heavy = 0; heavy <= (gcds != null ? 1 : 0); heavy++)
					{
						var token = heavy == 1 ? probe.GrantCondition(gcds.Condition) : Actor.InvalidConditionToken;
						for (var k = 0; k < ModIfaces.Length; k++)
						{
							var l = Modifiers(probe, k);
							if (level == 0 && heavy == 0 && !l.SequenceEqual(Modifiers(a, k)))
								throw new InvalidDataException($"{a.Info.Name}: {ModIfaces[k]} differ between the actor and its probe");
							WriteList(b, l);
						}

						if (Implementing(probe, "IRangeModifier").Any(t => (int)CallInterface(t, "IRangeModifier", "GetRangeModifier") != 100))
							throw new InvalidDataException($"{a.Info.Name}: range modifiers not modelled");
						if (heavy == 1)
							probe.RevokeCondition(token);
					}

					var probeChanges = Traits(probe, "ChangesHealth").ToList();
					for (var i = 0; i < changes.Count; i++)
						if (!(bool)probeChanges[i].GetType().GetProperty("IsTraitDisabled").GetValue(probeChanges[i]))
							enabled[i] |= 1 << level;
					if (level < maxLevel)
						probeGains.GiveLevels(1, true);
				}

				b.WriteByte((byte)changes.Count);
				for (var i = 0; i < changes.Count; i++)
				{
					var ci = changes[i].GetType().GetField("Info").GetValue(changes[i]);
					Be32(b, Field<int>(ci, "Step")); Be32(b, Field<int>(ci, "PercentageStep")); Be32(b, Field<int>(ci, "Delay"));
					Be32(b, Field<int>(ci, "StartIfBelow")); Be32(b, Field<int>(ci, "DamageCooldown"));
					var current = !(bool)changes[i].GetType().GetProperty("IsTraitDisabled").GetValue(changes[i]);
					if (current != ((enabled[i] & 1) != 0))
						throw new InvalidDataException($"{a.Info.Name}: ChangesHealth condition not modelled");
					Be32(b, enabled[i]);
					Be32(b, Field<int>(changes[i], "ticks")); Be32(b, Field<int>(changes[i], "damageTicks"));
				}

				// SpawnActorOnDeath fired by Killed (the bloom's and KillsSelf's go through "economy" / "creeps").
				var spawns = a.Info.HasTraitInfo<SpiceBloomInfo>() || D2kEconomy.KillsSelfFires(a.Info) ? [] : a.TraitsImplementing<SpawnActorOnDeath>().ToList();
				b.WriteByte((byte)spawns.Count);
				foreach (var sp in spawns)
				{
					var si = sp.Info;
					if (si.DeathType != null || si.RequiresLobbyCreeps)
						throw new InvalidDataException($"{a.Info.Name}: SpawnActorOnDeath settings not modelled");
					var ti = templateNames.IndexOf(si.Actor.ToLowerInvariant());
					b.WriteByte((byte)(ti < 0 ? 255 : ti));
					Be32(b, si.Probability);
					b.WriteByte((byte)(int)si.OwnerType);
					b.WriteByte((byte)world.Players.ToList().FindIndex(p => p.InternalName == si.InternalOwner));
					b.WriteByte((byte)(si.SpawnAfterDefeat ? 1 : 0));
					b.WriteByte((byte)TruthTable(a, si.RequiresCondition));
					var killed = Implementing(a, "INotifyKilled").ToList();
					var at = killed.IndexOf(sp);
					if (killed.Take(at).Any(t => t.GetType().Name == "FireWarheadsOnDeath"))
						throw new InvalidDataException($"{a.Info.Name}: SpawnActorOnDeath after FireWarheadsOnDeath not modelled");
					b.WriteByte((byte)killed.Take(at).Count(t => t.GetType().Name == "FireProjectilesOnDeath" &&
						TruthTable(a, (BooleanExpression)((dynamic)t).Info.RequiresCondition) != 0));
					Be16(b, si.Offset.X); Be16(b, si.Offset.Y); // UNT2
				}

				var husk = a.TraitOrDefault<Husk>();
				b.WriteByte((byte)(husk != null ? 1 : 0));
				if (husk != null)
				{
					var hi = a.Info.TraitInfo<HuskInfo>();
					b.WriteByte((byte)(hi.Locomotor == null ? 255 : locomotors.FindIndex(l => l.Info.Name == hi.Locomotor)));
					var grc = a.Info.TraitInfoOrDefault<OpenRA.Mods.Common.Traits.Conditions.GrantRandomConditionInfo>();
					b.WriteByte((byte)(grc?.Conditions.Length ?? 0));
				}

				var crushables = Traits(a, "Crushable").Where(t => !(bool)t.GetType().GetProperty("IsTraitDisabled").GetValue(t)).ToList();
				if (crushables.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one Crushable");
				var crate = a.Info.TraitInfoOrDefault<CrateInfo>();
				if (crate != null && crushables.Count == 0)
				{
					// Crate is an ICrushable too: its CrushClass, by every player, no warning (Crate.cs)
					b.WriteByte(1);
					Be32(b, CrushMask([crate.CrushClass]));
					b.WriteByte(1);
					Be32(b, 0);
				}
				else
					b.WriteByte((byte)crushables.Count);
				if (crushables.Count == 1)
				{
					var ci = crushables[0].GetType().GetField("Info").GetValue(crushables[0]);
					Be32(b, CrushMask((IEnumerable<string>)ci.GetType().GetField("CrushClasses").GetValue(ci)));
					b.WriteByte((byte)(Field<bool>(ci, "CrushedByFriendlies") ? 1 : 0));
					Be32(b, Field<int>(ci, "WarnProbability"));
				}

				b.WriteByte((byte)(Target.FromActor(a).RequiresForceFire ? 1 : 0));
				var immobile = a.Info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "ImmobileInfo");
				b.WriteByte((byte)(immobile != null && Field<bool>(immobile, "OccupiesSpace") ? 1 : 0));
				Be32(b, a.TraitOrDefault<DockClientManager>()?.OccupancyCostModifier ?? 0);
				var air = a.TraitOrDefault<Aircraft>();
				// CanHover (the frigate): the economy record carries it (FlyIdle's isIdleTurner, Fly's cancel climb).
				if (air != null && air.Info.IdleRoll != null)
					throw new InvalidDataException($"{a.Info.Name}: Aircraft idle settings not modelled");
				Be32(b, air?.Info.IdleSpeed ?? -1);
				Be16(b, air?.Info.IdleTurnSpeed?.Angle ?? -1);
				WriteCapture(b, a, template);
			}

			// UNT3: CaptureManager / Captures / Capturable (engine/capture.cpp).
			void WriteCapture(Stream b, Actor a, bool template)
			{
				var cm = a.Info.TraitInfoOrDefault<CaptureManagerInfo>();
				b.WriteByte((byte)(cm != null ? 1 : 0));
				if (cm == null)
					return;
				if (cm.CapturingCondition != null || cm.BeingCapturedCondition != null)
					throw new InvalidDataException($"{a.Info.Name}: CaptureManager conditions not modelled");
				if (Implementing(a, "ICaptureProgressWatcher").Any(w => w.GetType().Name is not "CaptureProgressBar" and not "CapturableProgressBar" and not "CapturableProgressBlink"))
					throw new InvalidDataException($"{a.Info.Name}: capture progress watchers with a simulation effect not modelled");
				b.WriteByte((byte)(cm.PreventsAutoTarget ? 1 : 0));
				var captures = a.TraitsImplementing<Captures>().ToList();
				b.WriteByte((byte)captures.Count);
				foreach (var c in captures)
				{
					if (c.Info.SabotageThreshold != 0)
						throw new InvalidDataException($"{a.Info.Name}: Captures.SabotageThreshold not modelled");
					if (c.Info.RequiresCondition != null || c.IsTraitDisabled)
						throw new InvalidDataException($"{a.Info.Name}: conditional Captures not modelled");
					Be32(b, CaptureMask(c.Info.CaptureTypes));
					b.WriteByte((byte)(int)c.Info.ValidRelationships);
					Be32(b, c.Info.CaptureDelay);
					b.WriteByte((byte)(c.Info.ConsumedByCapture ? 1 : 0));
				}

				var capturables = a.TraitsImplementing<Capturable>().ToList();
				b.WriteByte((byte)capturables.Count);
				foreach (var c in capturables)
				{
					// RequiresCondition !build-incomplete (^Building): WithMakeAnimation's condition. Map actors skip
					// their make animation; a runtime building's is not modelled (capturing one aborts natively).
					var cond = c.Info.RequiresCondition?.Expression;
					if (cond != null && cond != "!build-incomplete")
						throw new InvalidDataException($"{a.Info.Name}: Capturable condition {cond} not modelled");
					if (!template && c.IsTraitDisabled)
						throw new InvalidDataException($"{a.Info.Name}: disabled Capturable not modelled");
					Be32(b, CaptureMask(c.Info.Types));
					b.WriteByte((byte)(cond != null ? 1 : 0));
					b.WriteByte((byte)(c.Info.CancelActivity ? 1 : 0));
				}

				// INotifyCapture / owner-change effects the native world does not model: capturing such an actor aborts.
				var unsupported = a.Info.HasTraitInfo<TransformOnCaptureInfo>() || a.Info.HasTraitInfo<StoresPlayerResourcesInfo>() ||
					a.Info.HasTraitInfo<DockHostInfo>() || a.Info.HasTraitInfo<CargoInfo>() || a.Info.HasTraitInfo<CarryallInfo>();
				b.WriteByte((byte)(unsupported ? 1 : 0));
			}

			s.WriteByte((byte)crushNames.Count);
			foreach (var n in crushNames)
				Str(s, n);
			s.WriteByte((byte)locomotors.Count);
			foreach (var m in locoMasks)
				Be32(s, m);
			body.WriteTo(s);
			Console.WriteLine($"  units: {concrete.Count} concrete cells, crush classes {string.Join(",", crushNames)}");
			return s.ToArray();
		}
	}
}
