.DEFAULT_GOAL := help
PYTHON ?= python3
VIVADO ?= vivado
VITIS ?= vitis
XSDB ?= xsdb
JOBS ?= 4
export VIVADO VITIS XSDB JOBS

.PHONY: help project hardware xsa firmware download clean
help:
	@echo 'project: recreate/validate BD; hardware: build bitstream; xsa: export hardware'
	@echo 'firmware: build standalone platform/app; download: program board and run ELF'
	@echo 'clean: delete only this repository build directory'
	@echo 'Overrides: VIVADO=/path/to/vivado VITIS=/path/to/vitis XSDB=/path/to/xsdb JOBS=4'
project hardware xsa firmware download clean:
	@$(PYTHON) tools/build.py $@
