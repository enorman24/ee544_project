// Directory-side protocol assertions, bound into dgc_line_dir
// (dgc_line_binds.sv). The DPI comparison checks stable state at each record's
// completion; these check what happens between completions. Every failure is
// $fatal. Messages print $sampled values: an action block runs after the clock
// edge.
//
// Every port is an input. Ports keep the name of the RTL signal they observe,
// _o included, because the bind connects them with .* (DV guide "Bind
// Statements"), so a renamed RTL port fails at compile time.
//
// - ready/valid stability on every directory channel (dgc_chan_sva);
// - at most one cache drives req.valid (global serialization);
// - one active transaction: a request is accepted only when none is active;
// - every dependent message echoes the active key {requester, id}; probe
//   responses come from the probed cache and name it as responder;
// - configured scope on grants, probes and responses (a replacement probe
//   covers the victim's unit, the region in region mode, and an owner bypass
//   sweep its region); a sweep mask only on a sweep; addresses aligned;
// - a demand probe carries the target line and, with dirty_transfer: forward,
//   the forward bit; a replacement probe carries its unit base and never the
//   bit;
// - a forwarded ProbeDone answers a probe that asked for a forward, and the
//   transaction then sends no MemRead and no grant;
// - fields a message doesn't use are zero; a grant carries data except a
//   ReleaseAck and the GrantM that answers an Upgrade, which is sent only
//   with upgrade_grant: permission;
// - one probe at a time per target, no unsolicited probe response, and a
//   grant only after every probe of the transaction is sent and answered and
//   any victim is replaced;
// - within one probe group (same transaction key, replacement flag and base),
//   probes go to strictly increasing agent IDs;
// - Commit is accepted only after every probe, ProbeDone, dirty payload and
//   memory acknowledgment of the transaction;
// - one memory operation outstanding, answered with the matching opcode and
//   line, and no grant or ReleaseAck while a memory acknowledgment is pending;
// - no dropped dirty payload: each accepted ProbeData or PutM is written to
//   memory with the same line and data before the next payload, grant or
//   ReleaseAck;
// - MemRead reads the active transaction's line;
// - the proposed line entry is published exactly at Commit acceptance: the entry
//   doesn't change from the end of the demand's probes and writebacks until
//   then, and equals the proposal after; in dual mode the transaction's region
//   entry keeps its presence bits until Commit. The directory's own checker
//   covers every entry from the demand's acceptance (DemandEntryStable_A).
module dgc_line_dir_sva
  import dgc_pkg::*;
(
  // verilog_lint: waive-start port-name-suffix (inputs named after RTL outputs; see above)
  input logic              clk_i,
  input logic              rst_ni,
  input logic [AGENTS-1:0] req_valid_i,
  input logic [AGENTS-1:0] req_ready_o,
  input req_t              req_i[AGENTS],
  input logic [AGENTS-1:0] grant_valid_o,
  input logic [AGENTS-1:0] grant_ready_i,
  input grant_t            grant_o[AGENTS],
  input logic [AGENTS-1:0] probe_valid_o,
  input logic [AGENTS-1:0] probe_ready_i,
  input probe_t            probe_o[AGENTS],
  input logic [AGENTS-1:0] presp_valid_i,
  input logic [AGENTS-1:0] presp_ready_o,
  input presp_t            presp_i[AGENTS],
  input logic [AGENTS-1:0] commit_valid_i,
  input logic [AGENTS-1:0] commit_ready_o,
  input commit_t           commit_i[AGENTS],
  input logic [AGENTS-1:0] cack_valid_o,
  input logic [AGENTS-1:0] cack_ready_i,
  input commit_ack_t       cack_o[AGENTS],
  input logic              mem_req_valid_o,
  input logic              mem_req_ready_i,
  input mem_req_t          mem_req_o,
  input logic              mem_resp_valid_i,
  input logic              mem_resp_ready_o,
  input mem_resp_t         mem_resp_i,
  // The active transaction and its directory entry (bound from tx_q and the
  // arrays). A region-routed transaction (dual mode) has no line entry.
  input logic              tx_valid_i,
  input agent_t            tx_requester_i,
  input id_t               tx_id_i,
  input addr_t             tx_line_i,
  input req_op_e           tx_op_i,
  input logic              tx_region_routed_i,
  input logic              tx_replacement_i,
  // The owner bypass's sweep: a granted or revoked region victim's REGION ProbeI.
  input logic              tx_sweep_i,
  input logic [AGENTS-1:0] tx_probe_todo_i,
  input dir_state_e        tx_new_state_i,
  input logic [AGENTS-1:0] tx_new_mask_i,
  input dir_state_e        entry_state_i,
  input logic [AGENTS-1:0] entry_mask_i,
  // The transaction's region entry in dual mode (tx_q.region_slot): its presence
  // bits now and next cycle, whether a split's target is present at its owner,
  // and whether a region victim's slot is being reused for the new entry.
  input logic              tx_transfer_i,
  input logic              region_victim_done_i,
  input region_presence_t  region_presence_i,
  input region_presence_t  region_presence_next_i
  // verilog_lint: waive-stop port-name-suffix
);
  function automatic logic aligned(addr_t a);
    return (a & addr_t'(LINE_BYTES - 1)) == '0;
  endfunction

  // ---- Tracking ----
  logic [AGENTS-1:0] probe_pend_q;  // probe accepted, its ProbeDone not yet
  probe_t accepted_probe_q[AGENTS];
  logic [AGENTS-1:0] data_seen_q;
  addr_t last_data_q[AGENTS];
  logic mem_pend_q;                 // memory request accepted, response not yet
  mem_op_e mem_op_q;                // that request's opcode and line
  addr_t mem_line_q;
  logic wb_pend_q;                  // dirty payload accepted, MemWrite not yet
  addr_t wb_line_q;
  line_data_t wb_data_q;
  logic await_commit_q;             // the demand's proposal is final, Commit not yet
  logic committed_q;                // the transaction's Commit was accepted
  logic forwarded_q;                // the transaction's ProbeDone had the forwarded bit
  logic last_probe_valid_q;         // the last accepted probe, its target and replacement flag
  probe_t last_probe_q;
  agent_t last_probe_agent_q;
  logic last_probe_replacement_q;

  // The scope base of each cache's accepted probe, derived from its address.
  addr_t accepted_base[AGENTS];
  always_comb begin
    for (int a = 0; a < AGENTS; a++) begin
      accepted_base[a] = probe_base(accepted_probe_q[a].addr, accepted_probe_q[a].scope);
    end
  end

  // The demand's proposed entry is final: its victim, probes and writebacks
  // are done, whether a MemRead and grant, a grant without data (an Upgrade)
  // or a holder's FwdData follows. An idle transaction is all zeros, which
  // reads as GetS, so valid matters; so does committed_q, or this would hold
  // again while CommitAck is sent.
  logic final_now, commit_hs;
  always_comb begin
    commit_hs = |(commit_valid_i & commit_ready_o);
    final_now = tx_valid_i && (tx_op_i == GET_S || tx_op_i == GET_M || tx_op_i == UPGRADE) &&
                !tx_replacement_i && tx_probe_todo_i == '0 && probe_pend_q == '0 && !wb_pend_q &&
                !(mem_pend_q && mem_op_q == MEM_WRITE) && !committed_q;
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      probe_pend_q <= '0;
      data_seen_q <= '0;
      for (int a = 0; a < AGENTS; a++) begin
        accepted_probe_q[a] <= '0;
        last_data_q[a] <= '0;
      end
      mem_pend_q <= 1'b0;
      mem_op_q <= MEM_READ;
      mem_line_q <= '0;
      wb_pend_q <= 1'b0;
      wb_line_q <= '0;
      wb_data_q <= '0;
      await_commit_q <= 1'b0;
      committed_q <= 1'b0;
      forwarded_q <= 1'b0;
      last_probe_valid_q <= 1'b0;
      last_probe_q <= '0;
      last_probe_agent_q <= '0;
      last_probe_replacement_q <= 1'b0;
    end else begin
      for (int a = 0; a < AGENTS; a++) begin
        if (probe_valid_o[a] && probe_ready_i[a]) begin
          probe_pend_q[a] <= 1'b1;
          accepted_probe_q[a] <= probe_o[a];
          data_seen_q[a] <= 1'b0;
          last_probe_valid_q <= 1'b1;
          last_probe_q <= probe_o[a];
          last_probe_agent_q <= agent_t'(a);
          last_probe_replacement_q <= tx_replacement_i;
        end
        if (presp_valid_i[a] && presp_ready_o[a] && presp_i[a].op == PROBE_DONE) begin
          probe_pend_q[a] <= 1'b0;
          if (presp_i[a].forwarded) begin
            forwarded_q <= 1'b1;
          end
        end
        if (presp_valid_i[a] && presp_ready_o[a] && presp_i[a].op == PROBE_DATA) begin
          data_seen_q[a] <= 1'b1;
          last_data_q[a] <= presp_i[a].addr;
          wb_pend_q <= 1'b1;
          wb_line_q <= presp_i[a].addr;
          wb_data_q <= presp_i[a].data;
        end
        if (req_valid_i[a] && req_ready_o[a]) begin
          committed_q <= 1'b0;
          forwarded_q <= 1'b0;
          if (req_i[a].op == PUT_M) begin
            wb_pend_q <= 1'b1;
            wb_line_q <= req_i[a].line;
            wb_data_q <= req_i[a].data;
          end
        end
      end
      if (mem_req_valid_o && mem_req_ready_i) begin
        mem_pend_q <= 1'b1;
        mem_op_q <= mem_req_o.op;
        mem_line_q <= mem_req_o.line;
        if (mem_req_o.op == MEM_WRITE) begin
          wb_pend_q <= 1'b0;
        end
      end
      if (mem_resp_valid_i && mem_resp_ready_o) begin
        mem_pend_q <= 1'b0;
      end
      if (final_now) begin
        await_commit_q <= 1'b1;
      end
      if (commit_hs) begin
        await_commit_q <= 1'b0;
        committed_q <= 1'b1;
      end
    end
  end

  default clocking @(posedge clk_i); endclocking
  default disable iff (!rst_ni);

  // ---- Channels ----
  for (genvar a = 0; a < AGENTS; a++) begin : g_agent
    dgc_chan_sva #(
      .Width($bits(req_t)),
      .Name ("req")
    ) u_req (
      .clk_i,
      .rst_ni,
      .valid_i  (req_valid_i[a]),
      .ready_i  (req_ready_o[a]),
      .payload_i(req_i[a])
    );
    dgc_chan_sva #(
      .Width($bits(grant_t)),
      .Name ("grant")
    ) u_grant (
      .clk_i,
      .rst_ni,
      .valid_i  (grant_valid_o[a]),
      .ready_i  (grant_ready_i[a]),
      .payload_i(grant_o[a])
    );
    dgc_chan_sva #(
      .Width($bits(probe_t)),
      .Name ("probe")
    ) u_probe (
      .clk_i,
      .rst_ni,
      .valid_i  (probe_valid_o[a]),
      .ready_i  (probe_ready_i[a]),
      .payload_i(probe_o[a])
    );
    dgc_chan_sva #(
      .Width($bits(presp_t)),
      .Name ("probe_resp")
    ) u_presp (
      .clk_i,
      .rst_ni,
      .valid_i  (presp_valid_i[a]),
      .ready_i  (presp_ready_o[a]),
      .payload_i(presp_i[a])
    );
    dgc_chan_sva #(
      .Width($bits(commit_t)),
      .Name ("commit")
    ) u_commit (
      .clk_i,
      .rst_ni,
      .valid_i  (commit_valid_i[a]),
      .ready_i  (commit_ready_o[a]),
      .payload_i(commit_i[a])
    );
    dgc_chan_sva #(
      .Width($bits(commit_ack_t)),
      .Name ("commit_ack")
    ) u_cack (
      .clk_i,
      .rst_ni,
      .valid_i  (cack_valid_o[a]),
      .ready_i  (cack_ready_i[a]),
      .payload_i(cack_o[a])
    );

    ReqFields_A: assert property (req_valid_i[a] |->
        req_i[a].requester == agent_t'(a) && aligned(req_i[a].line) &&
        (req_i[a].op == PUT_M || req_i[a].data == '0) &&
        (req_i[a].op != UPGRADE || UPGRADE_PERMISSION) &&
        ((req_i[a].op == GET_S || req_i[a].op == GET_M || req_i[a].op == UPGRADE) ?
         !req_i[a].last_line : (REGION_MODE || OWNER_BYPASS || req_i[a].last_line)) &&
        (!req_i[a].held || (NON_INCLUSIVE && req_i[a].op == GET_M)))
      else $fatal(1, "req from cache %0d: op %0d requester %0d line 0x%h, nonzero data needs PutM",
                  a, $sampled(req_i[a].op), $sampled(req_i[a].requester), $sampled(req_i[a].line));
    ProbeKey_A: assert property (probe_valid_o[a] |->
        tx_valid_i && probe_o[a].requester == tx_requester_i && probe_o[a].id == tx_id_i &&
        probe_o[a].scope == (tx_sweep_i ? SCOPE_REGION :
                             tx_replacement_i ? REPLACEMENT_SCOPE : TRACKING_SCOPE) &&
        aligned(probe_o[a].addr) && (tx_sweep_i || probe_o[a].sweep_mask == '0) &&
        (!probe_o[a].search || (NON_INCLUSIVE && !tx_replacement_i)))
      else $fatal(1, "probe to cache %0d: key %0d:%0d, active %0d:%0d, address 0x%h", a,
                  $sampled(probe_o[a].requester), $sampled(probe_o[a].id),
                  $sampled(tx_requester_i), $sampled(tx_id_i), $sampled(probe_o[a].addr));
    // A demand probe names the target line and asks for a forward when the
    // configuration forwards. A replacement probe names its victim's unit base
    // and never asks: its scope cannot cover the demand's target.
    ProbeForward_A: assert property (probe_valid_o[a] |->
        probe_o[a].forward == (DIRTY_TRANSFER_FORWARD && !tx_replacement_i) &&
        (tx_replacement_i ? unit_of(probe_o[a].addr) == probe_o[a].addr :
                            probe_o[a].addr == tx_line_i))
      else $fatal(1, "probe to cache %0d: address 0x%h forward %0d, replacement %0d target 0x%h", a,
                  $sampled(probe_o[a].addr), $sampled(probe_o[a].forward),
                  $sampled(tx_replacement_i), $sampled(tx_line_i));
    ProbeOnce_A: assert property (probe_valid_o[a] |-> !probe_pend_q[a])
      else $fatal(1, "second probe to cache %0d before its ProbeDone", a);
    // Protocol: a replaced entry's holders, then the demand's targets, each in
    // agent-ID order. A dual region victim probes its owner once per line, so
    // the base separates those groups.
    ProbeOrder_A: assert property (probe_valid_o[a] && last_probe_valid_q &&
        probe_o[a].requester == last_probe_q.requester && probe_o[a].id == last_probe_q.id &&
        tx_replacement_i == last_probe_replacement_q &&
        probe_base(probe_o[a].addr, probe_o[a].scope) ==
            probe_base(last_probe_q.addr, last_probe_q.scope) |->
        agent_t'(a) > last_probe_agent_q)
      else $fatal(1, "probe to cache %0d after cache %0d in one probe group (address 0x%h)", a,
                  $sampled(last_probe_agent_q), $sampled(probe_o[a].addr));
    PrespSolicited_A: assert property (presp_valid_i[a] |-> probe_pend_q[a])
      else $fatal(1, "probe response from cache %0d without a probe", a);
    PrespKey_A: assert property (presp_valid_i[a] && presp_ready_o[a] |->
        presp_i[a].requester == tx_requester_i && presp_i[a].id == tx_id_i &&
        presp_i[a].responder == agent_t'(a) && presp_i[a].scope == accepted_probe_q[a].scope &&
        aligned(presp_i[a].addr) &&
        ((presp_i[a].op == PROBE_DATA) ?
         (in_scope(presp_i[a].addr, accepted_base[a], accepted_probe_q[a].scope) &&
          (!data_seen_q[a] || presp_i[a].addr > last_data_q[a])) :
         (presp_i[a].op == PROBE_DONE && presp_i[a].addr == accepted_base[a] &&
          presp_i[a].data == '0)) &&
        (!presp_i[a].held || (presp_i[a].op == PROBE_DONE && accepted_probe_q[a].search)))
      else $fatal(1, "probe resp from cache %0d: op %0d key %0d:%0d responder %0d, active %0d:%0d",
                  a, $sampled(presp_i[a].op), $sampled(presp_i[a].requester),
                  $sampled(presp_i[a].id), $sampled(presp_i[a].responder),
                  $sampled(tx_requester_i), $sampled(tx_id_i));
    PrespOnePayload_A: assert property (presp_valid_i[a] && presp_ready_o[a] |->
        !wb_pend_q && !mem_pend_q)
      else $fatal(1, "probe response accepted from cache %0d while a memory write is pending", a);
    // Only ProbeDone carries the forwarded bit, and only for a probe that
    // asked for a forward.
    ForwardedDone_A: assert property (presp_valid_i[a] && presp_ready_o[a] &&
        presp_i[a].forwarded |-> presp_i[a].op == PROBE_DONE && accepted_probe_q[a].forward)
      else $fatal(1, "probe response from cache %0d: forwarded bit on op %0d, probe forward %0d", a,
                  $sampled(presp_i[a].op), $sampled(accepted_probe_q[a].forward));
    GrantKey_A: assert property (grant_valid_o[a] |->
        tx_valid_i && agent_t'(a) == tx_requester_i && grant_o[a].requester == tx_requester_i &&
        grant_o[a].id == tx_id_i && grant_o[a].line == tx_line_i &&
        grant_o[a].scope == TRACKING_SCOPE &&
        (grant_o[a].op != RELEASE_ACK || grant_o[a].data == '0))
      else $fatal(1, "grant to cache %0d: op %0d key %0d:%0d line 0x%h, active %0d:%0d line 0x%h",
                  a, $sampled(grant_o[a].op), $sampled(grant_o[a].requester),
                  $sampled(grant_o[a].id), $sampled(grant_o[a].line),
                  $sampled(tx_requester_i), $sampled(tx_id_i), $sampled(tx_line_i));
    // An Upgrade's requester keeps its own S copy, so its GrantM has no data.
    GrantData_A: assert property (grant_valid_o[a] |->
        grant_o[a].has_data == (grant_o[a].op != RELEASE_ACK && tx_op_i != UPGRADE) &&
        (grant_o[a].has_data || grant_o[a].data == '0))
      else $fatal(1, "grant to cache %0d: op %0d has_data %0d for request op %0d", a,
                  $sampled(grant_o[a].op), $sampled(grant_o[a].has_data), $sampled(tx_op_i));
    CommitKey_A: assert property (commit_valid_i[a] && commit_ready_o[a] |->
        agent_t'(a) == tx_requester_i && commit_i[a].requester == tx_requester_i &&
        commit_i[a].id == tx_id_i && commit_i[a].line == tx_line_i)
      else $fatal(1, "Commit from cache %0d: key %0d:%0d line 0x%h, active %0d:%0d line 0x%h", a,
                  $sampled(commit_i[a].requester), $sampled(commit_i[a].id),
                  $sampled(commit_i[a].line), $sampled(tx_requester_i), $sampled(tx_id_i),
                  $sampled(tx_line_i));
    CackKey_A: assert property (cack_valid_o[a] |->
        agent_t'(a) == tx_requester_i && cack_o[a].requester == tx_requester_i &&
        cack_o[a].id == tx_id_i && cack_o[a].line == tx_line_i)
      else $fatal(1, "CommitAck to cache %0d: key %0d:%0d line 0x%h, active %0d:%0d line 0x%h", a,
                  $sampled(cack_o[a].requester), $sampled(cack_o[a].id), $sampled(cack_o[a].line),
                  $sampled(tx_requester_i), $sampled(tx_id_i), $sampled(tx_line_i));
  end

  dgc_chan_sva #(
    .Width($bits(mem_req_t)),
    .Name ("mem_req")
  ) u_mem_req (
    .clk_i,
    .rst_ni,
    .valid_i  (mem_req_valid_o),
    .ready_i  (mem_req_ready_i),
    .payload_i(mem_req_o)
  );
  dgc_chan_sva #(
    .Width($bits(mem_resp_t)),
    .Name ("mem_resp")
  ) u_mem_resp (
    .clk_i,
    .rst_ni,
    .valid_i  (mem_resp_valid_i),
    .ready_i  (mem_resp_ready_o),
    .payload_i(mem_resp_i)
  );

  // ---- Transactions ----
  OneRequester_A: assert property ($onehot0(req_valid_i))
    else $fatal(1, "two caches drive req.valid at once: %b", $sampled(req_valid_i));
  OneTransaction_A: assert property (|(req_valid_i & req_ready_o) |-> !tx_valid_i)
    else $fatal(1, "request accepted while transaction %0d:%0d is active",
                $sampled(tx_requester_i), $sampled(tx_id_i));
  // Protocol: a grant follows the demand's last ProbeDone, and a victim's
  // holders are all probed before its slot is reused for the demand. A region
  // victim's probes go one line at a time, so between two of them none is
  // left to send or pending while the replacement is still under way.
  GrantAfterProbes_A: assert property (|grant_valid_o |->
      tx_probe_todo_i == '0 && !tx_replacement_i && probe_pend_q == '0 && !mem_pend_q &&
      !wb_pend_q)
    else $fatal(1,
                "grant: probes %b unsent, %b pending, replacement %0d, memory %0d, writeback %0d",
                $sampled(tx_probe_todo_i), $sampled(probe_pend_q), $sampled(tx_replacement_i),
                $sampled(mem_pend_q), $sampled(wb_pend_q));
  // Protocol: "The directory accepts Commit only after every ProbeDone and
  // MemAck of the transaction". With FwdData the requester raises Commit while
  // the holder's writebacks are still in flight, so this guards publication.
  CommitAfterProbes_A: assert property (commit_hs |->
      tx_probe_todo_i == '0 && probe_pend_q == '0 && !mem_pend_q && !wb_pend_q)
    else $fatal(1, "Commit accepted with probes %b to send, %b pending, memory %0d, writeback %0d",
                $sampled(tx_probe_todo_i), $sampled(probe_pend_q), $sampled(mem_pend_q),
                $sampled(wb_pend_q));
  // A forwarded target is already at the requester: memory may be stale, and a
  // grant would be a second answer.
  NoReadAfterForward_A: assert property (forwarded_q |->
      !(mem_req_valid_o && mem_req_o.op == MEM_READ) && grant_valid_o == '0)
    else $fatal(1, "MemRead %0d or grant %b after a forwarded ProbeDone",
                $sampled(mem_req_valid_o), $sampled(grant_valid_o));
  // Protocol: "On Commit acceptance the directory publishes the new stable
  // state". The entry is final once the demand's probes, writebacks and
  // allocation are done (final_now), so it must not change until Commit, and
  // must equal the proposal right after. final_now itself is in the antecedent
  // because a forwarded demand's Commit can be accepted in the next cycle.
  // A region-routed transaction publishes a presence bit instead
  // (RegionPublishNotEarly_A). A sectored entry's state and mask are bound from
  // the target line's bits.
  PublishNotEarly_A: assert property ((await_commit_q || final_now) && !commit_hs &&
      !tx_region_routed_i |=> $stable(entry_state_i) && $stable(entry_mask_i))
    else $fatal(1, "directory entry for 0x%h changed before Commit", $sampled(tx_line_i));
  PublishAtCommit_A: assert property (commit_hs && !tx_region_routed_i |=>
      entry_state_i == $past(tx_new_state_i) && entry_mask_i == $past(tx_new_mask_i))
    else $fatal(1, "directory entry for 0x%h not published at Commit: state %0d mask %b",
                $sampled(tx_line_i), $sampled(entry_state_i), $sampled(entry_mask_i));
  // The region entry's part: a region-routed demand sets its target's presence
  // bit, and a split whose target is present clears it, only at Commit (the
  // owner's Upgrade of a merged S copy changes no bit). Before
  // then the transaction's region entry keeps its bits, except in the cycle a
  // region victim's slot is reused for the demand's new, empty entry. It watches
  // one slot, so unlike the directory's RegionDemandEntryStable_A it stays in
  // DGC_NO_SLOT_SVA builds.
  RegionPublishNotEarly_A: assert property (tx_valid_i && (tx_region_routed_i || tx_transfer_i) &&
      (tx_op_i == GET_S || tx_op_i == GET_M || tx_op_i == UPGRADE) && !commit_hs &&
      !region_victim_done_i |->
          region_presence_next_i == region_presence_i)
    else $fatal(1, "region entry for 0x%h changed before Commit", $sampled(tx_line_i));

  // ---- Memory ----
  OneMemOp_A: assert property (mem_req_valid_o |-> !mem_pend_q)
    else $fatal(1, "second memory request while one is outstanding");
  MemKey_A: assert property (mem_req_valid_o |->
      tx_valid_i && mem_req_o.requester == tx_requester_i && mem_req_o.id == tx_id_i &&
      aligned(mem_req_o.line) && (mem_req_o.op == MEM_WRITE || mem_req_o.data == '0))
    else $fatal(1, "memory request op %0d key %0d:%0d line 0x%h, active %0d:%0d",
                $sampled(mem_req_o.op), $sampled(mem_req_o.requester), $sampled(mem_req_o.id),
                $sampled(mem_req_o.line), $sampled(tx_requester_i), $sampled(tx_id_i));
  MemWritePayload_A: assert property (mem_req_valid_o && mem_req_o.op == MEM_WRITE |->
      wb_pend_q && mem_req_o.line == wb_line_q && mem_req_o.data == wb_data_q)
    else $fatal(1, "MemWrite 0x%h does not carry the accepted dirty payload (line 0x%h)",
                $sampled(mem_req_o.line), $sampled(wb_line_q));
  MemReadLine_A: assert property (mem_req_valid_o && mem_req_o.op == MEM_READ |->
      mem_req_o.line == tx_line_i && !wb_pend_q)
    else $fatal(1, "MemRead 0x%h, active line 0x%h, writeback pending %0d",
                $sampled(mem_req_o.line), $sampled(tx_line_i), $sampled(wb_pend_q));
  MemRespMatch_A: assert property (mem_resp_valid_i |->
      mem_pend_q && mem_resp_i.requester == tx_requester_i && mem_resp_i.id == tx_id_i &&
      mem_resp_i.line == mem_line_q &&
      mem_resp_i.op == (mem_op_q == MEM_WRITE ? MEM_ACK : MEM_DATA) &&
      (mem_resp_i.op == MEM_DATA || mem_resp_i.data == '0))
    else $fatal(1, "memory response op %0d key %0d:%0d line 0x%h does not answer op %0d line 0x%h",
                $sampled(mem_resp_i.op), $sampled(mem_resp_i.requester), $sampled(mem_resp_i.id),
                $sampled(mem_resp_i.line), $sampled(mem_op_q), $sampled(mem_line_q));
endmodule
