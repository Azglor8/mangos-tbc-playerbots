#include "playerbot/playerbot.h"
#include "GruulsLairDungeonHelpers.h"
#include "playerbot/GroupBotTrace.h"
#include "BossCombatStay.h"
#include "playerbot/strategy/values/AoeValues.h"
#include "playerbot/strategy/generic/OfftankStrategy.h"
#include "playerbot/strategy/generic/PullStrategy.h"
#include "Grids/GridNotifiers.h"
#include "Grids/GridNotifiersImpl.h"
#include "Grids/CellImpl.h"
#include "MotionGenerators/PathFinder.h"
#include "Movement/MoveSplineInit.h"
#include "Maps/GridMap.h"
#include "Spells/SpellMgr.h"
#include <iomanip>

using namespace ai;
using namespace ai::GruulsLair;
namespace MP = ai::MaulgarPolicy;
namespace
{
    MP::Point At(Unit const* u)
    {
        return {u->GetPositionX(), u->GetPositionY()};
    }
    std::vector<Player*> Members(PlayerbotAI* ai, bool living = true)
    {
        std::vector<Player*> out;
        Player* bot = ai->GetBot();
        if (Group* group = bot->GetGroup())
            for (GroupReference* r = group->GetFirstMember(); r; r = r->next())
            {
                Player* p = r->getSource();
                if (p && p->IsInWorld() && (!living || p->IsAlive()) && p->GetMap() == bot->GetMap() &&
                    p->GetDistance(bot) < 180 && std::abs(p->GetPositionZ() - bot->GetPositionZ()) < 15)
                    out.push_back(p);
            }
        std::sort(out.begin(), out.end(), [](Player* a, Player* b) { return a->GetObjectGuid() < b->GetObjectGuid(); });
        return out;
    }
    void Share(PlayerbotAI* ai, MaulgarState const& state)
    {
        for (Player* p : Members(ai, false))
            if (auto other = p->GetPlayerbotAI())
                other->GetAiObjectContext()->GetValue<MaulgarState>("maulgar state")->Set(state);
    }
    int Role(MaulgarEncounter const& f, Unit const* p)
    {
        for (int i = 0; i < MP::COUNT; ++i)
            if (p && f.owners[i] == p)
                return i;
        if (p && f.council[MP::KROSH] && p->GetObjectGuid() == f.state.kroshBackup)
            return MP::KROSH;
        return -1;
    }
    bool LongRange(PlayerbotAI* ai, std::initializer_list<char const*> spells)
    {
        float range = 0;
        for (auto spell : spells)
            if (ai->GetSpellRange(spell, &range) && range >= 34)
                return true;
        return false;
    }
    bool Controlled(Unit* u)
    {
        return u->HasAuraType(SPELL_AURA_MOD_STUN) || u->HasAuraType(SPELL_AURA_MOD_FEAR) ||
               u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    constexpr uint32 SPELL_ICE_BLOCK = 45438;
    // Ice Block's self-stun is player-cancellable; it must not disqualify the
    // Krosh victim from stealing the next Spell Shield.
    bool ControlledExceptIceBlock(Unit* u)
    {
        return (u->HasAuraType(SPELL_AURA_MOD_STUN) && !u->HasAura(SPELL_ICE_BLOCK)) ||
               u->HasAuraType(SPELL_AURA_MOD_FEAR) || u->HasAuraType(SPELL_AURA_MOD_CONFUSE);
    }
    Spell* HealCast(Unit* u)
    {
        if (!u || u->HasAura(33147))
            return nullptr;
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = u->GetCurrentSpell(type))
                if (cast->m_spellInfo->Id == 33144 || cast->m_spellInfo->Id == 33152)
                    return cast;
        return nullptr;
    }
    bool Interrupt(SpellEntry const* s)
    {
        if (s)
            for (int i = 0; i < 3; ++i)
                if (s->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST || s->EffectApplyAuraName[i] == SPELL_AURA_MOD_SILENCE)
                    return true;
        return false;
    }
    MP::Scene Scene(Player* bot, MaulgarEncounter const& f, bool urgent = false);
    int LiveFocus(MaulgarEncounter const& f, bool ranged)
    {
        std::array<bool, MP::COUNT> live{};
        for (int i = 0; i < MP::COUNT; ++i)
            live[i] = f.council[i] != nullptr;
        return MP::Focus(live, ranged, !f.council[MP::OLM] || MP::OlmInMeleeReach(At(f.council[MP::OLM])));
    }
    // A bot that has just failed to find a route holds, so an urgent reaction
    // cannot cancel its cast for movement that will not happen. Healers wait
    // long enough to land a heal on whoever is in range.
    bool RouteBlocked(PlayerbotAI* ai)
    {
        auto plan = ai->GetAiObjectContext()->GetValue<MaulgarMove>("maulgar movement")->Get();
        return plan.blocked && WorldTimer::getMSTimeDiff(plan.blocked, WorldTimer::getMSTime()) <
            (PlayerbotAI::IsHeal(ai->GetBot(), true) ? 3000u : 1000u);
    }
    bool InstantReady(PlayerbotAI* ai, char const* name, Unit* target, bool allowGlobalWait = false)
    {
        SpellCastResult result = SPELL_CAST_OK;
        if (ai->CanCastSpell(name, target, 0, nullptr, false, false, false, &result))
            return true;
        if (result != SPELL_FAILED_SPELL_IN_PROGRESS && !(allowGlobalWait && result == SPELL_FAILED_NOT_READY))
            return false;
        Player* bot = ai->GetBot();
        uint32 id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        auto spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
        float range = 0;
        return spell && bot->HasSpell(id) && bot->IsSpellReady(id) && GetSpellCastTime(spell, bot) == 0 &&
            bot->IsWithinLOSInMap(target) && (target == bot ||
                (ai->GetSpellRange(name, &range) && bot->GetDistance(target) < range));
    }
    std::string InterruptSpell(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        int role = Role(f, ai->GetBot());
        if ((role >= 0 && role != MP::BLINDEYE) || !HealCast(f.council[MP::BLINDEYE]) || Controlled(ai->GetBot()) ||
            !MP::Safe(Scene(ai->GetBot(), f), At(ai->GetBot())))
            return "";
        for (std::string const& name :
             {"kick", "pummel", "shield bash", "earth shock", "counterspell", "silencing shot", "silence"})
            if (InstantReady(ai, name.c_str(), f.council[MP::BLINDEYE], true))
                return name;
        return "";
    }
    Player* Interrupter(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Spell* cast = HealCast(f.council[MP::BLINDEYE]);
        if (!cast)
            return nullptr;
        if (f.state.interruptCreated == cast->GetCreationTime() && f.state.interruptUntil &&
            int32(f.state.interruptUntil - WorldTimer::getMSTime()) > 0)
            return nullptr;
        std::vector<Player*> ready;
        for (Player* p : Members(ai))
            if (p->GetPlayerbotAI() && !InterruptSpell(p->GetPlayerbotAI(), f).empty())
                ready.push_back(p);
        for (Player* p : ready)
            if (f.state.lastInterrupter < p->GetObjectGuid())
                return p;
        return ready.empty() ? nullptr : ready.front();
    }
    MP::Scene Scene(Player* bot, MaulgarEncounter const& f, bool urgent)
    {
        MP::Scene s;
        if (f.council[MP::KROSH])
            s.hazards.push_back({At(f.council[MP::KROSH]), 22});
        bool meleeKiggler = bot->GetPlayerbotAI() && !bot->GetPlayerbotAI()->IsRanged(bot) &&
            !PlayerbotAI::IsHeal(bot, true) && Role(f, bot) < 0 && LiveFocus(f, false) == MP::KIGGLER;
        if (f.council[MP::KIGGLER] && !meleeKiggler)
            s.hazards.push_back({At(f.council[MP::KIGGLER]), 33});
        int32 until = int32(f.state.nextWhirlwind - WorldTimer::getMSTime());
        // Native cooldown is 30–40 seconds. A missed prediction must expire.
        bool soon = f.state.nextWhirlwind && until <= 3000 && until >= -12000;
        Unit* king = f.council[MP::KING];
        bool backline = bot->GetPlayerbotAI() && Role(f, bot) != MP::KING &&
            (PlayerbotAI::IsHeal(bot, true) || bot->GetPlayerbotAI()->IsRanged(bot));
        if (king && ((!urgent && backline) || ((backline || king->GetVictim() != bot) && (f.whirlwind || soon))))
            // Keep ranged/healers separated even between pulses. Include native
            // combat reach in the margin; a charged ranged victim must also flee.
            s.hazards.push_back({At(king), std::max(backline ? 20.f : 11.f,
                8.f + king->GetCombatReach() + bot->GetCombatReach() + 2.f)});
        // The tank Maulgar is attacking cannot leave his front; treating it as
        // ordinary melee made Ikpi kite him round the room (15 Oct pull).
        bool tankingKing = king && king->GetVictim() == bot && PlayerbotAI::IsTank(bot, true);
        if (king && Role(f, bot) != MP::KING && !tankingKing)
        {
            float radius = 10.f + king->GetCombatReach() + bot->GetCombatReach() + 2.f;
            bool attackingKing = !backline && !f.council[MP::BLINDEYE] &&
                !f.council[MP::OLM] && !f.council[MP::KIGGLER] && Role(f, bot) < 0;
            int role = Role(f, bot);
            if (attackingKing || backline || (role >= 0 && role < 3))
                s.frontals.push_back({At(king), {std::cos(king->GetOrientation()),
                    std::sin(king->GetOrientation())}, radius, bot->GetCombatReach() + 1.f});
            else
                s.hazards.push_back({At(king), radius});
        }
        return s;
    }
    Unit* Focus(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        if (!f.active || PlayerbotAI::IsHeal(ai->GetBot(), true))
            return nullptr;
        int role = Role(f, ai->GetBot());
        if (role >= 0)
            return f.council[role];
        int focus = LiveFocus(f, ai->IsRanged(ai->GetBot()));
        return focus < 0 ? nullptr : f.council[focus];
    }
    Unit* OwnedMageHeal(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        ObjectGuid healer = ai->GetBot()->GetObjectGuid();
        std::vector<Player*> mages;
        auto owns = f.state.healing.find(healer);
        if (owns != f.state.healing.end())
            if (Unit* target = ai->GetUnit(owns->second))
                if (target->IsPlayer() && target->IsAlive() && Role(f, target) == MP::KROSH)
                    mages.push_back(static_cast<Player*>(target));
        if (f.state.kroshBackupHealer == healer)
            if (Unit* target = ai->GetUnit(f.state.kroshBackup))
                if (target->IsPlayer() && target->IsAlive() && Role(f, target) == MP::KROSH &&
                    std::find(mages.begin(), mages.end(), target) == mages.end())
                    mages.push_back(static_cast<Player*>(target));
        Player* best = nullptr;
        for (Player* mage : mages)
            if (mage->GetHealthPercent() < 100 && (!best || mage->GetHealthPercent() < best->GetHealthPercent()))
                best = mage;
        return best;
    }
    bool HealingMana(Player* healer, Unit* target)
    {
        auto ai = healer->GetPlayerbotAI();
        if (!ai || !target || !healer->IsAlive() || Controlled(healer) ||
            healer->HasAuraType(SPELL_AURA_MOD_SILENCE))
            return false;
        if (Spell* current = healer->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (PlayerbotAI::IsHealSpell(current->m_spellInfo) && current->m_targets.getUnitTarget() == target)
                return true; // Finish a heal whose mana has already been spent.
        for (char const* name : {"flash of light", "holy light", "flash heal", "greater heal",
             "regrowth", "healing touch", "lifebloom", "rejuvenation", "lesser healing wave", "healing wave"})
        {
            uint32 id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            auto spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
            if (spell && healer->HasSpell(id) && PlayerbotAI::IsHealSpell(spell) &&
                healer->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(spell, healer))
                return true;
        }
        return false;
    }
    Unit* PrimaryHeal(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        if (Unit* mage = OwnedMageHeal(ai, f))
            return mage;
        auto it = f.state.healing.find(ai->GetBot()->GetObjectGuid());
        return it == f.state.healing.end() ? f.owners[MP::KING] : ai->GetUnit(it->second);
    }
    float HealingRange(Player* healer)
    {
        auto ai = healer->GetPlayerbotAI();
        if (!ai || !PlayerbotAI::IsHeal(healer, true))
            return 0;
        float range = 0, best = 0;
        for (char const* name : {"holy light", "flash of light", "greater heal", "flash heal",
             "healing touch", "regrowth", "healing wave", "lesser healing wave"})
            if (ai->GetSpellRange(name, &range))
                best = std::max(best, range);
        return std::max(0.f, best - 5.f);
    }
    Player* CoverageHealer(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Player* bot = ai->GetBot();
        int role = Role(f, bot);
        if (role != MP::KIGGLER)
            return nullptr;
        Player* nearest = nullptr;
        for (Player* p : Members(ai))
        {
            if (HealingRange(p) <= 0 || Controlled(p))
                continue;
            if (p->GetObjectGuid() == f.state.dedicatedHealers[role])
                return p;
            if (!nearest || bot->GetDistance(p) < bot->GetDistance(nearest))
                nearest = p;
        }
        return nearest;
    }
    bool InHealerCoverage(PlayerbotAI* ai, MaulgarEncounter const& f, MP::Point point, float z)
    {
        Player* healer = CoverageHealer(ai, f);
        if (!healer)
            return true;
        float horizontal = MP::Length(point - At(healer));
        float vertical = z - healer->GetPositionZ();
        return std::hypot(horizontal, vertical) <= HealingRange(healer) &&
            healer->IsWithinLOS(point.x, point.y, z + 1.5f);
    }
    bool DedicatedHealer(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        auto guid = ai->GetBot()->GetObjectGuid();
        return f.state.kroshBackupHealer == guid ||
            std::find(f.state.dedicatedHealers.begin(), f.state.dedicatedHealers.end(), guid) !=
                f.state.dedicatedHealers.end();
    }
    // Joined spacing circles can cut a Krosh mage off from its healer (1 Nov
    // pull: six Fireballs on Marcer with no healer in reach). While out of range
    // the healer may cross those margins, keeping clear of the real footprints:
    // Blast Wave 15 yards, Arcing Smash, Whirlwind and Arcane Explosion.
    bool CrossingToMage(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Player* healer = ai->GetBot();
        Unit* mage = PlayerbotAI::IsHeal(healer, true) ? PrimaryHeal(ai, f) : nullptr;
        return mage && mage->IsAlive() && Role(f, mage) == MP::KROSH &&
            (healer->GetDistance(mage) >= HealingRange(healer) + 4.f || !healer->IsWithinLOSInMap(mage));
    }
    MP::Scene CrossingScene(Player* bot, MaulgarEncounter const& f)
    {
        MP::Scene s = Scene(bot, f, true);
        Unit* king = f.council[MP::KING];
        if (f.council[MP::KROSH])
            s.hazards.front().radius = 17;
        if (king)
        {
            float whirlwind = 8.f + king->GetCombatReach() + bot->GetCombatReach() + 2.f;
            MP::Point at = At(king);
            for (auto& hazard : s.hazards)
                if (hazard.center.x == at.x && hazard.center.y == at.y)
                    hazard.radius = whirlwind;
            for (auto& frontal : s.frontals)
                frontal.radius = 11.f + king->GetCombatReach();
        }
        return s;
    }
    Unit* DemonTarget(PlayerbotAI* ai, MaulgarEncounter const& f, bool& enslave, bool checkReady = true);
    Unit* PositionTarget(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        if (PlayerbotAI::IsHeal(ai->GetBot(), true))
            return PrimaryHeal(ai, f);
        bool enslave;
        if (Unit* d = DemonTarget(ai, f, enslave, false))
            return d;
        return Focus(ai, f);
    }
    bool Floor(Player* bot, MP::Point p, float& z)
    {
        if (!MP::InRoom(p))
            return false;
        z = bot->GetMap()->GetHeight(p.x, p.y, bot->GetPositionZ() + 4);
        return std::isfinite(z) && z > INVALID_HEIGHT && z > -22 && z < 1 &&
               !bot->GetTerrain()->IsOutdoors(p.x, p.y, z + 1);
    }
    float Score(PlayerbotAI* ai, MaulgarEncounter const& f, MP::Point p)
    {
        Player* bot = ai->GetBot();
        float z = 0;
        if (!MP::Safe(Scene(bot, f), p) || !Floor(bot, p, z))
            return 1e6f;
        int role = Role(f, bot);
        if (!InHealerCoverage(ai, f, p, z))
            return 1e6f;
        // Bring Kiggler's specialist into spare-healer coverage where safe,
        // rather than depending on one isolated dedicated healer indefinitely.
        float coveragePenalty = 0;
        if (role == MP::KIGGLER)
        {
            Player* paired = CoverageHealer(ai, f);
            float spare = 1e6f;
            for (Player* healer : Members(ai))
                if (healer != paired && HealingRange(healer) > 0 && !Controlled(healer) &&
                    healer->IsWithinLOS(p.x, p.y, z + 1.5f))
                    spare = std::min(spare, std::max(0.f, std::hypot(MP::Length(p - At(healer)),
                        z - healer->GetPositionZ()) - HealingRange(healer)));
            if (spare < 1e6f && spare > 0)
                coveragePenalty = spare * 10.f;
        }
        Unit* target = PositionTarget(ai, f);
        if (!target)
            return MP::Length(p - At(bot));
        if (!target->IsWithinLOS(p.x, p.y, z + 1.5f))
            return 1e6f;
        float distance = MP::Length(p - At(target)), score = MP::Length(p - At(bot)) * .06f + coveragePenalty;
        if (role >= 0 && role < 3)
        {
            // Get threat first, then pull the physical council to separate anchors.
            if (target->GetVictim() == bot)
                return score + MP::Length(p - MP::ANCHORS[role]);
            return score + std::abs(distance - std::max(2.f, target->GetCombatReach() + bot->GetCombatReach() - 1)) * 5;
        }
        if (PlayerbotAI::IsHeal(bot, true))
            score += std::max(0.f, distance - 28) * 8 + std::max(0.f, 18 - distance);
        else if (ai->IsRanged(bot))
        {
            float max = 0, range = 0;
            for (auto spell : {"starfire", "wrath", "steady shot", "shoot", "fireball", "frostbolt", "shadow bolt",
                               "lightning bolt", "smite"})
                if (ai->GetSpellRange(spell, &range))
                    max = std::max(max, range);
            max = std::max(20.f, std::min(38.f, max - 1));
            if (role == MP::KROSH && ai->GetSpellRange("spellsteal", &range))
                max = std::min(max, range - 2);
            if (target->GetEntry() == NPC_WILD_FEL_STALKER)
            {
                bool enslave;
                DemonTarget(ai, f, enslave, false);
                if (ai->GetSpellRange(enslave ? "enslave demon" : "banish", &range))
                    max = std::min(max, range - 2);
            }
            float min = target == f.council[MP::KIGGLER] ? 33.5f : target == f.council[MP::KROSH] ? 23.f : 18.f;
            score += std::max(0.f, distance - max) * 15 + std::max(0.f, min - distance) * 15;
            if (role == MP::KROSH || role == MP::KIGGLER)
                score += MP::Length(p - MP::ANCHORS[role]) * .15f;
        }
        else
        {
            score += std::abs(distance - std::max(2.f, target->GetCombatReach() + bot->GetCombatReach() - 1)) * 5;
            MP::Point forward{std::cos(target->GetOrientation()), std::sin(target->GetOrientation())};
            auto d = p - At(target);
            if (d.x * forward.x + d.y * forward.y > 0)
                score += 12;
        }
        if (PlayerbotAI::IsHeal(bot, true) || ai->IsRanged(bot))
            for (Player* other : Members(ai))
                if (other != bot)
                    score += std::max(0.f, 4 - MP::Length(p - At(other))) * .5f;
        return score;
    }
    std::string Json(std::string const& input)
    {
        std::string out;
        for (unsigned char c : input)
        {
            if (c == '"' || c == '\\')
                out += '\\';
            if (c >= 32 && c != ';')
                out += char(c);
        }
        return out;
    }
    void Record(PlayerbotAI* ai, MaulgarEncounter const& f, uint32 now)
    {
        PlayerbotAI* observer = nullptr;
        for (Player* p : Members(ai, false))
            if (p->GetPlayerbotAI() && GroupBotTrace::IsEnabledFor(p->GetPlayerbotAI()))
            {
                observer = p->GetPlayerbotAI();
                break;
            }
        if (!observer)
            return;
        std::ostringstream out;
        out << std::fixed << std::setprecision(3);
        out << "event=frame;schema=1;session=" << f.state.started
            << ";elapsed_ms=" << WorldTimer::getMSTimeDiff(f.state.started, now)
            << ";payload={\"phase\":" << (f.phaseTwo ? 2 : 1) << ",\"whirlwind\":" << f.whirlwind << ",\"council\":[";
        bool first = true;
        for (int i = 0; i < MP::COUNT; ++i)
            if (Unit* u = f.council[i])
            {
                if (!first)
                    out << ',';
                first = false;
                Spell* cast = u->GetCurrentSpell(CURRENT_GENERIC_SPELL);
                out << "{\"entry\":" << u->GetEntry() << ",\"pos\":[" << u->GetPositionX() << ',' << u->GetPositionY()
                    << ',' << u->GetPositionZ() << "],\"hp\":" << u->GetHealthPercent()
                    << ",\"owner\":" << (f.owners[i] ? f.owners[i]->GetObjectGuid().GetRawValue() : 0)
                    << ",\"victim\":" << (u->GetVictim() ? u->GetVictim()->GetObjectGuid().GetRawValue() : 0)
                    << ",\"moving\":" << u->IsMoving()
                    << ",\"stunned\":" << u->hasUnitState(UNIT_STAT_STUNNED)
                    << ",\"rooted\":" << u->hasUnitState(UNIT_STAT_ROOT)
                    << ",\"orientation\":" << u->GetOrientation()
                    << ",\"spell\":" << (cast ? cast->m_spellInfo->Id : 0)
                    << ",\"cast_remaining_ms\":" << (cast ? cast->GetCastedTime() : 0)
                    << ",\"shield\":" << u->HasAura(33147)
                    << ",\"krosh_shield\":" << u->HasAura(33054)
                    << ",\"spell_target\":" << (cast && cast->m_targets.getUnitTarget() ?
                        cast->m_targets.getUnitTarget()->GetObjectGuid().GetRawValue() : 0) << '}';
            }
        out << "],\"players\":[";
        first = true;
        for (Player* p : Members(ai, false))
        {
            if (!first)
                out << ',';
            first = false;
            out << "{\"id\":" << p->GetObjectGuid().GetRawValue() << ",\"name\":\"" << Json(p->GetName())
                << "\",\"pos\":[" << p->GetPositionX() << ',' << p->GetPositionY() << ',' << p->GetPositionZ()
                << "],\"hp\":" << p->GetHealthPercent() << ",\"alive\":" << p->IsAlive() << ",\"role\":" << Role(f, p)
                << ",\"healer\":" << PlayerbotAI::IsHeal(p, true) << ",\"shield\":" << p->HasAura(33054)
                << ",\"decay\":" << p->HasAura(33129)
                << ",\"shield_ms\":" << (p->GetSpellAuraHolder(33054) ?
                    p->GetSpellAuraHolder(33054)->GetAuraDuration() : 0)
                << ",\"mana\":" << p->GetPower(POWER_MANA);
            auto coverage = f.state.healing.find(p->GetObjectGuid());
            Spell* cast = p->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            bool dedicated = std::find(f.state.dedicatedHealers.begin(), f.state.dedicatedHealers.end(),
                p->GetObjectGuid()) != f.state.dedicatedHealers.end() || p->GetObjectGuid() == f.state.kroshBackupHealer;
            out << ",\"backup_heal_owner\":" << (p->GetObjectGuid() == f.state.kroshBackupHealer ?
                    f.state.kroshBackup.GetRawValue() : 0)
                << ",\"heal_owner\":" << (coverage == f.state.healing.end() ? 0 : coverage->second.GetRawValue())
                << ",\"heal_dedicated\":" << dedicated
                << ",\"spell\":" << (cast ? cast->m_spellInfo->Id : 0)
                << ",\"spell_target\":" << (cast && cast->m_targets.getUnitTarget() ?
                    cast->m_targets.getUnitTarget()->GetObjectGuid().GetRawValue() : 0) << '}';
        }
        out << "],\"demons\":[";
        first = true;
        for (Unit* d : f.demons)
        {
            if (!first)
                out << ',';
            first = false;
            out << "{\"id\":" << d->GetObjectGuid().GetRawValue() << ",\"pos\":[" << d->GetPositionX() << ','
                << d->GetPositionY() << "],\"hp\":" << d->GetHealthPercent() << ",\"controlled\":" << d->HasCharmer()
                << ",\"banished\":" << d->HasAuraType(SPELL_AURA_SCHOOL_IMMUNITY) << '}';
        }
        out << "]}";
        GroupBotTrace::LogEncounter(observer, out.str(), "maulgar");
    }
    void PetCommand(Player* bot, Unit* pet, uint32 command, Unit* target)
    {
        WorldPacket packet(CMSG_PET_ACTION);
        packet << pet->GetObjectGuid() << uint32(command | (ACT_COMMAND << 24))
               << (target ? target->GetObjectGuid() : ObjectGuid());
        bot->GetSession()->HandlePetAction(packet);
    }
    bool DemonReady(Unit* demon, uint32 id)
    {
        auto info = sSpellTemplate.LookupEntry<SpellEntry>(id);
        return info && demon->HasSpell(id) && demon->IsSpellReady(*info) && !demon->IsNonMeleeSpellCasted(true);
    }
    bool DemonCast(PlayerbotAI* ai, Unit* demon, uint32 id, Unit* target)
    {
        if (ai->GetBot()->GetCharm() != demon || !demon->HasCharmer(ai->GetBot()->GetObjectGuid()) ||
            !DemonReady(demon, id))
            return false;
        SpellCastTargets targets;
        targets.setUnitTarget(target);
        WorldPacket packet(CMSG_PET_CAST_SPELL);
        packet << demon->GetObjectGuid() << id;
        targets.write(packet);
        ai->GetBot()->GetSession()->HandlePetCastSpellOpcode(packet);
        bool accepted = !DemonReady(demon, id);
        if (accepted)
            GroupBotTrace::LogReason(ai, "maulgar_demon", "controlled_native_spell", target,
                                     "spell=" + std::to_string(id));
        return accepted;
    }
    bool ControlKnown(Player* p, Unit* target, char const* name)
    {
        auto other = p->GetPlayerbotAI();
        uint32 id = other->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
        float range = 0;
        if (!id || !p->HasSpell(id) || !p->IsSpellReady(id) || !other->GetSpellRange(name, &range))
            return false;
        SpellCastResult result = SPELL_CAST_OK;
        return other->CanCastSpell(name, target, 0, nullptr, true, false, false, &result) ||
            result == SPELL_FAILED_SPELL_IN_PROGRESS || result == SPELL_FAILED_NOT_READY;
    }
    Spell* ControlCast(Player* p, Unit* target = nullptr)
    {
        for (CurrentSpellTypes type : {CURRENT_GENERIC_SPELL, CURRENT_CHANNELED_SPELL})
            if (Spell* cast = p->GetCurrentSpell(type))
            {
                Unit* recipient = cast->m_targets.getUnitTarget();
                if (!recipient || recipient->GetEntry() != NPC_WILD_FEL_STALKER ||
                    (target && target != recipient))
                    continue;
                bool control = cast->m_spellInfo->Mechanic == MECHANIC_BANISH;
                for (int i = 0; i < 3; ++i)
                    control = control || cast->m_spellInfo->EffectApplyAuraName[i] == SPELL_AURA_MOD_CHARM;
                if (control)
                    return cast;
            }
        return nullptr;
    }
    Unit* DemonTarget(PlayerbotAI* ai, MaulgarEncounter const& f, bool& enslave, bool checkReady)
    {
        enslave = false;
        if (ai->GetBot()->getClass() != CLASS_WARLOCK)
            return nullptr;
        std::vector<Player*> locks;
        for (Player* p : Members(ai))
            if (p->getClass() == CLASS_WARLOCK && p->GetPlayerbotAI() && !Controlled(p) && Role(f, p) < 0)
                locks.push_back(p);
        if (locks.empty())
            return nullptr;
        std::set<ObjectGuid> reserved;
        for (Unit* d : f.demons)
        {
            if (d->HasCharmer() || d->HasAuraType(SPELL_AURA_SCHOOL_IMMUNITY))
                continue;
            Player* owner = nullptr;
            bool charm = false;
            // A native cast already underway owns its target until it ends.
            // A readiness query during that cast cannot revoke its permission.
            for (Player* lock : locks)
                if (Spell* cast = ControlCast(lock, d))
                {
                    owner = lock;
                    charm = cast->m_spellInfo->Mechanic != MECHANIC_BANISH;
                    break;
                }
            for (bool preferEnslave : {true, false})
            {
                if (owner)
                    break;
                if (preferEnslave && !f.council[MP::OLM])
                    continue;
                for (Player* lock : locks)
                    if (!ControlCast(lock) &&
                        (!preferEnslave || (!lock->HasCharm() && !reserved.count(lock->GetObjectGuid()))) &&
                        ControlKnown(lock, d, preferEnslave ? "enslave demon" : "banish") &&
                        (!owner || lock->GetDistance(d) < owner->GetDistance(d)))
                        owner = lock;
                if (owner)
                {
                    charm = preferEnslave;
                    break;
                }
            }
            if (!owner)
                continue;
            // If the planned charmer still needs an approach, an idle in-range
            // warlock may Banish immediately instead of leaving the add loose.
            float controlRange = 0;
            if (charm && !ControlCast(owner, d) &&
                ((!owner->IsWithinLOSInMap(d) ||
                  (owner->GetPlayerbotAI()->GetSpellRange("enslave demon", &controlRange) &&
                   owner->GetDistance(d) >= controlRange)) || !MP::Safe(Scene(owner, f, true), At(owner))))
                for (Player* lock : locks)
                    if (!ControlCast(lock) && MP::Safe(Scene(lock, f, true), At(lock)) && ControlKnown(lock, d, "banish") &&
                        lock->GetPlayerbotAI()->CanCastSpell("banish", d, 0))
                    {
                        owner = lock;
                        charm = false;
                        break;
                    }
            if (charm)
                reserved.insert(owner->GetObjectGuid());
            if (owner != ai->GetBot())
                continue;
            enslave = charm;
            if (!checkReady || ai->CanCastSpell(enslave ? "enslave demon" : "banish", d, 0))
                return d;
        }
        return nullptr;
    }
    Player* KroshStealer(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Unit* krosh = f.council[MP::KROSH];
        if (!krosh || !krosh->HasAura(33054))
            return nullptr;
        std::vector<Player*> mages;
        for (Player* p : Members(ai))
            if (Role(f, p) == MP::KROSH && !ControlledExceptIceBlock(p))
                mages.push_back(p);
        std::stable_sort(mages.begin(), mages.end(), [&](Player* a, Player* b) {
            auto rank = [&](Player* p) { return p == krosh->GetVictim() ? 0 : p == f.owners[MP::KROSH] ? 1 : 2; };
            return rank(a) < rank(b);
        });
        for (Player* p : mages)
        {
            auto other = p->GetPlayerbotAI();
            if (p->HasAura(SPELL_ICE_BLOCK))
            {
                // 15 Oct pull: Marcer Ice Blocked a gap Fireball, could not steal
                // the next shield, Biana took it and Krosh one-shot Marcer.
                // An Ice Blocked victim keeps the reservation; it cancels Ice
                // Block once no Fireball can still be in flight.
                if (p != krosh->GetVictim())
                    continue;
                float range = 0;
                auto spell = sSpellTemplate.LookupEntry<SpellEntry>(30449);
                if (spell && p->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(spell, p) &&
                    p->HasSpell(30449) && p->IsSpellReady(30449) && p->IsWithinLOSInMap(krosh) &&
                    other->GetSpellRange("spellsteal", &range) && p->GetDistance(krosh) < range)
                    return p;
                continue;
            }
            SpellCastResult result = SPELL_CAST_OK;
            if (other->CanCastSpell("spellsteal", krosh, 0, nullptr, false, false, false, &result))
                return p;
            float range = 0;
            auto spell = sSpellTemplate.LookupEntry<SpellEntry>(30449);
            if (spell && p->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(spell, p) &&
                (result == SPELL_FAILED_SPELL_IN_PROGRESS || result == SPELL_FAILED_NOT_READY) &&
                p->HasSpell(30449) && p->IsSpellReady(30449) &&
                p->IsWithinLOSInMap(krosh) && other->GetSpellRange("spellsteal", &range) && p->GetDistance(krosh) < range)
                return p;
        }
        return nullptr;
    }
    int32 ShieldRemaining(Player* mage)
    {
        if (SpellAuraHolder* shield = mage->GetSpellAuraHolder(33054))
            return shield->GetAuraDuration();
        return 0;
    }
    // Greater Fireball 33051 travels at 24 yd/s. Keep Ice Block until the last
    // launched projectile has landed and the current cast is not about to launch.
    bool IceBlockReleaseSafe(MaulgarEncounter const& f, Player* mage)
    {
        Unit* krosh = f.council[MP::KROSH];
        if (!krosh)
            return true;
        uint32 now = WorldTimer::getMSTime();
        if (Spell* cast = krosh->GetCurrentSpell(CURRENT_GENERIC_SPELL))
            if (cast->m_spellInfo->Id == 33051 && cast->m_targets.getUnitTarget() == mage &&
                cast->GetCastedTime() < 250)
                return false;
        if (!f.state.kroshLastLaunch)
            return true;
        uint32 flight = uint32(krosh->GetDistance(mage) / 24.f * 1000.f) + 700;
        return WorldTimer::getMSTimeDiff(f.state.kroshLastLaunch, now) > flight;
    }
    bool IsFireWard(uint32 id)
    {
        for (uint32 rank : {543u, 8457u, 8458u, 10223u, 10225u, 27128u})
            if (id == rank)
                return true;
        return false;
    }
    // Any healer within range treats a Krosh mage in danger as an emergency:
    // an unshielded Greater Fireball (8.5-9.5k) can kill from high health.
    Unit* EmergencyMageHeal(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Player* healer = ai->GetBot();
        if (!f.council[MP::KROSH] || !PlayerbotAI::IsHeal(healer, true))
            return nullptr;
        if (DedicatedHealer(ai, f))
        {
            // A dedicated healer whose physical tank is collapsing keeps it.
            auto it = f.state.healing.find(healer->GetObjectGuid());
            Unit* own = it == f.state.healing.end() ? nullptr : ai->GetUnit(it->second);
            if (own && own->IsAlive() && Role(f, own) != MP::KROSH && own->GetHealthPercent() < 30)
                return nullptr;
        }
        Player* best = nullptr;
        for (Player* mage : Members(ai))
        {
            if (Role(f, mage) != MP::KROSH || !mage->IsAlive())
                continue;
            bool exposed = !mage->HasAura(33054) && f.council[MP::KROSH]->GetVictim() == mage;
            if (mage->GetHealthPercent() >= (exposed ? 90.f : 70.f) ||
                healer->GetDistance(mage) >= HealingRange(healer) + 4.f || !healer->IsWithinLOSInMap(mage))
                continue;
            if (!best || mage->GetHealthPercent() < best->GetHealthPercent())
                best = mage;
        }
        return best;
    }
    bool ShieldWait(PlayerbotAI* ai, MaulgarEncounter const& f)
    {
        Player* bot = ai->GetBot();
        return f.council[MP::KROSH] && Role(f, bot) == MP::KROSH &&
            (bot == KroshStealer(ai, f) || (f.council[MP::KROSH]->GetVictim() == bot &&
                ShieldRemaining(bot) <= 3000));
    }
    bool MageNeedsPreparation(PlayerbotAI* ai)
    {
        Player* p = ai->GetBot();
        if (!MaulgarMageBuffOverride(p))
            return false;
        if (!p->HasAura(17626) || !p->HasAura(33257) || p->HasAura(1038) || p->HasAura(25895))
            return true;
        for (auto const& aura : p->GetSpellAuraHolderMap())
            if (aura.first != 17626 && aura.first != 33257 && MaulgarMageBuffReplaced(aura.first))
                return true;
        return false;
    }
    Player* MageNeedsKings(PlayerbotAI* ai)
    {
        if (ai->GetBot()->getClass() != CLASS_PALADIN)
            return nullptr;
        for (Player* p : Members(ai))
            if (MaulgarMageBuffOverride(p) && !p->HasAura(20217) && !p->HasAura(25898) &&
                (ai->CanCastSpell("blessing of kings", p, 0) || ai->CanCastSpell("greater blessing of kings", p, 0)))
                return p;
        return nullptr;
    }
} // namespace
bool GruulsLair::MaulgarMageTanking(PlayerbotAI* ai)
{
    if (!ai || ai->GetBot()->getClass() != CLASS_MAGE)
        return false;
    auto f = GetMaulgarEncounter(ai);
    return f.active && f.council[MP::KROSH] && Role(f, ai->GetBot()) == MP::KROSH;
}
bool GruulsLair::MaulgarWaitingShield(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    return f.active && f.council[MP::KROSH] && ShieldWait(ai, f);
}
bool GruulsLair::MaulgarMageBuffOverride(Player* player)
{
    if (!player || !player->GetPlayerbotAI() || !player->IsAlive() || player->getClass() != CLASS_MAGE ||
        player->GetMapId() != MAP_GRUULS_LAIR || !player->GetGroup() || !player->HasSpell(30449) ||
        !MP::InRoom(At(player)))
        return false;
    auto ai = player->GetPlayerbotAI();
    auto f = GetMaulgarEncounter(ai);
    if (f.active)
        return f.council[MP::KROSH] && Role(f, player) == MP::KROSH;
    return FindCreature(ai, NPC_KROSH_FIREHAND, 180) && FindCreature(ai, NPC_HIGH_KING_MAULGAR, 180);
}
bool GruulsLair::MaulgarMageBuffReplaced(uint32 spellId)
{
    auto spell = sSpellTemplate.LookupEntry<SpellEntry>(spellId);
    return (spell && spell->SpellIconID == 59) || spellId == 17624 || spellId == 17627 ||
        spellId == 17628 || spellId == 17629 || spellId == 28518 || spellId == 28520 ||
        spellId == 28521 || spellId == 28540 || spellId == 29333;
}
bool GruulsLair::MaulgarPreparationNeeded(PlayerbotAI* ai)
{
    return MageNeedsPreparation(ai) || MageNeedsKings(ai);
}
bool GruulsLair::MaulgarPrepare(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    bool changed = false;
    if (MaulgarMageBuffOverride(bot))
    {
        // Match this server's existing automatic world-buff mechanism. Food/
        // flask preferences are scoped to the Krosh job, not the mage class.
        std::vector<uint32> remove{1038u, 25895u};
        for (auto const& aura : bot->GetSpellAuraHolderMap())
            if (aura.first != 17626 && aura.first != 33257 && MaulgarMageBuffReplaced(aura.first))
                remove.push_back(aura.first);
        for (uint32 id : remove)
            if (bot->HasAura(id))
            {
                bot->RemoveAurasDueToSpell(id);
                changed = true;
            }
        for (uint32 id : {17626u, 33257u})
            if (!bot->HasAura(id))
                changed = ai->AddAura(bot, id) || changed;
    }
    if (Player* mage = MageNeedsKings(ai))
    {
        char const* name = ai->CanCastSpell("blessing of kings", mage, 0) ?
            "blessing of kings" : "greater blessing of kings";
        changed = ai->CastSpell(name, mage) || changed;
    }
    return changed;
}
Unit* GruulsLair::FindCreature(PlayerbotAI* ai, uint32 entry, float range)
{
    Player* bot = ai->GetBot();
    if (!bot || !bot->IsInWorld() || bot->GetMapId() != MAP_GRUULS_LAIR)
        return nullptr;
    std::list<Unit*> units;
    MaNGOS::AllCreaturesOfEntryInRangeCheck check(bot, entry, range);
    MaNGOS::UnitListSearcher<MaNGOS::AllCreaturesOfEntryInRangeCheck> searcher(units, check);
    Cell::VisitAllObjects(bot, searcher, range);
    for (Unit* u : units)
        if (u && u->IsAlive())
            return u;
    return nullptr;
}
MaulgarEncounter GruulsLair::GetMaulgarEncounter(PlayerbotAI* ai)
{
    MaulgarEncounter f;
    Player* bot = ai ? ai->GetBot() : nullptr;
    if (!bot || !bot->IsInWorld() || bot->IsBeingTeleported() || bot->GetMapId() != MAP_GRUULS_LAIR || !bot->GetGroup())
        return f;
    auto state = ai->GetAiObjectContext()->GetValue<MaulgarState>("maulgar state")->Get();
    uint32 now = WorldTimer::getMSTime();
    // Only a living bot inside the room may rebuild and share the roster.
    // 15 Oct pull: dead Cish (and others) kept scanning; their Members() view
    // held two players, Ikpi "vanished" and Maulgar was handed to Bemvaen.
    bool refresh = (!state.scanned || WorldTimer::getMSTimeDiff(state.scanned, now) >= 250) &&
        bot->IsAlive() && MP::InRoom(At(bot));
    if (refresh)
    {
        auto previous = state.council;
        auto previousDemons = state.demons;
        state.council = {};
        state.demons.clear();
        bool engaged = false;
        std::list<Unit*> units;
        MaNGOS::AnyUnitInObjectRangeCheck check(bot, 180);
        MaNGOS::UnitListSearcher<MaNGOS::AnyUnitInObjectRangeCheck> searcher(units, check);
        Cell::VisitAllObjects(bot, searcher, 180);
        for (Unit* u : units)
        {
            if (!u || !u->IsAlive() || !u->IsInWorld() || u->GetMap() != bot->GetMap())
                continue;
            for (int i = 0; i < MP::COUNT; ++i)
                if (u->GetEntry() == MP::ENTRIES[i])
                {
                    state.council[i] = u->GetObjectGuid();
                    engaged = engaged || IsGroupEngagedAoeTarget(ai, u);
                }
            if (u->GetEntry() == NPC_WILD_FEL_STALKER)
                state.demons.push_back(u->GetObjectGuid());
        }
        std::sort(state.demons.begin(), state.demons.end());
        bool newPull = !state.started;
        for (int i = 0; i < MP::COUNT; ++i)
            if (previous[i] && state.council[i] && previous[i] != state.council[i])
                newPull = true;
        state.pullEngaged = state.pullEngaged || engaged;
        bool stagedPull = state.pullRequested && !state.pullEngaged &&
                          WorldTimer::getMSTimeDiff(state.pullRequested, now) < 15000;
        if (!engaged && !stagedPull)
        {
            state = MaulgarState();
            state.scanned = now;
            Share(ai, state);
            return f;
        }
        if (newPull)
        {
            state.owners = {};
            state.healing.clear();
            state.dedicatedHealers = {};
            state.observedHealCreated = 0;
            state.started = now;
            state.nextWhirlwind = now + 30000;
            state.interruptOwner = state.lastInterrupter = ObjectGuid();
            state.interruptUntil = 0;
            state.whirlwindWasActive = false;
            state.ownerLostSince = {};
            state.kroshFireballEnd = state.kroshLastLaunch = 0;
        }
        if (Unit* krosh = state.council[MP::KROSH] ? ai->GetUnit(state.council[MP::KROSH]) : nullptr)
        {
            if (state.kroshFireballEnd && int32(now - state.kroshFireballEnd) >= 0)
            {
                state.kroshLastLaunch = state.kroshFireballEnd;
                state.kroshFireballEnd = 0;
            }
            Spell* cast = krosh->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (cast && cast->m_spellInfo->Id == 33051)
                state.kroshFireballEnd = now + cast->GetCastedTime();
        }
        auto members = Members(ai);
        std::vector<MP::Candidate> candidates;
        for (Player* p : members)
            if (PlayerbotAI* other = p->GetPlayerbotAI())
            {
                MP::Candidate c;
                c.id = p->GetObjectGuid().GetRawValue();
                c.health = float(p->GetMaxHealth());
                c.armor = float(p->GetArmor());
                c.tank = PlayerbotAI::IsTank(p, true);
                c.healer = PlayerbotAI::IsHeal(p, true);
                c.main = IsMaintank(other) || bot->GetGroup()->GetMainTankGuid() == p->GetObjectGuid();
                c.offtank2 = IsOfftank2(other);
                c.offtank = IsOfftank(other) && !c.offtank2;
                c.mage = p->getClass() == CLASS_MAGE && p->HasSpell(30449);
                c.moonkin =
                    p->getClass() == CLASS_DRUID && p->HasSpell(24858) && LongRange(other, {"starfire", "wrath"});
                c.ranged = other->IsRanged(p) && LongRange(other, {"steady shot", "shoot", "fireball", "frostbolt",
                                                                   "shadow bolt", "lightning bolt"});
                c.paladin = p->getClass() == CLASS_PALADIN;
                candidates.push_back(c);
            }
        std::array<uint64_t, MP::COUNT> old{};
        std::array<bool, MP::COUNT> live{};
        for (int i = 0; i < MP::COUNT; ++i)
        {
            old[i] = state.owners[i].GetRawValue();
            live[i] = bool(state.council[i]);
        }
        // Tank-death failsafe: a living tank holding a physical council member
        // takes the job if the owner is gone, or has not held it for 4s.
        std::array<uint64_t, MP::COUNT> adopt{};
        for (int i : {MP::KING, MP::BLINDEYE, MP::OLM})
        {
            Unit* boss = live[i] ? ai->GetUnit(state.council[i]) : nullptr;
            Unit* victim = boss ? boss->GetVictim() : nullptr;
            auto holder = victim ? std::find_if(members.begin(), members.end(),
                [&](Player* p) { return p == victim; }) : members.end();
            if (holder == members.end() || !PlayerbotAI::IsTank(*holder, true) ||
                victim->GetObjectGuid() == state.owners[i])
            {
                state.ownerLostSince[i] = 0;
                continue;
            }
            bool ownerPresent = std::any_of(candidates.begin(), candidates.end(),
                [&](MP::Candidate const& c) { return c.id == old[i] && c.tank; });
            if (!state.ownerLostSince[i])
                state.ownerLostSince[i] = now;
            if (!ownerPresent || WorldTimer::getMSTimeDiff(state.ownerLostSince[i], now) >= 4000)
                adopt[i] = victim->GetObjectGuid().GetRawValue();
        }
        auto assignments = MP::Assign(candidates, old, live, adopt);
        for (int i : {MP::KING, MP::BLINDEYE, MP::OLM})
            if (assignments[i] != old[i])
                state.ownerLostSince[i] = 0;
        for (int i = 0; i < MP::COUNT; ++i)
            state.owners[i] = ObjectGuid(assignments[i]);
        auto backup = std::find_if(candidates.begin(), candidates.end(), [&](MP::Candidate const& c) {
            return c.id == state.kroshBackup.GetRawValue() && c.mage &&
                std::find(assignments.begin(), assignments.end(), c.id) == assignments.end();
        });
        if (!live[MP::KROSH] || backup == candidates.end())
            state.kroshBackup = ObjectGuid();
        if (live[MP::KROSH] && !state.kroshBackup)
        {
            MP::Candidate const* best = nullptr;
            for (auto const& c : candidates)
                if (c.mage && std::find(assignments.begin(), assignments.end(), c.id) == assignments.end() &&
                    (!best || c.health > best->health || (c.health == best->health && c.id < best->id)))
                    best = &c;
            if (best)
                state.kroshBackup = ObjectGuid(best->id);
        }
        for (auto it = state.healing.begin(); it != state.healing.end();)
        {
            bool valid = (std::find(state.owners.begin(), state.owners.end(), it->second) != state.owners.end() ||
                (state.kroshBackup && it->second == state.kroshBackup)) &&
                         std::any_of(members.begin(), members.end(), [&](Player* p) {
                             return p->GetObjectGuid() == it->first && PlayerbotAI::IsHeal(p, true);
                         });
            if (!valid)
                it = state.healing.erase(it);
            else
                ++it;
        }
        // Randomize only available healers; valid dedicated pairs stay fixed.
        std::set<ObjectGuid> dedicated;
        for (int i = 0; i < MP::COUNT; ++i)
        {
            auto it = state.healing.find(state.dedicatedHealers[i]);
            Player* healer = state.dedicatedHealers[i] ? static_cast<Player*>(ai->GetUnit(state.dedicatedHealers[i])) : nullptr;
            if (!state.owners[i] || it == state.healing.end() || it->second != state.owners[i] ||
                dedicated.count(state.dedicatedHealers[i]) ||
                (i == MP::KROSH && healer && !HealingMana(healer, ai->GetUnit(state.owners[i]))))
                state.dedicatedHealers[i] = ObjectGuid();
            else
                dedicated.insert(state.dedicatedHealers[i]);
        }
        auto backupPair = state.healing.find(state.kroshBackupHealer);
        bool sharedBackup = state.kroshBackupHealer &&
            state.kroshBackupHealer == state.dedicatedHealers[MP::KROSH];
        Player* backupHealer = state.kroshBackupHealer ? static_cast<Player*>(ai->GetUnit(state.kroshBackupHealer)) : nullptr;
        if (!state.kroshBackup || !backupHealer || backupPair == state.healing.end() ||
            (!sharedBackup && (backupPair->second != state.kroshBackup || dedicated.count(state.kroshBackupHealer))) ||
            !HealingMana(backupHealer, ai->GetUnit(state.kroshBackup)))
            state.kroshBackupHealer = ObjectGuid();
        else if (!sharedBackup)
            dedicated.insert(state.kroshBackupHealer);
        std::vector<Player*> availableHealers;
        for (Player* p : members)
            if (p->GetPlayerbotAI() && PlayerbotAI::IsHeal(p, true) && !dedicated.count(p->GetObjectGuid()))
                availableHealers.push_back(p);
        for (size_t i = availableHealers.size(); i > 1; --i)
            std::swap(availableHealers[i - 1], availableHealers[urand(0, uint32(i - 1))]);
        for (int i : {MP::KING, MP::KROSH, MP::OLM, MP::BLINDEYE, MP::KIGGLER})
            if (state.owners[i] && !state.dedicatedHealers[i] && !availableHealers.empty())
            {
                auto chosen = std::find_if(availableHealers.rbegin(), availableHealers.rend(), [&](Player* p) {
                    return i != MP::KROSH || HealingMana(p, ai->GetUnit(state.owners[i]));
                });
                if (chosen == availableHealers.rend())
                    continue;
                Player* healer = *chosen;
                availableHealers.erase(std::next(chosen).base());
                state.dedicatedHealers[i] = healer->GetObjectGuid();
                state.healing[healer->GetObjectGuid()] = state.owners[i];
            }
        if (!state.dedicatedHealers[MP::KROSH] && state.owners[MP::KROSH] && state.kroshBackupHealer)
            if (Player* healer = static_cast<Player*>(ai->GetUnit(state.kroshBackupHealer)))
                if (HealingMana(healer, ai->GetUnit(state.owners[MP::KROSH])))
                {
                    state.dedicatedHealers[MP::KROSH] = healer->GetObjectGuid();
                    state.healing[healer->GetObjectGuid()] = state.owners[MP::KROSH];
                }
        // A sixth healer gets an independent random backup-mage assignment.
        // With five healers, share Krosh's priority healer without stripping a
        // living physical specialist's only coverage. Upgrade when one frees.
        if (state.kroshBackup && (!state.kroshBackupHealer ||
            state.kroshBackupHealer == state.dedicatedHealers[MP::KROSH]))
        {
            auto chosen = std::find_if(availableHealers.rbegin(), availableHealers.rend(), [&](Player* p) {
                return HealingMana(p, ai->GetUnit(state.kroshBackup));
            });
            if (chosen != availableHealers.rend())
            {
                Player* healer = *chosen;
                availableHealers.erase(std::next(chosen).base());
                state.kroshBackupHealer = healer->GetObjectGuid();
                state.healing[healer->GetObjectGuid()] = state.kroshBackup;
            }
            else
                state.kroshBackupHealer = state.dedicatedHealers[MP::KROSH];
        }
        std::map<ObjectGuid, int> coverage;
        for (auto const& pair : state.healing)
            ++coverage[pair.second];
        for (Player* p : members)
            if (PlayerbotAI::IsHeal(p, true) && p->GetPlayerbotAI() && !state.healing.count(p->GetObjectGuid()))
            {
                int best = -1, score = 10000;
                for (int i : {MP::KROSH, MP::KING, MP::OLM, MP::BLINDEYE, MP::KIGGLER})
                    if (state.owners[i])
                    {
                        int cost = coverage[state.owners[i]] * (i == MP::KING ? 2 : 3);
                        if (cost < score)
                        {
                            score = cost;
                            best = i;
                        }
                    }
                if (best >= 0)
                {
                    state.healing[p->GetObjectGuid()] = state.owners[best];
                    ++coverage[state.owners[best]];
                }
            }
        state.scanned = now;
        Share(ai, state);
        if (previousDemons != state.demons)
            for (Player* p : members)
                if (p->getClass() == CLASS_WARLOCK && p->GetPlayerbotAI())
                    p->GetPlayerbotAI()->ForceImmediateInternalUpdate();
        Unit* blindeye = state.council[MP::BLINDEYE] ? ai->GetUnit(state.council[MP::BLINDEYE]) : nullptr;
        Spell* heal = HealCast(blindeye);
        uint32 created = heal ? heal->GetCreationTime() : 0;
        if (created && created != state.observedHealCreated)
            for (Player* p : members)
                if (p->GetPlayerbotAI())
                    p->GetPlayerbotAI()->ForceImmediateInternalUpdate();
        if (state.observedHealCreated != created)
        {
            state.observedHealCreated = created;
            Share(ai, state);
        }
        if (newPull || assignments != old)
            GroupBotTrace::LogReason(
                ai, "maulgar_roster", "automatic_council_roles", nullptr,
                "king=" + std::to_string(assignments[0]) + ";blindeye=" + std::to_string(assignments[1]) +
                    ";olm=" + std::to_string(assignments[2]) + ";krosh=" + std::to_string(assignments[3]) +
                    ";kiggler=" + std::to_string(assignments[4]) +
                    ";krosh_backup=" + std::to_string(state.kroshBackup.GetRawValue()));
    }
    f.state = state;
    f.active = state.started != 0;
    auto members = Members(ai);
    for (int i = 0; i < MP::COUNT; ++i)
    {
        Unit* u = state.council[i] ? ai->GetUnit(state.council[i]) : nullptr;
        if (u && u->IsAlive() && u->IsInWorld() && u->GetMap() == bot->GetMap())
            f.council[i] = u;
        for (Player* p : members)
            if (state.owners[i] == p->GetObjectGuid())
                f.owners[i] = p;
    }
    for (auto guid : state.demons)
        if (Unit* u = ai->GetUnit(guid))
            if (u->IsAlive() && u->IsInWorld() && u->GetMap() == bot->GetMap())
                f.demons.push_back(u);
    Unit* king = f.council[MP::KING];
    f.whirlwind = king && king->HasAura(33238);
    f.phaseTwo = king && (king->HasAura(33232) || king->GetHealthPercent() < 50);
    if (f.whirlwind != state.whirlwindWasActive)
    {
        state.whirlwindWasActive = f.whirlwind;
        if (f.whirlwind)
            state.nextWhirlwind = now + 30000;
        Share(ai, state);
        f.state = state;
    }
    if (refresh && f.active)
        Record(ai, f, now);
    return f;
}
Player* GruulsLair::GetTank(PlayerbotAI* ai, uint8 index)
{
    return index < 3 ? GetMaulgarEncounter(ai).owners[index] : nullptr;
}
Player* GruulsLair::GetKroshMageTank(PlayerbotAI* ai)
{
    return GetMaulgarEncounter(ai).owners[MP::KROSH];
}
Player* GruulsLair::GetKigglerMoonkinTank(PlayerbotAI* ai)
{
    return GetMaulgarEncounter(ai).owners[MP::KIGGLER];
}
bool GruulsLair::IsCouncilMember(uint32 entry)
{
    return std::find(MP::ENTRIES.begin(), MP::ENTRIES.end(), entry) != MP::ENTRIES.end();
}
bool GruulsLair::IsAssignedCouncilSpecialist(PlayerbotAI* ai, Player* p)
{
    return Role(GetMaulgarEncounter(ai), p) >= 0;
}
bool GruulsLair::MaulgarGroupNeedsStrategy(PlayerbotAI* ai)
{
    if (!GetMaulgarEncounter(ai).active)
        return false;
    for (Player* p : Members(ai))
        if (auto other = p->GetPlayerbotAI())
            if (!other->HasStrategy("high king maulgar", BotState::BOT_STATE_COMBAT) ||
                !other->HasStrategy("high king maulgar", BotState::BOT_STATE_REACTION))
                return true;
    return false;
}
bool GruulsLair::MaulgarEnableGroup(PlayerbotAI* ai)
{
    if (!GetMaulgarEncounter(ai).active)
        return false;
    for (Player* p : Members(ai))
        if (auto other = p->GetPlayerbotAI())
        {
            // PullMultiplier demotes every non-pull action while a native
            // single-target pull remains pending. End it when the council
            // controller takes over or it suppresses taunts/forms/heals.
            if (auto pull = PullStrategy::Get(other))
                pull->OnPullEnded();
            bool added = false;
            for (BotState state : {BotState::BOT_STATE_COMBAT, BotState::BOT_STATE_NON_COMBAT,
                                   BotState::BOT_STATE_REACTION, BotState::BOT_STATE_DEAD})
                if (!other->HasStrategy("high king maulgar", state))
                {
                    other->ChangeStrategy("+high king maulgar", state);
                    added = true;
                }
            // 2026-11-28: a pre-pull `stay` vetoes generic reach melee / reach spell all
            // fight. Only when the strategy is added (this runs every coordinate tick and a
            // `stay` typed mid-fight is a deliberate order). Restored by the disable action.
            if (added)
                BossCombatStay::Suspend(other, "maulgar");
        }
    return true;
}
bool GruulsLair::MaulgarRequestPull(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (!bot->GetGroup() || bot->GetMapId() != MAP_GRUULS_LAIR || !bot->IsAlive() ||
        !FindCreature(ai, NPC_HIGH_KING_MAULGAR, 180))
        return false;
    auto f = GetMaulgarEncounter(ai);
    if (f.active)
        return true; // One group chat command reaches multiple bots; never restart its timer.
    auto state = MaulgarState();
    state.pullRequested = WorldTimer::getMSTime();
    Share(ai, state);
    f = GetMaulgarEncounter(ai);
    MaulgarEnableGroup(ai);
    GroupBotTrace::LogCcGate(ai, "maulgar_pull", "reason=explicit_pull;result=tanks_first;support_delay_ms=2000");
    for (Player* p : Members(ai))
        if (auto other = p->GetPlayerbotAI())
        {
            MaulgarPrepare(other);
            MaulgarRecallPet(other);
            other->ForceImmediateInternalUpdate();
            int role = Role(f, p);
            if (role >= 0)
            {
                Event event;
                other->DoSpecificAction("maulgar coordinate", event, true);
                MaulgarPosition(other);
            }
        }
    return true;
}
bool GruulsLair::MaulgarRoleReleased(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !f.state.pullRequested)
        return true;
    int role = Role(f, ai->GetBot());
    return role >= 0 || (PlayerbotAI::IsHeal(ai->GetBot(), true) && OwnedMageHeal(ai, f)) ||
           WorldTimer::getMSTimeDiff(f.state.pullRequested, WorldTimer::getMSTime()) >= 2000;
}
Unit* GruulsLair::GetMaulgarTarget(PlayerbotAI* ai)
{
    return Focus(ai, GetMaulgarEncounter(ai));
}
bool GruulsLair::MaulgarDanger(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    return f.active && !MP::Safe(Scene(ai->GetBot(), f, true), At(ai->GetBot()));
}
bool GruulsLair::MaulgarUrgentPosition(PlayerbotAI* ai)
{
    if (MaulgarDanger(ai))
        return true;
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (f.active && Role(f, bot) == MP::KIGGLER &&
        (!InHealerCoverage(ai, f, At(bot), bot->GetPositionZ()) || Score(ai, f, At(bot)) > 9))
        return true;
    bool enslave;
    if (f.active && MaulgarRoleReleased(ai))
        if (Unit* d = DemonTarget(ai, f, enslave, false))
        {
            float range = 0;
            if (ai->GetSpellRange(enslave ? "enslave demon" : "banish", &range) &&
                (bot->GetDistance(d) > range - 2 || !bot->IsWithinLOSInMap(d)))
                return true;
        }
    Unit* primary = PrimaryHeal(ai, f);
    if (MaulgarMageHealInRange(ai) || RouteBlocked(ai))
        return false;
    if (!f.active || !MaulgarRoleReleased(ai) || !PlayerbotAI::IsHeal(bot, true) || !primary ||
        (MP::Length(At(bot) - At(primary)) <= 28 && bot->IsWithinLOSInMap(primary)))
        return false;
    // Repeated nearby cross-heals otherwise keep a distant specialist's
    // assigned healer stationary forever. Preserve genuine emergency casts.
    if (Spell* cast = bot->GetCurrentSpell(CURRENT_GENERIC_SPELL))
        if (Unit* recipient = cast->m_targets.getUnitTarget())
            if ((recipient == primary && bot->GetDistance(primary) < 39 && bot->IsWithinLOSInMap(primary)) ||
                (recipient->GetHealthPercent() < 25 && primary->GetHealthPercent() >= 50))
                return false;
    return true;
}
bool GruulsLair::MaulgarNeedsPosition(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (!f.active || !bot->IsAlive())
        return false;
    if (MaulgarDanger(ai))
        return true;
    if (!MaulgarRoleReleased(ai))
        return false;
    if (!InHealerCoverage(ai, f, At(bot), bot->GetPositionZ()))
        return true;
    int role = Role(f, bot);
    if (role >= 0 && role < 3 && f.council[role] && f.council[role]->GetVictim() == bot)
        // Do not keep outrunning a boss that is still catching up, especially
        // a casting Blindeye. Stay in range to build threat before the next step.
        return bot->CanReachWithMeleeAttack(f.council[role]) && MP::Length(At(bot) - MP::ANCHORS[role]) > 4;
    if (!MP::Safe(Scene(bot, f), At(bot)))
        return true;
    Unit* target = PositionTarget(ai, f);
    if (!target)
        return false;
    // Unassigned damage waits at the staging area until its controller
    // establishes threat; moving into the pack while gated caused idle DPS.
    if (role < 0 && !PlayerbotAI::IsHeal(bot, true) && target->GetEntry() != NPC_WILD_FEL_STALKER &&
        !MaulgarAllowsAttack(ai, target))
        return false;
    if (PlayerbotAI::IsHeal(bot, true))
    {
        if (MaulgarMageHealInRange(ai))
            return false;
        return MP::Length(At(bot) - At(target)) > 28 || !bot->IsWithinLOSInMap(target);
    }
    if (ai->IsRanged(bot))
        return Score(ai, f, At(bot)) > 9;
    return !bot->CanReachWithMeleeAttack(target) ||
        (role < 0 && target->GetVictim() != bot && target->isInFront(bot, 100, MP::PI));
}
bool GruulsLair::MaulgarPosition(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (!f.active || !MaulgarNeedsPosition(ai) || !ai->CanMove() || Controlled(bot))
        return false;
    bool danger = MaulgarDanger(ai);
    auto s = Scene(bot, f);
    // Destinations always satisfy the full spacing scene; only the way there relaxes.
    auto paths = CrossingToMage(ai, f) ? CrossingScene(bot, f) : s;
    auto value = ai->GetAiObjectContext()->GetValue<MaulgarMove>("maulgar movement");
    auto plan = value->Get();
    uint32 now = WorldTimer::getMSTime();
    if (bot->IsMoving() && plan.launched && WorldTimer::getMSTimeDiff(plan.launched, now) < 1800 &&
        !plan.path.empty() && MP::Safe(s, plan.path.back()) && MP::Segment(paths, At(bot), plan.path.back()))
        return false;
    if (!MaulgarUrgentPosition(ai) && bot->IsNonMeleeSpellCasted(false))
        return false;
    if ((plan.attempted && WorldTimer::getMSTimeDiff(plan.attempted, now) < 350) || (!danger && RouteBlocked(ai)))
        return false;
    plan.attempted = now;
    value->Set(plan);
    std::vector<std::pair<float, MP::Point>> candidates;
    int role = Role(f, bot);
    bool dragging = !danger && role >= 0 && role < 3 && f.council[role] && f.council[role]->GetVictim() == bot;
    auto offer = [&](MP::Point p) {
        if (dragging && MP::Length(p - At(bot)) > 6)
            return;
        float score = Score(ai, f, p);
        if (score < 1e6f && MP::Length(p - At(bot)) > 1)
            candidates.push_back({score, p});
    };
    if (role >= 0 && role < 3 && f.council[role] && f.council[role]->GetVictim() == bot)
        offer(dragging ? At(bot) + MP::Normal(MP::ANCHORS[role] - At(bot)) *
            std::min(4.f, MP::Length(MP::ANCHORS[role] - At(bot))) : MP::ANCHORS[role]);
    Unit* target = PositionTarget(ai, f);
    for (float distance : {4.f, 8.f, 12.f, 18.f, 24.f, 34.f, 36.f})
        for (int i = 0; i < 24; ++i)
        {
            float angle = i * MP::PI / 12;
            MP::Point offset{std::cos(angle) * distance, std::sin(angle) * distance};
            offer(At(bot) + offset);
            if (target)
                offer(At(target) + offset);
        }
    if (Role(f, bot) == MP::KIGGLER)
        for (Player* healer : Members(ai))
            if (HealingRange(healer) > 0)
                for (int i = 0; i < 24; ++i)
                {
                    float angle = i * MP::PI / 12;
                    offer(At(healer) + MP::Point{std::cos(angle), std::sin(angle)} *
                        std::max(4.f, HealingRange(healer) - 2));
                }
    std::sort(candidates.begin(), candidates.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
    // Candidates exclude the bot's own spot, so a bot pinned against a hazard
    // always had a "best" point somewhere worse. 1 Nov pull: melee and healers
    // swapped between two points 4 yards apart for 40 seconds, each launch
    // cancelling the cast underway. Only move to gain ground on staying put.
    float here = danger ? 1e6f : Score(ai, f, At(bot));
    auto gains = [&](float score) { return score < here - 1.f; };
    int stage = 0;
    auto route = [&](Movement::Vector3 const& start, MP::Point goal, bool waypoint = false) {
        Movement::PointsArray empty;
        auto const& end = waypoint ? paths : s;
        float z;
        if (!Floor(bot, goal, z) || !MP::Safe(end, goal))
            return empty;
        PathFinder finder(bot);
        finder.setPathLengthLimit(100);
        if (!finder.calculate(start, Movement::Vector3(goal.x, goal.y, z)) || !(finder.getPathType() & PATHFIND_NORMAL) ||
            (finder.getPathType() &
             (PATHFIND_INCOMPLETE | PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
            return empty;
        auto points = finder.getPath();
        if (points.size() < 2 || (points.front() - start).length() > 1 ||
            MP::Length(MP::Point{points.back().x, points.back().y} - goal) > 1 || !MP::Safe(end, {points.back().x, points.back().y}))
            return empty;
        bool valid = true;
        bool coveredStart = InHealerCoverage(ai, f, {start.x, start.y}, start.z);
        auto allowed = MP::Risks(paths, {start.x, start.y});
        for (size_t j = 1; valid && j < points.size(); ++j)
        {
            auto a = points[j - 1], b = points[j];
            int samples = std::max(1, int(std::ceil((b - a).length() * 2)));
            for (int k = 1; k <= samples; ++k)
            {
                auto p = a + (b - a) * (float(k) / samples);
                float ground;
                MP::Point next{p.x, p.y};
                if (!Floor(bot, next, ground) || std::abs(p.z - ground) > 1.5f ||
                    (!danger && coveredStart && !InHealerCoverage(ai, f, next, p.z)))
                {
                    valid = false;
                    break;
                }
                // Keep one risk allowance for the whole leg. Resetting it at
                // each half-yard sample could accumulate tolerance into a cut
                // through the boss circle instead of a monotonic escape.
                auto risks = MP::Risks(paths, next);
                for (size_t h = 0; h < risks.size(); ++h)
                {
                    float risk = risks[h];
                    if (risk > allowed[h] + .03f)
                    {
                        valid = false;
                        break;
                    }
                    allowed[h] = std::min(allowed[h], risk);
                }
            }
        }
        return valid ? points : empty;
    };
    auto launch = [&](Movement::PointsArray const& points, MP::Point goal) {
        if (dragging)
        {
            float distance = 0;
            for (size_t i = 1; i < points.size(); ++i)
                distance += (points[i] - points[i - 1]).length();
            if (distance > 8)
                return false;
        }
        ai->InterruptSpell();
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        Movement::MoveSplineInit init(*bot);
        init.MovebyPath(points);
        init.SetWalk(false);
        if (!init.Launch())
            return false;
        plan.launched = now;
        plan.failures = plan.blocked = 0;
        plan.path.clear();
        for (auto const& p : points)
            plan.path.push_back({p.x, p.y});
        value->Set(plan);
        GroupBotTrace::LogCcGate(ai, "maulgar_move",
                                 "reason=" + std::string(danger ? "hazard_escape" : dragging ? "tank_drag_step" : "role_position") +
                                     ";result=validated_move;stage=" + std::to_string(stage) +
                                     ";x=" + std::to_string(goal.x) + ";y=" + std::to_string(goal.y));
        return true;
    };
    Movement::Vector3 start(bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ());
    // Prefer a complete direct route, retaining the existing bounded search.
    for (size_t i = 0; i < std::min(size_t(96), candidates.size()) && gains(candidates[i].first); ++i)
    {
        auto goal = candidates[i].second;
        auto points = route(start, goal);
        if (!points.empty() && launch(points, goal))
            return true;
    }
    // MMaps find terrain routes, not routes around moving boss hazards. Build
    // a bounded two-leg detour; both native legs receive the same floor, path
    // and monotonic hazard validation before any movement is launched.
    std::vector<std::pair<float, MP::Point>> detours;
    auto detourHazards = paths.hazards;
    for (auto const& frontal : paths.frontals)
        detourHazards.push_back({frontal.center, frontal.radius});
    for (auto const& hazard : detourHazards)
        for (int i = 0; i < 24; ++i)
        {
            float angle = i * MP::PI / 12;
            MP::Point p = hazard.center + MP::Point{std::cos(angle), std::sin(angle)} * (hazard.radius + 4);
            if (MP::Safe(paths, p) && MP::Segment(paths, At(bot), p))
                detours.push_back({MP::Length(p - At(bot)) + (target ? MP::Length(p - At(target)) : 0), p});
        }
    std::sort(detours.begin(), detours.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
    for (size_t j = 0; j < std::min(size_t(12), detours.size()); ++j)
    {
        auto first = route(start, detours[j].second, true);
        if (first.empty())
            continue;
        for (size_t i = 0; i < std::min(size_t(12), candidates.size()) && gains(candidates[i].first); ++i)
        {
            auto goal = candidates[i].second;
            auto second = route(first.back(), goal);
            if (second.empty())
                continue;
            auto joined = first;
            joined.insert(joined.end(), second.begin() + 1, second.end());
            float length = 0;
            for (size_t k = 1; k < joined.size(); ++k)
                length += (joined[k] - joined[k - 1]).length();
            if (length <= 100 && launch(joined, goal))
                return true;
        }
    }
    // Arcane Explosion throws about 35 yards; 1 Nov retry: all melee landed
    // beside the mesh, no strict route could start, and they stood there for
    // the rest of the fight. Escalate while stuck, as GruulPosition does: the
    // native route after one failed search, native MovePoint after two. Both
    // still refuse a line through a hazard, so a real hazard wall means holding.
    if (plan.failures >= 1)
    {
        stage = 1;
        for (size_t i = 0; i < std::min(size_t(24), candidates.size()) && gains(candidates[i].first); ++i)
        {
            auto goal = candidates[i].second;
            float z;
            if (!Floor(bot, goal, z) || !MP::Safe(s, goal))
                continue;
            PathFinder finder(bot);
            finder.setPathLengthLimit(100);
            if (!finder.calculate(start, Movement::Vector3(goal.x, goal.y, z)) ||
                (finder.getPathType() & (PATHFIND_NOPATH | PATHFIND_SHORT | PATHFIND_NOT_USING_PATH | PATHFIND_SHORTCUT)))
                continue;
            auto points = finder.getPath();
            if (points.size() < 2 || MP::Length(MP::Point{points.back().x, points.back().y} - goal) > 2.5f)
                continue;
            bool clear = true;
            MP::Point previous = At(bot);
            for (auto const& p : points)
            {
                clear = clear && MP::Segment(paths, previous, {p.x, p.y});
                previous = {p.x, p.y};
            }
            if (clear && launch(points, goal))
                return true;
        }
    }
    if (plan.failures >= 2 && !dragging)
        for (auto const& candidate : candidates)
        {
            auto goal = candidate.second;
            float z;
            if (!gains(candidate.first))
                break;
            if (!MP::Segment(paths, At(bot), goal) || !Floor(bot, goal, z) || std::abs(z - bot->GetPositionZ()) > 8 ||
                !bot->IsWithinLOS(goal.x, goal.y, z + 1.5f))
                continue;
            ai->InterruptSpell();
            bot->GetMotionMaster()->Clear();
            bot->StopMoving();
            bot->GetMotionMaster()->MovePoint(bot->GetMapId(), goal.x, goal.y, z, FORCED_MOVEMENT_RUN, true);
            plan.launched = now;
            plan.failures = plan.blocked = 0;
            plan.path = {At(bot), goal};
            value->Set(plan);
            GroupBotTrace::LogCcGate(ai, "maulgar_move", "reason=recovery;result=native_fallback;stage=2;x=" +
                                     std::to_string(goal.x) + ";y=" + std::to_string(goal.y));
            return true;
        }
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    MaulgarRecallPet(ai);
    ++plan.failures;
    plan.blocked = now;
    value->Set(plan);
    // LogCcGate drops repeats, which hid 60 seconds of failures on 1 Nov.
    if (plan.failures == 1 || plan.failures % 4 == 0)
        GroupBotTrace::LogCcGate(ai, "maulgar_move", "reason=no_valid_role_route;result=waiting;failures=" +
                                 std::to_string(plan.failures));
    return false;
}
bool GruulsLair::MaulgarAllowsMovement(PlayerbotAI* ai, std::string const& name)
{
    return !GetMaulgarEncounter(ai).active || name == "maulgar position" || name == "maulgar coordinate" ||
           name == "set facing";
}
bool GruulsLair::MaulgarAllowsAttack(PlayerbotAI* ai, Unit* target)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active)
        return true;
    Player* bot = ai->GetBot();
    if (!MaulgarRoleReleased(ai))
        return false;
    int role = Role(f, bot);
    // A controlled council member is never intentional CC in this fight. 7 Nov
    // pull: two Hammer of Justice stuns on Blindeye (19:05:02, 19:05:32) made
    // every DPS drop its focus target and stand idle for the whole stun.
    if (!target || target != Focus(ai, f) || (Controlled(target) && !IsCouncilMember(target->GetEntry())) ||
        (MaulgarDanger(ai) && !(role >= 0 && role < 3)))
        return false;
    Player* owner = nullptr;
    for (int i = 0; i < MP::COUNT; ++i)
        if (f.council[i] == target)
            owner = f.owners[i];
    Unit* victim = target->GetVictim();
    // Kiggler's victim reads empty on about one frame in six, which would
    // stop melee attacks mid-swing. The threat budget below still applies.
    if (!victim && target == f.council[MP::KIGGLER])
        victim = owner;
    if (target == f.council[MP::KROSH] && role == MP::KROSH)
    {
        // No unprotected secondary mage may pull aggro from a protected one.
        if (!bot->HasAura(33054))
            return false;
        if (ShieldWait(ai, f))
            return false;
    }
    bool demonTank =
        target == f.council[MP::OLM] && victim && victim->GetEntry() == NPC_WILD_FEL_STALKER && victim->HasCharmer();
    bool protectedMage = target == f.council[MP::KROSH] && victim && Role(f, victim) == MP::KROSH &&
        victim->HasAura(33054);
    if (target == f.council[MP::KROSH] && victim && Role(f, victim) == MP::KROSH)
        owner = static_cast<Player*>(victim);
    // All eligible mages have died/left. Ordinary ranged must burn Krosh down
    // even when it targets them or a healer; there is no mage threat to protect.
    // Focus, release, control and position safety were checked above.
    if (target == f.council[MP::KROSH] && !f.owners[MP::KROSH] && role < 0 && ai->IsRanged(bot))
        return true;
    // Shield damage must not wait for the victim/threat condition that the
    // protected, casting boss prevents its tank from re-establishing.
    if (target == f.council[MP::BLINDEYE] && target->HasAura(33147) &&
        role < 0 && owner && f.state.pullEngaged)
        return true;
    if (role >= 0 && !(role == MP::OLM && demonTank) &&
        !(role == MP::KROSH && protectedMage && victim != bot))
        return true;
    // 15 Oct pull: Ikpi held Maulgar but the roster owner was Bemvaen, so every
    // DPS (ranged too) stopped for 3.5 minutes. Any living group tank holding
    // a non-Krosh council member is a valid threat controller.
    if (target != f.council[MP::KROSH] && victim && victim != owner && victim->IsPlayer() &&
        victim->IsAlive() && PlayerbotAI::IsTank(static_cast<Player*>(victim), true) &&
        PlayerbotAI::IsGroupMember(bot, victim))
        owner = static_cast<Player*>(victim);
    // Maulgar alone and no tank holds him: ranged keeps killing him rather
    // than idling while he walks through the raid.
    bool kingAlone = target == f.council[MP::KING] && !f.council[MP::BLINDEYE] && !f.council[MP::OLM] &&
        !f.council[MP::KROSH] && !f.council[MP::KIGGLER];
    if (kingAlone && role < 0 && ai->IsRanged(bot) && victim != owner)
        return true;
    // 7 Nov pull: after a stun, Blindeye stayed on Poison (a rogue, not a tank)
    // from 19:05:38 to 19:06:15 and every DPS idled. Whoever in the group holds
    // a non-Krosh council member is the threat reference: damage continues
    // capped below that holder's threat, so it never pulls the boss further.
    bool strayHolder = !demonTank && target != f.council[MP::KROSH] && victim && victim != owner &&
        victim->IsPlayer() && victim->IsAlive() && PlayerbotAI::IsGroupMember(bot, victim) && victim != bot;
    if (strayHolder)
    {
        // Unlike an owner, a stray holder without measured threat (fixate, a
        // healer's first heal) gives no safe budget: wait for the tank instead.
        float held = target->getThreatManager().getThreat(victim);
        float cap = held * .85f;
        return held > 0 && target->getThreatManager().getThreat(bot) < cap &&
            (!bot->GetPet() || target->getThreatManager().getThreat(bot->GetPet()) < cap);
    }
    if ((!owner || victim != owner) && !demonTank)
        return false;
    Unit* controller = demonTank ? victim : owner;
    float threat = target->getThreatManager().getThreat(controller);
    float cap = threat * (role == MP::OLM ? .75f : .85f);
    return threat <= 0 || (target->getThreatManager().getThreat(bot) < cap &&
                          (!bot->GetPet() || target->getThreatManager().getThreat(bot->GetPet()) < cap));
}
bool GruulsLair::MaulgarAllowsTankArea(PlayerbotAI* ai, std::string const& name)
{
    if (name != "consecration" && name != "swipe" && name != "thunder clap")
        return false;
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    int role = Role(f, bot);
    if (!f.active || !MaulgarRoleReleased(ai) || role < 0 || role >= 3 || !f.council[role] ||
        MaulgarDanger(ai) || !bot->CanReachWithMeleeAttack(f.council[role]) ||
        bot->GetDistance(f.council[role]) > 8)
        return false;
    // Reserve a generous footprint around these short-radius tank spells.
    // Never splash another council assignment or a demon being controlled.
    for (int i = 0; i < MP::COUNT; ++i)
        if (i != role && f.council[i] && bot->GetDistance(f.council[i]) <= 12)
            return false;
    for (Unit* d : f.demons)
        if (!d->HasCharmer() && bot->GetDistance(d) <= 12)
            return false;
    Unit* victim = f.council[role]->GetVictim();
    return !(role == MP::OLM && victim && victim->GetEntry() == NPC_WILD_FEL_STALKER && victim->HasCharmer());
}
bool GruulsLair::MaulgarAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    // This guard must precede the inactive-encounter/positive-buff exits so
    // preparation and class-wide Greater Salvation cannot undo tank buffs.
    if (spell && (spell->Id == 1038 || spell->Id == 25895) && target && target->IsPlayer() &&
        static_cast<Player*>(target)->getClass() == CLASS_MAGE)
    {
        if (MaulgarMageBuffOverride(static_cast<Player*>(target)))
            return false;
        if (spell->Id == 25895 && PlayerbotAI::IsGroupMember(ai->GetBot(), target))
            for (Player* p : Members(ai))
                if (MaulgarMageBuffOverride(p))
                    return false;
    }
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !spell)
        return true;
    Player* bot = ai->GetBot();
    if (bot->getClass() == CLASS_MAGE && Role(f, bot) == MP::KROSH)
        for (int i = 0; i < 3; ++i)
            if (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_INVISIBILITY)
                return false;
    // 15 Oct pull: Biana's rotation Fire Ward was used up by shielded hits and
    // was on cooldown for the unshielded gap Fireball that killed her.
    if (bot->getClass() == CLASS_MAGE && Role(f, bot) == MP::KROSH && f.council[MP::KROSH] &&
        IsFireWard(spell->Id) && ShieldRemaining(bot) > 6000)
        return false;
    if (!MaulgarRoleReleased(ai))
        return false;
    if (MaulgarDanger(ai) && (GetSpellCastTime(spell, bot) > 0 || IsChanneledSpell(spell)))
        return false;
    if (bot->HasCharm())
        for (int i = 0; i < 3; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_SUMMON_PET)
                return false;
    int role = Role(f, bot);
    // Righteous Defense targets a friendly victim, then taunts up to three
    // attackers. Keep its friendly target from bypassing council ownership.
    if (spell->Id == 31789)
    {
        if (role < 0 || role >= 3 || !target || !f.council[role] ||
            f.council[role]->GetVictim() != target || target == bot ||
            (target->GetEntry() == NPC_WILD_FEL_STALKER && target->HasCharmer()))
            return false;
        for (int i = 0; i < MP::COUNT; ++i)
            if (i != role && f.council[i] && f.council[i]->GetVictim() == target)
                return false;
        for (Unit* d : f.demons)
            if (!d->HasCharmer() && d->GetVictim() == target)
                return false;
        return true;
    }
    if (IsPositiveSpell(spell, bot, target) && (!target || !IsCouncilMember(target->GetEntry())))
        return true;
    for (int i = 0; i < 3; ++i)
        if (spell->Effect[i] == SPELL_EFFECT_ATTACK_ME || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_TAUNT)
            return role >= 0 && role < 3 && target == f.council[role] &&
                !(role == MP::OLM && target->GetVictim() &&
                         target->GetVictim()->GetEntry() == NPC_WILD_FEL_STALKER && target->GetVictim()->HasCharmer());
    if (target == f.council[MP::BLINDEYE] && Interrupt(spell))
        return !MaulgarDanger(ai) && Interrupter(ai, f) == bot;
    bool dispel = false, steal = false, charm = false;
    for (int i = 0; i < 3; ++i)
    {
        dispel = dispel || spell->Effect[i] == SPELL_EFFECT_DISPEL;
        steal = steal || spell->Effect[i] == SPELL_EFFECT_STEAL_BENEFICIAL_BUFF;
        charm = charm || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_CHARM;
    }
    if (target == f.council[MP::KROSH] && (dispel || steal))
        return steal && bot == KroshStealer(ai, f);
    // Shield reservation also blocks instant damage/GCD reuse and keeps mana
    // for the next native Spellsteal. Coordinate cancels the current damage cast.
    if (target == f.council[MP::KROSH] && role == MP::KROSH)
    {
        if (ShieldWait(ai, f))
            return false;
        auto shield = sSpellTemplate.LookupEntry<SpellEntry>(30449);
        if (shield && Spell::CalculatePowerCost(spell, bot) + Spell::CalculatePowerCost(shield, bot) >
            bot->GetPower(POWER_MANA))
            return false;
    }
    if (role == MP::KIGGLER && !InHealerCoverage(ai, f, At(bot), bot->GetPositionZ()))
        return false;
    if (dispel || steal)
        return false;
    if (target && target->GetEntry() == NPC_WILD_FEL_STALKER)
    {
        bool enslave;
        Unit* selected = DemonTarget(ai, f, enslave, false);
        return target == selected && !target->HasCharmer() && (enslave ? charm : spell->Mechanic == MECHANIC_BANISH);
    }
    if (Interrupt(spell))
        return false;
    if (IsAreaOfEffectSpell(spell))
    {
        uint32 first = sSpellMgr.GetFirstSpellInChain(spell->Id);
        char const* name = first == 26573 ? "consecration" : first == 779 ? "swipe" :
            first == 6343 ? "thunder clap" : "";
        return (target == bot || (role >= 0 && role < 3 && target == f.council[role])) &&
            MaulgarAllowsTankArea(ai, name);
    }
    return MaulgarAllowsAttack(ai, target) && !IsAreaOfEffectSpell(spell);
}
bool GruulsLair::MaulgarClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || target != f.council[MP::BLINDEYE] || !Interrupt(spell))
        return true;
    if (!MaulgarAllowsSpell(ai, spell, target))
        return false;
    Spell* cast = HealCast(target);
    if (!cast)
        return false;
    auto state = f.state;
    state.interruptOwner = ai->GetBot()->GetObjectGuid();
    state.interruptCreated = cast->GetCreationTime();
    state.interruptUntil = WorldTimer::getMSTime() + 750;
    Share(ai, state);
    GroupBotTrace::LogReason(ai, "maulgar_interrupt", "claim_heal_cast", target, "spell=" + std::to_string(spell->Id));
    return true;
}
void GruulsLair::MaulgarCompleteInterrupt(PlayerbotAI* ai, bool accepted)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || f.state.interruptOwner != ai->GetBot()->GetObjectGuid())
        return;
    auto state = f.state;
    if (accepted)
        state.lastInterrupter = state.interruptOwner;
    else
        state.interruptUntil = 0;
    state.interruptOwner = ObjectGuid();
    Share(ai, state);
}
MaulgarSpell GruulsLair::MaulgarSupport(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (!f.active)
        return {};
    auto ready = [&](std::string const& name, Unit* target, bool urgent = false) -> MaulgarSpell {
        if (name == "righteous defense" &&
            !MaulgarAllowsSpell(ai, sSpellTemplate.LookupEntry<SpellEntry>(31789), target))
            return {};
        if (!target || !MaulgarRoleReleased(ai))
            return {};
        SpellCastResult result = SPELL_CAST_OK;
        bool available = ai->CanCastSpell(name, target, 0, nullptr, false, false, false, &result);
        // Readiness during an ordinary damage cast must still elect an urgent
        // instant action so the reaction engine can interrupt that cast first.
        if (!available && urgent && (result == SPELL_FAILED_SPELL_IN_PROGRESS ||
            (name == "spellsteal" && result == SPELL_FAILED_NOT_READY)))
        {
            uint32 id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
            SpellEntry const* spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
            float range = 0;
            available = spell && bot->HasSpell(id) && bot->IsSpellReady(id) &&
                        GetSpellCastTime(spell, bot) == 0 && bot->IsWithinLOSInMap(target) &&
                        (target == bot || (ai->GetSpellRange(name, &range) && bot->GetDistance(target) < range));
        }
        return available ? MaulgarSpell{name, target, urgent} : MaulgarSpell{};
    };
    if (bot->HasAuraType(SPELL_AURA_MOD_FEAR))
    {
        auto s = ready("will of the forsaken", bot, true);
        if (!s.name.empty())
            return s;
    }
    if (bot->HasAura(SPELL_ICE_BLOCK) && bot == KroshStealer(ai, f))
    {
        // Keep the reservation while a Fireball may be in flight, then cancel
        // Ice Block (player-cancellable) to take the fresh shield ourselves.
        if (!IceBlockReleaseSafe(f, bot))
            return {};
        bot->RemoveAurasDueToSpell(SPELL_ICE_BLOCK);
        GroupBotTrace::LogCcGate(ai, "maulgar_shield", "spell=ice block;result=cancelled_for_spellsteal");
    }
    if (Controlled(bot))
        return {};
    if (bot == KroshStealer(ai, f))
    {
        auto s = ready("spellsteal", f.council[MP::KROSH], true);
        if (!s.name.empty())
            return s;
    }
    if (Interrupter(ai, f) == bot)
    {
        auto name = InterruptSpell(ai, f);
        if (!name.empty())
            return {name, f.council[MP::BLINDEYE], true};
    }
    if (bot == f.owners[MP::KIGGLER] && bot->getClass() == CLASS_DRUID && !bot->HasAura(24858))
    {
        auto s = ready("moonkin form", bot, true);
        if (!s.name.empty())
            return s;
    }
    if (Role(f, bot) == MP::KROSH && f.council[MP::KROSH] && ShieldRemaining(bot) <= 3000)
    {
        Spell* fireball = f.council[MP::KROSH]->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (fireball && fireball->m_spellInfo->Id == 33051 &&
            fireball->m_targets.getUnitTarget() == bot &&
            (!bot->HasAura(33054) || ShieldRemaining(bot) <= int32(fireball->GetCastedTime() + 1000)))
        {
            auto s = ready("ice block", bot, true);
            if (!s.name.empty())
                return s;
        }
    }
    // Fire Ward is saved for the shield gap (Krosh re-shields 30s after the
    // last cast, behind a 3s Fireball); 6s leaves room for a global cooldown.
    if (Role(f, bot) == MP::KROSH && f.council[MP::KROSH] && ShieldRemaining(bot) <= 6000 && !ai->HasAura("fire ward", bot))
    {
        auto s = ready("fire ward", bot, true);
        if (!s.name.empty())
            return s;
    }
    // Absorb on the Krosh victim before an unshielded Fireball can land.
    if (bot->getClass() == CLASS_PRIEST && f.council[MP::KROSH])
        if (Unit* victim = f.council[MP::KROSH]->GetVictim())
            if (victim->IsPlayer() && victim->IsAlive() && Role(f, victim) == MP::KROSH &&
                ShieldRemaining(static_cast<Player*>(victim)) <= 4000 && !victim->HasAura(6788) &&
                !ai->HasAura("power word: shield", static_cast<Player*>(victim)))
            {
                Spell* fireball = f.council[MP::KROSH]->GetCurrentSpell(CURRENT_GENERIC_SPELL);
                bool incoming = fireball && fireball->m_spellInfo->Id == 33051 &&
                    fireball->m_targets.getUnitTarget() == victim;
                auto s = ready("power word: shield", victim, incoming);
                if (!s.name.empty())
                    return s;
            }
    int role = Role(f, bot);
    if (role >= 0 && role < 3 && bot->getClass() == CLASS_PALADIN)
    {
        for (char const* name : {"righteous fury", "seal of righteousness", "holy shield"})
            if (!ai->HasAura(name, bot))
            {
                auto s = ready(name, bot);
                if (!s.name.empty())
                    return s;
            }
    }
    if (role >= 0 && role < 3 && f.council[role] && f.council[role]->GetVictim() != bot &&
        !(role == MP::OLM && f.council[role]->GetVictim() &&
          f.council[role]->GetVictim()->GetEntry() == NPC_WILD_FEL_STALKER &&
          f.council[role]->GetVictim()->HasCharmer()))
    {
        Unit* victim = f.council[role]->GetVictim();
        if (victim && PlayerbotAI::IsGroupMember(bot, victim))
        {
            auto s = ready("righteous defense", victim, true);
            if (!s.name.empty())
                return s;
            // 7 Nov pull: Bemvaen never cast Righteous Defense in 37 s while
            // Poison held Blindeye. Record why (state changes only).
            if (bot->getClass() == CLASS_PALADIN && bot->HasSpell(31789))
            {
                SpellCastResult result = SPELL_CAST_OK;
                bool allowed = MaulgarAllowsSpell(ai, sSpellTemplate.LookupEntry<SpellEntry>(31789), victim);
                ai->CanCastSpell("righteous defense", victim, 0, nullptr, false, false, false, &result);
                GroupBotTrace::LogCcGate(ai, "maulgar_taunt",
                    "spell=righteous defense;victim=" + std::string(victim->GetName()) +
                    ";encounter_allowed=" + std::to_string(int(allowed)) + ";cast_result=" + std::to_string(int(result)) +
                    ";ready=" + std::to_string(int(bot->IsSpellReady(31789))));
            }
        }
        for (std::string const& name : {"taunt", "growl", "faerie fire (feral)", "shoot"})
        {
            auto s = ready(name, f.council[role], true);
            if (!s.name.empty())
                return s;
        }
    }
    if (f.council[MP::KING] && bot->getClass() == CLASS_PRIEST && f.owners[MP::KING] &&
        !ai->HasAura("fear ward", f.owners[MP::KING]))
    {
        auto s = ready("fear ward", f.owners[MP::KING]);
        if (!s.name.empty())
            return s;
    }
    if (f.phaseTwo && bot->getClass() == CLASS_SHAMAN &&
        !ai->GetAiObjectContext()->GetValue<bool>("has totem", "tremor totem")->Get())
    {
        auto s = ready("tremor totem", bot);
        if (!s.name.empty())
            return s;
    }
    if (bot == f.owners[MP::KING] && f.phaseTwo && !ai->HasAura("berserker rage", bot))
    {
        auto s = ready("berserker rage", bot);
        if (!s.name.empty())
            return s;
    }
    if (PlayerbotAI::IsTank(bot, true) && bot->GetHealthPercent() < 35)
        for (std::string const& name : {"shield wall", "last stand", "barkskin", "lay on hands"})
        {
            auto s = ready(name, bot, true);
            if (!s.name.empty() && !ai->HasAura(name, bot))
                return s;
        }
    if (PlayerbotAI::IsTank(bot, true) && bot->GetHealthPercent() < 70)
        for (std::string const& name : {"shield block", "holy shield", "barkskin"})
        {
            auto s = ready(name, bot);
            if (!s.name.empty() && !ai->HasAura(name, bot))
                return s;
        }
    if (bot->getClass() == CLASS_DRUID && role < 0 && !MaulgarDanger(ai))
        for (Player* p : Members(ai, false))
            if (!p->IsAlive() &&
                (PlayerbotAI::IsTank(p, true) || PlayerbotAI::IsHeal(p, true) || p->HasSpell(30449) || p->HasSpell(24858)))
            {
                auto s = ready("rebirth", p);
                if (!s.name.empty())
                    return s;
            }
    bool burst = f.phaseTwo || (f.council[MP::BLINDEYE] && f.council[MP::BLINDEYE]->HasAura(33147));
    if (burst && !MaulgarDanger(ai) && !bot->HasAura(2825) && !bot->HasAura(32182))
        for (std::string const& name : {"heroism", "bloodlust", "arcane power", "icy veins", "combustion",
                                        "adrenaline rush", "rapid fire", "avenging wrath"})
        {
            auto s = ready(name, bot);
            if (!s.name.empty() && !ai->HasAura(name, bot))
                return s;
        }
    return {};
}
bool GruulsLair::MaulgarWaitingInterrupt(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    return f.active && MaulgarRoleReleased(ai) && Interrupter(ai, f) == ai->GetBot();
}
bool GruulsLair::MaulgarSupportPossible(PlayerbotAI* ai, std::string const& name, Unit* target)
{
    auto spell = MaulgarSupport(ai);
    return target && spell.name == name && spell.target == target && spell.urgent &&
        InstantReady(ai, name.c_str(), target, name == "spellsteal");
}
Unit* GruulsLair::MaulgarMageHealTarget(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !PlayerbotAI::IsHeal(ai->GetBot(), true))
        return nullptr;
    if (Unit* owned = OwnedMageHeal(ai, f))
        return owned;
    return EmergencyMageHeal(ai, f);
}
bool GruulsLair::MaulgarMageHealInRange(PlayerbotAI* ai)
{
    Unit* mage = MaulgarMageHealTarget(ai);
    Player* healer = ai->GetBot();
    return mage && healer->GetDistance(mage) < HealingRange(healer) + 4.f && healer->IsWithinLOSInMap(mage);
}
bool GruulsLair::MaulgarMageHealPossible(PlayerbotAI* ai, std::string const& name, Unit* target)
{
    if (target != MaulgarMageHealTarget(ai) || !MaulgarMageHealInRange(ai) || MaulgarDanger(ai))
        return false;
    SpellCastResult result = SPELL_CAST_OK;
    if (ai->CanCastSpell(name, target, 0, nullptr, false, false, false, &result))
        return true;
    if (result != SPELL_FAILED_SPELL_IN_PROGRESS)
        return false;
    Player* healer = ai->GetBot();
    uint32 id = ai->GetAiObjectContext()->GetValue<uint32>("spell id", name)->Get();
    auto spell = sSpellTemplate.LookupEntry<SpellEntry>(id);
    float range = 0;
    return spell && healer->HasSpell(id) && healer->IsSpellReady(id) && PlayerbotAI::IsHealSpell(spell) &&
        healer->GetPower(POWER_MANA) >= Spell::CalculatePowerCost(spell, healer) &&
        ai->GetSpellRange(name, &range) && healer->GetDistance(target) < range;
}
int GruulsLair::MaulgarHealPriority(PlayerbotAI* ai, Unit const* target)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !target)
        return 0;
    Unit* primary = PrimaryHeal(ai, f);
    if (target == OwnedMageHeal(ai, f))
        return 150; // Every missing hit point, ahead of unrelated cross-heals.
    if (target == EmergencyMageHeal(ai, f))
        return 140; // Any healer in range: a mage below 70% (90% unshielded victim).
    if (DedicatedHealer(ai, f) && primary && primary->IsAlive())
    {
        if (target == ai->GetBot() && target->GetHealthPercent() < 20 && primary->GetHealthPercent() > 25)
            return 120;
        if (target->GetHealthPercent() < 15 && primary->GetHealthPercent() >= 85)
            return 115;
        if (target == primary && target->GetHealthPercent() < 95)
            return 110;
    }
    return MP::HealPriority(target->GetHealthPercent(), target == PrimaryHeal(ai, f), Role(f, target),
                            target->HasAura(33054), target->HasAura(33129), f.phaseTwo);
}
Unit* GruulsLair::GetMaulgarHealTarget(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !PlayerbotAI::IsHeal(ai->GetBot(), true))
        return nullptr;
    if (MaulgarMageHealInRange(ai))
        return MaulgarMageHealTarget(ai);
    Unit* best = nullptr;
    int score = 0;
    for (Player* p : Members(ai))
        if (p->GetDistance(ai->GetBot()) < 39 && p->IsWithinLOSInMap(ai->GetBot()))
        {
            int n = MaulgarHealPriority(ai, p);
            if (n > score || (n == score && n && best && p->GetHealthPercent() < best->GetHealthPercent()))
            {
                best = p;
                score = n;
            }
        }
    for (Unit* d : f.demons)
        if (d->HasCharmer() && d->GetHealthPercent() < 70 && d->GetDistance(ai->GetBot()) < 39 &&
            d->IsWithinLOSInMap(ai->GetBot()) && score < 60)
        {
            best = d;
            score = 60;
        }
    return best;
}
bool GruulsLair::MaulgarHealAssigned(PlayerbotAI* ai, Unit* target)
{
    // Multi-healer coordination must not thin out what this encounter assigned:
    // the dedicated healer's council owner, owned/backup Krosh mage top-ups and
    // the any-healer mage emergency (Greater Fireball ~3k per hit).
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !target || !PlayerbotAI::IsHeal(ai->GetBot(), true))
        return false;
    if (target == OwnedMageHeal(ai, f) || target == EmergencyMageHeal(ai, f))
        return true;
    return DedicatedHealer(ai, f) && target == PrimaryHeal(ai, f);
}
Unit* GruulsLair::MaulgarTankTarget(PlayerbotAI* ai)
{
    // A physical council owner (Maulgar, Blindeye, Olm) keeps its own boss.
    // 7 Nov pull: the generic rescue pass sent Bemvaen (Blindeye) to "rescue"
    // the Krosh mage tank Marcer; the Maulgar attack gate then refused Krosh and
    // Bemvaen stood with no target while Blindeye went to Poison.
    auto f = GetMaulgarEncounter(ai);
    if (!f.active)
        return nullptr;
    int role = Role(f, ai->GetBot());
    if (role < 0 || role >= 3 || !f.council[role])
        return nullptr;
    Unit* boss = f.council[role];
    // Olm held by an enslaved Fel Stalker is the warlock's job, not the tank's.
    if (role == MP::OLM && boss->GetVictim() && boss->GetVictim()->GetEntry() == NPC_WILD_FEL_STALKER &&
        boss->GetVictim()->HasCharmer())
        return nullptr;
    return boss;
}
bool GruulsLair::MaulgarControlDemon(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (bot->getClass() != CLASS_WARLOCK || (f.active && !MaulgarRoleReleased(ai)))
        return false;
    Unit* d = bot->GetCharm();
    if (d && d->GetEntry() == NPC_WILD_FEL_STALKER && d->HasCharmer(bot->GetObjectGuid()) && d->IsAlive())
    {
        Unit* olm = f.council[MP::OLM];
        if (!f.active || !olm)
        {
            if (d->GetVictim())
            {
                PetCommand(bot, d, COMMAND_FOLLOW, nullptr);
                return true;
            }
            return false;
        }
        if (d->HasAura(33129) && DemonCast(ai, d, 33091, d))
            return true;
        Unit* victim = olm->GetVictim();
        bool held = victim && victim->GetEntry() == NPC_WILD_FEL_STALKER && victim->HasCharmer();
        if (victim != d && !held && DemonCast(ai, d, 33096, olm))
            return true;
        if (d->GetVictim() != olm)
        {
            PetCommand(bot, d, COMMAND_ATTACK, olm);
            return true;
        }
    }
    if (!f.active || MaulgarDanger(ai))
        return false;
    bool enslave;
    Unit* target = DemonTarget(ai, f, enslave);
    if (!target)
        return false;
    // Native CanCastSpell treats MOVING as approachable readiness. Stop the
    // owned approach before starting control, rather than repeatedly failing
    // the native hard-cast movement check and then renewing the approach.
    if (bot->IsMoving())
    {
        bot->GetMotionMaster()->Clear();
        bot->StopMoving();
        ai->GetAiObjectContext()->GetValue<MaulgarMove>("maulgar movement")->Reset();
    }
    bool accepted = ai->CastSpell(enslave ? "enslave demon" : "banish", target);
    GroupBotTrace::LogCcGate(ai, "maulgar_demon", "reason=" +
        std::string(enslave ? "enslave_olm_tank" : "banish_extra_demon") +
        ";result=" + (accepted ? "cast_started" : "cast_rejected") +
        ";target_guid=" + std::to_string(target->GetObjectGuid().GetRawValue()));
    return accepted;
}
bool GruulsLair::MaulgarControlCasting(PlayerbotAI* ai)
{
    Spell* cast = ControlCast(ai->GetBot());
    return cast && MaulgarAllowsSpell(ai, cast->m_spellInfo, cast->m_targets.getUnitTarget());
}
bool GruulsLair::MaulgarWaitingDemon(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    bool enslave;
    return f.active && MaulgarRoleReleased(ai) && !MaulgarDanger(ai) &&
        !MaulgarControlCasting(ai) && DemonTarget(ai, f, enslave, false);
}
bool GruulsLair::MaulgarDemonUrgent(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    if (!f.active || !MaulgarRoleReleased(ai) || MaulgarDanger(ai) || MaulgarControlCasting(ai))
        return false;
    bool enslave;
    Unit* target = DemonTarget(ai, f, enslave, false);
    if (!target)
        return false;
    auto name = enslave ? "enslave demon" : "banish";
    SpellCastResult result = SPELL_CAST_OK;
    if (ai->CanCastSpell(name, target, 0, nullptr, false, false, false, &result))
        return true;
    float range = 0;
    return result == SPELL_FAILED_SPELL_IN_PROGRESS && ControlKnown(ai->GetBot(), target, name) &&
        ai->GetSpellRange(name, &range) && ai->GetBot()->GetDistance(target) < range &&
        ai->GetBot()->IsWithinLOSInMap(target);
}
bool GruulsLair::MaulgarDemonNeeded(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Player* bot = ai->GetBot();
    if (!f.active || bot->getClass() != CLASS_WARLOCK)
        return false;
    Unit* d = bot->GetCharm();
    if (d && d->GetEntry() == NPC_WILD_FEL_STALKER && d->HasCharmer(bot->GetObjectGuid()))
    {
        Unit* olm = f.council[MP::OLM];
        if (!olm)
            return d->GetVictim() != nullptr;
        Unit* victim = olm->GetVictim();
        bool held = victim && victim->GetEntry() == NPC_WILD_FEL_STALKER && victim->HasCharmer();
        if ((d->HasAura(33129) && DemonReady(d, 33091)) || (victim != d && !held && DemonReady(d, 33096)) ||
            d->GetVictim() != olm)
            return true;
    }
    return MaulgarDemonUrgent(ai);
}
bool GruulsLair::MaulgarPetUnsafe(PlayerbotAI* ai)
{
    auto f = GetMaulgarEncounter(ai);
    Pet* pet = ai->GetBot()->GetPet();
    if (!f.active || !pet)
        return false;
    Unit* target = Focus(ai, f);
    if (!target || target == f.council[MP::KROSH] || target == f.council[MP::KIGGLER])
        return true;
    auto s = Scene(ai->GetBot(), f);
    return !MP::Safe(s, At(pet)) || !MP::Safe(s, At(target)) || !MP::Segment(s, At(pet), At(target)) ||
           (pet->GetVictim() && pet->GetVictim() != target);
}
void GruulsLair::MaulgarRecallPet(PlayerbotAI* ai)
{
    Player* bot = ai->GetBot();
    if (Pet* pet = bot->GetPet())
    {
        pet->AttackStop();
        WorldPacket passive(CMSG_PET_ACTION);
        passive << pet->GetObjectGuid() << uint32((ACT_REACTION << 24) | REACT_PASSIVE) << ObjectGuid();
        bot->GetSession()->HandlePetAction(passive);
        PetCommand(bot, pet, COMMAND_FOLLOW, nullptr);
    }
}
