# Hand-written test traces

These small traces exercise specific protocol cases. The C++ model checks line
mode (`make model-replay-test MODEL_REPLAY_TEST_FILTER=handoff`) and region
mode (`MODEL_REPLAY_TEST_FILTER=region-traces`), and the RTL is
checked against that model (`make sim TEST=line_trace`). Expected counters below
were calculated by hand. Region-mode rules are accepted
([0004](../../docs/decisions/0004-region-mode-acceptance.md)); the region values
are hand calculations checked against the model. Dual-mode rules are accepted
([0005](../../docs/decisions/0005-dual-mode-acceptance.md)); its values are
under [Dual mode](#dual-mode) (`MODEL_REPLAY_TEST_FILTER=dual-traces`). The
exclusive read grant ([0006](../../docs/decisions/0006-exclusive-read-grant.md))
has its own traces under [Exclusive read grant](#exclusive-read-grant). Software
mode is accepted and runs in the model only; its traces are under
[Software mode](#software-mode) (`MODEL_REPLAY_TEST_FILTER=software-traces`). The
three protocol options of 0007 run in the model, and direct forwarding and
Upgrade in the RTL too; their traces are under
[Protocol options](#protocol-options) (`MODEL_REPLAY_TEST_FILTER=option-traces`). See
[trace format](../../docs/trace-format.md).

## Producer/consumer handoff

Use [producer-consumer-v1.trace](producer-consumer-v1.trace) with
[default.yml](../../configs/default.yml). Change only mode for line,
region, dual, and software ([software-default.yml](../../configs/software/software-default.yml)).
The test trace's handoff range assumes 64-byte lines.

| seq | Action | Required result |
| --- | --- | --- |
| 0 | CPU writes eight bytes at 0x1000 | Latest value is 0x1122334455667788 |
| 1 | CPU reads its write | Returns 0x1122334455667788; private read hit |
| 2 | CPU publishes the line | Handoff completes before seq 3 |
| 3 | Accelerator reads | Returns 0x1122334455667788 |
| 4 | Accelerator overwrites those bytes | Latest value is 0x8877665544332211 |
| 5 | Accelerator publishes the line back | Handoff completes before seq 6 |
| 6 | CPU reads returned data | Returns 0x8877665544332211 |

After seq 0, bytes 0x1000 through 0x1007 are 88 77 66 55 44 33 22 11 in hex.
After seq 4 they are 11 22 33 44 55 66 77 88. Every other byte remains zero.

Hardware seq 0 obtains M; seq 3 cleans/downgrades the CPU; seq 4 invalidates its
copy; seq 6 cleans/downgrades the accelerator. Dual mode splits at seq 3: the
CPU's presence bit for the line becomes a line entry, and the region entry is
freed. No capacity eviction is needed.

Software seq 2 writes the dirty CPU line to memory. Seq 5 writes the accelerator
line and invalidates the CPU's retained clean copy. Without seq 2, the accelerator
reads zero. Without seq 5, the CPU reads its original value. Renumber records
when constructing either negative test; the second is
[software-missing-handoff-v1.trace](software-missing-handoff-v1.trace).

Hand-derived expectations under [the metric definitions](../../docs/metrics.md):

| Counter | line | region | dual | software |
| --- | ---: | ---: | ---: | ---: |
| read_ops / write_ops / handoff_ops | 3 / 2 / 2 | 3 / 2 / 2 | 3 / 2 / 2 | 3 / 2 / 2 |
| directory_demand_lookups | 4 | 4 | 4 | 0 |
| memory_line_reads | 4 | 4 | 4 | 3 |
| memory_line_writes | 2 | 2 | 2 | 2 |
| invalidated_lines.coherence | 1 | 1 | 1 | 0 |
| invalidated_lines.software | 0 | 0 | 0 | 1 |
| false_invalidated_lines | 0 | 0 | 0 | 0 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 | 0 / 0 |
| software_flush_lines | 0 | 0 | 0 | 2 |

The hardware write upgrade at seq 4 returns a full line, counting as a memory
read. The software write at seq 4 hits locally. These are specification
examples. The model's line-mode replay reproduces the line column exactly, and
its software-mode replay the software column. That
is a model-only check, not an RTL measurement. The region column is unchanged
by the accepted release rule, because this trace has no releases; the full
region counter set is under [Region mode](#region-mode).

This trace checks whether the agents see each other's writes. It does not test
the benefit of region tracking. The [region-mode traces](#region-mode) cover
same-region/different-line sharing and the [dual-mode traces](#dual-mode)
split-driven eviction. The [software traces](#software-mode) add omitted
maintenance and a rejected handoff. The line tests below cover boundaries
and dirty replacement. Keep bulk generated traces under `runs/` with their
configurations and seeds.

## Line-mode eviction

Use [line-evict-v1.trace](line-evict-v1.trace) with
[line-evict.yml](../../configs/line/line-evict.yml). Written for line mode; its
region-mode replay is under [Region mode](#region-mode). It has 2 cache
slots per agent and 2 directory entries. Unlike the producer/consumer trace,
it forces evictions and checks that dirty data survives them. Lines:
A 0x1000, B 0x1040, C 0x1080, D 0x10c0. `make line-rtl-test` runs all three
test traces on the RTL.

| seq | Record | What it exercises |
| --- | --- | --- |
| 0, 1 | CPU writes A, then B at offset 56 | Both cache slots and both directory entries fill (M, dirty) |
| 2 | Accel reads A | ProbeS with ProbeData; the CPU downgrades |
| 3 | Accel reads C | Directory full: ProbeI to both holders of A, including the requester itself, while it waits for its grant |
| 4 | Accel reads B | ProbeS with ProbeData again |
| 5 | Accel writes D, 2 bytes | Accel cache full: PutS of clean C frees its entry; D takes the slot |
| 6 | Accel writes B at offset 4 | Write to an S line: GetM (`upgrade_grant: data`), ProbeI of the CPU's clean S copy |
| 7 | Accel reads A | Accel cache full: PutM of dirty B |
| 8 | CPU reads C | Directory full: dirty victim D, so ProbeData and then MemWrite |
| 9, 10 | CPU reads D; accel reads B | More clean directory replacements; values written back at seq 7 and 8 return |
| 11 | Accel reads B at offset 56 | Read hit; the seq 1 bytes survived three writebacks |
| 12 | CPU reads A | Directory full: ProbeI of the CPU's own clean D while it waits |
| 13 | CPU reads B | Joins the accel as a sharer of B |
| 14 | CPU reads C | CPU cache full: PutS of clean A, which holds data (a PutS must carry none) |

The model's counters (`make model-run MODEL_CONFIG=configs/line/line-evict.yml
MODEL_TRACE=workloads/tests/line-evict-v1.trace`) equal a hand
derivation:
- 11 reads, 4 writes, 1 read hit, 13 data misses and 1 permission miss;
- 14 demand and 3 release lookups;
- 14 memory reads and 4 memory writes;
- 2 downgrades;
- invalidations: coherence 1, cache replacement 3, directory replacement 6;
- dirty writebacks: coherence 2, cache replacement 1, directory replacement 1.

The line pointer rules matter here. For example, at seq 9 the CPU installs D
in slot 1, because its pointer moved past slot 0 at seq 8.

## Line-mode boundaries and access sizes

Use [line-boundary-v1.trace](line-boundary-v1.trace) with
[default.yml](../../configs/default.yml) (64 KiB, 64-byte lines).
Written for line mode; its region-mode replay is under
[Region mode](#region-mode). It covers:
- line 0x0 and the top line 0xffc0, including the last byte 0xffff;
- every READ and WRITE size (1, 2, 4, 8) at several offsets;
- partial writes that must keep the other bytes;
- HANDOFF ranges ending at the top of memory, including all 64 KiB.

| seq | Record | Required result |
| --- | --- | --- |
| 0-3 | CPU writes 1 byte at 0x0, 2 at 0x2, 4 at 0x4, 8 at 0x8 | One miss, then write hits; byte 0x1 stays 0 |
| 4 | CPU reads 8 bytes at 0x0 | 0xd4e5f607b2c300a1 (byte 0x1 is 00) |
| 5-7 | Accel reads 1, 2 and 4 bytes in line 0x0 | ProbeS with ProbeData at seq 5, then hits; 0x0, 0xd4e5, 0x18171615 |
| 8-11 | Accel writes 1 byte at 0xffff, 2 at 0xfffc, 4 at 0xfff8, 8 at 0xffc0 | Top line M in the accel |
| 12-14 | CPU reads 0xfff8 (8), 0xffff (1), 0xffc0 (8) | ProbeS with ProbeData; 0x7f003c3d44332211, 0x7f, 0x0102030405060708 |
| 15 | CPU writes 1 byte at 0xfffe | Write to an S line: GetM; ProbeI of the accel's S copy |
| 16 | Accel reads 2 bytes at 0xfffe | ProbeS with ProbeData; 0x7fee |
| 17, 18 | HANDOFF of the top line, then of all of memory | No-ops in line mode; the ranges are valid |
| 19 | CPU reads 8 bytes at 0x8 | Hit on its S copy from seq 5 |

Model counters, which equal a hand count:
- 9 reads, 9 writes, 2 handoffs;
- 6 read hits, 6 write hits, 5 data misses, 1 permission miss;
- 6 demand lookups and 6 memory reads;
- 3 memory writes, 3 downgrades, 3 coherence dirty writebacks;
- 1 coherence invalidation.

## Line-RTL directed cases

The directed line-mode cases, and where each one is:

| Case | Test trace and seq |
| --- | --- |
| Dirty cache eviction (PutM) | line-evict seq 7 |
| Clean eviction (PutS) | line-evict seq 5 (an all-zero line) and seq 14 (a line holding data) |
| Directory replacement with a dirty holder | line-evict seq 8 |
| S-to-M upgrade with another sharer | line-evict seq 6; line-boundary seq 15 |
| M owner refetching its own evicted line | line-evict seq 7 (accel evicts dirty B), then seq 10 (accel reads B) |
| Boundary addresses at both ends of memory | line-boundary seq 0-16 |
| All access sizes | line-boundary seq 0-16 |

`make rtl-test` runs all three test traces, each with seeds 1, 2 and 3.

## Region mode

Region-only mode under [the protocol](../../docs/protocol.md) and
[0004](../../docs/decisions/0004-region-mode-acceptance.md), with 4 lines
(256 bytes) per region. These values are hand calculations from the
specification; the model replay checks all shared counters against them, with
the byte scoreboard checking data after every record. `make rtl-test` replays
every trace in this section on the RTL, with its config and seeds 1, 2 and 3,
checked against the model after every record.

Notation: CPU is agent 0, accel is agent 1. A cache is `[slot 0, slot 1]` with
each line's state (M\* is M and dirty) and `p` its next-slot pointer; `-` is an
invalid slot. `dir` lists the region table slots the same way, each entry as
region, state and mask. Every grant reads the target line from memory, so
memory_line_reads equals directory_demand_lookups in every trace here.

Counting rules from [metrics](../../docs/metrics.md):
- downgraded_lines counts every line a ProbeS changes from M to S;
  collateral_downgraded_lines is the subset that is not the demand's target line.
- invalidated_lines.coherence counts every line a demand's ProbeI invalidates;
  false_invalidated_lines is the subset that is not the demand's target line.
- region_directory_evictions counts reused valid entries; in region mode every one has
  cause directory_replacement. A slot freed by a last-line release and later
  reused is not an eviction.
- `peak_region_entries_live` is the most valid region entries at once.
- A release's last-line bit is set when the releasing cache holds no valid line
  of the victim's region other than the victim. The new target line is not yet
  in the cache, because the victim is released first.

### Same-region read sharing

[region-read-sharing-v1.trace](region-read-sharing-v1.trace),
[region-default.yml](../../configs/region/region-default.yml). No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads 0x1000 | GetS; region absent: GrantS | 0x1000 S{CPU} |
| 1 | Accel reads 0x1040 | GetS; S{CPU}: GrantS, no probe | 0x1000 S{CPU, accel} |

Final: one entry, region 0x1000 S{CPU, accel}; CPU holds 0x1000 S, accel holds
0x1040 S. Reads never conflict, so sharing a region costs no probes.

### Collateral downgrade

[region-collateral-downgrade-v1.trace](region-collateral-downgrade-v1.trace),
region-default.yml. No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes 0x1000 | GetM; absent: GrantM | M{CPU}; CPU 0x1000 M\* |
| 1 | CPU reads 0x1040 | GetS; CPU owns the region: GrantM, no probe | CPU adds 0x1040 M (clean) |
| 2 | Accel reads 0x1080 | GetS; ProbeS CPU over the region: ProbeData and MemWrite for 0x1000, 0x1040 downgraded, ProbeDone; GrantS | S{CPU, accel}; CPU 0x1000 S, 0x1040 S; accel 0x1080 S |
| 3 | Accel reads 0x1000 | GetS; S: GrantS, no probe; memory holds the seq 0 value | accel adds 0x1000 S |

Seq 2 downgrades 2 lines, both collateral (the CPU did not hold the target
0x1080), and writes back 1 dirty line. Final: region 0x1000 S{CPU, accel}; CPU
0x1000 S, 0x1040 S; accel 0x1080 S, 0x1000 S.

### False invalidation

[region-false-invalidation-v1.trace](region-false-invalidation-v1.trace),
region-default.yml. No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU reads 0x1000, then 0x1080 | GetS, GrantS each | S{CPU}; CPU 0x1000 S, 0x1080 S |
| 2 | Accel reads 0x1080 | GetS; GrantS, no probe | S{CPU, accel} |
| 3 | Accel writes 0x1080 | Permission miss; GetM; ProbeI CPU over the region: 0x1000 and 0x1080 invalidated (clean, no data), ProbeDone; GrantM | M{accel}; CPU empty; accel 0x1080 M\* |

Seq 3 invalidates 2 lines: 0x1080 is the real conflict, 0x1000 is the false
invalidation. Final: region 0x1000 M{accel}; accel 0x1080 M\*; CPU empty.

### Upgrade promotion

[region-upgrade-promotion-v1.trace](region-upgrade-promotion-v1.trace),
region-default.yml. No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU reads 0x1000, then 0x1040 | GetS, GrantS each | S{CPU}; both lines S |
| 2 | CPU writes 0x1000 | Permission miss; GetM; no other holder, so no probe; GrantM; 0x1040 promoted to M, clean | M{CPU}; 0x1000 M\*, 0x1040 M |
| 3 | CPU writes 0x1040 | Write hit, no directory request | 0x1040 M\* |

Promotion is safe because the GetM removed every other holder of the region
before the grant. Final: region 0x1000 M{CPU}; CPU 0x1000 M\*, 0x1040 M\*.
Promotion with another sharer present, and on a write miss rather than a
permission miss, is in [Write-miss promotion](#write-miss-promotion) and the
line-evict replay below (seq 5 and 6).

### Owner miss

[region-owner-miss-v1.trace](region-owner-miss-v1.trace), region-default.yml.
No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes 0x1000 | GetM; absent: GrantM | M{CPU}; 0x1000 M\* |
| 1 | CPU reads 0x1040 | GetS; CPU owns the region: GrantM, no probe | 0x1040 M (clean) |
| 2 | CPU writes 0x1040 | Write hit | 0x1040 M\* |

Line mode would grant S at seq 1 and take a permission miss at seq 2. Final:
region 0x1000 M{CPU}; CPU 0x1000 M\*, 0x1040 M\*.

### Releases

[region-release-v1.trace](region-release-v1.trace) with
[region-evict.yml](../../configs/region/region-evict.yml) (2 cache slots, 2 region
entries). Region A 0x1000 has lines A0-A3 (0x1000, 0x1040, 0x1080, 0x10c0);
region B 0x1100 has B0 0x1100. All pointers start at 0.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A0 | GetS; A absent, dir slot 0; GrantS | CPU [A0 S, -] p1; dir [A S{CPU}, -] p1 |
| 1 | CPU reads B0 | GetS; B absent, dir slot 1; GrantS | CPU [A0 S, B0 S] p0; dir [A S{CPU}, B S{CPU}] p0 |
| 2 | CPU reads A1 | Victim slot 0, A0, the CPU's only A line: PutS with the last-line bit set; A's mask empties and the entry is freed (pointer stays 0); ReleaseAck. GetS A1: A absent, the scan from p0 finds slot 0 free; GrantS. Not an eviction | CPU [A1 S, B0 S] p1; dir [A S{CPU}, B S{CPU}] p1 |
| 3 | CPU reads A2 | Victim slot 1, B0, the only B line: PutS, bit set; B freed. GetS A2: GrantS | CPU [A1 S, A2 S] p0; dir [A S{CPU}, -] p1 |
| 4 | CPU reads A3 | Victim slot 0, A1; the CPU still holds A2: PutS, bit clear, entry unchanged. GetS A3: GrantS | CPU [A3 S, A2 S] p1; dir unchanged |
| 5 | Accel writes B0 | GetM; B absent, the scan from p1 finds slot 1 free; GrantM, no probe | accel [B0 M\*, -] p1; dir [A S{CPU}, B M{accel}] p0 |
| 6 | Accel writes A0 | GetM; A S{CPU}: ProbeI CPU over A: A2 and A3 invalidated (both false), ProbeDone; GrantM | CPU [-, -] p1; accel [B0 M\*, A0 M\*] p0; dir [A M{accel}, B M{accel}] p0 |

Seq 5 and 6 contrast the two release outcomes: B, freed by the last-line
release at seq 3, needs no probe, while A, kept by the non-last release at seq
4, still sends one. Live entries peak at 2; seq 2 drops to 1 between the free
and the new allocation.

### Region table replacement

[region-table-evict-v1.trace](region-table-evict-v1.trace), region-evict.yml.
Regions A 0x1000 (A0 0x1000, A1 0x1040), B 0x1100 (B0) and C 0x1200 (C0). All
pointers start at 0.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A0 | GetM; A absent, dir slot 0; GrantM | CPU [A0 M\*, -] p1; dir [A M{CPU}, -] p1 |
| 1 | CPU reads A1 | GetS; CPU owns A: GrantM | CPU [A0 M\*, A1 M] p0 |
| 2 | Accel reads B0 | GetS; B absent, dir slot 1; GrantS | accel [B0 S, -] p1; dir [A M{CPU}, B S{accel}] p0 |
| 3 | Accel reads C0 | GetS; C absent, table full, victim slot 0 (A): ProbeI CPU over A: ProbeData and MemWrite for A0, A1 invalidated (clean), ProbeDone; C takes slot 0; GrantS | CPU [-, -] p0; accel [B0 S, C0 S] p0; dir [C S{accel}, B S{accel}] p1 |
| 4 | CPU reads A0 | GetS; A absent, table full, victim slot 1 (B): ProbeI accel: B0 invalidated, ProbeDone; A takes slot 1; GrantS returns the value written back at seq 3 | CPU [A0 S, -] p1; accel [-, C0 S] p0; dir [C S{accel}, A S{CPU}] p0 |

Seq 3 evicts a region with one dirty and one clean line; seq 4 evicts a clean
region. Both are directory evictions, and their invalidations and writeback
are counted under directory_replacement, not coherence.

### Region boundaries

[region-boundary-v1.trace](region-boundary-v1.trace), region-default.yml. Line
0x10c0 is the last line of region 0x1000; line 0x1100 is the first of region
0x1100. No replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes 0x10f8 (line 0x10c0) | GetM; region 0x1000 absent: GrantM | 0x1000 M{CPU}; CPU 0x10c0 M\* |
| 1 | CPU writes 0x1100 | GetM; region 0x1100 absent, a second entry: GrantM | 0x1100 M{CPU}; CPU 0x1100 M\* |
| 2 | Accel reads 0x10f8 | GetS; ProbeS CPU over region 0x1000: ProbeData and MemWrite for 0x10c0 only, ProbeDone; GrantS | 0x1000 S{CPU, accel}; CPU 0x1100 still M\* |
| 3 | Accel reads 0x1100 | GetS; ProbeS CPU over region 0x1100: ProbeData and MemWrite for 0x1100, ProbeDone; GrantS | 0x1100 S{CPU, accel} |

Final: both regions S{CPU, accel}; each cache holds 0x10c0 S and 0x1100 S. A
wrong region boundary would merge the two lines into one entry: peak 1, an
owner miss at seq 1, and a collateral downgrade at seq 2.

### Last dirty line released

[region-last-dirty-release-v1.trace](region-last-dirty-release-v1.trace) with
[region-one-slot.yml](../../configs/region/region-one-slot.yml) (1 cache slot, 1
region entry). Region 0x1000 has A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; absent: GrantM | M{CPU}; CPU [A M\*] |
| 1 | CPU reads B | Victim A, dirty, the CPU's only line of the region: PutM with the last-line bit set, MemWrite; the entry is freed; ReleaseAck. GetS B: region absent: GrantS | S{CPU}; CPU [B S] |
| 2 | Accel reads A | GetS; S: GrantS returns the seq 1 writeback | S{CPU, accel}; accel [A S] |
| 3 | CPU writes B | Permission miss; GetM; ProbeI accel: A invalidated (false), ProbeDone; GrantM | M{CPU}; CPU [B M\*]; accel [-] |
| 4 | Accel reads B | Free slot, no release. GetS; ProbeS CPU: ProbeData and MemWrite for B, downgraded (the target, not collateral); GrantS | S{CPU, accel} |

The release frees the entry before the GetS, so seq 1 gets S. Keeping the
CPU registered as owner would wrongly grant M.

### Write-miss promotion

[region-write-miss-promotion-v1.trace](region-write-miss-promotion-v1.trace),
region-default.yml. Region 0x1000 has A 0x1000, B 0x1040 and C 0x1080. No
replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads B | GetS; absent: GrantS | S{CPU}; CPU B S |
| 1 | Accel reads C | GetS; S: GrantS, no probe | S{CPU, accel}; accel C S |
| 2 | CPU writes A | Data miss; GetM; ProbeI accel over the region: C invalidated (false), ProbeDone; GrantM; the CPU's B promoted to M, clean | M{CPU}; CPU B M, A M\*; accel empty |
| 3 | CPU writes B | Write hit on promoted B | B M\* |
| 4 | Accel reads B | GetS; ProbeS CPU: ProbeData and MemWrite for A, then B, both downgraded (A collateral), ProbeDone; GrantS | S{CPU, accel} |

The GrantM promotes B even though the target A was absent, and only after the
accel has lost permission.

### Dirty lines in reverse address order

[region-reverse-dirty-v1.trace](region-reverse-dirty-v1.trace),
region-default.yml. Region 0x0 has lines 0x0, 0x40, 0x80 and 0xc0. No
replacement occurs.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0-2 | CPU writes 0xc0, 0x80, then 0x0 | GetM, GrantM each; the CPU owns the region after seq 0 | M{CPU}; CPU [0xc0 M\*, 0x80 M\*, 0x0 M\*] |
| 3 | Accel reads 0x40 | GetS; ProbeS CPU over the region, in address order: ProbeData and MemWrite for 0x0, 0x80, then 0xc0, all downgraded (all collateral), ProbeDone; GrantS | S{CPU, accel}; accel 0x40 S |
| 4 | Accel writes 0x40 | Permission miss; GetM; ProbeI CPU: 0x0, 0x80 and 0xc0 invalidated (clean, all false), ProbeDone; GrantM | M{accel}; CPU empty; accel 0x40 M\* |
| 5 | CPU reads 0x0 | GetS; ProbeS accel: ProbeData and MemWrite for 0x40, downgraded (collateral); GrantS returns the seq 3 writeback | S{CPU, accel} |
| 6, 7 | CPU reads 0xc0, then 0x40 | GetS; S: GrantS each, returning the seq 3 and seq 5 writebacks | CPU 0x0, 0xc0, 0x40 S |

The writeback order at seq 3 is the reverse of slot order. Counters and data
are the same in either order. A slot-order probe is caught by the address-order
assertions (`DataOrder_A` and `PrespKey_A` on probe data, `ScanOrder_A` on
local changes; see [tb/assertions/](../../tb/assertions/README.md)) and by the
DPI check of memory-write order against the model.

### Requester as replacement victim

[region-requester-victim-v1.trace](region-requester-victim-v1.trace) with
[region-one-entry.yml](../../configs/region/region-one-entry.yml) (1 region entry).
Region 0x0 has 0x0 and 0xc0; 0x100 is in region 0x100.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes 0xc0, then 0x0 | GetM, GrantM each | dir [0x0 M{CPU}]; CPU 0xc0 M\*, 0x0 M\* |
| 2 | CPU reads 0x100 | GetS; 0x100 absent, table full, victim region 0x0: ProbeI the requester over region 0x0: ProbeData and MemWrite for 0x0, then 0xc0, both invalidated, ProbeDone; 0x100 takes the entry; GrantS | dir [0x100 S{CPU}]; CPU 0x100 S |
| 3 | CPU reads 0xc0 | GetS; victim region 0x100: ProbeI the CPU: 0x100 invalidated, ProbeDone; GrantS returns the seq 2 writeback | dir [0x0 S{CPU}]; CPU 0xc0 S |
| 4 | Accel reads 0x0 | GetS; S: GrantS, no probe, returns the seq 2 writeback | dir [0x0 S{CPU, accel}] |

The CPU serves the probe while its own GetS waits; the probe covers the victim
region, not the requested line. The invalidations and writebacks are all
directory replacement, so none is a false invalidation.

### Existing test traces in region mode

[producer-consumer-v1.trace](producer-consumer-v1.trace) and
[line-boundary-v1.trace](line-boundary-v1.trace) on region-default.yml touch
one line per region (0x1000; 0x0 and 0xffc0), so region mode makes the same
transitions as line mode. Their counts equal the line counts, with 0 false
invalidations, collateral downgrades and directory evictions, and peaks of 1
and 2 entries.

[line-evict-v1.trace](line-evict-v1.trace) on region-evict.yml. Lines A-D are
all in region 0x1000, so only one entry (dir slot 0) is ever used and E has no
effect; this equals line-evict.yml with mode region. Pointers start at 0.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; absent: GrantM | M{CPU}; CPU [A M\*, -] p1 |
| 1 | CPU writes B | GetM; CPU owns the region: GrantM, no probe | CPU [A M\*, B M\*] p0 |
| 2 | Accel reads A | GetS; ProbeS CPU: ProbeData and MemWrite for A, then B; both S (B collateral); GrantS | S{CPU, accel}; CPU [A S, B S]; accel [A S, -] p1 |
| 3 | Accel reads C | GetS; GrantS. Same region, so no directory replacement | accel [A S, C S] p0 |
| 4 | Accel reads B | Victim A, accel still holds C: PutS, bit clear; GetS; GrantS | accel [B S, C S] p1 |
| 5 | Accel writes D | Victim C, accel holds B: PutS, bit clear; GetM; ProbeI CPU: A and B invalidated (both false), ProbeDone; GrantM; accel's B promoted to M | M{accel}; CPU [-, -] p0; accel [B M, D M\*] p0 |
| 6 | Accel writes B | Write hit on promoted B (a permission miss in line mode) | accel [B M\*, D M\*] |
| 7 | Accel reads A | Victim B, dirty, accel holds D: PutM, bit clear, MemWrite; entry unchanged; GetS; accel owns the region: GrantM | accel [A M, D M\*] p1 |
| 8 | CPU reads C | GetS; ProbeS accel: A downgraded, ProbeData and MemWrite for D, D downgraded (both collateral); GrantS | S{CPU, accel}; CPU [C S, -] p1; accel [A S, D S] |
| 9 | CPU reads D | GetS; GrantS returns 0xbeef, written back at seq 8 | CPU [C S, D S] p0 |
| 10 | Accel reads B | Victim D, accel holds A: PutS, bit clear; GetS; GrantS returns the seq 7 writeback | accel [A S, B S] p0 |
| 11 | Accel reads B at offset 56 | Read hit | unchanged |
| 12 | CPU reads A | Victim C, CPU holds D: PutS, bit clear; GrantS | CPU [A S, D S] p1 |
| 13 | CPU reads B | Victim D, CPU holds A: PutS, bit clear; GrantS | CPU [A S, B S] p0 |
| 14 | CPU reads C | Victim A, CPU holds B: PutS, bit clear; GrantS | CPU [C S, B S] p1 |

Final: dir [0x1000 S{CPU, accel}, -] p1; CPU [C S, B S] p1; accel [A S, B S]
p0. Compared with line mode: no directory replacement (the four lines share
one entry, where line mode needs four entries in a 2-entry table), so more
lines stay cached and are later released; one
fewer demand lookup (seq 6 hits); and 2 false invalidations.

Two replays use one-line regions (R=1), which track the same units as line
mode but take capacity from E, not L, and set the last-line bit on every
release:
- line-boundary-v1.trace on
  [region-r1-one-slot.yml](../../configs/region/region-r1-one-slot.yml) (1 cache slot,
  E=1, L=16). Seq 8 and seq 19 each release the only cached line and replace
  the only entry, and seq 19 misses where line mode hits. Expected reads are
  unchanged.
- line-evict-v1.trace on [region-r1-evict.yml](../../configs/region/region-r1-evict.yml)
  (2 cache slots, E=2, L=1). It makes the line-mode transitions of
  line-evict.yml, so its counts equal the
  [line-mode values](#line-mode-eviction), with 5 directory evictions and a
  peak of 2 entries.

### Region counters

New traces (share, collateral, false, promotion, owner, release, table, boundary
in the order above):

| Counter | share | collateral | false | promotion | owner | release | table | boundary |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| read_ops | 2 | 3 | 3 | 2 | 1 | 5 | 4 | 2 |
| write_ops | 0 | 1 | 1 | 2 | 2 | 2 | 1 | 2 |
| handoff_ops | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| cache_read_hits | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| cache_write_hits | 0 | 0 | 0 | 1 | 1 | 0 | 0 | 0 |
| cache_data_misses | 2 | 4 | 3 | 2 | 2 | 7 | 5 | 4 |
| cache_permission_misses | 0 | 0 | 1 | 1 | 0 | 0 | 0 | 0 |
| directory_demand_lookups | 2 | 4 | 4 | 3 | 2 | 7 | 5 | 4 |
| directory_release_lookups | 0 | 0 | 0 | 0 | 0 | 3 | 0 | 0 |
| memory_line_reads | 2 | 4 | 4 | 3 | 2 | 7 | 5 | 4 |
| memory_line_writes | 0 | 1 | 0 | 0 | 0 | 0 | 1 | 2 |
| downgraded_lines | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 2 |
| invalidated_lines.coherence | 0 | 0 | 2 | 0 | 0 | 2 | 0 | 0 |
| invalidated_lines.cache_replacement | 0 | 0 | 0 | 0 | 0 | 3 | 0 | 0 |
| invalidated_lines.directory_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 3 | 0 |
| dirty_writeback_lines.coherence | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 2 |
| dirty_writeback_lines.cache_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| dirty_writeback_lines.directory_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 1 | 0 |
| false_invalidated_lines | 0 | 0 | 1 | 0 | 0 | 2 | 0 | 0 |
| collateral_downgraded_lines | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 0 |
| region_directory_evictions | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 0 |
| peak_region_entries_live | 1 | 1 | 1 | 1 | 1 | 2 | 2 | 2 |

Existing traces in region mode:

| Counter | producer-consumer | line-evict | line-boundary |
| --- | ---: | ---: | ---: |
| read_ops | 3 | 11 | 9 |
| write_ops | 2 | 4 | 9 |
| handoff_ops | 2 | 0 | 2 |
| cache_read_hits | 1 | 1 | 6 |
| cache_write_hits | 0 | 1 | 6 |
| cache_data_misses | 3 | 13 | 5 |
| cache_permission_misses | 1 | 0 | 1 |
| directory_demand_lookups | 4 | 13 | 6 |
| directory_release_lookups | 0 | 7 | 0 |
| memory_line_reads | 4 | 13 | 6 |
| memory_line_writes | 2 | 4 | 3 |
| downgraded_lines | 2 | 4 | 3 |
| invalidated_lines.coherence | 1 | 2 | 1 |
| invalidated_lines.cache_replacement | 0 | 7 | 0 |
| invalidated_lines.directory_replacement | 0 | 0 | 0 |
| dirty_writeback_lines.coherence | 2 | 3 | 3 |
| dirty_writeback_lines.cache_replacement | 0 | 1 | 0 |
| dirty_writeback_lines.directory_replacement | 0 | 0 | 0 |
| false_invalidated_lines | 0 | 2 | 0 |
| collateral_downgraded_lines | 0 | 3 | 0 |
| region_directory_evictions | 0 | 0 | 0 |
| peak_region_entries_live | 1 | 1 | 2 |

Edge cases (last-dirty, write-miss, reverse-dirty and requester-victim in the
order above; line-boundary on region-r1-one-slot; line-evict on region-r1-evict):

| Counter | last-dirty | write-miss | reverse-dirty | requester-victim | r1-one-slot | r1-evict |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| read_ops | 3 | 3 | 4 | 3 | 9 | 11 |
| write_ops | 2 | 2 | 4 | 2 | 9 | 4 |
| handoff_ops | 0 | 0 | 0 | 0 | 2 | 0 |
| cache_read_hits | 0 | 0 | 0 | 0 | 5 | 1 |
| cache_write_hits | 0 | 1 | 0 | 0 | 6 | 0 |
| cache_data_misses | 4 | 4 | 7 | 5 | 6 | 13 |
| cache_permission_misses | 1 | 0 | 1 | 0 | 1 | 1 |
| directory_demand_lookups | 5 | 4 | 8 | 5 | 7 | 14 |
| directory_release_lookups | 1 | 0 | 0 | 0 | 2 | 3 |
| memory_line_reads | 5 | 4 | 8 | 5 | 7 | 14 |
| memory_line_writes | 2 | 2 | 4 | 2 | 3 | 4 |
| downgraded_lines | 1 | 2 | 4 | 0 | 3 | 2 |
| invalidated_lines.coherence | 1 | 1 | 3 | 0 | 1 | 1 |
| invalidated_lines.cache_replacement | 1 | 0 | 0 | 0 | 2 | 3 |
| invalidated_lines.directory_replacement | 0 | 0 | 0 | 3 | 2 | 6 |
| dirty_writeback_lines.coherence | 1 | 2 | 4 | 0 | 3 | 2 |
| dirty_writeback_lines.cache_replacement | 1 | 0 | 0 | 0 | 0 | 1 |
| dirty_writeback_lines.directory_replacement | 0 | 0 | 0 | 2 | 0 | 1 |
| false_invalidated_lines | 1 | 1 | 3 | 0 | 0 | 0 |
| collateral_downgraded_lines | 0 | 1 | 4 | 0 | 0 | 0 |
| region_directory_evictions | 0 | 0 | 0 | 2 | 2 | 5 |
| peak_region_entries_live | 1 | 1 | 1 | 1 | 1 | 2 |

## Dual mode

Dual mode under [the protocol](../../docs/protocol.md#dual-grain-mode) and
[0005](../../docs/decisions/0005-dual-mode-acceptance.md), with 4 lines per
region. These values are hand calculations from the specification, made before
running the model. The model replay (`MODEL_REPLAY_TEST_FILTER=dual-traces`)
checks all shared counters against them, with the byte scoreboard checking data
after every record. `make rtl-test` runs these traces on the RTL and checks
the same counters.

Notation: CPU is agent 0, accel is agent 1. In every trace but the release one,
a cache has room for every line it uses, so there are no cache releases. A
region entry is written `R(owner){present lines}`, a line entry like a line-mode
entry (`M{CPU}`, `S{CPU, accel}`, `U`). Line names are listed with each trace.
Every grant reads the target line from memory, so memory_line_reads equals
directory_demand_lookups in every trace here.

Counting rules beyond [region mode](#region-mode):
- Every dual probe is LINE scope, so false_invalidated_lines and
  collateral_downgraded_lines are 0 in every trace.
- A split counts one split_line_allocations. It also counts one
  split_owner_transfers when the owner's presence bit was set, because then the
  owner is probed.
- A split whose last presence bit clears frees the region entry in the same
  Commit that publishes the line entry. Freeing is not an eviction.
- line_directory_evictions and region_directory_evictions count only reused
  valid entries. A line-table victim made room for a split is cause
  `split_replacement`; a region-table victim is `directory_replacement`.
- The owner's GetS gets GrantM, so a later write to that line hits and is not a
  permission miss.

### Private region

[dual-private-v1.trace](dual-private-v1.trace),
[dual-default.yml](../../configs/dual/dual-default.yml). Lines A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | GetS; no entry: region entry for the CPU, A present; GrantM | R(CPU){A}; CPU A M |
| 1 | CPU reads B | GetS; CPU owns the region: GrantM, no probe | R(CPU){A, B}; CPU B M |
| 2, 3 | CPU writes A, then B | Write hits in M, no directory request | A M\*, B M\* |
| 4 | CPU reads A | Read hit | unchanged |

Final: one region entry R(CPU){A, B}, no line entries. Line mode would grant S
at seq 0 and 1 and take two permission misses at seq 2 and 3.

### Split on a read of a dirty line

[dual-split-read-v1.trace](dual-split-read-v1.trace), dual-default.yml. Lines A
0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes A, then B | GetM, GrantM each; the CPU owns the region | R(CPU){A, B}; A M\*, B M\* |
| 2 | Accel reads A | GetS; no line entry, region owned by the CPU: split. New line entry for A; the CPU's bit for A is set, so clear it and start M{CPU}. ProbeS CPU for line A only: ProbeData and MemWrite, A downgraded, ProbeDone. GrantS | R(CPU){B}; A S{CPU, accel}; CPU A S, B M\*; accel A S |
| 3 | CPU writes B at offset 8 | Write hit in M: the split did not touch B | B M\* |

Final: R(CPU){B}, line entry A S{CPU, accel}. One probe, one downgrade, one
writeback; region mode would have downgraded B too.

### Split on a write

[dual-split-write-v1.trace](dual-split-write-v1.trace), dual-default.yml. Lines
A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes A, then B | GetM, GrantM each | R(CPU){A, B} |
| 2 | Accel writes A | GetM; split as above, start M{CPU}. ProbeI CPU for line A only: ProbeData and MemWrite, A invalidated, ProbeDone. GrantM | R(CPU){B}; A M{accel}; CPU B M\*; accel A M\* |
| 3 | CPU reads B | Read hit: B was not probed | unchanged |

Final: R(CPU){B}, line entry A M{accel}. The one invalidation is the target, so
there is no false invalidation.

### Split on a line the owner does not hold

[dual-split-absent-v1.trace](dual-split-absent-v1.trace), dual-default.yml.
Lines A 0x1000 (the CPU's) and B 0x1040 (nobody's).

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; absent: GrantM | R(CPU){A} |
| 1 | Accel reads B | GetS; no line entry, region owned by the CPU: split. The CPU's bit for B is clear, so the new line entry starts U. No probe. GrantS | R(CPU){A}; B S{accel} |
| 2 | Accel writes B | Permission miss; GetM; line entry S{accel}: no other holder, no probe; GrantM | B M{accel} |
| 3 | CPU reads A | Read hit; the CPU keeps A | unchanged |

Final: R(CPU){A}, line entry B M{accel}. The split allocated a line entry but
transferred nothing from the owner.

### Line entry takes precedence over the owner's region

[dual-line-precedence-v1.trace](dual-line-precedence-v1.trace), dual-default.yml.
Lines A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes A, then B | GetM, GrantM each | R(CPU){A, B} |
| 2 | Accel writes A | Split on write: ProbeI CPU for A, ProbeData and MemWrite; GrantM | R(CPU){B}; A M{accel}; CPU A invalid |
| 3 | CPU reads A | Data miss by the region owner; GetS. The line entry for A is found, so it wins over the CPU's region entry: M{accel}, ProbeS accel, ProbeData and MemWrite, A downgraded; GrantS | R(CPU){B}; A S{accel, CPU}; CPU A S; accel A S |

Final: R(CPU){B}, line entry A S{accel, CPU}. The region route would have granted
M with the accel still holding A and set A's presence bit as well, tracking the
line twice.

### Owner release, then another agent's own region entry

[dual-release-v1.trace](dual-release-v1.trace) with
[dual-one-slot.yml](../../configs/dual/dual-one-slot.yml) (1 cache slot). Region A
0x1000 has line A0 0x1000; region B 0x1100 has B0 0x1100.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A0 | GetM; absent: GrantM | R_A(CPU){A0}; CPU [A0 M\*] |
| 1 | CPU reads B0 | Victim A0, dirty: PutM, MemWrite. A0 is a present line of the owner, so clear its bit; none remains, so free R_A. ReleaseAck. GetS B0: absent: GrantM | R_B(CPU){B0}; CPU [B0 M] |
| 2 | Accel reads A0 | GetS; no line entry, no region entry: new region entry for the accel, GrantM with the seq 1 writeback; no split | R_A(accel){A0}, R_B(CPU){B0}; accel [A0 M] |

Final: two region entries, no line entries. Without the release freeing R_A,
seq 2 would split.

### A split that empties the presence vector

[dual-split-empties-v1.trace](dual-split-empties-v1.trace), dual-default.yml.
Lines A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; absent: GrantM | R(CPU){A} |
| 1 | Accel reads A | GetS; split: clear the CPU's only bit, line entry M{CPU}; ProbeS CPU for A, ProbeData and MemWrite; GrantS. No bit remains: free the region entry at Commit | A S{CPU, accel}; no region entry |
| 2 | Accel reads B | GetS; no line entry, no region entry: new region entry for the accel, GrantM; no split | R(accel){B}; A S{CPU, accel} |
| 3 | Accel writes B | Write hit in M | accel B M\* |

Final: R(accel){B}, line entry A S{CPU, accel}. If seq 1 left an empty region
entry owned by the CPU, seq 2 would split.

### Region replacement keeps line entries

[dual-region-evict-v1.trace](dual-region-evict-v1.trace) with
[dual-small-e.yml](../../configs/dual/dual-small-e.yml) (1 region entry). Region A
0x1000 has A0 0x1000, A1 0x1040, A2 0x1080; region B 0x1100 has B0 0x1100.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0-2 | CPU writes A0, A1, then A2 | GetM, GrantM each; the CPU owns A | R_A(CPU){A0, A1, A2}; all M\* |
| 3 | Accel reads A0 | GetS; split: line entry A0 M{CPU}; ProbeS CPU: ProbeData and MemWrite, A0 downgraded; GrantS | R_A(CPU){A1, A2}; A0 S{CPU, accel} |
| 4 | Accel reads B0 | GetS; B absent, region table full, victim R_A: LINE-scope ProbeI to the CPU for A1, then A2 (each ProbeData and MemWrite, invalidated), ProbeDone each. The line entry for A0 and the CPU's and accel's copies of A0 are untouched. B takes the slot; GrantM | R_B(accel){B0}; A0 S{CPU, accel}; CPU A0 S only |
| 5 | CPU reads A0 | Read hit: A0 survived the replacement | unchanged |
| 6 | CPU reads A1 | GetS; no line entry for A1, region A absent, table full, victim R_B: ProbeI accel for B0 (clean, invalidated). A takes the slot, owner CPU, A1 present; GrantM returns the seq 4 writeback | R_A(CPU){A1}; A0 S{CPU, accel}; accel A0 S only |

Final: R_A(CPU){A1}, line entry A0 S{CPU, accel}. Seq 4 sends two ProbeIs, not
a REGION-scope probe, so the CPU's clean A0 is not invalidated.

### Split replacement

[dual-split-victim-v1.trace](dual-split-victim-v1.trace) with
[dual-small-l.yml](../../configs/dual/dual-small-l.yml) (1 line entry). Lines A
0x1000 and B 0x1040 in region 0x1000.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes A, then B | GetM, GrantM each | R(CPU){A, B} |
| 2 | Accel writes A | Split on write: the line table has a free slot. ProbeI CPU for A, ProbeData and MemWrite; GrantM | R(CPU){B}; A M{accel}; accel A M\* |
| 3 | Accel reads B | GetS; split. The line table is full: victim A M{accel}: ProbeI accel, ProbeData and MemWrite, A invalidated (cause split_replacement). New entry for B; the CPU's bit is set, so M{CPU}; ProbeS CPU, ProbeData and MemWrite, B downgraded (coherence); GrantS. No bit remains: free the region entry | B S{CPU, accel}; no region entry; CPU B S; accel B S |
| 4 | CPU reads A | GetS; no line entry for A, no region entry: new region entry for the CPU, GrantM returns the seq 3 writeback | R(CPU){A}; B S{CPU, accel} |

Final: R(CPU){A}, line entry B S{CPU, accel}. The victim's dirty write and
invalidation are split_replacement; the probe of the owner for the new line is
coherence.

### Existing line traces in dual mode

[producer-consumer-v1.trace](producer-consumer-v1.trace),
[line-evict-v1.trace](line-evict-v1.trace) and
[line-boundary-v1.trace](line-boundary-v1.trace) on dual-default.yml. This
config's 8 cache slots and 16 line entries are never full, so
[line-evict-v1.trace](line-evict-v1.trace) takes no cache or directory
replacement here.

Producer/consumer, with L the line 0x1000 (see the [first section](#producerconsumer-handoff)):

| seq | Messages | Directory after |
| --- | --- | --- |
| 0 | CPU write: GetM, absent: GrantM | R(CPU){L} |
| 3 | Accel read: split; ProbeS CPU, ProbeData and MemWrite; GrantS; region entry freed | L S{CPU, accel} |
| 4 | Accel write: permission miss; GetM; ProbeI CPU (clean); GrantM | L M{accel} |
| 6 | CPU read: GetS; ProbeS accel, ProbeData and MemWrite; GrantS | L S{accel, CPU} |

Seq 1, 2 and 5 are a read hit and two no-op handoffs.

Line-boundary: A is line 0x0, T the top line 0xffc0 (region 0xff00).

| seq | Messages | Directory after |
| --- | --- | --- |
| 0 | CPU write: GetM; absent: GrantM. Seq 1-4 hit | R_0(CPU){A} |
| 5 | Accel read: split; ProbeS CPU, ProbeData and MemWrite; GrantS; region entry freed. Seq 6, 7 hit | A S{CPU, accel} |
| 8 | Accel write: GetM; absent: GrantM. Seq 9-11 hit | R_ff(accel){T} |
| 12 | CPU read: split; ProbeS accel, ProbeData and MemWrite; GrantS; region entry freed. Seq 13, 14 hit | T S{accel, CPU} |
| 15 | CPU write: permission miss; GetM; ProbeI accel (clean); GrantM | T M{CPU} |
| 16 | Accel read: GetS; ProbeS CPU, ProbeData and MemWrite; GrantS | T S{CPU, accel} |
| 19 | CPU read of A: hit | unchanged |

Seq 17 and 18 are no-op handoffs.

Line-evict: A 0x1000, B 0x1040, C 0x1080, D 0x10c0, all in region 0x1000.

| seq | Record | Messages | Directory after |
| --- | --- | --- | --- |
| 0, 1 | CPU writes A, then B | GetM, GrantM each | R(CPU){A, B} |
| 2 | Accel reads A | Split, A present: ProbeS CPU, ProbeData and MemWrite; GrantS | R(CPU){B}; A S{CPU, accel} |
| 3 | Accel reads C | Split, C absent at the owner: line entry from U; no probe; GrantS | C S{accel} |
| 4 | Accel reads B | Split, B present: ProbeS CPU, ProbeData and MemWrite; GrantS; no bit remains: region entry freed | B S{CPU, accel} |
| 5 | Accel writes D | No line entry, no region entry: new region entry for the accel; GrantM | R(accel){D} |
| 6 | Accel writes B at offset 4 | Permission miss; GetM; line entry S{CPU, accel}: ProbeI CPU (clean); GrantM | B M{accel} |
| 7 | Accel reads A | Read hit (S) | unchanged |
| 8 | CPU reads C | GetS; line entry C S{accel}: GrantS | C S{accel, CPU} |
| 9 | CPU reads D | Split, D present at the accel: ProbeS accel, ProbeData and MemWrite; GrantS; region entry freed | D S{accel, CPU} |
| 10, 11 | Accel reads B twice | Read hits on the dirty B | unchanged |
| 12 | CPU reads A | Read hit: the CPU kept A as S | unchanged |
| 13 | CPU reads B | Data miss (invalidated at seq 6); line entry B M{accel}: ProbeS accel, ProbeData and MemWrite; GrantS | B S{accel, CPU} |
| 14 | CPU reads C | Read hit | unchanged |

Final: line entries A, B, C, D all S; no region entry.

Dual-mode counters (traces in the order above: private, split-read, split-write,
split-absent, precedence, release, empties, region-evict, split-victim):

| Counter | private | split-read | split-write | split-absent | precedence | release | empties | region-evict | split-victim |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| read_ops | 3 | 1 | 1 | 2 | 1 | 2 | 2 | 4 | 2 |
| write_ops | 2 | 3 | 3 | 2 | 3 | 1 | 2 | 3 | 3 |
| handoff_ops | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| cache_read_hits | 1 | 0 | 1 | 1 | 0 | 0 | 0 | 1 | 0 |
| cache_write_hits | 2 | 1 | 0 | 0 | 0 | 0 | 1 | 0 | 0 |
| cache_data_misses | 2 | 3 | 3 | 2 | 4 | 3 | 3 | 6 | 5 |
| cache_permission_misses | 0 | 0 | 0 | 1 | 0 | 0 | 0 | 0 | 0 |
| directory_demand_lookups | 2 | 3 | 3 | 3 | 4 | 3 | 3 | 6 | 5 |
| directory_release_lookups | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 |
| memory_line_reads | 2 | 3 | 3 | 3 | 4 | 3 | 3 | 6 | 5 |
| memory_line_writes | 0 | 1 | 1 | 0 | 2 | 1 | 1 | 3 | 3 |
| downgraded_lines | 0 | 1 | 0 | 0 | 1 | 0 | 1 | 1 | 1 |
| invalidated_lines.coherence | 0 | 0 | 1 | 0 | 1 | 0 | 0 | 0 | 1 |
| invalidated_lines.cache_replacement | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 |
| invalidated_lines.directory_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 3 | 0 |
| invalidated_lines.split_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 |
| dirty_writeback_lines.coherence | 0 | 1 | 1 | 0 | 2 | 0 | 1 | 1 | 2 |
| dirty_writeback_lines.cache_replacement | 0 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 0 |
| dirty_writeback_lines.directory_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 0 |
| dirty_writeback_lines.split_replacement | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 |
| false_invalidated_lines | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| collateral_downgraded_lines | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| line_directory_evictions | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 |
| region_directory_evictions | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 2 | 0 |
| peak_line_entries_live | 0 | 1 | 1 | 1 | 1 | 0 | 1 | 1 | 1 |
| peak_region_entries_live | 1 | 1 | 1 | 1 | 1 | 2 | 1 | 1 | 1 |
| split_line_allocations | 0 | 1 | 1 | 1 | 1 | 0 | 1 | 1 | 2 |
| split_owner_transfers | 0 | 1 | 1 | 0 | 1 | 0 | 1 | 1 | 2 |

Existing line traces on dual-default.yml:

| Counter | producer-consumer | line-evict | line-boundary |
| --- | ---: | ---: | ---: |
| read_ops | 3 | 11 | 9 |
| write_ops | 2 | 4 | 9 |
| handoff_ops | 2 | 0 | 2 |
| cache_read_hits | 1 | 5 | 6 |
| cache_write_hits | 0 | 0 | 6 |
| cache_data_misses | 3 | 9 | 5 |
| cache_permission_misses | 1 | 1 | 1 |
| directory_demand_lookups | 4 | 10 | 6 |
| directory_release_lookups | 0 | 0 | 0 |
| memory_line_reads | 4 | 10 | 6 |
| memory_line_writes | 2 | 4 | 3 |
| downgraded_lines | 2 | 4 | 3 |
| invalidated_lines.coherence | 1 | 1 | 1 |
| dirty_writeback_lines.coherence | 2 | 4 | 3 |
| line_directory_evictions / region_directory_evictions | 0 / 0 | 0 / 0 | 0 / 0 |
| peak_line_entries_live | 1 | 4 | 2 |
| peak_region_entries_live | 1 | 1 | 1 |
| split_line_allocations | 1 | 4 | 2 |
| split_owner_transfers | 1 | 3 | 2 |

Every other counter is 0: the cache and directory replacement causes, split
replacement, false invalidations and collateral downgrades.

### Region traces in dual mode

The model replay also runs every `region-*-v1.trace` on dual-default.yml and on
its own region config with only the mode changed. These replays have no hand
counts. They check that the byte scoreboard passes and that false invalidations
and collateral downgrades are 0.

## Exclusive read grant

[0006](../../docs/decisions/0006-exclusive-read-grant.md): with `read_grant:
exclusive` ([line-exclusive.yml](../../configs/line/line-exclusive.yml),
[region-exclusive.yml](../../configs/region/region-exclusive.yml),
[dual-exclusive.yml](../../configs/dual/dual-exclusive.yml)), a GetS that finds its
entry U or absent gets GrantM, and the entry becomes M{requester}. The line is
installed M and clean. These are hand calculations from the specification, made
before running the model; the model replay and `make rtl-test` check every
counter. Line A is 0x1000, CPU is agent 0, accel is agent 1. Four traces run
on all three configs, and two more cover one mode each. With the shared grant
each trace's counters differ only where noted at the end.

Common to every trace: every grant reads memory, so memory_line_reads equals
directory_demand_lookups; there are no cache or directory replacements, so every
cause counter other than `coherence` is 0.

### Private read, then write

[exclusive-private-v1.trace](exclusive-private-v1.trace). The CPU reads A, then
writes it.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | GetS; no entry: GrantM | A M{CPU} (region mode: the region entry; dual: R(CPU){A}); CPU A M, clean |
| 1 | CPU writes A | Write hit in M, no request; the line becomes dirty | CPU A M\* |

No permission miss. With the shared grant, seq 0 grants S and seq 1 is a
permission miss with a second GetM and a second memory read, in line and region
modes. Dual mode's region entry already grants M, so dual is the same either way.

### Read, then the other agent's read

[exclusive-read-read-v1.trace](exclusive-read-read-v1.trace). The CPU reads A,
then the accel reads A.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | As above | A M{CPU}; CPU A M clean |
| 1 | Accel reads A | GetS; entry M{CPU}: ProbeS CPU. The copy is clean, so ProbeDone with no ProbeData and no writeback; A downgraded. GrantS | A S{CPU, accel} |

One ProbeS, one downgraded line, no memory write. In region mode the probe
covers the region, but the CPU holds only A, the target, so there is no
collateral downgrade. In dual mode seq 1 is a split of the CPU's region: the
owner's presence bit for A is set, so the line entry starts M{CPU}, one
split_owner_transfers, and the same ProbeS follows; the region entry is freed.

### Read, then the other agent's write

[exclusive-read-write-v1.trace](exclusive-read-write-v1.trace).

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | As above | A M{CPU}; CPU A M clean |
| 1 | Accel writes A | GetM; entry M{CPU}: ProbeI CPU. Clean, so no ProbeData and no writeback; A invalidated. GrantM | A M{accel} |

One ProbeI, one coherence invalidation, no memory write. Region mode has no
false invalidation (A is the target). Dual mode splits as above.

### Read, write, then the other agent's read

[exclusive-read-write-read-v1.trace](exclusive-read-write-read-v1.trace).

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | As above | A M{CPU}; CPU A M clean |
| 1 | CPU writes A | Write hit, no request | CPU A M\* |
| 2 | Accel reads A | GetS; entry M{CPU}: ProbeS CPU; ProbeData and MemWrite (the one writeback); A downgraded; GrantS | A S{CPU, accel} |

### Region: collateral downgrade of a clean line

[exclusive-region-collateral-v1.trace](exclusive-region-collateral-v1.trace),
region-exclusive.yml. Lines A 0x1000, B 0x1040, C 0x1080, all in region 0x1000.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | GetS; no region entry: allocate; GrantM | region M{CPU}; A M clean |
| 1 | CPU reads B | GetS; M{CPU} owner, B missing: GrantM (rule from 0004) | B M clean |
| 2 | Accel reads C | GetS; M{CPU}: ProbeS CPU, REGION scope. A and B are both clean M, so there is no ProbeData and no writeback; both become S. GrantS | region S{CPU, accel}; A, B S; C S |
| 3 | CPU reads A | Read hit | unchanged |

Two downgraded lines, both collateral (neither is the target C), and no memory
write. With the shared grant the region would be S{CPU} after seq 0, and seq 2
would need no probe at all, so this probe is the cost of the exclusive grant.

### Dual: split on a line the owner does not hold

[exclusive-dual-split-v1.trace](exclusive-dual-split-v1.trace),
dual-exclusive.yml. Lines A 0x1000 and B 0x1040.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; absent: GrantM | R(CPU){A} |
| 1 | Accel reads B | GetS; no line entry, region owned by the CPU: split. The CPU's bit for B is clear, so the new line entry starts U. No probe. GrantM | R(CPU){A}; B M{accel}; accel B M clean |
| 2 | Accel writes B | Write hit, no request | accel B M\* |
| 3 | CPU reads A | Read hit | unchanged |

One split_line_allocations, no split_owner_transfers. This is the dual-split-absent
trace with the exclusive grant: there the write at seq 2 was a permission miss.

### Exclusive counters

Each row is one trace on one config. Counters not listed are 0:

| Trace | Mode | reads, writes | read hits, write hits | data misses | demand lookups = memory reads | memory writes | downgraded | invalidated | dirty writebacks | peak line / region entries | splits, transfers |
| --- | --- | --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- | --- |
| private | line | 1, 1 | 0, 1 | 1 | 1 | 0 | 0 | 0 | 0 | 1 / 0 | 0, 0 |
| private | region | 1, 1 | 0, 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 / 1 | 0, 0 |
| private | dual | 1, 1 | 0, 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 / 1 | 0, 0 |
| read-read | line | 2, 0 | 0, 0 | 2 | 2 | 0 | 1 | 0 | 0 | 1 / 0 | 0, 0 |
| read-read | region | 2, 0 | 0, 0 | 2 | 2 | 0 | 1 | 0 | 0 | 0 / 1 | 0, 0 |
| read-read | dual | 2, 0 | 0, 0 | 2 | 2 | 0 | 1 | 0 | 0 | 1 / 1 | 1, 1 |
| read-write | line | 1, 1 | 0, 0 | 2 | 2 | 0 | 0 | 1 | 0 | 1 / 0 | 0, 0 |
| read-write | region | 1, 1 | 0, 0 | 2 | 2 | 0 | 0 | 1 | 0 | 0 / 1 | 0, 0 |
| read-write | dual | 1, 1 | 0, 0 | 2 | 2 | 0 | 0 | 1 | 0 | 1 / 1 | 1, 1 |
| read-write-read | line | 2, 1 | 0, 1 | 2 | 2 | 1 | 1 | 0 | 1 | 1 / 0 | 0, 0 |
| read-write-read | region | 2, 1 | 0, 1 | 2 | 2 | 1 | 1 | 0 | 1 | 0 / 1 | 0, 0 |
| read-write-read | dual | 2, 1 | 0, 1 | 2 | 2 | 1 | 1 | 0 | 1 | 1 / 1 | 1, 1 |
| region collateral | region | 4, 0 | 1, 0 | 3 | 3 | 0 | 2 | 0 | 0 | 0 / 1 | 0, 0 |
| dual split | dual | 2, 2 | 1, 1 | 2 | 2 | 0 | 0 | 0 | 0 | 1 / 1 | 1, 0 |

Region collateral also has collateral_downgraded_lines 2. Every trace has 0
permission misses and false invalidations, and the invalidated and
dirty-writeback counts are all in the `coherence` cause.

With the shared grant (default.yml, region-default.yml, dual-default.yml),
line and region modes differ on three traces; dual mode is unchanged on all of
them:
- private: the CPU's write is a permission miss, so 1 permission miss, 2 demand
  lookups and memory reads, and 0 write hits;
- read-read: the first reader's S copy needs no probe, so 0 downgraded lines;
- read-write-read: the CPU's write is a permission miss, so 1 permission miss,
  3 demand lookups and memory reads, and 0 write hits;
- read-write is identical, because a ProbeI of a clean S copy counts the same as
  a ProbeI of a clean M copy.

### Existing traces on the exclusive configs

`make rtl-test` replays every existing directed trace, and every tiny preset
except `random`, on the three exclusive configs at seed 1. These replays have no
hand counts; the RTL is checked against the model after every record, which
includes the byte scoreboard.

## Agents, sets and replacement

[0007](../../docs/decisions/0007-realism-pass.md) rows 1, 2, 4 and 5: more than
two agents, CPU and accelerator cache sizes, set-associative caches and tables,
and both replacement policies (see the
[protocol](../../docs/protocol.md#capacity-and-replacement)). These values are
hand calculations from the specification, made before running the model; the
model replay (`MODEL_REPLAY_TEST_FILTER=sets-traces`) checks every counter and
the order of the probes. Every trace here only reads, except one write in the
sharers trace, so every grant reads memory and memory_line_reads equals
directory_demand_lookups. Counters not listed are 0.

Set notation: with 64-byte lines a line's number is its address / 0x40, and a
region's number its address / 0x100. The `-sets-` configs have 4 cache sets and
4 line-table sets (line number mod 4) and 2 region-table sets (region number
mod 2), all 2-way. Way w of set s is slot 2s + w.

### Three sharers invalidated in agent-ID order

[three-sharers-v1.trace](three-sharers-v1.trace) on
[line-sets-a4.yml](../../configs/line/line-sets-a4.yml),
[region-sets-a4.yml](../../configs/region/region-sets-a4.yml) and
[dual-sets-a4.yml](../../configs/dual/dual-sets-a4.yml): four agents, 0 and 1 CPUs,
2 and 3 accelerators. Line A is 0x1000. No cache or table fills, so the sizes,
ways and `tree_plru` change nothing here, and the same counts hold on the fully
associative [line-a4.yml](../../configs/line/line-a4.yml),
[region-a4.yml](../../configs/region/region-a4.yml) and
[dual-a4.yml](../../configs/dual/dual-a4.yml), where `make rtl-test` checks them.

| seq | Record | Line and region modes | State after |
| --- | --- | --- | --- |
| 0 | Agent 3 reads A | GetS; no entry: allocate; GrantS | A S{3} |
| 1 | Agent 1 reads A | GetS; GrantS | A S{1, 3} |
| 2 | Agent 0 reads A | GetS; GrantS | A S{0, 1, 3} |
| 3 | Agent 2 writes A | GetM; ProbeI to agents 0, 1, 3 in that order (ID order, not arrival order 3, 1, 0), each a clean S copy, so no ProbeData; GrantM | A M{2}; agent 2 A M\* |
| 4 | Agent 3 reads A | GetS; ProbeS agent 2: ProbeData, MemWrite, A downgraded; GrantS returns seq 3's value | A S{2, 3} |

In region mode the probes have REGION scope, but each agent holds only A, the
target, so nothing is falsely invalidated.

Dual mode follows the dual rules, so seq 0 and 1 differ: seq 0 allocates a
region entry for agent 3 and grants M (clean), R(3){A}. Seq 1 splits it: A's
presence bit is set, so the new line entry starts M{3}; ProbeS agent 3 (clean,
no ProbeData; A downgraded); GrantS; the region entry is freed, A S{1, 3}. From
seq 2 on, A has a line entry and the line-mode rows apply, so the same three
ProbeIs go to agents 0, 1, 3 in that order.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops | 4 / 1 | 4 / 1 | 4 / 1 |
| cache_data_misses | 5 | 5 | 5 |
| directory_demand_lookups = memory_line_reads | 5 | 5 | 5 |
| memory_line_writes | 1 | 1 | 1 |
| downgraded_lines | 1 | 1 | 2 |
| invalidated_lines.coherence | 3 | 3 | 3 |
| dirty_writeback_lines.coherence | 1 | 1 | 1 |
| peak_line_entries_live / peak_region_entries_live | 1 / 0 | 0 / 1 | 1 / 1 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |

### Conflict evictions in a 2-way set

One trace per mode, each on its `-sets-rr` and `-sets-plru` config
([line-sets-rr.yml](../../configs/line/line-sets-rr.yml),
[line-sets-plru.yml](../../configs/line/line-sets-plru.yml),
[region-sets-rr.yml](../../configs/region/region-sets-rr.yml),
[region-sets-plru.yml](../../configs/region/region-sets-plru.yml),
[dual-sets-rr.yml](../../configs/dual/dual-sets-rr.yml),
[dual-sets-plru.yml](../../configs/dual/dual-sets-plru.yml)). CPU is agent 0,
accel agent 1. Each trace fills a set, touches the way that `round_robin`'s
pointer then names, and allocates a third unit: `round_robin` replaces the way
at its pointer, which is the one just touched, and `tree_plru` replaces the
other way. Cache sets fill only with the CPU's lines; table sets need a second
agent's demand to touch an entry, since a cache hit sends no request.

The cache part is the same in all three traces. Lines A 0x1000 (line 64),
B 0x1100 (68) and C 0x1200 (72) are all in cache set 0:

| seq | Record | `round_robin` | `tree_plru` |
| --- | --- | --- | --- |
| 0, 1 | CPU reads A, then B | Ways 0 and 1; the set's pointer wraps to 0 | Ways 0 and 1 |
| 2 | CPU reads A | Read hit; the pointer does not move | Read hit; the tree now points away from way 0, to B |
| 3 | CPU reads C | Victim way 0, A: PutS A. C takes way 0; pointer 1 | Victim way 1, B: PutS B. C takes way 1 |
| 4 | CPU reads A | Miss. Victim way 1, B (the pointer): PutS B. A takes way 1 | Read hit |

Each PutS is the CPU's last line of its unit, so it frees the entry (in dual
mode, the region entry, whose only presence bit clears). The new unit's table
set then has a free way, so seq 3 and 4 evict no table entry.

#### Line mode

[line-sets-conflict-v1.trace](line-sets-conflict-v1.trace). Seq 5-8 conflict in
line-table set 1 with lines D 0x1040 (65), E 0x1140 (69) and F 0x1240 (73),
which are also cache set 1; no cache set 1 holds more than two of them.

| seq | Record | `round_robin` | `tree_plru` |
| --- | --- | --- | --- |
| 5 | Accel reads D | D S{accel}, table way 0 | The same |
| 6 | CPU reads E | E S{CPU}, way 1; the pointer wraps to 0 | The same |
| 7 | CPU reads D | Found: D S{CPU, accel}. No pointer move | Found: the lookup touches way 0, so the tree points to E |
| 8 | Accel reads F | Set full. Victim way 0, D: ProbeI CPU, then ProbeI accel (the requester's own copy); both clean. F takes way 0 | Victim way 1, E: ProbeI CPU. F takes way 1 |

| Counter | `round_robin` | `tree_plru` |
| --- | ---: | ---: |
| read_ops | 9 | 9 |
| cache_read_hits | 1 | 2 |
| cache_data_misses | 8 | 7 |
| directory_demand_lookups = memory_line_reads | 8 | 7 |
| directory_release_lookups | 2 | 1 |
| invalidated_lines.cache_replacement | 2 | 1 |
| invalidated_lines.directory_replacement | 2 | 1 |
| line_directory_evictions | 1 | 1 |
| peak_line_entries_live | 4 | 4 |

The peak is two entries in set 0 plus two in set 1.

#### Region mode

[region-sets-conflict-v1.trace](region-sets-conflict-v1.trace). A, B and C are
regions 16, 17 and 18, in region-table sets 0, 1 and 0. Seq 5-8 conflict in region-table set 1
with regions P 0x1300 (19), Q 0x1500 (21) and T 0x1700 (23). The accel's lines
P0 0x1300 and P1 0x1340 are in cache sets 0 and 1.

| seq | Record | `round_robin` | `tree_plru` |
| --- | --- | --- | --- |
| 5 | Accel reads P0 | P S{accel}. Set 1's pointer is 1 from seq 1's allocation, so way 1; pointer 0 | P S{accel}, way 0 (first invalid way) |
| 6 | CPU reads Q1 0x1540 | Q S{CPU}, way 0; pointer 1 | Q S{CPU}, way 1 |
| 7 | Accel reads P1 | Found, unchanged; no pointer move | Found: touches way 0, so the tree points to Q |
| 8 | Accel reads T1 0x1740 | Set full. Victim way 1, P: one REGION ProbeI to the accel, which invalidates P0 and P1 (two cache sets), in address order. T takes way 1 | Victim way 1, Q: ProbeI CPU, invalidating Q1. T takes way 1 |

| Counter | `round_robin` | `tree_plru` |
| --- | ---: | ---: |
| read_ops | 9 | 9 |
| cache_read_hits | 1 | 2 |
| cache_data_misses | 8 | 7 |
| directory_demand_lookups = memory_line_reads | 8 | 7 |
| directory_release_lookups | 2 | 1 |
| invalidated_lines.cache_replacement | 2 | 1 |
| invalidated_lines.directory_replacement | 2 | 1 |
| region_directory_evictions | 1 | 1 |
| peak_region_entries_live | 4 | 4 |

Replacement invalidations are not false invalidations, which count only the
`coherence` cause.

#### Dual mode

[dual-sets-conflict-v1.trace](dual-sets-conflict-v1.trace). Seq 0-8 are the
region trace's records. Every read through a region entry is granted M (clean),
and region entries are `R(owner){present lines}`. Seq 5-8 give R(accel){P0}
and R(CPU){Q1} in region-table set 1; seq 7 is the owner's own demand, which
finds R(accel) and touches it under `tree_plru`. At seq 8 `round_robin` evicts
R(accel){P0, P1}: two LINE ProbeIs to the accel, P0 then P1. `tree_plru` evicts
R(CPU){Q1}: one ProbeI to the CPU.

Seq 9-12 conflict in line-table set 2 through splits, with lines X 0x1080 (66,
in the CPU's region 16), Y 0x1280 (74, the CPU's region 18) and Z 0x1780 (94,
the accel's region 23). The owners' presence bits for X, Y and Z are clear, so
each split's line entry starts U and probes no one. X, Y and Z are also in
cache set 2, which holds at most two of them in each cache.

| seq | Record | `round_robin` | `tree_plru` |
| --- | --- | --- | --- |
| 9 | Accel reads X | Split: X S{accel}, line way 0 | The same |
| 10 | Accel reads Y | Split: Y S{accel}, way 1; pointer wraps to 0 | The same |
| 11 | CPU reads X | The line entry takes precedence: X S{CPU, accel}. No pointer move | The same; touches way 0, so the tree points to Y |
| 12 | CPU reads Z | Split; set full. Victim way 0, X: ProbeI CPU (the requester), then ProbeI accel, cause `split_replacement`. Z S{CPU} in way 0 | Victim way 1, Y: ProbeI accel. Z S{CPU} in way 1 |

Seq 11's lookup also finds the CPU's region 16 entry and touches it under
`tree_plru` (a dual demand touches what it finds in each table); no later
allocation uses region-table set 0, so this changes nothing here.

| Counter | `round_robin` | `tree_plru` |
| --- | ---: | ---: |
| read_ops | 13 | 13 |
| cache_read_hits | 1 | 2 |
| cache_data_misses | 12 | 11 |
| directory_demand_lookups = memory_line_reads | 12 | 11 |
| directory_release_lookups | 2 | 1 |
| invalidated_lines.cache_replacement | 2 | 1 |
| invalidated_lines.directory_replacement | 2 | 1 |
| invalidated_lines.split_replacement | 2 | 1 |
| line_directory_evictions | 1 | 1 |
| region_directory_evictions | 1 | 1 |
| peak_line_entries_live / peak_region_entries_live | 2 / 4 | 2 / 4 |
| split_line_allocations | 3 | 3 |

### CPU and accelerator cache sizes

[cache-sizes-v1.trace](cache-sizes-v1.trace) on
[line-cache-sizes.yml](../../configs/line/line-cache-sizes.yml): the CPU (agent 0)
has 2 lines, one 2-way set; the accel has 4 lines, two 2-way sets. Lines A
0x1000 (64), B 0x1040 (65) and C 0x1080 (66): the accel's set 0 holds A and C,
its set 1 B.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0, 1 | CPU reads A, then B | GetS, GrantS each | A S{CPU}, B S{CPU} |
| 2 | CPU reads C | Cache full: victim A (pointer 0), PutS A frees A's entry | B, C S{CPU} |
| 3 | CPU reads A | Miss; victim B (pointer 1), PutS B frees B's entry | C, A S{CPU} |
| 4-6 | Accel reads A, B, C | GetS, GrantS each, no eviction | A, C S{CPU, accel}; B S{accel} |
| 7 | Accel reads A | Read hit | unchanged |

Counters: 8 reads; 1 read hit; 7 data misses; 7 demand lookups and memory
reads; 2 release lookups; invalidated_lines.cache_replacement 2;
peak_line_entries_live 3.

With an accelerator cache of 2 lines, the size difference is gone and the accel
repeats the CPU's misses. Seq 6 evicts A (PutS; A stays S{CPU}), and seq 7
misses, evicting B (PutS frees B's entry) and rejoining A as a sharer. Counters:
0 read hits, 8 data misses, 8 demand lookups and memory reads, 4 release
lookups, invalidated_lines.cache_replacement 4, peak_line_entries_live 3. The
replay test runs this variant by changing `accel_cache_lines` in code.

## Traffic

The `diagnostics_v4` message and byte counts under the
[Traffic rules](../../docs/metrics.md#traffic-data-movement-and-invalidation),
calculated by hand from the message sequences above before running the model.
The replay test (`MODEL_REPLAY_TEST_FILTER=traffic-traces`) checks every
opcode × cause and link entry; entries not listed are 0, and so are
`forwarded_lines`, `permission_only_grants`, `silent_evictions` and
`empty_probe_targets`.

Byte rule: with 2 agents the reference header is 5 + 32 + 2 × 2 + 32 + 1 = 74
bits, so 10 control bytes per message. PutM, GrantS, GrantM, ProbeData,
MemWrite and MemData add a 64-byte line. Every demand that misses sends GetS or
GetM, then MemRead and MemData, the grant, Commit and CommitAck: 6 messages, 3
of them from the cache. A probe adds ProbeS or ProbeI and ProbeDone, plus
ProbeData, MemWrite and MemAck for each dirty line. A release sends PutS or
PutM and ReleaseAck, plus MemWrite and MemAck for PutM.

Link classes: cache→directory carries GetS, GetM, PutS, PutM, ProbeData,
ProbeDone and Commit; directory→cache GrantS, GrantM, ReleaseAck, ProbeS, ProbeI
and CommitAck; directory→memory MemRead and MemWrite; memory→directory MemData
and MemAck. Each link row below is messages / control / payload / logical bytes.

### Producer/consumer in line mode

[producer-consumer-v1.trace](producer-consumer-v1.trace) on default.yml, from
[the walkthrough](#producerconsumer-handoff). Seq 0 is a demand (6 messages).
Seq 3 and 6 are demands with a ProbeS of a dirty line (6 + 5 = 11 each). Seq 4
is a demand with a ProbeI of a clean line (6 + 2 = 8). All 36 are coherence.

| Opcode | GetS | GetM | GrantS | GrantM | ProbeS | ProbeI | ProbeData | ProbeDone | Commit | CommitAck | MemRead | MemWrite | MemData | MemAck |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| coherence | 2 | 2 | 2 | 2 | 2 | 1 | 2 | 3 | 4 | 4 | 4 | 2 | 4 | 2 |

| Link | Messages / control / payload / logical |
| --- | --- |
| cache→directory | 13 / 130 / 128 / 258 |
| directory→cache | 11 / 110 / 256 / 366 |
| directory→memory | 6 / 60 / 128 / 188 |
| memory→directory | 6 / 60 / 256 / 316 |

### Region table replacement

[region-table-evict-v1.trace](region-table-evict-v1.trace) on region-evict.yml,
from [its walkthrough](#region-table-replacement). Five demands (30 coherence
messages). The victim probes inherit directory_replacement: seq 3's ProbeI of A
returns A0's dirty line (ProbeI, ProbeData, MemWrite, MemAck, ProbeDone), and
seq 4's ProbeI of B finds only clean B0 (ProbeI, ProbeDone).

| Opcode | GetS | GetM | GrantS | GrantM | ProbeI | ProbeData | ProbeDone | Commit | CommitAck | MemRead | MemWrite | MemData | MemAck |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| coherence | 4 | 1 | 3 | 2 | 0 | 0 | 0 | 5 | 5 | 5 | 0 | 5 | 0 |
| directory_replacement | 0 | 0 | 0 | 0 | 2 | 1 | 2 | 0 | 0 | 0 | 1 | 0 | 1 |

| Link | Messages / control / payload / logical |
| --- | --- |
| cache→directory | 13 / 130 / 64 / 194 |
| directory→cache | 12 / 120 / 320 / 440 |
| directory→memory | 6 / 60 / 64 / 124 |
| memory→directory | 6 / 60 / 320 / 380 |

### Dual split replacement

[dual-split-victim-v1.trace](dual-split-victim-v1.trace) on dual-small-l.yml,
from [its walkthrough](#split-replacement). Seq 0, 1 and 4 are demands with no
probe (6 each). Seq 2 adds a coherence ProbeI of the CPU's dirty A (5). Seq 3
adds the line-table victim's ProbeI of the accel's dirty A, cause
split_replacement (5), and then a coherence ProbeS of the CPU's dirty B (5).

| Opcode | GetS | GetM | GrantS | GrantM | ProbeS | ProbeI | ProbeData | ProbeDone | Commit | CommitAck | MemRead | MemWrite | MemData | MemAck |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| coherence | 2 | 3 | 1 | 4 | 1 | 1 | 2 | 2 | 5 | 5 | 5 | 2 | 5 | 2 |
| split_replacement | 0 | 0 | 0 | 0 | 0 | 1 | 1 | 1 | 0 | 0 | 0 | 1 | 0 | 1 |

| Link | Messages / control / payload / logical |
| --- | --- |
| cache→directory | 16 / 160 / 192 / 352 |
| directory→cache | 13 / 130 / 320 / 450 |
| directory→memory | 8 / 80 / 192 / 272 |
| memory→directory | 8 / 80 / 320 / 400 |

### Dual owner release

[dual-release-v1.trace](dual-release-v1.trace) on dual-one-slot.yml, from
[its walkthrough](#owner-release-then-another-agents-own-region-entry). Three
demands (18 coherence messages). Seq 1's release of the dirty A0 is
cache_replacement: PutM, MemWrite, MemAck, ReleaseAck.

| Opcode | GetS | GetM | PutM | GrantM | ReleaseAck | Commit | CommitAck | MemRead | MemWrite | MemData | MemAck |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| coherence | 2 | 1 | 0 | 3 | 0 | 3 | 3 | 3 | 0 | 3 | 0 |
| cache_replacement | 0 | 0 | 1 | 0 | 1 | 0 | 0 | 0 | 1 | 0 | 1 |

| Link | Messages / control / payload / logical |
| --- | --- |
| cache→directory | 7 / 70 / 64 / 134 |
| directory→cache | 7 / 70 / 192 / 262 |
| directory→memory | 4 / 40 / 64 / 104 |
| memory→directory | 4 / 40 / 192 / 232 |

## Protocol options

The three options of [0007](../../docs/decisions/0007-realism-pass.md) rows
6-8: [direct forwarding](../../docs/protocol.md#direct-forwarding),
[upgrades without data](../../docs/protocol.md#upgrades-without-data) and
[silent clean evictions](../../docs/protocol.md#silent-clean-evictions). Each
`{line,region,dual}-{forward,permission,silent}.yml` config changes one field of
the mode's default config (the silent configs also have 2-line caches; see
[configs/](../../configs/README.md)). These values are hand calculations from
the specification, made before running the model; the model replay
(`MODEL_REPLAY_TEST_FILTER=option-traces`) checks every counter and every
traffic entry. CPU is agent 0, accel agent 1. Counters and traffic entries not
listed are 0.

Byte rule as in [Traffic](#traffic): 10 control bytes per message, plus a
64-byte line for PutM, GrantS, GrantM with data, ProbeData, FwdData, MemWrite and
MemData. FwdData's link class is cache→cache. A row below is messages /
payload bytes; control bytes are 10 × messages and logical bytes their sum.
Every message has cause `coherence` except where a row names another.

### Forwarded GetM and GetS

[forward-v1.trace](forward-v1.trace) on
[line-forward.yml](../../configs/line/line-forward.yml),
[region-forward.yml](../../configs/region/region-forward.yml) and
[dual-forward.yml](../../configs/dual/dual-forward.yml). Line A is 0x1000, the only
line of its region.

| seq | Record | Line and region modes | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A (8 bytes) | GetM; no entry: allocate; MemRead; GrantM | A M{CPU}; CPU A dirty |
| 1 | Accel writes A's low 4 bytes | GetM; ProbeI CPU naming the accel. A is the dirty target, so the CPU sends FwdData (dirty) to the accel, invalidates A, and sends ProbeDone with the forwarded bit. No MemRead, no grant: the accel installs A M dirty with the CPU's bytes, then writes | A M{accel} |
| 2 | CPU reads A | GetS; ProbeS accel. FwdData (clean) to the CPU, then the same line as ProbeData, which the directory writes to memory (MemWrite, MemAck); the accel keeps A as S. ProbeDone, forwarded. The CPU installs A S | A S{CPU, accel} |

Seq 2 returns 0x11223344aabbccdd: the upper four bytes come from the CPU's
seq 0 write, which never reached memory before seq 1's forward. A model that
read memory at seq 1 would return zeros there.

Dual mode: seq 0 allocates a region entry, R(CPU){A}, and grants M (clean); the
write makes it dirty. Seq 1 is a split whose owner's target is present and
dirty: the line entry starts M{CPU}, the line-scope ProbeI is forwarded as
above, and the region entry is freed at Commit. Seq 2 uses that line entry, as
in line mode. The messages are the same in all three modes.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops | 1 / 2 | 1 / 2 | 1 / 2 |
| cache_data_misses = directory_demand_lookups | 3 | 3 | 3 |
| memory_line_reads / memory_line_writes | 1 / 1 | 1 / 1 | 1 / 1 |
| downgraded_lines | 1 | 1 | 1 |
| invalidated_lines.coherence | 1 | 1 | 1 |
| dirty_writeback_lines.coherence | 1 | 1 | 1 |
| peak_line_entries_live / peak_region_entries_live | 1 / 0 | 0 / 1 | 1 / 1 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |
| forwarded_lines | 2 | 2 | 2 |

Traffic, every mode (21 messages): GetS 1, GetM 2, GrantM 1 / 64, ProbeS 1,
ProbeI 1, ProbeData 1 / 64, ProbeDone 2, FwdData 2 / 128, Commit 3, CommitAck
3, MemRead 1, MemData 1 / 64, MemWrite 1 / 64, MemAck 1. Links:
cache→directory 9 / 64, directory→cache 6 / 64, cache→cache 2 / 128,
directory→memory 2 / 64, memory→directory 2 / 64.

With `dirty_transfer: memory` the same trace sends no FwdData; seq 1 adds
ProbeData, MemWrite, MemAck, MemRead, MemData and GrantM, and seq 2 adds
MemRead, MemData and GrantS: memory_line_reads 3 and memory_line_writes 2
instead of 1 and 1, and 28 messages instead of 21.

### Other lines in the probe's scope, and a clean holder

[forward-scope-v1.trace](forward-scope-v1.trace) on the same three configs.
Lines A 0x1000, B 0x1040, C 0x1080 and D 0x10c0 share one region.

Region mode:

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; allocate; MemRead; GrantM | R M{CPU}; A dirty |
| 1 | CPU writes B | GetM; M, the CPU itself: MemRead; GrantM | B dirty |
| 2 | Accel reads B | GetS; ProbeS CPU (region). In address order: A is dirty but not the target, so ProbeData, MemWrite, MemAck, and A downgraded (collateral); B is the dirty target, so FwdData (clean) to the accel, then ProbeData, MemWrite, MemAck, and B downgraded. ProbeDone, forwarded. No MemRead | R S{CPU, accel}; accel B S |
| 3 | CPU reads D | GetS; S: MemRead; GrantS | D S at the CPU |
| 4 | CPU writes C | GetM; ProbeI accel (region): B invalidated, a false invalidation. MemRead; GrantM; the CPU's S lines A, B, D are promoted to M, clean | R M{CPU}; C dirty |
| 5 | Accel reads D | GetS; ProbeS CPU (region): A, B downgraded (collateral); C dirty, not the target: ProbeData, MemWrite, MemAck, downgraded (collateral); D is the target but clean M, so it is not forwarded, only downgraded. ProbeDone, not forwarded; MemRead; GrantS | R S{CPU, accel} |

Line mode with `read_grant: shared` has no clean M line: seq 2 forwards B as in
[forward-v1](#forwarded-getm-and-gets) (the line probe covers only B), seq 3
and 4 allocate entries D S{CPU} and C M{CPU}, and seq 5 is a GetS on S{CPU}:
MemRead, GrantS, no probe.

Line mode with `read_grant: exclusive` (the replay test changes that field in
code): seq 3's GetS finds no entry, so the CPU gets D M (clean). Seq 5 sends
ProbeS to the CPU, which downgrades D and does not forward, since memory is
current: MemRead, GrantS. `make rtl-test` checks this column on the options
twin of `default.yml`, which also has `upgrade_grant: permission`; no write in
this trace finds an S line, so that setting changes nothing.

Dual mode: seq 0 and 1 give R(CPU){A, B}, both dirty. Seq 2 splits B (present,
dirty): line entry M{CPU}, line ProbeS CPU, FwdData (clean), ProbeData, MemWrite,
MemAck; A is untouched; B's presence bit clears, R(CPU){A}. Seq 3 and 4 go
through the region entry: D granted M clean, C granted M and written,
R(CPU){A, C, D}. Seq 5 splits D: present, so M{CPU}; ProbeS finds D clean M, so
no forward and no data: MemRead, GrantS; R(CPU){A, C}.

| Counter | line | line, exclusive | region | dual |
| --- | ---: | ---: | ---: | ---: |
| read_ops / write_ops | 3 / 3 | 3 / 3 | 3 / 3 | 3 / 3 |
| cache_data_misses = directory_demand_lookups | 6 | 6 | 6 | 6 |
| memory_line_reads / memory_line_writes | 5 / 1 | 5 / 1 | 5 / 3 | 5 / 1 |
| downgraded_lines | 1 | 2 | 6 | 2 |
| invalidated_lines.coherence | 0 | 0 | 1 | 0 |
| dirty_writeback_lines.coherence | 1 | 1 | 3 | 1 |
| false_invalidated_lines / collateral_downgraded_lines | 0 / 0 | 0 / 0 | 1 / 4 | 0 / 0 |
| peak_line_entries_live / peak_region_entries_live | 4 / 0 | 4 / 0 | 0 / 1 | 2 / 1 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 0 / 0 | 2 / 2 |
| forwarded_lines | 1 | 1 | 1 | 1 |

Traffic:

| Opcode | line | line, exclusive | region | dual |
| --- | ---: | ---: | ---: | ---: |
| GetS / GetM | 3 / 3 | 3 / 3 | 3 / 3 | 3 / 3 |
| GrantS | 2 / 128 | 1 / 64 | 2 / 128 | 1 / 64 |
| GrantM | 3 / 192 | 4 / 256 | 3 / 192 | 4 / 256 |
| ProbeS / ProbeI | 1 / 0 | 2 / 0 | 2 / 1 | 2 / 0 |
| ProbeData | 1 / 64 | 1 / 64 | 3 / 192 | 1 / 64 |
| ProbeDone | 1 | 2 | 3 | 2 |
| FwdData | 1 / 64 | 1 / 64 | 1 / 64 | 1 / 64 |
| Commit / CommitAck | 6 / 6 | 6 / 6 | 6 / 6 | 6 / 6 |
| MemRead / MemData | 5 / 5, 320 | 5 / 5, 320 | 5 / 5, 320 | 5 / 5, 320 |
| MemWrite / MemAck | 1, 64 / 1 | 1, 64 / 1 | 3, 192 / 3 | 1, 64 / 1 |

| Link | line | line, exclusive | region | dual |
| --- | --- | --- | --- | --- |
| cache→directory | 14 / 64 | 15 / 64 | 18 / 192 | 15 / 64 |
| directory→cache | 12 / 320 | 13 / 320 | 14 / 320 | 13 / 320 |
| cache→cache | 1 / 64 | 1 / 64 | 1 / 64 | 1 / 64 |
| directory→memory | 6 / 64 | 6 / 64 | 8 / 192 | 6 / 64 |
| memory→directory | 6 / 320 | 6 / 320 | 8 / 320 | 6 / 320 |

### A forwarded GetM with another dirty line in scope

[region-getm-fwd-v1.trace](region-getm-fwd-v1.trace) on
[region-forward.yml](../../configs/region/region-forward.yml). Lines A 0x1000 and B
0x1040 share one region.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; allocate; MemRead; GrantM | R M{CPU}; A dirty |
| 1 | CPU writes B | GetM; M, the CPU itself: MemRead; GrantM | B dirty |
| 2 | Accel writes B's low 4 bytes | GetM; ProbeI CPU (region), naming the accel. In address order: A is dirty but not the target, so ProbeData, MemWrite, MemAck, and A is invalidated (a false invalidation); B is the dirty target, so FwdData (dirty) to the accel and B is invalidated. ProbeDone, forwarded. No MemRead, no grant | R M{accel}; accel B dirty |
| 3 | CPU reads A | GetS; ProbeS accel (region): B is dirty and not the target, so ProbeData, MemWrite, MemAck, B downgraded (collateral). ProbeDone, not forwarded; MemRead; GrantS | R S{CPU, accel} |
| 4 | CPU reads B | GetS; S: MemRead; GrantS | CPU B S |

The forwarded line is seq 2's target only: A, which shares the probe's scope,
still goes through memory, so seq 3 reads it back as 0x1111111111111111. Seq 4
returns 0x2222222233333333: the CPU's upper bytes travelled in FwdData, then
seq 3's probe wrote the merged line to memory. A GetM that forwards writes
nothing back for its target; the MemWrite count of 2 is A at seq 2 and B at
seq 3.

| Counter | region |
| --- | ---: |
| read_ops / write_ops | 2 / 3 |
| cache_data_misses = directory_demand_lookups | 5 |
| memory_line_reads / memory_line_writes | 4 / 2 |
| downgraded_lines / collateral_downgraded_lines | 1 / 1 |
| invalidated_lines.coherence / false_invalidated_lines | 2 / 1 |
| dirty_writeback_lines.coherence | 2 |
| peak_region_entries_live | 1 |
| forwarded_lines | 1 |

Traffic (38 messages): GetS 2, GetM 3, GrantS 2 / 128, GrantM 2 / 128, ProbeS 1,
ProbeI 1, ProbeData 2 / 128, ProbeDone 2, FwdData 1 / 64, Commit 5, CommitAck 5,
MemRead 4 / MemData 4, 256, MemWrite 2, 128 / MemAck 2. Links:
cache→directory 14 / 128, directory→cache 11 / 256, cache→cache 1 / 64,
directory→memory 6 / 128, memory→directory 6 / 256.

### A forwarded target below another dirty line

[region-fwd-above-v1.trace](region-fwd-above-v1.trace) on
[region-forward.yml](../../configs/region/region-forward.yml). Lines A 0x1000 and B
0x1040 share one region. In the two traces above, the forwarded target is the
highest dirty line of the probe's scope. Here it is the lowest, so the holder
forwards first and must then go on to the dirty line above it, for a GetS and
for a GetM.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; allocate; MemRead; GrantM | R M{CPU}; A dirty |
| 1 | CPU writes B | GetM; M, the CPU itself: MemRead; GrantM | B dirty |
| 2 | Accel reads A | GetS; ProbeS CPU (region). In address order: A is the dirty target, so FwdData (clean) to the accel, then ProbeData, MemWrite, MemAck, and A downgraded; B is dirty but not the target, so ProbeData, MemWrite, MemAck, and B downgraded (collateral). ProbeDone, forwarded. No MemRead, no grant | R S{CPU, accel}; accel A S |
| 3 | CPU writes B | Permission miss. GetM; ProbeI accel (region): A invalidated, a false invalidation. MemRead; GrantM; the CPU's S line A is promoted to M, clean | R M{CPU}; B dirty |
| 4 | CPU writes A | Write hit on M | A dirty |
| 5 | Accel writes A's low 4 bytes | GetM; ProbeI CPU (region), naming the accel. A is the dirty target, so FwdData (dirty) to the accel and A is invalidated; B is dirty but not the target, so ProbeData, MemWrite, MemAck, and B is invalidated (a false invalidation). ProbeDone, forwarded. No MemRead, no grant | R M{accel}; accel A dirty |
| 6 | CPU reads B | GetS; ProbeS accel (region): A is dirty and not the target, so ProbeData, MemWrite, MemAck, A downgraded (collateral). ProbeDone, not forwarded; MemRead; GrantS | R S{CPU, accel} |
| 7 | CPU reads A | GetS; S: MemRead; GrantS | CPU A S |

Seq 6 returns 0x3333333333333333: seq 5 wrote B to memory after forwarding A,
so a holder that stopped at its forward would leave memory with seq 2's
0x2222222222222222. Seq 7 returns 0x4444444455555555: the CPU's upper bytes
travelled in seq 5's FwdData and reached memory in seq 6's probe.

| Counter | region |
| --- | ---: |
| read_ops / write_ops | 3 / 5 |
| cache_write_hits | 1 |
| cache_data_misses / cache_permission_misses | 6 / 1 |
| directory_demand_lookups | 7 |
| memory_line_reads / memory_line_writes | 5 / 4 |
| downgraded_lines / collateral_downgraded_lines | 3 / 2 |
| invalidated_lines.coherence / false_invalidated_lines | 3 / 2 |
| dirty_writeback_lines.coherence | 4 |
| peak_region_entries_live | 1 |
| forwarded_lines | 2 |

memory_line_reads: seq 0, 1, 3, 6 and 7. memory_line_writes and dirty
writebacks: A and B at seq 2, B at seq 5, A at seq 6. Downgrades: A and B at
seq 2 (B collateral), A at seq 6 (collateral). Invalidations: the accel's A at
seq 3 (false), the CPU's A and B at seq 5 (B false).

Traffic (58 messages): GetS 3, GetM 4, GrantS 2 / 128, GrantM 3 / 192, ProbeS 2,
ProbeI 2, ProbeData 4 / 256, ProbeDone 4, FwdData 2 / 128, Commit 7, CommitAck 7,
MemRead 5 / MemData 5, 320, MemWrite 4, 256 / MemAck 4. Links:
cache→directory 22 / 256, directory→cache 16 / 320, cache→cache 2 / 128,
directory→memory 9 / 256, memory→directory 9 / 320.

### Upgrade granted without data

[upgrade-v1.trace](upgrade-v1.trace) on
[line-permission.yml](../../configs/line/line-permission.yml),
[region-permission.yml](../../configs/region/region-permission.yml) and
[dual-permission.yml](../../configs/dual/dual-permission.yml). Lines A 0x1000 and
B 0x1040 share one region.

| seq | Record | Line mode | Region mode | Dual mode |
| --- | --- | --- | --- | --- |
| 0 | CPU reads A | GetS; A S{CPU} | GetS; R S{CPU} | GetS; R(CPU){A}, A M clean |
| 1 | CPU reads B | GetS; B S{CPU} | GetS; R S{CPU} | GetS; R(CPU){A, B} |
| 2 | Accel reads A | GetS; A S{CPU, accel} | GetS; R S{CPU, accel} | Split of present A: ProbeS CPU (clean, downgraded); GrantS; A S{CPU, accel}; R(CPU){B} |
| 3 | CPU writes A | Permission miss: Upgrade; ProbeI accel; GrantM without data; A M{CPU} | Upgrade; ProbeI accel (region) invalidates A; GrantM without data; B promoted to M (clean); R M{CPU} | Upgrade on the line entry; ProbeI accel; GrantM without data; A M{CPU} |
| 4 | CPU writes B | Upgrade; no other sharer, so no probe; GrantM without data | Write hit (promoted) | Write hit (B M from its region grant) |
| 5 | Accel reads A | GetS; ProbeS CPU: dirty A to memory; MemRead; GrantS | GetS; ProbeS CPU (region): dirty A and dirty B to memory, B a collateral downgrade; MemRead; GrantS | GetS; ProbeS CPU: dirty A to memory; MemRead; GrantS |

No Upgrade reads memory: the requester's S copy equals memory and it keeps its
bytes, and seq 5's read of seq 3's value checks that. Every GetS reads memory,
so memory_line_reads = 4 in each mode.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops | 4 / 2 | 4 / 2 | 4 / 2 |
| cache_write_hits | 0 | 1 | 1 |
| cache_data_misses / cache_permission_misses | 4 / 2 | 4 / 1 | 4 / 1 |
| directory_demand_lookups | 6 | 5 | 5 |
| memory_line_reads / memory_line_writes | 4 / 1 | 4 / 2 | 4 / 1 |
| downgraded_lines | 1 | 2 | 2 |
| invalidated_lines.coherence | 1 | 1 | 1 |
| dirty_writeback_lines.coherence | 1 | 2 | 1 |
| collateral_downgraded_lines | 0 | 1 | 0 |
| peak_line_entries_live / peak_region_entries_live | 2 / 0 | 0 / 1 | 1 / 1 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |
| permission_only_grants | 2 | 1 | 1 |

| Opcode | line | region | dual |
| --- | ---: | ---: | ---: |
| GetS / Upgrade | 4 / 2 | 4 / 1 | 4 / 1 |
| GrantS | 4 / 256 | 4 / 256 | 2 / 128 |
| GrantM | 2 / 0 | 1 / 0 | 3 / 128 |
| ProbeS / ProbeI | 1 / 1 | 1 / 1 | 2 / 1 |
| ProbeData | 1 / 64 | 2 / 128 | 1 / 64 |
| ProbeDone | 2 | 2 | 3 |
| Commit / CommitAck | 6 / 6 | 5 / 5 | 5 / 5 |
| MemRead / MemData | 4 / 4, 256 | 4 / 4, 256 | 4 / 4, 256 |
| MemWrite / MemAck | 1, 64 / 1 | 2, 128 / 2 | 1, 64 / 1 |

Dual's GrantM row is seq 0 and 1's region grants (with data) and seq 3's grant
without data.

| Link | line | region | dual |
| --- | --- | --- | --- |
| cache→directory | 15 / 64 | 14 / 128 | 14 / 64 |
| directory→cache | 14 / 256 | 12 / 256 | 13 / 256 |
| directory→memory | 5 / 64 | 6 / 128 | 5 / 64 |
| memory→directory | 5 / 256 | 6 / 256 | 5 / 256 |

With `upgrade_grant: data` each Upgrade would be a GetM with a MemRead, MemData
and a GrantM carrying 64 bytes: memory_line_reads 6, 5 and 5.

### An Upgrade's touch and kept bytes

[upgrade-touch-v1.trace](upgrade-touch-v1.trace) on
[line-permission.yml](../../configs/line/line-permission.yml),
[region-permission.yml](../../configs/region/region-permission.yml),
[dual-permission.yml](../../configs/dual/dual-permission.yml) and
[line-sets-plru-perm.yml](../../configs/line/line-sets-plru-perm.yml)
(`line-sets-plru.yml` with `upgrade_grant: permission`: 2-way caches and tables,
`tree_plru`). Lines A 0x1000 (line 64, region 16), B 0x1200 (72, 18) and
C 0x1400 (80, 20) are in different regions, and in cache set 0, line-table set
0 and region-table set 0 of the 2-way configs. In `upgrade-v1` the S lines
hold zeros and each upgraded unit is alone in its set, so an Upgrade that
dropped the requester's bytes or skipped its replacement touch went unseen.
Here the accel writes nonzero data first, and on `line-sets-plru-perm.yml` the
Upgrade's touch decides seq 5's victim in the CPU's cache and in the line
table.

| seq | Record | `line-permission.yml` | `line-sets-plru-perm.yml` |
| --- | --- | --- | --- |
| 0, 1 | Accel writes A, then B | GetM; allocate; MemRead; GrantM; M{accel}, dirty | The same. Line-table ways 0 and 1 |
| 2, 3 | CPU reads A, then B | GetS; ProbeS accel: dirty line to memory (ProbeData, MemWrite, MemAck), downgraded; MemRead; GrantS; S{CPU, accel} | The same. CPU cache ways 0 and 1. Each lookup and install touches, so B is the more recent in both sets: both trees point to A |
| 4 | CPU writes A's low 4 bytes | Permission miss: Upgrade; ProbeI accel (A invalidated); GrantM without data; the CPU keeps A's bytes and writes; M{CPU} | The same. The Upgrade's lookup and its grant install touch A: both trees now point to B |
| 5 | CPU reads C | GetS; allocate; MemRead; GrantS; S{CPU} | CPU cache victim B (clean S): PutS B, ReleaseAck; B S{accel}. Line-table victim B: ProbeI accel (directory replacement, B invalidated), ProbeDone, reuse the slot; MemRead; GrantS; C S{CPU} |
| 6 | Accel reads A | GetS; ProbeS CPU: dirty A to memory, downgraded; MemRead; GrantS | The same |

Seq 6 returns 0x1111111133333333: the CPU's low 4 bytes over the accel's
seq 0 data, which reached the CPU only through seq 2's grant. A requester that
installed the dataless GrantM's zeros would return 0x0000000033333333.

Without the Upgrade's touch, seq 5 would replace A in either structure: from
the CPU's cache by a PutM (MemWrite) that frees A's entry, so C takes the free
way; from the line table by a ProbeI of the CPU's dirty A. `round_robin` with
the same 2-way sets gives that touch-less answer for the cache, and the
Upgrade cannot change it: the pointers move only on allocation and are back at
way 0, A, after B's.

Region mode: the same messages, with region entries and region probes; no
region holds a second line, so nothing is promoted or collateral. Dual mode:
seq 0 and 1 allocate region entries owned by the accel. Seq 2 and 3 are splits
whose owner holds the target dirty: each line entry starts M{accel}, and the
region entry is freed at Commit. Seq 4 is the Upgrade on A's line entry. Seq 5
allocates a region entry for the CPU and grants M, clean.

| Counter | line | region | dual | line, 2-way |
| --- | ---: | ---: | ---: | ---: |
| read_ops / write_ops | 4 / 3 | 4 / 3 | 4 / 3 | 4 / 3 |
| cache_data_misses / cache_permission_misses | 6 / 1 | 6 / 1 | 6 / 1 | 6 / 1 |
| directory_demand_lookups / directory_release_lookups | 7 / 0 | 7 / 0 | 7 / 0 | 7 / 1 |
| memory_line_reads / memory_line_writes | 6 / 3 | 6 / 3 | 6 / 3 | 6 / 3 |
| downgraded_lines | 3 | 3 | 3 | 3 |
| invalidated_lines.coherence | 1 | 1 | 1 | 1 |
| invalidated_lines.cache_replacement / directory_replacement | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 1 |
| dirty_writeback_lines.coherence | 3 | 3 | 3 | 3 |
| line_directory_evictions | 0 | 0 | 0 | 1 |
| peak_line_entries_live / peak_region_entries_live | 3 / 0 | 0 / 3 | 2 / 2 | 2 / 0 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 2 / 2 | 0 / 0 |
| permission_only_grants | 1 | 1 | 1 | 1 |

memory_line_reads: every miss, seq 0-3, 5 and 6. memory_line_writes and dirty
writebacks: A and B at seq 2 and 3, A at seq 6. Downgrades: seq 2, 3 and 6.

| Opcode | line, region | dual | line, 2-way |
| --- | ---: | ---: | ---: |
| GetS / GetM / Upgrade | 4 / 2 / 1 | 4 / 2 / 1 | 4 / 2 / 1 |
| GrantS | 4 / 256 | 3 / 192 | 4 / 256 |
| GrantM | 3 / 128 | 4 / 192 | 3 / 128 |
| ProbeS / ProbeI | 3 / 1 | 3 / 1 | 3 / 1 |
| ProbeData | 3 / 192 | 3 / 192 | 3 / 192 |
| ProbeDone | 4 | 4 | 4 |
| Commit / CommitAck | 7 / 7 | 7 / 7 | 7 / 7 |
| MemRead / MemData | 6 / 6, 384 | 6 / 6, 384 | 6 / 6, 384 |
| MemWrite / MemAck | 3, 192 / 3 | 3, 192 / 3 | 3, 192 / 3 |
| PutS / ReleaseAck, `cache_replacement` | 0 / 0 | 0 / 0 | 1 / 1 |
| ProbeI / ProbeDone, `directory_replacement` | 0 / 0 | 0 / 0 | 1 / 1 |

GrantM is seq 0 and 1 with data and seq 4's grant without data; dual adds seq
5's region grant. 57 messages, and 61 on the 2-way config.

| Link | line, region, dual | line, 2-way |
| --- | --- | --- |
| cache→directory | 21 / 192 | 23 / 192 |
| directory→cache | 18 / 384 | 20 / 384 |
| directory→memory | 9 / 192 | 9 / 192 |
| memory→directory | 9 / 384 | 9 / 384 |

### A dual Upgrade's region-entry touch

[dual-upgrade-touch-v1.trace](dual-upgrade-touch-v1.trace) on
[dual-sets-plru-perm.yml](../../configs/dual/dual-sets-plru-perm.yml)
(`dual-sets-plru.yml` with `upgrade_grant: permission`: 2-way caches, an
8-entry 2-way line table and a 4-entry 2-way region table, `tree_plru`).
Lines A 0x1000 and B 0x1040 are in region R1 (region 16), C 0x1200 and D
0x1240 in R2 (18), and E 0x1400 in R3 (20); the three regions are in
region-table set 0. A dual demand touches the entry it finds in each table, so
an Upgrade on a line entry also touches the owner's region entry when that
entry still has another present line. In `upgrade-touch-v1` each split empties
its region entry, so there is nothing left to touch. Here the touch decides
seq 6's region victim. A 2-way tree is one bit: touching way 0 points it at
way 1, touching way 1 at way 0.

| seq | Record | Messages and state | Region set 0 after (victim) |
| --- | --- | --- | --- |
| 0 | CPU writes A | GetM; neither table: R1 takes way 0, owner CPU; MemRead; GrantM; A present | R1 (way 1) |
| 1 | CPU reads B | GetS; R1 owned by the CPU: MemRead; GrantM, clean; B present | R1 (way 1) |
| 2 | Accel writes C | GetM; R2 takes way 1, owner accel; MemRead; GrantM; C present | R1, R2 (way 0) |
| 3 | Accel reads A | GetS; split: A's line entry starts M{CPU}, A's presence bit cleared; ProbeS CPU: dirty A to memory (ProbeData, MemWrite, MemAck), downgraded; MemRead; GrantS; A S{CPU, accel}. R1 keeps B and is touched | R1, R2 (way 1) |
| 4 | Accel reads D | GetS; R2 owned by the accel: MemRead; GrantM, clean; D present | R1, R2 (way 0) |
| 5 | CPU writes A's low 4 bytes | Permission miss: Upgrade; the line entry takes precedence and R1 is touched too; ProbeI accel (A invalidated); GrantM without data; A M{CPU} | R1, R2 (way 1) |
| 6 | CPU reads E | GetS; neither table and set 0 full: victim R2. ProbeI accel for C: dirty, so ProbeData, MemWrite, MemAck, then ProbeDone; ProbeI accel for D: ProbeDone (both `directory_replacement`, both invalidated). R3 reuses way 1, owner CPU; MemRead; GrantM, clean | R1, R3 (way 0) |
| 7 | Accel reads C | GetS; neither table: victim R1. ProbeI CPU for B: ProbeDone (B invalidated); A's line entry is untouched. R2 reuses way 0, owner accel; MemRead returns seq 6's writeback; GrantM, clean | R2, R3 (way 1) |

Without seq 5's region touch the tree would still point at way 0: seq 6 would
replace R1 (one clean ProbeI, for B) and seq 7 would be a read hit on the
accel's dirty C. No cache set holds more than two lines and A's line entry is
alone in its set, so no cache or line-table replacement happens.

| Counter | Value |
| --- | ---: |
| read_ops / write_ops | 5 / 3 |
| cache_data_misses / cache_permission_misses | 7 / 1 |
| directory_demand_lookups | 8 |
| memory_line_reads / memory_line_writes | 7 / 2 |
| downgraded_lines | 1 |
| invalidated_lines.coherence / directory_replacement | 1 / 3 |
| dirty_writeback_lines.coherence / directory_replacement | 1 / 1 |
| region_directory_evictions | 2 |
| peak_line_entries_live / peak_region_entries_live | 1 / 2 |
| split_line_allocations / split_owner_transfers | 1 / 1 |
| permission_only_grants | 1 |

memory_line_reads: every miss but seq 5's Upgrade. memory_line_writes: A at
seq 3 and C at seq 6.

| Opcode | Messages / payload |
| --- | ---: |
| GetS / GetM / Upgrade | 5 / 2 / 1 |
| GrantS | 1 / 64 |
| GrantM | 7 / 384 |
| ProbeS / ProbeI | 1 / 1 |
| ProbeData | 1 / 64 |
| ProbeDone | 2 |
| Commit / CommitAck | 8 / 8 |
| MemRead / MemData | 7 / 7, 448 |
| MemWrite / MemAck | 1, 64 / 1 |
| ProbeI / ProbeDone, `directory_replacement` | 3 / 3 |
| ProbeData, `directory_replacement` | 1 / 64 |
| MemWrite / MemAck, `directory_replacement` | 1, 64 / 1 |

GrantM is the six region grants with data and seq 5's grant without data. 62
messages.

| Link | Messages / payload |
| --- | --- |
| cache→directory | 23 / 128 |
| directory→cache | 21 / 448 |
| directory→memory | 9 / 128 |
| memory→directory | 9 / 448 |

### A silent eviction, then a probe that finds nothing

[silent-v1.trace](silent-v1.trace) on
[line-silent.yml](../../configs/line/line-silent.yml),
[region-silent.yml](../../configs/region/region-silent.yml) and
[dual-silent.yml](../../configs/dual/dual-silent.yml): 2 cache slots per agent (one
set, `round_robin`). Lines A 0x1000, B 0x1100, C 0x1200 and D 0x1300 are in
four regions, so line and region modes behave alike.

| seq | Record | Line and region modes | CPU slots after |
| --- | --- | --- | --- |
| 0, 1 | CPU reads A, then B | GetS, GrantS each: A S{CPU}, B S{CPU} | A, B; pointer 0 |
| 2 | CPU reads C | Victim way 0, clean A: dropped with no message (`silent_evictions`, invalidated_lines.cache_replacement). A's entry stays S{CPU}, now stale. GetS C | C, B; pointer 1 |
| 3 | Accel writes A | GetM; ProbeI CPU, which holds no line of A's unit: only ProbeDone (`empty_probe_targets`). MemRead; GrantM; A M{accel} | unchanged |
| 4 | CPU writes B | Permission miss: GetM; B S{CPU} has no other sharer; MemRead; GrantM | C, B dirty |
| 5 | CPU reads D | Victim way 1, dirty B: PutM, MemWrite, MemAck, ReleaseAck; B's entry is freed. GetS D | C, D; pointer 0 |

With `notify`, seq 2 would send PutS A and free A's entry, and seq 3 would
probe nobody.

Dual mode: every grant through a region entry is M (clean). Seq 0-2 give
R(CPU){A}, R(CPU){B} and R(CPU){C}; seq 2 drops clean M A silently, and A's
presence bit stays set. Seq 3 is a split whose presence bit is stale: the line
entry starts M{CPU}, the line ProbeI to the CPU gets only ProbeDone, memory
supplies A, and the split still counts as an owner transfer; A's region entry is
freed at Commit. Seq 4 is a write hit on B (M). Seq 5's dirty victim B sends
PutM; its presence bit clears and B's region entry is freed; D gets its own
region entry.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops | 4 / 2 | 4 / 2 | 4 / 2 |
| cache_write_hits | 0 | 0 | 1 |
| cache_data_misses / cache_permission_misses | 5 / 1 | 5 / 1 | 5 / 0 |
| directory_demand_lookups / directory_release_lookups | 6 / 1 | 6 / 1 | 5 / 1 |
| memory_line_reads / memory_line_writes | 6 / 1 | 6 / 1 | 5 / 1 |
| invalidated_lines.cache_replacement | 2 | 2 | 2 |
| dirty_writeback_lines.cache_replacement | 1 | 1 | 1 |
| peak_line_entries_live / peak_region_entries_live | 3 / 0 | 0 / 3 | 1 / 3 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |
| silent_evictions / empty_probe_targets | 1 / 1 | 1 / 1 | 1 / 1 |

The peaks: A, B and C after seq 2; at seq 5 B's entry is freed before D's is
allocated. In dual mode the line entry is A's, and the region peak is R(CPU)
for A, B and C after seq 2.

| Opcode | line and region | dual |
| --- | ---: | ---: |
| GetS / GetM | 4 / 2 | 4 / 1 |
| GrantS | 4 / 256 | 0 |
| GrantM | 2 / 128 | 5 / 320 |
| ProbeI / ProbeDone | 1 / 1 | 1 / 1 |
| Commit / CommitAck | 6 / 6 | 5 / 5 |
| MemRead / MemData | 6 / 6, 384 | 5 / 5, 320 |
| PutM, cache_replacement | 1 / 64 | 1 / 64 |
| ReleaseAck, cache_replacement | 1 | 1 |
| MemWrite / MemAck, cache_replacement | 1, 64 / 1 | 1, 64 / 1 |

| Link | line and region | dual |
| --- | --- | --- |
| cache→directory | 14 / 64 | 12 / 64 |
| directory→cache | 14 / 384 | 12 / 320 |
| directory→memory | 7 / 64 | 6 / 64 |
| memory→directory | 7 / 384 | 6 / 320 |

The replay test also checks the snapshot after seq 2 against the `notify`
rules: there the stale registration fails "registered agent has no cached
line" (line and region) and "present line is not held by its owner" (dual).

### A write to a silently evicted line

[silent-then-write-v1.trace](silent-then-write-v1.trace) on
[line-silent-perm.yml](../../configs/line/line-silent-perm.yml),
[region-silent-perm.yml](../../configs/region/region-silent-perm.yml) and
[dual-silent-perm.yml](../../configs/dual/dual-silent-perm.yml): 2 cache slots per
agent, `clean_eviction: silent` and `upgrade_grant: permission`. Lines A 0x1000,
B 0x1100 and C 0x1200 are in three regions. An Upgrade needs the S copy, so a
write to a line the cache has already dropped is a write miss: GetM.

| seq | Record | Line and region modes | CPU slots after |
| --- | --- | --- | --- |
| 0, 1 | CPU reads A, then B | GetS, GrantS each | A, B; pointer 0 |
| 2 | CPU reads C | Victim way 0, clean A: dropped silently. A's entry stays S{CPU}. GetS C | C, B; pointer 1 |
| 3 | CPU writes A | A is absent: data miss, GetM, not Upgrade. Victim way 1, clean B: dropped silently. The entry S{CPU} has no other sharer, so no probe; MemRead; GrantM with data | C, A dirty; pointer 0 |
| 4 | Accel reads A | GetS; ProbeS CPU: ProbeData, MemWrite, MemAck, A downgraded; MemRead; GrantS | unchanged |

Dual mode: seq 0-2 are region grants (M, clean) to R(CPU){A}, {B}, {C}, and A's
presence bit stays set after seq 2. Seq 3 is a GetM on a region the CPU owns:
MemRead, GrantM with data, the bit set again. Seq 4 splits A (present, so the
line entry starts M{CPU}), then probes as above.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops | 4 / 1 | 4 / 1 | 4 / 1 |
| cache_data_misses / cache_permission_misses | 5 / 0 | 5 / 0 | 5 / 0 |
| directory_demand_lookups | 5 | 5 | 5 |
| memory_line_reads / memory_line_writes | 5 / 1 | 5 / 1 | 5 / 1 |
| downgraded_lines | 1 | 1 | 1 |
| invalidated_lines.cache_replacement | 2 | 2 | 2 |
| dirty_writeback_lines.coherence | 1 | 1 | 1 |
| peak_line_entries_live / peak_region_entries_live | 3 / 0 | 0 / 3 | 1 / 3 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |
| silent_evictions | 2 | 2 | 2 |
| permission_only_grants / empty_probe_targets | 0 / 0 | 0 / 0 | 0 / 0 |

Traffic: Upgrade 0 in every mode. Line and region (35 messages): GetS 4, GetM 1,
GrantS 4 / 256, GrantM 1 / 64, ProbeS 1, ProbeData 1 / 64, ProbeDone 1, Commit 5,
CommitAck 5, MemRead 5 / MemData 5, 320, MemWrite 1, 64 / MemAck 1. Links:
cache→directory 12 / 64, directory→cache 11 / 320, directory→memory 6 / 64,
memory→directory 6 / 320. Dual differs in GrantS 1 / 64 and GrantM 4 / 256, with
the same links.

### An Upgrade with a stale sharer

[dual-upgrade-stale-v1.trace](dual-upgrade-stale-v1.trace) on
[dual-silent-perm.yml](../../configs/dual/dual-silent-perm.yml). Lines A 0x1000, B
0x1100 and C 0x1200 are in three regions.

| seq | Record | Messages | State after |
| --- | --- | --- | --- |
| 0 | CPU reads A | GetS; no entry: allocate; MemRead; GrantM (clean) | R(CPU){A} |
| 1 | Accel reads A | Split of present A: line entry M{CPU}; ProbeS CPU (clean M, downgraded); ProbeDone; MemRead; GrantS. The region entry is freed | A S{CPU, accel} |
| 2 | Accel reads B | GetS; allocate; MemRead; GrantM | R(accel){B} |
| 3 | Accel reads C | Victim way 0, clean S A: dropped silently, so A's entry still names the accel. GetS; allocate; MemRead; GrantM | R(accel){B}, R(accel){C} |
| 4 | CPU writes A | Permission miss: Upgrade; ProbeI accel, which holds nothing: only ProbeDone (`empty_probe_targets`). No memory read; GrantM without data | A M{CPU} |
| 5 | Accel reads A | GetS; victim way 1, clean M B: dropped silently. ProbeS CPU: ProbeData, MemWrite, MemAck, A downgraded; ProbeDone; MemRead; GrantS | A S{CPU, accel} |

Seq 4 is the case the stale entry makes visible: the directory sends ProbeI to
an agent that no longer holds the line, and the Upgrade still completes with no
data, because the requester's own S copy is intact.

| Counter | dual |
| --- | ---: |
| read_ops / write_ops | 5 / 1 |
| cache_data_misses / cache_permission_misses | 5 / 1 |
| directory_demand_lookups | 6 |
| memory_line_reads / memory_line_writes | 5 / 1 |
| downgraded_lines | 2 |
| invalidated_lines.cache_replacement | 2 |
| dirty_writeback_lines.coherence | 1 |
| peak_line_entries_live / peak_region_entries_live | 1 / 2 |
| split_line_allocations / split_owner_transfers | 1 / 1 |
| silent_evictions / empty_probe_targets / permission_only_grants | 2 / 1 / 1 |

Traffic (43 messages): GetS 5, Upgrade 1, GrantS 2 / 128, GrantM 4 / 192 (three
with data), ProbeS 2, ProbeI 1, ProbeData 1 / 64, ProbeDone 3, Commit 6,
CommitAck 6, MemRead 5 / MemData 5, 320, MemWrite 1, 64 / MemAck 1. Links:
cache→directory 16 / 64, directory→cache 15 / 320, directory→memory 6 / 64,
memory→directory 6 / 320.

### Why an Upgrade's S copy cannot disappear first

An Upgrade relies on the requester still holding its S copy when the grant
arrives. Only one operation is active at a time, and the Upgrade's directory
transaction probes only the other sharers, so nothing can invalidate that copy
in between. In a concurrent protocol another writer's ProbeI could arrive first
([protocol](../../docs/protocol.md#upgrades-without-data)); this model instead
stops with an error if an Upgrade ever finds the requester not registered as a
sharer.

## Software mode

Software mode ([protocol](../../docs/protocol.md#software-baseline-and-explicit-handoff),
[0007](../../docs/decisions/0007-realism-pass.md) row 15) has no directory: a
read or write hits any valid line, a miss reads memory into a clean line, a
dirty victim is written to memory, and a HANDOFF flushes the producer's dirty
lines and invalidates the consumer's copies. These values are hand calculations
from the specification, made before running the model; the model replay
(`MODEL_REPLAY_TEST_FILTER=software-traces`) checks every counter and every
traffic entry. Counters not listed are 0, including every directory counter.

Every software message has cause `software` and the 10-byte header; MemWrite
and MemData add a 64-byte line. MemRead and MemWrite count as
directory→memory and MemData and MemAck as memory→directory, because in
software mode those links run between the cache and memory
([metrics](../../docs/metrics.md#traffic-data-movement-and-invalidation)).
`dirty_writeback_lines.software` is `software_flush_lines`.

### Producer/consumer

[producer-consumer-v1.trace](producer-consumer-v1.trace) on
[software-default.yml](../../configs/software/software-default.yml), from
[the walkthrough](#producerconsumer-handoff):

| seq | Record | Software cache action |
| --- | --- | --- |
| 0 | CPU writes A 0x1000 | Miss: MemRead; A dirty |
| 1 | CPU reads A | Read hit |
| 2 | HANDOFF CPU→accel | The accel holds nothing. Flush A: MemWrite; the CPU keeps A clean |
| 3 | Accel reads A | Miss: MemRead returns seq 0's value |
| 4 | Accel writes A | Write hit on its clean copy; A dirty |
| 5 | HANDOFF accel→CPU | The CPU's A is clean, so no reject. Flush the accel's A: MemWrite. Invalidate the CPU's stale A |
| 6 | CPU reads A | Miss: MemRead returns seq 4's value |

| Counter | Value |
| --- | ---: |
| read_ops / write_ops / handoff_ops | 3 / 2 / 2 |
| cache_read_hits / cache_write_hits | 1 / 1 |
| cache_data_misses | 3 |
| memory_line_reads / memory_line_writes | 3 / 2 |
| invalidated_lines.software | 1 |
| dirty_writeback_lines.software (software_flush_lines) | 2 |

Traffic, all `software`: MemRead 3 (30 / 0 / 30), MemData 3 (30 / 192 / 222),
MemWrite 2 (20 / 128 / 148), MemAck 2 (20 / 0 / 20). Links: directory→memory
5 / 50 / 128 / 178, memory→directory 5 / 50 / 192 / 242.

### A handoff over three lines

[software-handoff-v1.trace](software-handoff-v1.trace) on
[software-default.yml](../../configs/software/software-default.yml). Lines A 0x2000,
B 0x2040, C 0x2080; the HANDOFF covers all three (192 bytes).

| seq | Record | Software cache action |
| --- | --- | --- |
| 0 | Accel reads A | Miss: MemRead; A clean (zeros) |
| 1 | CPU writes A | Miss: MemRead; A dirty. The accel's A is now stale |
| 2 | CPU reads B | Miss: MemRead; B clean |
| 3 | HANDOFF CPU→accel, A-C | Rule 1: the accel's only line in range, A, is clean. Rule 2, in address order: A dirty, flush (MemWrite, MemAck), A stays valid and clean; B clean, nothing; C absent, nothing. Rule 3: invalidate the accel's A |
| 4 | Accel reads A | Miss: MemRead returns seq 1's value |
| 5 | CPU reads A | Read hit: the flush kept the CPU's copy |

| Counter | Value |
| --- | ---: |
| read_ops / write_ops / handoff_ops | 4 / 1 / 1 |
| cache_read_hits | 1 |
| cache_data_misses | 4 |
| memory_line_reads / memory_line_writes | 4 / 1 |
| invalidated_lines.software | 1 |
| dirty_writeback_lines.software | 1 |

Traffic, all `software`: MemRead 4 (40 / 0 / 40), MemData 4 (40 / 256 / 296),
MemWrite 1 (10 / 64 / 74), MemAck 1 (10 / 0 / 10). Links: directory→memory
5 / 50 / 64 / 114, memory→directory 5 / 50 / 256 / 306. Without seq 3, seq 4
would hit the accel's stale A and read zeros.

### Rejected handoff

[software-handoff-reject-v1.trace](software-handoff-reject-v1.trace) on
[software-default.yml](../../configs/software/software-default.yml). Seq 0 leaves the
accel with B 0x2040 dirty, seq 1 the CPU with A 0x2000 dirty. Seq 2's HANDOFF
from the CPU to the accel covers A and B, so rule 1 rejects it: the consumer
holds a dirty line in the range. The run stops with an input error at seq 2
naming the consumer and the line. Nothing was flushed: the CPU's A is still
dirty and memory has no copy of it. In hardware modes the trace completes,
because HANDOFF does nothing there.

### Missing return handoff (negative test)

[software-missing-handoff-v1.trace](software-missing-handoff-v1.trace) on
[software-default.yml](../../configs/software/software-default.yml) is a labeled negative
test, not a comparison trace: producer/consumer without seq 5. Seq 0-3 run as
in that trace; seq 2's flush kept the CPU's copy valid. At seq 4 the CPU's
read hits that stale copy and returns 0x1122334455667788, so the scoreboard
fails the run: `seq 4 read data: byte 0x1000 expected 0x11 actual 0x88`. In
line mode the same trace passes.

### Dirty and clean evictions

[software-evict-v1.trace](software-evict-v1.trace) on
[software-evict.yml](../../configs/software/software-evict.yml): 2 cache slots per
agent (one set, `round_robin`). Lines A 0x1000, B 0x1040, C 0x1080.

| seq | Record | Software cache action | CPU slots after |
| --- | --- | --- | --- |
| 0 | CPU writes A | Miss: way 0 free; MemRead | A dirty, -; pointer 1 |
| 1 | CPU writes B | Miss: way 1 free; MemRead | A dirty, B dirty; pointer 0 |
| 2 | CPU reads C | Miss: victim way 0, dirty A: MemWrite, MemAck; MemRead C | C, B dirty; pointer 1 |
| 3 | CPU reads A | Miss: victim way 1, dirty B: MemWrite, MemAck; MemRead A returns seq 0's value | C, A; pointer 0 |
| 4 | CPU reads B | Miss: victim way 0, clean C, dropped with no message; MemRead B returns seq 1's value | B, A; pointer 1 |

| Counter | Value |
| --- | ---: |
| read_ops / write_ops | 3 / 2 |
| cache_data_misses | 5 |
| memory_line_reads / memory_line_writes | 5 / 2 |
| invalidated_lines.cache_replacement | 3 |
| dirty_writeback_lines.cache_replacement | 2 |

Replacement writes count as `cache_replacement`, separate from flushes, while
their messages, like every software message, have cause `software`. Traffic:
MemRead 5 (50 / 0 / 50), MemData 5 (50 / 320 / 370), MemWrite 2
(20 / 128 / 148), MemAck 2 (20 / 0 / 20). Links: directory→memory
7 / 70 / 128 / 198, memory→directory 7 / 70 / 320 / 390.

## Miss causes and bypass-eligible lookups

The model-only counters of [metrics](../../docs/metrics.md#model-only-counters)
give each cache miss one cause, the latest change to that line in the
requester's own cache, and count the demand lookups a region permission buffer
could have skipped. These values are hand calculations from those definitions,
made before running the model; the model replay
(`MODEL_REPLAY_TEST_FILTER=miss-cause-traces`) checks them, with the existing
counters listed. Causes not listed are 0.

Data-miss causes: `cold` (never held), `cache_replacement`, `coherence`,
`false_invalidation`, `directory_replacement`, `split_replacement`,
`software`. Permission-miss causes: `shared_grant` (installed S by its own
read, no M since, and no other agent made it S), `coherence` (downgraded by a
probe for this line), `collateral_downgrade` (downgraded by a region probe for
another line), and, with `read_grant: exclusive` only, `sharer_present` (its
read got S because another agent was registered for the line) and
`region_sharer` (S because another agent was in the region-mode entry, none of
them holding the line). In the tables, "cause" names the cause of the record's
own miss, and "bypass" marks an eligible lookup. `owner_region_lookups`
counts the dual lookups that find the requester's own region entry and no line
entry, whatever the presence bit; it is 0 in the other modes.

### Line mode

[miss-causes-line-v1.trace](miss-causes-line-v1.trace) on
[line-evict.yml](../../configs/line/line-evict.yml): 2 cache slots and 2
directory entries, one set each, `round_robin`. Lines A 0x1000, B 0x1040, C
0x1080. Caches are `[way 0, way 1] p`; `dir` lists the two entries.

| seq | Record | Messages | Cause | State after |
| --- | --- | --- | --- | --- |
| 0 | CPU reads A | GetS; A U: GrantS | cold | CPU [A S, -] p1; dir [A S{CPU}, -] p1 |
| 1 | CPU writes A | Permission miss: GetM; no other sharer; GrantM | shared_grant | CPU A M\* |
| 2 | Accel reads A | GetS; ProbeS CPU: ProbeData, MemWrite, A downgraded; GrantS | cold | A S{CPU, accel}; accel [A S, -] p1 |
| 3 | CPU writes A | Permission miss: GetM; ProbeI accel: A invalidated; GrantM | coherence (permission: the seq 2 downgrade) | A M{CPU}; accel empty |
| 4 | Accel reads A | GetS; ProbeS CPU: ProbeData, MemWrite, downgrade; GrantS | coherence (the seq 3 invalidation) | A S{CPU, accel}; accel [-, A S] p0 |
| 5 | CPU reads B | GetS; new entry in dir way 1 | cold | CPU [A S, B S] p0; dir [A, B S{CPU}] p0 |
| 6 | CPU reads C | Victim way 0, clean A: PutS, A becomes S{accel}. Dir full, victim A: ProbeI accel, A invalidated (directory_replacement); C takes way 0 | cold | CPU [C S, B S] p1; accel empty; dir [C S{CPU}, B S{CPU}] p1 |
| 7 | Accel reads A | GetS; dir victim B: ProbeI CPU, B invalidated (directory_replacement); A takes way 1 | directory_replacement (seq 6) | accel [A S, -] p1; CPU [C S, -]; dir [C, A S{accel}] p0 |
| 8 | CPU reads B | GetS; dir victim C: ProbeI CPU, C invalidated (directory_replacement); B takes way 0 | directory_replacement (seq 7) | CPU [-, B S] p0; dir [B S{CPU}, A S{accel}] p1 |
| 9 | CPU reads A | GetS; A S{accel}: GrantS | cache_replacement (its own seq 6 victim) | CPU [A S, B S] p1; A S{CPU, accel} |

Seq 9 shows "the most recent removal wins": the CPU's A was downgraded at seq
4 and then replaced by its own cache at seq 6, so the miss is the CPU's own
replacement. The directory invalidated three lines (accel A, CPU B, CPU C) but
only two came back as misses: an invalidation counts a miss only if the agent
uses the line again. Line mode has no region permission, so no lookup is
bypass-eligible.

| Counter | Value |
| --- | ---: |
| cache_data_misses / cache_permission_misses | 8 / 2 |
| directory_demand_lookups | 10 |
| invalidated_lines.coherence / .cache_replacement / .directory_replacement | 1 / 1 / 3 |
| data_miss_causes: cold / coherence / directory_replacement / cache_replacement | 4 / 1 / 2 / 1 |
| permission_miss_causes: shared_grant / coherence | 1 / 1 |
| bypass_eligible_lookups | 0 |

### Region mode

[miss-causes-region-v1.trace](miss-causes-region-v1.trace) on
[region-one-entry.yml](../../configs/region/region-one-entry.yml): one region
entry, 8 cache slots, so no cache replacement. Region R0 0x1000 holds A 0x1000,
B 0x1040, C 0x1080 and D 0x10c0; E 0x1100 is in R1. A region-mode lookup is
bypass-eligible when the entry already makes the requester its M owner, or,
for a GetS, a sharer: those rows send no probe and change no state.

| seq | Record | Messages | Cause | Bypass | State after |
| --- | --- | --- | --- | --- | --- |
| 0 | CPU writes A | GetM; R0 absent: GrantM | cold | no (absent) | R0 M{CPU}; CPU A M\* |
| 1 | CPU reads B | GetS; M{CPU}: GrantM | cold | yes (owner) | CPU B M |
| 2 | CPU writes C | GetM; M{CPU}: GrantM | cold | yes (owner) | CPU C M\* |
| 3 | Accel reads D | GetS; ProbeS CPU over R0: A and C written back, A, B, C downgraded (all collateral); GrantS | cold | no | R0 S{CPU, accel}; CPU A, B, C S; accel D S |
| 4 | CPU writes B | Permission miss: GetM; ProbeI accel over R0: D invalidated (a false invalidation); GrantM; A and C promoted to M | collateral_downgrade (seq 3) | no (S, a write) | R0 M{CPU}; CPU A M, B M\*, C M; accel empty |
| 5 | Accel reads D | GetS; ProbeS CPU over R0: B written back, A, B, C downgraded (collateral); GrantS | false_invalidation (seq 4) | no | R0 S{CPU, accel}; accel D S |
| 6 | Accel reads A | GetS; S with accel a sharer: GrantS, no probe | cold | yes (sharer read) | accel A S, D S |
| 7 | Accel writes A | Permission miss: GetM; ProbeI CPU over R0: A (target), B, C (false) invalidated; GrantM; D promoted | shared_grant (seq 6's GrantS) | no | R0 M{accel}; CPU empty; accel A M\*, D M |
| 8 | CPU reads A | GetS; ProbeS accel over R0: A written back and downgraded, D downgraded (collateral); GrantS | coherence (seq 7, target A) | no | R0 S{CPU, accel} |
| 9 | CPU reads E | GetS; R1 absent, table full, victim R0: ProbeI CPU (A), ProbeI accel (A, D), all invalidated (directory_replacement); GrantS | cold | no | R1 S{CPU}; CPU E S; accel empty |
| 10 | Accel reads D | GetS; R0 absent, victim R1: ProbeI CPU, E invalidated (directory_replacement); GrantS | directory_replacement (seq 9) | no | R0 S{accel}; accel D S |
| 11 | Accel reads A | GetS; S{accel}: GrantS | directory_replacement (seq 9) | yes (sharer read) | accel A S, D S |

Seq 4 and 5 are the cost of coarse tracking in one exchange: the CPU loses
write permission on B because of the accel's read of D, and the accel loses D
because of the CPU's write of B. false_invalidated_lines is 3 (D at seq 4, B
and C at seq 7), but only D is used again, so only one miss has that cause.

| Counter | Value |
| --- | ---: |
| cache_data_misses / cache_permission_misses | 10 / 2 |
| directory_demand_lookups | 12 |
| downgraded_lines / collateral_downgraded_lines | 8 / 7 |
| invalidated_lines.coherence / false_invalidated_lines | 4 / 3 |
| invalidated_lines.directory_replacement / region_directory_evictions | 4 / 2 |
| data_miss_causes: cold / false_invalidation / coherence / directory_replacement | 6 / 1 / 1 / 2 |
| permission_miss_causes: collateral_downgrade / shared_grant | 1 / 1 |
| bypass_eligible_lookups | 4 |

### Dual mode

[miss-causes-dual-v1.trace](miss-causes-dual-v1.trace) on
[dual-small-l.yml](../../configs/dual/dual-small-l.yml): one line entry, 4
region entries, 8 cache slots. Lines A 0x1000, B 0x1040 and C 0x1080 are in
region R. A dual lookup is bypass-eligible when no line entry tracks the target,
the region entry is the requester's own (the "Region entry owned by a" row),
and the target's presence bit is already set, so the lookup changes nothing.
With `clean_eviction: notify` a set bit means the owner holds the line, so no
lookup here is eligible: an owner's miss in its own region sets the bit, which
a later split reads to decide whether to probe the owner. Allocating a new
region entry is not eligible either. Seq 1, 8 and 11 are owner-region lookups
all the same: an owner bypass with conservative presence could skip them.

| seq | Record | Messages | Cause | Bypass | State after |
| --- | --- | --- | --- | --- | --- |
| 0 | CPU writes A | GetM; neither table: new R(CPU); GrantM | cold | no (no entry yet) | R(CPU){A}; CPU A M\* |
| 1 | CPU reads B | GetS; R owned by the CPU: GrantM | cold | no (B's bit was clear) | R(CPU){A, B}; CPU B M |
| 2 | Accel reads A | GetS; split, line table free: A M{CPU}; ProbeS CPU: ProbeData, MemWrite, downgrade; GrantS | cold | no (split) | A S{CPU, accel}; R(CPU){B} |
| 3 | CPU writes A | Permission miss: GetM on the line entry; ProbeI accel: A invalidated; GrantM | coherence (permission: seq 2 downgrade) | no (line entry) | A M{CPU} |
| 4 | Accel reads A | GetS; ProbeS CPU: ProbeData, MemWrite, downgrade; GrantS | coherence (seq 3) | no | A S{CPU, accel} |
| 5 | Accel writes A | Permission miss: GetM; ProbeI CPU: A invalidated; GrantM | shared_grant (seq 4) | no | A M{accel}; CPU A gone |
| 6 | Accel reads B | GetS; split; line table full, victim A M{accel}: ProbeI accel, ProbeData, MemWrite, A invalidated (split_replacement). B present: B M{CPU}; ProbeS CPU, downgrade; GrantS; R freed | cold | no | B S{CPU, accel}; no region entry |
| 7 | Accel reads A | GetS; no line entry for A, no region entry: new R(accel); GrantM | split_replacement (seq 6) | no (no entry yet) | R(accel){A} |
| 8 | Accel reads C | GetS; R owned by the accel: GrantM | cold | no (C's bit was clear) | R(accel){A, C} |
| 9 | CPU reads A | GetS; split; victim B S{CPU, accel}: ProbeI CPU and accel, both invalidated (split_replacement). A present: A M{accel}; ProbeS accel, downgrade; GrantS | coherence (seq 5) | no | A S{CPU, accel}; R(accel){C} |
| 10 | CPU writes B | GetM; split; victim A S{CPU, accel}: ProbeI CPU and accel, both invalidated (split_replacement). B not present: B U; GrantM | split_replacement (seq 9) | no | B M{CPU}; R(accel){C} |
| 11 | Accel reads A | GetS; no line entry for A; R owned by the accel: GrantM | split_replacement (seq 10) | no (A's bit was cleared at seq 9) | R(accel){A, C} |

Seq 10 is again "the most recent removal wins": the CPU's B was downgraded at
seq 6 and then removed by seq 9's split replacement.

| Counter | Value |
| --- | ---: |
| cache_data_misses / cache_permission_misses | 10 / 2 |
| directory_demand_lookups | 12 |
| invalidated_lines.coherence / .split_replacement | 2 / 5 |
| split_line_allocations / split_owner_transfers / line_directory_evictions | 4 / 3 / 3 |
| data_miss_causes: cold / coherence / split_replacement | 5 / 2 / 3 |
| permission_miss_causes: coherence / shared_grant | 1 / 1 |
| bypass_eligible_lookups / owner_region_lookups | 0 / 3 |

### Miss causes with an exclusive read grant

With `read_grant: exclusive` a reader that finds no other agent registered
gets M, so an S grant means another agent was there, and the write that
follows is caused by that agent, not by the requester's own grant.
[miss-causes-exclusive-v1.trace](miss-causes-exclusive-v1.trace) runs on
[line-exclusive.yml](../../configs/line/line-exclusive.yml),
[region-exclusive.yml](../../configs/region/region-exclusive.yml) and
[dual-exclusive.yml](../../configs/dual/dual-exclusive.yml): 8 cache slots, 16
line and 4 region entries, so nothing is replaced. Lines A 0x1000, B 0x1040
and C 0x1080 share region R.

| seq | Record | Line mode | Region mode | Dual mode |
| --- | --- | --- | --- | --- |
| 0 | CPU reads A | GetS; A absent: GrantM; A M{CPU}. cold | GetS; R absent: GrantM; R M{CPU}. cold | GetS; neither: new R(CPU){A}; GrantM. cold |
| 1 | Accel reads A | GetS; A M{CPU}: ProbeS CPU, A downgraded; GrantS; A S{CPU, accel}. cold; fill S because the CPU is registered | GetS; R M{CPU}: ProbeS CPU, A downgraded; GrantS; R S{CPU, accel}. cold; S because the CPU holds A | GetS; split of present A: A M{CPU}; ProbeS CPU, A downgraded; GrantS; A S{CPU, accel}; R freed. cold; S because the CPU owned A |
| 2 | Accel writes A | Permission miss: GetM; ProbeI CPU, A invalidated; GrantM; A M{accel}. **sharer_present** | GetM; ProbeI CPU over R, A invalidated; GrantM; R M{accel}. **sharer_present** | GetM on the line entry; ProbeI CPU; GrantM; A M{accel}. **sharer_present** |
| 3 | CPU reads B | GetS; B absent: GrantM; B M{CPU}. cold | GetS; R M{accel}: ProbeS accel over R: A ProbeData, MemWrite, downgraded (collateral); GrantS; R S{CPU, accel}. cold; S although the accel does not hold B | GetS; no line entry, no region entry: new R(CPU){B}; GrantM. cold |
| 4 | CPU writes B | Write hit | Permission miss: GetM; ProbeI accel over R, A invalidated (false); GrantM; R M{CPU}. **region_sharer** | Write hit |
| 5 | CPU reads C | GetS; C absent: GrantM. cold | GetS; R M{CPU}: GrantM. cold; bypass-eligible (owner) | GetS; R owned by the CPU, C's bit clear: GrantM, bit set. cold; not eligible |

In seq 0-2 the accel's write misses because the CPU had the line: alone, the
accel would have been granted M at seq 1. Seq 3-4 are the cost of the coarse region entry: the
accel is in R's mask only for A, yet the CPU's read of B gets S and its write
misses. A line directory gives the CPU M at seq 3, so line and dual mode hit
at seq 4. Seq 5 in dual mode is the owner's miss in its own region: the lookup
sets C's presence bit, so it is not eligible, while region mode's owner
lookup changes nothing and is.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| read_ops / write_ops / cache_write_hits | 4 / 2 / 1 | 4 / 2 / 0 | 4 / 2 / 1 |
| cache_data_misses / cache_permission_misses | 4 / 1 | 4 / 2 | 4 / 1 |
| directory_demand_lookups | 5 | 6 | 5 |
| downgraded_lines / collateral_downgraded_lines | 1 / 0 | 2 / 1 | 1 / 0 |
| invalidated_lines.coherence / false_invalidated_lines | 1 / 0 | 2 / 1 | 1 / 0 |
| split_line_allocations / split_owner_transfers | 0 / 0 | 0 / 0 | 1 / 1 |
| data_miss_causes.cold | 4 | 4 | 4 |
| permission_miss_causes: sharer_present / region_sharer | 1 / 0 | 1 / 1 | 1 / 0 |
| bypass_eligible_lookups | 0 | 1 | 0 |
| owner_region_lookups | 0 | 0 | 1 (seq 5) |

[miss-causes-region-exclusive-v1.trace](miss-causes-region-exclusive-v1.trace)
on [region-evict-exclusive.yml](../../configs/region/region-evict-exclusive.yml):
2 cache slots per agent (one set, `round_robin`) and 2 region entries. R0
0x1000 holds A 0x1000, B 0x1040, C 0x1080 and D 0x10c0; R1 0x1100 holds E
0x1100 and F 0x1140. It covers a GetS that finds an S entry without the
requester in its mask, and an S grant under the exclusive grant with no other
agent registered.

| seq | Record | Messages | Cause | Bypass | State after |
| --- | --- | --- | --- | --- | --- |
| 0 | CPU reads A | GetS; R0 absent: GrantM | cold | no (absent) | R0 M{CPU}; CPU [A M, -] p1 |
| 1 | Accel reads B | GetS; R0 M{CPU}: ProbeS CPU over R0, A downgraded (collateral); GrantS; fill S, the CPU not holding B | cold | no | R0 S{CPU, accel}; accel [B S, -] p1 |
| 2 | Accel reads E | GetS; R1 absent: GrantM | cold | no (absent) | R1 M{accel}; accel [B S, E M] p0 |
| 3 | Accel reads F | Victim B: PutS, last line in R0, so R0 drops the accel. GetS; R1 M{accel}: GrantM | cold | yes (owner) | R0 S{CPU}; accel [F M, E M] p1 |
| 4 | CPU reads C | GetS; R0 S{CPU}: GrantS; no other agent registered | cold | yes (sharer read) | CPU [A S, C S] p0 |
| 5 | Accel reads D | Victim E: PutS, not the last line in R1 (F). GetS; R0 S{CPU}, the accel not in the mask: GrantS; fill S, the CPU not holding D | cold | no (not in the mask) | R0 S{CPU, accel}; accel [F M, D S] p0 |
| 6 | CPU writes C | Permission miss: GetM; ProbeI accel over R0, D invalidated (false); GrantM; A promoted to M | shared_grant (seq 4) | no (S, a write) | R0 M{CPU}; CPU A M, C M\* |

Seq 4 is the one S grant under the exclusive grant with no other agent
registered: R0 is S with only the CPU, and the demand table grants S for an S
entry. The CPU's own read chose that S, so seq 6 is `shared_grant`. A protocol
could give M there, since no other agent is registered; this one keeps the
table simple. Seq 5 finds an S entry without the requester, so a region buffer
would have nothing to skip with; its fill would be `region_sharer`, but D is
lost to seq 6's false invalidation before any write.

| Counter | Value |
| --- | ---: |
| read_ops / write_ops | 6 / 1 |
| cache_data_misses / cache_permission_misses | 6 / 1 |
| directory_demand_lookups / directory_release_lookups | 7 / 2 |
| downgraded_lines / collateral_downgraded_lines | 1 / 1 |
| invalidated_lines.coherence / .cache_replacement / false_invalidated_lines | 1 / 2 / 1 |
| data_miss_causes.cold | 6 |
| permission_miss_causes.shared_grant | 1 |
| bypass_eligible_lookups | 2 |

### Existing test traces

The same counters on existing traces, from their walkthroughs above.

[Producer/consumer](#producerconsumer-handoff) on default.yml, region-default,
dual-default and software-default. Hardware modes: seq 0 and 3 are cold; seq
4's write is a permission miss on the accel's own GrantS (shared_grant); seq 6
follows seq 4's ProbeI of the CPU's A (coherence). No lookup is
bypass-eligible: in region mode each request finds the other agent's entry,
and in dual mode seq 0 allocates and seq 3 splits. Software: seq 0 and 3 are
cold, and seq 6 follows the seq 5 HANDOFF's invalidation (software).

| Counter | line | region | dual | software |
| --- | ---: | ---: | ---: | ---: |
| data_miss_causes: cold / coherence / software | 2 / 1 / 0 | 2 / 1 / 0 | 2 / 1 / 0 | 2 / 0 / 1 |
| permission_miss_causes.shared_grant | 1 | 1 | 1 | 0 |
| bypass_eligible_lookups | 0 | 0 | 0 | 0 |

[Dirty and clean evictions](#dirty-and-clean-evictions) on software-evict.yml:
seq 0-2 are cold, seq 3 and 4 follow the CPU's own replacements of A and B, so
cold 3 and cache_replacement 2.

[Region replacement keeps line entries](#region-replacement-keeps-line-entries)
on dual-small-e.yml: seq 0-4 are cold; seq 6 follows seq 4's region-victim
ProbeI of A1, so cold 5 and directory_replacement 1. Seq 1 and 2 find the
CPU's own region entry, but A1's and A2's presence bits are clear and each
lookup sets one, so neither is eligible: bypass_eligible_lookups 0, and
owner_region_lookups 2.

[Upgrade granted without data](#upgrade-granted-without-data) on
line-permission, region-permission and dual-permission: seq 0-2 are cold, and
seq 5 follows seq 3's ProbeI of the accel's A (coherence). Line mode's two
Upgrades are each on a line the CPU got by GrantS (shared_grant 2). In region
mode seq 4 hits, and seq 1 finds the CPU already a sharer (bypass). In dual
mode seq 2's split downgraded the CPU's clean M copy of A, so seq 3's Upgrade
is permission coherence, not shared_grant; seq 1 finds the CPU's own region
entry with B's presence bit clear and sets it, so it is not eligible.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| data_miss_causes: cold / coherence | 3 / 1 | 3 / 1 | 3 / 1 |
| permission_miss_causes: shared_grant / coherence | 2 / 0 | 1 / 0 | 0 / 1 |
| bypass_eligible_lookups | 0 | 1 | 0 |
| owner_region_lookups | 0 | 0 | 1 |

[A write to a silently evicted line](#a-write-to-a-silently-evicted-line) on
line-silent-perm, region-silent-perm and dual-silent-perm: seq 0-2 and seq 4
are cold, and seq 3 follows the CPU's own silent eviction of A
(cache_replacement), in every mode. Eligibility follows directory state, stale
or not. In region mode seq 3 is a write and the stale entry is S{CPU}, so it is
not eligible. In dual mode A's region entry is still the CPU's, with A's
presence bit stale but set, so seq 3 changes nothing and is eligible: memory is
current, as A was clean.

| Counter | line | region | dual |
| --- | ---: | ---: | ---: |
| data_miss_causes: cold / cache_replacement | 4 / 1 | 4 / 1 | 4 / 1 |
| bypass_eligible_lookups / owner_region_lookups | 0 / 0 | 0 / 0 | 1 / 1 |
