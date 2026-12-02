# Purpose: Create the matched standalone platform/BSP and compile BRAM loader plus DDR application in an isolated workspace.
"""Run with Vitis 2025.2 -s; the build wrapper supplies absolute input paths."""
import os
from pathlib import Path
import signal
import vitis

ROOT = Path(__file__).resolve().parents[2]
WORK = Path(os.environ["BOOT_WORKSPACE"])
XSA = Path(os.environ["BOOT_XSA"])
DOMAIN = "standalone_microblaze_0"
NAMES = ("fpga_bootloader", "ddr_firmware")


def startup_timeout(*_):
    raise RuntimeError("Vitis server startup timed out")


def main():
    signal.signal(signal.SIGALRM, startup_timeout)
    signal.alarm(60)
    client = vitis.create_client()
    signal.alarm(0)
    try:
        client.set_workspace(path=str(WORK))
        stage = os.environ.get("BOOT_VITIS_STAGE", "all")
        xpfm = WORK / "nexys_a7_platform/export/nexys_a7_platform/nexys_a7_platform.xpfm"
        if stage in ("all", "platform"):
            platform = client.create_platform_component(
                name="nexys_a7_platform", hw_design=str(XSA), os="standalone",
                cpu="microblaze_0", domain_name=DOMAIN, compiler="gcc")
            domain = platform.get_domain(name=DOMAIN)
            domain.set_lib(lib_name="lwip220")
            domain.set_config(option="lib", lib_name="lwip220", param="lwip220_no_sys_no_timers", value="false")
            platform.build()
            if not xpfm.is_file():
                raise RuntimeError("standalone platform build failed")
        if stage in ("all", "apps"):
            for name in NAMES:
                if (WORK / name / "vitis-comp.json").is_file():
                    app = client.get_component(name=name)
                else:
                    app = client.create_app_component(name=name, platform=str(xpfm), domain=DOMAIN)
                app.import_files(from_loc=str(ROOT / "firmware/apps" / name / "src"), dest_dir_in_cmp="src")
                app.import_files(from_loc=str(ROOT / "firmware/boot_common"), dest_dir_in_cmp="src")
                app.import_files(from_loc=os.environ["BOOT_GENERATED"], files=["boot_layout.h"], dest_dir_in_cmp="src")
                app.build()
                if not (WORK / name / "build" / (name + ".elf")).is_file():
                    raise RuntimeError(f"Vitis did not build {name}")
    finally:
        vitis.dispose()


if __name__ == "__main__":
    main()
