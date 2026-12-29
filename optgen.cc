#include "optgen.h"

OPTgen::OPTgen(std::size_t num_sets, std::size_t associativity,
               std::size_t history_multiplier)
    : associativity_(associativity),
      window_(history_multiplier * associativity),
      sets_(num_sets)
{
    for (auto& s : sets_) {
        s.occupancy.assign(window_, 0);
        s.addresses.assign(window_, 0);
    }
}

OPTgen::Result OPTgen::access(std::size_t set_idx, uint64_t address, uint64_t pc)
{
    SetState& s = sets_[set_idx];
    Result result;

    // Logical index of "now" within the circular window.
    uint64_t now = s.time;
    std::size_t now_pos = static_cast<std::size_t>(now % window_);

    // This slot still describes the access made exactly window_ accesses ago,
    // which is now leaving the history. If that line was not accessed again
    // since, we can no longer verify that OPT would have kept it, so it is
    // reported as an OPT miss and forgotten.
    if (now >= window_) {
        auto old = s.last_access.find(s.addresses[now_pos]);
        if (old != s.last_access.end() && old->second.time == now - window_) {
            result.expired = true;
            result.expired_pc = old->second.pc;
            s.last_access.erase(old);
        }
    }

    // The current access's own slot starts at 0 occupancy (per the paper:
    // "the most recent entry of the occupancy vector is set to 0", modeling
    // a cache that allows bypass on miss).
    s.occupancy[now_pos] = 0;
    s.addresses[now_pos] = address;

    // Without an earlier access there is no usage interval to evaluate: per
    // the paper, OPT's decision is deferred to the next reuse.
    auto it = s.last_access.find(address);
    if (it != s.last_access.end()) {
        result.reused = true;
        result.prev_pc = it->second.pc;

        // Examine every slot in [prev_time, now) -- the usage interval. It is
        // always shorter than window_, because older entries were erased.
        uint64_t prev_time = it->second.time;
        result.opt_hit = true;
        for (uint64_t t = prev_time; t < now; ++t) {
            if (s.occupancy[static_cast<std::size_t>(t % window_)] >= associativity_) {
                result.opt_hit = false; // miss: vector left unchanged
                break;
            }
        }

        if (result.opt_hit) {
            for (uint64_t t = prev_time; t < now; ++t) {
                s.occupancy[static_cast<std::size_t>(t % window_)] += 1;
            }
        }
    }

    s.last_access[address] = {now, pc};
    s.time = now + 1;

    return result;
}
