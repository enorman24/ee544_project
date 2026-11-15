// Line/region/dual RTL end to end against the C++ model. The trace is any hardware-mode
// trace (default: the producer/consumer test trace); see tb/sim/README.md.
//
// - Time 0: dgc_open parses +config= and +trace= with the model's parsers, and
//   every config field must equal the compiled dgc_cfg_pkg.
// - Global serial loop: record i goes to its agent's cache on op_req; after
//   op_done the testbench checks that no work is pending, reports every cache slot, pointer,
//   directory entry and counter through DPI, then dgc_complete(i, rdata)
//   compares them and the read data with the model after record i. The
//   memory reports each MemWrite as it happens (dgc_tb_mem).
// - A per-record watchdog; after the last record, dgc_finish writes
//   result.json (backend rtl) and the testbench prints the PASS token.
// SVA (tb/assertions) is bound into the RTL; every assertion failure is $fatal.
//
// Exception to the lowRISC DV guide: the module is <test>_tb, not tb, because
// vcs.mk selects one independent top per test. The guide's naming serves shared
// UVM sources, which this project doesn't have.
module line_trace_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  localparam int CacheSlots = int'(dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
  localparam int DirEntries = int'(DIRECTORY_ENTRIES);
  // Fairness bound: memory ready stalls and op_done ready stalls last at most
  // FairnessBound-1 cycles, and memory responds within FairnessBound cycles of
  // acceptance.
  localparam int FairnessBound = 8;
  // A probe processes at most K=min(cache slots, unit lines) matches. Budget
  // P=2*AGENTS probes for replacement plus demand, M=2+P*K memory operations
  // for dirty release, target read and every match dirty. Dual mode adds a
  // region replacement: one ProbeI per present line, at most min(R, cache slots)
  // because the owner holds each in M (K is 1 there). Each memory service
  // costs at most 2*F+8 cycles; 2*K+4 covers scan/data and setup/done per probe.
  // The remaining 64 covers release/grant/commit and completion backpressure.
  localparam longint unsigned ProbeLines = (64'(CacheSlots) < UNIT_LINES) ?
      64'(CacheSlots) : UNIT_LINES;
  localparam longint unsigned RegionProbes = !DUAL_MODE ? 64'd0 :
      (64'(CacheSlots) < 64'(PRESENCE_W)) ? 64'(CacheSlots) : 64'(PRESENCE_W);
  localparam longint unsigned ProbeCount = 64'd2 * AGENTS + RegionProbes;
  localparam longint unsigned MemoryOps = 64'd2 + ProbeCount * ProbeLines;
  localparam longint unsigned Watchdog = MemoryOps * (64'd2 * FairnessBound + 64'd8) +
      ProbeCount * (64'd2 * ProbeLines + 64'd4) + 64'd64;

  logic clk = 1'b0;
  logic rst_n = 1'b0;
  always #5 clk = ~clk;

  logic [AGENTS-1:0] op_req_valid = '0;
  logic [AGENTS-1:0] op_req_ready;
  op_req_t op_req[AGENTS];
  logic [AGENTS-1:0] op_done_valid;
  logic [AGENTS-1:0] op_done_ready;
  op_done_t op_done[AGENTS];
  logic mem_req_valid, mem_req_ready, mem_resp_valid, mem_resp_ready, mem_idle;
  mem_req_t mem_req;
  mem_resp_t mem_resp;

  dgc_line_top dut (
    .clk_i           (clk),
    .rst_ni          (rst_n),
    .op_req_valid_i  (op_req_valid),
    .op_req_ready_o  (op_req_ready),
    .op_req_i        (op_req),
    .op_done_valid_o (op_done_valid),
    .op_done_ready_i (op_done_ready),
    .op_done_o       (op_done),
    .mem_req_valid_o (mem_req_valid),
    .mem_req_ready_i (mem_req_ready),
    .mem_req_o       (mem_req),
    .mem_resp_valid_i(mem_resp_valid),
    .mem_resp_ready_o(mem_resp_ready),
    .mem_resp_i      (mem_resp)
  );

  dgc_tb_mem #(
    .FairnessBound(FairnessBound)
  ) u_mem (
    .clk_i           (clk),
    .rst_ni          (rst_n),
    .mem_req_valid_i (mem_req_valid),
    .mem_req_ready_o (mem_req_ready),
    .mem_req_i       (mem_req),
    .mem_resp_valid_o(mem_resp_valid),
    .mem_resp_ready_i(mem_resp_ready),
    .mem_resp_o      (mem_resp),
    .idle_o          (mem_idle)
  );

  // ---- op_done backpressure: ready low 0..FairnessBound-1 cycles after each op_done ----
  for (genvar a = 0; a < AGENTS; a++) begin : g_done
    int unsigned stall;
    assign op_done_ready[a] = stall == 0;
    // Reset is sampled at the clock, as in dgc_tb_mem, to keep each seed's timing.
    always @(posedge clk) begin
      if (!rst_n) begin
        stall <= $urandom_range(FairnessBound - 1, 0);
      end else if (op_done_valid[a] && op_done_ready[a]) begin
        stall <= $urandom_range(FairnessBound - 1, 0);
      end else if (stall != 0) begin
        stall <= stall - 1;
      end
    end
  end

  function automatic void must(int rc);
    if (rc != 0) begin
      $fatal(1, "%s", c_dpi_dgc_last_error());
    end
  endfunction

  // ---- State reporting ----
  // Each cache sits in a generate scope, so a procedural loop over agents
  // can't index it; one block per agent reports on report_go instead.
  logic report_go = 1'b0;
  bit report_done[AGENTS];

  for (genvar a = 0; a < AGENTS; a++) begin : g_report
    always @(posedge report_go) begin
      if (dut.g_cache[a].u_cache.demand_state_q != dut.g_cache[a].u_cache.StDemIdle ||
          dut.g_cache[a].u_cache.probe_state_q != dut.g_cache[a].u_cache.StPrbIdle ||
          dut.g_cache[a].u_cache.u_sva.probe_active_q ||
          dut.g_cache[a].u_cache.u_sva.out_req_q || dut.g_cache[a].u_cache.u_sva.op_active_q) begin
        $fatal(1, "cache %0d: controller or checker still active at completion", a);
      end
      for (int s = 0; s < CacheSlots; s++) begin
        if ($isunknown(
                {
                  dut.g_cache[a].u_cache.state_q[s],
                  dut.g_cache[a].u_cache.dirty_q[s],
                  dut.g_cache[a].u_cache.tag_q[s],
                  dut.g_cache[a].u_cache.data_q[s]
                }
            )) begin
          $fatal(1, "cache %0d slot %0d holds X/Z", a, s);
        end
        must(c_dpi_dgc_cache_slot(
             a,
             s,
             dut.g_cache[a].u_cache.state_q[s],
             dut.g_cache[a].u_cache.dirty_q[s],
             dut.g_cache[a].u_cache.tag_q[s],
             dut.g_cache[a].u_cache.data_q[s],
             LINE_BYTES
             ));
      end
      if ($isunknown(dut.g_cache[a].u_cache.next_slot_q)) begin
        $fatal(1, "cache %0d pointer is X/Z", a);
      end
      must(c_dpi_dgc_cache_pointer(a, dut.g_cache[a].u_cache.next_slot_q));
      report_done[a] = 1'b1;
    end
  end

  // Dual mode's region table is reported the same way, from a generate block
  // that exists only when there is one: outside dual the directory has no region
  // table to name. Presence bit i is line i of the region.
  bit region_report_done;
  if (REGION_TABLE_ENTRIES > 0) begin : g_region_report
    localparam int RegionSlots = int'(REGION_TABLE_ENTRIES);
    localparam int PresenceWords = (PRESENCE_W + 31) / 32;

    always @(posedge report_go) begin
      for (int s = 0; s < RegionSlots; s++) begin
        bit [32*PresenceWords-1:0] presence;
        if ($isunknown(
                {
                  dut.u_dir.region_valid_q[s],
                  dut.u_dir.region_base_q[s],
                  dut.u_dir.region_owner_q[s],
                  dut.u_dir.region_presence_q[s]
                }
            )) begin
          $fatal(1, "region slot %0d holds X/Z", s);
        end
        presence = dut.u_dir.region_presence_q[s];
        must(c_dpi_dgc_region_entry(
             s, dut.u_dir.region_valid_q[s], dut.u_dir.region_base_q[s], dut.u_dir.region_owner_q[s]
             ));
        for (int w = 0; w < PresenceWords; w++) begin
          must(c_dpi_dgc_region_presence(s, w, presence[32*w+:32]));
        end
      end
      if ($isunknown(dut.u_dir.region_next_slot_q)) begin
        $fatal(1, "region pointer is X/Z");
      end
      must(c_dpi_dgc_region_pointer(dut.u_dir.region_next_slot_q));
      region_report_done = 1'b1;
    end
  end

  function automatic void report_counter(string name, logic [63:0] value);
    if ($isunknown(value)) begin
      $fatal(1, "counter %s is X/Z", name);
    end
    must(c_dpi_dgc_counter(name, value));
  endfunction

  task automatic report_state();
    foreach (report_done[a]) begin
      report_done[a] = 1'b0;
    end
    region_report_done = (REGION_TABLE_ENTRIES == 0);
    report_go = 1'b1;
    foreach (report_done[a]) begin
      wait (report_done[a]);
    end
    wait (region_report_done);
    report_go = 1'b0;

    for (int s = 0; s < DirEntries; s++) begin
      if ($isunknown(
              {
                dut.u_dir.dir_valid_q[s],
                dut.u_dir.dir_tag_q[s],
                dut.u_dir.dir_state_q[s],
                dut.u_dir.dir_mask_q[s]
              }
          )) begin
        $fatal(1, "directory slot %0d holds X/Z", s);
      end
      must(c_dpi_dgc_dir_entry(
           s,
           dut.u_dir.dir_valid_q[s],
           dut.u_dir.dir_tag_q[s],
           dut.u_dir.dir_state_q[s],
           dut.u_dir.dir_mask_q[s]
           ));
    end
    if ($isunknown(dut.u_dir.next_slot_q)) begin
      $fatal(1, "directory pointer is X/Z");
    end
    must(c_dpi_dgc_dir_pointer(dut.u_dir.next_slot_q));

    report_counter("read_ops", dut.u_cnt.cnt_q.read_ops);
    report_counter("write_ops", dut.u_cnt.cnt_q.write_ops);
    report_counter("handoff_ops", dut.u_cnt.cnt_q.handoff_ops);
    report_counter("cache_read_hits", dut.u_cnt.cnt_q.cache_read_hits);
    report_counter("cache_write_hits", dut.u_cnt.cnt_q.cache_write_hits);
    report_counter("cache_data_misses", dut.u_cnt.cnt_q.cache_data_misses);
    report_counter("cache_permission_misses", dut.u_cnt.cnt_q.cache_permission_misses);
    report_counter("directory_demand_lookups", dut.u_cnt.cnt_q.directory_demand_lookups);
    report_counter("directory_release_lookups", dut.u_cnt.cnt_q.directory_release_lookups);
    report_counter("memory_line_reads", dut.u_cnt.cnt_q.memory_line_reads);
    report_counter("memory_line_writes", dut.u_cnt.cnt_q.memory_line_writes);
    report_counter("downgraded_lines", dut.u_cnt.cnt_q.downgraded_lines);
    report_counter("invalidated_lines.coherence", dut.u_cnt.cnt_q.invalidated_coherence);
    report_counter("invalidated_lines.cache_replacement",
                   dut.u_cnt.cnt_q.invalidated_cache_replacement);
    report_counter("invalidated_lines.directory_replacement",
                   dut.u_cnt.cnt_q.invalidated_directory_replacement);
    report_counter("invalidated_lines.split_replacement",
                   dut.u_cnt.cnt_q.invalidated_split_replacement);
    report_counter("dirty_writeback_lines.coherence", dut.u_cnt.cnt_q.dirty_writeback_coherence);
    report_counter("dirty_writeback_lines.cache_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_cache_replacement);
    report_counter("dirty_writeback_lines.directory_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_directory_replacement);
    report_counter("dirty_writeback_lines.split_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_split_replacement);
    report_counter("false_invalidated_lines", dut.u_cnt.cnt_q.false_invalidated_lines);
    report_counter("collateral_downgraded_lines", dut.u_cnt.cnt_q.collateral_downgraded_lines);
    report_counter("line_directory_evictions", dut.u_cnt.cnt_q.line_directory_evictions);
    report_counter("region_directory_evictions", dut.u_cnt.cnt_q.region_directory_evictions);
    report_counter("peak_line_entries_live", dut.u_cnt.cnt_q.peak_line_entries_live);
    report_counter("peak_region_entries_live", dut.u_cnt.cnt_q.peak_region_entries_live);
    report_counter("split_line_allocations", dut.u_cnt.cnt_q.split_line_allocations);
    report_counter("split_owner_transfers", dut.u_cnt.cnt_q.split_owner_transfers);
  endtask

  // At a completion boundary nothing may be in flight.
  task automatic check_idle(int unsigned seq);
    if (dut.u_dir.tx_q.valid) begin
      $fatal(1, "seq %0d: directory transaction still active after op_done", seq);
    end
    if (|{dut.req_valid, dut.grant_valid, dut.probe_valid, dut.presp_valid, dut.commit_valid,
          dut.cack_valid, mem_req_valid, mem_resp_valid, op_req_valid, op_done_valid}) begin
      $fatal(1, "seq %0d: a channel is still valid after op_done", seq);
    end
    if (!mem_idle) begin
      $fatal(1, "seq %0d: memory operation outstanding after op_done", seq);
    end
    // Also makes a missing bind a compile error: this signal is in the bound
    // checker, so without dgc_line_binds the testbench doesn't elaborate.
    if (dut.u_dir.u_sva.mem_pend_q || dut.u_dir.u_sva.wb_pend_q ||
        |dut.u_dir.u_sva.probe_pend_q || dut.u_dir.u_sva.await_commit_q) begin
      $fatal(1, "seq %0d: directory checker still tracks pending work", seq);
    end
  endtask

  // ---- Probe log ----
  // Every accepted probe goes to the model comparison in acceptance order,
  // like the memory's MemWrite log. Sampled at the handshake edge, before
  // that edge's updates.
  always @(posedge clk) begin
    if (rst_n) begin
      for (int a = 0; a < AGENTS; a++) begin
        if (dut.probe_valid[a] && dut.probe_ready[a]) begin
          if ($isunknown(dut.probe[a])) begin
            $fatal(1, "probe to cache %0d is X/Z", a);
          end
          must(c_dpi_dgc_probe(
               a, dut.probe[a].base, dut.probe[a].op == PROBE_I, int'(dut.probe[a].scope)));
        end
      end
    end
  end

  // ---- Watchdog ----
  bit rec_busy = 1'b0;
  longint unsigned rec_cycles;
  int unsigned rec_seq;
  always @(posedge clk) begin
    if (rec_busy) begin
      rec_cycles++;
      if (rec_cycles > Watchdog) begin
        $fatal(1, "watchdog: seq %0d not complete after %0d cycles", rec_seq, Watchdog);
      end
    end
  end

  // ---- Config check (as in pkg_check) ----
  int config_errors = 0;
  function automatic void expect_field(string name, longint unsigned pkg_value);
    longint unsigned parsed;
    must(c_dpi_dgc_config_field(name, parsed));
    if (parsed != pkg_value) begin
      $error("config field %s: dgc_cfg_pkg %0d, +config= %0d", name, pkg_value, parsed);
      config_errors++;
    end
  endfunction

  // ---- Main loop ----
  string config_path, trace_path;
  int unsigned records, seq, agent, op, has_value, peer;
  longint unsigned addr, size, value, seed;
  logic [WORD_W-1:0] rdata;
  op_e op_name;

  initial begin
    for (int a = 0; a < AGENTS; a++) begin
      op_req[a] = '0;
    end
    if (!$value$plusargs("config=%s", config_path)) begin
      $fatal(1, "missing +config=");
    end
    if (!$value$plusargs("trace=%s", trace_path)) begin
      $fatal(1, "missing +trace=");
    end
    // The seed VCS actually uses: it maps +ntb_random_seed=0 to 1 and keeps
    // only the low 32 bits, so the plusarg itself isn't the provenance.
`ifdef VCS
    seed = $get_initial_random_seed();
`else
    $fatal(1, "recording the simulation seed is implemented only for VCS");
`endif
    must(c_dpi_dgc_open(config_path, trace_path, records));
    expect_field("mode", dgc_cfg_pkg::CFG_MODE);
    expect_field("memory_bytes", dgc_cfg_pkg::CFG_MEMORY_BYTES);
    expect_field("line_bytes", dgc_cfg_pkg::CFG_LINE_BYTES);
    expect_field("region_lines", dgc_cfg_pkg::CFG_REGION_LINES);
    expect_field("cache_lines_per_agent", dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
    expect_field("directory_line_entries", dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
    expect_field("directory_region_entries", dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES);
    expect_field("read_grant", dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
    expect_field("seed", dgc_cfg_pkg::CFG_SEED);
    if (config_errors != 0) begin
      $fatal(1, "dgc_cfg_pkg does not match +config=%s: rebuild for this config", config_path);
    end
    $display("line_trace: config %s, trace %s, %0d records, F %0d, watchdog %0d, seed %0d",
             config_path, trace_path, records, FairnessBound, Watchdog, seed);

    if ($test$plusargs("waves")) begin
`ifdef DGC_FSDB
      $fsdbDumpfile("waves.fsdb");
      $fsdbDumpvars(0, line_trace_tb, "+mda");
`else
      $dumpfile("waves.vcd");
      $dumpvars(0, line_trace_tb);
`endif
    end

    // Reset is asserted from time 0. The testbench drives and samples at
    // negedges, so reset also releases at one.
    repeat (4) @(negedge clk);
    rst_n = 1'b1;

    for (int unsigned i = 0; i < records; i++) begin
      @(negedge clk);
      must(c_dpi_dgc_record(i, seq, agent, op, addr, size, value, has_value, peer));
      rec_seq = seq;
      rec_cycles = 0;
      rec_busy = 1'b1;
      op_req[agent].seq = seq;
      op_req[agent].op = op_e'(op);
      op_req[agent].addr = addr_t'(addr);
      op_req[agent].size = size[SIZE_W-1:0];
      op_req[agent].wdata = (op_e'(op) == OP_WRITE) ? value : '0;
      op_req_valid[agent] = 1'b1;
      while (!op_req_ready[agent]) begin
        @(negedge clk);
      end
      @(negedge clk);  // accepted at the posedge in between
      op_req_valid[agent] = 1'b0;
      op_req[agent] = '0;
      while (!(op_done_valid[agent] && op_done_ready[agent])) begin
        @(negedge clk);
      end
      rdata = op_done[agent].rdata;
      if (op_done[agent].seq != seq) begin
        $fatal(1, "op_done seq %0d, expected %0d", op_done[agent].seq, seq);
      end
      @(negedge clk);  // op_done accepted; its updates have landed
      rec_busy = 1'b0;
      check_idle(seq);
      report_state();
      if ($isunknown(rdata)) begin
        $fatal(1, "seq %0d: rdata is X/Z", seq);
      end
      must(c_dpi_dgc_complete(seq, rdata));
      op_name = op_e'(op);
      $display("line_trace: seq %0d agent %0d %s matches the model (%0d cycles)", seq, agent,
               op_name.name(), rec_cycles);
    end

    must(c_dpi_dgc_finish(FairnessBound, Watchdog, seed, "result.json"));
    $display("line_trace: %0d records match the model; wrote result.json", records);
    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
