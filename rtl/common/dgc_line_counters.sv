// Shared diagnostic counters (docs/metrics.md, diagnostics_v4), counted from
// the shared controllers' measurement events and the messages accepted on the
// directory's channels and on the caches' FwdData outputs, which cross no
// directory port. Names follow the result JSON; the testbench reports
// them through DPI after every record and they must equal the model's.
// Each table counts under its own names, so line and region mode (one table)
// leave the other table's counters 0. The split counters and split_replacement
// members stay 0 outside dual mode. messages_q counts every message by opcode
// and cause; the DPI derives the byte counts and link totals from it.
//
// A message carries no cause. Under global serialization one transaction is
// active, so dir_ev.cause in the same cycle gives the cause of every message
// accepted then, and of a probe's invalidations, which the cache makes before
// its ProbeDone. Not a protocol mechanism: only a measurement pairing. The one
// exception is a cache's owner bypass fill, which has no directory
// transaction: its MemRead and MemData have cause coherence.
module dgc_line_counters
  import dgc_pkg::*;
(
  input logic                   clk_i,
  input logic                   rst_ni,
  input cache_ev_t              cache_ev_i      [AGENTS],
  // A clean victim dropped without a release (clean_eviction: silent).
  input logic      [AGENTS-1:0] silent_evict_i,
  input dir_ev_t                dir_ev_i,
  // The directory's channels, observed for message counts.
  input logic      [AGENTS-1:0] req_valid_i,
  input logic      [AGENTS-1:0] req_ready_i,
  input req_t                   req_i           [AGENTS],
  input logic      [AGENTS-1:0] grant_valid_i,
  input logic      [AGENTS-1:0] grant_ready_i,
  input grant_t                 grant_i         [AGENTS],
  input logic      [AGENTS-1:0] probe_valid_i,
  input logic      [AGENTS-1:0] probe_ready_i,
  input probe_t                 probe_i         [AGENTS],
  input logic      [AGENTS-1:0] presp_valid_i,
  input logic      [AGENTS-1:0] presp_ready_i,
  input presp_t                 presp_i         [AGENTS],
  // Each cache's FwdData output; the message has one type, so no payload.
  input logic      [AGENTS-1:0] fwd_valid_i,
  input logic      [AGENTS-1:0] fwd_ready_i,
  input logic      [AGENTS-1:0] commit_valid_i,
  input logic      [AGENTS-1:0] commit_ready_i,
  input logic      [AGENTS-1:0] cack_valid_i,
  input logic      [AGENTS-1:0] cack_ready_i,
  input logic                   mem_req_valid_i,
  input logic                   mem_req_ready_i,
  input mem_req_t               mem_req_i,
  input logic                   mem_resp_valid_i,
  input logic                   mem_resp_ready_i,
  input mem_resp_t              mem_resp_i,
  // The memory port serves a cache's bypass fill: its request this cycle, or
  // the response it owns.
  input logic                   mem_req_cache_i,
  input logic                   mem_resp_cache_i
);
  typedef struct packed {
    logic [63:0] read_ops;
    logic [63:0] write_ops;
    logic [63:0] handoff_ops;
    logic [63:0] cache_read_hits;
    logic [63:0] cache_write_hits;
    logic [63:0] cache_data_misses;
    logic [63:0] cache_permission_misses;
    logic [63:0] directory_demand_lookups;
    logic [63:0] directory_release_lookups;
    logic [63:0] memory_line_reads;
    logic [63:0] memory_line_writes;
    logic [63:0] downgraded_lines;
    logic [63:0] invalidated_coherence;
    logic [63:0] invalidated_cache_replacement;
    logic [63:0] invalidated_directory_replacement;
    logic [63:0] invalidated_split_replacement;
    logic [63:0] dirty_writeback_coherence;
    logic [63:0] dirty_writeback_cache_replacement;
    logic [63:0] dirty_writeback_directory_replacement;
    logic [63:0] dirty_writeback_split_replacement;
    logic [63:0] false_invalidated_lines;
    logic [63:0] collateral_downgraded_lines;
    logic [63:0] line_directory_evictions;
    logic [63:0] region_directory_evictions;
    logic [63:0] peak_line_entries_live;
    logic [63:0] peak_region_entries_live;
    logic [63:0] split_line_allocations;
    logic [63:0] split_owner_transfers;
    logic [63:0] forwarded_lines;
    logic [63:0] permission_only_grants;
    logic [63:0] silent_evictions;
    logic [63:0] empty_probe_targets;
  } counters_t;

  counters_t cnt_d, cnt_q;
  logic [63:0] messages_d[MSGS][CAUSES], messages_q[MSGS][CAUSES];
  logic mem_req_hs;
  cause_e mem_req_cause, mem_resp_cause;
  assign mem_req_hs = mem_req_valid_i && mem_req_ready_i;
  assign mem_req_cause = mem_req_cache_i ? CAUSE_COHERENCE : dir_ev_i.cause;
  assign mem_resp_cause = mem_resp_cache_i ? CAUSE_COHERENCE : dir_ev_i.cause;
  logic [63:0] line_entries_live_d, line_entries_live_q;
  logic [63:0] region_entries_live_d, region_entries_live_q;

  always_comb begin
    cnt_d = cnt_q;
    // A valid-slot reuse emits allocation and eviction together. Sample peak
    // only after both, so replacement never appears to exceed table capacity.
    line_entries_live_d = line_entries_live_q;
    line_entries_live_d += dir_ev_i.line_allocated;
    line_entries_live_d -= dir_ev_i.line_freed;
    line_entries_live_d -= dir_ev_i.line_evicted;
    region_entries_live_d = region_entries_live_q;
    region_entries_live_d += dir_ev_i.region_allocated;
    region_entries_live_d -= dir_ev_i.region_freed;
    region_entries_live_d -= dir_ev_i.region_evicted;
    cnt_d.line_directory_evictions += dir_ev_i.line_evicted;
    cnt_d.region_directory_evictions += dir_ev_i.region_evicted;
    if (line_entries_live_d > cnt_d.peak_line_entries_live) begin
      cnt_d.peak_line_entries_live = line_entries_live_d;
    end
    if (region_entries_live_d > cnt_d.peak_region_entries_live) begin
      cnt_d.peak_region_entries_live = region_entries_live_d;
    end
    cnt_d.split_line_allocations += dir_ev_i.split;
    cnt_d.split_owner_transfers += dir_ev_i.presence_transfer;
    for (int a = 0; a < AGENTS; a++) begin
      cnt_d.read_ops += cache_ev_i[a].op_read;
      cnt_d.write_ops += cache_ev_i[a].op_write;
      cnt_d.handoff_ops += cache_ev_i[a].op_handoff;
      cnt_d.cache_read_hits += cache_ev_i[a].read_hit;
      cnt_d.cache_write_hits += cache_ev_i[a].write_hit;
      cnt_d.cache_data_misses += cache_ev_i[a].data_miss;
      cnt_d.cache_permission_misses += cache_ev_i[a].perm_miss;
      cnt_d.downgraded_lines += cache_ev_i[a].downgrade;
      cnt_d.invalidated_cache_replacement += cache_ev_i[a].inval_release;
      cnt_d.invalidated_cache_replacement += silent_evict_i[a];
      cnt_d.silent_evictions += silent_evict_i[a];
      cnt_d.empty_probe_targets += cache_ev_i[a].empty_probe;
      cnt_d.forwarded_lines += fwd_valid_i[a] && fwd_ready_i[a];
      // The GrantM that answers an Upgrade carries no data.
      cnt_d.permission_only_grants += grant_valid_i[a] && grant_ready_i[a] &&
                                      grant_i[a].op == GRANT_M && !grant_i[a].has_data;
      // A release sends no probe, so its arm never counts.
      unique case (dir_ev_i.cause)
        CAUSE_COHERENCE: begin
          cnt_d.invalidated_coherence += cache_ev_i[a].inval_probe;
          // Only a coarse region-mode demand probe reaches beyond the demand's
          // line; dual and sectored demand probes have LINE scope.
          if (REGION_MODE && cache_ev_i[a].affected_line != dir_ev_i.target_line) begin
            cnt_d.false_invalidated_lines += cache_ev_i[a].inval_probe;
            cnt_d.collateral_downgraded_lines += cache_ev_i[a].downgrade;
          end
        end
        CAUSE_CACHE_REPLACEMENT: begin
          cnt_d.invalidated_cache_replacement += cache_ev_i[a].inval_probe;
        end
        CAUSE_DIRECTORY_REPLACEMENT: begin
          cnt_d.invalidated_directory_replacement += cache_ev_i[a].inval_probe;
        end
        CAUSE_SPLIT_REPLACEMENT: begin
          cnt_d.invalidated_split_replacement += cache_ev_i[a].inval_probe;
        end
        default: ;
      endcase
    end
    cnt_d.directory_demand_lookups += dir_ev_i.demand_lookup;
    cnt_d.directory_release_lookups += dir_ev_i.release_lookup;
    // At the memory port, so a cache's bypass read counts too.
    cnt_d.memory_line_reads += mem_req_hs && mem_req_i.op == MEM_READ;
    cnt_d.memory_line_writes += dir_ev_i.mem_write;
    cnt_d.dirty_writeback_cache_replacement += dir_ev_i.wb_put;
    unique case (dir_ev_i.cause)
      CAUSE_COHERENCE: cnt_d.dirty_writeback_coherence += dir_ev_i.wb_probe;
      CAUSE_CACHE_REPLACEMENT: cnt_d.dirty_writeback_cache_replacement += dir_ev_i.wb_probe;
      CAUSE_DIRECTORY_REPLACEMENT: begin
        cnt_d.dirty_writeback_directory_replacement += dir_ev_i.wb_probe;
      end
      CAUSE_SPLIT_REPLACEMENT: cnt_d.dirty_writeback_split_replacement += dir_ev_i.wb_probe;
      default: ;
    endcase
  end

  // Messages by opcode and cause, one per accepted handshake.
  always_comb begin
    messages_d = messages_q;
    for (int a = 0; a < AGENTS; a++) begin
      if (req_valid_i[a] && req_ready_i[a]) begin
        unique case (req_i[a].op)
          GET_S: messages_d[MSG_GET_S][dir_ev_i.cause] += 64'd1;
          GET_M: messages_d[MSG_GET_M][dir_ev_i.cause] += 64'd1;
          PUT_S: messages_d[MSG_PUT_S][dir_ev_i.cause] += 64'd1;
          PUT_M: messages_d[MSG_PUT_M][dir_ev_i.cause] += 64'd1;
          UPGRADE: messages_d[MSG_UPGRADE][dir_ev_i.cause] += 64'd1;
          default: ;
        endcase
      end
      if (grant_valid_i[a] && grant_ready_i[a]) begin
        unique case (grant_i[a].op)
          GRANT_S: messages_d[MSG_GRANT_S][dir_ev_i.cause] += 64'd1;
          GRANT_M: messages_d[MSG_GRANT_M][dir_ev_i.cause] += 64'd1;
          RELEASE_ACK: messages_d[MSG_RELEASE_ACK][dir_ev_i.cause] += 64'd1;
          default: ;
        endcase
      end
      if (probe_valid_i[a] && probe_ready_i[a]) begin
        unique case (probe_i[a].op)
          PROBE_S: messages_d[MSG_PROBE_S][dir_ev_i.cause] += 64'd1;
          PROBE_I: messages_d[MSG_PROBE_I][dir_ev_i.cause] += 64'd1;
          default: ;
        endcase
      end
      if (presp_valid_i[a] && presp_ready_i[a]) begin
        unique case (presp_i[a].op)
          PROBE_DATA: messages_d[MSG_PROBE_DATA][dir_ev_i.cause] += 64'd1;
          PROBE_DONE: messages_d[MSG_PROBE_DONE][dir_ev_i.cause] += 64'd1;
          default: ;
        endcase
      end
      // Only a demand's own probe forwards, so the cause is always coherence.
      if (fwd_valid_i[a] && fwd_ready_i[a]) messages_d[MSG_FWD_DATA][dir_ev_i.cause] += 64'd1;
      if (commit_valid_i[a] && commit_ready_i[a]) messages_d[MSG_COMMIT][dir_ev_i.cause] += 64'd1;
      if (cack_valid_i[a] && cack_ready_i[a]) messages_d[MSG_COMMIT_ACK][dir_ev_i.cause] += 64'd1;
    end
    if (mem_req_hs) begin
      unique case (mem_req_i.op)
        MEM_READ: messages_d[MSG_MEM_READ][mem_req_cause] += 64'd1;
        MEM_WRITE: messages_d[MSG_MEM_WRITE][mem_req_cause] += 64'd1;
        default: ;
      endcase
    end
    if (mem_resp_valid_i && mem_resp_ready_i) begin
      unique case (mem_resp_i.op)
        MEM_DATA: messages_d[MSG_MEM_DATA][mem_resp_cause] += 64'd1;
        MEM_ACK: messages_d[MSG_MEM_ACK][mem_resp_cause] += 64'd1;
        default: ;
      endcase
    end
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      cnt_q <= '0;
      for (int m = 0; m < MSGS; m++) begin
        for (int c = 0; c < CAUSES; c++) begin
          messages_q[m][c] <= '0;
        end
      end
      line_entries_live_q <= '0;
      region_entries_live_q <= '0;
    end else begin
      cnt_q <= cnt_d;
      messages_q <= messages_d;
      line_entries_live_q <= line_entries_live_d;
      region_entries_live_q <= region_entries_live_d;
    end
  end

endmodule
