// Binds the line and region SVA checkers into the RTL. The DUT has no debug ports;
// the checkers see its ports and, for the directory, its active transaction
// and that transaction's entry.
//
// A dedicated bindfile module (DV guide), elaborated as a second top level.
// tb/sim/<TEST>/extra-tops names it for vcs.mk. Without that, line_trace_tb
// fails to elaborate, because it reads a signal in the bound directory checker.
module dgc_line_binds;

  bind dgc_line_dir dgc_line_dir_sva u_sva (
    .*,
    .tx_valid_i        (tx_q.valid),
    .tx_requester_i    (tx_q.requester),
    .tx_id_i           (tx_q.id),
    .tx_line_i         (tx_q.line),
    .tx_op_i           (tx_q.op),
    .tx_region_routed_i(tx_q.region_routed),
    .tx_replacement_i  (tx_q.replacement),
    .tx_probe_todo_i   (tx_q.probe_todo),
    .tx_new_state_i    (tx_q.new_state),
    .tx_new_mask_i     (tx_q.new_mask),
    .entry_state_i     (dir_state_q[tx_q.slot]),
    .entry_mask_i      (dir_mask_q[tx_q.slot])
  );

  bind dgc_line_cache dgc_line_cache_sva #(.AgentId(AgentId)) u_sva (.*);

endmodule
