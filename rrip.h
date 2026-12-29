#ifndef RRIP_H
#define RRIP_H

#include <cstddef>
#include <vector>

// RRIP-based insertion and aging, per Section 3.4 / Table 1 of the Hawkeye
// paper. Cache-friendly lines are inserted with high priority (RRPV = 0);
// cache-averse lines are inserted with the lowest priority (RRPV = 7),
// making them immediate eviction candidates. Victim selection always
// prefers a line at max RRPV; if none exists, the line with the highest RRPV
// (the oldest cache-friendly line) is evicted.

enum class Classification { CACHE_FRIENDLY, CACHE_AVERSE };

constexpr int RRPV_MAX = 7;      // lowest priority / immediate eviction candidate
constexpr int RRPV_FRIENDLY = 0; // highest priority

// Applies Table 1's update rule to way `way` of a set's RRPV vector.
// cls:    Hawkeye's prediction for the accessed line (friendly/averse).
// is_hit: true if this call corresponds to a cache hit, false for a fill
//         (miss) at this way.
void update_rrpv(std::vector<int>& rrpv, std::size_t way,
                  Classification cls, bool is_hit);

// Selects a victim way, per Section 3.4: the way with the highest RRPV. That is
// a cache-averse line (RRPV_MAX) if there is one, otherwise the oldest
// cache-friendly line. RRPVs are not changed, so the caller can tell the two
// cases apart from the victim's RRPV.
std::size_t find_victim(const std::vector<int>& rrpv);

#endif
