// Line-mode private cache controller (protocol "Cache behavior" and "Logical
// interfaces and backpressure"; decision 0003; line-RTL plan stage 3).
//
// Fully associative, write-back, write-allocate, C = cache_lines_per_agent
// slots with a next-slot pointer. The state below must equal the C++ model's
// snapshot after every trace record, so the allocation and pointer rules
// follow model/src/line_model.cc exactly:
// - a miss on an absent line takes the first invalid slot scanning cyclically
//   from the pointer, or the pointed-to slot if none is invalid, and the
//   pointer moves past the chosen slot. An upgrade (WRITE on S) keeps its slot
//   and doesn't move the pointer;
// - a full cache first releases the victim (PutM with data if dirty, else
//   PutS), waits for ReleaseAck, then sends GetS/GetM. The release takes
//   transaction ID n and the demand n+1;
// - the chosen slot stays I until the grant installs the full line, clean;
//   then the access runs (a WRITE sets dirty), then Commit, CommitAck, op_done;
// - HANDOFF completes at once (a no-op in line mode).
//
// Two independent FSMs share the arrays: the demand side (op_req to op_done)
// and the probe side. Probes are serviced at any time, including while this
// cache waits for its own grant: a directory replacement can ProbeI this
// cache for a different line. A dirty match goes out as ProbeData, then the
// downgrade or invalidation is applied, then one ProbeDone (also for no match).
module dgc_line_cache
  import dgc_pkg::*;
#(
  parameter int AGENT_ID = 0
) (
  input  logic        clk,
  input  logic        rst,
  // Trace driver
  input  logic        op_req_valid,
  output logic        op_req_ready,
  input  op_req_t     op_req,
  output logic        op_done_valid,
  input  logic        op_done_ready,
  output op_done_t    op_done,
  // Directory
  output logic        req_valid,
  input  logic        req_ready,
  output req_t        req,
  input  logic        grant_valid,
  output logic        grant_ready,
  input  grant_t      grant,
  input  logic        probe_valid,
  output logic        probe_ready,
  input  probe_t      probe,
  output logic        presp_valid,
  input  logic        presp_ready,
  output presp_t      presp,
  output logic        commit_valid,
  input  logic        commit_ready,
  output commit_t     commit,
  input  logic        cack_valid,
  output logic        cack_ready,
  input  commit_ack_t cack,
  // Measurement (dgc_line_counters)
  output cache_ev_t   ev
);
  localparam int C = int'(dgc_cfg_pkg::CFG_CACHE_LINES_PER_AGENT);
  localparam int SLOT_W = (C > 1) ? $clog2(C) : 1;
  localparam agent_t ME = agent_t'(AGENT_ID);
  typedef logic [SLOT_W-1:0] slot_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  cache_state_e st[C];
  logic dirty[C];
  addr_t tag[C];
  line_data_t data[C];
  slot_t next_ptr;
  id_t next_id;
  logic id_exhausted;  // ID 2^32-1 was used; another request is fatal (0003)

  // ---- Demand side ----
  typedef enum logic [2:0] {
    D_IDLE,    // ready for op_req
    D_PUT,     // send PutS/PutM for the victim in slot_q
    D_RACK,    // wait for ReleaseAck
    D_GET,     // send GetS/GetM for line_q
    D_GRANT,   // wait for GrantS/GrantM
    D_COMMIT,  // send Commit
    D_CACK,    // wait for CommitAck
    D_DONE     // send op_done
  } dstate_e;
  dstate_e dstate;
  op_req_t op_q;
  addr_t line_q;
  slot_t slot_q;
  id_t get_id_q;
  logic [WORD_W-1:0] rdata_q;

  // ---- Probe side ----
  typedef enum logic [1:0] {P_IDLE, P_DATA, P_DONE} pstate_e;
  pstate_e pstate;
  probe_t probe_q;
  slot_t pslot_q;

  // ---- Helpers ----
  function automatic addr_t line_of(addr_t a);
    return a & ~addr_t'(LINE_BYTES - 1);
  endfunction

  function automatic slot_t following(slot_t s);
    return (int'(s) == C - 1) ? slot_t'(0) : slot_t'(int'(s) + 1);
  endfunction

  // size bytes at a's offset in the line, little-endian; higher bytes zero.
  function automatic logic [WORD_W-1:0] read_bytes(line_data_t d, addr_t a, logic [SIZE_W-1:0] size);
    logic [WORD_W-1:0] w;
    int off;
    w = '0;
    off = int'(a & addr_t'(LINE_BYTES - 1));
    for (int i = 0; i < WORD_W / 8; i++)
      if (i < size && off + i < LINE_BYTES) w[8*i +: 8] = d[8*(off+i) +: 8];
    return w;
  endfunction

  // The line with size bytes of wdata written at a's offset; other bytes kept.
  function automatic line_data_t write_bytes(line_data_t d, addr_t a, logic [SIZE_W-1:0] size,
                                             logic [WORD_W-1:0] wdata);
    int off;
    off = int'(a & addr_t'(LINE_BYTES - 1));
    for (int i = 0; i < WORD_W / 8; i++)
      if (i < size && off + i < LINE_BYTES) d[8*(off+i) +: 8] = wdata[8*i +: 8];
    return d;
  endfunction

  // ---- Lookups ----
  logic hit_found, inv_found, pm_found, hit;
  slot_t hit_slot, inv_slot, pm_slot;
  int scan;
  always_comb begin
    // The operation's line in a valid slot.
    hit_found = 1'b0;
    hit_slot = '0;
    for (int s = 0; s < C; s++)
      if (!hit_found && st[s] != CACHE_I && tag[s] == line_of(op_req.addr)) begin
        hit_found = 1'b1;
        hit_slot = slot_t'(s);
      end
    hit = hit_found && (op_req.op == OP_READ || st[hit_slot] == CACHE_M);
    // First invalid slot, scanning cyclically from the pointer.
    inv_found = 1'b0;
    inv_slot = next_ptr;
    for (int k = 0; k < C; k++) begin
      scan = (int'(next_ptr) + k) % C;
      if (!inv_found && st[scan] == CACHE_I) begin
        inv_found = 1'b1;
        inv_slot = slot_t'(scan);
      end
    end
    // The probe's line (a line probe matches at most one slot).
    pm_found = 1'b0;
    pm_slot = '0;
    for (int s = 0; s < C; s++)
      if (!pm_found && st[s] != CACHE_I && tag[s] == probe.base) begin
        pm_found = 1'b1;
        pm_slot = slot_t'(s);
      end
  end

  // ---- Handshakes and the probe's local effect ----
  logic op_acc, op_rw, done_hs, req_hs, grant_hs, commit_hs, cack_hs, probe_acc, presp_hs;
  logic apply, apply_inv;
  slot_t apply_slot;
  always_comb begin
    op_acc = op_req_valid && op_req_ready;
    op_rw = op_req.op != OP_HANDOFF;
    done_hs = op_done_valid && op_done_ready;
    req_hs = req_valid && req_ready;
    grant_hs = grant_valid && grant_ready;
    commit_hs = commit_valid && commit_ready;
    cack_hs = cack_valid && cack_ready;
    probe_acc = probe_valid && probe_ready;
    presp_hs = presp_valid && presp_ready;
    // A clean or absent match changes at acceptance; a dirty one only after
    // its ProbeData is accepted (hold dirty data until the transfer).
    if (pstate == P_IDLE) begin
      apply = probe_acc && pm_found && !dirty[pm_slot];
      apply_slot = pm_slot;
      apply_inv = probe.op == PROBE_I;
    end else begin
      apply = pstate == P_DATA && presp_hs;
      apply_slot = pslot_q;
      apply_inv = probe_q.op == PROBE_I;
    end
  end

  // ---- Outputs ----
  always_comb begin
    op_req_ready = dstate == D_IDLE;

    op_done_valid = dstate == D_DONE;
    op_done = '0;
    if (op_done_valid) begin
      op_done.seq = op_q.seq;
      op_done.rdata = rdata_q;
    end

    req_valid = dstate == D_PUT || dstate == D_GET;
    req = '0;
    if (dstate == D_PUT) begin
      req.op = dirty[slot_q] ? PUT_M : PUT_S;
      req.requester = ME;
      req.id = next_id;
      req.line = tag[slot_q];
      if (dirty[slot_q]) req.data = data[slot_q];
    end else if (dstate == D_GET) begin
      req.op = (op_q.op == OP_WRITE) ? GET_M : GET_S;
      req.requester = ME;
      req.id = next_id;
      req.line = line_q;
    end

    grant_ready = dstate == D_RACK || dstate == D_GRANT;

    commit_valid = dstate == D_COMMIT;
    commit = '0;
    if (commit_valid) begin
      commit.requester = ME;
      commit.id = get_id_q;
      commit.line = line_q;
    end

    cack_ready = dstate == D_CACK;

    probe_ready = pstate == P_IDLE;
    presp_valid = pstate != P_IDLE;
    presp = '0;
    if (pstate != P_IDLE) begin
      presp.requester = probe_q.requester;  // echo the directory's active key
      presp.id = probe_q.id;
      presp.responder = ME;
      presp.scope = SCOPE_LINE;
      if (pstate == P_DATA) begin
        presp.op = PROBE_DATA;
        presp.addr = tag[pslot_q];
        presp.data = data[pslot_q];
      end else begin
        presp.op = PROBE_DONE;
        presp.addr = probe_q.base;
      end
    end

    ev = '0;
    ev.read_hit = op_acc && op_rw && hit && op_req.op == OP_READ;
    ev.write_hit = op_acc && op_rw && hit && op_req.op == OP_WRITE;
    ev.perm_miss = op_acc && op_rw && !hit && hit_found;
    ev.data_miss = op_acc && op_rw && !hit_found;
    ev.op_read = done_hs && op_q.op == OP_READ;
    ev.op_write = done_hs && op_q.op == OP_WRITE;
    ev.op_handoff = done_hs && op_q.op == OP_HANDOFF;
    ev.inval_probe = apply && apply_inv;
    ev.downgrade = apply && !apply_inv && st[apply_slot] == CACHE_M;
    ev.inval_release = grant_hs && dstate == D_RACK;
  end

  // ---- State ----
  always_ff @(posedge clk) begin
    if (rst) begin
      for (int s = 0; s < C; s++) begin
        st[s] <= CACHE_I;
        dirty[s] <= 1'b0;
        tag[s] <= '0;
        data[s] <= '0;
      end
      next_ptr <= '0;
      next_id <= '0;
      id_exhausted <= 1'b0;
      dstate <= D_IDLE;
      op_q <= '0;
      line_q <= '0;
      slot_q <= '0;
      get_id_q <= '0;
      rdata_q <= '0;
      pstate <= P_IDLE;
      probe_q <= '0;
      pslot_q <= '0;
    end else begin
      if (req_hs) begin
        next_id <= next_id + 1'b1;
        if (next_id == '1) id_exhausted <= 1'b1;
      end

      unique case (dstate)
        D_IDLE: if (op_acc) begin
          op_q <= op_req;
          line_q <= line_of(op_req.addr);
          rdata_q <= '0;
          if (!op_rw) begin
            dstate <= D_DONE;
          end else if (hit) begin
            if (op_req.op == OP_READ) begin
              rdata_q <= read_bytes(data[hit_slot], op_req.addr, op_req.size);
            end else begin
              data[hit_slot] <= write_bytes(data[hit_slot], op_req.addr, op_req.size, op_req.wdata);
              dirty[hit_slot] <= 1'b1;
            end
            dstate <= D_DONE;
          end else if (hit_found) begin  // upgrade: same slot, pointer unchanged
            slot_q <= hit_slot;
            dstate <= D_GET;
          end else if (inv_found) begin
            slot_q <= inv_slot;
            next_ptr <= following(inv_slot);
            dstate <= D_GET;
          end else begin  // full: release the pointed-to slot first
            slot_q <= next_ptr;
            next_ptr <= following(next_ptr);
            dstate <= D_PUT;
          end
        end
        D_PUT: if (req_hs) dstate <= D_RACK;
        D_RACK: if (grant_hs) begin  // keep the victim until ReleaseAck
          st[slot_q] <= CACHE_I;
          dirty[slot_q] <= 1'b0;
          dstate <= D_GET;
        end
        D_GET: if (req_hs) begin
          get_id_q <= next_id;
          dstate <= D_GRANT;
        end
        D_GRANT: if (grant_hs) begin  // install the full line, then the access
          st[slot_q] <= (grant.op == GRANT_M) ? CACHE_M : CACHE_S;
          tag[slot_q] <= line_q;
          if (op_q.op == OP_READ) begin
            data[slot_q] <= grant.data;
            dirty[slot_q] <= 1'b0;
            rdata_q <= read_bytes(grant.data, op_q.addr, op_q.size);
          end else begin
            data[slot_q] <= write_bytes(grant.data, op_q.addr, op_q.size, op_q.wdata);
            dirty[slot_q] <= 1'b1;
          end
          dstate <= D_COMMIT;
        end
        D_COMMIT: if (commit_hs) dstate <= D_CACK;
        D_CACK: if (cack_hs) dstate <= D_DONE;
        D_DONE: if (done_hs) dstate <= D_IDLE;
        default: dstate <= D_IDLE;
      endcase

      unique case (pstate)
        P_IDLE: if (probe_acc) begin
          probe_q <= probe;
          pslot_q <= pm_slot;
          pstate <= (pm_found && dirty[pm_slot]) ? P_DATA : P_DONE;
        end
        P_DATA: if (presp_hs) pstate <= P_DONE;
        P_DONE: if (presp_hs) pstate <= P_IDLE;
        default: pstate <= P_IDLE;
      endcase

      // ProbeS leaves a clean S copy; ProbeI invalidates. Written after the
      // demand side, which never touches the same slot in the same cycle
      // (a_probe_vs_install and a_probe_vs_hit below).
      if (apply) begin
        st[apply_slot] <= apply_inv ? CACHE_I : CACHE_S;
        dirty[apply_slot] <= 1'b0;
      end
    end
  end

`ifndef SYNTHESIS
  // v1 has no transient states. Under global serialization the directory
  // never probes a line while this cache has a request outstanding for it
  // (0002). This is where transient states (for example IS_D or IM_AD in the
  // Primer's chapter 8 tables) go when concurrent requests are added.
  a_no_probe_on_outstanding: assert property (@(posedge clk) disable iff (rst)
      probe_valid && (dstate == D_GRANT || dstate == D_COMMIT || dstate == D_CACK) |-> probe.base != line_q)
    else $fatal(1, "cache %0d: probe for 0x%h while its own request for that line is outstanding",
                AGENT_ID, $sampled(probe.base));
  a_no_probe_on_release: assert property (@(posedge clk) disable iff (rst)
      probe_valid && dstate == D_RACK |-> probe.base != tag[slot_q])
    else $fatal(1, "cache %0d: probe for 0x%h while releasing it", AGENT_ID, $sampled(probe.base));
  a_id_not_exhausted: assert property (@(posedge clk) disable iff (rst) req_valid |-> !id_exhausted)
    else $fatal(1, "cache %0d: transaction IDs exhausted; cold reset required", AGENT_ID);
  a_store_has_m: assert property (@(posedge clk) disable iff (rst)
      grant_hs && dstate == D_GRANT && op_q.op == OP_WRITE |-> grant.op == GRANT_M)
    else $fatal(1, "cache %0d: store granted without M permission", AGENT_ID);
  // The demand side writes a slot on a grant, a ReleaseAck or a write hit.
  a_probe_vs_install: assert property (@(posedge clk) disable iff (rst)
      apply && grant_hs && (dstate == D_GRANT || dstate == D_RACK) |-> apply_slot != slot_q)
    else $fatal(1, "cache %0d: probe and grant update slot %0d in one cycle", AGENT_ID, $sampled(slot_q));
  a_probe_vs_hit: assert property (@(posedge clk) disable iff (rst)
      apply && op_acc && hit |-> apply_slot != hit_slot)
    else $fatal(1, "cache %0d: probe and a hit update slot %0d in one cycle", AGENT_ID, $sampled(hit_slot));
`endif

endmodule
