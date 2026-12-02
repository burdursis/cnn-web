# Baseline and AI64 build entry points. Packaging and persistent device writes are separate explicit targets.
.DEFAULT_GOAL := help
PYTHON ?= python3
VIVADO ?= vivado
VITIS ?= vitis
XSDB ?= xsdb
JOBS ?= 4
APP ?= hello_microblaze
BSP ?= build/boot/current/vitis/nexys_a7_platform/microblaze_0/standalone_microblaze_0/bsp
export VIVADO VITIS XSDB JOBS APP

.PHONY: help project hardware xsa firmware download clean
help:
	@echo 'AI64: accelerator-hardware, accelerator-platform, accelerator-firmware, accelerator-release, accelerator-test, mnist-board-test'
	@echo 'AI64 QSPI: accelerator-flash-image (package), accelerator-flash-program (write), accelerator-flash-verify, accelerator-flash-boot'
	@echo 'HTTP: web-assets, http-test, http-lwip-test, http-browser-test, http-board-test; firmware is part of make boot'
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

.PHONY: web-assets http-test http-lwip-test http-browser-test http-board-test
web-assets:
	@$(PYTHON) tools/embed_web.py
http-test:
	@$(PYTHON) tests/run_host_tests.py --sanitize
http-lwip-test:
	@$(PYTHON) tests/run_host_tests.py --sanitize --bsp "$(BSP)"
http-browser-test:
	@$(PYTHON) tests/test_browser.py
http-board-test:
	@$(PYTHON) tools/test_http_board.py

# These stages are isolated from the preserved QSPI build. None programs flash.
.PHONY: accelerator-hardware accelerator-platform accelerator-firmware accelerator-release accelerator-flash-image accelerator-flash-program accelerator-flash-verify accelerator-flash-boot accelerator-test mnist-board-test
accelerator-hardware:
	@$(PYTHON) tools/accelerator_build.py hardware
accelerator-platform:
	@$(PYTHON) tools/accelerator_build.py platform
accelerator-firmware:
	@$(PYTHON) tools/export_lenet_assets.py --check
	@$(PYTHON) tools/embed_web.py --check
	@$(PYTHON) tools/accelerator_build.py firmware
accelerator-release:
	@$(PYTHON) tools/accelerator_build.py release
accelerator-flash-image:
	@$(PYTHON) tools/accelerator_build.py flash-image
accelerator-flash-program:
	@BOOT_BUILD_DIR="$(CURDIR)/build/accelerator" tools/program_flash.sh program
accelerator-flash-verify:
	@BOOT_BUILD_DIR="$(CURDIR)/build/accelerator" tools/program_flash.sh verify
accelerator-flash-boot:
	@BOOT_BUILD_DIR="$(CURDIR)/build/accelerator" tools/program_flash.sh boot
# RTL tests first generate the sanitized host oracle and production MMIO replay.
accelerator-test:
	@$(PYTHON) tools/export_lenet_assets.py --check
	@$(PYTHON) tests/test_ai_tile.py
mnist-board-test:
	@$(PYTHON) tools/test_mnist_board.py
