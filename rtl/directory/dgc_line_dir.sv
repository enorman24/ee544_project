// Line-mode directory (protocol "Demand transitions", "Capacity and
// replacement" and "Logical interfaces and backpressure"; decision 0003;
// line-RTL plan stage 3).
//
// L = directory_line_entries slots, each {valid, line, state, mask}, plus a
// next-slot pointer. One transaction is active at a time (global
// serialization). The table must equal the C++ model's snapshot after every
// trace record, so allocation and probe order follow model/src/line_model.cc:
// - GetS/GetM: look the line up. On a miss take the first invalid slot,
//   scanning cyclically from the pointer, or else replace the pointed-to slot:
//   ProbeI every holder of the victim (cause directory_replacement, carrying
//   the demand's key), write back any ProbeData, then reuse the slot. The new
//   entry is {valid, line, U, {}} and the pointer moves past it. A lookup hit
//   or a permission change doesn't move the pointer;
// - demand probes (ProbeI for GetM, ProbeS for GetS of an M line) go to
//   holders other than the requester, one at a time in agent-ID order;
// - each ProbeData becomes a MemWrite, and the next probe response is
//   accepted only after its MemAck: one memory operation at a time;
// - then MemRead of the target, the grant (full line), Commit, publishing
//   the proposed entry, CommitAck;
// - PutS/PutM: a MemWrite for PutM, then remove the releaser from the mask
//   (freeing the entry when the mask empties), then ReleaseAck. Releases
//   never move the pointer.
// v1 has no forwarding: every grant's data comes from memory, after dirty
// probe data has been written back.
module dgc_line_dir
  import dgc_pkg::*;
(
  input  logic                clk,
  input  logic                rst,
  input  logic [AGENTS-1:0]   req_valid,
  output logic [AGENTS-1:0]   req_ready,
  input  req_t                req[AGENTS],
  output logic [AGENTS-1:0]   grant_valid,
  input  logic [AGENTS-1:0]   grant_ready,
  output grant_t              grant[AGENTS],
  output logic [AGENTS-1:0]   probe_valid,
  input  logic [AGENTS-1:0]   probe_ready,
  output probe_t              probe[AGENTS],
  input  logic [AGENTS-1:0]   presp_valid,
  output logic [AGENTS-1:0]   presp_ready,
  input  presp_t              presp[AGENTS],
  input  logic [AGENTS-1:0]   commit_valid,
  output logic [AGENTS-1:0]   commit_ready,
  input  commit_t             commit[AGENTS],
  output logic [AGENTS-1:0]   cack_valid,
  input  logic [AGENTS-1:0]   cack_ready,
  output commit_ack_t         cack[AGENTS],
  output logic                mem_req_valid,
  input  logic                mem_req_ready,
  output mem_req_t            mem_req,
  input  logic                mem_resp_valid,
  output logic                mem_resp_ready,
  input  mem_resp_t           mem_resp,
  // Measurement (dgc_line_counters)
  output dir_ev_t             ev
);
  localparam int L = int'(dgc_cfg_pkg::CFG_DIRECTORY_LINE_ENTRIES);
  localparam int SLOT_W = (L > 1) ? $clog2(L) : 1;
  typedef logic [SLOT_W-1:0] slot_t;
  typedef logic [AGENTS-1:0] mask_t;

  // ---- Stable state (the testbench reads it by hierarchical reference) ----
  logic dvalid[L];
  addr_t dtag[L];
  dir_state_e dst[L];
  mask_t dmask[L];
  slot_t next_ptr;

  // ---- The active transaction ----
  typedef enum logic [3:0] {
    PH_IDLE,     // no active transaction; req is ready
    PH_PROBE,    // send the next probe, or move on when none is left
    PH_PRESP,    // wait for ProbeData or ProbeDone from probe_agent
    PH_MEMWR,    // send MemWrite of wb_line/buf_data
    PH_MEMACK,   // wait for MemAck
    PH_MEMRD,    // send MemRead of the target
    PH_MEMDATA,  // wait for MemData
    PH_GRANT,    // send GrantS/GrantM
    PH_COMMIT,   // wait for Commit, then publish the proposed entry
    PH_CACK,     // send CommitAck
    PH_RACK      // send ReleaseAck
  } phase_e;

  // 0002 asks for a struct so this can later become a per-line table with
  // busy bits. The proposed entry is held here until Commit.
  typedef struct packed {
    logic valid;
    agent_t requester;
    id_t id;
    addr_t line;          // demand target, or the released line
    req_op_e op;
    phase_e phase;
    slot_t slot;          // directory slot of line
    logic repl;           // probing slot's old entry before reuse
    addr_t probe_line;    // base of the probes being sent
    logic probe_inv;      // ProbeI, else ProbeS
    mask_t probe_todo;    // holders still to probe
    agent_t probe_agent;  // holder whose responses are awaited
    logic grant_m;        // GrantM, else GrantS
    dir_state_e new_state;
    mask_t new_mask;
  } tx_t;
  tx_t tx;
  addr_t wb_line;         // line of the dirty payload awaiting MemWrite
  line_data_t buf_data;   // that payload, or MemData awaiting the grant

  // ---- Helpers ----
  function automatic slot_t following(slot_t s);
    return (int'(s) == L - 1) ? slot_t'(0) : slot_t'(int'(s) + 1);
  endfunction

  function automatic agent_t lowest(mask_t m);
    agent_t a;
    a = '0;
    for (int i = AGENTS - 1; i >= 0; i--)
      if (m[i]) a = agent_t'(i);
    return a;
  endfunction

  // The demand transition table for an entry (protocol "Demand transitions").
  typedef struct packed {
    mask_t todo;  // holders to probe
    logic inv;
    logic grant_m;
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
      d.grant_m = 1'b1;
      d.state = DIR_M;
      d.mask = me;
    end else if (state == DIR_M && mask == me) begin
      // GetS from the registered owner, which lacks the line: memory is the
      // authority, the grant is M and the entry is unchanged.
      d.grant_m = 1'b1;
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
  agent_t req_sel, pa_next;
  req_t rq;
  presp_t ps;
  logic acc, lk_found, inv_found, presp_hs, grant_hs, commit_hs, cack_hs, memreq_hs, memresp_hs;
  slot_t lk_slot, inv_slot;
  decide_t dec_acc, dec_fresh;
  mask_t rel_mask;
  int scan;
  always_comb begin
    req_sel = lowest(req_valid);
    rq = req[req_sel];
    acc = |(req_valid & req_ready);
    lk_found = 1'b0;
    lk_slot = '0;
    for (int s = 0; s < L; s++)
      if (!lk_found && dvalid[s] && dtag[s] == rq.line) begin
        lk_found = 1'b1;
        lk_slot = slot_t'(s);
      end
    inv_found = 1'b0;
    inv_slot = next_ptr;
    for (int k = 0; k < L; k++) begin
      scan = (int'(next_ptr) + k) % L;
      if (!inv_found && !dvalid[scan]) begin
        inv_found = 1'b1;
        inv_slot = slot_t'(scan);
      end
    end
    // For an accepted demand: the found entry, else a fresh {U, {}} one.
    dec_acc = lk_found ? decide(rq.op, req_sel, dst[lk_slot], dmask[lk_slot])
                       : decide(rq.op, req_sel, DIR_U, '0);
    // After a replaced entry's probes finish.
    dec_fresh = decide(tx.op, tx.requester, DIR_U, '0);
    // A release: the slot found at acceptance, or the held slot after MemAck.
    rel_mask = (tx.phase == PH_IDLE ? dmask[lk_slot] : dmask[tx.slot]) &
               ~(mask_t'(1) << (tx.phase == PH_IDLE ? req_sel : tx.requester));
    pa_next = lowest(tx.probe_todo);
    ps = presp[tx.probe_agent];
    presp_hs = |(presp_valid & presp_ready);
    grant_hs = |(grant_valid & grant_ready);
    commit_hs = |(commit_valid & commit_ready);
    cack_hs = |(cack_valid & cack_ready);
    memreq_hs = mem_req_valid && mem_req_ready;
    memresp_hs = mem_resp_valid && mem_resp_ready;
  end

  // ---- Outputs ----
  always_comb begin
    // Only the selected requester sees ready. A second simultaneous request
    // (asserted never to happen) then waits instead of being dropped.
    for (int a = 0; a < AGENTS; a++) req_ready[a] = tx.phase == PH_IDLE && req_sel == agent_t'(a);
    probe_valid = '0;
    presp_ready = '0;
    grant_valid = '0;
    commit_ready = '0;
    cack_valid = '0;
    for (int a = 0; a < AGENTS; a++) begin
      probe[a] = '0;
      grant[a] = '0;
      cack[a] = '0;
    end

    if (tx.phase == PH_PROBE && tx.probe_todo != '0) begin
      probe_valid[pa_next] = 1'b1;
      probe[pa_next].op = tx.probe_inv ? PROBE_I : PROBE_S;
      probe[pa_next].requester = tx.requester;
      probe[pa_next].id = tx.id;
      probe[pa_next].scope = SCOPE_LINE;
      probe[pa_next].base = tx.probe_line;
    end
    if (tx.phase == PH_PRESP) presp_ready[tx.probe_agent] = 1'b1;

    if (tx.phase == PH_GRANT || tx.phase == PH_RACK) begin
      grant_valid[tx.requester] = 1'b1;
      grant[tx.requester].op = (tx.phase == PH_RACK) ? RELEASE_ACK : (tx.grant_m ? GRANT_M : GRANT_S);
      grant[tx.requester].requester = tx.requester;
      grant[tx.requester].id = tx.id;
      grant[tx.requester].scope = SCOPE_LINE;
      grant[tx.requester].line = tx.line;
      if (tx.phase == PH_GRANT) grant[tx.requester].data = buf_data;
    end
    if (tx.phase == PH_COMMIT) commit_ready[tx.requester] = 1'b1;
    if (tx.phase == PH_CACK) begin
      cack_valid[tx.requester] = 1'b1;
      cack[tx.requester].requester = tx.requester;
      cack[tx.requester].id = tx.id;
      cack[tx.requester].line = tx.line;
    end

    mem_req_valid = tx.phase == PH_MEMWR || tx.phase == PH_MEMRD;
    mem_req = '0;
    if (mem_req_valid) begin
      mem_req.requester = tx.requester;
      mem_req.id = tx.id;
      if (tx.phase == PH_MEMWR) begin
        mem_req.op = MEM_WRITE;
        mem_req.line = wb_line;
        mem_req.data = buf_data;
      end else begin
        mem_req.op = MEM_READ;
        mem_req.line = tx.line;
      end
    end
    mem_resp_ready = tx.phase == PH_MEMACK || tx.phase == PH_MEMDATA;

    ev = '0;
    ev.demand_lookup = acc && (rq.op == GET_S || rq.op == GET_M);
    ev.release_lookup = acc && (rq.op == PUT_S || rq.op == PUT_M);
    ev.wb_put = acc && rq.op == PUT_M;
    ev.mem_read = memreq_hs && mem_req.op == MEM_READ;
    ev.mem_write = memreq_hs && mem_req.op == MEM_WRITE;
    ev.wb_probe = presp_hs && ps.op == PROBE_DATA;
    ev.repl = tx.repl;
  end

  // ---- State ----
  always_ff @(posedge clk) begin
    if (rst) begin
      for (int s = 0; s < L; s++) begin
        dvalid[s] <= 1'b0;
        dtag[s] <= '0;
        dst[s] <= DIR_U;
        dmask[s] <= '0;
      end
      next_ptr <= '0;
      tx <= '0;
      wb_line <= '0;
      buf_data <= '0;
    end else begin
      unique case (tx.phase)
        PH_IDLE: if (acc) begin
          tx.valid <= 1'b1;
          tx.requester <= req_sel;
          tx.id <= rq.id;
          tx.line <= rq.line;
          tx.op <= rq.op;
          tx.repl <= 1'b0;
          if (rq.op == PUT_S || rq.op == PUT_M) begin
            tx.slot <= lk_slot;
            if (rq.op == PUT_M) begin
              wb_line <= rq.line;
              buf_data <= rq.data;
              tx.phase <= PH_MEMWR;
            end else begin
              if (rel_mask == '0) begin
                dvalid[lk_slot] <= 1'b0;
                dtag[lk_slot] <= '0;
                dst[lk_slot] <= DIR_U;
              end
              dmask[lk_slot] <= rel_mask;
              tx.phase <= PH_RACK;
            end
          end else if (lk_found || inv_found) begin
            if (!lk_found) begin  // allocate an invalid slot
              dvalid[inv_slot] <= 1'b1;
              dtag[inv_slot] <= rq.line;
              dst[inv_slot] <= DIR_U;
              dmask[inv_slot] <= '0;
              next_ptr <= following(inv_slot);
            end
            tx.slot <= lk_found ? lk_slot : inv_slot;
            tx.probe_line <= rq.line;
            tx.probe_inv <= dec_acc.inv;
            tx.probe_todo <= dec_acc.todo;
            tx.grant_m <= dec_acc.grant_m;
            tx.new_state <= dec_acc.state;
            tx.new_mask <= dec_acc.mask;
            tx.phase <= PH_PROBE;
          end else begin
            // Inclusive replacement: ProbeI every holder of the pointed-to
            // entry before reusing its slot.
            tx.slot <= next_ptr;
            tx.repl <= 1'b1;
            tx.probe_line <= dtag[next_ptr];
            tx.probe_inv <= 1'b1;
            tx.probe_todo <= dmask[next_ptr];
            tx.phase <= PH_PROBE;
          end
        end
        PH_PROBE: if (tx.probe_todo == '0) begin
          if (tx.repl) begin  // the old entry is gone: allocate, then the demand
            dvalid[tx.slot] <= 1'b1;
            dtag[tx.slot] <= tx.line;
            dst[tx.slot] <= DIR_U;
            dmask[tx.slot] <= '0;
            next_ptr <= following(tx.slot);
            tx.repl <= 1'b0;
            tx.probe_line <= tx.line;
            tx.probe_inv <= dec_fresh.inv;
            tx.probe_todo <= dec_fresh.todo;
            tx.grant_m <= dec_fresh.grant_m;
            tx.new_state <= dec_fresh.state;
            tx.new_mask <= dec_fresh.mask;
          end else begin
            tx.phase <= PH_MEMRD;  // all probes and writebacks are done
          end
        end else if (probe_valid[pa_next] && probe_ready[pa_next]) begin
          tx.probe_agent <= pa_next;
          tx.probe_todo[pa_next] <= 1'b0;
          tx.phase <= PH_PRESP;
        end
        PH_PRESP: if (presp_hs) begin
          if (ps.op == PROBE_DATA) begin
            wb_line <= ps.addr;
            buf_data <= ps.data;
            tx.phase <= PH_MEMWR;
          end else begin
            tx.phase <= PH_PROBE;  // ProbeDone: next holder, or move on
          end
        end
        PH_MEMWR: if (memreq_hs) tx.phase <= PH_MEMACK;
        PH_MEMACK: if (memresp_hs) begin
          if (tx.op == PUT_M) begin  // the release, after its writeback
            if (rel_mask == '0) begin
              dvalid[tx.slot] <= 1'b0;
              dtag[tx.slot] <= '0;
              dst[tx.slot] <= DIR_U;
            end
            dmask[tx.slot] <= rel_mask;
            tx.phase <= PH_RACK;
          end else begin
            tx.phase <= PH_PRESP;  // the holder's ProbeDone follows its ProbeData
          end
        end
        PH_MEMRD: if (memreq_hs) tx.phase <= PH_MEMDATA;
        PH_MEMDATA: if (memresp_hs) begin
          buf_data <= mem_resp.data;
          tx.phase <= PH_GRANT;
        end
        PH_GRANT: if (grant_hs) tx.phase <= PH_COMMIT;
        PH_COMMIT: if (commit_hs) begin  // publish the proposed entry
          dst[tx.slot] <= tx.new_state;
          dmask[tx.slot] <= tx.new_mask;
          tx.phase <= PH_CACK;
        end
        PH_CACK: if (cack_hs) tx <= '0;
        PH_RACK: if (grant_hs) tx <= '0;
        default: tx <= '0;
      endcase
    end
  end

`ifndef SYNTHESIS
  // A release must name a line this directory tracks, with the releaser
  // registered (the model's "release has no directory coverage" and
  // "releasing agent is not registered"). An unexpected message ends the run.
  a_release_covered: assert property (@(posedge clk) disable iff (rst)
      acc && (rq.op == PUT_S || rq.op == PUT_M) |-> lk_found && dmask[lk_slot][req_sel])
    else $fatal(1, "release of 0x%h by cache %0d: no directory coverage", $sampled(rq.line), $sampled(req_sel));
`endif

endmodule
