# SystemVerilog lint and formatting with Verible, for the lowRISC style guides.
# Verible checks layout, port suffixes and name styles. _d/_q naming, FSM structure
# and most other rules still need review.
SV_FILES := $(wildcard rtl/*/*.sv tb/agents/*.sv tb/assertions/*.sv tb/dpi/*.sv tb/sim/*/*.sv)
# The formatter breaks multi-line assertions badly, so assertion modules keep
# their hand layout. RTL files guard theirs with // verilog_format: off.
SV_FORMAT_FILES := $(filter-out %_sva.sv,$(SV_FILES))

# column_limit, indentation and wrap are the guide's 100, 2 and 4. Tabular port
# and parameter connections are the guide's; other alignment stays as written.
VERIBLE_FORMAT_FLAGS := --column_limit=100 --indentation_spaces=2 --wrap_spaces=4 \
  --port_declarations_alignment=align --named_port_alignment=align \
  --named_parameter_alignment=align --formal_parameters_alignment=preserve \
  --module_net_variable_alignment=preserve --assignment_statement_alignment=preserve \
  --case_items_alignment=preserve --struct_union_members_alignment=preserve \
  --enum_assignment_statement_alignment=preserve --parameter_declaration_alignment=preserve \
  --formal_parameters_indentation=indent --named_parameter_indentation=indent \
  --named_port_indentation=indent --port_declarations_indentation=indent \
  --compact_indexing_and_selections=true

# The naming rules are off by default in Verible and on here. $test$plusargs is the
# right call for a boolean flag such as +waves, and the guides don't forbid it.
VERIBLE_LINT_FLAGS := --rules=-plusarg-assignment,+port-name-suffix,+signal-name-style,$\
  +struct-union-name-style,+enum-name-style,+parameter-name-style,+typedef-enums,$\
  +typedef-structs-unions

.PHONY: sv-lint sv-format sv-format-check

sv-lint:
	$(VERIBLE_LINT) $(VERIBLE_LINT_FLAGS) $(SV_FILES)

sv-format:
	$(VERIBLE_FORMAT) $(VERIBLE_FORMAT_FLAGS) --inplace $(SV_FORMAT_FILES)

sv-format-check:
	@status=0; for f in $(SV_FORMAT_FILES); do \
	  $(VERIBLE_FORMAT) $(VERIBLE_FORMAT_FLAGS) --verify $$f > /dev/null 2>&1 \
	    || { echo "needs make sv-format: $$f" >&2; status=1; }; \
	done; exit $$status
