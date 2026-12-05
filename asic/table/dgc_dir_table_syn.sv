// Synthesis top for one table point: dgc_dir_table with every input and output
// registered, so the only timing paths are register to memory, memory through
// the lookup to register, and register to register. The parameters come from
// the point's generated dgc_table_point_pkg (asic/table/points.py).
//
// Cycle 0: the request is registered. Cycle 1: the memory reads (or writes)
// the set, and the tag moves to the compare stage. Cycle 2: the lookup on the
// read word is registered.
module dgc_dir_table_syn
  import dgc_table_point_pkg::*;
#(
  localparam int SetWidth = (Sets > 1) ? $clog2(Sets) : 1,
  localparam int WayWidth = $clog2(Ways),
  localparam int ReplBits = Ways - 1,
  localparam int WordBits = Ways * SlotBits + ReplBits
) (
  input  logic                clk_i,
  input  logic                rst_ni,
  input  logic                req_i,
  input  logic                write_i,
  input  logic [SetWidth-1:0] set_i,
  input  logic [WordBits-1:0] wdata_i,
  input  logic [ TagBits-1:0] tag_i,
  input  logic                region_i,
  output logic                hit_o,
  output logic [WayWidth-1:0] hit_way_o,
  output logic [SlotBits-1:0] hit_slot_o,
  output logic                alloc_free_o,
  output logic [WayWidth-1:0] alloc_way_o,
  output logic [SlotBits-1:0] alloc_slot_o,
  output logic [ReplBits-1:0] repl_o
);
  logic req_q, write_q, region_q, region_cmp_q;
  logic [SetWidth-1:0] set_q;
  logic [WordBits-1:0] wdata_q, rdata;
  logic [TagBits-1:0] tag_q, tag_cmp_q;
  logic hit, alloc_free;
  logic [WayWidth-1:0] hit_way, alloc_way;
  logic [SlotBits-1:0] hit_slot, alloc_slot;
  logic [ReplBits-1:0] repl;

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      req_q <= 1'b0;
    end else begin
      req_q <= req_i;
    end
  end

  always_ff @(posedge clk_i) begin
    write_q <= write_i;
    set_q <= set_i;
    wdata_q <= wdata_i;
    tag_q <= tag_i;
    region_q <= region_i;
    tag_cmp_q <= tag_q;
    region_cmp_q <= region_q;
    hit_o <= hit;
    hit_way_o <= hit_way;
    hit_slot_o <= hit_slot;
    alloc_free_o <= alloc_free;
    alloc_way_o <= alloc_way;
    alloc_slot_o <= alloc_slot;
    repl_o <= repl;
  end

  dgc_dir_table #(
    .Sets         (Sets),
    .Ways         (Ways),
    .SlotBits     (SlotBits),
    .TagBits      (TagBits),
    .Pool         (Pool),
    .RegionTagBits(RegionTagBits),
    .TreePlru     (1'b1)
  ) u_table (
    .clk_i,
    .req_i       (req_q),
    .write_i     (write_q),
    .set_i       (set_q),
    .wdata_i     (wdata_q),
    .rdata_o     (rdata),
    .tag_i       (tag_cmp_q),
    .region_i    (region_cmp_q),
    .hit_o       (hit),
    .hit_way_o   (hit_way),
    .hit_slot_o  (hit_slot),
    .alloc_free_o(alloc_free),
    .alloc_way_o (alloc_way),
    .alloc_slot_o(alloc_slot),
    .repl_o      (repl)
  );
endmodule
