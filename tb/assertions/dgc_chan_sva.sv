// Ready/valid rules for one channel (protocol "Logical interfaces and
// backpressure"): valid must not depend on ready, so once raised it stays up
// until the handshake, and the payload stays stable while stalled. Valid,
// ready and a valid payload must never be X or Z. Every failure is $fatal, so
// make sim can't print PASS after one.
//
// Exception to the lowRISC DV guide: full assert statements, not its ASSERT
// macros. Those report through $error with a generated message, and this project
// needs $fatal and messages with values. The same applies to the other *_sva modules.
module dgc_chan_sva #(
  parameter int Width = 1,
  parameter string Name = "channel"
) (
  input logic             clk_i,
  input logic             rst_ni,
  input logic             valid_i,
  input logic             ready_i,
  input logic [Width-1:0] payload_i
);
  ValidHeld_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      valid_i && !ready_i |=> valid_i)
    else $fatal(1, "%s (%m): valid dropped before its handshake", Name);
  PayloadStable_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      valid_i && !ready_i |=> $stable(payload_i))
    else $fatal(1, "%s (%m): payload changed while stalled", Name);
  Known_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      !$isunknown({valid_i, ready_i}))
    else $fatal(1, "%s (%m): valid or ready is X/Z", Name);
  PayloadKnown_A: assert property (@(posedge clk_i) disable iff (!rst_ni)
      valid_i |-> !$isunknown(payload_i))
    else $fatal(1, "%s (%m): payload is X/Z while valid", Name);
endmodule
