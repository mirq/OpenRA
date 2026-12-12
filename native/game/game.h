// game/game.h -- the screens of the game: main menu, singleplayer, mission browser, settings,
// playing a mission and its pause menu. Layouts follow mods/d2k/chrome/*.yaml, fitted to 640x480;
// the main menu draws over a live mission map like OpenRA's shellmap.
#ifndef OPENRA_NATIVE_GAME_GAME_H
#define OPENRA_NATIVE_GAME_GAME_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

#include "../engine/camera.h"
#include "../engine/livescene.h"
#include "../engine/simworld.h"
#include "../script/mission.h"
#include "../engine/orderfile.h"
#include "../engine/skirmish.h"
#include "../audio/music.h"   // music+settings
#include "../audio/sounds.h"
#include "../platform/input.h"
#include "../platform/platform_frame.h"
#include "../ui/ui.h"

namespace openra_port {

// The palette bank (0..7: slots 128 + 16 * bank) a player's remap colours live in, -1 for a player without one. A mission has the
// three houses' fixed banks; a skirmish gives slot k the bank k (runtime colours, game/skirmish_flow.cpp).
int PlayerBankOf(const std::string& playerName);
void SetPlayerBanks(const std::vector<std::string>& names); // index = bank

struct GameSettings
{
    bool edgeScroll;
    int scrollSpeed;   // 0 slow, 1 normal, 2 fast
    bool dragScroll;   // right-button drag pans (OpenRA "Alternate Mouse Panning" off = right drag)
    int difficulty;    // 0 easy, 1 normal, 2 hard (map lobby option)
    bool sound;        // audio.enabled
    uint32_t ahiMode;  // audio.ahi_mode: AHI audio ID (0x hex); 0 = the AHI prefs default

    GameSettings() : edgeScroll(true), scrollSpeed(1), dragScroll(true), difficulty(0), sound(true), ahiMode(0) {}

    // Reads `path` if it exists; unknown or missing keys keep their defaults.
    void Load(const char* path);
    // Rewrites `path` keeping its other lines and comments. False when it cannot be written.
    bool Save(const char* path) const;
    ScrollSettings Scroll() const;
};

// package B: the effect art and pool (render_effects.cpp)
struct FxArt;
struct FxPool;
struct FxHolder
{
    FxHolder() : art(NULL), pool(NULL) {}
    ~FxHolder();
    bool Active() const; // effect art loaded: impacts draw their explosions (render_effects.cpp)
    FxArt* art;
    FxPool* pool;
};

class Game
{
public:
    Game();
    ~Game();

    // dataDir: where ui.pack and <map>.pack live (e.g. "RAM:"). settingsPath: the ini file.
    // The first available campaign map is the menu background.
    bool Init(const char* dataDir, const char* settingsPath, FrameBuffer& fb, char* err, size_t errLen);

    // One frame: input, then drawing into fb. False once the player chose Quit.
    bool Frame(InputState& in, FrameBuffer& fb, uint32_t frame);

    const GameSettings& Settings() const { return settings_; }

    // Test aids: play an OpenRA.WorldHarness order file through the game (the local player's orders
    // at their ticks, on screen with the UI and the script) and start a mission without the menus.
    void SetReplay(const char* path) { snprintf(replayPath_, sizeof(replayPath_), "%s", path); }
    bool StartMissionByDir(const char* dir, FrameBuffer& fb);
    // Test aid (--skirmish FILE): starts the skirmish the "skirmish ..." lines of an order file describe (see engine/skirmish.h),
    // without the lobby. Combine with --replay FILE for its orders.
    bool StartSkirmishByFile(const char* path, FrameBuffer& fb);

    // Skirmish (game/skirmish_flow.cpp; the lobby UI is game/skirmish_lobby.cpp). Starts the skirmish the lobby described:
    // loads the map pack <setup.map>.pack from the data directory, builds the world from the setup (spawns, factions,
    // colours, teams, AI players, options, seed), and leaves the Game ready to be drawn with the in-game screen, like
    // StartMission. Contract:
    //   returns true  -> mission_ / world_ / localPlayer_ / localIndex_ and all per-game art are set up, skirmishGame_ is
    //                    true, the caller (the lobby) switches to PLAYING. No message needed.
    //   returns false -> nothing is started (mission_ / world_ NULL or untouched), status_ holds a one-line reason
    //                    (<= 90 chars), shown by the lobby. Never throws, never aborts.
    // The setup comes from the lobby: slots only for open slots (closed ones are omitted), the first human slot is the
    // local player, spawn 0 = random, colours RRGGBB from the OpenRA preset list, options = every id with its OpenRA
    // value ("startingcash" 2500..20000, "techlevel" low|medium|nopowers|unrestricted, "crates" / "creeps" (worms) /
    // "explored" / "fog" True|False, "gamespeed" slowest|slower|default|fast|faster|fastest), seed = time based.
    bool StartSkirmish(const SkirmishSetup& setup, FrameBuffer& fb);

    // Sound output opened by the platform at `rate` (0: none). Call once, before missions start.
    void SetAudio(uint32_t rate);

    // One simulation tick (the main loop's 25 Hz clock); only while a mission is being played.
    void SimTick();
    // The pacing of the simulation in microseconds per tick: 40000 (OpenRA's "default" speed) except in a skirmish, whose lobby
    // option gamespeed picks the Timestep of mods/d2k/mod.yaml GameSpeeds (slowest 80, slower 50, default 40, fast 35, faster 30,
    // fastest 20 ms). Only the pace changes; the order latency stays 3 ticks.
    uint32_t SimPeriodUs() const;

private:
    enum Screen { MAIN, SINGLEPLAYER, MISSIONS, SETTINGS, PLAYING, PAUSE, SK_MAPS, SK_LOBBY };
    enum { kMaxMissions = 64 };

    struct Mission
    {
        const char* dir;     // map directory name, e.g. "atreides-01a"
        int dirLen;
        const char* title;
        int titleLen;
        const char* campaign;
        int campaignLen;
        bool available;      // its pack exists in dataDir
    };

    void MainMenu(InputState& in, FrameBuffer& fb);
    void SingleplayerMenu(InputState& in, FrameBuffer& fb);
    void MissionBrowser(InputState& in, FrameBuffer& fb);
    void SettingsMenu(InputState& in, FrameBuffer& fb);
    void Playing(InputState& in, FrameBuffer& fb, uint32_t frame);
    void PauseMenu(InputState& in, FrameBuffer& fb);
    bool StartMission(int index, FrameBuffer& fb);
    bool LoadGameArt(const PackFile& pack);   // the art, sounds and caches of a loaded world (StartMission / StartSkirmish)
    void SkirmishBanks(FrameBuffer& fb, const PackFile& pack, const SkirmishSetup& setup); // lobby colours -> palette banks
    void FxSetFactions(const std::vector<std::pair<std::string, int> >& groups);          // player name -> faction group mask (effects)
    void LeaveSkirmish(FrameBuffer& fb);      // back to the menus: the shellmap's own palette banks again
    void SaveStartSkirmish();                 // StartSkirmish: a new history (savegame.cpp)
    SkirmishSetup skSetup_;                   // the skirmish being played (saved with the game)
    int skLocalSlot_ = 0;
    void PackPath(int index, char* out, size_t outLen) const;
    bool LoadImages(const PackFile& pack);
    void DrawHealthBar(FrameBuffer& fb, const SimWorld::Actor& a, int x, int y, int w);
    // OpenRA's D2k sidebar (ingame-player.yaml) at the right edge, kSidebarW wide.
    void DrawSidebar(InputState& in, FrameBuffer& fb);
    // Shroud (never seen: black) and fog (seen before: darkened) over the map view, for the local
    // player (ShroudRenderer).
    void DrawShroud(FrameBuffer& fb);
    // The local player sees this actor now (Actor.CanBeViewedByPlayer).
    bool Seen(const SimWorld::Actor& a) const;
    enum { kSidebarW = 226, kMapViewW = 640 - kSidebarW };
    void DrawActors(FrameBuffer& fb);
    void Select(const InputState& in);
    // Right click: attack the enemy under the pointer, else move (Attack / Move orders).
    void OrderMove(const InputState& in);
    // The topmost drawn actor under the pointer, -1 if none.
    int ActorUnderMouse(const InputState& in);
    // Another player's actor our units may be ordered to attack.
    bool IsEnemy(const SimWorld::Actor& a) const;
    // The pointer while playing and not scrolling (OpenRA's order targeter cursors).
    int OrderCursor(const InputState& in);
    // Screen rectangle of an actor's sprite at the current camera; false if it draws nothing.
    bool ActorRect(const SimWorld::Actor& a, int* x, int* y, int* w, int* h) const;

    struct PendingOrder
    {
        long tick;        // SimWorld::OrderTick of the tick it was given
        int actor;        // world actor index
        int target;       // actor index of an Attack order, -1 for a Move
        CPos cell;
        int kind;         // ORDER_UNIT (Move/Attack above), ORDER_PRODUCE, ORDER_PLACE
        std::string type; // the actor type of a production / placement order
    };
    enum { ORDER_UNIT, ORDER_PRODUCE, ORDER_PLACE, ORDER_RALLY, ORDER_PURCHASE, ORDER_POWER, ORDER_REPAIR, ORDER_DEPLOY,
           ORDER_STOP, ORDER_GUARD, ORDER_ATTACKMOVE, ORDER_FORCEFIRE, ORDER_SELL, ORDER_REPAIRBUILDING, ORDER_CAPTURE,
           ORDER_CANCELPROD, ORDER_PAUSEPROD, ORDER_PRIMARY, ORDER_FORCEMOVE, ORDER_SCATTER,
           ORDER_POWERDOWN, ORDER_STANCE, ORDER_FORCEFIREGROUND,
           ORDER_ATTACKFROZEN, ORDER_CAPTUREFROZEN }; // from ORDER_STOP: package D (the last three: simgaps; STANCE: target = the UnitStance)
    struct Icon { int w, h; std::vector<uint8_t> px; };
    // ---- package D: UI chrome (game/ui_chrome.cpp) and controls (game/controls.cpp) ----
    // The pack's "chromeart" entry (PackBuilder D2kChromeArt): decoration art, Selectable bounds, placement
    // overlay and support power icons; the hotkeys of mods/d2k/hotkeys.yaml, order modes, control groups.
    struct ChromeFrame { int ox, oy, w, h; size_t off; };
    struct ChromeImage { std::string name; int alpha; std::vector<ChromeFrame> frames; };
    struct ChromeType
    {
        std::string type;
        int flags, boundsN, bounds[4], decoN, deco[4];
        int cgPos, cgMx, cgMy, rankPos, rankMx, rankMy, repairPos, primPos, primMx, primMy;
        int pipKind, pipPos, pipMx, pipMy, pipCount;
    };
    enum { MODE_NONE, MODE_SELL, MODE_REPAIR, MODE_GUARD, MODE_ATTACKMOVE, MODE_POWERDOWN };
    struct PackageD
    {
        std::vector<uint8_t> px;                 // all frames' pixels
        std::vector<ChromeImage> images;
        std::vector<ChromeType> types;
        std::vector<int> typeOf;                 // per world actor: types index, -2 not resolved yet, -1 none
        int imgGroups, imgPipEmpty, imgPipGreen, imgRank[4], imgRepair, imgValid, imgInvalid, imgUnsafe, imgPowerOff;
        std::vector<int> groups[10];             // control groups: world actor indices (keys 1..9, 0)
        int mode;                                // MODE_*: an armed order (Sell / Repair buttons, Guard, Attack Move)
        long frame;                              // frames played (double taps, double clicks)
        int lastGroup;
        long lastGroupFrame, lastClickFrame;
        int lastClickActor, baseCycle, harvesterCycle;
        std::vector<int8_t> groupOf;             // per world actor: its control group, -1 none (once per frame)
        std::vector<uint8_t> wanted;             // scratch of SelectUnitsOnScreen
        std::vector<CVec> tiles;                 // scratch of DrawPlacement
        std::string powerKey;                    // scratch for SupportPowerAt (no allocation per frame)
        PackageD();
    } pd_;
    bool LoadChromeArt(const PackFile& pack);
    int ChromeImageIndex(const char* name) const;                    // -1 if the pack has none
    void BlitChrome(FrameBuffer& fb, int image, int frame, int x, int y, int clipW) const; // top-left at x, y
    int ChromeTypeOf(size_t index);                                  // pd_.types index of a world actor, -1 none
    // The actor's screen rectangle for mouse hits (Selectable.Bounds) / decorations (DecorationBounds); the
    // sprite rectangle where the rules give no bounds. False if it draws nothing.
    bool SelectionBounds(const SimWorld::Actor& a, bool decoration, int* x, int* y, int* w, int* h);
    void DrawChromeAnnotations(FrameBuffer& fb);                     // selection boxes, bars, decorations
    void DrawFrozenActors(FrameBuffer& fb);                          // FrozenActorLayer: buildings seen once, under fog
    void DrawOrderButtons(InputState& in, FrameBuffer& fb, int x0); // sidebar Repair / Sell / Power buttons
    void ResetControls();                                            // a mission starts
    void ControlsFrame(InputState& in);                              // hotkeys of the frame
    bool CancelChromeMode();                                         // Esc: leaves an armed order mode
    void ModeClick(const InputState& in);                            // left click while pd_.mode is armed
    bool ModifiedUnitOrder(const InputState& in, int unit, int hover, bool enemy, int cx, int cy); // capture, force fire / move
    void ProductionRightClick(int queue, const std::string& type, bool ctrl, bool shift);
    void JumpToGroup(int g);
    void QueueOrder(int kind, int actor, int target, CPos cell, const char* type);
    void ExecuteChromeOrder(const PendingOrder& o);                  // SimTick: the order's turn
    void SelectGroup(int g, bool add);
    void SelectUnitsOnScreen(bool sameTypeAsSelection);
    void CenterOn(int x, int y);                                     // world px
    void CenterOnSelection();
    bool ModifierDown(int key, const InputState& in) const { return in.Active(KeyCode(key)); }
    // Actors created by the simulation since the last call get their image (typeimg) and selection slot.
    void SyncActors();
    int ImageFor(size_t index) const; // images_ index for the actor now (blooms by growth stage)
    // ---- skirmish art (game/skirmish_flow.cpp): the packs of PackBuilder d2kskirmish carry the art of all factions; entries that
    // differ by faction are named "<name>#<faction>" and only those of the factions in the game are loaded. skFactions_ is empty in a mission.
    std::vector<std::string> skFactions_;  // internal names of the playable players' factions (distinct)
    std::string skLocalFaction_;           // the local player's
    int skFirstPlayer_ = 0, skPlayerCount_ = 0; // SimWorld player indices of the lobby slots
    std::string ArtSuffix(const SimWorld::Actor& a) const;   // "#<faction>" of a slot player's actor, "" otherwise
    bool ArtWanted(const std::string& artType) const;         // an art entry's type string ("type" or "type#faction")
    int FindTypeImage(const std::string& type, const std::string& suffix) const; // images_ index by type (+ faction), -1 none
    int LoadImageEntry(const PackFile& pack, const std::string& image, std::vector<std::string>* names);
    // One queue's palette; `buildings`: finished items are picked up for placement (Building queue).
    void DrawProduction(InputState& in, FrameBuffer& fb, int x0, int y0, int queue, bool buildings);
    // The mission script's lines (TextNotificationsDisplay: 8 lines, 10 s), the mission text and
    // the result once the local player has won or lost.
    void DrawScriptUi(InputState& in, FrameBuffer& fb);
    long resultTick_;
    int cameraSeen_;     // MissionScript::CameraRequests() already applied
    char replayPath_[160];
    OrderFile replay_;
    size_t speechSeen_;                // MissionScript::Speech() entries already played
    std::vector<std::string> readyTypes_; // building items already announced as ready   // sim tick the local player's WinState became decided, -1 while undecided
    void DrawPlacement(FrameBuffer& fb, const InputState& in);
    std::vector<std::pair<std::string, int> > typeImage_; // actor type -> images_ index
    std::vector<std::pair<std::string, Icon> > icons_;    // actor type -> production icon
    std::string placing_;                                 // building type being placed, "" if none
    std::string powerTarget_;                             // a support power waiting for its target cell, "" if none
    int PowerButtonAt(int x, int y) const;                // the support power button under (x, y), -1: none
    void PowerClicked(int i);
    void DrawSupportPowers(FrameBuffer& fb);
    int displayCash_;

    Ui ui_;
    LiveScene background_;
    LiveScene* mission_; // the mission being played, NULL in the menus
    SimWorld* world_;    // its simulation
    Sounds sounds_;
    std::vector<std::vector<int> > images_;   // per image: sprite index per facing
    std::vector<int> actorImage_;             // per world actor (index): image, -1 none
    std::vector<int> turretImage_;            // per world actor (index): "<type>^turret" image, -1 none
    std::vector<bool> unitSelected_;          // per world actor (index)
    std::string localPlayer_;
    std::vector<PendingOrder> orders_;
    long simTick_;
    int productionTab_;                       // the open ProductionTypeButton
    int localIndex_;                          // SimWorld player index of localPlayer_
    // ShroudRenderer art (PackBuilder D2kShroudArt "shroudart"): brightness levels 0..4 per pixel.
    struct ShroudSprite { int x, y, w, h; const uint8_t* levels; };
    bool LoadShroudArt(const PackFile& pack);
    int CellEdges(CPos cell, bool fogMask) const;   // ShroudRenderer.GetEdges (corner masks)
    // Per map cell (shroud mask | fog mask << 4), recomputed around ShroudChanges after each tick.
    void UpdateShroudEdges(bool all);
    std::vector<uint8_t> shroudEdges_;
    // D2kResourceRenderer: art ("spiceart"), the rendered contents (ResourceRenderer.RenderContents:
    // density, refreshed only where the player sees the cell) and each cell's frame (255: none).
    bool LoadSpiceArt(const PackFile& pack);
    void UpdateSpice(bool all);
    void SpiceFrame(int x, int y);
    void DrawSpice(FrameBuffer& fb);
    std::vector<uint8_t> spiceArt_;
    std::vector<ShroudSprite> spiceSprites_;      // variant * frames + frame (levels = pixels)
    int spiceVariants_, spiceFrames_;
    std::vector<uint8_t> spiceDensity_, spiceFrame_;
    // BuildableTerrainLayer: concrete tiles ("concreteart") and the rendered state per cell (as
    // TickRender: follows the simulation only where the player sees the cell).
    std::vector<uint8_t> concreteArt_;
    int concreteTiles_;
    std::vector<uint8_t> concreteShown_;
    // Death art (PackBuilder "death.<type>") and the effects playing.
    struct DeathSeq { std::string damageType; int tickMs; std::vector<int> frames; };
    struct DeathArtInfo { std::string type; int kind; std::vector<DeathSeq> seqs; };
    struct Effect { WPos pos; const DeathSeq* seq; long start; int bank; };
    bool LoadDeathArt(const PackFile& pack);
    void SpawnDeaths();
    void PlayCombatSounds();                  // after each tick: the sim's fire / impact events, deaths (sound only)
    std::vector<int> weaponSound_;            // per sim weapon index: Sounds weapon set, -1 none
    void DrawEffects(FrameBuffer& fb);
    std::vector<DeathArtInfo> deathArt_;
    // WithBuildingBib art (PackBuilder "bib.<type>"): per bib cell its footprint offset and its
    // offset from the actor's centre (world units); per terrain variant ("" = default) a sprite per cell.
    struct BibCell { int dx, dy, ox, oy; };
    struct BibArtInfo { std::string type; std::vector<BibCell> cells; std::vector<std::pair<std::string, std::vector<int> > > variants; };
    bool LoadBibArt(const PackFile& pack);
    void DrawBibs(FrameBuffer& fb);
    std::vector<BibArtInfo> bibArt_;
    // Per world actor: the bib art index (-2 = not resolved yet, -1 none) and the sprites chosen per
    // cell when it was first seen in the world (WithBuildingBib.AddedToWorld picks by terrain then).
    // WithIdleOverlay art (PackBuilder "ovl.<type>"): per overlay its condition flags, tick and the
    // damage-state variants (state bit, frames; the plain sequence last, state 0).
    enum { kOvlNotBuilding = 1, kOvlNotSevere = 2, kOvlPauseLowPower = 4 };
    struct OverlayVariant { int state; std::vector<int> frames; };
    struct OverlayLayer { int flags, tickMs; std::vector<OverlayVariant> variants; };
    struct OverlayArtInfo { std::string type; std::vector<OverlayLayer> layers; };
    bool LoadOverlayArt(const PackFile& pack);
    void DrawOverlays(FrameBuffer& fb, size_t index, int bodyX, int bodyY, const SpriteFrame& body, const uint8_t* lut);
    std::vector<OverlayArtInfo> overlayArt_;
    std::vector<int> overlayOf_; // per world actor: overlayArt_ index, -2 unresolved, -1 none
    std::vector<int> bibOf_;
    std::vector<std::vector<int> > bibSprites_;
    std::vector<Effect> effects_;
    std::vector<bool> wasInWorld_;
    // package B: combat effects (game/render_effects.cpp): projectiles in flight, trails, impact explosions,
    // FloatingSpriteEmitter smoke, WithDamageOverlay fire, husk fire. Cosmetic: reads the sim, never feeds it.
    bool FxParse(const PackFile& pack);
    bool FxLoad(const PackFile& pack);        // at mission start (art "fxw.*" / "fxa.*" / "fxf")
    void FxTick();                            // after each sim tick (after SpawnDeaths)
    void FxDraw(FrameBuffer& fb, bool over);  // over == false: shadows, sand trails (before the actors); true: the rest
    void FxDrawEffects(FrameBuffer& fb, bool under);
    FxHolder fx_;
    // end package B
    // ProductionPaletteWidget's clock ("clockart"): per frame w, h and coverage.
    struct ClockFrame { int w, h; std::vector<uint8_t> mask; };
    std::vector<ClockFrame> clock_;
    // RadarWidget ("radar" entry): terrain colour pairs per map cell, resource / concrete pairs,
    // the radar-providing types.
    bool LoadRadar(const PackFile& pack);
    bool RadarAvailable() const;
    void DrawRadar(InputState& in, FrameBuffer& fb, int x, int y, int w, int h);
    int radarW_, radarH_;
    std::vector<uint8_t> radarTerrain_;
    uint8_t radarSpice_[2], radarConcrete_[2];
    std::vector<std::string> radarTypes_;
    void DrawShroudSprite(FrameBuffer& fb, const ShroudSprite& s, int x0, int y0);
    std::vector<uint8_t> shroudArt_;
    std::vector<ShroudSprite> shroudSprites_[2];    // [0] shroud, [1] fog: variant * perVariant + i
    int shroudVariants_, shroudPerVariant_;
    uint8_t edgeToSprite_[16];                      // corner mask -> sprite index in a variant
    uint8_t darkLut_[4][256];                       // level 0..3 -> palette index (level 4 = unchanged)
    uint32_t darkLutGen_;
    bool fullShroudBlack_;                          // the full shroud sprite is all level 0
    uint8_t barColour_[3][4];                  // health bar slots per colour (palette generation)
    uint32_t barCacheGen_;
    // package C: unit animations (render_units.cpp; PackBuilder D2kUnitArt "uart.<type>" UAR1). Per type its
    // animations by role (UnitRole in render_units.cpp), each facings x length sprites; per actor the view state
    // that makes cosmetic phases (run cycle, harvest puff, worm mouth) start where OpenRA's Animation starts them.
    struct UnitAnimArt { int tickMs, facings, length; std::vector<int> sprites; };
    struct UnitArtInfo { std::string type; int flags; std::vector<UnitAnimArt> anims; int role[24]; };
    struct UnitView { int art, state; long stateStart; int contents; long harvestStart; bool wormWas; long wormStart; long bodyStart; long lightTick, lightStart; int lightLeft, lightSeq; };
    bool LoadUnitArt(const PackFile& pack);
    // The actor's body at (x, y) = ActorRect's top-left of its stand sprite `stand`: frame by animation state,
    // WithShadow, cloak translucency, then the harvest / attack overlays. A plain BlitSprite for actors without art.
    void DrawUnitBody(FrameBuffer& fb, size_t index, const SpriteFrame& stand, int x, int y, const uint8_t* lut);
    void EnsureShadowLut(FrameBuffer& fb);
    void DrawCargoShadow(FrameBuffer& fb, size_t carrier, const SpriteFrame& g, int x, int y); // gaps-ui
    std::vector<UnitArtInfo> unitArt_;
    std::vector<UnitView> unitView_;           // per world actor, grown on demand
    uint8_t shadowLut_[256];                   // palette index -> 45 % brightness (WithShadow's 55 % black)
    uint32_t shadowLutGen_;
    int pressX_, pressY_;                     // where the left / right button went down
    int rightX_, rightY_;
    // package A: building rendering (game/render_buildings.cpp; PackBuilder D2kBuildingArt "bld.<image>"): the make
    // animation, damaged body art, the building overlays, WithDamageOverlay's fire and the low-power darkening.
    struct BldVarSet { int tickMs; std::vector<OverlayVariant> variants; };
    struct BldLayer { int kind, flags, dx, dy; std::string queue; BldVarSet vars; };
    struct BldDamage { int dx, dy; std::vector<int> frames[3]; }; // offset (screen px); Start, Loop, End
    struct BldArt
    {
        std::string image;
        bool hasBody, hasMake, colored;
        BldVarSet body, make;
        std::vector<BldLayer> layers;
        std::vector<BldDamage> damage;
        int tintAlpha;
    };
    struct BldActor
    {
        int art;                 // bldArt_ index, -1 none
        bool wasIncomplete;
        uint32_t active;         // per layer: playing / visible now
        uint32_t powerReady;     // kind 7: the owner's support powers that were ready
        long start[8];           // per layer: the tick its animation started
    };
    bool LoadBuildingArt(const PackFile& pack);
    bool ParseBuildingArt(const std::vector<uint8_t>& b, BldArt* art);
    void BuildingsTick();                    // after each sim tick: the overlay conditions (read-only sim queries)
    // Draws the building's body (make frame / damaged art) and all its overlays at the idle frame's position
    // (x, y); false when the actor has no building art (the caller draws it as before).
    bool DrawBuildingBody(FrameBuffer& fb, size_t index, int x, int y, const SpriteFrame& idle, uint8_t* lut);
    int BuildingArtOf(size_t index) const { return index < bld_.size() ? bld_[index].art : -1; }
    std::vector<BldArt> bldArt_;
    std::vector<BldActor> bld_;              // per world actor
    std::vector<size_t> bldList_;            // the actors with art
    std::vector<std::pair<uint32_t, int> > bldById_;     // tick-0 actor id -> bldArt_
    std::vector<std::pair<std::string, int> > bldByType_; // runtime type -> bldArt_
    std::string bldKey_;
    uint8_t bldTint_[256];
    uint32_t bldTintGen_;
    int bldTintAlpha_;
    void EnsureBldTint(FrameBuffer& fb, int alpha);  // bldTint_ for the palette now / this alpha
    // gaps-ui: FrozenActorLayer's captured renderables. While a freezable actor (a building not ours) is drawn, the
    // sprites it blits are recorded (BlitLayer) relative to its screen rectangle; DrawFrozenActors draws that record
    // once the actor is out of sight. Fixed array per actor, no allocation per frame.
    enum { kFrozenLayers = 14 };
    struct FrozenLayer { const SpriteFrame* f; int16_t dx, dy; uint8_t plain; };
    struct FrozenSnap { int n, wx, wy, tintAlpha; FrozenLayer l[kFrozenLayers]; };
    std::vector<FrozenSnap> frozenSnap_;     // per world actor, grown with the actors
    FrozenSnap* frozenRec_;                  // the snapshot being recorded (DrawActors), NULL otherwise
    int frozenRecX_, frozenRecY_;            // the actor rectangle's screen top-left of that draw
    void BlitLayer(FrameBuffer& fb, const SpriteFrame& f, int x, int y, const uint8_t* lut, bool plain = false);
    // gaps-ui: the stance bar (StanceSelectorLogic; game/ui_chrome.cpp) and the frozen-target hook (game/controls.cpp)
    int StanceBarAt(int x, int y) const;                // button 0..3 (AttackAnything, Defend, ReturnFire, HoldFire) or -1
    void DrawStanceBar(FrameBuffer& fb);
    void StanceBarClick(int button);
    int FrozenActorAt(int screenX, int screenY) const;  // the frozen actor drawn under the pointer, -1 none (snapshot rectangles)
    bool FrozenTargetQueryAvailable() const { return true; } // gaps-sim: SimWorld::FrozenTargetable / CanAttackFrozen / CanCaptureFrozen
    Camera camera_;
    GameSettings settings_;
    Screen screen_;
    Mission missions_[kMaxMissions];
    int missionCount_;
    int selected_;
    int listScroll_;
    bool quit_;
    char dataDir_[128];
    char settingsPath_[128];
    char status_[96];


    // ---- skirmish-ui: the skirmish map chooser and lobby (game/skirmish_lobby.cpp) ----
    // Maps: ui.pack "skirmish.<n>" = dir|title|players|bx,by,bw,bh|x,y;x,y;... (PackBuilder D2kUi.SkirmishMaps), the preview
    // image is the ui.pack entry "skp.<dir>". The lobby state mirrors OpenRA's Session.Client slots + LobbyOptions.
    enum { kMaxSkMaps = 64, kMaxSkSpawns = 16, kSkSlots = 4, kSkOpts = 8, kSkPresets = 16 };
    struct SkMap
    {
        const char* dir;
        int dirLen;
        const char* title;
        int titleLen;
        int players;                 // Playable player slots of the map
        int bx, by, bw, bh;          // Bounds (map cells)
        int spawnN;                  // mpspawn actors, in map order = the lobby's spawn numbers
        int16_t sx[kMaxSkSpawns], sy[kMaxSkSpawns]; // cells relative to the bounds
        bool available;              // its pack exists in dataDir
    };
    struct SkSlot
    {
        int kind;                    // 0 human (you), 1 Omnius, 2 Vidious, 3 Gladius, 4 closed
        int faction;                 // 0 random, 1 atreides, 2 harkonnen, 3 ordos
        int colour;                  // index into the colour presets
        int team;                    // 0 none, 1..4
        int spawn;                   // 0 random, 1..spawnN
    };
    struct SkPopup                   // the open dropdown list (drawn last, over the lobby)
    {
        int id, x, y, w, n, sel, kind; // kind 0 list, 1 colour grid
        const char* items[kMaxSkSpawns + 4];
        unsigned disabled;           // bit i: item i cannot be chosen
        bool fresh;                  // opened this frame: ignore the opening click
    };
    void SkInit();                                                       // Init: the map list, the saved choices
    void SkirmishMapBrowser(InputState& in, FrameBuffer& fb);
    void SkirmishLobby(InputState& in, FrameBuffer& fb);
    void SkEnter();                                                      // Skirmish button: to the lobby
    void SkSelectMap(int index);                                         // lobby map changed: slots limited, preview loaded
    void SkLoadPreview(int index);
    void SkDrawPreview(FrameBuffer& fb, const InputState& live, int map, int x, int y, int box, bool lobby);
    void SkNormalise();                                                  // no duplicate spawns / colours, closed slots beyond the map
    bool SkDropdown(FrameBuffer& fb, const InputState& in, int id, int x, int y, int w, int h, const char* label);
    void SkLoadPrefs();
    void SkSavePrefs();
    void SkBuildSetup(SkirmishSetup* setup) const;
    int SkSlotCount() const;                                             // slots the map allows (<= kSkSlots)
    bool SkStart(FrameBuffer& fb);
    void SkirmishGameOver(InputState& in, FrameBuffer& fb);              // conquest result panel (Playing)
    int SkirmishResult() const;                                          // 0 undecided, 1 won, 2 lost (skirmish_flow.cpp)
    SkMap skMaps_[kMaxSkMaps];
    int skMapCount_ = 0;
    int skMap_ = -1;                 // the lobby's map (skMaps_ index)
    int skChooserSel_ = 0, skChooserScroll_ = 0;
    SkSlot skSlot_[kSkSlots];
    int skOpt_[kSkOpts];             // per option: the index of its value (checkboxes 0 = True, 1 = False)
    int skDrop_ = -1;                // id of the open dropdown, -1 none
    SkPopup skPop_;
    int skPressX_ = 0, skPressY_ = 0;
    std::vector<uint8_t> skPreview_; // the open map's preview pixels (palette indices of the base palette)
    int skPreviewW_ = 0, skPreviewH_ = 0, skPreviewFor_ = -1;
    char skMsg_[96] = "";
    bool skirmishGame_ = false;      // the game being played is a skirmish (back to the lobby, conquest result)
    bool skOverHidden_ = false;      // "Continue" on the result panel
    uint32_t skFrame_ = 0;
    Screen prevShown_ = MAIN;        // Frame(): the screen of the last frame (the lobby repaints the shellmap after a game)

    // music+settings: audio/music.*, game/settings_menu.cpp (the Settings screen, the audio prefs in openra.ini)
    struct AudioPrefs
    {
        int soundVolume = 50;       // OpenRA SoundSettings.SoundVolume 0.5: effects, voices and speech, percent
        int musicVolume = 50;       // MusicVolume
        bool mute = false;          // Mute
        bool musicOn = true;        // audio.music: music on / off
        bool muteMenuMusic = false; // MuteBackgroundMusic (the menu music)
        bool shuffle = false;       // Shuffle
        bool repeat = false;        // Repeat
    };
    void AudioPrefsLoad();          // after settings_.Load
    bool AudioPrefsSave() const;
    void AudioApply();              // prefs -> the mixer's volumes and the music player
    void MusicAttach();             // SetAudio: open music.pack beside ui.pack, play in the sound mixer
    void MusicFrame(bool inGame);   // every frame: menu <-> mission music, the stream refill
    void SettingsTabAudio(InputState& in, FrameBuffer& fb, int x, int y, int w);
    bool Slider(FrameBuffer& fb, InputState& in, int id, int x, int y, int w, int* percent);
    AudioPrefs audio_;
    Music music_;
    int settingsTab_ = 0;
    int dragSlider_ = -1;
    int musicContext_ = -1;         // -1 none yet, 0 menus, 1 a mission
    // save/load (game/savegame.cpp): replay-based save games. A save is a text file in the saves
    // directory beside the program: a "#!" header, the lobby options and every order issued so far in
    // OrderFile format (so it is also a valid --replay file). Loading starts the mission and runs the
    // sim uncapped to the saved tick, then verifies a state hash.
public:
    // Test aid (--load NAME): load the save NAME (a file in the saves directory, or a path) without the menus.
    bool LoadSaveByName(const char* name, FrameBuffer& fb);
private:
    struct SaveEntry
    {
        char name[48];     // file name without ".orsave"
        char mission[40];  // map directory
        char title[64];    // mission title
        char difficulty[16];
        long tick;
        uint32_t date;     // FsNowSeconds at saving
        bool ok;           // readable, known format version, mission pack present
        char problem[80];  // why not, for the browser
    };
    void SaveRecordOrder(const PendingOrder& o);      // SimTick: an order is applied now -> the save log
    void SaveBrowser(InputState& in, FrameBuffer& fb, bool saving); // the save (pause menu) / load (single player) dialog
    void OpenSaveBrowser(bool saving);
    bool SaveBrowserOpen() const { return sbKind_ != 0; }
    void LoadFrame(InputState& in, FrameBuffer& fb, uint32_t frame); // Frame() while a save is being replayed
    bool BeginLoad(const char* fileName, FrameBuffer& fb);
    void FinishLoad();
    bool WriteSave(const char* name, char* err, size_t errLen);
    void ScanSaves();
    std::string SaveDir() const;
    std::string SavePath(const char* name) const;
    void SaveHash(uint32_t* hi, uint32_t* lo) const;  // the state a replay must reproduce (64 bit, two words)
    void SaveStartMission(int index);                 // StartMission: a new history
    std::string saveReplay_;     // a --replay file whose orders (issue tick <= now) belong to the history
    std::string saveLog_;        // order lines applied by the UI since the mission start (OrderFile format)
    int saveMission_ = 0;            // missions_ index being played
    int sbKind_ = 0;                // 0 closed, 1 save dialog, 2 load dialog
    int sbMode_ = 0;                // 0 browsing, 1 confirm overwrite, 2 confirm delete, 3 name of a new save (text field)
    char sbName_[48] = "";          // the name being typed (mode 3)
    unsigned sbCaret_ = 0;          // caret blink clock (calls)
    int sbSel_ = 0, sbScroll_ = 0;
    char sbMsg_[120] = "";
    std::vector<SaveEntry> saves_;
    // loading
    long loadTarget_ = -1;          // tick to replay to; -1 when not loading
    uint32_t loadHashHi_ = 0, loadHashLo_ = 0;
    bool loadHasHash_ = false;
    int loadCamX_ = 0, loadCamY_ = 0;
    bool loadHasCamera_ = false;
    uint32_t loadStartSecs_ = 0;
    std::string loadOrders_;     // the loaded file's order lines (the start of the next save's log)
    char loadName_[48] = "";
    char loadWarn_[120] = "";        // non-empty: shown in a dialog after loading (hash mismatch)
    int32_t loadVolume_ = 0;
};

} // namespace openra_port

#endif
