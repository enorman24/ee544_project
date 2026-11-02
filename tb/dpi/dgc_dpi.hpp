#pragma once

// DPI-C adapter between the line-mode RTL testbench and the C++ model
// (decision 0003, section 5). It holds one global run. Parsing uses only the
// model's config and trace parsers; protocol behavior comes only from
// LineModel, ByteScoreboard and Metrics.
//
// Lifecycle:
//   dgc_open -> per record i: report RTL state (dgc_cache_slot, dgc_cache_pointer,
//   dgc_dir_entry, dgc_dir_pointer, dgc_counter for every counter, plus
//   dgc_mem_write for each accepted MemWrite and dgc_probe for each accepted
//   probe of that record), then
//   dgc_complete(i, rdata) -> after the last record: dgc_finish.
//
// Every function returns 0 on success. On failure it returns nonzero and
// dgc_last_error() describes it; the SV side $fatals with that text. Failure
// is sticky: every later call except dgc_open and dgc_last_error fails with
// the first message. dgc_open always discards any previous run.
//
// Comparison at dgc_complete, against the model after record i:
// - probes: the accepted probes, in order, must equal the model's ProbeS and
//   ProbeI events (target cache, line, kind). The protocol fixes the order:
//   a replaced directory entry's holders, then the demand's targets, each in
//   agent-ID order. Checked first, since a wrong probe causes later state
//   differences, and a probe to a cache without the line changes no state;
// - read data: the low size bytes of rdata for READ; every other byte, and
//   all of rdata for WRITE and HANDOFF, must be zero;
// - every cache slot: state and dirty always; line and data only when the
//   model slot is valid (stale tags and data in an invalid slot are allowed);
// - every directory entry: valid always; line, state and mask only when valid;
// - both cache pointers and the directory pointer;
// - memory: the lines written must be exactly the model's MemWrite lines for
//   this record (as a multiset), and each write's data must equal model
//   memory. Testbench memory starts at zero like the model's, so by induction
//   it then equals model memory everywhere. The testbench must log exactly
//   what its memory stores, from the same accepted handshake;
// - every counter, cumulative through this record, so a miscount names its seq.
// Every slot, entry, pointer and counter must be reported exactly once per
// record. Not compared here, so the testbench must cover them: transaction
// IDs (+1 per request, echoed by every dependent message) and MemRead
// addresses in its SVA, and quiescence at each completion (no active
// directory transaction, no valid channel, memory idle) before reporting.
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

// Numeric config fields by their config key; mode as its dgc::Mode value.
int dgc_config_field(const char* name, unsigned long long* value);

// op is the dgc::Op value. value and has_value: WRITE always, READ only when
// the trace gives an expected value. peer: HANDOFF only, otherwise 0.
int dgc_record(unsigned int index, unsigned int* seq, unsigned int* agent, unsigned int* op,
               unsigned long long* addr, unsigned long long* size, unsigned long long* value,
               unsigned int* has_value, unsigned int* peer);

// nbytes must equal line_bytes.
int dgc_mem_write(unsigned long long line, const dgc_word_t* data, unsigned int nbytes);
// One accepted probe: target cache, line (the probe base), invalidate 1 for
// ProbeI and 0 for ProbeS. Report in acceptance order.
int dgc_probe(unsigned int agent, unsigned long long line, unsigned int invalidate);
// state is the dgc::CacheState value; dirty is 0 or 1.
int dgc_cache_slot(unsigned int agent, unsigned int slot, unsigned int state, unsigned int dirty,
                   unsigned long long line, const dgc_word_t* data, unsigned int nbytes);
int dgc_cache_pointer(unsigned int agent, unsigned int next);
// state is the dgc::DirectoryState value; valid is 0 or 1; mask bit a is agent a.
int dgc_dir_entry(unsigned int slot, unsigned int valid, unsigned long long line,
                  unsigned int state, unsigned int mask);
int dgc_dir_pointer(unsigned int next);

// rdata: byte i is bits 8i+7..8i.
int dgc_complete(unsigned int seq, unsigned long long rdata);

// The RTL's cumulative value through the current record. Names are the
// result JSON names; cause-split counters use "invalidated_lines.coherence"
// and so on.
int dgc_counter(const char* name, unsigned long long value);

// Needs every record completed. Writes the result JSON (backend "rtl") to
// out_path.
int dgc_finish(unsigned long long fairness_bound_cycles, unsigned long long watchdog_cycles,
               unsigned long long simulation_seed, const char* out_path);

} // extern "C"
