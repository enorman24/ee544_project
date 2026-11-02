// Binds the line-mode SVA checkers into the RTL. The DUT has no debug ports;
// the checkers see its ports and, for the directory, its active transaction
// and that transaction's entry.
bind dgc_line_dir dgc_line_dir_sva u_sva (
  .*,
  .tx_valid(tx.valid),
  .tx_requester(tx.requester),
  .tx_id(tx.id),
  .tx_line(tx.line),
  .tx_new_state(tx.new_state),
  .tx_new_mask(tx.new_mask),
  .entry_state(dst[tx.slot]),
  .entry_mask(dmask[tx.slot])
);

bind dgc_line_cache dgc_line_cache_sva #(.AGENT_ID(AGENT_ID)) u_sva (.*);
