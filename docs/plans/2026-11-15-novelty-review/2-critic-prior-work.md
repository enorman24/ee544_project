# Critic A: prior work says this isn't new

Sources I downloaded and read are kept outside `novelty/`, in
`/tmp/claude-1258275/-home-enorman/8338db86-cf5a-47e4-a849-248eba96fad9/scratchpad/novelty-sources/`
(`dl_mgd`, `dl_hsc`, `dl_tr`, `dl_cgct`, `dl_coh`, `dl_sahc`, `dl_sp`, `dl_cxl`).

The verification labels below mean:

- **P (primary)**: I read the paper's text, at the section given.
- **A (abstract)**: I read only the abstract, a secondary summary, or a search snippet.
- **R (recalled)**: from memory, not checked in this review.

## (a) Verdict

The project's dual mode is, rule for rule, the Dual-Grain Directory (DgD) of Zebchuk, Falsafi and Moshovos (MICRO 2013, §3), simplified to two fixed tables; its region mode is HSC's region directory without the region buffer, and its CPU-accelerator "hardware, region or software?" question is already covered by HSC, SAHC and Cohesion, so no mechanism in the project is new. The only thing that survives is an evaluation contribution: a side-by-side comparison of line, region, dual and software modes at equal tracking-bit budgets on accelerator-style synthetic traces, in one verified model and RTL framework, and it counts only if the project calls itself a re-evaluation rather than a proposal.

## (b) Overlapping work, ranked by closeness

| # | Work | Venue / year | What it already does | Closeness to the project | Ver. |
|---|---|---|---|---|---|
| 1 | Zebchuk, Falsafi, Moshovos, *Multi-Grain Coherence Directories* (the practical design is "DgD") | MICRO 2013 | DgD (§3): region entries with an owner and a present vector, block entries with sharers, one-block split on a non-owner request, block precedence, region entries that persist after a split, and per-block back-invalidation. Evaluated on a 16-core MESI CMP in Flexus (§5). The rule-by-rule mapping is in (c) | **Same mechanism.** Every dual-mode rule in `docs/decisions/0005-dual-mode-acceptance.md:35-42` and `docs/protocol.md:364-409` maps to a DgD rule. The project says so (`protocol.md:18-20`, `0005:24-27`) | P |
| 2 | Power et al., *Heterogeneous System Coherence* (HSC) | MICRO 2013 | §4.1, Fig. 3a: a region directory whose entry holds a region tag, a state, and one bit per cluster: "if a single block in the region is shared between two cores, the entire region is marked as shared." §4.3: a region buffer at each L2 with per-block valid bits. Two clusters (CPU, GPU); compared against a block directory and broadcast (§5.1) | The project's **region mode is HSC's region directory without the region buffer**: `0004-region-mode-acceptance.md:16` has U/S/M state, an agent mask, and no per-line bits. Same two-agent CPU/GPU framing. Without the buffer (skipped, `IMPROVEMENTS.md:33`) it is a weaker baseline than HSC | P |
| 3 | Basu, Beckmann, Hill, Reinhardt, *CMP Directory Coherence: One Granularity Does Not Fit All* | UW-Madison CS TR 1798, 2013 | A "dual-grain CMP directory" with per-1 KB-region and per-64 B-block state, which explicitly "enable[s] a tradeoff between unnecessary probes (e.g., invalidations) and on-chip directory storage size"; asymmetric singleton ways for sparse regions | The **research question and metrics are the same** as `docs/proposal.md:4,8`: storage against false invalidations. The mechanism differs: each entry holds a per-block single-ID plus a region sharer field, not owner+presence with separate line entries | P (abstract and §1 only) |
| 4 | Basu, Puthoor, Che, Beckmann, *Software Assisted Hardware Coherence for Heterogeneous Processors* (SAHC) | MEMSYS 2016 | In **CPU-GPU** systems, tracks page-grain (4 KB) coherence permissions, "accessible by CPU or by GPU or by both", through the virtual-memory hardware. It "dynamically falls back to conventional block-granular hardware cache coherence only for pages that are frequently shared" (§1) | **The dual-mode idea, in the project's own setting:** coarse ownership while one agent uses a page, and block-granular hardware tracking for pages that are *frequently* shared. Two differences: occasional sharing costs a page-permission change, not a split, and the coarse side is OS/TLB-managed rather than a directory region entry. Evaluated against a block-grain directory and ideal coherence; HSC is only discussed (§1). Strongest uncited overlap | P (abstract, §1, §2) |
| 5 | Kalyanasundharam et al. (AMD), *Region based directory scheme to adapt to large cache sizes*, US 11,119,926 B2 | filed 2017, granted 2021 | A region-based first array plus "a second array to track portions of memory at a second granularity ... the second array is a line-based array". The directory "starts tracking a given region on a finer granularity basis responsive to detecting that the region has transitioned from private to shared". When both arrays hit, it "generates one or more probes based only on data extracted from a matching entry of the second array" | **Industrial prior art for the project's two-table variant** (separate E region slots and L line slots, `0005:34`), with line precedence and a private-to-shared trigger. This removes "separate tables" as a point of difference from MGD. Another embodiment triggers line tracking on a reference-count threshold instead | A (verbatim quotes via Google Patents) |
| 6 | Alisafaee, *Spatiotemporal Coherence Tracking* (SCT) | MICRO 2012 | Dual-grain directory for temporarily private regions; region entries with owner and block counters (PBC/SBC); reported 75% directory reduction | DgD's direct predecessor. MGD §4 says both use "the dual-grain approach"; SCT's region entries are imprecise (counters) | A (from MGD §4, slide 34, and abstract) |
| 7 | Kelm et al., *Cohesion: A Hybrid Memory Model for Accelerators* | ISCA 2010 | Accelerator data migrates at run time between hardware-coherent (HWcc, MSI directory) and software-coherent (SWcc) domains at line granularity. A coarse-grain region table maps SWcc address ranges and a fine-grain region table holds per-line domain bits. Evaluated against optimistic and realistic pure-HWcc and against SWcc | Answers the proposal's hardware-vs-software-vs-hybrid question (`proposal.md:4`) with a real hybrid. The project's software mode (`protocol.md:411-455`) is analogous to Cohesion's SWcc domain, with flush/invalidate at handoff | P (design and evaluation sections skimmed by grep) |
| 8 | Cantin, Lipasti, Smith, *Coarse-Grain Coherence Tracking* (RCA); Moshovos, *RegionScout* | ISCA 2005 (both); IEEE Micro 2006 joint | Region state kept beside line-granular coherence, used to detect non-shared regions and skip broadcasts. Two granularities in one system: region permission plus line state | Origin of "track a region coarsely while it is private"; snooping rather than a directory. Already cited (CGCT) and consciously not adopted (`0004:18`) | P for CGCT (abstract, §1); R for RegionScout |
| 9 | Kaseridis, Ramakrishna (Microsoft), *Cache coherence using dynamic coarse-grained tracking*, US 12,360,903 B2 | filed 2023, granted 2025 | Snoop-filter entries aggregated into power-of-two sectors (sector-size field, line counter); agents include CPU cores, a GPU and I/O | Industry interest in variable-granularity tracking for heterogeneous agents; it merges rather than splits | A |
| 10 | Wang et al., *Enabling Efficient Transaction Processing on CXL-Based Memory Sharing* (CtXnL) | arXiv 2502.11046, 2025 | §3.2.2: the inclusive CXL snoop filter tracks every cacheline, and SF conflicts back-invalidate. §4.1: software picks strict or loose coherence per field | Overlaps only the **motivation** (SF capacity; back-invalidation ≈ `directory_evictions`) and the hardware/software split. **No granularity mechanism**: it stays at CXL.mem's "64-byte cacheline granularity" (background section) | P (§3.2 and §4.1 read; rest by grep) |
| 11 | Alsop, Sinclair, Adve, *Spandex* | ISCA 2018 | An LLC interface for CPU/GPU/accelerators with **word vs line** granularity (allocation per line, ownership per word). §VI groups HSC and Fusion as "MESI-based last level directory" designs | Overlaps only the setting; argues MESI-style LLC directories fit accelerators poorly. **No region tracking** | P (§II, §VI) |

One line each for the remaining work. These overlap less, mostly in sizing directories or in hybrid hardware/software coherence:

- Cuesta, Ros, Gómez, Robles, Duato, *Deactivating coherence for private memory blocks*, ISCA 2011 (A). The OS classifies pages as private or shared and the directory skips tracking private ones, about 57% of blocks. It is the software-managed version of the region entry, and MGD §6 contrasts it with DgD.
- *Scalable short-entry dual-grain coherence directories with flexible region granularity* (SS-DGD), J. Supercomputing 2023 (A; authors not checked). A direct DgD follow-up that replaces the present vector with a counter; evidence that DgD is still an active baseline.
- Agarwal et al., *Selective GPU Caches to Eliminate CPU-GPU HW Cache Coherence*, HPCA 2016 (A). Page-level protection instead of coherence for read-only pages, within 93% of hardware coherence; an alternative software baseline.
- Ren et al., *HMG*, HPCA 2020 (A). Hardware multi-GPU coherence evaluated against software bulk invalidation, the project's software-vs-hardware comparison.
- Zhao, Shriraman, Kumar, Dwarkadas, *Protozoa*, ISCA 2013 (A). Adaptive storage and communication granularity per block, with metadata kept at line granularity. Its variable granularity is in a different dimension.
- Stash Directory (HPCA 2014, A), SCD (HPCA 2012, R), Cuckoo (HPCA 2011, R), Tagless (MICRO 2009, R): other ways to shrink directories; MGD §3.4.5 and §6 position DgD against them. RegionTracker (MICRO 2007, R), Fusion (ISCA 2015, R) and Crossing Guard (ASPLOS 2017, R): region framework and host-accelerator interfaces.
- CXL Type-2 host/device bias (R/A). Device-attached memory in device bias bypasses the host's coherence; one secondary source puts the bias granularity at 4 KB pages. The project lists this as the industry analogue of the region owner but did not choose it (`IMPROVEMENTS.md:54`).

## (c) How close the project is to MGD, and what survives

**How close is "track a region as one entry while one agent uses it, split out a line entry when another agent touches it" to MGD?** It is DgD, rule for rule. The table below maps each part, citing MGD sections against repository lines.

| DgD (MGD, MICRO 2013) | Project |
|---|---|
| §3.1: region entry = tag, owner, present vector | `0005:35` and `protocol.md:364-370`: tag, one owner, a presence bit per line |
| §3.2.1: parallel block+region search; footnote 2 says why region-first is invalid | `0005:36`: same-cycle search, and "Region first: valid only if region and line entries never overlap" |
| §3.4 case 3: block entry takes precedence | `0005:36`, `protocol.md:379` |
| §3.4 case 4(i): an owner's request sets its present bit | `protocol.md:385` |
| §3.4 case 4(ii), §3.3: a non-owner creates one block entry; if the line is present, clear the bit and add the owner as a sharer | `0005:37-38`, `protocol.md:389-398`: "start it as M, {owner}", then apply the line transition |
| §3.3: the region entry persists and is freed when no private blocks remain | `0005:38-39` |
| §3.2.3: region eviction sends one invalidation per present block to the owner | `0005:40`: "a LINE-scope ProbeI for each present line" |
| §3.4.1: requires clean-evict notifications; works without them at some cost | `0005:42` (exact registration with `notify`); `IMPROVEMENTS.md:25,83` (silent evictions as a later option) |
| §3.3: lazy merge | `0005:41`: none, with MGD's merge listed as the alternative |
| §3.4.3: forced evictions when sharing is pervasive | `results/README.md:59-65` finding 4: the line table thrashes on `read_shared`, `sparse_gather`, `flag_queue` |

**The differences, and whether they matter**

1. *Two fixed tables (E and L) rather than one skewed shared structure* (`0005:34`). This is a simplification, not a novelty. MGD chose a single structure (§3 introduction, property 2: "One structure holds both block and region entries in any combination"), the AMD patent (#5) claims exactly the split-array form, and the TR (#3) uses asymmetric ways. It is also a weakness. Part of finding 4's thrashing comes from the fixed half split, which the project admits (`results/README.md:73`) and defers (`IMPROVEMENTS.md:34`).
2. *No merge* (`0005:41`). This drops a DgD feature. Being a subset is not a difference that counts.
3. *Region-owned lines are always M* (`0005:35`), with MSI rather than MESI. Under MESI, DgD's owner effectively gets an exclusive copy (inferred: MGD §3.4 case 1 says "the block cannot have any sharers", and the protocol is MESI per §5). Decision 0006 adds E-like grants to the other modes for exactly this reason, so the project converges back to DgD's behaviour.
4. Round-robin or tree-PLRU instead of ZCache-style replacement, and serialized operations: simpler, not newer.

**What survives as new after all the overlaps**

- **A four-way comparison at equal tracking-bit budgets, including a software-flush baseline, on CPU-accelerator-shaped traces.** MGD compared DgD only against sparse directories and SCT on CMP workloads (§5). HSC compared its region directory against a block directory and broadcast (§5.1). SAHC compared against a block-grain directory and ideal coherence. Cohesion compared its hybrid against pure HWcc and SWcc. In three searches aimed at this gap ("dual-granularity directory" with CPU-GPU and accelerator; temporarily private regions with GPU, SoC and snoop-filter capacity; coarse-grained snoop filter with CXL), I did not find a study that puts DgD-style dual tracking, HSC-style region-only tracking and software handoff flushing side by side for a CPU-accelerator system. That is *not found*, not *does not exist*: I did not search forward citations of MGD, HSC or SAHC. The gap is narrow (each pairwise comparison exists), and with synthetic traces, two agents and no timing it is a characterization result.
- **Finding 1, separating the exclusive-grant effect from granularity** (`results/README.md:39-45`, `0006:11-17`). A useful control (dual's apparent 25% win on `bulk_shared` was the E state), but MGD's baseline was MESI (§5), so it corrects the project's own earlier MSI baseline, not prior work.
- **Synthesizable RTL verified in lockstep against the model** (850 cases). MGD (Flexus), HSC ("a cycle-level simulator") and the TR are simulation-only as far as I read. This is an engineering deliverable, not research novelty; its research value would be measured area or timing, and synthesis was not chosen (`IMPROVEMENTS.md:35`).
- **The workload labels** (GEMM, LLM decode, handoff). The comparison so far uses synthetic generators. Real-data SpMV and BFS kernels are chosen and done (`IMPROVEMENTS.md:49,115`), but traced programs and accelerator dataflow traces are not (`IMPROVEMENTS.md:50-53`). Results on the real-data kernels would strengthen the characterization, but they would not change the mechanism verdict.

Findings 2–5 (`results/README.md:46-68`) restate known results: region reach and false invalidations under interleaved sharing (HSC §4.1, the TR abstract, CGCT), dual's block-entry exhaustion under pervasive sharing (MGD §3.4.3), and bulk handoffs not separating the modes (HSC §4.2's streaming argument).

**The framing is the real problem.** `docs/proposal.md:4` ("We ask whether tracking two granularities in one hardware directory can bring some of the benefits of both") and `README.md:11-13` present an open question that MGD (§1: "most of the benefit comes with only two granularities"; 41–66% area reduction) and the TR answered for CMPs in 2013. SAHC (2016) gave a version of that answer for CPU-GPU systems. To be honest, the project should present itself as *a re-evaluation of DgD against HSC-style region tracking and software coherence for CPU-accelerator sharing patterns*, not as a proposal of dual-grain tracking.

## (d) Citations the project must add

The first group is required, in this order of importance:

1. Basu, Puthoor, Che, Beckmann, "Software Assisted Hardware Coherence for Heterogeneous Processors," MEMSYS 2016 (doi 10.1145/2989081.2989092). This is the closest prior work on coarse-then-fine coherence for CPU-GPU systems.
2. Basu, Beckmann, Hill, Reinhardt, "CMP Directory Coherence: One Granularity Does Not Fit All," UW-Madison CS TR 1798, 2013. It poses the same question and uses the same metrics.
3. Alisafaee, "Spatiotemporal Coherence Tracking," MICRO 2012 (doi 10.1109/MICRO.2012.39). It is DgD's predecessor.
4. Kelm, Johnson, Tuohy, Lumetta, Patel, "Cohesion: A Hybrid Memory Model for Accelerators," ISCA 2010. It is the hybrid hardware/software baseline for accelerators.
5. Kalyanasundharam et al. (AMD), US 11,119,926 B2, 2021. It covers the separate region and line arrays with a private-to-shared trigger.
6. Moshovos, "RegionScout," ISCA 2005, and Cantin, Smith, et al., "Coarse-Grain Coherence Tracking: RegionScout and Region Coherence Arrays," IEEE Micro 2006 (author list as given in Spandex's bibliography).
7. Cuesta et al., "Increasing the Effectiveness of Directory Caches by Deactivating Coherence for Private Memory Blocks," ISCA 2011.
8. The MGD citation the project already has should be sharpened. The proposal gives the title as "Multi-Grain Coherence Directory"; the paper's title is "Multi-Grain Coherence Directories" (doi 10.1145/2540708.2540739). Each dual-mode rule should cite its section: §3.1, §3.2.1, §3.2.3, §3.3, §3.4.

The second group is recommended: the one-line entries under (b), plus the CXL 3.x specification sections on Type-2 bias and back-invalidation. The cited CXL paper is cacheline-granular, so on its own it does not support the coarse-tracking motivation.

**Caveats on this review.** SCT, RegionScout, RegionTracker, Stash, Protozoa, SS-DGD, HMG and the Microsoft patent were read at abstract or snippet level only. I read only the abstract and introduction of the TR, so the details of its mechanism beyond those are unverified. The AMD patent quotes came through a summarizing fetch of Google Patents, not the PDF. I did not examine Amoeba-Cache, DeNovo regions beyond Spandex §II, the Spandex follow-up (fine-grain coherence specialization, TACO 2022), gem5 HSA work, or Arm CHI/CCIX snoop-filter designs.
