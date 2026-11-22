# Build and board workflow

Use Linux, GNU Make, Python 3.9+, Vivado 2025.2 with Artix-7 support, and Vitis
2025.2 with its bundled MicroBlaze compiler/CMake/Ninja/SDT tools. No Python
packages need to be installed separately. Source the vendor environment or pass
absolute executable paths using `VIVADO`, `VITIS` and `XSDB`. The download script
uses the Tcl XSDB executable supplied at `Vivado/bin/xsdb` in this installation;
Vitis 2025.2 also includes a different Python XSDB API. Set `XSDB` explicitly if
needed; this script must run in Tcl XSDB. The scripts contain
no installation location or username. Tool installation paths with spaces may
be limited by vendor launch scripts; prefer paths without spaces.

1. Run `make project` to create `build/hardware/artix7_cnn.xpr` and validate the
   Block Design. This regenerates the hardware project and discards any prior
   generated hardware runs in build/. To preserve GUI edits, first export and
   review them into source Tcl. The project step does not count as a completed
   bitstream build.
2. Run `make hardware JOBS=4` for generation, synthesis, implementation and
   bitstream generation. It uses the original default synthesis/implementation
   strategies without the original incremental checkpoint. Review
   `build/reports/timing_summary.rpt`, `drc.rpt`, and `utilization.rpt`.
   Failed runs or negative worst setup/hold slack cause a nonzero exit.
3. Run `make xsa`. It ensures a current successful hardware build, opens the
   implementation, and runs `write_hw_platform -fixed -include_bit -force`.
   Output: `build/export/design_1_wrapper.xsa`.
4. Run `make firmware`. It ensures the XSA, recreates `build/vitis/`, creates
   `nexys_a7_platform` with processor `microblaze_0`, OS `standalone`, GCC and
   domain `standalone_microblaze_0`, then builds the platform and application.
   Output: `build/firmware/hello_microblaze.elf`. Application source and linker
   inputs are copied into the build workspace, so generated edits stay there.
5. Start the vendor `hw_server` in a separate terminal. Connect the board, open
   the serial terminal, and run `make download` to program/run it with XSDB.
   Override `HW_SERVER_URL` for an existing remote server if needed. The script
   expects exactly one Artix-7 100T device and one MicroBlaze debug target.
6. Confirm the startup message and increasing counter at 115200 8N1, without
   hardware/software flow control. Choose the actual USB serial device shown by
   your OS; it is not hardcoded. A terminal such as picocom can be used:
   `picocom -b 115200 --flow n /dev/ttyUSB1` (replace the device).

The helper records logs in build/. Vitis server startup is limited to 90 seconds;
if startup fails, inspect `build/firmware.log` and confirm that the environment
allows a local gRPC server. A restricted execution sandbox may require running
the Vitis build with local-socket access. `make hardware` reuses a successful build
only when the hardware source fingerprint matches. Source changes trigger a
fresh hardware project; `make firmware` always recreates the Vitis workspace.
Build targets must run sequentially. `make clean` checks that build/ is not a
symlink before removing it; it has no configurable deletion root. Tool caches,
reports, XSA, ELF and bitstream stay
under build/ and are ignored.

For a direct Tcl invocation, run Vivado from a build directory so its own logs
and `.Xil` stay there. The scripts themselves find the repository from their
location, not the process working directory. The generated BD procedure is
called by `create_project.tcl`, rather than being a standalone project script.

For Vitis GUI fallback, run the 2025.2 IDE with workspace `build/vitis-manual`
(for example `vitis -w "$PWD/build/vitis-manual"` from the repository). Set
`XILINX_VITIS_DATA_DIR` to a directory under build/ when the user configuration
directory is unavailable. Choose File → New Component → Platform, name it
`nexys_a7_platform`, select `build/export/design_1_wrapper.xsa`, processor
`microblaze_0`, standalone OS and domain `standalone_microblaze_0`, GCC. Build
the platform. In BSP settings verify stdin and stdout are `axi_uartlite_0`.
Choose File → New Component → Application, name it `hello_microblaze`, select
the exported platform and domain, and choose Empty Application. Import/copy
`firmware/apps/hello_microblaze/src/` into the component's `src/`, replacing its
template CMake/UserConfig/linker inputs. Keep `lscript.ld` selected in linker
settings. Build, then use the generated ELF with the XSDB procedure below.
Do not import the old `app.yaml`, compiler databases or workspace metadata;
those contain machine-specific paths.

To download a GUI-built ELF, run `xsdb firmware/scripts/download.tcl
build/hardware/artix7_cnn.runs/impl_1/design_1_wrapper.bit <path-to-built.elf>`.
For interactive debugging use XSDB `connect`, `targets`, select the MicroBlaze
target shown, `stop`, `rrd`, `bpadd -addr &main`, `con`, and `bpremove -all`.
Use `dow <elf>` after stopping/resetting when rebuilding firmware. A board reset
does not embed the new ELF into the bitstream; this workflow downloads it into
BRAM through JTAG after FPGA programming.

Portability constraints: require tool version 2025.2; do not silently upgrade IP.
The Tcl scripts preserve the versioned IP selections, address map and clock
configuration. Builds need no board-store download or custom IP. Timing and
placement can differ between builds; bit-for-bit bitstream identity is not
guaranteed.
Other operating systems and newer tool releases are untested.

The Vitis automation uses APIs present in the installed 2025.2
`cli/vitis/cli_client.py`, `component.py`, and `platform_component.py`, and matches
the original workspace's recorded Python journal. The installed launcher
confirms `vitis -s <python_script>` support. Relevant vendor references:
[Vivado BD source management (UG892, 2025.2)](https://docs.amd.com/r/2025.2-English/ug892-vivado-design-flows-overview/BD),
[creating a Vitis application (UG1400, 2025.2)](https://docs.amd.com/r/2025.2-English/ug1400-vitis-embedded/Creating-an-Application-Component),
[platform creation tutorial (2025.2)](https://docs.amd.com/r/2025.2-English/Vitis-Tutorials-AI-Engine-Development/Step-2-Build-the-Platform-in-the-Vitis-Software-Platform).

## Vitis IDE Run: missing Tcl debugger entry points

On the inspected installation, IDE Run waited 180 seconds for XSDB, then failed
with `Cannot run program "xsct": No such file or directory`. The IDE's own
XSDB Console task invokes `Vitis/bin/xsdb` and sources
`Vitis/scripts/xsdb/xsdb/xsdb-server.tcl`; both entry points were absent, although
the matching Tcl debugger and server scripts existed in sibling `Vivado/`.
The Python XSDB package does not provide those Tcl entry points. The working
terminal download therefore did not establish that the IDE's debugger could
start.

`tools/repair_vitis_debugger.py` provides a compatibility repair for this
specific 2025.2 installation layout. First inspect, without modifying anything:

```sh
python3 tools/repair_vitis_debugger.py --toolchain-root /path/to/2025.2
```

`--stage` creates a test tree under build/vitis-debug-compat/2025.2. The tested
`--install` mode creates only two previously absent entries in the vendor
installation: a small `Vitis/bin/xsdb` shell launcher executing the sibling
`Vivado/bin/xsdb`, and a relative `Vitis/scripts/xsdb` symlink to the existing
Vivado scripts. The shell launcher is necessary because a direct executable
symlink would make the vendor launcher look for its loader under Vitis.
The repair refuses to overwrite different existing files. It adds no XSCT
project-management commands, changes no FPGA configuration and requires no
firmware rebuild.

Applying `--install` writes outside this repository and requires approval and
write permission to the tool installation. This compatibility repair was applied
with approval on 2026-11-23. Both the staged and installed paths successfully
started the Tcl XSDB server and printed its server URL; the installed-path check
also printed `VITIS_XSDB_STARTUP_OK`. No device was programmed by those checks.
This is a local compatibility repair, not a claim of an AMD-supported installer
repair procedure. A future vendor reinstall/update may replace these entries.

After applying it, save edits, fully close Vitis, and reopen the same
build/vitis workspace. Select `hello_microblaze` and retry its existing hardware
Run configuration. Check the XSDB Console and `_ide/logs/vitis.log` for any
subsequent connection/device error. The IDE's complete physical-board Run path
still requires a new Run attempt; the verified repair covers debugger startup.
