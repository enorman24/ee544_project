// One directory table stored as a one-port memory of Sets words, one word per
// set: the set's Ways slots and its replacement state. Every access reads or
// writes a whole set, so replacement state needs no access of its own.
//
// Word, high to low: replacement state (Ways - 1 tree_plru bits, or a
// log2(Ways)-bit round_robin pointer), then slot Ways - 1 down to slot 0. A
// slot, high to low: valid, the type when Pool (1: a region entry), the tag
// field (TagBits), then the body. A pool region entry's tag is the top
// RegionTagBits of the tag field and its body follows it, so the two entry
// types share one slot width (the larger, the smaller zero-padded). Tags are
// trimmed: the set index supplies the unit number's low bits.
//
// The memory reads synchronously, so the lookup outputs describe the word read
// in the previous cycle; the caller holds tag_i and region_i for that cycle.
// They are combinational on the read data, so the lookup path starts at the
// memory's output. A free way is the lowest invalid one under tree_plru and
// the first invalid one from the pointer under round_robin; with none free the
// policy names the victim (dgc_line_dir's allocation rule). repl_o is the
// state after touching the hit way, or on a miss the allocation way.
module dgc_dir_table
  import dgc_pkg::*;
#(
  parameter int Sets = 64,
  parameter int Ways = 4,
  parameter int SlotBits = 32,  // per slot: valid, type when Pool, tag field, body
  parameter int TagBits = 24,   // a line entry's tag, or the table's only tag
  parameter bit Pool = 1'b0,
  parameter int RegionTagBits = TagBits,  // a pool region entry's tag
  parameter bit TreePlru = 1'b1,
  localparam int SetWidth = (Sets > 1) ? $clog2(Sets) : 1,
  localparam int WayWidth = $clog2(Ways),
  localparam int ReplBits = TreePlru ? Ways - 1 : WayWidth,
  localparam int WordBits = Ways * SlotBits + ReplBits
) (
  input  logic                clk_i,
  // One access per cycle: a read, or a write of a whole set.
  input  logic                req_i,
  input  logic                write_i,
  input  logic [SetWidth-1:0] set_i,
  input  logic [WordBits-1:0] wdata_i,
  output logic [WordBits-1:0] rdata_o,
  // The lookup in the cycle after a read.
  input  logic [ TagBits-1:0] tag_i,
  input  logic                region_i,      // Pool: search for a region entry
  output logic                hit_o,
  output logic [WayWidth-1:0] hit_way_o,
  output logic [SlotBits-1:0] hit_slot_o,
  output logic                alloc_free_o,  // the allocation way is invalid
  output logic [WayWidth-1:0] alloc_way_o,
  output logic [SlotBits-1:0] alloc_slot_o,  // the victim, when not free
  output logic [ReplBits-1:0] repl_o
);
  localparam int TypeBits = Pool ? 1 : 0;
  localparam int TagLsb = SlotBits - 1 - TypeBits - TagBits;
  // A region entry's tag leaves these low bits of the tag field to its body.
  localparam logic [TagBits-1:0] RegionIgnore = (TagBits'(1) << (TagBits - RegionTagBits)) - 1'b1;

  if (Ways < 2 || (TreePlru && Ways - 1 > PLRU_NODES) || TagLsb < 0 ||
      RegionTagBits > TagBits || (!Pool && RegionTagBits != TagBits)) begin : g_param_check
    $fatal(1, "dgc_dir_table: ways, slot or tag widths out of range");
  end

  dgc_sram_1rw #(
    .Depth(Sets),
    .Width(WordBits)
  ) u_mem (
    .clk_i,
    .en_i  (req_i),
    .we_i  (write_i),
    .addr_i(set_i),
    .wdata_i,
    .rdata_o
  );

  logic [SlotBits-1:0] slot[Ways];
  logic [ReplBits-1:0] repl;
  logic [Ways-1:0] slot_valid, slot_hit;
  always_comb begin
    repl = rdata_o[WordBits-1-:ReplBits];
    for (int w = 0; w < Ways; w++) begin
      logic [TagBits-1:0] tag_diff;
      logic type_ok;
      slot[w] = rdata_o[w*SlotBits+:SlotBits];
      slot_valid[w] = slot[w][SlotBits-1];
      tag_diff = slot[w][TagLsb+:TagBits] ^ tag_i;
      type_ok = 1'b1;
      if (Pool) begin
        type_ok = slot[w][SlotBits-2] == region_i;
        if (region_i) tag_diff &= ~RegionIgnore;
      end
      slot_hit[w] = slot_valid[w] && type_ok && tag_diff == '0;
    end
  end

  always_comb begin
    hit_o = 1'b0;
    hit_way_o = '0;
    for (int w = Ways - 1; w >= 0; w--) begin
      if (slot_hit[w]) begin
        hit_o = 1'b1;
        hit_way_o = WayWidth'(w);
      end
    end
    alloc_free_o = 1'b0;
    if (TreePlru) begin
      alloc_way_o = WayWidth'(plru_victim(plru_tree_t'(repl), Ways));
      for (int w = Ways - 1; w >= 0; w--) begin
        if (!slot_valid[w]) begin
          alloc_free_o = 1'b1;
          alloc_way_o  = WayWidth'(w);
        end
      end
    end else begin
      alloc_way_o = WayWidth'(repl);
      for (int k = 0; k < Ways; k++) begin
        logic [WayWidth-1:0] w;
        w = WayWidth'((int'(repl) + k) % Ways);
        if (!alloc_free_o && !slot_valid[w]) begin
          alloc_free_o = 1'b1;
          alloc_way_o  = w;
        end
      end
    end
    hit_slot_o   = slot[hit_way_o];
    alloc_slot_o = slot[alloc_way_o];
    // round_robin moves its pointer only on an allocation.
    if (TreePlru) begin
      repl_o =
          ReplBits'(plru_touch(plru_tree_t'(repl), Ways, int'(hit_o ? hit_way_o : alloc_way_o)));
    end else begin
      repl_o = hit_o ? repl : WayWidth'((int'(alloc_way_o) + 1) % Ways);
    end
  end
endmodule
