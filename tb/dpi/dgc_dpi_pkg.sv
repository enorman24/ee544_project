// SV imports of the DPI-C adapter (tb/dpi/dgc_dpi.hpp has the lifecycle and
// comparison rules). Types map as IEEE 1800 Annex H says: int unsigned is
// unsigned int, longint unsigned is unsigned long long, string is const char*,
// and bit [N-1:0] is const svBitVecVal* (32-bit words, word 0 = bits 31:0).
// Each function returns 0 on success; otherwise $fatal with dgc_last_error().
// The VCS build checks these against dgc_dpi.hpp through vc_hdrs.h.
package dgc_dpi_pkg;

  import "DPI-C" function int dgc_open(input string config_path, input string trace_path,
                                       output int unsigned record_count);
  import "DPI-C" function string dgc_last_error();
  import "DPI-C" function int dgc_config_field(input string name, output longint unsigned value);
  import "DPI-C" function int dgc_record(input int unsigned index, output int unsigned seq,
                                         output int unsigned agent, output int unsigned op,
                                         output longint unsigned addr, output longint unsigned size,
                                         output longint unsigned value, output int unsigned has_value,
                                         output int unsigned peer);
  import "DPI-C" function int dgc_mem_write(input longint unsigned line,
                                            input bit [dgc_pkg::DATA_W-1:0] data,
                                            input int unsigned nbytes);
  import "DPI-C" function int dgc_probe(input int unsigned agent, input longint unsigned line,
                                        input int unsigned invalidate);
  import "DPI-C" function int dgc_cache_slot(input int unsigned agent, input int unsigned slot,
                                             input int unsigned state, input int unsigned dirty,
                                             input longint unsigned line,
                                             input bit [dgc_pkg::DATA_W-1:0] data,
                                             input int unsigned nbytes);
  import "DPI-C" function int dgc_cache_pointer(input int unsigned agent, input int unsigned next);
  import "DPI-C" function int dgc_dir_entry(input int unsigned slot, input int unsigned valid,
                                            input longint unsigned line, input int unsigned state,
                                            input int unsigned mask);
  import "DPI-C" function int dgc_dir_pointer(input int unsigned next);
  import "DPI-C" function int dgc_complete(input int unsigned seq, input longint unsigned rdata);
  import "DPI-C" function int dgc_counter(input string name, input longint unsigned value);
  import "DPI-C" function int dgc_finish(input longint unsigned fairness_bound_cycles,
                                         input longint unsigned watchdog_cycles,
                                         input longint unsigned simulation_seed,
                                         input string out_path);

endpackage
