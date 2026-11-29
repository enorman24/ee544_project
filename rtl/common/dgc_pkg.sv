// Shared widths, enums and per-channel message structs for the line and region RTL.
// Line size and agent count come from the generated dgc_cfg_pkg, which must be
// compiled first.
// Fields a message doesn't use are driven to zero.
//
// Conventions:
// - Addresses are full aligned byte addresses (ADDR_W bits).
// - Line data byte i is data[8*i +: 8] (little-endian, like the trace and model).
// - requester plus id is the transaction key; every dependent message echoes
//   the directory's active transaction key.
// - Opcode and state enums are 3 bits so later messages and transient states
//   fit without resizing ports. scope is 1 bit.
// - Protocol enum values stay ALL_CAPS, which the lowRISC guide allows for fixed
//   encodings; FSM states in the controllers are UpperCamelCase.
//
// Exception to the lowRISC guide: generated dgc_cfg_pkg uses localparam and a
// 2-state cfg_mode_e. It holds only elaboration constants, and its text is pinned
// by the dgc_cfg_sv expected-output test.
package dgc_pkg;

  // ---- Widths ----
  parameter int ADDR_W = 32;  // protocol: 32-bit byte addresses
  parameter int LINE_BYTES = int'(dgc_cfg_pkg::CFG_LINE_BYTES);
  parameter int DATA_W = 8 * LINE_BYTES;
  parameter int OFFSET_W = $clog2(LINE_BYTES);  // low address bits that must be zero
  // agent_count, 2 to 16. AGENT_W is 1 for 2 agents and 4 for 9 to 16; with a
  // count that is not a power of two, agent IDs at or above AGENTS are unused,
  // so range checks compare with AGENTS.
  parameter int AGENTS = int'(dgc_cfg_pkg::CFG_AGENT_COUNT);
  parameter int AGENT_W = $clog2(AGENTS);
  parameter int ID_W = 32;    // protocol: 32-bit per-requester transaction IDs
  parameter int SEQ_W = 32;   // trace seq (uint32 in the model)
  parameter int WORD_W = 64;  // op channel data: up to 8 bytes
  // A HANDOFF size is a byte count up to memory_bytes, at most 2^31, so it fits.
  parameter int SIZE_W = ADDR_W;

  typedef logic [AGENT_W-1:0] agent_t;
  typedef logic [ID_W-1:0] id_t;
  typedef logic [ADDR_W-1:0] addr_t;
  typedef logic [DATA_W-1:0] line_data_t;

  // ---- Enums ----
  // op_e, cache_state_e and dir_state_e use the C++ model's enum values
  // (dgc::Op, dgc::CacheState, dgc::DirectoryState), so DPI can pass them as
  // plain integers.
  typedef enum logic [2:0] {
    GET_S = 3'd0,
    GET_M = 3'd1,
    PUT_S = 3'd2,
    PUT_M = 3'd3,
    UPGRADE = 3'd4
  } req_op_e;
  typedef enum logic [2:0] {
    GRANT_S = 3'd0,
    GRANT_M = 3'd1,
    RELEASE_ACK = 3'd2
  } grant_op_e;
  typedef enum logic [2:0] {
    PROBE_S = 3'd0,
    PROBE_I = 3'd1
  } probe_op_e;
  typedef enum logic [2:0] {
    PROBE_DATA = 3'd0,
    PROBE_DONE = 3'd1
  } presp_op_e;
  typedef enum logic [2:0] {
    MEM_READ = 3'd0,
    MEM_WRITE = 3'd1
  } mem_op_e;
  typedef enum logic [2:0] {
    MEM_DATA = 3'd0,
    MEM_ACK = 3'd1
  } mem_resp_op_e;
  typedef enum logic [2:0] {
    OP_READ = 3'd0,
    OP_WRITE = 3'd1,
    OP_HANDOFF = 3'd2
  } op_e;
  typedef enum logic {
    SCOPE_LINE = 1'b0,
    SCOPE_REGION = 1'b1
  } scope_e;
  typedef enum logic [2:0] {
    CACHE_I = 3'd0,
    CACHE_S = 3'd1,
    CACHE_M = 3'd2
  } cache_state_e;
  typedef enum logic [2:0] {
    DIR_U = 3'd0,
    DIR_S = 3'd1,
    DIR_M = 3'd2
  } dir_state_e;

  // Configuration arithmetic stays 64-bit until a checked controller width is used.
  // REGION_MODE means the one directory table is by region, and with coarse
  // entries the probe/grant scope is the region too. Dual mode leaves it 0: its
  // line table, the unit, and every probe and grant are per line, and a
  // separate region table sits beside the line table.
  parameter bit REGION_MODE = dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_REGION;
  parameter bit DUAL_MODE = dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_DUAL;
  // A GetS that finds its entry U or absent gets GrantM (clean M, MESI's E state).
  parameter bit READ_GRANT_EXCLUSIVE = dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE;
  // A holder sends a demand's dirty target line straight to the requester in
  // FwdData, which takes the grant's place (protocol "Direct forwarding").
  parameter bit DIRTY_TRANSFER_FORWARD = dgc_cfg_pkg::CFG_DIRTY_TRANSFER_FORWARD;
  // A write to an S line sends Upgrade and gets GrantM without data (protocol
  // "Upgrades without data").
  parameter bit UPGRADE_PERMISSION = dgc_cfg_pkg::CFG_UPGRADE_GRANT_PERMISSION;
  // Region mode with sectored entries (protocol "Sectored region entries"): the
  // table is still by region, but each line keeps its own sharer mask and M bit.
  parameter bit SECTORED = REGION_MODE && dgc_cfg_pkg::CFG_REGION_ENTRY_SECTORED;
  // Dual mode's shared pool (protocol "Shared pool"): one table of P slots in W
  // ways holds both entry types, so the line table and the region table below
  // are its two entry types, P slots each in the same P / W sets, and a slot
  // holds at most one of them. dual_pool_entries is inactive outside dual mode.
  parameter bit DUAL_POOL = DUAL_MODE && dgc_cfg_pkg::CFG_DUAL_POOL_ENTRIES != 64'd0;
  // Dual mode's lazy merge (protocol "Lazy merge"): a replaced line entry whose
  // one holder owns its region's entry becomes a presence bit there instead of
  // being probed. dual_merge is inactive outside dual mode.
  parameter bit DUAL_MERGE = DUAL_MODE && dgc_cfg_pkg::CFG_DUAL_MERGE_LAZY;
  parameter longint unsigned UNIT_LINES = REGION_MODE ? dgc_cfg_pkg::CFG_REGION_LINES : 64'd1;
  parameter longint unsigned UNIT_BYTES = dgc_cfg_pkg::CFG_LINE_BYTES * UNIT_LINES;
  parameter longint unsigned DIRECTORY_ENTRIES =
      REGION_MODE ? dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES :
      DUAL_POOL ? dgc_cfg_pkg::CFG_DUAL_POOL_ENTRIES : dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES;
  // The scope of grants and demand probes. A sectored entry grants and probes
  // per line, so the cache promotes nothing; only its replacement probe covers
  // the region (REPLACEMENT_SCOPE, the victim's unit).
  parameter scope_e TRACKING_SCOPE = (REGION_MODE && !SECTORED) ? SCOPE_REGION : SCOPE_LINE;
  parameter scope_e REPLACEMENT_SCOPE = REGION_MODE ? SCOPE_REGION : SCOPE_LINE;
  // A sectored entry's lines, in address order: line i has sharer mask i and M
  // bit i. U is an empty mask with M clear, S a nonempty mask with M clear, M one
  // mask bit with M set. Outside sectored mode the types keep one unused line.
  parameter int SECTOR_LINES = SECTORED ? int'(dgc_cfg_pkg::CFG_REGION_LINES) : 1;
  typedef logic [SECTOR_LINES-1:0][AGENTS-1:0] sector_masks_t;
  typedef logic [SECTOR_LINES-1:0] sector_m_t;

  // Dual mode's region table (E entries, or the pool's P, R presence bits each).
  // Outside dual there is no region table; PRESENCE_W stays 1 so the type is
  // never empty.
  parameter longint unsigned REGION_TABLE_ENTRIES =
      !DUAL_MODE ? 64'd0 :
      DUAL_POOL ? dgc_cfg_pkg::CFG_DUAL_POOL_ENTRIES : dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES;
  parameter int PRESENCE_W = DUAL_MODE ? int'(dgc_cfg_pkg::CFG_REGION_LINES) : 1;
  // Bit i: only the owner may hold line i of the region (address order),
  // tracked by no line entry: in M, or with lazy merge in S or M.
  typedef logic [PRESENCE_W-1:0] region_presence_t;
  parameter longint unsigned REGION_BYTES =
      dgc_cfg_pkg::CFG_LINE_BYTES * dgc_cfg_pkg::CFG_REGION_LINES;

  // Dual mode's owner bypass (protocol "Owner bypass"): each cache keeps a
  // table of BYPASS_ENTRIES region tags in BYPASS_WAYS ways and reads memory
  // itself on a data miss in a tagged region. With neither feature on, each
  // table is one placeholder slot that never becomes valid.
  parameter bit OWNER_BYPASS = DUAL_MODE && dgc_cfg_pkg::CFG_OWNER_BYPASS_ENTRIES != 64'd0;
  // Coarse region mode's region buffer (protocol "Region buffer"): the same
  // per-cache table, each tag with a permission bit, and no directory change,
  // so OWNER_BYPASS stays dual only. BYPASS_TABLE: each cache has the table
  // and its memory port.
  parameter bit REGION_BUFFER = REGION_MODE && !SECTORED &&
      dgc_cfg_pkg::CFG_OWNER_BYPASS_ENTRIES != 64'd0;
  parameter bit BYPASS_TABLE = OWNER_BYPASS || REGION_BUFFER;
  parameter longint unsigned BYPASS_ENTRIES =
      BYPASS_TABLE ? dgc_cfg_pkg::CFG_OWNER_BYPASS_ENTRIES : 64'd1;
  parameter int BYPASS_WAYS = BYPASS_TABLE ? int'(dgc_cfg_pkg::CFG_OWNER_BYPASS_WAYS) : 1;
  // A dual region entry's bypass state, with dgc::BypassState's values. None:
  // every dual rule holds. Granted: the owner may hold the tag and lines whose
  // presence bits are clear. Revoked: no tag, but such lines may remain.
  typedef enum logic [1:0] {
    BYPASS_NONE = 2'd0,
    BYPASS_GRANTED = 2'd1,
    BYPASS_REVOKED = 2'd2
  } bypass_e;

  // The owner bypass's probe filters (protocol "Owner bypass probe filters"),
  // active only with the bypass on, as the model's bypass_resync and
  // split_filter. The resync: the owner's ProbeDone to a revoke probe carries
  // the region lines it holds, its region entry's presence becomes exact and
  // the entry none, so no entry is ever revoked and the pool stores
  // BYPASS_STATE_W bits of bypass state.
  parameter bit BYPASS_RESYNC = OWNER_BYPASS && dgc_cfg_pkg::CFG_BYPASS_RESYNC_HELD_MASK;
  parameter int BYPASS_STATE_W = BYPASS_RESYNC ? 1 : 2;
  // The recently-split filter: SPLIT_FILTER_BITS bits over region numbers, set
  // when a split revokes the region's grant and all cleared every
  // SPLIT_FILTER_PERIOD demand Commits; a hit refuses a new entry's grant.
  // When off it is one placeholder bit that never sets.
  parameter bit SPLIT_FILTER = OWNER_BYPASS && dgc_cfg_pkg::CFG_SPLIT_FILTER_BITS != 64'd0;
  parameter int SPLIT_FILTER_BITS = SPLIT_FILTER ? int'(dgc_cfg_pkg::CFG_SPLIT_FILTER_BITS) : 1;
  parameter int unsigned SPLIT_FILTER_PERIOD = 32'(dgc_cfg_pkg::CFG_SPLIT_FILTER_PERIOD);
  parameter int FILTER_HASHES = int'(dgc_cfg_pkg::CFG_FILTER_HASHES);

  // The non-inclusive line directory (protocol "Non-inclusive line
  // directory"), the model's non_inclusive: an S line entry whose copies fit in
  // its counter is dropped without probes, its copies counted as hidden; a
  // demand that finds no entry but a nonzero counter probes every other agent.
  // HIDDEN_BUCKETS counters of HIDDEN_BITS bits; when off, one placeholder
  // counter that stays 0.
  parameter bit NON_INCLUSIVE = !REGION_MODE && dgc_cfg_pkg::CFG_HIDDEN_FILTER_BUCKETS != 64'd0;
  parameter int HIDDEN_BUCKETS = NON_INCLUSIVE ? int'(dgc_cfg_pkg::CFG_HIDDEN_FILTER_BUCKETS) : 1;
  parameter int HIDDEN_BITS = NON_INCLUSIVE ? int'(dgc_cfg_pkg::CFG_HIDDEN_FILTER_COUNTER_BITS) : 1;
  parameter int HIDDEN_MAX = (1 << HIDDEN_BITS) - 1;
  typedef logic [HIDDEN_BITS-1:0] hidden_count_t;

  // A line's counter, the model's hidden_bucket: the line number mod
  // HIDDEN_BUCKETS, a power of two, so its low bits.
  function automatic int unsigned bucket_of(logic [31:0] line);
    return (line >> OFFSET_W) & (HIDDEN_BUCKETS - 1);
  endfunction

  // Bucket of H3 hash `hash` (0 or 1) of the number x in a filter of `bits`
  // bits, a power of two (the model's filter_bucket, protocol "Filter hash"):
  // the XOR of row j over the set bits j of x, cut to its low log2(bits) bits.
  // The rows are constants, so each index bit is a fixed XOR of bits of x.
  function automatic int unsigned filter_bucket(logic [31:0] x, int hash, int unsigned bits);
    logic [31:0] value;
    value = '0;
    for (int j = 0; j < 32; j++) begin
      if (x[j]) begin
        value ^= dgc_cfg_pkg::CFG_H3_ROWS[hash][j];
      end
    end
    return value & (bits - 1);
  endfunction

  // Lines in an agent's cache: agents below cpu_agents are CPUs, the rest
  // accelerators (dgc::cache_lines in the model). 64-bit, like the config;
  // dgc_line_top checks that each size fits an int.
  function automatic longint unsigned cache_lines_of(int agent);
    return (agent < int'(dgc_cfg_pkg::CFG_CPU_AGENTS)) ? dgc_cfg_pkg::CFG_CPU_CACHE_LINES :
        dgc_cfg_pkg::CFG_ACCEL_CACHE_LINES;
  endfunction

  // The largest cache in use. accel_cache_lines counts only if some agent is an
  // accelerator.
  function automatic longint unsigned max_cache_lines();
    longint unsigned lines = 0;
    for (int a = 0; a < AGENTS; a++) begin
      if (cache_lines_of(a) > lines) begin
        lines = cache_lines_of(a);
      end
    end
    return lines;
  endfunction
  parameter longint unsigned MAX_CACHE_LINES = max_cache_lines();

  // ---- Sets and replacement (protocol "Capacity and replacement") ----
  // A table of N slots and W ways has N / W sets; slot s * W + w is way w of set
  // s, and a unit goes in set (unit number) mod sets. Each table keeps both
  // policies' state per set, but only the configured policy's state changes.
  parameter bit TREE_PLRU = dgc_cfg_pkg::CFG_REPLACEMENT_TREE_PLRU;
  parameter int CACHE_WAYS = int'(dgc_cfg_pkg::CFG_CACHE_WAYS);
  // The one directory table: the line table, or the region table in region mode.
  // With the pool, both tables have the pool's ways.
  parameter int DIRECTORY_WAYS = int'(REGION_MODE ? dgc_cfg_pkg::CFG_DIRECTORY_REGION_WAYS :
                                      DUAL_POOL ? dgc_cfg_pkg::CFG_DUAL_POOL_WAYS :
                                                  dgc_cfg_pkg::CFG_DIRECTORY_LINE_WAYS);
  // Dual mode's region table; 1 outside dual, where the table is a placeholder.
  parameter int REGION_TABLE_WAYS = !DUAL_MODE ? 1 :
                                    int'(DUAL_POOL ? dgc_cfg_pkg::CFG_DUAL_POOL_WAYS :
                                                     dgc_cfg_pkg::CFG_DIRECTORY_REGION_WAYS);

  // tree_plru: W - 1 node bits per set of W ways (W a power of two), as a binary
  // heap: node 0 is the root, node n's children are 2n + 1 (the lower-numbered
  // half of the ways) and 2n + 2, and way w is leaf W - 1 + w. A node bit of 0
  // points to the victim in the lower half. The functions take any table's
  // bits, zero-extended to the widest table's.
  function automatic int max_ways();
    int ways = CACHE_WAYS;
    if (DIRECTORY_WAYS > ways) ways = DIRECTORY_WAYS;
    if (REGION_TABLE_WAYS > ways) ways = REGION_TABLE_WAYS;
    if (BYPASS_WAYS > ways) ways = BYPASS_WAYS;
    return ways;
  endfunction
  parameter int PLRU_NODES = (max_ways() > 1) ? max_ways() - 1 : 1;
  parameter int PLRU_LEVELS = $clog2(max_ways());  // depth of the widest tree
  typedef logic [PLRU_NODES-1:0] plru_tree_t;

  // The way the bits point to in a set of ways ways.
  function automatic int plru_victim(plru_tree_t tree, int ways);
    int node = 0;
    for (int level = 0; level < PLRU_LEVELS; level++) begin
      if (node < ways - 1) begin
        node = 2 * node + 1 + int'(tree[node]);
      end
    end
    return node - (ways - 1);
  endfunction

  // The bits after touching way: each node on its path points away from it.
  function automatic plru_tree_t plru_touch(plru_tree_t tree, int ways, int way);
    int node = ways - 1 + way;
    for (int level = 0; level < PLRU_LEVELS; level++) begin
      if (node != 0) begin
        // An odd node is its parent's lower child, so the parent points up.
        tree[(node-1)/2] = node % 2 == 1;
        node = (node - 1) / 2;
      end
    end
    return tree;
  endfunction

  function automatic addr_t unit_of(addr_t address);
    return address & ~addr_t'(UNIT_BYTES - 64'd1);
  endfunction

  // The base of address's region, the owner bypass's and dual mode's region.
  function automatic addr_t region_of(addr_t address);
    return address & ~addr_t'(REGION_BYTES - 64'd1);
  endfunction

  // REGION scope is always the region: the unit in region mode, and in dual
  // mode the owner bypass's sweep, which covers R lines.
  function automatic logic in_scope(addr_t line, addr_t base, scope_e scope);
    return (scope == SCOPE_REGION) ? region_of(line) == base : line == base;
  endfunction

  // The base of a probe's scope, from its address: a demand probe carries its
  // target line, a replacement probe the victim's base.
  function automatic addr_t probe_base(addr_t addr, scope_e scope);
    return (scope == SCOPE_REGION) ? region_of(addr) : addr;
  endfunction

  // ---- Protocol channels ----
  // Commit and CommitAck each have one message type, so their structs carry
  // no opcode.

  // cache -> dir: GetS, GetM, PutS, PutM, Upgrade. data only for PutM. held,
  // only with NON_INCLUSIVE on a GetM: the requester holds the target in S (a
  // write to an S copy under upgrade_grant: data; an Upgrade says so by its
  // opcode).
  typedef struct packed {
    req_op_e op;
    agent_t requester;
    id_t id;
    addr_t line;
    line_data_t data;
    logic last_line;  // releases: no other valid line of this unit remains
    logic held;
  } req_t;

  // dir -> cache: GrantS, GrantM, ReleaseAck. scope is configured LINE/REGION;
  // line always names the individual target line. has_data is 1 on GrantS and
  // on a GrantM that carries data, and 0 on ReleaseAck and on the GrantM that
  // answers an Upgrade; data is zero when has_data is 0. bypass_grant, only on
  // a region-routed GrantM: the requester installs its bypass tag for the
  // line's region.
  typedef struct packed {
    grant_op_e op;
    agent_t requester;
    id_t id;
    scope_e scope;
    addr_t line;
    line_data_t data;
    logic has_data;
    logic bypass_grant;
  } grant_t;

  // dir -> cache: ProbeS, ProbeI. The target cache is the channel's array index.
  // addr is the target line of a demand's probe and the victim's unit base of a
  // replacement probe; probe_base gives the scope's base either way. forward
  // asks the holder to send a dirty target line to requester in FwdData; it is
  // set on every demand probe under DIRTY_TRANSFER_FORWARD, never on a
  // replacement probe, whose scope cannot cover the target. Owner bypass:
  // revoke, only on a split's demand probe to the owner of a granted region,
  // drops the owner's tag; sweep_mask, only on a sweep (a dual REGION ProbeI
  // to the owner of a granted or revoked victim), has bit i set where a line
  // entry tracks line i of the region, so the owner keeps that line.
  // search, only on a non-inclusive search's probes: its ProbeDone carries
  // held.
  typedef struct packed {
    probe_op_e op;
    agent_t requester;
    id_t id;
    scope_e scope;
    addr_t addr;
    logic forward;
    logic revoke;
    logic search;
    region_presence_t sweep_mask;
  } probe_t;

  // cache -> dir: ProbeData, ProbeDone. addr is the dirty line for ProbeData
  // and the probe base for ProbeDone; data only for ProbeData. forwarded, on
  // ProbeDone only: this probe's target line went to the requester in FwdData.
  // held_mask, only on the ProbeDone that answers a revoke probe under the
  // resync: bit i set when the responder held line i of the probe's region, S
  // or M, when it accepted the probe. held, only on the ProbeDone that answers
  // a probe with search: the responder had the target when it accepted the
  // probe.
  typedef struct packed {
    presp_op_e op;
    agent_t requester;
    id_t id;
    agent_t responder;
    scope_e scope;
    addr_t addr;
    line_data_t data;
    logic forwarded;
    logic held;
    region_presence_t held_mask;
  } presp_t;

  // cache -> cache: FwdData, one message type, so no opcode. The holder
  // (responder) sends the demand's dirty target line to requester; dgc_line_top
  // routes it there. dirty is 1 when the line stays dirty at the requester (a
  // ProbeI, for a GetM) and 0 when the holder also writes it back (a ProbeS).
  typedef struct packed {
    agent_t requester;
    id_t id;
    agent_t responder;
    addr_t line;
    line_data_t data;
    logic dirty;
  } fwd_t;

  // cache -> dir: Commit.
  typedef struct packed {
    agent_t requester;
    id_t id;
    addr_t line;
  } commit_t;

  // dir -> cache: CommitAck.
  typedef struct packed {
    agent_t requester;
    id_t id;
    addr_t line;
  } commit_ack_t;

  // dir or cache -> memory: MemRead, MemWrite. data only for MemWrite. A cache
  // sends only MemRead, for an owner bypass fill.
  typedef struct packed {
    mem_op_e op;
    agent_t requester;
    id_t id;
    addr_t line;
    line_data_t data;
  } mem_req_t;

  // memory -> dir or cache: MemData, MemAck. data only for MemData.
  typedef struct packed {
    mem_resp_op_e op;
    agent_t requester;
    id_t id;
    addr_t line;
    line_data_t data;
  } mem_resp_t;

  // ---- Trace driver <-> cache operation channel (not a protocol message) ----
  // size is 1, 2, 4 or 8 for READ/WRITE and the line-aligned byte count for
  // HANDOFF. wdata and rdata hold size bytes, little-endian; higher bytes are 0.
  typedef struct packed {
    logic [SEQ_W-1:0] seq;
    op_e op;
    addr_t addr;
    logic [SIZE_W-1:0] size;
    logic [WORD_W-1:0] wdata;
  } op_req_t;

  typedef struct packed {
    logic [SEQ_W-1:0] seq;
    logic [WORD_W-1:0] rdata;
  } op_done_t;

  // ---- Measurement events (not protocol messages) ----
  // One-cycle pulses, true in the cycle of the accepted handshake or state
  // change they count. dgc_line_counters turns them, and the accepted messages
  // on the directory's channels and the caches' FwdData outputs, into
  // diagnostics_v4 counters. A message
  // carries no cause, so each message and each probe invalidation takes its
  // cause from dir_ev_t.cause in the same cycle.

  // The cause of the active transaction's messages (docs/metrics.md, Traffic),
  // with the C++ model's dgc::Cause values. Split replacement is a victim
  // evicted to make room for a split (dual mode only): a line-table entry, or
  // in the shared pool an entry of either type. The model's fifth cause,
  // software, has no hardware messages.
  typedef enum logic [1:0] {
    CAUSE_COHERENCE = 2'd0,
    CAUSE_CACHE_REPLACEMENT = 2'd1,
    CAUSE_DIRECTORY_REPLACEMENT = 2'd2,
    CAUSE_SPLIT_REPLACEMENT = 2'd3
  } cause_e;
  parameter int CAUSES = 4;

  // The protocol's messages, in the result's traffic_by_opcode order
  // (docs/metrics.md).
  typedef enum logic [4:0] {
    MSG_GET_S = 5'd0,
    MSG_GET_M = 5'd1,
    MSG_UPGRADE = 5'd2,
    MSG_PUT_S = 5'd3,
    MSG_PUT_M = 5'd4,
    MSG_GRANT_S = 5'd5,
    MSG_GRANT_M = 5'd6,
    MSG_RELEASE_ACK = 5'd7,
    MSG_PROBE_S = 5'd8,
    MSG_PROBE_I = 5'd9,
    MSG_PROBE_DATA = 5'd10,
    MSG_PROBE_DONE = 5'd11,
    MSG_FWD_DATA = 5'd12,
    MSG_COMMIT = 5'd13,
    MSG_COMMIT_ACK = 5'd14,
    MSG_MEM_READ = 5'd15,
    MSG_MEM_WRITE = 5'd16,
    MSG_MEM_DATA = 5'd17,
    MSG_MEM_ACK = 5'd18
  } msg_e;
  parameter int MSGS = 19;

  typedef struct packed {
    logic op_read, op_write, op_handoff;           // op_done accepted
    logic read_hit, write_hit, data_miss, perm_miss;  // op_req accepted
    logic downgrade;      // a ProbeS turned an M line into S
    logic inval_probe;    // a ProbeI invalidated a valid line (a forwarded one too)
    addr_t affected_line;  // line changed by the probe, for collateral counts
    logic inval_release;  // a ReleaseAck invalidated the victim
    logic empty_probe;    // a ProbeDone after a scan that matched no valid line
  } cache_ev_t;

  typedef struct packed {
    logic demand_lookup;   // GetS, GetM or Upgrade accepted
    logic release_lookup;  // PutS or PutM accepted
    logic mem_write;       // MemWrite accepted
    logic wb_probe;        // ProbeData accepted; cause from cause
    logic wb_put;          // PutM accepted (cause cache_replacement)
    // Per table; line and region mode drive the pulses of their one table. In
    // dual mode's shared pool each pulse follows its entry's type, so a reused
    // victim pairs one type's eviction with the other type's allocation.
    logic line_allocated;  // invalid slot allocated, or a victim slot reused
    logic line_freed;      // final registered holder released
    logic line_evicted;    // valid victim reused; paired with an allocation
    logic region_allocated;
    logic region_freed;
    logic region_evicted;
    logic split;              // dual: a line entry created by a split, at Commit
    logic presence_transfer;  // dual: a split whose target was present at the owner
    cause_e cause;       // of every message accepted this cycle
    addr_t target_line;  // original demand target, not the unit/probe base
  } dir_ev_t;

endpackage
