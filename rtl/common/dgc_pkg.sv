// Shared widths, enums and per-channel message structs for the line and region RTL.
// Line size comes from the generated dgc_cfg_pkg, which must be compiled first.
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
  parameter int AGENTS = 2;   // protocol: CPU 0 and accelerator 1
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
    PUT_M = 3'd3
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
  // REGION_MODE means the one directory table and the probe/grant scope are
  // regions. Dual mode leaves it 0: its line table, the unit, and every probe and
  // grant are per line, and a separate region table sits beside the line table.
  parameter bit REGION_MODE = dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_REGION;
  parameter bit DUAL_MODE = dgc_cfg_pkg::CFG_MODE == dgc_cfg_pkg::CFG_MODE_DUAL;
  // A GetS that finds its entry U or absent gets GrantM (clean M, MESI's E state).
  parameter bit READ_GRANT_EXCLUSIVE = dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE;
  parameter longint unsigned UNIT_LINES = REGION_MODE ? dgc_cfg_pkg::CFG_REGION_LINES : 64'd1;
  parameter longint unsigned UNIT_BYTES = dgc_cfg_pkg::CFG_LINE_BYTES * UNIT_LINES;
  parameter longint unsigned DIRECTORY_ENTRIES = REGION_MODE ?
      dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES : dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES;
  parameter scope_e TRACKING_SCOPE = REGION_MODE ? SCOPE_REGION : SCOPE_LINE;

  // Dual mode's region table (E entries, R presence bits each). Outside dual
  // there is no region table; PRESENCE_W stays 1 so the type is never empty.
  parameter longint unsigned REGION_TABLE_ENTRIES =
      DUAL_MODE ? dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES : 64'd0;
  parameter int PRESENCE_W = DUAL_MODE ? int'(dgc_cfg_pkg::CFG_REGION_LINES) : 1;
  // Bit i: the owner holds line i of the region (address order) in M, tracked
  // by no line entry.
  typedef logic [PRESENCE_W-1:0] region_presence_t;

  function automatic addr_t unit_of(addr_t address);
    return address & ~addr_t'(UNIT_BYTES - 64'd1);
  endfunction

  function automatic logic in_scope(addr_t line, addr_t base, scope_e scope);
    return (scope == SCOPE_REGION) ? unit_of(line) == base : line == base;
  endfunction

  // ---- Protocol channels ----
  // Commit and CommitAck each have one message type, so their structs carry
  // no opcode.

  // cache -> dir: GetS, GetM, PutS, PutM. data only for PutM.
  typedef struct packed {
    req_op_e op;
    agent_t requester;
    id_t id;
    addr_t line;
    line_data_t data;
    logic last_line;  // releases: no other valid line of this unit remains
  } req_t;

  // dir -> cache: GrantS, GrantM, ReleaseAck. data only for grants. scope is
  // configured LINE/REGION; line always names the individual target line.
  typedef struct packed {
    grant_op_e op;
    agent_t requester;
    id_t id;
    scope_e scope;
    addr_t line;
    line_data_t data;
  } grant_t;

  // dir -> cache: ProbeS, ProbeI. The target cache is the channel's array index.
  typedef struct packed {
    probe_op_e op;
    agent_t requester;
    id_t id;
    scope_e scope;
    addr_t base;
  } probe_t;

  // cache -> dir: ProbeData, ProbeDone. addr is the dirty line for ProbeData
  // and the probe base for ProbeDone; data only for ProbeData.
  typedef struct packed {
    presp_op_e op;
    agent_t requester;
    id_t id;
    agent_t responder;
    scope_e scope;
    addr_t addr;
    line_data_t data;
  } presp_t;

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

  // dir -> memory: MemRead, MemWrite. data only for MemWrite.
  typedef struct packed {
    mem_op_e op;
    agent_t requester;
    id_t id;
    addr_t line;
    line_data_t data;
  } mem_req_t;

  // memory -> dir: MemData, MemAck. data only for MemData.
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
  // change they count. dgc_line_counters turns them into diagnostics_v3
  // counters. A probe carries no cause, so a cache's probe
  // invalidation takes its cause from dir_ev_t.cause in the same cycle.

  // Why the directory is probing. Split replacement is a line-table victim
  // evicted to make room for a split (dual mode only).
  typedef enum logic [1:0] {
    CAUSE_COHERENCE = 2'd0,
    CAUSE_DIRECTORY_REPLACEMENT = 2'd1,
    CAUSE_SPLIT_REPLACEMENT = 2'd2
  } cause_e;

  typedef struct packed {
    logic op_read, op_write, op_handoff;           // op_done accepted
    logic read_hit, write_hit, data_miss, perm_miss;  // op_req accepted
    logic downgrade;      // a ProbeS turned an M line into S
    logic inval_probe;    // a ProbeI invalidated a valid line
    addr_t affected_line;  // line changed by the probe, for collateral counts
    logic inval_release;  // a ReleaseAck invalidated the victim
  } cache_ev_t;

  typedef struct packed {
    logic demand_lookup;   // GetS or GetM accepted
    logic release_lookup;  // PutS or PutM accepted
    logic mem_read;        // MemRead accepted
    logic mem_write;       // MemWrite accepted
    logic wb_probe;        // ProbeData accepted; cause from cause
    logic wb_put;          // PutM accepted (cause cache_replacement)
    // Per table; line and region mode drive the pulses of their one table.
    logic line_allocated;  // invalid slot allocated, or a victim slot reused
    logic line_freed;      // final registered holder released
    logic line_evicted;    // valid victim reused; paired with line_allocated
    logic region_allocated;
    logic region_freed;
    logic region_evicted;
    logic split;              // dual: a line entry created by a split, at Commit
    logic presence_transfer;  // dual: a split whose target was present at the owner
    // Probes remove a replaced entry; otherwise they serve the demand.
    cause_e cause;
    addr_t target_line;  // original demand target, not the unit/probe base
  } dir_ev_t;

endpackage
