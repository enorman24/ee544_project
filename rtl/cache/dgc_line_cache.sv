// Line/region private cache controller (protocol "Cache behavior" and "Logical
// interfaces and backpressure").
//
// Write-back, write-allocate, NumSlots slots (the agent's cpu_cache_lines or
// accel_cache_lines, set by dgc_line_top) in NumSlots / CACHE_WAYS sets. A line
// goes in set (line number) mod sets, and slot s * CACHE_WAYS + w is way w of
// set s. The state below must equal the C++ model's snapshot after every trace
// record, so the allocation and replacement rules follow
// model/src/coherence_model.cc exactly:
// - a miss on an absent line takes a way of its set. round_robin: the first
//   invalid way scanning cyclically from the set's pointer, or the pointed-to
//   way, and the pointer moves past the chosen way. tree_plru: the first
//   invalid way in way order, or the way the set's tree points to. An upgrade
//   (WRITE on S) keeps its slot and doesn't move the pointer;
// - an upgrade sends GetM, or with upgrade_grant: permission an Upgrade, whose
//   GrantM carries no data: the slot keeps its own S bytes, which equal
//   memory, and becomes M;
// - tree_plru touches a way on a hit (at op_req acceptance) and at grant
//   install, never on a release, probe or sibling promotion;
// - a full cache first releases the victim (PutM with data if dirty, else
//   PutS), waits for ReleaseAck, then sends GetS/GetM. The release takes
//   transaction ID n and the demand n+1;
// - the chosen slot stays I until the grant installs the full line, clean;
//   then the access runs (a WRITE sets dirty), then Commit, CommitAck, op_done;
// - with dirty_transfer: forward, a holder's FwdData can arrive in the grant's
//   place. It installs the same way, S for a READ and M for a WRITE, and the
//   directory then sends no grant;
// - HANDOFF completes at once (a no-op in hardware modes).
//
// Two independent FSMs share the arrays: the demand side (op_req to op_done)
// and the probe side. Probes are serviced at any time, including while this
// cache waits for its own grant: a directory replacement can ProbeI this
// cache for a different unit. Matching lines are processed in address order;
// dirty matches send ProbeData before their local change. One ProbeDone follows
// all matches (also for an empty scope).
//
// Forwarding (protocol "Direct forwarding"): a probe with forward set sends its
// target line, if dirty, to the requester as FwdData. A ProbeI then invalidates
// the line at that handshake and sends no ProbeData for it; a ProbeS sends the
// same line as ProbeData next, so memory gets it too, and downgrades it at
// that handshake. ProbeDone reports the forward. Other dirty lines of the
// scope go to the directory as ProbeData, as without forwarding.
module dgc_line_cache
  import dgc_pkg::*;
#(
  parameter int AgentId  = 0,
  parameter int NumSlots = 1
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
  // FwdData to another cache's fwd_in (routed by dgc_line_top), and from one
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
  // Measurement (dgc_line_counters)
  output cache_ev_t   ev_o
);
  localparam int SlotWidth = (NumSlots > 1) ? $clog2(NumSlots) : 1;
  localparam int Ways = CACHE_WAYS;
  localparam int Sets = NumSlots / Ways;
  localparam int WayWidth = (Ways > 1) ? $clog2(Ways) : 1;
  localparam int SetWidth = (Sets > 1) ? $clog2(Sets) : 1;
  localparam int TreeBits = (Ways > 1) ? Ways - 1 : 1;
  localparam agent_t Me = agent_t'(AgentId);
  typedef logic [SlotWidth-1:0] slot_t;
  typedef logic [WayWidth-1:0] way_t;
  typedef logic [SetWidth-1:0] set_t;
  typedef logic [TreeBits-1:0] tree_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  cache_state_e state_d[NumSlots], state_q[NumSlots];
  logic dirty_d[NumSlots], dirty_q[NumSlots];
  addr_t tag_d[NumSlots], tag_q[NumSlots];
  line_data_t data_d[NumSlots], data_q[NumSlots];
  way_t next_way_d[Sets], next_way_q[Sets];  // round_robin pointer per set
  tree_t plru_d[Sets], plru_q[Sets];  // tree_plru node bits per set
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
  logic upgrade_d, upgrade_q;  // the demand is an Upgrade, decided at op_req acceptance
  logic [WORD_W-1:0] rdata_d, rdata_q;

  // ---- Probe side ----
  typedef enum logic [2:0] {
    StPrbIdle,
    StPrbScan,
    StPrbFwd,
    StPrbData,
    StPrbDone
  } probe_state_e;
  probe_state_e probe_state_d, probe_state_q;
  probe_t probe_d, probe_q;
  slot_t probe_slot_d, probe_slot_q;
  logic probe_cursor_valid_d, probe_cursor_valid_q;
  addr_t probe_cursor_d, probe_cursor_q;
  logic forwarded_d, forwarded_q;  // this probe's FwdData was accepted

  // ---- Helpers ----
  function automatic addr_t line_of(addr_t a);
    return a & ~addr_t'(LINE_BYTES - 1);
  endfunction

  function automatic set_t set_of(addr_t line);
    return set_t'((line >> OFFSET_W) % addr_t'(Sets));
  endfunction

  function automatic slot_t slot_of(set_t set, int way);
    return slot_t'(int'(set) * Ways + way);
  endfunction

  function automatic way_t following(way_t w);
    return (int'(w) == Ways - 1) ? way_t'(0) : way_t'(int'(w) + 1);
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
  set_t op_set;
  way_t hit_way, alloc_way;
  slot_t hit_slot, alloc_slot, probe_slot;
  addr_t probe_scope_base;
  always_comb begin
    // The operation's line in a valid way of its set.
    op_set = set_of(line_of(op_req_i.addr));
    hit_found = 1'b0;
    hit_way = '0;
    for (int w = 0; w < Ways; w++) begin
      slot_t s;
      s = slot_of(op_set, w);
      if (!hit_found && state_q[s] != CACHE_I && tag_q[s] == line_of(op_req_i.addr)) begin
        hit_found = 1'b1;
        hit_way = way_t'(w);
      end
    end
    hit_slot = slot_of(op_set, int'(hit_way));
    hit = hit_found && (op_req_i.op == OP_READ || state_q[hit_slot] == CACHE_M);
    // The way an absent line takes: an invalid way if the set has one, else the
    // victim the policy names.
    invalid_found = 1'b0;
    if (TREE_PLRU) begin
      alloc_way = way_t'(plru_victim(plru_tree_t'(plru_q[op_set]), Ways));
      for (int w = Ways - 1; w >= 0; w--) begin
        if (state_q[slot_of(op_set, w)] == CACHE_I) begin
          invalid_found = 1'b1;
          alloc_way = way_t'(w);
        end
      end
    end else begin
      alloc_way = next_way_q[op_set];
      for (int k = 0; k < Ways; k++) begin
        way_t w;
        w = way_t'((int'(next_way_q[op_set]) + k) % Ways);
        if (!invalid_found && state_q[slot_of(op_set, int'(w))] == CACHE_I) begin
          invalid_found = 1'b1;
          alloc_way = w;
        end
      end
    end
    alloc_slot = slot_of(op_set, int'(alloc_way));
    // Minimum-address unprocessed match. The cursor is needed for ProbeS,
    // whose processed lines remain valid; its valid bit admits address zero.
    probe_scope_base = probe_base(probe_q.addr, probe_q.scope);
    probe_found = 1'b0;
    probe_slot = '0;
    for (int s = 0; s < NumSlots; s++) begin
      if (state_q[s] != CACHE_I && in_scope(tag_q[s], probe_scope_base, probe_q.scope)) begin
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
  logic probe_accepted, presp_hs, fwd_hs, fwd_in_hs;
  logic apply, apply_invalidate;
  slot_t apply_slot;
  // A grant or FwdData installs line_q in slot_q with this state and data.
  logic install;
  cache_state_e install_state;
  line_data_t install_data;
  // tree_plru touch of a hit or an installed slot, from the next-state logic.
  logic touch;
  set_t touch_set;
  way_t touch_way;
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
    fwd_hs = fwd_valid_o && fwd_ready_i;
    fwd_in_hs = fwd_in_valid_i && fwd_in_ready_o;
    // Process clean lines in Scan; hold dirty data until its transfer. A
    // ProbeI's forwarded line leaves in FwdData; a ProbeS's also needs ProbeData.
    apply_invalidate = probe_q.op == PROBE_I;
    if (probe_state_q == StPrbScan) begin
      apply = probe_found && !dirty_q[probe_slot];
      apply_slot = probe_slot;
    end else if (probe_state_q == StPrbFwd) begin
      apply = fwd_hs && apply_invalidate;
      apply_slot = probe_slot_q;
    end else begin
      apply = probe_state_q == StPrbData && presp_hs;
      apply_slot = probe_slot_q;
    end
    // FwdData answers the cache's own GetS or GetM: S for a READ, M for a WRITE.
    // A GrantM without data answers an Upgrade, so the slot keeps its bytes.
    install = demand_state_q == StDemGrant && (grant_hs || fwd_in_hs);
    if (fwd_in_hs) begin
      install_state = (op_q.op == OP_WRITE) ? CACHE_M : CACHE_S;
      install_data = fwd_in_i.data;
    end else begin
      install_state = (grant_i.op == GRANT_M) ? CACHE_M : CACHE_S;
      install_data = grant_i.has_data ? grant_i.data : data_q[slot_q];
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
      req_o.op = upgrade_q ? UPGRADE : (op_q.op == OP_WRITE) ? GET_M : GET_S;
      req_o.requester = Me;
      req_o.id = next_id_q;
      req_o.line = line_q;
    end

    grant_ready_o = demand_state_q == StDemReleaseAck || demand_state_q == StDemGrant;
    // Always ready while a grant is awaited, so a holder never waits on this
    // cache: with one transaction active that makes FwdData deadlock free.
    fwd_in_ready_o = demand_state_q == StDemGrant;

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
        presp_o.addr = probe_scope_base;
        presp_o.forwarded = forwarded_q;
      end
    end

    fwd_valid_o = probe_state_q == StPrbFwd;
    fwd_o = '0;
    if (fwd_valid_o) begin
      fwd_o.requester = probe_q.requester;
      fwd_o.id = probe_q.id;
      fwd_o.responder = Me;
      fwd_o.line = tag_q[probe_slot_q];
      fwd_o.data = data_q[probe_slot_q];
      fwd_o.dirty = probe_q.op == PROBE_I;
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
    // The cursor is set at the first match processed, so a clear one at
    // ProbeDone means the scan found nothing.
    ev_o.empty_probe = presp_hs && probe_state_q == StPrbDone && !probe_cursor_valid_q;
  end

  // ---- Next state ----
  always_comb begin
    state_d = state_q;
    dirty_d = dirty_q;
    tag_d = tag_q;
    data_d = data_q;
    next_way_d = next_way_q;
    plru_d = plru_q;
    touch = 1'b0;
    touch_set = '0;
    touch_way = '0;
    next_id_d = next_id_q;
    demand_state_d = demand_state_q;
    op_d = op_q;
    line_d = line_q;
    slot_d = slot_q;
    get_id_d = get_id_q;
    upgrade_d = upgrade_q;
    rdata_d = rdata_q;
    probe_state_d = probe_state_q;
    probe_d = probe_q;
    probe_slot_d = probe_slot_q;
    probe_cursor_d = probe_cursor_q;
    probe_cursor_valid_d = probe_cursor_valid_q;
    forwarded_d = forwarded_q;

    if (req_hs) begin
      next_id_d = next_id_q + 1'b1;
    end

    unique case (demand_state_q)
      // StDemIdle: ready for op_req
      StDemIdle: begin
        if (op_accepted) begin
          op_d = op_req_i;
          line_d = line_of(op_req_i.addr);
          upgrade_d = 1'b0;
          rdata_d = '0;
          if (!op_is_access) begin
            demand_state_d = StDemDone;
          end else if (hit) begin
            touch = 1'b1;
            touch_set = op_set;
            touch_way = hit_way;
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
            upgrade_d = UPGRADE_PERMISSION;  // a WRITE to an S line: Upgrade, not GetM
            demand_state_d = StDemGet;
          end else begin  // a full set releases the victim first
            slot_d = alloc_slot;
            if (!TREE_PLRU) begin
              next_way_d[op_set] = following(alloc_way);
            end
            demand_state_d = invalid_found ? StDemGet : StDemPut;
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
      // StDemGet: send GetS, GetM or Upgrade for line_q
      StDemGet: begin
        if (req_hs) begin
          get_id_d = next_id_q;
          demand_state_d = StDemGrant;
        end
      end
      // StDemGrant: wait for the grant or a holder's FwdData, install the line
      // (an Upgrade's GrantM keeps the slot's bytes), then do the access
      StDemGrant: begin
        if (install) begin
          // A coarse GrantM covers resident S siblings even if the target
          // was absent. Promote before the target store so its dirty bit survives.
          // FwdData promotes nothing: it answers only a requester that holds no
          // line of the unit, or with sectored entries not the target
          // (FwdNoSiblings_A), and a sectored grant never promotes.
          if (grant_hs && grant_i.scope == SCOPE_REGION && grant_i.op == GRANT_M) begin
            for (int s = 0; s < NumSlots; s++) begin
              if (state_q[s] == CACHE_S && unit_of(tag_q[s]) == unit_of(line_q)) begin
                state_d[s] = CACHE_M;
              end
            end
          end
          state_d[slot_q] = install_state;
          tag_d[slot_q] = line_q;
          touch = 1'b1;
          touch_set = set_of(line_q);
          touch_way = way_t'(int'(slot_q) % Ways);
          if (op_q.op == OP_READ) begin
            data_d[slot_q] = install_data;
            dirty_d[slot_q] = 1'b0;
            rdata_d = read_bytes(install_data, op_q.addr, op_q.size);
          end else begin
            data_d[slot_q] = write_bytes(install_data, op_q.addr, op_q.size, op_q.wdata);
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
          forwarded_d = 1'b0;
          probe_state_d = StPrbScan;
        end
      end
      // StPrbScan: process the next match, or finish when none is left
      StPrbScan: begin
        if (!probe_found) begin
          probe_state_d = StPrbDone;
        end else if (dirty_q[probe_slot]) begin
          probe_slot_d = probe_slot;
          // The dirty target of a demand probe goes to the requester.
          probe_state_d = (probe_q.forward && tag_q[probe_slot] == probe_q.addr) ? StPrbFwd :
                                                                                   StPrbData;
        end
      end
      // StPrbFwd: send the dirty target line to the requester. A ProbeS still
      // owes the directory the same line, so memory matches the S copies.
      StPrbFwd: begin
        if (fwd_hs) begin
          forwarded_d = 1'b1;
          probe_state_d = (probe_q.op == PROBE_I) ? StPrbScan : StPrbData;
        end
      end
      // StPrbData: send one dirty line, then continue the address-ordered scan.
      StPrbData: if (presp_hs) probe_state_d = StPrbScan;
      // StPrbDone: send ProbeDone
      StPrbDone: if (presp_hs) probe_state_d = StPrbIdle;
      default: probe_state_d = StPrbIdle;
    endcase

    if (TREE_PLRU && touch) begin
      plru_d[touch_set] = tree_t'(plru_touch(plru_tree_t'(plru_q[touch_set]), Ways, touch_way));
    end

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
      for (int s = 0; s < Sets; s++) begin
        next_way_q[s] <= '0;
        plru_q[s] <= '0;
      end
      next_id_q <= '0;
      demand_state_q <= StDemIdle;
      op_q <= '0;
      line_q <= '0;
      slot_q <= '0;
      get_id_q <= '0;
      upgrade_q <= 1'b0;
      rdata_q <= '0;
      probe_state_q <= StPrbIdle;
      probe_q <= '0;
      probe_slot_q <= '0;
      probe_cursor_q <= '0;
      probe_cursor_valid_q <= 1'b0;
      forwarded_q <= 1'b0;
    end else begin
      state_q <= state_d;
      dirty_q <= dirty_d;
      tag_q <= tag_d;
      data_q <= data_d;
      next_way_q <= next_way_d;
      plru_q <= plru_d;
      next_id_q <= next_id_d;
      demand_state_q <= demand_state_d;
      op_q <= op_d;
      line_q <= line_d;
      slot_q <= slot_d;
      get_id_q <= get_id_d;
      upgrade_q <= upgrade_d;
      rdata_q <= rdata_d;
      probe_state_q <= probe_state_d;
      probe_q <= probe_d;
      probe_slot_q <= probe_slot_d;
      probe_cursor_q <= probe_cursor_d;
      probe_cursor_valid_q <= probe_cursor_valid_d;
      forwarded_q <= forwarded_d;
    end
  end

`ifndef SYNTHESIS
  // Valid lines in the released line's tracked unit, the victim included.
  logic [NumSlots-1:0] release_unit_lines;
  addr_t incoming_probe_base;
  always_comb begin
    for (int s = 0; s < NumSlots; s++) begin
      release_unit_lines[s] = state_q[s] != CACHE_I && unit_of(tag_q[s]) == unit_of(req_o.line);
    end
    incoming_probe_base = probe_base(probe_i.addr, probe_i.scope);
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // v1 has no transient states. Under global serialization the directory
  // never probes a line while this cache has a request outstanding for it.
  // This is where transient states (for example IS_D or IM_AD in the Primer's
  // chapter 8 tables) go when concurrent requests are added.
  NoProbeOnOutstanding_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_i && (demand_state_q == StDemGrant || demand_state_q == StDemCommit ||
                        demand_state_q == StDemCommitAck) |->
          !in_scope(line_q, incoming_probe_base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while its own request for that line is outstanding",
                AgentId, $sampled(incoming_probe_base));
  NoProbeOnRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_i && demand_state_q == StDemReleaseAck |->
          !in_scope(tag_q[slot_q], incoming_probe_base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while releasing it", AgentId,
                $sampled(incoming_probe_base));
  // A store installs M: GrantM from the directory, or FwdData marked dirty.
  StoreHasM_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      install && op_q.op == OP_WRITE |-> (grant_hs ? grant_i.op == GRANT_M : fwd_in_i.dirty))
    else $fatal(1, "cache %0d: store granted without M permission", AgentId);
  // The demand side writes a slot on a grant, FwdData, a ReleaseAck or a write hit.
  ProbeVsInstall_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      apply && (install || (grant_hs && demand_state_q == StDemReleaseAck)) |->
          apply_slot != slot_q &&
          !(demand_state_q == StDemGrant && grant_hs && grant_i.op == GRANT_M &&
            grant_i.scope == SCOPE_REGION && unit_of(tag_q[apply_slot]) == unit_of(line_q)))
    else $fatal(1, "cache %0d: probe and grant update slot %0d in one cycle", AgentId,
                $sampled(slot_q));
  // A GrantM without data answers only an Upgrade, whose slot still holds the
  // line in S: nothing can invalidate it while the one active transaction is
  // this cache's own.
  PermissionGrant_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      grant_hs && demand_state_q == StDemGrant && !grant_i.has_data |->
          upgrade_q && grant_i.op == GRANT_M && state_q[slot_q] == CACHE_S &&
          tag_q[slot_q] == line_q)
    else $fatal(1, "cache %0d: GrantM without data for 0x%h, Upgrade %0d, slot %0d state %0d",
                AgentId, $sampled(line_q), $sampled(upgrade_q), $sampled(slot_q),
                $sampled(state_q[slot_q]));
  // FwdData answers only a data miss, so it installs into an invalid slot.
  FwdIntoInvalid_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      fwd_in_hs |-> state_q[slot_q] == CACHE_I)
    else $fatal(1, "cache %0d: FwdData for 0x%h installs over valid slot %0d", AgentId,
                $sampled(line_q), $sampled(slot_q));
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
  // Replacement state changes only as the configured policy says: a
  // round_robin pointer on a new allocation in its set, tree bits on a touch.
  // The expected set and line of a touch come from the operation or the held
  // line, not from touch_set and touch_way: a touch must update exactly that
  // set, and the touched way must hold the line after the edge (the hit slot,
  // or the slot just installed).
  set_t touch_expected_set;
  addr_t touch_expected_line;
  assign touch_expected_set = demand_state_q == StDemIdle ? op_set : set_of(line_q);
  assign touch_expected_line = demand_state_q == StDemIdle ? line_of(op_req_i.addr) : line_q;
  // DGC_NO_SLOT_SVA leaves out the per-set and per-slot checks, one assertion per
  // set or slot, which make VCS compile for hours at headline sizes (tb/sim/README.md).
`ifndef DGC_NO_SLOT_SVA
  for (genvar s = 0; s < Sets; s++) begin : g_set_check
    PointerOnAllocation_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        next_way_d[s] != next_way_q[s] |->
            !TREE_PLRU && op_accepted && op_is_access && !hit_found && op_set == set_t'(s))
      else $fatal(1, "cache %0d: set %0d pointer moved without an allocation", AgentId, s);
    TreeOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        plru_d[s] != plru_q[s] |-> TREE_PLRU && touch && touch_expected_set == set_t'(s))
      else $fatal(1, "cache %0d: set %0d tree changed without a touch", AgentId, s);
  end
`endif
  TreeUpdatesOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      TREE_PLRU && touch |->
          plru_d[touch_expected_set] ==
              tree_t'(plru_touch(plru_tree_t'(plru_q[touch_expected_set]), Ways, touch_way)))
    else $fatal(1, "cache %0d: set %0d tree not updated by a touch", AgentId,
                $sampled(touch_expected_set));
  TouchHoldsLine_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      touch |->
          state_d[slot_of(touch_expected_set, int'(touch_way))] != CACHE_I &&
          tag_d[slot_of(touch_expected_set, int'(touch_way))] == touch_expected_line)
    else $fatal(1, "cache %0d: set %0d touched way %0d does not hold 0x%h", AgentId,
                $sampled(touch_expected_set), $sampled(touch_way), $sampled(touch_expected_line));
  // A miss takes a slot of its set, where the grant installs the line later,
  // and the set's round_robin pointer moves past that slot's way.
  PointerAdvances_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      !TREE_PLRU && op_accepted && op_is_access && !hit_found |->
          int'(slot_d) / Ways == int'(op_set) &&
          next_way_d[op_set] == following(way_t'(int'(slot_d) % Ways)))
    else $fatal(1, "cache %0d: set %0d pointer not advanced past the allocated slot %0d", AgentId,
                $sampled(op_set), $sampled(slot_d));
`ifndef DGC_NO_SLOT_SVA
  for (genvar s = 0; s < NumSlots; s++) begin : g_slot_check
    // Lookups search only a line's set, so every valid line must be there.
    SlotInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        state_q[s] != CACHE_I |-> int'(set_of(tag_q[s])) == s / Ways)
      else $fatal(1, "cache %0d: slot %0d holds 0x%h outside its set", AgentId, s,
                  $sampled(tag_q[s]));
    ProbeDoneState_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        presp_valid_o && presp_o.op == PROBE_DONE &&
        in_scope(tag_q[s], probe_scope_base, probe_q.scope) |->
            !dirty_q[s] && (probe_q.op == PROBE_I ? state_q[s] == CACHE_I :
                          (state_q[s] == CACHE_I || state_q[s] == CACHE_S)))
      else $fatal(1, "cache %0d: ProbeDone before slot %0d was processed", AgentId, s);
    DirtyTransfer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dirty_q[s] && !dirty_d[s] |->
            (apply && apply_slot == slot_t'(s) && presp_hs && presp_o.op == PROBE_DATA) ||
            (apply && apply_slot == slot_t'(s) && fwd_hs && probe_q.op == PROBE_I) ||
            (grant_hs && demand_state_q == StDemReleaseAck && slot_q == slot_t'(s)))
      else $fatal(1, "cache %0d: dirty slot %0d cleared before data transfer", AgentId, s);
    // A forward happens only when another agent is the unit's M owner, so this
    // cache is not registered and holds no line of the unit: nothing to promote.
    // A sectored owner is the target line's alone, so the requester may hold
    // other lines of the region, but not the target.
    FwdNoSiblings_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        fwd_in_hs && state_q[s] != CACHE_I |->
            (SECTORED ? tag_q[s] != line_q : unit_of(tag_q[s]) != unit_of(line_q)))
      else $fatal(1, "cache %0d: FwdData for 0x%h while slot %0d holds a line of its unit",
                  AgentId, $sampled(line_q), s);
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
`endif
  // verilog_format: on
`endif

endmodule
