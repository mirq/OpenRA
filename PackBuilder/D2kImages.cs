// D2kImages -- the sprites the game draws for each actor of the mission's world, by facing.
//
// For every actor at tick 0 that renders (RenderSprites + a body trait): its image
// (RenderSprites.GetImage(actor), e.g. "conyard.atreides") and body sequence (D2kMission's
// idle/stand choice), and for each of the sequence's facings k the sprite
// SequenceSet.GetSprite(0, WAngle(k * 1024 / facings)), read from OpenRA's own sheet. The sprite's
// SPR8 offset is its top-left corner relative to the actor's screen position, as OpenRA draws it
// (SpriteRenderable: position + sprite offset - size / 2).
//
// "img.<image>"  IMG1  u16 facings, facings * u16 sprite index ("s<N>")
// "actimg"       AIM1  str local player (World.LocalPlayer), u16 count, count * (u32 actor ID, str image)
//                      (str = u8 length + ASCII)
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using OpenRA.Graphics;
using OpenRA.Traits;

namespace OpenRA.PackBuilder
{
	static class D2kImages
	{
		const uint TypeIMG1 = 0x494D4731;
		const uint TypeAIM1 = 0x41494D31;

		static void Be16(Stream s, int v) { s.WriteByte((byte)(v >> 8)); s.WriteByte((byte)v); }

		// Sprites are read from a map whose sequences were loaded just before: once the world has
		// loaded its other art (smudges, terrain), OpenRA reuses sheet buffers and the pixels change.
		public static void Add(World world, Map spriteMap, byte[] indexMap, List<byte[]> sprites, List<(int W, int H)> spriteDims,
			List<(int X, int Y)> spriteOffsets, List<(string Name, uint Type, byte[] Data)> entries)
		{
			var spriteOf = new Dictionary<Sprite, int>();
			var images = new Dictionary<string, byte[]>();
			using var actorImages = new MemoryStream();
			var actors = world.Actors.Where(a => a.IsInWorld && a.OccupiesSpace != null).OrderBy(a => a.ActorID).ToList();
			var count = 0;
			using var list = new MemoryStream();
			foreach (var a in actors)
			{
				dynamic render = a.TraitsImplementing<IRender>().FirstOrDefault(t => t.GetType().Name == "RenderSprites");
				var sequence = D2kMission.IdleSequence(a.Info);
				if (render == null || sequence == null)
					continue;
				var image = (string)render.GetImage(a);
				if (!images.ContainsKey(image))
				{
					var seq = spriteMap.Sequences.GetSequence(image, sequence);
					using var ms = new MemoryStream();
					Be16(ms, seq.Facings);
					for (var k = 0; k < seq.Facings; k++)
					{
						var s = seq.GetSprite(0, new WAngle(k * 1024 / seq.Facings));
						if (!spriteOf.TryGetValue(s, out var index))
						{
							index = sprites.Count;
							spriteOf[s] = index;
							sprites.Add(D2kMission.Pixels(s).Select(p => indexMap[p]).ToArray());
							spriteDims.Add((s.Bounds.Width, s.Bounds.Height));
							spriteOffsets.Add(((int)s.Offset.X - s.Bounds.Width / 2, (int)s.Offset.Y - s.Bounds.Height / 2));
						}

						Be16(ms, index);
					}

					images[image] = ms.ToArray();
				}

				var b = BitConverter.GetBytes(a.ActorID);
				list.Write([b[3], b[2], b[1], b[0]]);
				var name = Encoding.ASCII.GetBytes(image);
				list.WriteByte((byte)name.Length);
				list.Write(name);
				count++;
			}

			foreach (var (image, data) in images)
				entries.Add(("img." + image, TypeIMG1, data));
			var local = Encoding.ASCII.GetBytes(world.LocalPlayer?.InternalName ?? "");
			actorImages.WriteByte((byte)local.Length);
			actorImages.Write(local);
			Be16(actorImages, count);
			list.Position = 0;
			list.CopyTo(actorImages);
			entries.Add(("actimg", TypeAIM1, actorImages.ToArray()));
			Console.WriteLine($"  images: {images.Count} ({string.Join(", ", images.Keys)}) for {count} actors");
		}
	}
}
