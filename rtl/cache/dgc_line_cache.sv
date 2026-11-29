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
//   transaction ID n and the demand n+1. With clean_eviction: silent a clean
//   victim is invalidated at op_req acceptance with no message and no ID, so
//   the directory keeps it registered (protocol "Silent clean evictions");
// - the chosen slot stays I until the grant installs the full line, clean;
//   then the access runs (a WRITE sets dirty), then Commit, CommitAck, op_done;
// - with dirty_transfer: forward, a holder's FwdData can arrive in the grant's
//   place. It installs the same way, S for a READ and M for a WRITE, and the
//   directory then sends no grant;
// - HANDOFF completes at once (a no-op in hardware modes);
// - owner bypass (dual mode, protocol "Owner bypass"): a table of region tags
//   in BYPASS_ENTRIES / BYPASS_WAYS sets, by region number, with the cache's
//   allocation rules. A GrantM with bypass_grant installs its region's tag
//   (a full set drops its victim silently). A data miss whose region's tag is
//   held, checked after any victim's release, reads memory itself (MemRead,
//   which takes the next transaction ID, then MemData) and installs the line
//   M and clean, then does the access and completes: no directory message.
//   tree_plru touches a tag at install and on each miss it serves. A tag is
//   dropped by a probe with revoke, by a sweep (a REGION ProbeI, which skips
//   the lines its mask names), and by a release whose last_line bit, computed
//   over the region, says the owner holds nothing else there;
// - region buffer (coarse region mode, protocol "Region buffer"): the same
//   table, each tag with a permission bit, S or M. Every grant install, or a
//   FwdData in the grant's place, installs its region's tag at the grant's
//   permission, or upgrades a held S tag in place (touched, no way taken). A
//   tag serves a data miss's READ, and an M tag also its WRITE; the fill
//   installs the line at the tag's permission, clean. A ProbeS downgrades the
//   tag to S, a ProbeI drops it, and so does a release with last_line set;
// - the owner bypass's resync (protocol "Resync at revocation"): at a revoke
//   probe's acceptance the cache takes the held mask, its valid lines of the
//   probe's region, and returns it in that probe's ProbeDone.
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
  // Memory, for owner bypass fills only (arbitrated in dgc_line_top)
  output logic        mem_req_valid_o,
  input  logic        mem_req_ready_i,
  output mem_req_t    mem_req_o,
  input  logic        mem_resp_valid_i,
  output logic        mem_resp_ready_o,
  input  mem_resp_t   mem_resp_i,
  // Measurement (dgc_line_counters)
  output cache_ev_t   ev_o,
  output logic        silent_evict_o
);
  localparam int SlotWidth = (NumSlots > 1) ? $clog2(NumSlots) : 1;
  localparam int Ways = CACHE_WAYS;
  localparam int Sets = NumSlots / Ways;
  localparam int WayWidth = (Ways > 1) ? $clog2(Ways) : 1;
  localparam int SetWidth = (Sets > 1) ? $clog2(Sets) : 1;
  localparam int TreeBits = (Ways > 1) ? Ways - 1 : 1;
  localparam agent_t Me = agent_t'(AgentId);
  localparam bit SilentEviction = dgc_cfg_pkg::CFG_CLEAN_EVICTION_SILENT;
  typedef logic [SlotWidth-1:0] slot_t;
  typedef logic [WayWidth-1:0] way_t;
  typedef logic [SetWidth-1:0] set_t;
  typedef logic [TreeBits-1:0] tree_t;
  // The owner bypass's or region buffer's tag table; one placeholder slot that
  // never becomes valid with both off.
  localparam int BypassSlots = int'(BYPASS_ENTRIES);
  localparam int BypassWays = BYPASS_WAYS;
  localparam int BypassSets = BypassSlots / BypassWays;
  localparam int BypassWayWidth = (BypassWays > 1) ? $clog2(BypassWays) : 1;
  localparam int BypassSetWidth = (BypassSets > 1) ? $clog2(BypassSets) : 1;
  localparam int BypassTreeBits = (BypassWays > 1) ? BypassWays - 1 : 1;
  localparam int RegionShift = $clog2(REGION_BYTES);
  typedef logic [BypassWayWidth-1:0] bypass_way_t;
  typedef logic [BypassSetWidth-1:0] bypass_set_t;
  typedef logic [BypassTreeBits-1:0] bypass_tree_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  cache_state_e state_d[NumSlots], state_q[NumSlots];
  logic dirty_d[NumSlots], dirty_q[NumSlots];
  addr_t tag_d[NumSlots], tag_q[NumSlots];
  line_data_t data_d[NumSlots], data_q[NumSlots];
  way_t next_way_d[Sets], next_way_q[Sets];  // round_robin pointer per set
  tree_t plru_d[Sets], plru_q[Sets];  // tree_plru node bits per set
  id_t next_id_d, next_id_q;
  // Bypass tags: a valid bit, a region base and (region buffer only, else 0)
  // an M permission bit per slot, and each set's replacement state.
  logic bypass_valid_d[BypassSlots], bypass_valid_q[BypassSlots];
  addr_t bypass_base_d[BypassSlots], bypass_base_q[BypassSlots];
  logic bypass_m_d[BypassSlots], bypass_m_q[BypassSlots];
  bypass_way_t bypass_next_way_d[BypassSets], bypass_next_way_q[BypassSets];
  bypass_tree_t bypass_plru_d[BypassSets], bypass_plru_q[BypassSets];

  // ---- Demand side ----
  // StDemMemRead and StDemMemData are the bypass fill.
  typedef enum logic [3:0] {
    StDemIdle,
    StDemPut,
    StDemReleaseAck,
    StDemGet,
    StDemGrant,
    StDemCommit,
    StDemCommitAck,
    StDemDone,
    StDemMemRead,
    StDemMemData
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
  // The resync's held mask, sent in ProbeDone: the region lines this cache
  // held when it accepted a revoke probe, before the probe changed any; zero
  // for any other probe.
  region_presence_t held_mask_d, held_mask_q;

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

  // The bypass table's set for a line's region: the region number mod sets.
  function automatic bypass_set_t bypass_set_of(addr_t line);
    return bypass_set_t'((line >> RegionShift) % addr_t'(BypassSets));
  endfunction

  // A sweep skips the lines its mask names: a line entry covers them, so they
  // stay valid. Only a dual REGION probe is a sweep; outside dual the mask has
  // one unused bit.
  function automatic logic sweep_masked(probe_t p, addr_t line);
    return DUAL_MODE && p.scope == SCOPE_REGION && p.sweep_mask[(line-region_of(line))>>OFFSET_W];
  endfunction

  // The lines of the region at base this cache holds, S or M: bit i is line i.
  // Under serialization only the accepted probe can change them before the
  // split's Commit, and a revoke probe changes only its target, so this scan
  // at acceptance is exact.
  function automatic region_presence_t held_lines(addr_t base);
    region_presence_t held;
    held = '0;
    for (int s = 0; s < NumSlots; s++) begin
      if (state_q[s] != CACHE_I && region_of(tag_q[s]) == base) begin
        held[(tag_q[s]-base)>>OFFSET_W] = 1'b1;
      end
    end
    return held;
  endfunction

  function automatic int bypass_slot_of(bypass_set_t set, int way);
    return int'(set) * BypassWays + way;
  endfunction

  function automatic bypass_way_t bypass_following(bypass_way_t w);
    return (int'(w) == BypassWays - 1) ? bypass_way_t'(0) : bypass_way_t'(int'(w) + 1);
  endfunction

  // Whether the tag of line's region is held, in which way of its set, and
  // with its M bit.
  typedef struct packed {
    logic hit;
    logic m;
    bypass_way_t way;
  } bypass_find_t;
  function automatic bypass_find_t bypass_find(addr_t line);
    bypass_find_t found;
    found = '0;
    for (int w = 0; w < BypassWays; w++) begin
      int s;
      s = bypass_slot_of(bypass_set_of(line), w);
      if (!found.hit && bypass_valid_q[s] && bypass_base_q[s] == region_of(line)) begin
        found.hit = 1'b1;
        found.m = bypass_m_q[s];
        found.way = bypass_way_t'(w);
      end
    end
    return found;
  endfunction

  // The span a release's last_line bit covers: the unit, or with the owner
  // bypass the region, so that the release of the owner's last line of a
  // granted or revoked region frees its entry (protocol "Releases and
  // lingering entries").
  function automatic addr_t release_span_of(addr_t line);
    return OWNER_BYPASS ? region_of(line) : unit_of(line);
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
  // The bypass table lookup, of the accepted operation's line in StDemIdle and
  // of line_q otherwise: whether its region's tag is held, in which way and
  // with which M bit, whether it serves that operation, and the way a new tag
  // would take.
  addr_t bypass_line;
  op_e bypass_op;
  bypass_set_t bypass_set;
  logic bypass_hit, bypass_hit_m, bypass_serves, bypass_invalid_found;
  bypass_way_t bypass_hit_way, bypass_alloc_way;
  addr_t drop_line;
  bypass_find_t drop_found;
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
      logic in_probe;
      in_probe = state_q[s] != CACHE_I && in_scope(tag_q[s], probe_scope_base, probe_q.scope);
      if (in_probe && !sweep_masked(probe_q, tag_q[s])) begin
        if ((!probe_cursor_valid_q || tag_q[s] > probe_cursor_q) &&
            (!probe_found || tag_q[s] < tag_q[probe_slot])) begin
          probe_found = 1'b1;
          probe_slot = slot_t'(s);
        end
      end
    end
    bypass_line = (demand_state_q == StDemIdle) ? line_of(op_req_i.addr) : line_q;
    bypass_op = (demand_state_q == StDemIdle) ? op_req_i.op : op_q.op;
    bypass_set = bypass_set_of(bypass_line);
    {bypass_hit, bypass_hit_m, bypass_hit_way} = bypass_find(bypass_line);
    // An owner bypass tag serves any data miss. A region buffer S tag serves
    // only reads: a write must invalidate the region's other sharers.
    bypass_serves = bypass_hit && (!REGION_BUFFER || bypass_op == OP_READ || bypass_hit_m);
    // A tag drop's line: an accepted probe's, else the released victim's.
    drop_line = (probe_valid_i && probe_ready_o) ? probe_i.addr : tag_q[slot_q];
    drop_found = bypass_find(drop_line);
    // As a cache allocation: an invalid way, else the policy's victim.
    bypass_invalid_found = 1'b0;
    if (TREE_PLRU) begin
      bypass_alloc_way =
          bypass_way_t'(plru_victim(plru_tree_t'(bypass_plru_q[bypass_set]), BypassWays));
      for (int w = BypassWays - 1; w >= 0; w--) begin
        if (!bypass_valid_q[bypass_slot_of(bypass_set, w)]) begin
          bypass_invalid_found = 1'b1;
          bypass_alloc_way = bypass_way_t'(w);
        end
      end
    end else begin
      bypass_alloc_way = bypass_next_way_q[bypass_set];
      for (int k = 0; k < BypassWays; k++) begin
        bypass_way_t w;
        w = bypass_way_t'((int'(bypass_next_way_q[bypass_set]) + k) % BypassWays);
        if (!bypass_invalid_found && !bypass_valid_q[bypass_slot_of(bypass_set, int'(w))]) begin
          bypass_invalid_found = 1'b1;
          bypass_alloc_way = w;
        end
      end
    end
  end

  // ---- Handshakes and the probe's local effect ----
  logic op_accepted, op_is_access, done_hs, req_hs, grant_hs, commit_hs, cack_hs;
  logic probe_accepted, presp_hs, fwd_hs, fwd_in_hs, mem_req_hs, mem_resp_hs;
  logic apply, apply_invalidate;
  slot_t apply_slot;
  // An accepted miss whose victim is clean, dropped without a release.
  logic silent_evict;
  // A grant, FwdData or bypass MemData installs line_q in slot_q with this
  // state and data.
  logic install;
  cache_state_e install_state;
  line_data_t install_data;
  // tree_plru touch of a hit or an installed slot, from the next-state logic.
  logic touch;
  set_t touch_set;
  way_t touch_way;
  // tree_plru touch of bypass tag way bypass_touch_way in bypass_set.
  logic bypass_touch;
  bypass_way_t bypass_touch_way;
  // A tag drop of drop_line's region: a revoke probe, a sweep or a region
  // buffer ProbeI at its acceptance, or a release with last_line set at its
  // handshake. A region buffer ProbeS at its acceptance downgrades the tag.
  logic bypass_drop, bypass_downgrade;
  // A tag install or in-place upgrade in the install cycle: a grant bit, or
  // with the region buffer every grant or FwdData install.
  logic bypass_install;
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
    mem_req_hs = mem_req_valid_o && mem_req_ready_i;
    mem_resp_hs = mem_resp_valid_i && mem_resp_ready_o;
    // In dual mode only a sweep has REGION scope; in coarse region mode every
    // probe has, so there the probe's type decides. In region mode the
    // last_line span is the unit, which is the region.
    bypass_drop = (OWNER_BYPASS && probe_accepted &&
                   (probe_i.revoke || probe_i.scope == SCOPE_REGION)) ||
                  (REGION_BUFFER && probe_accepted && probe_i.op == PROBE_I) ||
                  (BYPASS_TABLE && demand_state_q == StDemPut && req_hs && req_o.last_line);
    bypass_downgrade = REGION_BUFFER && probe_accepted && probe_i.op == PROBE_S;
    silent_evict = SilentEviction && op_accepted && op_is_access && !hit_found && !invalid_found &&
                   !dirty_q[alloc_slot];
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
    // A GrantM without data answers an Upgrade, so the slot keeps its bytes. A
    // bypass fill installs M, as a region GrantM does, except under a region
    // buffer S tag, which the fill finds unchanged (no probe reaches a filling
    // cache, NoProbeDuringFill_A).
    install = (demand_state_q == StDemGrant && (grant_hs || fwd_in_hs)) ||
              (demand_state_q == StDemMemData && mem_resp_hs);
    bypass_install = (grant_hs && grant_i.bypass_grant) ||
                     (REGION_BUFFER && install && demand_state_q == StDemGrant);
    if (demand_state_q == StDemMemData) begin
      install_state = (REGION_BUFFER && !bypass_hit_m) ? CACHE_S : CACHE_M;
      install_data = mem_resp_i.data;
    end else if (fwd_in_hs) begin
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
          if (release_span_of(tag_q[s]) == release_span_of(tag_q[slot_q])) begin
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
      // A write to an S copy keeps its S slot until the grant, while a data
      // miss's slot is I. The one active operation is this cache's, so nothing
      // changes the slot before the GetM is accepted.
      req_o.held = NON_INCLUSIVE && req_o.op == GET_M && state_q[slot_q] == CACHE_S;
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

    mem_req_valid_o = BYPASS_TABLE && demand_state_q == StDemMemRead;
    mem_req_o = '0;
    if (mem_req_valid_o) begin
      mem_req_o.op = MEM_READ;
      mem_req_o.requester = Me;
      mem_req_o.id = next_id_q;
      mem_req_o.line = line_q;
    end
    mem_resp_ready_o = BYPASS_TABLE && demand_state_q == StDemMemData;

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
        presp_o.held_mask = held_mask_q;
        // A search probe has LINE scope, so a processed match is its target,
        // and only this probe changes the target before its ProbeDone: the
        // cursor says whether the target was held at acceptance.
        presp_o.held = NON_INCLUSIVE && probe_q.search && probe_cursor_valid_q;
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
    silent_evict_o = silent_evict;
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
    bypass_valid_d = bypass_valid_q;
    bypass_base_d = bypass_base_q;
    bypass_m_d = bypass_m_q;
    bypass_next_way_d = bypass_next_way_q;
    bypass_plru_d = bypass_plru_q;
    bypass_touch = 1'b0;
    bypass_touch_way = bypass_hit_way;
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
    held_mask_d = held_mask_q;

    // A bypass MemRead takes an ID like a request, as the model's does.
    if (req_hs || mem_req_hs) begin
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
          end else begin  // a full set releases the victim first, or drops it silently
            slot_d = alloc_slot;
            if (!TREE_PLRU) begin
              next_way_d[op_set] = following(alloc_way);
            end
            if (silent_evict) begin
              state_d[alloc_slot] = CACHE_I;
            end
            if (invalid_found || silent_evict) begin
              // With no victim to release, a serving tag serves the miss now.
              bypass_touch = bypass_serves;
              demand_state_d = bypass_serves ? StDemMemRead : StDemGet;
            end else begin
              demand_state_d = StDemPut;
            end
          end
        end
      end
      // StDemPut: send PutS or PutM for the victim in slot_q
      StDemPut: if (req_hs) demand_state_d = StDemReleaseAck;
      // StDemReleaseAck: wait for ReleaseAck, keeping the victim until then.
      // The tag is checked after the release, which can drop it.
      StDemReleaseAck: begin
        if (grant_hs) begin
          state_d[slot_q] = CACHE_I;
          dirty_d[slot_q] = 1'b0;
          bypass_touch = bypass_serves;
          demand_state_d = bypass_serves ? StDemMemRead : StDemGet;
        end
      end
      // StDemMemRead: send the bypass MemRead of line_q
      StDemMemRead: if (mem_req_hs) demand_state_d = StDemMemData;
      // StDemGet: send GetS, GetM or Upgrade for line_q
      StDemGet: begin
        if (req_hs) begin
          get_id_d = next_id_q;
          demand_state_d = StDemGrant;
        end
      end
      // StDemGrant: wait for the grant or a holder's FwdData, install the line
      // (an Upgrade's GrantM keeps the slot's bytes), then do the access.
      // StDemMemData: the same for a bypass fill's MemData, which completes the
      // operation with no Commit.
      StDemGrant, StDemMemData: begin
        if (install) begin
          // A grant bit installs the region's tag (TagAbsentAtGrant_A). With
          // the region buffer the grant's type is the region permission the
          // entry publishes at Commit, so the tag takes it: a held tag (S,
          // met by a GrantM) is upgraded in place.
          if (bypass_install) begin
            if (bypass_hit) begin
              bypass_m_d[bypass_slot_of(bypass_set, int'(bypass_hit_way))] =
                  REGION_BUFFER && install_state == CACHE_M;
            end else begin
              bypass_valid_d[bypass_slot_of(bypass_set, int'(bypass_alloc_way))] = 1'b1;
              bypass_base_d[bypass_slot_of(bypass_set, int'(bypass_alloc_way))] = region_of(line_q);
              bypass_m_d[bypass_slot_of(bypass_set, int'(bypass_alloc_way))] =
                  REGION_BUFFER && install_state == CACHE_M;
              if (!TREE_PLRU) begin
                bypass_next_way_d[bypass_set] = bypass_following(bypass_alloc_way);
              end
              bypass_touch_way = bypass_alloc_way;
            end
            bypass_touch = 1'b1;
          end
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
          demand_state_d = (demand_state_q == StDemMemData) ? StDemDone : StDemCommit;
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
          held_mask_d = '0;
          if (BYPASS_RESYNC && probe_i.revoke) begin
            held_mask_d = held_lines(region_of(probe_i.addr));
          end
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
    if (TREE_PLRU && bypass_touch) begin
      plru_tree_t tree;
      tree = plru_touch(plru_tree_t'(bypass_plru_q[bypass_set]), BypassWays, bypass_touch_way);
      bypass_plru_d[bypass_set] = bypass_tree_t'(tree);
    end
    // A drop or downgrade moves no replacement state, like a directory free. A
    // release's last_line proves the cache holds nothing else in the region,
    // whose registration the release ends (a granted dual entry is freed), so
    // the cache gives up the tag as it sends it; the miss then checks the
    // table after the ReleaseAck.
    if (bypass_drop && drop_found.hit) begin
      bypass_valid_d[bypass_slot_of(bypass_set_of(drop_line), int'(drop_found.way))] = 1'b0;
    end
    if (bypass_downgrade && drop_found.hit) begin
      bypass_m_d[bypass_slot_of(bypass_set_of(drop_line), int'(drop_found.way))] = 1'b0;
    end

    // ProbeS leaves a clean S copy; ProbeI invalidates. Written after the
    // demand side, which never touches the same slot in the same cycle
    // (ProbeVsInstall_A, ProbeVsHit_A and ProbeVsSilentEviction_A below).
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
      for (int s = 0; s < BypassSlots; s++) begin
        bypass_valid_q[s] <= 1'b0;
        bypass_base_q[s] <= '0;
        bypass_m_q[s] <= 1'b0;
      end
      for (int s = 0; s < BypassSets; s++) begin
        bypass_next_way_q[s] <= '0;
        bypass_plru_q[s] <= '0;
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
      held_mask_q <= '0;
    end else begin
      state_q <= state_d;
      dirty_q <= dirty_d;
      tag_q <= tag_d;
      data_q <= data_d;
      next_way_q <= next_way_d;
      plru_q <= plru_d;
      bypass_valid_q <= bypass_valid_d;
      bypass_base_q <= bypass_base_d;
      bypass_m_q <= bypass_m_d;
      bypass_next_way_q <= bypass_next_way_d;
      bypass_plru_q <= bypass_plru_d;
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
      held_mask_q <= held_mask_d;
    end
  end

`ifndef SYNTHESIS
  // Valid lines in the span the released line's last_line bit covers, the
  // victim included: the region with the owner bypass on, else the unit.
  // Computed apart from release_span_of, so ReleaseLastLine_A also checks it.
  localparam longint unsigned ReleaseSpanBytes = OWNER_BYPASS ? REGION_BYTES : UNIT_BYTES;
  logic [NumSlots-1:0] release_unit_lines;
  addr_t incoming_probe_base;
  always_comb begin
    for (int s = 0; s < NumSlots; s++) begin
      release_unit_lines[s] = state_q[s] != CACHE_I &&
          tag_q[s] / ReleaseSpanBytes == req_o.line / ReleaseSpanBytes;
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
                        demand_state_q == StDemCommitAck || demand_state_q == StDemMemRead ||
                        demand_state_q == StDemMemData) |->
          !in_scope(line_q, incoming_probe_base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while its own request for that line is outstanding",
                AgentId, $sampled(incoming_probe_base));
  NoProbeOnRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_i && demand_state_q == StDemReleaseAck |->
          !in_scope(tag_q[slot_q], incoming_probe_base, probe_i.scope))
    else $fatal(1, "cache %0d: probe for 0x%h while releasing it", AgentId,
                $sampled(incoming_probe_base));
  // The directory is idle for the whole of a bypass fill (the victim's release
  // ended at ReleaseAck), so no probe of any scope reaches the filling cache.
  NoProbeDuringFill_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      demand_state_q inside {StDemMemRead, StDemMemData} |-> !probe_valid_i)
    else $fatal(1, "cache %0d: probe for 0x%h during a bypass fill", AgentId,
                $sampled(incoming_probe_base));
  // A store installs M: GrantM from the directory, FwdData marked dirty, or a
  // bypass fill.
  StoreHasM_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      install && op_q.op == OP_WRITE |->
          (grant_hs ? grant_i.op == GRANT_M :
           fwd_in_hs ? fwd_in_i.dirty : install_state == CACHE_M))
    else $fatal(1, "cache %0d: store granted without M permission", AgentId);
  // The resync's held mask, found apart from the design's scan, by division:
  // taken at each probe's acceptance (a revoke probe's region lines held, S or
  // M; zero for any other probe, or without the resync) and carried by that
  // probe's ProbeDone. Every other response carries zero.
  region_presence_t exp_held_mask, exp_held_mask_q;
  always_comb begin
    exp_held_mask = '0;
    for (int s = 0; s < NumSlots && BYPASS_RESYNC; s++) begin
      if (probe_i.revoke && state_q[s] != CACHE_I &&
          tag_q[s] / REGION_BYTES == probe_i.addr / REGION_BYTES) begin
        exp_held_mask[(tag_q[s]%REGION_BYTES)/LINE_BYTES] = 1'b1;
      end
    end
  end
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      exp_held_mask_q <= '0;
    end else if (probe_accepted) begin
      exp_held_mask_q <= exp_held_mask;
    end
  end
  HeldMask_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      presp_valid_o |-> presp_o.held_mask == (presp_o.op == PROBE_DONE ? exp_held_mask_q : '0))
    else $fatal(1, "cache %0d: response op %0d for 0x%h has held mask %b; the ProbeDone's is %b",
                AgentId, $sampled(presp_o.op), $sampled(presp_o.addr), $sampled(presp_o.held_mask),
                $sampled(exp_held_mask_q));
  // The non-inclusive held bits, found apart from the design: whether a valid
  // slot holds the incoming probe's line (every slot searched), latched at
  // acceptance for a search probe, and whether a valid slot of line_q's set
  // holds it in S. A GetM carries held exactly when the requester holds its
  // target in S; a ProbeDone exactly when it answers a search probe whose
  // target was held at acceptance; nothing else carries it.
  logic probe_line_held, exp_held_q, getm_from_s;
  always_comb begin
    probe_line_held = 1'b0;
    for (int s = 0; s < NumSlots; s++) begin
      if (state_q[s] != CACHE_I && tag_q[s] == probe_i.addr) begin
        probe_line_held = 1'b1;
      end
    end
    getm_from_s = 1'b0;
    for (int w = 0; w < Ways; w++) begin
      slot_t s;
      s = slot_of(set_of(line_q), w);
      if (state_q[s] == CACHE_S && tag_q[s] == line_q) begin
        getm_from_s = 1'b1;
      end
    end
  end
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      exp_held_q <= 1'b0;
    end else if (probe_accepted) begin
      exp_held_q <= NON_INCLUSIVE && probe_i.search && probe_line_held;
    end
  end
  HeldBit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      (req_valid_o |-> req_o.held == (NON_INCLUSIVE && req_o.op == GET_M && getm_from_s)) and
      (presp_valid_o |-> presp_o.held == (presp_o.op == PROBE_DONE && exp_held_q)))
    else $fatal(1, "cache %0d: req op %0d held %0d, response op %0d held %0d (expected %0d)",
                AgentId, $sampled(req_o.op), $sampled(req_o.held), $sampled(presp_o.op),
                $sampled(presp_o.held), $sampled(exp_held_q));
  // Line-entry registration is exact under notify (N5): with the filter on,
  // every probe that is not a search's names a line this cache holds. Every
  // such probe has LINE scope: the filter runs in line and dual mode without
  // the owner bypass, whose sweep is the only REGION probe there.
  ProbedHolderHeld_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      NON_INCLUSIVE && probe_accepted && !probe_i.search |->
          probe_i.scope == SCOPE_LINE && probe_line_held)
    else $fatal(1, "cache %0d: probe of 0x%h without search, and the line is not held", AgentId,
                $sampled(probe_i.addr));
  // A held tag would have served the miss that the grant answers.
  TagAbsentAtGrant_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      grant_hs && demand_state_q == StDemGrant && grant_i.bypass_grant |->
          OWNER_BYPASS && grant_i.op == GRANT_M && !bypass_hit)
    else $fatal(1, "cache %0d: grant bit for 0x%h, whose tag is held %0d", AgentId,
                $sampled(line_q), $sampled(bypass_hit));
  // The two FSMs never write the table in one cycle: a grant follows every
  // ProbeDone of its transaction, and a release is sent only by the demand side.
  DropVsInstall_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      bypass_drop || bypass_downgrade |->
          !bypass_install && !(probe_accepted && demand_state_q == StDemPut && req_hs))
    else $fatal(1, "cache %0d: a tag drop or downgrade with a tag install or second drop", AgentId);
  // A tag implies a granted region, which has no line entries, so a LINE probe
  // there is a split's demand probe, which revokes.
  RevokeOnTaggedProbe_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_accepted && probe_i.scope == SCOPE_LINE && drop_found.hit |-> probe_i.revoke)
    else $fatal(1, "cache %0d: probe of 0x%h in a tagged region without the revoke bit", AgentId,
                $sampled(probe_i.addr));
  // The serving rule, computed here from the tag's bit and the operation, not
  // from bypass_serves, so that a wrong rule in the design fails these checks:
  // any tag serves a READ, and an owner bypass tag or a region buffer M tag a
  // WRITE. With the two below, a fill happens exactly when a tag serves.
  // A data miss (its slot is I) whose region's tag serves it bypasses the
  // directory: no GetS or GetM.
  NoDemandWhenTagged_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_valid_o && demand_state_q == StDemGet && state_q[slot_q] == CACHE_I |->
          !(bypass_hit && (op_q.op == OP_READ || !REGION_BUFFER || bypass_hit_m)))
    else $fatal(1, "cache %0d: demand for 0x%h while its region's tag (M %0d) serves it", AgentId,
                $sampled(line_q), $sampled(bypass_hit_m));
  // A fill reads memory only under a serving tag: an S tag never serves a write.
  FillServes_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      mem_req_hs |-> bypass_hit && (op_q.op == OP_READ || !REGION_BUFFER || bypass_hit_m))
    else $fatal(1, "cache %0d: fill of 0x%h for op %0d with tag held %0d, M %0d", AgentId,
                $sampled(line_q), $sampled(op_q.op), $sampled(bypass_hit), $sampled(bypass_hit_m));
  // A fill installs at its tag's permission: S under a region buffer S tag,
  // else M (an owner bypass tag's bit stays 0).
  FillPermission_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      demand_state_q == StDemMemData && install |->
          state_d[slot_q] == ((REGION_BUFFER && !bypass_hit_m) ? CACHE_S : CACHE_M))
    else $fatal(1, "cache %0d: fill of 0x%h installs state %0d under a tag with M %0d", AgentId,
                $sampled(line_q), $sampled(state_d[slot_q]), $sampled(bypass_hit_m));
  // The demand side writes a slot on a grant, FwdData, a ReleaseAck, a write hit
  // or a silent eviction.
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
  // A ProbeS applied after the drop would make the dropped slot valid again.
  ProbeVsSilentEviction_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      apply && silent_evict |-> apply_slot != alloc_slot)
    else $fatal(1, "cache %0d: probe and a silent eviction update slot %0d in one cycle", AgentId,
                $sampled(alloc_slot));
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
        in_scope(tag_q[s], probe_scope_base, probe_q.scope) &&
        !sweep_masked(probe_q, tag_q[s]) |->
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
