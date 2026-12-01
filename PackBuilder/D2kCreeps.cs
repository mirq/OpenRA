// D2kCreeps -- plan P9: what the native world needs for Arrakis' own actors in a long game, read
// from the REAL world at tick 0: the world's ActorSpawnManager and the ActorSpawner points (the
// sandworm spawner), AttractsWorms (the noise the worms follow), the Sandworm (+ Wanders) settings,
// the players' HarvesterInsurance, and what a bursting spice bloom leaves behind (its
// SpawnActorOnDeath). The bloom's burst weapon and the worm's AttackSwallow live in "combat" (CMB3),
// RevealOnFire in "shroud" (v3). Anything not modelled is a hard error.
//
// "creeps" CRP1, big-endian; str = u8 length + ASCII:
//   u8 ActorSpawnManager; if 1: u8 enabled (trait enabled and MapCreeps on), i32 Minimum, Maximum,
//     then the state at tick 0: i32 initialDelay, spawnCountdown, actorsPresent; u8 n, i32 SpawnInterval[n] (1 or 2); u8 n, u8 template index per Actors entry;
//     u8 owner player index (World.Players order); u8 n, str Types
//   u8 playerCount; per player u8 HarvesterInsurance
//   u16 actorCount ("world" order), then u8 templateCount ("economy" templates); per record:
//     u8 ActorSpawner (enabled); if 1: u8 n, str Types
//     u8 AttractsWorms (enabled, unconditional); if 1: i32 Intensity; u8 n; i32 effective range[n]; i32 Falloff[n]
//     u8 Sandworm; if 1: i32 WanderMoveRadius, ReduceMoveRadiusDelay, MinMoveDelay, MaxMoveDelay,
//       TargetRescanInterval, MaxSearchRadius, IgnoreNoiseAttackRange, ChanceToDisappear
//     u8 SpiceBloom's SpawnActorOnDeath template index (255: none); i32 Probability
//     u8 n, i32 KillsSelf.Delay[n] (0..2 values; the lifetime a runtime actor draws)
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using OpenRA.Mods.Common.Traits;
using OpenRA.Mods.D2k.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kCreeps
	{
		public const uint TypeCRP1 = 0x43525031;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		static void Be32(Stream s, int v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16)); s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Strs(Stream s, IEnumerable<string> v)
		{
			var l = v.OrderBy(x => x, System.StringComparer.Ordinal).ToList();
			s.WriteByte((byte)l.Count);
			foreach (var x in l)
			{
				var b = Encoding.ASCII.GetBytes(x);
				s.WriteByte((byte)b.Length);
				s.Write(b, 0, b.Length);
			}
		}

		static T Field<T>(object o, string name) =>
			(T)o.GetType().GetField(name, BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public).GetValue(o);

		static IEnumerable<object> Traits(Actor a, string typeName) =>
			a.TraitsImplementing<object>().Where(t => t.GetType().Name == typeName);

		public static byte[] Export(World world, List<Actor> actors, List<string> templateNames, List<Actor> templates)
		{
			using var s = new MemoryStream();
			var players = world.Players.ToList();
			var asm = world.WorldActor.TraitOrDefault<ActorSpawnManager>();
			s.WriteByte((byte)(asm != null ? 1 : 0));
			if (asm != null)
			{
				var i = asm.Info;
				var enabled = !asm.IsTraitDisabled && world.WorldActor.Trait<MapCreeps>().Enabled;
				s.WriteByte((byte)(enabled ? 1 : 0));
				Be32(s, i.Minimum); Be32(s, i.Maximum);
				Be32(s, Field<int>(asm, "initialDelay")); Be32(s, Field<int>(asm, "spawnCountdown")); Be32(s, Field<int>(asm, "actorsPresent"));
				s.WriteByte((byte)i.SpawnInterval.Length);
				foreach (var v in i.SpawnInterval)
					Be32(s, v);
				s.WriteByte((byte)i.Actors.Length);
				foreach (var a in i.Actors)
				{
					var ti = templateNames.IndexOf(a);
					if (ti < 0)
						throw new InvalidDataException($"ActorSpawnManager actor {a}: no template");
					s.WriteByte((byte)ti);
				}

				s.WriteByte((byte)players.FindIndex(p => p.InternalName == i.Owner));
				Strs(s, i.Types);
				if (i.RequiresCondition != null)
					throw new InvalidDataException("ActorSpawnManager with a condition not modelled");
			}

			s.WriteByte((byte)players.Count);
			foreach (var p in players)
				s.WriteByte((byte)(p.PlayerActor.TraitOrDefault<HarvesterInsurance>() != null ? 1 : 0));

			Be16(s, actors.Count);
			foreach (var a in actors)
				WriteOne(a);
			s.WriteByte((byte)templates.Count);
			foreach (var a in templates)
				WriteOne(a);

			void WriteOne(Actor a)
			{
				var sp = a.TraitsImplementing<ActorSpawner>().ToList();
				if (sp.Count > 1 || sp.Any(x => x.Info.RequiresCondition != null))
					throw new InvalidDataException($"{a.Info.Name}: ActorSpawner settings not modelled");
				var spOn = sp.Count == 1 && !sp[0].IsTraitDisabled;
				s.WriteByte((byte)(spOn ? 1 : 0));
				if (spOn)
					Strs(s, sp[0].Types);

				// AttractsWorms with a condition (deployed fremen) stays off: none in the supported rules.
				var aw = a.TraitsImplementing<AttractsWorms>().ToList();
				if (aw.Count > 1 || aw.Any(x => x.Info.RequiresCondition != null && !x.IsTraitDisabled))
					throw new InvalidDataException($"{a.Info.Name}: AttractsWorms settings not modelled");
				if (aw.Any(x => x.Info.RequiresCondition != null))
					throw new InvalidDataException($"{a.Info.Name}: conditional AttractsWorms not modelled");
				s.WriteByte((byte)(aw.Count));
				if (aw.Count == 1)
				{
					var range = Field<IEnumerable>(aw[0], "effectiveRange").Cast<WDist>().ToList();
					var falloff = aw[0].Info.Falloff.ToList();
					if (range.Count != falloff.Count || range.Count == 0)
						throw new InvalidDataException($"{a.Info.Name}: AttractsWorms Range/Falloff mismatch");
					Be32(s, aw[0].Info.Intensity);
					s.WriteByte((byte)range.Count);
					foreach (var r in range)
						Be32(s, r.Length);
					foreach (var f in falloff)
						Be32(s, f);
				}

				// Sandworm is internal to Mods.D2k: its info is read through reflection.
				var worm = Traits(a, "Sandworm").FirstOrDefault();
				s.WriteByte((byte)(worm != null ? 1 : 0));
				if (worm != null)
				{
					var wi = Field<object>(worm, "WormInfo");
					if (Field<IEnumerable>(wi, "AvoidTerrainTypes").Cast<object>().Any() || Field<object>(wi, "RequiresCondition") != null)
						throw new InvalidDataException($"{a.Info.Name}: Wanders settings not modelled");
					Be32(s, Field<int>(wi, "WanderMoveRadius")); Be32(s, Field<int>(wi, "ReduceMoveRadiusDelay"));
					Be32(s, Field<int>(wi, "MinMoveDelay")); Be32(s, Field<int>(wi, "MaxMoveDelay"));
					Be32(s, Field<int>(wi, "TargetRescanInterval")); Be32(s, Field<WDist>(wi, "MaxSearchRadius").Length);
					Be32(s, Field<WDist>(wi, "IgnoreNoiseAttackRange").Length); Be32(s, Field<int>(wi, "ChanceToDisappear"));
				}

				var spawn = a.Info.HasTraitInfo<SpiceBloomInfo>() ? a.TraitsImplementing<SpawnActorOnDeath>().Where(t => !t.IsTraitDisabled).ToList() : [];
				if (spawn.Count > 1 || spawn.Any(x => x.Info.OwnerType != OwnerType.Victim || x.Info.Offset != CVec.Zero || x.Info.DeathType != null))
					throw new InvalidDataException($"{a.Info.Name}: SpawnActorOnDeath settings not modelled");
				s.WriteByte((byte)(spawn.Count == 1 ? templateNames.IndexOf(spawn[0].Info.Actor) : 255));
				Be32(s, spawn.Count == 1 ? spawn[0].Info.Probability : 0);

				// KillsSelf.Delay: the constructor draws the lifetime (RandomInRange) when created at runtime.
				var ks = Traits(a, "KillsSelf").FirstOrDefault();
				var delay = ks == null ? [] : Field<IEnumerable>(Field<object>(ks, "Info"), "Delay").Cast<int>().ToList();
				s.WriteByte((byte)delay.Count);
				foreach (var d in delay)
					Be32(s, d);
			}

			System.Console.WriteLine($"  creeps: spawn manager {(asm != null ? "on" : "off")}, {actors.Count(a => a.TraitsImplementing<ActorSpawner>().Any())} spawners");
			return s.ToArray();
		}
	}
}
