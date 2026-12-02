#!/usr/bin/env python3
"""Compile production C on the host and optionally exercise the actual BSP TCP core."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "firmware/apps/ddr_firmware/src"
COMMON = [SRC / "network/http_parser.c", SRC / "network/http_server.c", SRC / "api/api_routes.c",
          *sorted((SRC / "inference").glob("*.c")), SRC / "web/web_resources.c"]


def run(args, **kwargs):
    return subprocess.run(list(map(str, args)), check=True, cwd=ROOT, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bsp", type=Path, help="Vitis domain BSP directory (contains include/ and libsrc/)")
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    run(["python3", "tools/embed_web.py", "--check"])
    flags = ["-std=c11", "-g", "-Wall", "-Wextra", "-Werror", "-pedantic"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
    # LeakSanitizer cannot operate under Codex's ptrace sandbox. The application
    # allocates no host heap; address/undefined behavior checks remain enabled.
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
    with tempfile.TemporaryDirectory(prefix="embedded-http-") as tmp:
        executable = Path(tmp) / "test_http"
        run([os.environ.get("CC", "gcc"), *flags, "-Itests/http/stubs", "-I" + str(SRC),
             "tests/http/test_http.c", *COMMON, "-o", executable])
        result = run([executable], env=env, stdout=subprocess.PIPE, text=True)
        rows = [json.loads(line) for line in result.stdout.splitlines()]
        assert rows[0]["network_ready"] is True and rows[0]["uptime_ms"] == 123
        assert rows[1]["models"][0]["available"] is False
        assert rows[1]["models"][1]["diagnostic_only"] is True
        assert rows[-2]["values"] == [zlib.crc32(bytes(784)), 0]
        payload = bytes(i & 255 for i in range(784))
        assert rows[-1]["values"] == [zlib.crc32(payload), sum(payload)]
        assert "predicted_class" not in rows[-1]
        print("JSON schema and independent binary CRC checks passed", flush=True)
        if args.bsp:
            bsp = args.bsp.resolve()
            lwip = bsp / "libsrc/lwip220/src/lwip-2.2.0/src"
            sources = [*sorted((lwip / "core").glob("*.c")), *sorted((lwip / "core/ipv4").glob("*.c"))]
            if not sources or not (bsp / "include/lwipopts.h").is_file():
                raise SystemExit("--bsp must contain AMD lwIP 2.2.0 sources and generated include/lwipopts.h")
            sources.append(lwip / "netif/ethernet.c")
            real = Path(tmp) / "test_real_lwip"
            # Vendor sources are compiled with warnings enabled; third-party
            # warnings do not turn into application build errors.
            vendor_flags = [f for f in flags if f not in ("-Werror", "-pedantic")]
            run([os.environ.get("CC", "gcc"), *vendor_flags, "-Itests/http/real_lwip",
                 "-I" + str(lwip / "include"), "-I" + str(bsp / "include"), "-I" + str(SRC),
                 "tests/http/test_real_lwip.c", *COMMON, *sources, "-o", real])
            run([real], env=env)


if __name__ == "__main__":
    main()
