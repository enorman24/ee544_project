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
// Sectored region mode (protocol "Sectored region entries") keeps the region
// table above, but a slot's state is a sharer mask and an M bit per line of its
// region (dir_line_mask, dir_line_m); its dir_state and dir_mask stay {U, {}},
// as in the model's snapshot. Each rule above then acts on the target line's
// bits alone: the demand transition reads and writes them, demand probes and
// grants have LINE scope (so the requester promotes nothing), and a release
// clears the releaser's bit and the M bit of its line whatever last_line says,
// freeing the entry when every line's mask is empty. A victim gets one REGION
// ProbeI to each agent in any line's mask, in agent-ID order.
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
//
// Dual mode's shared pool (protocol "Shared pool") puts both entry types in one
// table of P slots in P / W sets. Each slot is {valid, type, tag, body}, the body
// as wide as the larger entry (g_pool_slots below). The dir_* and region_* arrays
// above are then the slots' line and region views, P slots each, so a slot is a
// line entry, a region entry or neither, and the rules above read and write
// either layout through the same names. A demand reads the target line's set
// and its region's set; a new entry takes only a slot holding neither type. The
// set's one replacement state (dir_next_way, dir_plru) serves both types, and a
// demand touches the region entry first, then the line entry. A victim of
// either type gets its own type's probes, with the allocation's cause
// (split_replacement for a split, else directory_replacement). A split never
// evicts the region entry it splits: tree_plru has just touched it, so never
// points to it, and round_robin takes the next way instead.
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
  localparam int SectorIndexWidth = (SECTOR_LINES > 1) ? $clog2(SECTOR_LINES) : 1;
  typedef logic [SectorIndexWidth-1:0] sector_index_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  // In the pool the dir_* and region_* entry arrays are views of the slots, and
  // region_next_way and region_plru stay at reset (g_pool_slots).
  logic dir_valid_d[NumEntries], dir_valid_q[NumEntries];
  addr_t dir_tag_d[NumEntries], dir_tag_q[NumEntries];
  dir_state_e dir_state_d[NumEntries], dir_state_q[NumEntries];
  mask_t dir_mask_d[NumEntries], dir_mask_q[NumEntries];
  // Sectored entries' per-line bits (sector_masks_t); all zero in other modes.
  sector_masks_t dir_line_mask_d[NumEntries], dir_line_mask_q[NumEntries];
  sector_m_t dir_line_m_d[NumEntries], dir_line_m_q[NumEntries];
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
    logic victim_region;  // the victim is a region entry; in the pool, of either allocation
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

  // A line's index in its sectored entry; 0 outside sectored mode, where the
  // per-line arrays have one line.
  function automatic sector_index_t sector_of(addr_t line);
    return SECTORED ? sector_index_t'((line - unit_of(line)) >> OFFSET_W) : '0;
  endfunction

  // The agents a sectored entry names in any line's mask.
  function automatic mask_t sector_holders(sector_masks_t masks);
    mask_t holders;
    holders = '0;
    for (int l = 0; l < SECTOR_LINES; l++) begin
      holders |= masks[l];
    end
    return holders;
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
  // The slots a new entry may take without a victim: in the pool, a slot that
  // holds neither entry type.
  logic line_slot_free[NumEntries];
  logic region_slot_free[NumRegions];
  if (DUAL_POOL) begin : g_pool_free
    always_comb begin
      for (int s = 0; s < NumEntries; s++) begin
        line_slot_free[s] = !dir_valid_q[s] && !region_valid_q[s];
        region_slot_free[s] = line_slot_free[s];
      end
    end
  end else begin : g_table_free
    always_comb begin
      for (int s = 0; s < NumEntries; s++) begin
        line_slot_free[s] = !dir_valid_q[s];
      end
      for (int s = 0; s < NumRegions; s++) begin
        region_slot_free[s] = !region_valid_q[s];
      end
    end
  end

  agent_t req_selected, probe_agent_next;
  req_t selected_req;
  logic selected_demand;  // selected_req is a GetS, GetM or Upgrade
  presp_t probe_resp;
  logic req_accepted, lookup_found, invalid_found, region_found, region_invalid_found;
  logic entry_allocated, entry_freed, entry_evicted;
  logic releasing;  // the active transaction, or the request accepted now, is a PutS or PutM
  // A replaced entry's probes are done this cycle (victim_done), and its slot
  // takes a line entry (line_victim_done) or a region entry (region_victim_done).
  logic victim_done, line_victim_done, region_victim_done;
  region_slot_t victim_region_slot;  // the slot of a region victim being probed
  logic presp_hs, grant_hs, commit_hs, cack_hs, mem_req_hs, mem_resp_hs;
  set_t lookup_set;
  way_t lookup_way, alloc_way;
  slot_t lookup_slot, alloc_slot;  // alloc_slot: a free way if invalid_found, else the victim
  region_set_t region_lookup_set;
  region_way_t region_lookup_way, region_alloc_way;
  region_slot_t region_lookup_slot, region_alloc_slot;
  // Pool: the region entry found shares the line's set; the line set's tree
  // after the demand's touch of it; the region set's replacement state.
  logic region_in_line_set;
  tree_t line_set_tree;
  region_way_t region_set_next_way;
  region_tree_t region_set_tree;
  addr_t selected_region;
  presence_index_t presence_next;
  logic split_demand, split_transfer;
  dir_state_e new_entry_state, fresh_entry_state;
  mask_t new_entry_mask, fresh_entry_mask;
  decide_t decide_accepted, decide_fresh;
  // The found entry's state and mask for the demand transition: the target
  // line's bits in a sectored entry.
  sector_index_t lookup_offset;
  dir_state_e found_state;
  mask_t found_mask;
  // The release that updates its entry this cycle: a PutS at acceptance, or a
  // PutM at its writeback's MemAck. release_mask is the line entry's (or the
  // sectored line's) mask after it, release_masks a sectored entry's lines
  // after it, and release_empty says the entry is then freed.
  logic release_update, release_by_region, release_empty;
  slot_t release_slot;
  mask_t release_mask;
  sector_index_t release_offset;
  sector_masks_t release_masks;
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
    // The unit in its set, and the target's region in the region table's set.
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
    // The way a new entry would take in each set: a free way if the set has one,
    // else the victim the policy names. Only a split allocates a line entry in
    // dual mode. In the pool, a split's victim is chosen after the demand's
    // touch of the region entry it splits, which may share the line's set:
    // tree_plru then points away from that entry, and round_robin, with the
    // pointer at it, takes the next way, so a split never evicts it.
    region_in_line_set = DUAL_POOL && region_found && int'(region_lookup_set) == int'(lookup_set);
    line_set_tree = dir_plru_q[lookup_set];
    if (region_in_line_set) begin
      line_set_tree =
          tree_t'(plru_touch(plru_tree_t'(line_set_tree), Ways, int'(region_lookup_way)));
    end
    invalid_found = 1'b0;
    if (TREE_PLRU) begin
      alloc_way = way_t'(plru_victim(plru_tree_t'(line_set_tree), Ways));
      for (int w = Ways - 1; w >= 0; w--) begin
        if (line_slot_free[slot_of(lookup_set, w)]) begin
          invalid_found = 1'b1;
          alloc_way = way_t'(w);
        end
      end
    end else begin
      alloc_way = dir_next_way_q[lookup_set];
      for (int k = 0; k < Ways; k++) begin
        way_t w;
        w = way_t'((int'(dir_next_way_q[lookup_set]) + k) % Ways);
        if (!invalid_found && line_slot_free[slot_of(lookup_set, int'(w))]) begin
          invalid_found = 1'b1;
          alloc_way = w;
        end
      end
      if (region_in_line_set && !invalid_found && int'(alloc_way) == int'(region_lookup_way)) begin
        alloc_way = following(alloc_way);
      end
    end
    alloc_slot = slot_of(lookup_set, int'(alloc_way));
    // The region set's replacement state: the pool's own in the pool.
    if (DUAL_POOL) begin
      region_set_next_way = region_way_t'(dir_next_way_q[set_t'(region_lookup_set)]);
      region_set_tree = region_tree_t'(dir_plru_q[set_t'(region_lookup_set)]);
    end else begin
      region_set_next_way = region_next_way_q[region_lookup_set];
      region_set_tree = region_plru_q[region_lookup_set];
    end
    region_invalid_found = 1'b0;
    if (TREE_PLRU) begin
      region_alloc_way = region_way_t'(plru_victim(plru_tree_t'(region_set_tree), RegionWays));
      for (int w = RegionWays - 1; w >= 0; w--) begin
        if (region_slot_free[region_slot_of(region_lookup_set, w)]) begin
          region_invalid_found = 1'b1;
          region_alloc_way = region_way_t'(w);
        end
      end
    end else begin
      region_alloc_way = region_set_next_way;
      for (int k = 0; k < RegionWays; k++) begin
        region_way_t w;
        w = region_way_t'((int'(region_set_next_way) + k) % RegionWays);
        if (!region_invalid_found && region_slot_free[region_slot_of(region_lookup_set, w)]) begin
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
    lookup_offset = sector_of(selected_req.line);
    if (SECTORED) begin
      found_mask = dir_line_mask_q[lookup_slot][lookup_offset];
      found_state = dir_line_m_q[lookup_slot][lookup_offset] ? DIR_M :
                    (found_mask != '0) ? DIR_S : DIR_U;
    end else begin
      found_state = dir_state_q[lookup_slot];
      found_mask = dir_mask_q[lookup_slot];
    end
    decide_accepted = lookup_found ? decide(selected_req.op, req_selected, found_state, found_mask)
                                   : decide(selected_req.op, req_selected,
                                            new_entry_state, new_entry_mask);
    decide_fresh = decide(tx_q.op, tx_q.requester, fresh_entry_state, fresh_entry_mask);
    presence_next = lowest_present(tx_q.presence_todo);
    // A replaced entry's probes are done: its slot is reused this cycle, by the
    // allocation's entry type. A region victim is the region-routed demand's
    // slot, or in the pool a split's.
    victim_done = tx_q.phase == StProbe && tx_q.probe_todo == '0 && tx_q.replacement &&
                  (!tx_q.victim_region || tx_q.presence_todo == '0);
    line_victim_done = victim_done && !tx_q.region_routed;
    region_victim_done = victim_done && tx_q.region_routed;
    victim_region_slot = tx_q.region_routed ? tx_q.region_slot : region_slot_t'(tx_q.slot);
    probe_agent_next = lowest(tx_q.probe_todo);
    probe_resp = presp_i[tx_q.probe_agent];
    presp_hs = |(presp_valid_i & presp_ready_o);
    grant_hs = |(grant_valid_o & grant_ready_i);
    commit_hs = |(commit_valid_i & commit_ready_o);
    cack_hs = |(cack_valid_o & cack_ready_i);
    mem_req_hs = mem_req_valid_o && mem_req_ready_i;
    mem_resp_hs = mem_resp_valid_i && mem_resp_ready_o;
    // The entry a release updates, and its value after: the releaser removed
    // from the line entry's mask (on last_line), or from the sectored line's
    // mask (always), or the line's presence bit cleared in the region entry.
    if (tx_q.phase == StIdle) begin
      release_update = req_accepted && selected_req.op == PUT_S;
      release_by_region = DUAL_MODE && !lookup_found;
      release_slot = lookup_slot;
      release_offset = lookup_offset;
      if (SECTORED) begin
        release_mask = dir_line_mask_q[lookup_slot][lookup_offset] & ~(mask_t'(1) << req_selected);
      end else begin
        release_mask = dir_mask_q[lookup_slot];
        if (selected_req.last_line) begin
          release_mask &= ~(mask_t'(1) << req_selected);
        end
      end
      clear_region_slot = region_lookup_slot;
      cleared_presence = region_presence_q[region_lookup_slot];
      cleared_presence[region_offset(selected_req.line)] = 1'b0;
    end else begin
      release_update = tx_q.phase == StMemAck && mem_resp_hs && tx_q.op == PUT_M;
      release_by_region = tx_q.region_routed;
      release_slot = tx_q.slot;
      release_offset = sector_of(tx_q.line);
      if (SECTORED) begin
        release_mask = dir_line_mask_q[tx_q.slot][release_offset] & ~(mask_t'(1) << tx_q.requester);
      end else begin
        release_mask = dir_mask_q[tx_q.slot];
        if (tx_q.last_line) begin
          release_mask &= ~(mask_t'(1) << tx_q.requester);
        end
      end
      clear_region_slot = tx_q.region_slot;
      cleared_presence = region_presence_q[tx_q.region_slot];
      cleared_presence[region_offset(tx_q.line)] = 1'b0;
    end
    release_masks = dir_line_mask_q[release_slot];
    release_masks[release_offset] = release_mask;
    release_empty = SECTORED ? release_masks == '0 : release_mask == '0;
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
      probe_o[probe_agent_next].scope = tx_q.replacement ? REPLACEMENT_SCOPE : TRACKING_SCOPE;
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
    // pulses; there a line entry is allocated only for a split. A victim counts
    // by its own type and the reused slot by the new entry's, which differ only
    // in the pool.
    entry_evicted = victim_done && !tx_q.victim_region;
    entry_allocated = (ev_o.demand_lookup && !lookup_found && invalid_found &&
                       (!DUAL_MODE || split_demand)) || line_victim_done;
    entry_freed = release_update && !release_by_region && release_empty;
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
      ev_o.region_evicted = victim_done && tx_q.victim_region;
      ev_o.split = commit_hs && tx_q.split;
      ev_o.presence_transfer = commit_hs && tx_q.split && tx_q.transfer;
    end
    // Every message of a transaction takes its cause from the transaction's
    // current part: a release's messages are cache replacement; while a victim
    // entry is probed, its probes, responses, MemWrites and MemAcks are
    // directory replacement, or split replacement when a dual split needed the
    // slot (a line-table victim, or in the pool a victim of either type);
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
    dir_line_mask_d = dir_line_mask_q;
    dir_line_m_d = dir_line_m_q;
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
          tx_d.victim_region = 1'b0;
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
              // Replace the victim: StProbe ProbeIs a region victim's owner for
              // each present line, or in the pool a line victim's holders,
              // before reusing the slot.
              tx_d.region_slot = region_alloc_slot;
              tx_d.replacement = 1'b1;
              tx_d.probe_invalidate = 1'b1;
              if (DUAL_POOL && dir_valid_q[region_alloc_slot]) begin
                tx_d.probe_line = dir_tag_q[region_alloc_slot];
                tx_d.probe_todo = dir_mask_q[region_alloc_slot];
              end else begin
                tx_d.victim_region = 1'b1;
                tx_d.presence_todo = region_presence_q[region_alloc_slot];
                tx_d.probe_todo = '0;
              end
              tx_d.phase = StProbe;
            end
          end else if (lookup_found || invalid_found) begin
            if (!lookup_found) begin  // allocate a free way
              dir_valid_d[alloc_slot] = 1'b1;
              dir_tag_d[alloc_slot] = unit_of(selected_req.line);
              dir_state_d[alloc_slot] = new_entry_state;
              dir_mask_d[alloc_slot] = new_entry_mask;
              dir_line_mask_d[alloc_slot] = '0;  // every sectored line U
              dir_line_m_d[alloc_slot] = '0;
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
            // (of any of its lines, if sectored), or in the pool a region
            // victim's owner for each present line, before reusing its slot.
            tx_d.slot = alloc_slot;
            tx_d.replacement = 1'b1;
            tx_d.probe_invalidate = 1'b1;
            if (DUAL_POOL && region_valid_q[alloc_slot]) begin
              tx_d.victim_region = 1'b1;
              tx_d.presence_todo = region_presence_q[alloc_slot];
              tx_d.probe_todo = '0;
            end else begin
              tx_d.probe_line = dir_tag_q[alloc_slot];
              tx_d.probe_todo = SECTORED ? sector_holders(dir_line_mask_q[alloc_slot]) :
                                           dir_mask_q[alloc_slot];
            end
            tx_d.phase = StProbe;
          end
        end
      end
      // StProbe: send the next probe, or move on when none is left
      StProbe: begin
        if (tx_q.probe_todo == '0) begin
          if (tx_q.replacement && tx_q.victim_region && tx_q.presence_todo != '0) begin
            // the region victim owner's next present line
            tx_d.probe_line = region_base_q[victim_region_slot] +
                              (addr_t'(presence_next) << OFFSET_W);
            tx_d.probe_todo = mask_t'(1) << region_owner_q[victim_region_slot];
            tx_d.presence_todo[presence_next] = 1'b0;
          end else if (tx_q.replacement && tx_q.region_routed) begin
            // The victim's lines are gone: reuse the slot, then the demand. In
            // the pool the slot loses whichever type it held.
            if (DUAL_POOL) begin
              dir_valid_d[slot_t'(tx_q.region_slot)] = 1'b0;
            end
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
          end else if (tx_q.replacement) begin  // the old entry is gone: allocate, then the demand
            if (DUAL_POOL) begin
              region_valid_d[region_slot_t'(tx_q.slot)] = 1'b0;
            end
            dir_valid_d[tx_q.slot] = 1'b1;
            dir_tag_d[tx_q.slot] = unit_of(tx_q.line);
            dir_state_d[tx_q.slot] = fresh_entry_state;
            dir_mask_d[tx_q.slot] = fresh_entry_mask;
            dir_line_mask_d[tx_q.slot] = '0;
            dir_line_m_d[tx_q.slot] = '0;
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
          end else if (SECTORED) begin
            dir_line_mask_d[tx_q.slot][sector_of(tx_q.line)] = tx_q.new_mask;
            dir_line_m_d[tx_q.slot][sector_of(tx_q.line)] = tx_q.new_state == DIR_M;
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
    // The region entry's touch comes first. In the pool it updates the pool's
    // state, which the line entry's touch then updates again, so that in a
    // shared set the line entry is the more recent.
    if (region_touch) begin
      if (DUAL_POOL) begin
        if (TREE_PLRU) begin
          dir_plru_d[set_t'(region_touch_set)] =
              tree_t'(plru_touch(plru_tree_t'(dir_plru_d[set_t'(region_touch_set)]), Ways,
                                 int'(region_touch_way)));
        end else if (region_allocate) begin
          dir_next_way_d[set_t'(region_touch_set)] = following(way_t'(region_touch_way));
        end
      end else if (TREE_PLRU) begin
        region_plru_d[region_touch_set] =
            region_tree_t'(plru_touch(plru_tree_t'(region_plru_q[region_touch_set]), RegionWays,
                                      region_touch_way));
      end else if (region_allocate) begin
        region_next_way_d[region_touch_set] = region_following(region_touch_way);
      end
    end
    if (dir_touch) begin
      if (TREE_PLRU) begin
        dir_plru_d[dir_touch_set] =
            tree_t'(plru_touch(plru_tree_t'(dir_plru_d[dir_touch_set]), Ways, dir_touch_way));
      end else if (dir_allocate) begin
        dir_next_way_d[dir_touch_set] = following(dir_touch_way);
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
      if (release_empty) begin
        dir_valid_d[release_slot] = 1'b0;
        dir_tag_d[release_slot] = '0;
        dir_state_d[release_slot] = DIR_U;
      end
      if (SECTORED) begin
        dir_line_mask_d[release_slot] = release_masks;
        dir_line_m_d[release_slot][release_offset] = 1'b0;
      end else begin
        dir_mask_d[release_slot] = release_mask;
      end
    end
  end

  // ---- State ----
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      for (int s = 0; s < Sets; s++) begin
        dir_next_way_q[s] <= '0;
        dir_plru_q[s] <= '0;
      end
      for (int s = 0; s < RegionSets; s++) begin
        region_next_way_q[s] <= '0;
        region_plru_q[s] <= '0;
      end
      tx_q <= '0;
      wb_line_q <= '0;
      buf_data_q <= '0;
    end else begin
      dir_next_way_q <= dir_next_way_d;
      dir_plru_q <= dir_plru_d;
      region_next_way_q <= region_next_way_d;
      region_plru_q <= region_plru_d;
      tx_q <= tx_d;
      wb_line_q <= wb_line_d;
      buf_data_q <= buf_data_d;
    end
  end

  // The shared pool's slots: {valid, type, tag, body}. The tag is the entry's
  // address, a line's or a region's base, so line G0's entry and region G's
  // store the same tag and only the type tells them apart. The body is as wide
  // as the larger of a line entry's {state, mask} (the state's two low bits
  // hold U, S or M) and a region entry's {owner, presence}. Outside the pool
  // each table keeps its own arrays and pool_slot_q has one unused, zero slot.
  localparam int LineBodyW = 2 + AGENTS;
  localparam int RegionBodyW = AGENT_W + PRESENCE_W;
  localparam int PoolBodyW = (LineBodyW > RegionBodyW) ? LineBodyW : RegionBodyW;
  localparam int PoolSlots = DUAL_POOL ? NumEntries : 1;
  typedef struct packed {
    logic valid;
    logic region;  // the type: a region entry, else a line entry
    addr_t tag;
    logic [PoolBodyW-1:0] body;
  } pool_slot_t;
  pool_slot_t pool_slot_d[PoolSlots], pool_slot_q[PoolSlots];
  if (DUAL_POOL) begin : g_pool_slots
    // Each slot stores the next state of the one entry type it then holds; a
    // free slot keeps the line view's fields.
    always_comb begin
      for (int s = 0; s < NumEntries; s++) begin
        pool_slot_d[s].valid = dir_valid_d[s] || region_valid_d[s];
        pool_slot_d[s].region = region_valid_d[s];
        if (region_valid_d[s]) begin
          pool_slot_d[s].tag = region_base_d[s];
          pool_slot_d[s].body = PoolBodyW'({region_owner_d[s], region_presence_d[s]});
        end else begin
          pool_slot_d[s].tag = dir_tag_d[s];
          pool_slot_d[s].body = PoolBodyW'({2'(dir_state_d[s]), dir_mask_d[s]});
        end
      end
    end
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        for (int s = 0; s < NumEntries; s++) begin
          pool_slot_q[s] <= '0;
        end
      end else begin
        pool_slot_q <= pool_slot_d;
      end
    end
    // The views: a slot read as an entry of its own type. The other type's view
    // of the slot is an invalid, all-zero entry.
    always_comb begin
      for (int s = 0; s < NumEntries; s++) begin
        logic is_region;
        logic [1:0] state;
        is_region = pool_slot_q[s].region;
        dir_valid_q[s] = pool_slot_q[s].valid && !is_region;
        dir_tag_q[s] = is_region ? '0 : pool_slot_q[s].tag;
        {state, dir_mask_q[s]} = is_region ? '0 : pool_slot_q[s].body[LineBodyW-1:0];
        dir_state_q[s] = dir_state_e'(3'(state));
        dir_line_mask_q[s] = '0;
        dir_line_m_q[s] = '0;
        region_valid_q[s] = pool_slot_q[s].valid && is_region;
        region_base_q[s] = is_region ? pool_slot_q[s].tag : '0;
        {region_owner_q[s], region_presence_q[s]} =
            is_region ? pool_slot_q[s].body[RegionBodyW-1:0] : '0;
      end
    end
  end else begin : g_table_flops
    assign pool_slot_d[0] = '0;
    assign pool_slot_q[0] = '0;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        for (int s = 0; s < NumEntries; s++) begin
          dir_valid_q[s] <= 1'b0;
          dir_tag_q[s] <= '0;
          dir_state_q[s] <= DIR_U;
          dir_mask_q[s] <= '0;
          dir_line_mask_q[s] <= '0;
          dir_line_m_q[s] <= '0;
        end
        for (int s = 0; s < NumRegions; s++) begin
          region_valid_q[s] <= 1'b0;
          region_base_q[s] <= '0;
          region_owner_q[s] <= '0;
          region_presence_q[s] <= '0;
        end
      end else begin
        dir_valid_q <= dir_valid_d;
        dir_tag_q <= dir_tag_d;
        dir_state_q <= dir_state_d;
        dir_mask_q <= dir_mask_d;
        dir_line_mask_q <= dir_line_mask_d;
        dir_line_m_q <= dir_line_m_d;
        region_valid_q <= region_valid_d;
        region_base_q <= region_base_d;
        region_owner_q <= region_owner_d;
        region_presence_q <= region_presence_d;
      end
    end
  end

`ifndef SYNTHESIS
  logic release_last_line;
  agent_t releaser;
  sector_masks_t release_only;  // a sectored entry whose one tracked line is the releaser's alone
  // Every line U, S or M by the sectored state table: an M bit only with one
  // mask bit.
  function automatic logic legal_lines(sector_masks_t masks, sector_m_t m);
    for (int l = 0; l < SECTOR_LINES; l++) begin
      if (m[l] && !$onehot(masks[l])) begin
        return 1'b0;
      end
    end
    return 1'b1;
  endfunction
  // Two values of a sectored entry agree on every line except line i.
  function automatic logic same_other_lines(sector_masks_t a, sector_masks_t b, sector_m_t a_m,
                                            sector_m_t b_m, sector_index_t i);
    a[i] = '0;
    b[i] = '0;
    a_m[i] = 1'b0;
    b_m[i] = 1'b0;
    return a == b && a_m == b_m;
  endfunction
  always_comb begin
    release_last_line = (tx_q.phase == StIdle) ? selected_req.last_line : tx_q.last_line;
    releaser = (tx_q.phase == StIdle) ? req_selected : tx_q.requester;
    release_only = '0;
    release_only[release_offset] = mask_t'(1) << releaser;
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // A release must name a line this directory tracks, with the releaser
  // registered (the model's "release has no directory coverage" and
  // "releasing agent is not registered"): in its line entry (in the line's
  // mask, if sectored), or in dual mode, without one, as the region's owner
  // with the line present. An unexpected message ends the run.
  ReleaseCovered_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && (selected_req.op == PUT_S || selected_req.op == PUT_M) |->
          (lookup_found ? found_mask[req_selected] :
           DUAL_MODE && region_found && region_owner_q[region_lookup_slot] == req_selected &&
           region_presence_q[region_lookup_slot][region_offset(selected_req.line)]))
    else $fatal(1, "release of 0x%h by cache %0d: no directory coverage",
                $sampled(selected_req.line), $sampled(req_selected));
  // An Upgrade's requester holds the line in S, so its line entry (the one
  // table's entry, a line entry in dual mode, the target's bits if sectored)
  // is S with the requester in the mask (the model's "Upgrade requester is not
  // a registered sharer").
  UpgradeFromSharer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && selected_req.op == UPGRADE |->
          lookup_found && found_state == DIR_S && found_mask[req_selected])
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
  // DGC_NO_SLOT_SVA leaves out the per-entry and per-set checks, one assertion per
  // entry or set, which make VCS compile for hours at headline sizes (tb/sim/README.md).
`ifndef DGC_NO_SLOT_SVA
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
             dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s]) ||
            // In the pool a reused victim's slot loses its line entry to the new
            // region entry.
            (DUAL_POOL && region_victim_done && s == int'(tx_q.region_slot) && !dir_valid_d[s] &&
             dir_tag_d[s] == dir_tag_q[s] && dir_state_d[s] == dir_state_q[s] &&
             dir_mask_d[s] == dir_mask_q[s]))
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
              (!region_valid_d[s] && region_presence_d[s] == '0))) ||
            // In the pool a reused victim's slot loses its region entry to the
            // split's new line entry.
            (DUAL_POOL && line_victim_done && s == int'(tx_q.slot) && !region_valid_d[s] &&
             region_base_d[s] == region_base_q[s] && region_owner_d[s] == region_owner_q[s] &&
             region_presence_d[s] == region_presence_q[s]))
      else $fatal(1, "region slot %0d changed during the demand for 0x%h before its Commit", s,
                  $sampled(demand_line));
  end
`endif
  // Replacement state changes only as the configured policy says: a
  // round_robin pointer on a new allocation in its set, tree bits on a touch.
  // Releases, probes and frees therefore leave it alone. The expected set and
  // unit come from the transaction, not from the signals that select the set
  // and way to write: a touch must update exactly that set, and the touched
  // way must hold the unit after the edge, since a demand touches the entry it
  // finds or allocates. In the pool the region entry's touches and allocations
  // update the pool's one state (the dir_* arrays), first when both entries
  // share a set, and the region table's own arrays never change.
  addr_t txn_line;
  set_t txn_set;
  region_set_t txn_region_set;
  logic pool_region_touch;  // a region touch of the pool's state, in the line's set if shared
  tree_t line_touch_base;   // the line's set tree that a line touch starts from
  assign txn_line = tx_q.phase == StIdle ? selected_req.line : tx_q.line;
  assign txn_set = set_of(unit_of(txn_line));
  assign txn_region_set = region_set_of(region_of(txn_line));
  assign pool_region_touch = DUAL_POOL && region_touch;
  assign line_touch_base =
      (pool_region_touch && int'(txn_region_set) == int'(txn_set)) ?
      tree_t'(plru_touch(plru_tree_t'(dir_plru_q[txn_set]), Ways, int'(region_touch_way))) :
      dir_plru_q[txn_set];
`ifndef DGC_NO_SLOT_SVA
  for (genvar s = 0; s < Sets; s++) begin : g_set_check
    PointerOnAllocation_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_next_way_d[s] != dir_next_way_q[s] |->
            !TREE_PLRU && ((dir_allocate && txn_set == set_t'(s)) ||
                           (pool_region_touch && region_allocate && int'(txn_region_set) == s)))
      else $fatal(1, "directory set %0d pointer moved without an allocation", s);
    TreeOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_plru_d[s] != dir_plru_q[s] |->
            TREE_PLRU && ((dir_touch && txn_set == set_t'(s)) ||
                          (pool_region_touch && int'(txn_region_set) == s)))
      else $fatal(1, "directory set %0d tree changed without a touch", s);
  end
`endif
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
              tree_t'(plru_touch(plru_tree_t'(line_touch_base), Ways, dir_touch_way)))
    else $fatal(1, "directory set %0d tree not updated by a touch", $sampled(txn_set));
`ifndef DGC_NO_SLOT_SVA
  for (genvar s = 0; s < RegionSets; s++) begin : g_region_set_check
    RegionPointerOnAllocation_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_next_way_d[s] != region_next_way_q[s] |->
            !DUAL_POOL && !TREE_PLRU && region_allocate && txn_region_set == region_set_t'(s))
      else $fatal(1, "region set %0d pointer moved without an allocation", s);
    RegionTreeOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_plru_d[s] != region_plru_q[s] |->
            !DUAL_POOL && TREE_PLRU && region_touch && txn_region_set == region_set_t'(s))
      else $fatal(1, "region set %0d tree changed without a touch", s);
  end
`endif
  RegionTouchHoldsUnit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      region_touch |->
          region_valid_d[region_slot_of(txn_region_set, int'(region_touch_way))] &&
          region_base_d[region_slot_of(txn_region_set, int'(region_touch_way))] ==
              region_of(txn_line))
    else $fatal(1, "region set %0d: touched way %0d does not hold the region of 0x%h",
                $sampled(txn_region_set), $sampled(region_touch_way), $sampled(txn_line));
  RegionPointerAdvances_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      !TREE_PLRU && region_allocate |->
          (DUAL_POOL ? int'(dir_next_way_d[set_t'(txn_region_set)]) :
                       int'(region_next_way_d[txn_region_set])) ==
              int'(region_following(region_touch_way)))
    else $fatal(1, "region set %0d pointer not advanced past an allocation",
                $sampled(txn_region_set));
  // A line touch in the same pool set follows; TreeUpdatesOnTouch_A checks both.
  RegionTreeUpdatesOnTouch_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      TREE_PLRU && region_touch && !(pool_region_touch && dir_touch &&
                                     int'(txn_region_set) == int'(txn_set)) |->
          (DUAL_POOL ?
               dir_plru_d[set_t'(txn_region_set)] ==
                   tree_t'(plru_touch(plru_tree_t'(dir_plru_q[set_t'(txn_region_set)]), Ways,
                                      int'(region_touch_way))) :
               region_plru_d[txn_region_set] ==
                   region_tree_t'(plru_touch(plru_tree_t'(region_plru_q[txn_region_set]),
                                             RegionWays, region_touch_way))))
    else $fatal(1, "region set %0d tree not updated by a touch", $sampled(txn_region_set));
`ifndef DGC_NO_SLOT_SVA
  for (genvar s = 0; s < NumRegions; s++) begin : g_region_entry_check
    RegionInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_valid_q[s] |-> int'(region_set_of(region_base_q[s])) == s / RegionWays)
      else $fatal(1, "region slot %0d holds 0x%h outside its set", s, $sampled(region_base_q[s]));
  end
  // Replacement reuses a slot without clearing its valid bit, so only a
  // release frees an entry: a set bit from the entry's only holder, or in a
  // sectored entry, whatever the bit, a release by the only holder of the only
  // tracked line. In the pool a line victim's slot reused by a region entry
  // also loses its line entry.
  for (genvar s = 0; s < NumEntries; s++) begin : g_entry_check
    FreeOnLastRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] && !dir_valid_d[s] |->
            (release_update && !release_by_region && release_slot == slot_t'(s) &&
             (SECTORED ? dir_line_mask_q[s] == release_only && dir_line_mask_d[s] == '0 :
                         release_last_line && dir_mask_q[s] == (mask_t'(1) << releaser) &&
                         dir_mask_d[s] == '0)) ||
            (DUAL_POOL && region_victim_done && s == int'(tx_q.region_slot) &&
             !tx_q.victim_region))
      else $fatal(1, "directory slot %0d freed without a last-line release by its only holder", s);
    // Lookups search only a unit's set, so every valid entry must be there.
    EntryInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        dir_valid_q[s] |-> int'(set_of(dir_tag_q[s])) == s / Ways)
      else $fatal(1, "directory slot %0d holds 0x%h outside its set", s, $sampled(dir_tag_q[s]));
    ClearBitKeepsEntry_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        !SECTORED && release_update && !release_by_region && !release_last_line &&
        release_slot == slot_t'(s) |->
            dir_valid_d[s] == dir_valid_q[s] && dir_tag_d[s] == dir_tag_q[s] &&
            dir_state_d[s] == dir_state_q[s] && dir_mask_d[s] == dir_mask_q[s])
      else $fatal(1, "release with last_line clear changed directory slot %0d", s);
    // Sectored invariants (protocol "Sectored invariants"). Each line is U, S
    // or M by the state table, the entry's own state and mask stay {U, {}}, and
    // an invalid entry tracks nothing.
    SectoredLegalLines_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        SECTORED |->
            legal_lines(dir_line_mask_q[s], dir_line_m_q[s]) && dir_state_q[s] == DIR_U &&
            dir_mask_q[s] == '0 &&
            (dir_valid_q[s] || (dir_line_mask_q[s] == '0 && dir_line_m_q[s] == '0)))
      else $fatal(1, "directory slot %0d: illegal sectored bits", s);
    // Between transactions a valid entry tracks a line (one starts all U and
    // gets its first registration at Commit).
    SectoredEntryTracks_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        SECTORED && tx_q.phase == StIdle && dir_valid_q[s] |->
            sector_holders(dir_line_mask_q[s]) != '0)
      else $fatal(1, "directory slot %0d is valid and tracks no line", s);
    // A line's bits change only by its own demand's Commit or release, or all
    // at once to U when a victim's slot is reused; no other line of the entry
    // changes then. A release removes exactly the releaser and clears M.
    SectoredLineChange_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        SECTORED &&
        (dir_line_mask_d[s] != dir_line_mask_q[s] || dir_line_m_d[s] != dir_line_m_q[s]) |->
            (line_victim_done && tx_q.slot == slot_t'(s) && dir_line_mask_d[s] == '0 &&
             dir_line_m_d[s] == '0) ||
            (commit_hs && tx_q.slot == slot_t'(s) &&
             same_other_lines(dir_line_mask_d[s], dir_line_mask_q[s], dir_line_m_d[s],
                              dir_line_m_q[s], sector_of(tx_q.line))) ||
            (release_update && !release_by_region && release_slot == slot_t'(s) &&
             same_other_lines(dir_line_mask_d[s], dir_line_mask_q[s], dir_line_m_d[s],
                              dir_line_m_q[s], release_offset) &&
             dir_line_mask_d[s][release_offset] ==
                 (dir_line_mask_q[s][release_offset] & ~(mask_t'(1) << releaser)) &&
             !dir_line_m_d[s][release_offset]))
      else $fatal(1, "directory slot %0d: sectored bits changed outside Commit, release or reuse",
                  s);
  end
`endif
  // A sectored demand publishes its proposal in the target line's bits at
  // Commit. dgc_line_dir_sva's PublishAtCommit_A sees those bits only as a
  // state derived from them; this checks the M bit and mask directly.
  SectoredPublishAtCommit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      SECTORED && commit_hs |->
          dir_line_mask_d[tx_q.slot][sector_of(tx_q.line)] == tx_q.new_mask &&
          dir_line_m_d[tx_q.slot][sector_of(tx_q.line)] == (tx_q.new_state == DIR_M))
    else $fatal(1, "sectored line 0x%h not published at Commit", $sampled(tx_q.line));

  // A region victim's replacement probes the victim owner's present lines in
  // address order (the model's order), and the model compares state after each
  // record.
  logic region_replacement, region_probe_hs;
  logic region_probe_seen_q;
  addr_t region_probe_prev_q;
  always_comb begin
    region_replacement = tx_q.replacement && tx_q.victim_region;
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
`ifndef DGC_NO_SLOT_SVA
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
`endif

  // Shared pool rules (protocol "Shared pool"). These read the slots
  // themselves, not the dir_* and region_* views, and find sets and tags by
  // their own arithmetic, not by the design's helpers. They use the package's
  // tree_plru functions, which define the policy.
  if (DUAL_POOL) begin : g_pool_check
    localparam int PoolSets = NumEntries / Ways;
    localparam longint unsigned SpanBytes =
        dgc_cfg_pkg::CFG_LINE_BYTES * dgc_cfg_pkg::CFG_REGION_LINES;
    // A region slot's owner, by the body layout, and whether a slot holds an
    // entry of type region with address tag.
    function automatic agent_t slot_owner(pool_slot_t p);
      return p.body[PRESENCE_W+:AGENT_W];
    endfunction
    function automatic logic holds(pool_slot_t p, logic region, addr_t tag);
      return p.valid && p.region == region && p.tag == tag;
    endfunction

    // The accepted request's line-type and region-type entries in their sets,
    // whether each set is full, and the victim the policy names there: for a
    // split after its touch of the region entry, which a round_robin split
    // never takes.
    addr_t chk_line, chk_region;
    int chk_line_set, chk_region_set, chk_line_way, chk_region_way;
    int split_victim_way, region_victim_way;
    logic chk_line_hit, chk_region_hit, chk_line_full, chk_region_full, chk_split, chk_neither;
    logic same_set;
    plru_tree_t split_tree;
    always_comb begin
      chk_line = selected_req.line;
      chk_region = chk_line - chk_line % addr_t'(SpanBytes);
      chk_line_set = int'((chk_line / LINE_BYTES) % PoolSets);
      chk_region_set = int'((chk_region / SpanBytes) % PoolSets);
      chk_line_hit = 1'b0;
      chk_region_hit = 1'b0;
      chk_line_way = 0;
      chk_region_way = 0;
      chk_line_full = 1'b1;
      chk_region_full = 1'b1;
      for (int w = 0; w < Ways; w++) begin
        pool_slot_t line_slot, region_slot;
        line_slot = pool_slot_q[chk_line_set*Ways+w];
        region_slot = pool_slot_q[chk_region_set*Ways+w];
        chk_line_full &= line_slot.valid;
        chk_region_full &= region_slot.valid;
        if (!chk_line_hit && holds(line_slot, 1'b0, chk_line)) begin
          chk_line_hit = 1'b1;
          chk_line_way = w;
        end
        if (!chk_region_hit && holds(region_slot, 1'b1, chk_region)) begin
          chk_region_hit = 1'b1;
          chk_region_way = w;
        end
      end
      chk_split = (selected_req.op == GET_S || selected_req.op == GET_M) && !chk_line_hit &&
                  chk_region_hit &&
                  slot_owner(pool_slot_q[chk_region_set*Ways+chk_region_way]) != req_selected;
      chk_neither = selected_demand && !chk_line_hit && !chk_region_hit;
      same_set = chk_region_hit && chk_line_set == chk_region_set;
      split_tree = plru_tree_t'(dir_plru_q[chk_line_set]);
      if (same_set) begin
        split_tree = plru_touch(split_tree, Ways, chk_region_way);
      end
      if (TREE_PLRU) begin
        split_victim_way = plru_victim(split_tree, Ways);
        region_victim_way = plru_victim(plru_tree_t'(dir_plru_q[chk_region_set]), Ways);
      end else begin
        split_victim_way = int'(dir_next_way_q[chk_line_set]);
        if (same_set && split_victim_way == chk_region_way) begin
          split_victim_way = (split_victim_way + 1) % Ways;
        end
        region_victim_way = int'(dir_next_way_q[chk_region_set]);
      end
    end
    // The type tells a line entry from a region entry with an equal stored
    // address in one set (line G0 and region G both store G's base).
    PoolLookupType_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        req_accepted |->
            lookup_found == chk_line_hit && (!chk_line_hit || int'(lookup_way) == chk_line_way) &&
            region_found == chk_region_hit &&
            (!chk_region_hit || int'(region_lookup_way) == chk_region_way))
      else $fatal(1, "pool lookup of 0x%h: line %0d/%0d, region %0d/%0d; slots %0d/%0d, %0d/%0d",
                  $sampled(chk_line), $sampled(lookup_found), $sampled(lookup_way),
                  $sampled(region_found), $sampled(region_lookup_way), $sampled(chk_line_hit),
                  $sampled(chk_line_way), $sampled(chk_region_hit), $sampled(chk_region_way));
    // A full set's victim is the way its one replacement state names, among all
    // ways whatever their types; a split's is after its region touch, and never
    // the region entry it splits.
    PoolVictimChoice_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        req_accepted && ((chk_split && chk_line_full) || (chk_neither && chk_region_full)) |->
            tx_d.replacement &&
            (chk_split ? int'(tx_d.slot) == chk_line_set * Ways + split_victim_way :
                         int'(tx_d.region_slot) == chk_region_set * Ways + region_victim_way))
      else $fatal(1, "pool victim for 0x%h: slot %0d or %0d, expected way %0d or %0d",
                  $sampled(chk_line), $sampled(tx_d.slot), $sampled(tx_d.region_slot),
                  $sampled(split_victim_way), $sampled(region_victim_way));
    // tree_plru: a demand that finds both entries in one set touches the region
    // entry, then the line entry, so the line entry is the more recent.
    PoolTouchOrder_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        TREE_PLRU && req_accepted && selected_demand && chk_line_hit && same_set |->
            plru_tree_t'(dir_plru_d[chk_line_set]) ==
                plru_touch(plru_touch(plru_tree_t'(dir_plru_q[chk_line_set]), Ways, chk_region_way),
                           Ways, chk_line_way))
      else $fatal(1, "pool set %0d: tree not touched region way %0d, then line way %0d",
                  $sampled(chk_line_set), $sampled(chk_region_way), $sampled(chk_line_way));

    // From a split's acceptance until its Commit, the region entry it splits
    // stays in the next state, and every victim message has the cause of the
    // allocation (split_replacement for a split, directory_replacement for a
    // new region entry), whatever the victim's type.
    logic split_q;
    addr_t split_region_q;
    agent_t split_owner_q;
    logic split_region_kept;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        split_q <= 1'b0;
        split_region_q <= '0;
        split_owner_q <= '0;
      end else if (tx_q.phase == StIdle) begin
        split_q <= req_accepted && chk_split;
        split_region_q <= chk_region;
        split_owner_q <= slot_owner(pool_slot_q[chk_region_set*Ways+chk_region_way]);
      end
    end
    always_comb begin
      split_region_kept = 1'b0;
      for (int w = 0; w < Ways; w++) begin
        pool_slot_t p;
        p = pool_slot_d[int'((split_region_q / SpanBytes) % PoolSets)*Ways+w];
        if (holds(p, 1'b1, split_region_q) && slot_owner(p) == split_owner_q) begin
          split_region_kept = 1'b1;
        end
      end
    end
    PoolSplitKeepsRegion_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        split_q && tx_q.phase != StIdle && tx_q.phase != StCommitAck && !commit_hs |->
            split_region_kept)
      else $fatal(1, "a split of 0x%h replaced the region entry it splits", $sampled(tx_q.line));
    PoolVictimCause_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.replacement |->
            ev_o.cause == (split_q ? CAUSE_SPLIT_REPLACEMENT : CAUSE_DIRECTORY_REPLACEMENT))
      else $fatal(1, "pool victim traffic for 0x%h has cause %0d, split %0d", $sampled(tx_q.line),
                  $sampled(ev_o.cause), $sampled(split_q));

    // Each slot holds at most one entry type, and a valid slot's address is
    // aligned for its type and in the set its type selects.
`ifndef DGC_NO_SLOT_SVA
    for (genvar s = 0; s < NumEntries; s++) begin : g_pool_slot_check
      PoolOneType_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          !(dir_valid_d[s] && region_valid_d[s]))
        else $fatal(1, "pool slot %0d given a line entry and a region entry", s);
      PoolSlotInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          pool_slot_q[s].valid |->
              (pool_slot_q[s].region ?
                   pool_slot_q[s].tag % SpanBytes == 0 &&
                   (pool_slot_q[s].tag / SpanBytes) % PoolSets == s / Ways :
                   pool_slot_q[s].tag % LINE_BYTES == 0 &&
                   (pool_slot_q[s].tag / LINE_BYTES) % PoolSets == s / Ways))
        else $fatal(1, "pool slot %0d holds 0x%h (region %0d) outside its set", s,
                    $sampled(pool_slot_q[s].tag), $sampled(pool_slot_q[s].region));
    end
`endif
  end
  // verilog_format: on
`endif

endmodule
