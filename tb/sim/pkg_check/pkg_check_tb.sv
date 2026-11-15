// Package check. Not a protocol test.
// 1. The generated dgc_cfg_pkg equals the C++ parser's reading of +config=,
//    field by field, through the DPI adapter (dgc_open, dgc_config_field).
//    A simv built for one config and run with another fails here; the RTL
//    testbench repeats this check at time 0.
// 2. dgc_pkg widths, enum widths and encodings, and struct widths equal values
//    worked out by hand from the message fields. Enum encodings are also
//    compared with the C++ model's enums through a test-local DPI function.
// Struct widths are hand sums for 64-byte lines, 2 agents and 32-bit addresses;
// another line size stops the test. Run it with configs/default.yml,
// configs/workloads-small.yml and tb/sim/pkg_check/wide.yml.
module pkg_check_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  import "DPI-C" pkg_check_cpp_enum = function int c_dpi_pkg_check_cpp_enum(
    input  string           name,
    output longint unsigned value);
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

  function automatic void expect_field(string name, longint unsigned pkg_value);
    longint unsigned parsed;
    if (c_dpi_dgc_config_field(name, parsed) != 0) $fatal(1, "%s", c_dpi_dgc_last_error());
    expect_eq({"dgc_cfg_pkg vs +config= field ", name}, pkg_value, parsed);
  endfunction

  function automatic void expect_enum(string cpp_name, longint unsigned sv_value);
    longint unsigned cpp_value;
    if (c_dpi_pkg_check_cpp_enum(cpp_name, cpp_value) != 0) begin
      $fatal(1, "C++ enum %s: %s", cpp_name, c_dpi_pkg_check_last_error());
    end
    expect_eq({"SV encoding vs C++ ", cpp_name}, sv_value, cpp_value);
  endfunction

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
    expect_field("cache_lines_per_agent", dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
    expect_field("directory_line_entries", dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
    expect_field("directory_region_entries", dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES);
    expect_field("read_grant", dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
    expect_field("seed", dgc_cfg_pkg::CFG_SEED);
    expect_eq("READ_GRANT_EXCLUSIVE", READ_GRANT_EXCLUSIVE, dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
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
    expect_eq("AGENTS", AGENTS, 2);
    expect_eq("AGENT_W", AGENT_W, 1);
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
    expect_eq("DUAL_MODE", DUAL_MODE, dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_DUAL);
    expect_eq("REGION_TABLE_ENTRIES", REGION_TABLE_ENTRIES,
              DUAL_MODE ? dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES : 0);
    expect_eq("$bits(region_presence_t)", $bits(region_presence_t),
              DUAL_MODE ? dgc_cfg_pkg::CFG_REGION_LINES : 1);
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

    // 4. Struct widths, by hand: op 3, agent 1, id 32, address 32, scope 1,
    //    last_line 1, line data 512, seq 32, size 32, word 64.
    expect_eq("$bits(req_t)", $bits(req_t), 3 + 1 + 32 + 32 + 512 + 1);  // 581
    expect_eq("$bits(grant_t)", $bits(grant_t), 3 + 1 + 32 + 1 + 32 + 512);  // 581
    expect_eq("$bits(probe_t)", $bits(probe_t), 3 + 1 + 32 + 1 + 32);  // 69
    expect_eq("$bits(presp_t)", $bits(presp_t), 3 + 1 + 32 + 1 + 1 + 32 + 512);  // 582
    expect_eq("$bits(commit_t)", $bits(commit_t), 1 + 32 + 32);  // 65
    expect_eq("$bits(commit_ack_t)", $bits(commit_ack_t), 1 + 32 + 32);  // 65
    expect_eq("$bits(mem_req_t)", $bits(mem_req_t), 3 + 1 + 32 + 32 + 512);  // 580
    expect_eq("$bits(mem_resp_t)", $bits(mem_resp_t), 3 + 1 + 32 + 32 + 512);  // 580
    expect_eq("$bits(op_req_t)", $bits(op_req_t), 32 + 3 + 32 + 32 + 64);  // 163
    expect_eq("$bits(op_done_t)", $bits(op_done_t), 32 + 64);  // 96

    $display("pkg_check: req %0d, grant %0d, probe %0d, presp %0d, commit %0d, commit_ack %0d bits",
             $bits(req_t), $bits(grant_t), $bits(probe_t), $bits(presp_t), $bits(commit_t),
             $bits(commit_ack_t));
    $display("pkg_check: mem_req %0d, mem_resp %0d, op_req %0d, op_done %0d bits",
             $bits(mem_req_t), $bits(mem_resp_t), $bits(op_req_t), $bits(op_done_t));
    if (errors != 0) $fatal(1, "pkg_check: %0d mismatches", errors);
    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
