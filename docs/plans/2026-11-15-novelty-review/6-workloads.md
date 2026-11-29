# Better CPU-accelerator workloads for the directory-granularity comparison

Labels: **[S]** = stated in a web search result I read this session (summary or snippet level; I did not read full papers); **[R]** = recalled from memory, unchecked; **[I]** = my inference or prediction (nothing was simulated). Repository facts cite files read: diagnosis.md, workloads/generators/README.md, docs/trace-format.md, docs/protocol.md (software mode), novelty/synthesis.md.

## 0. What the diagnosis demands

diagnosis.md shows that misses are mostly own-cache evictions (e.g. handoff 4,992 of 5,120 lookups), identical in every mode. Coherence-induced misses are small except in flag_queue and read_shared. Five of nine workloads have a seed that changes only values. Generators also emit only traces that are valid under software HANDOFFs (README, "Generation fails if..."), so software never loses by construction. The suite should therefore be built on four rules.

1. **Directory reach, not cache capacity, must be the binding limit.** Each agent's reused private set P should satisfy 0.5C <= P <= 0.9C (C = cache lines), repeated over many passes, so that without directory pressure the passes are hits. The total tracked set T = sum of P over agents should exceed a small directory's reach: line entries L = 0.25T..1.0T, region entries E with E x R covering T only if the data is dense in regions. A directory eviction back-invalidates cached lines (MGD section 3.2.3, in synthesis.md), so extra misses in later passes are attributable to the directory. This is the MGD method of shrinking the directory until private-cache misses rise (synthesis.md experiment 2, [read] there). The headline config has 4 x 4096-line CPU caches and one 16384-line accelerator cache, so T is about 32.8K lines. Sweep L over {0.25, 0.5, 1.0} x T.
2. **Sharing must recur.** The same shared lines or regions change writers many times (hundreds of rounds), not once per buffer.
3. **Some traces must be invalid under exact-range software handoffs.** Add a generator option `handoff_scope` = `exact` or `conservative`. With `conservative`, software-mode HANDOFFs cover the whole shared structure (or the whole buffer) because the real software cannot know which lines changed. Hardware modes ignore HANDOFFs, so the same trace serves all four modes, and the software column then pays for realistic maintenance. Caveat [I]: protocol.md rejects a handoff when the consumer holds a dirty line in the range, so a whole-structure handoff needs the consumer's own writes to be outside the range or already published by a prior reverse handoff. Structure the layout so writers' data are disjoint from the handed-off structure, or emit reverse handoffs first.
4. **Seeds must move addresses.** Every workload takes the seed for: the base offset of each buffer (random, sub-region, so alignment to R varies), the permutation of which agent gets which slice, hot-set membership, and graph or queue structure. Values are secondary. Validate with the manifest's `lines_touched_by_agent` varying across seeds.

Region size pairing: sweep R in {4, 16, 64}. Items below state which R each workload is sensitive to.

## 1. Ranked table

Rank = expected power to separate the four modes, then realism. "Winner" is my prediction [I] for hardware modes at a small directory (L = 0.25-0.5 T) unless noted. "HW needed?" asks whether exact-range software handoffs are infeasible, so software must use conservative flushes or polling.

| # | Workload | Source | Stresses | Sharing pattern | Expected winner | HW coherence needed? |
|---|---|---|---|---|---|---|
| 1 | `partitioned_reuse` | MGD-style private-block reuse method [read in synthesis.md]; Chai data-partitioning class [S] | all agents; directory reach | large private shards, repeated passes, few shared lines (counters, locks) | dual (region close; line loses at small L) | Modest: the shared lines (reduction, locks) are data-dependent |
| 2 | `embed_zipf` (DLRM / RAG index) | embedding skew: a few entries accessed up to 10,000x more than others [S, FAE arXiv 2103.00686]; power-law locality, GPU caches hot embeddings, CPU parameter server holds the full tables [S, arXiv 2210.08804] | accelerator gather; CPU updates | irregular read gather, sparse writes to hot rows | line; dual if split favors lines | Yes |
| 3 | `taskq_steal` | Chai task-queue and fine-grain task partitioning benchmarks [S: fine-grain partitioning in Chai; specific TQ benchmark names R] | both | fetch-add head counter, task descriptors, payload | line (control and payload apart); dual | Yes |
| 4 | `graph_hybrid` | CPU-GPU BFS/SSSP in Chai and Rodinia [R]; coherent interconnects enable fine-grained cooperation on shared mutable structures [S, hash-join paper] | both | CPU for small frontiers, accelerator for large ones, shared visited/level arrays | line; dual | Yes |
| 5 | `kv_offload` | KV cache offload to CPU memory over coherent NVLink-C2C [S, NVIDIA developer blog; arXiv 2411.02814]; paged KV fragments into small non-contiguous blocks [S, SuperInfer, MLSys 2026] | accelerator streams CPU-resident KV; CPU appends | producer-consumer plus append, scattered pages | region or dual (pages >= R); software ties | Partly: software works if handoff ranges are exact |
| 6 | `net_ring` | DPDK-style descriptor rings: a ring is a cache miss because one core writes data another reads, head/tail on separate lines to avoid ping-pong [S, DPDK list and blog, anecdotal] | CPU consumers, accelerator/NIC producer | head/tail control lines, descriptors, recycled payload buffers | dual (control lines + bulk payload); line second | Yes (polling the tail) |
| 7 | `stream_join` | coupled CPU-GPU hash joins; shared vs separate hash table is a core tradeoff [S, arXiv 1307.1955]; sharing a hash table needs coherence [S, Utah-hosted paper] | CPU build, accelerator probe, interleaved | random-bucket inserts and random probes of one table | line | Yes |
| 8 | `frame_pipeline` | video/compression pipelines, Chai coarse-grain task partitioning [S for the pattern, benchmark names R] | both | recycled K-buffer pool, bulk handoffs | software ~ region; line pays reach | No (control: software should win or tie) |

Optional ninth, `moe_dispatch` [I]: a CPU router writes per-expert token buffers with seeded skewed counts, accelerators read their expert's buffer and write results, the CPU gathers. Exact handoffs are known after routing, so software ties region. It adds little over #8; skip unless the suite needs more accelerators.

## 2. Generator sketches

All sketches use the headline-style config (4 CPUs, 1+ accelerators, R in {4,16,64}) unless noted. "Pass" = a full sweep of a private set. Counters named from docs/metrics.md terms in diagnosis.md: coherence invalidations (CI), false invalidations (FI, region/dual only), downgrades (DG), directory evictions (DE), lookups (LK).

### W1 `partitioned_reuse`

- **Agents and roles.** Every agent (CPUs and accelerators alike) owns a private shard of P lines, with P = 0.6-0.8 C of its own cache. Each agent reads then read-modify-writes its shard for N_pass = 20-50 passes. Pass order is a seeded permutation within the shard.
- **Layout.** Shards are laid out in one of three modes, selected by a parameter: `contiguous` (agent shards each start on a region boundary), `interleave k` (existing bulk_shared mechanism, k in {1,4,16,64} lines), and `misaligned` (seed-chosen base offsets so regions straddle two agents). A small shared area of S = 8-64 lines (counters, a lock line, a reduction buffer) sits in separate regions in one variant and in the same regions as the shards in another.
- **Shared phase.** Every pass ends with a round in which each agent updates a seeded subset of the S shared lines (read-modify-write, a counter bump), then a reducer agent (rotating) reads all S lines. This is the recurring sharing.
- **Software trace.** Handoff of each shared line, agent to reducer, then reducer back to the next writer, per round. Exact ranges are easy here, so software is cheap and flushes only S lines. Software loses only through capacity, not coherence; report it as a floor.
- **Expected counters [I].** Line mode at L = 0.25-0.5T: DE high, because T exceeds reach, and each DE back-invalidates a cached private line, giving capacity-style re-misses every pass (CI small, DE large). Region mode: DE low (one entry covers R lines) when contiguous; with `interleave` > R, regions hold several agents' lines and FI appears. Dual: shards live in region entries, S lines split into line entries, DE low and FI low. This is the one workload designed so the three modes differ mainly by DE-induced misses, which mode-compare could not show.
- **Seeds.** Shard base offsets, S line positions, which agents update which shared lines, pass permutations.

### W2 `embed_zipf`

- **Agents.** Accelerator(s) do batched gathers; CPUs apply sparse updates (online learning / index ingest) and read results.
- **Layout.** Table of M rows (1 row = 1 or 2 lines), M x lines/row about 1.5-4 x accelerator cache so cold rows miss, but a hot set H (1-5% of rows) fits the cache. Row-to-address placement is a seeded random permutation, so hot lines scatter across regions (this matters: it is what makes region tracking false-invalidate).
- **Phases.** Per step: the accelerator gathers B rows with Zipf(s) popularity (s in {0.8, 1.0, 1.2}); CPU j updates u rows (also Zipf-drawn, so updates hit hot rows); CPUs read the output buffer.
- **Software trace.** Updates are data-dependent and arrive between gathers. Exact (`exact`) variant: one HANDOFF per updated row (best case). `conservative` variant: the CPU hands the whole table range to the accelerator every step, so the accelerator invalidates its entire cached table; the accelerator loses its hot-set reuse every step. Report both; the gap is the cost of not knowing which rows changed.
- **Expected counters [I].** Line: CI ~ number of updated hot rows that were cached; DE small if table lines are mostly cold and transient. Region: each hot-row update invalidates the whole region in the accelerator, so FI >> CI and hot-set reuse collapses; R=4 hurts less than R=64. Dual: hot rows in line entries (they split on sharing), cold rows stay region-tracked. Software conservative: invalidations = cache contents every step, so the highest miss count.
- **Seeds.** Row permutation, Zipf draws, update targets, base offset.

### W3 `taskq_steal`

- **Agents.** All agents are workers. A shared queue has `head` (fetch-add by every worker; one line), `tail`, and N task descriptors (1 line each). Task payloads are in per-task buffers of 1-8 lines (seeded sizes).
- **Phases.** A producer CPU appends batches of tasks and payloads. Workers claim tasks by a fetch-add emulated as READ then WRITE on the head line (serialized trace; this is the sharing, not a race), read the descriptor, process the payload (read, then write results), and mark done. Which worker gets which task is a seeded weighted choice (accelerators claim big payloads more often).
- **Layout.** Variant A: head/tail and descriptors in the same regions as payloads. Variant B: control in its own aligned allocation (existing `separate_control` idea).
- **Software trace.** The consumer of a task cannot know in advance who claimed it. `exact`: one HANDOFF per claimed task (it models an idealized scheduler that publishes assignments). `conservative`: before each claim a worker invalidates the queue control lines and its payload buffer ranges (poll model): a HANDOFF from the previous claimer over the head line, plus the descriptor array range.
- **Expected counters [I].** Head line bounces on every claim: DG and CI dominate in all hardware modes; FI in Variant A region mode large (payload regions invalidated when the control line moves); Variant B region mode far lower. Dual with Variant A: control lines split out as line entries while payload stays region-tracked, which is the case dual is built for.
- **Seeds.** Task sizes, claim order, payload placement.

### W4 `graph_hybrid`

- **Agents.** CPUs run small frontiers, accelerators run large ones; switch threshold on frontier size (direction-optimizing style [R]).
- **Input.** A seeded RMAT / Barabasi-Albert generator with V = 100K-200K vertices (not the pinned 5242-vertex file, which fits in a few hundred lines per README). Different seeds give different graphs, so addresses vary.
- **Layout.** CSR row pointers, column indices (read-mostly, written once by CPUs), `level`/`visited` array (shared, data-dependent writes), per-agent frontier queues.
- **Phases.** Each level: the owner of the frontier reads its adjacent column ranges (contiguous runs, region-friendly), checks and writes `level[v]` for each neighbor (irregular scatter, line-granular sharing between CPU and accelerator when both touch the same level-array line).
- **Software trace.** `exact`: HANDOFF the specific level lines written (possible only after the level finishes). `conservative`: handoff the whole level array to the next-level agent at each switch. Between switches the agent keeps its stale copy of unrelated lines, which is fine.
- **Expected counters [I].** `level` array lines shared by writers from both sides: CI and DG at line granularity; region mode FI where a region of the level array holds vertices handled by different agents; reach pressure from the CSR arrays (only DE matters for hot arrays if repeated over multiple BFS roots; run 4-8 roots to create reuse).
- **Seeds.** Graph, roots, vertex relabeling.

### W5 `kv_offload`

- **Agents.** CPU holds the KV cache and weights (offloaded); accelerator reads KV and weights through the coherent link. CPUs append the new token's K/V each step. Prefill and decode are separate phases: prefill = CPU or accelerator writes S_p tokens' KV in bulk (sequential), decode = per-step stream of the whole context.
- **Layout.** Paged KV: pages of p tokens (p x kv_bytes = 0.5R..4R lines, a parameter), page-to-address mapping is a seeded permutation, as with a paged allocator; multiple concurrent sequences with different lengths (seeded). Weights streamed read-only (large, one pass per step: a capacity-miss generator, keep it small relative to KV or omit).
- **Phases.** Per decode step t: the accelerator reads all pages of the active sequences (the reused set, 0.6-0.9 C, so reuse across steps if the directory does not evict), then the CPU writes the new token's K/V lines (one or two lines per sequence per step) in the sequence's last page, then HANDOFF to the accelerator.
- **Software trace.** Appends are predictable: HANDOFF exactly the 1-2 new lines (`exact` is realistic here). Software ties or beats hardware if the last page's lines are the only shared ones. Variant `conservative`: handoff the whole last page. This workload honestly shows software competitive.
- **Expected counters [I].** Line: reuse of KV lines depends on L; at L < reach the accelerator's KV lines get DE'd every step. Region: P pages cover T with E ~ T/R entries, so DE low; the CPU append invalidates the last page region (FI for the other lines in that page region held by the accelerator), small because only one region per sequence per step. Dual: region entries for old pages, line splits for the hot last page.
- **Seeds.** Page permutation, sequence lengths, step-order.

### W6 `net_ring`

- **Agents.** The accelerator (NIC/SmartNIC-like) produces packets into per-queue rings (RSS-style, one ring per CPU); each CPU consumes its ring and may write a reply or per-flow state.
- **Layout.** Ring of D descriptors (1/4 line each: 4 per line), head/tail on separate lines in variant B and in the descriptor region in variant A; payload buffers from a recycled pool of Q buffers (LIFO mempool [R], so recently freed buffers are reused: recurring sharing). Packet sizes 1-24 lines, seeded. Flow state table (per-flow counters, Zipf popularity) updated by CPUs, which creates CPU-CPU sharing among flows hashed to different queues.
- **Phases.** Producer writes payload and descriptor, then updates tail; consumer polls tail (reads the tail line), reads descriptors, reads payload (small prefix, e.g. header, 1-2 lines of a larger buffer), updates head and flow state; buffer returns to the pool (the producer reuses it, so the consumer's cached copy goes stale).
- **Software trace.** Polling is the issue: to see new descriptors the consumer must invalidate the tail/descriptor lines each poll. Emit a HANDOFF producer->consumer over the tail line and unconsumed descriptors at every poll (`conservative`), or per batch (`exact`, an optimistic doorbell model). Buffer reuse needs a return HANDOFF (consumer->producer) over each recycled buffer, which also flushes the consumer's dirty header edits.
- **Expected counters [I].** Control lines: high DG/CI in all hardware modes. Variant A region mode: FI on payload lines in regions with a control line. Variant B region mode: few FI. Dual: best in A, since only control lines split. Software: many flush/invalidate operations per poll. The header-only reads of a big payload also show that line mode tracks only touched lines while region mode and software buffer-level handoffs cover untouched lines (waste).
- **Seeds.** Packet sizes, flow hashing, pool reuse order.

### W7 `stream_join`

- **Agents.** CPUs insert tuples into a shared hash table (bucket array + chained entries); the accelerator probes it with a stream of probe keys, interleaved with inserts (a streaming join, or online index update). The table size is about 1-2 x accelerator cache.
- **Layout.** B buckets (1 line each) as an array; overflow chain entries in a per-CPU bump allocator (region-friendly bulk writes, scattered addresses read later). Hash is a seeded function, so bucket-to-line mapping changes per seed.
- **Phases.** Alternating: CPUs insert k tuples, accelerator probes m keys (hit the buckets just written with probability controlled by a parameter `match_rate`). Probe keys follow Zipf(s) over keys so hot buckets get reused.
- **Software trace.** `exact` would need a HANDOFF of exactly the written buckets, which is data-dependent but the CPU does know what it wrote: possible, costly (many tiny handoffs). `conservative`: hand the whole bucket array to the accelerator before each probe batch, invalidating its cached copy of the table; this loses the probe-side reuse.
- **Expected counters [I].** Line: CI ~ inserted buckets that the accelerator cached; region: FI high because buckets are uniformly scattered, so every region holds lines written by CPUs and cached by the accelerator; dual splits touched regions, so DE rises with the split table pressure. A random-write sharing workload where line wins clearly.
- **Seeds.** Hash seed, key stream, insertion order.

### W8 `frame_pipeline`

- **Agents.** CPU produces frames (decode/ingest), accelerator transforms (e.g. filter or compress) frame i, CPU consumes output i-1.
- **Layout.** A pool of K = 3-8 frame buffers of F lines each (F x K ~ 0.7-1.2 x accelerator cache), recycled round-robin across 50-200 frames, so every buffer is rewritten and re-read repeatedly. Output buffers likewise. Buffer base offsets are seeded, misaligned by a sub-region shift.
- **Software trace.** Bulk exact-range HANDOFFs per frame (CPU->acc over the input buffer, acc->CPU over the output): cheap, predictable; this is software's best case. Control for the suite: if software does not tie or beat the hardware modes here, something is wrong.
- **Expected counters [I].** Line mode needs F x K entries to retain frame lines, so DE is large when reach < footprint; region needs F x K / R; dual follows region. Coherence invalidations small (writer rewrites a buffer the other agent cached: one pass each). Winner by DE: region/dual; software wins overall only if its handoff cost is below hardware's bulk invalidation traffic.
- **Seeds.** Buffer offsets and order, frame-to-buffer assignment.

## 3. Which tracking wins where (summary of predictions [I])

- **Line:** fine, irregular, data-dependent sharing (W2, W3, W4, W7), but only when L >= reach of the hot shared set.
- **Region:** large private or bulk-handoff data with R aligned to the data (W1 contiguous, W5, W8), and it needs no line entries for cold data. It loses on W2, W3-A, W6-A, W7 by FI.
- **Dual:** private-dominated data with a few shared lines in the same address range (W1 with S in shared regions, W3-A, W6-A). Its weak point, from MGD's storage argument [read in synthesis.md, section 5.6], is the fixed split of the two tables: sweep it at 25/50/75% (synthesis experiment 1).
- **Software:** coarse, predictable handoffs (W5 exact, W8, W1 exact). It needs hardware coherence in W2, W3, W4, W6, W7 only through `conservative` polling or whole-structure flushes.
- **Expect no single mode to win everything.** A suite where line beats the others only on W2/W3/W4/W7, region only on W8/W5, and dual only on W1/W3-A/W6-A would be a result: it shows what each granularity is for.

## 4. Sizing recipe

| Parameter | Value |
| --- | --- |
| Agents | 4 CPUs + 1-2 accelerators (and a 2+1 variant for speed) |
| Caches | CPU 512-4096 lines, accelerator 4x the CPU cache; keep the headline ratio |
| Per-agent reused set P | 0.6-0.8 of own cache (W1, W5, W8); hot set < cache and total table > cache (W2, W7) |
| Line table L | 0.25, 0.5, 1.0 x total cached lines T |
| Region table E | equal-bits to L; also E x R >= T/2 variant |
| Dual split | 25/50/75 percent |
| R | 4, 16, 64 lines |
| Passes/rounds | >= 20 passes for W1; >= 200 steps for W2-W7 |
| Records | 0.5-1.5M per trace (as headline) |
| Seeds | 5-10; check that `lines_touched_by_agent` spread is nonzero |

Report per workload: total misses split by cause (cold/capacity, coherence true sharing, false invalidation, directory eviction), as synthesis.md experiment 0 proposes. A cause-split table would show the difference in a way raw lookups cannot.

## 5. Current generators: keep, change, drop

| Current | Decision | Reason |
| --- | --- | --- |
| `bulk_shared` | Change into `partitioned_reuse` (W1) | Same idea (private arrays + interleave + shared lines) but needs passes, P <= 0.8C, recurring shared rounds, seeded offsets |
| `sparse_gather` | Change into `embed_zipf` (W2) | README says lookups are uniform, not skewed; add Zipf, hot-row updates, scattered row permutation |
| `llm_decode` | Change into `kv_offload` (W5) | Today the KV cache is private to the accelerator (README), so there is no sharing; put it in CPU memory with CPU appends and paged placement |
| `flag_queue` | Change into `taskq_steal` (W3) and `net_ring` (W6) | It has the largest coherence share today; keep the ring mechanics, add recycled buffers, claims, control/payload layout variants. Keep `separate_control` |
| `bfs` | Change into `graph_hybrid` (W4) | The pinned input is a few hundred lines; use a seeded synthetic graph, and drop the pinned file as the headline input (keep it for tests) |
| `handoff`, `gemm` | Merge into `frame_pipeline` (W8) as a software-favoring control; keep `gemm` only as a tiny test | Both fit in cache or are single pass; the seed changes only values |
| `read_shared` | Keep as a small control; change to a few passes over a cache-fitting set with recurring updates | It is one of the two workloads that separated modes; its reach effect (778 vs 120 lookups, synthesis row 10) is what the suite should capture on purpose |
| `spmv` | Drop from comparisons (keep as a verification test) | Matrix is a few hundred lines |
| `random` | Keep for verification only | Already labeled a stress test |
| New | `stream_join` (W7) | No current equivalent: random-bucket write sharing |

New generator-level features (shared by all): the `handoff_scope` option, seeded base offsets, Zipf and permutation helpers in `dgtrace.py`, and a manifest field naming the reach ratio (T / L) so results can be binned.

## 6. Source notes (all [S] unless stated, summary-level)

- Chai (ISPASS 2017): 14 benchmarks covering data partitioning, fine-grain task partitioning and coarse-grain task partitioning, claimed to fill the gap left by Hetero-Mark's single data-partitioning benchmark. chai-benchmarks.github.io/assets/ispass17.pdf.
- Hetero-Mark (Sun et al., IISWC 2016): CPU-GPU collaborative suite with seven collaborative programming patterns.
- DLRM skew: arXiv 2103.00686 (FAE) and arXiv 2210.08804 (GPU inference parameter server).
- KV cache over coherent links: NVIDIA developer blogs on GH200 and arXiv 2411.02814 (coherent-system benchmarking, CXL / NVLink-C2C / Infinity Fabric); SuperInfer (MLSys 2026) on small non-contiguous KV blocks using under 5% of link bandwidth (via a review summary, so verify).
- Hash joins: arXiv 1307.1955 (coupled CPU-GPU co-processing), and a SIGMOD-era paper arguing a shared hash table needs coherence (title not read; Utah course-hosted PDF).
- DPDK rings: mailing-list and blog remarks, patents on striping and batching; anecdotal. No SmartNIC-with-host-shared-memory measurement was found.
- Not searched, so recalled only [R]: Rodinia, Parboil, MLPerf inference, MoE routing, video codecs. Their roles above are inference; I did not verify their sharing behavior.
