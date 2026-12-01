// D2kShroud -- what the native world needs to run OpenRA's shroud and fog (Shroud, RevealsShroud,
// RevealOnDeath, HiddenUnderFog, FrozenUnderFog + FrozenActorLayer), read from the REAL world at tick 0. Anything
// the native sim does not model is a hard error, so a pack never silently describes another game.
//
// "shroud" SHR1, big-endian:
//   u8 version (3)
//   u8 playerCount (= the "world" entry's, World.Players order); per player: u8 IsBot
//   u16 actorCount (= the "world" entry's actors, same order); per actor:
//     u8 RevealsShroud (0/1); if 1: i32 Range, MinRange, MoveRecalculationThreshold;
//       u8 Type (0 Footprint, 1 CenterPosition, 2 GroundPosition); u8 ValidRelationships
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
		public const uint TypeSHR1 = 0x53485231;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static IEnumerable<object> Implementing(Actor a, string iface) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().GetInterfaces().Any(i => i.Name == iface));

		public static byte[] Export(World world, List<Actor> actors, List<Actor> templates)
		{
			using var ms = new MemoryStream();
			ms.WriteByte(3);

			ms.WriteByte((byte)world.Players.Length);
			foreach (var p in world.Players)
			{
				var s = p.Shroud;
				if (s.Disabled || !s.FogEnabled || s.ExploreMapEnabled || p.FrozenActorLayer == null)
					throw new InvalidDataException($"player {p.InternalName}: only shroud + fog without an explored map is modelled");
				ms.WriteByte((byte)(p.IsBot ? 1 : 0));
			}

			// Mobile.ResolveOrder refuses moves into shroud for these (SimWorld::IssueMove does not check).
			foreach (var l in world.WorldActor.TraitsImplementing<object>().Where(t => t.GetType().Name == "Locomotor").Cast<dynamic>())
				if (!(bool)l.Info.MoveIntoShroud)
					throw new InvalidDataException($"locomotor {l.Info.Name}: MoveIntoShroud false not modelled");

			// Shroud sources outside the exported actors (cameras, ...) are not modelled.
			foreach (var a in world.Actors.Where(a => !actors.Contains(a)))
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
					if (info.RequiresCondition != null || (bool)rs.IsTraitDisabled || (int)info.MaxHeightDelta >= 0 || !(bool)info.RevealGeneratedShroud)
						throw new InvalidDataException($"{a.Info.Name}: RevealsShroud with conditions / MaxHeightDelta / passive visibility not modelled");
					ms.WriteByte(1);
					Be32(ms, ((WDist)info.Range).Length);
					Be32(ms, ((WDist)info.MinRange).Length);
					Be32(ms, ((WDist)info.MoveRecalculationThreshold).Length);
					ms.WriteByte((byte)(int)info.Type);
					ms.WriteByte((byte)(int)info.ValidRelationships);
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

				if (Implementing(a, "IVisibilityModifier").Any())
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
