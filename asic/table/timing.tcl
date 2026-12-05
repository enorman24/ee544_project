# Run from a point's syn-rundir after `make syn` (asic/table/table.mk): reloads
# the mapped design and reports the paths apart. lookup.rpt starts at the
# macros (clock to read data, then the tag compare, way select and replacement
# update to a register); to_macro.rpt ends at their pins; reg2reg.rpt is the
# worst register-to-register path, macros counted as registers. A point whose
# table stays flip-flops has no macro, so its lookup.rpt says so.
read_db pre_write_outputs
set macros [get_db insts -if {.base_cell.name == fakeram*}]
if {[llength $macros] > 0} {
  report_timing -from $macros > reports/extra/lookup.rpt
  report_timing -to $macros > reports/extra/to_macro.rpt
} else {
  set f [open reports/extra/lookup.rpt w]
  puts $f "no macro: the table is flip-flops"
  close $f
}
report_timing -from [all_registers] -to [all_registers] > reports/extra/reg2reg.rpt
quit
