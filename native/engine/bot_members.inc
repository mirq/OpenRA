    // ---- the bots (engine/bot.cpp, botmods.cpp): ModularBot and its modules. Included by simworld.h inside class SimWorld.
    //
    // Pack: "bot3" BOT3 (skirmish: every module of the player actor, PackBuilder D2kBot3) or "bot" BOT2 (the campaign: its
    // BaseBuilderBotModules, converted into the same registry). The registry is the player actor's IBot* traits in trait order
    // (= ModularBot's tickModules / attackResponseModules order); a module is enabled when its RequiresCondition holds for the
    // player's granted conditions (GrantConditionOnBotOwner at tick 0, ExternalCondition by the mission script).
    //
    // Random numbers: the bot modules draw from botRandom_ = MersenneTwister(0), shared by every bot (OpenRA.WorldHarness'
    // BotTickSwap does the same: OpenRA seeds World.LocalRandom from the clock). A module that became enabled redoes its
    // TraitEnabled draws before its next BotTick (as the harness' proxy does).
  public:
    // PlayerConditionProperties.GrantCondition(condition): ExternalCondition on the player actor; the modules requiring it
    // are enabled. Returns the token, -1 if no module requires that condition.
    int GrantPlayerCondition(int player, const char* condition);
    // ProductionQueue.ResolveOrder "CancelProduction" on the player actor (every queue: the last item of `type`,
    // refunded), `count` times.
    void CancelProduction(int player, const char* type, int count);
    // The bot's orders (ModularBot.QueueOrder -> World.IssueOrder) take effect like the UI's: an order issued during the
    // tick that made WorldTick() == k runs at OrderTick(k). OrderFile::Apply runs them per issue tick before the order
    // file's own (OpenRA's order of issue); Tick() runs any left over.
    void ApplyBotOrders(long tick, long issuedUpTo);
    // Test aid (--botlog, the harness' WORLDHARNESS_BOTLOG): one line per module tick "bot: tick T draws N queued ...".
    void SetBotLog(bool on) { botLog_ = on; }
    bool BotLogEnabled() const { return botLog_; }
    // IBotNotifyIdleBaseUnits.UpdatedIdleBaseUnits(idleUnits) of the player's bot modules (package B's SquadManager calls it
    // every AssignRolesInterval): UnitBuilderBotModule keeps the count for IdleBaseUnitsMaximum.
    void BotUpdatedIdleBaseUnits(int player, int idleCount);
    // ResourceLayer.CellChanged (a cell got its first resource / lost its last one): HarvesterBotModule.resourceTypesByCell.
    void HarvesterCellChanged(int cellIndex, bool hasResource);
    // Bot players (Player.IsBot with an active ModularBot) and their type ("omnius" ...).
    bool IsActiveBot(int player) const { return size_t(player) < botPlayers_.size() && botPlayers_[size_t(player)] != 0; }
    const std::string& BotType(int player) const { return botTypes_[size_t(player)]; }
    // Bot-side notifications other packages call (IBotRespondToAttack: Health.InflictDamage's player-actor INotifyDamage;
    // package B's SquadManager and BuildingRepair hook in here, see BotRespondToAttack in bot.cpp).
  private:
    // The DotNetSet / DotNetDict / BotShuffle kit lives in botkit.h.
    typedef DotNetSet BotSet;
    enum BotKind
    {
        BK_OTHER = 0,       // a module no package ported yet (never ticks: the registry aborts when it is enabled and ticks)
        BK_RESMAP,          // ResourceMapBotModule
        BK_HARVESTER,       // HarvesterBotModule
        BK_BASEBUILDER,     // BaseBuilderBotModule
        BK_UNITBUILDER,     // UnitBuilderBotModule
        BK_MCV,             // McvManagerBotModule
        BK_SUPPORT,         // SupportPowerBotModule (package C)
        BK_SQUAD,           // SquadManagerBotModule (package B)
        BK_REPAIR           // BuildingRepairBotModule (package B)
    };
    enum BotIface // the interface mask of PackBuilder's D2kBot3
    {
        BI_TICK = 1, BI_RESPOND = 2, BI_POSITIONS = 4, BI_IDLE_UNITS = 8, BI_REQUEST_UNIT = 16, BI_PAUSE_UNIT = 32,
        BI_ENABLED = 64, BI_EXPANSION = 128, BI_SUGGEST_REFINERY = 256
    };
    struct BotMod
    {
        int kind;
        int idx;                          // into the kind's info vector (botModules_ for BaseBuilder)
        std::string type, condition;      // trait type name; RequiresCondition expression ("" none)
        bool off;                         // lobby "botoff": the harness removed the module from the bot
        uint32_t mask;                    // BotIface
        BotVal info;                      // BOT3: the module's Info tree (BOT2: empty)
    };
    // BaseBuilderBotModuleInfo (+ the skirmish fields)
    struct BotModuleInfo
    {
        std::string condition;
        std::vector<std::string> categories; // BuildingQueues, then DefenseQueues
        std::vector<std::string> conyards, refineries, powers, productions, techs, silos, defenses;
        int minBaseRadius, maxBaseRadius, minExcessPower, maxExcessPower, excessPowerIncrement, excessPowerThreshold;
        int initialRefineries, additionalRefineries, inactiveDelay, activeDelay, randomBonusDelay, maxFailed;
        int maxResourceCells, newProductionCash, newProductionChance, rallyScanRadius, minCash, rallyInterval;
        int resourceInterval, tolerateOnCash;
        std::vector<int> expansionTolerate, forceExpansionTolerate;
        std::vector<std::pair<std::string, int> > fractions, limits;
        // BOT3 additions
        std::vector<std::pair<std::string, int> > delays;   // BuildingDelays (empty: null)
        bool hasDelays;
        int placeDefenseChance, tryMaintainDefenseRange, resumeDelay, maxRefineryPerIndice, sellInterval;
        bool navalProduction;
    };
    struct BotBuilder // BaseBuilderQueueManager
    {
        int waitTicks, failCount;
        bool hasKeepsFailing;
        std::string lastFailed;
        int failRetryTicks, cachedBuildings, cachedBases; // BaseExpansionModules == null branch: never (an empty array)
    };
    // One order a bot queued (ModularBot.QueueOrder). kind: BOT_*; actor: the subject (-1: the player actor, `player`);
    // target: an actor target (-1: none); cell: a cell target; group: GroupedActors (AttackMove).
    struct BotOrder
    {
        int kind, player, actor, tmpl, target;
        CPos cell;
        long issued;
        bool queued;                       // Order.Queued
        std::vector<int> group;
        int extra;                         // support power: the order's index in the player's powers
        std::string text;                  // support power key / order string
    };
    struct BotState // per (player, BaseBuilder module)
    {
        bool enabled, firstTick;
        int assignTicks, resourceTicks;
        std::vector<int> rallyStack;
        bool hasResourceCenter;
        CPos resourceCenter;
        std::vector<std::pair<int, int> > beingProduced; // template, count
        BotSet refineries, powers, conyards, productions;
        std::vector<BotBuilder> builders;
        int currentBuilder;
        CPos initialBaseCenter;             // IBotPositionsUpdated
        bool hasDefenseCenter;
        CPos defenseCenter;
        int resourceMapMod;                 // the registry index of the ResourceMapBotModule found at the first tick (-1 none)
        bool resourceMapLooked;
    };
    struct BotQItem { std::string name; std::vector<std::string> prereqs; int buildLimit, cost; };
    struct BotQList { std::string type; std::vector<BotQItem> items; };
    std::vector<std::vector<BotQList> > botQueueLists_;   // BOT3: per player, per production queue: Producible.Keys (rules order)
    // ProductionQueue.BuildableItems(), in that order, with the producible types the pack's economy entry does not export
    // (thumper, carryall): the lists ModularBot shuffles.
    void BotBuildableItems(int owner, int queue, std::vector<std::string>* out) const;
    struct BotGrant { std::string condition; std::vector<std::string> bots; };            // GrantConditionOnBotOwner of the player actor
    struct BotProvides { std::string prereq, expr; std::vector<std::string> factions; };  // conditional ProvidesPrerequisite of the player actor
    std::vector<BotGrant> botGrants_;
    std::vector<BotProvides> botProvides_;
    struct BotBuildingInfo { int flags, power, cost; };  // per rules actor type (BOT3) / building type (BOT2)
    // UnitBuilderBotModule
    struct BotUnitInfo
    {
        int idleMax, minCash;
        std::vector<std::string> queues;
        std::vector<std::pair<std::string, int> > toBuild, limits, delays;
        bool hasLimits, hasDelays;
    };
    struct BotUnitState
    {
        int ticks, currentQueue, idleCount;
        std::vector<std::string> requests;
        BotSet unitsToBuild;                // OwnerAndNames
    };
    // McvManagerBotModule
    struct BotMcvInfo
    {
        std::vector<std::string> mcvTypes, conyards, factories;
        int minConyards, scanInterval, minBaseRadius, maxBaseRadius;
        bool restrictToBase;
    };
    struct BotMcvState
    {
        int scanInterval;
        bool firstTick;
        CPos initialBaseCenter;
        BotSet mcvs, conyards, factories;
    };
    // HarvesterBotModule
    struct BotHarvInfo
    {
        std::vector<std::string> harvesters, refineries;
        int scanIdle, scanLowEffect, noResourcesMultiplier, avoidRadius, avoidMultiplier, cellsPerHarvester, initialHarvesters;
    };
    struct BotHarvWrap { int noResourcesCooldown; };
    struct BotHarvState
    {
        int scanLowTicks, scanIdleTicks, respondCooldown;
        bool firstTick;
        int resourceMapMod;
        DotNetDict<BotHarvWrap> harvesters;          // Dictionary<Actor, HarvesterTraitWrapper>
        std::vector<int> needingOrders;              // the Stack (back = top)
        BotSet refineryIdx, harvesterIdx;
    };
    // ResourceMapBotModule
    struct BotResInfo
    {
        std::vector<std::string> valuable, creators, refineries, harvesters, enemyBase;
        int interval, strideRadius;
        bool legacy;                                 // BOT2: only the first-tick draw
    };
    struct BotIndice
    {
        int ix, iy;
        CPos center;
        int resourceCells;
        CPos resourceCenter;
        std::vector<CPos> creatorLocs;
        int refineries, harvesters, enemyUnits, enemyBases, friendlyBases, friendlyUnits;
    };
    struct BotResState
    {
        bool firstTick;
        int updateIndex, interval;
        int columns, rows, sideLength, scanRadius;
        std::vector<BotIndice> indices;
    };
    // Per player: conditions, module enable flags, queued orders
    struct BotPlayer
    {
        std::vector<std::pair<std::string, int> > conditions;
        std::vector<uint8_t> enabled, was;           // per registry module
        std::vector<BotOrder> queued;                // ModularBot.orders
    };

    bool LoadBot(const PackFile& pack, char* err, size_t errLen);
    // A skirmish's bot slots (engine/skirmishworld.cpp SkirmishStart, before the starting units): Player.IsBot with the bot's Type,
    // GrantConditionOnBotOwner's conditions, the prerequisites they enable (global-auto-concrete), and the harness-matching test
    // option "botoff" (modules removed from the bots). np: the index of the first playable player.
    bool SkirmishBots(const SkirmishSetup& setup, int np, char* err, size_t errLen);
    bool LoadBot2(const PackFile& pack, int idx, char* err, size_t errLen);
    bool LoadBot3(const PackFile& pack, int idx, char* err, size_t errLen);
    void BotFinishLoad();
    void BotTick(int player);                         // ModularBot.Tick
    void BotTraitEnabled(int player, int mod);        // the redone TraitEnabled draws
    void BotModuleTick(int player, int mod);          // IBotTick.BotTick of one module
    void BotRespondToAttack(Actor& victim, int attacker, int damage, int oldState, int newState);
    bool BotCondition(const std::string& expr, int player) const;
    void BotRecomputeEnabled(int player);
    int BotModIndexFor(int kind, int player, size_t nth) const;
    // BaseBuilderBotModule
    void BaseBuilderTick(int player);                 // BaseBuilderBotModule.BotTick
    void BuilderTick(int player, int builder);        // BaseBuilderQueueManager.Tick
    bool BuilderTickQueue(int player, int builder, int queueOwner, int queue, const std::vector<int>& buildings, bool* queuedThisTick);
    int ChooseBuildingToBuild(int player, int builder, int queue, const std::vector<int>& buildings, int minExcessPower);
    bool ChooseBuildLocation(int player, int builder, int tmpl, int buildingType, CPos* out);
    bool BotFindPos(int player, int tmpl, CPos center, CPos target, int minRange, int maxRange, bool closeToBase, int tryMaintainRange, CVec offset, CPos* out);
    void BotSetRallyPoint(int player, int actor);
    bool BotRallyPointValid(const Actor& producer, CPos cell, const std::vector<int>& locomotors) const;
    bool BotCellBuildable(const EcoInfo& e, CPos cell) const; // World.IsCellBuildable(cell, null, bi)
    bool BotCanPlaceBuilding(int tmpl, CPos topLeft) const;   // World.CanPlaceBuilding(cell, ai, bi, null)
    void BotIndexAdded(int index);                    // ActorIndex: World.ActorAdded / ActorRemoved
    void BotIndexRemoved(int index);
    bool BotNameIn(const std::vector<std::string>& v, const Actor& a) const;
    int BotPower(int tmpl) const;                     // the EnabledByDefault Power sum of a building type
    int BotRandomBaseCenter(int player, CPos* out);   // BaseBuilder GetRandomBaseCenter
    CPos BotDefenseBaseCenter(int player);            // BaseBuilder GetDefenseBaseCenter
    void BotQueue(int player, int kind, int actor, int tmpl, CPos cell);
    BotOrder& BotQueueOrder(int player, int kind, int actor);
    void BotQueueFor(int player, const BotOrder& o);
    bool BotHasBuildingFlag(const Actor& a, int flag) const;
    // Package B (engine/botsquad.cpp: SquadManagerBotModule, BuildingRepairBotModule) and package C (engine/botsupport.cpp:
    // SupportPowerBotModule): the hooks the registry calls for their modules (bot.cpp dispatches by BotKind). Each file holds the
    // abort-with-a-message stubs until its package replaces them; a module not ported must not tick silently.
    void SquadTraitEnabled(int player, int mod);   // TraitEnabled's draws (the harness redoes them before the first BotTick)
    void SquadTick(int player, int mod);           // IBotTick.BotTick
    void SquadRespond(int player, int mod, Actor& victim, int attacker, int damage, int oldState, int newState); // IBotRespondToAttack
    void SquadPositions(int player, int mod, CPos cell, bool defense);                                            // IBotPositionsUpdated
    void RepairRespond(int player, int mod, Actor& victim, int attacker, int damage, int oldState, int newState); // BuildingRepairBotModule
    void SupportTraitEnabled(int player, int mod);
    void SupportTick(int player, int mod);
    // helpers shared by the modules
    void BotQueuesByCategory(int player, const std::string& category, std::vector<std::pair<int, int> >* out) const; // AIUtils.FindQueuesByCategory
    int BotCountAlive(const BotSet& s) const;         // AIUtils.CountActorByCommonName
    bool BotIdle(const Actor& a) const { return a.current == NULL; }
    // UnitBuilderBotModule / McvManagerBotModule / HarvesterBotModule / ResourceMapBotModule (botmods.cpp)
    void UnitBuilderTick(int player, int mod);
    void UnitBuilderRequest(int player, const std::string& type);
    int UnitBuilderRequested(int player, const std::string& type) const;
    bool BotChooseRandomUnit(int player, int mod, int queueOwner, int queue, int* tmplOut);
    void BotBuildUnit(int player, int mod, const std::string& name);
    void McvManagerTick(int player, int mod);
    void McvDeployAll(int player, int mod, bool chooseLocation);
    bool McvChooseLocation(int player, int mod, int tmpl, CVec offset, bool distanceToBaseIsImportant, CPos* out);
    void BotPositionsUpdated(int player, CPos baseCenter, bool defense);
    void ResourceMapTick(int player, int mod);
    void ResourceMapUpdate(int player, int mod, int index);
    void HarvesterTick(int player, int mod);
    void HarvesterRespond(int player, int mod, Actor& victim, int attacker);
    void HarvesterLowEffect(int player, int mod);
    bool HarvesterFindNext(int player, int mod, Actor& a, CPos* out);
    bool BotPauseUnitProduction(int player) const;    // IBotRequestPauseUnitProduction
    // typed info, state
    enum { BOT_START = 1, BOT_PLACE = 2, BOT_CANCEL = 3, BOT_RALLY = 4, BOT_MOVE = 5, BOT_DEPLOY = 6, BOT_HARVEST = 7, BOT_DOCK = 8,
           BOT_ATTACKMOVE = 9, BOT_STOP = 10, BOT_ATTACK = 11, BOT_REPAIR = 12, BOT_SUPPORT = 13 };
    static const char* BotOrderName(int kind);
    std::vector<uint8_t> botPlayers_;                 // Player.IsBot with an active ModularBot
    std::vector<std::string> botTypes_;               // per player: the ModularBot Type ("" none)
    std::vector<BotMod> botMods_;                     // the registry (trait order)
    std::vector<BotModuleInfo> botModules_;           // BaseBuilder infos (BotMod::idx)
    std::vector<BotUnitInfo> botUnits_;
    std::vector<BotMcvInfo> botMcvs_;
    std::vector<BotHarvInfo> botHarvs_;
    std::vector<BotResInfo> botRess_;
    std::vector<BotState> bots_;                      // per (player, BaseBuilder idx): player * botModules_.size() + idx
    std::vector<BotUnitState> botUnitState_;          // per (player, UnitBuilder idx)
    std::vector<BotMcvState> botMcvState_;
    std::vector<BotHarvState> botHarvState_;
    std::vector<BotResState> botResState_;
    std::vector<BotPlayer> botPlayerState_;           // per player
    int botCur_ = 0;                                  // the BaseBuilder idx BaseBuilderTick runs (several can be enabled)
    int botCurMod_ = 0;                               // the registry index of the module that is ticking
    size_t BotSlot(int player) const { return size_t(player) * (botModules_.empty() ? 1 : botModules_.size()) + size_t(botCur_); }
    size_t BotSlotOf(int player, int count, int idx) const { return size_t(player) * size_t(count) + size_t(idx); }
    std::vector<std::pair<std::string, BotBuildingInfo> > botBuildings_;  // per rules actor type
    std::vector<BotOrder> botIssued_;                 // World.IssueOrder'ed, waiting for their net frame
    DotNetDict<int> harvResources_;                   // HarvesterBotModule.resourceTypesByCell: cell index -> 1 (the pack's resource)
    int conditionTokens_;
    bool resourcesValuable_;                          // the ResourceMapModule values the ResourceLayer's types (d2k: false)
    bool botLog_ = false;
    MersenneTwister botRandom_;                       // World.LocalRandom of the bot modules (harness: BotTickSwap)
