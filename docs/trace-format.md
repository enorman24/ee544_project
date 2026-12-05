# Trace format v1

Status: accepted and implemented. HANDOFF does nothing in hardware modes,
except to an untracked accelerator under `accel_coherence: self_invalidate`
(accepted and implemented in the model) and to the software-range lines of `range_policy: trace`;
its software-mode behavior is accepted in the protocol and runs in the model. The agent range
0..A-1 is accepted ([0007](decisions/0007-realism-pass.md)) and runs in the
model; the RTL runs only the [RTL subset](configuration.md#rtl-subset).
[Policy declarations](#policy-declarations) are accepted in
[0021](decisions/0021-range-policy.md) and parsed; they apply only with
`range_policy: trace`, which is model only. Generators, the model, and RTL use this format. One
C++ parser reads traces for both the standalone model and the simulator; do not
add a second RTL parser.

## Encoding and fields

Use ASCII text in UTF-8 files with LF or CRLF endings. Ignore blank lines and
whole-line comments whose first non-whitespace character is #. Inline comments
are not allowed. Tokens are separated by spaces/tabs. The first non-comment
line is exactly `DGTRACE 1`. Zero or more [policy declarations](#policy-declarations)
may follow it. Every later non-comment line is a record of seven fields:

```text
seq agent op address size value peer
```

| Field | Rule |
| --- | --- |
| seq | Decimal integer, consecutive from 0, at most 2^32 - 1 |
| agent | Decimal agent ID, 0 through A-1 (A is the configuration's `agent_count`) |
| op | Case-sensitive READ, WRITE, or HANDOFF |
| address | Unsigned hexadecimal byte address, with 0x prefix |
| size | Positive decimal byte count |
| value | Unsigned 0x hexadecimal value or literal - as defined below |
| peer | Decimal agent ID, 0 through A-1, for HANDOFF; otherwise - |

The header stays `DGTRACE 1` at every agent count: a trace's agent IDs are
checked against the run configuration before the run, and no trace written for
two agents changes meaning. Whether an agent is a CPU or an accelerator comes
from the configuration's `cpu_agents`, not from the trace.

No numeric signs, separators, or suffixes. Decimal leading zeros remain decimal;
hex digits may be either case. Reject overflow, unknown versions/operations,
wrong field counts, duplicate headers, a policy declaration after the first
record, and nonconsecutive seq. EOF ends the
trace; zero records are legal. Validate the entire trace and configuration
before execution. Runtime protocol/data errors report the failing seq.

## Operations

READ/WRITE sizes are 1, 2, 4, or 8 bytes, naturally aligned to size, wholly within
one line and configured memory. Reject crossing accesses rather than silently
expanding them. WRITE requires a value fitting size bytes. READ permits either
an expected value with that bound or - to omit that extra check.
Both require peer -.

Data is little-endian: writing 0x1122334455667788 stores 0x88 at address and 0x11
at address + 7. Partial writes preserve all other bytes. Memory initially holds
zeros. Every actual read is checked against prior completed writes by a data
scoreboard, even if its expected field is -. A written expectation is an extra
assertion, not a substitute for checking the returned data.

HANDOFF names producer (agent), consumer (peer), and half-open byte range
[address, address + size). Agents must differ; address and size are line-aligned,
size is nonzero, and the range fits memory. value must be -. Ranges can cross
lines and regions. Its maintenance semantics are in [the protocol](protocol.md).

## Policy declarations

A declaration gives an address range a coherence policy
([range policies](protocol.md#coherence-policy-per-address-range)):

```text
POLICY address size policy
```

| Field | Rule |
| --- | --- |
| POLICY | The literal word, case-sensitive |
| address | Unsigned 0x hexadecimal byte address, a multiple of the line size |
| size | Positive decimal byte count, a multiple of the line size; the range [address, address + size) fits memory |
| policy | `software` or `uncached`. Every undeclared line is hardware, so there is no `hardware` word |

Declarations come after the header and before the first record, in ascending
address order, and no two overlap; adjacent ranges are allowed. They are not
records: they have no seq, are never issued, and are not counted as records or
operations. So a line's policy is fixed for the whole trace. Under
`range_policy: none` they are validated and ignored, so one trace replays
unchanged in every mode; under `trace`, region and dual mode also require each
range to start and end on a region boundary. Generators declare each buffer's
range rounded out to whole `buffer_align` blocks
([trace generators](../workloads/generators/README.md)).

## Ordering and result boundary

Issue records strictly by seq, only after the preceding record completes. seq
expresses workload order, never execution time. No timestamps or implicit delays
are encoded. Concurrency requires explicit dependency and serialization rules
under a future version.

HANDOFF identifies publication even in this serialized stream. Hardware modes
complete it without maintenance, except that an untracked accelerator consumer under
`accel_coherence: self_invalidate` drops its copies of the range
([untracked accelerators](protocol.md#untracked-accelerators)); software mode flushes dirty producer lines and
invalidates consumer copies, and with `range_policy: trace` so does every mode
for the range's software-range lines. Valid comparison traces include every handoff
required to make written data visible to the next reader. Global order alone
cannot fix a stale private software cache.

Finish the final record at EOF without implicitly draining caches. Compare
architectural data with dirty bytes overlaid on backing memory. A negative test
with omitted maintenance must be labeled separately from valid comparisons.

Save SHA-256 of the exact input bytes, including comments/line endings, along
with complete configuration and generation seed. See the
[test trace](../workloads/tests/producer-consumer-v1.trace) and its
[walkthrough](../workloads/tests/README.md).
