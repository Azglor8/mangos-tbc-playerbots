#pragma once
#include "NetherspitePolicy.h"
#include <set>

namespace ai
{
    namespace MaulgarPolicy
    {
        using NetherspitePolicy::Circle;
        using NetherspitePolicy::Length;
        using NetherspitePolicy::Normal;
        using NetherspitePolicy::Point;
        constexpr float PI = NetherspitePolicy::PI;
        enum Role
        {
            KING,
            BLINDEYE,
            OLM,
            KROSH,
            KIGGLER,
            COUNT
        };
        constexpr std::array<unsigned, COUNT> ENTRIES{18831, 18836, 18834, 18832, 18835};
        constexpr std::array<Point, COUNT> ANCHORS{
            {{90.686f, 167.047f}, {99.681f, 213.989f}, {101.050f, 219.359f}, {116.880f, 166.208f}, {121.0f, 231.0f}}};
        struct Candidate
        {
            uint64_t id = 0;
            float health = 0, armor = 0;
            bool tank = false, healer = false, mage = false, moonkin = false, ranged = false;
            bool main = false, offtank = false, paladin = false, offtank2 = false;
        };
        // adopt[role]: a living tank that currently holds a physical council
        // member whose owner is missing or has not held it for a while. The
        // tank that actually picked the boss up keeps it (tank-death failsafe).
        inline std::array<uint64_t, COUNT> Assign(std::vector<Candidate> const& members,
                                                  std::array<uint64_t, COUNT> previous,
                                                  std::array<bool, COUNT> const& live,
                                                  std::array<uint64_t, COUNT> const& adopt = {})
        {
            std::set<uint64_t> used;
            auto eligible = [](Candidate const& c, int role) {
                return role == KROSH     ? c.mage
                       : role == KIGGLER ? c.moonkin || (!c.healer && !c.tank && c.ranged)
                                         : c.tank;
            };
            // Explicit physical roles take precedence, including changes made
            // during a pull. Reserve all three before automatic fallback.
            std::array<uint64_t, COUNT> explicitRoles{};
            for (int role : {KING, BLINDEYE, OLM})
            {
                Candidate const* best = nullptr;
                unsigned claimants = 0;
                for (auto const& c : members)
                    if (live[role] && c.tank && !used.count(c.id) &&
                        (role == KING ? c.main : role == BLINDEYE ? c.offtank : c.offtank2))
                    {
                        ++claimants;
                        best = &c;
                    }
                // Generic combat presets can expose multiple off-tanks as
                // their engines wake. Ambiguity must not swap live owners.
                if (best && claimants == 1)
                {
                    explicitRoles[role] = best->id;
                    used.insert(best->id);
                }
            }
            for (int role : {KING, BLINDEYE, OLM})
            {
                if (!live[role] || explicitRoles[role] || !adopt[role] || used.count(adopt[role]))
                    continue;
                // Never take a tank away from another live council member it owns.
                bool ownsOther = false;
                for (int other = 0; other < COUNT; ++other)
                    ownsOther = ownsOther || (other != role && live[other] && previous[other] == adopt[role]);
                auto it = std::find_if(members.begin(), members.end(),
                                       [&](Candidate const& c) { return c.id == adopt[role] && c.tank; });
                if (ownsOther || it == members.end())
                    continue;
                previous[role] = adopt[role];
            }
            // Retain surviving assignments; an unrelated death must not reshuffle
            // all three physical tanks or swap the current shield-bearing mage.
            for (int role = 0; role < COUNT; ++role)
            {
                if (explicitRoles[role])
                {
                    previous[role] = explicitRoles[role];
                    continue;
                }
                if (!live[role])
                {
                    previous[role] = 0;
                    continue;
                }
                auto it = std::find_if(members.begin(), members.end(),
                                       [&](Candidate const& c) { return c.id == previous[role] && eligible(c, role); });
                if (it == members.end() || used.count(previous[role]))
                    previous[role] = 0;
                else
                    used.insert(previous[role]);
            }
            for (int role : {KING, KROSH, KIGGLER, OLM, BLINDEYE})
            {
                if (!live[role] || previous[role])
                    continue;
                Candidate const* best = nullptr;
                float bestScore = -1;
                for (auto const& c : members)
                {
                    if (used.count(c.id) || !eligible(c, role))
                        continue;
                    float score = c.health + (c.tank && role != KING ? c.armor * .25f : 0);
                    if (role == KING)
                        score += !c.offtank && !c.offtank2 ? 100000 : 0;
                    if (role == OLM && c.paladin)
                        score += 50000;
                    if (role == KIGGLER && c.moonkin)
                        score += 100000;
                    if (!best || score > bestScore || (score == bestScore && c.id < best->id))
                    {
                        best = &c;
                        bestScore = score;
                    }
                }
                if (best)
                {
                    previous[role] = best->id;
                    used.insert(best->id);
                }
            }
            return previous;
        }
        // Melee works Olm only while he is near his anchor beside Blindeye. Carried
        // across the room he can sit behind the Krosh and Maulgar exclusion
        // circles (1 Nov pull), so melee takes Kiggler and ranged finishes Olm.
        constexpr float OLM_MELEE_REACH = 30.f;
        inline bool OlmInMeleeReach(Point olm)
        {
            return Length(olm - ANCHORS[OLM]) <= OLM_MELEE_REACH;
        }
        inline int Focus(std::array<bool, COUNT> const& live, bool ranged, bool olmInReach = true)
        {
            if (live[BLINDEYE])
                return BLINDEYE;
            if (live[OLM] && (ranged || olmInReach))
                return OLM;
            if (ranged && live[KROSH])
                return KROSH;
            if (live[KIGGLER])
                return KIGGLER;
            if (live[OLM])
                return OLM;
            return live[KING] ? KING : -1;
        }
        struct Scene
        {
            std::vector<Circle> hazards;
            // A padded frontal half-plane inside the cleave radius. This is
            // deliberately wider than the native 82-degree Arcing Smash cone.
            struct Frontal { Point center, forward; float radius, padding; };
            std::vector<Frontal> frontals;
        };
        inline bool InRoom(Point p)
        {
            return std::isfinite(p.x) && std::isfinite(p.y) && Length(p - Point{120, 195}) < 100;
        }
        inline std::vector<float> Risks(Scene const& s, Point p)
        {
            std::vector<float> out;
            for (auto const& h : s.hazards)
                out.push_back(std::max(0.f, h.radius - Length(p - h.center)));
            for (auto const& h : s.frontals)
            {
                Point d = p - h.center;
                bool front = d.x * h.forward.x + d.y * h.forward.y + h.padding > .03f;
                out.push_back(front ? std::max(0.f, h.radius - Length(d)) : 0.f);
            }
            return out;
        }
        inline bool Safe(Scene const& s, Point p)
        {
            if (!MaulgarPolicy::InRoom(p))
                return false;
            for (float risk : Risks(s, p))
                if (risk > .03f)
                    return false;
            return true;
        }
        inline bool Segment(Scene const& s, Point a, Point b)
        {
            auto allowed = Risks(s, a);
            int count = std::max(1, int(std::ceil(Length(b - a) * 2)));
            for (int i = 1; i <= count; ++i)
            {
                Point p = a + (b - a) * (float(i) / count);
                if (!MaulgarPolicy::InRoom(p))
                    return false;
                auto risks = Risks(s, p);
                for (size_t j = 0; j < risks.size(); ++j)
                {
                    float risk = risks[j];
                    if (risk > allowed[j] + .03f)
                        return false;
                    allowed[j] = std::min(allowed[j], risk);
                }
            }
            return true;
        }
        inline int HealPriority(float hp, bool assigned, int role, bool shield, bool decay, bool phaseTwo)
        {
            if (hp < 25)
                return 100;
            if (role == KROSH && !shield && hp < 95)
                return 95;
            if (assigned && hp < 90)
                return role == KING && phaseTwo ? 90 : 85;
            if (role == KING && phaseTwo && hp < 85)
                return 80;
            if (role == OLM && decay && hp < 85)
                return 80;
            if (role >= 0 && hp < 80)
                return 70;
            return hp < 65 ? 60 : hp < 90 ? 20 : 0;
        }
    } // namespace MaulgarPolicy
} // namespace ai
