// Line-mode DUT: the directory, AGENTS private caches and the counters
// (decision 0003, plan stage 3). Memory is outside, behind mem_req/mem_resp,
// and each cache takes trace operations on op_req and answers on op_done.
module dgc_line_top
  import dgc_pkg::*;
(
  input  logic              clk,
  input  logic              rst,
  input  logic [AGENTS-1:0] op_req_valid,
  output logic [AGENTS-1:0] op_req_ready,
  input  op_req_t           op_req[AGENTS],
  output logic [AGENTS-1:0] op_done_valid,
  input  logic [AGENTS-1:0] op_done_ready,
  output op_done_t          op_done[AGENTS],
  output logic              mem_req_valid,
  input  logic              mem_req_ready,
  output mem_req_t          mem_req,
  input  logic              mem_resp_valid,
  output logic              mem_resp_ready,
  input  mem_resp_t         mem_resp
);
  initial
    if (dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_LINE)
      $fatal(1, "dgc_line_top implements mode: line only; the config says %s", dgc_cfg_pkg::CFG_MODE.name());

  // dgc_pkg and the controllers narrow 64-bit config values to int. A value
  // that doesn't fit would silently shrink a width (for example line_bytes
  // 2^30 makes DATA_W 0), so stop at elaboration instead.
  if (64'(LINE_BYTES) != dgc_cfg_pkg::CFG_LINE_BYTES ||
      64'(DATA_W) != 64'(8) * dgc_cfg_pkg::CFG_LINE_BYTES ||
      dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT > 64'(32'h7FFF_FFFF) ||
      dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES > 64'(32'h7FFF_FFFF)) begin : g_width_check
    $fatal(1, "config line_bytes, cache_lines_per_agent or directory_line_entries too large for the RTL widths");
  end

  logic [AGENTS-1:0] req_valid, req_ready, grant_valid, grant_ready, probe_valid, probe_ready;
  logic [AGENTS-1:0] presp_valid, presp_ready, commit_valid, commit_ready, cack_valid, cack_ready;
  req_t req[AGENTS];
  grant_t grant[AGENTS];
  probe_t probe[AGENTS];
  presp_t presp[AGENTS];
  commit_t commit[AGENTS];
  commit_ack_t cack[AGENTS];
  cache_ev_t cache_ev[AGENTS];
  dir_ev_t dir_ev;

  dgc_line_dir u_dir (
    .clk, .rst,
    .req_valid, .req_ready, .req,
    .grant_valid, .grant_ready, .grant,
    .probe_valid, .probe_ready, .probe,
    .presp_valid, .presp_ready, .presp,
    .commit_valid, .commit_ready, .commit,
    .cack_valid, .cack_ready, .cack,
    .mem_req_valid, .mem_req_ready, .mem_req,
    .mem_resp_valid, .mem_resp_ready, .mem_resp,
    .ev(dir_ev)
  );

  for (genvar a = 0; a < AGENTS; a++) begin : g_cache
    dgc_line_cache #(.AGENT_ID(a)) u_cache (
      .clk, .rst,
      .op_req_valid(op_req_valid[a]), .op_req_ready(op_req_ready[a]), .op_req(op_req[a]),
      .op_done_valid(op_done_valid[a]), .op_done_ready(op_done_ready[a]), .op_done(op_done[a]),
      .req_valid(req_valid[a]), .req_ready(req_ready[a]), .req(req[a]),
      .grant_valid(grant_valid[a]), .grant_ready(grant_ready[a]), .grant(grant[a]),
      .probe_valid(probe_valid[a]), .probe_ready(probe_ready[a]), .probe(probe[a]),
      .presp_valid(presp_valid[a]), .presp_ready(presp_ready[a]), .presp(presp[a]),
      .commit_valid(commit_valid[a]), .commit_ready(commit_ready[a]), .commit(commit[a]),
      .cack_valid(cack_valid[a]), .cack_ready(cack_ready[a]), .cack(cack[a]),
      .ev(cache_ev[a])
    );
  end

  dgc_line_counters u_cnt (.clk, .rst, .cache_ev, .dir_ev);

endmodule
