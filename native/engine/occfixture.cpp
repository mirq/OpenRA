// engine/occfixture.cpp -- native side of the occupancy parity fixture; must match
// native/tests/occ/csharp/Program.cs (scenario order, LCG, line format).
#include "occfixture.h"
#include "actormap.h"

#include <stdio.h>
#include <string>
#include <vector>

namespace openra_port {
namespace {

uint32_t g_lcg;

uint32_t NextRand()
{
    g_lcg = (g_lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
    return g_lcg >> 8;
}

struct Spec { int kind, owner, crush; };

void Bits(uint64_t m, char* out)
{
    out[0] = (m & 1) ? '0' : '-';
    out[1] = (m & 2) ? '1' : '-';
    out[2] = (m & 4) ? '2' : '-';
    out[3] = 0;
}

Actor MakeActor(int kind, int owner, int crush)
{
    Actor a;
    a.id = 0;
    a.owner = owner;
    a.kind = kind;
    a.hasCrushable = crush != 0;
    a.crushableMask = crush == 1 ? 7u : (crush == 2 ? 4u : 0u); // all / {P2}
    a.crushableResult = crush == 1;
    a.crushClasses = 0; // the precomputed answers above (no per-locomotor Crushable)
    a.crushedByFriendlies = false;
    return a;
}

World MakeWorld(bool crushes)
{
    World w;
    w.players[0].mask = 1; w.players[0].allied = 1 | 2; w.players[0].enemy = 4;
    w.players[1].mask = 2; w.players[1].allied = 1 | 2; w.players[1].enemy = 4;
    w.players[2].mask = 4; w.players[2].allied = 4;     w.players[2].enemy = 1 | 2;
    w.allPlayersMask = 7;
    w.locomotorCrushesEmpty = !crushes;
    return w;
}

void Scenario(FILE* f, const char* name, const std::vector<Spec>& specs, bool crushes)
{
    const World w = MakeWorld(crushes);
    const CPos cell = CPos::Make(1, 1, 0);
    ActorMap map;
    const Actor mover = MakeActor(MOBILE_STATIONARY, 0, 0);
    std::vector<uint32_t> ids;
    for (size_t i = 0; i < specs.size(); ++i)
    {
        const uint32_t id = map.Add(MakeActor(specs[i].kind, specs[i].owner, specs[i].crush));
        map.AddInfluence(id, cell);
        ids.push_back(id);
    }

    const CellCache cache = UpdateCellBlocking(w, map, cell);
    char imm[4], cru[4];
    Bits(cache.immovable, imm);
    Bits(cache.crushable, cru);
    fprintf(f, "cache %s crushes=%d flag=%d imm=%s crush=%s\n", name, crushes ? 1 : 0, int(cache.cellFlag), imm, cru);

    for (int check = 0; check < 4; ++check)
        for (int ign = 0; ign < 2; ++ign)
        {
            const bool blocked = check != BLOCK_NONE &&
                IsBlockedForEntry(w, map, cache, cell, mover, BlockedByActor(check), (ign == 1 && !ids.empty()) ? ids[0] : 0);
            fprintf(f, "enter %s crushes=%d check=%d ign=%d = %s\n", name, crushes ? 1 : 0, check, ign, blocked ? "blocked" : "free");
        }
}

} // namespace

bool WriteOccFixture(FILE* f)
{
    for (int c = 0; c < 2; ++c)
    {
        const bool crushes = c == 1;
        Scenario(f, "empty", std::vector<Spec>(), crushes);
        for (int k = 0; k < 4; ++k)
            for (int o = 0; o < 3; ++o)
                for (int cr = 0; cr < 3; ++cr)
                {
                    char name[16];
                    snprintf(name, sizeof(name), "s%d%d%d", k, o, cr);
                    std::vector<Spec> v(1);
                    v[0].kind = k; v[0].owner = o; v[0].crush = cr;
                    Scenario(f, name, v, crushes);
                }
    }

    g_lcg = 2024;
    for (int sc = 0; sc < 300; ++sc)
    {
        const int n = 2 + int(NextRand() % 3);
        std::vector<Spec> list;
        std::string name = "r" + std::to_string(sc);
        for (int i = 0; i < n; ++i)
        {
            Spec s;
            s.kind = int(NextRand() % 4);
            s.owner = int(NextRand() % 3);
            s.crush = int(NextRand() % 3);
            list.push_back(s);
            name += "_" + std::to_string(s.kind) + std::to_string(s.owner) + std::to_string(s.crush);
        }

        Scenario(f, name.c_str(), list, sc % 2 == 0);
    }

    return true;
}

} // namespace openra_port
