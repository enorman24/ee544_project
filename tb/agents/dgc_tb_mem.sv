// Testbench backing memory (decision 0003 section 2). A sparse array of
// lines, zero at reset (protocol cold reset), serving one operation at a time.
//
// Seeded timing (+ntb_random_seed): after each accepted request, ready stays
// low for 0..F-1 cycles; each response comes 1..F cycles after acceptance and
// is held until accepted. F is the protocol's fairness bound and goes into
// the result.
//
// Every accepted MemWrite is logged to the model comparison (dgc_mem_write)
// from the same handshake that stores it, as the DPI adapter requires.
module dgc_tb_mem
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;
#(
  parameter int F = 8
) (
  input  logic      clk,
  input  logic      rst,
  input  logic      mem_req_valid,
  output logic      mem_req_ready,
  input  mem_req_t  mem_req,
  output logic      mem_resp_valid,
  input  logic      mem_resp_ready,
  output mem_resp_t mem_resp,
  output logic      idle  // no operation accepted and unanswered
);
  line_data_t mem[addr_t];
  int unsigned stall;    // cycles until ready
  int unsigned latency;  // cycles until the response
  logic busy;

  assign mem_req_ready = !busy && stall == 0;
  assign idle = !busy;

  always @(posedge clk) begin
    if (rst) begin
      mem.delete();
      busy <= 1'b0;
      stall <= $urandom_range(F - 1, 0);
      latency <= 0;
      mem_resp_valid <= 1'b0;
      mem_resp <= '0;
    end else if (!busy) begin
      if (mem_req_valid && mem_req_ready) begin
        mem_resp <= '0;
        mem_resp.requester <= mem_req.requester;
        mem_resp.id <= mem_req.id;
        mem_resp.line <= mem_req.line;
        if (mem_req.op == MEM_WRITE) begin
          mem[mem_req.line] = mem_req.data;
          if (dgc_mem_write(longint'(mem_req.line), mem_req.data, LINE_BYTES) != 0)
            $fatal(1, "%s", dgc_last_error());
          mem_resp.op <= MEM_ACK;
        end else begin
          mem_resp.op <= MEM_DATA;
          mem_resp.data <= mem.exists(mem_req.line) ? mem[mem_req.line] : '0;
        end
        busy <= 1'b1;
        latency <= $urandom_range(F, 1);
        stall <= $urandom_range(F - 1, 0);
      end else if (stall != 0) begin
        stall <= stall - 1;
      end
    end else if (!mem_resp_valid) begin
      if (latency <= 1) mem_resp_valid <= 1'b1;
      else latency <= latency - 1;
    end else if (mem_resp_ready) begin
      mem_resp_valid <= 1'b0;
      mem_resp <= '0;
      busy <= 1'b0;
    end
  end

endmodule
