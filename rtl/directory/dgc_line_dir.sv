// Line/region directory (protocol "Demand transitions", "Capacity and
// replacement" and "Logical interfaces and backpressure").
//
// NumEntries = configured L/E slots, each {valid, unit base, state, mask},
// plus a next-slot pointer. One transaction is active at a time (global
// serialization). The table must equal the C++ model's snapshot after every
// trace record, so allocation and probe order follow model/src/coherence_model.cc:
// - GetS/GetM: look the line up. On a miss take the first invalid slot,
//   scanning cyclically from the pointer, or else replace the pointed-to slot:
//   ProbeI every holder of the victim (cause directory_replacement, carrying
//   the demand's key), write back any ProbeData, then reuse the slot. The new
//   entry is {valid, unit_of(line), U, {}} and the pointer moves past it. A
//   lookup hit or a permission change doesn't move the pointer;
// - demand probes (ProbeI for GetM, ProbeS for GetS of an M line) go to
//   holders other than the requester, one at a time in agent-ID order;
// - each ProbeData becomes a MemWrite, and the next probe response is
//   accepted only after its MemAck: one memory operation at a time;
// - then MemRead of the target, the grant (full line), Commit, publishing
//   the proposed entry, CommitAck;
// - PutS/PutM: a MemWrite for PutM, then on last_line remove the releaser from the mask
//   (freeing the entry when the mask empties), then ReleaseAck. Releases
//   never move the pointer.
// v1 has no forwarding: every grant's data comes from memory, after dirty
// probe data has been written back.
module dgc_line_dir
  import dgc_pkg::*;
(
  input  logic                     clk_i,
  input  logic                     rst_ni,
  input  logic        [AGENTS-1:0] req_valid_i,
  output logic        [AGENTS-1:0] req_ready_o,
  input  req_t                     req_i           [AGENTS],
  output logic        [AGENTS-1:0] grant_valid_o,
  input  logic        [AGENTS-1:0] grant_ready_i,
  output grant_t                   grant_o         [AGENTS],
  output logic        [AGENTS-1:0] probe_valid_o,
  input  logic        [AGENTS-1:0] probe_ready_i,
  output probe_t                   probe_o         [AGENTS],
  input  logic        [AGENTS-1:0] presp_valid_i,
  output logic        [AGENTS-1:0] presp_ready_o,
  input  presp_t                   presp_i         [AGENTS],
  input  logic        [AGENTS-1:0] commit_valid_i,
  output logic        [AGENTS-1:0] commit_ready_o,
  input  commit_t                  commit_i        [AGENTS],
  output logic        [AGENTS-1:0] cack_valid_o,
  input  logic        [AGENTS-1:0] cack_ready_i,
  output commit_ack_t              cack_o          [AGENTS],
  output logic                     mem_req_valid_o,
  input  logic                     mem_req_ready_i,
  output mem_req_t                 mem_req_o,
  input  logic                     mem_resp_valid_i,
  output logic                     mem_resp_ready_o,
  input  mem_resp_t                mem_resp_i,
  // Measurement (dgc_line_counters)
  output dir_ev_t                  ev_o
);
  localparam int NumEntries = int'(DIRECTORY_ENTRIES);
  localparam int SlotWidth = (NumEntries > 1) ? $clog2(NumEntries) : 1;
  typedef logic [SlotWidth-1:0] slot_t;
  typedef logic [AGENTS-1:0] mask_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  logic dir_valid_d[NumEntries], dir_valid_q[NumEntries];
  addr_t dir_tag_d[NumEntries], dir_tag_q[NumEntries];
  dir_state_e dir_state_d[NumEntries], dir_state_q[NumEntries];
  mask_t dir_mask_d[NumEntries], dir_mask_q[NumEntries];
  slot_t next_slot_d, next_slot_q;

  // ---- The active transaction ----
  typedef enum logic [3:0] {
    StIdle,
    StProbe,
    StProbeResp,
    StMemWrite,
    StMemAck,
    StMemRead,
    StMemData,
    StGrant,
    StCommit,
    StCommitAck,
    StReleaseAck
  } phase_e;

  // Hold the entry's next state until the requester confirms installation with Commit.
  typedef struct packed {
    logic valid;
    agent_t requester;
    id_t id;
    addr_t line;          // demand target, or the released line
    req_op_e op;
    logic last_line;
    phase_e phase;
    slot_t slot;          // directory slot of line
    logic replacement;   // probing slot's old entry before reuse
    addr_t probe_line;    // base of the probes being sent
    logic probe_invalidate;  // ProbeI, else ProbeS
    mask_t probe_todo;    // holders still to probe
    agent_t probe_agent;  // holder whose responses are awaited
    logic grant_modified;  // GrantM, else GrantS
    dir_state_e new_state;
    mask_t new_mask;
  } tx_t;
  tx_t tx_d, tx_q;
  addr_t wb_line_d, wb_line_q;  // line of the dirty payload awaiting MemWrite
  line_data_t buf_data_d, buf_data_q;  // that payload, or MemData awaiting the grant

  // ---- Helpers ----
  function automatic slot_t following(slot_t s);
    return (int'(s) == NumEntries - 1) ? slot_t'(0) : slot_t'(int'(s) + 1);
  endfunction

  // The slot k places after s, wrapping at the end of the table.
  function automatic slot_t cyclic_slot(slot_t s, int k);
    return slot_t'((int'(s) + k) % NumEntries);
  endfunction

  function automatic agent_t lowest(mask_t m);
    agent_t a;
    a = '0;
    for (int i = AGENTS - 1; i >= 0; i--) begin
      if (m[i]) begin
        a = agent_t'(i);
      end
    end
    return a;
  endfunction

  // The demand transition table for an entry (protocol "Demand transitions").
  typedef struct packed {
    mask_t todo;  // holders to probe
    logic inv;
    logic grant_modified;
    dir_state_e state;  // proposed entry, published at Commit
    mask_t mask;
  } decide_t;

  function automatic decide_t decide(req_op_e op, agent_t r, dir_state_e state, mask_t mask);
    decide_t d;
    mask_t me;
    me = mask_t'(1) << r;
    d = '0;
    if (op == GET_M) begin  // ProbeI the others; M, {r}
      d.todo = mask & ~me;
      d.inv = 1'b1;
      d.grant_modified = 1'b1;
      d.state = DIR_M;
      d.mask = me;
    end else if (state == DIR_M && mask == me) begin
      // GetS from the registered owner, which lacks the line: memory is the
      // authority, the grant is M and the entry is unchanged.
      d.grant_modified = 1'b1;
      d.state = DIR_M;
      d.mask = me;
    end else begin  // ProbeS an M owner; S, mask + {r}
      d.todo = (state == DIR_M) ? mask : '0;
      d.state = DIR_S;
      d.mask = mask | me;
    end
    return d;
  endfunction

  // ---- Combinational lookups and handshakes ----
  agent_t req_selected, probe_agent_next;
  req_t selected_req;
  presp_t probe_resp;
  logic req_accepted, lookup_found, invalid_found;
  logic presp_hs, grant_hs, commit_hs, cack_hs, mem_req_hs, mem_resp_hs;
  slot_t lookup_slot, invalid_slot;
  decide_t decide_accepted, decide_fresh;
  mask_t release_mask;
  always_comb begin
    req_selected = lowest(req_valid_i);
    selected_req = req_i[req_selected];
    req_accepted = |(req_valid_i & req_ready_o);
    lookup_found = 1'b0;
    lookup_slot = '0;
    for (int s = 0; s < NumEntries; s++) begin
      if (!lookup_found && dir_valid_q[s] && dir_tag_q[s] == unit_of(selected_req.line)) begin
        lookup_found = 1'b1;
        lookup_slot = slot_t'(s);
      end
    end
    invalid_found = 1'b0;
    invalid_slot = next_slot_q;
    for (int k = 0; k < NumEntries; k++) begin
      if (!invalid_found && !dir_valid_q[cyclic_slot(next_slot_q, k)]) begin
        invalid_found = 1'b1;
        invalid_slot = cyclic_slot(next_slot_q, k);
      end
    end
    // For an accepted demand: the found entry, else a fresh {U, {}} one.
    decide_accepted = lookup_found ? decide(selected_req.op, req_selected,
                                            dir_state_q[lookup_slot], dir_mask_q[lookup_slot])
                                   : decide(selected_req.op, req_selected, DIR_U, '0);
    // After a replaced entry's probes finish.
    decide_fresh = decide(tx_q.op, tx_q.requester, DIR_U, '0);
    // A release: the slot found at acceptance, or the held slot after MemAck.
    release_mask = tx_q.phase == StIdle ? dir_mask_q[lookup_slot] : dir_mask_q[tx_q.slot];
    if (tx_q.phase == StIdle ? selected_req.last_line : tx_q.last_line) begin
      release_mask &= ~(mask_t'(1) << (tx_q.phase == StIdle ? req_selected : tx_q.requester));
    end
    probe_agent_next = lowest(tx_q.probe_todo);
    probe_resp = presp_i[tx_q.probe_agent];
    presp_hs = |(presp_valid_i & presp_ready_o);
    grant_hs = |(grant_valid_o & grant_ready_i);
    commit_hs = |(commit_valid_i & commit_ready_o);
    cack_hs = |(cack_valid_o & cack_ready_i);
    mem_req_hs = mem_req_valid_o && mem_req_ready_i;
    mem_resp_hs = mem_resp_valid_i && mem_resp_ready_o;
  end

  // ---- Outputs ----
  always_comb begin
    // Only the selected requester sees ready. A second simultaneous request
    // (asserted never to happen) then waits instead of being dropped.
    for (int a = 0; a < AGENTS; a++) begin
      req_ready_o[a] = tx_q.phase == StIdle && req_selected == agent_t'(a);
    end
    probe_valid_o = '0;
    presp_ready_o = '0;
    grant_valid_o = '0;
    commit_ready_o = '0;
    cack_valid_o = '0;
    for (int a = 0; a < AGENTS; a++) begin
      probe_o[a] = '0;
      grant_o[a] = '0;
      cack_o[a] = '0;
    end

    if (tx_q.phase == StProbe && tx_q.probe_todo != '0) begin
      probe_valid_o[probe_agent_next] = 1'b1;
      probe_o[probe_agent_next].op = tx_q.probe_invalidate ? PROBE_I : PROBE_S;
      probe_o[probe_agent_next].requester = tx_q.requester;
      probe_o[probe_agent_next].id = tx_q.id;
      probe_o[probe_agent_next].scope = TRACKING_SCOPE;
      probe_o[probe_agent_next].base = tx_q.probe_line;
    end
    if (tx_q.phase == StProbeResp) begin
      presp_ready_o[tx_q.probe_agent] = 1'b1;
    end

    if (tx_q.phase == StGrant || tx_q.phase == StReleaseAck) begin
      grant_valid_o[tx_q.requester] = 1'b1;
      grant_o[tx_q.requester].op = (tx_q.phase == StReleaseAck) ? RELEASE_ACK :
                                   (tx_q.grant_modified ? GRANT_M : GRANT_S);
      grant_o[tx_q.requester].requester = tx_q.requester;
      grant_o[tx_q.requester].id = tx_q.id;
      grant_o[tx_q.requester].scope = TRACKING_SCOPE;
      grant_o[tx_q.requester].line = tx_q.line;
      if (tx_q.phase == StGrant) begin
        grant_o[tx_q.requester].data = buf_data_q;
      end
    end
    if (tx_q.phase == StCommit) begin
      commit_ready_o[tx_q.requester] = 1'b1;
    end
    if (tx_q.phase == StCommitAck) begin
      cack_valid_o[tx_q.requester] = 1'b1;
      cack_o[tx_q.requester].requester = tx_q.requester;
      cack_o[tx_q.requester].id = tx_q.id;
      cack_o[tx_q.requester].line = tx_q.line;
    end

    mem_req_valid_o = tx_q.phase == StMemWrite || tx_q.phase == StMemRead;
    mem_req_o = '0;
    if (mem_req_valid_o) begin
      mem_req_o.requester = tx_q.requester;
      mem_req_o.id = tx_q.id;
      if (tx_q.phase == StMemWrite) begin
        mem_req_o.op = MEM_WRITE;
        mem_req_o.line = wb_line_q;
        mem_req_o.data = buf_data_q;
      end else begin
        mem_req_o.op = MEM_READ;
        mem_req_o.line = tx_q.line;
      end
    end
    mem_resp_ready_o = tx_q.phase == StMemAck || tx_q.phase == StMemData;

    ev_o = '0;
    ev_o.demand_lookup = req_accepted && (selected_req.op == GET_S || selected_req.op == GET_M);
    ev_o.release_lookup = req_accepted && (selected_req.op == PUT_S || selected_req.op == PUT_M);
    ev_o.wb_put = req_accepted && selected_req.op == PUT_M;
    ev_o.mem_read = mem_req_hs && mem_req_o.op == MEM_READ;
    ev_o.mem_write = mem_req_hs && mem_req_o.op == MEM_WRITE;
    ev_o.wb_probe = presp_hs && probe_resp.op == PROBE_DATA;
    ev_o.entry_evicted = tx_q.phase == StProbe && tx_q.probe_todo == '0 && tx_q.replacement;
    ev_o.entry_allocated = (ev_o.demand_lookup && !lookup_found && invalid_found) ||
                          ev_o.entry_evicted;
    ev_o.entry_freed = release_mask == '0 &&
                      ((req_accepted && selected_req.op == PUT_S) ||
                       (tx_q.phase == StMemAck && mem_resp_hs && tx_q.op == PUT_M));
    ev_o.replacement = tx_q.replacement;
    ev_o.target_line = tx_q.line;
  end

  // ---- Next state ----
  always_comb begin
    dir_valid_d = dir_valid_q;
    dir_tag_d = dir_tag_q;
    dir_state_d = dir_state_q;
    dir_mask_d = dir_mask_q;
    next_slot_d = next_slot_q;
    tx_d = tx_q;
    wb_line_d = wb_line_q;
    buf_data_d = buf_data_q;

    unique case (tx_q.phase)
      // StIdle: no active transaction; req is ready
      StIdle: begin
        if (req_accepted) begin
          tx_d.valid = 1'b1;
          tx_d.requester = req_selected;
          tx_d.id = selected_req.id;
          tx_d.line = selected_req.line;
          tx_d.op = selected_req.op;
          tx_d.last_line = selected_req.last_line;
          tx_d.replacement = 1'b0;
          if (selected_req.op == PUT_S || selected_req.op == PUT_M) begin
            tx_d.slot = lookup_slot;
            if (selected_req.op == PUT_M) begin
              wb_line_d = selected_req.line;
              buf_data_d = selected_req.data;
              tx_d.phase = StMemWrite;
            end else begin
              if (release_mask == '0) begin
                dir_valid_d[lookup_slot] = 1'b0;
                dir_tag_d[lookup_slot] = '0;
                dir_state_d[lookup_slot] = DIR_U;
              end
              dir_mask_d[lookup_slot] = release_mask;
              tx_d.phase = StReleaseAck;
            end
          end else if (lookup_found || invalid_found) begin
            if (!lookup_found) begin  // allocate an invalid slot
              dir_valid_d[invalid_slot] = 1'b1;
              dir_tag_d[invalid_slot] = unit_of(selected_req.line);
              dir_state_d[invalid_slot] = DIR_U;
              dir_mask_d[invalid_slot] = '0;
              next_slot_d = following(invalid_slot);
            end
            tx_d.slot = lookup_found ? lookup_slot : invalid_slot;
            tx_d.probe_line = unit_of(selected_req.line);
            tx_d.probe_invalidate = decide_accepted.inv;
            tx_d.probe_todo = decide_accepted.todo;
            tx_d.grant_modified = decide_accepted.grant_modified;
            tx_d.new_state = decide_accepted.state;
            tx_d.new_mask = decide_accepted.mask;
            tx_d.phase = StProbe;
          end else begin
            // Inclusive replacement: ProbeI every holder of the pointed-to
            // entry before reusing its slot.
            tx_d.slot = next_slot_q;
            tx_d.replacement = 1'b1;
            tx_d.probe_line = dir_tag_q[next_slot_q];
            tx_d.probe_invalidate = 1'b1;
            tx_d.probe_todo = dir_mask_q[next_slot_q];
            tx_d.phase = StProbe;
          end
        end
      end
      // StProbe: send the next probe, or move on when none is left
      StProbe: begin
        if (tx_q.probe_todo == '0) begin
          if (tx_q.replacement) begin  // the old entry is gone: allocate, then the demand
            dir_valid_d[tx_q.slot] = 1'b1;
            dir_tag_d[tx_q.slot] = unit_of(tx_q.line);
            dir_state_d[tx_q.slot] = DIR_U;
            dir_mask_d[tx_q.slot] = '0;
            next_slot_d = following(tx_q.slot);
            tx_d.replacement = 1'b0;
            tx_d.probe_line = unit_of(tx_q.line);
            tx_d.probe_invalidate = decide_fresh.inv;
            tx_d.probe_todo = decide_fresh.todo;
            tx_d.grant_modified = decide_fresh.grant_modified;
            tx_d.new_state = decide_fresh.state;
            tx_d.new_mask = decide_fresh.mask;
          end else begin
            tx_d.phase = StMemRead;  // all probes and writebacks are done
          end
        end else if (probe_valid_o[probe_agent_next] && probe_ready_i[probe_agent_next]) begin
          tx_d.probe_agent = probe_agent_next;
          tx_d.probe_todo[probe_agent_next] = 1'b0;
          tx_d.phase = StProbeResp;
        end
      end
      // StProbeResp: wait for ProbeData or ProbeDone from probe_agent
      StProbeResp: begin
        if (presp_hs) begin
          if (probe_resp.op == PROBE_DATA) begin
            wb_line_d = probe_resp.addr;
            buf_data_d = probe_resp.data;
            tx_d.phase = StMemWrite;
          end else begin
            tx_d.phase = StProbe;  // ProbeDone: next holder, or move on
          end
        end
      end
      // StMemWrite: send MemWrite of wb_line_q and buf_data_q
      StMemWrite: if (mem_req_hs) tx_d.phase = StMemAck;
      // StMemAck: wait for MemAck
      StMemAck: begin
        if (mem_resp_hs) begin
          if (tx_q.op == PUT_M) begin  // the release, after its writeback
            if (release_mask == '0) begin
              dir_valid_d[tx_q.slot] = 1'b0;
              dir_tag_d[tx_q.slot] = '0;
              dir_state_d[tx_q.slot] = DIR_U;
            end
            dir_mask_d[tx_q.slot] = release_mask;
            tx_d.phase = StReleaseAck;
          end else begin
            tx_d.phase = StProbeResp;  // accept the next dirty line or final ProbeDone
          end
        end
      end
      // StMemRead: send MemRead of the target
      StMemRead: if (mem_req_hs) tx_d.phase = StMemData;
      // StMemData: wait for MemData
      StMemData: begin
        if (mem_resp_hs) begin
          buf_data_d = mem_resp_i.data;
          tx_d.phase = StGrant;
        end
      end
      // StGrant: send GrantS or GrantM
      StGrant: if (grant_hs) tx_d.phase = StCommit;
      // StCommit: wait for Commit, then publish the proposed entry
      StCommit: begin
        if (commit_hs) begin
          dir_state_d[tx_q.slot] = tx_q.new_state;
          dir_mask_d[tx_q.slot] = tx_q.new_mask;
          tx_d.phase = StCommitAck;
        end
      end
      // StCommitAck: send CommitAck
      StCommitAck: if (cack_hs) tx_d = '0;
      // StReleaseAck: send ReleaseAck
      StReleaseAck: if (grant_hs) tx_d = '0;
      default: tx_d = '0;
    endcase
  end

  // ---- State ----
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      for (int s = 0; s < NumEntries; s++) begin
        dir_valid_q[s] <= 1'b0;
        dir_tag_q[s] <= '0;
        dir_state_q[s] <= DIR_U;
        dir_mask_q[s] <= '0;
      end
      next_slot_q <= '0;
      tx_q <= '0;
      wb_line_q <= '0;
      buf_data_q <= '0;
    end else begin
      dir_valid_q <= dir_valid_d;
      dir_tag_q <= dir_tag_d;
      dir_state_q <= dir_state_d;
      dir_mask_q <= dir_mask_d;
      next_slot_q <= next_slot_d;
      tx_q <= tx_d;
      wb_line_q <= wb_line_d;
      buf_data_q <= buf_data_d;
    end
  end

`ifndef SYNTHESIS
  // The release that updates its entry this cycle: a PutS at acceptance, or a
  // PutM at its writeback's MemAck.
  logic release_update, release_last_line;
  agent_t releaser;
  slot_t release_slot;
  always_comb begin
    if (tx_q.phase == StIdle) begin
      release_update = req_accepted && selected_req.op == PUT_S;
      release_last_line = selected_req.last_line;
      releaser = req_selected;
      release_slot = lookup_slot;
    end else begin
      release_update = tx_q.phase == StMemAck && mem_resp_hs && tx_q.op == PUT_M;
      release_last_line = tx_q.last_line;
      releaser = tx_q.requester;
      release_slot = tx_q.slot;
    end
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // A release must name a line this directory tracks, with the releaser
  // registered (the model's "release has no directory coverage" and
  // "releasing agent is not registered"). An unexpected message ends the run.
  ReleaseCovered_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && (selected_req.op == PUT_S || selected_req.op == PUT_M) |->
          lookup_found && dir_mask_q[lookup_slot][req_selected])
    else $fatal(1, "release of 0x%h by cache %0d: no directory coverage",
                $sampled(selected_req.line), $sampled(req_selected));
  // Replacement reuses a slot without clearing its valid bit, so only a
  // release frees an entry: a set bit from the entry's only holder.
  for (genvar s = 0; s < NumEntries; s++) begin : g_entry_check
    FreeOnLastRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] && !dir_valid_d[s] |->
            release_update && release_last_line && release_slot == slot_t'(s) &&
            dir_mask_q[s] == (mask_t'(1) << releaser) && dir_mask_d[s] == '0)
      else $fatal(1, "directory slot %0d freed without a last-line release by its only holder", s);
    FreeKeepsPointer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] && !dir_valid_d[s] |-> next_slot_d == next_slot_q)
      else $fatal(1, "freeing directory slot %0d moved the replacement pointer", s);
    ClearBitKeepsEntry_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        release_update && !release_last_line && release_slot == slot_t'(s) |->
            dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s] &&
            dir_state_d[s] == dir_state_q[s] && dir_mask_d[s] == dir_mask_q[s])
      else $fatal(1, "release with last_line clear changed directory slot %0d", s);
  end
  // verilog_format: on
`endif

endmodule
