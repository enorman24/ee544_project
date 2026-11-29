// SV imports of the DPI-C adapter (tb/dpi/dgc_dpi.hpp has the lifecycle and
// comparison rules). Types map as IEEE 1800 Annex H says: int unsigned is
// unsigned int, longint unsigned is unsigned long long, string is const char*,
// and bit [N-1:0] is const svBitVecVal* (32-bit words, word 0 = bits 31:0).
// Each function returns 0 on success; otherwise $fatal with dgc_last_error().
// The VCS build checks these against dgc_dpi.hpp through vc_hdrs.h.
//
// The SV names carry the c_dpi_ prefix the lowRISC DV guide requires. The
// C names stay dgc_*, through the import alias form.
package dgc_dpi_pkg;

  import "DPI-C" dgc_open = function int c_dpi_dgc_open(
    input  string       config_path,
    input  string       trace_path,
    output int unsigned record_count);
  import "DPI-C" dgc_last_error = function string c_dpi_dgc_last_error();
  import "DPI-C" dgc_config_field = function int c_dpi_dgc_config_field(
    input  string           name,
    output longint unsigned value);
  import "DPI-C" dgc_record = function int c_dpi_dgc_record(
    input  int unsigned     index,
    output int unsigned     seq,
    output int unsigned     agent,
    output int unsigned     op,
    output longint unsigned addr,
    output longint unsigned size,
    output longint unsigned value,
    output int unsigned     has_value,
    output int unsigned     peer);
  import "DPI-C" dgc_mem_write = function int c_dpi_dgc_mem_write(
    input longint unsigned                       line,
    input bit              [dgc_pkg::DATA_W-1:0] data,
    input int unsigned                           nbytes);
  import "DPI-C" dgc_probe = function int c_dpi_dgc_probe(
    input int unsigned     agent,
    input longint unsigned line,
    input int unsigned     invalidate,
    input int unsigned     scope);
  import "DPI-C" dgc_fwd_data = function int c_dpi_dgc_fwd_data(
    input int unsigned     holder,
    input int unsigned     requester,
    input longint unsigned line,
    input int unsigned     dirty);
  import "DPI-C" dgc_cache_slot = function int c_dpi_dgc_cache_slot(
    input int unsigned                           agent,
    input int unsigned                           slot,
    input int unsigned                           state,
    input int unsigned                           dirty,
    input longint unsigned                       line,
    input bit              [dgc_pkg::DATA_W-1:0] data,
    input int unsigned                           nbytes);
  import "DPI-C" dgc_cache_replacement = function int c_dpi_dgc_cache_replacement(
    input int unsigned agent,
    input int unsigned set,
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_dir_entry = function int c_dpi_dgc_dir_entry(
    input int unsigned     slot,
    input int unsigned     valid,
    input longint unsigned line,
    input int unsigned     state,
    input int unsigned     mask);
  import "DPI-C" dgc_dir_replacement = function int c_dpi_dgc_dir_replacement(
    input int unsigned set,
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_region_entry = function int c_dpi_dgc_region_entry(
    input int unsigned     slot,
    input int unsigned     valid,
    input longint unsigned base,
    input int unsigned     owner,
    input int unsigned     bypass);
  import "DPI-C" dgc_region_presence = function int c_dpi_dgc_region_presence(
    input int unsigned slot,
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_region_replacement = function int c_dpi_dgc_region_replacement(
    input int unsigned set,
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_bypass_tag = function int c_dpi_dgc_bypass_tag(
    input int unsigned     agent,
    input int unsigned     slot,
    input int unsigned     valid,
    input longint unsigned base,
    input int unsigned     m);
  import "DPI-C" dgc_bypass_replacement = function int c_dpi_dgc_bypass_replacement(
    input int unsigned agent,
    input int unsigned set,
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_split_filter = function int c_dpi_dgc_split_filter(
    input int unsigned word,
    input int unsigned bits);
  import "DPI-C" dgc_split_filter_count = function int c_dpi_dgc_split_filter_count(
    input int unsigned count);
  import "DPI-C" dgc_hidden_counter = function int c_dpi_dgc_hidden_counter(
    input int unsigned bucket,
    input int unsigned value);
  import "DPI-C" dgc_complete = function int c_dpi_dgc_complete(
    input int unsigned     seq,
    input longint unsigned rdata);
  import "DPI-C" dgc_counter = function int c_dpi_dgc_counter(
    input string           name,
    input longint unsigned value);
  import "DPI-C" dgc_cycles = function int c_dpi_dgc_cycles(
    input longint unsigned issue,
    input longint unsigned completion);
  import "DPI-C" dgc_finish = function int c_dpi_dgc_finish(
    input longint unsigned fairness_bound_cycles,
    input longint unsigned watchdog_cycles,
    input longint unsigned simulation_seed,
    input string           out_path);

endpackage
