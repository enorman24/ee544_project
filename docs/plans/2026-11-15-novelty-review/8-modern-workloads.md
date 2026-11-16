# Modern CPU-accelerator workloads: is there a gap prior granularity work leaves open?

Labels: **[L]** read locally (pdftotext; sources in `scratchpad/novelty-sources/dl_*`), **[F]** WebFetch summary (small-model, not a read), **[S]** snippet/abstract, **[R]** recalled, **[D]** derived (inputs labeled), **[H]** hypothesis.

## Verdict

**The idea is defensible as a scoped, distinct evaluation contribution. It is not defensible as "modern workloads change the answer" until an experiment shows that they do.**

1. **The evaluation gap is real and easy to show** (table 1): granularity studies used 2005-2016 CPU suites or Rodinia-era CPU-GPU kernels; accelerator coherence-mode papers (Giri, Cohmeleon) never vary granularity; CXL-era papers are cacheline-only. I found no line/region/dual study on LLM serving, agentic, MoE-offload or CXL Type-2 sharing ("not found": three topic-only queries beyond synthesis row 16; forward citations unchecked). The CXL-era claim rests on CtXnL [L] plus three abstracts [S].
2. **"These workloads stress granularity differently" needs a mechanism.** Most of their sharing reduces to motifs prior work covers: bulk private streams (HSC §4.2), producer-consumer handoffs, irregular gathers, fine-grained queues (Spandex, Chai). Three patterns are *untested by prior granularity evaluations* (not new mechanisms): (a) **fixed-size KV blocks that change owner** [H]: vLLM as read has no cross-agent owner change (the CPU touches only block tables; swap is a copy [L]), so this exists only with in-place offload, prefill/decode disaggregation or a pool shared by several accelerators; (b) **co-location**, a CPU tool phase sharing the directory with an accelerator's reused set: this is multiprogramming, which MGD did not study but predicted DgD would "excel" at (`dl_mgd/mgdr.txt:896-903` [L]), so a positive result would confirm, not overturn, MGD; (c) **hardware page-granular ownership against a line snoop filter at equal bits**: SAHC already measured 4 KB page toggles under OS control [L], so what is untested is the CXL 1.1 bias table [L] against CXL 3.0-style line snoop filters.
3. **The project's own evidence argues for caution.**
   - Under the exclusive grant, no mode beats line by more than 3.2% (synthesis row 7).
   - The coherence share of misses is small in `llm_decode`: 60 coherence invalidations out of 6,240 lookups (`diagnosis.md`).
   - Renaming workloads "LLM" will not change this. A modern workload earns its place only if it moves a specific counter: directory-replacement invalidations of reused lines, false invalidations, or software flush volume.
4. **Platform scope.**
   - The claim holds only where the accelerator sits inside the coherence domain: GH200 (C2C "cache coherency at the 64-byte granularity" [F]), MI300A, CXL Type-2, the ECI FPGA platform, and unified-memory SoCs.
   - A discrete PCIe GPU running vLLM moves KV and weights by DMA copy. Hardware directory granularity does not apply there.

## 1. Prior work: what each paper actually evaluated

| Work | Agents and platform | Workloads and sizes | Accelerator | Granularity varied? | Label |
|---|---|---|---|---|---|
| CGCT, ISCA 2005 | 4-processor PowerPC, broadcast snooping | SPLASH-2 Ocean 514x514, Raytrace, Barnes 8K; SPECint2000rate, SPECweb99, SPECjbb2000, TPC-W, TPC-B, TPC-H | none | region array next to line state | L (`dl_cgct/c.txt:1040-1095`) |
| RegionScout, ISCA 2005 | snooping multiprocessor | not checked | none | region filter | R |
| SCT, MICRO 2012 | CMP | not checked (MGD re-models it, §5.1) | none | dual (counters) | R |
| MGD/DgD, MICRO 2013 | 16-core CMP, Flexus, MESI, 256 KB private L2s | TPC-C (10 GB), TPC-H, SPECweb99, CloudSuite, PARSEC; 1 KB regions. Multi-programmed workloads "left for future work" | none | sparse, SCT and DgD by size | L (`mgdr.txt:1135-1226, 896-903`) |
| TR-1798, 2013 | 16-core CMP, M5+GEMS | PARSEC (10 programs), SPECweb2005, OLTP, DSS, cloud, SAP/JVM | none | dual against bit-vector formats | L (`tr.txt:532-590`) |
| HSC, MICRO 2013 | 2 CPUs + 32 GPU CUs, gem5 plus a proprietary GPU model | 7 Rodinia (bp, bfs, hs, lud, nw, km, srad) and 4 AMD SDK kernels; 1 KB regions | integrated GPU | block, region or broadcast | L (`hsc.txt:873-940`) |
| SAHC, MEMSYS 2016 | 2 CPUs + 32 CUs, gem5 | 7 Rodinia + 4 AMD SDK (graph coloring replaces dct); 4 KB pages; reports page toggles per 10K directory lookups | integrated GPU | page (OS) against block | L (`dl_sahc/s.txt:395-530, 1016-1060`) |
| Cohesion, ISCA 2010 | 1024-core accelerator, 8-core clusters | 8 kernels: cg, dmm, gjk, heat, kmeans, mri, sobel, stencil | many-core accelerator | hardware/software domain per line | L (`dl_coh/c.txt:1451-1462`) |
| Spandex, ISCA 2018 | 8 CPU cores + 16 GPU CUs, Simics, GEMS and GPGPU-Sim | 3 microbenchmarks (Indirection, ReuseO, ReuseS); Pannotia BC and PR; Chai HSTI, TRNS, RSCT, TQH | GPU | word against line | L (`sp.txt:1017-1125`) |
| Giri, NOCS 2018 | FPGA ESP SoC: 2 Leon3, 12 accelerators (2 with a private cache), 64 KB L2, 2 MB LLC | FFT, Sort, FFT2D, SPMV; 256-512 KB per accelerator in multi-accelerator runs | fixed-function | none (coherence modes only) | L (`g.txt:846-1195`) |
| Cohmeleon, MICRO 2021 | FPGA ESP SoCs (SoC0-6), Leon3 cores; motivation study: 12 accelerators, 32 KB private caches, 1 MB LLC | 11 ESP accelerator types (e.g. FFT, GEMM, SPMV, sort, Viterbi, NVDLA); 16 KB, 256 KB or 4 MB; a configurable traffic generator | fixed-function | none (4 coherence modes, chosen by reinforcement learning) | L (`dl_cohmeleon/c.txt:642-680, 1363-1395`) |
| CtXnL, arXiv 2025 | Sapphire Rapids + Agilex-7 Type-2 FPGA; a Sniper-based model | TPC-C (Payment, NewOrder), YCSB 16 GB | CXL memory node | none; the snoop filter is line-grain | L (`x.txt:1295-1325`) |
| Cohet; MICRO'24 Type-2; arXiv 2411.02814 | CXL Type-2, GH200, MI300A | RPC/atomics offload, zswap/KSM, microbenchmarks | NIC/FPGA/GPU | none found | S |

The pattern across the table: **no row combines a modern workload, a varied tracking granularity and an accelerator.** The granularity rows are CPU-only or Rodinia-era. The accelerator rows do not vary granularity.

## 2. Modern workloads: sharing patterns and gaps

Background: a directory entry tracks which caches hold a line (or an R-line region). A **directory-replacement invalidation** evicts copies still in use when the directory runs out of entries; a **false invalidation** is region tracking invalidating lines nobody else touched; **software mode** flushes/invalidates at each HANDOFF, costing flush volume. "Winner" = fewest coherence-induced misses at equal bits; all are [H].

| Workload | Coherence-relevant pattern | Source | What prior evaluations lack | Expected winner [H] | Already in repo? |
|---|---|---|---|---|---|
| LLM decode, weight streaming | read-only weights streamed per step; small io per step | `llm_decode.py:1-16` [L] | only footprint ratio | region/dual on storage; else tie | yes |
| **Paged KV and continuous batching** | KV is split into fixed blocks (vLLM default 16 tokens [L]). OPT-13B KV is "800 KB" per token = 2 × 5120 × 40 layers × 2 B [L], i.e. 20 KB (320 lines) per layer per token, so one 16-token block is 5,120 lines per layer [D]. The accelerator writes and reads the blocks. The CPU scheduler writes the block tables and token IDs, and "broadcasts this control message" every step [L]. Blocks are freed and reused; shared-prefix blocks are copy-on-write with reference counts [L]. All of this stays on one GPU in vLLM [L] | vLLM SOSP 2023 [L] | owner changes of blocks only with shared pools, in-place offload or disaggregation [H]; per-step control tables next to a large private footprint | dual: blocks as regions, control as lines. Line pays directory reach | partly (`llm_decode` has one sequence and no paging) |
| KV swap or offload to CPU memory | vLLM swaps evicted blocks to CPU RAM, bounded by GPU KV memory [L]. InfiniGen keeps KV in CPU memory and fetches only the tokens it predicts [S]. On GH200 this can be a zero-copy access at 64 B coherence, with 64 KB system pages [F] | vLLM [L]; InfiniGen OSDI'24 [S]; GH200 arXiv 2408.11556 [F] | sparse token-subset reads over large regions owned by the other agent | line/dual for selective fetch (most of a region is wasted); region/software for whole-block swap | sibling `kv_offload` sketch |
| Prefill/decode disaggregation | one accelerator writes a request's KV, then hands it in bulk to another accelerator | R (DistServe, Splitwise) | no accelerator-to-accelerator bulk handoff (HSC and SAHC had one GPU) | region ≈ software; line pays entries | no |
| Speculative decoding | draft/target on different agents exchange few-byte token buffers per round [S Dovetail] | as cited | nothing beyond tiny flags | tie | yes (`flag_queue` motif) |
| **MoE with CPU-executed experts** | when the GPU's expert cache misses, the CPU runs the expert (Fiddler, HybriMoE [S]). Per layer per token, the GPU writes the hidden state and the top-k IDs, and the CPU writes the expert output back. With hidden size 4096 in fp16 [R], that is 8 KB, or 128 lines, each way [D]. Expert weights occasionally migrate to the GPU cache in bulk | arXiv 2504.05897, 2512.16473 [S] | two-way ping-pong of the same mid-size buffers, two handoffs per layer, plus bulk weight migration | hardware modes tie on coherence; software separates on flush count; dual/region on weight storage | no |
| **Agentic loop, co-located** | tool phases run on the CPU: CPU FAISS ENNS retrieval over C4 takes 81-83% of RAG latency, and RDKit and bash are other tools [F]. Tool share reaches ~88-90.6% depending on the paper's version [F/S]. Meanwhile the GPU serves other requests. The paper measured **no** handoff sizes, frequencies or coherence [F]. Handoffs are one per tool call (prompt text, KB), which is rare at directory timescales [H] | arXiv 2511.00739 [F] | **co-location**: a large CPU-private scan sharing one directory with the accelerator's reused set. MGD excluded this [L] | region/dual: the scan needs few entries, so it evicts fewer of the accelerator's tracked lines | no |
| Structured-output parsing | each step, the CPU grammar engine writes a vocabulary bitmask that the accelerator reads. With a 128K-token vocabulary [R] that is 16 KB, or 256 lines, per request [D] | R (XGrammar-style engines) | a per-step mid-size CPU-to-accelerator handoff | tie among hardware modes; software pays a per-step flush | no |
| Bulk producer-consumer (GPU-side RAG retrieval, CPU preprocessing) | IVF clusters prefetched CPU→GPU [S TeleRAG]; CPU-transformed batches feed trainers [S Meta DSI ISCA'22] | as cited | none new | region ≈ software | yes (`handoff`) |
| Recommendation embeddings | GB-TB tables, Zipf-skewed gathers of 1-8-line rows, sparse training writes [S DLRM papers] | as cited | none new (irregular gather) | line; dual ≈ line | `sparse_gather`; sibling `embed_zipf` |
| GNN feature gather | CPU writes sampled index lists; GPU zero-copy gathers read-only host rows [S PyTorch-Direct] | as cited | none new | software; line on storage | ≈ `sparse_gather` |
| Coherent NIC/DPU | 1-2 lines migrate per message (128 B lines on ECI); coherent PIO 64 B RX P50 1.05 µs vs DMA 65.39 µs [F arXiv 2409.08141]; ring layout matters [S CC-NIC] | as cited | none new (Spandex/Chai queues) | line/dual; software worst | `flag_queue`; sibling `net_ring` |
| **CXL Type-2 bias** | a "Bias Table which tracks Bias on a page granularity (e.g., 1b per 4KB page)". A Transition Agent flushes "the host's caches for lines belonging to that page" (CXL 1.1 §2.2.1). CXL 3.0 replaced bias with device snoop filters and back-invalidation [S]. The same spec says Type-1 cache size is bounded by "the host's snoop filtering capacity" [L] | CXL 1.1 spec [L]; CXL 3.0 white paper [S] | no evaluation of 4 KB bias against line snoop filters found; this is industry's own region-against-line choice | region with R = 64 lines for phase-separated use; dual where host and device mix within a page | config only (`region_lines`=64) |
| Many accelerators | tensor-parallel shards; 12 accelerators per SoC [L Giri/Cohmeleon] | as cited | granularity × agent count | region/dual amortize sharer vectors | `llm_decode`, more agents |
| Phone/Apple unified-memory SoCs | NPU/GPU often IO-coherent or software-maintained [R] | R | software is the real default | software | software mode |

## 3. What a reviewer would require, and what this model can show

**A reviewer would require:** (1) sizes from named model configs with formulas (KV bytes/token = 2 × layers × hidden × bytes, as vLLM gives for OPT-13B [L]) and sequence-length mixes from a public trace such as ShareGPT [L]; (2) preserved *ratios*, not sizes: headline runs are ~1M records in 16 MiB with 4096-line CPU and 16384-line accelerator caches (`workloads/generators/README.md:90-110`), while real KV/weights exceed a GPU L2 by ~100x+ [R], so keep footprint : cache : directory reach and block : region, and say which ratio was compressed; (3) a named coherent platform per workload (GH200 [F], CXL 1.1 bias [L], ECI [F]); (4) ideally one real-system event trace (vLLM alloc/free/copy-on-write/swap) replayed through the generator.

**The serialized trace model can show** counts of directory-replacement and false invalidations, writebacks and flush volume; the smallest budget keeping coherence-induced misses within X% (MGD's method); and sensitivity to region size (incl. R = 64 = the CXL 4 KB bias page) and block layout. **It cannot show** latency, throughput or bandwidth contention (what limits LLM decode), true overlap of CPU tool phases with decode, or races, polling and atomics (`docs/trace-format.md:63-71`).

Because every cross-agent read needs a HANDOFF, **software mode can lose only on flush volume, never on correctness**. State this for every agentic or MoE result.

## 4. Recommended workloads to build first

Deltas on `llm_decode`, `sparse_gather`, `flag_queue`; the sibling report (`novelty2/workloads.md`) covers `kv_offload`, `embed_zipf`, `net_ring`. Sizes in 64 B lines; one 8-byte access per line in streaming phases to save records.

### W1 `llm_serve_paged`: paged KV with continuous batching

**Phases per decode step t:**

1. The CPU scheduler writes the block-table entries for each active sequence (4 B each; `blocks_per_seq` grows by 1 every `block_tokens` steps), plus `io_in`. It hands both over.
2. Each accelerator streams its weight slice (as in `llm_decode`). It then reads the KV blocks named in the table for each sequence and appends one token slot in the current block.
3. Each accelerator writes `io_out` (sampled tokens) and hands it to the CPU.

**Events between steps:**

- A sequence finishes with probability `p_finish`. Its blocks return to a shared free list, and new sequences take blocks from it. With one accelerator this changes no owner; it does when the pool is shared by several accelerators (or under `disagg`), and the generator must then emit a HANDOFF from the old owner to the new one so software mode stays correct.
- With probability `p_fork`, a sequence forks (parallel sampling). The prefix blocks become read-shared, and the first write by a child copies the block.
- A swap-out of a victim sequence: the accelerator hands its blocks to the CPU, the CPU reads them (`swap_mode=inplace`) or copies them to a CPU pool (`copy`), and the swap-in hands them back.
- Option `disagg=1`: accelerator 0 does prefill, writes all of a new sequence's blocks, and hands them to accelerator 1, which decodes.

**Knobs:**

- `block_lines`: 16, 64 or 256 (1x, 4x, 16x the region). Real blocks are about 5,120 lines per layer [D], so this compresses block size but keeps block ≥ region.
- `kv_layout`: `head_major` or `token_major`. With sharded accelerators in one pool [H], `token_major` interleaves the accelerators' slices inside a region, which sets up false invalidations.
- `batch`, `p_finish`, `p_fork` and `swap_every`.

**Sizing:** the per-step reread set (active sequences' KV plus a small weight slice) must *fit* the accelerator cache, or capacity misses swamp everything as in `llm_decode` (5,992 of 6,240 lookups were own-cache evictions, `diagnosis.md`). Only the whole pool (paused and swapped sequences) exceeds the cache. With `clean_eviction: notify` (`docs/protocol.md:33`), a line table sized to the total cached lines should see few or no directory replacements (the generators README says only `random-headline` replaces entries at the headline configuration), so W1 needs the sub-1x budget sweep (synthesis experiments 1-2) [inference].

**Counters that should move:** directory-replacement invalidations, against MGD's sizing; false invalidations under `token_major`; and flush volume on swaps.

### W2 `agentic_colocate`: tool phases sharing the directory with decode

**Loop per request r** (a few concurrent requests):

1. The accelerator decodes `gen_steps` steps, as in W1, simplified.
2. With `structured=1`, the CPU writes a `mask_lines` bitmask each step (scaled from 256 lines [D]) and hands it over. The accelerator reads it.
3. On a tool call, the accelerator hands its output tokens (a few lines) to the CPU.
4. The CPU runs a tool phase, chosen by a mix parameter:
   - `scan`: a read-only stream over a CPU-private index of `index_lines`, about 2-8x the CPU cache. This is the ENNS retrieval [F].
   - `compute`: repeated passes over a private working set.
   - `parse`: small reads.
5. The CPU writes the tool result (`result_lines`) into the request's prompt buffer and hands it over. The accelerator "prefills" by appending KV.
6. **Co-location:** while request r is in a tool phase, the accelerator keeps decoding the other requests. The generator interleaves CPU tool records with accelerator decode records in round-robin chunks of `chunk` records.

**Counters that should move:** directory-replacement invalidations of the accelerator's reused lines. With `notify`, the scan occupies at most one CPU cache of line entries regardless of `index_lines`, so it can displace accelerator entries only if (i) line entries < CPU cache + accelerator reused set (sub-1x budget), or (ii) clean evictions are `silent`, so stale scan entries linger. Run both. In region/dual mode the scan needs about 1/R as many entries. This is the multiprogrammed case MGD predicted but did not test [L].

**Control:** set `chunk` to infinity (no co-location), which should collapse to today's results.

### W3 `moe_hybrid`: per-layer CPU-GPU ping-pong with expert migration

Third priority: it mainly serves the software column (flush count and volume), not the line/region/dual comparison.

**Per token, per layer l:**

1. The accelerator streams its attention weights and writes `hidden` (128 lines [D]) and `route` (1 line: top-k IDs).
2. If the routed expert is not in the accelerator's expert cache (seeded, with probability `p_cpu`):
   - it hands `hidden` and `route` to the CPU;
   - the CPU reads `hidden`, streams that expert's weights from a CPU-private region, and writes `expert_out` (128 lines);
   - the CPU hands `expert_out` back, and the accelerator reads it.

**Between tokens:** every `migrate_every` tokens, the CPU writes a hot expert's weights into the accelerator's expert-cache slot and hands the slot over in bulk.

Knobs: `p_cpu`, expert size, `layers`, `top_k`. **Counters:** software flush count and volume (two handoffs per layer); expert-weight directory storage for region/dual vs line. Hardware modes likely tie on coherence invalidations, as in `handoff`; report a tie as a negative result.

**Run all three at `region_lines` 16 and 64.** Sixty-four lines is the CXL 1.1 4 KB bias page [L], so region mode then stands in for a bias table and line or dual mode for a CXL 3.0-style device snoop filter [S].

## Industrial prior art found along the way

"Coarse grain coherency" patents (1-4 KB regions for CPU-GPGPU) and US 12,332,794 B2 (2025; shrinks snoop-filter sector size as sharing rises) [S]: cite as motivation after checking.
