// Behavioral one-port memory for simulation, Depth words of Width bits with a
// one-cycle synchronous read, as the synthesis build's fakeram macros
// (asic/table/dgc_sram_1rw.sv). It is stricter than the macro wherever models
// differ, so a design that leans on one model's habits fails here: no reset,
// so contents are X until written; rdata_o is the addressed word in the cycle
// after a read and X in every other cycle (the macro returns the old word on a
// write and holds it while idle); and X on en_i, or on we_i or addr_i while
// enabled, stops the simulation (the macro corrupts its whole array there).
module dgc_sram_1rw #(
  parameter int Depth = 64,
  parameter int Width = 32,
  localparam int AddrWidth = (Depth > 1) ? $clog2(Depth) : 1
) (
  input  logic                 clk_i,
  input  logic                 en_i,
  input  logic                 we_i,
  input  logic [AddrWidth-1:0] addr_i,
  input  logic [    Width-1:0] wdata_i,
  output logic [    Width-1:0] rdata_o
);
  logic [Width-1:0] mem_q[Depth];

  always_ff @(posedge clk_i) begin
    rdata_o <= 'x;
    if (en_i && we_i) begin
      mem_q[addr_i] <= wdata_i;
    end else if (en_i) begin
      rdata_o <= mem_q[addr_i];
    end
  end

`ifndef SYNTHESIS
  always @(posedge clk_i) begin
    if ($isunknown(en_i) || (en_i && $isunknown({we_i, addr_i}))) begin
      $fatal(1, "dgc_sram_1rw: X on en_i, or on we_i or addr_i while enabled");
    end
    if (en_i && int'(addr_i) >= Depth) begin
      $fatal(1, "dgc_sram_1rw: address %0d is past the last word %0d", addr_i, Depth - 1);
    end
  end
`endif
endmodule
