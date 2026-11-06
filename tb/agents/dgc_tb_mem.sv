// Testbench backing memory. A sparse array of lines, zero at reset (protocol
// cold reset), serving one operation at a time.
//
// Seeded timing (+ntb_random_seed): after each accepted request, ready stays
// low for 0..FairnessBound-1 cycles; each response comes 1..FairnessBound cycles
// after acceptance and is held until accepted. FairnessBound is the protocol's
// fairness bound and goes into the result.
//
// Every accepted MemWrite is logged to the model comparison (dgc_mem_write)
// from the same handshake that stores it, as the DPI adapter requires.
module dgc_tb_mem
  import dgc_pkg::*;
  import dgc_dpi_pkg::*;
#(
  parameter int FairnessBound = 8
) (
  input  logic      clk_i,
  input  logic      rst_ni,
  input  logic      mem_req_valid_i,
  output logic      mem_req_ready_o,
  input  mem_req_t  mem_req_i,
  output logic      mem_resp_valid_o,
  input  logic      mem_resp_ready_i,
  output mem_resp_t mem_resp_o,
  output logic      idle_o             // no operation accepted and unanswered
);
  line_data_t mem[addr_t];
  int unsigned stall;    // cycles until ready
  int unsigned latency;  // cycles until the response
  logic busy;

  assign mem_req_ready_o = !busy && stall == 0;
  assign idle_o = !busy;

  // Testbench only, so reset is sampled at the clock: an asynchronous reset
  // would add a $urandom draw at time 0 and change every seed's timing.
  always @(posedge clk_i) begin
    if (!rst_ni) begin
      mem.delete();
      busy <= 1'b0;
      stall <= $urandom_range(FairnessBound - 1, 0);
      latency <= 0;
      mem_resp_valid_o <= 1'b0;
      mem_resp_o <= '0;
    end else if (!busy) begin
      if (mem_req_valid_i && mem_req_ready_o) begin
        mem_resp_o <= '0;
        mem_resp_o.requester <= mem_req_i.requester;
        mem_resp_o.id <= mem_req_i.id;
        mem_resp_o.line <= mem_req_i.line;
        if (mem_req_i.op == MEM_WRITE) begin
          mem[mem_req_i.line] = mem_req_i.data;
          if (c_dpi_dgc_mem_write(longint'(mem_req_i.line), mem_req_i.data, LINE_BYTES) != 0) begin
            $fatal(1, "%s", c_dpi_dgc_last_error());
          end
          mem_resp_o.op <= MEM_ACK;
        end else begin
          mem_resp_o.op <= MEM_DATA;
          mem_resp_o.data <= mem.exists(mem_req_i.line) ? mem[mem_req_i.line] : '0;
        end
        busy <= 1'b1;
        latency <= $urandom_range(FairnessBound, 1);
        stall <= $urandom_range(FairnessBound - 1, 0);
      end else if (stall != 0) begin
        stall <= stall - 1;
      end
    end else if (!mem_resp_valid_o) begin
      if (latency <= 1) begin
        mem_resp_valid_o <= 1'b1;
      end else begin
        latency <= latency - 1;
      end
    end else if (mem_resp_ready_i) begin
      mem_resp_valid_o <= 1'b0;
      mem_resp_o <= '0;
      busy <= 1'b0;
    end
  end

endmodule
