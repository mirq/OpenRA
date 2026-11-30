// engine/simworld.cpp -- see simworld.h.
#include "simworld.h"

#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

struct Reader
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
    int S16()
    {
        if (!Need(2))
            return 0;
        const int v = int16_t(PackFile::ReadU16(p));
        p += 2;
        return v;
    }
    int U16()
    {
        if (!Need(2))
            return 0;
        const int v = PackFile::ReadU16(p);
        p += 2;
        return v;
    }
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
};

} // namespace

SimWorld::SimWorld() : mapW_(0), mapH_(0), heuristicWeight_(100), subCellCount_(0), sharedRandom_(0)
{
    memset(&world_, 0, sizeof(world_));
}

SimWorld::~SimWorld()
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        delete actors_[i].move;
        delete actors_[i].ctx;
    }
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        delete locomotors_[l].hpfNone;
        delete locomotors_[l].hpfImmovable;
    }
}

// "pathing" PTH1, big-endian: u16 PathFinderInfo.HeuristicWeightPercentage (Math.Max(100, ..)),
// u8 Grid.SubCellOffsets.Length, u8 locomotorCount (world entry order); per locomotor
// i16 min TerrainSpeeds cost, u8 SharesCell.
bool SimWorld::LoadPathing(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("pathing");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_PTH1)
    {
        snprintf(err, errLen, "pathing entry missing (rebuild the mission pack)");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "pathing entry unreadable");
        return false;
    }
    Reader r = { &buf[0], &buf[0] + buf.size(), true };
    heuristicWeight_ = r.U16();
    subCellCount_ = r.U8();
    if (r.U8() != int(locomotors_.size()))
        r.ok = false;
    for (size_t l = 0; l < locomotors_.size() && r.ok; ++l)
    {
        locomotors_[l].cheapestCost = int16_t(r.S16());
        locomotors_[l].sharesCell = r.U8() != 0;
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "pathing entry inconsistent");
        return false;
    }
    return true;
}

bool SimWorld::Load(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("world");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_WLD1)
    {
        snprintf(err, errLen, "world entry missing");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "world entry unreadable");
        return false;
    }
    Reader r = { &buf[0], &buf[0] + buf.size(), true };
    mapW_ = r.U16();
    mapH_ = r.U16();
    for (int i = 0; i < 4; ++i)
        bounds_[i] = r.S16(); // Map.Bounds: Map.Contains
    const size_t cells = size_t(mapW_) * mapH_;
    if (!r.Need(cells))
    {
        snprintf(err, errLen, "world: terrain truncated");
        return false;
    }
    r.p += cells; // terrain types: costs and speeds below already apply them

    locomotors_.resize(size_t(r.U8()));
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        Locomotor& loco = locomotors_[l];
        loco.name = r.Str();
        loco.hpfNone = NULL;
        loco.hpfImmovable = NULL;
        loco.cost.resize(cells);
        loco.speed.resize(cells);
        for (size_t c = 0; c < cells; ++c)
            loco.cost[c] = int16_t(r.S16());
        for (size_t c = 0; c < cells; ++c)
            loco.speed[c] = uint16_t(r.U16());
    }
    mobileTypes_.resize(size_t(r.U8()));
    for (size_t m = 0; m < mobileTypes_.size(); ++m)
    {
        MobileType& t = mobileTypes_[m];
        t.name = r.Str();
        t.locomotor = r.U8();
        t.speed = r.S32();
        t.turnSpeed = r.S16();
        if (t.locomotor >= int(locomotors_.size()))
            r.ok = false;
    }

    const int players = r.U8();
    if (players > 32)
        r.ok = false;
    std::vector<std::string> playerNames;
    for (int i = 0; i < players && r.ok; ++i)
    {
        playerNames.push_back(r.Str());
        world_.players[i].mask = uint64_t(1) << i;
        world_.players[i].allied = uint32_t(r.S32());
        world_.players[i].enemy = uint32_t(r.S32());
        world_.allPlayersMask |= uint64_t(1) << i;
    }
    // shortcut: locomotor Crushes and actor Crushable are not exported yet (no crushing); export
    // them when a fixture needs infantry crushed by vehicles.
    world_.locomotorCrushesEmpty = true;

    actors_.resize(size_t(r.U16()));
    for (size_t i = 0; i < actors_.size() && r.ok; ++i)
    {
        Actor& a = actors_[i];
        a.id = uint32_t(r.S32());
        a.type = r.Str();
        a.owner = r.Str();
        a.name = r.Str();
        const int32_t x = r.S32(), y = r.S32(), z = r.S32();
        a.pos = WPos::Make(x, y, z);
        a.facing = r.S16();
        const int cx = r.S16(), cy = r.S16();
        a.cell = CPos::Make(cx, cy, 0);
        a.subCell = r.U8();
        a.mobileType = r.S16();
        a.move = NULL;
        a.ctx = NULL;
        a.ownerIndex = -1;
        if (a.mobileType >= int(mobileTypes_.size()))
            r.ok = false;
        const int occupied = r.U8();
        for (int c = 0; c < occupied; ++c)
        {
            const int ox = r.S16(), oy = r.S16();
            a.occupiedSubCell.push_back(r.U8());
            a.occupied.push_back(CPos::Make(ox, oy, 0));
        }
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "world entry inconsistent");
        return false;
    }

    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        for (size_t p = 0; p < playerNames.size(); ++p)
            if (playerNames[p] == a.owner)
                a.ownerIndex = int(p);
        if (a.ownerIndex < 0)
        {
            snprintf(err, errLen, "world: actor %lu has an unknown owner", (unsigned long)a.id);
            return false;
        }
        ::openra_port::Actor blocker;
        memset(&blocker, 0, sizeof(blocker));
        blocker.owner = a.ownerIndex;
        blocker.kind = a.mobileType >= 0 ? MOBILE_STATIONARY : NOT_MOBILE;
        a.mapSlot = map_.Add(blocker);
        for (size_t c = 0; c < a.occupied.size(); ++c)
            map_.AddInfluence(a.mapSlot, a.occupied[c], a.occupiedSubCell[c]);
    }

    if (!LoadPathing(pack, err, errLen))
        return false;

    // PathFinder.WorldLoaded: per locomotor a HierarchicalPathFinder for BlockedByActor.None and one
    // for Immovable, whose cellsWithBlockingActor are the cells of actors that are not Mobile
    // (ActorIsBlocking) unless the locomotor can share the cell (ActorCellIsBlocking).
    // shortcut: no crushable / temporary-blocker / transit-only immovable actors are exported;
    // ActorIsBlocking's exceptions for them matter once walls, gates or blooms occupy cells.
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        Locomotor& loco = locomotors_[l];
        std::vector<CPos> blocking;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (actors_[i].mobileType < 0)
                for (size_t c = 0; c < actors_[i].occupied.size(); ++c)
                    if (!(loco.sharesCell && map_.HasFreeSubCell(actors_[i].occupied[c], subCellCount_)))
                        blocking.push_back(actors_[i].occupied[c]);
        PathMapInfo m = { mapW_, mapH_, bounds_[0], bounds_[1], bounds_[2], bounds_[3], &loco.cost[0], loco.cheapestCost };
        loco.pathMap = m;
        loco.hpfNone = new HierarchicalPathFinder(loco.pathMap, NULL);
        loco.hpfImmovable = new HierarchicalPathFinder(loco.pathMap, &blocking);
    }
    return true;
}

void SimWorld::SetCell(Actor& a, CPos cell)
{
    if (cell.bits == a.cell.bits)
        return;
    map_.RemoveInfluence(a.mapSlot, a.cell);
    map_.AddInfluence(a.mapSlot, cell, a.subCell);
    a.cell = cell;
}

void SimWorld::InitCtx(Actor& a)
{
    const MobileType& t = mobileTypes_[size_t(a.mobileType)];
    const Locomotor& l = locomotors_[size_t(t.locomotor)];
    delete a.ctx;
    a.ctx = new MoveWorldCtx();
    a.ctx->actors = &map_;
    a.ctx->world = &world_;
    a.ctx->moverId = a.mapSlot;
    a.ctx->costs = &l.cost[0];
    a.ctx->cols = mapW_;
    a.ctx->rows = mapH_;
    a.ctx->waitAverage = 40;        // shortcut: LocomotorInfo.WaitAverage default, not exported yet
    a.ctx->nearCells = 8;           // Mobile.ResolveOrder: WDist.FromCells(8)
    a.ctx->sharedRandom = &sharedRandom_;
    a.ctx->terrainSpeed = &l.speed[0];
    a.ctx->baseSpeed = t.speed;
    a.ctx->sharesCell = l.sharesCell;
    a.ctx->subCellCount = subCellCount_;
    a.ctx->hpfNone = l.hpfNone;
    a.ctx->hpfImmovable = l.hpfImmovable;
    a.ctx->heuristicWeight = heuristicWeight_;
}

bool SimWorld::IssueMove(const char* mapName, CPos cell)
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (a.name != mapName || a.mobileType < 0)
            continue;
        const MobileType& t = mobileTypes_[size_t(a.mobileType)];
        delete a.move;
        InitCtx(a);
        const int speed = t.speed; // unused: terrainSpeed set in InitCtx

        // Move.OnFirstRun: the first check of PathSearchOrder that yields a path.
        // shortcut: evaluated when the order is issued, before this tick's lower-ID actors moved,
        // and without evaluateNearestMovableCell (the target is used as given).
        static const BlockedByActor kPathSearchOrder[4] = { BLOCK_ALL, BLOCK_STATIONARY, BLOCK_IMMOVABLE, BLOCK_NONE };
        std::vector<CPos> path;
        for (int c = 0; c < 4 && path.empty(); ++c)
            path = MoveEvalPath(*a.ctx, a.cell, cell, kPathSearchOrder[c]);
        a.move = new MoveActivity(path, a.cell, WAngle::Make(a.facing), WAngle::Make(t.turnSpeed), speed, a.ctx);
        return true;
    }
    return false;
}

bool SimWorld::FindPath(uint32_t actorId, CPos target, BlockedByActor check, CPos* source, std::vector<CPos>* path)
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (a.id != actorId || a.mobileType < 0)
            continue;
        if (!a.ctx)
            InitCtx(a);
        *source = a.cell;
        *path = FindPathToTargetCell(*a.ctx, a.cell, target, check, true);
        return true;
    }
    return false;
}

void SimWorld::Tick()
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (!a.move)
            continue;
        const bool done = a.move->Tick();
        a.pos = a.move->position();
        a.facing = a.move->facing().angle;
        SetCell(a, a.move->toCell());
        if (done)
        {
            delete a.move;
            a.move = NULL;
        }
    }
}

void SimWorld::WriteTrace(FILE* f, int tick) const
{
    fprintf(f, "T %d -\n", tick);
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        fprintf(f, "A %lu %s %s %ld %ld %ld %d %s\n", (unsigned long)a.id, a.type.c_str(), a.owner.c_str(),
                (long)a.pos.x, (long)a.pos.y, (long)a.pos.z, a.facing, a.move ? "Move" : "");
    }
}

} // namespace openra_port
