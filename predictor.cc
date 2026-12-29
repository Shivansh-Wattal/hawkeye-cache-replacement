#include "predictor.h"

HawkeyePredictor::HawkeyePredictor(std::size_t num_entries, int counter_bits)
    : num_entries_(num_entries),
      counter_bits_(counter_bits),
      max_value_((1 << counter_bits) - 1),
      // Start every counter at the lowest cache-friendly value (4 for 3-bit
      // counters), so a single OPT miss is enough to turn a PC cache-averse.
      table_(num_entries, (max_value_ + 1) / 2)
{
}

std::size_t HawkeyePredictor::index(uint64_t pc) const
{
    // Simple multiplicative/xor-fold hash of the PC, then modulo table size.
    uint64_t h = pc;
    h ^= (h >> 13);
    h *= 0x9E3779B97F4A7C15ULL;
    h ^= (h >> 29);
    return static_cast<std::size_t>(h % num_entries_);
}

void HawkeyePredictor::train(uint64_t pc, bool opt_hit)
{
    std::size_t idx = index(pc);
    if (opt_hit) {
        if (table_[idx] < max_value_) table_[idx] += 1;
    } else {
        if (table_[idx] > 0) table_[idx] -= 1;
    }
}

bool HawkeyePredictor::predict(uint64_t pc) const
{
    // High-order bit of the counter indicates cache-friendly (1) vs
    // cache-averse (0).
    int top_bit_value = 1 << (counter_bits_ - 1);
    return table_[index(pc)] >= top_bit_value;
}

int HawkeyePredictor::get_counter(uint64_t pc) const
{
    return table_[index(pc)];
}
