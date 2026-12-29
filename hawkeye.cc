#include "hawkeye.h"
#include <algorithm>
#include <iterator>

// Two-constructor pattern (mirrors ChampSim's lru.h/lru.cc convention):
// the single-argument constructor just reads the cache's own configured
// set/way counts and delegates to the real constructor below. This lets
// ChampSim instantiate `hawkeye` generically for any LLC size/associativity
// without hardcoding 2MB/16-way anywhere in this file.
hawkeye::hawkeye(CACHE* cache) : hawkeye(cache, cache->NUM_SET, cache->NUM_WAY) {}

hawkeye::hawkeye(CACHE* cache, long sets, long ways)
    // Initialize the ChampSim base class (champsim::modules::replacement)
    // with the owning cache pointer, exactly as lru.cc does.
    : replacement(cache),
      NUM_WAY(ways),
      // Construct the three standalone components:
      // OPTgen reconstructs Belady's OPT decisions per Section 3.1.
      optgen(static_cast<std::size_t>(sets), static_cast<std::size_t>(ways)),
      // HawkeyePredictor: PC-indexed 3-bit saturating-counter table
      // (defaults: 8192 entries, 3-bit counters, per Section 3.3).
      predictor(),
      // Flat per-line RRPV array, one entry per (set, way), indexed as
      // set * NUM_WAY + way. Every line starts at RRPV_MAX (7) -- i.e.
      // "evict me first" -- since nothing has been classified yet.
      rrpv(static_cast<std::size_t>(sets * ways), RRPV_MAX),
      // Flat per-line "which PC last touched this line" array, needed so
      // that when a line is evicted we know which predictor entry to
      // detrain (Section 3.4's phase-change correction mechanism).
      line_pc(static_cast<std::size_t>(sets * ways), 0)
{
}

// find_victim: chooses which way within `set` to evict. Delegates all
// actual decision logic to rrip.h's free-standing ::find_victim function
// -- this method only adapts
// ChampSim's per-cache-line storage layout to that function's plain
// std::vector<int> interface.
long hawkeye::find_victim(uint32_t triggering_cpu, uint64_t instr_id, long set,
                           const champsim::cache_block* current_set, champsim::address ip,
                           champsim::address full_addr, access_type type)
{
    // Slice out just this set's window of the flat rrpv array (ways
    // [set*NUM_WAY, (set+1)*NUM_WAY)) into a temporary vector, since
    // ::find_victim operates on a single set's RRPV values only.
    std::vector<int> set_rrpv(std::next(rrpv.begin(), set * NUM_WAY),
                               std::next(rrpv.begin(), (set + 1) * NUM_WAY));

    // Pick the way with the highest RRPV: a cache-averse line (RRPV_MAX) if
    // there is one, otherwise the oldest cache-friendly line.
    std::size_t victim_way = ::find_victim(set_rrpv);

    // Section 3.4's phase-change correction: if the victim is NOT at
    // RRPV_MAX, it was predicted cache-friendly but is evicted before being
    // reused. Detrain the PC that last accessed it, so the predictor
    // corrects itself when the program's behavior changes.
    std::size_t victim_idx = static_cast<std::size_t>(set) * NUM_WAY + victim_way;
    if (rrpv[victim_idx] != RRPV_MAX) {
        predictor.train(line_pc[victim_idx], /*opt_hit=*/false);
    }

    return static_cast<long>(victim_way);
}

// update_replacement_state: called by ChampSim on EVERY access to this
// cache (both hits and misses), after the hit/miss outcome is already
// known. This is where OPTgen learns from the past and trains the
// predictor; RRPV is only promoted here on hits (a fill's initial RRPV
// is set separately, in replacement_cache_fill, to avoid writing RRPV
// for the same physical event twice from two different functions).
void hawkeye::update_replacement_state(uint32_t triggering_cpu, long set, long way,
                                        champsim::address full_addr, champsim::address ip,
                                        champsim::address victim_addr, access_type type,
                                        uint8_t hit)
{
    // Writebacks (dirty eviction traffic flowing down the hierarchy) and
    // page-table-walk TRANSLATION accesses are not "the program wants this
    // data" events, so they affect neither the predictor nor the RRPVs here.
    if (type == access_type::WRITE || type == access_type::TRANSLATION) {
        return;
    }

    // Flat index of this (set, way) pair into rrpv[]/line_pc[].
    std::size_t idx = static_cast<std::size_t>(set) * NUM_WAY + static_cast<std::size_t>(way);

    // Unwrap the strongly-typed champsim::address into the raw uint64_t
    // that HawkeyePredictor's interface expects.
    uint64_t pc = ip.to<uint64_t>();

    // Only demand accesses (loads, RFOs) train the predictor. Prefetches are
    // issued by hardware, so their reuse says little about the instruction.
    if (type != access_type::PREFETCH) {
        // OPT's decision for a past reference is known at its next reuse,
        // which is this access (Section 3.1). It describes the PC that LAST
        // accessed the line, so that PC is trained, not the current one
        // (Section 3.3). A first access trains nothing.
        OPTgen::Result past = optgen.access(static_cast<std::size_t>(set), full_addr.to<uint64_t>(), pc);
        if (past.reused) {
            predictor.train(past.prev_pc, past.opt_hit);
        }
        // A line that left the history without being reused is an OPT miss.
        if (past.expired) {
            predictor.train(past.expired_pc, /*opt_hit=*/false);
        }
    }

    // RRPV promotion only happens here on HITS. On a miss, the new line
    // hasn't been physically written into the cache yet at this point in
    // ChampSim's callback sequence -- that happens in
    // replacement_cache_fill, which is solely responsible for that
    // line's initial classification and RRPV, so we deliberately do
    // nothing further here on a miss (see comment below the if-block).
    if (hit != 0) {
        // Remember which PC most recently accessed this now-hit line
        // (used later if this line is eventually evicted, per Section 3.4).
        line_pc[idx] = pc;

        // Query the (just-updated) predictor for the CURRENT access's PC
        // to get this line's classification. High-order-bit-style binary
        // classification is encapsulated inside predictor.predict().
        Classification cls = predictor.predict(pc) ? Classification::CACHE_FRIENDLY
                                                     : Classification::CACHE_AVERSE;

        // Slice out this set's RRPV window, apply Table 1's hit-side
        // update rule via rrip.h, write back.
        std::vector<int> set_rrpv(std::next(rrpv.begin(), set * NUM_WAY),
                                   std::next(rrpv.begin(), (set + 1) * NUM_WAY));
        update_rrpv(set_rrpv, static_cast<std::size_t>(way), cls, /*is_hit=*/true);
        std::copy(set_rrpv.begin(), set_rrpv.end(), std::next(rrpv.begin(), set * NUM_WAY));
    }
    // On a miss: intentionally no RRPV/line_pc write here. That is fully
    // handled by replacement_cache_fill, called separately by ChampSim
    // right after a victim is chosen and the new line is installed.
}

// replacement_cache_fill: called by ChampSim specifically when a NEW line
// is physically written into (set, way) after a miss. This is the single,
// sole place a newly-inserted line's classification and starting RRPV are
// established, per Section 3.4 ("cache-friendly insertion -> RRPV 0;
// cache-averse insertion -> RRPV 7").
void hawkeye::replacement_cache_fill(uint32_t triggering_cpu, long set, long way,
                                      champsim::address full_addr, champsim::address ip,
                                      champsim::address victim_addr, access_type type)
{
    std::size_t idx = static_cast<std::size_t>(set) * NUM_WAY + static_cast<std::size_t>(way);

    // Unwrap the PC that is causing this fill and remember it for this
    // line slot, so a future eviction/detrain (in find_victim) or a
    // future hit (in update_replacement_state) has the right PC on record.
    uint64_t pc = ip.to<uint64_t>();
    line_pc[idx] = pc;

    Classification cls;
    if (type == access_type::WRITE || type == access_type::TRANSLATION) {
        // Same reasoning as in update_replacement_state: writeback/
        // translation-driven fills aren't genuine demand-load behavior,
        // so we don't trust the (load-trained) predictor's opinion for
        // them. Conservatively classify them cache-averse so they don't
        // occupy space that could go to a demand-driven friendly line.
        cls = Classification::CACHE_AVERSE;
    } else {
        // Demand or prefetch fill: ask the predictor to classify this PC as
        // cache-friendly or cache-averse, based on everything it has
        // learned from OPTgen's verdicts so far.
        cls = predictor.predict(pc) ? Classification::CACHE_FRIENDLY : Classification::CACHE_AVERSE;
    }

    // Apply Table 1's miss/insertion-side update rule via the
    // rrip.h function (sets this way's RRPV to 0 or 7 as appropriate, and
    // -- for a cache-friendly insertion -- ages every other line in the
    // set), then write the result back into the flat rrpv array.
    std::vector<int> set_rrpv(std::next(rrpv.begin(), set * NUM_WAY),
                               std::next(rrpv.begin(), (set + 1) * NUM_WAY));
    update_rrpv(set_rrpv, static_cast<std::size_t>(way), cls, /*is_hit=*/false);
    std::copy(set_rrpv.begin(), set_rrpv.end(), std::next(rrpv.begin(), set * NUM_WAY));
}
