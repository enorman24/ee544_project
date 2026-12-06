# Slide three: scaling the number of accelerators (background notes)

Study notes for the chart on the slide, `bits-per-line.png`, and for two simulated
results that are not charted. The system, the designs and the workloads are slide one's;
see [slide one's notes](../slide_one/notes.md#the-system) and do not expect them repeated
here. Every number is from `data.csv`, `calculated.csv`, `sharing.csv` or `average.csv`
beside this file.

| File | Use | Source |
| --- | --- | --- |
| `bits-per-line.png` | On the slide | Calculated from the entry formats, no simulation |
| `no-sectored-bits-per-line.png` | The same chart on the same axes without sectored, in case sectored is cut from the talk | The same |
| `average.csv` | Not charted; [numbers below](#not-charted-average-of-three-workloads) | Model runs, three synthetic workloads, 3 seeds |
| `sharing.csv` | Not charted; [numbers below](#not-charted-accelerators-sharing-one-table) | Model runs, one synthetic workload, 3 seeds |

## The slide in one minute

- The chart shows how many directory bits each design spends per cache line it tracks,
  as accelerators are added to 4 CPUs.
- Line and sectored both grow by one bit per line for every agent added. Sectored
  starts lower because 16 lines share one tag, but that is all it saves.
- Region and dual stay near 2 bits per line.
- The dashed budget is a quarter-size directory. Sectored is above it at every count
  and 2.4 times above it at 16 accelerators.
- Real directories shrink the per-agent bits instead of storing one per agent. The
  model does not.

**Safe message.** "With one bit per agent, the per-line designs get more expensive with
every agent you add, and the per-region designs barely move."

## How to read the chart

- **x-axis:** accelerators, with 4 CPUs always present. So 1, 2, 4, 8, 16 accelerators
  are 5, 6, 8, 12, 20 agents. Each step doubles the accelerators.
- **y-axis:** directory bits per line tracked, on a logarithmic scale (each gridline is
  roughly double the one below). The designs span 1.3 to 37 bits.
- **Budget (dashed):** the storage of a quarter-size directory, per cached line. It is
  a line directory with one entry for every four cached lines, so it equals a line
  entry's bits divided by 4.
- **Reading a design against the budget:** budget divided by a design's bits per line
  is the share of cached lines that design can track. Line is at 25% by construction.
  A design below the dashed line can track every cached line.
- **Nothing is simulated.** The values come from the entry formats in
  [metrics](../../docs/metrics.md#configured-metadata-storage). The table sizes at 1 to
  8 accelerators are the ones the model ran with; 16 is calculated the same way.

## The system at each point

Each accelerator adds a 16,384-line cache. The four CPUs have 4,096 lines each.

| Accelerators | 1 | 2 | 4 | 8 | 16 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Agents (A) | 5 | 6 | 8 | 12 | 20 |
| Cached lines | 32,768 | 49,152 | 81,920 | 147,456 | 278,528 |
| Budget, bits per cached line | 6.25 | 6.50 | 6.75 | 7.50 | 9.25 |

The budget rises because it is defined by the line entry, which widens with A.

## The entry formats

A is the number of agents, R = 16 lines per region. "Tag" is the stored address tag,
which shrinks by one bit each time a table's set count doubles.

| Design | Bits in one entry | Lines it covers | What grows with A |
| --- | --- | ---: | --- |
| Line | 1 valid + tag + 2 state + A | 1 | A bits per line |
| Region | 1 valid + tag + 2 state + A | 16 | A bits per 16 lines |
| Sectored | 1 valid + tag + 16 × (A + 1) | 16 | A bits per line |
| Dual region entry | 1 valid + tag + owner number + 16 presence | 16 | The owner number: log2(A) bits, rounded up |
| Dual pool slot | 1 type bit + the wider of a line entry and a dual region entry | 1 or 16 | Whichever type is wider |

"One bit per agent" (a full bit vector) is a project simplification. It is exact and
simple, and reasonable for a handful of agents.

## The numbers on the chart

Bits in one entry at quarter size:

| Accelerators | 1 | 2 | 4 | 8 | 16 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Line | 25 | 26 | 27 | 30 | 37 |
| Region | 21 | 22 | 23 | 26 | 33 |
| Sectored | 113 | 128 | 160 | 223 | 351 |
| Dual region entry (two tables) | 35 | 34 | 33 | 33 | 33 |
| Dual pool slot | 35 | 34 | 33 | 33 | 38 |

Bits per line tracked (the chart). Region, sectored and dual entries are divided by 16:

| Accelerators | 1 | 2 | 4 | 8 | 16 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Budget | 6.25 | 6.50 | 6.75 | 7.50 | 9.25 |
| Line | 25.0 | 26.0 | 27.0 | 30.0 | 37.0 |
| Sectored | 7.06 | 8.00 | 10.00 | 13.94 | 21.94 |
| Region | 1.31 | 1.38 | 1.44 | 1.62 | 2.06 |
| Dual (two tables) | 2.19 | 2.12 | 2.06 | 2.06 | 2.06 |
| Dual (pool) | 2.19 | 2.12 | 2.06 | 2.06 | 2.38 |

Entries each design gets from the quarter-size budget:

| Accelerators | 1 | 2 | 4 | 8 | 16 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Line | 8,192 | 12,288 | 20,480 | 36,864 | 69,632 |
| Region | 9,744 | 14,512 | 24,032 | 42,528 | 78,064 |
| Sectored | 1,808 | 2,496 | 3,456 | 4,944 | 7,328 |
| Dual pool slots | 5,840 | 9,392 | 16,752 | 33,504 | 67,792 |
| Sectored entries per cached region | 0.88 | 0.81 | 0.68 | 0.54 | 0.42 |

The last row is the point of the slide in one line: with fully used regions, sectored
can track 88% of what the caches hold with one accelerator and 42% with sixteen.

## Why each curve moves the way it does

**Line: +1 bit per line per agent.** From 8 to 16 accelerators A grows by 8 and the
entry by 7: eight sharer bits, less one tag bit because the table doubled.

**Sectored: also +1 bit per line per agent.** A sectored entry keeps a full sharer
vector for each of its 16 lines, so one more agent adds 16 bits to the entry. From 8 to
16 accelerators: 223 to 351 is +128 = 16 × 8. Compared with line, sectored saves only
the tag, valid and state bits, which 16 lines now share. So the gap between the blue
and purple curves is nearly constant (15 to 18 bits per line), and as A grows that
saving matters less. At 16 accelerators sectored is 59% of line; with one it was 28%.

**Why sectored crosses the budget.** The budget is a quarter of line's bits. Sectored
is line minus a constant. Once the per-agent bits dominate, "line minus a constant" is
more than "line divided by four".

**Region: +1 bit per sixteen lines per agent.** Region has the same fields as line, but
one entry answers for 16 lines, so its sharer bits are shared too. That is also why it
causes false invalidations: it cannot say which of the 16 lines an agent holds.

**Dual region entry: flat.** It stores one owner number, not a bit per agent. Going
from 12 to 20 agents adds one bit to the owner number and removes one tag bit. The 16
presence bits say which lines the owner holds, and they do not depend on A.

**Dual pool: flat, then a step up at 16.** A slot must hold either type. Up to 8
accelerators the dual region entry is the wider one (32 bits against a 30-bit line entry
at 8, in the pool's own table). At 16 the line entry (37 bits) passes it (32), so every
slot grows to 38 and the pool rises to 2.38 bits per line.
Two-table dual does not have this problem; its region entries stay 33 bits. Past 16
accelerators the pool would keep rising with the line entry.

## The slide's bullets

- **"Sectored grows as fast as line: 1 bit per line for each agent added."** Backed by
  the entry tables above.
- **"Region and dual stay near 2 bits per line."** Region 1.31 to 2.06; two-table dual
  2.06 to 2.19; pool 2.06 to 2.38.
- **"How real directories shrink the agent bits (not modelled)."** See the next section.

## How real directories shrink the agent bits

Both techniques are standard and are in the Primer, section 8.5 ("Representing
directory state"). The model implements neither.

- **Limited pointers.** Store i agent numbers of log2(A) bits each instead of A bits.
  This works because most lines have zero or one sharer. When an (i+1)th sharer
  arrives, the directory must do something: remember "too many" and broadcast the next
  invalidation to everyone (the Primer's Dir-i-B), make an existing sharer give up its
  copy (Dir-i-NB), or trap to software (Dir-i-SW).
- **Coarse vector.** Keep one bit per group of K agents. An invalidation goes to every
  agent in a marked group, so some reach caches that do not hold the line.
- **The cost of both** is precision: extra invalidation messages, or sharers evicted
  early. The storage chart would not show that cost; a simulation would.

**How the chart would change.** With the sharer field capped at s bits, a line entry is
about 3 + tag + s and a sectored entry about 1 + tag + 16 × (s + 1). Worked example at
s = 16 with a 14-bit tag: line is 33 bits, so the budget is 8.25; sectored is 18.0 bits
per line, 2.2 times the budget; region is 2.1. So the curves go flat once A passes the
cap, and the order stays: sectored still does not fit a quarter-size budget. This is
arithmetic on the entry formats, an estimate, not a model result.

**The link to dual (a reading of the entry format, not a claim from a paper).** A dual
region entry is already a one-pointer entry: one owner number in place of A bits. That
is why its curve is flat. Where a limited-pointer directory would broadcast or evict
when a second agent arrives, dual splits the region into line entries, which are exact.
The cost of that choice is the
[sharing result](#not-charted-accelerators-sharing-one-table) below.

## How many agents real systems have

Only figures confirmed from the linked sources:

| System | CPUs | Accelerators |
| --- | --- | --- |
| SoCs in Cohmeleon (Zuckerman and others, MICRO 2021) | 1 to 4 | 7 to 16 |
| NVIDIA DGX A100 server | 2 × 64 cores | 8 GPUs |
| NVIDIA GB200 NVL72 rack | 36 CPUs | 72 GPUs |
| AMD EPYC 9005 | up to 192 cores per socket | |
| Intel Xeon 6 with E-cores | up to 288 cores per socket | |
| Arm CMN-700 coherent mesh (the interconnect's limit) | up to 256 cores per die, 512 per system | |

- **The chart's shape (a few CPUs, up to 16 accelerators) matches SoCs.**
- **Servers have the opposite shape:** hundreds of cores and a handful of accelerators.
  Entry width depends only on the total number of agents, so the growth applies either
  way, but nobody builds 4 CPUs with 64 accelerators.
- **Today's GPUs are not coherence agents with the CPUs.** They do not take part in the
  CPUs' coherence protocol. CXL is the route in: its cache protocol lets a device hold
  coherent copies, and CXL 3.0 allows several such devices below one root port. A
  maximum count was not confirmed.

Sources: [CXL 3.0 overview](https://www.anandtech.com/show/17520),
[CXL 3.0 slides](https://snia.org/sites/default/files/2025-05/SNIA-SDC22-Agarwal-CXL-3.0-Specification.pdf),
[Arm CMN-700](https://www.arm.com/products/silicon-ip-system/corelink-interconnect/cmn-700),
[AMD EPYC 9005](https://www.theregister.com/2024/10/10/amd_epyc_turin/),
[AMD on EPYC 9005 and Xeon 6](https://www.amd.com/en/blogs/2025/another-generation-of-leadership-amd-epyc-9005-vs-intel-xeon-6.html),
[NVIDIA node configurations](https://docs.nvidia.com/reference-architectures/hgx-ai-factory-h100-h200-b200/appendix-node-configurations),
[NVIDIA DGX](https://www.wikipedia.org/wiki/DGX-1).

## Limits to say out loud if asked

- **The chart assumes every region is fully used.** Region, sectored and dual entries
  are divided by 16 lines. If a workload touches 4 lines of each region, their cost per
  line actually tracked is 4 times higher, and line's is unchanged. Slide one's
  workloads are all dense (16 touched lines per touched region), so the assumption
  matches them, but it is the best case for the three region-based designs.
- **The pool's slot is counted as a region entry.** When data is shared, dual splits a
  region into line entries, and each then costs a whole slot (33 to 38 bits) for one
  line, more than a line directory's entry. The
  [sharing result](#not-charted-accelerators-sharing-one-table) below shows what that
  does to misses.
- **So the chart does not hold for every workload.** It is storage arithmetic for dense
  regions held by one agent at a time. It says what each design costs to track a line,
  not how many misses it has.
- **Quarter size sets the dashed line.** At half size the budget is about twice as high
  (12.0, 12.5, 13.0, 14.5 at 1 to 8 accelerators) and sectored is under it at all four
  counts (7.0, 7.9, 9.9, 13.9), though the gap closes from 5.0 bits to 0.6. The curves
  barely change with size; only the dashed line does. So "sectored is over budget"
  is a statement about a quarter-size directory.
- **The 16-accelerator point is calculated.** The model ran 1 to 8.
- **One bit per agent** is the project's simplification, as above.
- **Replacement state is not counted** (tree pseudo-LRU bits), in any design.

## Not charted: average of three workloads

From `average.csv`; the chart of it was dropped. It is here to answer "does the storage
chart show up in simulation?". Misses at quarter size relative to a full-size line
directory at the same accelerator count (1.0 means as good as full size), geometric
mean over the accelerator sweep's three synthetic workloads: each agent reusing its own
data (`partitioned_reuse`), table lookup offload (`sparse_gather`) and the read-mostly
table (`read_shared`). Three seeds, model only.

| Accelerators | 1 | 2 | 4 | 8 |
| --- | ---: | ---: | ---: | ---: |
| Region | 1.00 | 1.00 | 1.00 | 1.01 |
| Dual (pool) | 1.04 | 1.14 | 1.13 | 1.00 |
| Sectored | 1.10 | 1.00 | 1.69 | 2.61 |
| Line | 2.97 | 2.92 | 2.89 | 2.59 |

The geometric mean is the usual way to average ratios across workloads: it stops the
workload with the most misses from dominating.

What to know before quoting it:

- **Sectored's and line's high values come from one workload.** On `partitioned_reuse`
  at 8 accelerators sectored is 17.9 times full size and line 17.4 times; both are 1.00
  on the other two. That workload is the one where the data grows with the
  accelerators.
- **Sectored's rise is the storage chart's result in simulation.** On that workload its
  entries per region needed go 1.28, 1.18, 0.98, 0.78: it stops fitting at 4.
- **Dual's 1.14 and 1.13 are the sharing weakness**: 1.31 and 1.46 on lookup offload,
  and 1.15 on the read-mostly table at 2 accelerators. Its return to 1.00 at 8 is the
  directory outgrowing tables that stay the same size, not dual improving.
- **Quarter size is a choice.** At half size every design but line is within 2% of full
  size, except two-table dual at up to 9%.
- **Three workloads, all synthetic.** The real-lookup embedding table was not run with
  more than one accelerator.

## Not charted: accelerators sharing one table

From `sharing.csv`; the chart of it was dropped. Table lookup offload only, where every
accelerator reads the same 2 MB table and the 8,192 lookups per step are split among the
accelerators. The directory is held at the storage of 16,384 line entries while
accelerators are added; it does not grow. The reference is a full-size line directory.
Total misses per 1,000 accesses:

| Accelerators | 1 | 2 | 4 | 8 |
| --- | ---: | ---: | ---: | ---: |
| Full-size line | 346 | 406 | 452 | 480 |
| Sectored | 346 | 406 | 452 | 480 |
| Region | 347 | 409 | 457 | 487 |
| Dual (pool) | 348 | 498 | 704 | 803 |
| Line | 352 | 527 | 698 | 806 |

- **Two bundles.** Region and sectored sit on the reference. Line and dual climb
  together.
- **Line and dual lose for different reasons.** Line's misses are directory
  replacements (405, 605, 718 per 1,000 with 2, 4, 8 accelerators). The likely reason
  (inferred from the sizes, not traced): it has 16,384 entries for a 32,832-line table; one accelerator's cache holds 16,384 lines,
  so it fits, and two caches hold different lines, so it does not. That is a
  fixed-directory effect. Dual loses because a dual region entry has
  one owner: when a second accelerator reads the region it is split into line entries,
  and the pool has too few slots for a line entry per line (split-replacement misses
  336, 595, 685). That is the sharing effect.
- **The size is a choice here too.** At half this directory size sectored also fails
  (669, 790, 868) and only region holds.
- **The message is about region.** A region entry's sharer bits cover the whole table
  in 2,052 entries whatever the number of readers. The honest summary: dual's region
  entries help while one agent at a time holds a region, and stop helping when several
  accelerators read the same data.
- **Slide one's dual result on this workload is for one accelerator.**

## Likely questions

**Why does region stay cheap with a full bit per agent, when sectored does not?** Its A
bits are shared by 16 lines; sectored keeps A bits for each line.

**Then why not use region everywhere?** It cannot tell which lines of a region an agent
holds, so one agent's write invalidates the other agents' copies of neighbouring lines
(false invalidation). Slide one's embedding chart shows that cost.

**Is the comparison fair to sectored?** It gives sectored its best case (every region
full). With sparser regions sectored's cost per tracked line is higher still.

**Would a cheaper sharer encoding rescue sectored?** It stops the growth. It does not
change the order, because sectored still keeps a sharer field per line. See the worked
example above.

**Why does the pool turn up at 16?** The line entry becomes the wider of the two types
a slot must hold.

**Did you simulate 16 accelerators?** No. The model ran 1 to 8; the chart is the entry
arithmetic, which needs no run.

**Is 4 CPUs with 16 accelerators realistic?** It is the SoC shape: the Cohmeleon paper
builds SoCs with 7 to 16 accelerators and 1 to 4 CPUs.

**What about servers or CXL?** Entry width depends on total agents, so a server with
hundreds of cores has the same growth, and that is why such systems do not store one
bit per agent.

## Check your understanding

1. Going from 8 to 16 accelerators adds 8 agents. Why does a line entry grow by 7 bits,
   not 8?
2. Why is the gap between line and sectored a constant number of bits per line?
3. The budget is 9.25 bits per cached line at 16 accelerators and sectored needs 21.94.
   What share of cached lines can sectored track if every region is full?
4. A dual region entry has no per-agent bits. What does it give up for that, and where
   does the cost show?
5. With a coarse vector of one bit per 4 agents, an agent writes a line two others
   share. Who receives an invalidation?

Answers: (1) the table doubled, so the stored tag lost a bit; (2) sectored saves the
tag, valid and state bits by sharing them across 16 lines, and none of those depend on
the number of agents; (3) 9.25 / 21.94 = 42%; (4) it can name only one holder, so shared
data is split into line entries, which shows in the sharing result; (5) every agent in
the groups that contain the two sharers, up to 8 agents.
