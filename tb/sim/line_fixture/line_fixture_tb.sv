// Line-mode RTL end to end against the C++ model (line-RTL plan stage 3).
// The trace is any line-mode trace (default: the producer/consumer fixture);
// see tb/sim/README.md.
//
// - Time 0: dgc_open parses +config= and +trace= with the model's parsers, and
//   every config field must equal the compiled dgc_cfg_pkg (0003 section 3).
// - Global serial loop: record i goes to its agent's cache on op_req; after
//   op_done the testbench checks quiescence, reports every cache slot, pointer,
//   directory entry and counter through DPI, then dgc_complete(i, rdata)
//   compares them and the read data with the model after record i. The
//   memory reports each MemWrite as it happens (dgc_tb_mem).
// - A per-record watchdog; after the last record, dgc_finish writes
//   result.json (backend rtl) and the testbench prints the PASS token.
// SVA (tb/assertions) is bound into the RTL; every assertion failure is $fatal.
module line_fixture_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  localparam int C = int'(dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
  localparam int L = int'(dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
  // Fairness bound: memory ready stalls and op_done ready stalls last at most
  // F-1 cycles, and memory responds within F cycles of acceptance.
  localparam int F = 8;
  // Per-record watchdog. A record does at most 2*AGENTS+2 memory operations
  // (a dirty release, a dirty victim per holder, a dirty demand probe per
  // other holder, the read), each within 2F+1 cycles, plus fewer than 64
  // cycles of messages and FSM steps. Recorded in the result.
  localparam longint unsigned WATCHDOG = (2 * AGENTS + 2) * (2 * F + 8) + 64;

  logic clk = 1'b0;
  logic rst = 1'b1;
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

  dgc_line_top u_dut (
    .clk, .rst,
    .op_req_valid, .op_req_ready, .op_req,
    .op_done_valid, .op_done_ready, .op_done,
    .mem_req_valid, .mem_req_ready, .mem_req,
    .mem_resp_valid, .mem_resp_ready, .mem_resp
  );

  dgc_tb_mem #(.F(F)) u_mem (
    .clk, .rst,
    .mem_req_valid, .mem_req_ready, .mem_req,
    .mem_resp_valid, .mem_resp_ready, .mem_resp,
    .idle(mem_idle)
  );

  // ---- op_done backpressure: ready low 0..F-1 cycles after each op_done ----
  for (genvar a = 0; a < AGENTS; a++) begin : g_done
    int unsigned stall;
    assign op_done_ready[a] = stall == 0;
    always @(posedge clk)
      if (rst) stall <= $urandom_range(F - 1, 0);
      else if (op_done_valid[a] && op_done_ready[a]) stall <= $urandom_range(F - 1, 0);
      else if (stall != 0) stall <= stall - 1;
  end

  function automatic void must(int rc);
    if (rc != 0) $fatal(1, "%s", dgc_last_error());
  endfunction

  // ---- State reporting ----
  // Each cache sits in a generate scope, so a procedural loop over agents
  // can't index it; one block per agent reports on report_go instead.
  logic report_go = 1'b0;
  bit report_done[AGENTS];

  for (genvar a = 0; a < AGENTS; a++) begin : g_report
    always @(posedge report_go) begin
      for (int s = 0; s < C; s++) begin
        if ($isunknown({u_dut.g_cache[a].u_cache.st[s], u_dut.g_cache[a].u_cache.dirty[s],
                        u_dut.g_cache[a].u_cache.tag[s], u_dut.g_cache[a].u_cache.data[s]}))
          $fatal(1, "cache %0d slot %0d holds X/Z", a, s);
        must(dgc_cache_slot(a, s, u_dut.g_cache[a].u_cache.st[s], u_dut.g_cache[a].u_cache.dirty[s],
                            u_dut.g_cache[a].u_cache.tag[s], u_dut.g_cache[a].u_cache.data[s], LINE_BYTES));
      end
      if ($isunknown(u_dut.g_cache[a].u_cache.next_ptr)) $fatal(1, "cache %0d pointer is X/Z", a);
      must(dgc_cache_pointer(a, u_dut.g_cache[a].u_cache.next_ptr));
      report_done[a] = 1'b1;
    end
  end

  function automatic void report_counter(string name, logic [63:0] value);
    if ($isunknown(value)) $fatal(1, "counter %s is X/Z", name);
    must(dgc_counter(name, value));
  endfunction

  task automatic report_state();
    foreach (report_done[a]) report_done[a] = 1'b0;
    report_go = 1'b1;
    foreach (report_done[a]) wait (report_done[a]);
    report_go = 1'b0;

    for (int s = 0; s < L; s++) begin
      if ($isunknown({u_dut.u_dir.dvalid[s], u_dut.u_dir.dtag[s], u_dut.u_dir.dst[s], u_dut.u_dir.dmask[s]}))
        $fatal(1, "directory slot %0d holds X/Z", s);
      must(dgc_dir_entry(s, u_dut.u_dir.dvalid[s], u_dut.u_dir.dtag[s], u_dut.u_dir.dst[s],
                         u_dut.u_dir.dmask[s]));
    end
    if ($isunknown(u_dut.u_dir.next_ptr)) $fatal(1, "directory pointer is X/Z");
    must(dgc_dir_pointer(u_dut.u_dir.next_ptr));

    report_counter("read_ops", u_dut.u_cnt.read_ops);
    report_counter("write_ops", u_dut.u_cnt.write_ops);
    report_counter("handoff_ops", u_dut.u_cnt.handoff_ops);
    report_counter("cache_read_hits", u_dut.u_cnt.cache_read_hits);
    report_counter("cache_write_hits", u_dut.u_cnt.cache_write_hits);
    report_counter("cache_data_misses", u_dut.u_cnt.cache_data_misses);
    report_counter("cache_permission_misses", u_dut.u_cnt.cache_permission_misses);
    report_counter("directory_demand_lookups", u_dut.u_cnt.directory_demand_lookups);
    report_counter("directory_release_lookups", u_dut.u_cnt.directory_release_lookups);
    report_counter("memory_line_reads", u_dut.u_cnt.memory_line_reads);
    report_counter("memory_line_writes", u_dut.u_cnt.memory_line_writes);
    report_counter("downgraded_lines", u_dut.u_cnt.downgraded_lines);
    report_counter("invalidated_lines.coherence", u_dut.u_cnt.invalidated_coherence);
    report_counter("invalidated_lines.cache_replacement", u_dut.u_cnt.invalidated_cache_replacement);
    report_counter("invalidated_lines.directory_replacement", u_dut.u_cnt.invalidated_directory_replacement);
    report_counter("dirty_writeback_lines.coherence", u_dut.u_cnt.dirty_writeback_coherence);
    report_counter("dirty_writeback_lines.cache_replacement", u_dut.u_cnt.dirty_writeback_cache_replacement);
    report_counter("dirty_writeback_lines.directory_replacement",
                   u_dut.u_cnt.dirty_writeback_directory_replacement);
  endtask

  // At a completion boundary nothing may be in flight (0003 section 5).
  task automatic check_quiescent(int unsigned seq);
    if (u_dut.u_dir.tx.valid) $fatal(1, "seq %0d: directory transaction still active after op_done", seq);
    if (|{u_dut.req_valid, u_dut.grant_valid, u_dut.probe_valid, u_dut.presp_valid, u_dut.commit_valid,
          u_dut.cack_valid, mem_req_valid, mem_resp_valid, op_req_valid, op_done_valid})
      $fatal(1, "seq %0d: a channel is still valid after op_done", seq);
    if (!mem_idle) $fatal(1, "seq %0d: memory operation outstanding after op_done", seq);
  endtask

  // ---- Probe log ----
  // Every accepted probe goes to the model comparison in acceptance order,
  // like the memory's MemWrite log. Sampled at the handshake edge, before
  // that edge's updates.
  always @(posedge clk)
    if (!rst)
      for (int a = 0; a < AGENTS; a++)
        if (u_dut.probe_valid[a] && u_dut.probe_ready[a]) begin
          if ($isunknown(u_dut.probe[a])) $fatal(1, "probe to cache %0d is X/Z", a);
          must(dgc_probe(a, u_dut.probe[a].base, u_dut.probe[a].op == PROBE_I));
        end

  // ---- Watchdog ----
  bit rec_busy = 1'b0;
  longint unsigned rec_cycles;
  int unsigned rec_seq;
  always @(posedge clk)
    if (rec_busy) begin
      rec_cycles++;
      if (rec_cycles > WATCHDOG)
        $fatal(1, "watchdog: seq %0d not complete after %0d cycles", rec_seq, WATCHDOG);
    end

  // ---- Config check (as in pkg_check) ----
  int config_errors = 0;
  function automatic void expect_field(string name, longint unsigned pkg_value);
    longint unsigned parsed;
    must(dgc_config_field(name, parsed));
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
    for (int a = 0; a < AGENTS; a++) op_req[a] = '0;
    if (!$value$plusargs("config=%s", config_path)) $fatal(1, "missing +config=");
    if (!$value$plusargs("trace=%s", trace_path)) $fatal(1, "missing +trace=");
    // The seed VCS actually uses: it maps +ntb_random_seed=0 to 1 and keeps
    // only the low 32 bits, so the plusarg itself isn't the provenance.
    seed = $get_initial_random_seed();
    must(dgc_open(config_path, trace_path, records));
    expect_field("schema_version", dgc_cfg_pkg::CFG_SCHEMA_VERSION);
    expect_field("mode", dgc_cfg_pkg::CFG_MODE);
    expect_field("agent_count", dgc_cfg_pkg::CFG_AGENT_COUNT);
    expect_field("address_bits", dgc_cfg_pkg::CFG_ADDRESS_BITS);
    expect_field("memory_bytes", dgc_cfg_pkg::CFG_MEMORY_BYTES);
    expect_field("line_bytes", dgc_cfg_pkg::CFG_LINE_BYTES);
    expect_field("region_lines", dgc_cfg_pkg::CFG_REGION_LINES);
    expect_field("cache_lines_per_agent", dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
    expect_field("directory_line_entries", dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
    expect_field("directory_region_entries", dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES);
    expect_field("seed", dgc_cfg_pkg::CFG_SEED);
    if (config_errors != 0) $fatal(1, "dgc_cfg_pkg does not match +config=%s: rebuild for this config", config_path);
    $display("line_fixture: config %s, trace %s, %0d records, F %0d, watchdog %0d, seed %0d",
             config_path, trace_path, records, F, WATCHDOG, seed);

    if ($test$plusargs("waves")) begin
`ifdef DGC_FSDB
      $fsdbDumpfile("waves.fsdb");
      $fsdbDumpvars(0, line_fixture_tb, "+mda");
`else
      $dumpfile("waves.vcd");
      $dumpvars(0, line_fixture_tb);
`endif
    end

    // Synchronous reset; the testbench drives and samples at negedges.
    repeat (4) @(negedge clk);
    rst = 1'b0;

    for (int unsigned i = 0; i < records; i++) begin
      @(negedge clk);
      must(dgc_record(i, seq, agent, op, addr, size, value, has_value, peer));
      rec_seq = seq;
      rec_cycles = 0;
      rec_busy = 1'b1;
      op_req[agent].seq = seq;
      op_req[agent].op = op_e'(op);
      op_req[agent].addr = addr_t'(addr);
      op_req[agent].size = size[SIZE_W-1:0];
      op_req[agent].wdata = (op_e'(op) == OP_WRITE) ? value : '0;
      op_req_valid[agent] = 1'b1;
      while (!op_req_ready[agent]) @(negedge clk);
      @(negedge clk);  // accepted at the posedge in between
      op_req_valid[agent] = 1'b0;
      op_req[agent] = '0;
      while (!(op_done_valid[agent] && op_done_ready[agent])) @(negedge clk);
      rdata = op_done[agent].rdata;
      if (op_done[agent].seq != seq) $fatal(1, "op_done seq %0d, expected %0d", op_done[agent].seq, seq);
      @(negedge clk);  // op_done accepted; its updates have landed
      rec_busy = 1'b0;
      check_quiescent(seq);
      report_state();
      if ($isunknown(rdata)) $fatal(1, "seq %0d: rdata is X/Z", seq);
      must(dgc_complete(seq, rdata));
      op_name = op_e'(op);
      $display("line_fixture: seq %0d agent %0d %s matches the model (%0d cycles)", seq, agent,
               op_name.name(), rec_cycles);
    end

    must(dgc_finish(F, WATCHDOG, seed, "result.json"));
    $display("line_fixture: %0d records match the model; wrote result.json", records);
    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
