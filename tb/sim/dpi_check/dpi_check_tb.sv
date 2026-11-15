// DPI adapter check under VCS. Not a protocol test and no RTL: the testbench
// reports state it works out by hand. It proves what the
// C++ test (make model-dpi-test) cannot: that VCS passes every argument the way
// tb/dpi/dgc_dpi.hpp expects, including a 512-bit line in dgc_cache_slot and
// dgc_mem_write.
//
// Test trace trace (producer-consumer-v1.trace; the config may vary):
//   seq 0: agent 0 WRITE 0x1000, 8 bytes V = 0x1122334455667788. Cold miss:
//          cache 0 takes slot 0 (set 0 pointer -> 1) as M, dirty; the directory
//          takes slot 0 (pointer -> 1) as M, mask 0b01. GetM on U reads memory.
//   seq 1: agent 0 READ 0x1000 hits; nothing changes; rdata is V.
//   seq 2: agent 0 HANDOFF to agent 1; completes at once in line mode.
//   seq 3: agent 1 READ 0x1000. The directory has M for agent 0, so it sends
//          ProbeS: agent 0 returns ProbeData (MemWrite 0x1000) and drops to S,
//          clean. Then MemRead and GrantS: cache 1 takes slot 0 (pointer -> 1)
//          as S. The directory becomes S, mask 0b11; a permission change
//          doesn't move its pointer.
// 1. A byte-63 error in cache 0 slot 0 (the top word of the line) must fail.
// 2. A FwdData report must fail, since this configuration never forwards, and
//    the message must repeat its four arguments, which are all different.
// 3. Reopened, seq 0-3 with the right state and counters must pass.
// 4. dgc_finish must refuse to run with 3 records left.
module dpi_check_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  // Caches 0 and 1, each its role's size. The hand-derived reports assume a
  // 2-agent config with one round_robin set per cache and table.
  localparam int Cache0Slots = int'(cache_lines_of(0));
  localparam int Cache1Slots = int'(cache_lines_of(1));
  localparam int DirEntries = int'(dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
  localparam longint unsigned VALUE = 64'h1122_3344_5566_7788;

  string config_path;
  string trace_path;

  function automatic void must(int rc);
    if (rc != 0) $fatal(1, "%s", c_dpi_dgc_last_error());
  endfunction

  function automatic bit contains(string text, string part);
    for (int i = 0; i + part.len() <= text.len(); i++) begin
      if (text.substr(i, i + part.len() - 1) == part) return 1;
    end
    return 0;
  endfunction

  function automatic void check_record(int unsigned index, int unsigned agent_want, op_e op_want,
                                       longint unsigned size_want, longint unsigned value_want,
                                       int unsigned has_want, int unsigned peer_want);
    int unsigned seq, agent, op, has_value, peer;
    longint unsigned addr, size, value;
    must(c_dpi_dgc_record(index, seq, agent, op, addr, size, value, has_value, peer));
    if (seq != index || agent != agent_want || op != op_want || addr != 'h1000 ||
        size != size_want || value != value_want || has_value != has_want ||
        peer != peer_want) begin
      $fatal(1, "record %0d: seq %0d agent %0d op %0d addr %h size %0d value %h has %0d peer %0d",
             index, seq, agent, op, addr, size, value, has_value, peer);
    end
  endfunction

  function automatic void open_handoff_trace();
    int unsigned count;
    must(c_dpi_dgc_open(config_path, trace_path, count));
    if (count != 7) begin
      $fatal(1, "dpi_check needs the 7-record test trace trace; got %0d records", count);
    end
    check_record(0, 0, OP_WRITE, 8, VALUE, 1, 0);
    check_record(2, 0, OP_HANDOFF, 64, 0, 0, 1);
    check_record(3, 1, OP_READ, 8, VALUE, 1, 0);
  endfunction

  // The test trace's line 0x1000 after seq 0: V in bytes 0-7, zeros above.
  function automatic line_data_t line_value();
    line_data_t data = '0;
    data[63:0] = VALUE;  // byte i is data[8*i +: 8]: byte 0 is 8'h88
    return data;
  endfunction

  // Cumulative counters through seq: every counter the RTL reports, which is
  // all of diagnostics_v4 except the byte counts and link totals the adapter
  // derives from the message counts.
  function automatic void report_counters(int unsigned seq);
    string opcodes[19] = '{"GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM",
                           "ReleaseAck", "ProbeS", "ProbeI", "ProbeData", "ProbeDone", "FwdData",
                           "Commit", "CommitAck", "MemRead", "MemWrite", "MemData", "MemAck"};
    string causes[5] = '{"coherence", "cache_replacement", "directory_replacement",
                         "split_replacement", "software"};
    string names[$] = '{"read_ops", "write_ops", "handoff_ops", "cache_read_hits",
                         "cache_write_hits", "cache_data_misses", "cache_permission_misses",
                         "directory_demand_lookups", "directory_release_lookups",
                         "memory_line_reads", "memory_line_writes", "downgraded_lines",
                         "invalidated_lines.coherence", "invalidated_lines.cache_replacement",
                         "invalidated_lines.directory_replacement",
                         "invalidated_lines.split_replacement",
                         "dirty_writeback_lines.coherence",
                         "dirty_writeback_lines.cache_replacement",
                         "dirty_writeback_lines.directory_replacement",
                         "dirty_writeback_lines.split_replacement",
                         "false_invalidated_lines", "collateral_downgraded_lines",
                         "line_directory_evictions", "region_directory_evictions",
                         "peak_line_entries_live", "peak_region_entries_live",
                         "split_line_allocations", "split_owner_transfers",
                         "invalidated_lines.software", "dirty_writeback_lines.software",
                         "forwarded_lines", "permission_only_grants", "silent_evictions",
                         "empty_probe_targets"};
    longint unsigned value[string];
    foreach (opcodes[o]) begin
      foreach (causes[c]) begin
        names.push_back($sformatf("traffic_by_opcode.%s.%s.messages", opcodes[o], causes[c]));
      end
    end
    foreach (names[i]) value[names[i]] = 0;
    // seq 0: a cold write miss, one GetM, one memory read. Its six messages:
    // GetM, MemRead, MemData, GrantM, Commit, CommitAck.
    value["write_ops"] = 1;
    value["cache_data_misses"] = 1;
    value["directory_demand_lookups"] = 1;
    value["memory_line_reads"] = 1;
    value["peak_line_entries_live"] = 1;
    foreach (opcodes[o]) begin
      if (opcodes[o] inside {"GetM", "MemRead", "MemData", "GrantM", "Commit", "CommitAck"}) begin
        value[$sformatf("traffic_by_opcode.%s.coherence.messages", opcodes[o])] = 1;
      end
    end
    if (seq >= 1) begin  // a read hit
      value["read_ops"] = 1;
      value["cache_read_hits"] = 1;
    end
    if (seq >= 2) value["handoff_ops"] = 1;
    if (seq >= 3) begin  // a read miss served by ProbeS, a writeback and a memory read
      value["read_ops"] = 2;
      value["cache_data_misses"] = 2;
      value["directory_demand_lookups"] = 2;
      value["memory_line_reads"] = 2;
      value["memory_line_writes"] = 1;
      value["downgraded_lines"] = 1;
      value["dirty_writeback_lines.coherence"] = 1;
      // GetS, ProbeS, ProbeData, MemWrite, MemAck, ProbeDone, then a second
      // MemRead, MemData, Commit and CommitAck, with GrantS.
      foreach (opcodes[o]) begin
        if (opcodes[o] inside {"GetS", "ProbeS", "ProbeData", "MemWrite", "MemAck", "ProbeDone",
                               "GrantS"}) begin
          value[$sformatf("traffic_by_opcode.%s.coherence.messages", opcodes[o])] = 1;
        end
        if (opcodes[o] inside {"MemRead", "MemData", "Commit", "CommitAck"}) begin
          value[$sformatf("traffic_by_opcode.%s.coherence.messages", opcodes[o])] = 2;
        end
      end
    end
    foreach (names[i]) must(c_dpi_dgc_counter(names[i], value[names[i]]));
  endfunction

  // State after seq (0 to 3). flip is XORed into byte 63 of cache 0 slot 0.
  function automatic void report_state(int unsigned seq, byte unsigned flip);
    line_data_t data = line_value();
    data[DATA_W-1-:8] ^= flip;
    if (seq < 3) begin
      must(c_dpi_dgc_cache_slot(0, 0, CACHE_M, 1, 'h1000, data, LINE_BYTES));
      for (int s = 0; s < Cache1Slots; s++) begin
        must(c_dpi_dgc_cache_slot(1, s, CACHE_I, 0, 0, '0, LINE_BYTES));
      end
      must(c_dpi_dgc_cache_replacement(0, 0, 0, 1));
      must(c_dpi_dgc_cache_replacement(1, 0, 0, 0));
      must(c_dpi_dgc_dir_entry(0, 1, 'h1000, DIR_M, 'b01));
    end else begin
      must(c_dpi_dgc_cache_slot(0, 0, CACHE_S, 0, 'h1000, data, LINE_BYTES));
      must(c_dpi_dgc_cache_slot(1, 0, CACHE_S, 0, 'h1000, line_value(), LINE_BYTES));
      for (int s = 1; s < Cache1Slots; s++) begin
        must(c_dpi_dgc_cache_slot(1, s, CACHE_I, 0, 0, '0, LINE_BYTES));
      end
      must(c_dpi_dgc_cache_replacement(0, 0, 0, 1));
      must(c_dpi_dgc_cache_replacement(1, 0, 0, 1));
      must(c_dpi_dgc_dir_entry(0, 1, 'h1000, DIR_S, 'b11));
      must(c_dpi_dgc_mem_write('h1000, line_value(), LINE_BYTES));
      must(c_dpi_dgc_probe(0, 'h1000, 0, SCOPE_LINE));  // seq 3: ProbeS to cache 0
    end
    for (int s = 1; s < Cache0Slots; s++) begin
      must(c_dpi_dgc_cache_slot(0, s, CACHE_I, 0, 0, '0, LINE_BYTES));
    end
    for (int s = 1; s < DirEntries; s++) begin
      must(c_dpi_dgc_dir_entry(s, 0, 0, DIR_U, 0));
    end
    must(c_dpi_dgc_dir_replacement(0, 0, 1));
    report_counters(seq);
  endfunction

  initial begin
    if (!$value$plusargs("config=%s", config_path)) $fatal(1, "missing +config=");
    if (!$value$plusargs("trace=%s", trace_path)) $fatal(1, "missing +trace=");
    if (TREE_PLRU || CACHE_WAYS != Cache0Slots || CACHE_WAYS != Cache1Slots ||
        DIRECTORY_WAYS != DirEntries) begin
      $fatal(1, "dpi_check needs one round_robin set per cache and table");
    end

    // 1. Byte 63 wrong.
    open_handoff_trace();
    report_state(0, 8'h80);
    if (c_dpi_dgc_complete(0, 0) == 0) $fatal(1, "a wrong byte 63 was accepted");
    if (!contains(
            c_dpi_dgc_last_error(), "seq 0 cache 0 slot 0 data byte 63: rtl 0x80 model 0x0"
        )) begin
      $fatal(1, "unexpected message: %s", c_dpi_dgc_last_error());
    end
    $display("dpi_check: byte-63 error caught: %s", c_dpi_dgc_last_error());

    // 2. A FwdData the model did not send: cache 1 to cache 0, dirty.
    open_handoff_trace();
    report_state(0, 0);
    must(c_dpi_dgc_fwd_data(1, 0, 'h2040, 1));
    if (c_dpi_dgc_complete(0, 0) == 0) $fatal(1, "an extra FwdData was accepted");
    if (!contains(
            c_dpi_dgc_last_error(),
            "seq 0 FwdData 0: rtl cache 1 to cache 0 line 0x2040 dirty model none"
        )) begin
      $fatal(1, "unexpected message: %s", c_dpi_dgc_last_error());
    end
    $display("dpi_check: extra FwdData caught: %s", c_dpi_dgc_last_error());

    // 3. Right state and counters for seq 0-3.
    open_handoff_trace();
    report_state(0, 0);
    must(c_dpi_dgc_complete(0, 0));
    report_state(1, 0);
    must(c_dpi_dgc_complete(1, VALUE));
    report_state(2, 0);
    must(c_dpi_dgc_complete(2, 0));
    report_state(3, 0);
    must(c_dpi_dgc_complete(3, VALUE));
    $display("dpi_check: seq 0-3 match the model, including seq 3's probe, write and counters");

    // 4. Finishing early is refused.
    if (c_dpi_dgc_finish(1, 2, 3, "result.json") == 0) begin
      $fatal(1, "dgc_finish accepted 4 of 7 records");
    end
    if (!contains(c_dpi_dgc_last_error(), "4 of 7 records complete")) begin
      $fatal(1, "unexpected message: %s", c_dpi_dgc_last_error());
    end

    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
