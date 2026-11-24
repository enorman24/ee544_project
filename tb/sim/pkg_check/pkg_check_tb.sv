// Package check. Not a protocol test.
// 1. The generated dgc_cfg_pkg equals the C++ parser's reading of +config=,
//    field by field, through the DPI adapter (dgc_open, dgc_config_field).
//    A simv built for one config and run with another fails here; the RTL
//    testbench repeats this check at time 0.
// 2. dgc_pkg widths, enum widths and encodings, and struct widths equal values
//    worked out by hand from the message fields. Enum encodings are also
//    compared with the C++ model's enums through a test-local DPI function.
// Struct widths are hand sums for 64-byte lines and 32-bit addresses, with the
// agent field width from a hand table; another line size stops the test.
// 3. Each table's ways and the tree_plru widths against the parsed fields, and
//    plru_victim and plru_touch against trees worked out by hand from the
//    protocol's heap numbering.
// Run it with configs/default.yml, configs/workloads/workloads-small.yml,
// tb/sim/pkg_check/wide.yml, tb/sim/pkg_check/agents16.yml and
// tb/sim/pkg_check/sets.yml.
module pkg_check_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  import "DPI-C" pkg_check_cpp_enum = function int c_dpi_pkg_check_cpp_enum(
    input  string           name,
    output longint unsigned value);
  import "DPI-C" pkg_check_opcode_count = function int c_dpi_pkg_check_opcode_count();
  import "DPI-C" pkg_check_opcode_name = function string c_dpi_pkg_check_opcode_name(int index);
  import "DPI-C" pkg_check_last_error = function string c_dpi_pkg_check_last_error();

  string config_path;
  string trace_path;
  int unsigned records;
  int errors = 0;

  function automatic void expect_eq(string what, longint unsigned got, longint unsigned want);
    if (got != want) begin
      $error("%s: got %0d, expected %0d", what, got, want);
      errors++;
    end
  endfunction

  function automatic longint unsigned parsed_field(string name);
    longint unsigned value;
    if (c_dpi_dgc_config_field(name, value) != 0) $fatal(1, "%s", c_dpi_dgc_last_error());
    return value;
  endfunction

  function automatic void expect_field(string name, longint unsigned pkg_value);
    longint unsigned parsed;
    if (c_dpi_dgc_config_field(name, parsed) != 0) $fatal(1, "%s", c_dpi_dgc_last_error());
    expect_eq({"dgc_cfg_pkg vs +config= field ", name}, pkg_value, parsed);
  endfunction

  // AGENT_W = ceil(log2(A)), by hand for A = 2 to 16.
  function automatic int agent_width(longint unsigned agents);
    if (agents <= 2) return 1;
    if (agents <= 4) return 2;
    if (agents <= 8) return 3;
    return 4;
  endfunction

  function automatic void expect_enum(string cpp_name, longint unsigned sv_value);
    longint unsigned cpp_value;
    if (c_dpi_pkg_check_cpp_enum(cpp_name, cpp_value) != 0) begin
      $fatal(1, "C++ enum %s: %s", cpp_name, c_dpi_pkg_check_last_error());
    end
    expect_eq({"SV encoding vs C++ ", cpp_name}, sv_value, cpp_value);
  endfunction

  // msg_e holds the model's opcodes in Opcode order. Each member's name, with
  // MSG_ and underscores removed, must equal the model's name, uppercased, at
  // its value.
  function automatic void check_msg_names();
    msg_e msg;
    string model_name;
    string sv_name;
    string stripped;
    for (int i = 0; i < c_dpi_pkg_check_opcode_count(); i++) begin
      model_name = c_dpi_pkg_check_opcode_name(i);
      stripped = "";
      if (i < MSGS) begin
        msg = msg_e'(i);
        sv_name = msg.name();
        for (int c = 4; c < sv_name.len(); c++) begin  // skip "MSG_"
          if (sv_name[c] != "_") stripped = {stripped, sv_name.substr(c, c)};
        end
      end
      expect_eq($sformatf("msg_e value %0d (%s) names model opcode %s", i, stripped, model_name),
                stripped.toupper() == model_name.toupper(), 1);
    end
    expect_eq("MSGS vs model opcodes", MSGS, c_dpi_pkg_check_opcode_count());
  endfunction

  int agent_w;
  longint unsigned cpu_agents, cpu_lines, accel_lines;
  longint unsigned cache_ways, directory_ways, region_table_ways, widest, levels;
  longint unsigned directory_entries, region_table_entries;
  longint unsigned bypass_entries, bypass_ways, sweep_mask_w;
  bit pool, bypass;

  initial begin
    if (!$value$plusargs("config=%s", config_path)) $fatal(1, "missing +config=");
    if (!$value$plusargs("trace=%s", trace_path)) $fatal(1, "missing +trace=");
    if (c_dpi_dgc_open(config_path, trace_path, records) != 0) begin
      $fatal(1, "%s", c_dpi_dgc_last_error());
    end
    $display("pkg_check: config %s (sha256 %s), %0d trace records", config_path,
             dgc_cfg_pkg::CFG_SHA256, records);

    // 1. Generated package vs the C++ parser.
    expect_field("mode", dgc_cfg_pkg::CFG_MODE);
    expect_field("memory_bytes", dgc_cfg_pkg::CFG_MEMORY_BYTES);
    expect_field("line_bytes", dgc_cfg_pkg::CFG_LINE_BYTES);
    expect_field("region_lines", dgc_cfg_pkg::CFG_REGION_LINES);
    expect_field("agent_count", dgc_cfg_pkg::CFG_AGENT_COUNT);
    expect_field("cpu_agents", dgc_cfg_pkg::CFG_CPU_AGENTS);
    expect_field("cpu_cache_lines", dgc_cfg_pkg::CFG_CPU_CACHE_LINES);
    expect_field("accel_cache_lines", dgc_cfg_pkg::CFG_ACCEL_CACHE_LINES);
    expect_field("cache_ways", dgc_cfg_pkg::CFG_CACHE_WAYS);
    expect_field("directory_line_entries", dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
    expect_field("directory_line_ways", dgc_cfg_pkg::CFG_DIRECTORY_LINE_WAYS);
    expect_field("directory_region_entries", dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES);
    expect_field("directory_region_ways", dgc_cfg_pkg::CFG_DIRECTORY_REGION_WAYS);
    expect_field("replacement", dgc_cfg_pkg::CFG_REPLACEMENT_TREE_PLRU);
    expect_field("read_grant", dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
    expect_field("dirty_transfer", dgc_cfg_pkg::CFG_DIRTY_TRANSFER_FORWARD);
    expect_field("upgrade_grant", dgc_cfg_pkg::CFG_UPGRADE_GRANT_PERMISSION);
    expect_field("clean_eviction", dgc_cfg_pkg::CFG_CLEAN_EVICTION_SILENT);
    expect_field("owner_bypass_entries", dgc_cfg_pkg::CFG_OWNER_BYPASS_ENTRIES);
    expect_field("owner_bypass_ways", dgc_cfg_pkg::CFG_OWNER_BYPASS_WAYS);
    expect_field("region_entry", dgc_cfg_pkg::CFG_REGION_ENTRY_SECTORED);
    expect_field("dual_merge", dgc_cfg_pkg::CFG_DUAL_MERGE_LAZY);
    expect_field("dual_pool_entries", dgc_cfg_pkg::CFG_DUAL_POOL_ENTRIES);
    expect_field("dual_pool_ways", dgc_cfg_pkg::CFG_DUAL_POOL_WAYS);
    expect_field("seed", dgc_cfg_pkg::CFG_SEED);
    expect_eq("READ_GRANT_EXCLUSIVE", READ_GRANT_EXCLUSIVE, dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
    expect_eq("DIRTY_TRANSFER_FORWARD", DIRTY_TRANSFER_FORWARD,
              dgc_cfg_pkg::CFG_DIRTY_TRANSFER_FORWARD);
    expect_eq("UPGRADE_PERMISSION", UPGRADE_PERMISSION, dgc_cfg_pkg::CFG_UPGRADE_GRANT_PERMISSION);
    expect_eq("CFG_SHA256 length", dgc_cfg_pkg::CFG_SHA256.len(), 64);
    if (errors != 0) begin
      $fatal(1, "dgc_cfg_pkg does not match +config=%s: rebuild for this config", config_path);
    end

    // 2. Derived widths.
    if (LINE_BYTES != 64) $fatal(1, "pkg_check needs a 64-byte-line config; got %0d", LINE_BYTES);
    expect_eq("ADDR_W", ADDR_W, 32);
    expect_eq("LINE_BYTES", LINE_BYTES, 64);
    expect_eq("DATA_W", DATA_W, 512);
    expect_eq("OFFSET_W", OFFSET_W, 6);
    expect_eq("AGENTS vs CFG_AGENT_COUNT", AGENTS, dgc_cfg_pkg::CFG_AGENT_COUNT);
    agent_w = agent_width(dgc_cfg_pkg::CFG_AGENT_COUNT);
    expect_eq("AGENT_W", AGENT_W, agent_w);
    // Each agent's cache size, against the parsed fields.
    cpu_agents  = parsed_field("cpu_agents");
    cpu_lines   = parsed_field("cpu_cache_lines");
    accel_lines = parsed_field("accel_cache_lines");
    for (int a = 0; a < AGENTS; a++) begin
      expect_eq($sformatf("cache_lines_of(%0d)", a), cache_lines_of(a),
                (a < cpu_agents) ? cpu_lines : accel_lines);
    end
    // Slots and ways per table: the region table is region mode's one table and
    // dual's second; outside dual the second is a 1-way placeholder. Dual
    // mode's shared pool gives both tables its slots and ways.
    pool = parsed_field("mode") == 64'(dgc_cfg_pkg::CFG_MODE_DUAL) &&
           parsed_field("dual_pool_entries") != 0;
    cache_ways = parsed_field("cache_ways");
    if (pool) begin
      directory_ways = parsed_field("dual_pool_ways");
      region_table_ways = directory_ways;
      directory_entries = parsed_field("dual_pool_entries");
      region_table_entries = directory_entries;
    end else begin
      directory_ways = parsed_field(REGION_MODE ? "directory_region_ways" : "directory_line_ways");
      region_table_ways = DUAL_MODE ? parsed_field("directory_region_ways") : 1;
      directory_entries =
          parsed_field(REGION_MODE ? "directory_region_entries" : "directory_line_entries");
      region_table_entries = DUAL_MODE ? parsed_field("directory_region_entries") : 0;
    end
    expect_eq("DUAL_POOL", DUAL_POOL, pool);
    expect_eq("DIRECTORY_ENTRIES", DIRECTORY_ENTRIES, directory_entries);
    expect_eq("REGION_TABLE_ENTRIES", REGION_TABLE_ENTRIES, region_table_entries);
    expect_eq("TREE_PLRU", TREE_PLRU, parsed_field("replacement"));
    expect_eq("CACHE_WAYS", CACHE_WAYS, cache_ways);
    expect_eq("DIRECTORY_WAYS", DIRECTORY_WAYS, directory_ways);
    expect_eq("REGION_TABLE_WAYS", REGION_TABLE_WAYS, region_table_ways);
    // The owner bypass runs only in dual mode with a table; off, each cache's
    // table is one 1-way placeholder slot.
    bypass = parsed_field("mode") == 64'(dgc_cfg_pkg::CFG_MODE_DUAL) &&
             parsed_field("owner_bypass_entries") != 0;
    bypass_entries = bypass ? parsed_field("owner_bypass_entries") : 1;
    bypass_ways = bypass ? parsed_field("owner_bypass_ways") : 1;
    expect_eq("OWNER_BYPASS", OWNER_BYPASS, bypass);
    expect_eq("BYPASS_ENTRIES", BYPASS_ENTRIES, bypass_entries);
    expect_eq("BYPASS_WAYS", BYPASS_WAYS, bypass_ways);
    expect_eq("REGION_BYTES", REGION_BYTES, 64 * parsed_field("region_lines"));
    widest = cache_ways;
    if (directory_ways > widest) widest = directory_ways;
    if (region_table_ways > widest) widest = region_table_ways;
    if (bypass_ways > widest) widest = bypass_ways;
    levels = 0;
    while ((64'd1 << levels) < widest) levels++;
    expect_eq("PLRU_NODES", PLRU_NODES, (widest > 1) ? widest - 1 : 1);
    expect_eq("$bits(plru_tree_t)", $bits(plru_tree_t), (widest > 1) ? widest - 1 : 1);
    expect_eq("PLRU_LEVELS", PLRU_LEVELS, levels);
    // Heap order: node 0 the root, node n's children 2n + 1 (lower half) and
    // 2n + 2; touching a way points each node on its path away from it.
    if (PLRU_NODES >= 1) begin  // 2 ways: one node; 1 points to way 1
      expect_eq("plru_touch(0, 2 ways, way 0)", plru_touch('0, 2, 0), 1);
      expect_eq("plru_touch(1, 2 ways, way 1)", plru_touch(1, 2, 1), 0);
      expect_eq("plru_victim(1, 2 ways)", plru_victim(1, 2), 1);
      expect_eq("plru_victim(0, 2 ways)", plru_victim('0, 2), 0);
    end
    if (PLRU_NODES >= 3) begin
      // The protocol's 4-way example: touching way 1 sets node 0 and clears node 1.
      expect_eq("plru_touch(0b110, 4 ways, way 1)", plru_touch(3'b110, 4, 1), 3'b101);
      expect_eq("plru_victim(0b001, 4 ways)", plru_victim(3'b001, 4), 2);  // node 0, then node 2
      expect_eq("plru_victim(0b101, 4 ways)", plru_victim(3'b101, 4), 3);
      expect_eq("plru_victim(0b010, 4 ways)", plru_victim(3'b010, 4), 1);  // node 0, then node 1
    end
    if (PLRU_NODES >= 7) begin
      // Way 5 is leaf 12: an upper child of node 5, a lower child of node 2, and
      // node 2 an upper child of node 0. So nodes 5 and 0 clear, node 2 set.
      expect_eq("plru_touch(0x7f, 8 ways, way 5)", plru_touch(7'h7f, 8, 5), 7'h5e);
      expect_eq("plru_touch(0, 8 ways, way 5)", plru_touch('0, 8, 5), 7'h04);
      expect_eq("plru_victim(0, 8 ways)", plru_victim('0, 8), 0);  // nodes 0, 1, 3
      expect_eq("plru_victim(0x7f, 8 ways)", plru_victim(7'h7f, 8), 7);  // nodes 0, 2, 6
    end

    expect_eq("ID_W", ID_W, 32);
    expect_eq("SEQ_W", SEQ_W, 32);
    expect_eq("WORD_W", WORD_W, 64);
    expect_eq("SIZE_W", SIZE_W, 32);

    // 3. Enum widths: opcodes and states 3 bits, scope 1 bit.
    expect_eq("$bits(req_op_e)", $bits(req_op_e), 3);
    expect_eq("$bits(grant_op_e)", $bits(grant_op_e), 3);
    expect_eq("$bits(probe_op_e)", $bits(probe_op_e), 3);
    expect_eq("$bits(presp_op_e)", $bits(presp_op_e), 3);
    expect_eq("$bits(mem_op_e)", $bits(mem_op_e), 3);
    expect_eq("$bits(mem_resp_op_e)", $bits(mem_resp_op_e), 3);
    expect_eq("$bits(op_e)", $bits(op_e), 3);
    expect_eq("$bits(cache_state_e)", $bits(cache_state_e), 3);
    expect_eq("$bits(dir_state_e)", $bits(dir_state_e), 3);
    expect_eq("$bits(scope_e)", $bits(scope_e), 1);
    expect_eq("$bits(cause_e)", $bits(cause_e), 2);
    expect_eq("$bits(bypass_e)", $bits(bypass_e), 2);
    expect_eq("DUAL_MODE", DUAL_MODE, dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_DUAL);
    expect_eq("$bits(region_presence_t)", $bits(region_presence_t),
              DUAL_MODE ? dgc_cfg_pkg::CFG_REGION_LINES : 1);
    expect_eq("SECTORED", SECTORED,
              dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_REGION &&
              dgc_cfg_pkg::CFG_REGION_ENTRY_SECTORED);
    expect_eq("$bits(sector_masks_t)", $bits(sector_masks_t),
              (SECTORED ? dgc_cfg_pkg::CFG_REGION_LINES : 1) * dgc_cfg_pkg::CFG_AGENT_COUNT);
    expect_eq("$bits(sector_m_t)", $bits(sector_m_t), SECTORED ? dgc_cfg_pkg::CFG_REGION_LINES : 1);
    expect_eq("TRACKING_SCOPE", TRACKING_SCOPE,
              dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_REGION && !SECTORED);
    expect_eq("REPLACEMENT_SCOPE", REPLACEMENT_SCOPE,
              dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_REGION);
    expect_eq("SCOPE_LINE", SCOPE_LINE, 0);
    expect_eq("SCOPE_REGION", SCOPE_REGION, 1);

    // Encodings shared with the C++ model.
    expect_enum("Op::Read", OP_READ);
    expect_enum("Op::Write", OP_WRITE);
    expect_enum("Op::Handoff", OP_HANDOFF);
    expect_enum("CacheState::I", CACHE_I);
    expect_enum("CacheState::S", CACHE_S);
    expect_enum("CacheState::M", CACHE_M);
    expect_enum("DirectoryState::U", DIR_U);
    expect_enum("DirectoryState::S", DIR_S);
    expect_enum("DirectoryState::M", DIR_M);
    // Counter causes in the result's cause order.
    expect_enum("Cause::Coherence", CAUSE_COHERENCE);
    expect_enum("Cause::CacheReplacement", CAUSE_CACHE_REPLACEMENT);
    expect_enum("Cause::DirectoryReplacement", CAUSE_DIRECTORY_REPLACEMENT);
    expect_enum("Cause::SplitReplacement", CAUSE_SPLIT_REPLACEMENT);
    expect_enum("BypassState::None", BYPASS_NONE);
    expect_enum("BypassState::Granted", BYPASS_GRANTED);
    expect_enum("BypassState::Revoked", BYPASS_REVOKED);

    check_msg_names();

    // 4. Struct widths, by hand: op 3, agent agent_w (1 at 2 agents), id 32,
    //    address 32, scope 1, last_line 1, line data 512, seq 32, size 32,
    //    word 64, 1 each for a grant's has_data and bypass_grant bits, a
    //    probe's forward and revoke bits, ProbeDone's forwarded bit and
    //    FwdData's dirty flag, and a probe's sweep mask of R bits in dual mode
    //    (1 bit otherwise). The comments give the 2-agent totals outside dual.
    expect_eq("$bits(req_t)", $bits(req_t), 3 + agent_w + 32 + 32 + 512 + 1);  // 581
    expect_eq("$bits(grant_t)", $bits(grant_t), 3 + agent_w + 32 + 1 + 32 + 512 + 1 + 1);  // 583
    sweep_mask_w = DUAL_MODE ? parsed_field("region_lines") : 1;
    expect_eq("$bits(probe_t)", $bits(probe_t),
              3 + agent_w + 32 + 1 + 32 + 1 + 1 + sweep_mask_w);  // 72
    expect_eq("$bits(presp_t)", $bits(presp_t),
              3 + agent_w + 32 + agent_w + 1 + 32 + 512 + 1);  // 583
    expect_eq("$bits(fwd_t)", $bits(fwd_t), agent_w + 32 + agent_w + 32 + 512 + 1);  // 579
    expect_eq("$bits(commit_t)", $bits(commit_t), agent_w + 32 + 32);  // 65
    expect_eq("$bits(commit_ack_t)", $bits(commit_ack_t), agent_w + 32 + 32);  // 65
    expect_eq("$bits(mem_req_t)", $bits(mem_req_t), 3 + agent_w + 32 + 32 + 512);  // 580
    expect_eq("$bits(mem_resp_t)", $bits(mem_resp_t), 3 + agent_w + 32 + 32 + 512);  // 580
    expect_eq("$bits(op_req_t)", $bits(op_req_t), 32 + 3 + 32 + 32 + 64);  // 163
    expect_eq("$bits(op_done_t)", $bits(op_done_t), 32 + 64);  // 96

    $display("pkg_check: req %0d, grant %0d, probe %0d, presp %0d, fwd %0d bits", $bits(req_t),
             $bits(grant_t), $bits(probe_t), $bits(presp_t), $bits(fwd_t));
    $display("pkg_check: commit %0d, commit_ack %0d bits", $bits(commit_t), $bits(commit_ack_t));
    $display("pkg_check: mem_req %0d, mem_resp %0d, op_req %0d, op_done %0d bits",
             $bits(mem_req_t), $bits(mem_resp_t), $bits(op_req_t), $bits(op_done_t));
    if (errors != 0) $fatal(1, "pkg_check: %0d mismatches", errors);
    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
