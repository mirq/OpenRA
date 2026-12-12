// D2kMusic -- the music pack (native/audio/music.h).
//
//   PackBuilder d2kmusic MUSICDIR OUT.pack SUPPORTDIR [MUSIC.YAML]
//
// MUSICDIR is Dune 2000's DATA/Music (the .AUD files; the CD is not shipped with the game data, so the
// directory may lack tracks: a track without a file is skipped with a note). The track list, titles and the
// Hidden flag come from mods/d2k/audio/music.yaml (MUSIC.YAML, default that path relative to the working
// directory), the files' names from MusicInfo (key + Extension). SUPPORTDIR is the d2k-support directory the
// other commands use: it only provides OpenRA's own sound loaders (ModData.SoundLoaders, as D2kSounds).
//
// Every track is decoded by OpenRA's AUD loader. The real tracks are 22050 Hz, 16 bit, mono, IMA ADPCM
// (4 bit / sample, 11 KB/s): 46 MB as ADPCM, about 185 MB as PCM. The pack keeps the ADPCM nibble stream
// (the chunk headers stripped; OpenRA's ImaAdpcmAudStream carries index and sample across chunks, so the
// chunks join into one stream) and the engine decodes it while streaming. The builder proves the stripped
// stream: it decodes it with ImaAdpcmReader (OpenRA's own) and compares every sample with the PCM that the
// loader produced. A track in any other format (Westwood compressed, 8 bit, stereo) is stored as the PCM the
// loader decodes.
//
// "playlist"        MPL1  u8 count; per track in music.yaml order: str id, str title, u8 flags (1 = Hidden)
//                         (only the tracks that were found; id = the lower-case music.yaml key)
// "mus.<id>"        MUS1  u32 sample rate, u8 channels, u8 bits, u8 codec (0 PCM little-endian, 1 IMA ADPCM
//                         mono 16 bit), u8 0, u32 frames (per channel), then the data: PCM, or the ADPCM
//                         bytes (low nibble first, as OpenRA's decoder; the last byte may use only its low
//                         nibble)
// (str = u8 length + ASCII. Entry headers are big-endian like every pack; the PCM stays little-endian for the mixer.)
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Mods.Common.FileFormats;

namespace OpenRA.PackBuilder
{
	static class D2kMusic
	{
		const uint TypeMUS1 = 0x4D555331;
		const uint TypeMPL1 = 0x4D504C31;

		static void Str(Stream s, string v)
		{
			var b = Encoding.ASCII.GetBytes(v);
			if (b.Length > 255)
				throw new InvalidDataException($"string too long: {v}");
			s.WriteByte((byte)b.Length);
			s.Write(b, 0, b.Length);
		}

		static void Be32(Stream s, uint v)
		{
			s.WriteByte((byte)(v >> 24));
			s.WriteByte((byte)(v >> 16));
			s.WriteByte((byte)(v >> 8));
			s.WriteByte((byte)v);
		}

		// The AUD file's IMA ADPCM chunks joined into one nibble stream; null if it is not mono 16 bit IMA ADPCM.
		static byte[] AdpcmStream(string path, out int rate)
		{
			rate = 0;
			var f = File.ReadAllBytes(path);
			if (f.Length < 12)
				return null;
			rate = f[0] | (f[1] << 8);
			var dataSize = BitConverter.ToInt32(f, 2);
						var flags = f[10];
			if (f[11] != 99 || flags != 2)
				return null; // 2 = 16 bit, mono
			var o = 12;
			var ms = new MemoryStream();
			while (dataSize > 0)
			{
				if (o + 8 > f.Length)
					throw new InvalidDataException($"{path}: truncated chunk header");
				var comp = f[o] | (f[o + 1] << 8);
				if (BitConverter.ToUInt32(f, o + 4) != 0xdeaf)
					throw new InvalidDataException($"{path}: chunk header is bogus");
				o += 8;
				if (o + comp > f.Length)
					throw new InvalidDataException($"{path}: truncated chunk");
				ms.Write(f, o, comp);
				o += comp;
				dataSize -= 8 + comp;
			}

			return ms.ToArray();
		}

		// OpenRA's ImaAdpcmAudStream on the joined stream: two samples per byte, low nibble first, the last
		// byte may use only the low nibble.
		static byte[] DecodeAdpcm(byte[] adpcm, int frames)
		{
			var pcm = new byte[frames * 2];
			int index = 0, current = 0, n = 0;
			foreach (var b in adpcm)
			{
				if (n >= frames)
					break;
				var t = ImaAdpcmReader.DecodeImaAdpcmSample(b, ref index, ref current);
				pcm[n * 2] = (byte)t;
				pcm[n * 2 + 1] = (byte)(t >> 8);
				n++;
				if (n < frames)
				{
					t = ImaAdpcmReader.DecodeImaAdpcmSample((byte)(b >> 4), ref index, ref current);
					pcm[n * 2] = (byte)t;
					pcm[n * 2 + 1] = (byte)(t >> 8);
					n++;
				}
			}

			if (n != frames)
				throw new InvalidDataException($"ADPCM stream decodes to {n} of {frames} samples");
			return pcm;
		}

		// A track the fixture writes itself (not from an AUD file): its MUS1 data and the PCM the engine must play.
		public sealed class ExtraTrack
		{
			public string Id, Title;
			public bool Hidden;
			public byte[] Data;
			public int Channels, Frames;
			public byte[] Pcm; // 16 bit little-endian, interleaved
		}

		public static int Run(string musicDir, string outPack, string supportDir, string yamlPath,
			string expectedPath = null, List<ExtraTrack> extras = null)
		{
			var modData = D2kProbe.LoadModData(supportDir);
			var files = Directory.Exists(musicDir)
				? Directory.GetFiles(musicDir).ToDictionary(Path.GetFileName, StringComparer.OrdinalIgnoreCase)
				: new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
			var entries = new List<(string Name, uint Type, byte[] Data)>();
			var playlist = new MemoryStream();
			var count = 0;
			var expected = new List<(string Id, int Channels, int Frames, byte[] Pcm)>();
			long adpcmBytes = 0, pcmBytes = 0;
			foreach (var node in MiniYaml.FromFile(yamlPath))
			{
				var nd = node.Value.ToDictionary();
				var ext = nd.TryGetValue("Extension", out var e) ? e.Value : "aud";
				var filename = (nd.TryGetValue("Filename", out e) ? e.Value : node.Key) + "." + ext;
				var hidden = nd.TryGetValue("Hidden", out e) && bool.TryParse(e.Value, out var h) && h;
				if (nd.TryGetValue("VolumeModifier", out e) && e.Value != "1")
					throw new InvalidDataException($"{node.Key}: VolumeModifier {e.Value} is not supported");
				if (!files.TryGetValue(filename, out var path))
				{
					Console.WriteLine($"  music: {filename} not found in {musicDir}; skipped");
					continue;
				}

				// OpenRA's loader: the reference PCM and the format.
				ISoundFormat format = null;
				using (var stream = File.OpenRead(path))
				{
					foreach (var loader in modData.SoundLoaders)
					{
						stream.Position = 0;
						if (loader.TryParseSound(stream, out format))
							break;
					}

					if (format == null)
						throw new InvalidDataException($"{filename}: no sound loader accepts it");
					byte[] reference;
					using (var pcm = format.GetPCMInputStream())
					using (var ms = new MemoryStream())
					{
						pcm.CopyTo(ms);
						reference = ms.ToArray();
					}

					var id = node.Key.ToLowerInvariant();
					var data = new MemoryStream();
					Be32(data, (uint)format.SampleRate);
					data.WriteByte((byte)format.Channels);
					data.WriteByte((byte)format.SampleBits);
					var adpcm = AdpcmStream(path, out var rate);
					// The loader's output is two samples per byte, the last byte possibly one.
					var frames = reference.Length / 2;
					var asAdpcm = adpcm != null && rate == format.SampleRate && frames <= adpcm.Length * 2 && frames >= adpcm.Length * 2 - 1;
					if (asAdpcm)
					{
						var decoded = DecodeAdpcm(adpcm, frames);
						if (!decoded.AsSpan().SequenceEqual(reference))
							throw new InvalidDataException($"{filename}: the ADPCM stream does not decode to the loader's PCM");
						data.WriteByte(1);
						data.WriteByte(0);
						Be32(data, (uint)frames);
						data.Write(adpcm, 0, adpcm.Length);
						adpcmBytes += adpcm.Length;
					}
					else
					{
						frames = reference.Length / (format.Channels * format.SampleBits / 8);
						data.WriteByte(0);
						data.WriteByte(0);
						Be32(data, (uint)frames);
						data.Write(reference, 0, reference.Length);
						pcmBytes += reference.Length;
					}

					expected.Add((id, format.Channels, reference.Length / (format.Channels * format.SampleBits / 8), reference));
					entries.Add(("mus." + id, TypeMUS1, data.ToArray()));
					Str(playlist, id);
					Str(playlist, node.Value.Value ?? id);
					playlist.WriteByte((byte)(hidden ? 1 : 0));
					count++;
					Console.WriteLine($"  music: {id} \"{node.Value.Value}\" {format.SampleRate} Hz {format.SampleBits} bit x{format.Channels}, " +
						$"{format.LengthInSeconds:F1} s, {(asAdpcm ? "ADPCM" : "PCM")} {entries[^1].Data.Length / 1024} KB{(hidden ? ", hidden" : "")}");
				}
			}

			foreach (var x in extras ?? [])
			{
				entries.Add(("mus." + x.Id, TypeMUS1, x.Data));
				Str(playlist, x.Id);
				Str(playlist, x.Title);
				playlist.WriteByte((byte)(x.Hidden ? 1 : 0));
				expected.Add((x.Id, x.Channels, x.Frames, x.Pcm));
				count++;
			}

			if (count == 0)
			{
				Console.WriteLine($"no track found in {musicDir}; no pack written");
				return 1;
			}

			var pl = new MemoryStream();
			pl.WriteByte((byte)count);
			playlist.WriteTo(pl);
			entries.Insert(0, ("playlist", TypeMPL1, pl.ToArray()));
			D2kMap.WritePackPublic(outPack, entries);
			if (expectedPath != null)
			{
				// "MEXP", u32 count; per track: str id, u8 channels, u32 frames, frames * channels i16 little-endian
				using var ex = new FileStream(expectedPath, FileMode.Create, FileAccess.Write);
				ex.Write("MEXP"u8);
				Be32(ex, (uint)expected.Count);
				foreach (var t in expected)
				{
					Str(ex, t.Id);
					ex.WriteByte((byte)t.Channels);
					Be32(ex, (uint)t.Frames);
					ex.Write(t.Pcm, 0, t.Pcm.Length);
				}
			}

			Console.WriteLine($"{outPack}: {count} tracks, {new FileInfo(outPack).Length / 1024} KB (ADPCM {adpcmBytes / 1024} KB, PCM {pcmBytes / 1024} KB)");
			return 0;
		}

		// Synthetic IMA ADPCM .AUD: 22050 Hz 16 bit mono, the nibble stream cut into chunks of the given sizes
		// (Westwood chunk headers), the output size one sample short when `dropLast` (the last byte then uses only
		// its low nibble: OpenRA's decoder).
		static byte[] SyntheticAud(int[] chunkSizes, bool dropLast, uint seed)
		{
			var total = chunkSizes.Sum();
			var nibbles = new byte[total];
			var rng = seed;
			for (var i = 0; i < total; i++)
			{
				rng = rng * 1664525u + 1013904223u;
				nibbles[i] = (byte)(rng >> 24);
			}

			// Runs that drive the step index to both clamps and the sample to both limits.
			for (var i = 20; i < 220 && i < total; i++)
				nibbles[i] = 0x77;
			for (var i = 260; i < 460 && i < total; i++)
				nibbles[i] = 0xFF;
			var ms = new MemoryStream();
			var dataSize = chunkSizes.Sum(c => 8 + c);
			ms.Write([0x22, 0x56]); // 22050
			ms.Write(BitConverter.GetBytes(dataSize));
			ms.Write(BitConverter.GetBytes(total * 4 - (dropLast ? 2 : 0)));
			ms.WriteByte(2);
			ms.WriteByte(99);
			var pos = 0;
			foreach (var c in chunkSizes)
			{
				ms.Write(BitConverter.GetBytes((ushort)c));
				ms.Write(BitConverter.GetBytes((ushort)(c * 4)));
				ms.Write(BitConverter.GetBytes(0xdeafu));
				ms.Write(nibbles, pos, c);
				pos += c;
			}

			return ms.ToArray();
		}

		// FIXTURE: a small music pack from synthetic .AUDs, and the PCM OpenRA's loader decodes from them
		// (native/tests/music): fixa (3 chunks, odd final sample), options (hidden, 2 chunks, even), fixc (PCM codec,
		// 16 bit stereo, written here).
		public static int RunFixture(string outDir, string supportDir)
		{
			var tmp = Path.Combine(Path.GetTempPath(), "d2kmusic-fixture-" + Environment.ProcessId);
			Directory.CreateDirectory(tmp);
			try
			{
				File.WriteAllBytes(Path.Combine(tmp, "FIXA.AUD"), SyntheticAud([512, 512, 301], true, 1));
				File.WriteAllBytes(Path.Combine(tmp, "OPTIONS.AUD"), SyntheticAud([100, 50], false, 2));
				File.WriteAllText(Path.Combine(tmp, "music.yaml"),
					"FIXA: Fixture Alpha\n\tExtension: AUD\nOPTIONS: Fixture Options\n\tExtension: AUD\n\tHidden: true\n");
				const int frames = 3000;
				var pcm = new byte[frames * 4];
				var data = new MemoryStream();
				Be32(data, 22050);
				data.WriteByte(2);
				data.WriteByte(16);
				data.WriteByte(0);
				data.WriteByte(0);
				Be32(data, frames);
				for (var i = 0; i < frames; i++)
				{
					var l = (short)((i * 37) % 65536 - 32768);
					var r = (short)(-(i * 11) % 30000);
					pcm[i * 4] = (byte)l;
					pcm[i * 4 + 1] = (byte)(l >> 8);
					pcm[i * 4 + 2] = (byte)r;
					pcm[i * 4 + 3] = (byte)(r >> 8);
				}

				data.Write(pcm, 0, pcm.Length);
				Directory.CreateDirectory(outDir);
				return Run(tmp, Path.Combine(outDir, "music.pack"), supportDir, Path.Combine(tmp, "music.yaml"),
					Path.Combine(outDir, "expected.bin"),
					[new ExtraTrack { Id = "fixc", Title = "Fixture Stereo", Hidden = false, Data = data.ToArray(), Channels = 2, Frames = frames, Pcm = pcm }]);
			}
			finally
			{
				Directory.Delete(tmp, true);
			}
		}
	}
}
