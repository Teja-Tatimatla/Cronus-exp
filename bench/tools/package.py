#!/usr/bin/env python3
"""Assemble the submission folder from the Cronus repository, the sleepsel build and the bench data.

Writes OUT/ with: firmware/ (a git archive of the tagged commit, which carries the RTOS, the configuration,
the linker script, the analysis scripts, the trace generator and the Seeeduino sketch; plus the built
cronus.elf, cronus.hex and cronus.map), config/ (config.h, the linker script, every setup run's info.txt,
the state-register snapshot and the setup record), raw/data.zip (every run folder), results/, frozen/,
README.md and MANIFEST.txt with a SHA-256 for every file. The report PDF is added by hand.
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import zipfile
from pathlib import Path

README = """# Deadline-aware sleep selection on Cronus: submission package

Firmware and tools: git tag `{tag}` ({describe}) of the Cronus repository, in `firmware/cronus-{tag}.zip`.
Compiler: {cc}
Built image: `firmware/cronus.elf`, `cronus.hex`, memory map `cronus.map`.

## Contents
| Folder | What |
| --- | --- |
| firmware/ | source archive of the tagged commit (kernel, BSP, project application, linker script, bench tools, Seeeduino sketch) and the built image with its map |
| config/ | `config.h`, `teensy41.ld`, the register dumps of every setup run (`info_*.txt`), the per-state register snapshot (`regs.txt`), the setup record (`setup.md`) |
| raw/data.zip | every run folder: `dut.txt` (DUT trace with CRC), `seeed.txt` (meter updates and timestamps), `meta.json` (exact commands) |
| results/ | tables (`*.md`), summaries (`*.json`), the four required figures (`*.png`, `*.pdf`), `failures.md` |
| frozen/ | task spec, RTA inputs, `bounds.md`, models for task sets A and B, the wake and energy summaries they were built from, the external-event trace and the boundary trace |
| report/ | the report |

Every block below starts in the folder that holds this README.

## Rebuild the firmware
```
unzip firmware/cronus-{tag}.zip
cd cronus
make build        # CMake and Ninja, into build/
make flash        # teensy_loader_cli; press the Program button
```

## Reproduce every table and figure from the raw data
```
test -d cronus || unzip firmware/cronus-{tag}.zip
cp -r frozen cronus/bench/tools/
cd cronus/bench/tools
unzip -o ../../../raw/data.zip -d .
python3 -m pip install pyserial numpy pandas matplotlib
{analysis}
python3 sleepsel/rta.py --hand-check
python3 sleepsel/rta.py frozen/rta_A.json 1 20000
python3 sleepsel/rta.py frozen/rta_B.json 1 2000
cmp results/wake_summary.json frozen/wake_summary.json && cmp results/energy_summary.json frozen/energy_summary.json && echo "models' inputs reproduced"
```
The meter corrections and timing uncertainty used: offset {offset_uv} µV, gain {gain}, u = {u} µs, margin 25 %.

## Regenerate the two event traces
```
cd cronus/bench/tools
python3 sleepsel/gen_trace.py --duration 125 --tmin-us 10000 --out /tmp/trace_B.json && cmp /tmp/trace_B.json frozen/trace_B.json
python3 analyze.py btrace --taskspec frozen/taskspec.json --out-trace /tmp/btrace_B.json && cmp /tmp/btrace_B.json frozen/btrace_B.json
```
"""


# SHA-256 of a file, read a megabyte at a time.
def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# Builds the submission folder: the firmware straight from the git tag, the build outputs, the configuration
# and setup records, every raw run zipped up, the results and frozen inputs, a README with the exact analysis
# commands and a checksum for every file.
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cronus", required=True, help="Cronus repository root")
    ap.add_argument("--build", required=True, help="build folder (build/) with cronus.elf, cronus.hex, cronus.map")
    ap.add_argument("--tag", required=True, help="git tag of the commit the trials ran")
    ap.add_argument("--uncertainty-us", type=float, required=True)
    ap.add_argument("--offset-uv", type=float, required=True)
    ap.add_argument("--gain", type=float, required=True)
    ap.add_argument("--data", default="data")
    ap.add_argument("--results", default="results")
    ap.add_argument("--frozen", default="frozen")
    ap.add_argument("--out", default="submission")
    a = ap.parse_args()

    cronus, build, out = Path(a.cronus), Path(a.build), Path(a.out)
    if out.exists():
        raise SystemExit(f"{out} exists; move it away first")
    for sub in ("firmware", "config", "raw", "report"):
        (out / sub).mkdir(parents=True)
    describe = subprocess.run(["git", "-C", str(cronus), "describe", "--always", "--tags", a.tag],
                              capture_output=True, text=True, check=True).stdout.strip()
    subprocess.run(["git", "-C", str(cronus), "archive", "--format=zip", f"--prefix=cronus/",
                    "-o", str((out / "firmware" / f"cronus-{a.tag}.zip").resolve()), a.tag], check=True)
    for f in ("cronus.elf", "cronus.hex", "cronus.map"):
        shutil.copy2(build / f, out / "firmware" / f)
    shutil.copy2(cronus / "include" / "cronus" / "config.h", out / "config" / "config.h")
    shutil.copy2(cronus / "linker" / "teensy41.ld", out / "config" / "teensy41.ld")
    cc = "see config/info_*.txt"
    for info in sorted(Path(a.data).glob("*_setup/info.txt")):
        shutil.copy2(info, out / "config" / f"info_{info.parent.name}.txt")
        line = next((l for l in info.read_text().splitlines() if l.startswith("I,cc,")), None)
        if line:
            cc = line[5:]
    regs = sorted(Path(a.data).glob("*_stateregs/regs.txt"))
    if regs:
        shutil.copy2(regs[-1], out / "config" / "regs.txt")
    setup_md = Path(a.results) / "setup.md"
    if setup_md.exists():
        shutil.copy2(setup_md, out / "config" / "setup.md")
    with zipfile.ZipFile(out / "raw" / "data.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(Path(a.data).rglob("*")):
            if p.is_file():
                z.write(p, Path("data") / p.relative_to(a.data))
    shutil.copytree(a.results, out / "results")
    shutil.copytree(a.frozen, out / "frozen")

    corr = f"--offset-uv {a.offset_uv} --gain {a.gain}"
    analysis = "\n".join([
        f"python3 analyze.py {corr} wake --uncertainty-us {a.uncertainty_us}",
        f"python3 analyze.py {corr} energy --wake results/wake_summary.json",
        f"python3 analyze.py {corr} drift",
        f"python3 analyze.py {corr} timers",
        f"python3 analyze.py {corr} stateregs",
        f"python3 analyze.py {corr} trials --taskspec frozen/taskspec.json --model frozen/model_A.json frozen/model_B.json",
        f"python3 analyze.py {corr} observed --kinds pilot",
        f"python3 analyze.py {corr} observed --kinds trial btrial",
        f"python3 analyze.py {corr} failures --taskspec frozen/taskspec.json",
    ])
    (out / "README.md").write_text(README.format(tag=a.tag, describe=describe, cc=cc, analysis=analysis,
                                                  offset_uv=a.offset_uv, gain=a.gain, u=a.uncertainty_us))
    files = sorted(p for p in out.rglob("*") if p.is_file())
    (out / "MANIFEST.txt").write_text("".join(f"{sha(p)}  {p.relative_to(out)}\n" for p in files))
    print(f"wrote {out}: {len(files) + 1} files; add the report PDF to {out}/report/")
    print(json.dumps({"tag": a.tag, "describe": describe}))


if __name__ == "__main__":
    main()
