#!/usr/bin/env python3
"""List every function reachable from the sleep, wake and interrupt paths and flag any that run from flash.

Usage: python3 itcm_check.py ../../build/cronus.elf
Reads `arm-none-eabi-objdump -d`, follows direct calls and branches from the roots, and through each
linker veneer to its target, and prints the functions whose address is in FlexSPI flash (0x60000000
and up). An empty list is the pass condition.
"""
import re
import subprocess
import sys

ROOTS = ["idle_task", "pm_idle", "lpm_enter", "systimer_isr", "pm_decision_hook", "pm_point_hook", "pm_done_hook",
         "harness", "top_up", "on_capture", "irq_dispatch", "PendSV_Handler", "lpuart6_isr", "scheduler"]
FLASH = 0x60000000


# Disassembles the ELF, notes every function's address and the calls and branches it makes, then walks the
# call graph from the roots. Anything reachable that lives in flash gets listed, since these paths are meant
# to run from ITCM.
def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    dis = subprocess.run(["arm-none-eabi-objdump", "-d", sys.argv[1]], capture_output=True, text=True, check=True).stdout
    funcs, cur = {}, None
    for line in dis.splitlines():
        m = re.match(r"^([0-9a-f]{8}) <([^>]+)>:", line)
        if m:
            cur = m.group(2)
            funcs[cur] = {"addr": int(m.group(1), 16), "calls": set()}
            continue
        if cur:
            m = re.search(r"\t(bl|blx|b|b\.w|b\.n|beq|bne)(?:\.[nw])?\t[0-9a-f]+ <([^>+]+)", line)
            if m:
                funcs[cur]["calls"].add(m.group(2))
    # A veneer is a small jump the linker adds for long calls, so follow it to the function it stands for.
    for name in list(funcs):
        v = re.fullmatch(r"__(.+)_veneer", name)
        if v and v.group(1) in funcs:
            funcs[name]["calls"].add(v.group(1))
    seen, todo = set(), [r for r in ROOTS if r in funcs]
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.add(f)
        todo.extend(c for c in funcs[f]["calls"] if c in funcs)
    bad = sorted(f for f in seen if funcs[f]["addr"] >= FLASH)
    print(f"{len(seen)} functions reachable from the sleep, wake and interrupt paths")
    print("in flash:", ", ".join(bad) if bad else "none")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
