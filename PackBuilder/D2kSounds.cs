// D2kSounds -- the sounds of a mission, decoded by OpenRA's own sound loaders.
//
// For every voiced actor type (Voiced.VoiceSet) and owner: each voice definition (Select, Action, Die,
// ...) with its clips resolved to file names exactly as Sound.PlayPredefined does (prefix + clip + suffix,
// prefix/suffix chosen by the faction variant unless the definition disables them). The types are the actors
// at tick 0 and the runtime types (D2kWorld.LastTemplateNames: what production, husks, scripts, airstrikes
// create; owners: every combatant player of the map). Each file is decoded once (ModData.SoundLoaders over the
// map's file system) to PCM.
//
// "voice.<actor type>.<owner>"    VOI1  u8 definitions; per: str name, u8 clips, clips * str file
//                                   (owner = player internal name; the clips follow its faction)
// "snd.<FILE>"                     SND1  u32 rate, u8 channels, u8 bits, PCM little-endian
// "wsnd.<weapon>"                  WSN1  a weapon of the native world's combat table (D2kCombat.LastWeapons,
//                                   same name as the table's), only if it has sounds:
//                                   u8 n, n * str file          WeaponInfo.Report (Armament.FireBarrel plays one
//                                                               random clip at the shooter's CenterPosition)
//                                   u8 w; per CreateEffectWarhead with ImpactSounds (CreateEffectWarhead.DoImpact):
//                                   u8 ImpactSoundChance, u8 n, n * str file
//                                   (StartBurstReport: no d2k weapon has one -> a hard error if one appears)
// "dsnd.<actor type>"              DSN1  DeathSounds (INotifyKilled: PlayVoiceLocal(Voice, VolumeMultiplier) at the
//                                   actor's position if the killing blow's damage types overlap DeathTypes):
//                                   str voice definition, u8 volume percent, u8 n, n * str death type
//                                   (n = 0: every death)
// (str = u8 length + ASCII; PCM stays little-endian: the mixer, OpenCMR2's, reads it so.)
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kSounds
	{
		const uint TypeVOI1 = 0x564F4931;
		const uint TypeSND1 = 0x534E4431;
		const uint TypeWSN1 = 0x57534E31;
		const uint TypeDSN1 = 0x44534E31;

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		public static void Add(ModData modData, World world, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var files = new HashSet<string>();
			var done = new HashSet<string>();

			// One voice entry of an actor type for an owner; actorId picks the variant when a faction has several
			// (every d2k variant list has one entry, so a runtime type's id 0 gives the same clips).
			void Voice(ActorInfo info, Player owner, uint actorId, string factionOverride = null)
			{
				dynamic voiced = info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "VoicedInfo");
				if (voiced == null)
					return;
				var faction = factionOverride ?? owner.Faction.InternalName;
				// skirmish: a playable slot's voices are keyed by its FACTION ("voice.<type>.<faction>"); the lobby picks the factions
				var key = info.Name + "." + (factionOverride ?? owner.InternalName);
				if (!done.Add(key))
					return;
				var rules = world.Map.Rules.Voices[((string)voiced.VoiceSet).ToLowerInvariant()];
				using var ms = new MemoryStream();
				ms.WriteByte((byte)rules.Voices.Count);
				foreach (var (definition, clips) in rules.Voices)
				{
					Str(ms, definition);
					var suffix = rules.DefaultVariant;
					var prefix = rules.DefaultPrefix;
					if (rules.Variants.TryGetValue(faction, out var v) && !rules.DisableVariants.Contains(definition))
						suffix = v[(int)(actorId % v.Length)];
					if (rules.Prefixes.TryGetValue(faction, out var p) && !rules.DisablePrefixes.Contains(definition))
						prefix = p[(int)(actorId % p.Length)];
					// A clip the content lacks plays nothing in OpenRA either (the fremen's KILLGUY*.AUD: the
					// faction has no .WAV variant): left out.
					var names = clips.Select(c => prefix + c + suffix).Where(n => world.Map.Exists(n)).ToList();
					ms.WriteByte((byte)names.Count);
					foreach (var name in names)
					{
						Str(ms, name);
						files.Add(name);
					}
				}

				entries.Add(("voice." + key, TypeVOI1, ms.ToArray()));
			}

			foreach (var a in world.Actors.Where(a => a.IsInWorld && !D2kSkirmish.Excluded(a)).OrderBy(a => a.ActorID))
				Voice(a.Info, a.Owner, a.ActorID);

			// The runtime types (production, husks, script and airstrike actors) for every combatant owner; the
			// tick-0 actors above keep their entries unchanged.
			var runtimeVoices = 0;
			var before = done.Count;
			foreach (var type in D2kWorld.LastTemplateNames.OrderBy(t => t, StringComparer.Ordinal))
				if (world.Map.Rules.Actors.TryGetValue(type, out var info))
				{
					foreach (var owner in world.Players.Where(p => !p.NonCombatant && !(D2kSkirmish.Active && p.PlayerReference.Playable)))
						Voice(info, owner, 0);
					if (D2kSkirmish.Active)
						foreach (var f in D2kSkirmish.Factions)
							Voice(info, world.Players.First(p => p.PlayerReference.Playable), 0, f);
				}
			runtimeVoices = done.Count - before;

			// Speech notifications for the local player's faction ("speech.<notification>", same VOI1
			// layout with one definition), resolved like Sound.PlayNotification(.., "Speech", name,
			// faction): prefix (faction variant) + clip + DefaultVariant.
			var local = world.LocalPlayer ?? world.Players.First(p => p.PlayerReference.Playable);
			var speech = world.Map.Rules.Notifications["speech"];
			var speechCount = 0;
			// skirmish: the speech of every faction ("speech.<notification>#<faction>"); the game plays the local player's
			foreach (var localFaction in D2kSkirmish.Active ? D2kSkirmish.Factions : [local.Faction.InternalName])
			{
			var speechTag = D2kSkirmish.Active ? "#" + localFaction : "";
			foreach (var (notification, clips) in speech.Notifications)
			{
				if (clips.Length == 0)
					continue;
				using var ms = new MemoryStream();
				ms.WriteByte(1);
				Str(ms, notification);
				var prefix = speech.DefaultPrefix;
				var suffix = speech.DefaultVariant;
				if (speech.Prefixes.TryGetValue(localFaction, out var pf) && !speech.DisablePrefixes.Contains(notification))
					prefix = pf[0];
				if (speech.Variants.TryGetValue(localFaction, out var vf) && !speech.DisableVariants.Contains(notification))
					suffix = vf[0];
				ms.WriteByte((byte)clips.Length);
				foreach (var clip in clips)
				{
					var name = prefix + clip + suffix;
					Str(ms, name);
					files.Add(name);
				}

				entries.Add(("speech." + notification + speechTag, TypeVOI1, ms.ToArray()));
				speechCount++;
			}

			// gaps-ui: ToggleConditionOnOrder's EnabledSound / DisabledSound (^DisableOnLowPowerOrPowerDown: DisablePower /
			// EnablePower) are "Sounds" notifications (mods/d2k/audio/notifications.yaml). Stored as "speech.<name>" entries
			// (same VOI1 layout, Sounds.PlaySpeech plays them), resolved like Sound.PlayNotification(.., "Sounds", name, faction).
			var uiSounds = world.Map.Rules.Notifications["sounds"];
			foreach (var notification in new[] { "DisablePower", "EnablePower" })
			{
				if (!uiSounds.Notifications.TryGetValue(notification, out var clips) || clips.Length == 0)
					continue;
				using var ms = new MemoryStream();
				ms.WriteByte(1);
				Str(ms, notification);
				var prefix = uiSounds.DefaultPrefix;
				var suffix = uiSounds.DefaultVariant;
				if (uiSounds.Prefixes.TryGetValue(localFaction, out var pf) && !uiSounds.DisablePrefixes.Contains(notification))
					prefix = pf[0];
				if (uiSounds.Variants.TryGetValue(localFaction, out var vf) && !uiSounds.DisableVariants.Contains(notification))
					suffix = vf[0];
				ms.WriteByte((byte)clips.Length);
				foreach (var clip in clips)
				{
					var name = prefix + clip + suffix;
					Str(ms, name);
					files.Add(name);
				}

				entries.Add(("speech." + notification + speechTag, TypeVOI1, ms.ToArray()));
				speechCount++;
			}
			}

			// The combat sounds: the weapons of the native world's table.
			var weaponSounds = 0;
			foreach (var (wname, w) in D2kCombat.LastWeapons)
			{
				if (!w.StartBurstReport.IsDefaultOrEmpty)
					throw new InvalidDataException($"weapon {wname}: StartBurstReport not modelled");
				var report = w.Report.IsDefault ? [] : w.Report.Where(n => world.Map.Exists(n)).ToList();
				var impacts = new List<(int Chance, List<string> Sounds)>();
				foreach (var wh in w.Warheads)
				{
					if (wh.GetType().Name != "CreateEffectWarhead")
						continue;
					dynamic d = wh;
					var sounds = ((IEnumerable<string>)d.ImpactSounds).Where(n => world.Map.Exists(n)).ToList();
					if (sounds.Count > 0)
						impacts.Add((Math.Clamp((int)d.ImpactSoundChance, 0, 100), sounds));
				}

				if (report.Count == 0 && impacts.Count == 0)
					continue;
				using var ms = new MemoryStream();
				ms.WriteByte((byte)report.Count);
				foreach (var n in report)
				{
					Str(ms, n);
					files.Add(n);
				}

				ms.WriteByte((byte)impacts.Count);
				foreach (var (chance, sounds) in impacts)
				{
					ms.WriteByte((byte)chance);
					ms.WriteByte((byte)sounds.Count);
					foreach (var n in sounds)
					{
						Str(ms, n);
						files.Add(n);
					}
				}

				entries.Add(("wsnd." + wname, TypeWSN1, ms.ToArray()));
				weaponSounds++;
			}

			// DeathSounds of every actor type the world can hold (tick 0 and runtime).
			var deathSounds = 0;
			var types = world.Actors.Where(a => a.IsInWorld).Select(a => a.Info.Name)
				.Concat(D2kWorld.LastTemplateNames).Distinct().OrderBy(t => t, StringComparer.Ordinal);
			foreach (var type in types)
			{
				if (!world.Map.Rules.Actors.TryGetValue(type, out var info))
					continue;
				foreach (dynamic ds in info.TraitInfos<TraitInfo>().Where(t => t.GetType().Name == "DeathSoundsInfo"))
				{
					if ((object)ds.RequiresCondition != null)
					{
						Console.WriteLine($"  sounds: {type} DeathSounds with a condition left out");
						continue;
					}

					using var ms = new MemoryStream();
					Str(ms, (string)ds.Voice);
					ms.WriteByte((byte)Math.Clamp((int)Math.Round((float)ds.VolumeMultiplier * 100f), 0, 255));
					var deathTypes = ((IEnumerable)ds.DeathTypes).Cast<object>().Select(o => (string)o).ToList();
					ms.WriteByte((byte)deathTypes.Count);
					foreach (var t in deathTypes)
						Str(ms, t);
					entries.Add(("dsnd." + type, TypeDSN1, ms.ToArray())); // one DeathSounds per type in d2k
					deathSounds++;
					if (info.TraitInfos<TraitInfo>().Count(t => t.GetType().Name == "DeathSoundsInfo") > 1)
						throw new InvalidDataException($"{type}: several DeathSounds traits not supported");
					break;
				}
			}

			var bytes = 0L;
			foreach (var name in files.OrderBy(f => f, StringComparer.Ordinal))
			{
				if (!world.Map.TryOpen(name, out var stream))
					throw new InvalidDataException($"sound {name} not found");
				using (stream)
				{
					ISoundFormat format = null;
					foreach (var loader in modData.SoundLoaders)
					{
						stream.Position = 0;
						if (loader.TryParseSound(stream, out format))
							break;
					}

					if (format == null)
						throw new InvalidDataException($"sound {name}: no loader");
					using var pcm = format.GetPCMInputStream();
					using var ms = new MemoryStream();
					var rate = format.SampleRate;
					ms.Write([(byte)(rate >> 24), (byte)(rate >> 16), (byte)(rate >> 8), (byte)rate,
						(byte)format.Channels, (byte)format.SampleBits]);
					pcm.CopyTo(ms);
					bytes += ms.Length;
					entries.Add(("snd." + name, TypeSND1, ms.ToArray()));
				}
			}

			Console.WriteLine($"  sounds: {done.Count} voice sets ({runtimeVoices} of runtime types), {speechCount} speech notifications, " +
				$"{weaponSounds} weapon sound sets, {deathSounds} death sounds, {files.Count} files, {bytes / 1024} KB PCM");
		}
	}
}
