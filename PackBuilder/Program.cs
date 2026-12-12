// PackBuilder -- host-side content pipeline (PORTING-WARPOS.md §6).
//
// M3 slice: writes the synthetic parity fixture pack (PORTING-TESTS.md M3 gate).
// The binary format is BIG-ENDIAN and is the contract the native loader
// (native/engine/pack.*) implements:
//
//   header:  'O','P','A','K' | u32 version=1 | u32 entryCount
//   dir:     per entry: u32 nameLen | name (ASCII, no NUL) | u32 type FourCC
//                       | u64 dataOffset (absolute) | u64 dataLength
//   data:    raw entry payloads
//
// `fixture OUT.pack OUT.dump OUT.render` writes the pack, the text dump the
// native `--packtest` mode must reproduce, and the expected rendered
// framebuffer+palette bytes for `--rendertest` (PORTING-TESTS.md rule 1:
// expected values come from this pinned C# side, never from the C++ code).
//
// Copyright (c) The OpenRA Developers and Contributors; same GPLv3+ as OpenRA.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace OpenRA.PackBuilder
{
	static class Program
	{
		const uint Version = 1;
		const uint TypeMETA = 0x4D455441; // 'META'
		const uint TypePAL8 = 0x50414C38; // 'PAL8'
		const uint TypeTIL8 = 0x54494C38; // 'TIL8'
		const uint TypeMAPX = 0x4D415058; // 'MAPX'
		const uint TypeSCRN = 0x5343524E; // 'SCRN'

		static void Be32(Stream s, uint v)
		{
			s.WriteByte((byte)(v >> 24)); s.WriteByte((byte)(v >> 16));
			s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static void Be64(Stream s, ulong v)
		{
			for (var shift = 56; shift >= 0; shift -= 8)
				s.WriteByte((byte)(v >> shift));
		}

		static void Be16(Stream s, ushort v)
		{
			s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v);
		}

		static byte PaletteR(int i) { return (byte)(i * 7 % 256); }

		static byte PaletteG(int i) { return (byte)((i * 13 + 1) % 256); }

		static byte PaletteB(int i) { return (byte)((i * 29 + 5) % 256); }

		// tile0: the original 16x16 fixture tile.
		static byte Tile0Pixel(int x, int y) { return (byte)((x + y) & 0xFF); }

		// tile1: second 16x16 tile (both map tiles are 16x16).
		static byte Tile1Pixel(int x, int y) { return (byte)((x * 3 + y * 5) & 0xFF); }

		// tileodd: odd-size loader test tile.
		static byte TileOddPixel(int x, int y) { return (byte)(x * 10 + y); }

		static ushort MapIndex(int x, int y) { return (ushort)((x * 7 + y * 11) % 3); }

		// Screen definition: a 64x48 view tiled 4x3 with the two 16x16 tiles.
		const int ViewW = 64;
		const int ViewH = 48;
		const int TileW = 16;
		const int TileH = 16;
		const int Cols = 4;
		const int Rows = 3;
		const int TileCount = 2;

		static ushort ScreenTileIndex(int cx, int cy) { return (ushort)((cx * 3 + cy) % TileCount); }

		static readonly string[] Names =
			{ "meta", "palette", "tile0", "tile1", "tileodd", "map", "screen" };

		static byte[] EntryData(string name)
		{
			var s = new MemoryStream();
			switch (name)
			{
				case "meta":
				{
					Be32(s, 0xCAFEBABE);
					Be16(s, 0x1234);
					Be16(s, 0x5678);
					var text = Encoding.ASCII.GetBytes("OPAK-fixture");
					s.Write(text, 0, text.Length);
					break;
				}

				case "palette":
				{
					for (var i = 0; i < 256; i++)
					{
						s.WriteByte(PaletteR(i)); s.WriteByte(PaletteG(i)); s.WriteByte(PaletteB(i));
					}

					break;
				}

				case "tile0":
				{
					Be16(s, TileW); Be16(s, TileH);
					for (var y = 0; y < TileH; y++)
						for (var x = 0; x < TileW; x++)
							s.WriteByte(Tile0Pixel(x, y));

					break;
				}

				case "tile1":
				{
					Be16(s, TileW); Be16(s, TileH);
					for (var y = 0; y < TileH; y++)
						for (var x = 0; x < TileW; x++)
							s.WriteByte(Tile1Pixel(x, y));

					break;
				}

				case "tileodd":
				{
					Be16(s, 3); Be16(s, 2);
					for (var y = 0; y < 2; y++)
						for (var x = 0; x < 3; x++)
							s.WriteByte(TileOddPixel(x, y));

					break;
				}

				case "map":
				{
					Be16(s, 300); Be16(s, 200);
					for (var y = 0; y < 200; y++)
						for (var x = 0; x < 300; x++)
							Be16(s, MapIndex(x, y));

					break;
				}

				case "screen":
				{
					Be16(s, ViewW); Be16(s, ViewH);
					Be16(s, TileW); Be16(s, TileH);
					Be16(s, Cols); Be16(s, Rows);
					Be16(s, TileCount);
					for (var cy = 0; cy < Rows; cy++)
						for (var cx = 0; cx < Cols; cx++)
							Be16(s, ScreenTileIndex(cx, cy));

					break;
				}

				default: throw new ArgumentException(name);
			}

			return s.ToArray();
		}

		static uint EntryType(string name)
		{
			switch (name)
			{
				case "meta": return TypeMETA;
				case "palette": return TypePAL8;
				case "tile0": return TypeTIL8;
				case "tile1": return TypeTIL8;
				case "tileodd": return TypeTIL8;
				case "map": return TypeMAPX;
				case "screen": return TypeSCRN;
				default: throw new ArgumentException(name);
			}
		}

		// The dump text the native --packtest mode must reproduce.
		static void WriteDump(TextWriter w)
		{
			w.WriteLine("OPAK version 1 entries 7");
			w.WriteLine("META name=meta size=20 magic32=0xCAFEBABE u16a=4660 u16b=22136 text=OPAK-fixture");
			w.WriteLine("PAL8 name=palette size=768 entry1={0},{1},{2} entry200={3},{4},{5} entry255={6},{7},{8}",
				PaletteR(1), PaletteG(1), PaletteB(1),
				PaletteR(200), PaletteG(200), PaletteB(200),
				PaletteR(255), PaletteG(255), PaletteB(255));
			var zeros0 = 0;
			for (var y = 0; y < TileH; y++)
				for (var x = 0; x < TileW; x++)
					if (Tile0Pixel(x, y) == 0)
						zeros0++;

			w.WriteLine("TIL8 name=tile0 size=260 w=16 h=16 zeros={0} px(3,5)={1} px(15,15)={2}",
				zeros0, Tile0Pixel(3, 5), Tile0Pixel(15, 15));
			var zeros1 = 0;
			for (var y = 0; y < TileH; y++)
				for (var x = 0; x < TileW; x++)
					if (Tile1Pixel(x, y) == 0)
						zeros1++;

			w.WriteLine("TIL8 name=tile1 size=260 w=16 h=16 zeros={0} px(3,5)={1} px(15,15)={2}",
				zeros1, Tile1Pixel(3, 5), Tile1Pixel(15, 15));
			var zerosOdd = 0;
			for (var y = 0; y < 2; y++)
				for (var x = 0; x < 3; x++)
					if (TileOddPixel(x, y) == 0)
						zerosOdd++;

			w.WriteLine("TIL8 name=tileodd size=10 w=3 h=2 zeros={0} px(2,1)={1}", zerosOdd, TileOddPixel(2, 1));
			var zerosMap = 0;
			for (var y = 0; y < 200; y++)
				for (var x = 0; x < 300; x++)
					if (MapIndex(x, y) == 0)
						zerosMap++;

			w.WriteLine("MAPX name=map size=120004 w=300 h=200 zeros={0} px(0,0)={1} px(299,199)={2} px(150,100)={3}",
				zerosMap, MapIndex(0, 0), MapIndex(299, 199), MapIndex(150, 100));
			w.WriteLine("SCRN name=screen size=38 view=64x48 tile=16x16 grid=4x3 tiles=2");
		}

		// The expected rendered framebuffer (index bytes) + 256x3 palette, with
		// an 8-byte header 'RDR1' u16 viewW u16 viewH. Index 0 is transparent:
		// the destination keeps its background (0).
		static void WriteRenderExpected(Stream s, byte[] tile0, byte[] tile1, byte[] screen, byte[] palette)
		{
			ushort ReadU16(byte[] b, int o) { return (ushort)((b[o] << 8) | b[o + 1]); }

			var viewW = ReadU16(screen, 0);
			var viewH = ReadU16(screen, 2);
			var tileW = ReadU16(screen, 4);
			var tileH = ReadU16(screen, 6);
			var cols = ReadU16(screen, 8);
			var rows = ReadU16(screen, 10);
			var tiles = new[] { tile0, tile1 };

			var fb = new byte[viewW * viewH]; // background = index 0
			for (var cy = 0; cy < rows; cy++)
			{
				for (var cx = 0; cx < cols; cx++)
				{
					var t = ReadU16(screen, 14 + 2 * (cy * cols + cx)) % tiles.Length;
					for (var ty = 0; ty < tileH; ty++)
					{
						for (var tx = 0; tx < tileW; tx++)
						{
							var p = tiles[t][4 + ty * tileW + tx]; // skip the u16 w,h header
							if (p != 0) // transparency index
								fb[(cy * tileH + ty) * viewW + cx * tileW + tx] = p;
						}
					}
				}
			}

			s.WriteByte((byte)'R'); s.WriteByte((byte)'D'); s.WriteByte((byte)'R'); s.WriteByte((byte)'1');
			Be16(s, (ushort)viewW); Be16(s, (ushort)viewH);
			s.Write(palette, 0, palette.Length);
			s.Write(fb, 0, fb.Length);
		}

		static int Main(string[] args)
		{
			// Upstream code logs to "debug"; an unregistered channel aborts the process from
			// OpenRA's log thread (the old "large method" abort, see docs). Null = discard.
			Log.AddChannel("debug", null);
			Log.AddChannel("perf", null);
			try
			{
				return Dispatch(args);
			}
			finally
			{
				Log.Dispose(); // its writer thread would keep the process alive
			}
		}

		static int Dispatch(string[] args)
		{
			if (args.Length == 5 && args[0] == "d2kskirmish")
				return D2kSkirmish.Run(args[1], args[2], args[3], args[4]);

			if (args.Length == 4 && args[0] == "d2ksprites")
				return D2kSprites.Run(args[1], args[2], args[3]);

			if (args.Length == 6 && args[0] == "d2kmap" && args[5] == "banks")
				return D2kMap.RunBanks(args[1], args[2], args[3], args[4]);
			if (args.Length == 3 && args[0] == "d2kprobe")
				return D2kProbe.Run(args[1], args[2]);

			if (args.Length == 4 && args[0] == "d2ksupport")
				return D2kSupport.Run(args[1], args[2], args[3]);

			if (args.Length == 3 && args[0] == "d2kmusicfixture")
				return D2kMusic.RunFixture(args[1], args[2]);

			if ((args.Length == 4 || args.Length == 5) && args[0] == "d2kmusic")
				return D2kMusic.Run(args[1], args[2], args[3], args.Length == 5 ? args[4] : "mods/d2k/audio/music.yaml");

			if (args.Length == 3 && args[0] == "d2kui")
				return D2kUi.Run(args[1], args[2]);

			if (args.Length == 7 && args[0] == "d2kmap" && args[5] == "mission")
				return D2kMap.RunBanks(args[1], args[2], args[3], args[4], mission: true, supportDir: args[6]);

			if (args.Length == 5 && args[0] == "d2kmap")
				return D2kMap.Run(args[1], args[2], args[3], args[4]);

			if (args.Length == 4 && args[0] == "fixture")
			{
				var datas = new byte[Names.Length][];
				var offsets = new long[Names.Length];
				var cursor = 12L; // header: magic(4) + version(4) + count(4)
				for (var i = 0; i < Names.Length; ++i)
				{
					datas[i] = EntryData(Names[i]);
					cursor += 4 + (uint)Encoding.ASCII.GetByteCount(Names[i]) + 4 + 8 + 8; // dir entry
				}

				for (var i = 0; i < Names.Length; ++i)
				{
					offsets[i] = cursor;
					cursor += datas[i].Length;
				}

				using (var s = new FileStream(args[1], FileMode.Create, FileAccess.Write))
				{
					s.WriteByte((byte)'O'); s.WriteByte((byte)'P'); s.WriteByte((byte)'A'); s.WriteByte((byte)'K');
					Be32(s, Version);
					Be32(s, (uint)Names.Length);
					for (var i = 0; i < Names.Length; ++i)
					{
						var nameBytes = Encoding.ASCII.GetBytes(Names[i]);
						Be32(s, (uint)nameBytes.Length);
						s.Write(nameBytes, 0, nameBytes.Length);
						Be32(s, EntryType(Names[i]));
						Be64(s, (ulong)offsets[i]);
						Be64(s, (ulong)datas[i].Length);
					}

					for (var i = 0; i < Names.Length; ++i)
						s.Write(datas[i], 0, datas[i].Length);
				}

				using (var w = new StreamWriter(args[2]))
					WriteDump(w);

				// Expected render: palette + composed framebuffer from this pinned side.
				using (var s = new FileStream(args[3], FileMode.Create, FileAccess.Write))
					WriteRenderExpected(s, datas[2], datas[3], datas[6], datas[1]);

				Console.WriteLine($"{args[1]}: fixture pack written ({cursor} bytes); dump in {args[2]}; render in {args[3]}");
				return 0;
			}

			Console.WriteLine("usage: PackBuilder fixture OUT.pack OUT.dump OUT.render | d2kmap MAPDIR CONTENTDIR OUT.pack OUT.render [banks | mission SUPPORTDIR] | d2ksupport CONTENTDIR PATCH_DATA.R16 SUPPORTDIR | d2kui PALETTE OUT.pack | d2ksprites CONTENTDIR OUT.pack OUT.render");
			return 2;
		}
	}
}
