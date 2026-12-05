
#include "playerbot/playerbot.h"
#include "PartyMemberToResurrect.h"

#include "playerbot/ServerFacade.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
using namespace ai;

class IsTargetOfResurrectSpell : public SpellEntryPredicate
{
public:
    virtual bool Check(SpellEntry const* spell) override
    {
        for (int i=0; i<3; i++)
        {
            if (spell->Effect[i] == SPELL_EFFECT_RESURRECT ||
                spell->Effect[i] == SPELL_EFFECT_RESURRECT_NEW ||
                spell->Effect[i] == SPELL_EFFECT_SELF_RESURRECT)
                return true;
        }
        return false;
    }

};

class FindDeadPlayer : public FindPlayerPredicate, public PlayerbotAIAware
{
public:
    FindDeadPlayer(PlayerbotAI* ai, PartyMemberValue* value) : PlayerbotAIAware(ai), value(value) {}

    virtual bool Check(Unit* unit) override
    {
        Player* player = dynamic_cast<Player*>(unit);

        if (player)
        {
			if (player->HasFlag(PLAYER_FLAGS, PLAYER_FLAGS_GHOST) && player->InBattleGround())
				return false;
		}

        return player && !player->isRessurectRequested() && sServerFacade.GetDistance2d(ai->GetBot(), player) <= ai->GetRange("spell") && sServerFacade.GetDeathState(player) == CORPSE && !value->IsTargetOfSpellCast(player, predicate);
    }

private:
    PartyMemberValue* value;
    IsTargetOfResurrectSpell predicate;
};

namespace
{
    // 0 tank, 1 healer, 2 everyone else.
    int ResurrectRank(Player* bot, Player* player)
    {
        if (PlayerbotAI::IsTank(player)) return 0;
        // 2026-11-28 (Leotheras fourth pass): the Fire Resistance Demon tank died to a Whirlwind bleed at
        // 23:02:28; both unresisted backup warlocks then died to Chaos Blast in the next Demon phase.
        if (Serpentshrine::LeotherasResurrectFirst(bot, player)) return 0;
        if (PlayerbotAI::IsHeal(player)) return 1;
        return 2;
    }
    // A combat resurrection (Rebirth) another living group member could still cast now.
    bool OtherCombatResReady(Player* bot)
    {
        Group* group = bot->GetGroup();
        if (!group) return false;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (!member || member == bot || !member->IsInWorld() || member->GetMap() != bot->GetMap() || !member->IsAlive())
                continue;
            uint32 const rebirth = member->LookupHighestLearnedRank(20484);
            if (rebirth && member->IsSpellReady(rebirth))
                return true;
        }
        return false;
    }
}

Unit* PartyMemberToResurrect::Calculate()
{
    // Before (2026-11-23): the first dead member in group-list order.
    // FindDeadPlayer finder(ai, this);
    // return FindPartyMember(finder);
    //
    // 2026-11-23 (Al'ar 07:47:33): a Rebirth went to a damage dealer who died a moment before the
    // holy paladin on the same Ember Blast, and a later one to a rogue while the healer stayed dead.
    // Raids / dungeons: tank first, then healer. In combat (a battle res) a damage dealer is only
    // raised while another battle res is still ready in the group, and never while a tank or
    // healer is dead nearby (a corpse not yet released is waited for, not skipped).
    FindDeadPlayer finder(ai, this);
    if (!bot->GetMap()->IsDungeon() || !bot->GetGroup())
        return FindPartyMember(finder);
    bool const battleRes = bot->IsInCombat();
    Player* best = nullptr;
    int bestRank = 3;
    bool roleDeadNearby = false;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* player = ref->getSource();
        if (!player || player == bot || !player->IsInWorld() || player->GetMap() != bot->GetMap() || player->IsAlive())
            continue;
        int const rank = ResurrectRank(bot, player);
        if (rank < 2 && sServerFacade.GetDistance2d(bot, player) <= ai->GetRange("spell"))
            roleDeadNearby = true;
        if (!finder.Check(player))
            continue;
        if (!best || rank < bestRank || (rank == bestRank &&
            sServerFacade.GetDistance2d(bot, player) < sServerFacade.GetDistance2d(bot, best)))
        {
            best = player;
            bestRank = rank;
        }
    }
    if (!best)
        return nullptr;
    if (battleRes && bestRank == 2 && (roleDeadNearby || !OtherCombatResReady(bot)))
        return nullptr;
    return best;
}
