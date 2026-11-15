# 0007 — Realism pass: more agents, set-associative tables, protocol options, software mode

Date: 2026-11-14. Status: **accepted** 2026-11-14 by Elliot, row by row in
chat. Every row is accepted as recommended except row 10, which he changed to
count no replacement bits, including the round-robin pointer today's formula
counts. Rows 1–13 and 15 are in the specs and the model (row 15, software
mode, in the model only). Rows 1–7 and 9 are also in the RTL (Phases 2B and
3B). Row 14 (Phase 3A) is pending. Elliot chose the items and the main
options the same day ([IMPROVEMENTS.md](../../IMPROVEMENTS.md), "Rule
choices"); this record turns them into rules. Joydeep must see rows 1, 8,
and 15: they change the trace format, dual mode's
registration rule, and the software baseline.

## Context

The current setup looks like a toy:

- two agents, each with a 64-line fully associative cache;
- directory tables that are fully associative with round-robin replacement;
- dirty data that always goes through memory;
- upgrades that carry a full line;
- every clean eviction reported to the directory;
- no traffic, latency, or area numbers.

Fully associative tables are also the best case for line mode, so the current
results favor it.

The items below make the model, and where chosen the RTL, closer to real
CPU–accelerator parts without adding concurrency. Every new option has a
setting that reproduces today's behavior exactly, so every existing test trace,
hand count, and verified result stays valid.

## Decision

| # | Question | Recommendation | Alternatives considered |
| --- | --- | --- | --- |
| 1 | Agent count (item 1) | Config `agent_count`, 2–16. Trace `agent` and `peer` become 0..A−1, checked against the config before the run. The header stays `DGTRACE 1`, because every existing trace keeps its meaning. Probes still go in agent-ID order. Masks are A bits | `DGTRACE 2`: marks the change, but no old trace becomes invalid, so the bump has nothing to protect |
| 2 | CPU and accelerator caches (item 3) | Config `cpu_agents` (1..A): agents 0..k−1 are CPUs, the rest accelerators. `cpu_cache_lines` and `accel_cache_lines` replace `cache_lines_per_agent`; `accel_cache_lines` is inactive when `cpu_agents` = A. The roles only set cache sizes and labels; generators decide what each agent does | A size list per agent: a list is a new form for the flat config subset |
| 3 | RTL agent count (item 2) | `AGENTS` comes from the generated config package (as `READ_GRANT_EXCLUSIVE` does), so any count from 2 to 16 builds. The regression runs at 2 and 4 agents | A fixed 4-agent build: one more configuration to keep separate from the model |
| 4 | Set organization (item 4) | Fields `cache_ways`, `directory_line_ways`, `directory_region_ways`. Entries must be a multiple of ways; sets = entries / ways, any positive count. One set means fully associative. Index = unit number mod sets: line number for caches and the line table, region number for the region table. A dual split allocates in the target line's line-table set. The RTL computes the same modulus with a constant divisor; RTL tests use power-of-two sets | Power-of-two sets only, as most hardware indexes with address bits: at the headline size, equal-storage budgets would round down to 83% of line mode's bits for region and 63% for dual, which breaks the equal-storage comparison |
| 5 | Replacement (item 4) | Field `replacement: round_robin \| tree_plru`, for every cache and table. `round_robin` is today's rule with one pointer per set, identical to today when there is one set. `tree_plru` needs power-of-two ways (see the note below the table) | `tree_plru` only: changes every eviction test's expected victims. True LRU: costly in RTL at 16 ways |
| 6 | Forwarding (item 5) | `dirty_transfer: memory \| forward`. With `forward`, a demand whose probe finds the target line dirty at the holder gets that line straight from the holder in a new message, FwdData, which serves as its grant: 3 hops, as in CHI's DCT and the Primer's directory protocol (see the note below the table) | Relay through the directory (the holder's ProbeData goes into the directory's grant): the same memory savings with no new channel and less RTL, but 4 hops and two payloads, so item 19's latency estimate would not show forwarding's main benefit |
| 7 | Upgrades without data (item 6) | `upgrade_grant: data \| permission`. With `permission`, a write to a line held in S sends a new request, Upgrade (like CHI's CleanUnique), instead of GetM. The directory applies the GetM transition and returns GrantM without data. Region mode still promotes the other S lines. Dual region entries have no S, so only dual line entries are affected | GetM with a "have data" flag: the same thing, less visible in traffic counts |
| 8 | Silent clean evictions (item 7) | `clean_eviction: notify \| silent`, in every mode. With `silent`, replacing a clean line (S, or clean M) sends nothing and needs no ReleaseAck; dirty lines still send PutM. In every mode registration is then covering, not exact (see the note below the table). With `notify` today's rules hold unchanged | Line and region only: the modes would differ in eviction behavior, which confuses the comparison |
| 9 | New counters and result format (items 18, 5–8) | `diagnostics_v4` = v3 plus: messages and logical bytes per the [Traffic rules](../metrics.md#traffic-data-movement-and-invalidation), grouped by opcode × cause and by link class (cache→directory, directory→cache, cache→cache for FwdData, directory→memory, memory→directory) rather than per agent pair; and `forwarded_lines`, `permission_only_grants`, `silent_evictions`, `empty_probe_targets` (probe targets with no matching valid line). The result's `configuration` has 19 fields | Per agent-pair links: up to 18 × 18 entries per counter at 16 agents, with little use |
| 10 | Storage formula (item 4) | **Changed by Elliot:** tracking bits count entries only. Per table with S sets and W ways, tag T′ = T − floor(log2 S), and the table costs entries × entry bits. No replacement state is counted: no round-robin pointer, which today's formula counts as p(capacity), and no pseudo-LRU bits. The metrics example becomes 496 (line), 116 (region), and 616 (dual) instead of 500, 118, and 622. Equal-budget selection picks the largest whole number of sets that fits, so each mode lands within one set of the budget, and the achieved bits are reported as now | Claude's recommendation: also count replacement bits, S × p(W) for `round_robin` or S × (W − 1) for `tree_plru`, which keeps today's formula for fully associative tables. They are under 1% of the budget |
| 11 | Config fields | All new fields are required, as every field is today. Existing configs get values that reproduce today's behavior (listed below the table) | Optional fields with defaults: breaks the "all fields required" rule that keeps each run's configuration explicit |
| 12 | Latency estimate (item 19) | A script computes it from a run's counters and a published coefficient file; it never goes in `result.json` and is labeled "modeled". The model is additive: it assumes every message and memory access is sequential. That is close for this machine, which runs one operation at a time, but probes to several sharers could overlap in hardware, so state the assumption with every estimate. Report a coefficient sweep. RTL cycle fields stay outside this decision | Per-operation latency from the model: needs a timing model inside the functional model, which metrics forbids |
| 13 | Area and energy (item 20) | CACTI 7 (`make cacti`) at 22 nm, one table per CACTI array (details below the table). Report area, read and write energy per access, and leakage; dynamic energy = lookups × read energy + updates × write energy. Label it "CACTI estimate" and keep reporting `tracking_bits` | Synthesis with Genus: Elliot chose not to (item 17) |
| 14 | Headline comparison setup (item 27) | An experiment, not a rule: see the note below the table | `silent` as the headline: models directories that tolerate stale sharers, at the cost of extra probes |
| 15 | Software mode (item 32) | Accept the [Software baseline](../protocol.md#software-baseline-and-explicit-handoff) section as written, model only. Software caches use the same sets, ways, and replacement; the directory fields, `read_grant`, `dirty_transfer`, `upgrade_grant`, and `clean_eviction` are inactive. Counters per [metrics](../metrics.md#latency-and-software-maintenance); `tracking_bits` is 0. Its cost estimate C follows row 12's script rule. Generators emit the HANDOFFs software needs (no-ops in hardware modes); a workload that still cannot (`random`) gets no software column | Software in RTL: no directory to build, and the proposal's fallback allows model-only results |

Notes on the rows:

- **Row 5, tree pseudo-LRU.**
  - Fill the first invalid way in way order; otherwise follow the tree bits.
  - A node bit of 0 points to the victim in the lower-numbered half. Touching
    way w sets each node on its path to point away from w.
  - A cache touches a way on a hit and on a grant install. A directory table
    touches an entry on a demand lookup that finds or allocates it. Releases,
    probes, and changes to permission or presence touch nothing.
- **Row 6, direct forwarding.**
  - A probe sent for a demand names the requester.
  - A holder with the target line dirty sends FwdData (ID, target line, full
    data, dirty flag) to the requester. The requester installs it as its grant:
    dirty for a GetM, clean S for a GetS.
  - For a GetS the holder also sends the line as ProbeData, which the directory
    writes to memory, since S is clean and there is no O state.
  - ProbeDone tells the directory whether the holder forwarded. If it did not,
    the directory reads memory and grants as today.
  - The directory accepts the requester's Commit only after ProbeDone and any
    MemAck, so publication is unchanged.
  - GetM saves the MemWrite and the MemRead; GetS saves the MemRead.
  - Dirty lines other than the target, in a coarse probe's scope, still go to
    memory. A clean or absent target is read from memory as today. A clean M
    holder never forwards.
- **Row 8, covering registration.** Every cached copy is registered, but a
  registered agent may hold nothing.
  - The line and region invariant "every agent in a mask holds a line of the
    unit" applies only with `notify`. So does dual's "every registered agent
    holds the line"; "every valid region entry has a set presence bit" still
    holds.
  - Entries that track only stale copies remain until replacement or a later
    demand.
  - A probe to an agent without matching lines gets only ProbeDone, which is
    already legal.
  - Split counters follow directory state.
- **Row 11, values that reproduce today:** `agent_count: 2`, `cpu_agents: 1`,
  both cache sizes equal to the old value, ways equal to entries,
  `round_robin`, `memory`, `data`, `notify`.
- **Row 13, CACTI arrays.**
  - Tag bits come from row 10; the block is the entry's other bits, rounded up
    to bytes; associativity is the table's ways, using CACTI's fully associative
    option when there is one set.
  - CACTI has no tag-only directory array, so state this approximation. Check
    22 nm against CACTI 7's supported nodes when implementing.
- **Row 14, headline setup.**
  - Agents: 4 CPUs with 4,096-line caches (256 KB) and 1 accelerator with
    16,384 lines (1 MB).
  - Associativity: 8-way caches, 16-way directory tables, `tree_plru`.
  - Regions of 16 lines (1 KB); budgets `full` and `half`.
  - Protocol options: `read_grant: exclusive`, `dirty_transfer: forward`,
    `upgrade_grant: permission`; `clean_eviction: notify` as the headline and
    `silent` as a second column, as 0006 did for `read_grant`.
  - Today's small sizes stay as test configs.

## Consequences

- **Specs (on acceptance):**
  - Protocol:
    - scope: A agents, CPU and accelerator roles;
    - cache behavior: sets, replacement, silent eviction;
    - new messages: Upgrade, FwdData, a grant without data, and ProbeDone's
    "forwarded" bit;
    - demand transitions: the forward and Upgrade rows;
    - capacity and replacement: sets and replacement;
    - dual registration and the safety checks (row 8);
    - Planned evolution: items 1 and 3 become accepted, concurrency stays.
  - Configuration: the new fields, and the removal of
    `cache_lines_per_agent` and of two agents from "Fixed values".
  - Trace format: the agent and peer range.
  - Metrics:
    - the `diagnostics_v4` counter set (Traffic rules accepted for the model);
    - the storage formula;
    - the latency-estimate and CACTI reporting rules;
    - cache data storage summed per agent.
- **Model:**
  - Runtime agent count and masks.
  - Set-indexed lookup and victim choice. The indexing also replaces the linear
    scans that would slow down replay at 4K–64K lines.
  - The three protocol options, software mode, the new counters, config
    parsing, and the result format.
- **RTL:**
  - A generated `AGENTS`.
  - Set-indexed caches and directory tables with both replacement policies.
  - Direct forwarding: a cache-to-cache FwdData channel, and a requester that
    takes its grant from the directory or from the holder.
  - Upgrade and grants without data.
  - The new counters, checked against the model. Silent eviction
  and software mode are model only (Elliot's choice), so the RTL rejects
  `clean_eviction: silent` and `mode: software`.
- **Configs:** every config gains the new fields with the values that reproduce
  today. Elliot approves staging `configs/`. New small configs for 4 agents,
  set-associative tables, and each option.
- **Directed tests** (hand-counted), in each mode where they apply:
  - 3 sharers invalidated in agent-ID order;
  - a conflict eviction in a 2-way set, with each replacement policy;
  - a forwarded GetM (no memory traffic, dirty install) and a forwarded GetS
    (one MemWrite, no MemRead);
  - an Upgrade with a grant without data;
  - a silent eviction then a probe that finds nothing, and a dual split whose
    presence bit is stale;
  - software handoffs, valid and rejected.
- **Generators:**
  - N-agent versions of the patterns, roles set by `cpu_agents`.
  - Trace statistics per agent count ("regions touched by more than one
    agent").
  - HANDOFFs for software mode.
  - Larger presets for the headline sizes.
- **Scripts:** `tracking_bits` from row 10, budget selection with power-of-two
  sets, the latency and CACTI scripts, and the new experiment.
- **Regression:** existing cases unchanged; new cases at 4 agents and with the
  new options; run time grows with the agent count.
