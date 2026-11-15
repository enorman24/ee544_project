// Line/region/dual directory (protocol "Demand transitions", "Dual-grain mode",
// "Capacity and replacement" and "Logical interfaces and backpressure").
//
// NumEntries = configured L/E slots, each {valid, unit base, state, mask}, in
// NumEntries / DIRECTORY_WAYS sets: a unit goes in set (unit number) mod sets,
// and slot s * DIRECTORY_WAYS + w is way w of set s. Each set has a round_robin
// pointer and tree_plru bits; only the configured policy's state changes. One
// transaction is active at a time (global serialization). The table must equal
// the C++ model's snapshot after every trace record, so allocation and probe
// order follow model/src/coherence_model.cc:
// - GetS/GetM/Upgrade: look the unit up in its set. On a miss take a way of the set
//   (round_robin: the first invalid way scanning cyclically from the pointer,
//   else the pointed-to way; tree_plru: the first invalid way in way order,
//   else the way the tree points to). A valid victim is replaced: ProbeI every
//   holder (cause directory_replacement, carrying the demand's key), write back
//   any ProbeData, then reuse the slot. The new entry is
//   {valid, unit_of(line), U, {}}; round_robin moves the pointer past it;
// - tree_plru touches the entry a demand finds or allocates (a reused victim
//   slot when its probes finish). Releases, probes and permission or presence
//   changes touch nothing and never move a pointer;
// - demand probes (ProbeI for GetM, ProbeS for GetS of an M line) go to
//   holders other than the requester, one at a time in agent-ID order;
// - each ProbeData becomes a MemWrite, and the next probe response is
//   accepted only after its MemAck: one memory operation at a time;
// - then MemRead of the target, the grant (full line), Commit, publishing
//   the proposed entry, CommitAck;
// - with dirty_transfer: forward, a demand probe carries the target line and
//   asks the holder to forward it. A ProbeDone with the forwarded bit means the
//   holder sent the dirty target to the requester in FwdData, so the directory
//   sends no MemRead and no grant and waits for Commit. A replacement probe
//   never asks: its scope cannot cover the target;
// - Upgrade (upgrade_grant: permission): a write to a line the requester holds
//   in S. It takes the GetM row (ProbeI the other sharers; M, {requester}),
//   then GrantM without data and no MemRead: the requester's S copy equals
//   memory, and under serialization nothing can invalidate it first. It always
//   finds an S line entry with the requester in its mask (UpgradeFromSharer_A),
//   so it never allocates, splits or goes to a dual region entry;
// - PutS/PutM: a MemWrite for PutM, then on last_line remove the releaser from the mask
//   (freeing the entry when the mask empties), then ReleaseAck. Releases
//   never move the pointer.
// Every grant with data has it from memory, after dirty probe data has been
// written back.
//
// Dual mode adds a region table of E slots {valid, region base, owner,
// presence} in E / REGION_TABLE_WAYS sets, by region number, with its own
// replacement state and the same allocation and touch rules. Both tables are
// searched in the same cycle, and a demand touches what it finds in each, even
// a region entry when the line entry for the target takes precedence: the line
// rules above handle it. Otherwise the transaction is region routed:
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
  localparam int Ways = DIRECTORY_WAYS;
  localparam int Sets = NumEntries / Ways;
  localparam int WayWidth = (Ways > 1) ? $clog2(Ways) : 1;
  localparam int SetWidth = (Sets > 1) ? $clog2(Sets) : 1;
  localparam int TreeBits = (Ways > 1) ? Ways - 1 : 1;
  localparam int UnitShift = $clog2(UNIT_BYTES);
  typedef logic [SlotWidth-1:0] slot_t;
  typedef logic [WayWidth-1:0] way_t;
  typedef logic [SetWidth-1:0] set_t;
  typedef logic [TreeBits-1:0] tree_t;
  typedef logic [AGENTS-1:0] mask_t;
  // Outside dual mode the region table keeps one slot that never becomes
  // valid, because an unpacked array can't be empty.
  localparam int NumRegions = (REGION_TABLE_ENTRIES > 0) ? int'(REGION_TABLE_ENTRIES) : 1;
  localparam int RegionSlotWidth = (NumRegions > 1) ? $clog2(NumRegions) : 1;
  localparam int RegionWays = REGION_TABLE_WAYS;
  localparam int RegionSets = NumRegions / RegionWays;
  localparam int RegionWayWidth = (RegionWays > 1) ? $clog2(RegionWays) : 1;
  localparam int RegionSetWidth = (RegionSets > 1) ? $clog2(RegionSets) : 1;
  localparam int RegionTreeBits = (RegionWays > 1) ? RegionWays - 1 : 1;
  localparam longint unsigned RegionBytes =
      dgc_cfg_pkg::CFG_LINE_BYTES * dgc_cfg_pkg::CFG_REGION_LINES;
  localparam int RegionShift = $clog2(RegionBytes);
  typedef logic [RegionSlotWidth-1:0] region_slot_t;
  typedef logic [RegionWayWidth-1:0] region_way_t;
  typedef logic [RegionSetWidth-1:0] region_set_t;
  typedef logic [RegionTreeBits-1:0] region_tree_t;
  localparam int PresenceIndexWidth = (PRESENCE_W > 1) ? $clog2(PRESENCE_W) : 1;
  typedef logic [PresenceIndexWidth-1:0] presence_index_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  logic dir_valid_d[NumEntries], dir_valid_q[NumEntries];
  addr_t dir_tag_d[NumEntries], dir_tag_q[NumEntries];
  dir_state_e dir_state_d[NumEntries], dir_state_q[NumEntries];
  mask_t dir_mask_d[NumEntries], dir_mask_q[NumEntries];
  way_t dir_next_way_d[Sets], dir_next_way_q[Sets];  // round_robin pointer per set
  tree_t dir_plru_d[Sets], dir_plru_q[Sets];  // tree_plru node bits per set
  logic region_valid_d[NumRegions], region_valid_q[NumRegions];
  addr_t region_base_d[NumRegions], region_base_q[NumRegions];
  agent_t region_owner_d[NumRegions], region_owner_q[NumRegions];
  region_presence_t region_presence_d[NumRegions], region_presence_q[NumRegions];
  region_way_t region_next_way_d[RegionSets], region_next_way_q[RegionSets];
  region_tree_t region_plru_d[RegionSets], region_plru_q[RegionSets];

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
    addr_t probe_line;    // address of the probes being sent: the target line, or a victim's base
    logic probe_invalidate;  // ProbeI, else ProbeS
    mask_t probe_todo;    // holders still to probe
    agent_t probe_agent;  // holder whose responses are awaited
    logic forwarded;      // a holder sent the target to the requester: no MemRead, no grant
    logic grant_modified;  // GrantM, else GrantS
    dir_state_e new_state;
    mask_t new_mask;
  } tx_t;
  tx_t tx_d, tx_q;
  addr_t wb_line_d, wb_line_q;  // line of the dirty payload awaiting MemWrite
  line_data_t buf_data_d, buf_data_q;  // that payload, or MemData awaiting the grant

  // ---- Helpers ----
  // A unit's set: the line number, or the region number in region mode.
  function automatic set_t set_of(addr_t unit);
    return set_t'((unit >> UnitShift) % addr_t'(Sets));
  endfunction

  function automatic slot_t slot_of(set_t set, int way);
    return slot_t'(int'(set) * Ways + way);
  endfunction

  function automatic way_t following(way_t w);
    return (int'(w) == Ways - 1) ? way_t'(0) : way_t'(int'(w) + 1);
  endfunction

  // The region table's set of a region base: the region number.
  function automatic region_set_t region_set_of(addr_t base);
    return region_set_t'((base >> RegionShift) % addr_t'(RegionSets));
  endfunction

  function automatic region_slot_t region_slot_of(region_set_t set, int way);
    return region_slot_t'(int'(set) * RegionWays + way);
  endfunction

  function automatic region_way_t region_following(region_way_t w);
    return (int'(w) == RegionWays - 1) ? region_way_t'(0) : region_way_t'(int'(w) + 1);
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
    if (op == GET_M || op == UPGRADE) begin  // ProbeI the others; M, {r}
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
  logic selected_demand;  // selected_req is a GetS, GetM or Upgrade
  presp_t probe_resp;
  logic req_accepted, lookup_found, invalid_found, region_found, region_invalid_found;
  logic entry_allocated, entry_freed, entry_evicted;
  logic releasing;  // the active transaction, or the request accepted now, is a PutS or PutM
  logic line_victim_done, region_victim_done;
  logic presp_hs, grant_hs, commit_hs, cack_hs, mem_req_hs, mem_resp_hs;
  set_t lookup_set;
  way_t lookup_way, alloc_way;
  slot_t lookup_slot, alloc_slot;  // alloc_slot: a free way if invalid_found, else the victim
  region_set_t region_lookup_set;
  region_way_t region_lookup_way, region_alloc_way;
  region_slot_t region_lookup_slot, region_alloc_slot;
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
  // Each table's replacement update this cycle, from the next-state logic: a
  // touch of way *_touch_way in set *_touch_set, and whether that way is a new
  // allocation.
  logic dir_touch, dir_allocate, region_touch, region_allocate;
  set_t dir_touch_set;
  way_t dir_touch_way;
  region_set_t region_touch_set;
  region_way_t region_touch_way;
  // A presence bit cleared this cycle, by an owner release or at a split's
  // Commit, and the region entry after it.
  logic presence_clear;
  region_slot_t clear_region_slot;
  region_presence_t cleared_presence;
  always_comb begin
    req_selected = lowest(req_valid_i);
    selected_req = req_i[req_selected];
    selected_demand = selected_req.op == GET_S || selected_req.op == GET_M ||
                      selected_req.op == UPGRADE;
    req_accepted = |(req_valid_i & req_ready_o);
    // The unit in its set, and the way a new entry would take there: a free
    // way if the set has one, else the victim the policy names.
    lookup_set = set_of(unit_of(selected_req.line));
    lookup_found = 1'b0;
    lookup_way = '0;
    for (int w = 0; w < Ways; w++) begin
      slot_t s;
      s = slot_of(lookup_set, w);
      if (!lookup_found && dir_valid_q[s] && dir_tag_q[s] == unit_of(selected_req.line)) begin
        lookup_found = 1'b1;
        lookup_way = way_t'(w);
      end
    end
    lookup_slot = slot_of(lookup_set, int'(lookup_way));
    invalid_found = 1'b0;
    if (TREE_PLRU) begin
      alloc_way = way_t'(plru_victim(plru_tree_t'(dir_plru_q[lookup_set]), Ways));
      for (int w = Ways - 1; w >= 0; w--) begin
        if (!dir_valid_q[slot_of(lookup_set, w)]) begin
          invalid_found = 1'b1;
          alloc_way = way_t'(w);
        end
      end
    end else begin
      alloc_way = dir_next_way_q[lookup_set];
      for (int k = 0; k < Ways; k++) begin
        way_t w;
        w = way_t'((int'(dir_next_way_q[lookup_set]) + k) % Ways);
        if (!invalid_found && !dir_valid_q[slot_of(lookup_set, int'(w))]) begin
          invalid_found = 1'b1;
          alloc_way = w;
        end
      end
    end
    alloc_slot = slot_of(lookup_set, int'(alloc_way));
    // The same in the region table.
    selected_region = region_of(selected_req.line);
    region_lookup_set = region_set_of(selected_region);
    region_found = 1'b0;
    region_lookup_way = '0;
    for (int w = 0; w < RegionWays; w++) begin
      region_slot_t s;
      s = region_slot_of(region_lookup_set, w);
      if (!region_found && region_valid_q[s] && region_base_q[s] == selected_region) begin
        region_found = 1'b1;
        region_lookup_way = region_way_t'(w);
      end
    end
    region_lookup_slot = region_slot_of(region_lookup_set, int'(region_lookup_way));
    region_invalid_found = 1'b0;
    if (TREE_PLRU) begin
      region_alloc_way =
          region_way_t'(plru_victim(plru_tree_t'(region_plru_q[region_lookup_set]), RegionWays));
      for (int w = RegionWays - 1; w >= 0; w--) begin
        if (!region_valid_q[region_slot_of(region_lookup_set, w)]) begin
          region_invalid_found = 1'b1;
          region_alloc_way = region_way_t'(w);
        end
      end
    end else begin
      region_alloc_way = region_next_way_q[region_lookup_set];
      for (int k = 0; k < RegionWays; k++) begin
        region_way_t w;
        w = region_way_t'((int'(region_next_way_q[region_lookup_set]) + k) % RegionWays);
        if (!region_invalid_found && !region_valid_q[region_slot_of(region_lookup_set, w)]) begin
          region_invalid_found = 1'b1;
          region_alloc_way = w;
        end
      end
    end
    region_alloc_slot = region_slot_of(region_lookup_set, int'(region_alloc_way));
    // A non-owner demand on a region entry's line that no line entry tracks.
    // Not an Upgrade: its S line always has a line entry.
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
      probe_o[probe_agent_next].addr = tx_q.probe_line;
      probe_o[probe_agent_next].forward = DIRTY_TRANSFER_FORWARD && !tx_q.replacement;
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
      if (tx_q.phase == StGrant && tx_q.op != UPGRADE) begin
        grant_o[tx_q.requester].data = buf_data_q;
        grant_o[tx_q.requester].has_data = 1'b1;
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
    ev_o.demand_lookup = req_accepted && selected_demand;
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
    // Every message of a transaction takes its cause from the transaction's
    // current part: a release's messages are cache replacement; while a victim
    // entry is probed, its probes, responses, MemWrites and MemAcks are
    // directory replacement, or split replacement for a line-table victim in
    // dual mode (where a line entry is replaced only to make room for a split);
    // everything else is coherence. A request's own cycle is StIdle, before
    // tx_q holds it.
    if (tx_q.phase == StIdle) begin
      releasing = selected_req.op == PUT_S || selected_req.op == PUT_M;
    end else begin
      releasing = tx_q.op == PUT_S || tx_q.op == PUT_M;
    end
    if (releasing) begin
      ev_o.cause = CAUSE_CACHE_REPLACEMENT;
    end else if (tx_q.replacement) begin
      ev_o.cause = tx_q.split ? CAUSE_SPLIT_REPLACEMENT : CAUSE_DIRECTORY_REPLACEMENT;
    end else begin
      ev_o.cause = CAUSE_COHERENCE;
    end
    ev_o.target_line = tx_q.line;
  end

  // ---- Next state ----
  always_comb begin
    dir_valid_d = dir_valid_q;
    dir_tag_d = dir_tag_q;
    dir_state_d = dir_state_q;
    dir_mask_d = dir_mask_q;
    dir_next_way_d = dir_next_way_q;
    dir_plru_d = dir_plru_q;
    region_valid_d = region_valid_q;
    region_base_d = region_base_q;
    region_owner_d = region_owner_q;
    region_presence_d = region_presence_q;
    region_next_way_d = region_next_way_q;
    region_plru_d = region_plru_q;
    dir_touch = 1'b0;
    dir_allocate = 1'b0;
    dir_touch_set = lookup_set;
    dir_touch_way = lookup_way;
    region_touch = 1'b0;
    region_allocate = 1'b0;
    region_touch_set = region_lookup_set;
    region_touch_way = region_lookup_way;
    tx_d = tx_q;
    wb_line_d = wb_line_q;
    buf_data_d = buf_data_q;

    unique case (tx_q.phase)
      // StIdle: no active transaction; req is ready
      StIdle: begin
        if (req_accepted) begin
          // A demand touches the entry it finds in each table.
          if (selected_demand) begin
            dir_touch = lookup_found;
            region_touch = region_found;
          end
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
          tx_d.forwarded = 1'b0;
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
              region_valid_d[region_alloc_slot] = 1'b1;
              region_base_d[region_alloc_slot] = selected_region;
              region_owner_d[region_alloc_slot] = req_selected;
              region_presence_d[region_alloc_slot] = '0;
              region_touch = 1'b1;
              region_allocate = 1'b1;
              region_touch_way = region_alloc_way;
              tx_d.region_slot = region_alloc_slot;
              tx_d.phase = StMemRead;
            end else begin
              // Replace the victim region: StProbe ProbeIs its owner for each
              // present line before reusing the slot.
              tx_d.region_slot = region_alloc_slot;
              tx_d.replacement = 1'b1;
              tx_d.presence_todo = region_presence_q[region_alloc_slot];
              tx_d.probe_invalidate = 1'b1;
              tx_d.probe_todo = '0;
              tx_d.phase = StProbe;
            end
          end else if (lookup_found || invalid_found) begin
            if (!lookup_found) begin  // allocate a free way
              dir_valid_d[alloc_slot] = 1'b1;
              dir_tag_d[alloc_slot] = unit_of(selected_req.line);
              dir_state_d[alloc_slot] = new_entry_state;
              dir_mask_d[alloc_slot] = new_entry_mask;
              dir_touch = 1'b1;
              dir_allocate = 1'b1;
              dir_touch_way = alloc_way;
            end
            tx_d.slot = lookup_found ? lookup_slot : alloc_slot;
            tx_d.probe_line = selected_req.line;
            tx_d.probe_invalidate = decide_accepted.inv;
            tx_d.probe_todo = decide_accepted.todo;
            tx_d.grant_modified = decide_accepted.grant_modified;
            tx_d.new_state = decide_accepted.state;
            tx_d.new_mask = decide_accepted.mask;
            tx_d.phase = StProbe;
          end else begin
            // Inclusive replacement: ProbeI every holder of the victim entry
            // before reusing its slot.
            tx_d.slot = alloc_slot;
            tx_d.replacement = 1'b1;
            tx_d.probe_line = dir_tag_q[alloc_slot];
            tx_d.probe_invalidate = 1'b1;
            tx_d.probe_todo = dir_mask_q[alloc_slot];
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
              region_touch = 1'b1;
              region_allocate = 1'b1;
              region_touch_set = region_set_of(region_of(tx_q.line));
              region_touch_way = region_way_t'(int'(tx_q.region_slot) % RegionWays);
              tx_d.replacement = 1'b0;
              tx_d.phase = StMemRead;
            end
          end else if (tx_q.replacement) begin  // the old entry is gone: allocate, then the demand
            dir_valid_d[tx_q.slot] = 1'b1;
            dir_tag_d[tx_q.slot] = unit_of(tx_q.line);
            dir_state_d[tx_q.slot] = fresh_entry_state;
            dir_mask_d[tx_q.slot] = fresh_entry_mask;
            dir_touch = 1'b1;
            dir_allocate = 1'b1;
            dir_touch_set = set_of(unit_of(tx_q.line));
            dir_touch_way = way_t'(int'(tx_q.slot) % Ways);
            tx_d.replacement = 1'b0;
            tx_d.probe_line = tx_q.line;
            tx_d.probe_invalidate = decide_fresh.inv;
            tx_d.probe_todo = decide_fresh.todo;
            tx_d.grant_modified = decide_fresh.grant_modified;
            tx_d.new_state = decide_fresh.state;
            tx_d.new_mask = decide_fresh.mask;
          end else begin
            // All probes and writebacks are done. A forwarded target is already
            // at the requester, which sends Commit next; an Upgrade's requester
            // keeps its own copy, so its grant carries no data.
            if (tx_q.forwarded) begin
              tx_d.phase = StCommit;
            end else begin
              tx_d.phase = (tx_q.op == UPGRADE) ? StGrant : StMemRead;
            end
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
            if (probe_resp.forwarded) begin
              tx_d.forwarded = 1'b1;
            end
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

    // Replacement state: tree_plru touches each entry a demand finds or
    // allocates; round_robin moves a set's pointer past a new allocation only.
    if (dir_touch) begin
      if (TREE_PLRU) begin
        dir_plru_d[dir_touch_set] =
            tree_t'(plru_touch(plru_tree_t'(dir_plru_q[dir_touch_set]), Ways, dir_touch_way));
      end else if (dir_allocate) begin
        dir_next_way_d[dir_touch_set] = following(dir_touch_way);
      end
    end
    if (region_touch) begin
      if (TREE_PLRU) begin
        region_plru_d[region_touch_set] =
            region_tree_t'(plru_touch(plru_tree_t'(region_plru_q[region_touch_set]), RegionWays,
                                      region_touch_way));
      end else if (region_allocate) begin
        region_next_way_d[region_touch_set] = region_following(region_touch_way);
      end
    end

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
      for (int s = 0; s < Sets; s++) begin
        dir_next_way_q[s] <= '0;
        dir_plru_q[s] <= '0;
      end
      for (int s = 0; s < NumRegions; s++) begin
        region_valid_q[s] <= 1'b0;
        region_base_q[s] <= '0;
        region_owner_q[s] <= '0;
        region_presence_q[s] <= '0;
      end
      for (int s = 0; s < RegionSets; s++) begin
        region_next_way_q[s] <= '0;
        region_plru_q[s] <= '0;
      end
      tx_q <= '0;
      wb_line_q <= '0;
      buf_data_q <= '0;
    end else begin
      dir_valid_q <= dir_valid_d;
      dir_tag_q <= dir_tag_d;
      dir_state_q <= dir_state_d;
      dir_mask_q <= dir_mask_d;
      dir_next_way_q <= dir_next_way_d;
      dir_plru_q <= dir_plru_d;
      region_valid_q <= region_valid_d;
      region_base_q <= region_base_d;
      region_owner_q <= region_owner_d;
      region_presence_q <= region_presence_d;
      region_next_way_q <= region_next_way_d;
      region_plru_q <= region_plru_d;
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
  // An Upgrade's requester holds the line in S, so its line entry (the one
  // table's entry, a line entry in dual mode) is S with the requester in the
  // mask (the model's "Upgrade requester is not a registered sharer").
  UpgradeFromSharer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && selected_req.op == UPGRADE |->
          lookup_found && dir_state_q[lookup_slot] == DIR_S &&
          dir_mask_q[lookup_slot][req_selected])
    else $fatal(1, "Upgrade of 0x%h by cache %0d: not a registered sharer",
                $sampled(selected_req.line), $sampled(req_selected));
  // The region table's part of dgc_line_dir_sva's PublishAtCommit_A, checked
  // here where the table is visible: at Commit a region-routed demand sets the
  // target's presence bit while a split clears it (freeing an emptied entry).
  RegionPublishAtCommit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      commit_hs && (tx_q.region_routed || tx_q.transfer) |->
          region_presence_d[tx_q.region_slot][region_offset(tx_q.line)] == tx_q.region_routed &&
          (tx_q.region_routed || cleared_presence != '0 || !region_valid_d[tx_q.region_slot]))
    else $fatal(1, "region entry for 0x%h not published at Commit", $sampled(tx_q.line));
  // Protocol: the directory holds a demand's proposed state in the transaction
  // until Commit. So from the cycle the demand is accepted until its Commit is
  // accepted, no entry of either table changes except:
  // - a lookup miss takes a free way as a new entry: a line or region-mode entry
  //   {U, {}}, or {M, {owner}} for a dual split whose owner holds the target; a
  //   region-routed dual demand's region entry {owner the requester, none present};
  // - a replaced entry's slot is reused with the same values once its probes
  //   and writebacks are done;
  // - in the Commit cycle the transaction's entry takes the proposal
  //   (PublishAtCommit_A and RegionPublishAtCommit_A check the values).
  // Region promotion changes only the requester's cache, and a split's presence
  // bit is cleared at Commit, so neither needs another exception. The start
  // values are restated here, not taken from new_entry_state, so allocating
  // straight into the proposed state fails.
  logic in_demand, line_alloc, region_alloc;
  addr_t demand_line;
  dir_state_e alloc_state, reuse_state;
  mask_t alloc_mask, reuse_mask;
  region_presence_t target_bit;
  always_comb begin
    if (tx_q.phase == StIdle) begin
      in_demand = req_accepted && selected_demand;
      demand_line = selected_req.line;
    end else begin
      in_demand = tx_q.op == GET_S || tx_q.op == GET_M || tx_q.op == UPGRADE;
      demand_line = tx_q.line;
    end
    line_alloc = tx_q.phase == StIdle && !lookup_found && (!DUAL_MODE || split_demand);
    region_alloc = DUAL_MODE && tx_q.phase == StIdle && !lookup_found && !split_demand &&
                   !region_found;
    alloc_state = split_transfer ? DIR_M : DIR_U;
    alloc_mask = split_transfer ? mask_t'(1) << region_owner_q[region_lookup_slot] : '0;
    reuse_state = tx_q.transfer ? DIR_M : DIR_U;
    reuse_mask = tx_q.transfer ? mask_t'(1) << region_owner_q[tx_q.region_slot] : '0;
    target_bit = region_presence_t'(1) << region_offset(tx_q.line);
  end
  for (genvar s = 0; s < NumEntries; s++) begin : g_demand_entry_check
    DemandEntryStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        in_demand |->
            (dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s] &&
             dir_state_d[s] == dir_state_q[s] && dir_mask_d[s] == dir_mask_q[s]) ||
            (line_alloc && !dir_valid_q[s] && dir_valid_d[s] &&
             dir_tag_d[s] == unit_of(selected_req.line) && dir_state_d[s] == alloc_state &&
             dir_mask_d[s] == alloc_mask) ||
            (line_victim_done && slot_t'(s) == tx_q.slot && dir_valid_d[s] &&
             dir_tag_d[s] == unit_of(tx_q.line) && dir_state_d[s] == reuse_state &&
             dir_mask_d[s] == reuse_mask) ||
            (commit_hs && !tx_q.region_routed && slot_t'(s) == tx_q.slot &&
             dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s]))
      else $fatal(1, "directory slot %0d changed during the demand for 0x%h before its Commit", s,
                  $sampled(demand_line));
  end
  for (genvar s = 0; s < NumRegions; s++) begin : g_demand_region_check
    RegionDemandEntryStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        in_demand |->
            (region_valid_d[s] == region_valid_q[s] && region_base_d[s] == region_base_q[s] &&
             region_owner_d[s] == region_owner_q[s] &&
             region_presence_d[s] == region_presence_q[s]) ||
            (region_alloc && !region_valid_q[s] && region_valid_d[s] &&
             region_base_d[s] == region_of(selected_req.line) &&
             region_owner_d[s] == req_selected && region_presence_d[s] == '0) ||
            (region_victim_done && region_slot_t'(s) == tx_q.region_slot && region_valid_d[s] &&
             region_base_d[s] == region_of(tx_q.line) && region_owner_d[s] == tx_q.requester &&
             region_presence_d[s] == '0) ||
            (commit_hs && (tx_q.region_routed || tx_q.transfer) &&
             region_slot_t'(s) == tx_q.region_slot &&
             ((region_presence_d[s] ^ region_presence_q[s]) & ~target_bit) == '0 &&
             ((region_valid_d[s] == region_valid_q[s] && region_base_d[s] == region_base_q[s] &&
               region_owner_d[s] == region_owner_q[s]) ||
              (!region_valid_d[s] && region_presence_d[s] == '0))))
      else $fatal(1, "region slot %0d changed during the demand for 0x%h before its Commit", s,
                  $sampled(demand_line));
  end
  // Replacement state changes only as the configured policy says: a
  // round_robin pointer on a new allocation in its set, tree bits on a touch.
  // Releases, probes and frees therefore leave it alone. The expected set and
  // unit come from the transaction, not from the signals that select the set
  // and way to write: a touch must update exactly that set, and the touched
  // way must hold the unit after the edge, since a demand touches the entry it
  // finds or allocates.
  addr_t txn_line;
  set_t txn_set;
  region_set_t txn_region_set;
  assign txn_line = tx_q.phase == StIdle ? selected_req.line : tx_q.line;
  assign txn_set = set_of(unit_of(txn_line));
  assign txn_region_set = region_set_of(region_of(txn_line));
  for (genvar s = 0; s < Sets; s++) begin : g_set_check
    PointerOnAllocation_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_next_way_d[s] != dir_next_way_q[s] |->
            !TREE_PLRU && dir_allocate && txn_set == set_t'(s))
      else $fatal(1, "directory set %0d pointer moved without an allocation", s);
    TreeOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_plru_d[s] != dir_plru_q[s] |-> TREE_PLRU && dir_touch && txn_set == set_t'(s))
      else $fatal(1, "directory set %0d tree changed without a touch", s);
  end
  TouchHoldsUnit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      dir_touch |->
          dir_valid_d[slot_of(txn_set, int'(dir_touch_way))] &&
          dir_tag_d[slot_of(txn_set, int'(dir_touch_way))] == unit_of(txn_line))
    else $fatal(1, "directory set %0d: touched way %0d does not hold the unit of 0x%h",
                $sampled(txn_set), $sampled(dir_touch_way), $sampled(txn_line));
  PointerAdvances_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      !TREE_PLRU && dir_allocate |-> dir_next_way_d[txn_set] == following(dir_touch_way))
    else $fatal(1, "directory set %0d pointer not advanced past an allocation", $sampled(txn_set));
  TreeUpdatesOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      TREE_PLRU && dir_touch |->
          dir_plru_d[txn_set] ==
              tree_t'(plru_touch(plru_tree_t'(dir_plru_q[txn_set]), Ways, dir_touch_way)))
    else $fatal(1, "directory set %0d tree not updated by a touch", $sampled(txn_set));
  for (genvar s = 0; s < RegionSets; s++) begin : g_region_set_check
    RegionPointerOnAllocation_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_next_way_d[s] != region_next_way_q[s] |->
            !TREE_PLRU && region_allocate && txn_region_set == region_set_t'(s))
      else $fatal(1, "region set %0d pointer moved without an allocation", s);
    RegionTreeOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_plru_d[s] != region_plru_q[s] |->
            TREE_PLRU && region_touch && txn_region_set == region_set_t'(s))
      else $fatal(1, "region set %0d tree changed without a touch", s);
  end
  RegionTouchHoldsUnit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      region_touch |->
          region_valid_d[region_slot_of(txn_region_set, int'(region_touch_way))] &&
          region_base_d[region_slot_of(txn_region_set, int'(region_touch_way))] ==
              region_of(txn_line))
    else $fatal(1, "region set %0d: touched way %0d does not hold the region of 0x%h",
                $sampled(txn_region_set), $sampled(region_touch_way), $sampled(txn_line));
  RegionPointerAdvances_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      !TREE_PLRU && region_allocate |->
          region_next_way_d[txn_region_set] == region_following(region_touch_way))
    else $fatal(1, "region set %0d pointer not advanced past an allocation",
                $sampled(txn_region_set));
  RegionTreeUpdatesOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      TREE_PLRU && region_touch |->
          region_plru_d[txn_region_set] ==
              region_tree_t'(plru_touch(plru_tree_t'(region_plru_q[txn_region_set]), RegionWays,
                                        region_touch_way)))
    else $fatal(1, "region set %0d tree not updated by a touch", $sampled(txn_region_set));
  for (genvar s = 0; s < NumRegions; s++) begin : g_region_entry_check
    RegionInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_valid_q[s] |-> int'(region_set_of(region_base_q[s])) == s / RegionWays)
      else $fatal(1, "region slot %0d holds 0x%h outside its set", s, $sampled(region_base_q[s]));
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
    // Lookups search only a unit's set, so every valid entry must be there.
    EntryInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] |-> int'(set_of(dir_tag_q[s])) == s / Ways)
      else $fatal(1, "directory slot %0d holds 0x%h outside its set", s, $sampled(dir_tag_q[s]));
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
      region_probe_prev_q <= probe_o[probe_agent_next].addr;
    end
  end
  RegionProbeOrder_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      region_probe_hs && region_probe_seen_q |->
          probe_o[probe_agent_next].addr > region_probe_prev_q)
    else $fatal(1, "region replacement probe 0x%h not above the previous probe 0x%h",
                $sampled(probe_o[probe_agent_next].addr), $sampled(region_probe_prev_q));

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
  end
  // line_also_present[s]: line slot s's line also has its presence bit set in
  // a region entry. Only the ways of the line's region set are searched:
  // RegionInSet_A keeps every valid region entry in its set, so no other slot
  // can hold the region.
  logic line_also_present[NumEntries];
  always_comb begin
    for (int s = 0; s < NumEntries; s++) begin
      line_also_present[s] = 1'b0;
      for (int w = 0; w < RegionWays; w++) begin
        region_slot_t r;
        r = region_slot_of(region_set_of(region_of(dir_tag_q[s])), w);
        if (region_valid_q[r] && region_base_q[r] == region_of(dir_tag_q[s]) &&
            region_presence_q[r][region_offset(dir_tag_q[s])]) begin
          line_also_present[s] = 1'b1;
        end
      end
    end
  end
  for (genvar s = 0; s < NumEntries; s++) begin : g_line_idle_check
    OneTable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.phase == StIdle && dir_valid_q[s] |-> !line_also_present[s])
      else $fatal(1, "line 0x%h is in line slot %0d and in its region entry's presence",
                  $sampled(dir_tag_q[s]), s);
  end
  // verilog_format: on
`endif

endmodule
