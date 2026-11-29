# Tool locations for the UW ECE lab machines (from the ee477 Hammer setup).
# Override any of these from the shell or in mk/local.mk (ignored by git).
-include $(ROOT)/mk/local.mk

VCS_HOME ?= /home/projects/ee477.2025wtr/cad/synopsys/vcs/Q-2020.03-SP1
VERDI_HOME ?= /home/projects/ee477.2025wtr/cad/synopsys/verdi/Q-2020.03-SP2-8
SNPSLMD_LICENSE_FILE ?= 27008@synopsysls.s.uw.edu

VCS ?= $(VCS_HOME)/bin/vcs
VERDI ?= $(VERDI_HOME)/bin/verdi
CXX ?= g++
# Not on the lab machines by default; see the README for how to install it.
VERIBLE_FORMAT ?= verible-verilog-format
VERIBLE_LINT ?= verible-verilog-lint
# Traces the programs in workloads/real/ (make real-trace).
VALGRIND ?= valgrind

# VCS runs its own helper tools, so recipes need its bin directory on PATH.
export VCS_HOME VERDI_HOME SNPSLMD_LICENSE_FILE
export PATH := $(VCS_HOME)/bin:$(VERDI_HOME)/bin:$(PATH)
