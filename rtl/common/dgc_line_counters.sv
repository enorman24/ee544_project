// Shared diagnostic counters (docs/metrics.md, diagnostics_v2), counted from
// the shared controllers' measurement events at
// accepted handshakes. Names follow the result JSON; the testbench reports
// them through DPI after every record and they must equal the model's.
//
// A probe message carries no cause. Under global serialization the directory
// sends one probe at a time and the cache invalidates before its ProbeDone,
// so dir_ev.replacement in the same cycle gives an invalidation's cause. Not a
// protocol mechanism: only a measurement pairing.
module dgc_line_counters
  import dgc_pkg::*;
(
  input logic      clk_i,
  input logic      rst_ni,
  input cache_ev_t cache_ev_i[AGENTS],
  input dir_ev_t   dir_ev_i
);
  typedef struct packed {
    logic [63:0] read_ops;
    logic [63:0] write_ops;
    logic [63:0] handoff_ops;
    logic [63:0] cache_read_hits;
    logic [63:0] cache_write_hits;
    logic [63:0] cache_data_misses;
    logic [63:0] cache_permission_misses;
    logic [63:0] directory_demand_lookups;
    logic [63:0] directory_release_lookups;
    logic [63:0] memory_line_reads;
    logic [63:0] memory_line_writes;
    logic [63:0] downgraded_lines;
    logic [63:0] invalidated_coherence;
    logic [63:0] invalidated_cache_replacement;
    logic [63:0] invalidated_directory_replacement;
    logic [63:0] dirty_writeback_coherence;
    logic [63:0] dirty_writeback_cache_replacement;
    logic [63:0] dirty_writeback_directory_replacement;
    logic [63:0] false_invalidated_lines;
    logic [63:0] collateral_downgraded_lines;
    logic [63:0] directory_evictions;
    logic [63:0] peak_entries_live;
  } counters_t;

  counters_t cnt_d, cnt_q;
  logic [63:0] entries_live_d, entries_live_q;

  always_comb begin
    cnt_d = cnt_q;
    // A valid-slot reuse emits allocation and eviction together. Sample peak
    // only after both, so replacement never appears to exceed table capacity.
    entries_live_d = entries_live_q;
    entries_live_d += dir_ev_i.entry_allocated;
    entries_live_d -= dir_ev_i.entry_freed;
    entries_live_d -= dir_ev_i.entry_evicted;
    cnt_d.directory_evictions += dir_ev_i.entry_evicted;
    if (entries_live_d > cnt_d.peak_entries_live) begin
      cnt_d.peak_entries_live = entries_live_d;
    end
    for (int a = 0; a < AGENTS; a++) begin
      cnt_d.read_ops += cache_ev_i[a].op_read;
      cnt_d.write_ops += cache_ev_i[a].op_write;
      cnt_d.handoff_ops += cache_ev_i[a].op_handoff;
      cnt_d.cache_read_hits += cache_ev_i[a].read_hit;
      cnt_d.cache_write_hits += cache_ev_i[a].write_hit;
      cnt_d.cache_data_misses += cache_ev_i[a].data_miss;
      cnt_d.cache_permission_misses += cache_ev_i[a].perm_miss;
      cnt_d.downgraded_lines += cache_ev_i[a].downgrade;
      cnt_d.invalidated_cache_replacement += cache_ev_i[a].inval_release;
      if (dir_ev_i.replacement) begin
        cnt_d.invalidated_directory_replacement += cache_ev_i[a].inval_probe;
      end else begin
        cnt_d.invalidated_coherence += cache_ev_i[a].inval_probe;
        if (REGION_MODE && cache_ev_i[a].affected_line != dir_ev_i.target_line) begin
          cnt_d.false_invalidated_lines += cache_ev_i[a].inval_probe;
          cnt_d.collateral_downgraded_lines += cache_ev_i[a].downgrade;
        end
      end
    end
    cnt_d.directory_demand_lookups += dir_ev_i.demand_lookup;
    cnt_d.directory_release_lookups += dir_ev_i.release_lookup;
    cnt_d.memory_line_reads += dir_ev_i.mem_read;
    cnt_d.memory_line_writes += dir_ev_i.mem_write;
    cnt_d.dirty_writeback_cache_replacement += dir_ev_i.wb_put;
    if (dir_ev_i.replacement) begin
      cnt_d.dirty_writeback_directory_replacement += dir_ev_i.wb_probe;
    end else begin
      cnt_d.dirty_writeback_coherence += dir_ev_i.wb_probe;
    end
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      cnt_q <= '0;
      entries_live_q <= '0;
    end else begin
      cnt_q <= cnt_d;
      entries_live_q <= entries_live_d;
    end
  end

endmodule
