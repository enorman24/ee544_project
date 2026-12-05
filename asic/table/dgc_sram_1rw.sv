// Synthesis build of the one-port memory (simulation uses
// rtl/directory/dgc_sram_1rw.sv): the word is cut into equal banks of BaseJump
// bsg_mem_1rw_sync, which the flow swaps for fakeram_d<Depth>_w<BankWidth>
// macros when the design lists that shape (asic/table/points.py lists them).
// The banks share one address and enable, so this stays one wide memory; every
// access reads or writes the whole word, and the last bank's spare bits are
// padding. Bank widths are whole bytes, as CACTI costs them, and no wider than
// fakeram can pin out at the depth (probed with the course's 700 nm pin pitch:
// 64 bits at 64 words, 144 at 128, 256 from 256 words). Below 64 words CACTI
// finds no organization, so one bank stays BaseJump's flip-flop model.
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
  localparam bit Macro = Depth >= 64;
  localparam int MaxBankWidth = (Depth >= 256) ? 256 : (Depth >= 128) ? 144 : 64;
  localparam int Banks = Macro ? (Width + MaxBankWidth - 1) / MaxBankWidth : 1;
  localparam int BankWidth = Macro ? ((Width + Banks - 1) / Banks + 7) / 8 * 8 : Width;

  logic [Banks*BankWidth-1:0] wdata_banks, rdata_banks;
  assign wdata_banks = (Banks * BankWidth)'(wdata_i);
  assign rdata_o = rdata_banks[Width-1:0];

  for (genvar b = 0; b < Banks; b++) begin : g_bank
    bsg_mem_1rw_sync #(
      .width_p          (BankWidth),
      .els_p            (Depth),
      .latch_last_read_p(1)
    ) u_bank (
      .clk_i,
      .reset_i(1'b0),
      .data_i (wdata_banks[b*BankWidth+:BankWidth]),
      .addr_i,
      .v_i    (en_i),
      .w_i    (we_i),
      .data_o (rdata_banks[b*BankWidth+:BankWidth])
    );
  end
endmodule
