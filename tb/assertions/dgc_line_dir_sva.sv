// Directory-side protocol assertions, bound into dgc_line_dir
// (dgc_line_binds.sv). The DPI comparison checks stable state at each record's
// completion; these check what happens between completions (decision 0003
// section 5, plan stage 3). Every failure is $fatal. Messages print $sampled
// values: an action block runs after the clock edge.
//
// - ready/valid stability on every directory channel (dgc_chan_sva);
// - at most one cache drives req.valid (global serialization, 0003 section 4);
// - one active transaction: a request is accepted only when none is active;
// - every dependent message echoes the active key {requester, id}; probe
//   responses come from the probed cache and name it as responder;
// - scope is LINE on grants, probes and probe responses; addresses aligned;
// - fields a message doesn't use are zero (0003 section 1);
// - one probe at a time per target, no unsolicited probe response, and one
//   ProbeDone per probe before a grant;
// - one memory operation outstanding, answered with the matching opcode and
//   line, and no grant or ReleaseAck while a memory acknowledgment is pending;
// - no dropped dirty payload: each accepted ProbeData or PutM is written to
//   memory with the same line and data before the next payload, grant or
//   ReleaseAck;
// - MemRead reads the active transaction's line;
// - the proposed entry is published exactly at Commit acceptance: the entry
//   doesn't change from MemRead until then, and equals the proposal after.
module dgc_line_dir_sva
  import dgc_pkg::*;
(
  input logic              clk,
  input logic              rst,
  input logic [AGENTS-1:0] req_valid,
  input logic [AGENTS-1:0] req_ready,
  input req_t              req[AGENTS],
  input logic [AGENTS-1:0] grant_valid,
  input logic [AGENTS-1:0] grant_ready,
  input grant_t            grant[AGENTS],
  input logic [AGENTS-1:0] probe_valid,
  input logic [AGENTS-1:0] probe_ready,
  input probe_t            probe[AGENTS],
  input logic [AGENTS-1:0] presp_valid,
  input logic [AGENTS-1:0] presp_ready,
  input presp_t            presp[AGENTS],
  input logic [AGENTS-1:0] commit_valid,
  input logic [AGENTS-1:0] commit_ready,
  input commit_t           commit[AGENTS],
  input logic [AGENTS-1:0] cack_valid,
  input logic [AGENTS-1:0] cack_ready,
  input commit_ack_t       cack[AGENTS],
  input logic              mem_req_valid,
  input logic              mem_req_ready,
  input mem_req_t          mem_req,
  input logic              mem_resp_valid,
  input logic              mem_resp_ready,
  input mem_resp_t         mem_resp,
  // The active transaction and its directory entry (bound from tx and the
  // arrays).
  input logic              tx_valid,
  input agent_t            tx_requester,
  input id_t               tx_id,
  input addr_t             tx_line,
  input dir_state_e        tx_new_state,
  input logic [AGENTS-1:0] tx_new_mask,
  input dir_state_e        entry_state,
  input logic [AGENTS-1:0] entry_mask
);
  function automatic logic aligned(addr_t a);
    return (a & addr_t'(LINE_BYTES - 1)) == '0;
  endfunction

  // ---- Tracking ----
  logic [AGENTS-1:0] probe_pend;  // probe accepted, its ProbeDone not yet
  logic mem_pend;                 // memory request accepted, response not yet
  mem_op_e mem_op;                // that request's opcode and line
  addr_t mem_line;
  logic wb_pend;                  // dirty payload accepted, MemWrite not yet
  addr_t wb_line;
  line_data_t wb_data;
  logic await_commit;             // MemRead accepted, Commit not yet

  always_ff @(posedge clk) begin
    if (rst) begin
      probe_pend <= '0;
      mem_pend <= 1'b0;
      mem_op <= MEM_READ;
      mem_line <= '0;
      wb_pend <= 1'b0;
      wb_line <= '0;
      wb_data <= '0;
      await_commit <= 1'b0;
    end else begin
      for (int a = 0; a < AGENTS; a++) begin
        if (probe_valid[a] && probe_ready[a]) probe_pend[a] <= 1'b1;
        if (presp_valid[a] && presp_ready[a] && presp[a].op == PROBE_DONE) probe_pend[a] <= 1'b0;
        if (presp_valid[a] && presp_ready[a] && presp[a].op == PROBE_DATA) begin
          wb_pend <= 1'b1;
          wb_line <= presp[a].addr;
          wb_data <= presp[a].data;
        end
        if (req_valid[a] && req_ready[a] && req[a].op == PUT_M) begin
          wb_pend <= 1'b1;
          wb_line <= req[a].line;
          wb_data <= req[a].data;
        end
      end
      if (mem_req_valid && mem_req_ready) begin
        mem_pend <= 1'b1;
        mem_op <= mem_req.op;
        mem_line <= mem_req.line;
        if (mem_req.op == MEM_WRITE) wb_pend <= 1'b0;
        if (mem_req.op == MEM_READ) await_commit <= 1'b1;
      end
      if (mem_resp_valid && mem_resp_ready) mem_pend <= 1'b0;
      if (|(commit_valid & commit_ready)) await_commit <= 1'b0;
    end
  end

  default clocking @(posedge clk); endclocking
  default disable iff (rst);

  // ---- Channels ----
  for (genvar a = 0; a < AGENTS; a++) begin : g_agent
    dgc_chan_sva #(.W($bits(req_t)), .NAME("req")) u_req (
      .clk, .rst, .valid(req_valid[a]), .ready(req_ready[a]), .payload(req[a]));
    dgc_chan_sva #(.W($bits(grant_t)), .NAME("grant")) u_grant (
      .clk, .rst, .valid(grant_valid[a]), .ready(grant_ready[a]), .payload(grant[a]));
    dgc_chan_sva #(.W($bits(probe_t)), .NAME("probe")) u_probe (
      .clk, .rst, .valid(probe_valid[a]), .ready(probe_ready[a]), .payload(probe[a]));
    dgc_chan_sva #(.W($bits(presp_t)), .NAME("probe_resp")) u_presp (
      .clk, .rst, .valid(presp_valid[a]), .ready(presp_ready[a]), .payload(presp[a]));
    dgc_chan_sva #(.W($bits(commit_t)), .NAME("commit")) u_commit (
      .clk, .rst, .valid(commit_valid[a]), .ready(commit_ready[a]), .payload(commit[a]));
    dgc_chan_sva #(.W($bits(commit_ack_t)), .NAME("commit_ack")) u_cack (
      .clk, .rst, .valid(cack_valid[a]), .ready(cack_ready[a]), .payload(cack[a]));

    a_req_fields: assert property (req_valid[a] |->
        req[a].requester == agent_t'(a) && aligned(req[a].line) && (req[a].op == PUT_M || req[a].data == '0))
      else $fatal(1, "req from cache %0d: op %0d requester %0d line 0x%h, data must be 0 unless PutM", a,
                  $sampled(req[a].op), $sampled(req[a].requester), $sampled(req[a].line));
    a_probe_key: assert property (probe_valid[a] |->
        tx_valid && probe[a].requester == tx_requester && probe[a].id == tx_id &&
        probe[a].scope == SCOPE_LINE && aligned(probe[a].base))
      else $fatal(1, "probe to cache %0d: key %0d:%0d, active %0d:%0d, base 0x%h", a,
                  $sampled(probe[a].requester), $sampled(probe[a].id), $sampled(tx_requester),
                  $sampled(tx_id), $sampled(probe[a].base));
    a_probe_once: assert property (probe_valid[a] |-> !probe_pend[a])
      else $fatal(1, "second probe to cache %0d before its ProbeDone", a);
    a_presp_solicited: assert property (presp_valid[a] |-> probe_pend[a])
      else $fatal(1, "probe response from cache %0d without a probe", a);
    a_presp_key: assert property (presp_valid[a] && presp_ready[a] |->
        presp[a].requester == tx_requester && presp[a].id == tx_id && presp[a].responder == agent_t'(a) &&
        presp[a].scope == SCOPE_LINE && aligned(presp[a].addr) &&
        (presp[a].op == PROBE_DATA || presp[a].data == '0))
      else $fatal(1, "probe response from cache %0d: op %0d key %0d:%0d responder %0d, active %0d:%0d", a,
                  $sampled(presp[a].op), $sampled(presp[a].requester), $sampled(presp[a].id),
                  $sampled(presp[a].responder), $sampled(tx_requester), $sampled(tx_id));
    a_presp_one_payload: assert property (presp_valid[a] && presp_ready[a] |-> !wb_pend && !mem_pend)
      else $fatal(1, "probe response accepted from cache %0d while a memory write is pending", a);
    a_grant_key: assert property (grant_valid[a] |->
        tx_valid && agent_t'(a) == tx_requester && grant[a].requester == tx_requester &&
        grant[a].id == tx_id && grant[a].line == tx_line && grant[a].scope == SCOPE_LINE &&
        (grant[a].op != RELEASE_ACK || grant[a].data == '0))
      else $fatal(1, "grant to cache %0d: op %0d key %0d:%0d line 0x%h, active %0d:%0d line 0x%h", a,
                  $sampled(grant[a].op), $sampled(grant[a].requester), $sampled(grant[a].id),
                  $sampled(grant[a].line), $sampled(tx_requester), $sampled(tx_id), $sampled(tx_line));
    a_commit_key: assert property (commit_valid[a] && commit_ready[a] |->
        agent_t'(a) == tx_requester && commit[a].requester == tx_requester && commit[a].id == tx_id &&
        commit[a].line == tx_line)
      else $fatal(1, "Commit from cache %0d: key %0d:%0d line 0x%h, active %0d:%0d line 0x%h", a,
                  $sampled(commit[a].requester), $sampled(commit[a].id), $sampled(commit[a].line),
                  $sampled(tx_requester), $sampled(tx_id), $sampled(tx_line));
    a_cack_key: assert property (cack_valid[a] |->
        agent_t'(a) == tx_requester && cack[a].requester == tx_requester && cack[a].id == tx_id &&
        cack[a].line == tx_line)
      else $fatal(1, "CommitAck to cache %0d: key %0d:%0d line 0x%h, active %0d:%0d line 0x%h", a,
                  $sampled(cack[a].requester), $sampled(cack[a].id), $sampled(cack[a].line),
                  $sampled(tx_requester), $sampled(tx_id), $sampled(tx_line));
  end

  dgc_chan_sva #(.W($bits(mem_req_t)), .NAME("mem_req")) u_mem_req (
    .clk, .rst, .valid(mem_req_valid), .ready(mem_req_ready), .payload(mem_req));
  dgc_chan_sva #(.W($bits(mem_resp_t)), .NAME("mem_resp")) u_mem_resp (
    .clk, .rst, .valid(mem_resp_valid), .ready(mem_resp_ready), .payload(mem_resp));

  // ---- Transactions ----
  a_one_requester: assert property ($onehot0(req_valid))
    else $fatal(1, "two caches drive req.valid at once: %b", $sampled(req_valid));
  a_one_transaction: assert property (|(req_valid & req_ready) |-> !tx_valid)
    else $fatal(1, "request accepted while transaction %0d:%0d is active", $sampled(tx_requester),
                $sampled(tx_id));
  a_grant_after_probes: assert property (|grant_valid |-> probe_pend == '0 && !mem_pend && !wb_pend)
    else $fatal(1, "grant/ReleaseAck with probes %b, memory %0d or a writeback %0d pending",
                $sampled(probe_pend), $sampled(mem_pend), $sampled(wb_pend));
  // Protocol: "On Commit acceptance the directory publishes the new stable
  // state". The entry is final once MemRead is accepted (probes, writebacks
  // and allocation are done), so it must not change until Commit, and must
  // equal the proposal right after.
  a_publish_not_early: assert property (await_commit && !(|(commit_valid & commit_ready)) |=>
      $stable(entry_state) && $stable(entry_mask))
    else $fatal(1, "directory entry for 0x%h changed before Commit", $sampled(tx_line));
  a_publish_at_commit: assert property (|(commit_valid & commit_ready) |=>
      entry_state == $past(tx_new_state) && entry_mask == $past(tx_new_mask))
    else $fatal(1, "directory entry for 0x%h not published at Commit: state %0d mask %b", $sampled(tx_line),
                $sampled(entry_state), $sampled(entry_mask));

  // ---- Memory ----
  a_one_mem_op: assert property (mem_req_valid |-> !mem_pend)
    else $fatal(1, "second memory request while one is outstanding");
  a_mem_key: assert property (mem_req_valid |->
      tx_valid && mem_req.requester == tx_requester && mem_req.id == tx_id && aligned(mem_req.line) &&
      (mem_req.op == MEM_WRITE || mem_req.data == '0))
    else $fatal(1, "memory request op %0d key %0d:%0d line 0x%h, active %0d:%0d", $sampled(mem_req.op),
                $sampled(mem_req.requester), $sampled(mem_req.id), $sampled(mem_req.line),
                $sampled(tx_requester), $sampled(tx_id));
  a_mem_write_payload: assert property (mem_req_valid && mem_req.op == MEM_WRITE |->
      wb_pend && mem_req.line == wb_line && mem_req.data == wb_data)
    else $fatal(1, "MemWrite 0x%h does not carry the accepted dirty payload (line 0x%h)",
                $sampled(mem_req.line), $sampled(wb_line));
  a_mem_read_line: assert property (mem_req_valid && mem_req.op == MEM_READ |-> mem_req.line == tx_line && !wb_pend)
    else $fatal(1, "MemRead 0x%h, active line 0x%h, writeback pending %0d", $sampled(mem_req.line),
                $sampled(tx_line), $sampled(wb_pend));
  a_mem_resp_match: assert property (mem_resp_valid |->
      mem_pend && mem_resp.requester == tx_requester && mem_resp.id == tx_id && mem_resp.line == mem_line &&
      mem_resp.op == (mem_op == MEM_WRITE ? MEM_ACK : MEM_DATA) &&
      (mem_resp.op == MEM_DATA || mem_resp.data == '0))
    else $fatal(1, "memory response op %0d key %0d:%0d line 0x%h does not answer op %0d line 0x%h",
                $sampled(mem_resp.op), $sampled(mem_resp.requester), $sampled(mem_resp.id),
                $sampled(mem_resp.line), $sampled(mem_op), $sampled(mem_line));
endmodule
