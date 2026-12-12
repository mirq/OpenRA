// game/controls.cpp -- package D: the player's controls (see game.h "package D").
//
// Hotkeys follow mods/d2k/hotkeys.yaml + mods/common/hotkeys/*.yaml where the Amiga keyboard has the key:
//   S stop, D guard, A attack move, F deploy / primary building, Z sell mode, C repair mode, Q select all units,
//   W select units of the selection's types, H next base, N next harvester, Help (the Amiga has no Home) to the
//   selection, E R T Y I U O the production tabs, 1..9 0 control groups (Ctrl create, Ctrl+Shift add, Shift combine,
//   Alt jump, a double tap jumps), Ctrl click force fire, Alt click force move, Shift click toggles the selection.
// Every order the player gives is queued as a PendingOrder and reaches the simulation at SimWorld::OrderTick like
// the clicks of game.cpp do (ExecuteChromeOrder in SimTick), through the same Issue* functions the replays and the
// parity harness use.
#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../engine/activity.h"
#include "../engine/log.h"

namespace openra_port {

namespace {

const int kScreenW = LiveScene::kViewW;
const int kScreenH = LiveScene::kViewH;

// Sidebar buttons: ingame-player.yaml TOP_BUTTONS (container 16, 236 in the sidebar), REPAIR_BUTTON x 29, SELL_BUTTON x 54.
const int kButtonY = 236, kRepairX = 16 + 29, kSellX = 16 + 54, kPowerX = 16 + 133, kButtonW = 34, kButtonH = 35; // POWER_BUTTON x 133 (simgaps)

// 20 frames (0.4 s at 50 Hz): a second press this soon is a double tap / double click.
const long kMultiTapFrames = 20;

// Hotkey of the production tabs (ProductionTypeBuilding E, Upgrade R, Infantry T, Vehicle Y, Aircraft U, Tank I,
// Merchant O) as the sidebar's tab order: building, upgrade, infantry, vehicle, armor, aircraft, starport.
inline KeyCode Letter(char c) { return KeyCode(KEY_A + (c - 'a')); }

struct TabKey { KeyCode key; int tab; };
const TabKey kTabKeys[] = { { Letter('e'), 0 }, { Letter('r'), 1 }, { Letter('t'), 2 }, { Letter('y'), 3 },
                            { Letter('i'), 4 }, { Letter('u'), 5 }, { Letter('o'), 6 } };

} // namespace

// ---------------------------------------------------------------- orders

void Game::QueueOrder(int kind, int actor, int target, CPos cell, const char* type)
{
    PendingOrder o;
    o.tick = SimWorld::OrderTick(simTick_);
    o.actor = actor;
    o.target = target;
    o.cell = cell;
    o.kind = kind;
    if (type)
        o.type = type;
    orders_.push_back(o);
    static const char* const kNames[] = { "STOP", "GUARD", "ATTACKMOVE", "FORCEFIRE", "SELL", "REPAIRBUILDING", "CAPTURE",
                                          "CANCELPROD", "PAUSEPROD", "PRIMARY", "FORCEMOVE", "SCATTER", "POWERDOWN", "STANCE",
                                          "FORCEFIREGROUND", "ATTACKFROZEN", "CAPTUREFROZEN" };
    LogLine("ctl: order %s actor %d target %d cell %d,%d '%s' at sim tick %ld (due %ld)", kind >= ORDER_STOP && kind <= ORDER_CAPTUREFROZEN ?
            kNames[kind - ORDER_STOP] : "?", actor, target, cell.X(), cell.Y(), type ? type : "", simTick_, o.tick);
}

// SimTick: the order's turn (before world_->Tick, like every other order). The actor may have died since the click.
void Game::ExecuteChromeOrder(const PendingOrder& o)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    if (o.kind == ORDER_CANCELPROD)
    {
        SaveRecordOrder(o); // save/load: recorded exactly when applied
        world_->CancelProduction(localIndex_, o.type.c_str(), o.target);
        return;
    }
    if (o.kind == ORDER_PAUSEPROD)
    {
        SaveRecordOrder(o);
        world_->PauseProduction(localIndex_, o.type.c_str(), o.target != 0);
        return;
    }
    if (o.actor < 0 || size_t(o.actor) >= actors.size() || !actors[size_t(o.actor)].inWorld || actors[size_t(o.actor)].isDead)
        return;
    // save/load: record the order exactly when it applies (after the checks below), so a replay of the save
    // reproduces the live game; the order file applies the same SimWorld calls.
    switch (o.kind)
    {
        case ORDER_STOP: SaveRecordOrder(o); world_->IssueStop(o.actor); break;
        case ORDER_SCATTER: SaveRecordOrder(o); world_->IssueScatter(o.actor); break;
        case ORDER_ATTACKFROZEN: // gaps-sim: Target.FromFrozenActor (re-checked: the frozen actor may be gone by now)
            if (world_->FrozenTargetable(localIndex_, o.target) && world_->CanAttackFrozen(o.actor, o.target, o.type == "force"))
            {
                SaveRecordOrder(o);
                world_->IssueAttackFrozen(o.actor, o.target, o.type == "force");
            }
            break;
        case ORDER_CAPTUREFROZEN:
            if (world_->FrozenTargetable(localIndex_, o.target) && world_->CanCaptureFrozen(o.actor, o.target))
            {
                SaveRecordOrder(o);
                world_->IssueCaptureFrozen(o.actor, o.target);
            }
            break;
        case ORDER_GUARD: SaveRecordOrder(o); world_->IssueGuard(o.actor, o.target); break;
        case ORDER_ATTACKMOVE: SaveRecordOrder(o); world_->IssueAttackMoveAt(o.actor, o.cell); break;
        case ORDER_FORCEFIRE:
            if (actors[size_t(o.target)].inWorld)
            {
                SaveRecordOrder(o);
                world_->IssueAttackAt(o.actor, o.target, true);
            }
            break;
        case ORDER_FORCEMOVE: SaveRecordOrder(o); world_->IssueMoveAt(o.actor, o.cell); break;
        // simgaps (engine/simgaps.cpp): the PowerDown order, SetUnitStance (target = the stance), force fire at a cell
        case ORDER_POWERDOWN:
            if (world_->CanPowerDown(actors[size_t(o.actor)]) && actors[size_t(o.actor)].owner == localPlayer_)
            {
                SaveRecordOrder(o);
                world_->IssuePowerDown(o.actor);
                // ToggleConditionOnOrder: EnabledSound (DisablePower) when now powered down, DisabledSound (EnablePower) when back up
                sounds_.PlaySpeech(actors[size_t(o.actor)].powerDown ? "DisablePower" : "EnablePower");
            }
            break;
        case ORDER_STANCE:
            if (world_->HasAutoTarget(actors[size_t(o.actor)]) && actors[size_t(o.actor)].owner == localPlayer_)
            {
                SaveRecordOrder(o);
                world_->IssueSetStance(o.actor, o.target);
            }
            break;
        case ORDER_FORCEFIREGROUND:
            if (world_->HasAttack(actors[size_t(o.actor)]) && actors[size_t(o.actor)].owner == localPlayer_)
            {
                SaveRecordOrder(o);
                world_->IssueAttackGround(o.actor, o.cell);
            }
            break;
        case ORDER_SELL:
            if (world_->SellSafe(actors[size_t(o.actor)]))
            {
                SaveRecordOrder(o);
                world_->Sell(o.actor); // Sellable: refuses what is not sellable now
            }
            break;
        case ORDER_REPAIRBUILDING: SaveRecordOrder(o); world_->RepairBuilding(o.actor, localIndex_); break;
        case ORDER_CAPTURE:
            if (world_->CanCapture(actors[size_t(o.actor)], actors[size_t(o.target)]))
            {
                SaveRecordOrder(o);
                world_->IssueCaptureAt(o.actor, o.target);
            }
            break;
        case ORDER_PRIMARY:
            SaveRecordOrder(o);
            world_->SetPrimaryBuilding(o.actor, !world_->IsPrimaryBuilding(actors[size_t(o.actor)]));
            break;
        default: break;
    }
}

// ProductionPaletteWidget.HandleRightClick: an item that has not started, is done or is on hold is cancelled at
// once; one in progress is put on hold. Ctrl cancels the whole queue, Shift five items.
void Game::ProductionRightClick(int queue, const std::string& type, bool ctrl, bool shift)
{
    if (world_->QueueIsBulk(localIndex_, queue))
        return; // the starport's ReturnOrder is not ported
    SimQueueItem first;
    memset(&first, 0, sizeof(first));
    bool any = false;
    const int n = world_->QueueItemCountAt(localIndex_, queue);
    for (int q = 0; q < n && !any; ++q)
    {
        SimQueueItem it;
        if (world_->QueueItemAt(localIndex_, queue, q, &it) && type == it.type)
        {
            first = it;
            any = true;
        }
    }
    if (!any)
        return;
    if (first.paused || first.done || first.totalCost == first.remainingCost)
    {
        QueueOrder(ORDER_CANCELPROD, -1, ctrl ? n : shift ? 5 : 1, CPos::Make(0, 0, 0), type.c_str());
        sounds_.PlaySpeech("Cancelled"); // CancelledAudio
    }
    else
    {
        QueueOrder(ORDER_PAUSEPROD, -1, 1, CPos::Make(0, 0, 0), type.c_str());
        sounds_.PlaySpeech("OnHold"); // OnHoldAudio
    }
}

// ---------------------------------------------------------------- selection

int Game::ActorUnderMouse(const InputState& in)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    int best = -1;
    for (size_t i = 0; i < actors.size(); ++i)
    {
        int x, y, w, h;
        // Selectable.Bounds (SelectionBounds); an actor the player does not see cannot be pointed at.
        if (!Seen(actors[i]) || !SelectionBounds(actors[i], false, &x, &y, &w, &h) ||
            in.mouseX < x || in.mouseX >= x + w || in.mouseY < y || in.mouseY >= y + h)
            continue;
        if (best < 0 || actors[i].pos.y >= actors[size_t(best)].pos.y) // drawn last = on top
            best = int(i);
    }
    return best;
}

void Game::CenterOn(int x, int y)
{
    const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kScreenH;
    camera_.x = x - kScreenW / 2; // Viewport.Center: the window's centre, under the sidebar as the script camera
    camera_.y = y - kScreenH / 2;
    camera_.x = camera_.x < 0 ? 0 : camera_.x > maxX ? maxX : camera_.x;
    camera_.y = camera_.y < 0 ? 0 : camera_.y > maxY ? maxY : camera_.y;
}

static void ActorWorldPx(const SimWorld& w, const SimWorld::Actor& a, int* x, int* y)
{
    *x = (a.pos.x - w.BoundsX() * 1024) * 32 / 1024;
    *y = (a.pos.y - a.pos.z - w.BoundsY() * 1024) * 32 / 1024;
}

// Viewport.Center(actors): the middle of their positions.
void Game::CenterOnSelection()
{
    long sx = 0, sy = 0;
    int n = 0;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t i = 0; i < actors.size(); ++i)
        if (unitSelected_[i] && actors[i].inWorld)
        {
            int x, y;
            ActorWorldPx(*world_, actors[i], &x, &y);
            sx += x;
            sy += y;
            ++n;
        }
    if (n > 0)
        CenterOn(int(sx / n), int(sy / n));
}

void Game::Select(const InputState& in)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const bool box = abs(in.mouseX - pressX_) > 4 || abs(in.mouseY - pressY_) > 4;
    const int x0 = pressX_ < in.mouseX ? pressX_ : in.mouseX, x1 = pressX_ ^ in.mouseX ^ x0;
    const int y0 = pressY_ < in.mouseY ? pressY_ : in.mouseY, y1 = pressY_ ^ in.mouseY ^ y0;
    const bool shift = in.Active(KEY_SHIFT), ctrl = in.Active(KEY_CTRL);
    // A click picks the own unit under the pointer, else an own building (OpenRA's selection prefers units; Selectable
    // Priority 10 / 8 / 6 units over 4 / 2 buildings); a box picks units only. Both test Selectable.Bounds.
    int clicked = -1, clickedBuilding = -1;
    for (size_t i = 0; i < actors.size(); ++i)
    {
        int x, y, w, h;
        if (actors[i].owner != localPlayer_ || !SelectionBounds(actors[i], false, &x, &y, &w, &h))
            continue;
        if (!box && in.mouseX >= x && in.mouseX < x + w && in.mouseY >= y && in.mouseY < y + h)
        {
            if (actors[i].mobileType >= 0)
                clicked = int(i);
            else
                clickedBuilding = int(i);
        }
    }
    if (clicked < 0)
        clicked = clickedBuilding;
    // Ctrl-click and a double click select every actor of the clicked type on screen (SelectionSameType).
    const bool sameType = !box && clicked >= 0 &&
                          (ctrl || (clicked == pd_.lastClickActor && pd_.frame - pd_.lastClickFrame <= kMultiTapFrames));
    if (!box)
    {
        pd_.lastClickActor = clicked;
        pd_.lastClickFrame = pd_.frame;
    }
    for (size_t i = 0; i < actors.size(); ++i)
    {
        int x, y, w, h;
        bool pick = false;
        if (box)
        {
            // ScreenMap.MouseActorsInBox: any overlap of the mouse bounds with the box
            pick = actors[i].owner == localPlayer_ && actors[i].mobileType >= 0 && SelectionBounds(actors[i], false, &x, &y, &w, &h) &&
                   x <= x1 && x + w > x0 && y <= y1 && y + h > y0;
        }
        else if (sameType)
        {
            pick = actors[i].owner == localPlayer_ && actors[i].type == actors[size_t(clicked)].type &&
                   SelectionBounds(actors[i], false, &x, &y, &w, &h) && x < kMapViewW && x + w > 0 && y < kScreenH && y + h > 0;
        }
        else
            pick = int(i) == clicked;
        if (shift)
        {
            // Selection.Combine: a box adds, a click toggles
            if (box || sameType)
                unitSelected_[i] = unitSelected_[i] || pick;
            else if (pick)
                unitSelected_[i] = !unitSelected_[i];
        }
        else
            unitSelected_[i] = pick;
    }
    // The first selected unit answers (OpenRA voices the selection once).
    for (size_t i = 0; i < actors.size(); ++i)
        if (unitSelected_[i])
        {
            sounds_.PlayVoice(actors[i].type, actors[i].owner, "Select");
            break;
        }
}

// SelectAllUnits (Q): the own combat units on screen, else (nothing new) across the map; SelectUnitsByType (W):
// the selection's types on screen, else across the map. shortcut: Selectable.Priority is approximated by "has a
// weapon" (units over buildings, armed over unarmed).
void Game::SelectUnitsOnScreen(bool sameTypeAsSelection)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const size_t n = actors.size();
    int selectedCount = 0;
    for (size_t i = 0; i < n; ++i)
        selectedCount += unitSelected_[i] ? 1 : 0;
    if (sameTypeAsSelection && selectedCount == 0)
        return;
    std::vector<uint8_t>& want = pd_.wanted;
    want.assign(n, 0);
    for (int pass = 0; pass < 2; ++pass) // 0: on screen, 1: the whole map
    {
        int count = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const SimWorld::Actor& a = actors[i];
            bool w = a.inWorld && a.owner == localPlayer_ && ImageFor(i) >= 0 && a.mobileType >= 0;
            if (w && sameTypeAsSelection)
            {
                w = false;
                for (size_t k = 0; k < n && !w; ++k)
                    w = unitSelected_[k] && actors[k].type == a.type;
            }
            else if (w)
                w = world_->HasAttack(a);
            int x, y, bw, bh;
            if (w && pass == 0)
                w = SelectionBounds(a, false, &x, &y, &bw, &bh) && x < kMapViewW && x + bw > 0 && y < kScreenH && y + bh > 0;
            want[i] = w ? 1 : 0;
            count += w ? 1 : 0;
        }
        if (pass == 0 && count <= selectedCount)
            continue;
        bool first = true;
        for (size_t i = 0; i < n; ++i)
        {
            if (want[i] && first)
            {
                sounds_.PlayVoice(actors[i].type, actors[i].owner, "Select");
                first = false;
            }
            unitSelected_[i] = want[i] != 0;
        }
        return;
    }
}

// ControlGroups.SelectControlGroup / CombineSelectionWithControlGroup
void Game::SelectGroup(int g, bool add)
{
    std::vector<int>& group = pd_.groups[g];
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t k = 0; k < group.size();)
    {
        const SimWorld::Actor& a = actors[size_t(group[k])];
        if (!a.inWorld || a.owner != localPlayer_) // ControlGroups.Tick: gone or no longer ours
            group.erase(group.begin() + long(k));
        else
            ++k;
    }
    if (!add)
        for (size_t i = 0; i < actors.size(); ++i)
            unitSelected_[i] = false;
    bool first = true;
    for (size_t k = 0; k < group.size(); ++k)
    {
        if (first && !unitSelected_[size_t(group[k])])
            sounds_.PlayVoice(actors[size_t(group[k])].type, actors[size_t(group[k])].owner, "Select");
        first = false;
        unitSelected_[size_t(group[k])] = true;
    }
}

// ---------------------------------------------------------------- hotkeys and modes

void Game::ResetControls()
{
    pd_.mode = MODE_NONE;
    for (int g = 0; g < 10; ++g)
        pd_.groups[g].clear();
    pd_.typeOf.clear();
    pd_.lastGroup = -1;
    pd_.lastGroupFrame = pd_.lastClickFrame = -1000;
    pd_.lastClickActor = -1;
    pd_.baseCycle = pd_.harvesterCycle = 0;
    pd_.wanted.reserve(world_ ? world_->Actors().capacity() + 64 : 1024);
}

// Esc: World.CancelInputMode. A placement and a support power target are always given up (the pause menu then opens);
// an armed order mode consumes the key.
bool Game::CancelChromeMode()
{
    placing_.clear();
    powerTarget_.clear();
    if (pd_.mode == MODE_NONE)
        return false;
    pd_.mode = MODE_NONE;
    return true;
}

void Game::ControlsFrame(InputState& in)
{
    ++pd_.frame;
    if (localIndex_ < 0 || unitSelected_.size() != world_->Actors().size())
        return;
    if (!placing_.empty() || !powerTarget_.empty())
        pd_.mode = MODE_NONE;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const bool ctrl = in.Active(KEY_CTRL), shift = in.Active(KEY_SHIFT), alt = in.Active(KEY_ALT);
    const CPos none = CPos::Make(0, 0, 0);
    // ---- control groups (ControlGroupsWidget): keys 1..9 are groups 0..8, key 0 is group 9
    for (int d = 0; d < 10; ++d)
    {
        const KeyCode key = KeyCode(KEY_0 + (d == 9 ? 0 : d + 1));
        if (!in.keyPressed[key])
            continue;
        std::vector<int>& group = pd_.groups[d];
        if (ctrl)
        {
            // CreateControlGroup (Ctrl) replaces the group; AddSelectionToControlGroup (Ctrl+Shift) appends
            if (!shift)
                group.clear();
            bool any = false;
            for (size_t i = 0; i < actors.size(); ++i)
                any = any || unitSelected_[i];
            if (!any)
                continue;
            for (int g = 0; g < 10; ++g)
                for (size_t k = 0; k < pd_.groups[g].size();)
                    if (unitSelected_[size_t(pd_.groups[g][k])])
                        pd_.groups[g].erase(pd_.groups[g].begin() + long(k));
                    else
                        ++k;
            for (size_t i = 0; i < actors.size(); ++i)
                if (unitSelected_[i] && actors[i].owner == localPlayer_ && group.size() < 256)
                    group.push_back(int(i));
        }
        else if (alt)
            JumpToGroup(d);
        else if (shift)
            SelectGroup(d, true);
        else
        {
            SelectGroup(d, false);
            if (pd_.lastGroup == d && pd_.frame - pd_.lastGroupFrame <= kMultiTapFrames)
                JumpToGroup(d); // MultiTapCount >= 2 centres on the group
            pd_.lastGroup = d;
            pd_.lastGroupFrame = pd_.frame;
        }
    }
    if (ctrl && !shift && !alt && in.keyPressed[Letter('x')])
    {
        // Scatter (Ctrl+X): every selected unit steps aside
        for (size_t i = 0; i < actors.size(); ++i)
            if (unitSelected_[i] && actors[i].inWorld && actors[i].mobileType >= 0)
                QueueOrder(ORDER_SCATTER, int(i), -1, none, NULL);
    }
    if (alt && !ctrl && !shift)
    {
        // StanceAttackAnything Alt+A, StanceDefend Alt+S, StanceReturnFire Alt+D, StanceHoldFire Alt+F (mods/common/hotkeys/game.yaml):
        // StanceSelectorLogic orders SetUnitStance on every selected own actor with AutoTarget
        const int stance = in.keyPressed[Letter('a')] ? 3 : in.keyPressed[Letter('s')] ? 2 : in.keyPressed[Letter('d')] ? 1 :
                           in.keyPressed[Letter('f')] ? 0 : -1;
        for (size_t i = 0; stance >= 0 && i < actors.size(); ++i)
            if (unitSelected_[i] && actors[i].inWorld && actors[i].owner == localPlayer_ && world_->HasAutoTarget(actors[i]))
                QueueOrder(ORDER_STANCE, int(i), stance, none, NULL);
    }
    if (ctrl || alt)
        return;
    if (shift)
        return; // Shift only modifies clicks, and a Shift press must not trigger a letter's order
    // ---- unit orders
    if (in.keyPressed[Letter('s')])
    {
        for (size_t i = 0; i < actors.size(); ++i)
            if (unitSelected_[i] && actors[i].inWorld && (actors[i].mobileType >= 0 || world_->HasAttack(actors[i])))
                QueueOrder(ORDER_STOP, int(i), -1, none, NULL);
    }
    if (in.keyPressed[Letter('d')])
    {
        bool any = false;
        for (size_t i = 0; i < actors.size(); ++i)
            any = any || (unitSelected_[i] && actors[i].inWorld && world_->HasGuard(actors[i]));
        pd_.mode = any && pd_.mode != MODE_GUARD ? MODE_GUARD : MODE_NONE;
    }
    if (in.keyPressed[Letter('a')])
    {
        bool any = false;
        for (size_t i = 0; i < actors.size(); ++i)
            any = any || (unitSelected_[i] && actors[i].inWorld && world_->HasAttackMove(actors[i]));
        pd_.mode = any && pd_.mode != MODE_ATTACKMOVE ? MODE_ATTACKMOVE : MODE_NONE;
    }
    if (in.keyPressed[Letter('f')])
    {
        // Deploy: Transforms' DeployTransform (the mcv), PrimaryBuilding's "PrimaryProducer" (a production building)
        for (size_t i = 0; i < actors.size(); ++i)
        {
            if (!unitSelected_[i] || !actors[i].inWorld || actors[i].eco < 0)
                continue;
            const EcoInfo& e = world_->EcoOf(actors[i]);
            if (e.hasTransform && world_->CanDeployTransform(int(i)))
                QueueOrder(ORDER_DEPLOY, int(i), -1, none, NULL);
            else if (e.primaryBuilding)
                QueueOrder(ORDER_PRIMARY, int(i), -1, none, NULL);
        }
    }
    if (in.keyPressed[Letter('z')])
    {
        pd_.mode = pd_.mode == MODE_SELL ? MODE_NONE : MODE_SELL;
        placing_.clear();
    }
    if (in.keyPressed[Letter('c')])
    {
        pd_.mode = pd_.mode == MODE_REPAIR ? MODE_NONE : MODE_REPAIR;
        placing_.clear();
    }
    if (in.keyPressed[Letter('x')])
    {
        // PowerDown (X): the global button order generator
        pd_.mode = pd_.mode == MODE_POWERDOWN ? MODE_NONE : MODE_POWERDOWN;
        placing_.clear();
    }
    // ---- selection and view
    if (in.keyPressed[Letter('q')])
        SelectUnitsOnScreen(false);
    if (in.keyPressed[Letter('w')])
        SelectUnitsOnScreen(true);
    if (in.keyPressed[KEY_HELP])
        CenterOnSelection();
    if (in.keyPressed[Letter('h')] || in.keyPressed[Letter('n')])
    {
        // CycleBase / CycleHarvesters: select the next own construction yard / harvester and look at it.
        const bool bases = in.keyPressed[Letter('h')];
        int& cycle = bases ? pd_.baseCycle : pd_.harvesterCycle;
        const size_t n = actors.size();
        for (size_t step = 1; step <= n; ++step)
        {
            const size_t i = (size_t(cycle) + step) % n;
            const SimWorld::Actor& a = actors[i];
            if (!a.inWorld || a.owner != localPlayer_ || a.eco < 0 || ImageFor(i) < 0)
                continue;
            // shortcut: "a base" is a construction yard (BaseBuilding in the rules), by type name
            if (bases ? a.type.compare(0, 4, "cony") != 0 && a.type.compare(0, 13, "construction_") != 0 : !world_->EcoOf(a).harvester)
                continue;
            for (size_t k = 0; k < n; ++k)
                unitSelected_[k] = k == i;
            int x, y;
            ActorWorldPx(*world_, a, &x, &y);
            CenterOn(x, y);
            cycle = int(i);
            break;
        }
    }
    for (size_t k = 0; k < sizeof(kTabKeys) / sizeof(kTabKeys[0]); ++k)
        if (in.keyPressed[kTabKeys[k].key])
            productionTab_ = kTabKeys[k].tab; // DrawSidebar keeps it only while that tab has items
}

void Game::JumpToGroup(int g)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    long sx = 0, sy = 0;
    int n = 0;
    for (size_t k = 0; k < pd_.groups[g].size(); ++k)
    {
        const SimWorld::Actor& a = actors[size_t(pd_.groups[g][k])];
        if (!a.inWorld)
            continue;
        int x, y;
        ActorWorldPx(*world_, a, &x, &y);
        sx += x;
        sy += y;
        ++n;
    }
    if (n > 0)
        CenterOn(int(sx / n), int(sy / n));
}

// The left click of an armed order mode (OrderGenerators: Sell, Repair, Guard, AttackMove); a right click gives up.
void Game::ModeClick(const InputState& in)
{
    if (in.mouseReleased[MOUSE_RIGHT])
    {
        pd_.mode = MODE_NONE;
        return;
    }
    if (!in.mouseReleased[MOUSE_LEFT] || in.mouseX >= kMapViewW || pressX_ >= kMapViewW)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const int hover = ActorUnderMouse(in);
    const int cx = (in.mouseX + camera_.x) / 32 + world_->BoundsX(), cy = (in.mouseY + camera_.y) / 32 + world_->BoundsY();
    const bool own = hover >= 0 && actors[size_t(hover)].owner == localPlayer_;
    switch (pd_.mode)
    {
        case MODE_SELL:
            // SellOrderGenerator: stays armed for the next building
            if (own && world_->SellSafe(actors[size_t(hover)]))
            {
                QueueOrder(ORDER_SELL, hover, -1, CPos::Make(cx, cy, 0), NULL);
                sounds_.PlaySpeech("Selling");
            }
            break;
        case MODE_REPAIR:
            if (own && actors[size_t(hover)].eco >= 0 && world_->EcoOf(actors[size_t(hover)]).repairable &&
                (actors[size_t(hover)].hp < world_->MaxHp(actors[size_t(hover)]) || world_->RepairActive(actors[size_t(hover)])))
                QueueOrder(ORDER_REPAIRBUILDING, hover, -1, CPos::Make(cx, cy, 0), NULL);
            break;
        case MODE_POWERDOWN:
            // PowerDownOrderGenerator: stays armed; an own building with the toggle (not disabled / paused)
            if (own && world_->CanPowerDown(actors[size_t(hover)]))
                QueueOrder(ORDER_POWERDOWN, hover, -1, CPos::Make(cx, cy, 0), NULL);
            break;
        case MODE_GUARD:
            if (own && world_->GuardableRange(actors[size_t(hover)]) >= 0)
            {
                for (size_t i = 0; i < actors.size(); ++i)
                    if (unitSelected_[i] && int(i) != hover && actors[i].inWorld && world_->HasGuard(actors[i]))
                        QueueOrder(ORDER_GUARD, int(i), hover, CPos::Make(cx, cy, 0), NULL);
                pd_.mode = MODE_NONE;
            }
            break;
        case MODE_ATTACKMOVE:
            for (size_t i = 0; i < actors.size(); ++i)
                if (unitSelected_[i] && actors[i].inWorld && world_->HasAttackMove(actors[i]))
                    QueueOrder(ORDER_ATTACKMOVE, int(i), -1, CPos::Make(cx, cy, 0), NULL);
            pd_.mode = MODE_NONE;
            break;
        default: break;
    }
}

// A right click that is not a plain move / attack: Alt forces a move, Ctrl a force fire, an engineer captures.
// Returns true when it queued the order for this unit (OrderMove then skips its own).
bool Game::ModifiedUnitOrder(const InputState& in, int unit, int hover, bool enemy, int cx, int cy)
{
    (void)enemy;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const SimWorld::Actor& a = actors[size_t(unit)];
    const CPos cell = CPos::Make(cx, cy, 0);
    if (in.Active(KEY_ALT))
    {
        // TargetModifiers.ForceMove: a move to the cell, whatever stands there
        if (a.mobileType < 0)
            return false;
        QueueOrder(ORDER_FORCEMOVE, unit, -1, cell, NULL);
        sounds_.PlayVoice(a.type, a.owner, "Action");
        return true;
    }
    if (in.Active(KEY_CTRL) && world_->HasAttack(a) && (hover < 0 || hover == unit || world_->ForceFireIgnoresActors(a)))
    {
        // AttackOrderTargeter.CanTargetLocation: Ctrl on terrain is a force fire at the cell (Target.FromCell); a siege
        // tank's force fire at an actor is one at the cell under the pointer too (ForceFireIgnoresActors)
        if (!world_->CanAttackGround(a, cell))
            return false;
        QueueOrder(ORDER_FORCEFIREGROUND, unit, -1, cell, NULL);
        sounds_.PlayVoice(a.type, a.owner, "Action");
        return true;
    }
    // ---- gaps-ui hook (disabled): a right click on a frozen actor (OpenRA: Target.FromFrozenActor; AttackOrderTargeter /
    // CaptureOrderTargeter accept it while FrozenActor.IsValid). Needs the sim's frozen-target query (gaps-sim); until
    // FrozenTargetQueryAvailable() is true nothing happens. Then: attack = QueueOrder(<attack-frozen kind>, unit, frozen, ...),
    // capture likewise, recorded in saves like ORDER_FORCEFIRE.
    if (FrozenTargetQueryAvailable() && hover < 0)
    {
        const int frozen = FrozenActorAt(in.mouseX, in.mouseY);
        if (frozen >= 0 && world_->FrozenTargetable(localIndex_, frozen))
        {
            const bool force = in.Active(KEY_CTRL);
            if (!force && world_->CanCaptureFrozen(unit, frozen))
                QueueOrder(ORDER_CAPTUREFROZEN, unit, frozen, cell, NULL); // Captures' CanTargetFrozenActor
            else if (world_->CanAttackFrozen(unit, frozen, force))
                QueueOrder(ORDER_ATTACKFROZEN, unit, frozen, cell, force ? "force" : NULL); // AttackOrderTargeter
            else
                return false;
            sounds_.PlayVoice(a.type, a.owner, "Action");
            return true;
        }
    }
    // ---- end of the hook
    if (hover < 0 || hover == unit)
        return false;
    const SimWorld::Actor& t = actors[size_t(hover)];
    if (in.Active(KEY_CTRL))
    {
        // ForceAttack on any actor (own, allied, neutral)
        if (!world_->HasAttack(a) || !t.inWorld)
            return false;
        QueueOrder(ORDER_FORCEFIRE, unit, hover, cell, NULL);
        sounds_.PlayVoice(a.type, a.owner, "Action");
        return true;
    }
    if (world_->CanCapture(a, t))
    {
        // Captures' CaptureActor order (engineer onto an enemy / neutral building)
        QueueOrder(ORDER_CAPTURE, unit, hover, cell, NULL);
        sounds_.PlayVoice(a.type, a.owner, "Action");
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- the pointer

int Game::OrderCursor(const InputState& in)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const int hover = ActorUnderMouse(in);
    const bool own = hover >= 0 && actors[size_t(hover)].owner == localPlayer_;
    switch (pd_.mode)
    {
        case MODE_SELL:
            return own && world_->SellSafe(actors[size_t(hover)]) ?
                int(CURSOR_SELL) : int(CURSOR_SELL_BLOCKED);
        case MODE_REPAIR:
            return own && actors[size_t(hover)].eco >= 0 && world_->EcoOf(actors[size_t(hover)]).repairable &&
                   (actors[size_t(hover)].hp < world_->MaxHp(actors[size_t(hover)]) || world_->RepairActive(actors[size_t(hover)])) ?
                int(CURSOR_REPAIR) : int(CURSOR_REPAIR_BLOCKED);
        case MODE_POWERDOWN:
            return own && world_->CanPowerDown(actors[size_t(hover)]) ? int(CURSOR_POWERDOWN) : int(CURSOR_POWERDOWN_BLOCKED);
        case MODE_GUARD:
            return own && world_->GuardableRange(actors[size_t(hover)]) >= 0 ? int(CURSOR_GUARD) : int(CURSOR_GENERIC_BLOCKED);
        case MODE_ATTACKMOVE:
            return CURSOR_ATTACK;
        default: break;
    }
    if (!placing_.empty() || !powerTarget_.empty())
        return CURSOR_DEFAULT;
    int first = -1; // the first selected unit that can take orders
    bool armed = false;
    for (size_t i = 0; i < actors.size(); ++i)
        if (unitSelected_[i] && actors[i].inWorld)
        {
            first = first < 0 && actors[i].mobileType >= 0 ? int(i) : first;
            armed = armed || world_->HasAttack(actors[i]);
        }
    bool any = false;
    for (size_t i = 0; i < actors.size() && !any; ++i)
        any = unitSelected_[i] && actors[i].inWorld;
    if (hover >= 0 && own && actors[size_t(hover)].mobileType >= 0)
    {
        // Transforms' DeployOrderTargeter: a selected deployable unit under the pointer shows the deploy cursor
        if (unitSelected_[size_t(hover)] && actors[size_t(hover)].eco >= 0 && world_->EcoOf(actors[size_t(hover)]).hasTransform)
            return world_->CanDeployTransform(hover) ? int(CURSOR_DEPLOY) : int(CURSOR_DEPLOY_BLOCKED);
        return CURSOR_SELECT;
    }
    if (!any)
        return CURSOR_DEFAULT;
    if (in.Active(KEY_ALT) && first >= 0)
        return CURSOR_MOVE; // force move
    if (hover < 0 && in.Active(KEY_CTRL) && !in.Active(KEY_ALT))
    {
        // force fire on terrain: the attack cursor where a selected unit can hit the cell
        const CPos gcell = CPos::Make((in.mouseX + camera_.x) / 32 + world_->BoundsX(), (in.mouseY + camera_.y) / 32 + world_->BoundsY(), 0);
        for (size_t i = 0; i < actors.size(); ++i)
            if (unitSelected_[i] && actors[i].inWorld && world_->CanAttackGround(actors[i], gcell))
                return CURSOR_ATTACK;
    }
    if (hover >= 0)
    {
        if (in.Active(KEY_CTRL))
            return armed ? int(CURSOR_ATTACK) : int(CURSOR_GENERIC_BLOCKED); // force fire
        for (size_t i = 0; i < actors.size(); ++i)
            if (unitSelected_[i] && actors[i].inWorld && world_->CanCapture(actors[i], actors[size_t(hover)]))
                return CURSOR_CAPTURE;
        if (IsEnemy(actors[size_t(hover)]))
            return armed ? int(CURSOR_ATTACK) : int(CURSOR_GENERIC_BLOCKED);
    }
    if (first < 0)
        return CURSOR_DEFAULT; // a building: nothing to move
    // Mobile.MoveOrderTargeter: the blocked cursor outside the map and on explored cells the unit cannot enter
    const CPos cell = CPos::Make((in.mouseX + camera_.x) / 32 + world_->BoundsX(), (in.mouseY + camera_.y) / 32 + world_->BoundsY(), 0);
    if (!world_->CanStayInCell(cell) ||
        (world_->IsExplored(localIndex_, cell) && world_->MovementSpeedForCell(world_->ActorAt(first), cell) == 0))
        return CURSOR_MOVE_BLOCKED;
    return CURSOR_MOVE;
}

// ---------------------------------------------------------------- the sidebar's Repair and Sell buttons

// RepairOrderButtonLogic / SellOrderButtonLogic (ingame-player.yaml TOP_BUTTONS): a button arms its order generator,
// a second click (or Esc, or a right click on the map) disarms it; the "-active" icon while armed.
void Game::DrawOrderButtons(InputState& in, FrameBuffer& fb, int x0)
{
    static const char* const kNames[3] = { "order-repair", "order-sell", "order-power" };
    static const int kModes[3] = { MODE_REPAIR, MODE_SELL, MODE_POWERDOWN };
    for (int b = 0; b < 3; ++b)
    {
        const int bx = x0 + (b == 0 ? kRepairX : b == 1 ? kSellX : kPowerX), by = kButtonY;
        const int mode = kModes[b];
        char name[32];
        snprintf(name, sizeof(name), "%s%s", kNames[b], pd_.mode == mode ? "-active" : "");
        ui_.Image(fb, name, bx, by);
        if (in.mouseReleased[MOUSE_LEFT] && in.mouseX >= bx && in.mouseX < bx + kButtonW && in.mouseY >= by &&
            in.mouseY < by + kButtonH && pressX_ >= bx && pressX_ < bx + kButtonW && pressY_ >= by && pressY_ < by + kButtonH)
        {
            pd_.mode = pd_.mode == mode ? MODE_NONE : mode;
            placing_.clear();
            powerTarget_.clear();
        }
    }
}

} // namespace openra_port
