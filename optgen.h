#ifndef OPTGEN_H
#define OPTGEN_H

#include <cstddef>
#include <cstdint>
#include <vector>
#include <unordered_map>

// OPTgen reconstructs Belady's OPT (optimal) replacement decisions for a
// history of past cache accesses, per Section 3.1 of the Hawkeye paper
// (Jain & Lin, ISCA 2016).
//
// For each cache set, it maintains an "occupancy vector": a sliding window
// of the last history_multiplier * associativity accesses to that set. Each
// slot in the vector counts how many "liveness intervals" (the span during
// which OPT would keep a line cached) overlap at that point in time.
//
// When address X is accessed again (X'), we look back at X's *usage
// interval* -- the accesses since X was last seen, up to but excluding this
// one. If every slot in that interval currently holds fewer overlapping
// intervals than the associativity W, OPT could have kept X cached the
// whole time, so this access is a HIT, and we bump every slot in the
// interval by one (X's liveness interval now overlaps them). If any slot is
// already at capacity W, OPT would have evicted X at some point, so this is
// a MISS and the vector is left untouched (a miss bypasses the cache).
class OPTgen {
public:
    // num_sets: number of cache sets tracked independently
    // associativity: W, the cache associativity (occupancy vector cap)
    // history_multiplier: length of tracked history, in units of the set's
    //                       capacity (paper uses 8x; see Figure 2). Default 8.
    OPTgen(std::size_t num_sets, std::size_t associativity,
           std::size_t history_multiplier = 8);

    // What one access revealed about the past. The predictor is trained on the
    // PC that LAST accessed a line, so that PC is reported along with OPT's
    // decision.
    struct Result {
        // `address` was accessed earlier within the tracked history.
        bool reused = false;
        // Only if reused: OPT would have kept the line until this access.
        bool opt_hit = false;
        // Only if reused: PC of the previous access to `address`.
        uint64_t prev_pc = 0;

        // Another line just left the history without being reused, which
        // counts as an OPT miss for the PC that last accessed it.
        bool expired = false;
        uint64_t expired_pc = 0;
    };

    // Processes one access to `address` by the instruction `pc`, mapped to
    // set `set_idx`, per Section 3.1.
    Result access(std::size_t set_idx, uint64_t address, uint64_t pc);

private:
    struct SetState {
        // Circular history of occupancy-vector entries. history[i] holds
        // the number of overlapping liveness intervals recorded at the
        // i-th most recent access to this set (logical time, not wall
        // clock). Fixed capacity = history_multiplier * associativity.
        std::vector<std::size_t> occupancy;
        // Logical time of last access to this set (monotonic counter),
        // used to locate positions of previous addresses within the
        // sliding window.
        uint64_t time = 0;
        // The address accessed at each slot of the window, used to forget
        // addresses once they leave it.
        std::vector<uint64_t> addresses;
        // Logical time and PC of the most recent access to an address.
        struct LastAccess {
            uint64_t time;
            uint64_t pc;
        };
        // Holds only addresses inside the window, so at most window_ entries.
        std::unordered_map<uint64_t, LastAccess> last_access;
    };

    std::size_t associativity_;
    std::size_t window_;       // history_multiplier * associativity
    std::vector<SetState> sets_;
};

#endif
