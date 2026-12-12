// engine/pack.h -- reader for the big-endian "OPAK" pack format (M3).
//
// The format is defined by PackBuilder/Program.cs (the pinned C# side):
//   header: 'O','P','A','K' | u32 version=1 | u32 entryCount
//   dir:    per entry: u32 nameLen | name | u32 type FourCC | u64 offset | u64 length
//   data:   payloads at absolute offsets
//
// Manual §Files: every stdio read is a 68k trip on WarpOS, so the FILE gets a
// large stdio buffer and entries are read in one block each. All multi-byte
// values go through explicit big-endian decoders -- never struct casts.
// Any violation (bad magic, unknown version, truncated directory or payload)
// is a hard error: Open returns false and puts a reason in err.

#ifndef OPENRA_NATIVE_ENGINE_PACK_H
#define OPENRA_NATIVE_ENGINE_PACK_H

#include <stdint.h>
#include <stddef.h>

namespace openra_port {

// Entry type FourCCs as written by PackBuilder. Plain constants: some older
// cross-compilers choke on `enum X : uint32_t`.
#define PACK_TYPE_META 0x4D455441u // 'META'
#define PACK_TYPE_PAL8 0x50414C38u // 'PAL8'
#define PACK_TYPE_TIL8 0x54494C38u // 'TIL8'
#define PACK_TYPE_MAPX 0x4D415058u // 'MAPX'
#define PACK_TYPE_SCRN 0x5343524Eu // 'SCRN'
#define PACK_TYPE_D2KM 0x44324B4Du // 'D2KM' (real terrain map, PackBuilder d2kmap)
#define PACK_TYPE_SPR8 0x53505238u // 'SPR8' (real sprite frame, PackBuilder d2ksprites)
#define PACK_TYPE_SLAY 0x534C4159u // 'SLAY' (sprite layout, no per-placement player)
#define PACK_TYPE_SLA2 0x534C4132u // 'SLA2' (sprite layout + u8 player per placement)
#define PACK_TYPE_CUR8 0x43555238u // 'CUR8' (mouse pointer frames, see cursor.h)
#define PACK_TYPE_PNL8 0x504E4C38u // 'PNL8' (9-slice UI panel, PackBuilder d2kui)
#define PACK_TYPE_FNT8 0x464E5438u // 'FNT8' (glyph coverage font)
#define PACK_TYPE_STRS 0x53545253u // 'STRS' (key = value strings)
#define PACK_TYPE_IMG1 0x494D4731u // 'IMG1' (an actor image: sprite per facing, PackBuilder D2kImages)
#define PACK_TYPE_AIM1 0x41494D31u // 'AIM1' (actor ID -> image, local player)
#define PACK_TYPE_SHA1 0x53484131u // 'SHA1' (ShroudRenderer edge art, PackBuilder D2kShroudArt)
#define PACK_TYPE_TIM1 0x54494D31u // 'TIM1' (runtime actor type -> image, PackBuilder D2kImages)
#define PACK_TYPE_ICN1 0x49434E31u // 'ICN1' (production icon)
#define PACK_TYPE_SPC1 0x53504331u // 'SPC1' (D2kResourceRenderer spice art)
#define PACK_TYPE_CON1 0x434F4E31u // 'CON1' (concrete tiles, PackBuilder D2kMap ConcreteArt)
#define PACK_TYPE_DTH1 0x44544831u // 'DTH1' (death animation / explosion of a type, PackBuilder D2kImages)
#define PACK_TYPE_CLK1 0x434C4B31u // 'CLK1' (production clock frames)
#define PACK_TYPE_BIB1 0x42494231u // 'BIB1' (WithBuildingBib art of a building type, PackBuilder D2kImages)
#define PACK_TYPE_OVL1 0x4F564C31u // 'OVL1' (WithIdleOverlay art of a type, PackBuilder D2kImages)
// package A (building rendering):
#define PACK_TYPE_BLD1 0x424C4431u // 'BLD1' (make / damaged / overlay art of a building image, PackBuilder D2kBuildingArt)
// package C
#define PACK_TYPE_UAR1 0x55415231u // 'UAR1' (unit animations of a type: infantry body, dock, harvest, shadow / cloak flags, "uart.<type>", PackBuilder D2kUnitArt)
#define PACK_TYPE_RDR1 0x52445231u // 'RDR1' (radar colours, PackBuilder D2kMap RadarArt)
#define PACK_TYPE_VOI1 0x564F4931u // 'VOI1' (a unit's voice clips, PackBuilder D2kSounds)
#define PACK_TYPE_SND1 0x534E4431u // 'SND1' (decoded PCM sound)
#define PACK_TYPE_IMF1 0x494D4631u // 'IMF1' (a weapon's CreateEffect impact filters, "impf.<weapon>", PackBuilder D2kCombat; gaps-sim)
#define PACK_TYPE_WSN1 0x57534E31u // 'WSN1' (a weapon's Report / impact sounds, "wsnd.<weapon>", PackBuilder D2kSounds)
#define PACK_TYPE_DSN1 0x44534E31u // 'DSN1' (a type's DeathSounds, "dsnd.<type>", PackBuilder D2kSounds)
#define PACK_TYPE_WLD2 0x574C4432u // 'WLD2' (initial world state + in-world flags, PackBuilder D2kWorld)
#define PACK_TYPE_PTH1 0x50544831u // 'PTH1' (path finder rules, PackBuilder D2kWorld)
#define PACK_TYPE_CMBC 0x434D4243u // 'CMBC' (CMB12: FallsToEarth, CreateEffect Inaccuracy; CMB11: AttackBomber, GravityBomb, AirstrikePower; CMB10: Cloak, DetectCloaked; CMB9: TemporaryOwnerManager, captured target types; CMB8: NukePower, FireCluster; combat rules + state + templates + crates; CMB7: TargetFrozenActors, Missile, RevealMap crates, a turret paused by low power; CMB6: AttackTurreted, Turreted, several armaments, recoil, BlocksProjectiles; PackBuilder D2kCombat)
#define PACK_TYPE_UNT3 0x554E5433u // 'UNT3' (concrete, veterancy, husks, crushing; UNT2: SpawnActorOnDeath offsets; UNT3: capturing; PackBuilder D2kUnits)
#define PACK_TYPE_CRP1 0x43525031u // 'CRP1' (worms, spawners, bloom spawns, PackBuilder D2kCreeps)
#define PACK_TYPE_ECO10 0x45434F41u // 'ECOA' (ECO10: the support powers; ECO9: the BulkProductionQueue (starport), ProductionBulkAirdrop; ECO8: bulk queue locomotors; economy, base building, all production queues, load deliveries, concrete prerequisites; ECO5: unexported producible types; ECO6: aircraft carrier fields, AutoCarryable; ECO7: building make animation, Sellable; PackBuilder D2kEconomy)
#define PACK_TYPE_SHR2 0x53485232u // 'SHR2' (shroud / fog rules, PackBuilder D2kShroud)
#define PACK_TYPE_BOT2 0x424F5432u // 'BOT2' (the campaign bot's conditional base builder, PackBuilder D2kBot)
#define PACK_TYPE_BOT3 0x424F5433u // 'BOT3' (the skirmish bots: every ModularBot module's settings, PackBuilder D2kBot3)
// package B (combat effects, PackBuilder D2kEffectArt)
#define PACK_TYPE_FXW1 0x46585731u // 'FXW1' ("fxw.<weapon>": projectile in flight, trail, impact explosions)
#define PACK_TYPE_FXA1 0x46584131u // 'FXA1' ("fxa.<type>": FloatingSpriteEmitter, WithDamageOverlay, husk fire)
#define PACK_TYPE_FXF1 0x46584631u // 'FXF1' ("fxf": player -> faction group for the VFX conditions)

// package D (ui chrome): selection bounds, decorations, placement / support power art (PackBuilder D2kChromeArt)
#define PACK_TYPE_CHR1 0x43485231u // 'CHR1'

class PackFile
{
public:
    ~PackFile();

    // maxEntries bounds the directory (the count is attacker/garbage controlled).
    bool Load(const char* path, char* err, size_t errLen, uint32_t maxEntries = 64);

    void CloseFile();
    bool IsOpen() const { return file != NULL; }  // renamed: Open/Close are Amiga DOS macros
    uint32_t EntryCount() const { return count; }

    // -1 when not found. Does not read the payload. With an entry suffix ("@2", a skirmish pack's per-player-count entries),
    // an entry "name@2" is found first, then "name".
    int FindEntry(const char* name) const;
    void SetEntrySuffix(const char* suffix);
    uint32_t EntryType(int index) const;
    const char* EntryName(int index) const { return entries[index].name; }
    uint32_t EntrySize(int index) const;
    // Absolute position of the payload in the file (the music streamer reads it in its own blocks).
    uint64_t EntryOffset(int index) const { return entries[index].offset; }
    // const-correct payload access (reads via a fresh descriptor on a shared FILE*)
    bool ReadEntryConst(int index, void* out, size_t buflen) const;

    // Reads the whole payload; buflen must match EntrySize exactly.
    bool ReadEntry(int index, void* out, size_t buflen);

    static uint32_t ReadU32(const uint8_t* p)
    {
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }

    static uint16_t ReadU16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }

private:
    struct Entry
    {
        char name[64]; // voice.<type>.<owner> (Atreides 07: voice.combat_tank_h.HarkonnenSmall)
        uint32_t type;
        uint64_t offset;
        uint64_t length;
    };

    void* file = NULL;   // FILE*, kept void here to keep the header light
    Entry* entries = NULL;
    uint32_t count = 0;
    char suffix[8] = { 0 };
};

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_PACK_H
