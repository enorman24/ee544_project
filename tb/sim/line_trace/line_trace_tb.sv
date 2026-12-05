// Line/region/dual RTL end to end against the C++ model. The trace is any hardware-mode
// trace (default: the producer/consumer test trace); see tb/sim/README.md.
//
// - Time 0: dgc_open parses +config= and +trace= with the model's parsers, and
//   every config field must equal the compiled dgc_cfg_pkg.
// - Global serial loop: record i goes to its agent's cache on op_req; after
//   op_done the testbench checks that no work is pending, reports every cache slot, pointer,
//   directory entry, owner bypass tag, recently-split filter bit and counter through DPI,
//   then dgc_complete(i, rdata) compares them and the read data with the model after record i. The
//   memory reports each MemWrite as it happens (dgc_tb_mem), and the testbench
//   each accepted probe and FwdData.
// - A per-record watchdog. Each record's issue and completion edges go to
//   dgc_cycles; after the last record, dgc_finish writes result.json (backend
//   rtl, with the measured latency) and the testbench prints the PASS token.
// SVA (tb/assertions) is bound into the RTL; every assertion failure is $fatal.
//
// Exception to the lowRISC DV guide: the module is <test>_tb, not tb, because
// vcs.mk selects one independent top per test. The guide's naming serves shared
// UVM sources, which this project doesn't have.
module line_trace_tb;
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;

  localparam int DirEntries = int'(DIRECTORY_ENTRIES);
  // clean_eviction: silent makes registration covering instead of exact.
  localparam bit Silent = dgc_cfg_pkg::CFG_CLEAN_EVICTION_SILENT;
  // The shared pool's sets and region size, for its registration check.
  localparam int PoolSets = DirEntries / DIRECTORY_WAYS;
  localparam longint unsigned PoolRegionBytes =
      dgc_cfg_pkg::CFG_LINE_BYTES * dgc_cfg_pkg::CFG_REGION_LINES;
  // Fairness bound: memory ready stalls and op_done ready stalls last at most
  // FairnessBound-1 cycles, and memory responds within FairnessBound cycles of
  // acceptance.
  localparam int FairnessBound = 8;
  // A probe processes at most K=min(largest cache, unit lines) matches. Budget
  // P=2*AGENTS probes for replacement plus demand, M=2+P*K memory operations
  // for dirty release, target read and every match dirty. Dual mode adds a
  // region replacement: one ProbeI per present line, at most min(R, largest cache)
  // because the owner holds each (K is 1 there), or R under silent, where
  // a presence bit may be stale. Each memory service
  // costs at most 2*F+8 cycles; 2*K+4 covers scan/data and setup/done per probe.
  // The remaining 64 covers release/grant/commit and completion backpressure.
  // With forwarding, each probe target may add its FwdData state and handshake.
  localparam longint unsigned ProbeLines = (MAX_CACHE_LINES < UNIT_LINES) ?
      MAX_CACHE_LINES : UNIT_LINES;
  localparam longint unsigned RegionProbes = !DUAL_MODE ? 64'd0 :
      (!Silent && MAX_CACHE_LINES < 64'(PRESENCE_W)) ? MAX_CACHE_LINES : 64'(PRESENCE_W);
  localparam longint unsigned ProbeCount = 64'd2 * AGENTS + RegionProbes;
  localparam longint unsigned MemoryOps = 64'd2 + ProbeCount * ProbeLines;
  localparam longint unsigned ForwardCycles = DIRTY_TRANSFER_FORWARD ? 64'd2 * ProbeCount : 64'd0;
  // SRAM tables (DGC_SRAM_TABLES, tb/sim/vcs.mk SIM_TABLES) add per directory
  // transaction at most 2 lookup reads, 1 merge read and 3 writebacks; a record
  // has at most two, the victim's release and the demand: 12 cycles, so 16.
`ifdef DGC_SRAM_TABLES
  localparam bit SramTables = 1'b1;
  localparam longint unsigned SramCycles = 64'd16;
`else
  localparam bit SramTables = 1'b0;
  localparam longint unsigned SramCycles = 64'd0;
`endif
  localparam longint unsigned Watchdog = MemoryOps * (64'd2 * FairnessBound + 64'd8) +
      ProbeCount * (64'd2 * ProbeLines + 64'd4) + ForwardCycles + 64'd64 + SramCycles;

  logic clk = 1'b0;
  logic rst_n = 1'b0;
  always #5 clk = ~clk;

  logic [AGENTS-1:0] op_req_valid = '0;
  logic [AGENTS-1:0] op_req_ready;
  op_req_t op_req[AGENTS];
  logic [AGENTS-1:0] op_done_valid;
  logic [AGENTS-1:0] op_done_ready;
  op_done_t op_done[AGENTS];
  logic mem_req_valid, mem_req_ready, mem_resp_valid, mem_resp_ready, mem_idle;
  mem_req_t mem_req;
  mem_resp_t mem_resp;

  dgc_line_top #(
    .SramTables(SramTables)
  ) dut (
    .clk_i           (clk),
    .rst_ni          (rst_n),
    .op_req_valid_i  (op_req_valid),
    .op_req_ready_o  (op_req_ready),
    .op_req_i        (op_req),
    .op_done_valid_o (op_done_valid),
    .op_done_ready_i (op_done_ready),
    .op_done_o       (op_done),
    .mem_req_valid_o (mem_req_valid),
    .mem_req_ready_i (mem_req_ready),
    .mem_req_o       (mem_req),
    .mem_resp_valid_i(mem_resp_valid),
    .mem_resp_ready_o(mem_resp_ready),
    .mem_resp_i      (mem_resp)
  );

  dgc_tb_mem #(
    .FairnessBound(FairnessBound)
  ) u_mem (
    .clk_i           (clk),
    .rst_ni          (rst_n),
    .mem_req_valid_i (mem_req_valid),
    .mem_req_ready_o (mem_req_ready),
    .mem_req_i       (mem_req),
    .mem_resp_valid_o(mem_resp_valid),
    .mem_resp_ready_i(mem_resp_ready),
    .mem_resp_o      (mem_resp),
    .idle_o          (mem_idle)
  );

  // ---- op_done backpressure: ready low 0..FairnessBound-1 cycles after each op_done ----
  for (genvar a = 0; a < AGENTS; a++) begin : g_done
    int unsigned stall;
    assign op_done_ready[a] = stall == 0;
    // Reset is sampled at the clock, as in dgc_tb_mem, to keep each seed's timing.
    always @(posedge clk) begin
      if (!rst_n) begin
        stall <= $urandom_range(FairnessBound - 1, 0);
      end else if (op_done_valid[a] && op_done_ready[a]) begin
        stall <= $urandom_range(FairnessBound - 1, 0);
      end else if (stall != 0) begin
        stall <= stall - 1;
      end
    end
  end

  function automatic void must(int rc);
    if (rc != 0) begin
      $fatal(1, "%s", c_dpi_dgc_last_error());
    end
  endfunction

  // ---- State reporting ----
  // One set's replacement state in the DPI's words: the round_robin pointer, or
  // the tree_plru node bits 32 per word (see dgc_cache_replacement). The tree is
  // zero-extended to the widest table's, and the high words are zero.
  typedef enum int unsigned {
    TableCache,
    TableDirectory,
    TableRegion,
    TableBypass
  } table_e;
  localparam int PlruWords = (PLRU_NODES + 1 + 31) / 32;
  localparam int SplitFilterWords = (SPLIT_FILTER_BITS + 31) / 32;

  function automatic void report_replacement(table_e table_kind, int unsigned agent,
                                             int unsigned set, logic [31:0] next_way,
                                             plru_tree_t tree, int ways);
    bit [32*PlruWords-1:0] bits;
    int words;
    if ($isunknown({next_way, tree})) begin
      $fatal(1, "%s (agent %0d) set %0d replacement state holds X/Z", table_kind.name(), agent,
             set);
    end
    bits = tree;
    words = TREE_PLRU ? (ways + 31) / 32 : 1;
    for (int w = 0; w < words; w++) begin
      int unsigned word_bits;
      word_bits = TREE_PLRU ? bits[32*w+:32] : next_way;
      unique case (table_kind)
        TableCache: must(c_dpi_dgc_cache_replacement(agent, set, w, word_bits));
        TableDirectory: must(c_dpi_dgc_dir_replacement(set, w, word_bits));
        TableRegion: must(c_dpi_dgc_region_replacement(set, w, word_bits));
        default: must(c_dpi_dgc_bypass_replacement(agent, set, w, word_bits));
      endcase
    end
  endfunction

  // Each cache sits in a generate scope, so a procedural loop over agents
  // can't index it; one block per agent reports on report_go instead.
  logic report_go = 1'b0;
  bit report_done[AGENTS];
  // In the pool with the non-inclusive filter, each agent's hidden copies per
  // counter, counted by its block for report_state.
  int unsigned pool_hidden[AGENTS][HIDDEN_BUCKETS];

  for (genvar a = 0; a < AGENTS; a++) begin : g_report
    localparam int CacheSlots = int'(cache_lines_of(a));
    localparam int CacheSets = CacheSlots / CACHE_WAYS;
    localparam int BypassSlots = int'(BYPASS_ENTRIES);

    // This cache holds line in a valid slot of the line's set.
    function automatic bit holds(addr_t line);
      for (int w = 0; w < CACHE_WAYS; w++) begin
        int c;
        c = int'((line / LINE_BYTES) % CacheSets) * CACHE_WAYS + w;
        if (dut.g_cache[a].u_cache.state_q[c] != CACHE_I && dut.g_cache[a].u_cache.tag_q[c] == line)
        begin
          return 1'b1;
        end
      end
      return 1'b0;
    endfunction

    always @(posedge report_go) begin
      if (dut.g_cache[a].u_cache.demand_state_q != dut.g_cache[a].u_cache.StDemIdle ||
          dut.g_cache[a].u_cache.probe_state_q != dut.g_cache[a].u_cache.StPrbIdle ||
          dut.g_cache[a].u_cache.u_sva.probe_active_q ||
          dut.g_cache[a].u_cache.u_sva.out_req_q || dut.g_cache[a].u_cache.u_sva.op_active_q ||
          dut.g_cache[a].u_cache.u_sva.answered_q || dut.g_cache[a].u_cache.u_sva.fwd_sent_q ||
          dut.g_cache[a].u_cache.u_sva.fwd_data_sent_q || dut.g_cache[a].u_cache.u_sva.mem_pend_q)
      begin
        $fatal(1, "cache %0d: controller or checker still active at completion", a);
      end
      for (int s = 0; s < CacheSlots; s++) begin
        if ($isunknown(
                {
                  dut.g_cache[a].u_cache.state_q[s],
                  dut.g_cache[a].u_cache.dirty_q[s],
                  dut.g_cache[a].u_cache.tag_q[s],
                  dut.g_cache[a].u_cache.data_q[s]
                }
            )) begin
          $fatal(1, "cache %0d slot %0d holds X/Z", a, s);
        end
        must(c_dpi_dgc_cache_slot(
             a,
             s,
             dut.g_cache[a].u_cache.state_q[s],
             dut.g_cache[a].u_cache.dirty_q[s],
             dut.g_cache[a].u_cache.tag_q[s],
             dut.g_cache[a].u_cache.data_q[s],
             LINE_BYTES
             ));
      end
      for (int s = 0; s < CacheSets; s++) begin
        report_replacement(TableCache, a, s, dut.g_cache[a].u_cache.next_way_q[s],
                           dut.g_cache[a].u_cache.plru_q[s], CACHE_WAYS);
      end
      // The owner bypass or region buffer table, which the DPI requires exactly
      // when one is on.
      for (int s = 0; s < BypassSlots && BYPASS_TABLE; s++) begin
        if ($isunknown(
                {
                  dut.g_cache[a].u_cache.bypass_valid_q[s],
                  dut.g_cache[a].u_cache.bypass_base_q[s],
                  dut.g_cache[a].u_cache.bypass_m_q[s]
                }
            )) begin
          $fatal(1, "cache %0d bypass slot %0d holds X/Z", a, s);
        end
        must(c_dpi_dgc_bypass_tag(
             a,
             s,
             dut.g_cache[a].u_cache.bypass_valid_q[s],
             dut.g_cache[a].u_cache.bypass_base_q[s],
             dut.g_cache[a].u_cache.bypass_m_q[s]
             ));
      end
      for (int s = 0; s < BypassSlots / BYPASS_WAYS && BYPASS_TABLE; s++) begin
        report_replacement(TableBypass, a, s, dut.g_cache[a].u_cache.bypass_next_way_q[s],
                           dut.g_cache[a].u_cache.bypass_plru_q[s], BYPASS_WAYS);
      end
      // Sectored entries: dgc_dir_entry compares only valid and base (the
      // model's snapshot keeps their state U and mask {}), so the per-line bits
      // are checked here. Under clean_eviction: notify registration is exact:
      // this cache is in a line's mask exactly when it holds the line, and is
      // that line's M owner exactly when it holds it in M. The model's
      // invariants say the same of its caches, which the DPI compares with
      // these, so the bits equal the model's. Under silent registration is only
      // covering: a held line must be registered, with the M bit exactly when
      // held in M, but a registered cache may hold nothing, so the bits are
      // not pinned to the model's.
      if (SECTORED) begin
        for (int s = 0; s < DirEntries; s++) begin
          for (int l = 0; l < SECTOR_LINES; l++) begin
            addr_t line;
            cache_state_e held;
            logic registered, owner;
            line = dut.u_dir.tbl_dir_tag[s] + (addr_t'(l) << OFFSET_W);
            held = CACHE_I;
            for (int w = 0; w < CACHE_WAYS; w++) begin
              int c;
              c = int'((line >> OFFSET_W) % addr_t'(CacheSets)) * CACHE_WAYS + w;
              if (dut.u_dir.tbl_dir_valid[s] && dut.g_cache[a].u_cache.state_q[c] != CACHE_I &&
                  dut.g_cache[a].u_cache.tag_q[c] == line) begin
                held = dut.g_cache[a].u_cache.state_q[c];
              end
            end
            registered = dut.u_dir.tbl_dir_line_mask[s][l][a];
            owner = registered && dut.u_dir.tbl_dir_line_m[s][l];
            if ((!Silent || held != CACHE_I) &&
                (registered != (held != CACHE_I) || owner != (held == CACHE_M))) begin
              $fatal(1, "cache %0d holds 0x%h in %s; slot %0d line %0d mask bit %0d M %0d", a,
                     line, held.name(), s, l, registered, dut.u_dir.tbl_dir_line_m[s][l]);
            end
          end
        end
        // Every line this cache holds has its region's entry (the loop above
        // then requires this cache in that line's mask).
        for (int c = 0; c < CacheSlots; c++) begin
          if (dut.g_cache[a].u_cache.state_q[c] != CACHE_I) begin
            addr_t region;
            bit tracked;
            region = unit_of(dut.g_cache[a].u_cache.tag_q[c]);
            tracked = 1'b0;
            for (int w = 0; w < DIRECTORY_WAYS; w++) begin
              int e;
              e = int'((region / UNIT_BYTES) % (DirEntries / DIRECTORY_WAYS)) * DIRECTORY_WAYS + w;
              if (dut.u_dir.tbl_dir_valid[e] && dut.u_dir.tbl_dir_tag[e] == region) begin
                tracked = 1'b1;
              end
            end
            if (!tracked) begin
              $fatal(1, "cache %0d slot %0d holds 0x%h, whose region has no directory entry", a, c,
                     dut.g_cache[a].u_cache.tag_q[c]);
            end
          end
        end
      end
      // Shared pool (protocol "Variant invariants"). A slot's two views decode
      // one stored type bit, so they cannot both be valid; the directory's
      // PoolOneType_A checks that a slot is never given both types (slot SVA
      // builds only). Every line this cache holds is registered exactly once,
      // by a line entry naming this cache or by a region entry it owns with the
      // line's bit set, whatever the copy's state (S or M under lazy merge, which
      // moves a registration from one to the other). With the owner bypass a
      // held line that no line entry tracks may instead be unseen: in a region
      // the cache owns, granted or revoked, with its bit clear. Under notify
      // and no bypass registration is exact, so every such registration is
      // also a line this cache holds; under silent it may name a line dropped
      // silently, and with the bypass a split's line entry may name an owner
      // that holds nothing. With the non-inclusive filter a held line may
      // instead be a hidden copy, registered nowhere: no line entry and no set
      // bit for it in any region entry, and clean S. Its counter's sum is
      // checked in report_state. The sets are computed here, not with the
      // directory's functions.
      if (DUAL_POOL) begin
        for (int b = 0; b < HIDDEN_BUCKETS; b++) begin
          pool_hidden[a][b] = 0;
        end
        for (int c = 0; c < CacheSlots; c++) begin
          if (dut.g_cache[a].u_cache.state_q[c] != CACHE_I) begin
            addr_t line, region;
            int registrations;
            bit tracked, bit_set;
            line = dut.g_cache[a].u_cache.tag_q[c];
            region = line - line % addr_t'(PoolRegionBytes);
            registrations = 0;
            tracked = 1'b0;
            bit_set = 1'b0;
            for (int w = 0; w < DIRECTORY_WAYS; w++) begin
              int e;
              e = int'((line / LINE_BYTES) % PoolSets) * DIRECTORY_WAYS + w;
              if (dut.u_dir.tbl_dir_valid[e] && dut.u_dir.tbl_dir_tag[e] == line) begin
                tracked = 1'b1;
                if (dut.u_dir.tbl_dir_mask[e][a]) begin
                  registrations++;
                end
              end
            end
            for (int w = 0; w < DIRECTORY_WAYS; w++) begin
              int r;
              r = int'((region / PoolRegionBytes) % PoolSets) * DIRECTORY_WAYS + w;
              if (dut.u_dir.tbl_region_valid[r] && dut.u_dir.tbl_region_base[r] == region) begin
                bit_set |= dut.u_dir.tbl_region_presence[r][(line-region)/LINE_BYTES];
              end
              if (dut.u_dir.tbl_region_valid[r] && dut.u_dir.tbl_region_base[r] == region &&
                  dut.u_dir.tbl_region_owner[r] == agent_t'(a)) begin
                if (dut.u_dir.tbl_region_presence[r][(line-region)/LINE_BYTES] ||
                    (!tracked && dut.u_dir.tbl_region_bypass[r] != BYPASS_NONE)) begin
                  registrations++;
                end
              end
            end
            if (NON_INCLUSIVE && registrations == 0 && !tracked && !bit_set) begin
              if (dut.g_cache[a].u_cache.state_q[c] != CACHE_S ||
                  dut.g_cache[a].u_cache.dirty_q[c]) begin
                $fatal(1, "cache %0d holds hidden copy 0x%h in state %0d, dirty %0d", a, line,
                       dut.g_cache[a].u_cache.state_q[c], dut.g_cache[a].u_cache.dirty_q[c]);
              end
              pool_hidden[a][(line/LINE_BYTES)%HIDDEN_BUCKETS]++;
            end else if (registrations != 1) begin
              $fatal(1, "cache %0d holds 0x%h, registered by %0d pool entries", a, line,
                     registrations);
            end
          end
        end
        for (int e = 0; e < DirEntries && !Silent && !OWNER_BYPASS; e++) begin
          if (dut.u_dir.tbl_dir_valid[e] && dut.u_dir.tbl_dir_mask[e][a]) begin
            if (!holds(dut.u_dir.tbl_dir_tag[e])) begin
              $fatal(1, "pool slot %0d registers cache %0d for 0x%h, which it does not hold", e, a,
                     dut.u_dir.tbl_dir_tag[e]);
            end
          end
          for (int l = 0; l < PRESENCE_W; l++) begin
            addr_t line;
            line = dut.u_dir.tbl_region_base[e] + addr_t'(l * LINE_BYTES);
            if (dut.u_dir.tbl_region_valid[e] && dut.u_dir.tbl_region_owner[e] == agent_t'(a) &&
                dut.u_dir.tbl_region_presence[e][l]) begin
              if (!holds(line)) begin
                $fatal(1, "pool slot %0d has cache %0d's bit for 0x%h, which it does not hold", e,
                       a, line);
              end
            end
          end
        end
      end
      report_done[a] = 1'b1;
    end
  end

  // Dual mode's region table is reported the same way, from a generate block
  // that exists only when there is one: outside dual the directory has no region
  // table to name. Presence bit i is line i of the region.
  bit region_report_done;
  if (REGION_TABLE_ENTRIES > 0) begin : g_region_report
    localparam int RegionSlots = int'(REGION_TABLE_ENTRIES);
    localparam int PresenceWords = (PRESENCE_W + 31) / 32;

    always @(posedge report_go) begin
      for (int s = 0; s < RegionSlots; s++) begin
        bit [32*PresenceWords-1:0] presence;
        if ($isunknown(
                {
                  dut.u_dir.tbl_region_valid[s],
                  dut.u_dir.tbl_region_base[s],
                  dut.u_dir.tbl_region_owner[s],
                  dut.u_dir.tbl_region_presence[s],
                  dut.u_dir.tbl_region_bypass[s]
                }
            )) begin
          $fatal(1, "region slot %0d holds X/Z", s);
        end
        presence = dut.u_dir.tbl_region_presence[s];
        must(c_dpi_dgc_region_entry(
             s,
             dut.u_dir.tbl_region_valid[s],
             dut.u_dir.tbl_region_base[s],
             dut.u_dir.tbl_region_owner[s],
             dut.u_dir.tbl_region_bypass[s]
             ));
        for (int w = 0; w < PresenceWords; w++) begin
          must(c_dpi_dgc_region_presence(s, w, presence[32*w+:32]));
        end
      end
      // The pool's one replacement state per set is the directory table's.
      for (int s = 0; s < RegionSlots / REGION_TABLE_WAYS && !DUAL_POOL; s++) begin
        report_replacement(TableRegion, 0, s, dut.u_dir.tbl_region_next_way[s],
                           dut.u_dir.tbl_region_plru[s], REGION_TABLE_WAYS);
      end
      region_report_done = 1'b1;
    end
  end

  function automatic void report_counter(string name, logic [63:0] value);
    if ($isunknown(value)) begin
      $fatal(1, "counter %s is X/Z", name);
    end
    must(c_dpi_dgc_counter(name, value));
  endfunction

  task automatic report_state();
    foreach (report_done[a]) begin
      report_done[a] = 1'b0;
    end
    region_report_done = (REGION_TABLE_ENTRIES == 0);
    report_go = 1'b1;
    foreach (report_done[a]) begin
      wait (report_done[a]);
    end
    wait (region_report_done);
    report_go = 1'b0;

    // In the pool, slot s's flops back both its line view (here) and its region
    // view (reported above).
    for (int s = 0; s < DirEntries; s++) begin
      if ($isunknown(
              {
                dut.u_dir.tbl_dir_valid[s],
                dut.u_dir.tbl_dir_tag[s],
                dut.u_dir.tbl_dir_state[s],
                dut.u_dir.tbl_dir_mask[s],
                dut.u_dir.tbl_dir_line_mask[s],
                dut.u_dir.tbl_dir_line_m[s],
                dut.u_dir.tbl_pool_slot[DUAL_POOL ? s : 0]
              }
          )) begin
        $fatal(1, "directory slot %0d holds X/Z", s);
      end
      must(c_dpi_dgc_dir_entry(
           s,
           dut.u_dir.tbl_dir_valid[s],
           dut.u_dir.tbl_dir_tag[s],
           dut.u_dir.tbl_dir_state[s],
           dut.u_dir.tbl_dir_mask[s]
           ));
      // The per-agent registration check sees no agent in an empty mask, so a
      // stray M bit there, or bits left in an invalid slot, are caught here.
      for (int l = 0; l < SECTOR_LINES; l++) begin
        logic owned, legal;
        logic [AGENTS-1:0] sharers;
        owned = dut.u_dir.tbl_dir_line_m[s][l];
        sharers = dut.u_dir.tbl_dir_line_mask[s][l];
        legal = (!owned || $onehot(sharers)) &&
                (dut.u_dir.tbl_dir_valid[s] || (!owned && sharers == '0));
        if (SECTORED && !legal) begin
          $fatal(1, "directory slot %0d line %0d: illegal sectored bits", s, l);
        end
      end
    end
    for (int s = 0; s < DirEntries / DIRECTORY_WAYS; s++) begin
      report_replacement(TableDirectory, 0, s, dut.u_dir.tbl_dir_next_way[s],
                         dut.u_dir.tbl_dir_plru[s], DIRECTORY_WAYS);
    end
    // The recently-split filter's bits and count, which the DPI requires
    // exactly when it is on.
    if (SPLIT_FILTER) begin
      bit [32*SplitFilterWords-1:0] filter_bits;
      if ($isunknown({dut.u_dir.split_filter_q, dut.u_dir.split_filter_commits_q})) begin
        $fatal(1, "recently-split filter holds X/Z");
      end
      filter_bits = dut.u_dir.split_filter_q;
      for (int w = 0; w < SplitFilterWords; w++) begin
        must(c_dpi_dgc_split_filter(w, filter_bits[32*w+:32]));
      end
      must(c_dpi_dgc_split_filter_count(dut.u_dir.split_filter_commits_q));
    end
    // The non-inclusive filter's counters, which the DPI requires exactly when
    // it is on. In the pool each counter must also equal the hidden copies the
    // agents' blocks counted in its bucket.
    for (int b = 0; b < HIDDEN_BUCKETS && NON_INCLUSIVE; b++) begin
      int unsigned copies;
      if ($isunknown(dut.u_dir.hidden_count_q[b])) begin
        $fatal(1, "hidden counter %0d holds X/Z", b);
      end
      copies = 0;
      foreach (pool_hidden[a]) begin
        copies += pool_hidden[a][b];
      end
      if (DUAL_POOL && copies != dut.u_dir.hidden_count_q[b]) begin
        $fatal(1, "hidden counter %0d is %0d, but the caches hold %0d hidden copies in it", b,
               dut.u_dir.hidden_count_q[b], copies);
      end
      must(c_dpi_dgc_hidden_counter(b, dut.u_dir.hidden_count_q[b]));
    end

    report_counter("read_ops", dut.u_cnt.cnt_q.read_ops);
    report_counter("write_ops", dut.u_cnt.cnt_q.write_ops);
    report_counter("handoff_ops", dut.u_cnt.cnt_q.handoff_ops);
    report_counter("cache_read_hits", dut.u_cnt.cnt_q.cache_read_hits);
    report_counter("cache_write_hits", dut.u_cnt.cnt_q.cache_write_hits);
    report_counter("cache_data_misses", dut.u_cnt.cnt_q.cache_data_misses);
    report_counter("cache_permission_misses", dut.u_cnt.cnt_q.cache_permission_misses);
    report_counter("directory_demand_lookups", dut.u_cnt.cnt_q.directory_demand_lookups);
    report_counter("directory_release_lookups", dut.u_cnt.cnt_q.directory_release_lookups);
    report_counter("memory_line_reads", dut.u_cnt.cnt_q.memory_line_reads);
    report_counter("memory_line_writes", dut.u_cnt.cnt_q.memory_line_writes);
    report_counter("downgraded_lines", dut.u_cnt.cnt_q.downgraded_lines);
    report_counter("invalidated_lines.coherence", dut.u_cnt.cnt_q.invalidated_coherence);
    report_counter("invalidated_lines.cache_replacement",
                   dut.u_cnt.cnt_q.invalidated_cache_replacement);
    report_counter("invalidated_lines.directory_replacement",
                   dut.u_cnt.cnt_q.invalidated_directory_replacement);
    report_counter("invalidated_lines.split_replacement",
                   dut.u_cnt.cnt_q.invalidated_split_replacement);
    report_counter("dirty_writeback_lines.coherence", dut.u_cnt.cnt_q.dirty_writeback_coherence);
    report_counter("dirty_writeback_lines.cache_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_cache_replacement);
    report_counter("dirty_writeback_lines.directory_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_directory_replacement);
    report_counter("dirty_writeback_lines.split_replacement",
                   dut.u_cnt.cnt_q.dirty_writeback_split_replacement);
    report_counter("false_invalidated_lines", dut.u_cnt.cnt_q.false_invalidated_lines);
    report_counter("collateral_downgraded_lines", dut.u_cnt.cnt_q.collateral_downgraded_lines);
    report_counter("line_directory_evictions", dut.u_cnt.cnt_q.line_directory_evictions);
    report_counter("region_directory_evictions", dut.u_cnt.cnt_q.region_directory_evictions);
    report_counter("peak_line_entries_live", dut.u_cnt.cnt_q.peak_line_entries_live);
    report_counter("peak_region_entries_live", dut.u_cnt.cnt_q.peak_region_entries_live);
    report_counter("split_line_allocations", dut.u_cnt.cnt_q.split_line_allocations);
    report_counter("split_owner_transfers", dut.u_cnt.cnt_q.split_owner_transfers);
    // The RTL has no software mode, so it never sends a software-cause message.
    report_counter("invalidated_lines.software", '0);
    report_counter("dirty_writeback_lines.software", '0);
    report_counter("forwarded_lines", dut.u_cnt.cnt_q.forwarded_lines);
    report_counter("permission_only_grants", dut.u_cnt.cnt_q.permission_only_grants);
    report_counter("silent_evictions", dut.u_cnt.cnt_q.silent_evictions);
    report_counter("empty_probe_targets", dut.u_cnt.cnt_q.empty_probe_targets);
    report_traffic();
  endtask

  // Message counts by opcode and cause; the DPI derives the byte counts and
  // link totals.
  function automatic void report_traffic();
    string msg_names[MSGS] = '{"GetS", "GetM", "Upgrade", "PutS", "PutM", "GrantS", "GrantM",
                               "ReleaseAck", "ProbeS", "ProbeI", "ProbeData", "ProbeDone",
                               "FwdData", "Commit", "CommitAck", "MemRead", "MemWrite", "MemData",
                               "MemAck"};  // msg_e order
    string cause_names[CAUSES] = '{"coherence", "cache_replacement", "directory_replacement",
                                   "split_replacement"};  // cause_e order
    for (int m = 0; m < MSGS; m++) begin
      for (int c = 0; c < CAUSES; c++) begin
        report_counter($sformatf("traffic_by_opcode.%s.%s.messages", msg_names[m], cause_names[c]),
                       dut.u_cnt.messages_q[m][c]);
      end
      report_counter($sformatf("traffic_by_opcode.%s.software.messages", msg_names[m]), '0);
    end
  endfunction

  // At a completion boundary nothing may be in flight.
  task automatic check_idle(int unsigned seq);
    if (dut.u_dir.tx_q.valid) begin
      $fatal(1, "seq %0d: directory transaction still active after op_done", seq);
    end
    if (|{dut.req_valid, dut.grant_valid, dut.probe_valid, dut.presp_valid, dut.fwd_valid,
          dut.commit_valid, dut.cack_valid, mem_req_valid, mem_resp_valid, op_req_valid,
          op_done_valid}) begin
      $fatal(1, "seq %0d: a channel is still valid after op_done", seq);
    end
    if (!mem_idle) begin
      $fatal(1, "seq %0d: memory operation outstanding after op_done", seq);
    end
    // Also makes a missing bind a compile error: this signal is in the bound
    // checker, so without dgc_line_binds the testbench doesn't elaborate.
    if (dut.u_dir.u_sva.mem_pend_q || dut.u_dir.u_sva.wb_pend_q ||
        |dut.u_dir.u_sva.probe_pend_q || dut.u_dir.u_sva.await_commit_q) begin
      $fatal(1, "seq %0d: directory checker still tracks pending work", seq);
    end
  endtask

  // SRAM tables: each memory word equals its set's encoded image unless a dirty
  // window holds the set, so a lost writeback fails at its own record. It waits
  // for nothing, so timing is unchanged. The fakeram build has no such array.
  task automatic check_memories(int unsigned seq);
`ifdef DGC_SRAM_TABLES
`ifndef DGC_FAKERAM_TABLES
    if (dut.u_dir.g_windows.memory_errors() != 0) begin
      $fatal(1, "seq %0d: a directory memory word differs from the table image", seq);
    end
`endif
`endif
  endtask

  // ---- Probe and FwdData logs ----
  // Every accepted probe and FwdData goes to the model comparison in acceptance
  // order, like the memory's MemWrite log. Sampled at the handshake edge,
  // before that edge's updates. The model names a probe by its scope's base.
  // The same process checks the owner bypass's no-deadlock premise: no
  // directory transaction while a cache's MemRead is valid, so a fill waits
  // only on memory.
  always @(posedge clk) begin
    if (rst_n) begin
      if (dut.cache_mem_req_valid != '0 && dut.u_dir.tx_q.valid) begin
        $fatal(1, "cache MemRead %b while a directory transaction is active",
               dut.cache_mem_req_valid);
      end
      for (int a = 0; a < AGENTS; a++) begin
        if (dut.probe_valid[a] && dut.probe_ready[a]) begin
          if ($isunknown(dut.probe[a])) begin
            $fatal(1, "probe to cache %0d is X/Z", a);
          end
          must(c_dpi_dgc_probe(
               a,
               probe_base(
                   dut.probe[a].addr, dut.probe[a].scope
               ),
               dut.probe[a].op == PROBE_I,
               int'(dut.probe[a].scope)
               ));
        end
        if (dut.fwd_valid[a] && dut.fwd_ready[a]) begin
          if ($isunknown(dut.fwd[a])) begin
            $fatal(1, "FwdData from cache %0d is X/Z", a);
          end
          must(c_dpi_dgc_fwd_data(a, dut.fwd[a].requester, dut.fwd[a].line, dut.fwd[a].dirty));
        end
      end
    end
  end

  // ---- Watchdog and measured cycles ----
  // clk_edges numbers the posedges since reset. A record's issue and completion
  // edges are those of its op_req and op_done handshakes, sampled before that
  // edge's updates like the probe log (docs/metrics.md, RTL results). This
  // block only observes; it is the existing watchdog process, so no new process
  // shifts the seeded random streams.
  bit rec_busy = 1'b0;
  longint unsigned rec_cycles;
  int unsigned rec_seq;
  longint unsigned clk_edges = 0;
  longint unsigned issue_edge, completion_edge;
  always @(posedge clk) begin
    if (rst_n) begin
      clk_edges++;
      for (int a = 0; a < AGENTS; a++) begin
        if (op_req_valid[a] && op_req_ready[a]) begin
          issue_edge = clk_edges;
        end
        if (op_done_valid[a] && op_done_ready[a]) begin
          completion_edge = clk_edges;
        end
      end
    end
    if (rec_busy) begin
      rec_cycles++;
      if (rec_cycles > Watchdog) begin
        $fatal(1, "watchdog: seq %0d not complete after %0d cycles", rec_seq, Watchdog);
      end
    end
  end

  // ---- Config check (as in pkg_check) ----
  int config_errors = 0;
  function automatic void expect_field(string name, longint unsigned pkg_value);
    longint unsigned parsed;
    must(c_dpi_dgc_config_field(name, parsed));
    if (parsed != pkg_value) begin
      $error("config field %s: dgc_cfg_pkg %0d, +config= %0d", name, pkg_value, parsed);
      config_errors++;
    end
  endfunction

  // ---- Main loop ----
  string config_path, trace_path;
  int unsigned records, seq, agent, op, has_value, peer;
  longint unsigned addr, size, value, seed;
  logic [WORD_W-1:0] rdata;
  op_e op_name;

  initial begin
    for (int a = 0; a < AGENTS; a++) begin
      op_req[a] = '0;
    end
    if (!$value$plusargs("config=%s", config_path)) begin
      $fatal(1, "missing +config=");
    end
    if (!$value$plusargs("trace=%s", trace_path)) begin
      $fatal(1, "missing +trace=");
    end
    // The seed VCS actually uses: it maps +ntb_random_seed=0 to 1 and keeps
    // only the low 32 bits, so the plusarg itself isn't the provenance.
`ifdef VCS
    seed = $get_initial_random_seed();
`else
    $fatal(1, "recording the simulation seed is implemented only for VCS");
`endif
    must(c_dpi_dgc_open(config_path, trace_path, records));
    expect_field("mode", dgc_cfg_pkg::CFG_MODE);
    expect_field("memory_bytes", dgc_cfg_pkg::CFG_MEMORY_BYTES);
    expect_field("line_bytes", dgc_cfg_pkg::CFG_LINE_BYTES);
    expect_field("region_lines", dgc_cfg_pkg::CFG_REGION_LINES);
    expect_field("agent_count", dgc_cfg_pkg::CFG_AGENT_COUNT);
    expect_field("cpu_agents", dgc_cfg_pkg::CFG_CPU_AGENTS);
    expect_field("cpu_cache_lines", dgc_cfg_pkg::CFG_CPU_CACHE_LINES);
    expect_field("accel_cache_lines", dgc_cfg_pkg::CFG_ACCEL_CACHE_LINES);
    expect_field("cache_ways", dgc_cfg_pkg::CFG_CACHE_WAYS);
    expect_field("directory_line_entries", dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
    expect_field("directory_line_ways", dgc_cfg_pkg::CFG_DIRECTORY_LINE_WAYS);
    expect_field("directory_region_entries", dgc_cfg_pkg::CFG_DIRECTORY_REGION_ENTRIES);
    expect_field("directory_region_ways", dgc_cfg_pkg::CFG_DIRECTORY_REGION_WAYS);
    expect_field("replacement", dgc_cfg_pkg::CFG_REPLACEMENT_TREE_PLRU);
    expect_field("read_grant", dgc_cfg_pkg::CFG_READ_GRANT_EXCLUSIVE);
    expect_field("dirty_transfer", dgc_cfg_pkg::CFG_DIRTY_TRANSFER_FORWARD);
    expect_field("upgrade_grant", dgc_cfg_pkg::CFG_UPGRADE_GRANT_PERMISSION);
    expect_field("clean_eviction", dgc_cfg_pkg::CFG_CLEAN_EVICTION_SILENT);
    expect_field("owner_bypass_entries", dgc_cfg_pkg::CFG_OWNER_BYPASS_ENTRIES);
    expect_field("owner_bypass_ways", dgc_cfg_pkg::CFG_OWNER_BYPASS_WAYS);
    expect_field("region_entry", dgc_cfg_pkg::CFG_REGION_ENTRY_SECTORED);
    expect_field("dual_merge", dgc_cfg_pkg::CFG_DUAL_MERGE_LAZY);
    expect_field("dual_pool_entries", dgc_cfg_pkg::CFG_DUAL_POOL_ENTRIES);
    expect_field("dual_pool_ways", dgc_cfg_pkg::CFG_DUAL_POOL_WAYS);
    expect_field("bypass_resync", dgc_cfg_pkg::CFG_BYPASS_RESYNC_HELD_MASK);
    expect_field("split_filter_bits", dgc_cfg_pkg::CFG_SPLIT_FILTER_BITS);
    expect_field("split_filter_period", dgc_cfg_pkg::CFG_SPLIT_FILTER_PERIOD);
    expect_field("filter_hashes", dgc_cfg_pkg::CFG_FILTER_HASHES);
    expect_field("hidden_filter_buckets", dgc_cfg_pkg::CFG_HIDDEN_FILTER_BUCKETS);
    expect_field("hidden_filter_counter_bits", dgc_cfg_pkg::CFG_HIDDEN_FILTER_COUNTER_BITS);
    expect_field("seed", dgc_cfg_pkg::CFG_SEED);
    if (config_errors != 0) begin
      $fatal(1, "dgc_cfg_pkg does not match +config=%s: rebuild for this config", config_path);
    end
    $display("line_trace: config %s, trace %s, %0d records, F %0d, watchdog %0d, seed %0d",
             config_path, trace_path, records, FairnessBound, Watchdog, seed);

    if ($test$plusargs("waves")) begin
`ifdef DGC_FSDB
      $fsdbDumpfile("waves.fsdb");
      $fsdbDumpvars(0, line_trace_tb, "+mda");
`else
      $dumpfile("waves.vcd");
      $dumpvars(0, line_trace_tb);
`endif
    end

    // Reset is asserted from time 0. The testbench drives and samples at
    // negedges, so reset also releases at one.
    repeat (4) @(negedge clk);
    rst_n = 1'b1;
    // SRAM tables clear their memories first; a level wait, so flip-flop
    // tables (always ready) take no edge here.
    wait (dut.u_dir.tables_ready);

    for (int unsigned i = 0; i < records; i++) begin
      @(negedge clk);
      must(c_dpi_dgc_record(i, seq, agent, op, addr, size, value, has_value, peer));
      // The trace parser already checks this; op_req[agent] would silently drop it.
      if (agent >= AGENTS) begin
        $fatal(1, "seq %0d: agent %0d is not below AGENTS %0d", seq, agent, AGENTS);
      end
      rec_seq = seq;
      rec_cycles = 0;
      rec_busy = 1'b1;
      op_req[agent].seq = seq;
      op_req[agent].op = op_e'(op);
      op_req[agent].addr = addr_t'(addr);
      op_req[agent].size = size[SIZE_W-1:0];
      op_req[agent].wdata = (op_e'(op) == OP_WRITE) ? value : '0;
      op_req_valid[agent] = 1'b1;
      while (!op_req_ready[agent]) begin
        @(negedge clk);
      end
      @(negedge clk);  // accepted at the posedge in between
      op_req_valid[agent] = 1'b0;
      op_req[agent] = '0;
      while (!(op_done_valid[agent] && op_done_ready[agent])) begin
        @(negedge clk);
      end
      rdata = op_done[agent].rdata;
      if (op_done[agent].seq != seq) begin
        $fatal(1, "op_done seq %0d, expected %0d", op_done[agent].seq, seq);
      end
      @(negedge clk);  // op_done accepted; its updates have landed
      rec_busy = 1'b0;
      check_idle(seq);
      report_state();
      check_memories(seq);
      must(c_dpi_dgc_cycles(issue_edge, completion_edge));
      if ($isunknown(rdata)) begin
        $fatal(1, "seq %0d: rdata is X/Z", seq);
      end
      must(c_dpi_dgc_complete(seq, rdata));
      op_name = op_e'(op);
      $display("line_trace: seq %0d agent %0d %s matches the model (%0d cycles)", seq, agent,
               op_name.name(), rec_cycles);
    end

`ifdef DGC_SRAM_TABLES
    // The last writebacks, then the memories equal the image everywhere.
    wait (dut.u_dir.g_windows.windows_clean);
    check_memories(seq);
    $display({"line_trace: SRAM tables: %0d lookup reads, %0d merge reads, %0d merge sets ",
              "held; pool lookups: %0d of one set, %0d of two; %0d lookups waited %0d cycles ",
              "for writeback"}, dut.u_dir.g_windows.lookup_reads, dut.u_dir.g_windows.merge_reads,
               dut.u_dir.g_windows.merge_sets_held, dut.u_dir.g_windows.pool_one_set_lookups,
               dut.u_dir.g_windows.pool_two_set_lookups, dut.u_dir.g_windows.waited_lookups,
               dut.u_dir.g_windows.wait_cycles);
`endif
    must(c_dpi_dgc_finish(FairnessBound, Watchdog, seed, "result.json"));
    $display("line_trace: %0d records match the model; wrote result.json", records);
    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
