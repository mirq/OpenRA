// script/mission.h -- the map's mission script (plan P7): OpenRA's Lua scripting run unchanged in the
// native world, with the part of OpenRA's script API the d2k missions call implemented in C++.
//
// The scripts, the fluent messages they can name, the lobby options and the script-visible traits
// come from the mission pack's "script" entry (PackBuilder D2kScript.cs). Lua 5.1.5 (third_party,
// the version OpenRA's Eluant embeds) allocates through the C library's realloc / free: the engine's
// malloc (OpenCMR2's amiga_malloc on WarpOS).
//
// C# references (each binding cites its member):
//   OpenRA.Game/Scripting/ScriptContext.cs (sandbox, globals, WorldLoaded / Tick),
//   OpenRA.Mods.Common/Scripting/LuaScript.cs, ScriptTriggers.cs,
//   OpenRA.Mods.Common/Scripting/Global/{Trigger,Media,UserInterface,Reinforcements,Utils,DateTime,
//   Map,Player}Global.cs, Properties/{General,Combat,Resource,Power,Player,MissionObjective}Properties.cs,
//   OpenRA.Mods.Common/Traits/Player/MissionObjectives.cs, OpenRA.Game/Effects/DelayedAction.cs,
//   OpenRA.Mods.Common/Effects/SpawnActorEffect.cs.
#ifndef OPENRA_NATIVE_SCRIPT_MISSION_H
#define OPENRA_NATIVE_SCRIPT_MISSION_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>

#include "../engine/wmath.h"

struct lua_State;

namespace openra_port {

class PackFile;
class SimWorld;

// Media.DisplayMessage: one chat line (TextNotificationsManager.AddMissionLine).
struct ScriptMessage
{
    int tick;           // SimWorld::WorldTick() when it was displayed (0: WorldLoaded)
    std::string prefix; // e.g. "Mentat", "New Primary Objective"
    std::string text;
};

// Media.PlaySpeechNotification (notifications.yaml "Speech"): the UI plays it for the local player.
struct ScriptSpeech
{
    int tick;
    int player;         // -1: none given
    std::string notification; // e.g. "Reinforce", "Win", "Lose"
};

// MissionObjectives.MissionObjective
struct ScriptObjective
{
    enum { INCOMPLETE = 0, COMPLETED = 1, FAILED = 2 };
    std::string description, type;
    bool required;
    int state;
};

class MissionScript
{
public:
    enum { WIN_UNDEFINED = 0, WIN_WON = 1, WIN_LOST = 2 }; // Player.WinState

    explicit MissionScript(SimWorld& world);
    ~MissionScript();

    // LuaScript.WorldLoaded: reads the "script" entry, builds the sandbox, runs the scripts in
    // order and calls WorldLoaded(). False if the entry is missing or broken, or a script failed.
    bool Load(const PackFile& pack, char* err, size_t errLen);

    // ---- read by the game UI
    int LocalPlayer() const { return localPlayer_; }        // World.LocalPlayer (index)
    const std::vector<ScriptMessage>& Messages() const { return messages_; } // every line so far
    const std::vector<ScriptSpeech>& Speech() const { return speech_; }       // every notification so far
    const std::string& MissionText() const { return missionText_; }           // UserInterface.SetMissionText
    // Camera.Position set by the script (CameraGlobal: Viewport.Center): the UI centres its view on
    // `cameraPos` when `cameraRequests` changed since it last looked (0: never set).
    int CameraRequests() const { return cameraRequests_; }
    WPos CameraPosition() const { return cameraPos_; }
    bool HasObjectives(int player) const { return players_[size_t(player)].hasObjectives; }
    const std::vector<ScriptObjective>& Objectives(int player) const { return players_[size_t(player)].objectives; }
    int WinState(int player) const { return players_[size_t(player)].winState; }
    // MissionObjectives.CheckIfGameIsOver found every player decided: OpenRA ends the game
    // GameOverDelay ms later (outside the simulation).
    bool GameOver() const { return gameOver_; }
    bool FatalError() const { return fatal_; }               // ScriptContext.FatalErrorOccurred
    const std::string& Error() const { return error_; }

    // ---- SimWorld's hooks (engine/simworld.cpp), in World.Tick's order
    void Tick();                       // LuaScript.Tick (the world actor's ITick)
    // DelayedAction / SpawnActorEffect in the effect pass (SimWorld ticks every effect in World.Add order)
    size_t EffectCount() const { return effects_.size(); }
    bool EffectLive(size_t i) const { return !effects_[i].removed; }
    uint32_t EffectSeq(size_t i) const { return effects_[i].seq; }
    void TickEffect(size_t i);
    void CompactEffects();
    void RunTask(int task);            // SimWorld::FT_SCRIPT
    void OnIdle(int actor);            // ScriptTriggers.TickIdle (first INotifyIdle of every actor)
    void ProximityCallback(int ref, int actor, int id); // a proximity trigger's func(a, id) (Atreides 04)
    void OnAddedToWorld(int actor);    // ScriptTriggers.AddedToWorld (first INotifyAddedToWorld)
    void OnRemovedFromWorld(int actor); // ScriptTriggers.RemovedFromWorld (first INotifyRemovedFromWorld)
    void CallFunc(int ref, int actor); // CallFunc activity (with the actor: Reinforce's actionFunc)
    void CallLuaFunc(int ref);         // CallLuaFunc activity (actor.CallFunc: no arguments)
    void ReleaseRef(int ref);          // a canceled CallLuaFunc disposes its function
    void OnDamaged(int actor, int attacker, int damage); // ScriptTriggers.Damaged (INotifyDamage)
    void OnKilled(int actor, int attacker);              // ScriptTriggers.Killed (INotifyKilled)
    void OnCaptured(int actor, int captor, int oldOwner, int newOwner); // ScriptTriggers.OnCapture (INotifyCapture)
    void OnDisposing(int actor);       // ScriptTriggers.Disposing: ClearAll
    // Production.DoProduction's frame end: the factory's INotifyProduction (ScriptTriggers.UnitProduced)
    // and every INotifyOtherProduction (the world's and players' ScriptTriggers, ClassicProductionQueue-
    // Properties' handlers of player.Build).
    // factory: -1 when it is dead (no INotifyProduction); producer: the factory either way.
    void OnProduced(int factory, int unit, const char* queueType, int producer);
    void OnBuildingPlaced(int player, int building); // PlaceBuilding's INotifyBuildingPlaced (player actor)
    int Flags(int actor) const;        // PackBuilder D2kScript flags of the actor's type
    // Trace lines "M", "N", "X", "W", "O" (native/tests/world/csharp/Program.cs WriteScript).
    void WriteTrace(FILE* f) const;

    enum { F_TRIGGERS = 1, F_HUNTABLE = 2, F_MUSTBEDESTROYED = 4, F_COMBAT = 8, F_AUTOTARGET = 16, F_ATTACKMOVE = 32,
           F_MOBILE = 64, F_HEALTH = 128, F_REPAIRABLE = 256, F_PRODUCTION = 512, F_UNITSTATS = 1024 };

    // Lua bindings (script/mission.cpp) reach the state through these.
    struct Trig
    {
        int kind, func, self; // registry references (self: the actor / player value)
    };
    struct Group // Trigger.OnAllRemovedFromWorld
    {
        std::vector<int> actors, group;
        int func;
    };
    struct KillGroup // Trigger.OnAllKilled / OnAllKilledOrCaptured / OnAnyKilled / OnKilledOrCaptured (OnKilledInternal)
    {
        std::vector<int> group;
        int func;
        bool orCaptured, done; // orCaptured: OnCapturedInternal subscribed too
        int mode;              // 0 all of the group, 1 any member (OnAnyKilled: f(killed); OnKilledOrCaptured: f())
    };
    struct BuildHandler // ClassicProductionQueueProperties.Build's ProductionHandler
    {
        int player;
        std::vector<std::string> queues;
        int func, squadSize;
        std::vector<int> squad;
    };
    struct Effect // DelayedAction / SpawnActorEffect
    {
        uint32_t seq; // World.Add order (SimWorld::NextEffectSeq)
        bool spawn, removed;
        int delay;
        int func;  // DelayedAction: the function; SpawnActorEffect: the CallFunc (-1: none)
        int actor;
        std::vector<CPos> path;
    };
    struct Task // a frame end task
    {
        int kind; // 0 add effect, 1 run a fired DelayedAction
        Effect effect;
    };
    struct PlayerState
    {
        std::string name;
        bool nonCombatant;
        bool hasObjectives;
        std::vector<ScriptObjective> objectives;
        int winState;
        std::vector<Trig> triggers; // the player actor's ScriptTriggers
    };
    struct OwnerAutoTarget // a template's AutoTarget under one owner (PackBuilder D2kScript)
    {
        bool present;
        int stance;
        std::vector<int> prioPriority, prioRelationships;
        std::vector<uint32_t> prioValid, prioInvalid;
        std::vector<uint8_t> prioAttackMoveOff;
    };
    struct ActorFlags
    {
        int flags;
        std::vector<OwnerAutoTarget> owners; // templates: per player
        std::vector<OwnerAutoTarget> botOwners; // skirmish packs: per player, as a bot slot sees it (Player.IsBot); empty otherwise
    };

    SimWorld& world_;
    lua_State* L_;
    bool fatal_;
    std::string error_;
    int tickRef_;
    int ticksPerSecond_;
    int localPlayer_;
    bool earlyGameOver_, gameOver_;
    std::vector<std::pair<std::string, std::string> > lobby_;
    std::vector<std::pair<std::string, std::string> > fluent_;
    std::vector<ActorFlags> mapActors_, templates_;
    std::map<std::string, int> costs_; // ActorGlobal.Cost: Valued.Cost per actor type (SCR4)
    std::vector<std::string> inertConditions_; // "type:condition" read only by render traits (SCR5)
    int conditionTokens_ = 0;
    std::vector<int> unitsDead_; // PlayerStatistics.UnitsDead per player (Player.UnitsLost)
    void CountKill(int victim, int attacker); // UpdatesPlayerStatistics.Killed
    std::vector<PlayerState> players_;
    std::vector<std::vector<Trig> > actorTriggers_;    // per actor index
    std::vector<std::vector<int> > removedGroups_;     // per actor index: OnAllRemovedFromWorld groups
    std::vector<Group> groups_;
    std::vector<KillGroup> killGroups_;
    std::vector<std::vector<int> > killedGroups_;      // per actor index: OnAllKilled groups (subscription order)
    std::vector<BuildHandler> buildHandlers_;
    std::vector<Trig> worldTriggers_;                  // the world actor's ScriptTriggers (OnAnyProduction)
    int cameraRequests_;
    WPos cameraPos_;
    std::vector<Effect> effects_;
    std::vector<Task> tasks_;
    size_t tasksDone_;
    std::vector<ScriptMessage> messages_;
    std::vector<ScriptSpeech> speech_;
    std::string missionText_;
    mutable size_t tracedMessages_, tracedSpeech_;
    mutable std::string tracedText_;

    // helpers used by the bindings
    int CreateScriptActor(const std::string& type, int owner, CPos location, int facing, const char** err);
    void AddScriptActorToWorld(int idx); // World.Add (Actor.Create(type, true, ...))
    bool ApplyOwnerAutoTarget(int actor);
    int PowerStateOf(int player) const;
    bool Call(int nargs);                 // pcall with nargs on the stack above the function; error -> fatal
    void Fatal(const char* what);
    void QueueTask(const Task& t);
    void AddObjectiveNotify(int player, int id);
    void MarkCompleted(int player, int id);
    void MarkFailed(int player, int id);
    void PlayerWon(int player);
    void PlayerLost(int player);
    void CheckIfGameIsOver();
    void RunPlayerTriggers(int player, int kind, bool withId, int id);
    void RunActorTriggers(int actor, int kind);
    void ClearActorTriggers(int actor);
    std::vector<Trig>& ActorTriggers(int actor);
    void PushActor(lua_State* L, int actor);
    void PushPlayer(lua_State* L, int player);
    void PushCPos(lua_State* L, CPos c);
    void PushWPos(lua_State* L, WPos p);
};

} // namespace openra_port

#endif
