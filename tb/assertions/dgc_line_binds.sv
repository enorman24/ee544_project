// Binds the line and region SVA checkers into the RTL. The DUT has no debug ports;
// the checkers see its ports and, for the directory, its active transaction
// and that transaction's entry.
//
// A dedicated bindfile module (DV guide), elaborated as a second top level.
// tb/sim/<TEST>/extra-tops names it for vcs.mk. Without that, line_trace_tb
// fails to elaborate, because it reads a signal in the bound directory checker.
module dgc_line_binds;

  // verilog_format: off (the formatter breaks multi-line port expressions badly)
  bind dgc_line_dir dgc_line_dir_sva u_sva (
    .*,
    .tx_valid_i        (tx_q.valid),
    .tx_requester_i    (tx_q.requester),
    .tx_id_i           (tx_q.id),
    .tx_line_i         (tx_q.line),
    .tx_op_i           (tx_q.op),
    .tx_region_routed_i(tx_q.region_routed),
    .tx_replacement_i  (tx_q.replacement),
    .tx_sweep_i        (tx_q.sweep),
    .tx_probe_todo_i   (tx_q.probe_todo),
    .tx_new_state_i    (tx_q.new_state),
    .tx_new_mask_i     (tx_q.new_mask),
    // A sectored entry's state is the target line's bits (protocol "Sectored
    // state"); its dir_state and dir_mask stay {U, {}}. In dual mode's shared
    // pool dir_state_q and dir_mask_q are the line view of the pool's slots, so
    // these see a pool line entry.
    .entry_state_i     (!SECTORED ? dir_state_q[tx_q.slot] :
                        dir_line_m_q[tx_q.slot][sector_of(tx_q.line)] ? DIR_M :
                        dir_line_mask_q[tx_q.slot][sector_of(tx_q.line)] != '0 ? DIR_S : DIR_U),
    .entry_mask_i      (!SECTORED ? dir_mask_q[tx_q.slot] :
                        dir_line_mask_q[tx_q.slot][sector_of(tx_q.line)]),
    .tx_transfer_i     (tx_q.transfer),
    .region_victim_done_i(region_victim_done),
    .region_presence_i (region_presence_q[tx_q.region_slot]),
    .region_presence_next_i(region_presence_d[tx_q.region_slot])
  );
  // verilog_format: on

  bind dgc_line_cache dgc_line_cache_sva #(.AgentId(AgentId)) u_sva (.*);

endmodule
