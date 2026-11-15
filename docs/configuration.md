# Configuration format v1

Status: accepted and implemented for line, region, and dual modes in the model
and RTL ([0005](decisions/0005-dual-mode-acceptance.md) for dual). The parser
also accepts software fields, but that mode's behavior remains proposed. See
[0004](decisions/0004-region-mode-acceptance.md). The model and RTL use the same
configuration format.
The [example configuration](../configs/default.yml)
accompanies the [protocol](protocol.md) and [trace format](trace-format.md).

## Encoding: flat YAML subset

A run configuration is a UTF-8 `.yml` file in a strict subset of YAML, so one
small C++ parser serves the model and the DPI adapter, and Python tools can
still read it with PyYAML:

- One `key: value` pair per line: a key of lowercase letters, digits, and
  underscores, then a colon, one or more spaces, and the value. Blank lines and
  whole-line comments whose first non-whitespace character is `#` are allowed.
  LF or CRLF line endings.
- Comment text must use YAML-printable UTF-8. Unicode NEL, line separator, and
  paragraph separator are rejected: YAML readers treat them as line breaks,
  whereas this subset permits only LF/CRLF. This prevents a comment from hiding
  a configuration key from one reader but not another.
- A value is either an unsigned decimal integer (no sign, separators, `0x`,
  or exponent; leading zeros are rejected because YAML 1.1 reads them as octal)
  or a bare word of lowercase letters, digits, and underscores that starts with
  a letter. Bare words that YAML treats as booleans or null (`yes`, `no`, `on`,
  `off`, `true`, `false`, `null`, `y`, `n`) are rejected.
- No indentation, nesting, lists, inline comments, quoting, anchors, tags,
  flow syntax, or multiple documents (`---`).

Reject unknown or duplicate keys, missing fields, a value of the wrong kind
(integer versus word), and unsupported values. All fields below are required.
Multi-run experiment definitions (sweeps) may use full YAML, but only Python
tooling reads them; the runner expands each run into one flat configuration
in this subset, which is what the model and RTL consume.

## Fields

| Field | Meaning and allowed value |
| --- | --- |
| mode | `line`, `region`, `dual`, or `software` |
| memory_bytes | Power of two, at most 2^31, divisible by region size |
| line_bytes | Power of two, at least 8 and no larger than memory |
| region_lines | Positive power of two; region bytes must fit memory |
| cache_lines_per_agent | Positive integer, identical for both agents |
| directory_line_entries | Positive integer L; inactive in region/software modes |
| directory_region_entries | Positive integer E; inactive in line/software modes |
| read_grant | `shared` (a GetS that finds no entry gets GrantS) or `exclusive` (GrantM, like MESI's E state); see the [protocol](protocol.md#demand-transitions). Inactive in software mode |
| seed | Integer 0 through 2^32 - 1 for reproducible randomized stimuli |

The 2^31 cap keeps addresses and HANDOFF byte counts in 32 bits.

## Fixed values

These hold in every run, so they are constants in the code rather than fields
(`dgc::agent_count` and `dgc_pkg`, and the protocol for the rest): two agents,
32-bit byte addresses, globally serial scheduling, round-robin replacement, and
memory that starts at zero. Making one configurable, as concurrent scheduling
would, adds it back as a field in the same change.

Inactive capacity fields remain in the configuration but contribute zero storage
in that mode. Do not instantiate inactive tables in area comparisons. A dual
split needs one line slot, so any positive L is legal. Every address and
access endpoint must fit memory_bytes. Save the complete effective
configuration with each run; never silently substitute for an invalid one.

The example uses 64-byte lines, four lines per region, eight cache lines per
agent, 16 line slots, four region slots, and 64 KiB of memory. These sizes are
for initial testing, not an equal-storage comparison. To use the test trace in
another supported model mode, change only `mode`; line, region, and dual modes
can run.

Record whether the run used the model or RTL, hashes of the source and trace,
tool versions, and the command with the result (see [metrics](metrics.md#measurement-interval-and-run-details)).
Any timing estimate must supply its own cost model;
there is no implicit cycle or software-instruction cost here. RTL results also
record the simulation seed, fairness bound, and watchdog.
