// Cache-side protocol assertions, bound into each dgc_line_cache
// (dgc_line_binds.sv). The protocol channels are also checked on the
// directory side; this adds what only the cache knows. Every failure is $fatal.
//
// - ready/valid stability on op_req and op_done;
// - transaction IDs: 0, 1, 2, ... per cache, one per request (+1 each), and
//   never past 2^32-1;
// - one request at a time: a Put waits for its ReleaseAck, a Get for its
//   CommitAck;
// - grants, ReleaseAcks and CommitAcks echo the cache's own outstanding key
//   and line; a GetM gets GrantM; Commit names the granted request;
// - probe responses echo the accepted probe's key, name this cache, and use
//   the probe's line;
// - op_done answers the accepted operation, one operation at a time, and
//   only after any CommitAck.
// Messages print $sampled values: an action block runs after the clock edge.
module dgc_line_cache_sva
  import dgc_pkg::*;
#(
  parameter int AGENT_ID = 0
) (
  input logic        clk,
  input logic        rst,
  input logic        op_req_valid,
  input logic        op_req_ready,
  input op_req_t     op_req,
  input logic        op_done_valid,
  input logic        op_done_ready,
  input op_done_t    op_done,
  input logic        req_valid,
  input logic        req_ready,
  input req_t        req,
  input logic        grant_valid,
  input logic        grant_ready,
  input grant_t      grant,
  input logic        probe_valid,
  input logic        probe_ready,
  input probe_t      probe,
  input logic        presp_valid,
  input logic        presp_ready,
  input presp_t      presp,
  input logic        commit_valid,
  input logic        commit_ready,
  input commit_t     commit,
  input logic        cack_valid,
  input logic        cack_ready,
  input commit_ack_t cack
);
  localparam agent_t ME = agent_t'(AGENT_ID);

  // ---- Tracking ----
  longint unsigned exp_id;  // next ID; 64 bits to see a wrap
  logic out_req;            // request accepted, ReleaseAck or CommitAck not yet
  logic granted;            // GetS/GetM granted, Commit not yet accepted
  req_t last_req;
  logic probe_active;       // probe accepted, ProbeDone not yet
  probe_t probe_q;
  logic op_active;
  op_req_t op_q;

  always_ff @(posedge clk) begin
    if (rst) begin
      exp_id <= 0;
      out_req <= 1'b0;
      granted <= 1'b0;
      last_req <= '0;
      probe_active <= 1'b0;
      probe_q <= '0;
      op_active <= 1'b0;
      op_q <= '0;
    end else begin
      if (req_valid && req_ready) begin
        exp_id <= exp_id + 1;
        out_req <= 1'b1;
        last_req <= req;
      end
      if (grant_valid && grant_ready) begin
        if (grant.op == RELEASE_ACK) out_req <= 1'b0;
        else granted <= 1'b1;
      end
      if (commit_valid && commit_ready) granted <= 1'b0;
      if (cack_valid && cack_ready) out_req <= 1'b0;
      if (probe_valid && probe_ready) begin
        probe_active <= 1'b1;
        probe_q <= probe;
      end
      if (presp_valid && presp_ready && presp.op == PROBE_DONE) probe_active <= 1'b0;
      if (op_req_valid && op_req_ready) begin
        op_active <= 1'b1;
        op_q <= op_req;
      end
      if (op_done_valid && op_done_ready) op_active <= 1'b0;
    end
  end

  default clocking @(posedge clk); endclocking
  default disable iff (rst);

  dgc_chan_sva #(.W($bits(op_req_t)), .NAME("op_req")) u_op_req (
    .clk, .rst, .valid(op_req_valid), .ready(op_req_ready), .payload(op_req));
  dgc_chan_sva #(.W($bits(op_done_t)), .NAME("op_done")) u_op_done (
    .clk, .rst, .valid(op_done_valid), .ready(op_done_ready), .payload(op_done));

  a_req_id: assert property (req_valid |-> req.requester == ME && req.id == exp_id[ID_W-1:0] &&
                                           exp_id <= 64'hFFFF_FFFF)
    else $fatal(1, "cache %0d: request ID %0d, expected %0d", AGENT_ID, $sampled(req.id), $sampled(exp_id));
  a_one_request: assert property (req_valid |-> !out_req)
    else $fatal(1, "cache %0d: second request while %0d is outstanding", AGENT_ID, $sampled(last_req.id));
  a_grant_match: assert property (grant_valid && grant_ready |->
      out_req && !granted && grant.requester == ME && grant.id == last_req.id && grant.line == last_req.line &&
      ((last_req.op == PUT_S || last_req.op == PUT_M) ? grant.op == RELEASE_ACK
                                                      : (grant.op == GRANT_S || grant.op == GRANT_M)) &&
      (last_req.op != GET_M || grant.op == GRANT_M))
    else $fatal(1, "cache %0d: grant op %0d key %0d:%0d line 0x%h does not answer request %0d (op %0d line 0x%h)",
                AGENT_ID, $sampled(grant.op), $sampled(grant.requester), $sampled(grant.id),
                $sampled(grant.line), $sampled(last_req.id), $sampled(last_req.op), $sampled(last_req.line));
  a_commit_match: assert property (commit_valid |->
      granted && commit.requester == ME && commit.id == last_req.id && commit.line == last_req.line)
    else $fatal(1, "cache %0d: Commit without a matching grant", AGENT_ID);
  a_cack_match: assert property (cack_valid && cack_ready |->
      out_req && !granted && cack.requester == ME && cack.id == last_req.id && cack.line == last_req.line)
    else $fatal(1, "cache %0d: CommitAck does not match request %0d", AGENT_ID, $sampled(last_req.id));
  a_presp_match: assert property (presp_valid |->
      probe_active && presp.requester == probe_q.requester && presp.id == probe_q.id &&
      presp.responder == ME && presp.addr == probe_q.base)
    else $fatal(1, "cache %0d: probe response does not answer the accepted probe", AGENT_ID);
  a_one_op: assert property (op_req_valid && op_req_ready |-> !op_active)
    else $fatal(1, "cache %0d: second operation accepted before op_done", AGENT_ID);
  // A miss completes only after CommitAck (protocol: "The agent reports
  // completion after CommitAck").
  a_op_done_match: assert property (op_done_valid |-> op_active && op_done.seq == op_q.seq && !out_req)
    else $fatal(1, "cache %0d: op_done seq %0d, active seq %0d, request outstanding %0d", AGENT_ID,
                $sampled(op_done.seq), $sampled(op_q.seq), $sampled(out_req));
endmodule
