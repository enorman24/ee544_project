// Simulator flow check. Not a protocol test: it exercises a clock, a counter,
// one DPI-C call into C++17 code, waveform dumping, and the PASS token that
// `make sim` checks.
module smoke_tb;
  import "DPI-C" dgc_smoke_increment = function int c_dpi_dgc_smoke_increment(input int value);

  logic clk = 1'b0;
  logic [7:0] count = '0;

  always #5 clk = ~clk;
  always_ff @(posedge clk) count <= count + 8'd1;

  initial begin
    if ($test$plusargs("waves")) begin
`ifdef DGC_FSDB
      $fsdbDumpfile("waves.fsdb");
      $fsdbDumpvars(0, smoke_tb);
`else
      $dumpfile("waves.vcd");
      $dumpvars(0, smoke_tb);
`endif
    end

    repeat (10) @(posedge clk);
    #1;
    if (count != 8'd10) $fatal(1, "counter: expected 10, got %0d", count);
    if (c_dpi_dgc_smoke_increment(41) != 42) $fatal(1, "DPI-C call returned the wrong value");

    $display("DGC_RESULT: PASS");
    $finish;
  end
endmodule
