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
make sim TEST=pkg_check SIM_CONFIG=configs/workloads-small.yml
make sim TEST=pkg_check SIM_ARGS=+config=$PWD/configs/workloads-small.yml  # must FAIL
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
`dgc_cfg_pkg`. A test-local DPI function returns the C++ enum values, which
must equal the SV encodings. It also checks each `dgc_pkg` width and struct
width against a hand-computed value for 64-byte lines. A field comparison only catches a swapped or truncated
value when the config tells those fields apart. Run it with
`SIM_CONFIG=tb/sim/pkg_check/wide.yml` too: every numeric field there is
distinct, `directory_region_entries` needs 64 bits, and `read_grant` is
`exclusive` so its package bit is checked set. `CFG_SHA256` is the hash of
`SIM_CONFIG`, copied in from Make, and only its length is checked. It is not a
hash of the `+config=` file, so result provenance must hash that file itself.

[`dpi_check/`](dpi_check/) checks the DPI adapter under VCS,
with no RTL. It reports hand-derived state and counters for test trace seq 0-3,
including seq 3's ProbeS writeback through `dgc_mem_write`. A byte-63 error
must fail, the right state must pass, and an early `dgc_finish` must be
refused. That proves VCS passes the arguments, including a 512-bit line, the
way the adapter expects. It needs the 7-record test trace trace (the default
`SIM_TRACE`); any config that replays it works.

[`line_trace/`](line_trace/) is the line and region RTL against the model. The
DUT is `rtl/common/dgc_line_top.sv`. Memory is
`tb/agents/dgc_tb_mem.sv`, with seeded stalls and latency up to F = 8 cycles,
and SVA is bound from `tb/assertions/`. Records run one at a time. After each
`op_done` the testbench checks that nothing is in flight, then reports every
cache slot, pointer, directory entry and counter. During the record it logs
every accepted probe and memory write. `dgc_complete` compares all of them
with the model. The run writes `runs/line_trace/result.json`
(`backend: rtl`). Any line or region trace and config work:

```sh
make sim TEST=line_trace                       # the producer/consumer test trace
make sim TEST=line_trace SEED=7                # other memory timing
make sim TEST=line_trace SIM_TRACE=<trace> SIM_CONFIG=<config.yml>
make line-rtl-test                               # the three line test traces, each with its config
make rtl-test                                    # every RTL test; see below
```

`make rtl-test` (`scripts/rtl_test.py`) is the full RTL regression, 374 cases:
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
- the exclusive read grant ([0006](../../docs/decisions/0006-exclusive-read-grant.md)),
  on `line-exclusive.yml`, `region-exclusive.yml` and `dual-exclusive.yml`:
  the six `exclusive-*` test traces on their configs, with seeds 1-3 (14
  config pairs, 42 cases), which also compare the result counters with the hand
  values in `rtl_test.py`; then every other directed trace (24, including the
  line, region and dual ones) and the seven non-random tiny presets on each of the
  three configs, with seed 1 only (72 and 21 cases), checked against the model
  alone. These replays use one seed to keep the run time down.

Region and dual case names include the config, as in
`directed/line-evict-v1/region-evict/seed1`. `RTL_TEST_FILTER=dual` selects
the dual cases; `region` also matches `dual-region-evict`.

It prints PASS or FAIL per case and keeps going after a failure.
`RTL_TEST_FILTER=<text>` runs only the matching cases. Each case's logs and
`result.json` go to `runs/rtl-test/<case>/`, and `runs/rtl-test/summary.json`
records each case's mode, seed, F and watchdog. A failure at a named seq also gets
`repro.trace` and a printed replay command. Same seed, same config, so the
same cycles: the trace through the failing record replays the failure. It is a
prefix, not a minimized trace. `runs/` is rewritten by the next run, so copy
a failing trace out to keep it.

The default trace touches one line and never evicts, so on its own it can't
catch eviction bugs. `make line-rtl-test` also runs the
[eviction test trace](../../workloads/tests/README.md#line-mode-eviction)
on `configs/line-evict.yml`. The result's `simulation_seed` is the seed VCS
used (`$get_initial_random_seed()`): VCS runs `SEED=0` as seed 1.

A mismatch stops the run with the seq, the component and the field, for
example `seq 3 cache 0 slot 0 state: rtl M model S`. An assertion failure
names the property.

Rebuild rule: VCS can drop its SV sources from `simv.daidir/.vcs.timestamp`
after a C-only relink and then ignore later SV edits. `vcs.mk` therefore
removes that file whenever Make decides simv must be rebuilt.

## Known quirks

VCS compiles DPI C++ with `-w`, so `-Wall` in `-CFLAGS` has no effect. Code compiled
only under VCS needs its own warning build; `make model-test` covers the model
library and the adapter.

## Known benign messages

- `Unsupported Linux version/kernel` warnings from this VCS release.
- `cc1: warning: '-std=c++17' is valid for C++ ... but not for C`: `-CFLAGS`
  also reaches VCS's generated C files.
- `Segmentation fault ... cfs_ident_exec` during the Verdi KDB step. It also
  occurs in the ee477 flow; compile and simulation still succeed.
