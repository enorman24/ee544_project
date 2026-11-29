# VCS simulation flow

The top-level `Makefile` includes [`vcs.mk`](vcs.mk) for simulator settings and
[`mk/env.mk`](../../mk/env.mk) for tool paths. Run everything from the
repository root.

```sh
make env                 # resolved VCS/Verdi paths and license server
make sim                 # compile if stale, run TEST (default smoke), check PASS
make sim TEST=smoke SEED=3 WAVES=0 SIM_ARGS=+foo
make sim TEST=pkg_check  # model-linked; see below
make sim TEST=dpi_check  # model-linked; see below
make sim TEST=line_trace  # line/region RTL vs the model; see below
make sim-build           # compile only
make view                # open runs/TEST/waves.fsdb in Verdi (needs a display)
```

## Tools

| Tool | Version | Default location |
| --- | --- | --- |
| VCS | Q-2020.03-SP1 | `/home/projects/ee477.2025wtr/cad/synopsys/vcs/Q-2020.03-SP1` |
| Verdi | Q-2020.03-SP2-8 | `/home/projects/ee477.2025wtr/cad/synopsys/verdi/Q-2020.03-SP2-8` |
| License | Synopsys | `27008@synopsysls.s.uw.edu` (UW network) |
| DPI C++ | system g++ 8.5, `-std=c++17` | linked by VCS |

These are the UW ECE lab paths from the ee477 Hammer setup. Override
`VCS_HOME`, `VERDI_HOME`, or `SNPSLMD_LICENSE_FILE` from the shell or in an
ignored `mk/local.mk`. Without Verdi the flow dumps VCD instead of FSDB.

## Tests

`TEST=<name>` selects `tb/sim/<name>/`, which provides:

- `<name>.f`: SystemVerilog sources, one per line, relative to the repository
  root (`#` starts a comment);
- `<name>_tb`: the top module;
- optional `*.cc` DPI-C sources, declared `extern "C"`;
- optional `extra-tops`: further top-level modules, one per line, such as a
  bindfile.

Compile output goes to `build/vcs/<name>/`; each run replaces `runs/<name>/`
(`sim.log`, waveform, `ucli.key`). A run passes only if the log contains a line
starting with `DGC_RESULT: PASS`, so a testbench must print that token after its
checks. `$fatal`, a missing token, or a VCS error exits nonzero.

[`smoke/`](smoke/) is a flow check, not a protocol test: a counter, one DPI-C
call into C++17 code, and waveform dumping when `+waves` is passed.

### Model-linked tests

A test directory that contains a file named `uses-model` is model-linked.
For it, `vcs.mk`:

- builds in `build/vcs/<name>/<config-stem>-<sha8>/`, keyed by the content of
  `SIM_CONFIG`, so switching or editing the config recompiles;
- generates `dgc_cfg_pkg.sv` there with `build/model/dgc_cfg_sv` and compiles
  it before `<name>.f`;
- links the model library (`model/src/*.cc` except `main.cc`) and the DPI
  adapter ([`tb/dpi/dgc_dpi.cc`](../dpi/README.md)) as DPI-C sources, with
  `-I model/include`;
- after VCS, compiles the adapter with VCS's generated `vc_hdrs.h`
  force-included, so an SV import that doesn't match `dgc_dpi.hpp` fails the
  build;
- passes `+config=` and `+trace=` (absolute `SIM_CONFIG` and `SIM_TRACE`) to
  `simv`.

```sh
make sim TEST=pkg_check                                   # configs/default.yml
make sim TEST=pkg_check SIM_CONFIG=configs/workloads/workloads-small.yml
make sim TEST=pkg_check SIM_CONFIG=tb/sim/pkg_check/agents16.yml  # 4-bit agent fields
make sim TEST=pkg_check SIM_CONFIG=tb/sim/pkg_check/sets.yml      # ways and tree_plru
make sim TEST=pkg_check SIM_ARGS=+config=$PWD/configs/workloads/workloads-small.yml  # must FAIL
```

Rebuild rules. The package is rewritten only when its text changes, so model
rebuilds that don't change it (a doc edit, for example) don't recompile VCS.
VCS doesn't track C++ headers, so a header change removes `csrc/`,
`simv.daidir/` and `simv`, and VCS compiles from scratch.

`SIM_ARGS` comes before the default plusargs and `simv` takes the first
match, so the last line runs a simv built for one config against another. The
testbench's time-0 check against the C++ parser must then stop it. Config and
trace paths must not contain spaces.

[`pkg_check/`](pkg_check/) checks the packages. It opens
`+config=` through the DPI adapter and compares every field with
`dgc_cfg_pkg`, except the owner bypass fields, which the package lacks because
the RTL accepts only the bypass off. A test-local DPI function returns the C++ enum values, which
must equal the SV encodings. It also checks each `dgc_pkg` width and struct
width against a hand-computed value for 64-byte lines, with the agent field
width from a hand table (1 bit for 2 agents, 2 for 3-4, 3 for 5-8, 4 for
9-16), each agent's cache size, each table's ways and the `tree_plru` widths,
and the package's `plru_victim` and `plru_touch` against trees worked out by
hand from the protocol's heap numbering. A field comparison only catches a swapped or truncated
value when the config tells those fields apart. Run it with
`SIM_CONFIG=tb/sim/pkg_check/wide.yml` too: every numeric field there is
distinct where the RTL subset allows, `directory_region_entries` needs 64 bits, and `read_grant` is
`exclusive` so its package bit is checked set. `agents16.yml` is the same
with 16 agents and 7 CPUs. `sets.yml` is a dual-mode `tree_plru` config with
different ways in every table (2, 8 and 16) and different set counts, so a
swapped ways field is caught. `make rtl-test` also runs it on the options twin
of `default.yml`, where `dirty_transfer` is `forward` and `upgrade_grant` is
`permission`, so those package bits are checked set. `CFG_SHA256` is the hash of
`SIM_CONFIG`, copied in from Make, and only its length is checked. It is not a
hash of the `+config=` file, so result provenance must hash that file itself.

[`dpi_check/`](dpi_check/) checks the DPI adapter under VCS,
with no RTL. It reports hand-derived state and counters for test trace seq 0-3,
including seq 3's ProbeS writeback through `dgc_mem_write`. A byte-63 error
must fail, a FwdData report the model did not send must fail with a message
that repeats its four arguments, the right state must pass, and an early
`dgc_finish` must be refused. That proves VCS passes the arguments, including
a 512-bit line, the way the adapter expects. It needs the 7-record test trace
(the default
`SIM_TRACE`); any 2-agent config with one `round_robin` set per cache and table
that replays it works.

[`line_trace/`](line_trace/) is the line and region RTL against the model. The
DUT is `rtl/common/dgc_line_top.sv`. Memory is
`tb/agents/dgc_tb_mem.sv`, with seeded stalls and latency up to F = 8 cycles,
and SVA is bound from `tb/assertions/`. Records run one at a time. After each
`op_done` the testbench checks that nothing is in flight, then reports every
cache slot, directory entry, each set's replacement state and every counter
(traffic as message counts by opcode and cause; the adapter derives the byte
counts and link totals). During the record it logs
every accepted probe, FwdData and memory write. `dgc_complete` compares all of
them with the model. The run writes `runs/line_trace/result.json`
(`backend: rtl`), whose `rtl` object also holds the measured latency of each
record, from its `op_req` handshake to its `op_done` handshake, by operation
type ([metrics](../../docs/metrics.md#model-result-format-v1), never compared with the
model; these cycles depend on `SEED`). Any line, region or dual trace and config in the
[RTL subset](../../docs/configuration.md#rtl-subset) work, with 2 to 16
agents, any sets, either replacement policy, and either setting of
`dirty_transfer` and of `upgrade_grant`; each cache has its role's size:

```sh
make sim TEST=line_trace                       # the producer/consumer test trace
make sim TEST=line_trace SEED=7                # other memory timing
make sim TEST=line_trace SIM_TRACE=<trace> SIM_CONFIG=<config.yml>
make line-rtl-test                               # the three line test traces, each with its config
make rtl-test                                    # every RTL test; see below
```

`make rtl-test` (`scripts/rtl_test.py`) is the full RTL regression, 955 cases.
Every result is `diagnostics_v4`, and hand values are compared by counter name:
the 28 `diagnostics_v3` counters, plus the hand-counted traffic of
producer/consumer, region-table-evict, dual-split-victim and dual-release
([Traffic](../../workloads/tests/README.md#traffic)) on their usual configs,
and of the forwarding and Upgrade traces
([Protocol options](../../workloads/tests/README.md#protocol-options)). The cases:
- smoke;
- pkg_check on three configs;
- dpi_check;
- the three line test traces with seeds 1-3 (9 cases);
- 17 region-mode replays with seeds 1-3 (51 cases): the twelve region test
  traces and the three line test traces, each with the config named in
  [the test traces](../../workloads/tests/README.md#region-mode), plus
  line-boundary and line-evict with one-line regions;
- the four tiny synthetic presets, generated with `default.yml`
  seed 0, replayed on `default.yml`, the small-capacity
  `line-pressure.yml`, `region-default.yml` and `region-evict.yml` with
  seeds 1-3 (48 cases);
- 12 dual-mode replays with seeds 1-3 (36 cases): the nine dual test traces
  and the three line test traces, each with the config named in
  [the test traces](../../workloads/tests/README.md#dual-mode). These also
  compare the result counters with the hand values kept in `rtl_test.py`;
- the four tiny presets on `dual-default.yml`, `dual-small-l.yml` and
  `dual-small-e.yml` with seeds 1-3 (36 cases);
- the tiny `sparse_gather`, `flag_queue` and `read_shared` presets on
  `default.yml`, `region-default.yml` and `dual-default.yml` (27 cases), and
  the constrained-random `random` stress preset on `line-evict.yml`,
  `region-evict.yml`, `region-one-slot.yml`, `dual-small-l.yml`,
  `dual-small-e.yml`, `dual-one-slot.yml`, and the exclusive-read
  `line-evict-exclusive.yml`, `region-evict-exclusive.yml` and
  `dual-small-l-exclusive.yml` (27 cases), all with seeds 1-3;
- the five tiny presets sized so coherence causes the misses
  (`partitioned_reuse`, `llm_serve_paged`, `agentic_colocate`, `taskq_steal`,
  `embed_zipf`) on `default.yml`, `region-default.yml` and `dual-default.yml`
  with seeds 1-3 (45 cases), plus on the three exclusive-read configs and, in
  the options cases below, on the nine options configs, at seed 1 (15 and 45
  cases);
- the exclusive read grant ([0006](../../docs/decisions/0006-exclusive-read-grant.md)),
  on `line-exclusive.yml`, `region-exclusive.yml` and `dual-exclusive.yml`:
  the six `exclusive-*` test traces on their configs, with seeds 1-3 (14
  config pairs, 42 cases), which also compare the result counters with the hand
  values in `rtl_test.py`; then every other directed trace (24, including the
  line, region and dual ones) and the seven older non-random tiny presets on each
  of the three configs, with seed 1 only (72 and 21 cases; the five newer presets
  are counted in their own bullet above), checked against the model
  alone. These replays use one seed to keep the run time down;
- more agents, in cases named `agents4/`, `agents3/` and `agents16/` (94
  cases): every directed trace and config pair above (46) on its 4-agent twin,
  the same config with only `agent_count` changed (generated under
  `build/rtl-test/configs/`), at seed 1, with the same hand values where the
  2-agent case has them. With one CPU and equal cache sizes the two extra
  agents hold nothing and are never probed, so the 2-agent counts hold. Then
  the three-sharers test trace on `line-a4.yml`, `region-a4.yml` and
  `dual-a4.yml` (9 cases, hand values); the tiny `handoff`, `bulk_shared` and
  `read_shared` presets generated with `line-a4.yml` on those three configs
  (27) and the tiny `random` preset generated with `line-a4.yml` on
  `line-evict-a4.yml`, `region-evict-a4.yml` and `dual-small-l-a4.yml` (9),
  all with seeds 1-3; the producer/consumer test trace on 3- and 16-agent
  twins of `default.yml`; and pkg_check on `agents16.yml`;
- sets and replacement, in cases named `sets/` (90 cases): the conflict test
  trace of each mode on its 2-way `round_robin` and `tree_plru` configs
  (`{line,region,dual}-sets-{rr,plru}.yml`, 18 cases, hand values in
  `rtl_test.py`); the tiny `random` and `bulk_shared` presets on those six
  configs (36); the tiny `random` and `read_shared` presets generated with
  `line-a4.yml` on `line-sets-a4.yml`, `region-sets-a4.yml` and
  `dual-sets-a4.yml`, whose CPU and accelerator caches differ in size and
  set count (18), all with seeds 1-3; the three-sharers test trace on those
  three configs (9) and the cache-sizes test trace on `line-cache-sizes.yml`
  (3), with seeds 1-3 and hand values; the 4-agent `random` preset at seed 1 on
  `region-sets-a4-evict.yml` and `dual-sets-a4-evict.yml` (2), where 2-line
  regions make the 4-way region table evict in both modes; the 4-agent
  `random` preset at seed 1 on `{line,region,dual}-deep-a4.yml` (3); and
  pkg_check on `sets.yml`;
- direct forwarding and Upgrades without data, in cases named `options/`
  (337 cases, 45 of them the five newer tiny presets of the bullet above):
  - hand-counted, seeds 1-3 (51): `forward-v1` and `forward-scope-v1` on
    `{line,region,dual}-forward.yml`, `region-getm-fwd-v1` and
    `region-fwd-above-v1` on `region-forward.yml`, `upgrade-v1` and
    `upgrade-touch-v1` on `{line,region,dual}-permission.yml`,
    `upgrade-touch-v1` on `line-sets-plru-perm.yml`, `dual-upgrade-touch-v1`
    on `dual-sets-plru-perm.yml`, and `forward-scope-v1`
    on the options twin of `default.yml`. An options twin is the config with only
    `read_grant: exclusive`, `dirty_transfer: forward` and `upgrade_grant:
    permission` changed, generated as
    `build/rtl-test/configs/<config>-options.yml`. These compare the v3
    counters, `forwarded_lines`, `permission_only_grants` and every traffic
    entry with the hand values;
  - checked against the model alone, seed 1: the 24 directed traces of the
    exclusive replay, the six `exclusive-*` traces and four option traces on
    the options twins of `default.yml`, `region-default.yml` and
    `dual-default.yml` (101), and `region-fwd-above-v1` on them (3); the
    seven older non-random tiny presets on those twins
    and on the three forward and three permission configs (63); `three-sharers-v1` on the twins of
    the three `*-sets-a4.yml` (3), where agent 3's clean M copy is not
    forwarded at seq 1 and agent 2 forwards to agent 3 at seq 4; `forward-v1`,
    `upgrade-v1` and `upgrade-touch-v1` on the twins of the three `tree_plru`
    `*-sets-plru.yml` (9), where forward-v1's FwdData install is the first
    touch of its set and upgrade-touch-v1's Upgrade decides the next victims
    (upgrade-v1's upgraded units are alone in their sets), and
    `dual-upgrade-touch-v1` on the twin of `dual-sets-plru.yml` (1); the 4-agent
    `random` preset
    on the twins of the two `*-sets-a4-evict.yml` (2); `forward-v1`,
    `upgrade-v1` and the `bulk_shared` preset on two-option twins of the same
    three default configs (18): `<config>-exclusive-forward.yml` (`exclusive`
    and `forward`, with `upgrade_grant: data`) and
    `<config>-forward-permission.yml` (`shared`, `forward` and `permission`);
    a forwarding trace that `rtl_test.py` writes under `build/rtl-test/traces/`
    on the 3- and 16-agent twins of the `forward-permission` twins (6), where
    FwdData goes between agents 2, 0 and 1, and 15, 0, 7 and 9; the `random`
    preset, generated at 16 and at 5 agents, on 16-agent twins of the
    forward/permission twins of the three `*-sets-a4.yml` (3), where agents 8
    and up hit, miss and hold dirty lines, and on the 5-agent twin of
    `dual-sets-a4.yml`'s (1); and pkg_check on the twin of `default.yml`;
  - seeds 1-3: `random` on the twins of `line-evict.yml`, `region-evict.yml`,
    `dual-small-l.yml` and `dual-small-e.yml` (12), and the 4-agent `random`
    and `read_shared` presets on the twins of the three `*-sets-a4.yml` (18).

Region and dual case names include the config, as in
`directed/line-evict-v1/region-evict/seed1`. `RTL_TEST_FILTER=<text>` selects
the cases whose name contains it: `region` also matches `dual-region-evict`, so
select a mode with `RTL_TEST_MODE`, which reads the config's `mode`.

```sh
make rtl-test                              # all 955 cases, up to 8 jobs, 2 simulations
make rtl-test RTL_TEST_TIER=core           # about 80 cases; see TIERS in rtl_test.py
make rtl-test RTL_TEST_TIER=smoke          # one case per mode and the flow checks
make rtl-test RTL_TEST_MODE=dual RTL_TEST_SEEDS=1 RTL_TEST_FILTER=preset
make rtl-test RTL_TEST_JOBS=1              # one job at a time
make quick                                 # checks for the changed files
```

`core` keeps every flow and package check, every hand-counted trace and config
pair at seed 1 (but not the 4-agent twins of 2-agent pairs), one seed-2 case per
mode and one model-checked case of each option, agent-count and replacement
family. Passing `core`, `smoke` or `make quick` is not passing
the full regression. A subset (a tier other than `full`, a mode, seeds or a
filter) writes `runs/rtl-test-subset/` (or `RTL_TEST_OUT`), never
`runs/rtl-test/`, and its `summary.json` says `"complete": false`. A run
clears its output directory only if an earlier run left `.rtl-test-output` in
it, and never clears a complete run anywhere but `runs/rtl-test/`.

The regression first builds every distinct simv the cases need (`make sim-build
SIM_DEBUG=0`), then runs each case's simv directly, with the plusargs `make sim
WAVES=0` passes, in `runs/rtl-test/<case>/`. `SIM_DEBUG=0` leaves out
`-debug_access+all -kdb` and FSDB, which compiles and simulates faster; those
simvs live in `build/vcs-nodebug/`, so `make sim` (debug, for waves and
`make view`) never reuses one.

`RTL_TEST_JOBS` (`auto`, the default, or 1 to 8) is the most jobs at once, and
`RTL_TEST_CASE_JOBS` (1 to 8, default 2, at most `RTL_TEST_JOBS`) the most
simulations: phase 2 ran no faster above two, and each simv holds a seat on the
shared license server. Raising it is Elliot's call. Before each job the pool
checks the 1-minute load average (its own jobs included, which errs toward
backing off) and `MemAvailable`: it keeps a quarter of the CPUs free, so it
drops toward one job on a busy machine, and starts a job only if memory stays
above a reserve, nothing below a floor; unreadable values count as busy. It pins
itself and every child to 8 CPUs (fewer if the caller's `taskset` allows fewer)
and runs at nice +10. A VCS license checkout failure stops every launch for a
back-off (30 s, then 60 s), then one job runs at a time until a checkout
succeeds; a third failure in a row stops the run, and the cases left are
reported `NOT RUN`. Ctrl-C, SIGTERM or SIGHUP (unless ignored at start, as
under `nohup`) stops every job. Decisions go to `run.log` in the output directory,
and a pool that has started nothing for 60 s says why on stderr.

One regression or `make sim` runs at a time: `rtl_test.py`, `make sim` and
`make line-rtl-test` take a per-user lock in `/tmp` and the checkout's
`build/.rtl-test.lock` (also seen from other machines over NFS), and refuse if
either is held. Children inherit the lock, so it stays held while any of them
lives. If `rtl_test.py` is killed outright, each simv gets SIGKILL and each
build's shell SIGTERM, which it sends to the build's whole process group. Only
a process that ignores SIGTERM (nothing escalates once `rtl_test.py` is gone)
or one that leaves its process group (`setsid`) can outlive it; it keeps the
lock until it exits.

It prints PASS or FAIL per case, in case order, and keeps going after a failure.
Each case's logs and `result.json` go to `runs/rtl-test/<case>/`, and
`runs/rtl-test/summary.json` records each case's mode, seed, F and watchdog. A failure at a named seq also gets
`repro.trace` and a printed replay command. Same seed, same config, so the
same cycles: the trace through the failing record replays the failure. It is a
prefix, not a minimized trace. `runs/` is rewritten by the next run, so copy
a failing trace out to keep it.

The default trace touches one line and never evicts, so on its own it can't
catch eviction bugs. `make line-rtl-test` also runs the
[eviction test trace](../../workloads/tests/README.md#line-mode-eviction)
on `configs/line/line-evict.yml`. The result's `simulation_seed` is the seed VCS
used (`$get_initial_random_seed()`): VCS runs `SEED=0` as seed 1.

A mismatch stops the run with the seq, the component and the field, for
example `seq 3 cache 0 slot 0 state: rtl M model S`. An assertion failure
names the property.

Rebuild rule: VCS can drop its SV sources from `simv.daidir/.vcs.timestamp`
after a C-only relink and then ignore later SV edits. `vcs.mk` therefore
removes that file whenever Make decides simv must be rebuilt.

## Known quirks

Running the cases is bound by simv start-up, most likely the license checkout
(a waiting simv sleeps on a socket): the core tier's cases took 56 s with one
job, 36 s with two and 38 s with eight, hence `RTL_TEST_CASE_JOBS=2`. Compiles
do gain from eight jobs.

VCS compiles DPI C++ with `-w`, so `-Wall` in `-CFLAGS` has no effect. Code compiled
only under VCS needs its own warning build; `make model-test` covers the model
library and the adapter.

## Known benign messages

- `Unsupported Linux version/kernel` warnings from this VCS release.
- `cc1: warning: '-std=c++17' is valid for C++ ... but not for C`: `-CFLAGS`
  also reaches VCS's generated C files.
- `Segmentation fault ... cfs_ident_exec` during the Verdi KDB step. It also
  occurs in the ee477 flow; compile and simulation still succeed.
