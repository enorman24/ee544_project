# Trace format v1

Status: accepted on 2026-10-25; the C++ parser and rejection tests are implemented;
replay is not implemented yet. HANDOFF
maintenance semantics follow the software-mode protocol status (a no-op in
hardware modes). All generators and
backends use this contract. One C++ parser will serve standalone replay and the
eventual simulator adapter; do not implement a second independent RTL parser.

## Encoding and fields

Use ASCII text in UTF-8 files with LF or CRLF endings. Ignore blank lines and
whole-line comments whose first non-whitespace character is #. Inline comments
are not allowed. Tokens are separated by spaces/tabs. The first non-comment
line is exactly `DGTRACE 1`. All later non-comment lines contain seven fields:

```text
seq agent op address size value peer
```

| Field | Rule |
| --- | --- |
| seq | Decimal integer, consecutive from 0, at most 2^32 - 1 |
| agent | Decimal 0 (CPU-like) or 1 (accelerator-like) |
| op | Case-sensitive READ, WRITE, or HANDOFF |
| address | Unsigned hexadecimal byte address, with 0x prefix |
| size | Positive decimal byte count |
| value | Unsigned 0x hexadecimal value or literal - as defined below |
| peer | Decimal other-agent ID for HANDOFF; otherwise - |

No numeric signs, separators, or suffixes. Decimal leading zeros remain decimal;
hex digits may be either case. Reject overflow, unknown versions/operations,
wrong field counts, duplicate headers, and nonconsecutive seq. EOF ends the
trace; zero records are legal. Validate the entire trace and configuration
before execution. Runtime protocol/data errors report the failing seq.

## Operations

READ/WRITE sizes are 1, 2, 4, or 8 bytes, naturally aligned to size, wholly within
one line and configured memory. Reject crossing accesses rather than silently
expanding them. WRITE requires a value fitting size bytes. READ permits either
an expected value with that bound or - to omit the extra fixture assertion.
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

## Ordering and result boundary

Issue records strictly by seq, only after the preceding record completes. seq
expresses workload order, never execution time. No timestamps or implicit delays
are encoded. Concurrency requires explicit dependency and serialization rules
under a future version.

HANDOFF identifies publication even in this serialized stream. Hardware modes
complete it without maintenance; software mode flushes dirty producer lines and
invalidates consumer copies. Valid comparison traces include every handoff
required to make written data visible to the next reader. Global order alone
cannot fix a stale private software cache.

Finish the final record at EOF without implicitly draining caches. Compare
architectural data with dirty bytes overlaid on backing memory. A negative test
with omitted maintenance must be labeled separately from valid comparisons.

Save SHA-256 of the exact input bytes, including comments/line endings, along
with complete configuration and generation seed. See the
[fixture](../workloads/fixtures/producer-consumer-v1.trace) and its
[walkthrough](../workloads/fixtures/README.md).
