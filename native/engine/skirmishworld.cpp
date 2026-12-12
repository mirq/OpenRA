// engine/skirmishworld.cpp -- a skirmish game's start and rules (SimWorld members; PORTING-WARPOS.md §1 "Skirmish"), ported from
//   OpenRA.Mods.Common/Traits/World/CreateMapPlayers.cs (player order, SetupPlayerMasks), OpenRA.Game/Player.cs (ResolveFaction,
//   the faction and spawn point draws), Traits/World/MapStartingLocations.cs (AssignHomeLocation, WorldLoaded's exploration),
//   Traits/World/SpawnStartingUnits.cs + MapStartingUnits.cs, Traits/World/SpawnMapActors.cs (the map actors' constructor
//   draws), Traits/Player/ConquestVictoryConditions.cs + MissionObjectives.cs + PlayerExtensions.HasNoRequiredUnits,
//   Traits/OwnerLostAction.cs, PlayerResources / Shroud / MapOptions / ProvidesPrerequisite / ProvidesTechPrerequisite (the lobby
//   options).
// The data comes from the pack's "skirmish" entry (PackBuilder D2kSkirmish.cs) and the per-player-count entries ("@P").
// The C# reference is native/tests/world/csharp (HeadlessWorld.CreateSkirmish: OpenRA's own lobby start).
#include <algorithm>
#include <stdlib.h>
#include <string.h>

#include "ecoact.h"
#include "log.h"
#include "simworld.h"
#include "../script/mission.h"

namespace openra_port {

namespace {

struct SkReader
{
    const uint8_t* p;
    const uint8_t* end;
    bool ok;

    bool Need(size_t n)
    {
        if (!ok || size_t(end - p) < n)
            ok = false;
        return ok;
    }
    int U8() { return Need(1) ? *p++ : 0; }
    int U16()
    {
        if (!Need(2))
            return 0;
        const int v = PackFile::ReadU16(p);
        p += 2;
        return v;
    }
    int S16() { return int16_t(U16()); }
    int32_t S32()
    {
        if (!Need(4))
            return 0;
        const int32_t v = int32_t(PackFile::ReadU32(p));
        p += 4;
        return v;
    }
    std::string Str()
    {
        const int n = U8();
        if (!Need(size_t(n)))
            return std::string();
        std::string s(reinterpret_cast<const char*>(p), size_t(n));
        p += n;
        return s;
    }
    void Strs(std::vector<std::string>* out)
    {
        const int n = U8();
        for (int i = 0; i < n && ok; ++i)
            out->push_back(Str());
    }
};

bool Contains(const std::vector<std::string>& v, const std::string& s)
{
    return std::find(v.begin(), v.end(), s) != v.end();
}

const std::string* OptionValue(const SkirmishSetup& setup, const char* id)
{
    for (size_t i = 0; i < setup.options.size(); ++i)
        if (setup.options[i].first == id)
            return &setup.options[i].second;
    return NULL;
}

// Session.GlobalSettings.OptionOrDefault(id, bool): LobbyOptionState.IsEnabled is Value == "True".
bool BoolOption(const SkirmishSetup& setup, const char* id, bool def)
{
    const std::string* v = OptionValue(setup, id);
    if (!v)
        return def;
    return *v == "True" || *v == "true";
}

} // namespace

// ---------------------------------------------------------------------------------------------------------- the pack's info

bool SimWorld::LoadSkirmishInfo(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("skirmish");
    if (idx < 0 || pack.EntryType(idx) != 0x534B4D31u)
    {
        snprintf(err, errLen, "skirmish entry missing (not a skirmish pack)");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "skirmish entry unreadable");
        return false;
    }
    SkReader r = { &buf[0], &buf[0] + buf.size(), true };
    if (r.U8() != 1)
    {
        snprintf(err, errLen, "skirmish entry version unknown (rebuild the pack)");
        return false;
    }
    SkInfo& k = sk_;
    k = SkInfo();
    r.Str(); // the map title
    k.worldOwner = 0;
    k.hasCrates = false;
    r.Strs(&k.playable);
    const int np = r.U8();
    for (int i = 0; i < np; ++i)
    {
        const std::string name = r.Str();
        const std::string faction = r.Str();
        if (r.U8() != 0)
            k.worldOwner = i;
        k.nonPlayable.push_back(std::make_pair(name, faction));
    }
    const int nf = r.U8();
    for (int i = 0; i < nf; ++i)
    {
        SkFaction f;
        f.name = r.Str();
        f.selectable = r.U8() != 0;
        r.Strs(&f.random);
        k.factions.push_back(f);
    }
    const int ns = r.U8();
    for (int i = 0; i < ns; ++i)
    {
        const int x = r.S16(), y = r.S16();
        k.spawns.push_back(CPos::Make(x, y, 0));
    }
    k.separateTeamSpawns = r.U8() != 0;
    k.exploreRange = r.S32();
    k.defaultClass = r.Str();
    const int nc = r.U8();
    for (int i = 0; i < nc; ++i)
    {
        SkStartClass c;
        c.cls = r.Str();
        r.Strs(&c.factions);
        c.base = r.Str();
        c.offX = r.S16();
        c.offY = r.S16();
        c.baseFacing = r.S16();
        r.Strs(&c.support);
        c.supportFacing = r.S16();
        c.inner = r.S16();
        c.outer = r.S16();
        k.classes.push_back(c);
    }
    k.defaultCash = r.S32();
    k.shortGame = r.U8() != 0;
    k.techLevel = r.Str();
    k.explored = r.U8() != 0;
    k.fog = r.U8() != 0;
    k.creeps = r.U8() != 0;
    k.cheats = r.U8() != 0;
    const int npre = r.U8();
    for (int i = 0; i < npre; ++i)
    {
        std::pair<std::string, std::vector<std::string> > e;
        e.first = r.Str();
        r.Strs(&e.second);
        k.playerPrereq.push_back(e);
    }
    const int ntech = r.U8();
    for (int i = 0; i < ntech; ++i)
    {
        std::pair<std::string, std::vector<std::string> > e;
        e.first = r.Str();
        r.Strs(&e.second);
        k.techLevels.push_back(e);
    }
    const int ncs = r.U8();
    for (int i = 0; i < ncs; ++i)
    {
        k.hasCrates = true;
        k.crateMin = r.S32();
        k.crateMax = r.S32();
        k.crateInterval = r.S32();
        k.crateInitialDelay = r.S32();
        k.crateWaterChance = r.S32();
        r.Strs(&k.crateValidGround);
        const int na = r.U8();
        for (int j = 0; j < na; ++j)
        {
            k.crateActors.push_back(r.Str());
            k.crateShares.push_back(r.S32());
        }
        k.crateDuration = r.S32();
        k.cratesDefault = r.U8() != 0;
    }
    const int nbox = r.U8();
    for (int i = 0; i < nbox; ++i)
    {
        std::pair<std::string, std::vector<std::string> > e;
        e.first = r.Str();
        k.prereqCheckboxDefault.push_back(r.U8() != 0);
        r.Strs(&e.second);
        k.prereqCheckboxes.push_back(e);
    }
    const int nPerP = r.U8();
    const int want = int(playerNames_.size());
    for (int i = 0; i < nPerP; ++i)
    {
        const int p = r.U8();
        const int draws = r.S32();
        const uint32_t firstFree = uint32_t(r.S32());
        if (p + int(k.nonPlayable.size()) + 1 == want)
        {
            k.draws = draws;
            k.firstFreeId = firstFree;
        }
    }
    const int nTypes = r.U16();
    for (int i = 0; i < nTypes && r.ok; ++i)
    {
        SkTypeRule t;
        t.name = r.Str();
        t.flags = r.U8();
        t.lostAction = r.U8();
        r.Strs(&t.deathTypes);
        t.owner = r.Str();
        k.typeRules.push_back(t);
    }
    const int nv = r.U16();
    for (int i = 0; i < nv && r.ok; ++i)
    {
        const int b = r.U16();
        k.variants.push_back(std::make_pair(b, r.Str()));
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "skirmish entry inconsistent");
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------- player random

// Player.ResolveFaction(factionName, factionInfos, playerRandom, requireSelectable): the index into sk_.factions, -1 on a map error.
int SimWorld::SkResolveFaction(const std::string& name, bool requireSelectable, MersenneTwister& rng) const
{
    std::vector<int> selectable;
    for (size_t i = 0; i < sk_.factions.size(); ++i)
        if (!requireSelectable || sk_.factions[i].selectable)
            selectable.push_back(int(i));
    if (selectable.empty())
        return -1;
    int selected = -1;
    for (size_t i = 0; i < selectable.size() && selected < 0; ++i)
        if (sk_.factions[size_t(selectable[i])].name == name)
            selected = selectable[i];
    if (selected < 0)
        selected = selectable[size_t(rng.Next(int(selectable.size())))]; // selectableFactions.Random(playerRandom)
    for (int i = 0; i <= 10 && !sk_.factions[size_t(selected)].random.empty(); ++i)
    {
        const std::vector<std::string>& members = sk_.factions[size_t(selected)].random;
        const std::string& member = members[size_t(rng.Next(int(members.size())))];
        selected = -1;
        for (size_t k = 0; k < selectable.size() && selected < 0; ++k)
            if (sk_.factions[size_t(selectable[k])].name == member)
                selected = selectable[k];
        if (selected < 0)
            return -1;
    }
    return selected;
}

// The template an owner of `owner`'s faction gets (PackBuilder exports the faction-dependent types once per faction).
int SimWorld::ResolveVariant(int tmpl, int owner) const
{
    if (skVariant_.empty() || tmpl < 0 || size_t(tmpl) >= skVariant_.size() || owner < 0 || size_t(owner) >= skFaction_.size())
        return tmpl;
    const int f = skFaction_[size_t(owner)];
    if (f < 0 || size_t(f) >= skVariant_[size_t(tmpl)].size() || skVariant_[size_t(tmpl)][size_t(f)] < 0)
        return tmpl;
    return skVariant_[size_t(tmpl)][size_t(f)];
}

// ---------------------------------------------------------------------------------------------------------- the start

bool SimWorld::SkirmishStart(const PackFile& pack, const SkirmishSetup& setup, char* err, size_t errLen)
{
    if (!LoadSkirmishInfo(pack, err, errLen))
        return false;
    const int slots = int(setup.slots.size());
    const int np = int(sk_.nonPlayable.size());
    const int n = int(playerNames_.size());
    if (slots < 2 || slots > int(sk_.playable.size()) || n != np + slots + 1)
    {
        snprintf(err, errLen, "skirmish: %d players do not fit the map (%d slots)", slots, int(sk_.playable.size()));
        return false;
    }
    for (int i = 0; i < slots; ++i)
        if (playerNames_[size_t(np + i)] != sk_.playable[size_t(i)])
        {
            snprintf(err, errLen, "skirmish: player %d is %s, expected %s", i, playerNames_[size_t(np + i)].c_str(), sk_.playable[size_t(i)].c_str());
            return false;
        }

    // The options (OptionOrDefault: absent ones take the rules' defaults).
    const std::string* v = OptionValue(setup, "techlevel");
    const std::string techLevel = v ? *v : sk_.techLevel;
    v = OptionValue(setup, "startingcash");
    const int cash = v ? atoi(v->c_str()) : sk_.defaultCash;
    v = OptionValue(setup, "startingunits");
    const std::string startClass = v ? *v : sk_.defaultClass;
    skShortGame_ = BoolOption(setup, "shortgame", sk_.shortGame);
    const bool explored = BoolOption(setup, "explored", sk_.explored);
    const bool fog = BoolOption(setup, "fog", sk_.fog);
    const bool crates = BoolOption(setup, "crates", true);
    const bool creeps = BoolOption(setup, "creeps", sk_.creeps);
    const bool separate = BoolOption(setup, "separateteamspawns", sk_.separateTeamSpawns);
    (void)crates;

    // ---- CreateMapPlayers / Player: factions and spawn points from the isolated player random
    MersenneTwister playerRandom(setup.seed);
    skFaction_.assign(size_t(n), -1);
    skSpawn_.assign(size_t(n), 0);
    for (int i = 0; i < np; ++i) // the unplayable map players: resolved to match the random state, not selectable-only
        skFaction_[size_t(i)] = SkResolveFaction(sk_.nonPlayable[size_t(i)].second, false, playerRandom);
    std::vector<int> occupied; // spawn points taken, in claim order
    std::vector<int> available;
    for (size_t i = 1; i <= sk_.spawns.size(); ++i)
        available.push_back(int(i));
    for (int i = 0; i < slots; ++i)
    {
        const int sp = setup.slots[size_t(i)].spawn;
        if (sp <= 0)
            continue;
        if (size_t(sp) > sk_.spawns.size() || std::find(occupied.begin(), occupied.end(), sp) != occupied.end())
        {
            snprintf(err, errLen, "skirmish: spawn point %d of slot %d is invalid or taken", sp, i);
            return false;
        }
        available.erase(std::remove(available.begin(), available.end(), sp), available.end());
        occupied.push_back(sp);
    }
    std::vector<CPos> home(size_t(n), CPos::Make(0, 0, 0));
    for (int i = 0; i < slots; ++i)
    {
        const SkirmishSlot& s = setup.slots[size_t(i)];
        const int p = np + i;
        std::string fname = s.faction;
        if (fname == "random")
            fname = "Random";
        skFaction_[size_t(p)] = SkResolveFaction(fname, true, playerRandom);
        if (skFaction_[size_t(p)] < 0)
        {
            snprintf(err, errLen, "skirmish: unknown faction %s", s.faction.c_str());
            return false;
        }
        int spawn = s.spawn;
        if (spawn <= 0 || size_t(spawn) > sk_.spawns.size())
        {
            if (available.empty())
            {
                snprintf(err, errLen, "skirmish: no free spawn point for slot %d", i);
                return false;
            }
            if (occupied.empty() || !separate)
                spawn = available[size_t(playerRandom.Next(int(available.size())))];
            else
            {
                // the most distant spawn point from everyone else: MaxBy (the first maximum) of the summed squared distances
                int64_t best = -1;
                for (size_t a = 0; a < available.size(); ++a)
                {
                    const CPos c = sk_.spawns[size_t(available[a]) - 1];
                    int64_t sum = 0;
                    for (size_t o = 0; o < occupied.size(); ++o)
                    {
                        const CPos q = sk_.spawns[size_t(occupied[o]) - 1];
                        const int64_t dx = q.X() - c.X(), dy = q.Y() - c.Y();
                        sum += dx * dx + dy * dy;
                    }
                    if (sum > best)
                    {
                        best = sum;
                        spawn = available[a];
                    }
                }
            }
            available.erase(std::remove(available.begin(), available.end(), spawn), available.end());
            occupied.push_back(spawn);
        }
        skSpawn_[size_t(p)] = spawn;
        home[size_t(p)] = sk_.spawns[size_t(spawn) - 1];
    }

    // ---- SetupPlayerMasks: the pack's masks (map allies / enemies) with the lobby's teams between the playable players
    skTeam_.assign(size_t(n), 0);
    for (int i = 0; i < slots; ++i)
        skTeam_[size_t(np + i)] = setup.slots[size_t(i)].team;
    for (int i = 0; i < slots; ++i)
        for (int j = 0; j < slots; ++j)
        {
            if (i == j)
                continue;
            const int a = np + i, b = np + j;
            const uint64_t bit = world_.players[b].mask;
            const bool allied = skTeam_[size_t(a)] != 0 && skTeam_[size_t(a)] == skTeam_[size_t(b)];
            world_.players[a].allied &= ~bit;
            world_.players[a].enemy &= ~bit;
            if (allied)
                world_.players[a].allied |= bit;
            else
                world_.players[a].enemy |= bit;
        }
    if (BoolOption(setup, "allybuild", true))
        for (int i = 0; i < slots; ++i)
            for (int j = i + 1; j < slots; ++j)
                if (skTeam_[size_t(np + i)] != 0 && skTeam_[size_t(np + i)] == skTeam_[size_t(np + j)])
                {
                    snprintf(err, errLen, "skirmish: team games need the lobby option allybuild = False (ally build radius is not ported)");
                    return false;
                }

    // ---- the players' economy: cash, and the prerequisites the player actor provides (faction + tech level)
    std::vector<std::string> techPrereqs;
    bool techFound = false;
    for (size_t i = 0; i < sk_.techLevels.size(); ++i)
        if (sk_.techLevels[i].first == techLevel)
        {
            techPrereqs = sk_.techLevels[i].second;
            techFound = true;
        }
    if (!techFound)
    {
        snprintf(err, errLen, "skirmish: unknown tech level %s", techLevel.c_str());
        return false;
    }
    for (int p = 0; p < n; ++p)
    {
        EcoPlayer& pl = players_[size_t(p)];
        pl.cash = cash;
        pl.prerequisites.clear();
        const std::string& fn = skFaction_[size_t(p)] >= 0 ? sk_.factions[size_t(skFaction_[size_t(p)])].name : std::string();
        for (size_t i = 0; i < sk_.playerPrereq.size(); ++i)
            if (sk_.playerPrereq[i].second.empty() || Contains(sk_.playerPrereq[i].second, fn))
                pl.prerequisites.push_back(sk_.playerPrereq[i].first);
        for (size_t i = 0; i < techPrereqs.size(); ++i)
            pl.prerequisites.push_back(techPrereqs[i]);
        // LobbyPrerequisiteCheckbox (autoconcrete): the prerequisites while the checkbox is enabled
        for (size_t i = 0; i < sk_.prereqCheckboxes.size(); ++i)
            if (BoolOption(setup, sk_.prereqCheckboxes[i].first.c_str(), sk_.prereqCheckboxDefault[i]))
                for (size_t k = 0; k < sk_.prereqCheckboxes[i].second.size(); ++k)
                    pl.prerequisites.push_back(sk_.prereqCheckboxes[i].second[k]);
    }

    // ---- the bot slots (engine/bot.cpp): Player.IsBot, the bots' conditions and prerequisites -- before the starting units exist
    if (!SkirmishBots(setup, np, err, errLen))
        return false;

    // ---- faction variants of the templates
    skVariant_.assign(templateNames_.size(), std::vector<int>(sk_.factions.size(), -1));
    for (size_t i = 0; i < sk_.variants.size(); ++i)
    {
        int f = -1;
        for (size_t k = 0; k < sk_.factions.size(); ++k)
            if (sk_.factions[k].name == sk_.variants[i].second)
                f = int(k);
        const int base = sk_.variants[i].first;
        // the variant is the template appended after the base block: its index follows the order of the pack's variants
        const int variantIndex = int(templateNames_.size() - sk_.variants.size() + i);
        if (f < 0 || base < 0 || base >= int(templateNames_.size()) || templateNames_[size_t(variantIndex)] != templateNames_[size_t(base)])
        {
            snprintf(err, errLen, "skirmish: faction variant %d does not match the template list", int(i));
            return false;
        }
        skVariant_[size_t(base)][size_t(f)] = variantIndex;
    }

    // ---- the world's SharedRandom and the map actors' constructor draws (SpawnMapActors)
    sharedRandom_ = MersenneTwister(setup.seed);
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (a.eco < 0)
            continue;
        const EcoInfo& e = EcoOf(a);
        if (e.bloom)
            a.bloomGrowTicks = sharedRandom_.Next(e.bloomLifetimeMin, e.bloomLifetimeMax); // SpiceBloom's constructor
        InitCreepFields(a, true);                                                             // KillsSelf, Wanders
    }
    if (int(sharedRandom_.TotalCount) != sk_.draws)
    {
        snprintf(err, errLen, "skirmish: the map actors drew %d values, OpenRA %d (a constructor draw is not modelled)", int(sharedRandom_.TotalCount),
                 sk_.draws);
        return false;
    }
    nextActorId_ = sk_.firstFreeId;

    // ---- CrateSpawner (the lobby's crates option) and the crate actions' faction masks (bit = faction -> bit = player)
    skExplored_ = explored;
    skCratesEnabled_ = sk_.hasCrates && crates;
    skCrateTicks_ = sk_.crateInitialDelay;
    skCrates_ = 0;
    skCrateGround_ = 0;
    for (size_t i = 0; i < sk_.crateValidGround.size(); ++i)
        for (size_t t = 0; t < terrainNames_.size(); ++t)
            if (terrainNames_[t] == sk_.crateValidGround[i])
                skCrateGround_ |= uint64_t(1) << t;
    for (size_t i = 0; i < combat_.size(); ++i)
        for (size_t a = 0; a < combat_[i].crateActions.size(); ++a)
        {
            CrateAction& ca = combat_[i].crateActions[a];
            if (ca.kind != 4 && ca.kind != 5)
                continue;
            const uint32_t byFaction = ca.factionPlayers;
            ca.factionPlayers = 0;
            for (int p = 0; p < n; ++p)
                if (skFaction_[size_t(p)] >= 0 && (byFaction >> skFaction_[size_t(p)] & 1) != 0)
                    ca.factionPlayers |= uint32_t(1) << p;
        }

    // ---- ActorSpawnManager (MapCreeps): the lobby's worms option
    spawnManager_.enabled = spawnManager_.present && creeps;

    // ---- SpawnStartingUnits: for every playable player, in World.Players order
    for (int i = 0; i < slots; ++i)
    {
        const int p = np + i;
        const std::string& fn = sk_.factions[size_t(skFaction_[size_t(p)])].name;
        std::vector<const SkStartClass*> groups;
        for (size_t c = 0; c < sk_.classes.size(); ++c)
            if (sk_.classes[c].cls == startClass && Contains(sk_.classes[c].factions, fn))
                groups.push_back(&sk_.classes[c]);
        if (groups.empty())
        {
            snprintf(err, errLen, "skirmish: no starting units for faction %s with class %s", fn.c_str(), startClass.c_str());
            return false;
        }
        const SkStartClass& g = *groups[size_t(sharedRandom_.Next(int(groups.size())))]; // RandomOrDefault
        std::vector<CPos> homeLocations;
        if (!g.base.empty())
        {
            const int facing = g.baseFacing >= 0 ? g.baseFacing : sharedRandom_.Next(1024);
            const int tmpl = TemplateIndex(g.base.c_str());
            if (tmpl < 0)
            {
                snprintf(err, errLen, "skirmish: base actor %s is not a template", g.base.c_str());
                return false;
            }
            const CPos at = CPos::Make(home[size_t(p)].X() + g.offX, home[size_t(p)].Y() + g.offY, 0);
            const int idx = CreateActor(ResolveVariant(tmpl, p), p, at, false, WPos::Make(0, 0, 0), facing, true);
            AddToWorld(idx);
            if (actors_[size_t(idx)].mobileType < 0)
            {
                snprintf(err, errLen, "skirmish: an immovable base actor is not ported");
                return false;
            }
            homeLocations.push_back(actors_[size_t(idx)].cell); // the base is movable: support actors path to its location
        }
        else
            homeLocations.push_back(home[size_t(p)]);
        if (g.support.empty())
            continue;
        std::vector<CPos> ring;
        FindTilesInAnnulus(home[size_t(p)], g.inner + 1, g.outer, &ring);
        for (size_t s = 0; s < g.support.size(); ++s)
        {
            const int tmpl = TemplateIndex(g.support[s].c_str());
            if (tmpl < 0)
            {
                snprintf(err, errLen, "skirmish: support actor %s is not a template", g.support[s].c_str());
                return false;
            }
            const int rt = ResolveVariant(tmpl, p);
            const int mt = templateMobileType_[size_t(rt)];
            std::vector<CPos> valid;
            for (size_t c = 0; c < ring.size(); ++c)
            {
                if (mt >= 0)
                {
                    // ip.CanEnterCell(w, null, c): the terrain is passable and nothing stands in the cell (a theoretical check), then
                    // the path test PathMightExistForLocomotorBlockedByImmovable to any home location
                    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(mt)].locomotor)];
                    if (!InMap(ring[c]) || l.cost[CellIndex(ring[c])] == kUnreachableCellCost)
                        continue;
                    const CellCache cache = UpdateCellBlocking(l.world, map_, ring[c], l.sharesCell, subCellCount_);
                    if (CanMoveFreelyInto(false, 0, cache, BLOCK_ALL) != BLOCK_FREE)
                        continue;
                    bool reach = false;
                    for (size_t h = 0; h < homeLocations.size() && !reach; ++h)
                        reach = l.hpfImmovable->PathExists(ring[c], homeLocations[h]);
                    if (!reach)
                        continue;
                }
                else
                {
                    // AircraftInfo.CanEnterCell: in the map, landable terrain, and no actor in the cell
                    const EcoInfo& ae = ecoInfo_[size_t(templateEcoBase_ + rt)];
                    std::vector<uint32_t> ids;
                    map_.GetActorsAt(ring[c], &ids);
                    if (!ae.aircraft || !InMap(ring[c]) || (ae.landableTerrain & (uint64_t(1) << terrain_[CellIndex(ring[c])])) == 0 || !ids.empty())
                        continue;
                }
                valid.push_back(ring[c]);
            }
            if (valid.empty())
            {
                LogLine("skirmish: no cells available to spawn starting unit %s for player %d", g.support[s].c_str(), p);
                continue;
            }
            const CPos cell = valid[size_t(sharedRandom_.Next(int(valid.size())))];
            const bool shares = mt >= 0 && locomotors_[size_t(mobileTypes_[size_t(mt)].locomotor)].sharesCell;
            const int sub = shares ? FreeSubCell(cell, SUBCELL_ANY, -1) : 0; // ActorMap.FreeSubCell(validCell)
            const int facing = g.supportFacing >= 0 ? g.supportFacing : sharedRandom_.Next(1024);
            const int idx = CreateActor(rt, p, cell, false, WPos::Make(0, 0, 0), facing, true);
            AddToWorld(idx);
            if (mt >= 0 && sub != SUBCELL_INVALID && sub != actors_[size_t(idx)].subCell)
                SetPosition(actors_[size_t(idx)], cell, sub);
            if (mt < 0 && EcoOf(actors_[size_t(idx)]).aircraft) // Aircraft.GetCreationActivity: SpawnedByMapInit
                QueueActivity(actors_[size_t(idx)], true, Own(actors_[size_t(idx)], new AircraftCreationActivity()));
        }
    }

    // ---- Shroud.Created: the explored map option (ExploreAll) and the fog option
    for (int p = 0; p < n; ++p)
    {
        if (explored)
            ExploreAll(p);
        shroud_[size_t(p)].fogOff = !fog;
    }

    // ---- MapStartingLocations.WorldLoaded: explore InitialExploreRange around each home location, for the player and its allies
    for (int i = 0; i < slots; ++i)
    {
        const int p = np + i;
        std::vector<int> cells;
        ProjectedCellsInRange(CenterOfCell(home[size_t(p)]), 0, sk_.exploreRange, &cells);
        for (int q = 0; q < n; ++q)
            if (Relationship(p, q) == 4)
                for (size_t c = 0; c < cells.size(); ++c)
                    shroud_[size_t(q)].explored[size_t(cells[c])] = 1;
    }

    // ---- ConquestVictoryConditions
    skWin_.assign(size_t(n), 0);
    skObjective_.assign(size_t(n), -1);
    skHasObjective_.assign(size_t(n), 0);
    skSpectating_.assign(size_t(n), 0);
    skCombatant_.assign(size_t(n), 0);
    skOthersKnown_.assign(size_t(n), 0);
    skOthers_.assign(size_t(n), std::vector<int>());
    for (int i = 0; i < slots; ++i)
        skCombatant_[size_t(np + i)] = 1;
    skSpectating_[size_t(n - 1)] = 1; // "Everyone" (PlayerReference.Spectating)
    skAnySpectating_ = true;
    skActive_ = true;
    return true;
}

// ---------------------------------------------------------------------------------------------------------- crates

// CrateSpawner.Tick (after the ActorSpawnManager among the world actor's traits).
void SimWorld::SkCrateSpawnerTick()
{
    if (!skActive_ || !skCratesEnabled_)
        return;
    if (--skCrateTicks_ <= 0)
    {
        skCrateTicks_ = sk_.crateInterval;
        const int toSpawn = std::max(0, sk_.crateMin - skCrates_) + (skCrates_ < sk_.crateMax && sk_.crateMax > sk_.crateMin ? 1 : 0);
        for (int i = 0; i < toSpawn; ++i)
            SkCrateSpawn();
    }
}

// CrateSpawner.SpawnCrate: the water draw, ChooseDropCell (100 tries of Map.ChooseRandomCell), the crate actor's share draw; the
// crate is created at the frame end.
void SimWorld::SkCrateSpawn()
{
    const bool inWater = sharedRandom_.Next(100) < sk_.crateWaterChance;
    if (inWater)
    {
        LogLine("skirmish: water crates are not ported");
        SimAbort();
    }
    int cx = -1, cy = -1;
    for (int n = 0; n < 100; ++n)
    {
        const int x = sharedRandom_.Next(bounds_[0], bounds_[0] + bounds_[2]);
        const int y = sharedRandom_.Next(bounds_[1], bounds_[1] + bounds_[3]);
        if ((skCrateGround_ & (uint64_t(1) << terrain_[size_t(y) * mapW_ + x])) == 0)
            continue;
        std::vector<uint32_t> ids;
        map_.GetActorsAt(CPos::Make(x, y, 0), &ids);
        if (!ids.empty())
            continue;
        cx = x;
        cy = y;
        break;
    }
    if (cx < 0)
        return; // pp == null
    int total = 0;
    for (size_t i = 0; i < sk_.crateShares.size(); ++i)
        total += sk_.crateShares[i];
    const int pick = sharedRandom_.Next(total);
    int cumulative = 0, chosen = -1;
    for (size_t i = 0; i < sk_.crateShares.size() && chosen < 0; ++i)
    {
        cumulative += sk_.crateShares[i];
        if (pick <= cumulative)
            chosen = int(i);
    }
    if (chosen < 0)
        return;
    const int tmpl = TemplateIndex(sk_.crateActors[size_t(chosen)].c_str());
    if (tmpl < 0)
    {
        LogLine("skirmish: the crate actor %s is not a template", sk_.crateActors[size_t(chosen)].c_str());
        SimAbort();
    }
    QueueFrameTask(FT_CRATE_SPAWN, tmpl, cx * 65536 + cy);
}

// ---------------------------------------------------------------------------------------------------------- conquest

int SimWorld::WinStateOf(int player) const
{
    return skActive_ ? skWin_[size_t(player)] : script_ ? int(script_->WinState(player)) : 0; // skirmish: the conquest rules (no Lua objectives)
}

// The MustBeDestroyed / OwnerLostAction rules of an actor's type: bit 0 MustBeDestroyed, bit 1 RequiredForShortGame.
int SimWorld::SkTypeFlags(const Actor& a) const
{
    for (size_t i = 0; i < sk_.typeRules.size(); ++i)
        if (sk_.typeRules[i].name == a.type)
            return sk_.typeRules[i].flags;
    return 0;
}

// PlayerExtensions.HasNoRequiredUnits + ConquestVictoryConditions.Tick, per player actor.
void SimWorld::SkirmishVictoryTick(int player)
{
    if (!skActive_ || !skCombatant_[size_t(player)] || skWin_[size_t(player)] != 0)
        return;
    if (skObjective_[size_t(player)] < 0)
    {
        skObjective_[size_t(player)] = 0; // mo.Add(owner, "Destroy all opposition!", "Primary", inhibitAnnouncement)
        skHasObjective_[size_t(player)] = 1;
    }
    bool any = false;
    for (size_t i = 0; i < actors_.size() && !any; ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex != player)
            continue;
        const int f = SkTypeFlags(a);
        if (!(f & 1))
            continue;
        if (skShortGame_)
            any = (f & 2) != 0 && (a.inWorld || !(a.isDead || a.disposing));
        else
            any = a.inWorld;
    }
    if (!any)
    {
        SkMarkFailed(player);
        return;
    }
    if (!skOthersKnown_[size_t(player)])
    {
        skOthersKnown_[size_t(player)] = 1;
        for (size_t q = 0; q < players_.size(); ++q)
            if (skCombatant_[q] && int(q) != player && Relationship(player, int(q)) != 4)
                skOthers_[size_t(player)].push_back(int(q));
    }
    const std::vector<int>& others = skOthers_[size_t(player)];
    if (others.empty())
        return;
    for (size_t k = 0; k < others.size(); ++k)
        if (skWin_[size_t(others[k])] != 2)
            return;
    SkMarkCompleted(player);
}

void SimWorld::SkMarkCompleted(int player)
{
    skObjective_[size_t(player)] = 1; // Completed
    skWin_[size_t(player)] = 1;
    skSpectating_[size_t(player)] = 1; // Player.Spectating: WinState != Undefined (not a mission map)
    // CheckIfGameIsOver
    bool over = true;
    for (size_t p = 0; p < players_.size(); ++p)
        if (skCombatant_[p] && skHasObjective_[p] && skWin_[p] == 0)
            over = false;
    skGameOver_ = skGameOver_ || over;
}

void SimWorld::SkMarkFailed(int player)
{
    skObjective_[size_t(player)] = 2; // Failed
    skWin_[size_t(player)] = 2;
    skSpectating_[size_t(player)] = 1;
    SkirmishOwnerLost(player);
    bool over = true;
    for (size_t p = 0; p < players_.size(); ++p)
        if (skCombatant_[p] && skHasObjective_[p] && skWin_[p] == 0)
            over = false;
    skGameOver_ = skGameOver_ || over;
}

// ConquestVictoryConditions.OnPlayerLost: every INotifyOwnerLost actor of the player (ActorsWithTrait order: ActorID) acts.
void SimWorld::SkirmishOwnerLost(int player)
{
    const size_t count = actors_.size();
    for (size_t i = 0; i < count; ++i)
    {
        Actor& a = actors_[i];
        if (a.ownerIndex != player || (!a.inWorld && Disposed(a)))
            continue;
        const SkTypeRule* rule = NULL;
        for (size_t k = 0; k < sk_.typeRules.size() && !rule; ++k)
            if (sk_.typeRules[k].name == a.type)
                rule = &sk_.typeRules[k];
        if (!rule || rule->lostAction == 0)
            continue;
        if (rule->lostAction == 1)
        {
            uint32_t types = 0;
            for (size_t t = 0; t < rule->deathTypes.size(); ++t)
                for (size_t c = 0; c < combatNames_.size() && c < 32; ++c)
                    if (combatNames_[c] == rule->deathTypes[t])
                        types |= uint32_t(1) << c;
            if (a.info >= 0 && !a.disposing && !a.isDead)
                InflictDamage(a, int(i), MaxHp(a), types, true); // Actor.Kill(self, DeathTypes)
        }
        else if (rule->lostAction == 2)
            DisposeActor(a);
        else
        {
            const int owner = PlayerIndex(rule->owner.c_str());
            if (owner >= 0)
                ChangeOwner(int(i), owner); // Actor.ChangeOwner (a frame end task)
        }
    }
}

void SimWorld::WriteSkirmishTrace(FILE* f) const
{
    static const char* const kWin[] = { "Undefined", "Won", "Lost" };
    static const char* const kState[] = { "Incomplete", "Completed", "Failed" };
    for (size_t p = 0; p < players_.size(); ++p)
    {
        if (!skHasObjective_[p])
            continue;
        fprintf(f, "W %s %s\n", playerNames_[p].c_str(), kWin[skWin_[p]]);
        const int state = skObjective_[p] < 0 ? 0 : skObjective_[p];
        fprintf(f, "O %s 0 Primary 1 %s\n", playerNames_[p].c_str(), kState[state]);
    }
}

} // namespace openra_port
