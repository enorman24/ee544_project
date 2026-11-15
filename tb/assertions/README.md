# Assertions

Place SVA properties and bind files here. Assert the selected protocol's
ownership/sharer invariants, transaction conservation, acknowledgment handling,
and dirty-data preservation.

State fairness assumptions for bounded progress checks. Associate each property
with the relevant protocol rule and a scenario that exercises it.

All modes:
- [`dgc_chan_sva.sv`](dgc_chan_sva.sv): ready/valid stability and no X/Z on
  one channel.
- [`dgc_line_dir_sva.sv`](dgc_line_dir_sva.sv):
  - one requester and one transaction at a time;
  - key echo, the configured scope, aligned addresses, and zero unused fields;
    Upgrade only with `upgrade_grant: permission`, and a grant without data
    exactly for a ReleaseAck or an Upgrade's GrantM (`GrantData_A`);
  - a grant only once every probe of the transaction is sent and answered and
    any victim entry is replaced (`GrantAfterProbes_A`), so a grant cannot
    overtake the last ProbeI to a sharer;
  - probes in strictly increasing agent ID within one probe group (same
    transaction, replacement flag and base);
  - probe data inside the probed scope, in increasing address order;
  - one memory operation, answered with the matching opcode and line;
  - no dropped dirty payload, and MemRead of the active line;
  - forwarding: a demand probe carries the target line and the forward bit
    exactly when the configuration forwards, a replacement probe its unit base
    and never the bit (`ProbeForward_A`); only the ProbeDone of such a probe
    may carry the forwarded bit (`ForwardedDone_A`); after it the transaction
    sends no MemRead and no grant (`NoReadAfterForward_A`);
  - the proposal is final once the demand's victim, probes and writebacks are
    done, for a GetS, GetM or Upgrade, whether a MemRead, a grant without data
    or FwdData follows;
  - Commit accepted only with no probe, ProbeDone, dirty payload or memory
    acknowledgment pending (`CommitAfterProbes_A`): with FwdData the requester
    raises Commit before the holder's writebacks finish;
  - the line entry published exactly at Commit acceptance, and unchanged from
    the cycle the demand's victim, probes and writebacks are done until then.
    A region-routed transaction (`tx_region_routed_i`) is excluded; the
    directory checks the region table itself, and checks both tables from
    the demand's acceptance (below).
- [`dgc_line_cache_sva.sv`](dgc_line_cache_sva.sv):
  - IDs +1 per request, and one request at a time;
  - grants and acks matching the request: a GetM or Upgrade gets GrantM, and
    only a GetS or GetM grant carries data;
  - a GetS or GetM answered once, by a grant or by FwdData, never both
    (`OneGrantSource_A`); FwdData valid at the cache's input only as the
    answer to its outstanding GetS or GetM, with the request's key and line,
    dirty exactly for a GetM (`FwdInMatch_A`);
  - one probe at a time, and probe responses matching the probe;
  - dirty probe data in increasing address order;
  - as a holder: FwdData only for a probe with the forward bit, once, with its
    key and target line (`FwdMatch_A`) and never stalled (`FwdNeverStalls_A`);
    then the same line as ProbeData for a ProbeS and no ProbeData for it for a
    ProbeI (`FwdThenData_A`); ProbeDone's forwarded bit set exactly when
    FwdData was sent (`ForwardedBit_A`); ready/valid stability on the output;
  - `op_done` only after CommitAck.

The RTL also asserts a few rules itself:
- the cache: no probe on an outstanding line, stores only with M (a GrantM or
  a dirty FwdData), and no probe and demand update to one slot in the same
  cycle; FwdData installs into an invalid slot while the cache holds no line
  of the target's unit, so it promotes nothing (`FwdIntoInvalid_A`,
  `FwdNoSiblings_A`);
- the cache's region rules: a release's last-line bit set exactly when the
  victim is the only valid line of its unit; probe local changes in address
  order; ProbeDone only after every match is processed; a dirty bit cleared
  only by ProbeData, a ProbeI's FwdData or a PutM's ReleaseAck; S siblings
  promoted to M at a region GrantM, and no other S-to-M change;
- the cache: a GrantM without data answers only its Upgrade, whose slot still
  holds the line in S (`PermissionGrant_A`);
- the directory, slot by slot, from a demand's acceptance through its Commit
  (`DemandEntryStable_A`, `RegionDemandEntryStable_A`): no entry of either
  table changes, except a lookup miss taking a free way as a new entry
  (`{U, {}}`, `{M, {owner}}` for a dual split whose owner holds the target, or
  a region-routed demand's empty region entry), a replaced entry's slot reused
  with those values after its probes, and the Commit cycle's publication;
- the directory: an Upgrade finds an S entry with the requester in its mask
  (`UpgradeFromSharer_A`); releases must have directory coverage; an entry is freed only
  by a last-line release from its only holder, with an empty mask; a release
  with the bit clear leaves the entry unchanged;
- sets and replacement, in the cache and in each directory table: every valid
  line or entry lies in its unit's set, so a lookup that searches only that set
  finds it; only the configured policy's state changes, and only on a touch
  or allocation in that set (a `round_robin` pointer on a new allocation,
  `tree_plru` bits on a hit, a grant install, or a demand lookup that finds or
  allocates an entry), never on a release, probe, free or permission change.
  The set and unit come from the operation or transaction, and the touched way
  must hold that unit after the edge (`TouchHoldsLine_A`, `TouchHoldsUnit_A`,
  `RegionTouchHoldsUnit_A`), so a touch or pointer move on the wrong way fails
  even when the update matches the RTL's own way signal; a cache miss's
  pointer moves past the slot it takes (`PointerAdvances_A`); which way a miss
  or allocation takes is checked by the DPI's per-record state comparison. The set
  membership assertions check consistency with the RTL's own index function;
  the DPI's per-record state comparison checks that function against the
  model's, since every line and entry must be in the model's slot;
- the top level: at most one cache sends FwdData, and never to itself or to
  an agent ID that does not exist (`OneForward_A`, `ForwardToOther_A`);
- the directory in dual mode: at Commit a region-routed demand sets the
  target's presence bit and a split clears it; no REGION-scope probe or grant; region-replacement probes in strictly
  increasing line address; and, between transactions only (a split holds both
  until Commit), no line tracked by both a line entry and a presence bit
  (`OneTable_A`, which searches only the line's region set and relies on
  `RegionInSet_A` for the rest), and no valid region entry with an empty
  presence vector.

[`dgc_line_binds.sv`](dgc_line_binds.sv) binds the checkers into the RTL. It is
a separate module, elaborated as a second top through
`tb/sim/line_trace/extra-tops`. Without it `line_trace_tb` fails to
elaborate, because it reads a signal in the bound directory checker. Checker
ports keep the RTL signal's name, `_o` included, because the bind uses `.*`.

Every failure is `$fatal`, because `make sim` only looks for the PASS token.
Action blocks run after the clock edge, so messages print `$sampled()`
values; a plain signal there would show its post-edge value.

Coverage limits: under global serialization the req, grant, probe, commit,
commit_ack, op_req and mem_resp channels never stall in the current
testbench. Their stability checks therefore can't fire yet. At two agents a
demand probes at most one cache; a directory victim held by both caches
probes two, in the eviction test trace. At four agents a demand probes three
caches (the three-sharers test trace, seq 3), which exercises the agent-ID
order check. FwdData never stalls, by design, so its stability checks can't
fire either; `FwdNeverStalls_A` is the check that matters there. With two
agents a FwdData has one possible destination; the three-sharers trace on a
4-agent options twin forwards from cache 2 to cache 3. Under `clean_eviction:
notify` every probed cache holds a line of the probe's unit, so
`empty_probe_targets` is 0 in every RTL case: the RTL's count of it is only
checked to stay 0 (silent eviction, which makes it nonzero, is model only).
