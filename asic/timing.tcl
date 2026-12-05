# Run from syn-rundir after `make syn`: reloads the mapped design and reports the
# paths the flow's own worst-path report mixes together. reg2reg is the state
# machine's own path; in2reg includes the lookup, combinational on the request.
read_db pre_write_outputs
report_timing -from [all_registers] -to [all_registers] > reports/extra/reg2reg.rpt
report_timing -from [remove_from_collection [all_inputs] [get_ports {clk_i rst_ni}]] \
  -to [all_registers] > reports/extra/in2reg.rpt
report_timing -from [all_registers] -to [all_outputs] > reports/extra/reg2out.rpt
report_power > reports/extra/power.rpt
quit
