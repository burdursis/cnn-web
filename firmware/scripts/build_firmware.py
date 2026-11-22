"""Run with Vitis 2025.2: vitis -s firmware/scripts/build_firmware.py."""
from pathlib import Path
import shutil
import signal
import vitis

root = Path(__file__).resolve().parents[2]
build = root / "build"
workspace = build / "vitis"
xsa = build / "export/design_1_wrapper.xsa"
if build.is_symlink() or workspace.is_symlink():
    raise RuntimeError("Refusing symlinked build/workspace directory")
if not xsa.is_file():
    raise RuntimeError("Missing XSA; run make xsa first")
if workspace.exists() and any(workspace.iterdir()):
    raise RuntimeError("Use make firmware to regenerate the isolated workspace")
def startup_timeout(signum, frame):
    raise RuntimeError("Vitis server did not start within 90 seconds. Check local socket permissions and the Vitis installation; see build/firmware.log.")


# The 2025.2 client can wait indefinitely when its server exits before publishing
# a port. Bound that startup phase on the supported Linux host.
previous_handler = signal.signal(signal.SIGALRM, startup_timeout)
signal.alarm(90)
try:
    client = vitis.create_client()
finally:
    signal.alarm(0)
    signal.signal(signal.SIGALRM, previous_handler)
try:
    client.set_workspace(path=str(workspace))
    platform = client.create_platform_component(
        name="nexys_a7_platform", hw_design=str(xsa), os="standalone",
        cpu="microblaze_0", domain_name="standalone_microblaze_0", compiler="gcc")
    print("Platform build status:", platform.build(), flush=True)
    xpfm = workspace / "nexys_a7_platform/export/nexys_a7_platform/nexys_a7_platform.xpfm"
    if not xpfm.is_file():
        raise RuntimeError("Platform build did not produce an XPFM")
    app = client.create_app_component(name="hello_microblaze", platform=str(xpfm),
                                      domain="standalone_microblaze_0")
    app.import_files(from_loc=str(root / "firmware/apps/hello_microblaze/src"),
                     dest_dir_in_cmp="src")
    print("Application build status:", app.build(), flush=True)
    elfs = list((workspace / "hello_microblaze/build").rglob("hello_microblaze.elf"))
    if len(elfs) != 1:
        raise RuntimeError(f"Expected one built ELF, found {elfs}")
    (build / "firmware").mkdir(exist_ok=True)
    shutil.copy2(elfs[0], build / "firmware/hello_microblaze.elf")
finally:
    vitis.dispose()
