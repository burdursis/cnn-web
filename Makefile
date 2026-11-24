.DEFAULT_GOAL := help
PYTHON ?= python3
VIVADO ?= vivado
VITIS ?= vitis
XSDB ?= xsdb
JOBS ?= 4
APP ?= hello_microblaze
export VIVADO VITIS XSDB JOBS APP

.PHONY: help project hardware xsa firmware download clean
help:
	@echo 'Standalone QSPI: boot, boot-hardware, boot-test, boot-board-test, flash-program, flash-verify, flash-boot'
	@echo 'project: recreate/validate BD; hardware: build bitstream; xsa: export hardware'
	@echo 'firmware: build standalone platform/app; download: program board and run ELF'
	@echo 'APP=axi_diag: build or download the AXI probe in its own build/axi_diag tree'
	@echo 'clean: delete only this repository build directory'
	@echo 'Overrides: VIVADO=/path/to/vivado VITIS=/path/to/vitis XSDB=/path/to/xsdb JOBS=4'
project hardware xsa firmware download clean:
	@$(PYTHON) tools/build.py $@

.PHONY: boot boot-hardware boot-test boot-board-test flash-program flash-verify flash-boot
boot:
	@tools/build_boot.sh
boot-hardware:
	@tools/build_boot.sh hardware
boot-test:
	@$(PYTHON) -m unittest discover -s tools/tests -p 'test_boot.py' -v
boot-board-test:
	@tools/test_board.sh
flash-program:
	@tools/program_flash.sh program
flash-verify:
	@tools/program_flash.sh verify
flash-boot:
	@tools/program_flash.sh boot
