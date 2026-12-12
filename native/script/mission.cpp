// script/mission.cpp -- see mission.h. Each binding cites its C# member.
#include "mission.h"

#include <string.h>
#include <algorithm>

#include "../engine/log.h"
#include "../engine/ecoact.h"
#include "../engine/movestep.h"
#include "../engine/pack.h"
#include "../engine/simworld.h"

extern "C" {
#include "../third_party/lua51/lauxlib.h"
#include "../third_party/lua51/lua.h"
#include "../third_party/lua51/lualib.h"
}

#define PACK_TYPE_SCR5 0x53435235u // 'SCR5' (mission script, PackBuilder D2kScript)

namespace openra_port {

namespace {

enum
{
    T_IDLE, T_ADDED, T_REMOVED, T_PLAYER_WON, T_PLAYER_LOST, T_OBJ_ADDED, T_OBJ_COMPLETED, T_OBJ_FAILED,
    T_DAMAGED, T_KILLED, T_PRODUCTION, T_OTHER_PRODUCTION, T_BUILDING_PLACED, T_CAPTURE
};

const char* const kActorMeta = "ora.Actor";
const char* const kPlayerMeta = "ora.Player";
const char* const kCPosMeta = "ora.CPos";
const char* const kCVecMeta = "ora.CVec";
const char* const kWPosMeta = "ora.WPos";
const char* const kWDistMeta = "ora.WDist";
const char* const kWVecMeta = "ora.WVec";

struct In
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
    int32_t S32()
    {
        if (!Need(4))
            return 0;
        const int32_t v = int32_t(PackFile::ReadU32(p));
        p += 4;
        return v;
    }
    std::string Bytes(size_t n)
    {
        if (!Need(n))
            return std::string();
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
    std::string Str() { return Bytes(size_t(U8())); }
    std::string Text() { return Bytes(size_t(uint32_t(S32()))); }
};

MissionScript* Self(lua_State* L) { return static_cast<MissionScript*>(lua_touserdata(L, lua_upvalueindex(1))); }
int Up2(lua_State* L) { return int(lua_tointeger(L, lua_upvalueindex(2))); }

int ActorArg(lua_State* L, int idx) { return *static_cast<int*>(luaL_checkudata(L, idx, kActorMeta)); }
int PlayerArg(lua_State* L, int idx) { return *static_cast<int*>(luaL_checkudata(L, idx, kPlayerMeta)); }
CPos CPosArg(lua_State* L, int idx)
{
    const int32_t* v = static_cast<int32_t*>(luaL_checkudata(L, idx, kCPosMeta));
    return CPos::Make(v[0], v[1], 0);
}

// Eluant's LuaNumber -> int (ScriptTypes.TryGetClrValue: (int)double, truncation toward zero).
int IntArg(lua_State* L, int idx) { return int(luaL_checknumber(L, idx)); }

WPos WPosArg(lua_State* L, int idx)
{
    const int32_t* v = static_cast<int32_t*>(luaL_checkudata(L, idx, kWPosMeta));
    return WPos::Make(v[0], v[1], v[2]);
}

int WDistArg(lua_State* L, int idx) { return *static_cast<int32_t*>(luaL_checkudata(L, idx, kWDistMeta)); }

void PushWDist(lua_State* L, int length)
{
    int32_t* p = static_cast<int32_t*>(lua_newuserdata(L, sizeof(int32_t)));
    *p = length;
    luaL_getmetatable(L, kWDistMeta);
    lua_setmetatable(L, -2);
}


// A Lua table converted to a CLR array (ScriptTypes.TryGetClrValue): the values in lua_next order.
void TableValues(lua_State* L, int idx, std::vector<int>* refs)
{
    luaL_checktype(L, idx, LUA_TTABLE);
    lua_pushnil(L);
    while (lua_next(L, idx) != 0)
    {
        lua_pop(L, 1);
        lua_pushvalue(L, -1);
        lua_gettable(L, idx);
        refs->push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    }
}

void Unref(lua_State* L, const std::vector<int>& refs)
{
    for (size_t i = 0; i < refs.size(); ++i)
        luaL_unref(L, LUA_REGISTRYINDEX, refs[i]);
}

// A Lua table of actors (ScriptTypes: Actor[]) in lua_next order.
void ActorList(lua_State* L, int idx, std::vector<int>* out)
{
    std::vector<int> refs;
    TableValues(L, idx, &refs);
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        out->push_back(*static_cast<int*>(luaL_checkudata(L, -1, kActorMeta)));
        lua_pop(L, 1);
    }
    Unref(L, refs);
}

// A bound method (Eluant: a new function per member access). The closures are cached per (function,
// actor / player) in the registry, so a script calling e.g. Harkonnen.HasNoRequiredUnits() every
// tick allocates nothing.
void Closure(lua_State* L, MissionScript* m, lua_CFunction f, int arg)
{
    lua_pushlightuserdata(L, reinterpret_cast<void*>(f));
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushlightuserdata(L, reinterpret_cast<void*>(f));
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    lua_rawgeti(L, -1, arg + 1);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        lua_pushlightuserdata(L, m);
        lua_pushinteger(L, arg);
        lua_pushcclosure(L, f, 2);
        lua_pushvalue(L, -1);
        lua_rawseti(L, -3, arg + 1);
    }
    lua_remove(L, -2);
}

void Field(lua_State* L, MissionScript* m, const char* name, lua_CFunction f)
{
    lua_pushlightuserdata(L, m);
    lua_pushcclosure(L, f, 1);
    lua_setfield(L, -2, name);
}

// Actor.IsDead: Disposed || Health.IsDead.
bool IsDead(const SimActor& a) { return a.isDead || (a.disposing && !a.inWorld); }
// Actor.Disposed: ScriptActorInterface.OnActorDestroyed has unbound everything but the General group.
bool Destroyed(const SimActor& a) { return !a.inWorld && (a.isDead || a.disposing); }

// ------------------------------------------------------------------ Actor (ScriptActorInterface)

// GeneralProperties.HasProperty: any member of the actor's bound property groups.
// shortcut: the General group's members the bindings implement, plus CombatProperties' Hunt /
// AttackMove; extend with the groups as they are ported.
int ActorHasProperty(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = Up2(L);
    const char* name = luaL_checkstring(L, 1);
    static const char* const kGeneral[] = { "Type", "Owner", "IsDead", "IsInWorld", "Location", "CenterPosition",
                                             "HasProperty", "IsIdle", "Stop", "CallFunc", "Wait", NULL };
    bool has = false;
    for (int i = 0; kGeneral[i]; ++i)
        if (strcmp(name, kGeneral[i]) == 0)
            has = true;
    if (idx < -1)
    {
        // a player actor: the General group; of the other groups the campaign scripts ask for (Sell, Health, ...) none
        lua_pushboolean(L, has);
        return 1;
    }
    const SimActor& a = m->world_.Actors()[size_t(idx)];
    const int f = Destroyed(a) ? 0 : m->Flags(idx);
    if ((strcmp(name, "Hunt") == 0 || strcmp(name, "AttackMove") == 0 || strcmp(name, "Patrol") == 0) && (f & MissionScript::F_COMBAT))
        has = true;
    if ((strcmp(name, "Attack") == 0 || strcmp(name, "CanTarget") == 0) && (f & MissionScript::F_COMBAT))
        has = true;
    if (strcmp(name, "Sell") == 0 && f != 0 && a.eco >= 0 && m->world_.EcoOf(a).sellable) // SellableProperties
        has = true;
    if ((strcmp(name, "Move") == 0 || strcmp(name, "IsMobile") == 0) && (f & MissionScript::F_MOBILE))
        has = true;
    if ((strcmp(name, "Health") == 0 || strcmp(name, "MaxHealth") == 0 || strcmp(name, "Kill") == 0) && (f & MissionScript::F_HEALTH))
        has = true;
    if (strcmp(name, "StartBuildingRepairs") == 0 && (f & MissionScript::F_REPAIRABLE))
        has = true;
    if (strcmp(name, "Deploy") == 0 && f != 0 && a.eco >= 0 && m->world_.EcoOf(a).hasTransform)
        has = true;
    if (strcmp(name, "Guard") == 0 && f != 0 && m->world_.HasGuard(a))
        has = true;
    if (strcmp(name, "Demolish") == 0 && f != 0 && m->world_.HasDemolition(a)) // DemolitionProperties
        has = true;
    if (strcmp(name, "Produce") == 0 && (f & MissionScript::F_PRODUCTION))
        has = true;
    lua_pushboolean(L, has);
    return 1;
}

// CombatProperties.Hunt: Self.QueueActivity(new Hunt(Self))
int ActorHunt(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    m->world_.QueueActivity(a, true, m->world_.Own(a, new HuntActivity()));
    return 0;
}

// GeneralProperties.Stop: Self.CancelActivity()
int ActorStop(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    if (a.current)
        a.current->Cancel(m->world_, a);
    a.current = Activity::SkipDoneActivities(a.current); // Actor.CurrentActivity
    return 0;
}

// GeneralProperties.CallFunc: QueueActivity(new CallLuaFunc(func))
int ActorCallFunc(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    m->world_.QueueActivity(a, true, m->world_.Own(a, new CallFuncActivity(ref, true)));
    return 0;
}

// GeneralProperties.Wait: QueueActivity(new Wait(ticks))
int ActorWait(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    m->world_.QueueActivity(a, true, m->world_.Own(a, new WaitActivity(IntArg(L, 1), true)));
    return 0;
}

// MobileProperties.Move(cell, closeEnough = 0): new Move(self, cell, WDist.FromCells(closeEnough),
// evaluateNearestMovableCell: true)
int ActorMove(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    const CPos cell = CPosArg(L, 1);
    const int closeEnough = lua_gettop(L) >= 2 && !lua_isnil(L, 2) ? IntArg(L, 2) : 0;
    m->world_.QueueActivity(a, true, m->world_.Own(a, new MoveActivity2(cell, closeEnough, true)));
    return 0;
}

// CombatProperties.AttackMove(cell, closeEnough = 0)
// CombatProperties.Attack(targetActor, allowMove = true, forceAttack = false): AttackBase.AttackTarget(queued: true)
// GeneralProperties.Destroy: QueueActivity(new RemoveSelf()) (no death notification)
int ActorDestroy(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    m->world_.QueueActivity(a, true, m->world_.Own(a, new RemoveSelfActivity()));
    return 0;
}

// ConditionProperties.GrantCondition(condition, duration = 0): only an ExternalCondition no simulated trait reads
// (SCR5); the token is never revoked by anything the sim sees.
int ActorGrantCondition(lua_State* L)
{
    MissionScript* m = Self(L);
    const SimActor& a = m->world_.Actors()[size_t(Up2(L))];
    const std::string key = a.type + ":" + luaL_checkstring(L, 1);
    const int duration = lua_gettop(L) >= 2 && !lua_isnil(L, 2) ? IntArg(L, 2) : 0;
    const int token = m->world_.GrantRevealCondition(Up2(L), luaL_checkstring(L, 1), duration);
    if (token >= 0)
    {
        lua_pushinteger(L, token); // the RevealsShroud-gating ExternalCondition (vision_provider)
        return 1;
    }
    if (std::find(m->inertConditions_.begin(), m->inertConditions_.end(), key) == m->inertConditions_.end())
        return luaL_error(L, "GrantCondition('%s') on %s: a simulated condition (not ported)", luaL_checkstring(L, 1), a.type.c_str());
    lua_pushinteger(L, ++m->conditionTokens_);
    return 1;
}

int ActorAttack(lua_State* L)
{
    MissionScript* m = Self(L);
    SimWorld& w = m->world_;
    SimActor& a = w.ActorAt(Up2(L));
    const int target = ActorArg(L, 1);
    const bool allowMove = lua_gettop(L) >= 2 && !lua_isnil(L, 2) ? lua_toboolean(L, 2) != 0 : true;
    const bool force = lua_gettop(L) >= 3 && !lua_isnil(L, 3) ? lua_toboolean(L, 3) != 0 : false;
    w.AttackTarget(a, w.ActorTarget(target), true, allowMove, force);
    return 0;
}

// UnitStance by name, case-insensitive (Enum.TryParse(ignoreCase)); -1: unknown
const char* const kStanceNames[4] = { "HoldFire", "ReturnFire", "Defend", "AttackAnything" };

int StanceIndex(const char* v)
{
    for (int i = 0; i < 4; ++i)
    {
        const char* n = kStanceNames[i];
        size_t k = 0;
        for (; v[k] && n[k]; ++k)
            if ((v[k] | 0x20) != (n[k] | 0x20))
                break;
        if (!v[k] && !n[k])
            return i;
    }
    return -1;
}

// GeneralProperties.Owner setter: if (Self.Owner != value) Self.ChangeOwner(value) (a frame end task)
int ActorNewIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = ActorArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "Owner") == 0 && idx < -1)
    {
        const int owner = PlayerArg(L, 3);
        if (m->world_.PlayerActorOwner(-2 - idx) != owner)
            m->world_.ChangePlayerActorOwner(-2 - idx, owner);
        return 0;
    }
    if (strcmp(k, "Owner") == 0)
    {
        const int owner = PlayerArg(L, 3);
        if (m->world_.Actors()[size_t(idx)].ownerIndex != owner)
            m->world_.ChangeOwner(idx, owner);
        return 0;
    }
    if (strcmp(k, "Stance") == 0 && idx >= 0)
    {
        // GeneralProperties.Stance setter: AutoTarget.SetStance(self, value) (UnitStance, parsed case-insensitively);
        // nothing for an actor without AutoTarget (SimWorld::SetStance: INotifyStanceChanged and the activities').
        const char* v = luaL_checkstring(L, 3);
        const int stance = StanceIndex(v);
        if (stance < 0)
            return luaL_error(L, "Unknown stance type '%s'", v);
        SimActor& a = m->world_.ActorAt(idx);
        if (!m->world_.HasAutoTarget(a) || a.stance == stance)
            return 0;
        m->world_.SetStance(a, stance);
        return 0;
    }
    return luaL_error(L, "Actor does not define a writable property '%s'", k);
}

int ActorAttackMove(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    const CPos cell = CPosArg(L, 1);
    const int closeEnough = lua_gettop(L) >= 2 && !lua_isnil(L, 2) ? IntArg(L, 2) : 0;
    m->world_.QueueActivity(a, true, m->world_.Own(a, new AttackMoveActivity(m->world_, a, cell, closeEnough)));
    return 0;
}

// CombatProperties.Patrol(waypoints, loop = true, wait = 0): per waypoint QueueActivity(AttackMoveActivity(() =>
// move.MoveTo(wpt, 2))) and QueueActivity(Wait(wait)); loop: QueueActivity(CallFunc(() => Patrol(...))).
class PatrolLoopActivity : public Activity
{
public:
    PatrolLoopActivity(const std::vector<CPos>& cells, int wait) : cells_(cells), wait_(wait) {}
    const char* Name() const { return "CallFunc"; }
    static void QueuePatrol(SimWorld& w, SimActor& a, const std::vector<CPos>& cells, bool loop, int wait)
    {
        for (size_t i = 0; i < cells.size(); ++i)
        {
            w.QueueActivity(a, true, w.Own(a, new AttackMoveActivity(w, a, cells[i], 2, false)));
            w.QueueActivity(a, true, w.Own(a, new WaitActivity(wait, true)));
        }
        if (loop)
            w.QueueActivity(a, true, w.Own(a, new PatrolLoopActivity(cells, wait)));
    }

protected:
    bool Tick(SimWorld& w, SimActor& self)
    {
        QueuePatrol(w, self, cells_, true, wait_); // CallFunc.Tick: the action, then done
        return true;
    }

private:
    std::vector<CPos> cells_;
    int wait_;
};

int ActorPatrol(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<CPos> cells;
    const int n = int(lua_objlen(L, 1));
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, 1, i);
        cells.push_back(CPosArg(L, lua_gettop(L)));
        lua_pop(L, 1);
    }
    const bool loop = lua_gettop(L) >= 2 && !lua_isnil(L, 2) ? lua_toboolean(L, 2) != 0 : true;
    const int wait = lua_gettop(L) >= 3 && !lua_isnil(L, 3) ? IntArg(L, 3) : 0;
    PatrolLoopActivity::QueuePatrol(m->world_, a, cells, loop, wait);
    return 0;
}

// HealthProperties.Kill(damageTypes = nil): Health.InflictDamage(self, self, MaxHP, ignoreModifiers)
int ActorKill(lua_State* L)
{
    MissionScript* m = Self(L);
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1))
        return luaL_error(L, "Kill with damage types is not supported");
    m->world_.ScriptKill(Up2(L));
    return 0;
}

// RepairableBuildingProperties.StartBuildingRepairs(repairer = Owner)
int ActorStartBuildingRepairs(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = Up2(L);
    const int repairer = lua_gettop(L) >= 1 && !lua_isnil(L, 1) ? PlayerArg(L, 1) : m->world_.Actors()[size_t(idx)].ownerIndex;
    m->world_.StartBuildingRepairs(idx, repairer);
    return 0;
}

// ProductionProperties.Produce(actorType, factionVariant = nil, productionType = nil):
// QueueActivity(new WaitFor(() => a Production trait produced it)).
int ActorProduce(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    const char* type = luaL_checkstring(L, 1);
    if (lua_gettop(L) >= 2 && !(lua_isnil(L, 2) && (lua_gettop(L) < 3 || lua_isnil(L, 3))))
        return luaL_error(L, "Produce with a faction variant or production type is not supported");
    const int tmpl = m->world_.TemplateIndex(type);
    if (tmpl < 0) // shortcut: only the exported types (PackBuilder templates)
    {
        LogLine("simworld: Lua Produce of %s (a type the pack does not export)", type);
        SimAbort();
    }
    m->world_.QueueActivity(a, true, m->world_.Own(a, new ScriptProduceActivity(tmpl)));
    return 0;
}

// GuardProperties.Guard(targetActor): if the target has Guardable, Guard.GuardTarget(self, Target.FromActor(t)):
// QueueActivity(queued: false, new AttackMoveActivity(self, () => move.MoveFollow(self, target, WDist.Zero, range)))
int ActorGuard(lua_State* L)
{
    MissionScript* m = Self(L);
    SimActor& a = m->world_.ActorAt(Up2(L));
    const int target = ActorArg(L, 1);
    const int range = m->world_.GuardableRange(m->world_.Actors()[size_t(target)]);
    const SimTarget t = m->world_.ActorTarget(target);
    if (range < 0 || !m->world_.TargetValid(t)) // no Guardable; GuardTarget: target.Type != Actor
        return 0;
    m->world_.QueueActivity(a, false, m->world_.Own(a, new AttackMoveActivity(m->world_, a, t, range)));
    return 0;
}

// DemolitionProperties.Demolish(target): Self.QueueActivity(GetDemolishActivity(Target.FromActor(target))) (queued)
int ActorDemolish(lua_State* L)
{
    MissionScript* m = Self(L);
    m->world_.IssueDemolish(Up2(L), ActorArg(L, 1), true);
    return 0;
}

// TransformProperties.Deploy: Transforms.DeployTransform(queued: true)
int ActorDeploy(lua_State* L)
{
    MissionScript* m = Self(L);
    m->world_.DeployTransform(Up2(L));
    return 0;
}

int ActorSell(lua_State* L);

// NukeProperties.ActivateNukePower(target): NukePower.Activate(Self, CenterOfCell(target)); INotifySupportPower.Activated
// (the palace's activation overlay) draws only.
int ActorActivateNukePower(lua_State* L)
{
    MissionScript* m = Self(L);
    m->world_.NukeActivate(Up2(L), CenterOfCell(CPosArg(L, 1)));
    return 0;
}

// AirstrikeProperties.TargetAirstrike(target, facing = nil): INotifySupportPower.Activated (the factory's
// activation overlay) draws only; SendAirstrike returns the aircraft.
int ActorTargetAirstrike(lua_State* L)
{
    MissionScript* m = Self(L);
    const WPos target = WPosArg(L, 1);
    const int facing = lua_isnoneornil(L, 2) ? -1 : int(luaL_checkinteger(L, 2));
    std::vector<int> aircraft;
    m->world_.SendAirstrike(Up2(L), target, facing, &aircraft);
    lua_createtable(L, int(aircraft.size()), 0);
    for (size_t i = 0; i < aircraft.size(); ++i)
    {
        m->PushActor(L, aircraft[i]);
        lua_rawseti(L, -2, int(i + 1));
    }
    return 1;
}

int ActorIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = ActorArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (idx < -1)
    {
        // a player actor (the Death Hand's SourceActor, passed as a trigger's attacker / killer; Player.GetActors lists
        // it): Owner, Type, IsDead, IsInWorld and HasProperty are what the campaign scripts read
        if (strcmp(k, "Owner") == 0)
            m->PushPlayer(L, m->world_.PlayerActorOwner(-2 - idx));
        else if (strcmp(k, "Type") == 0)
            lua_pushstring(L, "player");
        else if (strcmp(k, "IsDead") == 0)
            lua_pushboolean(L, 0);
        else if (strcmp(k, "IsInWorld") == 0)
            lua_pushboolean(L, 1); // World.CreateActor("Player", ...) adds it to the world
        else if (strcmp(k, "HasProperty") == 0)
            Closure(L, m, ActorHasProperty, idx);
        else
            return luaL_error(L, "a player actor's '%s' is not ported", k);
        return 1;
    }
    const SimActor& a = m->world_.Actors()[size_t(idx)];
    if (strcmp(k, "Type") == 0)
        lua_pushstring(L, a.type.c_str()); // GeneralProperties.Type
    else if (strcmp(k, "Owner") == 0)
        m->PushPlayer(L, a.ownerIndex); // GeneralProperties.Owner
    else if (strcmp(k, "IsDead") == 0)
        lua_pushboolean(L, IsDead(a));
    else if (strcmp(k, "IsInWorld") == 0)
        lua_pushboolean(L, a.inWorld);
    else if (strcmp(k, "Location") == 0)
        m->PushCPos(L, a.cell); // Actor.Location (Mobile: ToCell; buildings: TopLeft)
    else if (strcmp(k, "HasProperty") == 0)
        Closure(L, m, ActorHasProperty, idx);
    else if (strcmp(k, "CenterPosition") == 0)
        m->PushWPos(L, a.pos); // GeneralProperties.CenterPosition
    else if (strcmp(k, "IsIdle") == 0)
        lua_pushboolean(L, a.current == NULL); // Actor.IsIdle
    else if (strcmp(k, "Stop") == 0)
        Closure(L, m, ActorStop, idx);
    else if (strcmp(k, "Destroy") == 0 && !Destroyed(a))
        Closure(L, m, ActorDestroy, idx);
    else if (strcmp(k, "GrantCondition") == 0 && !Destroyed(a))
        Closure(L, m, ActorGrantCondition, idx);
    else if (strcmp(k, "CallFunc") == 0)
        Closure(L, m, ActorCallFunc, idx);
    else if (strcmp(k, "Wait") == 0)
        Closure(L, m, ActorWait, idx);
    else if (strcmp(k, "Hunt") == 0 && (m->Flags(idx) & MissionScript::F_COMBAT) && !Destroyed(a))
        Closure(L, m, ActorHunt, idx);
    else if (strcmp(k, "Patrol") == 0 && (m->Flags(idx) & MissionScript::F_COMBAT) && !Destroyed(a))
        Closure(L, m, ActorPatrol, idx);
    else if (strcmp(k, "AttackMove") == 0 && (m->Flags(idx) & MissionScript::F_COMBAT) && !Destroyed(a))
        Closure(L, m, ActorAttackMove, idx);
    else if (strcmp(k, "ActivateNukePower") == 0 && m->world_.HasNuke(a) && !Destroyed(a))
        Closure(L, m, ActorActivateNukePower, idx);
    else if (strcmp(k, "TargetAirstrike") == 0 && m->world_.HasAirstrike(a) && !Destroyed(a))
        Closure(L, m, ActorTargetAirstrike, idx);
    else if (strcmp(k, "Attack") == 0 && (m->Flags(idx) & MissionScript::F_COMBAT) && !Destroyed(a))
        Closure(L, m, ActorAttack, idx);
    else if (strcmp(k, "Move") == 0 && (m->Flags(idx) & MissionScript::F_MOBILE) && !Destroyed(a))
        Closure(L, m, ActorMove, idx);
    else if (strcmp(k, "IsMobile") == 0 && (m->Flags(idx) & MissionScript::F_MOBILE) && !Destroyed(a))
        lua_pushboolean(L, !SimWorld::MobilePaused(a)); // MobileProperties.IsMobile: !IsTraitDisabled && !IsTraitPaused (Mobile has no disabling condition)
    else if (strcmp(k, "Stance") == 0 && !Destroyed(a))
    {
        // GeneralProperties.Stance getter: autotarget?.Stance.ToString(): nil without AutoTarget
        if (m->world_.HasAutoTarget(a) && a.stance >= 0 && a.stance < 4)
            lua_pushstring(L, kStanceNames[a.stance]);
        else
            lua_pushnil(L);
    }
    else if (strcmp(k, "Health") == 0 && (m->Flags(idx) & MissionScript::F_HEALTH) && !Destroyed(a))
        lua_pushinteger(L, a.hp);
    else if (strcmp(k, "MaxHealth") == 0 && (m->Flags(idx) & MissionScript::F_HEALTH) && !Destroyed(a))
        lua_pushinteger(L, m->world_.MaxHp(a));
    else if (strcmp(k, "Kill") == 0 && (m->Flags(idx) & MissionScript::F_HEALTH) && !Destroyed(a))
        Closure(L, m, ActorKill, idx);
    else if (strcmp(k, "StartBuildingRepairs") == 0 && (m->Flags(idx) & MissionScript::F_REPAIRABLE) && !Destroyed(a))
        Closure(L, m, ActorStartBuildingRepairs, idx);
    else if (strcmp(k, "Deploy") == 0 && a.eco >= 0 && m->world_.EcoOf(a).hasTransform && !Destroyed(a))
        Closure(L, m, ActorDeploy, idx);
    else if (strcmp(k, "Demolish") == 0 && m->world_.HasDemolition(a) && !Destroyed(a))
        Closure(L, m, ActorDemolish, idx);
    else if (strcmp(k, "Guard") == 0 && m->world_.HasGuard(a) && !Destroyed(a))
        Closure(L, m, ActorGuard, idx);
    else if (strcmp(k, "Produce") == 0 && (m->Flags(idx) & MissionScript::F_PRODUCTION) && !Destroyed(a))
        Closure(L, m, ActorProduce, idx);
    else if (strcmp(k, "Sell") == 0 && !Destroyed(a))
        Closure(L, m, ActorSell, idx);
    else
        return luaL_error(L, "Actor '%s%s' does not define a property '%s'", a.type.c_str(), IsDead(a) ? " (dead)" : "", k);
    return 1;
}

int RefEq(lua_State* L)
{
    lua_pushboolean(L, *static_cast<int*>(lua_touserdata(L, 1)) == *static_cast<int*>(lua_touserdata(L, 2)));
    return 1;
}

// ------------------------------------------------------------------ Player (ScriptPlayerInterface)

int PlayerAddObjective(lua_State* L) // MissionObjectiveProperties.AddObjective(description, type = "Primary", required = true)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    ScriptObjective o;
    o.description = luaL_checkstring(L, 1);
    o.type = luaL_optstring(L, 2, "Primary");
    o.required = lua_gettop(L) >= 3 ? lua_toboolean(L, 3) != 0 : true;
    o.state = ScriptObjective::INCOMPLETE;
    MissionScript::PlayerState& ps = m->players_[size_t(p)];
    const int id = int(ps.objectives.size());
    ps.objectives.push_back(o);
    ps.hasObjectives = true; // MissionObjectives.ObjectiveAdded
    m->RunPlayerTriggers(p, T_OBJ_ADDED, true, id);
    lua_pushinteger(L, id);
    return 1;
}

int ObjectiveId(lua_State* L, MissionScript* m, int p)
{
    const int id = IntArg(L, 1);
    if (id < 0 || id >= int(m->players_[size_t(p)].objectives.size()))
        return luaL_error(L, "Objective ID is out of range.");
    return id;
}

int PlayerMarkCompleted(lua_State* L) // MissionObjectiveProperties.MarkCompletedObjective
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    m->MarkCompleted(p, ObjectiveId(L, m, p));
    return 0;
}

int PlayerMarkFailed(lua_State* L) // MissionObjectiveProperties.MarkFailedObjective
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    m->MarkFailed(p, ObjectiveId(L, m, p));
    return 0;
}

int PlayerObjectiveCompleted(lua_State* L) // MissionObjectiveProperties.IsObjectiveCompleted
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    lua_pushboolean(L, m->players_[size_t(p)].objectives[size_t(ObjectiveId(L, m, p))].state == ScriptObjective::COMPLETED);
    return 1;
}

int PlayerObjectiveFailed(lua_State* L) // MissionObjectiveProperties.IsObjectiveFailed
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    lua_pushboolean(L, m->players_[size_t(p)].objectives[size_t(ObjectiveId(L, m, p))].state == ScriptObjective::FAILED);
    return 1;
}

int PlayerObjectiveDescription(lua_State* L) // MissionObjectiveProperties.GetObjectiveDescription
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    lua_pushstring(L, m->players_[size_t(p)].objectives[size_t(ObjectiveId(L, m, p))].description.c_str());
    return 1;
}

int PlayerObjectiveType(lua_State* L) // MissionObjectiveProperties.GetObjectiveType
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    lua_pushstring(L, m->players_[size_t(p)].objectives[size_t(ObjectiveId(L, m, p))].type.c_str());
    return 1;
}

// MissionObjectiveProperties.HasNoRequiredUnits -> PlayerExtensions.HasNoRequiredUnits(shortGame false
// for the exported missions): no MustBeDestroyed actor of the player is in the world.
int PlayerHasNoRequiredUnits(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    const std::vector<SimActor>& actors = m->world_.Actors();
    bool none = true;
    for (size_t i = 0; i < actors.size() && none; ++i)
        if (actors[i].ownerIndex == p && actors[i].inWorld && (m->Flags(int(i)) & MissionScript::F_MUSTBEDESTROYED))
            none = false;
    lua_pushboolean(L, none);
    return 1;
}

// PlayerProperties.GetActorsByType: owned, alive, in the world, of that type (ActorID order).
// PlayerProperties.GetActors: World.Actors (ActorID order) owned, alive, in the world
int PlayerActors(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    const std::vector<SimActor>& actors = m->world_.Actors();
    lua_newtable(L);
    int n = 0;
    // the player actors come first (created in World.Players order before the map's actors)
    for (int q = 0; q < m->world_.PlayerCount(); ++q)
        if (m->world_.PlayerActorOwner(q) == p)
        {
            m->PushActor(L, -2 - q);
            lua_rawseti(L, -2, ++n);
        }
    for (size_t i = 0; i < actors.size(); ++i)
        if (actors[i].ownerIndex == p && !IsDead(actors[i]) && actors[i].inWorld)
        {
            m->PushActor(L, int(i));
            lua_rawseti(L, -2, ++n);
        }
    return 1;
}

// ActorGlobal.Cost(type): the type's Valued.Cost
int ActorCost(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* type = luaL_checkstring(L, 1);
    std::map<std::string, int>::const_iterator it = m->costs_.find(type);
    if (it == m->costs_.end())
        return luaL_error(L, "Unknown actor type or no Valued: '%s'", type);
    lua_pushinteger(L, it->second);
    return 1;
}

// PlayerProperties.GetActorsByTypes(types): World.Actors (ActorID order) owned, alive, in the world, of one of the types
int PlayerActorsByTypes(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    std::vector<std::string> types;
    luaL_checktype(L, 1, LUA_TTABLE);
    for (int i = 1;; ++i)
    {
        lua_rawgeti(L, 1, i);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            break;
        }
        types.push_back(luaL_checkstring(L, -1));
        lua_pop(L, 1);
    }
    const std::vector<SimActor>& actors = m->world_.Actors();
    lua_newtable(L);
    int n = 0;
    for (size_t i = 0; i < actors.size(); ++i)
        if (actors[i].ownerIndex == p && !IsDead(actors[i]) && actors[i].inWorld &&
            std::find(types.begin(), types.end(), actors[i].type) != types.end())
        {
            m->PushActor(L, int(i));
            lua_rawseti(L, -2, ++n);
        }
    return 1;
}

int PlayerActorsByType(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    const char* type = luaL_checkstring(L, 1);
    const std::vector<SimActor>& actors = m->world_.Actors();
    lua_newtable(L);
    int n = 0;
    for (size_t i = 0; i < actors.size(); ++i)
        if (actors[i].ownerIndex == p && !IsDead(actors[i]) && actors[i].inWorld && actors[i].type == type)
        {
            m->PushActor(L, int(i));
            lua_rawseti(L, -2, ++n);
        }
    return 1;
}

// PlayerProperties.IsAlliedWith -> Player.IsAlliedWith: RelationshipWith(p) == Ally
int PlayerIsAlliedWith(lua_State* L)
{
    MissionScript* m = Self(L);
    lua_pushboolean(L, m->world_.Relationship(Up2(L), PlayerArg(L, 1)) == 4);
    return 1;
}

// PlayerProperties.GetGroundAttackers: ActorsHavingTrait<AttackBase> (ActorID order) owned, alive, in
// the world, with Mobile.
int PlayerGroundAttackers(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    const std::vector<SimActor>& actors = m->world_.Actors();
    lua_newtable(L);
    int n = 0;
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimActor& a = actors[i];
        if (a.ownerIndex == p && !IsDead(a) && a.inWorld && a.mobileType >= 0 && m->world_.HasAttack(a))
        {
            m->PushActor(L, int(i));
            lua_rawseti(L, -2, ++n);
        }
    }
    return 1;
}

// ClassicProductionQueueProperties.Build(actorTypes, actionFunc = nil)
int PlayerBuild(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = Up2(L);
    SimWorld& w = m->world_;
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    std::vector<std::string> types;
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        types.push_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
    }
    Unref(L, refs);
    const bool hasFunc = lua_gettop(L) >= 2 && !lua_isnil(L, 2);
    if (hasFunc)
        luaL_checktype(L, 2, LUA_TFUNCTION);

    // typeToQueueMap: the first queue of each type's Buildable (one per exported item)
    std::vector<int> tmpls, queueOf;
    std::vector<std::string> queueTypes;
    for (size_t i = 0; i < types.size(); ++i)
    {
        const int tmpl = w.TemplateIndex(types[i].c_str());
        int queue = -1;
        for (int q = 0; q < w.QueueCount(p) && queue < 0 && tmpl >= 0; ++q)
            if (w.QueueItemInfo(p, q, tmpl) && !w.QueueIsBulk(p, q)) // only the ClassicProductionQueues
                queue = q;
        if (queue < 0 && tmpl < 0) // shortcut: only the exported queue items (PackBuilder templates)
        {
            LogLine("simworld: Lua Build of %s (a type the pack does not export)", types[i].c_str());
            SimAbort();
        }
        if (queue < 0)
        {
            // its first Buildable queue is not one of the player's ClassicProductionQueues (the starport's
            // BulkProductionQueue: harkonnen-06a's Ordos AI): ClassicProductionQueueProperties.Build returns false
            lua_pushboolean(L, 0);
            return 1;
        }
        tmpls.push_back(tmpl);
        queueOf.push_back(queue);
        bool seen = false;
        for (size_t k = 0; k < queueTypes.size(); ++k)
            seen |= queueTypes[k] == w.QueueType(p, queue);
        if (!seen)
            queueTypes.push_back(w.QueueType(p, queue));
    }
    for (size_t k = 0; k < queueTypes.size(); ++k)
    {
        for (size_t h = 0; h < m->buildHandlers_.size(); ++h)
            if (m->buildHandlers_[h].player == p)
                for (size_t t = 0; t < m->buildHandlers_[h].queues.size(); ++t)
                    if (m->buildHandlers_[h].queues[t] == queueTypes[k])
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }
        if (w.QueueItemCountAt(p, w.QueueIndex(p, queueTypes[k].c_str())) > 0)
        {
            lua_pushboolean(L, 0);
            return 1;
        }
    }
    if (hasFunc)
    {
        MissionScript::BuildHandler h;
        h.player = p;
        h.queues = queueTypes;
        lua_pushvalue(L, 2);
        h.func = luaL_ref(L, LUA_REGISTRYINDEX);
        h.squadSize = int(types.size());
        m->buildHandlers_.push_back(h);
    }
    for (size_t i = 0; i < types.size(); ++i)
        w.StartProductionIn(p, queueOf[i], tmpls[i], 1); // queue.ResolveOrder(StartProduction(type, 1))
    lua_pushboolean(L, 1);
    return 1;
}

// PlayerProperties.HasPrerequisites(type): TechTree.HasPrerequisites (owned prerequisites; "!" negates)
int PlayerHasPrerequisites(lua_State* L)
{
    MissionScript* m = Self(L);
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    std::vector<std::string> prereqs;
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        prereqs.push_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
    }
    Unref(L, refs);
    lua_pushboolean(L, m->world_.PlayerHasPrerequisites(Up2(L), prereqs));
    return 1;
}

// PlayerProperties.GrantCondition(condition, duration = 0): ExternalCondition on the player actor.
// Only the conditions of the exported bot modules are modelled (engine/bot.cpp: 03a / 03b grant
// "base-rebuilder" above easy); any other is a Lua error instead of a silent difference.
int PlayerGrantCondition(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* condition = luaL_checkstring(L, 1);
    if (lua_gettop(L) >= 2 && luaL_checkinteger(L, 2) != 0)
        return luaL_error(L, "GrantCondition('%s') with a duration is not modelled", condition);
    const int token = m->world_.GrantPlayerCondition(Up2(L), condition);
    if (token < 0)
        return luaL_error(L, "GrantCondition('%s') on a player is not modelled", condition);
    lua_pushinteger(L, token);
    return 1;
}

int PlayerNewIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = PlayerArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "Cash") == 0) // ResourceProperties.Cash: Math.Max(0, value)
    {
        const int v = IntArg(L, 3);
        m->world_.SetCash(p, v > 0 ? v : 0);
        return 0;
    }
    return luaL_error(L, "Player '%s' does not define a writable property '%s'", m->players_[size_t(p)].name.c_str(), k);
}

int PlayerIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = PlayerArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    SimWorld& w = m->world_;
    if (strcmp(k, "InternalName") == 0)
        lua_pushstring(L, m->players_[size_t(p)].name.c_str()); // PlayerProperties.InternalName
    else if (strcmp(k, "Resources") == 0)
        lua_pushinteger(L, w.PlayerResources(p)); // ResourceProperties.Resources
    else if (strcmp(k, "ResourceCapacity") == 0)
        lua_pushinteger(L, w.PlayerResourceCapacity(p)); // ResourceProperties.ResourceCapacity
    else if (strcmp(k, "Cash") == 0)
        lua_pushinteger(L, w.PlayerCash(p)); // ResourceProperties.Cash
    else if (strcmp(k, "PowerProvided") == 0)
        lua_pushinteger(L, w.PowerProvided(p)); // PowerProperties.PowerProvided
    else if (strcmp(k, "PowerDrained") == 0)
        lua_pushinteger(L, w.PowerDrained(p));
    else if (strcmp(k, "PowerState") == 0)
    {
        static const char* const kStates[] = { "Normal", "Low", "Critical" }; // PowerProperties.PowerState
        lua_pushstring(L, kStates[m->PowerStateOf(p)]);
    }
    else if (strcmp(k, "AddObjective") == 0)
        Closure(L, m, PlayerAddObjective, p);
    else if (strcmp(k, "MarkCompletedObjective") == 0)
        Closure(L, m, PlayerMarkCompleted, p);
    else if (strcmp(k, "MarkFailedObjective") == 0)
        Closure(L, m, PlayerMarkFailed, p);
    else if (strcmp(k, "IsObjectiveCompleted") == 0)
        Closure(L, m, PlayerObjectiveCompleted, p);
    else if (strcmp(k, "IsObjectiveFailed") == 0)
        Closure(L, m, PlayerObjectiveFailed, p);
    else if (strcmp(k, "GetObjectiveDescription") == 0)
        Closure(L, m, PlayerObjectiveDescription, p);
    else if (strcmp(k, "GetObjectiveType") == 0)
        Closure(L, m, PlayerObjectiveType, p);
    else if (strcmp(k, "HasNoRequiredUnits") == 0)
        Closure(L, m, PlayerHasNoRequiredUnits, p);
    else if (strcmp(k, "GetActorsByType") == 0)
        Closure(L, m, PlayerActorsByType, p);
    else if (strcmp(k, "GetActors") == 0)
        Closure(L, m, PlayerActors, p);
    else if (strcmp(k, "UnitsLost") == 0) // PlayerStatsProperties.UnitsLost
        lua_pushinteger(L, size_t(p) < m->unitsDead_.size() ? m->unitsDead_[size_t(p)] : 0);
    else if (strcmp(k, "GetActorsByTypes") == 0)
        Closure(L, m, PlayerActorsByTypes, p);
    else if (strcmp(k, "Color") == 0)
        lua_pushinteger(L, p); // PlayerProperties.Color: only passed to the UI (SetMissionText), never simulated
    else if (strcmp(k, "IsBot") == 0)
        lua_pushboolean(L, w.IsBot(p)); // Player.IsBot
    else if (strcmp(k, "IsAlliedWith") == 0)
        Closure(L, m, PlayerIsAlliedWith, p);
    else if (strcmp(k, "GetGroundAttackers") == 0)
        Closure(L, m, PlayerGroundAttackers, p);
    else if (strcmp(k, "Build") == 0)
        Closure(L, m, PlayerBuild, p);
    else if (strcmp(k, "HasPrerequisites") == 0)
        Closure(L, m, PlayerHasPrerequisites, p);
    else if (strcmp(k, "GrantCondition") == 0)
        Closure(L, m, PlayerGrantCondition, p);
    else
        return luaL_error(L, "Player '%s' does not define a property '%s'", m->players_[size_t(p)].name.c_str(), k);
    return 1;
}

// ------------------------------------------------------------------ CPos

int CPosIndex(lua_State* L)
{
    const CPos c = CPosArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "X") == 0)
        lua_pushinteger(L, c.X());
    else if (strcmp(k, "Y") == 0)
        lua_pushinteger(L, c.Y());
    else if (strcmp(k, "Layer") == 0)
        lua_pushinteger(L, c.Layer());
    else
        return luaL_error(L, "CPos does not define a property '%s'", k);
    return 1;
}

int CPosEq(lua_State* L)
{
    lua_pushboolean(L, CPosArg(L, 1).bits == CPosArg(L, 2).bits);
    return 1;
}

int CPosToString(lua_State* L)
{
    const CPos c = CPosArg(L, 1);
    lua_pushfstring(L, "%d,%d", int(c.X()), int(c.Y()));
    return 1;
}

int WPosIndex(lua_State* L)
{
    const WPos p = WPosArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "X") == 0)
        lua_pushinteger(L, p.x);
    else if (strcmp(k, "Y") == 0)
        lua_pushinteger(L, p.y);
    else if (strcmp(k, "Z") == 0)
        lua_pushinteger(L, p.z);
    else
        return luaL_error(L, "WPos does not define a property '%s'", k);
    return 1;
}

int WPosEq(lua_State* L)
{
    const WPos a = WPosArg(L, 1), b = WPosArg(L, 2);
    lua_pushboolean(L, a.x == b.x && a.y == b.y && a.z == b.z);
    return 1;
}

int WDistIndex(lua_State* L)
{
    const int d = WDistArg(L, 1);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "Length") == 0)
        lua_pushinteger(L, d);
    else
        return luaL_error(L, "WDist does not define a property '%s'", k);
    return 1;
}

int WDistEq(lua_State* L)
{
    lua_pushboolean(L, WDistArg(L, 1) == WDistArg(L, 2));
    return 1;
}

// CoordinateGlobals: CPos.New(x, y), WDist.FromCells(cells), WDist.New(length), WPos.New(x, y, z)
int CPosNew(lua_State* L)
{
    Self(L)->PushCPos(L, CPos::Make(IntArg(L, 1), IntArg(L, 2), 0));
    return 1;
}

// CVec.New(x, y); CPos + CVec (CPos.operator+), CVec + CVec
int CVecNew(lua_State* L)
{
    int32_t* p = static_cast<int32_t*>(lua_newuserdata(L, 2 * sizeof(int32_t)));
    p[0] = IntArg(L, 1);
    p[1] = IntArg(L, 2);
    luaL_getmetatable(L, kCVecMeta);
    lua_setmetatable(L, -2);
    return 1;
}

int CPosAdd(lua_State* L)
{
    const CPos a = CPosArg(L, 1);
    const int32_t* v = static_cast<int32_t*>(luaL_checkudata(L, 2, kCVecMeta));
    Self(L)->PushCPos(L, CPos::Make(a.X() + v[0], a.Y() + v[1], 0));
    return 1;
}

int WDistFromCells(lua_State* L)
{
    PushWDist(L, 1024 * IntArg(L, 1));
    return 1;
}

int WDistNew(lua_State* L)
{
    PushWDist(L, IntArg(L, 1));
    return 1;
}

int WPosNew(lua_State* L)
{
    Self(L)->PushWPos(L, WPos::Make(IntArg(L, 1), IntArg(L, 2), IntArg(L, 3)));
    return 1;
}

// CameraGlobal.Position: Viewport.Center(value) / CenterPosition. The native world records the request
// for the UI (MissionScript::CameraPosition); nothing simulated reads it.
int CameraIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "Position") != 0)
        return luaL_error(L, "Table 'Camera' does not define a property '%s'", k);
    m->PushWPos(L, m->cameraPos_);
    return 1;
}

int CameraNewIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "Position") != 0)
        return luaL_error(L, "Table 'Camera' does not define a property '%s'", k);
    m->cameraPos_ = WPosArg(L, 3);
    m->cameraRequests_++;
    return 0;
}

// MapGlobal.ActorsInCircle(location, radius, filter = nil): FindActorsInCircle (ActorMap bin order),
// filtered by the Lua function.
int MapActorsInCircle(lua_State* L)
{
    MissionScript* m = Self(L);
    const WPos pos = WPosArg(L, 1);
    const int radius = WDistArg(L, 2);
    const bool hasFilter = lua_gettop(L) >= 3 && !lua_isnil(L, 3);
    if (hasFilter)
        luaL_checktype(L, 3, LUA_TFUNCTION);
    std::vector<int> found;
    m->world_.FindActorsInCircle(pos, radius, &found);
    lua_newtable(L);
    const int t = lua_gettop(L);
    int n = 0;
    for (size_t i = 0; i < found.size(); ++i)
    {
        if (hasFilter)
        {
            lua_pushvalue(L, 3);
            m->PushActor(L, found[i]);
            lua_call(L, 1, 1);
            const bool keep = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (!keep)
                continue;
        }
        m->PushActor(L, found[i]);
        lua_rawseti(L, t, ++n);
    }
    return 1;
}

// MapGlobal.TerrainType(cell): Map.GetTerrainInfo(cell).Type (custom terrain included)
int MapTerrainType(lua_State* L)
{
    MissionScript* m = Self(L);
    const CPos c = CPosArg(L, 1);
    const char* type = m->world_.TerrainTypeAt(c);
    if (!type)
        return luaL_error(L, "cell %d,%d is outside the map", int(c.X()), int(c.Y()));
    lua_pushstring(L, type);
    return 1;
}

// MapGlobal.ClosestEdgeCell(cell): Map.ChooseClosestEdgeCell (SimWorld, starport.cpp)
int MapClosestEdgeCell(lua_State* L)
{
    MissionScript* m = Self(L);
    m->PushCPos(L, m->world_.ChooseClosestEdgeCell(CPosArg(L, 1)));
    return 1;
}

// MapGlobal.CenterOfCell(cell): Map.CenterOfCell (flat map)
int MapCenterOfCell(lua_State* L)
{
    Self(L)->PushWPos(L, CenterOfCell(CPosArg(L, 1)));
    return 1;
}

// ------------------------------------------------------------------ Trigger (TriggerGlobal.cs)

// TriggerGlobal.AfterDelay: World.AddFrameEndTask(w => w.Add(new DelayedAction(delay, DoCall)))
int TriggerAfterDelay(lua_State* L)
{
    MissionScript* m = Self(L);
    MissionScript::Task t;
    t.kind = 0;
    t.effect.spawn = false;
    t.effect.removed = false;
    t.effect.delay = IntArg(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    t.effect.func = luaL_ref(L, LUA_REGISTRYINDEX);
    t.effect.actor = -1;
    m->QueueTask(t);
    return 0;
}

// ScriptTriggers.RegisterCallback on an actor (TriggerGlobal.GetScriptTriggers throws without the trait).
int RegisterActorTrigger(lua_State* L, int kind)
{
    MissionScript* m = Self(L);
    const int idx = ActorArg(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (idx < -1)
        return 0; // a player actor (ScriptTriggers): never damaged, killed or idle here
    if (!(m->Flags(idx) & MissionScript::F_TRIGGERS))
        return luaL_error(L, "Actor '%s' requires the ScriptTriggers trait before attaching a trigger",
                          m->world_.Actors()[size_t(idx)].type.c_str());
    MissionScript::Trig t;
    t.kind = kind;
    lua_pushvalue(L, 2);
    t.func = luaL_ref(L, LUA_REGISTRYINDEX);
    m->PushActor(L, idx); // Triggerable.Self = self.ToLuaValue(Context): a new value, not the script's (a table key differs)
    t.self = luaL_ref(L, LUA_REGISTRYINDEX);
    m->ActorTriggers(idx).push_back(t);
    return 0;
}

int TriggerOnIdle(lua_State* L) { return RegisterActorTrigger(L, T_IDLE); }
int TriggerOnDamaged(lua_State* L) { return RegisterActorTrigger(L, T_DAMAGED); }
int TriggerOnKilled(lua_State* L) { return RegisterActorTrigger(L, T_KILLED); }
int TriggerOnProduction(lua_State* L) { return RegisterActorTrigger(L, T_PRODUCTION); }

// TriggerGlobal.OnAnyProduction: the world actor's ScriptTriggers (OnOtherProduction)
int TriggerOnAnyProduction(lua_State* L)
{
    MissionScript* m = Self(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    MissionScript::Trig t;
    t.kind = T_OTHER_PRODUCTION;
    lua_pushvalue(L, 1);
    t.func = luaL_ref(L, LUA_REGISTRYINDEX);
    t.self = LUA_NOREF;
    m->worldTriggers_.push_back(t);
    return 0;
}

// TriggerGlobal.OnAllKilled / OnAllKilledOrCaptured: OnKilledInternal of every member (duplicates
// subscribe twice); the function runs when the group is empty.
int RegisterKillGroup(lua_State* L, bool orCaptured, int mode = 0)
{
    MissionScript* m = Self(L);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    MissionScript::KillGroup g;
    g.mode = mode;
    if (mode == 1 && orCaptured)
        g.group.push_back(ActorArg(L, 1)); // OnKilledOrCaptured(actor, func)
    else
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        ActorList(L, 1, &g.group);
    }
    for (size_t i = 0; i < g.group.size(); ++i)
        if (!(m->Flags(g.group[i]) & MissionScript::F_TRIGGERS))
            return luaL_error(L, "Actor '%s' requires the ScriptTriggers trait before attaching a trigger",
                              m->world_.Actors()[size_t(g.group[i])].type.c_str());
    lua_pushvalue(L, 2);
    g.func = luaL_ref(L, LUA_REGISTRYINDEX);
    g.orCaptured = orCaptured;
    g.done = false;
    const int id = int(m->killGroups_.size());
    m->killGroups_.push_back(g);
    for (size_t i = 0; i < g.group.size(); ++i)
    {
        const size_t a = size_t(g.group[i]);
        if (m->killedGroups_.size() <= a)
            m->killedGroups_.resize(a + 1);
        m->killedGroups_[a].push_back(id);
    }
    return 0;
}

int TriggerOnAllKilled(lua_State* L) { return RegisterKillGroup(L, false); }
int TriggerOnAllKilledOrCaptured(lua_State* L) { return RegisterKillGroup(L, true); }
int TriggerOnAnyKilled(lua_State* L) { return RegisterKillGroup(L, false, 1); }        // f(killed), once
int TriggerOnKilledOrCaptured(lua_State* L) { return RegisterKillGroup(L, true, 1); }  // f(), once

// TriggerGlobal.ClearAll -> ScriptTriggers.ClearAll: every trigger list cleared at the frame end.
int TriggerClearAll(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = ActorArg(L, 1);
    if (!(m->Flags(idx) & MissionScript::F_TRIGGERS))
        return luaL_error(L, "Actor '%s' requires the ScriptTriggers trait before attaching a trigger",
                          m->world_.Actors()[size_t(idx)].type.c_str());
    MissionScript::Task t = MissionScript::Task(); // value-initialised: kind 2 leaves the effect fields unused
    t.kind = 2;
    t.effect.actor = idx;
    t.effect.func = -1;
    m->QueueTask(t);
    return 0;
}

// UtilsGlobal.Shuffle: collection.Shuffle(SharedRandom).ToArray() (Util.Shuffle: Fisher-Yates)
int UtilsShuffle(lua_State* L)
{
    MissionScript* m = Self(L);
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    for (size_t i = 0; i + 1 < refs.size(); ++i)
    {
        const int j = m->world_.SharedRandom().Next(int(refs.size() - i));
        const int tmp = refs[i];
        refs[i] = refs[i + size_t(j)];
        refs[i + size_t(j)] = tmp;
    }
    lua_newtable(L);
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        lua_rawseti(L, -2, int(i) + 1);
    }
    Unref(L, refs);
    return 1;
}
int TriggerOnAddedToWorld(lua_State* L) { return RegisterActorTrigger(L, T_ADDED); }
int TriggerOnRemovedFromWorld(lua_State* L) { return RegisterActorTrigger(L, T_REMOVED); }

int RegisterPlayerTrigger(lua_State* L, int kind)
{
    MissionScript* m = Self(L);
    const int p = PlayerArg(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    MissionScript::Trig t;
    t.kind = kind;
    lua_pushvalue(L, 2);
    t.func = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 1);
    t.self = luaL_ref(L, LUA_REGISTRYINDEX);
    m->players_[size_t(p)].triggers.push_back(t);
    return 0;
}

int TriggerOnPlayerWon(lua_State* L) { return RegisterPlayerTrigger(L, T_PLAYER_WON); }
int TriggerOnPlayerLost(lua_State* L) { return RegisterPlayerTrigger(L, T_PLAYER_LOST); }
int TriggerOnObjectiveAdded(lua_State* L) { return RegisterPlayerTrigger(L, T_OBJ_ADDED); }
int TriggerOnObjectiveCompleted(lua_State* L) { return RegisterPlayerTrigger(L, T_OBJ_COMPLETED); }
int TriggerOnObjectiveFailed(lua_State* L) { return RegisterPlayerTrigger(L, T_OBJ_FAILED); }
// TriggerGlobal.OnBuildingPlaced(player, func(player, building)): the player actor's ScriptTriggers
int TriggerOnBuildingPlaced(lua_State* L) { return RegisterPlayerTrigger(L, T_BUILDING_PLACED); }

// TriggerGlobal.OnEnteredProximityTrigger / OnExitedProximityTrigger(pos, range, func):
// ActorMap.AddProximityTrigger(pos, range, WDist.Zero, onEntry / onExit); returns the trigger id.
int TriggerProximity(lua_State* L, bool entered)
{
    MissionScript* m = Self(L);
    const WPos pos = WPosArg(L, 1);
    const int range = WDistArg(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_pushvalue(L, 3);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX); // func.CopyReference()
    lua_pushinteger(L, m->world_.AddProximityTrigger(pos, range, entered ? ref : LUA_NOREF, entered ? LUA_NOREF : ref));
    return 1;
}
int TriggerOnEnteredProximityTrigger(lua_State* L) { return TriggerProximity(L, true); }
int TriggerOnExitedProximityTrigger(lua_State* L) { return TriggerProximity(L, false); }

// TriggerGlobal.OnEnteredFootprint(cells, func(a, id)): ActorMap.AddCellTrigger(cells, onEntry, null); the id.
int TriggerOnEnteredFootprint(lua_State* L)
{
    MissionScript* m = Self(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    std::vector<CPos> cells;
    for (int i = 1;; ++i)
    {
        lua_rawgeti(L, 1, i);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            break;
        }
        cells.push_back(CPosArg(L, -1));
        lua_pop(L, 1);
    }
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushinteger(L, m->world_.AddCellTrigger(cells, ref));
    return 1;
}

// TriggerGlobal.OnExitedFootprint(cells, func(a, id)): ActorMap.AddCellTrigger(cells, null, onExit); the id.
int TriggerOnExitedFootprint(lua_State* L)
{
    MissionScript* m = Self(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    std::vector<CPos> cells;
    for (int i = 1;; ++i)
    {
        lua_rawgeti(L, 1, i);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            break;
        }
        cells.push_back(CPosArg(L, -1));
        lua_pop(L, 1);
    }
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushinteger(L, m->world_.AddCellTrigger(cells, -2, ref));
    return 1;
}

// TriggerGlobal.RemoveFootprintTrigger(id)
int TriggerRemoveFootprintTrigger(lua_State* L)
{
    Self(L)->world_.RemoveCellTrigger(IntArg(L, 1));
    return 0;
}

// TriggerGlobal.OnCapture(actor, func): ScriptTriggers' OnCapture list (f(self, captor, oldOwner, newOwner): OnCaptured).
int TriggerOnCapture(lua_State* L) { return RegisterActorTrigger(L, T_CAPTURE); }

// TriggerGlobal.RemoveProximityTrigger(id)
int TriggerRemoveProximityTrigger(lua_State* L)
{
    Self(L)->world_.RemoveProximityTrigger(IntArg(L, 1));
    return 0;
}

// UtilsGlobal.FormatTime(ticks, leadingMinuteZero = true): WidgetUtils.FormatTime(ticks, leadingMinuteZero, 40)
int UtilsFormatTime(lua_State* L)
{
    const int ticks = IntArg(L, 1);
    const bool leading = lua_gettop(L) >= 2 ? lua_toboolean(L, 2) != 0 : true;
    // (int)Math.Ceiling(ticks * 40 / 1000f): exact for the mission timers (|ticks * 40| < 2^24)
    const int t = ticks * 40;
    const int seconds = t >= 0 ? (t + 999) / 1000 : -((-t) / 1000);
    const int minutes = seconds / 60;
    char buf[32];
    if (minutes >= 60)
        snprintf(buf, sizeof(buf), "%d:%02d:%02d", minutes / 60, minutes % 60, seconds % 60);
    else if (leading)
        snprintf(buf, sizeof(buf), "%02d:%02d", minutes, seconds % 60);
    else
        snprintf(buf, sizeof(buf), "%d:%02d", minutes, seconds % 60);
    lua_pushstring(L, buf);
    return 1;
}

// HSLColor.FromHex(value) (ColorGlobal): a colour for Media.DisplayMessage only (presentation): the hex string.
int ColorFromHex(lua_State* L)
{
    const char* v = luaL_checkstring(L, 1);
    const size_t n = strlen(v);
    bool ok = n == 6 || n == 8;
    for (size_t i = 0; i < n && ok; ++i)
        ok = (v[i] >= '0' && v[i] <= '9') || (v[i] >= 'a' && v[i] <= 'f') || (v[i] >= 'A' && v[i] <= 'F');
    if (!ok)
        return luaL_error(L, "Invalid hex color string '%s'", v);
    lua_pushstring(L, v);
    return 1;
}

// SellableProperties.Sell (05's SmugglersAttack, after the starport is killed or captured): Sellable.Sell.
int ActorSell(lua_State* L)
{
    MissionScript* m = Self(L);
    const int idx = Up2(L);
    const SimActor& a = m->world_.Actors()[size_t(idx)];
    if (a.eco < 0 || !m->world_.EcoOf(a).sellable)
        return luaL_error(L, "Actor '%s' has no property Sell", a.type.c_str());
    m->world_.Sell(idx);
    return 0;
}

// ActorGlobal.Create(type, addToWorld, initTable): World.CreateActor(addToWorld, type, inits) -- World.Add
// at once. Inits: OwnerInit (required), LocationInit; others are not ported (a Lua error).
int ActorCreate(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* type = luaL_checkstring(L, 1);
    const bool addToWorld = lua_toboolean(L, 2) != 0;
    luaL_checktype(L, 3, LUA_TTABLE);
    int owner = -1;
    CPos location = CPos::Make(0, 0, 0);
    lua_pushnil(L);
    while (lua_next(L, 3) != 0)
    {
        const char* key = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "";
        if (strcmp(key, "Owner") == 0)
            owner = PlayerArg(L, -1);
        else if (strcmp(key, "Location") == 0)
            location = CPosArg(L, -1);
        else
            return luaL_error(L, "Actor.Create: init '%s' is not ported", key);
        lua_pop(L, 1);
    }
    if (owner < 0)
        return luaL_error(L, "Tried to create actor '%s' with an invalid or no owner init!", type);
    std::string lower(type); // Actor's constructor: name.ToLowerInvariant()
    for (size_t i = 0; i < lower.size(); ++i)
        if (lower[i] >= 'A' && lower[i] <= 'Z')
            lower[i] = char(lower[i] - 'A' + 'a');
    const char* error = NULL;
    const int idx = m->CreateScriptActor(lower, owner, location, -1, &error);
    if (idx < 0)
        return luaL_error(L, "%s '%s'", error, type);
    if (addToWorld)
        m->AddScriptActorToWorld(idx);
    m->PushActor(L, idx);
    return 1;
}

// BeaconGlobal.New: a cosmetic effect added at the frame end (nothing simulated reads it).
int BeaconNew(lua_State* L) { (void)L; return 0; }

// WVec.New(x, y, z); WPos + WVec (WPos.operator+)
int WVecNew(lua_State* L)
{
    int32_t* p = static_cast<int32_t*>(lua_newuserdata(L, 3 * sizeof(int32_t)));
    p[0] = IntArg(L, 1);
    p[1] = IntArg(L, 2);
    p[2] = IntArg(L, 3);
    luaL_getmetatable(L, kWVecMeta);
    lua_setmetatable(L, -2);
    return 1;
}

int WPosAdd(lua_State* L)
{
    const WPos a = WPosArg(L, 1);
    const int32_t* v = static_cast<int32_t*>(luaL_checkudata(L, 2, kWVecMeta));
    Self(L)->PushWPos(L, WPos::Make(int32_t(uint32_t(a.x) + uint32_t(v[0])), int32_t(uint32_t(a.y) + uint32_t(v[1])),
                                    int32_t(uint32_t(a.z) + uint32_t(v[2]))));
    return 1;
}

// TriggerGlobal.OnAllRemovedFromWorld: OnRemovedInternal / OnAddedInternal of every member.
int TriggerOnAllRemovedFromWorld(lua_State* L)
{
    MissionScript* m = Self(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    MissionScript::Group g;
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        const int* idx = static_cast<int*>(luaL_checkudata(L, -1, kActorMeta));
        g.actors.push_back(*idx);
        lua_pop(L, 1);
    }
    Unref(L, refs);
    for (size_t i = 0; i < g.actors.size(); ++i)
        if (!(m->Flags(g.actors[i]) & MissionScript::F_TRIGGERS))
            return luaL_error(L, "Actor '%s' requires the ScriptTriggers trait before attaching a trigger",
                              m->world_.Actors()[size_t(g.actors[i])].type.c_str());
    g.group = g.actors;
    lua_pushvalue(L, 2);
    g.func = luaL_ref(L, LUA_REGISTRYINDEX);
    const int id = int(m->groups_.size());
    m->groups_.push_back(g);
    for (size_t i = 0; i < g.actors.size(); ++i)
    {
        const size_t a = size_t(g.actors[i]);
        if (m->removedGroups_.size() <= a)
            m->removedGroups_.resize(a + 1);
        m->removedGroups_[a].push_back(id);
    }
    return 0;
}

// ------------------------------------------------------------------ Media (MediaGlobal.cs)

void AddMessage(MissionScript* m, const char* text, const char* prefix)
{
    if (!text || !*text) // string.IsNullOrEmpty(text)
        return;
    ScriptMessage msg;
    msg.tick = m->world_.WorldTick();
    msg.prefix = prefix ? prefix : "";
    msg.text = text;
    m->messages_.push_back(msg);
}

// MediaGlobal.DisplayMessage(text, prefix = "Mission", color)
int MediaDisplayMessage(lua_State* L)
{
    AddMessage(Self(L), lua_tostring(L, 1), lua_gettop(L) >= 2 ? lua_tostring(L, 2) : "Mission");
    return 0;
}

// MediaGlobal.DisplayMessageToPlayer: only to the local player.
int MediaDisplayMessageToPlayer(lua_State* L)
{
    MissionScript* m = Self(L);
    const int p = lua_isnil(L, 1) ? -1 : PlayerArg(L, 1);
    if (p == m->localPlayer_)
        AddMessage(m, lua_tostring(L, 2), lua_gettop(L) >= 3 ? lua_tostring(L, 3) : "Mission");
    return 0;
}

// MediaGlobal.PlaySpeechNotification: Sound.PlayNotification(rules, player, "Speech", notification, faction)
int MediaPlaySpeechNotification(lua_State* L)
{
    MissionScript* m = Self(L);
    ScriptSpeech s;
    s.tick = m->world_.WorldTick();
    s.player = lua_isnil(L, 1) ? -1 : PlayerArg(L, 1);
    s.notification = luaL_checkstring(L, 2);
    m->speech_.push_back(s);
    return 0;
}

// MediaGlobal.PlaySoundNotification / PlaySound / music: no simulation effect.
// shortcut: not recorded (01a calls none); add a sound event list when a mission does.
int MediaIgnored(lua_State* L)
{
    (void)L;
    return 0;
}

// ------------------------------------------------------------------ UserInterface (UserInterfaceGlobal.cs)

int UserInterfaceSetMissionText(lua_State* L)
{
    Self(L)->missionText_ = luaL_checkstring(L, 1);
    return 0;
}

// FluentProvider.GetMessage(key, args): the pack holds each message the scripts can name, formatted by
// OpenRA with "\1name\1" for every argument; a key FluentProvider does not know comes back unchanged.
// shortcut: numbers format as integers when integral, else %.14g (Linguini's own number format
// for fractions is not checked; 01a passes integers only).
int UserInterfaceGetFluentMessage(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* key = luaL_checkstring(L, 1);
    const std::string* msg = NULL;
    for (size_t i = 0; i < m->fluent_.size() && !msg; ++i)
        if (m->fluent_[i].first == key)
            msg = &m->fluent_[i].second;
    if (!msg)
    {
        lua_pushstring(L, key);
        return 1;
    }
    std::string out = *msg;
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2))
    {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 2) != 0)
        {
            char num[48];
            const char* value;
            if (lua_type(L, -1) == LUA_TNUMBER)
            {
                const lua_Number n = lua_tonumber(L, -1);
                if (n == lua_Number(long(n)))
                    snprintf(num, sizeof(num), "%ld", long(n));
                else
                    snprintf(num, sizeof(num), "%.14g", double(n));
                value = num;
            }
            else
                value = lua_tostring(L, -1);
            if (lua_type(L, -2) != LUA_TSTRING || !value)
                return luaL_error(L, "String arguments requires a table of [\"string\"]=value pairs.");
            const std::string placeholder = std::string("\1") + lua_tostring(L, -2) + "\1";
            for (size_t at = out.find(placeholder); at != std::string::npos; at = out.find(placeholder, at + strlen(value)))
                out.replace(at, placeholder.size(), value);
            lua_pop(L, 1);
        }
    }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

// ------------------------------------------------------------------ Reinforcements (ReinforcementsGlobal.cs)

// ReinforcementsGlobal.Reinforce(owner, actorTypes, entryPath, interval = 25, actionFunc = nil)
int ReinforcementsReinforce(lua_State* L)
{
    MissionScript* m = Self(L);
    const int owner = PlayerArg(L, 1);
    std::vector<int> typeRefs, pathRefs;
    TableValues(L, 2, &typeRefs);
    TableValues(L, 3, &pathRefs);
    std::vector<std::string> types;
    std::vector<CPos> path;
    for (size_t i = 0; i < typeRefs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, typeRefs[i]);
        types.push_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
    }
    for (size_t i = 0; i < pathRefs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, pathRefs[i]);
        path.push_back(CPosArg(L, -1));
        lua_pop(L, 1);
    }
    Unref(L, typeRefs);
    Unref(L, pathRefs);
    const int interval = lua_gettop(L) >= 4 && !lua_isnil(L, 4) ? IntArg(L, 4) : 25;
    const bool hasFunc = lua_gettop(L) >= 5 && !lua_isnil(L, 5);
    if (hasFunc)
        luaL_checktype(L, 5, LUA_TFUNCTION);
    if (path.empty())
        return luaL_error(L, "entryPath is empty");

    lua_newtable(L);
    for (size_t i = 0; i < types.size(); ++i)
    {
        int facing = -1;
        if (path.size() > 1) // FacingInit(Map.FacingBetween(CPos.Zero, CPos.Zero + (next - entry), WAngle.Zero))
            facing = FacingBetween(CPos::Make(0, 0, 0), CPos::Make(path[1].X() - path[0].X(), path[1].Y() - path[0].Y(), 0),
                                   WAngle::Make(0)).angle;
        const char* error = NULL;
        const int idx = m->CreateScriptActor(types[i], owner, path[0], facing, &error);
        if (idx < 0)
            return luaL_error(L, "%s '%s'", error, types[i].c_str());

        MissionScript::Task t;
        t.kind = 0;
        t.effect.spawn = true;
        t.effect.removed = false;
        t.effect.delay = int(i) * interval;
        t.effect.actor = idx;
        t.effect.func = -1;
        if (hasFunc)
        {
            lua_pushvalue(L, 5);
            t.effect.func = luaL_ref(L, LUA_REGISTRYINDEX); // actionFunc.CopyReference(), per actor
        }
        t.effect.path.assign(path.begin() + 1, path.end()); // the spawn cell is not part of the path
        m->QueueTask(t); // World.AddFrameEndTask(w => w.Add(new SpawnActorEffect(...)))

        m->PushActor(L, idx);
        lua_rawseti(L, -2, int(i) + 1);
    }
    return 1;
}

// ReinforcementsGlobal.ReinforceWithTransport(owner, actorType, cargoTypes, entryPath, exitPath = nil,
// actionFunc = nil, exitFunc = nil, dropRange = 3). shortcut: aircraft transports without actionFunc /
// exitFunc (the d2k campaign's carryall.reinforce); others raise a Lua error.
int ReinforcementsReinforceWithTransport(lua_State* L)
{
    MissionScript* m = Self(L);
    SimWorld& w = m->world_;
    const int owner = PlayerArg(L, 1);
    const char* type = luaL_checkstring(L, 2);
    std::vector<std::string> cargoTypes;
    if (!lua_isnil(L, 3))
    {
        std::vector<int> refs;
        TableValues(L, 3, &refs);
        for (size_t i = 0; i < refs.size(); ++i)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
            cargoTypes.push_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
            lua_pop(L, 1);
        }
        Unref(L, refs);
    }
    std::vector<CPos> entry, exitPath;
    std::vector<int> refs;
    TableValues(L, 4, &refs);
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        entry.push_back(CPosArg(L, -1));
        lua_pop(L, 1);
    }
    Unref(L, refs);
    const bool hasExit = lua_gettop(L) >= 5 && !lua_isnil(L, 5);
    if (hasExit)
    {
        refs.clear();
        TableValues(L, 5, &refs);
        for (size_t i = 0; i < refs.size(); ++i)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
            exitPath.push_back(CPosArg(L, -1));
            lua_pop(L, 1);
        }
        Unref(L, refs);
    }
    if ((lua_gettop(L) >= 6 && !lua_isnil(L, 6)) || (lua_gettop(L) >= 7 && !lua_isnil(L, 7)))
        return luaL_error(L, "ReinforceWithTransport: actionFunc / exitFunc are not supported");
    const int dropRange = lua_gettop(L) >= 8 && !lua_isnil(L, 8) ? IntArg(L, 8) : 3;
    if (entry.empty())
        return luaL_error(L, "entryPath is empty");

    const int tmpl = w.TemplateIndex(type);
    if (tmpl < 0 || !w.TemplateEco(tmpl).aircraft || !w.TemplateEco(tmpl).cargo)
    {
        LogLine("simworld: ReinforceWithTransport: %s is not an exported aircraft transport", type);
        SimAbort();
    }
    // CreateActor(owner, actorType, true, entryPath[0], entryPath[1]): CenterPositionInit at cruise altitude,
    // FacingInit towards the next cell; added at the frame end (Cargo.Created's task comes first).
    const EcoInfo& e = w.TemplateEco(tmpl);
    int facing = 0; // no next cell: FacingInit absent, Aircraft.InitialFacing (0: PackBuilder asserts it)
    if (entry.size() > 1)
        facing = FacingBetween(CPos::Make(0, 0, 0), CPos::Make(entry[1].X() - entry[0].X(), entry[1].Y() - entry[0].Y(), 0),
                               WAngle::Make(0)).angle;
    if (!w.HasActorCapacity(1 + cargoTypes.size()))
        return luaL_error(L, "too many actors created in one tick");
    const WPos center = WPos::Add(CenterOfCell(entry[0]), WVec::Make(0, 0, e.cruiseAltitude));
    const int transport = w.CreateTemplateActor(tmpl, owner, entry[0], true, center, facing);
    w.QueueCargoInit(transport);
    w.QueueFrameTask(SimWorld::FT_ADD_ACTOR, transport, 0);

    std::vector<int> passengers;
    for (size_t i = 0; i < cargoTypes.size(); ++i)
    {
        const char* error = NULL;
        const int p = m->CreateScriptActor(cargoTypes[i], owner, entry[0], -1, &error);
        if (p < 0)
            return luaL_error(L, "%s '%s'", error, cargoTypes[i].c_str());
        passengers.push_back(p);
        w.CargoLoad(transport, p);
    }

    SimActor& t = w.ActorAt(transport);
    for (size_t i = 1; i < entry.size(); ++i) // Move(transport, cell): Aircraft.MoveTo(cell, 2) = Fly(.., 2 cells)
        w.QueueActivity(t, true, w.Own(t, new FlyActivity(CenterOfCell(entry[i]), 2 * 1024, 0, 0)));
    w.QueueActivity(t, true, w.Own(t, new LandActivity(entry.back(), dropRange * 1024)));
    w.QueueActivity(t, true, w.Own(t, new UnloadCargoActivity(dropRange * 1024)));
    if (hasExit)
    {
        for (size_t i = 0; i < exitPath.size(); ++i)
            w.QueueActivity(t, true, w.Own(t, new FlyActivity(CenterOfCell(exitPath[i]), 2 * 1024, 0, 0)));
        w.QueueActivity(t, true, w.Own(t, new RemoveSelfActivity()));
    }

    lua_newtable(L);
    m->PushActor(L, transport);
    lua_rawseti(L, -2, 1);
    lua_newtable(L);
    for (size_t i = 0; i < passengers.size(); ++i)
    {
        m->PushActor(L, passengers[i]);
        lua_rawseti(L, -2, int(i) + 1);
    }
    lua_rawseti(L, -2, 2);
    return 1;
}

// ------------------------------------------------------------------ Utils (UtilsGlobal.cs)

int UtilsDo(lua_State* L)
{
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_pushvalue(L, 2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        lua_call(L, 1, 0);
    }
    Unref(L, refs);
    return 0;
}

// Any (all = false) / All (all = true)
int UtilsAnyAll(lua_State* L, bool all)
{
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    bool result = all;
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_pushvalue(L, 2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        lua_call(L, 1, 1);
        const bool r = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (r != all)
        {
            result = !all;
            break;
        }
    }
    Unref(L, refs);
    lua_pushboolean(L, result);
    return 1;
}

int UtilsAny(lua_State* L) { return UtilsAnyAll(L, false); }
int UtilsAll(lua_State* L) { return UtilsAnyAll(L, true); }

int UtilsWhere(lua_State* L)
{
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_newtable(L);
    const int t = lua_gettop(L);
    int n = 0;
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_pushvalue(L, 2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        lua_call(L, 1, 1);
        const bool r = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (r)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
            lua_rawseti(L, t, ++n);
        }
    }
    Unref(L, refs);
    return 1;
}

// UtilsGlobal.Concat(first, second): a new table with both collections' values in order
int UtilsConcat(lua_State* L)
{
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    TableValues(L, 2, &refs);
    lua_newtable(L);
    const int t = lua_gettop(L);
    for (size_t i = 0; i < refs.size(); ++i)
    {
        lua_rawgeti(L, LUA_REGISTRYINDEX, refs[i]);
        lua_rawseti(L, t, int(i) + 1);
    }
    Unref(L, refs);
    return 1;
}

// UtilsGlobal.Random: collection.Random(SharedRandom) = xs[r.Next(xs.Count)]
int UtilsRandom(lua_State* L)
{
    MissionScript* m = Self(L);
    std::vector<int> refs;
    TableValues(L, 1, &refs);
    if (refs.empty())
        return luaL_error(L, "Collection must not be empty.");
    const int k = m->world_.SharedRandom().Next(int(refs.size()));
    lua_rawgeti(L, LUA_REGISTRYINDEX, refs[size_t(k)]);
    Unref(L, refs);
    return 1;
}

// UtilsGlobal.RandomInteger: low <= x < high
int UtilsRandomInteger(lua_State* L)
{
    MissionScript* m = Self(L);
    const int low = IntArg(L, 1), high = IntArg(L, 2);
    lua_pushinteger(L, high <= low ? low : m->world_.SharedRandom().Next(low, high));
    return 1;
}

// ------------------------------------------------------------------ DateTime (DateTimeGlobal.cs)

int DateTimeSeconds(lua_State* L)
{
    lua_pushinteger(L, IntArg(L, 1) * Self(L)->ticksPerSecond_);
    return 1;
}

int DateTimeMinutes(lua_State* L)
{
    lua_pushinteger(L, IntArg(L, 1) * 60 * Self(L)->ticksPerSecond_);
    return 1;
}

int DateTimeIndex(lua_State* L)
{
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "GameTime") == 0) // World.WorldTick
    {
        lua_pushinteger(L, Self(L)->world_.WorldTick());
        return 1;
    }
    return luaL_error(L, "Table 'DateTime' does not define a property '%s'", k);
}

// ------------------------------------------------------------------ Map (MapGlobal.cs)

int MapLobbyOption(lua_State* L, bool withDefault)
{
    MissionScript* m = Self(L);
    const char* id = luaL_checkstring(L, 1);
    for (size_t i = 0; i < m->lobby_.size(); ++i)
        if (m->lobby_[i].first == id)
        {
            lua_pushstring(L, m->lobby_[i].second.c_str());
            return 1;
        }
    if (withDefault)
        lua_pushvalue(L, 2);
    else
        lua_pushnil(L);
    return 1;
}

int MapLobbyOptionOrDefault(lua_State* L) { return MapLobbyOption(L, true); }
int MapLobbyOptionOnly(lua_State* L) { return MapLobbyOption(L, false); }

int MapIndex(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* k = luaL_checkstring(L, 2);
    if (strcmp(k, "ActorsInWorld") == 0)
    {
        // World.Actors (ActorID order). shortcut: without the world and player actors (no native
        // actor stands for them; scripts filter them out by type or owner).
        const std::vector<SimActor>& actors = m->world_.Actors();
        lua_newtable(L);
        int n = 0;
        for (size_t i = 0; i < actors.size(); ++i)
            if (actors[i].inWorld)
            {
                m->PushActor(L, int(i));
                lua_rawseti(L, -2, ++n);
            }
        return 1;
    }
    return luaL_error(L, "Table 'Map' does not define a property '%s'", k);
}

// ------------------------------------------------------------------ Player (PlayerGlobal.cs)

int PlayerGetPlayer(lua_State* L)
{
    MissionScript* m = Self(L);
    const char* name = luaL_checkstring(L, 1);
    for (size_t i = 0; i < m->players_.size(); ++i)
        if (m->players_[i].name == name)
        {
            m->PushPlayer(L, int(i));
            return 1;
        }
    lua_pushnil(L);
    return 1;
}

// ------------------------------------------------------------------ ScriptContext globals

int Print(lua_State* L)
{
    LogLine("Lua debug: %s", luaL_optstring(L, 1, ""));
    return 0;
}

int FatalErrorFn(lua_State* L)
{
    return luaL_error(L, "%s", luaL_optstring(L, 1, "FatalError"));
}

void Metatable(lua_State* L, MissionScript* m, const char* name, lua_CFunction index, lua_CFunction eq)
{
    luaL_newmetatable(L, name);
    lua_pushlightuserdata(L, m);
    lua_pushcclosure(L, index, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, eq);
    lua_setfield(L, -2, "__eq");
    lua_pop(L, 1);
}

} // namespace

// ------------------------------------------------------------------ MissionScript

MissionScript::MissionScript(SimWorld& world)
    : world_(world), L_(NULL), fatal_(false), tickRef_(LUA_NOREF), ticksPerSecond_(25), localPlayer_(-1),
      earlyGameOver_(false), gameOver_(false), cameraRequests_(0), cameraPos_(WPos::Make(0, 0, 0)), tasksDone_(0),
      tracedMessages_(0), tracedSpeech_(0)
{
}

MissionScript::~MissionScript()
{
    if (L_)
        lua_close(L_);
}

void MissionScript::Fatal(const char* what)
{
    if (!fatal_)
        LogLine("Fatal Lua Error: %s", what);
    fatal_ = true;
    error_ = what;
    // A Lua error here is a binding or a path the native world does not port (OpenRA's scripts run without
    // errors in the reference): stop instead of diverging silently.
    LogLine("simworld: Lua error (an unported script API or path)");
    SimAbort();
}

// ScriptContext's calls into Lua: a Lua error is a fatal script error (FatalError ends the game).
bool MissionScript::Call(int nargs)
{
    if (lua_pcall(L_, nargs, 0, 0) != 0)
    {
        const char* e = lua_tostring(L_, -1);
        Fatal(e ? e : "error");
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

void MissionScript::PushActor(lua_State* L, int actor)
{
    int* p = static_cast<int*>(lua_newuserdata(L, sizeof(int)));
    *p = actor;
    luaL_getmetatable(L, kActorMeta);
    lua_setmetatable(L, -2);
}

void MissionScript::PushPlayer(lua_State* L, int player)
{
    int* p = static_cast<int*>(lua_newuserdata(L, sizeof(int)));
    *p = player;
    luaL_getmetatable(L, kPlayerMeta);
    lua_setmetatable(L, -2);
}

void MissionScript::PushWPos(lua_State* L, WPos pos)
{
    int32_t* p = static_cast<int32_t*>(lua_newuserdata(L, 3 * sizeof(int32_t)));
    p[0] = pos.x;
    p[1] = pos.y;
    p[2] = pos.z;
    luaL_getmetatable(L, kWPosMeta);
    lua_setmetatable(L, -2);
}

void MissionScript::PushCPos(lua_State* L, CPos c)
{
    int32_t* p = static_cast<int32_t*>(lua_newuserdata(L, 2 * sizeof(int32_t)));
    p[0] = c.X();
    p[1] = c.Y();
    luaL_getmetatable(L, kCPosMeta);
    lua_setmetatable(L, -2);
}

int MissionScript::PowerStateOf(int player) const { return world_.PowerState(player); }

// ReinforcementsGlobal.CreateActor(owner, type, addToWorld: false, entryPath[0], entryPath[1]?):
// World.CreateActor with OwnerInit, LocationInit and (with a next cell) FacingInit.
int MissionScript::CreateScriptActor(const std::string& type, int owner, CPos location, int facing, const char** err)
{
    SimWorld& w = world_;
    const int tmpl = w.TemplateIndex(type.c_str());
    if (tmpl < 0) // shortcut: only the types PackBuilder exported as templates can be created
    {
        LogLine("simworld: script actor %s (a type the pack does not export)", type.c_str());
        SimAbort();
        *err = "Unknown actor type";
        return -1;
    }
    // shortcut: the actor list never reallocates while a Lua binding runs (callers hold actor
    // references): SimWorld::ReserveScriptActors keeps spare capacity at the start of each tick.
    if (w.actors_.size() + 1 > w.actors_.capacity() || w.combat_.size() + 1 > w.combat_.capacity())
    {
        *err = "too many actors created in one tick";
        return -1;
    }
    return w.CreateActor(tmpl, owner, location, false, WPos::Make(0, 0, 0), facing, true);
}

// AutoTarget of an actor created at runtime: the record is the local player's template; another
// owner's Stance (InitialStanceAI for bots and non-playable owners) and the priorities its conditions
// enable (stance, bot-owned), each marked when AttackMove's attack-move condition (-> ignore-creeps for
// bot owners) turns it off. SimWorld::CreateActor calls it for every template actor.
// A map actor changing owner (ChangeOwnerSync) uses the template of its type; false: none exported.
bool MissionScript::ApplyOwnerAutoTarget(int idx)
{
    SimWorld& w = world_;
    SimActor& a = w.actors_[size_t(idx)];
    const int tmpl = a.tmpl >= 0 ? a.tmpl : w.TemplateIndex(a.type.c_str());
    if (tmpl < 0 || size_t(tmpl) >= templates_.size())
        return false;
    const ActorFlags& tf = templates_[size_t(tmpl)];
    const OwnerAutoTarget& at = w.IsBot(a.ownerIndex) && !tf.botOwners.empty() ? tf.botOwners[size_t(a.ownerIndex)] : tf.owners[size_t(a.ownerIndex)];
    if (!at.present)
        return true;
    a.stance = at.stance;
    SimWorld::CombatInfo& c = w.combat_[size_t(a.info)];
    c.prioPriority = at.prioPriority;
    c.prioValid = at.prioValid;
    c.prioInvalid = at.prioInvalid;
    c.prioRelationships = at.prioRelationships;
    c.prioAttackMoveOff = at.prioAttackMoveOff;
    return true;
}

int MissionScript::Flags(int actor) const
{
    const SimActor& a = world_.Actors()[size_t(actor)];
    if (a.tmpl >= 0)
        return templates_[size_t(a.tmpl)].flags;
    return actor < int(mapActors_.size()) ? mapActors_[size_t(actor)].flags : 0;
}

std::vector<MissionScript::Trig>& MissionScript::ActorTriggers(int actor)
{
    if (actorTriggers_.size() <= size_t(actor))
        actorTriggers_.resize(size_t(actor) + 1);
    return actorTriggers_[size_t(actor)];
}

void MissionScript::QueueTask(const Task& t)
{
    tasks_.push_back(t);
    world_.QueueFrameTask(SimWorld::FT_SCRIPT, -1, int(tasks_.size()) - 1);
}

bool MissionScript::Load(const PackFile& pack, char* err, size_t errLen)
{
    const int entry = pack.FindEntry("script");
    if (entry < 0 || pack.EntryType(entry) != PACK_TYPE_SCR5)
    {
        snprintf(err, errLen, "script entry missing (regenerate the mission pack)");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(entry));
    if (buf.empty() || !pack.ReadEntryConst(entry, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "script entry unreadable");
        return false;
    }
    In r = { &buf[0], &buf[0] + buf.size(), true };
    if (r.U8() != 1)
    {
        snprintf(err, errLen, "script entry: unknown version");
        return false;
    }
    ticksPerSecond_ = r.S32();
    localPlayer_ = r.U8();
    if (localPlayer_ == 255)
        localPlayer_ = -1; // an observer host (AI vs AI): World.LocalPlayer is null
    players_.resize(size_t(r.U8()));
    if (int(players_.size()) != world_.PlayerCount())
        r.ok = false;
    for (size_t i = 0; i < players_.size() && r.ok; ++i)
    {
        const int f = r.U8();
        players_[i].name = world_.PlayerName(int(i));
        players_[i].nonCombatant = (f & 2) != 0;
        players_[i].hasObjectives = false;
        players_[i].winState = WIN_UNDEFINED;
    }
    earlyGameOver_ = r.U8() != 0;
    lobby_.resize(size_t(r.U8()));
    for (size_t i = 0; i < lobby_.size(); ++i)
    {
        lobby_[i].first = r.Str();
        lobby_[i].second = r.Str();
        for (size_t k = 0; k < world_.lobbyOverrides_.size(); ++k) // the lobby's choice (SimWorld::SetLobbyOption)
            if (world_.lobbyOverrides_[k].first == lobby_[i].first)
                lobby_[i].second = world_.lobbyOverrides_[k].second;
    }
    std::vector<std::pair<std::string, std::string> > scripts(size_t(r.U8()));
    for (size_t i = 0; i < scripts.size(); ++i)
    {
        scripts[i].first = r.Str();
        scripts[i].second = r.Text();
    }
    fluent_.resize(size_t(r.U16()));
    for (size_t i = 0; i < fluent_.size(); ++i)
    {
        fluent_[i].first = r.Str();
        fluent_[i].second = r.Text();
    }
    mapActors_.resize(size_t(r.U16()));
    for (size_t i = 0; i < mapActors_.size(); ++i)
        mapActors_[i].flags = r.U16();
    templates_.resize(size_t(r.U8()));
    // one OwnerAutoTarget record (PackBuilder D2kScript.OwnerRecord)
    auto readOwner = [&](OwnerAutoTarget& at)
    {
        at.present = r.U8() != 0;
        if (!at.present)
            return;
        at.stance = r.U8();
        const int n = r.U8();
        for (int k = 0; k < n && r.ok; ++k)
        {
            at.prioPriority.push_back(r.S32());
            uint32_t masks[2] = { 0, 0 };
            for (int v = 0; v < 2; ++v)
            {
                const int names = r.U8();
                for (int q = 0; q < names; ++q)
                {
                    const std::string name = r.Str();
                    for (size_t b = 0; b < world_.combatNames_.size() && b < 32; ++b)
                        if (world_.combatNames_[b] == name)
                            masks[v] |= uint32_t(1) << b; // a name no exported actor has matches nothing
                }
            }
            at.prioValid.push_back(masks[0]);
            at.prioInvalid.push_back(masks[1]);
            at.prioRelationships.push_back(r.U8());
            at.prioAttackMoveOff.push_back(uint8_t(r.U8()));
        }

    };
    for (size_t i = 0; i < templates_.size() && r.ok; ++i)
    {
        ActorFlags& t = templates_[i];
        t.flags = r.U16();
        t.owners.resize(size_t(r.U8()));
        if (t.owners.size() != players_.size())
            r.ok = false;
        for (size_t o = 0; o < t.owners.size() && r.ok; ++o)
            readOwner(t.owners[o]);
    }
    const int costs = r.U16(); // SCR4: ActorGlobal.Cost
    for (int i = 0; i < costs && r.ok; ++i)
    {
        const std::string name = r.Str();
        costs_[name] = r.S32();
    }
    const int inert = r.U16(); // SCR5: ExternalConditions read only by render traits
    for (int i = 0; i < inert && r.ok; ++i)
    {
        const std::string type = r.Str();
        inertConditions_.push_back(type + ":" + r.Str());
    }
    if (r.ok && r.p != r.end && r.U8() == 1) // the skirmish tail: the owners table as a bot slot sees it
        for (size_t i = 0; i < templates_.size() && r.ok; ++i)
        {
            templates_[i].botOwners.resize(templates_[i].owners.size());
            for (size_t o = 0; o < templates_[i].botOwners.size() && r.ok; ++o)
                readOwner(templates_[i].botOwners[o]);
        }
    if (!r.ok || r.p != r.end || mapActors_.size() > world_.Actors().size() ||
        int(templates_.size()) != int(world_.templateNames_.size()) || localPlayer_ >= int(players_.size()))
    {
        snprintf(err, errLen, "script entry inconsistent with the world");
        return false;
    }

    // ScriptContext: a fresh runtime, then everything but the safe globals removed.
    // shortcut: no MemoryConstrainedLuaRuntime limits (50 MB, 1,000,000 instructions per call: Eluant's
    // instruction-counting wrapper); a script that hits them in OpenRA ends the game there, not here.
    // Triggers OnKilled / OnAllKilled / OnDamaged / OnProduction / footprint and the actor activity
    // members beyond Hunt are not bound yet (01a/01b call none of them): add with their missions.
    L_ = luaL_newstate();
    if (!L_)
    {
        snprintf(err, errLen, "lua: out of memory");
        return false;
    }
    lua_State* L = L_;
    static const luaL_Reg kLibs[] = {
        { "", luaopen_base }, { LUA_TABLIBNAME, luaopen_table }, { LUA_STRLIBNAME, luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math }, { NULL, NULL }
    };
    for (const luaL_Reg* lib = kLibs; lib->func; ++lib)
    {
        lua_pushcfunction(L, lib->func);
        lua_pushstring(L, lib->name);
        lua_call(L, 1, 0);
    }
    static const char* const kAllowed[] = { "ipairs", "next", "pairs", "pcall", "select", "tonumber", "tostring",
                                            "type", "unpack", "xpcall", "math", "string", "table", NULL };
    std::vector<std::string> remove;
    lua_pushnil(L);
    while (lua_next(L, LUA_GLOBALSINDEX) != 0)
    {
        lua_pop(L, 1);
        bool keep = false;
        if (lua_type(L, -1) == LUA_TSTRING)
            for (int i = 0; kAllowed[i]; ++i)
                if (strcmp(lua_tostring(L, -1), kAllowed[i]) == 0)
                    keep = true;
        if (!keep && lua_type(L, -1) == LUA_TSTRING)
            remove.push_back(lua_tostring(L, -1));
    }
    for (size_t i = 0; i < remove.size(); ++i)
    {
        lua_pushnil(L);
        lua_setglobal(L, remove[i].c_str());
    }
    lua_getglobal(L, "math");
    lua_pushnil(L);
    lua_setfield(L, -2, "random"); // not desync safe
    lua_pushnil(L);
    lua_setfield(L, -2, "randomseed");
    lua_pop(L, 1);

    lua_pushstring(L, "");
    lua_setglobal(L, "EngineDir");
    lua_pushcfunction(L, FatalErrorFn);
    lua_setglobal(L, "FatalError");
    lua_pushinteger(L, 1000000);
    lua_setglobal(L, "MaxUserScriptInstructions");
    lua_pushcfunction(L, Print);
    lua_setglobal(L, "print");

    Metatable(L, this, kActorMeta, ActorIndex, RefEq);
    luaL_getmetatable(L, kActorMeta);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, ActorNewIndex, 1);
    lua_setfield(L, -2, "__newindex");
    lua_pop(L, 1);
    Metatable(L, this, kPlayerMeta, PlayerIndex, RefEq);
    luaL_getmetatable(L, kPlayerMeta);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, PlayerNewIndex, 1);
    lua_setfield(L, -2, "__newindex");
    lua_pop(L, 1);
    luaL_newmetatable(L, kWPosMeta);
    lua_pushcfunction(L, WPosIndex);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, WPosEq);
    lua_setfield(L, -2, "__eq");
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, WPosAdd, 1);
    lua_setfield(L, -2, "__add");
    lua_pop(L, 1);
    luaL_newmetatable(L, kWVecMeta);
    lua_pop(L, 1);
    luaL_newmetatable(L, kWDistMeta);
    lua_pushcfunction(L, WDistIndex);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, WDistEq);
    lua_setfield(L, -2, "__eq");
    lua_pop(L, 1);
    luaL_newmetatable(L, kCVecMeta);
    lua_pop(L, 1);
    luaL_newmetatable(L, kCPosMeta);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, CPosAdd, 1);
    lua_setfield(L, -2, "__add");
    lua_pushcfunction(L, CPosIndex);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, CPosEq);
    lua_setfield(L, -2, "__eq");
    lua_pushcfunction(L, CPosToString);
    lua_setfield(L, -2, "__tostring");
    lua_pop(L, 1);

    // The global tables (ScriptGlobal bindings).
    lua_newtable(L);
    Field(L, this, "AfterDelay", TriggerAfterDelay);
    Field(L, this, "OnIdle", TriggerOnIdle);
    Field(L, this, "OnDamaged", TriggerOnDamaged);
    Field(L, this, "OnKilled", TriggerOnKilled);
    Field(L, this, "OnAnyKilled", TriggerOnAnyKilled);
    Field(L, this, "OnKilledOrCaptured", TriggerOnKilledOrCaptured);
    Field(L, this, "OnProduction", TriggerOnProduction);
    Field(L, this, "OnAnyProduction", TriggerOnAnyProduction);
    Field(L, this, "OnAllKilled", TriggerOnAllKilled);
    Field(L, this, "OnAllKilledOrCaptured", TriggerOnAllKilledOrCaptured);
    Field(L, this, "ClearAll", TriggerClearAll);
    Field(L, this, "OnAddedToWorld", TriggerOnAddedToWorld);
    Field(L, this, "OnRemovedFromWorld", TriggerOnRemovedFromWorld);
    Field(L, this, "OnAllRemovedFromWorld", TriggerOnAllRemovedFromWorld);
    Field(L, this, "OnPlayerWon", TriggerOnPlayerWon);
    Field(L, this, "OnPlayerLost", TriggerOnPlayerLost);
    Field(L, this, "OnObjectiveAdded", TriggerOnObjectiveAdded);
    Field(L, this, "OnObjectiveCompleted", TriggerOnObjectiveCompleted);
    Field(L, this, "OnObjectiveFailed", TriggerOnObjectiveFailed);
    Field(L, this, "OnBuildingPlaced", TriggerOnBuildingPlaced);
    Field(L, this, "OnEnteredProximityTrigger", TriggerOnEnteredProximityTrigger);
    Field(L, this, "OnExitedProximityTrigger", TriggerOnExitedProximityTrigger);
    Field(L, this, "RemoveProximityTrigger", TriggerRemoveProximityTrigger);
    Field(L, this, "OnEnteredFootprint", TriggerOnEnteredFootprint);
    Field(L, this, "OnExitedFootprint", TriggerOnExitedFootprint);
    Field(L, this, "RemoveFootprintTrigger", TriggerRemoveFootprintTrigger);
    Field(L, this, "OnCapture", TriggerOnCapture);
    lua_setglobal(L, "Trigger");

    lua_newtable(L);
    Field(L, this, "Create", ActorCreate);
    Field(L, this, "Cost", ActorCost);
    lua_setglobal(L, "Actor");

    lua_newtable(L);
    Field(L, this, "New", BeaconNew);
    lua_setglobal(L, "Beacon");

    lua_newtable(L);
    Field(L, this, "New", WVecNew);
    lua_setglobal(L, "WVec");

    lua_newtable(L);
    Field(L, this, "DisplayMessage", MediaDisplayMessage);
    Field(L, this, "DisplayMessageToPlayer", MediaDisplayMessageToPlayer);
    Field(L, this, "PlaySpeechNotification", MediaPlaySpeechNotification);
    Field(L, this, "PlaySoundNotification", MediaIgnored);
    Field(L, this, "PlaySound", MediaIgnored);
    lua_setglobal(L, "Media");

    lua_newtable(L);
    Field(L, this, "SetMissionText", UserInterfaceSetMissionText);
    Field(L, this, "GetFluentMessage", UserInterfaceGetFluentMessage);
    lua_setglobal(L, "UserInterface");

    lua_newtable(L);
    Field(L, this, "Reinforce", ReinforcementsReinforce);
    Field(L, this, "ReinforceWithTransport", ReinforcementsReinforceWithTransport);
    lua_setglobal(L, "Reinforcements");

    lua_newtable(L);
    Field(L, this, "Do", UtilsDo);
    Field(L, this, "Any", UtilsAny);
    Field(L, this, "All", UtilsAll);
    Field(L, this, "Where", UtilsWhere);
    Field(L, this, "Concat", UtilsConcat);
    Field(L, this, "Random", UtilsRandom);
    Field(L, this, "RandomInteger", UtilsRandomInteger);
    Field(L, this, "Shuffle", UtilsShuffle);
    Field(L, this, "FormatTime", UtilsFormatTime);
    lua_setglobal(L, "Utils");

    lua_newtable(L);
    Field(L, this, "Seconds", DateTimeSeconds);
    Field(L, this, "Minutes", DateTimeMinutes);
    lua_newtable(L);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, DateTimeIndex, 1);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "DateTime");

    lua_newtable(L);
    Field(L, this, "New", CPosNew);
    lua_setglobal(L, "CPos");
    lua_newtable(L);
    Field(L, this, "New", CVecNew);
    lua_setglobal(L, "CVec");
    lua_newtable(L);
    Field(L, this, "FromHex", ColorFromHex);
    lua_setglobal(L, "HSLColor");
    lua_newtable(L);
    Field(L, this, "New", WPosNew);
    lua_setglobal(L, "WPos");
    lua_newtable(L);
    Field(L, this, "FromCells", WDistFromCells);
    Field(L, this, "New", WDistNew);
    lua_setglobal(L, "WDist");
    lua_newtable(L);
    lua_newtable(L);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, CameraIndex, 1);
    lua_setfield(L, -2, "__index");
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, CameraNewIndex, 1);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "Camera");

    lua_newtable(L);
    Field(L, this, "ActorsInCircle", MapActorsInCircle);
    Field(L, this, "TerrainType", MapTerrainType);
    Field(L, this, "ClosestEdgeCell", MapClosestEdgeCell);
    Field(L, this, "CenterOfCell", MapCenterOfCell);
    Field(L, this, "LobbyOptionOrDefault", MapLobbyOptionOrDefault);
    Field(L, this, "LobbyOption", MapLobbyOptionOnly);
    lua_newtable(L);
    lua_pushlightuserdata(L, this);
    lua_pushcclosure(L, MapIndex, 1);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "Map");

    lua_newtable(L);
    Field(L, this, "GetPlayer", PlayerGetPlayer);
    lua_setglobal(L, "Player");

    // MapGlobal: the map's named actors become globals.
    for (size_t i = 0; i < mapActors_.size(); ++i)
    {
        const SimActor& a = world_.Actors()[i];
        if (a.name.empty())
            continue;
        lua_getglobal(L, a.name.c_str());
        const bool taken = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (taken)
        {
            snprintf(err, errLen, "The global name '%s' is reserved, and may not be used by a map actor", a.name.c_str());
            return false;
        }
        PushActor(L, int(i));
        lua_setglobal(L, a.name.c_str());
    }

    for (size_t i = 0; i < scripts.size(); ++i)
    {
        if (luaL_loadbuffer(L, scripts[i].second.data(), scripts[i].second.size(), scripts[i].first.c_str()) != 0 ||
            !Call(0))
        {
            if (!fatal_)
                Fatal(lua_tostring(L, -1));
            snprintf(err, errLen, "%s", error_.c_str());
            return false;
        }
    }

    lua_getglobal(L, "Tick");
    if (lua_isfunction(L, -1))
        tickRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
    else
        lua_pop(L, 1);

    // ScriptContext.WorldLoaded
    lua_getglobal(L, "WorldLoaded");
    if (lua_isfunction(L, -1))
        Call(0);
    else
        lua_pop(L, 1);
    if (fatal_)
        snprintf(err, errLen, "%s", error_.c_str());
    return !fatal_;
}

// LuaScript.Tick -> ScriptContext.Tick
void MissionScript::Tick()
{
    if (fatal_ || tickRef_ == LUA_NOREF)
        return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, tickRef_);
    Call(0);
}

// One of the script's effects in the effect pass (SimWorld::TickEffectPass: World.effects order).
void MissionScript::TickEffect(size_t i)
{
    Effect& e = effects_[i];
    if (e.removed)
        return;
    if (!e.spawn)
    {
        // DelayedAction.Tick: if (--delay <= 0) world.AddFrameEndTask(w => { w.Remove(this); a(); })
        if (--e.delay <= 0)
        {
            e.removed = true; // removed at that frame end; it does not tick again before
            Task t;
            t.kind = 1;
            t.effect = e;
            QueueTask(t);
        }
        return;
    }

    // SpawnActorEffect.Tick
    if (e.delay-- > 0)
        return;
    e.removed = true; // world.AddFrameEndTask(w => w.Remove(this))
    const int actor = e.actor;
    const std::vector<CPos> path = e.path;
    const int func = e.func;
    world_.AddToWorld(actor); // world.Add(actor) (may run Lua: effects_ may grow; `e` is not used after)
    SimActor& a = world_.ActorAt(actor);
    if (a.mobileType >= 0)
        for (size_t j = 0; j < path.size(); ++j) // actor.QueueActivity(move.MoveTo(path[j], 2))
            world_.QueueActivity(a, true, world_.Own(a, new MoveActivity2(path[j], 2, false)));
    if (func >= 0)
        world_.QueueActivity(a, true, world_.Own(a, new CallFuncActivity(func)));
}

void MissionScript::CompactEffects()
{
    size_t keep = 0;
    for (size_t i = 0; i < effects_.size(); ++i)
        if (!effects_[i].removed)
            effects_[keep++] = effects_[i];
    effects_.resize(keep);
}

void MissionScript::RunTask(int task)
{
    const Task t = tasks_[size_t(task)];
    if (t.kind == 0)
    {
        effects_.push_back(t.effect); // World.Add(effect)
        effects_.back().seq = world_.NextEffectSeq();
    }
    else if (t.kind == 2)
        ClearActorTriggers(t.effect.actor); // ScriptTriggers.Clear's frame end tasks (ClearAll)
    else if (!fatal_)
    {
        // DelayedAction's DoCall: f.Call(); the reference is released afterwards
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.effect.func);
        Call(0);
        luaL_unref(L_, LUA_REGISTRYINDEX, t.effect.func);
    }
    if (++tasksDone_ == tasks_.size())
    {
        tasks_.clear(); // every queued task runs in the same frame end
        tasksDone_ = 0;
    }
}

void MissionScript::RunActorTriggers(int actor, int kind)
{
    if (fatal_ || actorTriggers_.size() <= size_t(actor))
        return;
    const size_t n = actorTriggers_[size_t(actor)].size();
    for (size_t i = 0; i < n && !fatal_; ++i)
    {
        const Trig t = actorTriggers_[size_t(actor)][i];
        if (t.kind != kind)
            continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.self);
        Call(1); // f.Function.Call(f.Self)
    }
}

void MissionScript::RunPlayerTriggers(int player, int kind, bool withId, int id)
{
    if (fatal_)
        return;
    const size_t n = players_[size_t(player)].triggers.size();
    for (size_t i = 0; i < n && !fatal_; ++i)
    {
        const Trig t = players_[size_t(player)].triggers[i];
        if (t.kind != kind)
            continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
        PushPlayer(L_, player); // player.ToLuaValue
        if (withId)
            lua_pushinteger(L_, id);
        Call(withId ? 2 : 1);
    }
}

void MissionScript::OnIdle(int actor) { RunActorTriggers(actor, T_IDLE); }

void MissionScript::AddScriptActorToWorld(int idx) { world_.AddToWorld(idx); }

// A proximity trigger's callback func(a, id) (TriggerGlobal: InvokeEntry / InvokeExit; errors are fatal).
void MissionScript::ProximityCallback(int ref, int actor, int id)
{
    if (fatal_)
        return;
    lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
    PushActor(L_, actor);
    lua_pushinteger(L_, id);
    Call(2);
}

// PlaceBuilding.ResolveOrder: the player actor's INotifyBuildingPlaced (ScriptTriggers.BuildingPlaced:
// func(self.Owner, building)). The producer's (the conyard's) own triggers: none can be registered.
void MissionScript::OnBuildingPlaced(int player, int building)
{
    if (fatal_)
        return;
    const size_t n = players_[size_t(player)].triggers.size();
    for (size_t i = 0; i < n && !fatal_; ++i)
    {
        const Trig t = players_[size_t(player)].triggers[i];
        if (t.kind != T_BUILDING_PLACED)
            continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
        PushPlayer(L_, player);
        PushActor(L_, building);
        Call(2);
    }
}

void MissionScript::ClearActorTriggers(int actor)
{
    if (actorTriggers_.size() <= size_t(actor))
        return;
    std::vector<Trig>& t = actorTriggers_[size_t(actor)];
    for (size_t i = 0; i < t.size(); ++i)
    {
        luaL_unref(L_, LUA_REGISTRYINDEX, t[i].func);
        luaL_unref(L_, LUA_REGISTRYINDEX, t[i].self);
    }
    t.clear();
}

// ScriptTriggers.Damaged: f(self, attacker, damage)
void MissionScript::OnDamaged(int actor, int attacker, int damage)
{
    if (fatal_ || actorTriggers_.size() <= size_t(actor))
        return;
    const size_t n = actorTriggers_[size_t(actor)].size();
    for (size_t i = 0; i < n && !fatal_; ++i)
    {
        const Trig t = actorTriggers_[size_t(actor)][i];
        if (t.kind != T_DAMAGED)
            continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.self);
        PushActor(L_, attacker);
        lua_pushinteger(L_, damage);
        Call(3);
    }
}

// ScriptTriggers.Killed: f(self, killer), then OnKilledInternal (Trigger.OnAllKilled[OrCaptured] groups,
// in subscription order).
void MissionScript::OnKilled(int actor, int attacker)
{
    if (actorTriggers_.size() > size_t(actor))
    {
        const size_t n = actorTriggers_[size_t(actor)].size();
        for (size_t i = 0; i < n && !fatal_; ++i)
        {
            const Trig t = actorTriggers_[size_t(actor)][i];
            if (t.kind != T_KILLED)
                continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.self);
            PushActor(L_, attacker);
            Call(2);
        }
    }
    if (fatal_)
        return; // a failing callback returns before the internal ones
    if (killedGroups_.size() <= size_t(actor))
        return;
    const std::vector<int> subs = killedGroups_[size_t(actor)];
    for (size_t k = 0; k < subs.size(); ++k)
    {
        KillGroup& g = killGroups_[size_t(subs[k])];
        if (g.mode == 1)
        {
            // OnAnyKilled f(killed) / OnKilledOrCaptured f(): the first event only
            if (!g.done && !fatal_)
            {
                lua_rawgeti(L_, LUA_REGISTRYINDEX, g.func);
                if (!g.orCaptured)
                    PushActor(L_, actor);
                Call(g.orCaptured ? 0 : 1);
                g.done = true;
            }
            continue;
        }
        bool removed = false;
        for (size_t i = 0; i < g.group.size() && !removed; ++i)
            if (g.group[i] == actor)
            {
                g.group.erase(g.group.begin() + long(i));
                removed = true;
            }
        if (!removed && g.orCaptured)
            continue;
        if (g.group.empty() && !g.done && !fatal_)
        {
            g.done = true; // the function is disposed after its call
            lua_rawgeti(L_, LUA_REGISTRYINDEX, g.func);
            Call(0);
        }
    }
}

// ScriptTriggers.OnCapture (INotifyCapture): f(self, captor, oldOwner, newOwner) per OnCapture trigger (a failing one
// returns), then OnCapturedInternal (Trigger.OnAllKilledOrCaptured groups, in subscription order).
void MissionScript::OnCaptured(int actor, int captor, int oldOwner, int newOwner)
{
    if (actorTriggers_.size() > size_t(actor))
    {
        const size_t n = actorTriggers_[size_t(actor)].size();
        for (size_t i = 0; i < n && i < actorTriggers_[size_t(actor)].size() && !fatal_; ++i)
        {
            const Trig t = actorTriggers_[size_t(actor)][i];
            if (t.kind != T_CAPTURE)
                continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.self);
            PushActor(L_, captor);
            PushPlayer(L_, oldOwner);
            PushPlayer(L_, newOwner);
            Call(4);
        }
    }
    if (fatal_ || killedGroups_.size() <= size_t(actor))
        return;
    const std::vector<int> subs = killedGroups_[size_t(actor)];
    for (size_t k = 0; k < subs.size(); ++k)
    {
        KillGroup& g = killGroups_[size_t(subs[k])];
        if (!g.orCaptured)
            continue; // Trigger.OnAllKilled / OnAnyKilled subscribe OnKilledInternal only
        if (g.mode == 1)
        {
            if (!g.done && !fatal_) // OnKilledOrCaptured
            {
                lua_rawgeti(L_, LUA_REGISTRYINDEX, g.func);
                Call(0);
                g.done = true;
            }
            continue;
        }
        bool removed = false;
        for (size_t i = 0; i < g.group.size() && !removed; ++i)
            if (g.group[i] == actor)
            {
                g.group.erase(g.group.begin() + long(i));
                removed = true;
            }
        if (!removed)
            continue;
        if (g.group.empty() && !g.done && !fatal_)
        {
            g.done = true;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, g.func);
            Call(0);
        }
    }
}

void MissionScript::OnDisposing(int actor) { ClearActorTriggers(actor); }

// UpdatesPlayerStatistics.Killed (before GivesExperience and ScriptTriggers in the trait order): while the owner's
// WinState is Undefined, a unit killed by another actor (a player actor too) adds to the owner's UnitsDead.
void MissionScript::CountKill(int victim, int attacker)
{
    const SimActor& v = world_.Actors()[size_t(victim)];
    if (!(Flags(victim) & F_UNITSTATS) || attacker == victim || attacker == -1 || v.ownerIndex < 0 ||
        WinState(v.ownerIndex) != WIN_UNDEFINED)
        return;
    if (unitsDead_.size() <= size_t(v.ownerIndex))
        unitsDead_.resize(size_t(v.ownerIndex) + 1, 0);
    unitsDead_[size_t(v.ownerIndex)]++;
}

// Production.DoProduction's notifications (see mission.h).
void MissionScript::OnProduced(int factory, int unit, const char* queueType, int producer)
{
    if (fatal_)
        return;
    // the factory's INotifyProduction (when it is not dead): ScriptTriggers.UnitProduced
    if (factory >= 0 && actorTriggers_.size() > size_t(factory))
    {
        const size_t n = actorTriggers_[size_t(factory)].size();
        for (size_t i = 0; i < n && !fatal_; ++i)
        {
            const Trig t = actorTriggers_[size_t(factory)][i];
            if (t.kind != T_PRODUCTION)
                continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
            lua_rawgeti(L_, LUA_REGISTRYINDEX, t.self);
            PushActor(L_, unit);
            Call(2);
        }
    }
    // INotifyOtherProduction: the world actor's ScriptTriggers (OnAnyProduction) ...
    for (size_t i = 0, n = worldTriggers_.size(); i < n && !fatal_; ++i)
    {
        const Trig t = worldTriggers_[i];
        if (t.kind != T_OTHER_PRODUCTION)
            continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, t.func);
        PushActor(L_, producer);
        PushActor(L_, unit);
        lua_pushstring(L_, queueType);
        Call(3);
    }
    // ... then the player actors' (ClassicProductionQueueProperties' GlobalProductionHandler: the
    // factory's owner, the unit's first Buildable queue).
    const int owner = world_.Actors()[size_t(producer)].ownerIndex;
    for (size_t h = 0; h < buildHandlers_.size() && !fatal_; ++h)
    {
        BuildHandler& b = buildHandlers_[h];
        if (b.player != owner)
            continue;
        // shortcut: matched by the production type; OpenRA uses the unit's first Buildable queue (equal for
        // queue-produced units; actor.Produce passes none: no player.Build handler waits for those here).
        bool match = false;
        for (size_t q = 0; q < b.queues.size() && queueType; ++q)
            match |= b.queues[q] == queueType;
        if (!match)
            continue;
        b.squad.push_back(unit);
        if (int(b.squad.size()) < b.squadSize)
            break;
        const BuildHandler done = b;
        buildHandlers_.erase(buildHandlers_.begin() + long(h)); // productionHandlers.Remove(q)
        lua_rawgeti(L_, LUA_REGISTRYINDEX, done.func);
        lua_newtable(L_);
        int k = 0;
        for (size_t i = 0; i < done.squad.size(); ++i)
            if (!IsDead(world_.Actors()[size_t(done.squad[i])]))
            {
                PushActor(L_, done.squad[i]);
                lua_rawseti(L_, -2, ++k);
            }
        Call(1);
        luaL_unref(L_, LUA_REGISTRYINDEX, done.func);
        break;
    }
}

void MissionScript::CallLuaFunc(int ref)
{
    if (!fatal_)
    {
        lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
        Call(0);
    }
    luaL_unref(L_, LUA_REGISTRYINDEX, ref);
}

void MissionScript::ReleaseRef(int ref) { luaL_unref(L_, LUA_REGISTRYINDEX, ref); }

void MissionScript::OnAddedToWorld(int actor)
{
    RunActorTriggers(actor, T_ADDED);
    // OnAddedInternal: Trigger.OnAllRemovedFromWorld's OnMemberAdded
    if (removedGroups_.size() <= size_t(actor))
        return;
    for (size_t k = 0; k < removedGroups_[size_t(actor)].size(); ++k)
    {
        Group& g = groups_[size_t(removedGroups_[size_t(actor)][k])];
        bool inGroup = false;
        for (size_t i = 0; i < g.group.size(); ++i)
            inGroup |= g.group[i] == actor;
        if (!inGroup)
            g.group.push_back(actor); // only members of `actors` subscribed
    }
}

void MissionScript::OnRemovedFromWorld(int actor)
{
    RunActorTriggers(actor, T_REMOVED);
    // OnRemovedInternal: Trigger.OnAllRemovedFromWorld's OnMemberRemoved
    if (removedGroups_.size() <= size_t(actor))
        return;
    for (size_t k = 0; k < removedGroups_[size_t(actor)].size(); ++k)
    {
        const int gi = removedGroups_[size_t(actor)][k];
        std::vector<int>& group = groups_[size_t(gi)].group;
        bool removed = false;
        for (size_t i = 0; i < group.size() && !removed; ++i)
            if (group[i] == actor)
            {
                group.erase(group.begin() + long(i));
                removed = true;
            }
        if (removed && group.empty() && !fatal_)
        {
            lua_rawgeti(L_, LUA_REGISTRYINDEX, groups_[size_t(gi)].func);
            Call(0);
        }
    }
}

void MissionScript::CallFunc(int ref, int actor)
{
    if (!fatal_)
    {
        lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
        PushActor(L_, actor);
        Call(1); // af.Call(actor)
    }
    luaL_unref(L_, LUA_REGISTRYINDEX, ref); // using (af)
}

// ---- MissionObjectives.cs (Cooperative false; the d2k campaign's EarlyGameOver)

void MissionScript::MarkCompleted(int player, int id)
{
    std::vector<ScriptObjective>& obj = players_[size_t(player)].objectives;
    if (id >= int(obj.size()) || obj[size_t(id)].state != ScriptObjective::INCOMPLETE)
        return;
    obj[size_t(id)].state = ScriptObjective::COMPLETED;
    RunPlayerTriggers(player, T_OBJ_COMPLETED, true, id); // INotifyObjectivesUpdated: ScriptTriggers

    bool all = true;
    for (size_t i = 0; i < obj.size(); ++i)
        if (obj[i].required && obj[i].state != ScriptObjective::COMPLETED)
            all = false;
    if (obj[size_t(id)].required && all)
    {
        PlayerWon(player);
        CheckIfGameIsOver();
    }
}

void MissionScript::MarkFailed(int player, int id)
{
    std::vector<ScriptObjective>& obj = players_[size_t(player)].objectives;
    if (id >= int(obj.size()) || obj[size_t(id)].state == ScriptObjective::FAILED)
        return;
    obj[size_t(id)].state = ScriptObjective::FAILED;
    RunPlayerTriggers(player, T_OBJ_FAILED, true, id);
    if (obj[size_t(id)].required)
    {
        PlayerLost(player);
        CheckIfGameIsOver();
    }
}

// The player actor's INotifyWinStateChanged.OnPlayerWon, in trait order: ScriptTriggers,
// MissionObjectives (PlayerStatistics: no simulation effect).
void MissionScript::PlayerWon(int player)
{
    RunPlayerTriggers(player, T_PLAYER_WON, false, 0);
    players_[size_t(player)].winState = WIN_WON;
    if (earlyGameOver_)
        for (size_t p = 0; p < players_.size(); ++p)
            if (!players_[p].nonCombatant && world_.Relationship(player, int(p)) == 1)
            {
                // ForceDefeat
                for (size_t id = 0; id < players_[p].objectives.size(); ++id)
                    if (players_[p].objectives[id].state == ScriptObjective::INCOMPLETE)
                        MarkFailed(int(p), int(id));
            }
    CheckIfGameIsOver();
}

void MissionScript::PlayerLost(int player)
{
    RunPlayerTriggers(player, T_PLAYER_LOST, false, 0);
    players_[size_t(player)].winState = WIN_LOST;
    if (earlyGameOver_)
        for (size_t p = 0; p < players_.size(); ++p)
            if (!players_[p].nonCombatant && world_.Relationship(player, int(p)) == 1)
                players_[p].winState = WIN_WON; // no notifications (C#)
    CheckIfGameIsOver();
}

void MissionScript::CheckIfGameIsOver()
{
    bool over = true;
    for (size_t p = 0; p < players_.size(); ++p)
        if (!(players_[p].nonCombatant || players_[p].winState != WIN_UNDEFINED || !players_[p].hasObjectives))
            over = false;
    gameOver_ |= over;
}

void MissionScript::WriteTrace(FILE* f) const
{
    for (; tracedMessages_ < messages_.size(); ++tracedMessages_)
        fprintf(f, "M %s: %s\n", messages_[tracedMessages_].prefix.c_str(), messages_[tracedMessages_].text.c_str());
    for (; tracedSpeech_ < speech_.size(); ++tracedSpeech_)
    {
        const ScriptSpeech& s = speech_[tracedSpeech_];
        fprintf(f, "N %s %s\n", s.player >= 0 ? players_[size_t(s.player)].name.c_str() : "-", s.notification.c_str());
    }
    if (missionText_ != tracedText_)
    {
        tracedText_ = missionText_;
        fprintf(f, "X %s\n", missionText_.c_str());
    }
    static const char* const kWin[] = { "Undefined", "Won", "Lost" };
    static const char* const kState[] = { "Incomplete", "Completed", "Failed" };
    for (size_t p = 0; p < players_.size(); ++p)
    {
        const PlayerState& ps = players_[p];
        if (!ps.hasObjectives)
            continue;
        fprintf(f, "W %s %s\n", ps.name.c_str(), kWin[ps.winState]);
        for (size_t i = 0; i < ps.objectives.size(); ++i)
            fprintf(f, "O %s %d %s %d %s\n", ps.name.c_str(), int(i), ps.objectives[i].type.c_str(),
                    ps.objectives[i].required ? 1 : 0, kState[ps.objectives[i].state]);
    }
}

// ------------------------------------------------------------------ SimWorld's script side

bool SimWorld::StartScript(const PackFile& pack, char* err, size_t errLen)
{
    delete script_;
    script_ = new MissionScript(*this);
    ReserveScriptActors();
    return script_->Load(pack, err, errLen);
}

void SimWorld::ReserveScriptActors()
{
    // Lua bindings create actors while callers hold Actor references: keep spare capacity (see
    // ReinforcementsReinforce). Called where no reference is held (StartScript, the start of Tick).
    const size_t spare = 64;
    if (actors_.capacity() < actors_.size() + spare)
        actors_.reserve(actors_.size() + 4 * spare);
    if (combat_.capacity() < combat_.size() + spare)
        combat_.reserve(combat_.size() + 4 * spare);
}

void SimWorld::ScriptCallLuaFunc(int ref)
{
    if (script_)
        script_->CallLuaFunc(ref);
}

void SimWorld::ScriptReleaseRef(int ref)
{
    if (script_)
        script_->ReleaseRef(ref);
}

void SimWorld::ScriptCallFunc(int ref, Actor& a)
{
    if (script_)
        script_->CallFunc(ref, a.index);
}

bool SimWorld::IssueAttackMoveAt(int index, CPos cell)
{
    if (index < 0 || index >= int(actors_.size()) || !script_)
        return false;
    Actor& a = actors_[size_t(index)];
    if (!(script_->Flags(index) & MissionScript::F_ATTACKMOVE) || a.mobileType < 0 || !a.inWorld)
        return false;
    // Map.Clamp: orders target the map; MoveIntoShroud is true (PackBuilder refuses otherwise)
    const CPos target = NearestMoveableCell(a, cell);
    QueueActivity(a, false, Own(a, new AttackMoveActivity(*this, a, target, 8, false)));
    return true;
}

bool SimWorld::HasAttackMove(const Actor& a) const
{
    const int f = script_ ? script_->Flags(a.index) : 0;
    return (f & MissionScript::F_ATTACKMOVE) && (f & MissionScript::F_AUTOTARGET);
}

// Hunt's targets (Hunt.cs): ActorsHavingTrait<Huntable> (ActorID order) that are not self, alive, in
// the world, hostile (a.AppearsHostileTo(self)), targetable by self (an enabled Targetable) and valid
// for one of self's weapons; then ClosestToWithPathFrom(self): reachable from self's cell over terrain
// (the locomotor's BlockedByActor.None path finder) and the first nearest by CenterPosition.
int SimWorld::HuntTarget(Actor& self)
{
    const Weapon* w = ActorWeapon(self);
    if (!w || self.mobileType < 0 || !script_)
        return -1;
    const HierarchicalPathFinder* hpf = locomotors_[size_t(mobileTypes_[size_t(self.mobileType)].locomotor)].hpfNone;
    const CPos source = CellContaining(self.pos);
    int best = -1;
    int64_t bestDistance = 0;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (int(i) == self.index || !a.inWorld || a.isDead || !(script_->Flags(int(i)) & MissionScript::F_HUNTABLE))
            continue;
        if (Relationship(a.ownerIndex, self.ownerIndex) != 1 || !TargetValidFor(ActorTarget(int(i)), self.index)) // IsTargetableBy (cloak)
            continue;
        if (!HasAnyValidWeapons(self, ActorTarget(int(i)), false))
            continue;
        if (!hpf || !hpf->PathExists(source, CellContaining(a.pos)))
            continue;
        const int64_t d = WPos::Diff(a.pos, self.pos).LengthSquared();
        if (best < 0 || d < bestDistance)
        {
            best = int(i);
            bestDistance = d;
        }
    }
    return best;
}

} // namespace openra_port
