// Ready/valid rules for one channel (protocol "Logical interfaces and
// backpressure"): valid must not depend on ready, so once raised it stays up
// until the handshake, and the payload stays stable while stalled. Valid,
// ready and a valid payload must never be X or Z. Every failure is $fatal, so
// make sim can't print PASS after one.
module dgc_chan_sva #(
  parameter int W = 1,
  parameter string NAME = "channel"
) (
  input logic         clk,
  input logic         rst,
  input logic         valid,
  input logic         ready,
  input logic [W-1:0] payload
);
  a_valid_held: assert property (@(posedge clk) disable iff (rst) valid && !ready |=> valid)
    else $fatal(1, "%s (%m): valid dropped before its handshake", NAME);
  a_payload_stable: assert property (@(posedge clk) disable iff (rst) valid && !ready |=> $stable(payload))
    else $fatal(1, "%s (%m): payload changed while stalled", NAME);
  a_known: assert property (@(posedge clk) disable iff (rst) !$isunknown({valid, ready}))
    else $fatal(1, "%s (%m): valid or ready is X/Z", NAME);
  a_payload_known: assert property (@(posedge clk) disable iff (rst) valid |-> !$isunknown(payload))
    else $fatal(1, "%s (%m): payload is X/Z while valid", NAME);
endmodule
