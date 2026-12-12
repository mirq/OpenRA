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
    return a.powerDown || (a.ownerIndex >= 0 && PowerState(a.ownerIndex) != 0);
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

} // namespace openra_port
