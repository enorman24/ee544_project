// Line/region/dual DUT: the directory, AGENTS private caches and the counters,
// which also observe the directory's channels and the caches' FwdData outputs.
// FwdData goes from cache to cache: each cache's output is routed to the cache
// its requester field names. One transaction is active and only its one M
// holder can forward, so at most one output is valid and a mux suffices.
// Memory is outside, behind mem_req/mem_resp, and each cache takes trace
// operations on op_req and answers on op_done. With the owner bypass a cache
// also reads memory itself; the directory and the caches share the one memory
// port (see "Memory" below). Each cache has its role's size
// (cache_lines_of). In dual mode the cache is the line-mode cache: every probe
// and grant is LINE scope. With sectored region entries every grant and demand
// probe is LINE scope too; only a replacement probe covers the region.
module dgc_line_top
  import dgc_pkg::*;
#(
  parameter bit SramTables = 1'b0  // dgc_line_dir's tables in one-port memories
) (
  input  logic                   clk_i,
  input  logic                   rst_ni,
  input  logic      [AGENTS-1:0] op_req_valid_i,
  output logic      [AGENTS-1:0] op_req_ready_o,
  input  op_req_t                op_req_i        [AGENTS],
  output logic      [AGENTS-1:0] op_done_valid_o,
  input  logic      [AGENTS-1:0] op_done_ready_i,
  output op_done_t               op_done_o       [AGENTS],
  output logic                   mem_req_valid_o,
  input  logic                   mem_req_ready_i,
  output mem_req_t               mem_req_o,
  input  logic                   mem_resp_valid_i,
  output logic                   mem_resp_ready_o,
  input  mem_resp_t              mem_resp_i
);
`ifndef SYNTHESIS
  initial begin
    if (dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_LINE &&
        dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_REGION &&
        dgc_cfg_pkg::CFG_MODE != dgc_cfg_pkg::CFG_MODE_DUAL) begin
      $fatal(1, "dgc_line_top implements line, region and dual modes; the config says %s",
             dgc_cfg_pkg::CFG_MODE.name());
    end
  end
`endif

  // dgc_pkg and the controllers narrow 64-bit config values to int. A value
  // that doesn't fit would silently shrink a width (for example line_bytes
  // 2^30 makes DATA_W 0), so stop at elaboration instead.
  if (64'(LINE_BYTES) != dgc_cfg_pkg::CFG_LINE_BYTES ||
      64'(DATA_W) != 64'(8) * dgc_cfg_pkg::CFG_LINE_BYTES ||
      MAX_CACHE_LINES > 64'(32'h7FFF_FFFF) ||
      DIRECTORY_ENTRIES > 64'(32'h7FFF_FFFF) ||
      REGION_TABLE_ENTRIES > 64'(32'h7FFF_FFFF) ||
      BYPASS_ENTRIES > 64'(32'h7FFF_FFFF)) begin : g_width_check
    $fatal(1, "config line_bytes or a slot count is too large for the RTL widths");
  end
  // The configuration allows 2 to 16 agents; the DPI also passes agent masks as
  // a 32-bit unsigned int.
  if (AGENTS < 2 || AGENTS > 16) begin : g_agent_check
    $fatal(1, "config agent_count %0d is outside the RTL's 2 to 16", dgc_cfg_pkg::CFG_AGENT_COUNT);
  end

  logic [AGENTS-1:0] req_valid, req_ready, grant_valid, grant_ready, probe_valid, probe_ready;
  logic [AGENTS-1:0] presp_valid, presp_ready, commit_valid, commit_ready, cack_valid, cack_ready;
  req_t req[AGENTS];
  grant_t grant[AGENTS];
  probe_t probe[AGENTS];
  presp_t presp[AGENTS];
  commit_t commit[AGENTS];
  commit_ack_t cack[AGENTS];
  cache_ev_t cache_ev[AGENTS];
  logic [AGENTS-1:0] silent_evict;
  dir_ev_t dir_ev;

  // fwd: each cache's FwdData output (holder side). fwd_in: each cache's
  // FwdData input (requester side). A holder's ready is its requester's.
  // Comparing the requester field with each agent, instead of indexing by it,
  // keeps an unused agent ID (a count that is not a power of two) from reading
  // out of range.
  logic [AGENTS-1:0] fwd_valid, fwd_ready, fwd_in_valid, fwd_in_ready;
  fwd_t fwd[AGENTS];
  fwd_t fwd_in[AGENTS];
  always_comb begin
    fwd_ready = '0;
    fwd_in_valid = '0;
    for (int a = 0; a < AGENTS; a++) begin
      fwd_in[a] = '0;
    end
    for (int h = 0; h < AGENTS; h++) begin
      for (int a = 0; a < AGENTS; a++) begin
        if (fwd[h].requester == agent_t'(a)) begin
          fwd_ready[h] = fwd_in_ready[a];
          if (fwd_valid[h]) begin
            fwd_in_valid[a] = 1'b1;
            fwd_in[a] = fwd[h];
          end
        end
      end
    end
  end

  // Memory. The directory's requests and each cache's bypass reads share the
  // one port, by fixed priority: the directory, then the caches by agent ID.
  // Under global serialization it never chooses: the directory is idle for a
  // whole fill (any victim's release ended at its ReleaseAck), and while it is
  // active only its requester has an operation, which waits on it. Memory
  // serves one operation at a time, so the winner of the last request
  // handshake, held in mem_owner_q, owns the response. Concurrency would need a
  // fair arbiter and a source tag echoed by memory instead.
  // Requester r is bit 0 for the directory and bit a + 1 for cache a.
  logic dir_mem_req_valid, dir_mem_req_ready, dir_mem_resp_valid, dir_mem_resp_ready;
  mem_req_t dir_mem_req;
  logic [AGENTS-1:0] cache_mem_req_valid, cache_mem_req_ready;
  logic [AGENTS-1:0] cache_mem_resp_valid, cache_mem_resp_ready;
  mem_req_t cache_mem_req[AGENTS];
  logic [AGENTS:0] mem_select;  // the requester the port serves this cycle, one-hot or none
  logic [AGENTS:0] mem_owner_d, mem_owner_q;
  always_comb begin
    mem_select = '0;
    mem_req_o = '0;
    if (dir_mem_req_valid) begin
      mem_select[0] = 1'b1;
      mem_req_o = dir_mem_req;
    end else begin
      for (int a = 0; a < AGENTS; a++) begin
        if (cache_mem_req_valid[a] && mem_select == '0) begin
          mem_select[a+1] = 1'b1;
          mem_req_o = cache_mem_req[a];
        end
      end
    end
    mem_req_valid_o = mem_select != '0;
    dir_mem_req_ready = mem_req_ready_i && mem_select[0];
    for (int a = 0; a < AGENTS; a++) begin
      cache_mem_req_ready[a] = mem_req_ready_i && mem_select[a+1];
    end
    mem_owner_d = (mem_req_valid_o && mem_req_ready_i) ? mem_select : mem_owner_q;
    dir_mem_resp_valid = mem_resp_valid_i && mem_owner_q[0];
    mem_resp_ready_o = mem_owner_q[0] && dir_mem_resp_ready;
    for (int a = 0; a < AGENTS; a++) begin
      cache_mem_resp_valid[a] = mem_resp_valid_i && mem_owner_q[a+1];
      mem_resp_ready_o |= mem_owner_q[a+1] && cache_mem_resp_ready[a];
    end
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      mem_owner_q <= '0;
    end else begin
      mem_owner_q <= mem_owner_d;
    end
  end

  dgc_line_dir #(
    .SramTables(SramTables)
  ) u_dir (
    .clk_i,
    .rst_ni,
    .req_valid_i     (req_valid),
    .req_ready_o     (req_ready),
    .req_i           (req),
    .grant_valid_o   (grant_valid),
    .grant_ready_i   (grant_ready),
    .grant_o         (grant),
    .probe_valid_o   (probe_valid),
    .probe_ready_i   (probe_ready),
    .probe_o         (probe),
    .presp_valid_i   (presp_valid),
    .presp_ready_o   (presp_ready),
    .presp_i         (presp),
    .commit_valid_i  (commit_valid),
    .commit_ready_o  (commit_ready),
    .commit_i        (commit),
    .cack_valid_o    (cack_valid),
    .cack_ready_i    (cack_ready),
    .cack_o          (cack),
    .mem_req_valid_o (dir_mem_req_valid),
    .mem_req_ready_i (dir_mem_req_ready),
    .mem_req_o       (dir_mem_req),
    .mem_resp_valid_i(dir_mem_resp_valid),
    .mem_resp_ready_o(dir_mem_resp_ready),
    .mem_resp_i,
    .ev_o            (dir_ev)
  );

  for (genvar a = 0; a < AGENTS; a++) begin : g_cache
    dgc_line_cache #(
      .AgentId (a),
      .NumSlots(int'(cache_lines_of(a)))
    ) u_cache (
      .clk_i,
      .rst_ni,
      .op_req_valid_i  (op_req_valid_i[a]),
      .op_req_ready_o  (op_req_ready_o[a]),
      .op_req_i        (op_req_i[a]),
      .op_done_valid_o (op_done_valid_o[a]),
      .op_done_ready_i (op_done_ready_i[a]),
      .op_done_o       (op_done_o[a]),
      .req_valid_o     (req_valid[a]),
      .req_ready_i     (req_ready[a]),
      .req_o           (req[a]),
      .grant_valid_i   (grant_valid[a]),
      .grant_ready_o   (grant_ready[a]),
      .grant_i         (grant[a]),
      .probe_valid_i   (probe_valid[a]),
      .probe_ready_o   (probe_ready[a]),
      .probe_i         (probe[a]),
      .presp_valid_o   (presp_valid[a]),
      .presp_ready_i   (presp_ready[a]),
      .presp_o         (presp[a]),
      .fwd_valid_o     (fwd_valid[a]),
      .fwd_ready_i     (fwd_ready[a]),
      .fwd_o           (fwd[a]),
      .fwd_in_valid_i  (fwd_in_valid[a]),
      .fwd_in_ready_o  (fwd_in_ready[a]),
      .fwd_in_i        (fwd_in[a]),
      .commit_valid_o  (commit_valid[a]),
      .commit_ready_i  (commit_ready[a]),
      .commit_o        (commit[a]),
      .cack_valid_i    (cack_valid[a]),
      .cack_ready_o    (cack_ready[a]),
      .cack_i          (cack[a]),
      .mem_req_valid_o (cache_mem_req_valid[a]),
      .mem_req_ready_i (cache_mem_req_ready[a]),
      .mem_req_o       (cache_mem_req[a]),
      .mem_resp_valid_i(cache_mem_resp_valid[a]),
      .mem_resp_ready_o(cache_mem_resp_ready[a]),
      .mem_resp_i,
      .ev_o            (cache_ev[a]),
      .silent_evict_o  (silent_evict[a])
    );
  end

  dgc_line_counters u_cnt (
    .clk_i,
    .rst_ni,
    .cache_ev_i      (cache_ev),
    .silent_evict_i  (silent_evict),
    .dir_ev_i        (dir_ev),
    .req_valid_i     (req_valid),
    .req_ready_i     (req_ready),
    .req_i           (req),
    .grant_valid_i   (grant_valid),
    .grant_ready_i   (grant_ready),
    .grant_i         (grant),
    .probe_valid_i   (probe_valid),
    .probe_ready_i   (probe_ready),
    .probe_i         (probe),
    .presp_valid_i   (presp_valid),
    .presp_ready_i   (presp_ready),
    .presp_i         (presp),
    .fwd_valid_i     (fwd_valid),
    .fwd_ready_i     (fwd_ready),
    .commit_valid_i  (commit_valid),
    .commit_ready_i  (commit_ready),
    .cack_valid_i    (cack_valid),
    .cack_ready_i    (cack_ready),
    .mem_req_valid_i (mem_req_valid_o),
    .mem_req_ready_i,
    .mem_req_i       (mem_req_o),
    .mem_resp_valid_i,
    .mem_resp_ready_i(mem_resp_ready_o),
    .mem_resp_i,
    .mem_req_cache_i (mem_select[AGENTS:1] != '0),
    .mem_resp_cache_i(mem_owner_q[AGENTS:1] != '0)
  );

`ifndef SYNTHESIS
  // Bit a: cache a's bypass MemRead is accepted and its MemData not yet.
  logic [AGENTS-1:0] fill_pend_q;
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      fill_pend_q <= '0;
    end else begin
      fill_pend_q <= (fill_pend_q | (cache_mem_req_valid & cache_mem_req_ready)) &
                     ~(cache_mem_resp_valid & cache_mem_resp_ready);
    end
  end
  // verilog_format: off (the formatter breaks multi-line assertions badly)
  // A fill waits only on memory (no deadlock) because the directory is idle
  // throughout: the victim's release ended at ReleaseAck, and under global
  // serialization no other agent has an operation.
  DirIdleDuringFill_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      fill_pend_q != '0 |-> req_valid == '0 && !u_dir.tx_q.valid)
    else $fatal(1, "caches %b filling while requests %b or a directory transaction %0d",
                $sampled(fill_pend_q), $sampled(req_valid), $sampled(u_dir.tx_q.valid));
  // The region buffer invariant (protocol "Region buffer"): whenever the
  // directory is idle, each valid tag's region has an entry, found here by its
  // own set arithmetic, that registers the agent, in M for an M tag. It holds
  // only between transactions: a tag installs at the grant, but the entry is
  // published at Commit. One assertion per agent, so DGC_NO_SLOT_SVA keeps it.
  if (REGION_BUFFER) begin : g_buffer_check
    localparam int DirSets = int'(DIRECTORY_ENTRIES) / DIRECTORY_WAYS;
    for (genvar a = 0; a < AGENTS; a++) begin : g_agent
      logic tags_registered;
      addr_t unregistered_base;
      always_comb begin
        tags_registered = 1'b1;
        unregistered_base = '0;
        for (int s = 0; s < int'(BYPASS_ENTRIES); s++) begin
          if (g_cache[a].u_cache.bypass_valid_q[s]) begin
            addr_t base;
            logic registered;
            base = g_cache[a].u_cache.bypass_base_q[s];
            registered = 1'b0;
            for (int w = 0; w < DIRECTORY_WAYS; w++) begin
              int e;
              e = int'((base / REGION_BYTES) % addr_t'(DirSets)) * DIRECTORY_WAYS + w;
              if (u_dir.dir_valid_q[e] && u_dir.dir_tag_q[e] == base && u_dir.dir_mask_q[e][a] &&
                  (!g_cache[a].u_cache.bypass_m_q[s] || u_dir.dir_state_q[e] == DIR_M)) begin
                registered = 1'b1;
              end
            end
            if (!registered) begin
              tags_registered = 1'b0;
              unregistered_base = base;
            end
          end
        end
      end
      BufferInvariant_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
          !u_dir.tx_q.valid |-> tags_registered)
        else $fatal(1, "cache %0d holds region buffer tag 0x%h, not registered at its permission",
                    a, $sampled(unregistered_base));
    end
  end
  // The route above is a mux, not an arbiter: it relies on one forwarder.
  OneForward_A: assert property (@(posedge clk_i) disable iff (!rst_ni) $onehot0(fwd_valid))
    else $fatal(1, "two caches send FwdData at once: %b", $sampled(fwd_valid));
  for (genvar h = 0; h < AGENTS; h++) begin : g_fwd_check
    ForwardToOther_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
        fwd_valid[h] |-> fwd[h].requester != agent_t'(h) && int'(fwd[h].requester) < AGENTS)
      else $fatal(1, "cache %0d sends FwdData to cache %0d", h, $sampled(fwd[h].requester));
  end
  // The memory arbiter never chooses under global serialization.
  OneMemRequester_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      $onehot0({cache_mem_req_valid, dir_mem_req_valid}))
    else $fatal(1, "directory %0d and caches %b request memory at once",
                $sampled(dir_mem_req_valid), $sampled(cache_mem_req_valid));
  // verilog_format: on
`endif

endmodule
