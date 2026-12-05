#pragma once
#include <algorithm>

namespace ai { namespace PrayerOfHealingPolicy
{
    struct Estimate
    {
        unsigned wounded = 0;
        float healEquivalents = 0.0f;

        void Add(float missing, float incoming, float baseHeal)
        {
            if (baseHeal <= 0.0f) return;
            float const fraction = std::min(1.0f, std::max(0.0f, missing - incoming) / baseHeal);
            if (fraction >= 0.5f) ++wounded;
            healEquivalents += fraction;
        }

        bool WorthCasting() const { return wounded >= 2 && healEquivalents >= 1.5f; }
    };
}}
