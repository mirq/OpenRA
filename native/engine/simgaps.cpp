// engine/simgaps.cpp -- sim gaps closed against OpenRA (each function names its C# member):
//   * the PowerDown order: OpenRA.Mods.Common/Traits/Conditions/ToggleConditionOnOrder.cs ("PowerDown" toggles the
//     "powerdown" condition of ^DisableOnLowPowerOrPowerDown, mods/d2k/rules/defaults.yaml), PowerMultiplier.cs
//     (Modifier 0 while powered down), Power.cs / PowerManager.cs (UpdateActor), GrantCondition@IDISABLE
//     ("disabled" = lowpower || powerdown);
//   * unit stances: OpenRA.Mods.Common/Traits/AutoTarget.cs (SetStance, "SetUnitStance", HasValidTargetPriority,
//     INotifyStanceChanged / IActivityNotifyStanceChanged), AttackFollow.cs, Activities/Attack.cs;
//   * force-fire on the ground: AttackBase.cs (AttackOrderTargeter.CanTargetLocation, ChooseArmamentsForTarget,
//     ResolveOrder "ForceAttack" with Target.FromCell).
#include "simworld.h"

#include "log.h"

namespace openra_port {

// ------------------------------------------------------------------ PowerDown

// The buildings the pack marks: ToggleConditionOnOrder "PowerDown" with its PowerMultiplier (EcoInfo.powerDownable).
bool SimWorld::CanPowerDown(const Actor& a) const
{
    return a.inWorld && !a.isDead && !a.disposing && a.eco >= 0 && EcoOf(a).powerDownable && !a.buildIncomplete;
}

// ToggleConditionOnOrder.ResolveOrder: enabled = !enabled; SetCondition. "powerdown" then changes PowerMultiplier
// (TraitEnabled / TraitDisabled -> PowerManager.UpdateActor) at once.
bool SimWorld::IssuePowerDown(int index)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (!CanPowerDown(a))
        return false;
    a.powerDown = !a.powerDown;
    PowerUpdateActor(a);
    return true;
}

// GrantCondition@IDISABLE: "disabled" while the owner's power is low or the actor is powered down.
bool SimWorld::ActorDisabled(const Actor& a) const
{
    // outpostnopower (atreides-02b: -GrantConditionOnPowerState@LOWPOWER, GrantCondition@IDISABLE RequiresCondition powerdown):
    // low power does not disable it
    return a.powerDown || (a.ownerIndex >= 0 && (a.eco < 0 || EcoOf(a).lowPowerDisables) && PowerState(a.ownerIndex) != 0);
}

// ------------------------------------------------------------------ stances

// AutoTargetPriority k of the actor's record is enabled: its RequiresCondition reads stance-attackanything and the
// attack-move conditions (flags of PackBuilder's D2kUnits.Priorities: bit 0 off while attack-moving; with bit 1 the
// stance gating: bit 2 / 3 active outside / in AttackAnything, bit 4 / 5 off while attack-moving in them).
bool SimWorld::PriorityActive(const Actor& a, size_t k) const
{
    const uint8_t f = CombatOf(a).prioAttackMoveOff[k];
    if ((f & 2) == 0)
        return !(a.attackMoveTokens > 0 && (f & 1) != 0);
    const bool anything = a.stance == 3;
    if ((f & (anything ? 8 : 4)) == 0)
        return false;
    return !(a.attackMoveTokens > 0 && (f & (anything ? 32 : 16)) != 0);
}

// AutoTarget.HasValidTargetPriority(self, owner, targetTypes)
bool SimWorld::HasValidTargetPriority(const Actor& a, int owner, uint32_t targetTypes) const
{
    if (owner < 0 || a.stance <= 1 || !CombatOf(a).hasAutoTarget)
        return false;
    const CombatInfo& c = CombatOf(a);
    for (size_t k = 0; k < c.prioPriority.size(); ++k)
    {
        if (!PriorityActive(a, k))
            continue;
        if ((c.prioRelationships[k] & Relationship(a.ownerIndex, owner)) == 0) // ValidRelationships.HasRelationship
            continue;
        if (!TargetTypesValid(targetTypes, c.prioValid[k], c.prioInvalid[k]))
            continue;
        return true;
    }
    return false;
}

// The owner and enabled target types of an actor / frozen actor target (Attack's lastVisibleOwner /
// lastVisibleTargetTypes); owner -1 for the others.
void SimWorld::TargetOwnerTypes(const SimTarget& t, int* owner, uint32_t* types) const
{
    *owner = -1;
    *types = 0;
    if (t.type == SimTarget::ACTOR && TargetValid(t))
    {
        *owner = actors_[size_t(t.actor)].ownerIndex;
        *types = CombatOf(actors_[size_t(t.actor)]).targetTypes;
    }
    else if (t.type == SimTarget::FROZEN)
    {
        const Frozen& f = FrozenAt(t);
        *owner = f.owner;
        *types = f.targetTypes;
    }
}

// Activity.ActivitiesImplementing<IActivityNotifyStanceChanged>: the child chain first, then this, then the next.
void Activity::NotifyStanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance)
{
    Activity* ca = ChildActivity();
    if (ca != NULL)
        ca->NotifyStanceChanged(w, self, oldStance, newStance);
    StanceChanged(w, self, oldStance, newStance);
    Activity* na = NextActivity();
    if (na != NULL)
        na->NotifyStanceChanged(w, self, oldStance, newStance);
}

// AutoTarget.SetStance: the new stance (its condition changes the active priorities: PriorityActive reads the
// stance), INotifyStanceChanged (AttackFollow's opportunity target), then the current activities'.
bool SimWorld::SetStance(Actor& a, int stance)
{
    if (!CombatOf(a).hasAutoTarget || stance < 0 || stance > 3)
        return false;
    if (a.stance == stance)
        return true;
    const int old = a.stance;
    a.stance = stance;

    // AttackFollow.StanceChanged: cancel opportunity targets when switching to a more restrictive stance if they are
    // no longer valid for auto-targeting
    if (CombatOf(a).attackFollow && !(stance > old) && !a.opportunityForce)
    {
        SimTarget& o = a.opportunityTarget;
        if (o.type == SimTarget::ACTOR && TargetValid(o))
        {
            if (!HasValidTargetPriority(a, actors_[size_t(o.actor)].ownerIndex, CombatOf(actors_[size_t(o.actor)]).targetTypes))
                o = SimTarget::Invalid();
        }
        else if (o.type == SimTarget::FROZEN)
        {
            const Frozen& f = FrozenAt(o);
            if (!HasValidTargetPriority(a, f.owner, f.targetTypes))
                o = SimTarget::Invalid();
        }
    }

    Activity* cur = Activity::SkipDoneActivities(a.current);
    if (cur != NULL)
        cur->NotifyStanceChanged(*this, a, old, stance);
    return true;
}

// AutoTarget.ResolveOrder "SetUnitStance" (ExtraData = the UnitStance).
bool SimWorld::IssueSetStance(int index, int stance)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.disposing)
        return false;
    return SetStance(a, stance);
}

// ------------------------------------------------------------------ force-fire on the ground

// AttackOrderTargeter.CanTargetLocation: in the map, and an armament chosen for a terrain target with force-fire.
bool SimWorld::CanAttackGround(const Actor& a, CPos cell) const
{
    if (!a.inWorld || a.isDead || !HasAttack(a) || CombatOf(a).swallow || !InMap(cell))
        return false;
    const SimTarget t = SimTarget::FromPos(CenterOfCell(cell));
    return ArmamentValidFor(a, t, true);
}

// AttackBase.ResolveOrder "ForceAttack" with Target.FromCell(cell): AttackTarget(target, Default, queued: false,
// allowMove: true, forceAttack: true).
bool SimWorld::IssueAttackGround(int index, CPos cell)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.disposing || !HasAttack(a) || CombatOf(a).swallow)
        return false;
    AttackTarget(a, SimTarget::FromPos(CenterOfCell(cell)), false, true, true);
    return true;
}

// ------------------------------------------------------------------ frozen actors as order targets (gaps-sim)

// Target.FromFrozenActor(...).IsValidFor: FrozenActor.IsValid && Visible (&& !Hidden: only a cloaked actor hides, none here).
bool SimWorld::FrozenTargetable(int viewer, int actor) const
{
    if (viewer < 0 || viewer >= int(shroud_.size()) || actor < 0 || actor >= int(actors_.size()))
        return false;
    const Frozen* f = FrozenOf(viewer, actor);
    return f != NULL && f->owner >= 0 && f->visible;
}

// FrozenActorLayer.FrozenActorsAt / the screen map pick: the shown frozen actor whose footprint (FrozenUnderFog tiles) covers the cell.
int SimWorld::FrozenActorAtCell(int viewer, CPos cell) const
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        if (!FrozenTargetable(viewer, int(i)))
            continue;
        const std::vector<CPos>& fp = reveal_[i].footprint;
        for (size_t k = 0; k < fp.size(); ++k)
            if (fp[k].X() == cell.X() && fp[k].Y() == cell.Y())
                return int(i);
    }
    return -1;
}

// AttackOrderTargeter.CanTargetActor on a FrozenActor: an armament valid against it (owner: the frozen actor's)
bool SimWorld::CanAttackFrozen(int subject, int actor, bool forceAttack) const
{
    if (subject < 0 || subject >= int(actors_.size()))
        return false;
    const Actor& a = actors_[size_t(subject)];
    if (!a.inWorld || a.isDead || !HasAttack(a) || !FrozenTargetable(a.ownerIndex, actor))
        return false;
    return ArmamentValidFor(a, SimTarget::FromFrozen(actor, a.ownerIndex), forceAttack);
}

// Captures.CaptureOrderTargeter.CanTargetFrozenActor: CaptureManager.CanTarget(FrozenActor) (the type's CaptureManager, its
// Capturable types, the owner when last seen)
bool SimWorld::CanCaptureFrozen(int subject, int actor) const
{
    if (subject < 0 || subject >= int(actors_.size()))
        return false;
    const Actor& a = actors_[size_t(subject)];
    if (!a.inWorld || a.isDead || a.eco < 0 || UnitOf(a).captures.empty() || a.mobileType < 0 || !FrozenTargetable(a.ownerIndex, actor))
        return false;
    const Actor& t = actors_[size_t(actor)];
    if (t.eco < 0 || !UnitOf(t).captureManager)
        return false;
    return CaptureCanTargetOwner(a, FrozenOf(a.ownerIndex, actor)->owner, CapturableTypes(t));
}

// AttackBase.ResolveOrder with order.Target = Target.FromFrozenActor(owner.FrozenActorLayer.FromID(id)): FromID is null for an actor
// without a frozen actor of that player (the order is then not created at all: false).
bool SimWorld::IssueAttackFrozen(int subject, int actor, bool forceAttack)
{
    if (subject < 0 || subject >= int(actors_.size()) || actor < 0 || actor >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(subject)];
    if (FrozenOf(a.ownerIndex, actor) == NULL)
        return false;
    const SimTarget t = SimTarget::FromFrozen(actor, a.ownerIndex);
    if (a.inWorld && HasAttack(a) && TargetValidFor(t, subject))
        AttackTarget(a, t, false, true, forceAttack);
    return true;
}

// ------------------------------------------------------------------ CreateEffectWarhead.IsValidImpact (gaps-sim)

// "impf.<weapon>" IMF1 (PackBuilder D2kCombat): the CreateEffect warheads' filters, matched to the weapon table by name.
bool SimWorld::LoadImpactFilters(const PackFile& pack)
{
    for (size_t wi = 0; wi < weapons_.size(); ++wi)
    {
        Weapon& w = weapons_[wi];
        const int idx = pack.FindEntry(("impf." + w.name).c_str());
        if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_IMF1)
            continue;
        std::vector<uint8_t> buf(pack.EntrySize(idx));
        if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
            continue;
        size_t at = 0;
        const int n = buf[at++];
        std::vector<Weapon::EffectFilter> list;
        bool ok = true;
        for (int k = 0; k < n && ok; ++k)
        {
            if (at + 1 + 1 + 4 + 4 + 1 + 4 > buf.size())
            {
                ok = false;
                break;
            }
            Weapon::EffectFilter f;
            f.warhead = buf[at++];
            const int flags = buf[at++];
            f.impactActors = (flags & 1) != 0;
            f.affectsParent = (flags & 2) != 0;
            f.hasSounds = (flags & 4) != 0;
            f.hasExplosion = (flags & 8) != 0;
            f.validTargets = PackFile::ReadU32(&buf[at]);
            f.invalidTargets = PackFile::ReadU32(&buf[at + 4]);
            f.validRelationships = buf[at + 8];
            f.airThreshold = int32_t(PackFile::ReadU32(&buf[at + 9]));
            at += 13;
            if (f.warhead >= int(w.warheads.size()) || k >= 32)
                ok = false;
            list.push_back(f);
        }
        if (!ok)
            continue;
        w.effects = list;
        w.effectOfWarhead.assign(w.warheads.size(), -1);
        for (size_t k = 0; k < list.size(); ++k)
            w.effectOfWarhead[size_t(list[k].warhead)] = int(k);
    }
    return true;
}

int SimWorld::ImpactFilterOf(int weapon, bool sounds, int ordinal) const
{
    if (weapon < 0 || weapon >= int(weapons_.size()))
        return -1;
    const Weapon& w = weapons_[size_t(weapon)];
    int seen = 0;
    for (size_t k = 0; k < w.effects.size(); ++k)
        if (sounds ? w.effects[k].hasSounds : w.effects[k].hasExplosion)
        {
            if (seen++ == ordinal)
                return int(k);
        }
    return -1;
}

// CreateEffectWarhead.DoImpact's checks, before anything is created: ActorTypeAtImpact (an actor whose HitShape holds the position:
// IsValidAgainst = ValidRelationships and ValidTargets of its enabled target types), then IsValidAgainstTerrain (Map.Contains, the
// "Air" type above AirThreshold, else the terrain's "Ground"). Shared with CreateEffectImpact's draw.
bool SimWorld::ImpactIsValid(const Weapon::EffectFilter& f, WPos pos, int firedBy, int owner)
{
    int atImpact = 0; // ImpactActorType: 0 None, 1 Valid, 2 Invalid
    if (f.impactActors)
    {
        std::vector<int> found;
        FindActorsInCircle(pos, largestActorRadius_, &found); // FindActorsOnCircle(pos, WDist.Zero)
        for (size_t n = 0; n < found.size() && atImpact != 1; ++n)
        {
            const Actor& v = actors_[size_t(found[n])];
            if (!f.affectsParent && found[n] == firedBy)
                continue;
            if (CombatOf(v).shapes.empty() || CombatOf(v).hitShape == 0 || HitShapeDistance(v, pos) > 0)
                continue;
            if ((f.validRelationships & Relationship(owner, v.ownerIndex)) != 0 &&
                TargetTypesValid(CombatOf(v).targetTypes, f.validTargets, f.invalidTargets))
                atImpact = 1;
            else
                atImpact = 2;
        }
    }
    if (atImpact == 2)
        return false;
    if (atImpact == 1)
        return true;
    if (!CanStayInCell(CellContaining(pos))) // Map.Contains
        return false;
    const char* type = pos.z > f.airThreshold ? "Air" : "Ground";
    uint32_t mask = 0;
    for (size_t i = 0; i < combatNames_.size(); ++i)
        if (combatNames_[i] == type)
            mask = uint32_t(1) << i;
    return TargetTypesValid(mask, f.validTargets, f.invalidTargets);
}

// At the start of warhead `warhead` of an impact: when it is a CreateEffect warhead with a filter, its bit.
void SimWorld::ImpactEffectNote(const Weapon& w, size_t warhead, WPos pos, int firedBy, uint32_t* mask)
{
    if (w.effectOfWarhead.empty() || w.effectOfWarhead[warhead] < 0)
        return;
    const int k = w.effectOfWarhead[warhead];
    if (ImpactIsValid(w.effects[size_t(k)], pos, firedBy, SourceOwner(firedBy)))
        *mask |= uint32_t(1) << k;

}

// The valid explosion warheads of the impact events from index `from` (weapons without "impf." filters: not counted).
int SimWorld::ImpactExplosionCount(size_t from) const
{
    int n = 0;
    for (size_t i = from < impactFx_.size() ? from : impactFx_.size(); i < impactFx_.size(); ++i)
    {
        const Weapon& w = weapons_[size_t(impactFx_[i].weapon)];
        for (size_t k = 0; k < w.effects.size(); ++k)
            if (w.effects[k].hasExplosion && ((impactFx_[i].effectMask >> k) & 1) != 0)
                ++n;
    }
    return n;
}

void SimWorld::ImpactEffectPatch(const Weapon& w, size_t soundIndex, size_t fxIndex, uint32_t mask)
{
    if (w.effects.empty())
        return;
    if (soundIndex < soundEvents_.size())
        soundEvents_[soundIndex].effectMask = mask;
    if (fxIndex < impactFx_.size())
        impactFx_[fxIndex].effectMask = mask;
}

} // namespace openra_port
