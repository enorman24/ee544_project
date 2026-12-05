# 20 ns clock, which every asic/ design meets, so Genus sizes for area and the
# designs' areas compare (at 10 ns the pool and the caches miss and Genus
# upsizes them unevenly). The channels' far ends are registered, so each input
# and output gets 2 ns of the cycle for the wire and the other block's logic;
# the directory's lookup, combinational on the request, has the rest.
create_clock -name clk -period 20.0 [get_ports clk_i]
set_clock_uncertainty 0.100 [get_clocks clk]
set_input_delay  2.0 -max -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay 2.0 -max -clock [get_clocks clk] [all_outputs]
set_input_delay  0.0 -min -clock [get_clocks clk] [remove_from_collection [all_inputs] [get_ports clk_i]]
set_output_delay 0.0 -min -clock [get_clocks clk] [all_outputs]
