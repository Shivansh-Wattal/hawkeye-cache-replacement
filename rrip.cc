#include "rrip.h"
#include <algorithm>
#include <iterator>

void update_rrpv(std::vector<int>& rrpv, std::size_t way,
                  Classification cls, bool is_hit)
{
    // Table 1 (Hawkeye's Update Policy):
    //                     | Cache Hit | Cache Miss
    //  Cache-averse       |  RRPV=7   |  RRPV=7
    //  Cache-friendly     |  RRPV=0   |  RRPV=0; age all other lines
    //
    // (is_hit does not otherwise change the target RRPV value for either
    // classification; it only controls whether we age the rest of the set
    // on a cache-friendly fill, matching the paper's stated behavior for
    // fills specifically. Cache-friendly hits are simply promoted to 0.)
    if (cls == Classification::CACHE_AVERSE) {
        rrpv[way] = RRPV_MAX;
    } else { // CACHE_FRIENDLY
        rrpv[way] = RRPV_FRIENDLY;
        if (!is_hit) {
            // New cache-friendly fill: age all other cache-resident lines
            // to track relative age, per Table 1.
            //
            // Once a line has reached the cap (6), aging stops until that
            // line is evicted or hit. Otherwise every line would drift to 6,
            // old and new lines would look the same, and newly loaded lines
            // could be evicted before older ones.
            for (std::size_t w = 0; w < rrpv.size(); ++w) {
                if (w != way && rrpv[w] == RRPV_MAX - 1) {
                    return;
                }
            }
            for (std::size_t w = 0; w < rrpv.size(); ++w) {
                if (w != way && rrpv[w] < RRPV_MAX - 1) {
                    rrpv[w] += 1;
                }
            }
        }
    }
}

std::size_t find_victim(const std::vector<int>& rrpv)
{
    auto it = std::max_element(rrpv.begin(), rrpv.end());
    return static_cast<std::size_t>(std::distance(rrpv.begin(), it));
}
