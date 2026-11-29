// Cache-side protocol assertions, bound into each dgc_line_cache
// (dgc_line_binds.sv). The protocol channels are also checked on the
// directory side; this adds what only the cache knows. Every failure is $fatal.
//
// Every port is an input. Ports keep the name of the RTL signal they observe,
// _o included, because the bind connects them with .* (DV guide "Bind
// Statements"), so a renamed RTL port fails at compile time.
//
// - ready/valid stability on op_req, op_done and the FwdData output;
// - transaction IDs: 0, 1, 2, ... per cache, one per request or bypass
//   MemRead (+1 each), and never past 2^32-1;
// - owner bypass and region buffer fills: ready/valid stability on the memory
//   request; a MemRead
//   only for the active operation's line, with no request outstanding, one at a
//   time and without data; its MemData echoes it;
// - one request at a time: a Put waits for its ReleaseAck, a Get for its
//   CommitAck;
// - grants, ReleaseAcks and CommitAcks echo the cache's own outstanding key
//   and line; a GetM or Upgrade gets GrantM, with data only for a GetS or
//   GetM; Commit names the granted request;
// - a GetS or GetM is answered once, by the directory's grant or by a holder's
//   FwdData, which echoes the request and is dirty exactly for a GetM;
// - probe responses echo the accepted probe's key, name this cache, and use
//   the accepted scope, with dirty lines returned in address order;
// - as a holder: FwdData only for a probe that asks for a forward, at most
//   once, naming the probe's key and target line, and never stalled; then the
//   same line as ProbeData for a ProbeS and no ProbeData for it for a ProbeI;
//   ProbeDone's forwarded bit says whether FwdData was sent;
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
  input logic        fwd_valid_o,
  input logic        fwd_ready_i,
  input fwd_t        fwd_o,
  input logic        fwd_in_valid_i,
  input logic        fwd_in_ready_o,
  input fwd_t        fwd_in_i,
  input logic        commit_valid_o,
  input logic        commit_ready_i,
  input commit_t     commit_o,
  input logic        cack_valid_i,
  input logic        cack_ready_o,
  input commit_ack_t cack_i,
  input logic        mem_req_valid_o,
  input logic        mem_req_ready_i,
  input mem_req_t    mem_req_o,
  input logic        mem_resp_valid_i,
  input logic        mem_resp_ready_o,
  input mem_resp_t   mem_resp_i
  // verilog_lint: waive-stop port-name-suffix
);
  localparam agent_t Me = agent_t'(AgentId);

  // ---- Tracking ----
  id_t exp_id_q;              // next ID
  logic out_req_q;            // request accepted, ReleaseAck or CommitAck not yet
  logic granted_q;            // GetS/GetM granted or forwarded to, Commit not yet accepted
  logic answered_q;           // GetS/GetM granted or forwarded to, CommitAck not yet
  req_t last_req_q;
  logic probe_active_q;       // probe accepted, ProbeDone not yet
  probe_t probe_q;
  logic data_seen_q;
  addr_t last_data_q;
  logic fwd_sent_q;           // this probe's FwdData accepted, ProbeDone not yet
  logic fwd_data_sent_q;      // then the same line's ProbeData accepted
  logic op_active_q;
  op_req_t op_q;
  logic mem_pend_q;           // bypass MemRead accepted, MemData not yet
  mem_req_t last_mem_q;

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      exp_id_q <= '0;
      out_req_q <= 1'b0;
      granted_q <= 1'b0;
      answered_q <= 1'b0;
      last_req_q <= '0;
      probe_active_q <= 1'b0;
      probe_q <= '0;
      data_seen_q <= 1'b0;
      last_data_q <= '0;
      fwd_sent_q <= 1'b0;
      fwd_data_sent_q <= 1'b0;
      op_active_q <= 1'b0;
      op_q <= '0;
      mem_pend_q <= 1'b0;
      last_mem_q <= '0;
    end else begin
      if (req_valid_o && req_ready_i) begin
        exp_id_q <= exp_id_q + 1'b1;
        out_req_q <= 1'b1;
        last_req_q <= req_o;
      end
      if (mem_req_valid_o && mem_req_ready_i) begin
        exp_id_q <= exp_id_q + 1'b1;
        mem_pend_q <= 1'b1;
        last_mem_q <= mem_req_o;
      end
      if (mem_resp_valid_i && mem_resp_ready_o) begin
        mem_pend_q <= 1'b0;
      end
      if (grant_valid_i && grant_ready_o) begin
        if (grant_i.op == RELEASE_ACK) begin
          out_req_q <= 1'b0;
        end else begin
          granted_q <= 1'b1;
          answered_q <= 1'b1;
        end
      end
      if (fwd_in_valid_i && fwd_in_ready_o) begin
        granted_q <= 1'b1;
        answered_q <= 1'b1;
      end
      if (commit_valid_o && commit_ready_i) begin
        granted_q <= 1'b0;
      end
      if (cack_valid_i && cack_ready_o) begin
        out_req_q <= 1'b0;
        answered_q <= 1'b0;
      end
      if (probe_valid_i && probe_ready_o) begin
        probe_active_q <= 1'b1;
        probe_q <= probe_i;
        data_seen_q <= 1'b0;
      end
      if (presp_valid_o && presp_ready_i && presp_o.op == PROBE_DATA) begin
        data_seen_q <= 1'b1;
        last_data_q <= presp_o.addr;
        if (fwd_sent_q && presp_o.addr == probe_q.addr) begin
          fwd_data_sent_q <= 1'b1;
        end
      end
      if (fwd_valid_o && fwd_ready_i) begin
        fwd_sent_q <= 1'b1;
      end
      if (presp_valid_o && presp_ready_i && presp_o.op == PROBE_DONE) begin
        probe_active_q <= 1'b0;
        fwd_sent_q <= 1'b0;
        fwd_data_sent_q <= 1'b0;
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

  // The scope base of the accepted probe, derived from its address.
  addr_t base;
  assign base = probe_base(probe_q.addr, probe_q.scope);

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
  dgc_chan_sva #(
    .Width($bits(fwd_t)),
    .Name ("fwd")
  ) u_fwd (
    .clk_i,
    .rst_ni,
    .valid_i  (fwd_valid_o),
    .ready_i  (fwd_ready_i),
    .payload_i(fwd_o)
  );

  dgc_chan_sva #(
    .Width($bits(mem_req_t)),
    .Name ("cache mem_req")
  ) u_mem_req (
    .clk_i,
    .rst_ni,
    .valid_i  (mem_req_valid_o),
    .ready_i  (mem_req_ready_i),
    .payload_i(mem_req_o)
  );

  ReqId_A: assert property (req_valid_o || mem_req_valid_o |->
      (req_valid_o ? req_o.requester == Me && req_o.id == exp_id_q :
                     mem_req_o.requester == Me && mem_req_o.id == exp_id_q))
    else $fatal(1, "cache %0d: request ID %0d or MemRead ID %0d, expected %0d", AgentId,
                $sampled(req_o.id), $sampled(mem_req_o.id), $sampled(exp_id_q));
  // A bypass fill reads the active operation's line, in place of a directory
  // request: none outstanding, and one memory read at a time.
  MemReadMatch_A: assert property (mem_req_valid_o |->
      BYPASS_TABLE && !req_valid_o && !out_req_q && !mem_pend_q && op_active_q &&
      mem_req_o.op == MEM_READ && mem_req_o.line == (op_q.addr & ~addr_t'(LINE_BYTES - 1)) &&
      mem_req_o.data == '0)
    else $fatal(1, "cache %0d: MemRead op %0d line 0x%h for operation 0x%h, request pending %0d",
                AgentId, $sampled(mem_req_o.op), $sampled(mem_req_o.line), $sampled(op_q.addr),
                $sampled(out_req_q));
  MemDataMatch_A: assert property (mem_resp_valid_i |->
      mem_pend_q && mem_resp_i.op == MEM_DATA && mem_resp_i.requester == Me &&
      mem_resp_i.id == last_mem_q.id && mem_resp_i.line == last_mem_q.line)
    else $fatal(1, "cache %0d: memory response op %0d key %0d:%0d line 0x%h, MemRead %0d 0x%h",
                AgentId, $sampled(mem_resp_i.op), $sampled(mem_resp_i.requester),
                $sampled(mem_resp_i.id), $sampled(mem_resp_i.line), $sampled(last_mem_q.id),
                $sampled(last_mem_q.line));
  OneRequest_A: assert property (req_valid_o |-> !out_req_q)
    else $fatal(1, "cache %0d: second request while %0d is outstanding", AgentId,
                $sampled(last_req_q.id));
  GrantMatch_A: assert property (grant_valid_i && grant_ready_o |->
      out_req_q && !granted_q && grant_i.requester == Me && grant_i.id == last_req_q.id &&
      grant_i.line == last_req_q.line &&
      ((last_req_q.op == PUT_S || last_req_q.op == PUT_M) ? grant_i.op == RELEASE_ACK
                                                          : (grant_i.op == GRANT_S ||
                                                             grant_i.op == GRANT_M)) &&
      ((last_req_q.op != GET_M && last_req_q.op != UPGRADE) || grant_i.op == GRANT_M) &&
      grant_i.has_data == (last_req_q.op == GET_S || last_req_q.op == GET_M))
    else $fatal(1, "cache %0d: grant op %0d data %0d key %0d:%0d 0x%h, request %0d op %0d 0x%h",
                AgentId, $sampled(grant_i.op), $sampled(grant_i.has_data),
                $sampled(grant_i.requester), $sampled(grant_i.id), $sampled(grant_i.line),
                $sampled(last_req_q.id), $sampled(last_req_q.op), $sampled(last_req_q.line));
  // FwdData counts as the grant.
  CommitMatch_A: assert property (commit_valid_o |->
      granted_q && commit_o.requester == Me && commit_o.id == last_req_q.id &&
      commit_o.line == last_req_q.line)
    else $fatal(1, "cache %0d: Commit without a matching grant or FwdData", AgentId);
  // Protocol: "A requester waiting for a grant accepts either the directory's
  // grant or a holder's FwdData; exactly one arrives."
  OneGrantSource_A: assert property (
      fwd_in_valid_i || (grant_valid_i && grant_i.op != RELEASE_ACK) |->
      !(fwd_in_valid_i && grant_valid_i) && !answered_q)
    else $fatal(1, "cache %0d: grant %0d and FwdData %0d for a request already answered %0d",
                AgentId, $sampled(grant_valid_i), $sampled(fwd_in_valid_i), $sampled(answered_q));
  // FwdData arrives only as the answer to this cache's outstanding GetS or
  // GetM, never a release: its key and line, and dirty exactly for a GetM.
  FwdInMatch_A: assert property (fwd_in_valid_i |->
      out_req_q && !granted_q && (last_req_q.op == GET_S || last_req_q.op == GET_M) &&
      fwd_in_i.requester == Me && fwd_in_i.id == last_req_q.id &&
      fwd_in_i.line == last_req_q.line && fwd_in_i.dirty == (last_req_q.op == GET_M))
    else $fatal(1, "cache %0d: FwdData key %0d:%0d line 0x%h dirty %0d, request %0d op %0d 0x%h",
                AgentId, $sampled(fwd_in_i.requester), $sampled(fwd_in_i.id),
                $sampled(fwd_in_i.line), $sampled(fwd_in_i.dirty), $sampled(last_req_q.id),
                $sampled(last_req_q.op), $sampled(last_req_q.line));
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
        in_scope(presp_o.addr, base, probe_q.scope)) :
       (presp_o.op == PROBE_DONE && presp_o.addr == base && presp_o.data == '0)))
    else $fatal(1, "cache %0d: probe response does not answer the accepted probe", AgentId);
  // As a holder: FwdData only for a probe that asks for a forward, once,
  // carrying the probe's key and target line, dirty exactly for a ProbeI.
  FwdMatch_A: assert property (fwd_valid_o |->
      probe_active_q && probe_q.forward && !fwd_sent_q &&
      fwd_o.requester == probe_q.requester && fwd_o.id == probe_q.id && fwd_o.responder == Me &&
      fwd_o.line == probe_q.addr && fwd_o.dirty == (probe_q.op == PROBE_I))
    else $fatal(1, "cache %0d: FwdData key %0d:%0d line 0x%h dirty %0d does not answer its probe",
                AgentId, $sampled(fwd_o.requester), $sampled(fwd_o.id), $sampled(fwd_o.line),
                $sampled(fwd_o.dirty));
  // The requester is always ready while it awaits its grant, so a holder never
  // waits on it: the only wait that could close a cycle with the directory's.
  FwdNeverStalls_A: assert property (fwd_valid_o |-> fwd_ready_i)
    else $fatal(1, "cache %0d: FwdData to cache %0d stalled", AgentId, $sampled(fwd_o.requester));
  ForwardedBit_A: assert property (presp_valid_o |->
      presp_o.forwarded == (presp_o.op == PROBE_DONE && fwd_sent_q))
    else $fatal(1, "cache %0d: forwarded bit %0d on op %0d, FwdData sent %0d", AgentId,
                $sampled(presp_o.forwarded), $sampled(presp_o.op), $sampled(fwd_sent_q));
  // The target line's ProbeData comes only after its FwdData and only for a
  // ProbeS, whose ProbeDone must wait for it: S copies need memory current.
  FwdThenData_A: assert property (presp_valid_o |->
      ((presp_o.op == PROBE_DATA && probe_q.forward && presp_o.addr == probe_q.addr) ?
       (fwd_sent_q && !fwd_data_sent_q && probe_q.op == PROBE_S) :
       (presp_o.op != PROBE_DONE || !fwd_sent_q ||
        fwd_data_sent_q == (probe_q.op == PROBE_S))))
    else $fatal(1, "cache %0d: probe op %0d forwarded 0x%h, then response op %0d for 0x%h", AgentId,
                $sampled(probe_q.op), $sampled(probe_q.addr), $sampled(presp_o.op),
                $sampled(presp_o.addr));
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
      op_active_q && op_done_o.seq == op_q.seq && !out_req_q && !mem_pend_q)
    else $fatal(1, "cache %0d: op_done seq %0d, active seq %0d, request outstanding %0d", AgentId,
                $sampled(op_done_o.seq), $sampled(op_q.seq), $sampled(out_req_q));
endmodule
