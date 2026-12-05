// Synthesis top for one cache: agent 0, a CPU cache of the configured size. The
// flow elaborates its top without parameter overrides, so this wrapper sets
// dgc_line_cache's parameters.
module dgc_line_cache_syn
  import dgc_pkg::*;
(
  input  logic        clk_i,
  input  logic        rst_ni,
  input  logic        op_req_valid_i,
  output logic        op_req_ready_o,
  input  op_req_t     op_req_i,
  output logic        op_done_valid_o,
  input  logic        op_done_ready_i,
  output op_done_t    op_done_o,
  output logic        req_valid_o,
  input  logic        req_ready_i,
  output req_t        req_o,
  input  logic        grant_valid_i,
  output logic        grant_ready_o,
  input  grant_t      grant_i,
  input  logic        probe_valid_i,
  output logic        probe_ready_o,
  input  probe_t      probe_i,
  output logic        presp_valid_o,
  input  logic        presp_ready_i,
  output presp_t      presp_o,
  output logic        fwd_valid_o,
  input  logic        fwd_ready_i,
  output fwd_t        fwd_o,
  input  logic        fwd_in_valid_i,
  output logic        fwd_in_ready_o,
  input  fwd_t        fwd_in_i,
  output logic        commit_valid_o,
  input  logic        commit_ready_i,
  output commit_t     commit_o,
  input  logic        cack_valid_i,
  output logic        cack_ready_o,
  input  commit_ack_t cack_i,
  output logic        mem_req_valid_o,
  input  logic        mem_req_ready_i,
  output mem_req_t    mem_req_o,
  input  logic        mem_resp_valid_i,
  output logic        mem_resp_ready_o,
  input  mem_resp_t   mem_resp_i,
  output cache_ev_t   ev_o,
  output logic        silent_evict_o
);
  dgc_line_cache #(
    .AgentId (0),
    .NumSlots(int'(dgc_cfg_pkg::CFG_CPU_CACHE_LINES))
  ) u_cache (
    .*
  );
endmodule
