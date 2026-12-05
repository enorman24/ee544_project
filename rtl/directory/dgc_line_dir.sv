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
//   memory, and under serialization nothing can invalidate it first. It finds
//   an S line entry with the requester in its mask, or with lazy merge its own
//   dual region entry with the target's bit set (UpgradeFromSharer_A), so it
//   never allocates or splits;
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
// Lazy merge (dual_merge: lazy, protocol "Lazy merge"): a set presence bit means
// only the owner may hold the line, in S or M. Before a line victim is probed,
// StMerge spends one cycle on a second region lookup, of the victim's region in
// the published table. If the victim's mask names one agent that owns that
// entry, the victim merges: no probe, no replacement-state change, the slot is
// reused as after the probes, and Commit sets the victim's bit (in the same
// update that clears a split's target bit, when the region is the one being
// split). The owner's demand on a set-bit line with no line entry takes the
// region row: a GetM reads memory, an Upgrade gets GrantM without data. A split
// of a set-bit line probes the owner as above; a ProbeS to an S copy changes
// nothing. With two tables only splits replace line entries; with the pool any
// allocation can.
//
// Owner bypass (protocol "Owner bypass"): each region entry also has a bypass
// state, none, granted or revoked. A region-routed demand that allocates its
// entry, or finds the owner's granted entry, is granted when no line entry
// tracks a line of the region (tracked_lines, checked at MemData): its GrantM
// carries the grant bit, and Commit publishes the entry granted. The owner
// then reads memory itself on its data misses in the region, so it may hold
// lines whose bits are clear ("unseen"). A split of a granted or revoked entry
// starts its line entry M, {owner} whatever the bit says; on a granted entry
// its demand probe carries the revoke bit and Commit publishes it revoked.
// Such an entry is never freed by a split or by its bits emptying: an owner
// release with no line entry is accepted whatever the bit, and frees it only
// with last_line set (the caches compute that bit over the region). A granted
// or revoked victim gets one REGION ProbeI to its owner, the sweep, whose mask
// names the lines a line entry tracks.
//
// The resync (bypass_resync: held_mask, protocol "Resync at revocation"): the
// owner's ProbeDone to a split's revoke probe carries its held mask, the lines
// of the region it holds. At that ProbeDone the owner leaves the split's
// proposed line entry if its mask lacks the target; at Commit the region
// entry's presence becomes the mask less the target and its state none, and it
// is freed if no bit is left. No entry is ever revoked.
//
// The recently-split filter (split_filter_bits > 0, protocol "Recently-split
// filter"): a bit array over region numbers, outside both tables. A "Neither"
// allocation whose line-table check passes is still refused the grant (starts
// none) when every one of its region's H3 buckets is set. Each Commit counts
// toward split_filter_period; the period's last one clears the array, then a
// split that revokes a granted entry sets its region's buckets.
//
// The non-inclusive line directory (hidden_filter_buckets > 0, line and dual
// mode, protocol "Non-inclusive line directory"): H counters outside the
// tables count hidden copies, valid copies of lines with no line entry and no
// set bit. A line victim that is S and whose copies fit in its counter is
// hidden: no probe, its popcount added (after the merge check with lazy
// merge). A demand that finds no line entry, no set bit and a nonzero counter
// searches: it takes a line entry starting U (in dual mode a split when
// another agent owns the region entry, else a hidden-line allocation, which
// changes no region entry), probes every other agent with the search bit, and
// rebuilds the entry from the ProbeDones' held bits; Commit takes those
// holders and the requester's own hidden copy (an Upgrade, or a GetM with
// held) from the counter. A PutS that finds neither is a hidden release: minus
// 1, ReleaseAck, no entry change. So an Upgrade may then allocate, and split.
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
//
// SramTables (decision 0003 section 11) stores each table in a one-port memory
// of one word per set (g_windows), for line, coarse region and dual mode with
// either layout and lazy merge; the other options stop at g_sram_check. The rules
// above stay; only cycles change: a request waits for its sets to be read, and
// lazy merge's lookup for its set (StMergeRead). 0 keeps flip-flop tables.
module dgc_line_dir
  import dgc_pkg::*;
#(
  parameter bit SramTables = 1'b0
) (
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
  // The tables' sizes. With SramTables the logic below runs on windows, register
  // copies of the sets a transaction uses (g_windows), so NumEntries, Sets,
  // NumRegions and RegionSets count window slots and windows there, and a slot
  // is window * ways + way. Line windows: the target's line-type set; in the
  // pool also its region set and, with lazy merge, the merge set. Region
  // windows (two tables): the region set, and the merge set.
  localparam int Ways = DIRECTORY_WAYS;
  localparam int TableEntries = int'(DIRECTORY_ENTRIES);
  localparam int TableSets = TableEntries / Ways;
  localparam int TableSetWidth = (TableSets > 1) ? $clog2(TableSets) : 1;
  localparam int LineWindows = !DUAL_POOL ? 1 : DUAL_MERGE ? 3 : 2;
  localparam int NumEntries = SramTables ? LineWindows * Ways : TableEntries;
  localparam int SlotWidth = (NumEntries > 1) ? $clog2(NumEntries) : 1;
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
  localparam int TableRegions = (REGION_TABLE_ENTRIES > 0) ? int'(REGION_TABLE_ENTRIES) : 1;
  localparam int RegionWays = REGION_TABLE_WAYS;
  localparam int TableRegionSets = TableRegions / RegionWays;
  localparam int TableRegionSetWidth = (TableRegionSets > 1) ? $clog2(TableRegionSets) : 1;
  localparam int RegionWindows = DUAL_MERGE ? 2 : 1;
  localparam int NumRegions = !SramTables ? TableRegions : DUAL_POOL ? NumEntries :
                              DUAL_MODE ? RegionWindows * RegionWays : 1;
  localparam int RegionSlotWidth = (NumRegions > 1) ? $clog2(NumRegions) : 1;
  localparam int RegionSets = NumRegions / RegionWays;
  localparam int RegionWayWidth = (RegionWays > 1) ? $clog2(RegionWays) : 1;
  localparam int RegionSetWidth = (RegionSets > 1) ? $clog2(RegionSets) : 1;
  localparam int RegionTreeBits = (RegionWays > 1) ? RegionWays - 1 : 1;
  localparam int RegionShift = $clog2(REGION_BYTES);
  typedef logic [RegionSlotWidth-1:0] region_slot_t;
  typedef logic [RegionWayWidth-1:0] region_way_t;
  typedef logic [RegionSetWidth-1:0] region_set_t;
  typedef logic [RegionTreeBits-1:0] region_tree_t;
  localparam int PresenceIndexWidth = (PRESENCE_W > 1) ? $clog2(PRESENCE_W) : 1;
  typedef logic [PresenceIndexWidth-1:0] presence_index_t;
  localparam int SectorIndexWidth = (SECTOR_LINES > 1) ? $clog2(SECTOR_LINES) : 1;
  typedef logic [SectorIndexWidth-1:0] sector_index_t;

  // The owner bypass, region buffer and filters read whole tables or other
  // sets (tracked_lines, hide_fits, the filter arrays), and sectored entries
  // make a set too wide to read at once.
  if (SramTables && (SECTORED || BYPASS_TABLE || BYPASS_RESYNC || SPLIT_FILTER ||
                     NON_INCLUSIVE)) begin : g_sram_check
    $fatal(1, "SRAM tables: no sectored entries, owner bypass, region buffer or filter");
  end

  // SRAM tables: which sets the windows hold (g_windows; all invalid with flip-flop
  // tables). tables_ready rises after the reset sweep; request_held says the
  // windows hold the selected request's sets, read for it.
  logic tables_ready, request_held;
  logic [LineWindows-1:0] line_win_valid_q;
  logic [TableSetWidth-1:0] line_win_set_q[LineWindows];
  logic [RegionWindows-1:0] region_win_valid_q;
  logic [TableRegionSetWidth-1:0] region_win_set_q[RegionWindows];

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  // In the pool the dir_* and region_* entry arrays are views of the slots, and
  // region_next_way and region_plru stay at reset (g_pool_slots). Those views are
  // combinational but keep their _q names, an accepted exception (0003), so pool-off
  // readers need no second spelling.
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
  bypass_e region_bypass_d[NumRegions], region_bypass_q[NumRegions];  // none without the bypass
  region_way_t region_next_way_d[RegionSets], region_next_way_q[RegionSets];
  region_tree_t region_plru_d[RegionSets], region_plru_q[RegionSets];
  // The recently-split filter's bits and its demand Commits since the last
  // clear (below the period, at most 2^32 - 1, so the count + 1 fits 32 bits).
  logic [SPLIT_FILTER_BITS-1:0] split_filter_d, split_filter_q;
  logic [31:0] split_filter_commits_d, split_filter_commits_q;
  // The non-inclusive filter's counters, each the number of hidden copies of
  // its lines, outside both tables and the pool like replacement state.
  hidden_count_t hidden_count_d[HIDDEN_BUCKETS], hidden_count_q[HIDDEN_BUCKETS];

  // ---- The active transaction ----
  typedef enum logic [3:0] {
    StIdle,
    StMerge,
    StProbe,
    StProbeResp,
    StMemWrite,
    StMemAck,
    StMemRead,
    StMemData,
    StGrant,
    StCommit,
    StCommitAck,
    StReleaseAck,
    StMergeRead  // SRAM tables: reads the merge set before StMerge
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
    // Owner bypass: the demand allocates its region entry; the grant check
    // passed (GrantM carries the grant bit; Commit publishes the entry granted);
    // a split of a granted or revoked entry whose target bit is clear (the
    // line entry starts M, {owner}); a split of a granted entry (its demand
    // probe revokes; Commit publishes the entry revoked); and the region
    // victim is granted or revoked (one masked REGION ProbeI, the sweep).
    logic region_new;
    logic grant_bypass;
    logic unseen;
    logic revoke;
    logic sweep;
    region_presence_t held;  // the resync: the revoke probe's held mask, from its ProbeDone
    logic replacement;   // probing a victim entry (region_slot's if region_routed) before reuse
    logic victim_region;  // the victim is a region entry; in the pool, of either allocation
    region_presence_t presence_todo;  // region victim's present lines still to probe
    // Lazy merge: the line victim becomes bit merge_offset of region slot
    // merge_slot's entry, published at Commit.
    logic merge;
    region_slot_t merge_slot;
    presence_index_t merge_offset;
    // Non-inclusive: the demand searches (its probes go to every other agent
    // and carry the search bit); the requester's own copy was hidden (an
    // Upgrade, or a GetM with held), which Commit also counts; the agents whose
    // search ProbeDone had held (Q); and the line victim is hidden (no probes).
    logic search;
    logic requester_held;
    mask_t search_holders;
    logic hide;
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
  // A unit's set in the table: the line number, or the region number in region
  // mode, mod the sets.
  function automatic int line_table_set(addr_t unit);
    return int'((unit >> UnitShift) % addr_t'(TableSets));
  endfunction

  // A region base's set in the region table, or in the pool.
  function automatic int region_table_set(addr_t base);
    return int'((base >> RegionShift) % addr_t'(TableRegionSets));
  endfunction

  // SRAM tables: whether a window holds table set s, and which. The pool's
  // region entries share its line windows.
  function automatic logic line_held(int s);
    logic held;
    held = 1'b0;
    for (int k = 0; k < LineWindows; k++) begin
      held |= line_win_valid_q[k] && int'(line_win_set_q[k]) == s;
    end
    return held;
  endfunction

  function automatic int line_window_of(int s);
    int window;
    window = 0;
    for (int k = 0; k < LineWindows; k++) begin
      if (line_win_valid_q[k] && int'(line_win_set_q[k]) == s) begin
        window = k;
      end
    end
    return window;
  endfunction

  function automatic logic region_held(int s);
    logic held;
    if (DUAL_POOL) begin
      return line_held(s);
    end
    held = 1'b0;
    for (int k = 0; k < RegionWindows; k++) begin
      held |= region_win_valid_q[k] && int'(region_win_set_q[k]) == s;
    end
    return held;
  endfunction

  function automatic int region_window_of(int s);
    int window;
    if (DUAL_POOL) begin
      return line_window_of(s);
    end
    window = 0;
    for (int k = 0; k < RegionWindows; k++) begin
      if (region_win_valid_q[k] && int'(region_win_set_q[k]) == s) begin
        window = k;
      end
    end
    return window;
  endfunction

  // A unit's set. With SRAM tables, the window that holds the table set, or
  // window 0 if none does, which the logic never uses (WindowHit_A): a decoded
  // tag belongs to its window's set, so a search of the wrong window misses.
  function automatic set_t set_of(addr_t unit);
    int set;
    set = line_table_set(unit);
    return set_t'(SramTables ? line_window_of(set) : set);
  endfunction

  function automatic slot_t slot_of(set_t set, int way);
    return slot_t'(int'(set) * Ways + way);
  endfunction

  function automatic way_t following(way_t w);
    return (int'(w) == Ways - 1) ? way_t'(0) : way_t'(int'(w) + 1);
  endfunction

  // The region table's set of a region base: the region number. With SRAM
  // tables, its window, as set_of.
  function automatic region_set_t region_set_of(addr_t base);
    int set;
    set = region_table_set(base);
    return region_set_t'(SramTables ? region_window_of(set) : set);
  endfunction

  // The phase after a demand chooses a line victim: StProbe, or with lazy merge
  // StMerge, which SRAM tables precede by StMergeRead unless a window already
  // holds the set of the victim's region.
  function automatic phase_e line_victim_phase(addr_t victim);
    if (!DUAL_MERGE) begin
      return StProbe;
    end
    if (SramTables && !region_held(region_table_set(region_of(victim)))) begin
      return StMergeRead;
    end
    return StMerge;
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

  // The lines of the region at base that a valid line entry tracks (the
  // model's tracked_lines): R set searches, one per line, since consecutive
  // lines map to consecutive sets. In the pool it reads the line view. It reads
  // registered state, so a caller uses it only while the line table is stable.
  function automatic region_presence_t tracked_lines(addr_t base);
    region_presence_t tracked;
    tracked = '0;
    for (int i = 0; i < PRESENCE_W; i++) begin
      addr_t line;
      line = base + (addr_t'(i) << OFFSET_W);
      for (int w = 0; w < Ways; w++) begin
        slot_t s;
        s = slot_of(set_of(line), w);
        if (dir_valid_q[s] && dir_tag_q[s] == line) begin
          tracked[i] = 1'b1;
        end
      end
    end
    return tracked;
  endfunction

  // Whether line slot s, a victim, is hidden: an S entry whose copies fit in
  // its counter as the counter stands before this transaction's Commit. The
  // sum is in int, so it cannot wrap. The mask is copied before $countones,
  // which Genus cannot elaborate on an array element (CDFG-200).
  function automatic logic hide_fits(slot_t s);
    mask_t mask;
    int copies;
    mask = dir_mask_q[s];
    copies = int'(hidden_count_q[bucket_of(dir_tag_q[s])]) + $countones(mask);
    return NON_INCLUSIVE && dir_state_q[s] == DIR_S && copies <= HIDDEN_MAX;
  endfunction

  // Whether the recently-split filter may hold line's region: every one of its
  // FILTER_HASHES buckets set. Read ports on the registered array.
  function automatic logic split_filter_hit(addr_t line);
    logic hit;
    hit = 1'b1;
    for (int h = 0; h < FILTER_HASHES; h++) begin
      if (!split_filter_q[filter_bucket(32'(line>>RegionShift), h, SPLIT_FILTER_BITS)]) begin
        hit = 1'b0;
      end
    end
    return hit;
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
  logic split_demand, split_transfer, split_unseen;
  // Non-inclusive: the accepted demand searches; region_row: dual mode's
  // region-routed row (no line entry, not a split, not a search); the accepted
  // PutS is a hidden release; a hide is decided this cycle, of line slot
  // hide_slot.
  logic search, region_row, hidden_release, hide_now;
  slot_t hide_slot;
  mask_t hide_mask;  // hide_slot's mask, copied for $countones (hide_fits)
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
  // Commit, and the region entry after it; region_free: the entry is freed.
  // release_last is the release's last_line bit. resync_commit: the Commit of a
  // revoking split under the resync, which sets the presence from the mask.
  logic presence_clear, region_free, release_last, resync_commit;
  region_slot_t clear_region_slot;
  region_presence_t cleared_presence;
  // Lazy merge (StMerge): the published region entry of the line victim being
  // replaced (tx_q.probe_line, mask tx_q.probe_todo), and whether it merges.
  logic merge_found, merge_ok;
  region_way_t merge_way;
  region_slot_t merge_lookup_slot;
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
    // A second region lookup, of the victim's region from the registered
    // transaction, so it reads only published entries: a region entry this
    // transaction allocates is written after its victim is gone.
    merge_found = 1'b0;
    merge_way = '0;
    for (int w = 0; w < RegionWays; w++) begin
      region_slot_t s;
      s = region_slot_of(region_set_of(region_of(tx_q.probe_line)), w);
      if (!merge_found && region_valid_q[s] && region_base_q[s] == region_of(tx_q.probe_line)) begin
        merge_found = 1'b1;
        merge_way = region_way_t'(w);
      end
    end
    merge_lookup_slot = region_slot_of(region_set_of(region_of(tx_q.probe_line)), int'(merge_way));
    merge_ok = merge_found && $onehot(tx_q.probe_todo) &&
               tx_q.probe_todo == (mask_t'(1) << region_owner_q[merge_lookup_slot]);
    // Non-inclusive: a demand that finds no line entry and no set bit for its
    // target reads its counter. Above 0 another copy may be hidden, so it
    // searches. The registered counter already holds the requester's victim
    // release, and a victim hidden in this transaction cannot change it.
    search = NON_INCLUSIVE && selected_demand && !lookup_found &&
             !(DUAL_MODE && region_found &&
               region_presence_q[region_lookup_slot][region_offset(selected_req.line)]) &&
             hidden_count_q[bucket_of(selected_req.line)] != '0;
    // A non-owner demand on a region entry's line that no line entry tracks.
    // An Upgrade only when it searches: otherwise its S line has a line entry,
    // or with lazy merge a set bit in the requester's own region entry, which
    // is not a split.
    split_demand = DUAL_MODE &&
                   (selected_req.op == GET_S || selected_req.op == GET_M ||
                    (selected_req.op == UPGRADE && search)) &&
                   !lookup_found && region_found &&
                   region_owner_q[region_lookup_slot] != req_selected;
    // A dual demand's other rows are region routed; a search that is not a
    // split is a hidden-line allocation, by the line path.
    region_row = DUAL_MODE && !lookup_found && !split_demand && !search;
    // The way a new entry would take in each set: a free way if the set has one,
    // else the victim the policy names. Only a split, or a search, allocates a
    // line entry in dual mode. In the pool, a split's victim is chosen after
    // the demand's touch of the region entry it splits, which may share the
    // line's set: tree_plru then points away from that entry, and round_robin,
    // with the pointer at it, takes the next way, so a split never evicts it.
    // A hidden-line allocation has no such exception.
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
      if (split_demand && region_in_line_set && !invalid_found &&
          int'(alloc_way) == int'(region_lookup_way)) begin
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
    split_transfer = split_demand &&
                     region_presence_q[region_lookup_slot][region_offset(selected_req.line)];
    // A granted or revoked owner may hold the target unseen, even dirty, with
    // its bit clear.
    split_unseen = split_demand && !split_transfer &&
                   region_bypass_q[region_lookup_slot] != BYPASS_NONE;
    // A new line entry starts {U, {}}, or {M, {owner}} for a split whose target
    // the owner holds or may hold: at acceptance, or after a replaced entry's
    // probes finish.
    new_entry_state = (split_transfer || split_unseen) ? DIR_M : DIR_U;
    new_entry_mask = (split_transfer || split_unseen) ?
                     mask_t'(1) << region_owner_q[region_lookup_slot] : '0;
    fresh_entry_state = (tx_q.transfer || tx_q.unseen) ? DIR_M : DIR_U;
    fresh_entry_mask = (tx_q.transfer || tx_q.unseen) ?
                       mask_t'(1) << region_owner_q[tx_q.region_slot] : '0;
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
    // from the line entry's mask (on last_line, or always in dual mode, where
    // the unit is the line but with the owner bypass the bit covers the
    // region), or from the sectored line's mask (always), or the line's
    // presence bit cleared in the region entry.
    // Non-inclusive: a PutS that finds no line entry, and is not the owner's
    // release of a set-bit line, releases a hidden copy. It lowers its counter
    // and updates no entry: without it, release_update would edit the set's
    // first way, which a miss leaves in lookup_slot.
    hidden_release = NON_INCLUSIVE && req_accepted && selected_req.op == PUT_S && !lookup_found &&
                     !(DUAL_MODE && region_found &&
                       region_owner_q[region_lookup_slot] == req_selected &&
                       region_presence_q[region_lookup_slot][region_offset(selected_req.line)]);
    if (tx_q.phase == StIdle) begin
      release_update = req_accepted && selected_req.op == PUT_S && !hidden_release;
      release_by_region = DUAL_MODE && !lookup_found;
      release_last = selected_req.last_line;
      release_slot = lookup_slot;
      release_offset = lookup_offset;
      if (SECTORED) begin
        release_mask = dir_line_mask_q[lookup_slot][lookup_offset] & ~(mask_t'(1) << req_selected);
      end else begin
        release_mask = dir_mask_q[lookup_slot];
        if (selected_req.last_line || DUAL_MODE) begin
          release_mask &= ~(mask_t'(1) << req_selected);
        end
      end
      clear_region_slot = region_lookup_slot;
      cleared_presence = region_presence_q[region_lookup_slot];
      cleared_presence[region_offset(selected_req.line)] = 1'b0;
    end else begin
      release_update = tx_q.phase == StMemAck && mem_resp_hs && tx_q.op == PUT_M;
      release_by_region = tx_q.region_routed;
      release_last = tx_q.last_line;
      release_slot = tx_q.slot;
      release_offset = sector_of(tx_q.line);
      if (SECTORED) begin
        release_mask = dir_line_mask_q[tx_q.slot][release_offset] & ~(mask_t'(1) << tx_q.requester);
      end else begin
        release_mask = dir_mask_q[tx_q.slot];
        if (tx_q.last_line || DUAL_MODE) begin
          release_mask &= ~(mask_t'(1) << tx_q.requester);
        end
      end
      clear_region_slot = tx_q.region_slot;
      cleared_presence = region_presence_q[tx_q.region_slot];
      // The resync makes presence exact: the held lines but the target, which
      // its line entry tracks from this Commit.
      if (BYPASS_RESYNC && tx_q.revoke) begin
        cleared_presence = tx_q.held;
      end
      cleared_presence[region_offset(tx_q.line)] = 1'b0;
      // A victim merged into the region being split is set in the same Commit,
      // so the entry stays if that bit is the only one left.
      if (tx_q.merge && tx_q.merge_slot == tx_q.region_slot) begin
        cleared_presence[tx_q.merge_offset] = 1'b1;
      end
    end
    release_masks = dir_line_mask_q[release_slot];
    release_masks[release_offset] = release_mask;
    release_empty = SECTORED ? release_masks == '0 : release_mask == '0;
    resync_commit = BYPASS_RESYNC && commit_hs && tx_q.revoke;
    presence_clear = (release_update && release_by_region) ||
                     (commit_hs && tx_q.split && tx_q.transfer) || resync_commit;
    // A none entry is freed when its bits empty. A granted or revoked entry
    // lingers: the owner may hold unseen lines, so only a release it handles
    // with the last_line bit set, which proves the owner holds nothing else in
    // the region, frees it (or region replacement). The resync's mask proves
    // the same of a granted entry when no bit is left.
    region_free = presence_clear &&
                  ((resync_commit || region_bypass_q[clear_region_slot] == BYPASS_NONE) ?
                   cleared_presence == '0 : release_update && release_by_region && release_last);
  end

  // ---- Outputs ----
  always_comb begin
    // Only the selected requester sees ready. A second simultaneous request
    // (asserted never to happen) then waits instead of being dropped. SRAM
    // tables also wait for the request's sets to be read.
    for (int a = 0; a < AGENTS; a++) begin
      req_ready_o[a] = tx_q.phase == StIdle && req_selected == agent_t'(a) && request_held;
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
      probe_o[probe_agent_next].scope = tx_q.sweep ? SCOPE_REGION :
                                        tx_q.replacement ? REPLACEMENT_SCOPE : TRACKING_SCOPE;
      probe_o[probe_agent_next].addr = tx_q.probe_line;
      probe_o[probe_agent_next].forward = DIRTY_TRANSFER_FORWARD && !tx_q.replacement;
      // A split's demand probe to a granted owner revokes; a sweep masks the
      // lines a line entry tracks, which the line table, unchanged during the
      // victim's probe, gives (zero for a granted victim).
      probe_o[probe_agent_next].revoke = tx_q.revoke && !tx_q.replacement;
      probe_o[probe_agent_next].search = tx_q.search && !tx_q.replacement;
      if (tx_q.sweep) begin
        probe_o[probe_agent_next].sweep_mask = tracked_lines(tx_q.probe_line);
      end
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
      grant_o[tx_q.requester].bypass_grant = tx_q.phase == StGrant && tx_q.grant_bypass;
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
    ev_o.mem_write = mem_req_hs && mem_req_o.op == MEM_WRITE;
    ev_o.wb_probe = presp_hs && probe_resp.op == PROBE_DATA;
    // The dir_* table is the line table in line and dual mode and the region
    // table in region mode. Dual mode's region table drives the region
    // pulses; there a line entry is allocated only for a split or a search. A
    // victim counts by its own type and the reused slot by the new entry's,
    // which differ only in the pool. A hidden victim's reuse pulses too.
    entry_evicted = victim_done && !tx_q.victim_region;
    entry_allocated = (ev_o.demand_lookup && !lookup_found && invalid_found &&
                       (!DUAL_MODE || split_demand || search)) || line_victim_done;
    entry_freed = release_update && !release_by_region && release_empty;
    if (REGION_MODE) begin
      ev_o.region_allocated = entry_allocated;
      ev_o.region_freed = entry_freed;
      ev_o.region_evicted = entry_evicted;
    end else begin
      ev_o.line_allocated = entry_allocated;
      ev_o.line_freed = entry_freed;
      ev_o.line_evicted = entry_evicted;
      ev_o.region_allocated = (ev_o.demand_lookup && region_row && !region_found &&
                               region_invalid_found) || region_victim_done;
      ev_o.region_freed = region_free;
      ev_o.region_evicted = victim_done && tx_q.victim_region;
      ev_o.split = commit_hs && tx_q.split;
      ev_o.presence_transfer = commit_hs && tx_q.split && tx_q.transfer;
    end
    // Every message of a transaction takes its cause from the transaction's
    // current part: a release's messages are cache replacement; while a victim
    // entry is probed, its probes, responses, MemWrites and MemAcks are
    // directory replacement, or split replacement when a dual line-entry
    // allocation (a split, or a search) needed the slot (a line-table victim,
    // or in the pool a victim of either type); everything else is coherence. A request's own cycle is StIdle, before
    // tx_q holds it.
    if (tx_q.phase == StIdle) begin
      releasing = selected_req.op == PUT_S || selected_req.op == PUT_M;
    end else begin
      releasing = tx_q.op == PUT_S || tx_q.op == PUT_M;
    end
    if (releasing) begin
      ev_o.cause = CAUSE_CACHE_REPLACEMENT;
    end else if (tx_q.replacement) begin
      ev_o.cause = (DUAL_MODE && !tx_q.region_routed) ? CAUSE_SPLIT_REPLACEMENT :
                                                        CAUSE_DIRECTORY_REPLACEMENT;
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
    region_bypass_d = region_bypass_q;
    region_next_way_d = region_next_way_q;
    region_plru_d = region_plru_q;
    split_filter_d = split_filter_q;
    split_filter_commits_d = split_filter_commits_q;
    hidden_count_d = hidden_count_q;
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
          tx_d.region_routed = region_row;
          tx_d.split = split_demand;
          tx_d.transfer = split_transfer;
          tx_d.region_slot = region_lookup_slot;
          tx_d.region_new = region_row && !region_found;
          tx_d.search = search;
          tx_d.requester_held = search && (selected_req.op == UPGRADE || selected_req.held);
          tx_d.search_holders = '0;
          tx_d.hide = 1'b0;
          tx_d.grant_bypass = 1'b0;
          tx_d.unseen = split_unseen;
          tx_d.revoke = split_demand && region_bypass_q[region_lookup_slot] == BYPASS_GRANTED;
          tx_d.sweep = 1'b0;
          tx_d.replacement = 1'b0;
          tx_d.victim_region = 1'b0;
          tx_d.merge = 1'b0;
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
          end else if (region_row) begin
            // Region routed: the line is private to the region's owner, so
            // even a read gets M and a later write hits.
            tx_d.grant_modified = 1'b1;
            if (region_found) begin
              // An Upgrade here is the owner's write to an S copy merged into
              // its region entry: GrantM without data, no state change.
              tx_d.phase = (selected_req.op == UPGRADE) ? StGrant : StMemRead;
            end else if (region_invalid_found) begin
              region_valid_d[region_alloc_slot] = 1'b1;
              region_base_d[region_alloc_slot] = selected_region;
              region_owner_d[region_alloc_slot] = req_selected;
              region_presence_d[region_alloc_slot] = '0;
              region_bypass_d[region_alloc_slot] = BYPASS_NONE;
              region_touch = 1'b1;
              region_allocate = 1'b1;
              region_touch_way = region_alloc_way;
              tx_d.region_slot = region_alloc_slot;
              tx_d.phase = StMemRead;
            end else begin
              // Replace the victim: StProbe ProbeIs a region victim's owner for
              // each present line, or in the pool a line victim's holders
              // (after StMerge, with lazy merge), before reusing the slot.
              tx_d.region_slot = region_alloc_slot;
              tx_d.replacement = 1'b1;
              tx_d.probe_invalidate = 1'b1;
              if (DUAL_POOL && dir_valid_q[region_alloc_slot]) begin
                tx_d.probe_line = dir_tag_q[region_alloc_slot];
                tx_d.probe_todo = dir_mask_q[region_alloc_slot];
                // Without lazy merge a hide is decided here, else in StMerge.
                if (!DUAL_MERGE && hide_fits(slot_t'(region_alloc_slot))) begin
                  tx_d.hide = 1'b1;
                  tx_d.probe_todo = '0;
                end
                tx_d.phase = line_victim_phase(dir_tag_q[region_alloc_slot]);
              end else begin
                tx_d.victim_region = 1'b1;
                if (region_bypass_q[region_alloc_slot] != BYPASS_NONE) begin
                  // A granted or revoked victim: one sweep of its owner.
                  tx_d.sweep = 1'b1;
                  tx_d.probe_line = region_base_q[region_alloc_slot];
                  tx_d.probe_todo = mask_t'(1) << region_owner_q[region_alloc_slot];
                  tx_d.presence_todo = '0;
                end else begin
                  tx_d.presence_todo = region_presence_q[region_alloc_slot];
                  tx_d.probe_todo = '0;
                end
                tx_d.phase = StProbe;
              end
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
            // A search's entry starts U, whose row gives the grant and the
            // proposal; its probes ask every other agent (ProbeS for a GetS).
            tx_d.probe_invalidate = search ? selected_req.op != GET_S : decide_accepted.inv;
            tx_d.probe_todo = search ? ~(mask_t'(1) << req_selected) : decide_accepted.todo;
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
              if (region_bypass_q[alloc_slot] != BYPASS_NONE) begin
                tx_d.sweep = 1'b1;
                tx_d.probe_line = region_base_q[alloc_slot];
                tx_d.probe_todo = mask_t'(1) << region_owner_q[alloc_slot];
                tx_d.presence_todo = '0;
              end else begin
                tx_d.presence_todo = region_presence_q[alloc_slot];
                tx_d.probe_todo = '0;
              end
              tx_d.phase = StProbe;
            end else begin
              tx_d.probe_line = dir_tag_q[alloc_slot];
              tx_d.probe_todo = SECTORED ? sector_holders(dir_line_mask_q[alloc_slot]) :
                                           dir_mask_q[alloc_slot];
              // A hidden victim's slot is reused in StProbe as a merged one is.
              if (!DUAL_MERGE && hide_fits(alloc_slot)) begin
                tx_d.hide = 1'b1;
                tx_d.probe_todo = '0;
              end
              tx_d.phase = line_victim_phase(dir_tag_q[alloc_slot]);
            end
          end
        end
      end
      // StMerge: lazy merge's check of a line victim, one cycle. If its mask names
      // one agent that owns its region's published entry, it merges: no probe,
      // and Commit sets its presence bit. StProbe then reuses the slot.
      // With the non-inclusive filter, a victim that does not merge may then be
      // hidden.
      StMerge: begin
        if (merge_ok) begin
          tx_d.merge = 1'b1;
          tx_d.merge_slot = merge_lookup_slot;
          tx_d.merge_offset = region_offset(tx_q.probe_line);
          tx_d.probe_todo = '0;
        end else if (hide_fits(tx_q.region_routed ? slot_t'(tx_q.region_slot) : tx_q.slot)) begin
          tx_d.hide = 1'b1;
          tx_d.probe_todo = '0;
        end
        tx_d.phase = StProbe;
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
            region_bypass_d[tx_q.region_slot] = BYPASS_NONE;
            region_touch = 1'b1;
            region_allocate = 1'b1;
            region_touch_set = region_set_of(region_of(tx_q.line));
            region_touch_way = region_way_t'(int'(tx_q.region_slot) % RegionWays);
            tx_d.replacement = 1'b0;
            tx_d.sweep = 1'b0;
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
            tx_d.sweep = 1'b0;
            tx_d.probe_line = tx_q.line;
            tx_d.probe_invalidate = tx_q.search ? tx_q.op != GET_S : decide_fresh.inv;
            tx_d.probe_todo = tx_q.search ? ~(mask_t'(1) << tx_q.requester) : decide_fresh.todo;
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
            // The resync: a revoking split's line entry starts M, {owner}, so
            // its one demand probe goes to the owner, and its ProbeDone carries
            // the held mask. An owner that lacked the target leaves the
            // proposal; a GetM's is M, {requester} either way.
            if (BYPASS_RESYNC && tx_q.revoke && !tx_q.replacement) begin
              tx_d.held = probe_resp.held_mask;
              if (!probe_resp.held_mask[region_offset(tx_q.line)]) begin
                tx_d.new_mask[region_owner_q[tx_q.region_slot]] = 1'b0;
              end
            end
            // A search's holder joins Q; for a GetS it also joins the
            // proposal, which becomes S, Q + {requester}, with GrantS.
            if (tx_q.search && !tx_q.replacement && probe_resp.held) begin
              tx_d.search_holders[tx_q.probe_agent] = 1'b1;
              if (tx_q.op == GET_S) begin
                tx_d.new_state = DIR_S;
                tx_d.new_mask[tx_q.probe_agent] = 1'b1;
                tx_d.grant_modified = 1'b0;
              end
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
      // StMemData: wait for MemData. The owner bypass grants a region-routed
      // demand on a new entry, or re-grants the owner's granted entry (its miss
      // proves its tag is gone), when no line entry tracks a line of the
      // region: line entries outlive region entries, and an owner bypassing to
      // M beside another agent's copy would break coherence. Any victim is
      // gone by now, as the protocol requires. None and revoked entries are
      // never granted, and an Upgrade never reaches here. The recently-split
      // filter refuses a new entry's grant on a hit; it changes only at a
      // Commit, and the next one is this transaction's, so it is the filter
      // the demand met at acceptance.
      StMemData: begin
        if (mem_resp_hs) begin
          buf_data_d = mem_resp_i.data;
          tx_d.grant_bypass = OWNER_BYPASS && tx_q.region_routed &&
                              (tx_q.region_new ||
                               region_bypass_q[tx_q.region_slot] == BYPASS_GRANTED) &&
                              tracked_lines(region_of(tx_q.line)) == '0 &&
                              !(SPLIT_FILTER && tx_q.region_new && split_filter_hit(tx_q.line));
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
          if (tx_q.merge) begin
            region_presence_d[tx_q.merge_slot][tx_q.merge_offset] = 1'b1;
          end
          if (tx_q.grant_bypass) begin
            region_bypass_d[tx_q.region_slot] = BYPASS_GRANTED;
          end
          // A split revokes a granted entry, which is never freed (the owner
          // may still hold unseen lines). Under the resync it becomes none,
          // with exact presence (presence_clear, below, which frees it if no
          // bit is left).
          if (tx_q.revoke) begin
            region_bypass_d[tx_q.region_slot] = BYPASS_RESYNC ? BYPASS_NONE : BYPASS_REVOKED;
          end
          tx_d.phase = StCommitAck;
        end
      end
      // StCommitAck: send CommitAck
      StCommitAck: if (cack_hs) tx_d = '0;
      // StReleaseAck: send ReleaseAck
      StReleaseAck: if (grant_hs) tx_d = '0;
      // StMergeRead (SRAM tables): g_windows reads the set of the victim's region
      StMergeRead: tx_d.phase = StMerge;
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

    // The recently-split filter ages by demand Commits (every Commit is a
    // demand's; a bypass fill has none). The period's last one clears it
    // before its own insert; this demand's grant check saw the filter before
    // the clear. A split that revokes a granted entry inserts its region, with
    // the resync too, which publishes the entry none.
    if (SPLIT_FILTER && commit_hs) begin
      if (split_filter_commits_q + 32'd1 == SPLIT_FILTER_PERIOD) begin
        split_filter_d = '0;
        split_filter_commits_d = '0;
      end else begin
        split_filter_commits_d = split_filter_commits_q + 32'd1;
      end
      if (tx_q.revoke) begin
        for (int h = 0; h < FILTER_HASHES; h++) begin
          split_filter_d[filter_bucket(32'(tx_q.line>>RegionShift), h, SPLIT_FILTER_BITS)] = 1'b1;
        end
      end
    end

    // The non-inclusive counters, at most one update per cycle since each is in
    // its own phase: a hide adds its victim's copies (StIdle, or StMerge with
    // lazy merge), a hidden release takes its copy (StIdle), and a search's
    // Commit takes the copies it confirmed removed, the holders' and the
    // requester's own.
    hide_now = tx_d.hide && !tx_q.hide;
    hide_slot = tx_d.region_routed ? slot_t'(tx_d.region_slot) : tx_d.slot;
    hide_mask = dir_mask_q[hide_slot];
    if (hide_now) begin
      hidden_count_d[bucket_of(dir_tag_q[hide_slot])] += hidden_count_t'($countones(hide_mask));
    end
    if (hidden_release) begin
      hidden_count_d[bucket_of(selected_req.line)] -= 1'b1;
    end
    if (commit_hs && tx_q.search) begin
      hidden_count_d[bucket_of(tx_q.line)] -=
          hidden_count_t'($countones(tx_q.search_holders) + int'(tx_q.requester_held));
    end

    // A release or a split updates its entry, freeing it by region_free's rule.
    if (presence_clear) begin
      if (region_free) begin
        region_valid_d[clear_region_slot] = 1'b0;
        region_base_d[clear_region_slot] = '0;
        region_owner_d[clear_region_slot] = '0;
        region_bypass_d[clear_region_slot] = BYPASS_NONE;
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
  if (!SramTables) begin : g_replacement_flops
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
      end else begin
        dir_next_way_q <= dir_next_way_d;
        dir_plru_q <= dir_plru_d;
        region_next_way_q <= region_next_way_d;
        region_plru_q <= region_plru_d;
      end
    end
  end
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      split_filter_q <= '0;
      split_filter_commits_q <= '0;
      for (int b = 0; b < HIDDEN_BUCKETS; b++) begin
        hidden_count_q[b] <= '0;
      end
      tx_q <= '0;
      wb_line_q <= '0;
      buf_data_q <= '0;
    end else begin
      split_filter_q <= split_filter_d;
      split_filter_commits_q <= split_filter_commits_d;
      hidden_count_q <= hidden_count_d;
      tx_q <= tx_d;
      wb_line_q <= wb_line_d;
      buf_data_q <= buf_data_d;
    end
  end

  // The shared pool's slots: {valid, type, tag, body}. The tag is the entry's
  // address, a line's or a region's base, so line G0's entry and region G's
  // store the same tag and only the type tells them apart. The body is as wide
  // as the larger of a line entry's {state, mask} (the state's two low bits
  // hold U, S or M) and a region entry's {owner, presence}, with the owner
  // bypass {bypass, owner, presence}, so with it off the width is unchanged.
  // The bypass state is BYPASS_STATE_W bits: 1 under the resync, which never
  // revokes, so only none and granted are stored. Outside the pool each table
  // keeps its own arrays and pool_slot_q has one unused, zero slot.
  localparam int LineBodyW = 2 + AGENTS;
  localparam int RegionBodyW = (OWNER_BYPASS ? BYPASS_STATE_W : 0) + AGENT_W + PRESENCE_W;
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
          if (OWNER_BYPASS) begin
            pool_slot_d[s].body = PoolBodyW'({
              region_bypass_d[s][BYPASS_STATE_W-1:0], region_owner_d[s], region_presence_d[s]
            });
          end else begin
            pool_slot_d[s].body = PoolBodyW'({region_owner_d[s], region_presence_d[s]});
          end
        end else begin
          pool_slot_d[s].tag = dir_tag_d[s];
          pool_slot_d[s].body = PoolBodyW'({2'(dir_state_d[s]), dir_mask_d[s]});
        end
      end
    end
    // With SRAM tables the slots are window slots, which g_windows decodes.
    if (!SramTables) begin : g_flops
      always_ff @(posedge clk_i or negedge rst_ni) begin
        if (!rst_ni) begin
          for (int s = 0; s < NumEntries; s++) begin
            pool_slot_q[s] <= '0;
          end
        end else begin
          pool_slot_q <= pool_slot_d;
        end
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
            is_region ? pool_slot_q[s].body[AGENT_W+PRESENCE_W-1:0] : '0;
        region_bypass_q[s] = BYPASS_NONE;
        if (OWNER_BYPASS && is_region) begin
          region_bypass_q[s] = bypass_e'(2'(pool_slot_q[s].body[RegionBodyW-1-:BYPASS_STATE_W]));
        end
      end
    end
  end else begin : g_tables
    assign pool_slot_d[0] = '0;
    assign pool_slot_q[0] = '0;
    if (!SramTables) begin : g_flops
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
            region_bypass_q[s] <= BYPASS_NONE;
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
          region_bypass_q <= region_bypass_d;
        end
      end
    end
  end

  // ---- The table image (simulation only) ----
  // The tables' logical content by real slot and set, with today's element
  // types (full tags), which the testbench and the whole-table checks read. With
  // flip-flop tables it is the arrays themselves. With SRAM tables g_windows
  // writes each valid window's next state over its set at every edge, in the
  // views' form (an invalid entry all zero), so the memories lag it by the dirty
  // windows; it starts all zero, as the reset sweep leaves the memories.
`ifndef SYNTHESIS
  localparam int TablePoolSlots = DUAL_POOL ? TableEntries : 1;
  logic tbl_dir_valid[TableEntries];
  addr_t tbl_dir_tag[TableEntries];
  dir_state_e tbl_dir_state[TableEntries];
  mask_t tbl_dir_mask[TableEntries];
  sector_masks_t tbl_dir_line_mask[TableEntries];
  sector_m_t tbl_dir_line_m[TableEntries];
  way_t tbl_dir_next_way[TableSets];
  tree_t tbl_dir_plru[TableSets];
  logic tbl_region_valid[TableRegions];
  addr_t tbl_region_base[TableRegions];
  agent_t tbl_region_owner[TableRegions];
  region_presence_t tbl_region_presence[TableRegions];
  bypass_e tbl_region_bypass[TableRegions];
  region_way_t tbl_region_next_way[TableRegionSets];
  region_tree_t tbl_region_plru[TableRegionSets];
  pool_slot_t tbl_pool_slot[TablePoolSlots];
  if (!SramTables) begin : g_flop_image
    assign tbl_dir_valid = dir_valid_q;
    assign tbl_dir_tag = dir_tag_q;
    assign tbl_dir_state = dir_state_q;
    assign tbl_dir_mask = dir_mask_q;
    assign tbl_dir_line_mask = dir_line_mask_q;
    assign tbl_dir_line_m = dir_line_m_q;
    assign tbl_dir_next_way = dir_next_way_q;
    assign tbl_dir_plru = dir_plru_q;
    assign tbl_region_valid = region_valid_q;
    assign tbl_region_base = region_base_q;
    assign tbl_region_owner = region_owner_q;
    assign tbl_region_presence = region_presence_q;
    assign tbl_region_bypass = region_bypass_q;
    assign tbl_region_next_way = region_next_way_q;
    assign tbl_region_plru = region_plru_q;
    assign tbl_pool_slot = pool_slot_q;
  end
  // A line-type window slot's real slot, and a region window slot's.
  function automatic int table_slot(int slot);
    return SramTables ? int'(line_win_set_q[slot/Ways]) * Ways + slot % Ways : slot;
  endfunction
  function automatic int table_region_slot(int slot);
    if (!SramTables || DUAL_POOL) begin
      return table_slot(slot);
    end
    return int'(region_win_set_q[slot/RegionWays]) * RegionWays + slot % RegionWays;
  endfunction
  // The image's next state of pool slot r and of set s's tree: the window's
  // next state when a window holds the set.
  function automatic pool_slot_t tbl_pool_slot_next(int r);
    if (!SramTables) begin
      return pool_slot_d[r];
    end
    for (int k = 0; k < LineWindows; k++) begin
      if (line_win_valid_q[k] && int'(line_win_set_q[k]) == r / Ways) begin
        return pool_slot_d[k*Ways+r%Ways].valid ? pool_slot_d[k*Ways+r%Ways] : '0;
      end
    end
    return tbl_pool_slot[r];
  endfunction
  function automatic tree_t tbl_dir_plru_next(int s);
    if (!SramTables) begin
      return dir_plru_d[s];
    end
    for (int k = 0; k < LineWindows; k++) begin
      if (line_win_valid_q[k] && int'(line_win_set_q[k]) == s) begin
        return dir_plru_d[k];
      end
    end
    return tbl_dir_plru[s];
  endfunction
`endif

  if (!SramTables) begin : g_no_windows
    assign tables_ready = 1'b1;
    assign request_held = 1'b1;
    assign line_win_valid_q = '0;
    assign line_win_set_q = '{default: '0};
    assign region_win_valid_q = '0;
    assign region_win_set_q = '{default: '0};
  end

  // ---- SRAM tables (0003 section 11) ----
  // Each table is a dgc_sram_1rw of one word per set: the set's replacement
  // state (the configured policy's only), then way W - 1 down to way 0. A way is
  // {valid, tag, fields}, its tag the unit number less its low floor(log2(sets))
  // bits, which the set index gives back; an invalid way is all zero. The logic
  // above runs on windows, register copies of the sets a transaction uses. A
  // request is accepted in the cycle after its last set's read, the window's
  // fresh cycle, whose view decodes the read data; every cycle each window's
  // register captures its encoded next state, and a memory that is not reading
  // writes its lowest dirty window back. A lookup waits for clean windows and
  // drops them all, so a set has one copy, and windows stay put until the
  // transaction ends; only StMergeRead loads one more. After reset a sweep
  // writes every word zero.
  if (SramTables) begin : g_windows
    localparam bit TwoTables = DUAL_MODE && !DUAL_POOL;
    // A line-type way: {valid, tag, state, mask}, or in the pool {valid, type,
    // payload}, the payload a line's {tag, state, mask} or a region's {tag,
    // owner, presence}, high-aligned and zero-padded.
    localparam int LineTrim = $clog2(TableSets + 1) - 1;  // floor(log2(TableSets))
    localparam int LineTagBits = ADDR_W - UnitShift - LineTrim;
    localparam int PoolRegionTagBits = ADDR_W - RegionShift - LineTrim;
    localparam int PoolLineBits = LineTagBits + LineBodyW;
    localparam int PoolRegionBits = PoolRegionTagBits + RegionBodyW;
    localparam int PoolPayloadBits =
        (PoolLineBits > PoolRegionBits) ? PoolLineBits : PoolRegionBits;
    localparam int LineWayBits = DUAL_POOL ? 2 + PoolPayloadBits : 1 + LineTagBits + 2 + AGENTS;
    localparam int LineReplBits = TREE_PLRU ? Ways - 1 : $clog2(Ways);
    localparam int LineWordBits = Ways * LineWayBits + LineReplBits;
    // A region way (two tables): {valid, tag, owner, presence}.
    localparam int RegionTrim = $clog2(TableRegionSets + 1) - 1;
    localparam int RegionTagBits = ADDR_W - RegionShift - RegionTrim;
    localparam int RegionWayBits = 1 + RegionTagBits + AGENT_W + PRESENCE_W;
    localparam int RegionReplBits = TREE_PLRU ? RegionWays - 1 : $clog2(RegionWays);
    localparam int RegionWordBits = RegionWays * RegionWayBits + RegionReplBits;
    localparam int SweepSets = (TwoTables && TableRegionSets > TableSets) ? TableRegionSets :
                                                                            TableSets;
    localparam int SweepWidth = $clog2(SweepSets + 1);
    localparam int LineWinWidth = (LineWindows > 1) ? $clog2(LineWindows) : 1;
    typedef logic [LineWordBits-1:0] line_word_t;
    typedef logic [LineWayBits-1:0] line_bits_t;
    typedef logic [RegionWordBits-1:0] region_word_t;
    typedef logic [RegionWayBits-1:0] region_bits_t;

    // The address of the unit whose stored tag is tag in set, for any set
    // count: the one number from tag << trim up with that remainder mod sets,
    // which is unique since 2^trim <= sets; then shifted to an address.
    function automatic addr_t rebuilt(longint unsigned tag, int trim, int sets, int set, int shift);
      longint unsigned base, n, s;
      base = tag << trim;
      n = longint'(sets);
      s = longint'(set);
      return addr_t'((base + (s + n - base % n) % n) << shift);
    endfunction

    function automatic line_bits_t line_bits(logic valid, addr_t unit, dir_state_e state,
                                             mask_t mask);
      logic [LineTagBits-1:0] tag;
      tag = LineTagBits'((unit >> UnitShift) >> LineTrim);
      return valid ? line_bits_t'({1'b1, tag, state[1:0], mask}) : '0;
    endfunction

    function automatic line_bits_t pool_bits(pool_slot_t p);
      logic [PoolPayloadBits-1:0] payload;
      if (p.region) begin
        payload = PoolPayloadBits'({PoolRegionTagBits'((p.tag >> RegionShift) >> LineTrim),
                                    p.body[RegionBodyW-1:0]}) << (PoolPayloadBits - PoolRegionBits);
      end else begin
        payload = PoolPayloadBits'({LineTagBits'((p.tag >> OFFSET_W) >> LineTrim),
                                    p.body[LineBodyW-1:0]}) << (PoolPayloadBits - PoolLineBits);
      end
      return p.valid ? line_bits_t'({1'b1, p.region, payload}) : '0;
    endfunction

    function automatic pool_slot_t pool_entry(line_bits_t bits, int set);
      pool_slot_t p;
      logic [PoolPayloadBits-1:0] payload;
      payload = PoolPayloadBits'(bits);
      p = '0;
      if (bits[LineWayBits-1]) begin
        p.valid = 1'b1;
        p.region = bits[LineWayBits-2];
        if (p.region) begin
          p.tag = rebuilt(payload[PoolPayloadBits-1-:PoolRegionTagBits], LineTrim, TableSets, set,
                          RegionShift);
          p.body = PoolBodyW'(payload[PoolPayloadBits-1-PoolRegionTagBits-:RegionBodyW]);
        end else begin
          p.tag = rebuilt(payload[PoolPayloadBits-1-:LineTagBits], LineTrim, TableSets, set,
                          OFFSET_W);
          p.body = PoolBodyW'(payload[PoolPayloadBits-1-LineTagBits-:LineBodyW]);
        end
      end
      return p;
    endfunction

    function automatic region_bits_t region_bits(logic valid, addr_t base, agent_t owner,
                                                 region_presence_t presence);
      logic [RegionTagBits-1:0] tag;
      tag = RegionTagBits'((base >> RegionShift) >> RegionTrim);
      return valid ? {1'b1, tag, owner, presence} : '0;
    endfunction

    // ---- Lookup reads ----
    // A pending request with no windows read for it starts a lookup once every
    // window is clean: it drops them all and reads the line-type set (with two
    // tables, the region set from the other memory at once); the pool then
    // reads its region set unless it is the line set. The request is accepted
    // when the windows hold its sets. StMergeRead reads the merge set.
    // windows_current: the windows were read for the pending request or the
    // active transaction.
    logic windows_current_q, windows_current_d, windows_clean, lookup_pending;
    logic start_lookup, pool_region_read, merge_read, pool_region_window_valid;
    int req_line_set, req_region_set, merge_set;
    logic [SweepWidth-1:0] sweep_q;
    logic [LineWindows-1:0] line_win_fresh_q, line_win_dirty_q;
    logic [RegionWindows-1:0] region_win_dirty_q;
    assign tables_ready = sweep_q == SweepWidth'(SweepSets);
    // Simulation only: +sram_write_stall=<percent> holds each cycle's writebacks
    // off with that chance. A dirty window may be written in any cycle the port
    // is free, so every check must still pass; the stall makes dirty windows
    // outlast the gap between records, so lookups wait for them and windows
    // change in a cycle they are written, which the serialized protocol never
    // does by itself. Without the plusarg no random number is drawn.
    logic write_stall;
`ifdef SYNTHESIS
    assign write_stall = 1'b0;
`else
    int write_stall_percent;
    initial begin
      write_stall_percent = 0;
      void'($value$plusargs("sram_write_stall=%d", write_stall_percent));
    end
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        write_stall <= 1'b0;
      end else if (write_stall_percent > 0) begin
        write_stall <= int'($urandom_range(99, 0)) < write_stall_percent;
      end
    end
`endif
    always_comb begin
      req_line_set = line_table_set(unit_of(selected_req.line));
      req_region_set = region_table_set(region_of(selected_req.line));
      merge_set = region_table_set(region_of(tx_q.probe_line));
      lookup_pending = tables_ready && tx_q.phase == StIdle && req_valid_i != '0;
      windows_clean = line_win_dirty_q == '0 && region_win_dirty_q == '0;
      request_held = windows_current_q && line_held(req_line_set) &&
                     (!DUAL_MODE || region_held(req_region_set));
      start_lookup = lookup_pending && !windows_current_q && windows_clean;
      // The pool reads window 1 once (its index is 0 outside the pool, unused).
      pool_region_window_valid = line_win_valid_q[(LineWindows > 1) ? 1 : 0];
      pool_region_read = DUAL_POOL && lookup_pending && windows_current_q &&
                         !region_held(req_region_set) && !pool_region_window_valid;
      merge_read = tx_q.phase == StMergeRead;
      windows_current_d = (windows_current_q || start_lookup) && !(tx_q.valid && !tx_d.valid);
    end

    // ---- The line-type memory and its windows ----
    line_word_t line_rdata, line_wdata;
    line_word_t line_view[LineWindows], line_next[LineWindows], line_win_word_q[LineWindows];
    logic [LineWindows-1:0] line_win_valid_d, line_win_fresh_d, line_win_dirty_d;
    logic [TableSetWidth-1:0] line_win_set_d[LineWindows];
    logic line_en, line_we, line_read, line_write;
    logic [TableSetWidth-1:0] line_addr, line_read_set;
    logic [LineWinWidth-1:0] line_read_win, line_write_win;
    always_comb begin
      for (int k = 0; k < LineWindows; k++) begin
        line_view[k] = !line_win_valid_q[k] ? '0 : line_win_fresh_q[k] ? line_rdata :
                                                                        line_win_word_q[k];
      end
    end
    always_comb begin
      // The pool's region set goes in window 1, its merge set in window 2.
      line_read = start_lookup || pool_region_read || (DUAL_POOL && merge_read);
      line_read_win = LineWinWidth'(start_lookup ? 0 : pool_region_read ? 1 : 2);
      line_read_set = TableSetWidth'(start_lookup ? req_line_set :
                                     pool_region_read ? req_region_set : merge_set);
      line_write_win = '0;
      for (int k = LineWindows - 1; k >= 0; k--) begin
        if (line_win_dirty_q[k]) begin
          line_write_win = LineWinWidth'(k);
        end
      end
      line_write = tables_ready && !line_read && line_win_dirty_q != '0 && !write_stall;
      // rst_ni keeps the enable known before the first edge's reset.
      line_en = rst_ni && (tables_ready ? line_read || line_write : int'(sweep_q) < TableSets);
      line_we = !line_read;
      line_addr = !tables_ready ? TableSetWidth'(sweep_q) :
                  line_read ? line_read_set : line_win_set_q[line_write_win];
      line_wdata = tables_ready ? line_win_word_q[line_write_win] : '0;
      for (int k = 0; k < LineWindows; k++) begin
        line_win_valid_d[k] = line_win_valid_q[k] && !start_lookup;
        line_win_set_d[k] = line_win_set_q[k];
        line_win_fresh_d[k] = 1'b0;
        // A window changed in the cycle it is written stays dirty.
        line_win_dirty_d[k] = line_next[k] != line_view[k] ||
                              (line_win_dirty_q[k] && !(line_write && int'(line_write_win) == k));
        if (line_read && int'(line_read_win) == k) begin
          line_win_valid_d[k] = 1'b1;
          line_win_set_d[k] = line_read_set;
          line_win_fresh_d[k] = 1'b1;
          line_win_dirty_d[k] = 1'b0;
        end
      end
    end
    dgc_sram_1rw #(
      .Depth(TableSets),
      .Width(LineWordBits)
    ) u_line_mem (
      .clk_i,
      .en_i   (line_en),
      .we_i   (line_we),
      .addr_i (line_addr),
      .wdata_i(line_wdata),
      .rdata_o(line_rdata)
    );
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        windows_current_q <= 1'b0;
        sweep_q <= '0;
        line_win_valid_q <= '0;
        line_win_fresh_q <= '0;
        line_win_dirty_q <= '0;
        for (int k = 0; k < LineWindows; k++) begin
          line_win_set_q[k] <= '0;
        end
      end else begin
        windows_current_q <= windows_current_d;
        if (!tables_ready) begin
          sweep_q <= sweep_q + 1'b1;
        end
        line_win_valid_q <= line_win_valid_d;
        line_win_fresh_q <= line_win_fresh_d;
        line_win_dirty_q <= line_win_dirty_d;
        line_win_set_q <= line_win_set_d;
      end
    end
    // A window's view is its register only once a read has loaded it.
    always_ff @(posedge clk_i) begin
      line_win_word_q <= line_next;
    end

    // The replacement state of each line-type window.
    always_comb begin
      for (int k = 0; k < LineWindows; k++) begin
        dir_next_way_q[k] = TREE_PLRU ? '0 : way_t'(line_view[k] >> (Ways * LineWayBits));
        dir_plru_q[k] = TREE_PLRU ? tree_t'(line_view[k] >> (Ways * LineWayBits)) : '0;
      end
    end
    // Each window's word decoded into the arrays the logic reads (views), and its
    // next word encoded from their next state.
    if (DUAL_POOL) begin : g_pool_words
      // The window slots, which g_pool_slots' views read.
      always_comb begin
        for (int k = 0; k < LineWindows; k++) begin
          for (int w = 0; w < Ways; w++) begin
            pool_slot_q[k*Ways+w] =
                pool_entry(line_view[k][w*LineWayBits+:LineWayBits], int'(line_win_set_q[k]));
          end
        end
      end
      always_comb begin
        for (int k = 0; k < LineWindows; k++) begin
          line_next[k] = '0;
          for (int w = 0; w < Ways; w++) begin
            line_next[k][w*LineWayBits+:LineWayBits] = pool_bits(pool_slot_d[k*Ways+w]);
          end
          line_next[k] |= line_word_t'(TREE_PLRU ? line_word_t'(dir_plru_d[k]) :
                                                   line_word_t'(dir_next_way_d[k])) <<
                          (Ways * LineWayBits);
        end
      end
    end else begin : g_line_words
      always_comb begin
        for (int k = 0; k < LineWindows; k++) begin
          for (int w = 0; w < Ways; w++) begin
            line_bits_t bits;
            int e;
            e = k * Ways + w;
            bits = line_view[k][w*LineWayBits+:LineWayBits];
            dir_valid_q[e] = bits[LineWayBits-1];
            dir_tag_q[e] = bits[LineWayBits-1] ?
                           rebuilt(bits[LineWayBits-2-:LineTagBits], LineTrim, TableSets,
                                   int'(line_win_set_q[k]), UnitShift) : '0;
            dir_state_q[e] = dir_state_e'(3'(bits[AGENTS+:2]));
            dir_mask_q[e] = bits[AGENTS-1:0];
            dir_line_mask_q[e] = '0;
            dir_line_m_q[e] = '0;
          end
        end
      end
      always_comb begin
        for (int k = 0; k < LineWindows; k++) begin
          line_next[k] = '0;
          for (int w = 0; w < Ways; w++) begin
            int e;
            e = k * Ways + w;
            line_next[k][w*LineWayBits+:LineWayBits] =
                line_bits(dir_valid_d[e], dir_tag_d[e], dir_state_d[e], dir_mask_d[e]);
          end
          line_next[k] |= line_word_t'(TREE_PLRU ? line_word_t'(dir_plru_d[k]) :
                                                   line_word_t'(dir_next_way_d[k])) <<
                          (Ways * LineWayBits);
        end
      end
    end

    // ---- The region memory (two tables) and its windows ----
    if (TwoTables) begin : g_region_mem
      localparam int RegionWinWidth = (RegionWindows > 1) ? $clog2(RegionWindows) : 1;
      region_word_t region_rdata, region_wdata;
      region_word_t region_view[RegionWindows], region_next[RegionWindows];
      region_word_t region_win_word_q[RegionWindows];
      logic [RegionWindows-1:0] region_win_valid_d, region_win_fresh_q, region_win_fresh_d;
      logic [RegionWindows-1:0] region_win_dirty_d;
      logic [TableRegionSetWidth-1:0] region_win_set_d[RegionWindows];
      logic region_en, region_we, region_read, region_write;
      logic [TableRegionSetWidth-1:0] region_addr, region_read_set;
      logic [RegionWinWidth-1:0] region_read_win, region_write_win;
      always_comb begin
        for (int k = 0; k < RegionWindows; k++) begin
          region_view[k] = !region_win_valid_q[k] ? '0 :
                           region_win_fresh_q[k] ? region_rdata : region_win_word_q[k];
        end
      end
      always_comb begin
        // The region set goes in window 0, the merge set in window 1.
        region_read = start_lookup || merge_read;
        region_read_win = RegionWinWidth'(start_lookup ? 0 : 1);
        region_read_set = TableRegionSetWidth'(start_lookup ? req_region_set : merge_set);
        region_write_win = '0;
        for (int k = RegionWindows - 1; k >= 0; k--) begin
          if (region_win_dirty_q[k]) begin
            region_write_win = RegionWinWidth'(k);
          end
        end
        region_write = tables_ready && !region_read && region_win_dirty_q != '0 && !write_stall;
        region_en = rst_ni && (tables_ready ? region_read || region_write :
                                              int'(sweep_q) < TableRegionSets);
        region_we = !region_read;
        region_addr = !tables_ready ? TableRegionSetWidth'(sweep_q) :
                      region_read ? region_read_set : region_win_set_q[region_write_win];
        region_wdata = tables_ready ? region_win_word_q[region_write_win] : '0;
        for (int k = 0; k < RegionWindows; k++) begin
          region_win_valid_d[k] = region_win_valid_q[k] && !start_lookup;
          region_win_set_d[k] = region_win_set_q[k];
          region_win_fresh_d[k] = 1'b0;
          region_win_dirty_d[k] =
              region_next[k] != region_view[k] ||
              (region_win_dirty_q[k] && !(region_write && int'(region_write_win) == k));
          if (region_read && int'(region_read_win) == k) begin
            region_win_valid_d[k] = 1'b1;
            region_win_set_d[k] = region_read_set;
            region_win_fresh_d[k] = 1'b1;
            region_win_dirty_d[k] = 1'b0;
          end
        end
      end
      dgc_sram_1rw #(
        .Depth(TableRegionSets),
        .Width(RegionWordBits)
      ) u_region_mem (
        .clk_i,
        .en_i   (region_en),
        .we_i   (region_we),
        .addr_i (region_addr),
        .wdata_i(region_wdata),
        .rdata_o(region_rdata)
      );
      always_ff @(posedge clk_i or negedge rst_ni) begin
        if (!rst_ni) begin
          region_win_valid_q <= '0;
          region_win_fresh_q <= '0;
          region_win_dirty_q <= '0;
          for (int k = 0; k < RegionWindows; k++) begin
            region_win_set_q[k] <= '0;
          end
        end else begin
          region_win_valid_q <= region_win_valid_d;
          region_win_fresh_q <= region_win_fresh_d;
          region_win_dirty_q <= region_win_dirty_d;
          region_win_set_q <= region_win_set_d;
        end
      end
      always_ff @(posedge clk_i) begin
        region_win_word_q <= region_next;
      end
      always_comb begin
        for (int k = 0; k < RegionWindows; k++) begin
          region_next_way_q[k] =
              TREE_PLRU ? '0 : region_way_t'(region_view[k] >> (RegionWays * RegionWayBits));
          region_plru_q[k] =
              TREE_PLRU ? region_tree_t'(region_view[k] >> (RegionWays * RegionWayBits)) : '0;
          for (int w = 0; w < RegionWays; w++) begin
            region_bits_t bits;
            int e;
            e = k * RegionWays + w;
            bits = region_view[k][w*RegionWayBits+:RegionWayBits];
            region_valid_q[e] = bits[RegionWayBits-1];
            region_base_q[e] =
                bits[RegionWayBits-1] ?
                rebuilt(bits[RegionWayBits-2-:RegionTagBits], RegionTrim, TableRegionSets,
                        int'(region_win_set_q[k]), RegionShift) : '0;
            region_owner_q[e] = bits[PRESENCE_W+:AGENT_W];
            region_presence_q[e] = bits[PRESENCE_W-1:0];
            region_bypass_q[e] = BYPASS_NONE;
          end
        end
      end
      always_comb begin
        for (int k = 0; k < RegionWindows; k++) begin
          region_next[k] = '0;
          for (int w = 0; w < RegionWays; w++) begin
            int e;
            e = k * RegionWays + w;
            region_next[k][w*RegionWayBits+:RegionWayBits] =
                region_bits(region_valid_d[e], region_base_d[e], region_owner_d[e],
                            region_presence_d[e]);
          end
          region_next[k] |= region_word_t'(TREE_PLRU ? region_word_t'(region_plru_d[k]) :
                                                       region_word_t'(region_next_way_d[k])) <<
                            (RegionWays * RegionWayBits);
        end
      end
`ifndef SYNTHESIS
      // The region table's image, and its checks as the line-type memory's.
      always_ff @(posedge clk_i or negedge rst_ni) begin
        if (!rst_ni) begin
          for (int r = 0; r < TableRegions; r++) begin
            tbl_region_valid[r] <= 1'b0;
            tbl_region_base[r] <= '0;
            tbl_region_owner[r] <= '0;
            tbl_region_presence[r] <= '0;
          end
          for (int s = 0; s < TableRegionSets; s++) begin
            tbl_region_next_way[s] <= '0;
            tbl_region_plru[s] <= '0;
          end
        end else begin
          for (int k = 0; k < RegionWindows; k++) begin
            if (region_win_valid_q[k]) begin
              tbl_region_next_way[region_win_set_q[k]] <= region_next_way_d[k];
              tbl_region_plru[region_win_set_q[k]] <= region_plru_d[k];
            end
            // Real slot set * ways + w takes window slot k * ways + w.
            for (int w = 0; w < RegionWays && region_win_valid_q[k]; w++) begin
              tbl_region_valid[int'(region_win_set_q[k])*RegionWays+w] <=
                  region_valid_d[k*RegionWays+w];
              tbl_region_base[int'(region_win_set_q[k])*RegionWays+w] <=
                  region_valid_d[k*RegionWays+w] ? region_base_d[k*RegionWays+w] : '0;
              tbl_region_owner[int'(region_win_set_q[k])*RegionWays+w] <=
                  region_valid_d[k*RegionWays+w] ? region_owner_d[k*RegionWays+w] : '0;
              tbl_region_presence[int'(region_win_set_q[k])*RegionWays+w] <=
                  region_valid_d[k*RegionWays+w] ? region_presence_d[k*RegionWays+w] : '0;
            end
          end
        end
      end
      assign tbl_region_bypass = '{default: BYPASS_NONE};

      function automatic region_word_t image_region_word(int s);
        region_word_t word;
        word = '0;
        for (int w = 0; w < RegionWays; w++) begin
          int r;
          r = s * RegionWays + w;
          word[w*RegionWayBits+:RegionWayBits] = region_bits(
              tbl_region_valid[r], tbl_region_base[r], tbl_region_owner[r], tbl_region_presence[r]);
        end
        return word | (region_word_t'(TREE_PLRU ? region_word_t'(tbl_region_plru[s]) :
                                                  region_word_t'(tbl_region_next_way[s])) <<
                       (RegionWays * RegionWayBits));
      endfunction

`ifndef DGC_FAKERAM_TABLES
      function automatic int region_memory_errors();
        int errors;
        errors = 0;
        for (int s = 0; s < TableRegionSets; s++) begin
          logic held_dirty;
          held_dirty = 1'b0;
          for (int k = 0; k < RegionWindows; k++) begin
            held_dirty |= region_win_valid_q[k] && region_win_dirty_q[k] &&
                          int'(region_win_set_q[k]) == s;
          end
          if (!held_dirty && u_region_mem.mem_q[s] !== image_region_word(s)) begin
            $error("region memory word %0d is 0x%h, the image's 0x%h", s, u_region_mem.mem_q[s],
                   image_region_word(s));
            errors++;
          end
        end
        return errors;
      endfunction
`endif

      logic region_view_ok, region_stable, region_sets_distinct;
      int region_view_bad;
      region_word_t region_write_image;
      always_comb begin
        region_view_ok = 1'b1;
        region_view_bad = 0;
        region_stable = 1'b1;
        region_sets_distinct = 1'b1;
        for (int k = 0; k < RegionWindows; k++) begin
          if (region_win_valid_q[k]) begin
            int s;
            logic ok;
            s = int'(region_win_set_q[k]);
            ok = region_next_way_q[k] === tbl_region_next_way[s] &&
                 region_plru_q[k] === tbl_region_plru[s];
            for (int w = 0; w < RegionWays; w++) begin
              int e, r;
              e = k * RegionWays + w;
              r = s * RegionWays + w;
              ok &= region_valid_q[e] === tbl_region_valid[r] &&
                    region_base_q[e] === tbl_region_base[r] &&
                    region_owner_q[e] === tbl_region_owner[r] &&
                    region_presence_q[e] === tbl_region_presence[r];
            end
            if (!ok) begin
              region_view_ok = 1'b0;
              region_view_bad = k;
            end
            if (!(region_win_valid_d[k] && region_win_set_d[k] == region_win_set_q[k])) begin
              region_stable = 1'b0;
            end
          end else if (region_win_valid_d[k] && !(merge_read && k == RegionWindows - 1)) begin
            region_stable = 1'b0;
          end
          for (int j = 0; j < k; j++) begin
            if (region_win_valid_q[j] && region_win_valid_q[k] &&
                region_win_set_q[j] == region_win_set_q[k]) begin
              region_sets_distinct = 1'b0;
            end
          end
        end
        region_write_image = image_region_word(int'(region_addr));
      end
      // verilog_format: off (the formatter breaks multi-line assertions badly)
      RegionWindowView_A: assert property (@(posedge clk_i) disable iff (!rst_ni) region_view_ok)
        else $fatal(1, "region window %0d differs from the table image", $sampled(region_view_bad));
      RegionSramWrite_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          region_en && region_we |->
              region_wdata === region_write_image &&
              (!tables_ready || region_addr == region_win_set_q[region_write_win]))
        else $fatal(1, "region memory write of word %0d differs from the image",
                    $sampled(region_addr));
      RegionWindowSetsDistinct_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          region_sets_distinct)
        else $fatal(1, "two region windows hold one set");
      RegionWindowStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          tx_q.valid |-> region_stable)
        else $fatal(1, "a region window moved during the transaction for 0x%h",
                    $sampled(tx_q.line));
      // verilog_format: on
`endif
    end else begin : g_region_mem
      assign region_win_valid_q = '0;
      assign region_win_set_q = '{default: '0};
      assign region_win_dirty_q = '0;
      assign region_next_way_q = '{default: '0};
      assign region_plru_q = '{default: '0};
      // Outside dual mode the region table is one placeholder slot; the pool's
      // region views are g_pool_slots'.
      if (!DUAL_POOL) begin : g_no_region_table
        assign region_valid_q = '{default: '0};
        assign region_base_q = '{default: '0};
        assign region_owner_q = '{default: '0};
        assign region_presence_q = '{default: '0};
        assign region_bypass_q = '{default: BYPASS_NONE};
`ifndef SYNTHESIS
        assign tbl_region_valid = '{default: '0};
        assign tbl_region_base = '{default: '0};
        assign tbl_region_owner = '{default: '0};
        assign tbl_region_presence = '{default: '0};
        assign tbl_region_bypass = '{default: BYPASS_NONE};
        assign tbl_region_next_way = '{default: '0};
        assign tbl_region_plru = '{default: '0};
`endif
      end
`ifndef SYNTHESIS
      function automatic int region_memory_errors();
        return 0;
      endfunction
`endif
    end

`ifndef SYNTHESIS
    // ---- The table image (see "The table image" above) ----
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        for (int s = 0; s < TableSets; s++) begin
          tbl_dir_next_way[s] <= '0;
          tbl_dir_plru[s] <= '0;
        end
      end else begin
        for (int k = 0; k < LineWindows; k++) begin
          if (line_win_valid_q[k]) begin
            tbl_dir_next_way[line_win_set_q[k]] <= dir_next_way_d[k];
            tbl_dir_plru[line_win_set_q[k]] <= dir_plru_d[k];
          end
        end
      end
    end
    if (DUAL_POOL) begin : g_pool_image
      always_ff @(posedge clk_i or negedge rst_ni) begin
        if (!rst_ni) begin
          for (int r = 0; r < TableEntries; r++) begin
            tbl_pool_slot[r] <= '0;
          end
        end else begin
          for (int k = 0; k < LineWindows; k++) begin
            for (int w = 0; w < Ways && line_win_valid_q[k]; w++) begin
              tbl_pool_slot[int'(line_win_set_q[k])*Ways+w] <=
                  pool_slot_d[k*Ways+w].valid ? pool_slot_d[k*Ways+w] : '0;
            end
          end
        end
      end
      // The slots' line and region views, as g_pool_slots reads the slots.
      always_comb begin
        for (int r = 0; r < TableEntries; r++) begin
          logic [1:0] state;
          tbl_dir_valid[r] = tbl_pool_slot[r].valid && !tbl_pool_slot[r].region;
          tbl_dir_tag[r] = tbl_pool_slot[r].region ? '0 : tbl_pool_slot[r].tag;
          {state, tbl_dir_mask[r]} = tbl_pool_slot[r].region ? '0 :
                                                              tbl_pool_slot[r].body[LineBodyW-1:0];
          tbl_dir_state[r] = dir_state_e'(3'(state));
          tbl_dir_line_mask[r] = '0;
          tbl_dir_line_m[r] = '0;
          tbl_region_valid[r] = tbl_pool_slot[r].valid && tbl_pool_slot[r].region;
          tbl_region_base[r] = tbl_pool_slot[r].region ? tbl_pool_slot[r].tag : '0;
          {tbl_region_owner[r], tbl_region_presence[r]} =
              tbl_pool_slot[r].region ? tbl_pool_slot[r].body[AGENT_W+PRESENCE_W-1:0] : '0;
          tbl_region_bypass[r] = BYPASS_NONE;
        end
      end
      assign tbl_region_next_way = '{default: '0};
      assign tbl_region_plru = '{default: '0};
    end else begin : g_table_image
      always_ff @(posedge clk_i or negedge rst_ni) begin
        if (!rst_ni) begin
          for (int r = 0; r < TableEntries; r++) begin
            tbl_dir_valid[r] <= 1'b0;
            tbl_dir_tag[r] <= '0;
            tbl_dir_state[r] <= DIR_U;
            tbl_dir_mask[r] <= '0;
          end
        end else begin
          for (int k = 0; k < LineWindows; k++) begin
            // Real slot set * ways + w takes window slot k * ways + w.
            for (int w = 0; w < Ways && line_win_valid_q[k]; w++) begin
              tbl_dir_valid[int'(line_win_set_q[k])*Ways+w] <= dir_valid_d[k*Ways+w];
              tbl_dir_tag[int'(line_win_set_q[k])*Ways+w] <=
                  dir_valid_d[k*Ways+w] ? dir_tag_d[k*Ways+w] : '0;
              tbl_dir_state[int'(line_win_set_q[k])*Ways+w] <=
                  dir_valid_d[k*Ways+w] ? dir_state_d[k*Ways+w] : DIR_U;
              tbl_dir_mask[int'(line_win_set_q[k])*Ways+w] <=
                  dir_valid_d[k*Ways+w] ? dir_mask_d[k*Ways+w] : '0;
            end
          end
        end
      end
      assign tbl_dir_line_mask = '{default: '0};
      assign tbl_dir_line_m = '{default: '0};
      assign tbl_pool_slot = '{default: '0};
    end

    // A set's word as the image gives it.
    function automatic line_word_t image_line_word(int s);
      line_word_t word;
      word = '0;
      for (int w = 0; w < Ways; w++) begin
        int r;
        r = s * Ways + w;
        word[w*LineWayBits+:LineWayBits] =
            DUAL_POOL ? pool_bits(tbl_pool_slot[r]) :
            line_bits(tbl_dir_valid[r], tbl_dir_tag[r], tbl_dir_state[r], tbl_dir_mask[r]);
      end
      return word | (line_word_t'(TREE_PLRU ? line_word_t'(tbl_dir_plru[s]) :
                                              line_word_t'(tbl_dir_next_way[s])) <<
                     (Ways * LineWayBits));
    endfunction

`ifndef DGC_FAKERAM_TABLES
    // The per-record memory check (line_trace_tb): each word of the behavioral
    // memory equals its set's encoded image unless a dirty window holds the
    // set. It returns the count of words that differ.
    function automatic int memory_errors();
      int errors;
      errors = g_region_mem.region_memory_errors();
      for (int s = 0; s < TableSets; s++) begin
        logic held_dirty;
        held_dirty = 1'b0;
        for (int k = 0; k < LineWindows; k++) begin
          held_dirty |= line_win_valid_q[k] && line_win_dirty_q[k] && int'(line_win_set_q[k]) == s;
        end
        if (!held_dirty && u_line_mem.mem_q[s] !== image_line_word(s)) begin
          $error("line-type memory word %0d is 0x%h, the image's 0x%h", s, u_line_mem.mem_q[s],
                 image_line_word(s));
          errors++;
        end
      end
      return errors;
    endfunction
`endif

    // ---- Checks ----
    // line_view_ok: each valid window's views equal the image's set (in its
    // fresh cycle that checks the read, and later the register's capture; the
    // image holds what the logic wrote, so it also checks the encoding).
    // line_stable: while a transaction is active no window moves or is dropped,
    // and only StMergeRead loads one, the last. windows_hit: every set the logic
    // uses at acceptance, in StMerge and at a touch is in a window.
    logic line_view_ok, line_stable, line_sets_distinct, windows_hit;
    int line_view_bad;
    line_word_t line_write_image;
    addr_t touch_line;
    always_comb begin
      line_view_ok = 1'b1;
      line_view_bad = 0;
      line_stable = 1'b1;
      line_sets_distinct = 1'b1;
      for (int k = 0; k < LineWindows; k++) begin
        if (line_win_valid_q[k]) begin
          int s;
          logic ok;
          s = int'(line_win_set_q[k]);
          ok = dir_next_way_q[k] === tbl_dir_next_way[s] && dir_plru_q[k] === tbl_dir_plru[s];
          for (int w = 0; w < Ways; w++) begin
            int e, r;
            e = k * Ways + w;
            r = s * Ways + w;
            if (DUAL_POOL) begin
              ok &= pool_slot_q[e] === tbl_pool_slot[r];
            end else begin
              ok &= dir_valid_q[e] === tbl_dir_valid[r] && dir_tag_q[e] === tbl_dir_tag[r] &&
                    dir_state_q[e] === tbl_dir_state[r] && dir_mask_q[e] === tbl_dir_mask[r];
            end
          end
          if (!ok) begin
            line_view_ok = 1'b0;
            line_view_bad = k;
          end
          if (!(line_win_valid_d[k] && line_win_set_d[k] == line_win_set_q[k])) begin
            line_stable = 1'b0;
          end
        end else if (line_win_valid_d[k] && !(DUAL_POOL && merge_read && k == LineWindows - 1))
        begin
          line_stable = 1'b0;
        end
        for (int j = 0; j < k; j++) begin
          if (line_win_valid_q[j] && line_win_valid_q[k] && line_win_set_q[j] == line_win_set_q[k])
          begin
            line_sets_distinct = 1'b0;
          end
        end
      end
      line_write_image = image_line_word(int'(line_addr));
      touch_line = (tx_q.phase == StIdle) ? selected_req.line : tx_q.line;
      windows_hit =
          (!req_accepted ||
           (line_held(req_line_set) && (!DUAL_MODE || region_held(req_region_set)))) &&
          (tx_q.phase != StMerge || region_held(merge_set)) &&
          (!dir_touch || line_held(line_table_set(unit_of(touch_line)))) &&
          (!region_touch || region_held(region_table_set(region_of(touch_line))));
    end
    // verilog_format: off (the formatter breaks multi-line assertions badly)
    WindowView_A: assert property (@(posedge clk_i) disable iff (!rst_ni) line_view_ok)
      else $fatal(1, "line-type window %0d differs from the table image", $sampled(line_view_bad));
    SramWrite_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        line_en && line_we |->
            line_wdata === line_write_image &&
            (!tables_ready || line_addr == line_win_set_q[line_write_win]))
      else $fatal(1, "line-type memory write of word %0d differs from the image",
                  $sampled(line_addr));
    WindowSetsDistinct_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        line_sets_distinct)
      else $fatal(1, "two line-type windows hold one set");
    WindowHit_A: assert property (@(posedge clk_i) disable iff (!rst_ni) windows_hit)
      else $fatal(1, "a set used in phase %0d for 0x%h is in no window", $sampled(tx_q.phase),
                  $sampled(touch_line));
    WindowStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.valid |-> line_stable)
      else $fatal(1, "a line-type window moved during the transaction for 0x%h",
                  $sampled(tx_q.line));
    LookupClean_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        start_lookup || pool_region_read |-> line_win_dirty_q == '0 && region_win_dirty_q == '0)
      else $fatal(1, "lookup read with a dirty window");
    AcceptAfterSweep_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        req_accepted |-> tables_ready)
      else $fatal(1, "request accepted before the reset sweep finished");
    // verilog_format: on

    // Counts of the paths only SRAM tables have, which line_trace_tb prints:
    // lookup reads, merge reads and merge sets already held, pool lookups of one
    // set and of two, and lookups that waited for writeback and their cycles.
    longint unsigned lookup_reads, merge_reads, merge_sets_held;
    longint unsigned pool_one_set_lookups, pool_two_set_lookups, waited_lookups, wait_cycles;
    logic waiting_q;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        lookup_reads <= 0;
        merge_reads <= 0;
        merge_sets_held <= 0;
        pool_one_set_lookups <= 0;
        pool_two_set_lookups <= 0;
        waited_lookups <= 0;
        wait_cycles <= 0;
        waiting_q <= 1'b0;
      end else begin
        lookup_reads <= lookup_reads + 64'(start_lookup || pool_region_read);
        merge_reads <= merge_reads + 64'(merge_read);
        merge_sets_held <= merge_sets_held + 64'(tx_q.phase == StIdle && tx_d.phase == StMerge);
        if (DUAL_POOL && req_accepted) begin
          if (req_line_set == req_region_set) begin
            pool_one_set_lookups <= pool_one_set_lookups + 1;
          end else begin
            pool_two_set_lookups <= pool_two_set_lookups + 1;
          end
        end
        if (lookup_pending && !windows_current_q && !windows_clean) begin
          wait_cycles <= wait_cycles + 1;
          waiting_q <= 1'b1;
        end
        if (start_lookup) begin
          waited_lookups <= waited_lookups + 64'(waiting_q);
          waiting_q <= 1'b0;
        end
      end
    end
`endif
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
    // The line rule's last_line: always 1 in dual mode, whose unit is the line,
    // even when the bit itself covers the region (owner bypass).
    release_last_line = DUAL_MODE ||
                        ((tx_q.phase == StIdle) ? selected_req.last_line : tx_q.last_line);
    releaser = (tx_q.phase == StIdle) ? req_selected : tx_q.requester;
    release_only = '0;
    release_only[release_offset] = mask_t'(1) << releaser;
  end
  // The non-inclusive filter's checks (protocol "Non-inclusive line
  // directory") use the checker's own searches of every slot and its own
  // bucket (line / LINE_BYTES mod H), not the design's set lookups and
  // bucket_of: chk_line_any, a valid line slot holds the request's line;
  // chk_region_any, a valid region slot holds its region, owned by
  // chk_region_owner, with the line's bit set (chk_region_bit); chk_counter,
  // its counter; and from these the request's search and hidden release.
  logic chk_line_any, chk_region_any, chk_region_bit, chk_search, chk_hidden_release;
  agent_t chk_region_owner;
  int chk_counter;
  always_comb begin
    chk_line_any = 1'b0;
    for (int s = 0; s < NumEntries; s++) begin
      if (dir_valid_q[s] && dir_tag_q[s] == selected_req.line) begin
        chk_line_any = 1'b1;
      end
    end
    chk_region_any = 1'b0;
    chk_region_bit = 1'b0;
    chk_region_owner = '0;
    for (int r = 0; r < NumRegions && DUAL_MODE; r++) begin
      if (region_valid_q[r] &&
          region_base_q[r] / REGION_BYTES == selected_req.line / REGION_BYTES) begin
        chk_region_any = 1'b1;
        chk_region_owner = region_owner_q[r];
        chk_region_bit = region_presence_q[r][(selected_req.line%REGION_BYTES)/LINE_BYTES];
      end
    end
    chk_counter = int'(hidden_count_q[(selected_req.line/LINE_BYTES)%HIDDEN_BUCKETS]);
    chk_search = NON_INCLUSIVE && req_accepted && selected_demand && !chk_line_any &&
                 !chk_region_bit && chk_counter != 0;
    chk_hidden_release = NON_INCLUSIVE && req_accepted && selected_req.op == PUT_S &&
                         !chk_line_any && !(chk_region_bit && chk_region_owner == req_selected);
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // A release must name a line this directory tracks, with the releaser
  // registered (the model's "release has no directory coverage" and
  // "releasing agent is not registered"): in its line entry (in the line's
  // mask, if sectored), or in dual mode, without one, as the region's owner
  // with the line present. With the non-inclusive filter a PutS that neither
  // covers is a hidden copy's release, legal while its counter is above 0
  // (HiddenRelease_A checks the rule). An unexpected message ends the run.
  ReleaseCovered_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && (selected_req.op == PUT_S || selected_req.op == PUT_M) |->
          (lookup_found ? found_mask[req_selected] :
           DUAL_MODE && region_found && region_owner_q[region_lookup_slot] == req_selected &&
           (region_presence_q[region_lookup_slot][region_offset(selected_req.line)] ||
            region_bypass_q[region_lookup_slot] != BYPASS_NONE)) ||
          (NON_INCLUSIVE && selected_req.op == PUT_S && !lookup_found && chk_counter != 0))
    else $fatal(1, "release of 0x%h by cache %0d: no directory coverage",
                $sampled(selected_req.line), $sampled(req_selected));
  // An Upgrade's requester holds the line in S, so its line entry (the one
  // table's entry, a line entry in dual mode, the target's bits if sectored)
  // is S with the requester in the mask (the model's "Upgrade requester is not
  // a registered sharer"). With lazy merge an S copy may instead be covered by
  // the target's set bit in the requester's own region entry, which is none or
  // revoked: a granted entry has no line entries, so nothing merged into it.
  // With the non-inclusive filter a GetM with held says the same, and either
  // may instead come from a hidden copy, which searches (the checker's own
  // search decision below).
  UpgradeFromSharer_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted &&
      (selected_req.op == UPGRADE || (selected_req.op == GET_M && selected_req.held)) |->
          (lookup_found && found_state == DIR_S && found_mask[req_selected]) ||
          (DUAL_MERGE && !lookup_found && region_found &&
           region_owner_q[region_lookup_slot] == req_selected &&
           region_bypass_q[region_lookup_slot] != BYPASS_GRANTED &&
           region_presence_q[region_lookup_slot][region_offset(selected_req.line)]) ||
          chk_search)
    else $fatal(1, "%s of 0x%h by cache %0d: not a registered sharer, and no search",
                $sampled(selected_req.op == UPGRADE) ? "Upgrade" : "GetM with held",
                $sampled(selected_req.line), $sampled(req_selected));
  // At a demand's acceptance it searches exactly when the filter is on and it
  // finds no line entry, no set bit and a counter above 0. A search is never
  // region routed, and it is a split exactly when another agent owns the
  // region entry.
  SearchDecision_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && selected_demand |->
          tx_d.search == chk_search &&
          (!chk_search ||
           (!tx_d.region_routed &&
            tx_d.split == (chk_region_any && chk_region_owner != req_selected))))
    else $fatal(1, "demand for 0x%h by cache %0d: search %0d split %0d, expected %0d (counter %0d)",
                $sampled(selected_req.line), $sampled(req_selected), $sampled(tx_d.search),
                $sampled(tx_d.split), $sampled(chk_search), $sampled(chk_counter));
  // A PutS is a hidden release exactly when it finds no line entry and is not
  // the owner's release of a set bit, and then its counter is above 0.
  HiddenRelease_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      req_accepted && selected_req.op == PUT_S |->
          hidden_release == chk_hidden_release && (!chk_hidden_release || chk_counter != 0))
    else $fatal(1, "PutS of 0x%h by cache %0d: hidden release %0d, expected %0d (counter %0d)",
                $sampled(selected_req.line), $sampled(req_selected), $sampled(hidden_release),
                $sampled(chk_hidden_release), $sampled(chk_counter));
  // A hidden release changes its counter and no entry. The per-slot release
  // checks also catch an edit, but DGC_NO_SLOT_SVA builds leave them out.
  HiddenReleaseNoEdit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      chk_hidden_release |-> !release_update && !presence_clear && !entry_freed)
    else $fatal(1, "hidden release of 0x%h by cache %0d updates an entry",
                $sampled(selected_req.line), $sampled(req_selected));
  // A search's probes: the search bit is set exactly on a search's demand
  // probes, which go to agents other than the requester, ProbeS exactly for
  // a GetS, at the target. search_probed_q collects them, and at the search's
  // Commit it is every agent but the requester (ProbeOnce_A rules out repeats,
  // so A - 1 probes). The checker latches Q (search_held_q) from each search
  // ProbeDone's held bit, and the requester's own held copy (an Upgrade, or a
  // GetM with held) from the accepted request.
  mask_t search_probed_q, search_held_q;
  logic chk_requester_held_q, search_probe_hs, search_done_hs;
  always_comb begin
    search_probe_hs = tx_q.search && !tx_q.replacement && |(probe_valid_o & probe_ready_i);
    search_done_hs = tx_q.phase == StProbeResp && presp_hs && probe_resp.op == PROBE_DONE &&
                     tx_q.search && !tx_q.replacement;
  end
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      search_probed_q <= '0;
      search_held_q <= '0;
      chk_requester_held_q <= 1'b0;
    end else if (tx_q.phase == StIdle) begin
      search_probed_q <= '0;
      search_held_q <= '0;
      chk_requester_held_q <= selected_req.op == UPGRADE ||
                              (selected_req.op == GET_M && selected_req.held);
    end else begin
      if (search_probe_hs) search_probed_q[probe_agent_next] <= 1'b1;
      if (search_done_hs && probe_resp.held) search_held_q[tx_q.probe_agent] <= 1'b1;
    end
  end
  SearchProbes_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      (probe_valid_o[probe_agent_next] |->
           probe_o[probe_agent_next].search == (tx_q.search && !tx_q.replacement) &&
           (!probe_o[probe_agent_next].search ||
            (probe_agent_next != tx_q.requester && probe_o[probe_agent_next].addr == tx_q.line &&
             probe_o[probe_agent_next].scope == SCOPE_LINE &&
             probe_o[probe_agent_next].op == (tx_q.op == GET_S ? PROBE_S : PROBE_I)))) and
      (commit_hs && tx_q.search |-> search_probed_q == ~(mask_t'(1) << tx_q.requester)))
    else $fatal(1, "search for 0x%h: probe to %0d search bit %0d, op %0d; probed %b at Commit",
                $sampled(tx_q.line), $sampled(probe_agent_next),
                $sampled(probe_o[probe_agent_next].search), $sampled(probe_o[probe_agent_next].op),
                $sampled(search_probed_q));
  // Every copy a search reaches is a hidden clean S copy: no ProbeData and no
  // forward answers its demand probes.
  SearchNoData_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      presp_hs && tx_q.search && !tx_q.replacement |->
          probe_resp.op == PROBE_DONE && !probe_resp.forwarded)
    else $fatal(1, "search for 0x%h: cache %0d answered with op %0d forwarded %0d",
                $sampled(tx_q.line), $sampled(tx_q.probe_agent), $sampled(probe_resp.op),
                $sampled(probe_resp.forwarded));
  // At a search's Commit the proposal is the search row from the checker's Q:
  // a GetS with Q gets S, Q + {a} after GrantS; a GetS without Q the U row for
  // read_grant; a GetM or Upgrade M, {a}.
  logic search_row_ok;
  mask_t search_requester;
  always_comb begin
    search_requester = mask_t'(1) << tx_q.requester;
    if (tx_q.op != GET_S || (search_held_q == '0 && READ_GRANT_EXCLUSIVE)) begin
      search_row_ok = tx_q.new_state == DIR_M && tx_q.new_mask == search_requester &&
                      tx_q.grant_modified;
    end else begin
      search_row_ok = tx_q.new_state == DIR_S &&
                      tx_q.new_mask == (search_held_q | search_requester) && !tx_q.grant_modified;
    end
  end
  SearchPublish_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      commit_hs && tx_q.search |-> search_row_ok)
    else $fatal(1, "search for 0x%h: proposal state %0d mask %b GrantM %0d, Q %b",
                $sampled(tx_q.line), $sampled(tx_q.new_state), $sampled(tx_q.new_mask),
                $sampled(tx_q.grant_modified), $sampled(search_held_q));
  // A line victim is hidden exactly when it is S, did not merge, and its
  // counter plus its mask's popcount is at most HIDDEN_MAX, decided where its
  // probes are set: at acceptance without lazy merge, in StMerge with it. A
  // hide sends nothing. The victim is the split's or search's line slot, or in
  // the pool a region-routed demand's region slot.
  slot_t chk_victim;
  mask_t chk_victim_mask;  // copied for $countones (hide_fits)
  logic chk_line_victim, chk_fits;
  always_comb begin
    chk_victim = tx_d.region_routed ? slot_t'(tx_d.region_slot) : tx_d.slot;
    chk_victim_mask = dir_mask_q[chk_victim];
    chk_line_victim = tx_d.replacement && !tx_d.victim_region;
    chk_fits = NON_INCLUSIVE && dir_valid_q[chk_victim] && dir_state_q[chk_victim] == DIR_S &&
               int'(hidden_count_q[(dir_tag_q[chk_victim]/LINE_BYTES)%HIDDEN_BUCKETS]) +
                   $countones(chk_victim_mask) <= (1 << HIDDEN_BITS) - 1;
  end
  HideDecision_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      (tx_q.phase == StIdle && req_accepted && selected_demand) || tx_q.phase == StMerge |->
          tx_d.hide == (chk_line_victim && !tx_d.merge && chk_fits &&
                        (tx_q.phase == StMerge || !DUAL_MERGE)) &&
          (!tx_d.hide || tx_d.probe_todo == '0))
    else $fatal(1, "victim 0x%h in slot %0d: hide %0d, state %0d, mask %b, counter %0d",
                $sampled(dir_tag_q[chk_victim]), $sampled(chk_victim), $sampled(tx_d.hide),
                $sampled(dir_state_q[chk_victim]), $sampled(dir_mask_q[chk_victim]),
                $sampled(hidden_count_q[(dir_tag_q[chk_victim]/LINE_BYTES)%HIDDEN_BUCKETS]));
  // The counters change only by the rules: plus the victim's popcount in a
  // hide's cycle, minus 1 at a hidden release, minus (|Q| + r) at a search's
  // Commit, each from the checker's own values; and no update wraps.
  logic hidden_count_ok;
  int hidden_expected[HIDDEN_BUCKETS];
  always_comb begin
    for (int b = 0; b < HIDDEN_BUCKETS; b++) begin
      hidden_expected[b] = int'(hidden_count_q[b]);
    end
    if (tx_d.hide && !tx_q.hide) begin
      hidden_expected[(dir_tag_q[chk_victim]/LINE_BYTES)%HIDDEN_BUCKETS] +=
          $countones(chk_victim_mask);
    end
    if (chk_hidden_release) begin
      hidden_expected[(selected_req.line/LINE_BYTES)%HIDDEN_BUCKETS] -= 1;
    end
    if (commit_hs && tx_q.search) begin
      hidden_expected[(tx_q.line/LINE_BYTES)%HIDDEN_BUCKETS] -=
          $countones(search_held_q) + int'(chk_requester_held_q);
    end
    hidden_count_ok = 1'b1;
    for (int b = 0; b < HIDDEN_BUCKETS; b++) begin
      if (hidden_expected[b] < 0 || hidden_expected[b] > (1 << HIDDEN_BITS) - 1 ||
          int'(hidden_count_d[b]) != hidden_expected[b]) begin
        hidden_count_ok = 1'b0;
      end
    end
  end
  HiddenCountUpdate_A: assert property (@(posedge clk_i) disable iff (!rst_ni) hidden_count_ok)
    else $fatal(1, "hidden counters changed outside their rules (demand 0x%h, phase %0d)",
                $sampled(tx_q.line), $sampled(tx_q.phase));
  // The region table's part of dgc_line_dir_sva's PublishAtCommit_A, checked
  // here where the table is visible: at Commit a region-routed demand sets the
  // target's presence bit while a split clears it (freeing an emptied entry).
  // A split frees its region entry only if it is in state none and empties.
  // A granted demand publishes its entry granted and a revoking split revoked.
  // Under the resync a revoking split publishes none instead, and its entry
  // stays exactly when the held mask less the target (resync_presence) is
  // nonzero, with that as its presence.
  region_presence_t resync_presence;
  assign resync_presence = tx_q.held & ~(region_presence_t'(1) << region_offset(tx_q.line));
  RegionPublishAtCommit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      commit_hs && (tx_q.region_routed || tx_q.transfer || tx_q.revoke) |->
          region_presence_d[tx_q.region_slot][region_offset(tx_q.line)] == tx_q.region_routed &&
          (tx_q.region_routed ||
           region_valid_d[tx_q.region_slot] ==
               ((BYPASS_RESYNC && tx_q.revoke) ? resync_presence != '0 :
                region_bypass_q[tx_q.region_slot] != BYPASS_NONE || cleared_presence != '0)) &&
          (!(BYPASS_RESYNC && tx_q.revoke) || !region_valid_d[tx_q.region_slot] ||
           region_presence_d[tx_q.region_slot] == resync_presence) &&
          (!tx_q.grant_bypass || region_bypass_d[tx_q.region_slot] == BYPASS_GRANTED) &&
          (!tx_q.revoke ||
           region_bypass_d[tx_q.region_slot] == (BYPASS_RESYNC ? BYPASS_NONE : BYPASS_REVOKED)))
    else $fatal(1, "region entry for 0x%h not published at Commit", $sampled(tx_q.line));
  // The resync removes the owner from the split's line entry exactly when its
  // mask lacks the target; a GetM's proposal is M, {requester} either way.
  ResyncOwner_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      BYPASS_RESYNC && commit_hs && tx_q.revoke |->
          tx_q.new_mask[region_owner_q[tx_q.region_slot]] ==
              (tx_q.op == GET_S && tx_q.held[region_offset(tx_q.line)]))
    else $fatal(1, "resync split of 0x%h: owner %0d in the proposal %b, held mask %b",
                $sampled(tx_q.line), $sampled(region_owner_q[tx_q.region_slot]),
                $sampled(tx_q.new_mask), $sampled(tx_q.held));
  // With the resync no region entry is revoked, so only granted entries take
  // the "granted or revoked" rules, and every sweep's mask is zero (SweepMask_A).
  logic any_revoked;
  always_comb begin
    any_revoked = 1'b0;
    for (int s = 0; s < NumRegions; s++) begin
      any_revoked |= region_bypass_q[s] == BYPASS_REVOKED;
    end
  end
  NoRevokedWithResync_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      BYPASS_RESYNC |-> !any_revoked)
    else $fatal(1, "a region slot is revoked under the resync");
  // The filter invariant (protocol "Filter invariants"): at the revoke
  // ProbeDone the held mask names no line besides the target that a valid line
  // entry tracks, by the checker's own search of every line slot (the target's
  // line entry exists by then).
  region_presence_t held_tracked;
  always_comb begin
    held_tracked = '0;
    for (int s = 0; s < NumEntries && BYPASS_RESYNC; s++) begin
      if (dir_valid_q[s] && region_of(dir_tag_q[s]) == region_of(tx_q.line) &&
          dir_tag_q[s] != tx_q.line) begin
        held_tracked[(dir_tag_q[s]-region_of(tx_q.line))>>OFFSET_W] = 1'b1;
      end
    end
  end
  HeldMaskUntracked_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      BYPASS_RESYNC && tx_q.phase == StProbeResp && presp_hs && probe_resp.op == PROBE_DONE &&
      tx_q.revoke && !tx_q.replacement |->
          (probe_resp.held_mask & held_tracked) == '0)
    else $fatal(1, "resync split of 0x%h: held mask %b names lines %b that line entries track",
                $sampled(tx_q.line), $sampled(probe_resp.held_mask), $sampled(held_tracked));
  // The revoke bit is set exactly on a split's demand probes to the owner of a
  // granted entry, whose state stays granted until Commit; the sweep exactly on
  // a granted or revoked region victim's one probe, REGION scope, with the
  // checker's own search of every line slot as its mask, zero for a granted
  // victim. A merge targets only a none or revoked entry: a granted region has
  // no line entries.
  region_slot_t chk_victim_region;
  logic chk_sweep;
  region_presence_t chk_sweep_mask;
  always_comb begin
    chk_victim_region = tx_q.region_routed ? tx_q.region_slot : region_slot_t'(tx_q.slot);
    chk_sweep = tx_q.replacement && tx_q.victim_region &&
                region_bypass_q[chk_victim_region] != BYPASS_NONE;
    chk_sweep_mask = '0;
    for (int s = 0; s < NumEntries && OWNER_BYPASS; s++) begin
      if (dir_valid_q[s] && region_of(dir_tag_q[s]) == tx_q.probe_line) begin
        chk_sweep_mask[(dir_tag_q[s]-tx_q.probe_line)>>OFFSET_W] = 1'b1;
      end
    end
  end
  RevokeBit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_o[probe_agent_next] |->
          probe_o[probe_agent_next].revoke ==
              (!tx_q.replacement && tx_q.split &&
               region_bypass_q[tx_q.region_slot] == BYPASS_GRANTED))
    else $fatal(1, "probe for 0x%h: revoke bit %0d, replacement %0d, split %0d, state %0d",
                $sampled(tx_q.probe_line), $sampled(probe_o[probe_agent_next].revoke),
                $sampled(tx_q.replacement), $sampled(tx_q.split),
                $sampled(region_bypass_q[tx_q.region_slot]));
  SweepMask_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      probe_valid_o[probe_agent_next] |->
          (!DUAL_MODE || (probe_o[probe_agent_next].scope == SCOPE_REGION) == chk_sweep) &&
          probe_o[probe_agent_next].sweep_mask == (chk_sweep ? chk_sweep_mask : '0) &&
          (!chk_sweep || region_bypass_q[chk_victim_region] == BYPASS_REVOKED ||
           chk_sweep_mask == '0) &&
          (!chk_sweep || (probe_o[probe_agent_next].op == PROBE_I &&
                          probe_o[probe_agent_next].addr == region_base_q[chk_victim_region] &&
                          probe_agent_next == region_owner_q[chk_victim_region])))
    else $fatal(1, "probe for 0x%h: scope %0d mask %b, expected sweep %0d with mask %b",
                $sampled(tx_q.probe_line), $sampled(probe_o[probe_agent_next].scope),
                $sampled(probe_o[probe_agent_next].sweep_mask), $sampled(chk_sweep),
                $sampled(chk_sweep_mask));
  MergeNotGranted_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      tx_q.phase == StMerge && tx_d.merge |-> region_bypass_q[tx_d.merge_slot] != BYPASS_GRANTED)
    else $fatal(1, "victim merged into granted region slot %0d", $sampled(tx_d.merge_slot));
  // The grant bit is set exactly on the GrantM of a region-routed demand on a
  // new or granted entry whose region no line entry tracks, and for a new
  // entry the recently-split filter misses. The checker's own search covers
  // every line slot, not the R set searches of tracked_lines, and its filter
  // test takes the region number by division.
  logic grant_region_tracked, grant_filtered;
  logic [31:0] chk_region_number;  // the transaction's region number
  always_comb begin
    grant_region_tracked = 1'b0;
    for (int s = 0; s < NumEntries && OWNER_BYPASS; s++) begin
      if (dir_valid_q[s] && region_of(dir_tag_q[s]) == region_of(tx_q.line)) begin
        grant_region_tracked = 1'b1;
      end
    end
    chk_region_number = 32'(tx_q.line / REGION_BYTES);
    grant_filtered = SPLIT_FILTER;
    for (int h = 0; h < FILTER_HASHES; h++) begin
      if (!split_filter_q[filter_bucket(chk_region_number, h, SPLIT_FILTER_BITS)]) begin
        grant_filtered = 1'b0;
      end
    end
  end
  GrantBit_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      grant_valid_o[tx_q.requester] |->
          grant_o[tx_q.requester].bypass_grant ==
              (OWNER_BYPASS && tx_q.phase == StGrant && tx_q.region_routed && tx_q.op != UPGRADE &&
               ((tx_q.region_new && !grant_filtered) ||
                region_bypass_q[tx_q.region_slot] == BYPASS_GRANTED) &&
               !grant_region_tracked))
    else $fatal(1, "grant for 0x%h: bypass bit %0d, new %0d, state %0d, tracked %0d, filtered %0d",
                $sampled(tx_q.line), $sampled(grant_o[tx_q.requester].bypass_grant),
                $sampled(tx_q.region_new), $sampled(region_bypass_q[tx_q.region_slot]),
                $sampled(grant_region_tracked), $sampled(grant_filtered));
  // The recently-split filter's count stays below its period and changes only
  // at a Commit.
  SplitCountBelowPeriod_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      split_filter_commits_q < SPLIT_FILTER_PERIOD &&
      (split_filter_commits_d == split_filter_commits_q || (SPLIT_FILTER && commit_hs)))
    else $fatal(1, "split filter count %0d (period %0d) or changed outside a Commit",
                $sampled(split_filter_commits_q), SPLIT_FILTER_PERIOD);
  // Its bits change only at a Commit: cleared if the registered count reaches
  // the period there, then OR the insert's buckets. The insert is the
  // checker's own "split of a region whose registered state is granted", not
  // tx_q.revoke, hashed by its own region number.
  logic [SPLIT_FILTER_BITS-1:0] split_filter_expected;
  always_comb begin
    split_filter_expected = split_filter_q;
    if (SPLIT_FILTER && commit_hs) begin
      if (split_filter_commits_q + 32'd1 == SPLIT_FILTER_PERIOD) begin
        split_filter_expected = '0;
      end
      if (tx_q.split && region_bypass_q[tx_q.region_slot] == BYPASS_GRANTED) begin
        for (int h = 0; h < FILTER_HASHES; h++) begin
          split_filter_expected[filter_bucket(chk_region_number, h, SPLIT_FILTER_BITS)] = 1'b1;
        end
      end
    end
  end
  SplitFilterUpdate_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      split_filter_d == split_filter_expected)
    else $fatal(1, "split filter %b after Commit of 0x%h, expected %b (count %0d)",
                $sampled(split_filter_d), $sampled(tx_q.line), $sampled(split_filter_expected),
                $sampled(split_filter_commits_q));
  // Lazy merge's decision, re-derived from the line victim's slot, which is
  // unchanged at StMerge: a split's victim is tx_q.slot, and in the pool a
  // region-routed demand's line victim is its region slot. A search of the whole
  // region table, not merge_ok's set lookup, finds a published entry of the
  // victim's region owned by the victim's one holder. The victim merges exactly
  // then, into that entry at its own offset, whose bit is clear (OneTable_A).
  // The search reads the table image by real slot (merge_victim, and the merge
  // slot through table_region_slot).
  int merge_victim, merge_expected_slot, merge_table_slot;
  addr_t merge_victim_region;
  logic merge_expected;
  always_comb begin
    merge_victim = table_slot(int'(tx_q.region_routed ? slot_t'(tx_q.region_slot) : tx_q.slot));
    merge_table_slot = table_region_slot(int'(tx_d.merge_slot));
    merge_victim_region = region_of(tbl_dir_tag[merge_victim]);
    merge_expected = 1'b0;
    merge_expected_slot = 0;
    for (int r = 0; r < TableRegions; r++) begin
      if (tbl_region_valid[r] && tbl_region_base[r] == merge_victim_region &&
          tbl_dir_mask[merge_victim] == (mask_t'(1) << tbl_region_owner[r])) begin
        merge_expected = 1'b1;
        merge_expected_slot = r;
      end
    end
  end
  MergeDecision_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      tx_q.phase == StMerge |->
          tbl_dir_valid[merge_victim] && tx_d.merge == merge_expected &&
          (!tx_d.merge ||
           (merge_table_slot == merge_expected_slot &&
            tx_d.merge_offset == region_offset(tbl_dir_tag[merge_victim]) &&
            !tbl_region_presence[merge_expected_slot][region_offset(tbl_dir_tag[merge_victim])])))
    else $fatal(1, "victim 0x%h in slot %0d: merge %0d into region slot %0d, expected %0d into %0d",
                $sampled(tbl_dir_tag[merge_victim]), $sampled(merge_victim), $sampled(tx_d.merge),
                $sampled(merge_table_slot), $sampled(merge_expected),
                $sampled(merge_expected_slot));
  // Protocol: the directory holds a demand's proposed state in the transaction
  // until Commit. So from the cycle the demand is accepted until its Commit is
  // accepted, no entry of either table changes except:
  // - a lookup miss takes a free way as a new entry: a line or region-mode entry
  //   {U, {}} (a search's too), or {M, {owner}} for a dual split whose owner
  //   holds the target; a region-routed dual demand's region entry {owner the
  //   requester, none present};
  // - a replaced entry's slot is reused with the same values once its probes
  //   and writebacks are done;
  // - in the Commit cycle the transaction's entry takes the proposal
  //   (PublishAtCommit_A and RegionPublishAtCommit_A check the values), and a
  //   victim merged by lazy merge sets its bit in its region entry.
  // Region promotion changes only the requester's cache, and a split's presence
  // bit is cleared at Commit, so neither needs another exception. The start
  // values are restated here, not taken from new_entry_state, so allocating
  // straight into the proposed state fails.
  logic in_demand, line_alloc, region_alloc;
  addr_t demand_line;
  dir_state_e alloc_state, reuse_state;
  mask_t alloc_mask, reuse_mask;
  region_presence_t target_bit, merge_bit;
  // The presence bits a Commit may change in region slot s: the target's in the
  // transaction's region entry (set by a region-routed demand, cleared by a
  // split), and a merged victim's, which it sets.
  function automatic region_presence_t region_commit_bits(region_slot_t s);
    region_presence_t bits;
    bits = '0;
    if ((tx_q.region_routed || tx_q.transfer) && s == tx_q.region_slot) begin
      bits |= target_bit;
    end
    if (tx_q.merge && s == tx_q.merge_slot) begin
      bits |= merge_bit;
    end
    // The resync sets a revoking split's region presence from the held mask
    // (RegionPublishAtCommit_A checks the value).
    if (BYPASS_RESYNC && tx_q.revoke && s == tx_q.region_slot) begin
      bits = '1;
    end
    return bits;
  endfunction
  // Region slot s's bypass state after a Commit that keeps its entry: granted
  // by a granted demand, revoked by a revoking split (none under the resync),
  // otherwise unchanged.
  function automatic bypass_e commit_bypass(region_slot_t s);
    if (s != tx_q.region_slot) return region_bypass_q[s];
    if (tx_q.grant_bypass) return BYPASS_GRANTED;
    if (tx_q.revoke) return BYPASS_RESYNC ? BYPASS_NONE : BYPASS_REVOKED;
    return region_bypass_q[s];
  endfunction
  always_comb begin
    if (tx_q.phase == StIdle) begin
      in_demand = req_accepted && selected_demand;
      demand_line = selected_req.line;
    end else begin
      in_demand = tx_q.op == GET_S || tx_q.op == GET_M || tx_q.op == UPGRADE;
      demand_line = tx_q.line;
    end
    line_alloc = tx_q.phase == StIdle && !lookup_found &&
                 (!DUAL_MODE || split_demand || chk_search);
    region_alloc = DUAL_MODE && tx_q.phase == StIdle && !lookup_found && !split_demand &&
                   !chk_search && !region_found;
    // A split of a granted or revoked entry starts M, {owner} even with the
    // target's bit clear.
    alloc_state = (split_transfer || (split_demand && region_bypass_q[region_lookup_slot] !=
                                      BYPASS_NONE)) ? DIR_M : DIR_U;
    alloc_mask = alloc_state == DIR_M ? mask_t'(1) << region_owner_q[region_lookup_slot] : '0;
    reuse_state = (tx_q.transfer || (tx_q.split && region_bypass_q[tx_q.region_slot] !=
                                     BYPASS_NONE)) ? DIR_M : DIR_U;
    reuse_mask = reuse_state == DIR_M ? mask_t'(1) << region_owner_q[tx_q.region_slot] : '0;
    target_bit = region_presence_t'(1) << region_offset(tx_q.line);
    merge_bit = region_presence_t'(1) << tx_q.merge_offset;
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
    // A new entry starts in bypass state none, and a Commit publishes the
    // transaction's entry granted exactly when its grant check passed.
    RegionDemandEntryStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        in_demand |->
            (region_valid_d[s] == region_valid_q[s] && region_base_d[s] == region_base_q[s] &&
             region_owner_d[s] == region_owner_q[s] &&
             region_presence_d[s] == region_presence_q[s] &&
             region_bypass_d[s] == region_bypass_q[s]) ||
            (region_alloc && !region_valid_q[s] && region_valid_d[s] &&
             region_base_d[s] == region_of(selected_req.line) &&
             region_owner_d[s] == req_selected && region_presence_d[s] == '0 &&
             region_bypass_d[s] == BYPASS_NONE) ||
            (region_victim_done && region_slot_t'(s) == tx_q.region_slot && region_valid_d[s] &&
             region_base_d[s] == region_of(tx_q.line) && region_owner_d[s] == tx_q.requester &&
             region_presence_d[s] == '0 && region_bypass_d[s] == BYPASS_NONE) ||
            (commit_hs &&
             (region_commit_bits(region_slot_t'(s)) != '0 ||
              (tx_q.revoke && region_slot_t'(s) == tx_q.region_slot)) &&
             ((region_presence_d[s] ^ region_presence_q[s]) &
              ~region_commit_bits(region_slot_t'(s))) == '0 &&
             (!(tx_q.merge && region_slot_t'(s) == tx_q.merge_slot) ||
              (region_presence_d[s] & merge_bit) != '0) &&
             ((region_valid_d[s] == region_valid_q[s] && region_base_d[s] == region_base_q[s] &&
               region_owner_d[s] == region_owner_q[s] &&
               region_bypass_d[s] == commit_bypass(region_slot_t'(s))) ||
              // A none entry that empties is freed, and so may a granted one
              // under the resync.
              ((region_bypass_q[s] == BYPASS_NONE ||
                (BYPASS_RESYNC && tx_q.revoke && region_slot_t'(s) == tx_q.region_slot)) &&
               !region_valid_d[s] && region_presence_d[s] == '0 &&
               region_bypass_d[s] == BYPASS_NONE))) ||
            // In the pool a reused victim's slot loses its region entry to the
            // split's new line entry.
            (DUAL_POOL && line_victim_done && s == int'(tx_q.slot) && !region_valid_d[s] &&
             region_base_d[s] == region_base_q[s] && region_owner_d[s] == region_owner_q[s] &&
             region_presence_d[s] == region_presence_q[s] &&
             region_bypass_d[s] == region_bypass_q[s]))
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
  // always_comb, not assign: with SRAM tables set_of also reads the windows,
  // and an assign would wait for a change of its argument.
  always_comb begin
    txn_set = set_of(unit_of(txn_line));
    txn_region_set = region_set_of(region_of(txn_line));
  end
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
  // The table invariants read the image by real slot, with the real set
  // arithmetic, so with SRAM tables a write under a wrong set fails at its edge.
  for (genvar s = 0; s < TableRegions; s++) begin : g_region_table_check
    RegionInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tbl_region_valid[s] |-> region_table_set(tbl_region_base[s]) == s / RegionWays)
      else $fatal(1, "region slot %0d holds 0x%h outside its set", s, $sampled(tbl_region_base[s]));
  end
  for (genvar s = 0; s < NumRegions; s++) begin : g_region_entry_check
    // Only a valid entry under the owner bypass has a bypass state.
    BypassStateLegal_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        !(OWNER_BYPASS && region_valid_q[s]) |-> region_bypass_q[s] == BYPASS_NONE)
      else $fatal(1, "region slot %0d: bypass state %0d, valid %0d", s,
                  $sampled(region_bypass_q[s]), $sampled(region_valid_q[s]));
    // Replacement reuses a slot without clearing its valid bit, so a region
    // entry is freed only by a release or a split clearing a bit: a none entry
    // when its bits empty, a granted or revoked one only by an owner release
    // with last_line set, or under the resync by a revoking split whose held
    // mask has no line but the target. In the pool a slot reused by a split's
    // line entry also loses its region entry.
    RegionFreeRule_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        region_valid_q[s] && !region_valid_d[s] |->
            (presence_clear && clear_region_slot == region_slot_t'(s) &&
             ((BYPASS_RESYNC && commit_hs && tx_q.revoke) ? (tx_q.held & ~target_bit) == '0 :
              region_bypass_q[s] == BYPASS_NONE ? region_presence_d[s] == '0 :
              release_update && release_by_region && release_last)) ||
            (DUAL_POOL && line_victim_done && s == int'(tx_q.slot)))
      else $fatal(1, "region slot %0d (0x%h, bypass state %0d) freed outside its free rule", s,
                  $sampled(region_base_q[s]), $sampled(region_bypass_q[s]));
  end
  for (genvar s = 0; s < TableEntries; s++) begin : g_table_entry_check
    // Lookups search only a unit's set, so every valid entry must be there.
    EntryInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tbl_dir_valid[s] |-> line_table_set(tbl_dir_tag[s]) == s / Ways)
      else $fatal(1, "directory slot %0d holds 0x%h outside its set", s, $sampled(tbl_dir_tag[s]));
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

  // The unit of tracking is the line in dual mode: no REGION-scope message
  // except the owner bypass's sweep.
  for (genvar a = 0; a < AGENTS; a++) begin : g_scope_check
    DualProbeLineScope_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        DUAL_MODE && probe_valid_o[a] |-> probe_o[a].scope == SCOPE_LINE || tx_q.sweep)
      else $fatal(1, "dual-mode probe to cache %0d has REGION scope", a);
    DualGrantLineScope_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        DUAL_MODE && grant_valid_o[a] |-> grant_o[a].scope == SCOPE_LINE)
      else $fatal(1, "dual-mode grant to cache %0d has REGION scope", a);
  end

  // Table consistency, checked only between transactions: a split holds the
  // line in both tables, and a new region entry is empty, until Commit. Only a
  // none entry must keep a set bit; a granted region has no line entries
  // (tracked_lines' set searches suffice: EntryInSet_A keeps every line entry
  // in its set).
`ifndef DGC_NO_SLOT_SVA
  region_presence_t region_tracked[NumRegions];
  always_comb begin
    for (int r = 0; r < NumRegions; r++) begin
      region_tracked[r] = OWNER_BYPASS ? tracked_lines(region_base_q[r]) : '0;
    end
  end
  for (genvar r = 0; r < TableRegions; r++) begin : g_region_idle_check
    RegionNotEmpty_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.phase == StIdle && tbl_region_valid[r] && tbl_region_bypass[r] == BYPASS_NONE |->
            tbl_region_presence[r] != '0)
      else $fatal(1, "region slot %0d is valid with no present line", r);
  end
  // The owner bypass, never with SRAM tables, reads the flip-flop arrays.
  for (genvar r = 0; r < NumRegions; r++) begin : g_granted_idle_check
    GrantedNoLineEntries_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.phase == StIdle && region_valid_q[r] && region_bypass_q[r] == BYPASS_GRANTED |->
            region_tracked[r] == '0)
      else $fatal(1, "granted region slot %0d (0x%h) has line entries %b", r,
                  $sampled(region_base_q[r]), $sampled(region_tracked[r]));
  end
  // line_also_present[s]: line slot s's line also has its presence bit set in
  // a region entry. Only the ways of the line's region set are searched:
  // RegionInSet_A keeps every valid region entry in its set, so no other slot
  // can hold the region. It reads the image by real slot.
  logic line_also_present[TableEntries];
  always_comb begin
    for (int s = 0; s < TableEntries; s++) begin
      line_also_present[s] = 1'b0;
      for (int w = 0; w < RegionWays; w++) begin
        int r;
        r = region_table_set(region_of(tbl_dir_tag[s])) * RegionWays + w;
        if (tbl_region_valid[r] && tbl_region_base[r] == region_of(tbl_dir_tag[s]) &&
            tbl_region_presence[r][region_offset(tbl_dir_tag[s])]) begin
          line_also_present[s] = 1'b1;
        end
      end
    end
  end
  for (genvar s = 0; s < TableEntries; s++) begin : g_line_idle_check
    OneTable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        tx_q.phase == StIdle && tbl_dir_valid[s] |-> !line_also_present[s])
      else $fatal(1, "line 0x%h is in line slot %0d and in its region entry's presence",
                  $sampled(tbl_dir_tag[s]), s);
  end
`endif

  // Shared pool rules (protocol "Shared pool"). These read the slots
  // themselves, not the dir_* and region_* views, and find sets and tags by
  // their own arithmetic, not by the design's helpers. They use the package's
  // tree_plru functions, which define the policy.
  // They read the table image by real slot and set, and compare the design's
  // window slots through table_slot.
  if (DUAL_POOL) begin : g_pool_check
    localparam int PoolSets = TableEntries / Ways;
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
    // line-entry allocation (a split, or a search) after its touch of the
    // region entry, which a round_robin split, but not a search that is not
    // one, never takes.
    addr_t chk_line, chk_region;
    int chk_line_set, chk_region_set, chk_line_way, chk_region_way;
    int split_victim_way, region_victim_way;
    logic chk_line_hit, chk_region_hit, chk_line_full, chk_region_full, chk_split, chk_neither;
    logic chk_pool_search, same_set;
    plru_tree_t split_tree;
    // The transaction's slots as real slots, and the line set's next tree.
    int chk_slot, chk_region_slot;
    plru_tree_t chk_line_tree_next;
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
        line_slot = tbl_pool_slot[chk_line_set*Ways+w];
        region_slot = tbl_pool_slot[chk_region_set*Ways+w];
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
      // A search: no line entry, no set bit for the line in its region
      // entry's body, and the line's counter above 0.
      chk_pool_search = NON_INCLUSIVE && selected_demand && !chk_line_hit &&
                        !(chk_region_hit && tbl_pool_slot[chk_region_set*Ways+chk_region_way].body[
                              (chk_line-chk_region)/LINE_BYTES]) &&
                        hidden_count_q[(chk_line/LINE_BYTES)%HIDDEN_BUCKETS] != 0;
      chk_split = (selected_req.op == GET_S || selected_req.op == GET_M ||
                   (selected_req.op == UPGRADE && chk_pool_search)) && !chk_line_hit &&
                  chk_region_hit &&
                  slot_owner(tbl_pool_slot[chk_region_set*Ways+chk_region_way]) != req_selected;
      chk_neither = selected_demand && !chk_line_hit && !chk_region_hit && !chk_pool_search;
      same_set = chk_region_hit && chk_line_set == chk_region_set;
      split_tree = plru_tree_t'(tbl_dir_plru[chk_line_set]);
      if (same_set) begin
        split_tree = plru_touch(split_tree, Ways, chk_region_way);
      end
      if (TREE_PLRU) begin
        split_victim_way = plru_victim(split_tree, Ways);
        region_victim_way = plru_victim(plru_tree_t'(tbl_dir_plru[chk_region_set]), Ways);
      end else begin
        split_victim_way = int'(tbl_dir_next_way[chk_line_set]);
        if (chk_split && same_set && split_victim_way == chk_region_way) begin
          split_victim_way = (split_victim_way + 1) % Ways;
        end
        region_victim_way = int'(tbl_dir_next_way[chk_region_set]);
      end
      chk_slot = table_slot(int'(tx_d.slot));
      chk_region_slot = table_slot(int'(tx_d.region_slot));
      chk_line_tree_next = plru_tree_t'(tbl_dir_plru_next(chk_line_set));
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
    // ways whatever their types; a line-entry allocation's is after its region
    // touch, and a split's is never the region entry it splits.
    PoolVictimChoice_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        req_accepted && (((chk_split || chk_pool_search) && chk_line_full) ||
                         (chk_neither && chk_region_full)) |->
            tx_d.replacement &&
            ((chk_split || chk_pool_search) ?
                 chk_slot == chk_line_set * Ways + split_victim_way :
                 chk_region_slot == chk_region_set * Ways + region_victim_way))
      else $fatal(1, "pool victim for 0x%h: slot %0d or %0d, expected way %0d or %0d",
                  $sampled(chk_line), $sampled(chk_slot), $sampled(chk_region_slot),
                  $sampled(split_victim_way), $sampled(region_victim_way));
    // tree_plru: a demand that finds both entries in one set touches the region
    // entry, then the line entry, so the line entry is the more recent.
    PoolTouchOrder_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        TREE_PLRU && req_accepted && selected_demand && chk_line_hit && same_set |->
            chk_line_tree_next ==
                plru_touch(plru_touch(plru_tree_t'(tbl_dir_plru[chk_line_set]), Ways,
                                      chk_region_way), Ways, chk_line_way))
      else $fatal(1, "pool set %0d: tree not touched region way %0d, then line way %0d",
                  $sampled(chk_line_set), $sampled(chk_region_way), $sampled(chk_line_way));

    // From a split's acceptance until its Commit, the region entry it splits
    // stays in the next state, and every victim message has the cause of the
    // allocation (split_replacement for a line entry, a split's or a search's,
    // directory_replacement for a new region entry), whatever the victim's
    // type. A search that is not a split keeps no region entry.
    logic split_q, line_alloc_q;
    addr_t split_region_q;
    agent_t split_owner_q;
    logic split_region_kept;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        split_q <= 1'b0;
        line_alloc_q <= 1'b0;
        split_region_q <= '0;
        split_owner_q <= '0;
      end else if (tx_q.phase == StIdle) begin
        split_q <= req_accepted && chk_split;
        line_alloc_q <= req_accepted && (chk_split || chk_pool_search);
        split_region_q <= chk_region;
        split_owner_q <= slot_owner(tbl_pool_slot[chk_region_set*Ways+chk_region_way]);
      end
    end
    always_comb begin
      split_region_kept = 1'b0;
      for (int w = 0; w < Ways; w++) begin
        pool_slot_t p;
        p = tbl_pool_slot_next(int'((split_region_q / SpanBytes) % PoolSets) * Ways + w);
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
            ev_o.cause == (line_alloc_q ? CAUSE_SPLIT_REPLACEMENT : CAUSE_DIRECTORY_REPLACEMENT))
      else $fatal(1, "pool victim traffic for 0x%h has cause %0d, line-entry allocation %0d",
                  $sampled(tx_q.line), $sampled(ev_o.cause), $sampled(line_alloc_q));

    // Each slot holds at most one entry type, and a valid slot's address is
    // aligned for its type and in the set its type selects.
`ifndef DGC_NO_SLOT_SVA
    for (genvar s = 0; s < NumEntries; s++) begin : g_pool_slot_check
      PoolOneType_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          !(dir_valid_d[s] && region_valid_d[s]))
        else $fatal(1, "pool slot %0d given a line entry and a region entry", s);
    end
    for (genvar s = 0; s < TableEntries; s++) begin : g_pool_table_check
      PoolSlotInSet_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          tbl_pool_slot[s].valid |->
              (tbl_pool_slot[s].region ?
                   tbl_pool_slot[s].tag % SpanBytes == 0 &&
                   (tbl_pool_slot[s].tag / SpanBytes) % PoolSets == s / Ways :
                   tbl_pool_slot[s].tag % LINE_BYTES == 0 &&
                   (tbl_pool_slot[s].tag / LINE_BYTES) % PoolSets == s / Ways))
        else $fatal(1, "pool slot %0d holds 0x%h (region %0d) outside its set", s,
                    $sampled(tbl_pool_slot[s].tag), $sampled(tbl_pool_slot[s].region));
    end
`endif
  end
  // verilog_format: on
`endif

endmodule
