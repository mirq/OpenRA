// D2kShroud -- what the native world needs to run OpenRA's shroud and fog (Shroud, RevealsShroud,
// RevealOnDeath, HiddenUnderFog, FrozenUnderFog + FrozenActorLayer), read from the REAL world at tick 0. Anything
// the native sim does not model is a hard error, so a pack never silently describes another game.
//
// "shroud" SHR2 (SHR2: reveal pairing 3 = gated by an ExternalCondition, + its name), big-endian:
//   u8 version (6; 5 = the player byte is IsBot only, Playable then = !IsBot)
//   u8 playerCount (= the "world" entry's, World.Players order); per player: u8 flags (bit 0 IsBot, bit 1 Playable (v6))
//   u16 actorCount (= the "world" entry's actors, same order); per actor:
//     u8 RevealsShroud (0/1); if 1: i32 Range, MinRange, MoveRecalculationThreshold;
//       u8 Type (0 Footprint, 1 CenterPosition, 2 GroundPosition); u8 ValidRelationships;
//       u8 low-power variant (v4: ^DisableOnLowPowerOrPowerDown: this one RequiresCondition !disabled, a
//       second RevealsShroud RequiresCondition disabled; disabled = lowpower (GrantConditionOnPowerState
//       Low|Critical) || powerdown (never: no PowerDown orders)); if 1: i32 its Range;
//       2 (v5): the player carryall's pair, this one RequiresCondition !airborne, a second one (same
//       MinRange / threshold / Type / relationships) RequiresCondition !cruising; i32 its Range
//     u8 RevealOnDeath (0/1); if 1: i32 Duration, Radius; u8 RevealForRelationships
//     u8 RevealOnFire (0/1, v3); if 1: i32 Duration, Radius; u8 RevealForRelationships (every
//       armament of the actor is one of its ArmamentNames)
//     u8 default visibility (0 none: always visible, 1 HiddenUnderFog, 2 FrozenUnderFog);
//       if 1: u8 AlwaysVisibleRelationships, u8 Type;
//       if 2: u8 AlwaysVisibleRelationships, u8 n, per footprint cell i16 x, y
//       (3 HiddenUnderShroud: as 1)
//   u8 templateCount (the "economy" entry's templates, created at cell 0,0: footprints are relative
//     to that); per template the actor record above
// Relationship bits as PlayerRelationship (1 Enemy, 2 Neutral, 4 Ally).
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kShroud
	{
		public const uint TypeSHR2 = 0x53485232;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Str(Stream s, string v)
		{
			var b = System.Text.Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static IEnumerable<object> Implementing(Actor a, string iface) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().GetInterfaces().Any(i => i.Name == iface));

		public static byte[] Export(World world, List<Actor> actors, List<Actor> templates)
		{
			using var ms = new MemoryStream();
			ms.WriteByte(6);

			ms.WriteByte((byte)world.Players.Length);
			foreach (var p in world.Players)
			{
				var s = p.Shroud;
				if (s.Disabled || !s.FogEnabled || s.ExploreMapEnabled || p.FrozenActorLayer == null)
					throw new InvalidDataException($"player {p.InternalName}: only shroud + fog without an explored map is modelled");
				ms.WriteByte((byte)((p.IsBot ? 1 : 0) | (p.Playable ? 2 : 0)));
			}

			// DeveloperMode (SimWorld::DevOrder): the native sim hard-codes the trait's defaults (cash 20000, no default toggle on).
			// The cheats lobby option is not read: the harness and the single-player host have one non-bot client, so Enabled.
			foreach (var p in world.Players)
			{
				var dm = p.PlayerActor.Info.TraitInfoOrDefault<OpenRA.Mods.Common.Traits.DeveloperModeInfo>();
				if (dm != null && (dm.Cash != 20000 || dm.FastBuild || dm.FastCharge || dm.DisableShroud || dm.UnlimitedPower || dm.BuildAnywhere))
					throw new InvalidDataException($"player {p.InternalName}: DeveloperMode defaults other than the modelled ones");
			}

			// gaps-sim: DevGrowResources seeds every ISeedableResource (SeedsResource): none may exist (the native order does nothing)
			if (world.Map.Rules.Actors.Values.Any(ai => ai.TraitInfos<TraitInfo>().Any(t => t.GetType().Name == "SeedsResourceInfo")))
				throw new InvalidDataException("SeedsResource not modelled (DevGrowResources would seed it)");

			// Mobile.ResolveOrder refuses moves into shroud for these (SimWorld::IssueMove does not check).
			foreach (var l in world.WorldActor.TraitsImplementing<object>().Where(t => t.GetType().Name == "Locomotor").Cast<dynamic>())
				if (!(bool)l.Info.MoveIntoShroud)
					throw new InvalidDataException($"locomotor {l.Info.Name}: MoveIntoShroud false not modelled");

			// Shroud sources outside the exported actors (cameras, ...) are not modelled.
			foreach (var a in world.Actors.Where(a => !actors.Contains(a) && !D2kSkirmish.Excluded(a)))
				if (Implementing(a, "INotifyAddedToWorld").Any(t => t.GetType().Name is "RevealsShroud" or "CreatesShroud" || t.GetType().BaseType?.Name == "AffectsShroud"))
					throw new InvalidDataException($"{a.Info.Name} {a.ActorID}: shroud source on an actor the native world does not have");

			Be16(ms, actors.Count);
			foreach (var a in actors)
				WriteOne(a);
			ms.WriteByte((byte)templates.Count);
			foreach (var a in templates)
				WriteOne(a);

			void WriteOne(Actor a)
			{
				var affects = a.TraitsImplementing<object>().Where(t => t.GetType().BaseType?.Name == "AffectsShroud").Cast<dynamic>().ToList();
				dynamic alt = null;
				if (affects.Count == 2 && affects.All(t => t.GetType().Name == "RevealsShroud") &&
					affects[0].Info.RequiresCondition?.Expression == "!disabled" && affects[1].Info.RequiresCondition?.Expression == "disabled")
				{
					// ^DisableOnLowPowerOrPowerDown (the outpost): "disabled" = lowpower || powerdown.
					// GrantCondition(Info) are internal classes: their fields through reflection.
					static object F(object o, string name) => o?.GetType().GetField(name).GetValue(o);
					static string Expr(object o) => (string)F(o, "Expression");
					var grants = a.TraitsImplementing<object>().Where(t => t.GetType().Name == "GrantCondition").Select(t => F(t, "Info"))
						.Where(i => (string)F(i, "Condition") == "disabled").ToList();
					var lowPower = a.TraitsImplementing<object>().Where(t => t.GetType().Name == "GrantConditionOnPowerState").Select(t => F(t, "Info")).ToList();
					var cond = grants.Count == 1 ? Expr(F(grants[0], "RequiresCondition")) : null;
					var lowOk = lowPower.Count == 0 || (lowPower.Count == 1 && (string)F(lowPower[0], "Condition") == "lowpower" &&
						F(lowPower[0], "RequiresCondition") == null && F(lowPower[0], "ValidPowerStates").ToString() == "Low, Critical");
					var r0 = affects[0].Info; var r1 = affects[1].Info;
					if (!lowOk || (cond != "lowpower || powerdown" && cond != "powerdown") || (cond == "powerdown") != (lowPower.Count == 0) ||
						(WDist)r0.MinRange != (WDist)r1.MinRange || (int)r0.Type != (int)r1.Type || (int)r0.ValidRelationships != (int)r1.ValidRelationships ||
						(WDist)r0.MoveRecalculationThreshold != (WDist)r1.MoveRecalculationThreshold)
						throw new InvalidDataException($"{a.Info.Name}: RevealsShroud pair with an unmodelled disabled condition");
					// powerdown only (outpostnopower, gaps-sim): disabled by the PowerDown order alone (the native actor's
					// EcoInfo.lowPowerDisables is false); the pair is the same
					alt = affects[1];
					affects.RemoveAt(1);
				}

				var airPair = false;
				if (affects.Count == 2 && affects.All(t => t.GetType().Name == "RevealsShroud") &&
					affects[0].Info.RequiresCondition?.Expression == "!airborne" && affects[1].Info.RequiresCondition?.Expression == "!cruising")
				{
					// carryall (AutoCarryall): Aircraft grants airborne / cruising by altitude (CruisingCondition at
					// CruiseAltitude); the native world keeps one source with the larger enabled range (same visibility).
					var r0 = affects[0].Info; var r1 = affects[1].Info;
					if ((WDist)r0.MinRange != (WDist)r1.MinRange || (int)r0.Type != (int)r1.Type || (int)r0.Type != 2 ||
						(int)r0.ValidRelationships != (int)r1.ValidRelationships || (WDist)r0.MoveRecalculationThreshold != (WDist)r1.MoveRecalculationThreshold ||
						(int)r1.MaxHeightDelta >= 0 || !(bool)r1.RevealGeneratedShroud || ((WDist)r1.Range).Length > ((WDist)r0.Range).Length)
						throw new InvalidDataException($"{a.Info.Name}: airborne / cruising RevealsShroud pair not modelled");
					alt = affects[1];
					airPair = true;
					affects.RemoveAt(1);
				}

				if (affects.Any(t => t.GetType().Name != "RevealsShroud") || affects.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: only one RevealsShroud (no CreatesShroud) is modelled");
				if (Implementing(a, "IRevealsShroudModifier").Any())
					throw new InvalidDataException($"{a.Info.Name}: IRevealsShroudModifier not modelled");
				if (affects.Count == 0)
					ms.WriteByte(0);
				else
				{
					var rs = affects[0];
					var info = rs.Info;
					var paired = info.RequiresCondition?.Expression == "!disabled" || airPair;
					// SHR2: RequiresCondition = one ExternalCondition (no caps) of the actor: the script's GrantCondition
					// (campaign vision_provider: "activate" for a duration)
					string ext = null;
					if (!paired && info.RequiresCondition != null)
					{
						var v = ((OpenRA.Support.BooleanExpression)info.RequiresCondition).Variables.ToList();
						if (v.Count == 1 && info.RequiresCondition.Expression == v[0] && a.TraitsImplementing<OpenRA.Mods.Common.Traits.ExternalCondition>()
							.Count(e => e.Info.Condition == v[0] && e.Info.SourceCap == 0 && e.Info.TotalCap == 0) == 1 &&
							((Dictionary<string, int>)typeof(Actor).GetField("conditionCache", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(a)).GetValueOrDefault(v[0]) == 0)
							ext = v[0];
					}

					if ((info.RequiresCondition != null && !paired && ext == null) || (!paired && ext == null && (bool)rs.IsTraitDisabled) || (int)info.MaxHeightDelta >= 0 || !(bool)info.RevealGeneratedShroud)
						throw new InvalidDataException($"{a.Info.Name}: RevealsShroud with conditions / MaxHeightDelta / passive visibility not modelled");
					ms.WriteByte(1);
					Be32(ms, ((WDist)info.Range).Length);
					Be32(ms, ((WDist)info.MinRange).Length);
					Be32(ms, ((WDist)info.MoveRecalculationThreshold).Length);
					ms.WriteByte((byte)(int)info.Type);
					ms.WriteByte((byte)(int)info.ValidRelationships);
					ms.WriteByte((byte)(ext != null ? 3 : alt == null ? 0 : airPair ? 2 : 1));
					if (ext != null)
						Str(ms, ext);
					if (alt != null)
					{
						if ((int)alt.Info.MaxHeightDelta >= 0 || !(bool)alt.Info.RevealGeneratedShroud)
							throw new InvalidDataException($"{a.Info.Name}: low-power RevealsShroud with MaxHeightDelta / passive visibility not modelled");
						Be32(ms, ((WDist)alt.Info.Range).Length);
					}
				}

				if (a.TraitsImplementing<object>().Any(t => t.GetType().Name is "RevealsMap" or "CreatesShroud"))
					throw new InvalidDataException($"{a.Info.Name}: RevealsMap / CreatesShroud not modelled");
				var rods = a.TraitsImplementing<object>().Where(t => t.GetType().Name == "RevealOnDeath").Cast<dynamic>().ToList();
				if (rods.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one RevealOnDeath");
				if (rods.Count == 0)
					ms.WriteByte(0);
				else
				{
					var info = rods[0].Info;
					if (info.RequiresCondition != null || (bool)rods[0].IsTraitDisabled || !(bool)info.RevealGeneratedShroud ||
						((IEnumerable)info.DeathTypes).Cast<object>().Any())
						throw new InvalidDataException($"{a.Info.Name}: RevealOnDeath with conditions / DeathTypes / passive visibility not modelled");
					ms.WriteByte(1);
					Be32(ms, (int)info.Duration);
					Be32(ms, ((WDist)info.Radius).Length);
					ms.WriteByte((byte)(int)info.RevealForRelationships);
				}

				var rofs = a.TraitsImplementing<object>().Where(t => t.GetType().Name == "RevealOnFire").Cast<dynamic>().ToList();
				if (rofs.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one RevealOnFire");
				if (rofs.Count == 0)
					ms.WriteByte(0);
				else
				{
					var info = rofs[0].Info;
					var names = ((IEnumerable)info.ArmamentNames).Cast<string>().ToList();
					var arms = a.TraitsImplementing<object>().Where(t => t.GetType().Name == "Armament").Cast<dynamic>();
					if (info.RequiresCondition != null || (bool)rofs[0].IsTraitDisabled || !(bool)info.RevealGeneratedShroud ||
						arms.Any(x => !names.Contains((string)x.Info.Name)))
						throw new InvalidDataException($"{a.Info.Name}: RevealOnFire with conditions / armament names / passive visibility not modelled");
					ms.WriteByte(1);
					Be32(ms, (int)info.Duration);
					Be32(ms, ((WDist)info.Radius).Length);
					ms.WriteByte((byte)(int)info.RevealForRelationships);
				}

				if (Implementing(a, "IVisibilityModifier").Any(t => t.GetType().Name != "Cloak")) // Cloak: the combat entry (CMB10)
					throw new InvalidDataException($"{a.Info.Name}: IVisibilityModifier not modelled");
				var dv = Implementing(a, "IDefaultVisibility").ToList();
				if (dv.Count > 1)
					throw new InvalidDataException($"{a.Info.Name}: more than one IDefaultVisibility");
				if (dv.Count == 0)
					ms.WriteByte(0);
				else if (dv[0].GetType().Name == "HiddenUnderFog")
				{
					dynamic info = dv[0].GetType().GetField("Info", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(dv[0]);
					ms.WriteByte(1);
					ms.WriteByte((byte)(int)info.AlwaysVisibleRelationships);
					ms.WriteByte((byte)(int)info.Type);
				}
				else if (dv[0].GetType().Name == "HiddenUnderShroud")
				{
					dynamic info = dv[0].GetType().GetField("Info", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(dv[0]);
					ms.WriteByte(3);
					ms.WriteByte((byte)(int)info.AlwaysVisibleRelationships);
					ms.WriteByte((byte)(int)info.Type);
				}
				else if (dv[0].GetType().Name == "FrozenUnderFog")
				{
					dynamic info = dv[0].GetType().GetField("info", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(dv[0]);
					var footprint = (PPos[])dv[0].GetType().GetField("footprint", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(dv[0]);
					if ((bool)dv[0].GetType().GetField("startsRevealed", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(dv[0]))
						throw new InvalidDataException($"{a.Info.Name}: FrozenUnderFog startsRevealed not modelled");
					if (footprint.Length == 0 || footprint.Length > 255)
						throw new InvalidDataException($"{a.Info.Name}: FrozenUnderFog footprint size {footprint.Length}");
					ms.WriteByte(2);
					ms.WriteByte((byte)(int)info.AlwaysVisibleRelationships);
					ms.WriteByte((byte)footprint.Length);
					foreach (var p in footprint)
					{
						Be16(ms, p.U); Be16(ms, p.V);
					}
				}
				else
					throw new InvalidDataException($"{a.Info.Name}: default visibility {dv[0].GetType().Name} not modelled");
			}

			System.Console.WriteLine($"  shroud: {world.Players.Length} players, {actors.Count(a => a.TraitsImplementing<object>().Any(t => t.GetType().Name == "RevealsShroud"))} revealing actors, " +
				$"{actors.Count(a => Implementing(a, "IDefaultVisibility").Any(t => t.GetType().Name == "FrozenUnderFog"))} frozen under fog");
			return ms.ToArray();
		}
	}
}
