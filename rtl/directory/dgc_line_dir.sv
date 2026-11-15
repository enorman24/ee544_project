// Line/region/dual directory (protocol "Demand transitions", "Dual-grain mode",
// "Capacity and replacement" and "Logical interfaces and backpressure").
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
//
// Dual mode adds a region table of E slots {valid, region base, owner,
// presence}, with its own pointer and the same allocation rule. Both tables
// are searched in the same cycle, and a line entry for the target takes
// precedence: the line rules above handle it. Otherwise the transaction is
// region routed:
// - a demand from the region's owner, or with no region entry, gets M even for
//   a read: allocate a region slot if needed, then MemRead, GrantM, Commit
//   (setting the target's presence bit), CommitAck. A valid victim slot is
//   reused after one LINE ProbeI to its owner per present line, in address
//   order (cause directory_replacement); line entries are untouched;
// - a release from the owner of a present line: a MemWrite for PutM, then clear
//   the bit, freeing the entry when no bit remains, then ReleaseAck. last_line
//   is always 1 here, since the unit is a line.
// A demand on another cache's region with no line entry splits the line out of
// the region: it takes a line entry by the line rules above (a victim's probes
// have cause split_replacement), starting as M, {owner} if the owner's presence
// bit is set, else U. At Commit the bit is cleared, and the region entry is
// freed when no bit remains.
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
  // Outside dual mode the region table keeps one slot that never becomes
  // valid, because an unpacked array can't be empty.
  localparam int NumRegions = (REGION_TABLE_ENTRIES > 0) ? int'(REGION_TABLE_ENTRIES) : 1;
  localparam int RegionSlotWidth = (NumRegions > 1) ? $clog2(NumRegions) : 1;
  localparam longint unsigned RegionBytes =
      dgc_cfg_pkg::CFG_LINE_BYTES * dgc_cfg_pkg::CFG_REGION_LINES;
  typedef logic [RegionSlotWidth-1:0] region_slot_t;
  localparam int PresenceIndexWidth = (PRESENCE_W > 1) ? $clog2(PRESENCE_W) : 1;
  typedef logic [PresenceIndexWidth-1:0] presence_index_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  logic dir_valid_d[NumEntries], dir_valid_q[NumEntries];
  addr_t dir_tag_d[NumEntries], dir_tag_q[NumEntries];
  dir_state_e dir_state_d[NumEntries], dir_state_q[NumEntries];
  mask_t dir_mask_d[NumEntries], dir_mask_q[NumEntries];
  slot_t next_slot_d, next_slot_q;
  logic region_valid_d[NumRegions], region_valid_q[NumRegions];
  addr_t region_base_d[NumRegions], region_base_q[NumRegions];
  agent_t region_owner_d[NumRegions], region_owner_q[NumRegions];
  region_presence_t region_presence_d[NumRegions], region_presence_q[NumRegions];
  region_slot_t region_next_slot_d, region_next_slot_q;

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
    logic region_routed;  // dual: no line entry tracks line; the region entry does
    logic split;          // dual: a line entry for line split from region_slot's region
    logic transfer;       // the split's target is present at the region owner
    region_slot_t region_slot;
    logic replacement;   // probing a victim entry (region_slot's if region_routed) before reuse
    region_presence_t presence_todo;  // region victim's present lines still to probe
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

  function automatic region_slot_t region_cyclic_slot(region_slot_t s, int k);
    return region_slot_t'((int'(s) + k) % NumRegions);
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

  function automatic addr_t region_of(addr_t line);
    return line & ~addr_t'(RegionBytes - 64'd1);
  endfunction

  // The presence bit of line in its region.
  function automatic presence_index_t region_offset(addr_t line);
    return presence_index_t'((line - region_of(line)) >> OFFSET_W);
  endfunction

  function automatic presence_index_t lowest_present(region_presence_t p);
    presence_index_t offset;
    offset = '0;
    for (int i = PRESENCE_W - 1; i >= 0; i--) begin
      if (p[i]) begin
        offset = presence_index_t'(i);
      end
    end
    return offset;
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
    end else if (READ_GRANT_EXCLUSIVE && state == DIR_U) begin
      // A lone reader gets clean M (MESI's E): its later store needs no request.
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
  logic req_accepted, lookup_found, invalid_found, region_found, region_invalid_found;
  logic entry_allocated, entry_freed, entry_evicted;
  logic line_victim_done, region_victim_done;
  logic presp_hs, grant_hs, commit_hs, cack_hs, mem_req_hs, mem_resp_hs;
  slot_t lookup_slot, invalid_slot;
  region_slot_t region_lookup_slot, region_invalid_slot;
  addr_t selected_region;
  presence_index_t presence_next;
  logic split_demand, split_transfer;
  dir_state_e new_entry_state, fresh_entry_state;
  mask_t new_entry_mask, fresh_entry_mask;
  decide_t decide_accepted, decide_fresh;
  // The release that updates its entry this cycle: a PutS at acceptance, or a
  // PutM at its writeback's MemAck.
  logic release_update, release_by_region;
  slot_t release_slot;
  mask_t release_mask;
  // A presence bit cleared this cycle, by an owner release or at a split's
  // Commit, and the region entry after it.
  logic presence_clear;
  region_slot_t clear_region_slot;
  region_presence_t cleared_presence;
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
    selected_region = region_of(selected_req.line);
    region_found = 1'b0;
    region_lookup_slot = '0;
    for (int s = 0; s < NumRegions; s++) begin
      if (!region_found && region_valid_q[s] && region_base_q[s] == selected_region) begin
        region_found = 1'b1;
        region_lookup_slot = region_slot_t'(s);
      end
    end
    region_invalid_found = 1'b0;
    region_invalid_slot = region_next_slot_q;
    for (int k = 0; k < NumRegions; k++) begin
      if (!region_invalid_found && !region_valid_q[region_cyclic_slot(region_next_slot_q, k)]) begin
        region_invalid_found = 1'b1;
        region_invalid_slot = region_cyclic_slot(region_next_slot_q, k);
      end
    end
    // A non-owner demand on a region entry's line that no line entry tracks.
    split_demand = DUAL_MODE && (selected_req.op == GET_S || selected_req.op == GET_M) &&
                   !lookup_found && region_found &&
                   region_owner_q[region_lookup_slot] != req_selected;
    split_transfer = split_demand &&
                     region_presence_q[region_lookup_slot][region_offset(selected_req.line)];
    // A new line entry starts {U, {}}, or {M, {owner}} for a split whose target
    // the owner holds: at acceptance, or after a replaced entry's probes finish.
    new_entry_state = split_transfer ? DIR_M : DIR_U;
    new_entry_mask = split_transfer ? mask_t'(1) << region_owner_q[region_lookup_slot] : '0;
    fresh_entry_state = tx_q.transfer ? DIR_M : DIR_U;
    fresh_entry_mask = tx_q.transfer ? mask_t'(1) << region_owner_q[tx_q.region_slot] : '0;
    decide_accepted = lookup_found ? decide(selected_req.op, req_selected,
                                            dir_state_q[lookup_slot], dir_mask_q[lookup_slot])
                                   : decide(selected_req.op, req_selected,
                                            new_entry_state, new_entry_mask);
    decide_fresh = decide(tx_q.op, tx_q.requester, fresh_entry_state, fresh_entry_mask);
    presence_next = lowest_present(tx_q.presence_todo);
    // A replaced entry's probes are done: its slot is reused this cycle.
    line_victim_done = tx_q.phase == StProbe && tx_q.probe_todo == '0 && tx_q.replacement &&
                       !tx_q.region_routed;
    region_victim_done = tx_q.phase == StProbe && tx_q.probe_todo == '0 && tx_q.replacement &&
                         tx_q.region_routed && tx_q.presence_todo == '0;
    probe_agent_next = lowest(tx_q.probe_todo);
    probe_resp = presp_i[tx_q.probe_agent];
    presp_hs = |(presp_valid_i & presp_ready_o);
    grant_hs = |(grant_valid_o & grant_ready_i);
    commit_hs = |(commit_valid_i & commit_ready_o);
    cack_hs = |(cack_valid_o & cack_ready_i);
    mem_req_hs = mem_req_valid_o && mem_req_ready_i;
    mem_resp_hs = mem_resp_valid_i && mem_resp_ready_o;
    // The entry a release updates, and its value after: the releaser removed
    // from the line entry's mask (on last_line), or the line's presence bit
    // cleared in the region entry.
    if (tx_q.phase == StIdle) begin
      release_update = req_accepted && selected_req.op == PUT_S;
      release_by_region = DUAL_MODE && !lookup_found;
      release_slot = lookup_slot;
      release_mask = dir_mask_q[lookup_slot];
      if (selected_req.last_line) begin
        release_mask &= ~(mask_t'(1) << req_selected);
      end
      clear_region_slot = region_lookup_slot;
      cleared_presence = region_presence_q[region_lookup_slot];
      cleared_presence[region_offset(selected_req.line)] = 1'b0;
    end else begin
      release_update = tx_q.phase == StMemAck && mem_resp_hs && tx_q.op == PUT_M;
      release_by_region = tx_q.region_routed;
      release_slot = tx_q.slot;
      release_mask = dir_mask_q[tx_q.slot];
      if (tx_q.last_line) begin
        release_mask &= ~(mask_t'(1) << tx_q.requester);
      end
      clear_region_slot = tx_q.region_slot;
      cleared_presence = region_presence_q[tx_q.region_slot];
      cleared_presence[region_offset(tx_q.line)] = 1'b0;
    end
    presence_clear = (release_update && release_by_region) ||
                     (commit_hs && tx_q.split && tx_q.transfer);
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
    // The dir_* table is the line table in line and dual mode and the region
    // table in region mode. Dual mode's region table drives the region
    // pulses; there a line entry is allocated only for a split.
    entry_evicted = line_victim_done;
    entry_allocated = (ev_o.demand_lookup && !lookup_found && invalid_found &&
                       (!DUAL_MODE || split_demand)) || entry_evicted;
    entry_freed = release_update && !release_by_region && release_mask == '0;
    if (REGION_MODE) begin
      ev_o.region_allocated = entry_allocated;
      ev_o.region_freed = entry_freed;
      ev_o.region_evicted = entry_evicted;
    end else begin
      ev_o.line_allocated = entry_allocated;
      ev_o.line_freed = entry_freed;
      ev_o.line_evicted = entry_evicted;
      ev_o.region_allocated = (ev_o.demand_lookup && DUAL_MODE && !lookup_found &&
                               !region_found && region_invalid_found) || region_victim_done;
      ev_o.region_freed = presence_clear && cleared_presence == '0;
      ev_o.region_evicted = region_victim_done;
      ev_o.split = commit_hs && tx_q.split;
      ev_o.presence_transfer = commit_hs && tx_q.split && tx_q.transfer;
    end
    // In dual mode a line entry is replaced only to make room for a split.
    if (!tx_q.replacement) begin
      ev_o.cause = CAUSE_COHERENCE;
    end else begin
      ev_o.cause = tx_q.split ? CAUSE_SPLIT_REPLACEMENT : CAUSE_DIRECTORY_REPLACEMENT;
    end
    ev_o.target_line = tx_q.line;
  end

  // ---- Next state ----
  always_comb begin
    dir_valid_d = dir_valid_q;
    dir_tag_d = dir_tag_q;
    dir_state_d = dir_state_q;
    dir_mask_d = dir_mask_q;
    next_slot_d = next_slot_q;
    region_valid_d = region_valid_q;
    region_base_d = region_base_q;
    region_owner_d = region_owner_q;
    region_presence_d = region_presence_q;
    region_next_slot_d = region_next_slot_q;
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
          tx_d.region_routed = DUAL_MODE && !lookup_found && !split_demand;
          tx_d.split = split_demand;
          tx_d.transfer = split_transfer;
          tx_d.region_slot = region_lookup_slot;
          tx_d.replacement = 1'b0;
          if (selected_req.op == PUT_S || selected_req.op == PUT_M) begin
            tx_d.slot = lookup_slot;
            if (selected_req.op == PUT_M) begin
              wb_line_d = selected_req.line;
              buf_data_d = selected_req.data;
              tx_d.phase = StMemWrite;
            end else begin
              tx_d.phase = StReleaseAck;  // the entry is updated below
            end
          end else if (DUAL_MODE && !lookup_found && !split_demand) begin
            // Region routed: the line is private to the region's owner, so
            // even a read gets M and a later write hits.
            tx_d.grant_modified = 1'b1;
            if (region_found) begin
              tx_d.phase = StMemRead;
            end else if (region_invalid_found) begin
              region_valid_d[region_invalid_slot] = 1'b1;
              region_base_d[region_invalid_slot] = selected_region;
              region_owner_d[region_invalid_slot] = req_selected;
              region_presence_d[region_invalid_slot] = '0;
              region_next_slot_d = region_cyclic_slot(region_invalid_slot, 1);
              tx_d.region_slot = region_invalid_slot;
              tx_d.phase = StMemRead;
            end else begin
              // Replace the pointed-to region: StProbe ProbeIs its owner for
              // each present line before reusing the slot.
              tx_d.region_slot = region_next_slot_q;
              tx_d.replacement = 1'b1;
              tx_d.presence_todo = region_presence_q[region_next_slot_q];
              tx_d.probe_invalidate = 1'b1;
              tx_d.probe_todo = '0;
              tx_d.phase = StProbe;
            end
          end else if (lookup_found || invalid_found) begin
            if (!lookup_found) begin  // allocate an invalid slot
              dir_valid_d[invalid_slot] = 1'b1;
              dir_tag_d[invalid_slot] = unit_of(selected_req.line);
              dir_state_d[invalid_slot] = new_entry_state;
              dir_mask_d[invalid_slot] = new_entry_mask;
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
          if (tx_q.replacement && tx_q.region_routed) begin
            if (tx_q.presence_todo != '0) begin  // the victim owner's next present line
              tx_d.probe_line = region_base_q[tx_q.region_slot] +
                                (addr_t'(presence_next) << OFFSET_W);
              tx_d.probe_todo = mask_t'(1) << region_owner_q[tx_q.region_slot];
              tx_d.presence_todo[presence_next] = 1'b0;
            end else begin  // the victim's lines are gone: reuse the slot, then the demand
              region_valid_d[tx_q.region_slot] = 1'b1;
              region_base_d[tx_q.region_slot] = region_of(tx_q.line);
              region_owner_d[tx_q.region_slot] = tx_q.requester;
              region_presence_d[tx_q.region_slot] = '0;
              region_next_slot_d = region_cyclic_slot(tx_q.region_slot, 1);
              tx_d.replacement = 1'b0;
              tx_d.phase = StMemRead;
            end
          end else if (tx_q.replacement) begin  // the old entry is gone: allocate, then the demand
            dir_valid_d[tx_q.slot] = 1'b1;
            dir_tag_d[tx_q.slot] = unit_of(tx_q.line);
            dir_state_d[tx_q.slot] = fresh_entry_state;
            dir_mask_d[tx_q.slot] = fresh_entry_mask;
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
          if (tx_q.op == PUT_M) begin
            tx_d.phase = StReleaseAck;  // the release, after its writeback; entry updated below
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
      // StCommit: wait for Commit, then publish the proposed entry (a split's
      // presence bit is cleared below)
      StCommit: begin
        if (commit_hs) begin
          if (tx_q.region_routed) begin
            region_presence_d[tx_q.region_slot][region_offset(tx_q.line)] = 1'b1;
          end else begin
            dir_state_d[tx_q.slot] = tx_q.new_state;
            dir_mask_d[tx_q.slot] = tx_q.new_mask;
          end
          tx_d.phase = StCommitAck;
        end
      end
      // StCommitAck: send CommitAck
      StCommitAck: if (cack_hs) tx_d = '0;
      // StReleaseAck: send ReleaseAck
      StReleaseAck: if (grant_hs) tx_d = '0;
      default: tx_d = '0;
    endcase

    // A release or a split updates its entry, freeing it once nothing remains
    // registered.
    if (presence_clear) begin
      if (cleared_presence == '0) begin
        region_valid_d[clear_region_slot] = 1'b0;
        region_base_d[clear_region_slot] = '0;
        region_owner_d[clear_region_slot] = '0;
      end
      region_presence_d[clear_region_slot] = cleared_presence;
    end
    if (release_update && !release_by_region) begin
      if (release_mask == '0) begin
        dir_valid_d[release_slot] = 1'b0;
        dir_tag_d[release_slot] = '0;
        dir_state_d[release_slot] = DIR_U;
      end
      dir_mask_d[release_slot] = release_mask;
    end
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
      for (int s = 0; s < NumRegions; s++) begin
        region_valid_q[s] <= 1'b0;
        region_base_q[s] <= '0;
        region_owner_q[s] <= '0;
        region_presence_q[s] <= '0;
      end
      region_next_slot_q <= '0;
      tx_q <= '0;
      wb_line_q <= '0;
      buf_data_q <= '0;
    end else begin
      dir_valid_q <= dir_valid_d;
      dir_tag_q <= dir_tag_d;
      dir_state_q <= dir_state_d;
      dir_mask_q <= dir_mask_d;
      next_slot_q <= next_slot_d;
      region_valid_q <= region_valid_d;
      region_base_q <= region_base_d;
      region_owner_q <= region_owner_d;
      region_presence_q <= region_presence_d;
      region_next_slot_q <= region_next_slot_d;
      tx_q <= tx_d;
      wb_line_q <= wb_line_d;
      buf_data_q <= buf_data_d;
    end
  end

`ifndef SYNTHESIS
  logic release_last_line;
  agent_t releaser;
  always_comb begin
    release_last_line = (tx_q.phase == StIdle) ? selected_req.last_line : tx_q.last_line;
    releaser = (tx_q.phase == StIdle) ? req_selected : tx_q.requester;
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // A release must name a line this directory tracks, with the releaser
  // registered (the model's "release has no directory coverage" and
  // "releasing agent is not registered"): in its line entry, or in dual mode,
  // without one, as the region's owner with the line present. An unexpected
  // message ends the run.
  ReleaseCovered_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && (selected_req.op == PUT_S || selected_req.op == PUT_M) |->
          (lookup_found ? dir_mask_q[lookup_slot][req_selected] :
           DUAL_MODE && region_found && region_owner_q[region_lookup_slot] == req_selected &&
           region_presence_q[region_lookup_slot][region_offset(selected_req.line)]))
    else $fatal(1, "release of 0x%h by cache %0d: no directory coverage",
                $sampled(selected_req.line), $sampled(req_selected));
  // The region table's part of dgc_line_dir_sva's PublishNotEarly_A and
  // PublishAtCommit_A, checked here where the table is visible: it is final
  // once MemRead is sent, and at Commit a region-routed demand sets the
  // target's presence bit while a split clears it (freeing an emptied entry).
  logic region_await_commit;
  always_comb begin
    region_await_commit = (tx_q.phase == StMemRead || tx_q.phase == StMemData ||
                           tx_q.phase == StGrant || tx_q.phase == StCommit) && !commit_hs;
  end
  RegionPublishAtCommit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      commit_hs && (tx_q.region_routed || tx_q.transfer) |->
          region_presence_d[tx_q.region_slot][region_offset(tx_q.line)] == tx_q.region_routed &&
          (tx_q.region_routed || cleared_presence != '0 || !region_valid_d[tx_q.region_slot]))
    else $fatal(1, "region entry for 0x%h not published at Commit", $sampled(tx_q.line));
  for (genvar s = 0; s < NumRegions; s++) begin : g_region_check
    RegionPublishNotEarly_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_await_commit |->
            region_valid_d[s] == region_valid_q[s] && region_base_d[s] == region_base_q[s] &&
            region_owner_d[s] == region_owner_q[s] && region_presence_d[s] == region_presence_q[s])
      else $fatal(1, "region slot %0d changed before Commit", s);
  end
  // Replacement reuses a slot without clearing its valid bit, so only a
  // release frees an entry: a set bit from the entry's only holder.
  for (genvar s = 0; s < NumEntries; s++) begin : g_entry_check
    FreeOnLastRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] && !dir_valid_d[s] |->
            release_update && !release_by_region && release_last_line &&
            release_slot == slot_t'(s) &&
            dir_mask_q[s] == (mask_t'(1) << releaser) && dir_mask_d[s] == '0)
      else $fatal(1, "directory slot %0d freed without a last-line release by its only holder", s);
    FreeKeepsPointer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] && !dir_valid_d[s] |-> next_slot_d == next_slot_q)
      else $fatal(1, "freeing directory slot %0d moved the replacement pointer", s);
    ClearBitKeepsEntry_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        release_update && !release_by_region && !release_last_line &&
        release_slot == slot_t'(s) |->
            dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s] &&
            dir_state_d[s] == dir_state_q[s] && dir_mask_d[s] == dir_mask_q[s])
      else $fatal(1, "release with last_line clear changed directory slot %0d", s);
  end

  // A region replacement probes the victim owner's present lines in address
  // order (the model's order), and the model compares state after each record.
  logic region_replacement, region_probe_hs;
  logic region_probe_seen_q;
  addr_t region_probe_prev_q;
  always_comb begin
    region_replacement = tx_q.replacement && tx_q.region_routed;
    region_probe_hs = region_replacement && |(probe_valid_o & probe_ready_i);
  end
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      region_probe_seen_q <= 1'b0;
      region_probe_prev_q <= '0;
    end else if (!region_replacement) begin
      region_probe_seen_q <= 1'b0;
    end else if (region_probe_hs) begin
      region_probe_seen_q <= 1'b1;
      region_probe_prev_q <= probe_o[probe_agent_next].base;
    end
  end
  RegionProbeOrder_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      region_probe_hs && region_probe_seen_q |->
          probe_o[probe_agent_next].base > region_probe_prev_q)
    else $fatal(1, "region replacement probe 0x%h not above the previous probe 0x%h",
                $sampled(probe_o[probe_agent_next].base), $sampled(region_probe_prev_q));

  // The unit of tracking is the line in dual mode: no REGION-scope message.
  for (genvar a = 0; a < AGENTS; a++) begin : g_scope_check
    DualProbeLineScope_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        DUAL_MODE && probe_valid_o[a] |-> probe_o[a].scope == SCOPE_LINE)
      else $fatal(1, "dual-mode probe to cache %0d has REGION scope", a);
    DualGrantLineScope_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        DUAL_MODE && grant_valid_o[a] |-> grant_o[a].scope == SCOPE_LINE)
      else $fatal(1, "dual-mode grant to cache %0d has REGION scope", a);
  end

  // Table consistency, checked only between transactions: a split holds the
  // line in both tables, and a new region entry is empty, until Commit.
  for (genvar r = 0; r < NumRegions; r++) begin : g_region_idle_check
    RegionNotEmpty_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.phase == StIdle && region_valid_q[r] |-> region_presence_q[r] != '0)
      else $fatal(1, "region slot %0d is valid with no present line", r);
    for (genvar s = 0; s < NumEntries; s++) begin : g_line
      OneTable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          tx_q.phase == StIdle && dir_valid_q[s] && region_valid_q[r] &&
          region_base_q[r] == region_of(dir_tag_q[s]) |->
              !region_presence_q[r][region_offset(dir_tag_q[s])])
        else $fatal(1, "line 0x%h is in line slot %0d and region slot %0d's presence",
                    $sampled(dir_tag_q[s]), s, r);
    end
  end
  // verilog_format: on
`endif

endmodule
