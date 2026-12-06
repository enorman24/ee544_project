# Slide one: workload analysis (background notes)

Study notes for the three charts in this folder. They are for answering questions, not
for the slide itself. Every number is from the model, on synthetic traces, as a median
over 3 seeds; [data-grid.csv](data-grid.csv) holds the charted values and names the saved
run each came from. Each chart also has a `no-sectored-` copy: the same chart on the
same axes without the sectored line, in case sectored is cut from the talk.

Contents: [the slide in one minute](#the-slide-in-one-minute),
[how to read a chart](#how-to-read-a-chart), [the system](#the-system),
[what directory size means](#what-directory-size-means),
[the four designs](#the-four-designs), [why a small directory causes misses](#why-a-small-directory-causes-misses),
[where each curve bends](#where-each-curve-bends), then one section per chart,
[limits](#limits-to-say-out-loud-if-asked), [likely questions](#likely-questions) and
[check your understanding](#check-your-understanding).

## The slide in one minute

Each chart takes one workload and shrinks the directory from 2× to 1/8 of line mode's
full size. The y-axis is how often an access misses its cache. A good design stays flat
as the directory shrinks.

- **Line** is exact but needs one entry per cached line, so it runs out first.
- **Region** needs one entry per 16 lines, so it almost never runs out, but it pays a
  small fixed penalty for being imprecise.
- **Sectored** is exact and needs one entry per region, but its entries are about 5 times
  wider, so it runs out at about a quarter size, and then it falls hard.
- **Dual** stays within about 3% of the best design on the two accelerator table
  workloads at every size. On data that every agent reads it behaves like a line
  directory with wider entries, and loses.

A safe one-line message: *no single granularity wins everywhere; dual follows the better
of line and region within a few percent when the accelerator's data is mostly private,
and sectored or region win when dense data is shared by everyone.*

Do not say "dual is never the worst". On the read-mostly chart dual is the worst design
at 0.5× and 0.35×.

## How to read a chart

- **x-axis, directory size.** The storage the directory may use, as a multiple of line
  mode with one entry per cached line. There are eight points: 2, 1, 0.71, 0.5, 0.35,
  0.25, 0.18 and 0.125. Each step multiplies the size by 0.707, so two steps is one
  halving. Only the halvings are labelled. Left is big, right is small.
- **y-axis, total misses per 1,000 accesses.** A miss is a READ or WRITE that cannot
  finish from the agent's own cache and has to ask the directory. It is the sum of two
  counters: data misses (the line is not in the cache) and permission misses (the line
  is there read-only and the access is a write). The denominator is every READ and WRITE
  in the trace, including the setup phase that first writes the table.
- **The y-axis does not start at zero.** It is zoomed on the data so the gaps are
  visible. This matters most on the embedding chart, where the whole axis spans 126 to
  130.
- **Each point** is the median of 3 seeds. The seeds agree closely: on lookup offload at
  0.25× line mode's three runs span 479.8 to 480.2.
- **Misses, not time.** The chart does not show latency or messages. A miss costs a
  directory lookup, messages and usually a memory read, so fewer misses is better, but
  the chart itself only counts them.

## The system

| Item | Value |
| --- | --- |
| Agents | 4 CPUs and 1 accelerator |
| CPU cache | 4,096 lines each (256 KB), 8-way |
| Accelerator cache | 16,384 lines (1 MB), 8-way |
| All caches together | 32,768 lines (2 MB) |
| Line | 64 bytes |
| Region | 16 lines (1 KB) |
| Memory | 16 MB, 32-bit addresses |
| Directory tables | 16-way sets, tree pseudo-LRU replacement |
| Protocol | MESI-like: a first reader gets an exclusive copy; dirty lines go cache to cache; a cache tells the directory when it drops a clean line |

Two things about the model matter for questions:

- **One access at a time.** The trace is replayed one record after another and each
  finishes before the next starts. There are no races and no timing effects, so every
  miss on these charts has a definite cause the model records.
- **The directory is inclusive and exact.** Every cached copy is registered in the
  directory. That is what forces a recall when an entry is replaced (below). This is the
  standard design for a sparse directory. A real system might instead use a
  non-inclusive directory, which we tried and left off the slides.

## What directory size means

1× is 753,664 bits, about 92 KB. That is line mode with 32,768 entries of 23 bits, one
per cached line, and about 4.5% of the 2 MB of cached data. Every design gets the same
number of bits at each point and fits as many of its own entries as it can. The
[storage formulas](../../docs/metrics.md#configured-metadata-storage) count tag, valid,
state and agent bits, not replacement state.

Entry sizes at 1× (tags get a bit or two wider as tables shrink):

| Design | One entry holds | Bits | Lines it can cover | Bits per line covered |
| --- | --- | ---: | ---: | ---: |
| Line | valid, 15-bit tag, 2-bit state, 5 agent bits | 23 | 1 | 23 |
| Region | valid, 11-bit tag, 2-bit state, 5 agent bits | 19 | 16 | 1.2 |
| Sectored | valid, 14-bit tag, then 5 agent bits and a modified bit for each of 16 lines | 111 | 16 | 6.9 |
| Dual | one slot that holds either a line entry or a region entry (owner and 16 presence bits), plus valid and type bits | 33 | 1 or 16 | 33 or 2.1 |

Entries at each size:

| Size | Line | Region | Sectored | Dual slots |
| ---: | ---: | ---: | ---: | ---: |
| 2× | 65,536 | 80,096 | 13,104 | 45,056 |
| 1× | 32,768 | 39,664 | 6,784 | 22,832 |
| 0.71× | 23,168 | 27,792 | 5,008 | 16,848 |
| 0.5× | 16,384 | 19,648 | 3,504 | 11,552 |
| 0.35× | 11,584 | 13,776 | 2,576 | 8,512 |
| 0.25× | 8,192 | 9,744 | 1,808 | 5,840 |
| 0.18× | 5,792 | 6,832 | 1,328 | 4,288 |
| 0.125× | 4,096 | 4,832 | 928 | 2,944 |

The whole slide follows from this table. Dual has about 70% as many slots as line has
entries, because a slot is as wide as the larger of the two entry types. Sectored has
about a fifth as many entries as line.

## The four designs

**Line.** One entry per line: who holds it and in what state. It never invalidates more
than it must. It is the baseline every textbook directory uses.

**Region.** One entry per 16-line region, with one state and one set of agent bits for
the whole region. The directory cannot tell which lines of the region an agent holds, so
a probe covers them all. That is *false invalidation*. A concrete sequence, with region
G, the accelerator and CPU 0:

1. The accelerator reads G3, G7 and G9. The entry for G becomes "exclusive, accelerator".
2. CPU 0 writes G5, a line the accelerator never touched. CPU 0 sends GetM.
3. The entry says another agent owns the region, so the directory sends the accelerator
   ProbeI for region G. The accelerator drops G3, G7 and G9.
4. CPU 0 gets its grant. The entry becomes "exclusive, CPU 0".
5. The accelerator's next read of G3 is a miss. The model records its cause as
   `false_invalidation`: a probe for a different line removed it.

In line mode step 3 does not happen, since G5 has its own entry and nobody holds it.
This is correct in both modes; region mode is only more conservative. The
[demand transitions](../../docs/protocol.md#demand-transitions) table has the rules.

**Sectored.** A region table whose entry tracks each of its 16 lines separately, so
grants and probes are per line as in line mode. One tag is shared by 16 lines, which is
where it saves bits. It is exact, so it has no false invalidation
([sectored entries](../../docs/protocol.md#sectored-region-entries)). The name comes
from sector caches.

**Dual.** A [region entry](../../docs/protocol.md#dual-grain-mode) tracks lines that are
private to one agent: an owner and one presence bit per line. When a second agent asks
for a line in that region, the directory *splits* that one line out into its own line
entry. The same sequence as above:

1. The accelerator reads G3, G7 and G9. A region entry for G is made: owner accelerator,
   presence bits 3, 7 and 9.
2. CPU 0 writes G5. The region belongs to another agent, so the directory splits: it
   makes a line entry for G5. G5's presence bit is clear, so nobody holds it and nobody
   is probed.
3. CPU 0 gets its grant. The accelerator still holds G3, G7 and G9.

The chart's "Dual" is the [shared pool](../../docs/protocol.md#shared-pool) form: one
table whose slots hold either entry type, so the split between line and region entries
adjusts itself to the workload. It runs without lazy merge and without owner bypass.
The two-table form (a fixed half of the bits for each type) is on slide two.

**What "at its best" means here.** Each design is drawn at one fixed setting. Region is
plain region mode; its buffer cuts lookups but not misses, so it would draw the same
line. Sectored uses the ordinary replacement choice; the fewest-lines victim on slide
two would lift its right-hand end on lookup offload (459 to 358 at 0.25×). Dual is the
pool, which is better than two tables on two of the three workloads but worse on
read-mostly below 0.25×. So "each design at a strong setting" is accurate; "each at its
very best everywhere" is not.

## Why a small directory causes misses

Because the directory is inclusive, a cached line must have a directory entry. When a
new line needs an entry and its set is full, the directory picks a victim entry and
first **recalls** what the victim tracked: it sends ProbeI to the agents holding those
lines, and they drop them. The next access to a recalled line is a miss with cause
`directory_replacement`. So a directory that is too small shrinks the caches' useful
capacity: a cache can hold no more lines than the directory can track.

How much one eviction costs depends on the entry:

- a line entry recalls 1 line;
- a region or sectored entry recalls every cached line of the region, up to 16 per agent.

That is why sectored falls harder than line once it runs out.

The miss causes the model records, and what they mean on these charts:

| Cause | Meaning | Can the directory change it? |
| --- | --- | --- |
| cold | The agent has never held the line | No |
| cache replacement | The agent's own cache evicted it to make room | No (but see below) |
| coherence | Another agent's request for that same line took it | No, it is required |
| false invalidation | A region probe for a different line took it | Yes: only region mode has it |
| directory replacement | The directory recalled it to free an entry | Yes: this is the cost of a small directory |
| split replacement | Dual recalled it to free a slot for a split | Yes: dual only |

One subtlety: the causes trade against each other. If the directory takes a line that
the cache was about to evict anyway, a `directory_replacement` or `false_invalidation`
miss replaces a `cache_replacement` miss and the total barely moves. This is why region
mode looks nearly free on lookup offload.

## Where each curve bends

A design bends when its entries no longer cover what the workload keeps cached.

| | Lookup offload | Embedding table | Read-mostly |
| --- | ---: | ---: | ---: |
| Lines touched | 32,832 | 83,364 | 12,288 |
| Regions touched | 2,052 | 5,213 | 768 |
| Touched lines per touched region | 16 | 16 | 16 |
| Lines touched by more than one agent | 32,832 | 74,304 | 12,288 |

| Design | Needs | Lookup offload | Embedding table | Read-mostly |
| --- | --- | --- | --- | --- |
| Line | an entry per cached line | cliff below 16,384 entries, the accelerator's cache size: 0.35× | drifts up from 0.71×, gently | bends below 12,288 entries: 0.35× |
| Region | an entry per region in use | never (2,052 regions, 4,832 entries at 0.125×) | first evictions at 0.125× (5,213 regions, 4,832 entries) | never (768 regions) |
| Sectored | an entry per region in use | cliff at 0.25× (1,808 entries, 2,052 regions) | drifts up from 0.71× (5,008 entries, 5,213 regions) | never (768 regions, 928 entries at 0.125×) |
| Dual | a region slot per private region plus a line slot per shared line | drifts up from 0.71×, 3% by 0.125× | drifts up from 0.5×, 1.6% by 0.125× | bends below 12,288 slots: 0.5× |

Every bend lands where the entry count crosses the need. That is the strongest evidence
that the curves are what the designs do and not noise.

**All three traces are dense**: every touched region has all 16 lines touched. That is
the best case for region, sectored and dual's region entries. A sparse table, with one
or two used lines per region, would favour line. We did not test that; it is the first
thing to name as future work.

## Chart 1: table lookup offload

Preset `sparse_gather-headline`. 707,584 accesses (417,792 reads, 289,792 writes).

**What the workload does.**

1. *Setup.* The four CPUs write a 2 MB table (32,768 lines), each a quarter of it. This
   is 262,144 writes, 37% of the trace.
2. *48 steps.* In each step the accelerator reads 8,192 table elements at uniformly
   random lines, 8 bytes each, then writes a 4 KB output buffer (64 lines). One CPU then
   reads the output.
3. *Updates.* Every 4th step, before the lookups, the CPUs write one element in each of
   256 random table lines.

The table is twice the accelerator's cache, and lookups are uniformly random, so the
accelerator's cache is always full and about half its lookups miss no matter what the
directory does. The stand-in is a hash table or embedding lookup offloaded to an
accelerator, with a CPU occasionally updating entries. Lookups are uniform, not skewed,
which is harder on the cache than real traffic.

**What the chart shows.**

| Size | Line | Region | Sectored | Dual |
| ---: | ---: | ---: | ---: | ---: |
| 2× | 346.0 | 346.5 | 346.0 | 346.0 |
| 1× | 346.0 | 346.5 | 346.0 | 346.0 |
| 0.71× | 348.3 | 346.5 | 346.0 | 346.2 |
| 0.5× | 351.8 | 346.5 | 346.0 | 347.7 |
| 0.35× | 426.5 | 346.5 | 346.0 | 350.4 |
| 0.25× | 480.1 | 346.5 | 459.3 | 352.7 |
| 0.18× | 519.4 | 346.5 | 560.1 | 354.4 |
| 0.125× | 547.3 | 346.5 | 588.3 | 357.3 |

At 0.125×: line +58%, sectored +70%, dual +3.3%, region +0.1%, all against 346.0.

**Why.** Misses per 1,000 by cause:

| Design, size | Cold | Cache replacement | Coherence | False invalidation | Directory replacement | Split replacement | Permission |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Line, 1× | 96.3 | 239.2 | 5.9 | 0 | 0 | 0 | 4.6 |
| Line, 0.5× | 96.3 | 200.9 | 5.8 | 0 | 45.1 | 0 | 4.1 |
| Line, 0.35× | 96.3 | 35.4 | 5.2 | 0 | 285.9 | 0 | 4.1 |
| Line, 0.125× | 96.3 | 0.6 | 0.5 | 0 | 450.0 | 0 | 0.0 |
| Region, any size | 96.3 | 217.1 | 2.0 | 30.5 | 0 | 0 | 0.6 |
| Sectored, 0.25× | 96.3 | 12.2 | 1.8 | 0 | 348.5 | 0 | 0.7 |
| Sectored, 0.125× | 96.3 | 0.5 | 0.2 | 0 | 491.3 | 0 | 0.0 |
| Dual, 0.25× | 96.3 | 214.9 | 5.7 | 0 | 2.7 | 29.0 | 4.1 |
| Dual, 0.125× | 96.3 | 199.3 | 5.5 | 0 | 20.0 | 32.5 | 3.8 |

- **Line.** At 0.5× it has 16,384 entries, exactly the accelerator's cache size, and it
  loses little (inferred, not traced: the entries it recalls are mostly the CPUs'
  leftover copies of table lines, which nobody reuses). At 0.35× it has 11,584, fewer than the
  accelerator's cache holds, so the directory recalls lines the accelerator would have
  reused. Cache-replacement misses collapse from 201 to 35 and directory-replacement
  misses jump from 45 to 286: the directory, not the cache, now decides what the
  accelerator can keep.
- **Region.** It needs 2,052 entries and has 4,832 even at 0.125×, so it never recalls
  anything and its line is exactly flat. It pays 30.5 false-invalidation misses per
  1,000 at every size (each CPU update takes the accelerator's other lines in that
  region), but cache-replacement misses drop by 22 at the same time. The cache is
  thrashing anyway, so most lines region mode takes by mistake would have been evicted
  before reuse. Net cost: 0.5 misses per 1,000. Region's good result here depends on
  that; it is not because region is precise.
- **Sectored.** Exact, so it matches line at full size, and it needs only 2,052 entries.
  It has 2,576 at 0.35× (fine) and 1,808 at 0.25× (short), and each entry it replaces
  recalls every cached line of that region, about 8 for the accelerator. That is why it
  ends above line.
- **Dual.** The accelerator's cached lines sit under region entries, so it needs about
  as few slots as region, and a split takes one line out without disturbing the rest of
  the region, so it has no false invalidation. Its slow rise is split replacement: as
  the pool shrinks, making room for a split line evicts another entry.
  There are 19,468 splits at full size (27.5 per 1,000 accesses). At most 3,072 can be
  CPU updates, since that is how many update writes the trace has. The other 16,400 or
  so are most likely the accelerator's first reads of the table lines still in the
  CPUs' caches after setup (4 × 4,096 = 16,384 lines): 16,865 of the splits took a line
  its region's owner still held. That is a one-time cost of handing the table over.

**"Private" here means held by one agent at a time.** Every table line is touched by
more than one agent over the whole trace: a CPU writes it, then the accelerator reads
it. But after setup the accelerator is the only agent holding almost all of them, and
that is what a dual region entry needs.

**Smaller sizes, checked but not charted.** Region first runs out at 0.044× (346.5 to
504.5). Dual's own cliff is at 0.0625× (547.4). So neither is immune; their cliffs are
just far to the right of the chart.

## Chart 2: embedding table

Preset `embed_zipf-dlrm-headline`. 1,382,688 accesses (686,080 reads, 696,608 writes).

**What the workload does.**

1. *Setup.* The CPUs write the table: 41,618 rows of 128 bytes (2 lines each), 83,236
   lines or 5.3 MB. This is 665,888 writes, 48% of the trace.
2. *20 steps.* In each step the CPUs update 512 rows (read one element, write it back),
   then the accelerator reads 2,048 whole rows, writes an 8 KB output (128 lines), and a
   CPU reads the output.

**Which rows** are read and updated comes from real data: the 8 tables with the most
lookups in Meta's public DLRM embedding-lookup dataset, in the dataset's own order. So
the popularity of rows and the order of lookups are real. Everything else is synthetic:
the table holds only the rows the trace uses, packed together (real tables are far
larger and sparser), the row width is our choice, and the values are random. Say "driven
by Meta's DLRM lookup dataset", not "a real DLRM workload". The dataset itself is
synthetic data its authors made to keep the row reuse of Meta's production traffic; it
is not production logs.

The table is 5 times the accelerator's cache, but lookups are skewed: a small set of hot
rows gets most of them.

**What the chart shows.**

| Size | Line | Region | Sectored | Dual |
| ---: | ---: | ---: | ---: | ---: |
| 2× | 126.4 | 130.0 | 126.4 | 126.4 |
| 1× | 126.4 | 130.0 | 126.4 | 126.4 |
| 0.71× | 126.3 | 130.0 | 126.4 | 126.4 |
| 0.5× | 126.6 | 130.0 | 127.1 | 126.5 |
| 0.35× | 127.3 | 130.0 | 128.1 | 126.6 |
| 0.25× | 127.9 | 130.0 | 128.8 | 127.1 |
| 0.18× | 128.4 | 130.0 | 129.3 | 127.7 |
| 0.125× | 128.9 | 129.8 | 129.7 | 128.4 |

**Read this chart with care.** Cold misses are 115.7 of the 126.4: 92% of the misses are
first touches that no directory can remove, because half the trace is the setup write
and the table is large. The whole chart spans 126.3 to 130.0, a 3% range, and the zoomed
axis makes it look large. If asked, say so directly. A fairer way to state region's cost
is on the misses a directory can affect: 10.7 per 1,000 for line against 14.3 for
region, about a third more.

**Why.**

- **Region** pays a fixed 3.6 more misses per 1,000 (2.8%). Almost all of it is
  permission misses, not lost data: permission misses are 6.3 against line's 3.2
  (+3.1), and data misses are 123.7 against 123.2 (+0.5).
  - *Permission.* 4.9 per 1,000 have the cause `region_sharer`: an agent's read was
    granted read-only because another agent was registered for the region, though
    nobody else held that line. The update's write then has to ask for an upgrade. Line
    mode would have granted the line exclusively, and the write would have been free.
  - *Data.* Region has 3.6 false-invalidation misses per 1,000 (updates to hot rows take
    the accelerator's other lines in the region), but cache-replacement and coherence
    misses fall by 3.0, so the net is only +0.5. That the false-invalidation count
    equals the total penalty is a coincidence.

  It dips slightly at 0.125× because it finally starts replacing entries (5,213
  regions, 4,832 entries) and those recalls replace other misses.
- **Line** has far fewer entries than the 83,364 lines touched, yet it only drifts from
  126.4 to 128.9. Skew is the reason: the entries it recalls belong mostly to cold rows
  that would not have been reused. At 0.125× it recalls 74.5 lines per 1,000 accesses
  but only 10.4 of those turn into misses.
- **Sectored** starts recalling at 0.71× (5,008 entries, 5,213 regions) and each recall
  takes a whole region, so it drifts up faster than line.
- **Dual** is within 0.1 of the lowest at every size, and the lowest outright from 0.5×
  down. It keeps the accelerator's rows under region entries and splits single lines
  out.

**Region's 3% depends on row width.** With rows of one line, the synthetic version of
this table gives region an 11% penalty. With 128-byte rows it is about 3%, with real or
synthetic lookup order. Wider rows mean an update's region holds fewer distinct rows.
The slide's number is the realistic-row one.

## Chart 3: shared read-mostly table

Preset `read_shared-headline`. 1,081,408 accesses (983,040 reads, 98,368 writes).

**What the workload does.**

1. *Setup.* The CPUs write a 768 KB table (12,288 lines), 98,304 writes or 9% of the
   trace.
2. *2 passes.* In each pass all five agents read the whole table, taking turns in chunks
   of 64 reads.
3. *Updates.* Between the passes a CPU rewrites one element in each of 64 random lines.

The table fits the accelerator's cache but is 3 times a CPU's cache. Every line is read
by every agent. The stand-in is shared model weights or a lookup table that all agents
read and that rarely changes.

**What the chart shows.**

| Size | Line | Region | Sectored | Dual |
| ---: | ---: | ---: | ---: | ---: |
| 2× | 110.9 | 111.8 | 110.9 | 110.9 |
| 1× | 110.9 | 111.8 | 110.9 | 110.9 |
| 0.71× | 110.9 | 111.8 | 110.9 | 110.9 |
| 0.5× | 110.9 | 111.8 | 110.9 | 113.6 |
| 0.35× | 112.8 | 111.8 | 110.9 | 121.3 |
| 0.25× | 124.5 | 111.8 | 110.9 | 122.2 |
| 0.18× | 125.0 | 111.8 | 110.9 | 122.2 |
| 0.125× | 125.0 | 111.8 | 110.9 | 122.3 |

At full size the 110.9 is 56.8 cold misses plus 53.9 cache-replacement misses, almost
all of them CPUs whose caches cannot hold the table from one pass to the next.

**Why.**

- **Region and sectored are flat.** The table is 768 regions. Region has 4,832 entries
  at 0.125× and sectored has 928. One entry with five agent bits describes 16 lines
  shared by five agents, which is exactly what this data looks like. Region pays 0.9
  more than sectored (0.8%): the 64 updates each invalidate a whole region at four
  agents (2.1 false-invalidation misses per 1,000). Sectored pays nothing, since it is
  exact.
- **Line** needs an entry for each of the 12,288 lines. It has 16,384 at 0.5× and 11,584
  at 0.35×, which is where it bends. It levels off at 125.0 because that is the
  workload's ceiling: the 12,288 setup misses plus every agent missing every line on
  both passes is 12,288 + 2 × 5 × 12,288 = 135,168 misses, and 135,168 / 1,081,408 is
  125.0 per 1,000. There is nothing left to lose.
- **Dual loses here, and this is a property of the design.** A dual region entry has a
  single owner, so it can only describe private data. Every line of this table is
  shared, so every line is split into a line entry (11.4 splits per 1,000 accesses,
  which is about one per line). Dual becomes a line directory whose slots are 33 bits
  instead of 23, so it has about 70% as many. It needs 12,288 slots, has 16,848 at 0.71×
  and 11,552 at 0.5×, so it bends one step before line. At 0.5× it is 2.4% above line;
  at 0.35× it is 7.5% above. From 0.25× down it is about 2% below line, a small
  difference that was not traced to a cause.

This chart is the honest counterweight to the first two. It shows the case dual was not
built for, and that sectored handles it.

## Limits to say out loud if asked

- **Model only, synthetic traces.** The RTL is checked against the model on small
  traces, but these runs are the model alone. Only the embedding chart's lookup order
  comes from real data.
- **Misses, not performance.** No timing, no contention, one access at a time.
- **One system.** 4 CPUs and 1 accelerator, 16-line regions, small caches. Slide three
  shows how each design's storage grows with the accelerator count; the simulated
  results with more accelerators are not charted and are in
  [slide three's notes](../slide_three/notes.md).
- **Dual's result on lookup offload is for one accelerator.** In the accelerator sweep,
  with 2 and 4 accelerators all reading the same table at quarter size, dual with the
  pool misses 531 and 658 times per 1,000 accesses. Region is at 409 and 457, and a
  full-size line directory at 406 and 452. At 4 accelerators the pool is worse than line
  at the same size (628). The misses are split replacements (395 and 541 per 1,000): a
  dual region entry has one owner, so a table several accelerators read is split into
  line entries, as on the read-mostly chart, and the pool runs out of slots. (At 8
  accelerators the directory in that sweep has grown enough for every line to have its
  own entry, so line and the pool fit again; two-table dual does not, at 773, because
  its line table is only part of the budget.) Holding the directory at a fixed size
  instead gives the same result at every count: with the storage of 16,384 line entries
  and 2, 4 and 8 accelerators, the pool is at 498, 704 and 803 against region's 409, 457
  and 487.
- **Dense data.** All 16 lines of every touched region are used. This favours every
  coarse design.
- **Setup is counted.** The table-initialising writes are 9% to 48% of each trace and
  add cold misses to every design equally. They dilute the percentages; they do not
  change the ranking.
- **Three seeds.** The spread is under 0.1% at most points, so three is enough to rank
  the designs here.
- **Zoomed axes.**

## Likely questions

**Is 0.125× realistic?** For this small system 1× costs 4.5% of the cached data, so
nobody would need to shrink it. The sizes matter as a ratio. A line entry grows by one
bit per agent, and accelerator caches are far larger than CPU caches, so in a large
system a full line directory gets expensive and the affordable point moves to the right
of 1×. We modeled the ratio, not the large system.

**Why not just use region everywhere? It is flat on all three.** On these three dense
workloads region is a good answer, and that is a real finding. It is not hiding a cost
elsewhere: at full size it makes fewer directory lookups than line on all three (609
against 634, 207 against 222, 194.7 against 195.1 per 1,000 accesses) and sends fewer
messages on two (2,763 against 2,798 on lookup offload, 864 against 877 on read-mostly;
1,112 against 1,091 on the embedding table). The reasons not to stop at region:

- It pays its penalty at every size, including full size where line and dual pay none:
  2.8% here, 11% on the embedding table with one-line rows.
- The penalty comes from two agents using different lines of one region, so it grows
  with how finely data is interleaved. `bulk_shared`, where one region holds several
  agents' private lines, is the bad case: region misses 90.7 times per 1,000 against
  line's 67.8 at full size (+34%), and dual with the pool 68.4. It is not on this slide.
- Its flat line depends on dense data. With a few used lines per region it would need
  far more entries.

Dual gets region's reach without the penalty when data is mostly private to one agent.

**Why does sectored fall harder than line?** One replaced sectored entry recalls up to
16 lines per agent; one replaced line entry recalls one. The fewest-lines victim choice
on slide two picks the entry with the fewest cached lines and removes most of the gap
(459 to 358 at 0.25× on lookup offload).

**Why does dual need wider entries?** A pool slot must hold either type, so it is as
wide as the larger one (the region entry: tag, owner, 16 presence bits) plus a type bit.
A line entry in a pool slot wastes about 8 bits.

**What is the "shared pool"?** One table for both entry types instead of two fixed
tables. The mix of line and region entries follows the workload. It moves dual's bend
about one size step to the right on lookup offload and removes a cliff the two-table
form has at 0.125× (515.7 against 357.3).

**Where do the cold misses come from?** The first time each agent touches each line.
On lookup offload that is the CPUs writing 32,768 lines and the accelerator reading
them once each.

**Did you verify the model?** The model checks its own invariants as it runs (for
example, at most one writer per line, and every cached copy registered), with a full
check every 1,000 records in these runs. The RTL for these modes is compared with the
model at every completed access on small traces.

**Coherence or consistency?** Everything here is coherence: who may hold one line and
with what permission. Consistency, the ordering of accesses across different lines, is
not exercised because accesses are replayed one at a time.

**Prior work?** Region-grain tracking is from Coarse-Grain Coherence Tracking (ISCA
2005); dual-grain directories and the shared pool from Multi-Grain Directory (MICRO
2013); the accelerator setting and the region buffer from Heterogeneous System Coherence
(MICRO 2013). The proposal lists them.

## Check your understanding

1. On lookup offload, region mode has 30.5 false-invalidation misses per 1,000, yet its
   total is only 0.5 above line's. Where did the other 30 go?
2. On read-mostly, why does dual bend at 0.5× when line, with narrower entries, bends at
   0.35×? What number in the entries table predicts it?
3. A new workload touches 2 lines in each of 20,000 regions. Which design would you
   expect to run out first as the directory shrinks, and why is that the opposite of
   these charts?

Answers: (1) cache-replacement misses fell by 22 and coherence and permission misses by
about 8, since the lines region took would mostly have been lost anyway; (2) dual needs
a slot per shared line and has only 11,552 slots at 0.5×, fewer than the 12,288 lines;
(3) region-type entries: each covers only 2 useful lines, so sectored pays 111 bits for
2 lines where line pays 46, and line wins.

Reading: Nagarajan, Sorin, Hill and Wood, *A Primer on Memory Consistency and Cache
Coherence*, chapter 8, on directory protocols, sparse directories and recalls.
