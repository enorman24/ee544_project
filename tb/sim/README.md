# VCS simulation flow

The top-level `Makefile` includes [`vcs.mk`](vcs.mk) for simulator settings and
[`mk/env.mk`](../../mk/env.mk) for tool paths. Run everything from the
repository root.

```sh
make env                 # resolved VCS/Verdi paths and license server
make sim                 # compile if stale, run TEST (default smoke), check PASS
make sim TEST=smoke SEED=3 WAVES=0 SIM_ARGS=+foo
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
- optional `*.cc` DPI-C sources, declared `extern "C"`.

Compile output goes to `build/vcs/<name>/`; each run replaces `runs/<name>/`
(`sim.log`, waveform, `ucli.key`). A run passes only if the log contains a line
starting with `DGC_RESULT: PASS`, so a testbench must print that token after its
checks. `$fatal`, a missing token, or a VCS error exits nonzero.

[`smoke/`](smoke/) is a flow check, not a protocol test: a counter, one DPI-C
call into C++17 code, and waveform dumping when `+waves` is passed.

## Known benign messages

- `Unsupported Linux version/kernel` warnings from this VCS release.
- `cc1: warning: '-std=c++17' is valid for C++ ... but not for C`: `-CFLAGS`
  also reaches VCS's generated C files.
- `Segmentation fault ... cfs_ident_exec` during the Verdi KDB step. It also
  occurs in the ee477 flow; compile and simulation still succeed.
