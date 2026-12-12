// game/render_effects.cpp -- package B: the combat effects, drawn from the simulation's read-only views.
//
// Cosmetic only: nothing here feeds the simulation (SimWorld::ProjectileViews / ImpactEvents / the actors'
// WithDamageOverlay state are read, never written; no sim random number is drawn). The pool is fixed
// (kPool effects, kProjectiles tracked projectiles): a full pool drops new effects, nothing is allocated
// per frame or per tick. Art: PackBuilder D2kEffectArt (fxw.<weapon>, fxa.<type>, fxf), see its header.
//
// References (OpenRA, the behaviour ported):
//   Projectiles/Bullet.cs   Image / Sequences (looped), Shadow, TrailImage (a SpriteEffect every TrailInterval ticks
//                           after TrailDelay at the position of ticks - TrailDelay), ContrailLength
//   Projectiles/Missile.cs  Image facing = Yaw(move.X, move.Y - move.Z), trail at pos - 3 * move / 2, contrail
//   Projectiles/GravityBomb.cs  Image looped
//   Warheads/CreateEffectWarhead.cs  one of Explosions (World.LocalRandom) at the impact, ExplosionPalette
//   Traits/Render/FloatingSpriteEmitter.cs + Effects/FloatingSprite.cs  smoke / debris particles
//   Traits/Render/WithDamageOverlay.cs  fire on damaged buildings (the sim runs its state machine)
//   mods/d2k/rules/defaults.yaml ^VehicleHusk: WithIdleOverlay@Burns (decoration1 || decoration3)
// Shortcuts (written reasons): the effects' ZOffset is only used to split "shadow" from the rest (all effects
// are drawn after the actors, as the death animations are); Additive art leaves dark pixels transparent and is
// drawn opaque, Alpha art is stippled, Subtractive art darkens through a LUT; impact explosions are shown for
// every impact the sim's CreateEffectWarhead.IsValidImpact accepts (ImpactActors / terrain check: the events' effectMask,
// "impf.<weapon>"; packs without it: every impact); a Missile's trail also spawns in its Freefall state; the contrail is a fading dotted line; a
// projectile is drawn from the sim state of the last tick without interpolation (OpenRA does the same).
#include "game.h"

#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "../engine/log.h"
#include "../engine/wmath.h"

namespace openra_port {

namespace {

const int kFxH = LiveScene::kViewH;
enum { kPool = 384, kProjectiles = 64, kMaxEmitters = 6, kMaxHist = 24, kMaxOverlays = 8 };

enum { BLEND_NORMAL = 0, BLEND_ADD = 1, BLEND_ALPHA = 2, BLEND_SUB = 3 };

// SEQ of the pack: one animation, facings x length sprites.
struct FxSeq
{
    int blend, alpha, z, tickMs, facings, length;
    std::vector<uint16_t> sprites;
};

struct FxExplosion
{
    int flags; // 1 ForceDisplayAtGroundLevel, 2 player palette, 4 ImpactActors
    std::vector<FxSeq> seqs;
};

struct FxWeapon
{
    std::string name;
    bool hasProj, shadow, playerPal, hasTrail, trailPlayer, trailWhenOff, contrailPlayer;
    int trailInterval, trailDelay, contrail, contrailDelay;
    uint8_t cr, cg, cb;
    mutable uint8_t contrailColour;  // palette slot of the contrail colour for palette generation contrailGen
    mutable uint32_t contrailGen;
    FxSeq proj, trail;
    std::vector<FxExplosion> explosions;
    FxWeapon() : hasProj(false), shadow(false), playerPal(false), hasTrail(false), trailPlayer(false), trailWhenOff(false),
                 contrailPlayer(false), trailInterval(2), trailDelay(1), contrail(0), contrailDelay(1), cr(255), cg(255), cb(255),
                 contrailColour(0), contrailGen(0xffffffffu) {}
};

struct FxEmitter
{
    int flags, heavy, faction, decor, duration;
    int ox, oy, oz;
    int lifeLo, lifeHi, freqLo, freqHi;
    std::vector<int> speed, gravity;
    int turnRate, randomRate;
    std::vector<FxSeq> seqs;
};

struct FxDamageOverlay
{
    int faction, ox, oy, oz, present;
    FxSeq seq[3];
};

struct FxBurn
{
    int decor, ox, oy, oz;
    FxSeq seq;
};

struct FxTrail
{
    int flags, startDelay, movingInterval, stationaryInterval;
    std::vector<std::string> terrains;
    std::vector<FxSeq> seqs;
};

struct FxType
{
    std::string type;
    std::vector<FxEmitter> emitters;
    std::vector<FxDamageOverlay> overlays;
    std::vector<FxBurn> burns;
    std::vector<FxTrail> trails;
};

// Bounds-checked big-endian reader (no exceptions: a short entry sets `bad`).
struct Rd
{
    const uint8_t* p;
    size_t n, i;
    bool bad;
    Rd(const uint8_t* data, size_t size) : p(data), n(size), i(0), bad(false) {}
    int U8() { if (i + 1 > n) { bad = true; return 0; } return p[i++]; }
    int U16() { if (i + 2 > n) { bad = true; return 0; } const int v = (p[i] << 8) | p[i + 1]; i += 2; return v; }
    int S16() { const int v = U16(); return v >= 32768 ? v - 65536 : v; }
    int S32() { const int hi = U16(), lo = U16(); return int((uint32_t(hi) << 16) | uint32_t(lo)); }
    void Str(std::string* s)
    {
        const int len = U8();
        if (i + size_t(len) > n) { bad = true; return; }
        s->assign(reinterpret_cast<const char*>(p + i), size_t(len));
        i += size_t(len);
    }
};

bool ReadSeq(Rd& r, FxSeq* s, int spriteCount)
{
    s->blend = r.U8();
    s->alpha = r.U8();
    s->z = r.S16();
    s->tickMs = r.U16();
    s->facings = r.U8();
    s->length = r.U8();
    if (r.bad || s->tickMs <= 0 || s->facings <= 0 || s->length <= 0 || s->blend > BLEND_SUB)
        return false;
    const size_t count = size_t(s->facings) * size_t(s->length);
    if (r.i + 2 * count > r.n)
        return false;
    s->sprites.resize(count);
    for (size_t k = 0; k < count; ++k)
    {
        const int sp = r.U16();
        if (sp >= spriteCount)
            return false;
        s->sprites[k] = uint16_t(sp);
    }
    return true;
}

// LocalRandom stand-in (xorshift32): effects pick explosions, particle speeds ... with it, never the sim's.
struct FxRand
{
    uint32_t s;
    FxRand() : s(0x2545F491u) {}
    int Next(int lo, int hi) // [lo, hi)
    {
        if (hi <= lo)
            return lo;
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return lo + int(s % uint32_t(hi - lo));
    }
};

} // namespace

struct FxArt
{
    std::vector<FxWeapon> weapons;
    std::vector<int> weaponOfSim;          // sim weapon index -> weapons index, -1
    std::vector<FxType> types;
    std::vector<std::pair<std::string, int> > factions; // player name -> group mask
    bool any;
    FxArt() : any(false) {}
};

namespace {

struct FxEffect
{
    const FxSeq* seq;
    const FxEmitter* em; // particles: the emitter (speed / gravity / turn)
    WPos pos;
    WVec step;           // particle: movement per tick
    int start, bank, life, facing, retarget;
    bool alive, loop, under; // under: drawn before the actors (ZOffset < 0: the sand trail)
};

struct ProjState
{
    uint32_t id;
    int trail, histCount, histHead, seen;
    WPos hist[kMaxHist];
};

struct EmState
{
    int duration, ticks;
    bool enabled;
};

struct ActorFx
{
    int type;        // FxArt::types index, -1 none, -2 unresolved
    int group;       // faction group mask (VFX conditions) at first sight
    int lastHp;
    EmState em[kMaxEmitters];
    WPos cached;     // LeavesTrails: cachedPosition
    int trailTicks, trailInterval;
    bool moving, trailInit;
};

} // namespace

struct FxPool
{
    FxEffect fx[kPool];
    ProjState proj[kProjectiles];
    std::vector<ActorFx> actors;
    int next;
    FxRand rnd;
    uint32_t darkGen;
    uint8_t dark[8][256];      // subtractive levels 1..7 (index 0 unused)
    uint8_t shadowColour;
    uint32_t pop, drops;       // statistics
    FxPool() : next(0), darkGen(0xffffffffu), shadowColour(0), pop(0), drops(0)
    {
        memset(fx, 0, sizeof(fx));
        memset(proj, 0, sizeof(proj));
        memset(dark, 0, sizeof(dark));
    }
};

bool FxHolder::Active() const
{
    return art != NULL && art->any;
}

FxHolder::~FxHolder()
{
    delete art;
    delete pool;
}

namespace {

int Lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

std::string LowerName(const char* s)
{
    std::string r(s);
    for (size_t i = 0; i < r.size(); ++i)
        r[i] = char(Lower(r[i]));
    return r;
}

// Util.QuantizeFacing for a WAngle (0..1023) over n facings.
int QuantFacing(int angle, int n)
{
    return ((angle & 1023) * n + 512) / 1024 % n;
}

} // namespace

// A skirmish: the faction group of each slot player ("<faction>VFX" conditions), instead of the reference lobby's in "fxf".
void Game::FxSetFactions(const std::vector<std::pair<std::string, int> >& groups)
{
    if (!fx_.art)
        return;
    fx_.art->factions = groups;
}

bool Game::FxLoad(const PackFile& pack)
{
    if (FxParse(pack))
        return true;
    delete fx_.art;
    delete fx_.pool;
    fx_.art = NULL;
    fx_.pool = NULL;
    return false;
}

bool Game::FxParse(const PackFile& pack)
{
    delete fx_.art;
    delete fx_.pool;
    fx_.art = new FxArt();
    fx_.pool = new FxPool();
    FxArt& art = *fx_.art;
    const int spriteCount = mission_->Sprites().frameCount;
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        const uint32_t type = pack.EntryType(int(e));
        if (type != PACK_TYPE_FXW1 && type != PACK_TYPE_FXA1 && type != PACK_TYPE_FXF1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.empty() || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        Rd r(&b[0], b.size());
        const char* name = pack.EntryName(int(e));
        if (type == PACK_TYPE_FXF1)
        {
            const int n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                std::string pn;
                r.Str(&pn);
                const int mask = r.U8();
                art.factions.push_back(std::make_pair(pn, mask));
            }
        }
        else if (type == PACK_TYPE_FXW1)
        {
            FxWeapon w;
            w.name = name + 4; // after "fxw."
            w.hasProj = r.U8() != 0;
            if (w.hasProj)
            {
                if (!ReadSeq(r, &w.proj, spriteCount))
                    return false;
                const int flags = r.U8();
                w.shadow = (flags & 1) != 0;
                w.playerPal = (flags & 2) != 0;
                w.hasTrail = r.U8() != 0;
                if (w.hasTrail)
                {
                    w.trailInterval = r.S16();
                    w.trailDelay = r.S16();
                    w.trailPlayer = r.U8() != 0;
                    w.trailWhenOff = r.U8() != 0;
                    const int n = r.U8();
                    if (n != 1 || !ReadSeq(r, &w.trail, spriteCount))
                        return false;
                }
                w.contrail = r.U8();
                if (w.contrail > 0)
                {
                    w.contrailDelay = r.U8();
                    w.cr = uint8_t(r.U8());
                    w.cg = uint8_t(r.U8());
                    w.cb = uint8_t(r.U8());
                    w.contrailPlayer = r.U8() != 0;
                    if (w.contrail > kMaxHist)
                        w.contrail = kMaxHist;
                }
            }
            const int n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                FxExplosion x;
                x.flags = r.U8();
                const int count = r.U8();
                for (int k = 0; k < count; ++k)
                {
                    FxSeq s;
                    if (!ReadSeq(r, &s, spriteCount))
                        return false;
                    x.seqs.push_back(s);
                }
                w.explosions.push_back(x);
            }
            if (r.bad || r.i != r.n)
                return false;
            art.weapons.push_back(w);
        }
        else
        {
            FxType t;
            t.type = name + 4; // after "fxa."
            int n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                FxEmitter m;
                m.flags = r.U8();
                m.heavy = r.U8();
                m.faction = r.U8();
                m.decor = r.U8();
                m.duration = r.S32();
                m.ox = r.S16();
                m.oy = r.S16();
                m.oz = r.S16();
                m.lifeLo = r.U8();
                m.lifeHi = r.U8();
                m.freqLo = r.U8();
                m.freqHi = r.U8();
                int c = r.U8();
                for (int k = 0; k < c; ++k)
                    m.speed.push_back(r.S16());
                c = r.U8();
                for (int k = 0; k < c; ++k)
                    m.gravity.push_back(r.S16());
                m.turnRate = r.U8();
                m.randomRate = r.U8();
                c = r.U8();
                for (int k = 0; k < c; ++k)
                {
                    FxSeq s;
                    if (!ReadSeq(r, &s, spriteCount))
                        return false;
                    m.seqs.push_back(s);
                }
                if (m.seqs.empty())
                    return false;
                t.emitters.push_back(m);
            }
            n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                FxDamageOverlay o;
                o.faction = r.U8();
                o.ox = r.S16();
                o.oy = r.S16();
                o.oz = r.S16();
                o.present = r.U8();
                for (int k = 0; k < 3; ++k)
                    if ((o.present & (1 << k)) != 0 && !ReadSeq(r, &o.seq[k], spriteCount))
                        return false;
                t.overlays.push_back(o);
            }
            n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                FxBurn bn;
                bn.decor = r.U8();
                bn.ox = r.S16();
                bn.oy = r.S16();
                bn.oz = r.S16();
                if (!ReadSeq(r, &bn.seq, spriteCount))
                    return false;
                t.burns.push_back(bn);
            }
            n = r.U8();
            for (int i = 0; i < n && !r.bad; ++i)
            {
                FxTrail tr;
                tr.flags = r.U8();
                tr.startDelay = r.S16();
                tr.movingInterval = r.S16();
                tr.stationaryInterval = r.S16();
                int c = r.U8();
                for (int k = 0; k < c; ++k)
                {
                    std::string tt;
                    r.Str(&tt);
                    tr.terrains.push_back(tt);
                }
                c = r.U8();
                for (int k = 0; k < c; ++k)
                {
                    FxSeq sq;
                    if (!ReadSeq(r, &sq, spriteCount))
                        return false;
                    tr.seqs.push_back(sq);
                }
                if (tr.seqs.empty())
                    return false;
                t.trails.push_back(tr);
            }
            if (r.bad || r.i != r.n)
                return false;
            art.types.push_back(t);
        }
        if (r.bad)
            return false;
    }
    // The sim's weapon table -> the art (names compared in lower case).
    art.weaponOfSim.assign(size_t(world_->WeaponCount()), -1);
    for (int w = 0; w < world_->WeaponCount(); ++w)
    {
        const std::string n = LowerName(world_->WeaponName(w));
        for (size_t k = 0; k < art.weapons.size(); ++k)
            if (art.weapons[k].name == n)
                art.weaponOfSim[size_t(w)] = int(k);
    }
    art.any = !art.weapons.empty();
    fx_.pool->actors.clear();
    LogLine("effects: %u weapons, %u actor types with emitters / overlays", (unsigned)art.weapons.size(), (unsigned)art.types.size());
    return true;
}

namespace {

// Screen position of a world position (the map view's origin at the camera).
inline int ScreenX(const SimWorld* w, const Camera& c, int x) { return (x - w->BoundsX() * 1024) * 32 / 1024 - c.x; }
inline int ScreenY(const SimWorld* w, const Camera& c, int y, int z) { return (y - z - w->BoundsY() * 1024) * 32 / 1024 - c.y; }

// One sprite of a sequence, clipped to the map view. mode: SEQ blend, or 4 = shadow (stippled black).
void DrawSprite(FrameBuffer& fb, const FxPool& pool, const SpriteFrame& f, int x, int y, int mode, int alpha,
                const uint8_t* lut, int viewW)
{
    const int x0 = x < 0 ? -x : 0, x1 = x + f.w > viewW ? viewW - x : f.w;
    const int y0 = y < 0 ? -y : 0, y1 = y + f.h > kFxH ? kFxH - y : f.h;
    if (x0 >= x1 || y0 >= y1)
        return;
    for (int yy = y0; yy < y1; ++yy)
    {
        uint8_t* row = fb.pixels + size_t(y + yy) * fb.width + x;
        const uint8_t* src = f.pixels + size_t(yy) * f.w;
        for (int xx = x0; xx < x1; ++xx)
        {
            const int p = src[xx];
            if (p == 0)
                continue;
            switch (mode)
            {
            case BLEND_NORMAL:
                row[xx] = lut ? lut[p] : uint8_t(p);
                break;
            case BLEND_ADD:
            case BLEND_ALPHA:
            {
                // stipple by alpha (Alpha and Additive-with-alpha art): all above 192, a checkerboard above 96, one pixel in four below
                const int g = (x + xx + y + yy) & 1, q = ((x + xx) & 1) & ((y + yy) & 1);
                if (alpha > 192 || (alpha > 96 ? g == 0 : q == 1))
                    row[xx] = lut ? lut[p] : uint8_t(p);
                break;
            }
            case BLEND_SUB:
                if (p < 8)
                    row[xx] = pool.dark[p][row[xx]];
                break;
            default: // shadow
                if (((x + xx + y + yy) & 1) == 0)
                    row[xx] = pool.shadowColour;
                break;
            }
        }
    }
}

} // namespace

// Draws frame `frame` of `s` (facing index `facing`) anchored at screen (ax, ay).
// (Implemented as a Game member only for access to the sprite set.)
static void FxBlit(FrameBuffer& fb, const FxPool& pool, const SpriteSet& set, const FxSeq& s, int frame, int facing,
                   int ax, int ay, int mode, const uint8_t* lut, int viewW)
{
    const SpriteFrame& f = set.frames[s.sprites[size_t(facing) * size_t(s.length) + size_t(frame)]];
    DrawSprite(fb, pool, f, ax + f.ox, ay + f.oy, mode >= 0 ? mode : s.blend, s.alpha, lut, viewW);
}

namespace {

int OwnerBank(const SimWorld* w, int owner)
{
    if (owner < 0 || owner >= w->PlayerCount())
        return -1;
    return PlayerBankOf(w->PlayerName(owner));
}

int GroupOf(const FxArt& art, const char* player)
{
    for (size_t i = 0; i < art.factions.size(); ++i)
        if (art.factions[i].first == player)
            return art.factions[i].second;
    return 0;
}

int RandRange(FxRand& r, int lo, int hi) // Util.RandomInRange: [lo, hi)
{
    return hi <= lo ? lo : r.Next(lo, hi);
}

FxEffect* NewEffect(FxPool& pool)
{
    for (int k = 0; k < kPool; ++k)
    {
        FxEffect& e = pool.fx[(pool.next + k) % kPool];
        if (!e.alive)
        {
            pool.next = (pool.next + k + 1) % kPool;
            memset(&e, 0, sizeof(e));
            e.alive = true;
            ++pool.pop;
            return &e;
        }
    }
    ++pool.drops;
    return NULL;
}

} // namespace

// After each sim tick: projectile trails, impact explosions, emitters, the particles' movement.
void Game::FxTick()
{
    if (!fx_.art || !fx_.pool || !world_ || !mission_)
        return;
    FxArt& art = *fx_.art;
    FxPool& pool = *fx_.pool;
    const int boundsX = world_->BoundsX() * 1024, boundsY = world_->BoundsY() * 1024;
    const int viewWorldW = kMapViewW * 1024 / 32, viewWorldH = kFxH * 1024 / 32;
    const int camX = camera_.x * 1024 / 32 + boundsX, camY = camera_.y * 1024 / 32 + boundsY;
    const int margin = 3 * 1024;
    // on screen (with a margin): effects off screen are not spawned
#define FX_ON_SCREEN(px, py) ((px) > camX - margin && (px) < camX + viewWorldW + margin && (py) > camY - margin && (py) < camY + viewWorldH + margin)

    // ---- projectiles: trails and contrails ----
    SimWorld::ProjectileView views[kProjectiles];
    const int count = world_->ProjectileViews(views, kProjectiles);
    for (int i = 0; i < kProjectiles; ++i)
        pool.proj[i].seen = 0;
    for (int v = 0; v < count; ++v)
    {
        const SimWorld::ProjectileView& pv = views[v];
        const int wi = pv.weapon >= 0 && size_t(pv.weapon) < art.weaponOfSim.size() ? art.weaponOfSim[size_t(pv.weapon)] : -1;
        if (wi < 0 || !art.weapons[size_t(wi)].hasProj)
            continue;
        const FxWeapon& w = art.weapons[size_t(wi)];
        ProjState* st = NULL;
        ProjState* freeSlot = NULL;
        for (int i = 0; i < kProjectiles; ++i)
        {
            if (pool.proj[i].id == pv.id && pool.proj[i].seen != -1)
            {
                st = &pool.proj[i];
                break;
            }
            if (!freeSlot && pool.proj[i].id == 0)
                freeSlot = &pool.proj[i];
        }
        if (!st)
        {
            if (!freeSlot)
                continue;
            st = freeSlot;
            memset(st, 0, sizeof(*st));
            st->id = pv.id;
            st->trail = pv.kind == 2 ? 0 : w.trailDelay; // Bullet: smokeTicks = TrailDelay; Missile: ticksToNextSmoke = 0
        }
        st->seen = 1;
        if (w.hasTrail && pv.kind != 5 && --st->trail < 0)
        {
            // Bullet: the position of ticks - TrailDelay (the last tick's for the d2k delay of 1); Missile: pos - 3 * move / 2
            WPos at = pv.lastPos;
            if (pv.kind == 2)
            {
                at.x = pv.pos.x - 3 * (pv.pos.x - pv.lastPos.x) / 2;
                at.y = pv.pos.y - 3 * (pv.pos.y - pv.lastPos.y) / 2;
                at.z = pv.pos.z - 3 * (pv.pos.z - pv.lastPos.z) / 2;
            }
            if (FX_ON_SCREEN(at.x, at.y))
                if (FxEffect* e = NewEffect(pool))
                {
                    e->seq = &w.trail;
                    e->pos = at;
                    e->start = int(simTick_);
                    e->bank = w.trailPlayer ? OwnerBank(world_, pv.owner) : -1;
                    e->facing = 0;
                    if (w.trail.facings > 1)
                    {
                        WVec d = WVec::Make(pv.pos.x - pv.lastPos.x, pv.pos.y - pv.lastPos.y - (pv.pos.z - pv.lastPos.z), 0);
                        e->facing = QuantFacing(d.Yaw().angle, w.trail.facings);
                    }
                }
            st->trail = w.trailInterval;
        }
        if (w.contrail > 0)
        {
            st->hist[st->histHead] = pv.pos;
            st->histHead = (st->histHead + 1) % kMaxHist;
            if (st->histCount < w.contrail)
                ++st->histCount;
        }
    }
    for (int i = 0; i < kProjectiles; ++i) // forget the projectiles no longer in flight
        if (pool.proj[i].id != 0 && pool.proj[i].seen == 0)
            pool.proj[i].id = 0;

    // ---- impacts: CreateEffectWarhead.DoImpact's explosion (one of Explosions, LocalRandom) ----
    const std::vector<SimWorld::ImpactFx>& impacts = world_->ImpactEvents();
    for (size_t i = 0; i < impacts.size(); ++i)
    {
        const SimWorld::ImpactFx& im = impacts[i];
        const int wi = im.weapon >= 0 && size_t(im.weapon) < art.weaponOfSim.size() ? art.weaponOfSim[size_t(im.weapon)] : -1;
        if (wi < 0 || !FX_ON_SCREEN(im.pos.x, im.pos.y))
            continue;
        const FxWeapon& w = art.weapons[size_t(wi)];
        for (size_t k = 0; k < w.explosions.size(); ++k)
        {
            // CreateEffectWarhead.IsValidImpact (gaps-sim): invalid actor / terrain at the impact: no explosion (pack "impf.")
            const int fk = world_->ImpactFilterOf(im.weapon, false, int(k));
            if (fk >= 0 && ((im.effectMask >> fk) & 1) == 0)
                continue;
            const FxExplosion& x = w.explosions[k];
            FxEffect* e = NewEffect(pool);
            if (!e)
                break;
            e->seq = &x.seqs[size_t(pool.rnd.Next(0, int(x.seqs.size())))];
            e->pos = im.pos;
            if (x.flags & 1)
                e->pos.z = 0;
            e->start = int(simTick_);
            e->bank = (x.flags & 2) ? OwnerBank(world_, im.owner) : -1;
            e->facing = 0;
        }
    }

    // ---- actors: FloatingSpriteEmitter ----
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    if (pool.actors.size() < actors.size())
    {
        const size_t old = pool.actors.size();
        pool.actors.resize(actors.size());
        for (size_t i = old; i < actors.size(); ++i)
        {
            pool.actors[i].type = -2;
            pool.actors[i].group = 0;
            pool.actors[i].lastHp = actors[i].hp;
            memset(pool.actors[i].em, 0, sizeof(pool.actors[i].em));
            pool.actors[i].trailTicks = pool.actors[i].trailInterval = 0;
            pool.actors[i].moving = pool.actors[i].trailInit = false;
        }
    }
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        ActorFx& st = pool.actors[i];
        if (st.type == -2)
        {
            st.type = -1;
            for (size_t k = 0; k < art.types.size(); ++k)
                if (art.types[k].type == a.type)
                    st.type = int(k);
            st.group = GroupOf(art, a.owner.c_str());
            st.lastHp = a.hp;
        }
        if (st.type < 0)
            continue;
        const FxType& t = art.types[size_t(st.type)];
        const bool damaged = a.hp < st.lastHp; // INotifyDamage.Damaged
        st.lastHp = a.hp;
        if (!a.inWorld)
            continue;
        const int damage = world_->FxDamageState(a);
        for (size_t k = 0; k < t.emitters.size() && k < size_t(kMaxEmitters); ++k)
        {
            const FxEmitter& m = t.emitters[k];
            EmState& es = st.em[k];
            bool on = true;
            if ((m.flags & 1) && (m.heavy & damage) == 0)
                on = false;
            if (m.faction != 0 && (m.faction & st.group) == 0)
                on = false;
            if (m.decor != 0 && (a.randomCondition < 0 || (m.decor & (1 << a.randomCondition)) == 0))
                on = false;
            if ((m.flags & 8) && a.buildIncomplete)
                on = false;
            if (on && !es.enabled)
                es.duration = m.duration; // TraitEnabled
            es.enabled = on;
            if ((m.flags & 2) && damaged)
                es.duration = m.duration; // ResetOnDamaged
            if (!on)
                continue;
            if (m.duration > 0 && --es.duration < 0)
                continue;
            if (--es.ticks < 0)
            {
                es.ticks = RandRange(pool.rnd, m.freqLo, m.freqHi);
                const FxSeq& seq = m.seqs[size_t(pool.rnd.Next(0, int(m.seqs.size())))];
                const int px = a.pos.x + m.ox, py = a.pos.y + m.oy, pz = a.pos.z + m.oz;
                const int facing = pool.rnd.Next(0, 256);
                if (!FX_ON_SCREEN(px, py))
                    continue;
                if (FxEffect* e = NewEffect(pool))
                {
                    e->seq = &seq;
                    e->em = &m;
                    e->pos = WPos::Make(px, py, pz);
                    e->start = int(simTick_);
                    e->bank = -1;
                    e->loop = true;
                    e->life = RandRange(pool.rnd, m.lifeLo, m.lifeHi);
                    e->facing = (m.flags & 4) ? facing : 0;
                    e->retarget = 0;
                }
            }
        }
        // LeavesTrails (the sandworm's sand trail): LeavesTrails.Tick
        if (!t.trails.empty())
        {
            const FxTrail& tr = t.trails[0];
            if (!st.trailInit)
            {
                st.trailInit = true;
                st.cached = a.pos;
                st.trailInterval = tr.startDelay;
            }
            if (((tr.flags & 16) && a.wormAttacking) || !a.inWorld)
            {
                if (a.inWorld)
                    st.cached = a.pos; // TraitEnabled / AddedToWorld
            }
            else
            {
                const bool wasStationary = !st.moving;
                st.moving = a.pos.x != st.cached.x || a.pos.y != st.cached.y || a.pos.z != st.cached.z;
                if (!((st.moving && !(tr.flags & 2)) || (!st.moving && !(tr.flags & 4))))
                {
                    if (st.moving == wasStationary && tr.startDelay > -1)
                    {
                        st.trailInterval = tr.startDelay;
                        st.trailTicks = 0;
                    }
                    if (++st.trailTicks >= st.trailInterval)
                    {
                        const WPos from = (tr.flags & 8) ? st.cached : a.pos;
                        const CPos cell = CPos::Make(from.x / 1024, from.y / 1024, 0);
                        const char* terrain = world_->TerrainTypeAt(cell);
                        bool ok = terrain != NULL && from.x >= 0 && from.y >= 0;
                        if (ok && !tr.terrains.empty())
                        {
                            ok = false;
                            for (size_t k = 0; k < tr.terrains.size(); ++k)
                                ok = ok || tr.terrains[k] == terrain;
                        }
                        if (terrain != NULL && ok)
                        {
                            const WPos at = (tr.flags & 1) ? from : WPos::Make(cell.X() * 1024 + 512, cell.Y() * 1024 + 512, 0);
                            if (FX_ON_SCREEN(at.x, at.y))
                                if (FxEffect* e = NewEffect(pool))
                                {
                                    e->seq = &tr.seqs[size_t(pool.rnd.Next(0, int(tr.seqs.size())))];
                                    e->pos = at;
                                    e->start = int(simTick_);
                                    e->bank = -1;
                                    e->under = true;
                                }
                        }
                        if (terrain != NULL)
                        {
                            st.cached = a.pos;
                            st.trailTicks = 0;
                            st.trailInterval = st.moving ? tr.movingInterval : tr.stationaryInterval;
                        }
                    }
                }
            }
        }
    }
#undef FX_ON_SCREEN

    // ---- particles: FloatingSprite.Tick ----
    for (int i = 0; i < kPool; ++i)
    {
        FxEffect& e = pool.fx[i];
        if (!e.alive)
            continue;
        if (e.em)
        {
            if (--e.life < 0)
            {
                e.alive = false;
                continue;
            }
            if (--e.retarget < 0)
            {
                const FxEmitter& m = *e.em;
                const int forward = m.speed.empty() ? 0 : m.speed.size() == 1 ? m.speed[0] : RandRange(pool.rnd, m.speed[0], m.speed[1]);
                const int height = m.gravity.empty() ? 0 : m.gravity.size() == 1 ? m.gravity[0] : RandRange(pool.rnd, m.gravity[0], m.gravity[1]);
                if (m.turnRate > 0)
                    e.facing = (e.facing + pool.rnd.Next(-m.turnRate, m.turnRate) + 256) & 255;
                const WAngle yaw = WAngle::FromFacing(e.facing);
                e.step = WVec::Make(forward * yaw.Cos() / 1024, forward * yaw.Sin() / 1024, height);
                e.retarget = m.randomRate;
            }
            e.pos.x += e.step.x;
            e.pos.y += e.step.y;
            e.pos.z += e.step.z;
        }
        else
        {
            // a one-shot animation (explosion, trail) ends with its last frame
            const FxSeq& s = *e.seq;
            if ((int(simTick_) - e.start) * 40 / s.tickMs >= s.length)
                e.alive = false;
        }
    }
    if (simTick_ % 500 == 0)
        LogLine("effects: pool %u spawned, %u dropped, %u projectiles in flight", (unsigned)pool.pop, (unsigned)pool.drops, (unsigned)count);
}

// over == false: the projectiles' shadows (under the actors); true: projectiles, contrails, WithDamageOverlay fire,
// husk fire, explosions, trails and particles (over the actors).
void Game::FxDraw(FrameBuffer& fb, bool over)
{
    if (!fx_.art || !fx_.pool || !world_ || !mission_ || (!fx_.art->any && fx_.art->types.empty()))
        return;
    FxArt& art = *fx_.art;
    FxPool& pool = *fx_.pool;
    const SpriteSet& set = mission_->Sprites();
    if (pool.darkGen != fb.paletteGen)
    {
        pool.darkGen = fb.paletteGen;
        pool.shadowColour = Ui::NearestColour(fb, 0, 0, 0);
        // level k darkens by about 32k of 255 (Subtractive: the background minus the sprite), at least 15 % is left
        for (int l = 1; l < 8; ++l)
        {
            const int shade = 100 - l * 16 < 15 ? 15 : 100 - l * 16;
            for (int i = 0; i < 256; ++i)
                pool.dark[l][i] = Ui::NearestColour(fb, int((fb.palette[i] >> 16) & 255) * shade / 100,
                                                    int((fb.palette[i] >> 8) & 255) * shade / 100,
                                                    int(fb.palette[i] & 255) * shade / 100);
        }
    }
    const bool fog = localIndex_ >= 0;
    SimWorld::ProjectileView views[kProjectiles];
    const int count = world_->ProjectileViews(views, kProjectiles);

    if (!over)
    {
        for (int v = 0; v < count; ++v)
        {
            const SimWorld::ProjectileView& pv = views[v];
            const int wi = pv.weapon >= 0 && size_t(pv.weapon) < art.weaponOfSim.size() ? art.weaponOfSim[size_t(pv.weapon)] : -1;
            if (wi < 0 || !art.weapons[size_t(wi)].hasProj || !art.weapons[size_t(wi)].shadow)
                continue;
            const FxWeapon& w = art.weapons[size_t(wi)];
            if (fog && !world_->IsVisible(localIndex_, CPos::Make(pv.pos.x / 1024, pv.pos.y / 1024, 0)))
                continue;
            if (pv.kind == 1 && pv.ticks > pv.length) // FlightLengthReached: not drawn
                continue;
            int facing = 0;
            if (w.proj.facings > 1)
            {
                const WVec d = pv.kind == 2 ? WVec::Make(pv.pos.x - pv.lastPos.x, pv.pos.y - pv.lastPos.y - (pv.pos.z - pv.lastPos.z), 0)
                                            : WPos::Diff(pv.target, pv.source);
                facing = QuantFacing(d.Yaw().angle, w.proj.facings);
            }
            const int frame = int(simTick_) * 40 / w.proj.tickMs % w.proj.length;
            FxBlit(fb, pool, set, w.proj, frame, facing, ScreenX(world_, camera_, pv.pos.x), ScreenY(world_, camera_, pv.pos.y, 0), 4, NULL, kMapViewW);
        }
        FxDrawEffects(fb, true);
        return;
    }

    // ---- WithDamageOverlay / husk fire (over the actors) ----
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t i = 0; i < actors.size() && i < pool.actors.size(); ++i)
    {
        const ActorFx& st = pool.actors[i];
        if (st.type < 0 || !actors[i].inWorld)
            continue;
        const SimWorld::Actor& a = actors[i];
        const FxType& t = art.types[size_t(st.type)];
        const int sx = ScreenX(world_, camera_, a.pos.x), sy = ScreenY(world_, camera_, a.pos.y, a.pos.z);
        if (sx < -160 || sx > kMapViewW + 160 || sy < -160 || sy > kFxH + 160)
            continue;
        if (fog && !Seen(a))
            continue;
        // A building with package A art gets its WithDamageOverlay fire from DrawBuildingBody (with the per-art offsets
        // and the make-time rule); drawing it here too would double it. Package B draws it for everything else.
        if (!t.overlays.empty() && !a.overlays.empty() && BuildingArtOf(i) < 0)
        {
            // the sim's enabled overlays (faction conditions at creation) are this type's overlays of the actor's faction
            const FxDamageOverlay* mine[kMaxOverlays];
            size_t mineCount = 0;
            for (size_t k = 0; k < t.overlays.size() && mineCount < size_t(kMaxOverlays); ++k)
                if (t.overlays[k].faction == 0 || (t.overlays[k].faction & st.group) != 0)
                    mine[mineCount++] = &t.overlays[k];
            if (mineCount == a.overlays.size())
                for (size_t k = 0; k < mineCount; ++k)
                {
                    const SimWorld::Actor::OverlayState& o = a.overlays[k];
                    if (!o.playing || o.seq < 0 || o.seq > 2 || !(mine[k]->present & (1 << o.seq)))
                        continue;
                    const FxSeq& s = mine[k]->seq[o.seq];
                    const int frame = o.frame < s.length ? o.frame : s.length - 1;
                    FxBlit(fb, pool, set, s, frame < 0 ? 0 : frame, 0, ScreenX(world_, camera_, a.pos.x + mine[k]->ox),
                           ScreenY(world_, camera_, a.pos.y + mine[k]->oy, a.pos.z + mine[k]->oz), -1, NULL, kMapViewW);
                }
        }
        for (size_t k = 0; k < t.burns.size(); ++k) // WithIdleOverlay@Burns: decoration1 || decoration3
        {
            const FxBurn& b = t.burns[k];
            if (a.randomCondition < 0 || (b.decor & (1 << a.randomCondition)) == 0)
                continue;
            const int frame = int(simTick_) * 40 / b.seq.tickMs % b.seq.length;
            FxBlit(fb, pool, set, b.seq, frame, 0, ScreenX(world_, camera_, a.pos.x + b.ox),
                   ScreenY(world_, camera_, a.pos.y + b.oy, a.pos.z + b.oz), -1, NULL, kMapViewW);
        }
    }

    // ---- projectiles in flight and their contrails ----
    for (int v = 0; v < count; ++v)
    {
        const SimWorld::ProjectileView& pv = views[v];
        const int wi = pv.weapon >= 0 && size_t(pv.weapon) < art.weaponOfSim.size() ? art.weaponOfSim[size_t(pv.weapon)] : -1;
        if (wi < 0 || !art.weapons[size_t(wi)].hasProj)
            continue;
        const FxWeapon& w = art.weapons[size_t(wi)];
        if (fog && !world_->IsVisible(localIndex_, CPos::Make(pv.pos.x / 1024, pv.pos.y / 1024, 0)))
            continue; // FogObscures: the projectile and its contrail are not rendered
        if (w.contrail > 0)
            for (int i = 0; i < kProjectiles; ++i)
                if (pool.proj[i].id == pv.id)
                {
                    // Contrail: a line behind the projectile fading with age (a dotted one: 8-bit screen)
                    const ProjState& ps = pool.proj[i];
                    if (w.contrailGen != fb.paletteGen)
                    {
                        w.contrailGen = fb.paletteGen;
                        w.contrailColour = Ui::NearestColour(fb, w.cr, w.cg, w.cb);
                    }
                    const uint8_t colour = w.contrailColour;
                    int prevX = ScreenX(world_, camera_, pv.pos.x), prevY = ScreenY(world_, camera_, pv.pos.y, pv.pos.z);
                    for (int h = 0; h < ps.histCount; ++h)
                    {
                        const WPos& p = ps.hist[(ps.histHead - 1 - h + 2 * kMaxHist) % kMaxHist];
                        const int x = ScreenX(world_, camera_, p.x), y = ScreenY(world_, camera_, p.y, p.z);
                        const int keep = 4 - h * 4 / w.contrail; // 4/4 at the head down to 1/4
                        const int steps = abs(x - prevX) > abs(y - prevY) ? abs(x - prevX) : abs(y - prevY);
                        for (int s = 0; s <= steps; ++s)
                        {
                            const int px = steps ? prevX + (x - prevX) * s / steps : x, py = steps ? prevY + (y - prevY) * s / steps : y;
                            if (px >= 0 && px < kMapViewW && py >= 0 && py < kFxH && ((px + py + s) & 3) < keep)
                                fb.pixels[size_t(py) * fb.width + px] = colour;
                        }
                        prevX = x;
                        prevY = y;
                    }
                    break;
                }
        if (pv.kind == 1 && pv.ticks > pv.length) // Bullet.FlightLengthReached: not drawn
            continue;
        int facing = 0;
        if (w.proj.facings > 1)
        {
            const WVec d = pv.kind == 2 ? WVec::Make(pv.pos.x - pv.lastPos.x, pv.pos.y - pv.lastPos.y - (pv.pos.z - pv.lastPos.z), 0)
                                        : WPos::Diff(pv.target, pv.source);
            facing = QuantFacing(d.Yaw().angle, w.proj.facings);
        }
        const int frame = int(simTick_) * 40 / w.proj.tickMs % w.proj.length;
        uint8_t lut[256];
        const uint8_t* lp = NULL;
        if (w.playerPal)
        {
            BuildPlayerLutRange(OwnerBank(world_, pv.owner), 240, 16, 128, lut);
            lp = lut;
        }
        FxBlit(fb, pool, set, w.proj, frame, facing, ScreenX(world_, camera_, pv.pos.x), ScreenY(world_, camera_, pv.pos.y, pv.pos.z), -1, lp, kMapViewW);
    }

    FxDrawEffects(fb, false);
}

// The pool's one-shot and looping effects (explosions, trails, particles); under: the ones drawn before the actors.
void Game::FxDrawEffects(FrameBuffer& fb, bool under)
{
    FxPool& pool = *fx_.pool;
    const SpriteSet& set = mission_->Sprites();
    const bool fog = localIndex_ >= 0;
    for (int i = 0; i < kPool; ++i)
    {
        const FxEffect& e = pool.fx[i];
        if (!e.alive || e.under != under)
            continue;
        const FxSeq& s = *e.seq;
        const int sx = ScreenX(world_, camera_, e.pos.x), sy = ScreenY(world_, camera_, e.pos.y, e.pos.z);
        if (sx < -128 || sx > kMapViewW + 128 || sy < -128 || sy > kFxH + 128)
            continue;
        if (fog && !world_->IsVisible(localIndex_, CPos::Make(e.pos.x / 1024, e.pos.y / 1024, 0)))
            continue; // SpriteEffect / FloatingSprite.Render: FogObscures
        int frame = (int(simTick_) - e.start) * 40 / s.tickMs;
        if (e.loop)
            frame %= s.length;
        else if (frame >= s.length)
            continue;
        uint8_t lut[256];
        const uint8_t* lp = NULL;
        if (e.bank >= 0)
        {
            BuildPlayerLutRange(e.bank, 240, 16, 128, lut);
            lp = lut;
        }
        FxBlit(fb, pool, set, s, frame, e.facing < s.facings ? e.facing : 0, sx, sy, -1, lp, kMapViewW);
    }
}

} // namespace openra_port
