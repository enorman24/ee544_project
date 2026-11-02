// Line diagnostic counters (docs/metrics.md, measurement scope
// line_diagnostics_v1), counted from the controllers' measurement events at
// accepted handshakes. Names follow the result JSON; the testbench reports
// them through DPI after every record and they must equal the model's.
//
// A probe message carries no cause. Under global serialization the directory
// sends one probe at a time and the cache invalidates before its ProbeDone,
// so dir_ev.repl in the same cycle gives an invalidation's cause. Not a
// protocol mechanism: only a measurement pairing (plan stage 3 as built).
module dgc_line_counters
  import dgc_pkg::*;
(
  input logic      clk,
  input logic      rst,
  input cache_ev_t cache_ev[AGENTS],
  input dir_ev_t   dir_ev
);
  typedef logic [63:0] cnt_t;

  cnt_t read_ops, write_ops, handoff_ops;
  cnt_t cache_read_hits, cache_write_hits, cache_data_misses, cache_permission_misses;
  cnt_t directory_demand_lookups, directory_release_lookups;
  cnt_t memory_line_reads, memory_line_writes;
  cnt_t downgraded_lines;
  cnt_t invalidated_coherence, invalidated_cache_replacement, invalidated_directory_replacement;
  cnt_t dirty_writeback_coherence, dirty_writeback_cache_replacement,
        dirty_writeback_directory_replacement;

  // Per-cycle sums of the cache events over agents.
  cnt_t n_read, n_write, n_handoff, n_rhit, n_whit, n_dmiss, n_pmiss, n_down, n_inv_probe, n_inv_rel;
  always_comb begin
    {n_read, n_write, n_handoff, n_rhit, n_whit, n_dmiss, n_pmiss, n_down, n_inv_probe, n_inv_rel} = '0;
    for (int a = 0; a < AGENTS; a++) begin
      n_read += cache_ev[a].op_read;
      n_write += cache_ev[a].op_write;
      n_handoff += cache_ev[a].op_handoff;
      n_rhit += cache_ev[a].read_hit;
      n_whit += cache_ev[a].write_hit;
      n_dmiss += cache_ev[a].data_miss;
      n_pmiss += cache_ev[a].perm_miss;
      n_down += cache_ev[a].downgrade;
      n_inv_probe += cache_ev[a].inval_probe;
      n_inv_rel += cache_ev[a].inval_release;
    end
  end

  always_ff @(posedge clk) begin
    if (rst) begin
      {read_ops, write_ops, handoff_ops} <= '0;
      {cache_read_hits, cache_write_hits, cache_data_misses, cache_permission_misses} <= '0;
      {directory_demand_lookups, directory_release_lookups} <= '0;
      {memory_line_reads, memory_line_writes, downgraded_lines} <= '0;
      {invalidated_coherence, invalidated_cache_replacement, invalidated_directory_replacement} <= '0;
      {dirty_writeback_coherence, dirty_writeback_cache_replacement,
       dirty_writeback_directory_replacement} <= '0;
    end else begin
      read_ops <= read_ops + n_read;
      write_ops <= write_ops + n_write;
      handoff_ops <= handoff_ops + n_handoff;
      cache_read_hits <= cache_read_hits + n_rhit;
      cache_write_hits <= cache_write_hits + n_whit;
      cache_data_misses <= cache_data_misses + n_dmiss;
      cache_permission_misses <= cache_permission_misses + n_pmiss;
      directory_demand_lookups <= directory_demand_lookups + dir_ev.demand_lookup;
      directory_release_lookups <= directory_release_lookups + dir_ev.release_lookup;
      memory_line_reads <= memory_line_reads + dir_ev.mem_read;
      memory_line_writes <= memory_line_writes + dir_ev.mem_write;
      downgraded_lines <= downgraded_lines + n_down;
      if (dir_ev.repl) invalidated_directory_replacement <= invalidated_directory_replacement + n_inv_probe;
      else invalidated_coherence <= invalidated_coherence + n_inv_probe;
      invalidated_cache_replacement <= invalidated_cache_replacement + n_inv_rel;
      if (dir_ev.repl)
        dirty_writeback_directory_replacement <= dirty_writeback_directory_replacement + dir_ev.wb_probe;
      else dirty_writeback_coherence <= dirty_writeback_coherence + dir_ev.wb_probe;
      dirty_writeback_cache_replacement <= dirty_writeback_cache_replacement + dir_ev.wb_put;
    end
  end

endmodule
