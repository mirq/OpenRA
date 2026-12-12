// game/skirmish_flow.cpp -- starting a skirmish game from the lobby's SkirmishSetup (engine/skirmish.h), see
// Game::StartSkirmish in game.h for the contract.
//
// The map pack is one of PackBuilder d2kskirmish (<map>.pack): the simulation entries per lobby player count ("@P"), the art and sounds of
// every faction (entries that differ by faction are named "<name>#<faction>"; Game::ArtSuffix / ArtWanted pick the owners' / load only the
// factions in the game), the palette (player banks replaced here by the lobby colours) and the original colour ramp ("playerramp").
#include "game.h"

#include <stdio.h>
#include <string.h>

#include "../engine/log.h"
#include "../engine/render.h"
#include "../platform/files.h"

namespace openra_port {

namespace {

const int kBankFirst = 128, kBankSize = 16;
const int kW = LiveScene::kViewW;
const int kH = LiveScene::kViewH;

int FactionMask(const char* faction)
{
    if (strcmp(faction, "atreides") == 0)
        return 1;
    if (strcmp(faction, "harkonnen") == 0)
        return 2;
    return strcmp(faction, "ordos") == 0 ? 4 : 0;
}

} // namespace

// The slot players' palette banks: slot k = bank k, the lobby colour through OpenRA's PlayerColorRemap over the original ramp.
void Game::SkirmishBanks(FrameBuffer& fb, const PackFile& pack, const SkirmishSetup& setup)
{
    uint8_t ramp[48];
    const int e = pack.FindEntry("playerramp");
    if (e < 0 || pack.EntrySize(e) != 48 || !pack.ReadEntryConst(e, ramp, 48))
    {
        LogLine("skirmish: pack has no playerramp: the player colours stay the pack's defaults");
        return;
    }
    for (size_t k = 0; k < setup.slots.size() && k < 8; ++k)
    {
        uint8_t bank[48];
        PlayerColourBank(setup.slots[k].colour, ramp, bank);
        for (int i = 0; i < kBankSize; ++i)
            fb.SetPaletteColor(kBankFirst + int(k) * kBankSize + i,
                               (uint32_t(bank[3 * i]) << 16) | (uint32_t(bank[3 * i + 1]) << 8) | bank[3 * i + 2]);
    }
    fb.MarkPaletteDirty();
}

bool Game::StartSkirmish(const SkirmishSetup& setup, FrameBuffer& fb)
{
    LogLine("skirmish: start requested, map %s seed %d, %d slots, %d options", setup.map.c_str(), setup.seed,
            int(setup.slots.size()), int(setup.options.size()));
    status_[0] = 0;
    skirmishGame_ = false;
    if (setup.slots.size() < 2 || setup.slots.size() > 8 || setup.map.empty() || setup.map.size() > 60)
    {
        snprintf(status_, sizeof(status_), "A skirmish needs 2 to 4 players.");
        return false;
    }
    int localSlot = -1;
    for (size_t i = 0; i < setup.slots.size() && localSlot < 0; ++i)
        if (setup.slots[i].bot.empty())
            localSlot = int(i);
    if (localSlot < 0)
    {
        snprintf(status_, sizeof(status_), "No human player in the setup.");
        return false;
    }
    char path[192], err[160];
    snprintf(path, sizeof(path), "%s%s.pack", dataDir_, setup.map.c_str());
    skFactions_.clear(); // the loaders below read these: a mission has none
    skLocalFaction_.clear();
    sounds_.SetSkirmish(std::vector<std::string>(), std::string());
    delete mission_;
    mission_ = new LiveScene();
    // Installs the pack's palette (default player banks) in fb, then the sprites and terrain of every faction.
    if (!mission_->Load(path, fb, err, sizeof(err)))
    {
        snprintf(status_, sizeof(status_), "%.90s", err);
        LogLine("skirmish: %s: %s", path, err);
        delete mission_;
        mission_ = NULL;
        return false;
    }
    PackFile pack;
    char suffix[16];
    snprintf(suffix, sizeof(suffix), "@%d", int(setup.slots.size() & 31)); // the simulation entries of this player count
    pack.SetEntrySuffix(suffix);
    delete world_;
    world_ = new SimWorld();
    if (!pack.Load(path, err, sizeof(err), 16384) || !world_->Load(pack, err, sizeof(err)) ||
        !world_->SkirmishStart(pack, setup, err, sizeof(err)) || !world_->StartScript(pack, err, sizeof(err)))
    {
        snprintf(status_, sizeof(status_), "%.90s", err[0] ? err : "The skirmish world could not be built.");
        LogLine("skirmish: %s world: %s", path, status_);
        delete world_;
        world_ = NULL;
        return false;
    }

    // The slot players: SimWorld player indices (the slots are the players with a spawn point, in lobby order).
    skFirstPlayer_ = -1;
    for (int p = 0; p < world_->PlayerCount() && skFirstPlayer_ < 0; ++p)
        if (world_->SkirmishSpawn(p) > 0)
            skFirstPlayer_ = p;
    skPlayerCount_ = int(setup.slots.size());
    if (skFirstPlayer_ < 0 || skFirstPlayer_ + skPlayerCount_ > world_->PlayerCount())
    {
        snprintf(status_, sizeof(status_), "The skirmish players are not in the world.");
        delete world_;
        world_ = NULL;
        return false;
    }
    std::vector<std::string> bankNames;
    std::vector<std::pair<std::string, std::string> > ownerKeys;
    for (int i = 0; i < skPlayerCount_; ++i)
    {
        const int p = skFirstPlayer_ + i;
        const std::string faction = world_->SkirmishFactionName(world_->SkirmishFaction(p));
        bankNames.push_back(world_->PlayerName(p));
        ownerKeys.push_back(std::make_pair(std::string(world_->PlayerName(p)), faction));
        bool known = false;
        for (size_t k = 0; k < skFactions_.size(); ++k)
            known = known || skFactions_[k] == faction;
        if (!known)
            skFactions_.push_back(faction);
        if (i == localSlot)
            skLocalFaction_ = faction;
    }
    localPlayer_ = world_->PlayerName(skFirstPlayer_ + localSlot);
    SetPlayerBanks(bankNames);
    SkirmishBanks(fb, pack, setup);
    ui_.SetPalette(fb);
    sounds_.SetSkirmish(skFactions_, skLocalFaction_);

    if (!LoadImages(pack) || !LoadGameArt(pack))
    {
        if (!status_[0])
            snprintf(status_, sizeof(status_), "The skirmish art is unreadable.");
        LogLine("skirmish: %s", status_);
        delete world_;
        world_ = NULL;
        return false;
    }
    // Starting units exist already (SkirmishStart): their art, selection slots.
    SyncActors();
    sounds_.SetOwnerKeys(ownerKeys);
    {
        std::vector<std::pair<std::string, int> > groups;
        for (int i = 0; i < skPlayerCount_; ++i)
            groups.push_back(std::make_pair(std::string(world_->PlayerName(skFirstPlayer_ + i)),
                                            FactionMask(world_->SkirmishFactionName(world_->SkirmishFaction(skFirstPlayer_ + i)))));
        FxSetFactions(groups);
    }
    skSetup_ = setup;
    skLocalSlot_ = localSlot;
    orders_.clear();
    SaveStartSkirmish(); // save/load
    placing_.clear();
    resultTick_ = -1;
    cameraSeen_ = 0;
    if (replayPath_[0])
    {
        if (replay_.Load(replayPath_, *world_))
            LogLine("game: replaying %u orders from %s", (unsigned)replay_.Count(), replayPath_);
        else
            LogLine("game: cannot read replay %s", replayPath_);
    }
    else
        replay_ = OrderFile();
    speechSeen_ = 0;
    readyTypes_.clear();
    displayCash_ = localIndex_ >= 0 ? world_->PlayerCash(localIndex_) + world_->PlayerResources(localIndex_) : 0;
    simTick_ = 0;
    BuildingsTick();
    // The camera on the local player's start (its first actor: the base / MCV at the spawn point).
    camera_.x = 100;
    camera_.y = 50;
    bool centred = false;
    for (size_t i = 0; i < world_->Actors().size(); ++i)
    {
        const SimWorld::Actor& a = world_->Actors()[i];
        if (a.ownerIndex != localIndex_ || !a.inWorld || !world_->HasPosition(a))
            continue;
        if (strcmp(a.type.c_str(), "mcv") != 0 && centred)
            continue; // the MCV (the base at the spawn point) is where the camera starts, else the first actor
        const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kH;
        camera_.x = (a.pos.x - world_->BoundsX() * 1024) * 32 / 1024 - kW / 2;
        camera_.y = (a.pos.y - world_->BoundsY() * 1024) * 32 / 1024 - kH / 2;
        camera_.x = camera_.x < 0 ? 0 : camera_.x > maxX ? maxX : camera_.x;
        camera_.y = camera_.y < 0 ? 0 : camera_.y > maxY ? maxY : camera_.y;
        centred = true;
        if (strcmp(a.type.c_str(), "mcv") == 0)
            break;
    }
    for (size_t i = 0; i < world_->Actors().size(); ++i)
        if (world_->Actors()[i].ownerIndex == localIndex_)
            LogLine("skirmish:   own actor #%lu %s at %d,%d", (unsigned long)world_->Actors()[i].id, world_->Actors()[i].type.c_str(), int(world_->Actors()[i].cell.X()), int(world_->Actors()[i].cell.Y()));
    LogLine("skirmish: %s started: local player %s (%s, slot %d), %d players, %d factions", setup.map.c_str(), localPlayer_.c_str(),
            skLocalFaction_.c_str(), localSlot, skPlayerCount_, int(skFactions_.size()));
    return true;
}

bool Game::StartSkirmishByFile(const char* path, FrameBuffer& fb)
{
    SkirmishSetup setup;
    if (!OrderFile::ReadSkirmish(path, &setup) || !StartSkirmish(setup, fb))
    {
        LogLine("game: cannot start the skirmish of %s: %s", path, status_);
        return false;
    }
    skirmishGame_ = true;
    skOverHidden_ = false;
    screen_ = PLAYING;
    return true;
}

void Game::LeaveSkirmish(FrameBuffer& fb)
{
    char err[64];
    if (background_.RestorePalette(fb, err, sizeof(err)))
        ui_.SetPalette(fb);
    skirmishGame_ = false;
    screen_ = SK_LOBBY;
}

uint32_t Game::SimPeriodUs() const
{
    static const char* const kIds[6] = { "slowest", "slower", "default", "fast", "faster", "fastest" };
    static const uint32_t kMs[6] = { 80, 50, 40, 35, 30, 20 };
    if (!skirmishGame_ || screen_ == SK_LOBBY)
        return 40000;
    for (size_t i = 0; i < skSetup_.options.size(); ++i)
        if (skSetup_.options[i].first == "gamespeed")
            for (int k = 0; k < 6; ++k)
                if (skSetup_.options[i].second == kIds[k])
                    return kMs[k] * 1000u;
    return 40000;
}

// 0 undecided, 1 the local player won, 2 lost (conquest: ConquestVictoryConditions via the player's WinState).
int Game::SkirmishResult() const
{
    if (!world_ || localIndex_ < 0 || !world_->SkirmishActive())
        return 0;
    return world_->SkirmishWinState(localIndex_);
}

} // namespace openra_port
