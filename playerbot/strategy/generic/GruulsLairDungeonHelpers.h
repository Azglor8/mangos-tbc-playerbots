#pragma once

#include "playerbot/PlayerbotAI.h"
#include "playerbot/strategy/Value.h"
#include "MaulgarPolicy.h"
#include "GruulDungeonHelpers.h"

namespace ai
{
    namespace GruulsLair
    {
        enum Npcs : uint32
        {
            NPC_HIGH_KING_MAULGAR = 18831,
            NPC_KROSH_FIREHAND = 18832,
            NPC_OLM_THE_SUMMONER = 18834,
            NPC_KIGGLER_THE_CRAZED = 18835,
            NPC_BLINDEYE_THE_SEER = 18836,
            NPC_WILD_FEL_STALKER = 18847
        };

        enum Spells : uint32
        {
            SPELL_MAULGAR_WHIRLWIND = 33238,
            SPELL_KROSH_SPELL_SHIELD = 33054
        };

        static constexpr uint32 MAP_GRUULS_LAIR = 565;

        Unit* FindCreature(PlayerbotAI* ai, uint32 entry, float range = 200.0f);
        Player* GetTank(PlayerbotAI* ai, uint8 index);
        Player* GetKroshMageTank(PlayerbotAI* ai);
        Player* GetKigglerMoonkinTank(PlayerbotAI* ai);
        bool IsCouncilMember(uint32 entry);
        bool IsAssignedCouncilSpecialist(PlayerbotAI* ai, Player* player);
        struct MaulgarState
        {
            std::array<ObjectGuid, MaulgarPolicy::COUNT> council, owners;
            std::vector<ObjectGuid> demons;
            std::map<ObjectGuid, ObjectGuid> healing;
            std::array<ObjectGuid, MaulgarPolicy::COUNT> dedicatedHealers{};
            uint32 scanned = 0, started = 0, nextWhirlwind = 0, interruptUntil = 0, interruptCreated = 0;
            uint32 pullRequested = 0;
            ObjectGuid interruptOwner, lastInterrupter;
            ObjectGuid kroshBackup, kroshBackupHealer;
            uint32 observedHealCreated = 0;
            // When each physical owner was first seen not holding its boss
            // while another living tank did (0 = owner holds / nothing to adopt).
            std::array<uint32, MaulgarPolicy::COUNT> ownerLostSince{};
            // End of Krosh's observed Greater Fireball cast and the last
            // completed cast (launch). Used to avoid cancelling Ice Block while
            // a projectile may still be in flight.
            uint32 kroshFireballEnd = 0, kroshLastLaunch = 0;
            bool whirlwindWasActive = false;
            bool pullEngaged = false;
        };
        class MaulgarStateValue : public ManualSetValue<MaulgarState>
        {
          public:
            MaulgarStateValue(PlayerbotAI* ai) : ManualSetValue<MaulgarState>(ai, MaulgarState(), "maulgar state") {}
        };
        struct MaulgarMove
        {
            uint32 launched = 0, attempted = 0;
            // Consecutive searches with no usable route and when the last ended.
            uint32 failures = 0, blocked = 0;
            std::vector<MaulgarPolicy::Point> path;
        };
        class MaulgarMoveValue : public ManualSetValue<MaulgarMove>
        {
          public:
            MaulgarMoveValue(PlayerbotAI* ai) : ManualSetValue<MaulgarMove>(ai, MaulgarMove(), "maulgar movement") {}
        };
        struct MaulgarEncounter
        {
            bool active = false, whirlwind = false, phaseTwo = false;
            MaulgarState state;
            std::array<Unit*, MaulgarPolicy::COUNT> council{};
            std::array<Player*, MaulgarPolicy::COUNT> owners{};
            std::vector<Unit*> demons;
        };
        struct MaulgarSpell
        {
            std::string name;
            Unit* target = nullptr;
            bool urgent = false;
        };
        MaulgarEncounter GetMaulgarEncounter(PlayerbotAI* ai);
        bool MaulgarEnableGroup(PlayerbotAI* ai);
        bool MaulgarGroupNeedsStrategy(PlayerbotAI* ai);
        bool MaulgarRequestPull(PlayerbotAI* ai);
        bool MaulgarRoleReleased(PlayerbotAI* ai);
        bool MaulgarMageTanking(PlayerbotAI* ai);
        bool MaulgarWaitingShield(PlayerbotAI* ai);
        bool MaulgarMageBuffOverride(Player* player);
        bool MaulgarMageBuffReplaced(uint32 spellId);
        bool MaulgarPreparationNeeded(PlayerbotAI* ai);
        bool MaulgarPrepare(PlayerbotAI* ai);
        Unit* GetMaulgarTarget(PlayerbotAI* ai);
        bool MaulgarDanger(PlayerbotAI* ai);
        bool MaulgarUrgentPosition(PlayerbotAI* ai);
        bool MaulgarNeedsPosition(PlayerbotAI* ai);
        bool MaulgarPosition(PlayerbotAI* ai);
        bool MaulgarAllowsMovement(PlayerbotAI* ai, std::string const& name);
        bool MaulgarAllowsAttack(PlayerbotAI* ai, Unit* target);
        bool MaulgarAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
        bool MaulgarAllowsTankArea(PlayerbotAI* ai, std::string const& name);
        bool MaulgarClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
        void MaulgarCompleteInterrupt(PlayerbotAI* ai, bool accepted);
        MaulgarSpell MaulgarSupport(PlayerbotAI* ai);
        Unit* GetMaulgarHealTarget(PlayerbotAI* ai);
        // Encounter-assigned heal (dedicated pair / Krosh mage); see HealCoordination.
        bool MaulgarHealAssigned(PlayerbotAI* ai, Unit* target);
        // Council member a physical owner (Maulgar/Blindeye/Olm tank) must hold.
        Unit* MaulgarTankTarget(PlayerbotAI* ai);
        Unit* MaulgarMageHealTarget(PlayerbotAI* ai);
        bool MaulgarMageHealInRange(PlayerbotAI* ai);
        bool MaulgarMageHealPossible(PlayerbotAI* ai, std::string const& name, Unit* target);
        int MaulgarHealPriority(PlayerbotAI* ai, Unit const* target);
        bool MaulgarControlDemon(PlayerbotAI* ai);
        bool MaulgarDemonNeeded(PlayerbotAI* ai);
        bool MaulgarDemonUrgent(PlayerbotAI* ai);
        bool MaulgarControlCasting(PlayerbotAI* ai);
        bool MaulgarWaitingInterrupt(PlayerbotAI* ai);
        bool MaulgarWaitingDemon(PlayerbotAI* ai);
        bool MaulgarSupportPossible(PlayerbotAI* ai, std::string const& name, Unit* target);
        bool MaulgarPetUnsafe(PlayerbotAI* ai);
        void MaulgarRecallPet(PlayerbotAI* ai);
    } // namespace GruulsLair
} // namespace ai
