#include "playerbot/playerbot.h"
#include "HealCoordination.h"
#include "playerbot/PlayerbotAIConfig.h"
#include "playerbot/ServerFacade.h"
#include "playerbot/GroupBotTrace.h"
#include "playerbot/strategy/generic/GruulsLairDungeonHelpers.h"
#include "playerbot/strategy/generic/MagtheridonDungeonHelpers.h"
#include "playerbot/strategy/generic/NetherspiteDungeonHelpers.h"
#include "playerbot/strategy/generic/PrinceDungeonHelpers.h"
#include "playerbot/strategy/generic/OutlandWorldBossHelpers.h"
#include "playerbot/strategy/generic/TempestKeepHelpers.h"
#include "playerbot/strategy/generic/SerpentshrineHelpers.h"
#include "Spells/SpellMgr.h"
#include "Spells/SpellAuras.h"

using namespace ai;
namespace HP = ai::HealCoordinationPolicy;

namespace
{
    constexpr uint32 MAP_KARAZHAN = 532;
    constexpr uint32 MAP_MAGTHERIDON = 544;
    constexpr uint32 MAP_GRUULS_LAIR = 565;
    constexpr uint32 MAP_OUTLAND = 530;

    // One melee round from every attacker already in reach of the target: the
    // damage that lands while the other healers' casts finish.
    float ExpectedMeleeDamage(Unit const* target)
    {
        float damage = 0;
        for (Unit const* attacker : target->getAttackers())
            if (attacker && attacker->CanReachWithMeleeAttack(target))
                damage += (attacker->GetFloatValue(UNIT_FIELD_MINDAMAGE) + attacker->GetFloatValue(UNIT_FIELD_MAXDAMAGE)) / 2.f;
        // Before 2026-12-04 (Vashj 16:32 pull): unmitigated boss melee (~8k) made three healers stack within 27 ms on ~2.5k tank hits.
        // return damage;
        return HP::MitigateMeleeByArmor(damage, float(target->GetArmor()));
    }

    float EstimateCast(Player* caster, Spell const* cast, Unit* target)
    {
        SpellEntry const* info = cast->m_spellInfo;
        // SpellBaseHealingBonusDone only sums auras/stats. SpellHealingBonusDone is
        // avoided on purpose: its ApplySpellMod(finalUse) may consume mod charges.
        float power = float(caster->SpellBaseHealingBonusDone(GetSpellSchoolMask(info)));
        int takenPct = target->GetMaxNegativeAuraModifier(SPELL_AURA_MOD_HEALING_PCT);
        float amount = 0;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (info->Effect[i] == SPELL_EFFECT_HEAL)
                amount += HP::EstimateDirectHeal(info->EffectBasePoints[i], info->EffectDieSides[i], power,
                                                 cast->GetCastTime(), takenPct);
        return amount;
    }

    float ActivePeriodicHealing(Unit* target)
    {
        float amount = 0;
        for (Aura const* aura : target->GetAurasByType(SPELL_AURA_PERIODIC_HEAL))
        {
            if (!aura->IsPeriodic() || aura->GetAmount() <= 0 || !aura->GetCaster()) continue;
            amount += float(aura->GetAmount()) * HP::GuaranteedHotTicks(aura->GetAuraDuration(), aura->GetModifier()->periodictime);
            if (sSpellMgr.GetFirstSpellInChain(aura->GetId()) == 33763 &&
                aura->GetAuraDuration() > 0 && aura->GetAuraDuration() <= int(HP::LIFEBLOOM_MAX_REMAINING_MS))
                amount += HP::EstimateLifebloomBloom(float(aura->GetCaster()->SpellBaseHealingBonusDone(SPELL_SCHOOL_MASK_NATURE)), 0);
        }
        return amount * std::max(0.f, 1.f + target->GetMaxNegativeAuraModifier(SPELL_AURA_MOD_HEALING_PCT) / 100.f);
    }

    bool IsDirectOrChainPrimaryHeal(SpellEntry const* spell)
    {
        if (HealCoordination::IsCoordinatedHeal(spell))
            return true;
        if (!spell)
            return false;
        // Include chained heals (e.g. Chain Heal) so their active cast reserves their primary target.
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_HEAL && spell->EffectChainTarget[i] > 1)
                return true;
        return false;
    }
}

bool HealCoordination::Enabled(PlayerbotAI* ai)
{
    if (!ai || !sPlayerbotAIConfig.healCoordination)
        return false;
    Player* bot = ai->GetBot();
    if (!bot || !bot->GetGroup())
        return false;
    // Arena healing has its own tuned rules (Arena/Principles.md); opt-in only.
    return !bot->InArena() || sPlayerbotAIConfig.healCoordinationArena;
}

bool HealCoordination::UsesRaidTriage(PlayerbotAI* ai)
{
    if (!Enabled(ai))
        return false;
    Player* bot = ai->GetBot();
    return bot->IsInCombat() && bot->GetGroup()->IsRaidGroup() &&
        !bot->InBattleGround() && PlayerbotAI::IsHeal(bot);
}

bool HealCoordination::ReadyRaidHealer(Player* healer, Player* bot)
{
    if (!healer || !healer->IsInWorld() || healer->GetMap() != bot->GetMap() ||
        !healer->IsAlive() || healer->IsBeingTeleported() || healer->IsCrowdControlled() ||
        healer->HasFlag(UNIT_FIELD_FLAGS, UNIT_FLAG_SILENCED) ||
        !healer->GetPlayerbotAI() || !PlayerbotAI::IsHeal(healer) || !healer->GetMaxPower(POWER_MANA))
        return false;

    if (Spell const* cast = healer->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (cast->getState() != SPELL_STATE_FINISHED && cast->GetCastedTime() >= HP::RAID_TRIAGE_MS)
            return false;
    if (Spell const* channel = healer->GetCurrentSpell(CURRENT_CHANNELED_SPELL))
        if (channel->getState() == SPELL_STATE_CHANNELING)
            return false;
    uint32 const mana = healer->GetPower(POWER_MANA);
    if (mana * 100.f / healer->GetMaxPower(POWER_MANA) > sPlayerbotAIConfig.lowMana)
        return true;

    // Low mana is not itself a disqualification. Check whether an ordinary
    // heal is affordable, including active mana-cost modifiers.
    auto context = healer->GetPlayerbotAI()->GetAiObjectContext();
    for (char const* name : { "flash of light", "flash heal", "lesser heal", "renew", "lifebloom", "rejuvenation",
                              "lesser healing wave", "healing wave" })
    {
        uint32 const id = context->GetValue<uint32>("spell id", name)->Get();
        SpellEntry const* heal = id ? sServerFacade.LookupSpellInfo(id) : nullptr;
        if (heal && healer->HasSpell(id) && mana >= Spell::CalculatePowerCost(heal, healer))
            return true;
    }
    return false;
}

bool HealCoordination::InHealReach(Player* healer, Unit* target)
{
    return target && healer->IsWithinDistInMap(target, healer->GetPlayerbotAI()->GetRange("heal")) &&
        healer->IsWithinLOSInMap(target);
}

Unit* HealCoordination::SelectRaidTarget(PlayerbotAI* ai, std::vector<Unit*> const& orderedTargets)
{
    Player* bot = ai->GetBot();
    auto woundedPlayer = [](Unit* unit) { return unit->IsPlayer() && unit->GetHealth() < unit->GetMaxHealth(); };
    std::vector<Unit*> reserved;
    std::vector<Player*> activeCasters;
    auto routineTank = [](Unit* unit)
    {
        return unit->IsPlayer() && PlayerbotAI::IsTank(static_cast<Player*>(unit), true) &&
            unit->GetHealthPercent() >= HP::ROUTINE_TANK_SINGLE_HEALER_PCT;
    };
    // Reserve targets that any other raid member is already actively healing (including Chain Heal primary targets),
    // unless that target is in true rescue range (< 50% HP); also reserve routine high-HP/full tanks.
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* healer = ref->getSource();
        if (!healer || healer == bot || !healer->IsInWorld() || !healer->IsAlive() || healer->GetMap() != bot->GetMap())
            continue;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
        {
            Spell* cast = healer->GetCurrentSpell(type);
            if (!cast || cast->getState() == SPELL_STATE_FINISHED || !IsDirectOrChainPrimaryHeal(cast->m_spellInfo))
                continue;
            activeCasters.push_back(healer);
            ObjectGuid const guid = cast->m_targets.getUnitTargetGuid();
            if (guid.IsEmpty())
                continue;
            auto const it = std::find_if(orderedTargets.begin(), orderedTargets.end(), [&](Unit* unit)
            {
                return unit->GetObjectGuid() == guid &&
                    (routineTank(unit) || (woundedPlayer(unit) && unit->GetHealthPercent() >= 50.0f));
            });
            if (it != orderedTargets.end() && std::find(reserved.begin(), reserved.end(), *it) == reserved.end())
                reserved.push_back(*it);
        }
    }
    // Before 2026-12-04: fixed group-roster order (if (healer == bot) break), which always gave
    // earlier raid slots first pick regardless of mana and left a full-mana Holy Paladin idle.
    auto manaPctOf = [](Player const* p) -> float
    {
        uint32 const maxMana = p->GetMaxPower(POWER_MANA);
        return maxMana ? (100.f * float(p->GetPower(POWER_MANA)) / float(maxMana)) : 0.f;
    };
    float const botManaPct = manaPctOf(bot);
    uint64_t const botGuid = bot->GetObjectGuid().GetRawValue();
    std::vector<Player*> ahead;
    for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
    {
        Player* healer = ref->getSource();
        if (!healer || healer == bot ||
            std::find(activeCasters.begin(), activeCasters.end(), healer) != activeCasters.end() ||
            !ReadyRaidHealer(healer, bot))
            continue;
        if (HP::HealerActsBefore(manaPctOf(healer), healer->GetObjectGuid().GetRawValue(), botManaPct, botGuid))
            ahead.push_back(healer);
    }
    std::sort(ahead.begin(), ahead.end(), [&](Player const* a, Player const* b)
    {
        return HP::HealerActsBefore(manaPctOf(a), a->GetObjectGuid().GetRawValue(),
                                    manaPctOf(b), b->GetObjectGuid().GetRawValue());
    });
    for (Player* healer : ahead)
    {
        auto target = std::find_if(orderedTargets.begin(), orderedTargets.end(), [&](Unit* unit)
        {
            return unit != healer && woundedPlayer(unit) &&
                std::find(reserved.begin(), reserved.end(), unit) == reserved.end() && InHealReach(healer, unit);
        });
        if (target == orderedTargets.end())
            target = std::find_if(orderedTargets.begin(), orderedTargets.end(), [&](Unit* unit)
            {
                return unit != healer && routineTank(unit) &&
                    std::find(reserved.begin(), reserved.end(), unit) == reserved.end() && InHealReach(healer, unit);
            });
        if (target != orderedTargets.end())
            reserved.push_back(*target);
    }
    Unit* fallback = nullptr;
    for (Unit* target : orderedTargets)
    {
        if (!woundedPlayer(target) || !InHealReach(bot, target))
            continue;
        if (std::find(reserved.begin(), reserved.end(), target) == reserved.end())
            return target;
        if (!fallback)
        {
            bool const isTank = PlayerbotAI::IsTank(static_cast<Player*>(target), true);
            if (HP::AllowReservedFallback(isTank, target->GetHealthPercent(), uint32(target->getAttackers().size()),
                    sPlayerbotAIConfig.healCoordinationEmergencyPct, sPlayerbotAIConfig.healCoordinationTankEmergencyPct))
                fallback = target;
        }
    }
    return fallback;
}

bool HealCoordination::IsCoordinatedHeal(SpellEntry const* spell)
{
    if (!spell || IsAreaOfEffectSpell(spell))
        return false;
    for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
        if (spell->Effect[i] == SPELL_EFFECT_HEAL && spell->EffectChainTarget[i] <= 1)
            return true;
    return false;
}

HealCoordination::Incoming HealCoordination::IncomingHeals(PlayerbotAI* ai, Unit* target, unsigned beforeMs)
{
    Incoming in;
    Player* bot = ai ? ai->GetBot() : nullptr;
    Group* group = bot ? bot->GetGroup() : nullptr;
    if (!group || !target)
        return in;
    ObjectGuid const targetGuid = target->GetObjectGuid();
    // Real players are group members too: their casts count exactly like bots'.
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->getSource();
        if (!member || member == bot || !member->IsInWorld() || !member->IsAlive() ||
            member->GetMap() != bot->GetMap())
            continue;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
        {
            Spell* cast = member->GetCurrentSpell(type);
            if (!cast || cast->getState() == SPELL_STATE_FINISHED || !IsDirectOrChainPrimaryHeal(cast->m_spellInfo) ||
                cast->m_targets.getUnitTargetGuid() != targetGuid)
                continue;
            // A same-tick equal-speed cast still has remMs == GetCastTime() (e.g. 1500 vs 1500 + 100),
            // which would miss `<` by 1 ms unless trimmed when freshly started this tick.
            unsigned const remMs = cast->GetCastedTime();
            unsigned const effectiveRemMs = (remMs > 0 && remMs == uint32(cast->GetCastTime())) ? remMs - 1u : remMs;
            if (!HP::LandsBefore(effectiveRemMs, beforeMs))
                continue;
            in.amount += EstimateCast(member, cast, target);
            if (!in.casts++)
            {
                in.firstCaster = member;
                in.firstSpell = cast->m_spellInfo->Id;
            }
        }
    }
    return in;
}

bool HealCoordination::EncounterOwned(PlayerbotAI* ai, Unit* target)
{
    Player* bot = ai->GetBot();
    switch (bot->GetMapId())
    {
        case MAP_GRUULS_LAIR:
            // Maulgar: dedicated healer -> council owner pairs, Krosh mage top-ups
            // and the mage emergency. Gruul: the strategy's assigned heal target.
            if (GruulsLair::MaulgarHealAssigned(ai, target))
                return true;
            return GruulsLair::GetGruulEncounter(ai).active && GruulsLair::GetGruulHealTarget(ai) == target;
        case Serpentshrine::MAP_SERPENTSHRINE:
        {
            if (!ai->HasStrategy("morogrim", BotState::BOT_STATE_COMBAT)) return false;
            auto const fight = Serpentshrine::GetMorogrimEncounter(ai);
            return target && (((fight.tankHealer || (fight.tankBackup && fight.tankBurst)) && target == fight.mainTank) || target == fight.gravePatient);
        }
        case MAP_MAGTHERIDON:
            // Each Shadow Grasp clicker has its own healer (800/s); emergencies too.
            if (Magtheridon::MagCubeHealTarget(ai) == target)
                return true;
            return Magtheridon::GetMagEncounter(ai).released && Magtheridon::MagHealPriority(ai, target) >= 1000;
        case MAP_KARAZHAN:
        {
            if (Karazhan::GetPrinceEncounter(ai).active && Karazhan::GetPrinceHealTarget(ai) == target)
                return true;
            auto netherspite = Karazhan::GetNetherspiteEncounter(ai);
            return netherspite.active && Karazhan::NetherspiteHealingPriority(netherspite, target) >= 2;
        }
        case MAP_OUTLAND:
            // Doomwalker quake healing spreads its own casts across projected deaths.
            return OutlandWorldBoss::GetDoomwalkerEncounter(ai).active;
        case TempestKeep::MAP_THE_EYE:
            if (ai->HasStrategy("solarian", BotState::BOT_STATE_COMBAT))
                return TempestKeep::SolarianHealingPriority(TempestKeep::GetEncounter(ai, TempestKeep::Boss::Solarian), target).tier >=
                    SolarianPolicy::URGENT_HEAL_TIER;
            return false;
        default:
            return false;
    }
}

HP::Verdict HealCoordination::Evaluate(PlayerbotAI* ai, Unit* target, Incoming* outIncoming, unsigned beforeMs)
{
    if (!target || !target->IsAlive())
        return HP::Verdict::Invalid;
    Incoming in = IncomingHeals(ai, target, beforeMs);
    if (outIncoming)
        *outIncoming = in;
    HP::Target t;
    t.health = float(target->GetHealth());
    t.maxHealth = float(target->GetMaxHealth());
    t.incomingOthers = in.amount;
    if (in.casts)
    {
        t.expectedDamage = ExpectedMeleeDamage(target);
        t.tank = target->IsPlayer() && PlayerbotAI::IsTank(static_cast<Player*>(target), true);
        t.pet = target->GetTypeId() == TYPEID_UNIT && static_cast<Creature const*>(target)->IsPet();
        t.encounterOwned = EncounterOwned(ai, target);
    }
    HP::Settings s;
    s.emergencyPct = sPlayerbotAIConfig.healCoordinationEmergencyPct;
    s.tankEmergencyPct = sPlayerbotAIConfig.healCoordinationTankEmergencyPct;
    s.coverRatio = sPlayerbotAIConfig.healCoordinationCoverRatio;
    if (target->IsPlayer() && UsesRaidTriage(ai) && target->GetHealthPercent() >= std::max(65.f, s.emergencyPct) &&
        (!PlayerbotAI::IsTank(static_cast<Player*>(target), true) || target->GetHealthPercent() >= s.tankEmergencyPct) &&
        target->getAttackers().empty() && !target->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE) &&
        !target->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE_PERCENT) && !EncounterOwned(ai, target))
    {
        float const stableDirect = beforeMs ? IncomingHeals(ai, target, 0).amount : in.amount;
        if (HP::StableRaidCovered(target->GetHealthPercent(), false, t.maxHealth, stableDirect, ActivePeriodicHealing(target)))
            return HP::Verdict::Redundant;
    }
    return HP::Evaluate(t, s);
}

bool HealCoordination::TargetCovered(PlayerbotAI* ai, Unit* target)
{
    return Enabled(ai) && Evaluate(ai, target, nullptr, UsesRaidTriage(ai) ? HP::RAID_TRIAGE_MS : 0) == HP::Verdict::Redundant;
}

namespace
{
    // A faster heal that can change survival immediately. A new periodic aura alone
    // does not replace a direct rescue cast before the next swing.
    bool FasterHealReady(PlayerbotAI* ai, Unit* target)
    {
        Player* bot = ai->GetBot();
        struct Fast { char const* name; char const* missingAura; char const* needsAura; };
        std::vector<Fast> options;
        switch (bot->getClass())
        {
            case CLASS_DRUID:
                options = { { "swiftmend", nullptr, "rejuvenation" }, { "swiftmend", nullptr, "regrowth" },
                    { "regrowth", nullptr, nullptr } };
                break;
            case CLASS_PRIEST:
                options = { { "power word: shield", "weakened soul", nullptr }, { "flash heal", nullptr, nullptr } };
                break;
            case CLASS_SHAMAN:
                options = { { "lesser healing wave", nullptr, nullptr } };
                break;
            case CLASS_PALADIN:
                options = { { "holy shock", nullptr, nullptr }, { "flash of light", nullptr, nullptr } };
                break;
            default:
                return false;
        }
        for (Fast const& f : options)
        {
            if (f.missingAura && ai->HasAura(f.missingAura, target)) continue;
            if (f.needsAura && !ai->HasAura(f.needsAura, target)) continue;
            uint32 const id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", f.name)->Get();
            SpellEntry const* fast = id ? sServerFacade.LookupSpellInfo(id) : nullptr;
            if (!fast || !bot->HasSpell(id) || GetSpellCastTime(fast, bot) > HP::FAST_CAST_MS) continue;
            if (ai->CanCastSpell(f.name, target, 0, nullptr, false)) return true;
        }
        return false;
    }
}

namespace
{
    // Single-target direct heal or HoT (not AoE / chain; those have their own triggers).
    bool IsSingleTargetHeal(SpellEntry const* spell)
    {
        if (!spell || IsAreaOfEffectSpell(spell))
            return false;
        for (int i = 0; i < MAX_EFFECT_INDEX; ++i)
            if ((spell->Effect[i] == SPELL_EFFECT_HEAL && spell->EffectChainTarget[i] <= 1) ||
                (spell->Effect[i] == SPELL_EFFECT_APPLY_AURA && spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_HEAL))
                return true;
        return false;
    }

    bool RaidCombat(Player* bot)
    {
        return bot->IsInCombat() && bot->GetGroup() && bot->GetGroup()->IsRaidGroup() &&
            !bot->InBattleGround() && !bot->InArena();
    }

    bool UnderPressure(Unit* target)
    {
        return !target->getAttackers().empty() || target->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE) ||
            target->HasAuraType(SPELL_AURA_PERIODIC_DAMAGE_PERCENT) || target->HasAuraType(SPELL_AURA_PERIODIC_LEECH);
    }

    bool HealerAlive(Player* bot)
    {
        for (GroupReference* ref = bot->GetGroup()->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            if (member && member != bot && member->IsInWorld() && member->IsAlive() && member->GetMap() == bot->GetMap() &&
                PlayerbotAI::IsHeal(member))
                return true;
        }
        return false;
    }

    bool IsHeavySingleTargetHeal(SpellEntry const* spell)
    {
        if (!spell || !spell->SpellName[0])
            return false;
        char const* name = spell->SpellName[0];
        return std::strcmp(name, "Greater Heal") == 0 ||
               std::strcmp(name, "Holy Light") == 0 ||
               std::strcmp(name, "Healing Touch") == 0;
    }

    void LogTopUp(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, char const* result)
    {
        GroupBotTrace::LogCcGate(ai, "heal_coordination", "spell=" + std::to_string(spell->Id) + ";target=" + target->GetName() +
            ";health_pct=" + std::to_string(int(target->GetHealthPercent())) + ";result=" + result);
    }
}

bool HealCoordination::IsIdleTopUp(PlayerbotAI* ai, Unit* target)
{
    if (!target || !Enabled(ai) || !RaidCombat(ai->GetBot()))
        return false;
    bool const tank = target->IsPlayer() && PlayerbotAI::IsTank(static_cast<Player*>(target), true);
    // Cheap checks first: EncounterOwned reads boss state.
    if (!HP::IdleTopUp(true, tank, false, target->GetHealthPercent(), UnderPressure(target),
            sPlayerbotAIConfig.healCoordinationTopUpPct))
        return false;
    return !EncounterOwned(ai, target);
}

bool HealCoordination::PetHealWithheld(PlayerbotAI* ai, Unit* target)
{
    if (!target || target->GetTypeId() != TYPEID_UNIT || !static_cast<Creature*>(target)->IsPet() || !Enabled(ai))
        return false;
    bool const ownPet = target->GetOwnerGuid() == ai->GetBot()->GetObjectGuid();
    if (HP::PetHealAllowed(RaidCombat(ai->GetBot()), target->GetHealthPercent(), ownPet))
        return false;
    return !EncounterOwned(ai, target);
}

bool HealCoordination::AllowsHeal(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    // 2026-12-02 (Hydross rotation review): raid top-ups and DPS/tank off-heals, for direct
    // heals and HoTs alike (IsCoordinatedHeal below covers direct heals only).
    // 2026-12-04 (Vashj 12:01 pull): a pet owner's self-pet heal (Mend Pet, Health Funnel)
    // is never blocked by raid off-heal, idle-topup, or raid-healer pet-topup gates.
    bool const ownPet = target && target->GetTypeId() == TYPEID_UNIT &&
        static_cast<Creature const*>(target)->IsPet() && target->GetOwnerGuid() == ai->GetBot()->GetObjectGuid();
    if (target && target->IsAlive() && IsSingleTargetHeal(spell) && Enabled(ai) && RaidCombat(ai->GetBot()) && !ownPet)
    {
        Player* bot = ai->GetBot();
        if (!HP::OffHealAllowed(true, PlayerbotAI::IsHeal(bot), HealerAlive(bot), target->GetHealthPercent(),
                sPlayerbotAIConfig.healCoordinationOffHealPct) && !EncounterOwned(ai, target))
        {
            LogTopUp(ai, spell, target, "skip_off_heal");
            return false;
        }
        if (IsIdleTopUp(ai, target))
        {
            LogTopUp(ai, spell, target, "skip_idle_topup");
            return false;
        }
        if (PetHealWithheld(ai, target))
        {
            LogTopUp(ai, spell, target, "skip_pet_topup");
            return false;
        }
        if (target->IsPlayer() && IsHeavySingleTargetHeal(spell) &&
            HP::HeavyHealHighHpBlocked(true, target->GetHealthPercent(), uint32(target->getAttackers().size()),
                EncounterOwned(ai, target)))
        {
            LogTopUp(ai, spell, target, "skip_heavy_high_hp");
            return false;
        }
    }
    if (!target || !IsCoordinatedHeal(spell) || !Enabled(ai))
        return true;
    unsigned const castMs = GetSpellCastTime(spell, ai->GetBot());
    // 2026-11-23: no long cast on a dying player being hit while a faster heal is ready.
    if (target->IsPlayer() && target->IsAlive() &&
        HP::HoldLongCast(castMs, target->GetHealthPercent(), !target->getAttackers().empty(), true) &&
        FasterHealReady(ai, target))
    {
        GroupBotTrace::LogCcGate(ai, "heal_coordination", "spell=" + std::to_string(spell->Id) + ";target=" + target->GetName() +
            ";health_pct=" + std::to_string(int(target->GetHealthPercent())) + ";result=hold_long_cast");
        return false;
    }
    Incoming in;
    bool const petTarget = target->GetTypeId() == TYPEID_UNIT && static_cast<Creature const*>(target)->IsPet() &&
        RaidCombat(ai->GetBot());
    unsigned const beforeMs = (UsesRaidTriage(ai) || petTarget) ? HP::CastCoverageWindow(castMs) : 0;
    if (Evaluate(ai, target, &in, beforeMs) != HP::Verdict::Redundant)
        return true;
    // Logged on state change only (LogCcGate), so a healer waiting out another
    // healer's cast does not flood the trace.
    std::ostringstream details;
    details << "spell=" << spell->Id << ";target=" << target->GetName()
            << ";target_guid=" << target->GetObjectGuid().GetCounter()
            << ";first_caster=" << (in.firstCaster ? in.firstCaster->GetName() : "none")
            << ";first_spell=" << in.firstSpell << ";casts=" << in.casts << ";result=skip_redundant";
    GroupBotTrace::LogCcGate(ai, "heal_coordination", details.str());
    if (GroupBotTrace::IsReasonTrace(ai))
    {
        std::ostringstream reason;
        reason << "spell=" << spell->Id << ";incoming=" << int(in.amount) << ";casts=" << in.casts
               << ";health=" << target->GetHealth() << ";max_health=" << target->GetMaxHealth()
               << ";expected_damage=" << int(ExpectedMeleeDamage(target))
               << ";periodic_6s=" << int(UsesRaidTriage(ai) ? ActivePeriodicHealing(target) : 0.f);
        GroupBotTrace::LogReason(ai, "heal_coordination", "redundant", target, reason.str());
    }
    return false;
}
