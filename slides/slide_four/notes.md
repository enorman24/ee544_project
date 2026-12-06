# Slide four: synthesis (background notes)

Study notes for the two charts in this folder, `logic-area.png` and `lookup-path.png`.
They are for answering questions, not for the slide itself. Every number is post-synthesis
from Genus on the SkyWater 130 nm library, with the tables as memory blocks whose area
and timing are estimates. [data.csv](data.csv) holds the charted values.

Contents: [the slide in one minute](#the-slide-in-one-minute),
[terms](#terms), [what was synthesized](#what-was-synthesized),
[the four designs](#the-four-designs), [chart 1](#chart-1-control-logic-area),
[chart 2](#chart-2-directory-lookup-path), [why the pool costs more](#why-the-pool-costs-more),
[putting the cost in proportion](#putting-the-cost-in-proportion),
[limits](#limits-to-say-out-loud-if-asked), [likely questions](#likely-questions) and
[check your understanding](#check-your-understanding).

## The slide in one minute

The earlier slides count misses in a model. This slide asks what the designs cost as
hardware. We synthesized the directory controller for four designs at the main system's
sizes.

- **Control logic.** Line and region are the same. Two-table dual needs 1.6 times the
  logic. Dual with the shared pool needs 3.0 times.
- **Lookup path.** The slowest path from the table memory to the first register is 7.9
  ns for line and 11.5 ns for the pool, about 45% longer. Region is slightly faster than
  line; two-table dual is 12% slower.
- **Proportion.** Logic is small next to the table memory. The pool's extra logic is
  about 0.18 mm², roughly 6% of line's whole directory. Memory is 86% to 96% of every
  design.

A safe one-line message: *the flexibility of the pool is paid for in control logic and a
longer lookup, not in memory; the logic is a small share of the directory, so the
trade is worth it if the pool lets the table shrink.*

## Terms

- **Synthesis.** A tool (Cadence Genus) turns the SystemVerilog into a netlist of
  standard cells from a library and reports their area and estimated path delays.
- **Post-synthesis, no place-and-route.** The cells have not been placed on a chip or
  wired. Wire delay, clock distribution and routing congestion are not in the numbers.
  Real paths would be slower and real area larger.
- **Memory macro.** A table of this size is built as a memory block, not as flip-flops.
  We have no real memory compiler for this library, so each block is a black box whose
  area and timing come from CACTI, a memory modelling tool, through the course flow's
  fakeram generator. They are estimates.
- **Logic area.** The area of every combinational cell: the gates, not the flip-flops
  and not the memory blocks.
- **Corner.** The logic is timed at the library's slow corner (slow transistors, 100 °C,
  1.60 V), which is the pessimistic case. The memory blocks' timing is CACTI's own
  single figure.
- **Slack.** Clock period minus the path's delay. Negative slack means the path does not
  fit in the clock period asked for.

## What was synthesized

The directory controller alone: its tables, the logic that picks one request among the
agents, the lookup and next-state logic, the transaction's working state, and a one-line
data buffer. The agents' caches, main memory and the links between them are not in it.

It is the same RTL that is checked against the model, built with its tables in memory
blocks. That build passes 1,233 of the regression's cases (the rest use options the
memory-block build does not support), and the four synthesized configurations pass 16 of
16 runs in lockstep with the model.

The system is slide one's: 5 agents, 16-line regions, 16-way tables with tree pseudo-LRU
replacement.

Two synthesis runs feed the two charts:

| Run | Clock asked for | Used for | Why |
| --- | --- | --- | --- |
| Relaxed | 20 ns | Logic area | Every design meets it, so the tool does not enlarge gates to chase speed. The area reflects what the design does. |
| Tight | 2 ns | Lookup path | No design meets it, so the tool shortens every path as far as it can and the paths can be compared. |

The ratios do not depend on which run you take. Logic at 2 ns is 110,761 / 110,091 /
180,454 / 345,280 µm², which is 1.0 / 1.0 / 1.6 / 3.1.

## The four designs

| Design | Tables | Bits in one set | Memory blocks | Storage against 1× |
| --- | --- | ---: | --- | ---: |
| Line | 32,768 line entries (2,048 sets) | 383 | 2 | 1.00 |
| Region | 32,768 region entries (2,048 sets) | 319 | 2 | 0.83 |
| Dual, two tables | 16,384 line entries (1,024 sets) and 8,192 region entries (512 sets) | 399 and 543 | 5 | 0.88 |
| Dual, pool | 16,384 slots (1,024 sets), with lazy merge | 543 | 3 | 0.72 |

"Bits in one set" is 16 entries plus 15 bits of replacement state. For line that is
16 × 23 + 15 = 383.

Three things to know about this table:

- **The designs are not at equal storage.** Table sizes are powers of two near 1×, which
  the memory blocks need, so they hold between 0.72 and 1.00 of the budget. This is why
  the slide does not chart total area: the pool's total is smaller than line's mainly
  because it was given fewer bits.
- **The pool here has lazy merge; slide one's Dual does not.**
  [Lazy merge](../../docs/protocol.md#lazy-merge) folds a line entry back into its
  region entry when the entry would otherwise be replaced. It adds a third set the
  transaction may read. So the pool bar is the pool with its most expensive option. In a
  small flip-flop synthesis, merge added 3% to the pool's logic (209,367 to 215,962 µm²).
  The memory-block pool without merge was not synthesized.
- **Sectored is missing.** The memory-block build does not support sectored entries,
  owner bypass, the region buffer or the probe filters. See the small run under
  [likely questions](#likely-questions) for a sectored number.

## Chart 1: control logic area

From the 20 ns run. Cell area in µm², without wires.

| Design | Total | Memory blocks | Flip-flops | Logic | Logic against line | Logic share of total |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Line | 2,782,456 | 2,665,164 | 25,291 | 92,001 | 1.0× | 3.3% |
| Region | 2,323,055 | 2,209,519 | 23,980 | 89,556 | 1.0× | 3.9% |
| Dual, two tables | 2,844,461 | 2,658,202 | 37,648 | 148,611 | 1.6× | 5.2% |
| Dual, pool | 2,353,965 | 2,029,898 | 52,119 | 271,948 | 3.0× | 11.6% |

The chart plots the Logic column in thousands of µm² and prints the ratio above each
bar. 1,000,000 µm² is 1 mm², so line's whole directory is 2.78 mm² and its logic is 0.09
mm².

- **Line and region are equal.** They are the same controller; only the entry format
  differs. Region's entry is 4 bits narrower, which is the 3% difference.
- **Two-table dual, 1.6×.** It reads a line set and a region set and has the logic for
  both entry types plus the split.
- **Pool, 3.0×.** See [why the pool costs more](#why-the-pool-costs-more).

## Chart 2: directory lookup path

From the 2 ns run.

| Design | Lookup path | Against line | Request to memory address | Worst register-to-register path |
| --- | ---: | ---: | ---: | ---: |
| Line | 7.92 ns | 1.0× | 2.66 ns | 8.62 ns |
| Region | 7.45 ns | 0.9× | 2.08 ns | 8.26 ns |
| Dual, two tables | 8.84 ns | 1.1× | 3.11 ns | 9.65 ns |
| Dual, pool | 11.45 ns | 1.4× | 5.07 ns | 12.42 ns |

The chart plots the first column. Spoken, round the pool up to 11.5 ns; 11.45 / 7.92 is
1.45, "about 45% longer", and the chart's label rounds that to 1.4×.

**What the lookup path is.** It starts at a memory block's clock and ends at the first
register its read data reaches. In one clock cycle that covers:

1. the memory read itself;
2. decoding the set's 383 to 543 bits into 16 entries;
3. comparing tags, picking the matching entry and choosing a victim;
4. working out the next state of the entries;
5. encoding the set again and comparing it with the old value to see whether it changed.

So it is much more than a tag compare. In every design this path ends at the same kind
of register, the bit that says "this set changed and must be written back", and step 5's
compare is as wide as the whole set.

**The other two columns.** "Request to memory address" is the path from an agent's
request, through the logic that picks one request and forms the set index, to the memory
block's address pins. The pool's is the longest, 5.07 ns; why was not traced. "Worst
register-to-register path" is what would set the clock: about 8.6 ns for line and 12.4
ns for the pool, so roughly 115 MHz against 80 MHz in this old technology before
place-and-route. The ratio is the result, not the megahertz.

**Why region is faster than line.** Its set is narrower (319 bits against 383), with
shorter tags.

## Why the pool costs more

With memory blocks, the controller cannot see every entry at once as it can with
flip-flops. A transaction reads the sets it needs into **windows**, register copies of
one set each, works on the windows, and writes the changed ones back.

| Design | Windows | Window bits |
| --- | ---: | ---: |
| Line | 1 | 383 |
| Region | 1 | 319 |
| Dual, two tables | 2 (the line's set and the region's set) | 942 |
| Dual, pool with merge | 3 (the line's set, the region's set, the merge set) | 1,629 |

Every window needs its own decode, lookup, next-state, encode and change-compare logic.
The pool has three, each the widest kind (543 bits), and each slot can hold either entry
type, so every slot's logic handles both formats. Two-table dual has two windows, one
narrow and one wide, each with a single format.

The measured facts are the areas and the window sizes. That logic grows with the number
and width of windows, and not with the table's size, is the expected explanation; it
was not measured by synthesizing several sizes. The flip-flop count agrees with it:
window registers are 383, 319, 942 and 1,629 bits.

**What a faster design would do.** Every worst path ends at the wide change-compare. The
standard fix is to register the memory's read data, which splits the path in two at the
cost of one more cycle per lookup, or to detect a change more cheaply than by comparing
the whole set.

## Putting the cost in proportion

- The pool's extra logic over line is 271,948 − 92,001 = 179,947 µm², about 0.18 mm².
  That is 6.5% of line's whole directory.
- Memory is 96% of line's area and 86% of the pool's.
- A measured data point: the pool at 0.72 of the storage is 2.35 mm² in total and line
  at full storage is 2.78 mm². The pool is 15% smaller overall despite 3 times the
  logic, because it has fewer bits.
- Slide one says where that matters: on table lookup offload the pool at half size
  misses 347.7 times per 1,000 accesses, against 346.0 for line at full size. If a
  workload lets the pool run at half size, the memory saved is several times the logic
  added. This last step is arithmetic from two different experiments, not one
  synthesized comparison; say so if you use it.

Memory area is not exactly proportional to bits. Per bit, the two-table dual's five
smaller blocks cost about 13% more than line's two large ones (3.84 against 3.39 µm²
per bit), since each block carries its own overhead.

## Limits to say out loud if asked

- **Post-synthesis only.** No place-and-route, so no wire delay and no clock tree.
- **Memory numbers are estimates** from a modelling tool, at its own corner, not the
  logic's.
- **130 nm.** The absolute nanoseconds and square micrometres say little about a modern
  process. The ratios between designs are the result.
- **Unequal storage**, so total area is not compared on the slide.
- **One size per design.** How logic scales with table size or agent count was not
  measured.
- **The directory only.** Caches, memory and links are not included, so these are not
  system numbers.
- **Not optimised for speed.** The RTL was written to match the model. No design was
  pipelined to meet a clock target.
- **One untested path.** In the memory-block build, a lookup that has to wait for a
  write-back to finish never occurs in the testbench, so that wait logic is synthesized
  but not exercised.
- **The model's latency estimate does not use these numbers.** It charges every design
  the same fixed cost per directory lookup.

## Likely questions

**Why chart logic and not total area?** Because the four designs hold different numbers
of bits here, total area mostly shows who got more memory. Logic is the part that
differs by design and not by sizing.

**Is the timing post-synthesis or post-layout?** Post-synthesis. The path delays are the
tool's estimates from cell delays, with the memory blocks' delays from the modelling
tool.

**Does a longer lookup path mean a slower system?** It means either a slower clock for
the directory or one more pipeline stage in its lookup. The directory is consulted only
on misses, which already cost a memory access, so one extra cycle there is a small
fraction of a miss. We did not measure this.

**Why is two-table dual's memory larger per bit?** Five smaller blocks instead of two or
three larger ones; each has fixed overhead.

**What about sectored?** It is not in the memory-block build. In an earlier small
synthesis with flip-flop tables (64 entries, 4 agents, 4-line regions, 20 ns), logic was
line 108,424, region 109,385, sectored 158,937 (1.5×), two-table dual 196,452 (1.8×, 64
entries in each table), pool 209,367 (1.9×) and pool with merge 215,962 (2.0×) µm². The
sizes and options differ from the slide's designs, so only the ordering carries over:
sectored sits between line and dual.

**Why is line's logic at 64 flip-flop entries (108,424) larger than at 32,768 entries in
memory (92,001)?** The two runs differ in more than the tables (4 agents against 5,
4-line regions against 16, 8 ways against 16, a different replacement rule), so they
do not compare directly. The expected reason, not a measured one: with flip-flops the
logic reads and compares every entry, and with memory blocks it works on one 16-entry
window whatever the table size.

**Why the 20 ns and 2 ns clocks?** 20 ns gives area without speed-driven gate sizing; 2
ns forces the tool to do its best on every path so they can be ranked. Neither is a
target clock for a product.

**Which tool and library?** Cadence Genus 21.12; SkyWater 130 nm open-source standard
cells; memory blocks from the course flow's fakeram generator, which uses CACTI.

**Did the RTL change behavior to use memory blocks?** No. The flip-flop build's results
are identical before and after, and the memory-block build matches the model at every
completed access on the cases it supports.

## Check your understanding

1. Why would it be misleading to put total area on the slide, even though the pool's
   total is the smallest but one?
2. The pool's slot is 33 bits and a line entry is 23, yet the pool's logic is 3 times
   line's, not 1.4 times. What accounts for the rest?
3. If the directory's lookup were given a second clock cycle, which number on chart 2
   would change, and what would it cost?

Answers: (1) the designs hold 0.72 to 1.00 of the storage budget, so total area mostly
reflects how many bits each was given; (2) three windows instead of one, each 543 bits
wide, and slots that must handle both entry formats; (3) the lookup path would be split
across two cycles, so each half is shorter and the clock could be faster, at the cost of
one extra cycle on every directory lookup and a register stage as wide as the set.

Reading: Nagarajan, Sorin, Hill and Wood, *A Primer on Memory Consistency and Cache
Coherence*, chapter 8, on what a directory entry stores and sparse directory
organisation; [decision 0003](../../docs/decisions/0003-line-rtl-interface.md) for the
window design.
