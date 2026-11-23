// Line/region/dual DUT: the directory, AGENTS private caches and the counters,
// which also observe the directory's channels and the caches' FwdData outputs.
// FwdData goes from cache to cache: each cache's output is routed to the cache
// its requester field names. One transaction is active and only its one M
// holder can forward, so at most one output is valid and a mux suffices.
// Memory is outside, behind mem_req/mem_resp, and each cache takes trace
// operations on op_req and answers on op_done. Each cache has its role's size
// (cache_lines_of). In dual mode the cache is the line-mode cache: every probe
// and grant is LINE scope. With sectored region entries every grant and demand
// probe is LINE scope too; only a replacement probe covers the region.
module dgc_line_top
  import dgc_pkg::*;
(
  input  logic                   clk_i,
  input  logic                   rst_ni,
  input  logic      [AGENTS-1:0] op_req_valid_i,
  output logic      [AGENTS-1:0] op_req_ready_o,
  input  op_req_t                op_req_i        [AGENTS],
  output logic      [AGENTS-1:0] op_done_valid_o,
  input  logic      [AGENTS-1:0] op_done_ready_i,
  output op_done_t               op_done_o       [AGENTS],
  output logic                   mem_req_valid_o,
  input  logic                   mem_req_ready_i,
  output mem_req_t               mem_req_o,
  input  logic                   mem_resp_valid_i,
  output logic                   mem_resp_ready_o,
  input  mem_resp_t              mem_resp_i
);
`ifndef SYNTHESIS
  initial begin
    if (dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_LINE &&
        dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_REGION &&
        dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_DUAL) begin
      $fatal(1, "dgc_line_top implements line, region and dual modes; the config says %s",
             dgc_cfg_pkg::CFG_MODE.name());
    end
  end
`endif

  // dgc_pkg and the controllers narrow 64-bit config values to int. A value
  // that doesn't fit would silently shrink a width (for example line_bytes
  // 2^30 makes DATA_W 0), so stop at elaboration instead.
  if (64'(LINE_BYTES) != dgc_cfg_pkg::CFG_LINE_BYTES ||
      64'(DATA_W) != 64'(8) * dgc_cfg_pkg::CFG_LINE_BYTES ||
      MAX_CACHE_LINES > 64'(32'h7FFF_FFFF) ||
      DIRECTORY_ENTRIES > 64'(32'h7FFF_FFFF) ||
      REGION_TABLE_ENTRIES > 64'(32'h7FFF_FFFF)) begin : g_width_check
    $fatal(1, "config line_bytes or a slot count is too large for the RTL widths");
  end
  // The configuration allows 2 to 16 agents; the DPI also passes agent masks as
  // a 32-bit unsigned int.
  if (AGENTS < 2 || AGENTS > 16) begin : g_agent_check
    $fatal(1, "config agent_count %0d is outside the RTL's 2 to 16", dgc_cfg_pkg::CFG_AGENT_COUNT);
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

  // fwd: each cache's FwdData output (holder side). fwd_in: each cache's
  // FwdData input (requester side). A holder's ready is its requester's.
  // Comparing the requester field with each agent, instead of indexing by it,
  // keeps an unused agent ID (a count that is not a power of two) from reading
  // out of range.
  logic [AGENTS-1:0] fwd_valid, fwd_ready, fwd_in_valid, fwd_in_ready;
  fwd_t fwd[AGENTS];
  fwd_t fwd_in[AGENTS];
  always_comb begin
    fwd_ready = '0;
    fwd_in_valid = '0;
    for (int a = 0; a < AGENTS; a++) begin
      fwd_in[a] = '0;
    end
    for (int h = 0; h < AGENTS; h++) begin
      for (int a = 0; a < AGENTS; a++) begin
        if (fwd[h].requester == agent_t'(a)) begin
          fwd_ready[h] = fwd_in_ready[a];
          if (fwd_valid[h]) begin
            fwd_in_valid[a] = 1'b1;
            fwd_in[a] = fwd[h];
          end
        end
      end
    end
  end

  dgc_line_dir u_dir (
    .clk_i,
    .rst_ni,
    .req_valid_i   (req_valid),
    .req_ready_o   (req_ready),
    .req_i         (req),
    .grant_valid_o (grant_valid),
    .grant_ready_i (grant_ready),
    .grant_o       (grant),
    .probe_valid_o (probe_valid),
    .probe_ready_i (probe_ready),
    .probe_o       (probe),
    .presp_valid_i (presp_valid),
    .presp_ready_o (presp_ready),
    .presp_i       (presp),
    .commit_valid_i(commit_valid),
    .commit_ready_o(commit_ready),
    .commit_i      (commit),
    .cack_valid_o  (cack_valid),
    .cack_ready_i  (cack_ready),
    .cack_o        (cack),
    .mem_req_valid_o,
    .mem_req_ready_i,
    .mem_req_o,
    .mem_resp_valid_i,
    .mem_resp_ready_o,
    .mem_resp_i,
    .ev_o          (dir_ev)
  );

  for (genvar a = 0; a < AGENTS; a++) begin : g_cache
    dgc_line_cache #(
      .AgentId (a),
      .NumSlots(int'(cache_lines_of(a)))
    ) u_cache (
      .clk_i,
      .rst_ni,
      .op_req_valid_i (op_req_valid_i[a]),
      .op_req_ready_o (op_req_ready_o[a]),
      .op_req_i       (op_req_i[a]),
      .op_done_valid_o(op_done_valid_o[a]),
      .op_done_ready_i(op_done_ready_i[a]),
      .op_done_o      (op_done_o[a]),
      .req_valid_o    (req_valid[a]),
      .req_ready_i    (req_ready[a]),
      .req_o          (req[a]),
      .grant_valid_i  (grant_valid[a]),
      .grant_ready_o  (grant_ready[a]),
      .grant_i        (grant[a]),
      .probe_valid_i  (probe_valid[a]),
      .probe_ready_o  (probe_ready[a]),
      .probe_i        (probe[a]),
      .presp_valid_o  (presp_valid[a]),
      .presp_ready_i  (presp_ready[a]),
      .presp_o        (presp[a]),
      .fwd_valid_o    (fwd_valid[a]),
      .fwd_ready_i    (fwd_ready[a]),
      .fwd_o          (fwd[a]),
      .fwd_in_valid_i (fwd_in_valid[a]),
      .fwd_in_ready_o (fwd_in_ready[a]),
      .fwd_in_i       (fwd_in[a]),
      .commit_valid_o (commit_valid[a]),
      .commit_ready_i (commit_ready[a]),
      .commit_o       (commit[a]),
      .cack_valid_i   (cack_valid[a]),
      .cack_ready_o   (cack_ready[a]),
      .cack_i         (cack[a]),
      .ev_o           (cache_ev[a])
    );
  end

  dgc_line_counters u_cnt (
    .clk_i,
    .rst_ni,
    .cache_ev_i      (cache_ev),
    .dir_ev_i        (dir_ev),
    .req_valid_i     (req_valid),
    .req_ready_i     (req_ready),
    .req_i           (req),
    .grant_valid_i   (grant_valid),
    .grant_ready_i   (grant_ready),
    .grant_i         (grant),
    .probe_valid_i   (probe_valid),
    .probe_ready_i   (probe_ready),
    .probe_i         (probe),
    .presp_valid_i   (presp_valid),
    .presp_ready_i   (presp_ready),
    .presp_i         (presp),
    .fwd_valid_i     (fwd_valid),
    .fwd_ready_i     (fwd_ready),
    .commit_valid_i  (commit_valid),
    .commit_ready_i  (commit_ready),
    .cack_valid_i    (cack_valid),
    .cack_ready_i    (cack_ready),
    .mem_req_valid_i (mem_req_valid_o),
    .mem_req_ready_i,
    .mem_req_i       (mem_req_o),
    .mem_resp_valid_i,
    .mem_resp_ready_i(mem_resp_ready_o),
    .mem_resp_i
  );

`ifndef SYNTHESIS
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // The route above is a mux, not an arbiter: it relies on one forwarder.
  OneForward_A: assert property (@(posedge clk_i) disable iff (!rst_ni) $onehot0(fwd_valid))
    else $fatal(1, "two caches send FwdData at once: %b", $sampled(fwd_valid));
  for (genvar h = 0; h < AGENTS; h++) begin : g_fwd_check
    ForwardToOther_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        fwd_valid[h] |-> fwd[h].requester != agent_t'(h) && int'(fwd[h].requester) < AGENTS)
      else $fatal(1, "cache %0d sends FwdData to cache %0d", h, $sampled(fwd[h].requester));
  end
  // verilog_format: on
`endif

endmodule
