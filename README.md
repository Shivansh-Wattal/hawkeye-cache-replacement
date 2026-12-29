# Hawkeye Cache Replacement for ChampSim

A C++ implementation of the **Hawkeye** cache replacement policy, written as a replacement module for the [ChampSim](https://github.com/ChampSim/ChampSim) simulator. It follows the ISCA 2016 paper by Akanksha Jain and Calvin Lin.

## The idea

When a cache set is full, something has to be evicted. The best possible choice, known as **Belady's optimal policy (OPT)**, is to evict the line that will be needed furthest in the future. A real cache cannot do this, because it cannot see the future.

Hawkeye's observation is that a cache *can* see the past. It works out what OPT would have done with the accesses that have already happened, and uses those decisions as lessons:

- If OPT would have **kept** the lines loaded by some instruction, that instruction is *cache-friendly*, and its future lines should be kept.
- If OPT would **not** have kept them, the instruction is *cache-averse*, and its future lines should be evicted first.

This works because the same load instruction tends to behave the same way over time. Each instruction is identified by its address, the **PC** (program counter).

```mermaid
flowchart LR
    A["Access to the cache<br/>(address, PC)"] --> B["<b>OPTgen</b><br/>What would OPT have<br/>done with this line?"]
    B -->|"kept / not kept"| C["<b>Predictor</b><br/>Is this PC cache-friendly<br/>or cache-averse?"]
    A -->|PC| C
    C -->|prediction| D["<b>RRIP values</b><br/>How soon should<br/>each line be evicted?"]
    D --> E["Victim"]
    E -->|"a friendly line was evicted:<br/>lower its PC's counter"| C

    classDef blue fill:#DCE9F9,stroke:#2A78D6,color:#1F1F1F
    classDef grey fill:#F2F2F0,stroke:#A3A39E,color:#1F1F1F
    class B,C,D blue
    class A,E grey
```

## The files

| File | What it does |
|---|---|
| `optgen.h`, `optgen.cc` | **OPTgen**: reconstructs OPT's decisions for past accesses |
| `predictor.h`, `predictor.cc` | **Predictor**: remembers which PCs are cache-friendly |
| `rrip.h`, `rrip.cc` | **RRIP rules**: how lines are inserted, aged and chosen for eviction |
| `hawkeye.h`, `hawkeye.cc` | **The ChampSim module**: connects the three parts to the cache |

The first three parts do not depend on ChampSim, so each can be read and tested on its own.

## Part 1: OPTgen

OPTgen answers one question: *when a line is accessed again, would OPT have kept it in the cache since its last access?*

The time between two accesses to the same line is its **usage interval**. Keeping the line means giving it one way of the set for that whole interval. So OPT can keep it only if the set has a free way at every moment in between.

To check this, each set has an **occupancy vector**. It has one slot per access, and each slot counts how many lines OPT is keeping at that moment.

```mermaid
flowchart TD
    A["Line X is accessed"] --> B{"Was X accessed<br/>earlier in the history?"}
    B -->|No| C["Nothing to decide yet.<br/>Wait for the next access to X."]
    B -->|Yes| D{"Is every slot since then<br/>below the number of ways?"}
    D -->|Yes| E["<b>OPT hit</b><br/>Add 1 to each of those slots"]
    D -->|No| F["<b>OPT miss</b><br/>Leave the slots unchanged"]

    classDef green fill:#C9EBD0,stroke:#2E7D43,color:#1F1F1F
    classDef red fill:#F9D0C4,stroke:#B5543A,color:#1F1F1F
    classDef grey fill:#F2F2F0,stroke:#A3A39E,color:#1F1F1F
    classDef blue fill:#DCE9F9,stroke:#2A78D6,color:#1F1F1F
    class E green
    class F red
    class C grey
    class A,B,D blue
```

### A worked example

Take a set with **2 ways** and the accesses `A B C A B C`. Three lines compete for two ways, so OPT can keep only two of them.

```mermaid
block-beta
    columns 7
    h0["Access"] a0["A"] a1["B"] a2["C"] a3["A"] a4["B"] a5["C"]
    h1["After A returns"] b0["1"] b1["1"] b2["1"] b3["0"] b4[" "] b5[" "]
    h2["After B returns"] c0["1"] c1["2"] c2["2"] c3["1"] c4["0"] c5[" "]
    h3["After C returns"] d0["1"] d1["2"] d2["2"] d3["1"] d4["0"] d5["0"]

    classDef head fill:#F2F2F0,stroke:#A3A39E,color:#1F1F1F
    classDef used fill:#C9EBD0,stroke:#2E7D43,color:#1F1F1F
    classDef full fill:#F9D0C4,stroke:#B5543A,color:#1F1F1F
    classDef acc fill:#DCE9F9,stroke:#2A78D6,color:#1F1F1F
    class h0,h1,h2,h3,b3,b4,b5,c4,c5,d4,d5 head
    class a0,a1,a2,a3,a4,a5 acc
    class b0,b1,b2,c0,c3,d0,d3 used
    class c1,c2,d1,d2 full
```

Green slots have a line in them and still have room. Red slots are full.

1. **A returns.** The slots since the first `A` are all empty, so OPT would have kept `A`. This is a hit, and those three slots go up by 1.
2. **B returns.** The slots since the first `B` hold 1, 1 and 0. All are below 2, so `B` is also a hit, and they go up by 1.
3. **C returns.** The slot where `C` was first accessed already holds 2. Both ways were taken, so OPT would not have kept `C`. This is a miss, and nothing changes.

### A limited history

The history of each set is a circular buffer covering its last **8 × ways** accesses, the length the paper recommends. When a line drops out of the buffer without being accessed again, it is treated as an OPT miss and forgotten. This teaches the predictor about lines that are never reused, and it keeps memory use fixed.

## Part 2: The predictor

The predictor is a table of 8192 small counters. A hash of the PC picks the counter, and each counter holds a value from 0 to 7.

```mermaid
block-beta
    columns 8
    a["Cache-averse"]:4 f["Cache-friendly"]:4
    n0["0"] n1["1"] n2["2"] n3["3"] n4["4 (start)"] n5["5"] n6["6"] n7["7"]
    l["◀ OPT miss: subtract 1"]:4 r["OPT hit: add 1 ▶"]:4

    classDef green fill:#C9EBD0,stroke:#2E7D43,color:#1F1F1F
    classDef red fill:#F9D0C4,stroke:#B5543A,color:#1F1F1F
    classDef grey fill:#F2F2F0,stroke:#A3A39E,color:#1F1F1F
    class a,n0,n1,n2,n3 red
    class f,n4,n5,n6,n7 green
    class l,r grey
```

An OPT hit adds 1 and an OPT miss subtracts 1. A value of 4 or more means cache-friendly. Every counter starts at 4, so new instructions get the benefit of the doubt, but a single miss is enough to change that.

### Which PC gets trained

A line can be loaded by one instruction and used again by another. The decision to keep the line was made at the *earlier* access, so the credit or blame belongs to the instruction that made it.

```mermaid
sequenceDiagram
    participant P1 as Instruction P1
    participant P2 as Instruction P2
    participant O as OPTgen
    participant T as Predictor
    P1->>O: accesses line X
    Note over O: remembers that P1<br/>accessed X last
    P2->>O: accesses line X again
    Note over O: would OPT have kept X<br/>since P1's access?
    O->>T: train P1 with the answer
    Note over T: P1 is trained, not P2
```

## Part 3: Insertion, ageing and eviction

Every line has a **re-reference prediction value (RRPV)** from 0 to 7. A low value means "expected to be used soon", and the line with the highest value is evicted first.

| Prediction for the PC | On a hit | On a miss, when the line is filled |
|---|---|---|
| Cache-friendly | RRPV becomes 0 | RRPV becomes 0, and the other lines age by 1 |
| Cache-averse | RRPV becomes 7 | RRPV becomes 7 |

Ageing never takes a line past 6, so **7 always means cache-averse**. Among friendly lines, a higher value means an older line.

```mermaid
flowchart TD
    A["The set is full.<br/>A victim is needed."] --> B{"Is there a line<br/>with RRPV 7?"}
    B -->|Yes| C["<b>Evict the cache-averse line</b>"]
    B -->|No| D["<b>Evict the oldest friendly line</b><br/>(the highest RRPV)"]
    D --> E["The prediction was wrong:<br/>subtract 1 from the counter of the<br/>PC that last accessed the line"]

    classDef green fill:#C9EBD0,stroke:#2E7D43,color:#1F1F1F
    classDef red fill:#F9D0C4,stroke:#B5543A,color:#1F1F1F
    classDef blue fill:#DCE9F9,stroke:#2A78D6,color:#1F1F1F
    class C green
    class D,E red
    class A,B blue
```

The last step lets Hawkeye adapt when a program moves to a new phase. Lines that used to be friendly may no longer be needed, and each one evicted before it is used again pushes its PC towards cache-averse.

### Keeping the order of friendly lines

If ageing continued without a break, every friendly line would eventually reach 6. Old and new lines would then look the same, and a new line could be evicted before an older one. To avoid this, ageing stops once any other line in the set has reached 6, and starts again when that line is evicted or hit.

## How it connects to ChampSim

ChampSim calls three functions of the module:

| ChampSim calls | When | What Hawkeye does |
|---|---|---|
| `update_replacement_state` | On every access, hit or miss | Runs OPTgen and trains the predictor. On a hit, also updates the line's RRPV. |
| `find_victim` | When a line must be evicted | Picks the victim, and lowers the counter if it was a friendly line |
| `replacement_cache_fill` | When a new line is filled | Predicts from the PC and sets the line's first RRPV |

Not every access is treated the same way:

| Type of access | Trains the predictor | How its lines are inserted |
|---|---|---|
| Loads and stores from the program | Yes | By prediction |
| Prefetches | No | By prediction |
| Writebacks and page-table walks | No | Always cache-averse |

## Design choices

- **OPTgen watches every set.** The paper samples a small number of sets to save hardware. A simulator does not have that limit, so this version learns from all of them.
- **Ageing pauses at 6**, as described above. The paper's update table only says that the other lines age.
- **Prefetches do not train the predictor.** They are issued by hardware, so their reuse says little about the instruction itself.

## Reference

Akanksha Jain and Calvin Lin. *Back to the Future: Leveraging Belady's Algorithm for Improved Cache Replacement.* 43rd International Symposium on Computer Architecture (ISCA), 2016. [doi:10.1109/ISCA.2016.17](https://doi.org/10.1109/ISCA.2016.17)
