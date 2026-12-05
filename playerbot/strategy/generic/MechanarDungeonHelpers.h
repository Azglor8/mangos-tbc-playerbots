#pragma once

#include "playerbot/PlayerbotAI.h"
#include <vector>
#include "SepethreaKitingPolicy.h"

namespace ai
{
    namespace Mechanar
    {
        enum Npcs : uint32
        {
            NPC_NETHERMANCER_SEPETHREA = 19221,
            NPC_RAGING_FLAMES = 20481,
            NPC_MECHANO_LORD_CAPACITUS = 19219,
            NPC_NETHER_CHARGE = 20405,
            NPC_PATHALEON_THE_CALCULATOR = 19220
        };

        enum Spells : uint32
        {
            SPELL_REFLECTIVE_MAGIC_SHIELD = 35158,
            SPELL_REFLECTIVE_DAMAGE_SHIELD = 35159,
            SPELL_POSITIVE_CHARGE = 39088,
            SPELL_NEGATIVE_CHARGE = 39091
        };

        static constexpr uint32 MAP_MECHANAR = 554;
        // Raging Flames avoidance begins at 15 yards, but a healer may use a
        // short emergency cast while it still has this three-yard safety buffer.
        static constexpr float RAGING_FLAMES_EMERGENCY_DISTANCE = 12.0f;
        static constexpr float RAGING_FLAMES_AVOIDANCE_DISTANCE = 15.0f;
        static constexpr float RAGING_FLAMES_MELEE_DANGER_DISTANCE = 7.0f;
        static constexpr float RAGING_FLAMES_CARRIER_MOVE_STEP = 12.0f;
        static constexpr float RAGING_FLAMES_GROUP_SEPARATION = 18.0f;
        static constexpr float NETHER_CHARGE_DANGER_DISTANCE = 8.0f;
        static constexpr float NETHER_CHARGE_SAFE_DISTANCE = 12.0f;
        static constexpr float POLARITY_DANGER_DISTANCE = 10.0f;
        static constexpr float POLARITY_SAFE_DISTANCE = 14.0f;

        Unit* FindCreature(PlayerbotAI* ai, uint32 entry, float range = 200.0f);
        Unit* FindCapacitus(PlayerbotAI* ai);
        Unit* FindSepethrea(PlayerbotAI* ai);
        Unit* FindPathaleon(PlayerbotAI* ai);
        // Pathaleon Arcane Explosion (15453): 30y radius, 1.5s cast. Ranged
        // and healers hold a 27-31y ring (28y keeps 30y spells in reach) and
        // sprint past 33y on the cast, then drift back. Tank/melee hold.
        static constexpr float PATHALEON_EXPLOSION_RADIUS = 30.0f;
        static constexpr float PATHALEON_EXPLOSION_SAFE_DISTANCE = 33.0f;
        static constexpr float PATHALEON_RING_INNER = 27.0f;
        static constexpr float PATHALEON_RING_OUTER = 31.0f;
        static constexpr float PATHALEON_RING_REST = 29.0f;
        bool PathaleonExplosionCasting(PlayerbotAI* ai);
        // Tank and melee hold Pathaleon through Arcane Explosion; only ranged
        // and healers kite (mirrors the escape melee definition).
        bool IsPathaleonKiter(PlayerbotAI* ai);
        std::vector<Unit*> FindAllRagingFlames(PlayerbotAI* ai, float range = 80.0f);
        Unit* FindRagingFlameChasingBot(PlayerbotAI* ai, float range = 80.0f);
        Unit* FindNearbyRagingFlames(PlayerbotAI* ai, float range = RAGING_FLAMES_AVOIDANCE_DISTANCE);
        Unit* FindRagingFlamesFixateTarget(Unit* ragingFlames);
        Unit* FindNearbyNetherCharge(PlayerbotAI* ai, float range = NETHER_CHARGE_DANGER_DISTANCE);
        Player* FindNearbyOppositePolarity(PlayerbotAI* ai, float range = POLARITY_DANGER_DISTANCE);
        // Snapshot contains coordinates/GUIDs only; no Unit pointers survive an update.
        struct SepethreaFrame
        {
            ObjectGuid boss;
            float homeX = 0, homeY = 0, homeZ = 0;
            bool chased = false;
            bool pursued = false;
            uint32 stationaryFlames = 0;
            uint32 flameCount = 0;
            Kiting::Point bossPosition{0, 0};
            uint64 victims = 0;
            std::vector<Kiting::Danger> dangers;
            std::vector<Kiting::Point> allies;
            std::vector<Kiting::Point> healers;
            std::vector<Kiting::Point> tanks;
            std::vector<std::pair<Kiting::Point, Kiting::Point>> carrierRoutes;
            std::vector<ObjectGuid> carriers;
            std::vector<Kiting::Traffic> traffic;
            std::vector<Kiting::Point> healerDestinations;
            std::string flameTrace;
        };
        struct SepethreaRoutePoint { float x, y, z; };
        struct SepethreaRoute
        {
            std::vector<SepethreaRoutePoint> points;
            Kiting::Evaluation evaluation;
            uint32 geometryQueries = 0;
        };
        SepethreaFrame ReadSepethreaFrame(PlayerbotAI* ai);
        bool SepethreaNeedsMovement(PlayerbotAI* ai, SepethreaFrame const& frame);
        bool SepethreaRouteStillSafe(PlayerbotAI* ai, SepethreaFrame const& frame);
        SepethreaRoute PlanSepethreaRoute(PlayerbotAI* ai, SepethreaFrame const& frame);
        void RememberSepethreaRoute(PlayerbotAI* ai, SepethreaFrame const& frame, SepethreaRoute const& route);
        void ClearSepethreaRoute(PlayerbotAI* ai);
        float SepethreaCastWindow(PlayerbotAI* ai);
        bool SepethreaNeedsEscape(PlayerbotAI* ai);
        bool IsHeroic(PlayerbotAI* ai);
        bool IsCapacitusReflectingMagic(PlayerbotAI* ai);
        bool IsCapacitusReflectingDamage(PlayerbotAI* ai);
    }
}
