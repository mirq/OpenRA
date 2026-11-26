// D2kExtract SETUP.Z OUTDIR -- list and extract all files of the Dune 2000 CD archive.
// Directory layout and entry parsing follow OpenRA.Mods.Common/Installer/SourceActions/
// ExtractBlastSourceAction.cs exactly; only the "extract everything" loop is new.
using System;
using System.Collections.Generic;
using System.IO;
using OpenRA.Mods.Common.FileFormats;

namespace OpenRA.D2kExtract
{
	static class Program
	{
		static int Main(string[] args)
		{
			if (args.Length != 2)
			{
				Console.WriteLine("usage: D2kExtract SETUP.Z OUTDIR");
				return 2;
			}

			using var source = File.OpenRead(args[0]);
			Directory.CreateDirectory(args[1]);
			source.Position = 12;
			var numFiles = source.ReadUInt16();
			source.Position = 51;
			source.Position = source.ReadUInt32();

			var entries = new List<(string Name, uint Length, uint Offset)>();
			for (var i = 0; i < numFiles; i++)
			{
				source.Position += 7;
				var length = source.ReadUInt32();
				var offset = source.ReadUInt32();
				source.Position += 14;
				var name = source.ReadASCII(source.ReadByte());
				source.Position += 13;
				entries.Add((name, length, offset));
			}

			var seen = new HashSet<string>();
			var ok = 0;
			foreach (var (name, length, offset) in entries)
			{
				if (!seen.Add(name))
					continue; // upstream also keeps the first entry for a duplicated name

				var target = Path.Combine(args[1], Path.GetFileName(name));
				source.Position = offset;
				using var t = File.Create(target);
				Blast.Decompress(source, t);
				ok++;
			}

			Console.WriteLine($"{entries.Count} directory entries, {ok} files extracted to {args[1]}");
			return 0;
		}
	}
}
