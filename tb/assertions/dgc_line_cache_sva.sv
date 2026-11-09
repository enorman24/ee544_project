// Cache-side protocol assertions, bound into each dgc_line_cache
// (dgc_line_binds.sv). The protocol channels are also checked on the
// directory side; this adds what only the cache knows. Every failure is $fatal.
//
// Every port is an input. Ports keep the name of the RTL signal they observe,
// _o included, because the bind connects them with .* (DV guide "Bind
// Statements"), so a renamed RTL port fails at compile time.
//
// - ready/valid stability on op_req and op_done;
// - transaction IDs: 0, 1, 2, ... per cache, one per request (+1 each), and
//   never past 2^32-1;
// - one request at a time: a Put waits for its ReleaseAck, a Get for its
//   CommitAck;
// - grants, ReleaseAcks and CommitAcks echo the cache's own outstanding key
//   and line; a GetM gets GrantM; Commit names the granted request;
// - probe responses echo the accepted probe's key, name this cache, and use
//   the accepted scope, with dirty lines returned in address order;
// - op_done answers the accepted operation, one operation at a time, and
//   only after any CommitAck.
// Messages print $sampled values: an action block runs after the clock edge.
module dgc_line_cache_sva
  import dgc_pkg::*;
#(
  parameter int AgentId = 0
) (
  // verilog_lint: waive-start port-name-suffix (inputs named after RTL outputs; see above)
  input logic        clk_i,
  input logic        rst_ni,
  input logic        op_req_valid_i,
  input logic        op_req_ready_o,
  input op_req_t     op_req_i,
  input logic        op_done_valid_o,
  input logic        op_done_ready_i,
  input op_done_t    op_done_o,
  input logic        req_valid_o,
  input logic        req_ready_i,
  input req_t        req_o,
  input logic        grant_valid_i,
  input logic        grant_ready_o,
  input grant_t      grant_i,
  input logic        probe_valid_i,
  input logic        probe_ready_o,
  input probe_t      probe_i,
  input logic        presp_valid_o,
  input logic        presp_ready_i,
  input presp_t      presp_o,
  input logic        commit_valid_o,
  input logic        commit_ready_i,
  input commit_t     commit_o,
  input logic        cack_valid_i,
  input logic        cack_ready_o,
  input commit_ack_t cack_i
  // verilog_lint: waive-stop port-name-suffix
);
  localparam agent_t Me = agent_t'(AgentId);

  // ---- Tracking ----
  id_t exp_id_q;              // next ID
  logic out_req_q;            // request accepted, ReleaseAck or CommitAck not yet
  logic granted_q;            // GetS/GetM granted, Commit not yet accepted
  req_t last_req_q;
  logic probe_active_q;       // probe accepted, ProbeDone not yet
  probe_t probe_q;
  logic data_seen_q;
  addr_t last_data_q;
  logic op_active_q;
  op_req_t op_q;

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      exp_id_q <= '0;
      out_req_q <= 1'b0;
      granted_q <= 1'b0;
      last_req_q <= '0;
      probe_active_q <= 1'b0;
      probe_q <= '0;
      data_seen_q <= 1'b0;
      last_data_q <= '0;
      op_active_q <= 1'b0;
      op_q <= '0;
    end else begin
      if (req_valid_o && req_ready_i) begin
        exp_id_q <= exp_id_q + 1'b1;
        out_req_q <= 1'b1;
        last_req_q <= req_o;
      end
      if (grant_valid_i && grant_ready_o) begin
        if (grant_i.op == RELEASE_ACK) begin
          out_req_q <= 1'b0;
        end else begin
          granted_q <= 1'b1;
        end
      end
      if (commit_valid_o && commit_ready_i) begin
        granted_q <= 1'b0;
      end
      if (cack_valid_i && cack_ready_o) begin
        out_req_q <= 1'b0;
      end
      if (probe_valid_i && probe_ready_o) begin
        probe_active_q <= 1'b1;
        probe_q <= probe_i;
        data_seen_q <= 1'b0;
      end
      if (presp_valid_o && presp_ready_i && presp_o.op == PROBE_DATA) begin
        data_seen_q <= 1'b1;
        last_data_q <= presp_o.addr;
      end
      if (presp_valid_o && presp_ready_i && presp_o.op == PROBE_DONE) begin
        probe_active_q <= 1'b0;
      end
      if (op_req_valid_i && op_req_ready_o) begin
        op_active_q <= 1'b1;
        op_q <= op_req_i;
      end
      if (op_done_valid_o && op_done_ready_i) begin
        op_active_q <= 1'b0;
      end
    end
  end

  default clocking @(posedge clk_i); endclocking
  default disable iff (!rst_ni);

  dgc_chan_sva #(
    .Width($bits(op_req_t)),
    .Name ("op_req")
  ) u_op_req (
    .clk_i,
    .rst_ni,
    .valid_i  (op_req_valid_i),
    .ready_i  (op_req_ready_o),
    .payload_i(op_req_i)
  );
  dgc_chan_sva #(
    .Width($bits(op_done_t)),
    .Name ("op_done")
  ) u_op_done (
    .clk_i,
    .rst_ni,
    .valid_i  (op_done_valid_o),
    .ready_i  (op_done_ready_i),
    .payload_i(op_done_o)
  );

  ReqId_A: assert property (req_valid_o |->
      req_o.requester == Me && req_o.id == exp_id_q)
    else $fatal(1, "cache %0d: request ID %0d, expected %0d", AgentId, $sampled(req_o.id),
                $sampled(exp_id_q));
  OneRequest_A: assert property (req_valid_o |-> !out_req_q)
    else $fatal(1, "cache %0d: second request while %0d is outstanding", AgentId,
                $sampled(last_req_q.id));
  GrantMatch_A: assert property (grant_valid_i && grant_ready_o |->
      out_req_q && !granted_q && grant_i.requester == Me && grant_i.id == last_req_q.id &&
      grant_i.line == last_req_q.line &&
      ((last_req_q.op == PUT_S || last_req_q.op == PUT_M) ? grant_i.op == RELEASE_ACK
                                                          : (grant_i.op == GRANT_S ||
                                                             grant_i.op == GRANT_M)) &&
      (last_req_q.op != GET_M || grant_i.op == GRANT_M))
    else $fatal(1, "cache %0d: grant op %0d key %0d:%0d line 0x%h, request %0d op %0d line 0x%h",
                AgentId, $sampled(grant_i.op), $sampled(grant_i.requester), $sampled(grant_i.id),
                $sampled(grant_i.line), $sampled(last_req_q.id), $sampled(last_req_q.op),
                $sampled(last_req_q.line));
  CommitMatch_A: assert property (commit_valid_o |->
      granted_q && commit_o.requester == Me && commit_o.id == last_req_q.id &&
      commit_o.line == last_req_q.line)
    else $fatal(1, "cache %0d: Commit without a matching grant", AgentId);
  CackMatch_A: assert property (cack_valid_i && cack_ready_o |->
      out_req_q && !granted_q && cack_i.requester == Me && cack_i.id == last_req_q.id &&
      cack_i.line == last_req_q.line)
    else $fatal(1, "cache %0d: CommitAck does not match request %0d", AgentId,
                $sampled(last_req_q.id));
  PrespMatch_A: assert property (presp_valid_o |->
      probe_active_q && presp_o.requester == probe_q.requester && presp_o.id == probe_q.id &&
      presp_o.responder == Me && presp_o.scope == probe_q.scope &&
      ((presp_o.op == PROBE_DATA) ?
       ((presp_o.addr & addr_t'(LINE_BYTES - 1)) == '0 &&
        in_scope(presp_o.addr, probe_q.base, probe_q.scope)) :
       (presp_o.op == PROBE_DONE && presp_o.addr == probe_q.base && presp_o.data == '0)))
    else $fatal(1, "cache %0d: probe response does not answer the accepted probe", AgentId);
  OneProbe_A: assert property (probe_valid_i && probe_ready_o |-> !probe_active_q)
    else $fatal(1, "cache %0d: accepted a probe before completing its predecessor", AgentId);
  DataOrder_A: assert property (presp_valid_o && presp_ready_i && presp_o.op == PROBE_DATA |->
      !data_seen_q || presp_o.addr > last_data_q)
    else $fatal(1, "cache %0d: dirty probe lines are not in increasing address order", AgentId);
  OneOp_A: assert property (op_req_valid_i && op_req_ready_o |-> !op_active_q)
    else $fatal(1, "cache %0d: second operation accepted before op_done", AgentId);
  // A miss completes only after CommitAck (protocol: "The agent reports
  // completion after CommitAck").
  OpDoneMatch_A: assert property (op_done_valid_o |->
      op_active_q && op_done_o.seq == op_q.seq && !out_req_q)
    else $fatal(1, "cache %0d: op_done seq %0d, active seq %0d, request outstanding %0d", AgentId,
                $sampled(op_done_o.seq), $sampled(op_q.seq), $sampled(out_req_q));
endmodule
