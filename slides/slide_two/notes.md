# Slide two: features (background notes)

Study notes for the three charts in this folder and for the Bloom filter mention. Each
chart has its own section and stands alone, so a chart that is cut from the slide is a
section to skip. If sectored is cut from the talk, chart 2 goes with it: both of its
lines are sectored, so it has no version without. The system, the designs and the
workloads are slide one's; see [slide one's notes](../slide_one/notes.md#the-system).
Every number is from `buffer.csv` or `by-size.csv` beside this file, or from the saved
runs their source columns name.

| Chart | Design | Feature | Measured | Seeds |
| --- | --- | --- | --- | ---: |
| `buffer-lookups.png` | Region | Region buffer | Every directory lookup, full size | 5 |
| `victim-sparse_gather.png` | Sectored | Fewest-lines victim | Total misses against size | 3 |
| `dual-sparse_gather.png` | Dual | Shared pool, owner bypass | Lookups on misses against size | 3 |

All three are model runs on synthetic workloads. The embedding table uses a real lookup
order with a synthetic layout, as on slide one.

## The slide in one minute

Slide one compared the designs plain. This slide shows one improvement to each coarse
design, and each fixes that design's own weak point:

- **Region asks the directory too often.** A small per-agent region buffer lets an agent
  fetch more lines of a region it already has permission for without asking. Directory
  lookups fall by 8%, 40% and 54% on the three workloads. Misses do not change.
- **Sectored falls hard when the directory is too small.** Choosing the entry with the
  fewest cached lines as the victim removes most of the fall (459 to 358 misses per
  1,000 at quarter size).
- **Two-table dual wastes storage when the workload wants a different mix.** One shared
  pool removes the cliff at the smallest size (516 to 357), and owner bypass then takes
  another 45 lookups per 1,000 off at every size.

**Safe message.** "Each coarse design has one cheap fix for its main weakness."

## Two measures that are easy to mix up

- **Lookups on misses** (`directory_demand_lookups`): one for each request a cache sends
  the directory because of a miss. Without a buffer or bypass this equals total misses.
- **Every directory lookup** (`directory_lookups.total`): lookups on misses plus the
  lookups for eviction notices (a cache telling the directory it dropped a line).

The buffer chart plots every lookup. The dual chart plots lookups on misses. The victim
chart plots total misses.

## Chart 1: the region buffer

### What it is

In [region mode](../../docs/protocol.md#region-buffer) a directory entry already names
every agent with permission for the region. The buffer is a small table at each agent
(16 entries, 4 ways) that remembers "I have read permission" or "I have write
permission" for a region. On a later miss in such a region the agent reads the line
straight from memory and skips the directory.

Message sequence, agent a, region G with lines G0 to G3, nobody else using G:

1. a misses on G0. It sends a request, the directory allocates G's entry and grants. a
   installs a tag for G.
2. a misses on G1. Its buffer has G's tag, so it reads G1 from memory. No request, no
   grant, and the directory sees nothing.
3. Another agent b writes a line of G. The directory probes a for the region, which
   invalidates a's lines of G and drops the tag. a's next miss in G goes to the
   directory again.

**Why this is correct.** The tag is kept equal to what the directory entry says about a.
A bypassed miss is one the directory would have answered with a plain grant and no
other action, so skipping it changes nothing the directory needs to know. Memory is
current because a region held for reading has no modified copy, and a region held for
writing can only have lines at its one owner.

This is the region buffer of HSC (Heterogeneous System Coherence, Power and others,
MICRO 2013), one of the project's papers. It is implemented in the model and the RTL.

### The numbers

Full-size directory, 16-entry buffers, per 1,000 accesses, medians of 5 seeds:

| Workload | Every lookup: region | With buffer | Change | On misses: region | With buffer | Total misses |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Table lookup offload | 608.6 | 558.7 | −8% | 346.5 | 296.6 | 346.5 |
| Embedding table | 207.3 | 124.5 | −40% | 130.0 | 47.2 | 130.0 |
| Shared read-mostly table | 194.7 | 90.0 | −54% | 111.8 | 7.0 | 111.8 |

Messages per 1,000 accesses fall too: 2,763 to 2,564, 1,112 to 781, and 864 to 445.

### Why the three workloads differ

- **Read-mostly: the best case.** Every agent reads the whole table. The first miss
  in a region goes to the directory and the other 15 are served by the buffer, so
  lookups on misses fall 16 times (111.8 to 7.0). What is left of "every lookup" (about
  83 per 1,000) is eviction notices, which the buffer does not remove.
- **Embedding table: in between.** Lookups on misses fall from 130.0 to 47.2.
- **Lookup offload: the worst case.** About 50 lookups per 1,000 are saved, and almost
  all of them are the CPUs'. With 1,024-entry buffers lookups on misses fall to 159.3,
  so the limit is the buffer's size, not the idea.

Who the buffer helps, in lookups on misses per 1,000 of that role's own accesses:

| Workload | CPUs: region | CPUs: with buffer | Accelerator: region | Accelerator: with buffer |
| --- | ---: | ---: | ---: | ---: |
| Table lookup offload | 134.1 | 18.1 | 493.8 | 489.8 |
| Embedding table | 147.4 | 33.5 | 111.8 | 61.5 |
| Shared read-mostly table | 121.6 | 7.7 | 67.5 | 4.2 |

- **On lookup offload the buffer speeds the CPUs' work, not the accelerator's
  lookups.** The accelerator's row barely moves. The likely reason (inferred, not
  traced): the CPUs write the table region by region, so a 16-entry buffer covers them,
  while the accelerator jumps at random among 2,052 regions and its tag is rarely there.
- **On the other two it helps both roles.** On the embedding table the accelerator's
  lookups on misses nearly halve.

So the honest caption for the first group of bars is "8% fewer lookups, from the table
setup", and the chart's stronger evidence is the other two groups.

### What it costs

- **Storage.** 1,760 bits for all five agents' buffers, 0.2% of the 753,616-bit
  directory. On this chart those bits sit outside the directory budget. Paying for them
  out of the budget gave the same results on the embedding table.
- **Misses are unchanged.** The buffer removes directory work, not cache misses. It
  still pays the memory read.
- **A side effect.** Bypassed misses do not touch the region entry, so a busy region can
  look idle to the directory's replacement policy.

### Limits

- Region mode only. It does not run with sectored entries.
- Full size only on this chart.
- Region's own weakness, false invalidation, is untouched.

## Chart 2: the fewest-lines victim (sectored)

### What it is

When a sectored table is full and a new region needs an entry, some entry must go, and
every line it covers is invalidated in the caches (the directory must not forget a line
that is still cached). The ordinary choice is the replacement policy's (tree
pseudo-LRU). The [fewest-lines choice](../../docs/protocol.md#region-victim-choice)
picks, among the set's entries, one with the fewest lines that have any sharer.

It follows the region tracker of CGCT (Coarse-Grain Coherence Tracking, Cantin and
others, ISCA 2005), one of the project's papers, which prefers victims with no cached
lines.

### The numbers

Table lookup offload, total misses per 1,000 accesses, medians of 3 seeds. The workload
touches 2,052 regions.

| Directory size | Sectored entries | Sectored | Fewest-lines victim |
| --- | ---: | ---: | ---: |
| 0.35× and above | 2,576 or more | 346.0 | 346.0 |
| 0.25× | 1,808 | 459.3 | 358.2 |
| 0.18× | 1,328 | 560.1 | 376.7 |
| 0.125× | 928 | 588.3 | 412.1 |

### Why it works

Nothing happens until the table has fewer entries than the workload has regions (below
0.35×). After that both versions evict the same number of entries. What changes is how
much each eviction costs:

| Directory size | Entries evicted per 1,000 accesses | Lines invalidated per eviction: sectored | Fewest-lines |
| --- | ---: | ---: | ---: |
| 0.25× | 66 | 6.2 | 1.4 |
| 0.18× | 197 | 2.7 | 1.1 |
| 0.125× | 307 | 1.8 | 1.1 |

Each invalidated line is one the accelerator is likely to fetch again, so fewer
invalidated lines means fewer later misses. At quarter size, replacement misses fall
from 348.5 to 85.1 per 1,000.

### Other workloads (not charted)

- **Read-mostly table:** no difference. It touches 768 regions, and sectored has at
  least 928 entries at every size, so nothing is evicted.
- **Synthetic Zipf embedding table** (not slide one's): 102.5 to 98.1 at 0.25×, 109.6 to
  103.8 at 0.18×, 114.0 to 113.2 at 0.125×. A smaller gain.

### Limits

- Model only. The RTL rejects this option.
- It needs a line count per entry. A sectored entry already has it (its sharer masks),
  so no extra storage is needed, but the victim logic must compare counts.
- It does not stop the evictions. Below 0.35× sectored still has too few entries, and
  the storage chart on slide three says why its entries are so wide.
- It is rejected together with dual's owner bypass: with bypass the directory does not
  know every line the owner holds, so the count would be wrong.
- Slide one's sectored curve uses the ordinary victim choice.

## Chart 3: dual with two tables, a shared pool, and owner bypass

### The three designs

- **Two tables.** A line table and a region table, each with a fixed share of the
  storage.
- **[Shared pool](../../docs/protocol.md#shared-pool).** One table whose slots hold
  either a line entry or a region entry, so the mix follows the workload. This is slide
  one's "Dual". It follows MGD (Multi-Grain Directory, Zebchuk and others, MICRO 2013),
  one of the project's papers.
- **Pool with [owner bypass](../../docs/protocol.md#owner-bypass) and
  [resync](../../docs/protocol.md#resync-at-revocation).** A dual region entry has one
  owner. With bypass, the owner fetches further lines of its own region straight from
  memory, as with the region buffer. Each agent has a 16-entry bypass table.

### The numbers

Table lookup offload, lookups on misses per 1,000 accesses, medians of 3 seeds:

| Directory size | 2× | 1× | 0.71× | 0.5× | 0.35× | 0.25× | 0.18× | 0.125× |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Two tables | 346.0 | 346.1 | 346.7 | 349.3 | 352.2 | 356.0 | 358.2 | 515.7 |
| Shared pool | 346.0 | 346.0 | 346.2 | 347.7 | 350.4 | 352.7 | 354.4 | 357.3 |
| Pool + bypass | 300.4 | 300.4 | 300.7 | 302.5 | 305.5 | 307.3 | 308.5 | 312.9 |

For the first two rows these are also the total misses, since every miss asks the
directory. With bypass, total misses are 346.0 to 358.8, within 1.5 of the plain pool
at every size.

### Why two tables spike at the smallest size

The region table runs out of entries, and the line table cannot lend it any.

| Directory size | Region table entries | Regions the workload uses | Region entries evicted per 1,000 accesses |
| --- | ---: | ---: | ---: |
| 0.18× | 2,144 | 2,052 | 0 |
| 0.125× | 1,472 | 2,052 | 147 |

1. The accelerator misses on a line in a region that has no entry.
2. The region table is full, so another region's entry is evicted.
3. The directory must not forget lines that are still cached, so it invalidates every
   line the owner holds from the evicted region, up to 16.
4. The lookups are random, so those lines are soon wanted again. Each is a new miss.

At the same storage the pool has 2,944 slots that can hold either type: enough for all
2,052 regions with about 900 left for line entries. So it stays at 357.

It is a cliff and not a slope because a table either has an entry for every region in
use or keeps evicting ones that are in use.

### What the bypass saves, and for whom

At full size it serves 45.6 misses per 1,000 accesses without a directory lookup.
Almost all of them are the CPUs':

| Lookups on misses per 1,000 of that role's accesses | Pool | Pool + bypass |
| --- | ---: | ---: |
| CPUs | 134.1 | 28.1 |
| Accelerator | 492.9 | 489.3 |

The likely reason (inferred from the counts, not traced): the CPUs write the table in
order during setup, so a CPU owns each region and fills its other 15 lines by bypass
(32,768 table lines less one first miss for each of 2,052 regions is 30,716, close to
the 32,266 bypassed misses per run). The
accelerator's random lookups mostly land in regions it does not own. So on this workload
the bypass speeds the setup, not the lookups.

Messages fall with the lookups: 2,798 to 2,617 per 1,000 at full size.

### What the bypass costs

- **Storage, paid from the budget.** One more bit in every pool slot (the bypass state,
  33 to 34 bits) and 1,680 bits of agent tables. The pool shrinks from 22,832 to 22,112
  slots at full size and from 2,944 to 2,832 at the smallest.
- **Wasted probes.** With bypass the directory does not know which lines the owner
  holds, so when another agent asks for a line it may probe the owner for nothing. With
  the resync, the first such probe brings back the exact set of lines the owner holds
  and the entry is exact again. That leaves 2.0 wasted probes per 1,000 accesses.

### Other workloads and forms (not charted)

- **Two tables with bypass** has the same cliff: 477.2 at the smallest size.
- **Read-mostly table**, pool against pool with bypass at full size: 110.9 to 96.5.
- **Synthetic Zipf embedding table** (not slide one's): 96.0 to 71.3.
- On the read-mostly table the pool is slightly worse than two tables at the two
  smallest sizes (122.3 against 117.7 at 0.125×). The pool is not better everywhere.

### Limits

- One workload on the chart.
- The chart's pool has no lazy merge; slide four's synthesized pool does.
- Dual's result here is for one accelerator. With several accelerators reading the
  same table dual falls behind region
  ([slide three's notes](../slide_three/notes.md#not-charted-accelerators-sharing-one-table)).
- Lookups on misses is directory work, not time. The bypass still reads memory.

## How the features combine

| Feature | Design | In the RTL | Does not combine with |
| --- | --- | --- | --- |
| Region buffer | Region | Yes | Sectored entries |
| Fewest-lines victim | Sectored, dual | No, model only | Dual's owner bypass |
| Owner bypass with resync | Dual | Yes | Fewest-lines victim |
| Bloom filter (below) | Dual with bypass | No, model only | |

The buffer and the bypass are the same idea in two designs: a small per-agent table of
regions the agent may fetch from without a directory lookup.

## Likely questions

**Why does the buffer not reduce misses?** It only removes the request to the
directory. The line still has to come from memory.

**Is skipping the directory safe?** Yes, for both the buffer and the bypass: the agent
skips only when the directory entry already says it may have the line, and any other
agent's access to the region goes through the directory, which revokes the permission
first.

**Why not make the buffer bigger?** It helps on random lookups (296.6 to 159.3 with
1,024 entries) and does nothing on the read-mostly table (7.0 either way).

**Why does sectored need a smarter victim and region does not?** A region entry is
small, so region has several times more entries than the workload has regions and never
evicts here. Sectored entries are wide, so there are few of them.

**Why does the pool not help at larger sizes?** At 0.18× and above both tables are big
enough for this workload, so the fixed split costs almost nothing.

**Does the buffer help the accelerator?** On the embedding and read-mostly tables, yes.
On lookup offload, barely (493.8 to 489.8); there it helps the CPUs' table setup.

**Does bypass help the accelerator?** Barely on this workload (492.9 to 489.3). It helps
whoever owns whole regions, which here is the CPUs during setup.

**What happens to dual with more accelerators?** When several accelerators read the
same table, regions are split into line entries and the pool runs out of slots. The
numbers are in
[slide three's notes](../slide_three/notes.md#not-charted-accelerators-sharing-one-table).

## Check your understanding

1. On the read-mostly table the buffer cuts lookups on misses 16 times. Where does 16
   come from?
2. Both sectored versions evict 66 entries per 1,000 accesses at quarter size. Why do
   their miss counts differ by 100?
3. Two-table dual at 0.125× has 1,888 line entries under little pressure and 1,472
   region entries that are not enough. What does the pool do differently?
4. Why does evicting one region entry hurt more than evicting one line entry?
5. Why must the directory resync (or probe) when a second agent touches a bypassed
   region?

Answers: (1) 16 lines per region: one miss asks the directory, the other 15 use the
tag; (2) the fewest-lines choice invalidates 1.4 lines per eviction against 6.2; (3) a
slot can hold either type, so storage goes where the workload needs it; (4) it
invalidates up to 16 cached lines, each a likely later miss; (5) the owner fetched lines
the directory never saw, so the entry no longer says which lines the owner holds.

## Bloom filter for wasted probes (spoken mention, no chart)

This is the follow-up to the professor's suggestion to look at a Bloom filter. It is
not charted. Mention it in one or two sentences.

**What to say.** "We also tried a Bloom filter to cut the wasted probes that owner
bypass causes. It helps where regions mix several agents' private data, cutting wasted
probes from 90 to 11 per 1,000 accesses, but only with tens of thousands of bits per
agent. A one-bit resync did better, down to 4, and costs no extra storage."

### Background, in order

1. **Owner bypass.** In dual mode a region entry has one owner. With
   [owner bypass](../../docs/protocol.md#owner-bypass) the owner may fetch other lines
   of its own region straight from memory without asking the directory, as HSC's region
   buffer does. This saves directory lookups.
2. **The cost.** The directory no longer knows which lines of the region the owner
   holds. When another agent asks for a line in that region, the directory must probe
   the owner in case it has that line. If the owner does not have it, the probe was
   wasted. The model counts these as `bypass_stale_probes`. Once the owner's permission
   is revoked, every further line another agent touches in that region costs another
   such probe.
3. **The Bloom filter.** The directory keeps one
   [filter per agent](../../docs/protocol.md#bypassed-line-filter): m bits, 2 hash
   functions, over line numbers. Each bypass fetch sets that line's bits. Before probing
   the owner, the directory tests the filter. If any of the line's bits is clear, the
   owner cannot hold it and the probe is skipped. A Bloom filter never gives a false
   "absent", so skipping is safe; a false "maybe present" just sends the probe that
   would have been sent anyway.
4. **The resync.** With the [resync](../../docs/protocol.md#resync-at-revocation), the
   first probe that revokes the owner's permission also brings back the exact set of
   lines the owner holds. The region entry is exact again and no later probe is wasted.

### Numbers

Model only, synthetic traces, two-table dual, medians over 5 seeds, at 1× unless noted.
The filter's bits are added on top of the storage budget in these rows.

Wasted probes per 1,000 accesses:

| Workload | Bypass alone | Filter, 2,048 bits | Filter, 8,192 bits | Filter, 32,768 bits | Resync |
| --- | ---: | ---: | ---: | ---: | ---: |
| `bulk_shared` | 90.3 | 63.9 | 33.2 | 10.9 | 3.7 |
| Table lookup offload | 108.2 | 107.9 | 102.9 | 84.5 | 2.0 |
| Table lookup offload, 0.5× | 340.4 | 340.2 | 330.2 | 297.7 | 2.0 |
| Shared read-mostly table | 6.4 | 6.4 | 6.4 | 6.4 | 0.0 |

Total misses per 1,000 accesses, with plain dual (no bypass) for reference:

| Workload | Plain dual | Bypass alone | Filter, 8,192 bits | Filter, 32,768 bits | Resync |
| --- | ---: | ---: | ---: | ---: | ---: |
| `bulk_shared` | 73.6 | 118.7 | 90.2 | 79.0 | 77.3 |
| Table lookup offload | 346.2 | 348.3 | 348.3 | 347.8 | 346.2 |
| Table lookup offload, 0.5× | 349.3 | 368.4 | 368.2 | 368.1 | 349.3 |
| Shared read-mostly table | 110.9 | 110.9 | 110.9 | 110.9 | 110.9 |

`bulk_shared` is not on the slides. Each agent works through its own private array, with
the agents' arrays interleaved so that one region holds several agents' lines, and all
of them occasionally touch a small shared buffer. It is the case the filter suits: many
regions with a second agent asking for lines the owner never fetched.

### What the numbers say

- **The filter works where it has room.** On `bulk_shared` it cuts wasted probes by 29%,
  63% and 88% at the three sizes, and misses fall with them (118.7 to 79.0). Why a
  wasted probe turns into a miss on this workload was not traced, so give the numbers
  and not a mechanism.
- **It does little on random lookups.** On table lookup offload the largest filter
  removes 22% of the wasted probes and the smaller two almost none. Misses and lookups
  do not move.
- **It is expensive.** The cost is m bits for each of the 5 agents: 10,240, 40,960 and
  163,840 bits, which is 1.4%, 5.4% and 21.7% of the whole 1× directory. When the 8,192-bit
  filter is paid for by shrinking the tables, wasted probes on table lookup offload get
  worse, not better (126.0 against 109.3).
- **The resync beats it everywhere.** It leaves 0 to 4 wasted probes per 1,000 and
  brings misses back to plain dual's on lookup offload. It needs no filter: the bypass
  state in a region entry is 1 bit with the resync and 2 without. Its cost is a probe
  reply that carries which lines the owner holds.
- **Neither fully repairs bypass on `bulk_shared`.** Plain dual has 73.6 misses per
  1,000; the best bypass variant has 77.3.

### Why the filter fills up on random lookups

An estimate, not a measured result. A Bloom filter with m bits and 2 hashes that holds n
lines answers "maybe present" for an absent line with probability about
(1 − e^(−2n/m))². The accelerator's bypass fetches keep adding lines, and a filter is
only cleared when its agent owns no bypass region at all, which rarely happens while the
accelerator is working through a table. With about 32,768 lines in a 32,768-bit filter
that probability is about 75%, so the filter can skip only about a quarter of the wasted
probes. The measured 22% fits. With 8,192 bits the filter is almost entirely set.

On `bulk_shared` the filter evidently stays sparse enough to be useful; how many lines
it holds there was not measured.

### Limits

- Model only. The RTL implements the resync but not this filter.
- Measured on two-table dual. The pool was run with bypass and the resync (chart 3),
  not with this filter.
- A standard Bloom filter cannot remove one line, which is why it can only be cleared
  whole. A counting Bloom filter can; we did not try it for this filter.

### If asked "why not a bigger filter?"

At 32,768 bits per agent the filter is already a fifth of the directory, and the resync
does better with one bit per region entry. The filter spends storage to guess what the
owner holds; the resync asks the owner once and then knows.
