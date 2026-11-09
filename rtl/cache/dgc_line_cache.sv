// Line/region private cache controller (protocol "Cache behavior" and "Logical
// interfaces and backpressure").
//
// Fully associative, write-back, write-allocate, NumSlots =
// cache_lines_per_agent slots with a next-slot pointer. The state below must
// equal the C++ model's snapshot after every trace record, so the allocation
// and pointer rules follow model/src/coherence_model.cc exactly:
// - a miss on an absent line takes the first invalid slot scanning cyclically
//   from the pointer, or the pointed-to slot if none is invalid, and the
//   pointer moves past the chosen slot. An upgrade (WRITE on S) keeps its slot
//   and doesn't move the pointer;
// - a full cache first releases the victim (PutM with data if dirty, else
//   PutS), waits for ReleaseAck, then sends GetS/GetM. The release takes
//   transaction ID n and the demand n+1;
// - the chosen slot stays I until the grant installs the full line, clean;
//   then the access runs (a WRITE sets dirty), then Commit, CommitAck, op_done;
// - HANDOFF completes at once (a no-op in hardware modes).
//
// Two independent FSMs share the arrays: the demand side (op_req to op_done)
// and the probe side. Probes are serviced at any time, including while this
// cache waits for its own grant: a directory replacement can ProbeI this
// cache for a different unit. Matching lines are processed in address order;
// dirty matches send ProbeData before their local change. One ProbeDone follows
// all matches (also for an empty scope).
module dgc_line_cache
  import dgc_pkg::*;
#(
  parameter int AgentId = 0
) (
  input  logic        clk_i,
  input  logic        rst_ni,
  // Trace driver
  input  logic        op_req_valid_i,
  output logic        op_req_ready_o,
  input  op_req_t     op_req_i,
  output logic        op_done_valid_o,
  input  logic        op_done_ready_i,
  output op_done_t    op_done_o,
  // Directory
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
  output logic        commit_valid_o,
  input  logic        commit_ready_i,
  output commit_t     commit_o,
  input  logic        cack_valid_i,
  output logic        cack_ready_o,
  input  commit_ack_t cack_i,
  // Measurement (dgc_line_counters)
  output cache_ev_t   ev_o
);
  localparam int NumSlots = int'(dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
  localparam int SlotWidth = (NumSlots > 1) ? $clog2(NumSlots) : 1;
  localparam agent_t Me = agent_t'(AgentId);
  typedef logic [SlotWidth-1:0] slot_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  cache_state_e state_d[NumSlots], state_q[NumSlots];
  logic dirty_d[NumSlots], dirty_q[NumSlots];
  addr_t tag_d[NumSlots], tag_q[NumSlots];
  line_data_t data_d[NumSlots], data_q[NumSlots];
  slot_t next_slot_d, next_slot_q;
  id_t next_id_d, next_id_q;

  // ---- Demand side ----
  typedef enum logic [2:0] {
    StDemIdle,
    StDemPut,
    StDemReleaseAck,
    StDemGet,
    StDemGrant,
    StDemCommit,
    StDemCommitAck,
    StDemDone
  } demand_state_e;
  demand_state_e demand_state_d, demand_state_q;
  op_req_t op_d, op_q;
  addr_t line_d, line_q;
  slot_t slot_d, slot_q;
  id_t get_id_d, get_id_q;
  logic [WORD_W-1:0] rdata_d, rdata_q;

  // ---- Probe side ----
  typedef enum logic [1:0] {
    StPrbIdle,
    StPrbScan,
    StPrbData,
    StPrbDone
  } probe_state_e;
  probe_state_e probe_state_d, probe_state_q;
  probe_t probe_d, probe_q;
  slot_t probe_slot_d, probe_slot_q;
  logic probe_cursor_valid_d, probe_cursor_valid_q;
  addr_t probe_cursor_d, probe_cursor_q;

  // ---- Helpers ----
  function automatic addr_t line_of(addr_t a);
    return a & ~addr_t'(LINE_BYTES - 1);
  endfunction

  function automatic slot_t following(slot_t s);
    return (int'(s) == NumSlots - 1) ? slot_t'(0) : slot_t'(int'(s) + 1);
  endfunction

  // The slot k places after s, wrapping at the end of the array.
  function automatic slot_t cyclic_slot(slot_t s, int k);
    return slot_t'((int'(s) + k) % NumSlots);
  endfunction

  // size bytes at a's offset in the line, little-endian; higher bytes zero.
  function automatic logic [WORD_W-1:0] read_bytes(line_data_t d, addr_t a,
                                                   logic [SIZE_W-1:0] size);
    logic [WORD_W-1:0] w;
    int off;
    w = '0;
    off = int'(a & addr_t'(LINE_BYTES - 1));
    for (int i = 0; i < WORD_W / 8; i++) begin
      if (i < size && off + i < LINE_BYTES) begin
        w[8*i+:8] = d[8*(off+i)+:8];
      end
    end
    return w;
  endfunction

  // The line with size bytes of wdata written at a's offset; other bytes kept.
  function automatic line_data_t write_bytes(line_data_t d, addr_t a, logic [SIZE_W-1:0] size,
                                             logic [WORD_W-1:0] wdata);
    int off;
    off = int'(a & addr_t'(LINE_BYTES - 1));
    for (int i = 0; i < WORD_W / 8; i++) begin
      if (i < size && off + i < LINE_BYTES) begin
        d[8*(off+i)+:8] = wdata[8*i+:8];
      end
    end
    return d;
  endfunction

  // ---- Lookups ----
  logic hit_found, invalid_found, probe_found, hit;
  slot_t hit_slot, invalid_slot, probe_slot;
  always_comb begin
    // The operation's line in a valid slot.
    hit_found = 1'b0;
    hit_slot = '0;
    for (int s = 0; s < NumSlots; s++) begin
      if (!hit_found && state_q[s] != CACHE_I && tag_q[s] == line_of(op_req_i.addr)) begin
        hit_found = 1'b1;
        hit_slot = slot_t'(s);
      end
    end
    hit = hit_found && (op_req_i.op == OP_READ || state_q[hit_slot] == CACHE_M);
    // First invalid slot, scanning cyclically from the pointer.
    invalid_found = 1'b0;
    invalid_slot = next_slot_q;
    for (int k = 0; k < NumSlots; k++) begin
      if (!invalid_found && state_q[cyclic_slot(next_slot_q, k)] == CACHE_I) begin
        invalid_found = 1'b1;
        invalid_slot = cyclic_slot(next_slot_q, k);
      end
    end
    // Minimum-address unprocessed match. The cursor is needed for ProbeS,
    // whose processed lines remain valid; its valid bit admits address zero.
    probe_found = 1'b0;
    probe_slot = '0;
    for (int s = 0; s < NumSlots; s++) begin
      if (state_q[s] != CACHE_I && in_scope(tag_q[s], probe_q.base, probe_q.scope)) begin
        if ((!probe_cursor_valid_q || tag_q[s] > probe_cursor_q) &&
            (!probe_found || tag_q[s] < tag_q[probe_slot])) begin
          probe_found = 1'b1;
          probe_slot = slot_t'(s);
        end
      end
    end
  end

  // ---- Handshakes and the probe's local effect ----
  logic op_accepted, op_is_access, done_hs, req_hs, grant_hs, commit_hs, cack_hs;
  logic probe_accepted, presp_hs;
  logic apply, apply_invalidate;
  slot_t apply_slot;
  always_comb begin
    op_accepted = op_req_valid_i && op_req_ready_o;
    op_is_access = op_req_i.op != OP_HANDOFF;
    done_hs = op_done_valid_o && op_done_ready_i;
    req_hs = req_valid_o && req_ready_i;
    grant_hs = grant_valid_i && grant_ready_o;
    commit_hs = commit_valid_o && commit_ready_i;
    cack_hs = cack_valid_i && cack_ready_o;
    probe_accepted = probe_valid_i && probe_ready_o;
    presp_hs = presp_valid_o && presp_ready_i;
    // Process clean lines in Scan; hold dirty data until its transfer.
    if (probe_state_q == StPrbScan) begin
      apply = probe_found && !dirty_q[probe_slot];
      apply_slot = probe_slot;
      apply_invalidate = probe_q.op == PROBE_I;
    end else begin
      apply = probe_state_q == StPrbData && presp_hs;
      apply_slot = probe_slot_q;
      apply_invalidate = probe_q.op == PROBE_I;
    end
  end

  // ---- Outputs ----
  always_comb begin
    op_req_ready_o = demand_state_q == StDemIdle;

    op_done_valid_o = demand_state_q == StDemDone;
    op_done_o = '0;
    if (op_done_valid_o) begin
      op_done_o.seq = op_q.seq;
      op_done_o.rdata = rdata_q;
    end

    req_valid_o = demand_state_q == StDemPut || demand_state_q == StDemGet;
    req_o = '0;
    if (demand_state_q == StDemPut) begin
      req_o.op = dirty_q[slot_q] ? PUT_M : PUT_S;
      req_o.requester = Me;
      req_o.id = next_id_q;
      req_o.line = tag_q[slot_q];
      req_o.last_line = 1'b1;
      for (int s = 0; s < NumSlots; s++) begin
        if (slot_t'(s) != slot_q && state_q[s] != CACHE_I) begin
          if (unit_of(tag_q[s]) == unit_of(tag_q[slot_q])) begin
            req_o.last_line = 1'b0;
          end
        end
      end
      if (dirty_q[slot_q]) begin
        req_o.data = data_q[slot_q];
      end
    end else if (demand_state_q == StDemGet) begin
      req_o.op = (op_q.op == OP_WRITE) ? GET_M : GET_S;
      req_o.requester = Me;
      req_o.id = next_id_q;
      req_o.line = line_q;
    end

    grant_ready_o = demand_state_q == StDemReleaseAck || demand_state_q == StDemGrant;

    commit_valid_o = demand_state_q == StDemCommit;
    commit_o = '0;
    if (commit_valid_o) begin
      commit_o.requester = Me;
      commit_o.id = get_id_q;
      commit_o.line = line_q;
    end

    cack_ready_o = demand_state_q == StDemCommitAck;

    probe_ready_o = probe_state_q == StPrbIdle;
    presp_valid_o = probe_state_q == StPrbData || probe_state_q == StPrbDone;
    presp_o = '0;
    if (presp_valid_o) begin
      presp_o.requester = probe_q.requester;  // echo the directory's active key
      presp_o.id = probe_q.id;
      presp_o.responder = Me;
      presp_o.scope = probe_q.scope;
      if (probe_state_q == StPrbData) begin
        presp_o.op = PROBE_DATA;
        presp_o.addr = tag_q[probe_slot_q];
        presp_o.data = data_q[probe_slot_q];
      end else begin
        presp_o.op = PROBE_DONE;
        presp_o.addr = probe_q.base;
      end
    end

    ev_o = '0;
    ev_o.read_hit = op_accepted && op_is_access && hit && op_req_i.op == OP_READ;
    ev_o.write_hit = op_accepted && op_is_access && hit && op_req_i.op == OP_WRITE;
    ev_o.perm_miss = op_accepted && op_is_access && !hit && hit_found;
    ev_o.data_miss = op_accepted && op_is_access && !hit_found;
    ev_o.op_read = done_hs && op_q.op == OP_READ;
    ev_o.op_write = done_hs && op_q.op == OP_WRITE;
    ev_o.op_handoff = done_hs && op_q.op == OP_HANDOFF;
    ev_o.affected_line = tag_q[apply_slot];
    ev_o.inval_probe = apply && apply_invalidate;
    ev_o.downgrade = apply && !apply_invalidate && state_q[apply_slot] == CACHE_M;
    ev_o.inval_release = grant_hs && demand_state_q == StDemReleaseAck;
  end

  // ---- Next state ----
  always_comb begin
    state_d = state_q;
    dirty_d = dirty_q;
    tag_d = tag_q;
    data_d = data_q;
    next_slot_d = next_slot_q;
    next_id_d = next_id_q;
    demand_state_d = demand_state_q;
    op_d = op_q;
    line_d = line_q;
    slot_d = slot_q;
    get_id_d = get_id_q;
    rdata_d = rdata_q;
    probe_state_d = probe_state_q;
    probe_d = probe_q;
    probe_slot_d = probe_slot_q;
    probe_cursor_d = probe_cursor_q;
    probe_cursor_valid_d = probe_cursor_valid_q;

    if (req_hs) begin
      next_id_d = next_id_q + 1'b1;
    end

    unique case (demand_state_q)
      // StDemIdle: ready for op_req
      StDemIdle: begin
        if (op_accepted) begin
          op_d = op_req_i;
          line_d = line_of(op_req_i.addr);
          rdata_d = '0;
          if (!op_is_access) begin
            demand_state_d = StDemDone;
          end else if (hit) begin
            if (op_req_i.op == OP_READ) begin
              rdata_d = read_bytes(data_q[hit_slot], op_req_i.addr, op_req_i.size);
            end else begin
              data_d[hit_slot] = write_bytes(data_q[hit_slot], op_req_i.addr, op_req_i.size,
                                             op_req_i.wdata);
              dirty_d[hit_slot] = 1'b1;
            end
            demand_state_d = StDemDone;
          end else if (hit_found) begin  // upgrade: same slot, pointer unchanged
            slot_d = hit_slot;
            demand_state_d = StDemGet;
          end else if (invalid_found) begin
            slot_d = invalid_slot;
            next_slot_d = following(invalid_slot);
            demand_state_d = StDemGet;
          end else begin  // full: release the pointed-to slot first
            slot_d = next_slot_q;
            next_slot_d = following(next_slot_q);
            demand_state_d = StDemPut;
          end
        end
      end
      // StDemPut: send PutS or PutM for the victim in slot_q
      StDemPut: if (req_hs) demand_state_d = StDemReleaseAck;
      // StDemReleaseAck: wait for ReleaseAck, keeping the victim until then
      StDemReleaseAck: begin
        if (grant_hs) begin
          state_d[slot_q] = CACHE_I;
          dirty_d[slot_q] = 1'b0;
          demand_state_d = StDemGet;
        end
      end
      // StDemGet: send GetS or GetM for line_q
      StDemGet: begin
        if (req_hs) begin
          get_id_d = next_id_q;
          demand_state_d = StDemGrant;
        end
      end
      // StDemGrant: wait for the grant, install the full line, then do the access
      StDemGrant: begin
        if (grant_hs) begin
          // A coarse GrantM covers resident S siblings even if the target
          // was absent. Promote before the target store so its dirty bit survives.
          if (grant_i.scope == SCOPE_REGION && grant_i.op == GRANT_M) begin
            for (int s = 0; s < NumSlots; s++) begin
              if (state_q[s] == CACHE_S && unit_of(tag_q[s]) == unit_of(line_q)) begin
                state_d[s] = CACHE_M;
              end
            end
          end
          state_d[slot_q] = (grant_i.op == GRANT_M) ? CACHE_M : CACHE_S;
          tag_d[slot_q] = line_q;
          if (op_q.op == OP_READ) begin
            data_d[slot_q] = grant_i.data;
            dirty_d[slot_q] = 1'b0;
            rdata_d = read_bytes(grant_i.data, op_q.addr, op_q.size);
          end else begin
            data_d[slot_q] = write_bytes(grant_i.data, op_q.addr, op_q.size, op_q.wdata);
            dirty_d[slot_q] = 1'b1;
          end
          demand_state_d = StDemCommit;
        end
      end
      // StDemCommit: send Commit
      StDemCommit: if (commit_hs) demand_state_d = StDemCommitAck;
      // StDemCommitAck: wait for CommitAck
      StDemCommitAck: if (cack_hs) demand_state_d = StDemDone;
      // StDemDone: send op_done
      StDemDone: if (done_hs) demand_state_d = StDemIdle;
      default: demand_state_d = StDemIdle;
    endcase

    unique case (probe_state_q)
      // StPrbIdle: ready for a probe
      StPrbIdle: begin
        if (probe_accepted) begin
          probe_d = probe_i;
          probe_cursor_valid_d = 1'b0;
          probe_state_d = StPrbScan;
        end
      end
      StPrbScan: begin
        if (!probe_found) begin
          probe_state_d = StPrbDone;
        end else if (dirty_q[probe_slot]) begin
          probe_slot_d = probe_slot;
          probe_state_d = StPrbData;
        end
      end
      // StPrbData: send one dirty line, then continue the address-ordered scan.
      StPrbData: if (presp_hs) probe_state_d = StPrbScan;
      // StPrbDone: send ProbeDone
      StPrbDone: if (presp_hs) probe_state_d = StPrbIdle;
      default: probe_state_d = StPrbIdle;
    endcase

    // ProbeS leaves a clean S copy; ProbeI invalidates. Written after the
    // demand side, which never touches the same slot in the same cycle
    // (ProbeVsInstall_A and ProbeVsHit_A below).
    if (apply) begin
      probe_cursor_d = tag_q[apply_slot];
      probe_cursor_valid_d = 1'b1;
      state_d[apply_slot] = apply_invalidate ? CACHE_I : CACHE_S;
      dirty_d[apply_slot] = 1'b0;
    end
  end

  // ---- State ----
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      for (int s = 0; s < NumSlots; s++) begin
        state_q[s] <= CACHE_I;
        dirty_q[s] <= 1'b0;
        tag_q[s] <= '0;
        data_q[s] <= '0;
      end
      next_slot_q <= '0;
      next_id_q <= '0;
      demand_state_q <= StDemIdle;
      op_q <= '0;
      line_q <= '0;
      slot_q <= '0;
      get_id_q <= '0;
      rdata_q <= '0;
      probe_state_q <= StPrbIdle;
      probe_q <= '0;
      probe_slot_q <= '0;
      probe_cursor_q <= '0;
      probe_cursor_valid_q <= 1'b0;
    end else begin
      state_q <= state_d;
      dirty_q <= dirty_d;
      tag_q <= tag_d;
      data_q <= data_d;
      next_slot_q <= next_slot_d;
      next_id_q <= next_id_d;
      demand_state_q <= demand_state_d;
      op_q <= op_d;
      line_q <= line_d;
      slot_q <= slot_d;
      get_id_q <= get_id_d;
      rdata_q <= rdata_d;
      probe_state_q <= probe_state_d;
      probe_q <= probe_d;
      probe_slot_q <= probe_slot_d;
      probe_cursor_q <= probe_cursor_d;
      probe_cursor_valid_q <= probe_cursor_valid_d;
    end
  end

`ifndef SYNTHESIS
  // Valid lines in the released line's tracked unit, the victim included.
  logic [NumSlots-1:0] release_unit_lines;
  always_comb begin
    for (int s = 0; s < NumSlots; s++) begin
      release_unit_lines[s] = state_q[s] != CACHE_I && unit_of(tag_q[s]) == unit_of(req_o.line);
    end
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // v1 has no transient states. Under global serialization the directory
  // never probes a line while this cache has a request outstanding for it.
  // This is where transient states (for example IS_D or IM_AD in the Primer's
  // chapter 8 tables) go when concurrent requests are added.
  NoProbeOnOutstanding_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_i && (demand_state_q == StDemGrant || demand_state_q == StDemCommit ||
                        demand_state_q == StDemCommitAck) |->
          !in_scope(line_q, probe_i.base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while its own request for that line is outstanding",
                AgentId, $sampled(probe_i.base));
  NoProbeOnRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_i && demand_state_q == StDemReleaseAck |->
          !in_scope(tag_q[slot_q], probe_i.base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while releasing it", AgentId, $sampled(probe_i.base));
  StoreHasM_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      grant_hs && demand_state_q == StDemGrant && op_q.op == OP_WRITE |-> grant_i.op == GRANT_M)
    else $fatal(1, "cache %0d: store granted without M permission", AgentId);
  // The demand side writes a slot on a grant, a ReleaseAck or a write hit.
  ProbeVsInstall_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      apply && grant_hs && (demand_state_q == StDemGrant || demand_state_q == StDemReleaseAck) |->
          apply_slot != slot_q &&
          !(demand_state_q == StDemGrant && grant_i.op == GRANT_M &&
            grant_i.scope == SCOPE_REGION && unit_of(tag_q[apply_slot]) == unit_of(line_q)))
    else $fatal(1, "cache %0d: probe and grant update slot %0d in one cycle", AgentId,
                $sampled(slot_q));
  ProbeVsHit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      apply && op_accepted && hit |-> apply_slot != hit_slot)
    else $fatal(1, "cache %0d: probe and a hit update slot %0d in one cycle", AgentId,
                $sampled(hit_slot));
  ReleaseLastLine_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_valid_o && (req_o.op == PUT_S || req_o.op == PUT_M) |->
          req_o.last_line == ($countones(release_unit_lines) == 1))
    else $fatal(1, "cache %0d: incorrect last_line on release", AgentId);
  ScanOrder_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      apply |-> !probe_cursor_valid_q || tag_q[apply_slot] > probe_cursor_q)
    else $fatal(1, "cache %0d: probe local effects are not in address order", AgentId);
  for (genvar s = 0; s < NumSlots; s++) begin : g_slot_check
    ProbeDoneState_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        presp_valid_o && presp_o.op == PROBE_DONE &&
        in_scope(tag_q[s], probe_q.base, probe_q.scope) |->
            !dirty_q[s] && (probe_q.op == PROBE_I ? state_q[s] == CACHE_I :
                          (state_q[s] == CACHE_I || state_q[s] == CACHE_S)))
      else $fatal(1, "cache %0d: ProbeDone before slot %0d was processed", AgentId, s);
    DirtyTransfer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dirty_q[s] && !dirty_d[s] |->
            (apply && apply_slot == slot_t'(s) && presp_hs && presp_o.op == PROBE_DATA) ||
            (grant_hs && demand_state_q == StDemReleaseAck && slot_q == slot_t'(s)))
      else $fatal(1, "cache %0d: dirty slot %0d cleared before data transfer", AgentId, s);
    PromoteSibling_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        grant_hs && demand_state_q == StDemGrant && grant_i.op == GRANT_M &&
        grant_i.scope == SCOPE_REGION && state_q[s] == CACHE_S &&
        unit_of(tag_q[s]) == unit_of(line_q) |-> state_d[s] == CACHE_M)
      else $fatal(1, "cache %0d: GrantM did not promote sibling slot %0d", AgentId, s);
    NoSilentPromotion_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        state_q[s] == CACHE_S && state_d[s] == CACHE_M |->
            grant_hs && demand_state_q == StDemGrant && grant_i.op == GRANT_M &&
            (slot_q == slot_t'(s) ||
             (grant_i.scope == SCOPE_REGION && unit_of(tag_q[s]) == unit_of(line_q))))
      else $fatal(1, "cache %0d: slot %0d promoted without matching GrantM", AgentId, s);
  end
  // verilog_format: on
`endif

endmodule
