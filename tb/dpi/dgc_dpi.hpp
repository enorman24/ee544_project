#pragma once

// DPI-C adapter for line/region testbench reports against the C++ model. It holds
// one global run. Parsing uses only the model's config and trace parsers;
// protocol behavior comes only from CoherenceModel, ByteScoreboard and Metrics.
//
// Lifecycle:
//   dgc_open -> per record i: report RTL state (dgc_cache_slot, dgc_cache_replacement,
//   dgc_dir_entry, dgc_dir_replacement, in dual mode dgc_region_entry,
//   dgc_region_presence and dgc_region_replacement, with the owner bypass or
//   region buffer dgc_bypass_tag and dgc_bypass_replacement, with the
//   recently-split filter dgc_split_filter and dgc_split_filter_count, with the
//   non-inclusive filter dgc_hidden_counter for each counter, dgc_counter for
//   every reported counter,
//   optionally dgc_cycles, plus
//   dgc_mem_write for each accepted MemWrite, dgc_probe for each accepted
//   probe and dgc_fwd_data for each accepted FwdData of that record), then
//   dgc_complete(i, rdata) -> after the last record: dgc_finish.
//
// Every function returns 0 on success. On failure it returns nonzero and
// dgc_last_error() describes it; the SV side $fatals with that text. Failure
// is sticky: every later call except dgc_open and dgc_last_error fails with
// the first message. dgc_open always discards any previous run. It accepts only
// the RTL subset (docs/configuration.md, "RTL subset").
//
// Comparison at dgc_complete, against the model after record i:
// - read data: the low size bytes of rdata for READ; every other byte, and
//   all of rdata for WRITE and HANDOFF, must be zero;
// - probes: the accepted probes, in order, must equal the model's ProbeS and
//   ProbeI events (target cache, base, kind, scope). The protocol fixes the order:
//   a replaced directory entry's holders, then the demand's targets, each in
//   agent-ID order. A probe to a cache without the line changes no state,
//   so comparing cache contents alone would miss it;
// - forwards: the accepted FwdData messages, in order, must equal the model's
//   FwdData events (holder, requester, line). The model's event has no dirty
//   flag; it is set exactly when the record is a WRITE, since only a GetS or
//   GetM is forwarded to. A line that went through memory instead can leave
//   the same stable state, so only this check and the counters see it;
// - every cache slot (each agent's cache has its role's size,
//   cpu_cache_lines or accel_cache_lines): state and dirty always; line and
//   data only when the model slot is valid (stale tags and data in an invalid
//   slot are allowed);
// - every active directory entry (L line slots, or E region slots in region
//   mode): valid always; tracked-unit base, state and mask only when valid;
// - in dual mode, every region entry (E slots): valid always; base, owner,
//   bypass state and the R-bit presence vector only when valid. With the
//   shared pool both tables are the pool's P slots, as the model's snapshot
//   holds them: slot s is a line entry, a region entry or neither;
// - with the owner bypass (dual mode, owner_bypass_entries > 0) or the region
//   buffer (coarse region mode, owner_bypass_entries > 0), every slot of every
//   agent's bypass table: valid always, the region base and M bit only when
//   valid;
// - with the recently-split filter, its bits and its count;
// - with the non-inclusive filter, every counter;
// - the replacement state of every set of every cache, of the directory table,
//   in dual mode without the pool of the region table, and with the owner
//   bypass or region buffer of every agent's bypass table: the round_robin
//   pointer or the
//   tree_plru node bits, whichever the configuration uses. The pool's one
//   state per set is reported as the directory table's;
// - memory: the lines written must be exactly the model's MemWrite lines for
//   this record, in order, and each write's data must equal model memory.
//   The serialized protocol writes each line at most once per record.
//   Testbench memory starts at zero like the model's, so by induction it then
//   equals model memory everywhere. The testbench must log exactly
//   what its memory stores, from the same accepted handshake;
// - every diagnostics_v4 counter, cumulative through this record, so a
//   miscount names its seq. The byte counts and traffic_by_link are derived
//   from the reported message counts by the metrics byte rule, then compared
//   like the rest. A GrantM that answers an Upgrade carries no line, so
//   GrantM.coherence's payload is (its messages - permission_only_grants)
//   lines; a larger permission_only_grants is an error. An owner bypass
//   sweep's header also carries its R-bit mask: each ProbeI cause's control
//   bytes are (messages - sweeps) plain headers plus sweeps sweep headers,
//   with the sweeps per cause taken from the model's sweep events (the RTL
//   counts none), and fewer messages than sweeps is an error. Likewise the
//   resync's held mask: each ProbeDone cause's control bytes count the
//   model's held-mask ProbeDones (answers to revoke probes) at the masked
//   header;
// - probe scope: a dual mode sweep (a model ProbeI with sweep set) is REGION.
// Every slot, entry, replacement word and counter must be reported exactly once per
// record. Not compared here, so the testbench must cover them: transaction
// IDs (+1 per request, echoed by every dependent message) and MemRead
// addresses in its SVA. Before reporting, the testbench must check that no
// directory transaction or channel is active and memory is idle.
//
// SV passes state as 2-state `bit` values, so X or Z arrive as 0. The
// testbench must check !$isunknown on what it reports.

#include <cstdint>

extern "C" {

// One word of an SV packed `bit` vector (svBitVecVal in svdpi.h): word k holds
// bits 32k+31..32k, so line byte i is bits 8(i%4)+7..8(i%4) of word i/4.
typedef std::uint32_t dgc_word_t;

int dgc_open(const char* config_path, const char* trace_path, unsigned int* record_count);
const char* dgc_last_error();

// Every config field by its config key: integers as given, word fields (mode,
// replacement, read_grant, ...) as their dgc enum value.
int dgc_config_field(const char* name, unsigned long long* value);

// op is the dgc::Op value. value and has_value: WRITE always, READ only when
// the trace gives an expected value. peer: HANDOFF only, otherwise 0.
int dgc_record(unsigned int index, unsigned int* seq, unsigned int* agent, unsigned int* op,
               unsigned long long* addr, unsigned long long* size, unsigned long long* value,
               unsigned int* has_value, unsigned int* peer);

// nbytes must equal line_bytes.
int dgc_mem_write(unsigned long long line, const dgc_word_t* data, unsigned int nbytes);
// One accepted probe: target cache, aligned base, invalidate 1 for ProbeI
// and 0 for ProbeS, scope 0 for line and 1 for region. Report in acceptance
// order. Region scope requires alignment to line_bytes * region_lines.
int dgc_probe(unsigned int agent, unsigned long long line, unsigned int invalidate, unsigned int scope);
// One accepted FwdData: the holder that sent it, the requester that received
// it, the forwarded line, and its dirty flag (1 for a GetM, 0 for a GetS).
// Report in acceptance order.
int dgc_fwd_data(unsigned int holder, unsigned int requester, unsigned long long line,
                 unsigned int dirty);
// Slots and sets follow the model (protocol "Capacity and replacement"): a
// table of N slots and W ways has N / W sets, and slot s * W + w is way w of set s.
//
// state is the dgc::CacheState value; dirty is 0 or 1. agent is below agent_count
// and slot below that agent's cache size.
int dgc_cache_slot(unsigned int agent, unsigned int slot, unsigned int state, unsigned int dirty,
                   unsigned long long line, const dgc_word_t* data, unsigned int nbytes);
// The replacement state of one set, in words. round_robin: one word, the set's
// next-way pointer. tree_plru: ceil(W / 32) words; bit i of word k is tree node
// 32k + i (node 0 the root, node n's children 2n + 1 and 2n + 2), and bits at or
// above node W - 1 must be 0, so with W = 1 the one word is 0. Every word of
// every set must be reported. Cache sets use cache_ways, so each agent has its
// role's cache size / cache_ways sets.
int dgc_cache_replacement(unsigned int agent, unsigned int set, unsigned int word, unsigned int bits);
// state is the dgc::DirectoryState value; valid is 0 or 1; mask bit a is agent a.
// line is the tracked-unit base; slot ranges over L in line mode, E in region
// mode, or the pool's P with the dual shared pool.
int dgc_dir_entry(unsigned int slot, unsigned int valid, unsigned long long line,
                  unsigned int state, unsigned int mask);
// As dgc_cache_replacement, for the directory table: directory_line_ways,
// directory_region_ways in region mode, or dual_pool_ways with the pool.
int dgc_dir_replacement(unsigned int set, unsigned int word, unsigned int bits);
// Dual mode only (the region table has E slots there, P with the pool, and
// none elsewhere, so these fail "out of range" in other modes). owner is an
// agent ID; bypass is the dgc::BypassState value (0 none, 1 granted, 2
// revoked), always 0 without the owner bypass. Presence has one bit per line
// of the region, R bits in ceil(R/32) words: word 0 holds lines 0-31 in
// address order, bit i of word w is line 32w+i, and bits at or above R must
// be 0. Every word of every slot must be reported, even for an invalid entry,
// whose base, owner, bypass state and presence are not compared.
int dgc_region_entry(unsigned int slot, unsigned int valid, unsigned long long base,
                     unsigned int owner, unsigned int bypass);
int dgc_region_presence(unsigned int slot, unsigned int word, unsigned int bits);
// As dgc_cache_replacement, for the region table (directory_region_ways).
// Fails with the shared pool, which has no state of its own for region entries.
int dgc_region_replacement(unsigned int set, unsigned int word, unsigned int bits);
// Owner bypass or region buffer only: required exactly when one is on, and
// refused otherwise. One slot of agent's bypass table (owner_bypass_entries
// slots in owner_bypass_ways ways); base is the region base and m the region
// buffer's M permission bit (always 0 under the owner bypass), both compared
// only when valid.
int dgc_bypass_tag(unsigned int agent, unsigned int slot, unsigned int valid, unsigned long long base,
                   unsigned int m);
// As dgc_cache_replacement, for agent's bypass table (owner_bypass_ways).
int dgc_bypass_replacement(unsigned int agent, unsigned int set, unsigned int word, unsigned int bits);
// The recently-split filter only: required exactly when it is on (dual mode,
// the owner bypass and split_filter_bits > 0) and refused otherwise. Its
// split_filter_bits bits in ceil(bits / 32) words, bit i of word w being filter
// bit 32w + i, bits at or above split_filter_bits 0; and its count of demand
// Commits since the last clear.
int dgc_split_filter(unsigned int word, unsigned int bits);
int dgc_split_filter_count(unsigned int count);
// The non-inclusive filter only: required exactly when it is on (line or dual
// mode and hidden_filter_buckets > 0) and refused otherwise. Counter bucket
// (below hidden_filter_buckets) and its value.
int dgc_hidden_counter(unsigned int bucket, unsigned int value);

// rdata: byte i is bits 8i+7..8i.
int dgc_complete(unsigned int seq, unsigned long long rdata);

// The RTL's cumulative value through the current record, by result-JSON name:
// every diagnostics_v3 counter (cause-split counters as
// "invalidated_lines.coherence" and so on), every diagnostics_v4 scalar
// including the software causes, and each "traffic_by_opcode.<opcode>.<cause>.messages".
// Byte counts and traffic_by_link are not reported: they are derived.
int dgc_counter(const char* name, unsigned long long value);

// Optional, at most once per record and before its dgc_complete: the clock
// edges, counted from reset, where the cache accepted the record's request
// (issue) and the driver accepted its completion. Report it for every record
// or for none. Each completion must be after its issue, and each issue after
// the previous record's completion. Never compared with the model.
int dgc_cycles(unsigned long long issue, unsigned long long completion);

// Needs every record completed. Writes the diagnostics_v4 result JSON
// (backend "rtl") to out_path; when dgc_cycles was reported, its rtl object
// ends with the latency_cycles, trace_cycles and driver_gap_cycles of
// docs/metrics.md.
int dgc_finish(unsigned long long fairness_bound_cycles, unsigned long long watchdog_cycles,
               unsigned long long simulation_seed, const char* out_path);

} // extern "C"
