#pragma once
#include "playerbot/strategy/Value.h"
#include "HellfireWarderPolicy.h"

struct SpellEntry;

namespace ai { namespace HellfireWarder
{
    // Magtheridon's Lair (544) trash: Hellfire Warders cast Shadow Bolt Volley
    // (39175, 2.0 s, interruptible) and are immune to the silence mechanic only.
    // The same coordinator covers the Hellfire Channelers of the Magtheridon
    // pull: Shadow Bolt Volley 30510 and Dark Mending 30528 (2.0 s, 69k heal).
    constexpr uint32 MAP_MAGTHERIDONS_LAIR = 544, NPC_WARDER = 18829, NPC_CHANNELER = 17256;
    constexpr uint32 SPELL_VOLLEY = 39175, SPELL_CHANNELER_VOLLEY = 30510, SPELL_DARK_MENDING = 30528;
    constexpr uint32 SPELL_RAIN_OF_FIRE = 34435;
    // A Warder or Channeler whose interruptible casts this coordinator owns.
    bool IsCoordinatedCaster(Unit const* unit);

    struct WarderRainState
    {
        std::vector<GruulPolicy::Field> fields;
        std::vector<GruulPolicy::Point> path;
        GruulPolicy::Point goal;
        uint32 scanned = 0, launched = 0;
        bool moving = false;
    };
    class WarderRainStateValue : public ManualSetValue<WarderRainState>
    {
    public:
        WarderRainStateValue(PlayerbotAI* ai) : ManualSetValue<WarderRainState>(ai, WarderRainState(), "hellfire warder rain") {}
    };
    bool WarderRainDanger(PlayerbotAI* ai);
    bool WarderRainMoving(PlayerbotAI* ai);
    bool WarderRainEscape(PlayerbotAI* ai);
    bool WarderAllowsMovement(PlayerbotAI* ai, std::string const& name);
    bool WarderAllowsDestination(PlayerbotAI* ai, float x, float y);

    struct WarderTrack
    {
        uint64 guid = 0;
        uint32 entry = 0;                // NPC_WARDER or NPC_CHANNELER
        uint32 engaged = 0, lastVolley = 0, castCreated = 0, lastSpell = 0;
        uint64 claimOwner = 0;
        uint32 claimCreated = 0, claimUntil = 0;
        uint64 lastInterrupter = 0;      // this caster's own rotation
    };
    struct WarderState
    {
        std::vector<HellfireWarderPolicy::Pair> pairs;   // caster -> DPS interrupter (random split)
        std::vector<HellfireWarderPolicy::Pair> backups; // caster -> healer-shaman backup
        std::vector<WarderTrack> warders;                // Warders and Channelers alike
        uint32 scanned = 0, engaged = 0, generation = 0;
        uint64 lastInterrupter = 0;                      // most recent interrupt anywhere (trace only)
    };
    class WarderStateValue : public ManualSetValue<WarderState>
    {
    public:
        WarderStateValue(PlayerbotAI* ai) : ManualSetValue<WarderState>(ai, WarderState(), "hellfire warder state") {}
    };
    struct WarderEncounter
    {
        bool active = false;           // a live Warder or Channeler is fighting this group
        std::vector<Unit*> warders;    // Warders and Channelers, sorted by guid
        WarderState state;
    };

    WarderEncounter GetWarderEncounter(PlayerbotAI* ai);
    // Spell names this class may use to interrupt a Warder (empty: none).
    std::vector<std::string> WarderInterruptNames(Player* player);
    // Ready interrupt spell for this bot against `warder`, or "".
    std::string WarderInterruptSpell(PlayerbotAI* ai, Unit* warder);
    // The Warder whose Volley this bot has to interrupt right now, or null.
    Unit* GetWarderInterruptTarget(PlayerbotAI* ai, std::string* spell = nullptr);
    // Melee interrupters stay on their own Warder so the interrupt is in reach.
    Unit* GetWarderFocus(PlayerbotAI* ai);
    // Ranged interrupter (or healer-shaman backup) that is out of range / sight of
    // its Warder: the Warder to walk toward and the distance to stop at.
    Unit* GetWarderStageTarget(PlayerbotAI* ai, float* distance = nullptr);
    bool WarderIsInterrupter(PlayerbotAI* ai);
    bool WarderAllowsAttack(PlayerbotAI* ai, Unit* target);
    bool WarderAllowsSpell(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    bool WarderClaimInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target);
    void WarderCompleteInterrupt(PlayerbotAI* ai, SpellEntry const* spell, Unit* target, bool accepted);
} }
