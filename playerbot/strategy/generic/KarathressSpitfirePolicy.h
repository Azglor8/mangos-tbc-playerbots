#pragma once

#include <cstdint>

namespace ai::KarathressSpitfirePolicy
{
inline constexpr std::uint32_t ReliefAgeMs = 2000;
inline constexpr float ReliefHealthPct = 90.0f;

constexpr bool EarlyRelief(std::int32_t lifetime, std::uint32_t remaining, float healthPct)
{
    return lifetime > static_cast<std::int32_t>(ReliefAgeMs) && remaining > 0 &&
        remaining <= static_cast<std::uint32_t>(lifetime) - ReliefAgeMs && healthPct >= ReliefHealthPct;
}

constexpr bool PreferRelief(std::uint32_t candidate, bool committed, std::uint32_t incumbent, bool incumbentCommitted)
{
    if (!incumbent) return true;
    if (committed != incumbentCommitted) return committed;
    return candidate < incumbent;
}

constexpr std::uint32_t MoveRetryMs(bool urgent, bool rejoin)
{
    return urgent ? 800u : rejoin ? 0u : 2300u;
}
}
