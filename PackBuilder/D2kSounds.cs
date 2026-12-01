// D2kSounds -- the unit voices of a mission, decoded by OpenRA's own sound loaders.
//
// For every voiced actor type at tick 0 (Voiced.VoiceSet) and owner: each voice definition
// (Select, Action, Die, ...) with its clips resolved to file names exactly as
// Sound.PlayPredefined does (prefix + clip + suffix, prefix/suffix chosen by the faction variant
// unless the definition disables them). Each file is decoded once (ModData.SoundLoaders over the
// map's file system) to PCM.
//
// "voice.<actor type>.<owner>"    VOI1  u8 definitions; per: str name, u8 clips, clips * str file
//                                   (owner = player internal name; the clips follow its faction)
// "snd.<FILE>"                     SND1  u32 rate, u8 channels, u8 bits, PCM little-endian
// (str = u8 length + ASCII; PCM stays little-endian: the mixer, OpenCMR2's, reads it so.)
using System;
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
			foreach (var a in world.Actors.Where(a => a.IsInWorld).OrderBy(a => a.ActorID))
			{
				dynamic voiced = a.Info.TraitInfos<TraitInfo>().FirstOrDefault(t => t.GetType().Name == "VoicedInfo");
				if (voiced == null)
					continue;
				var faction = a.Owner.Faction.InternalName;
				var key = a.Info.Name + "." + a.Owner.InternalName;
				if (!done.Add(key))
					continue;
				var rules = world.Map.Rules.Voices[((string)voiced.VoiceSet).ToLowerInvariant()];
				using var ms = new MemoryStream();
				ms.WriteByte((byte)rules.Voices.Count);
				foreach (var (definition, clips) in rules.Voices)
				{
					Str(ms, definition);
					var suffix = rules.DefaultVariant;
					var prefix = rules.DefaultPrefix;
					if (rules.Variants.TryGetValue(faction, out var v) && !rules.DisableVariants.Contains(definition))
						suffix = v[(int)(a.ActorID % v.Length)];
					if (rules.Prefixes.TryGetValue(faction, out var p) && !rules.DisablePrefixes.Contains(definition))
						prefix = p[(int)(a.ActorID % p.Length)];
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

			// Speech notifications for the local player's faction ("speech.<notification>", same VOI1
			// layout with one definition), resolved like Sound.PlayNotification(.., "Speech", name,
			// faction): prefix (faction variant) + clip + DefaultVariant.
			var local = world.LocalPlayer ?? world.Players.First(p => p.PlayerReference.Playable);
			var localFaction = local.Faction.InternalName;
			var speech = world.Map.Rules.Notifications["speech"];
			var speechCount = 0;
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

				entries.Add(("speech." + notification, TypeVOI1, ms.ToArray()));
				speechCount++;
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

			Console.WriteLine($"  sounds: {done.Count} voice sets, {speechCount} speech notifications, {files.Count} files, {bytes / 1024} KB PCM");
		}
	}
}
