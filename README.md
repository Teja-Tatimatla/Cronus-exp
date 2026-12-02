# Deadline Aware Sleep Selection on iMX RT1062
> Note: This README was generated with AI help.
ENPM818L final project by Teja Tatimatla.

Cronus is a real-time operating system written from scratch for the Teensy 4.1 (NXP i.MX RT1062, Arm Cortex-M7 at 600 MHz). When no job is ready, the processor can wait in one of four idle states. A deeper state draws less power but takes longer to wake up, so a job released by an external event can start late and miss its deadline. This project measures how long each state takes to wake and what it costs in energy, uses response-time analysis to decide which states each workload can afford, and compares three idle policies on the real board.

| State | What changes while the board is idle |
| --- | --- |
| S0 run-WFI | the core stops in WFI; every clock keeps running |
| S1 idle-132 | the buses slow from 600 to 132 MHz |
| S2 PLL-off | as S1, and the ARM PLL is switched off |
| S3 low-V | as S2, and VDD_SOC drops from 1.275 V to 1.15 V |

| Policy | Picks |
| --- | --- |
| LIGHT | always S0, the reference |
| ENERGY | the state with the lowest predicted energy for the expected idle time, ignoring wake time |
| DEADLINE | the same, but only among the states that wake fast enough for the task set's deadlines |

| Workload | Jobs | Woken by |
| --- | --- | --- |
| Task set A | p0, p1, p2 every 20, 50 and 100 ms (200, 600 and 1000 µs of work) | the board's own timer |
| Task set B | p0 and p1, plus `ext`, a 100 µs job for every external event | the timer, and events from the Seeeduino at least 10 ms apart |

## What is in this repository

```
app/sleepsel/            experiment app: synthetic tasks, trace records, console commands
kernel/pm.c              the policy engine that picks an idle state
kernel/idle.c            the idle loop that calls it
bsp/lpm.c                entering and leaving the four states
bsp/systimer.c           GPT2 timebase: tick, wake compare, capture of external events
arch/ include/ linker/   the rest of Cronus (cmake/ and the Makefile build it)
bench/seeeduino_logger/  the logger sketch for the Seeeduino V4.2
bench/tools/             host tools, all run from this folder
  run.py                 drives the bench, one command per measurement run
  analyze.py             turns run folders into tables, figures and model files
  sleepsel/              analysis modules: parsing, wake timing, energy, RTA, trials
  la_check.py            logic-analyzer cross-checks
  itcm_check.py          checks that the sleep and wake paths run from ITCM
  package.py             builds the submission folder
  frozen/                inputs fixed before the trials: task sets, models, traces
  data/ results/         raw runs and generated results (not in git)
docs/sleepsel/           the bench figures used below
```

## The bench

![The whole bench](docs/sleepsel/bench-overview.svg)

What gets measured is board power at the Teensy's VIN pin. The supply current flows through the meter's 10 mΩ shunt into VIN, and power is the VIN voltage times that current. Everything on the Teensy board is inside the measurement boundary. The Seeeduino, the meter's own logic, the adapter, the analyzer and the host are outside it.

| Part | Its job |
| --- | --- |
| Teensy 4.1 | the device under test (DUT), runs Cronus |
| Seeeduino V4.2, system switch at 3V3 | the logger: reads the meter, fires external events at the Teensy, timestamps its signals on a 16 MHz timer |
| DFRobot SEN0291 (TI INA219, 10 mΩ shunt), address 0x45 | current into VIN and the voltage at VIN |
| 24 MHz 8-channel logic analyzer (sigrok driver fx2lafw) | independent check of the logger's timing |
| USB-serial adapter, 3.3 V logic | the Teensy's console at 921 600 baud |
| Bench supply | 5.00 V with a 300 mA current limit |
| Multimeter | wiring checks and one calibration of the meter |

### Circuit

Power and meter, pin by pin:

![Power and meter circuit](docs/sleepsel/circuit-power.svg)

Signals, pin by pin:

![Signal circuit](docs/sleepsel/circuit-signals.svg)

| From | To | Signal |
| --- | --- | --- |
| Supply + | meter IN+ | supply |
| Meter IN− | Teensy VIN | supply through the shunt |
| Supply − | Teensy GND beside VIN | supply return |
| Seeeduino 3V3 | meter VCC | meter logic supply |
| Seeeduino SDA, SCL | meter SDA, SCL | I²C |
| Seeeduino D9 | Teensy 15 | EVENT, a simulated external interrupt |
| Teensy 16 | Seeeduino D3 | SLEEP, high while the core sleeps |
| Teensy 18 | Seeeduino D8 | DONE, a pulse when the event's job finishes |
| Teensy 19 | Seeeduino D2 | SYNC, a pulse at every p0 job and at the edges of a measurement window |
| Teensy 14, 17 | analyzer only | PM (power-management code running), ISR (event interrupt running) |
| Adapter TXD, RXD | Teensy 0, 1 | console |
| All grounds | ground rail | the meter's terminal GND screw stays empty |

The analyzer's channels are D0 EVENT, D1 PM, D2 SLEEP, D3 ISR, D4 DONE and D5 SYNC.

### Rules that protect the boards

- Flash the logger before any wire goes to the Teensy, with the Seeeduino's switch at 3V3. At 5V it would drive the Teensy's pins too high.
- VIN and VUSB are joined on this Teensy, so never connect its USB cable and the bench supply at the same time (see DEV and MEASURE below).
- The adapter's USB goes in last and comes out first, and only while the Teensy has power. Its transmit line idles high and would feed an unpowered Teensy.
- Keep the Seeeduino's USB plugged in whenever the Teensy has power. Switch the supply off before unplugging it.
- Wire the meter by its printed labels. Its Gravity connector looks like a Grove socket but has a different pin order.
- The adapter's VCC pin and the Teensy's 3.3V pins connect to nothing.

## Setting up (phase 0)

### 1. Install the tools

On macOS:

```
brew install picocom arduino-cli sigrok-cli cmake ninja teensy_loader_cli
brew install --cask gcc-arm-embedded
```

On Linux, install `picocom sigrok-cli cmake ninja-build gcc-arm-none-eabi` with the package manager, and `arduino-cli` and `teensy_loader_cli` from their releases. Python 3.10 or newer is needed.

### 2. Find the two serial ports

List the ports with the Seeeduino plugged in, then again with it unplugged. The name that disappears is the Seeeduino's; the other one is the adapter, the Teensy's console. Do this before wiring, or with the bench supply on: the adapter's USB may only be in while the Teensy has power.

```
ls /dev/cu.*
```

### 3. Python environment and env.sh

Everything on the host runs from `bench/tools`:

```
cd bench/tools
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install -r requirements.txt
mkdir -p data results frozen
cp env.sh.example env.sh
```

Put the two port names into `env.sh` (`DUT` is the adapter, `SEEED` the Seeeduino), then load it. Start every new terminal the same way:

```
cd bench/tools
source env.sh
```

`env.sh` activates the Python environment and defines two shortcuts used everywhere below:

- `RUN` is `python3 run.py --dut $DUT --seeed $SEEED`: one measurement run.
- `AN` is `python3 analyze.py` with the meter corrections from phase 2: tables, figures and model files.

### 4. Flash the logger

Seeeduino switch at 3V3, only its USB plugged in:

```
arduino-cli core install arduino:avr
arduino-cli compile --fqbn arduino:avr:uno ../seeeduino_logger
arduino-cli upload -p $SEEED --fqbn arduino:avr:uno ../seeeduino_logger
picocom -b 1000000 $SEEED
```

In picocom, type `time` twice. Each reply is `N,count` and the second count is larger. Quit picocom with Ctrl-A then Ctrl-X. With the logger running, the Seeeduino's D1 pin reads 3.2 to 3.4 V against GND.

### 5. Wire the bench and check it

With all power off and every USB cable unplugged, wire every row of the table above and set the meter's A0 and A1 switches to 1. Then check with the multimeter:

- Every row beeps end to end. VIN to GND doesn't, and no two signal lines beep together.
- Back-power test: supply off, adapter and Seeeduino on USB. Measure the Teensy's 3.3V pin against GND, then unplug the adapter's USB at once. Under 0.1 V passes.

### 6. Build and flash the firmware

The bench must be in DEV (next section). The firmware records the commit it was built from, so commit everything first:

```
cd ../..
git status --short --untracked-files=no
make flash
cd bench/tools
```

`git status` must print nothing. Press the Teensy's Program button when the loader waits. Optionally, `python3 itcm_check.py ../../build/cronus.elf` should end with `in flash: none`.

## Running the bench

### DEV and MEASURE

The Teensy is powered either by its USB cable, to load firmware, or by the bench supply through the meter, to measure. Never both.

| | DEV | MEASURE |
| --- | --- | --- |
| Used for | `make flash` | every measurement |
| Teensy USB | plugged into the host | unplugged |
| Supply lead on meter IN+ | disconnected | connected, 5.00 V, 300 mA limit |
| Adapter USB | in only after the Teensy has power | in only after the supply is on |

DEV to MEASURE: adapter USB out, Teensy USB out, supply lead on IN+ and switch on, adapter USB in.
MEASURE to DEV: adapter USB out, supply off and its lead off IN+, Teensy USB in.

### What a run does

`RUN` drives one measurement from start to finish. It sets up the meter, sends the run's settings to the Teensy, starts the meter log and any external events, runs the measurement, then downloads the Teensy's record and saves everything in a new folder under `data/`. A typical run prints:

```
seeed: A,0,40960,511
seeed: S,300,0,0,0,0,0,0,0,0
saved data/20261202-085057_wext_s0
```

The folder holds `dut.txt` (the Teensy's record of every sleep, job and event), `seeed.txt` (meter readings and timestamps) and `meta.json` (the exact commands and the build string).

### The logger's replies

**`A,0,40960,511`** is the meter setup. Every run sends the logger `ina 69 40960 511`: program the INA219 at I²C address 0x45 (69 in decimal), then read its two registers back.

| Field | Meaning |
| --- | --- |
| `A` | reply to the `ina` command |
| `0` | every I²C transfer worked; anything else means the meter didn't answer |
| `40960` | the calibration register, read back; it makes the chip's own current register count 100 µA per step |
| `511` | the configuration register (0x01FF), read back: ±40 mV shunt range, so 1 mA per count through the 10 mΩ shunt; shunt averaged over 128 samples (68.10 ms); bus voltage at 12 bits; both converting continuously, so a new reading every 68.6 ms |

**`S,…`** is the logger's counters for the run, for example `S,2313,0,0,0,6251,0,16,-34,0`:

| Position | Counts | Should be |
| --- | --- | --- |
| 1 | events fired (2313 for every set B trial) | the same for every policy |
| 2 | events that went out late | 0 |
| 3 | timestamps dropped because the logger's buffer was full | 0 |
| 4 | serial input errors: command lines that reached the logger damaged | 0, though a few are harmless: `run.py` sends each damaged line again |
| 5 | SYNC pulses seen (6251 in a 125 s trial) | |
| 6 | trace entries skipped because they arrived too late | 0 |
| 7 | SYNC intervals averaged for the clock correction (set B only) | |
| 8 | the logger's clock against the Teensy's, in 1/65536 count per µs; −34 is about 32 ppm slow (set B only) | |
| 9 | meter read failures | 0 |

**Other replies.**

| Reply | Meaning |
| --- | --- |
| `P,t,bus,shunt,current,power,rc` | one meter reading: `t` is the logger's time in 16 MHz counts; `bus` ÷ 8 × 4 mV is the voltage at VIN; `shunt` is the current in mA; `current` and `power` are the chip's own registers, which the analysis doesn't use; `rc` 0 means the read worked |
| `F,45` | the I²C scan found one device, at hex address 45: the meter |
| `N,count` | the logger's clock in 16 MHz counts (62.5 ns each); it wraps every 268 s |
| `X,0,t` and `X,1,t` | an event fired at time `t`, and a DONE pulse caught at time `t` |

### Short sleep cycles: the SLEEP workaround

The logger timestamps every falling edge of SLEEP, one per wake. Above about 2600 wakes a second, which means sleep cycles shorter than about 400 µs, its timestamp buffer overflows. It then loses SYNC marks along with the SLEEP falls (the third number of the `S` line counts the dropped timestamps), and a window without both of its SYNC marks can't be evaluated.

The energy of a window needs only the meter readings, its two SYNC marks and the Teensy's own cycle count, not the SLEEP timestamps. So every window with cycles shorter than about 400 µs (the 200 µs sweeps and the shortest validation lengths in phase 5) runs with the SLEEP input held low:

1. Remove the SLEEP wire completely, at both ends. Unplugging only the Seeeduino end leaves a loose wire that picks up switching noise and puts extra edges on the SYNC input next to it (D2), which spoils the window.
2. Tie Seeeduino D3 to the Seeeduino's GND with a short jumper, kept clear of D2.
3. Run the short windows. Each `S` line should read `S,0,0,0,0,2,0,0,0,0`: nothing dropped and exactly two SYNC edges.
4. Remove the jumper and put the SLEEP wire back (Teensy 16 to Seeeduino D3) for every later run.

Nothing on the Teensy changes, so the firmware, its timing and the meter are exactly as in every other run.

## Conducting the experiment

Values written like `<u>` come from an earlier phase; the values this campaign used are listed at the end.

### Phase 1: first contact and the setup record (MEASURE)

Open the Teensy's console and type `info`:

```
picocom -b 921600 $DUT
```

The `I,git,…` line must not end in `-dirty`, and `I,state_ok_0,1` to `I,state_ok_3,1` must all read 1. Quit picocom, then save the setup record and print the versions for the report:

```
RUN setup
head -4 "$(ls -d data/*_setup | tail -1)/info.txt"
arm-none-eabi-gcc --version | head -1
sigrok-cli --version | head -2
python3 -m pip freeze | grep -Ei "pyserial|numpy|pandas|matplotlib"
```

`RUN setup` must print `seeed: F,45` (the meter answered at 0x45) and `seeed: A,0,40960,511`.

Once after the first flash, check that no current bypasses the shunt. On the Teensy's console type `cycle spin 0 120000` (120 s of steady load). In a second terminal open the Seeeduino with `picocom -b 1000000 $SEEED` and type `ina 69 40960 511`, then `log 1`. The fourth field of each `P` line is the current in mA. It must not move while you unplug the adapter's USB, the analyzer's USB and the analyzer's probes, one at a time.

### Phase 2: instrument checks (MEASURE, analyzer connected)

**Meter rate.** Open the Seeeduino with a log file:

```
picocom -b 1000000 $SEEED --logfile results/rate.log
```

Type `scan`, `ina 69 40960 511` and `log 1`, wait about 10 s, type `log 0` and quit picocom. Then count the updates:

```
grep '^P,' results/rate.log \
  | awk -F, 'NR==1 {a=$2} {b=$2; n++} END {if (b<a) b+=4294967296; printf "%d updates, %.1f ms apart\n", n, (b-a)/(n-1)/16000}'
```

Expect `F,45` from the scan, `A,0,40960,511`, and updates about 68.6 ms apart.

**Offset.** Adapter USB out, supply off, lift the IN− wire off VIN, supply on. No current flows now, so whatever the meter reads is its offset:

```
picocom -b 1000000 $SEEED --logfile results/offset.log
```

Type `ina 69 40960 511` and `log 1`, wait about 2 s, type `log 0` and quit. Then average the readings. The offset should be within ±10 µV. Afterwards: supply off, IN− back on VIN, supply on, adapter in.

```
grep '^P,' results/offset.log | awk -F, '{s+=$4; n++} END {printf "%d updates, offset %.1f uV\n", n, s/n*10}'
```

**Gain.** Supply off, multimeter in series (IN− to the mA jack, COM to VIN, 200 mA range), supply on, adapter in. On the Teensy's console (`picocom -b 921600 $DUT`) type `cycle spin 0 35000`, which keeps the board busy at a steady current for 35 s. Within those 35 s, in a second terminal:

```
picocom -b 1000000 $SEEED --logfile results/gain.log
```

Type `ina 69 40960 511` and `log 1`, note the multimeter's mA, and after about 30 lines type `log 0` and quit. Then:

```
grep '^P,' results/gain.log | awk -F, '{s+=$4; n++} END {printf "%d updates, meter %.2f mA\n", n, s/n}'
```

The gain is the multimeter's mA divided by the meter's mA, and should be between 0.97 and 1.03. Restore the wiring afterwards (adapter out, supply off, multimeter out, IN− to VIN, supply on, adapter in).

**Bus voltage.** Log a few updates the same way while the multimeter reads IN− against GND, then compare. The two should agree within a few mV.

```
picocom -b 1000000 $SEEED --logfile results/bus.log
```

```
grep '^P,' results/bus.log | awk -F, '{v+=int($3/8)*4; n++} END {printf "bus %.3f V\n", v/n/1000}'
```

**Corrections.** Edit the `AN` line of `env.sh` to `alias AN='python3 analyze.py --offset-uv <offset> --gain <gain>'` and run `source env.sh` in every open terminal.

**Event chain.** In picocom on the Seeeduino, `rand 100 1000 3000 7` fires 100 events 1 to 3 ms apart. After the `X` lines stop, `stat` must report `S,100,0,0,0,…`: 100 fired, none late, nothing dropped or lost.

**Analyzer against logger, in S0.** The analyzer records 20 s while the logger fires 300 events, and `la_check.py` compares both records event by event:

```
sigrok-cli -d fx2lafw --config samplerate=24m --time 20s \
  -C D0,D1,D2,D3,D4,D5 -O vcd -o results/la_s0.vcd &
RUN wext 0 --tag lacheck
wait
python3 la_check.py events results/la_s0.vcd \
  "$(ls -d data/*_wext_s0_lacheck | tail -1)/seeed.txt" | tee results/la_check_s0.txt
```

The 95th-percentile deviation must be within 0.208 µs. The timing uncertainty starts as `u` = 0.083 µs plus the largest deviation.

**Marker cost.** Start the capture, then type `marker` on the Teensy's console (in a second terminal) within a few seconds:

```
sigrok-cli -d fx2lafw --config samplerate=24m --time 30s \
  -C D0,D1,D2,D3,D4,D5 -O vcd -o results/la_marker.vcd &
wait
python3 la_check.py markers results/la_marker.vcd
```

**Task calibration.** The setup run measured how many cycles one loop iteration takes (its `K` line). This turns the target execution times (200, 600, 1000 and 100 µs) into iteration counts, writes `pilot_spec.json` and loads it:

```
python3 - <<'EOF'
import glob, json
info = sorted(glob.glob("data/*_setup/info.txt"))[-1]
k = next(l for l in open(info) if l.startswith("K,")).split(",")
c = int(k[2]) / int(k[1])
target = {0: (20, 200e-6, 11), 1: (50, 600e-6, 22), 2: (100, 1000e-6, 33), 3: (0, 100e-6, 44)}
spec = {"dut_tasks": [{"slot": s, "period_ms": p, "iters": round(C * 600e6 / c), "seed": seed}
                      for s, (p, C, seed) in target.items()]}
json.dump(spec, open("pilot_spec.json", "w"), indent=1)
print(f"{c:.3f} cycles per iteration")
EOF
RUN tasks pilot_spec.json
```

Each `T` line ends with one job's cost in cycles: near 120 000, 360 000, 600 000 and 60 000.

### Phase 3: kernel checks (MEASURE)

Each state runs 35 s of 1 ms sleep cycles between awake reference windows, so `AN drift` can check that GPT2 loses no counts while asleep. Then each state's registers are captured at the moment of sleeping, and a 7 ms software timer runs while 150 random events cut sleeps short.

```
RUN cycle spin 0 35000
for s in 0 1 2 3; do RUN cycle $s 1000 35000; RUN cycle spin 0 35000; done
AN drift
RUN stateregs
AN stateregs
RUN tktest 2 --period-ms 7 --seconds 30 --events 150
AN timers
```

Check: every state within ±1 ppm of its reference and below 0.03 lost counts per transition (`results/drift_table.md`). In `results/state_registers.md`, S0 runs at 600 MHz and 1.275 V, S1 at 132 MHz, S2 also has the ARM PLL off, and S3 drops to 1.15 V. About 4295 timer callbacks, early wakes above 0, none early (`results/timers_table.md`).

### Phase 4: wake timing (MEASURE, analyzer connected)

Repeat this block for each state, setting `s` to 0, 1, 2 and 3. It makes 300 timer wakes and 300 external wakes, cross-checks them on the analyzer, learns when the state falls asleep and wakes, then aims events at exactly those moments. The same measurements repeat with 250 Hz background interrupts, with tasks running, after long sleeps (cold) and back to back (warm).

```
s=0
RUN wtimer $s
sigrok-cli -d fx2lafw --config samplerate=24m --time 20s \
  -C D0,D1,D2,D3,D4,D5 -O vcd -o results/la_s$s.vcd &
RUN wext $s
wait
python3 la_check.py events results/la_s$s.vcd \
  "$(ls -d data/*_wext_s$s | tail -1)/seeed.txt" | tee results/la_check_s$s.txt
RUN wbound $s --offsets-us 4000 --seconds 3 --tag pilot
AN offsets "$(ls -d data/*_wbound_s${s}_pilot | tail -1)" --state $s | tee results/offsets_s$s.txt
RUN wbound $s --offsets-us $(tail -1 results/offsets_s$s.txt)
RUN wbound $s --offsets-us $(tail -1 results/offsets_s$s.txt) --tag repeat
RUN wtimer $s --bg-hz 250
RUN wext $s --bg-hz 250
RUN wbound $s --offsets-us $(tail -1 results/offsets_s$s.txt) --bg-hz 250
RUN --spec pilot_spec.json wext $s --set B
RUN wext $s --min-us 200000 --max-us 400000 --n 100 --tag cold
RUN wext $s --min-us 1000 --max-us 2000 --tag warm
```

Then analyze all four states, and measure what lateness remains once each timer wake is set early by the state's advance:

```
AN wake --uncertainty-us <u>
AN samples
AN model --wake results/wake_summary.json --budget-us 0 --model-out results/model_adv.json
for s in 0 1 2 3; do RUN wtimer $s --model results/model_adv.json; done
for s in 0 1 2 3; do RUN wtimer $s --model results/model_adv.json --bg-hz 250; done
AN wake --uncertainty-us <u>
```

Check in `results/wake_table.md`: at least 100 timer and 100 external wakes per state, at least 20 events in each phase of the sleep for S1 to S3, no failed wakes or lost events, no WARNING line and no early releases. The final `u` is 0.083 µs plus the largest deviation in any `results/la_check_s*.txt` or in the table's cross-check; if it changed, run the last command again with it.

Each state ends up with a latency bound (largest edge-to-ready time plus `u`, plus 25 %), an advance (largest timer service time plus `u`, plus 25 %) and a minimum sleep (worst entry plus core wake-up plus restore).

### Phase 5: power and energy (MEASURE)

Steady power in each state and two awake references, then sleep-wake cycles at several lengths H. The energy per cycle against H is a straight line E = A + P H for each state: P is its power asleep and A the extra cost of one trip in and out.

```
RUN power run
RUN power spin
for s in 0 1 2 3; do RUN power $s --model results/model_adv.json; done
RUN sweep 1 500 1000 5000 20000 --model results/model_adv.json
RUN sweep 2 500 1000 5000 20000 --model results/model_adv.json
RUN sweep 3 4000 5000 7000 10000 20000 --model results/model_adv.json
RUN sweep 0 500 1000 5000 20000 --model results/model_adv.json
```

Every length must be at least the state's minimum sleep (the `min H` column of the wake table), which is why S3, with about 3.4 ms, gets longer cycles.

Cycles shorter than about 400 µs need the SLEEP workaround described above: SLEEP wire off, D3 tied to GND, then the short windows, then the wire back on:

```
for s in 0 1 2; do RUN sweep $s 200 --model results/model_adv.json; done
AN energy --wake results/wake_summary.json
AN samples
```

Check: residency above 0.99, at least 20 meter updates per window, and the bus voltage steady within about 20 mV.

Then validate each pair of states at five lengths around where their lines cross (`results/energy_tables.md`, Crossings). At a crossing H\* use 0.5, 0.8, 1, 1.25 and 2 × H\*; otherwise use 1, 1.25, 1.5, 2 and 3 × the deeper state's minimum sleep. Skip lengths below that minimum, and use the SLEEP workaround again for lengths under about 400 µs.

```
RUN sweep <lighter state> <h1> <h2> <h3> <h4> <h5> --validate --model results/model_adv.json
RUN sweep <deeper state> <h1> <h2> <h3> <h4> <h5> --validate --model results/model_adv.json
AN energy --wake results/wake_summary.json
AN model --wake results/wake_summary.json --energy results/energy_summary.json \
  --budget-us 0 --model-out results/model_energy.json
```

Check: in the five-point table, measurement and model agree on the cheaper state at every length, or the disagreement is written down.

### Phase 6: analysis and freeze (MEASURE, DEV for the reflash)

First the response-time script checks itself against the textbook example, the set B event trace is generated, and four 30 s pilot trials measure each task's longest execution time:

```
python3 sleepsel/rta.py --hand-check | tee results/hand_check.txt
python3 sleepsel/gen_trace.py --duration 125 --tmin-us 10000 --out frozen/trace_B.json
RUN --spec pilot_spec.json trial A light --model results/model_energy.json --seconds 30 --pilot
RUN --spec pilot_spec.json trial A energy --model results/model_energy.json --seconds 30 --pilot --index 2
RUN --spec pilot_spec.json trial B light --model results/model_energy.json \
  --trace frozen/trace_B.json --seconds 30 --pilot
RUN --spec pilot_spec.json trial B energy --model results/model_energy.json \
  --trace frozen/trace_B.json --seconds 30 --pilot --index 2
AN observed
```

Set A's budget L\*A, the largest wake delay it tolerates with every deadline met:

```
AN rtaspec --wake results/wake_summary.json --pilot-spec pilot_spec.json \
  --setup "$(ls -d data/*_setup | tail -1)/info.txt" --d-ext-us 10000 --uncertainty-us <u>
python3 sleepsel/rta.py frozen/rta_A.json 1 20000 | tee results/rta_A.txt
```

Set B's event deadline D decides which states set B may use. List the states by latency bound, choose where to cut (S0 must stay eligible, at least one deeper state must go), and let `solve` find the smallest D that keeps the states below the cut. `<keep-bound>` is the last kept state's bound, rounded up to a whole µs.

```
python3 - <<'EOF'
import json
w = json.load(open("results/wake_summary.json"))
for k, v in sorted(w.items(), key=lambda kv: kv[1]["latency_bound_us"]):
    print(f"S{k}  latency bound {v['latency_bound_us']:.2f} us")
EOF
python3 sleepsel/rta.py frozen/rta_B.json solve ext <keep-bound> | tee results/rta_B_solve.txt
```

Rebuild set B with that D and find its budget L\*B:

```
AN rtaspec --wake results/wake_summary.json --pilot-spec pilot_spec.json \
  --setup "$(ls -d data/*_setup | tail -1)/info.txt" --d-ext-us <D> --uncertainty-us <u>
python3 sleepsel/rta.py frozen/rta_B.json 1 2000 | tee results/rta_B.txt
```

Write the two model files the policies read (budgets rounded down to whole µs), print which states each set may use, and record each policy's moments of falling asleep and waking for the boundary trace:

```
AN model --wake results/wake_summary.json --energy results/energy_summary.json \
  --latency timer --budget-us <L*A> --model-out frozen/model_A.json
AN model --wake results/wake_summary.json --energy results/energy_summary.json \
  --latency external --budget-us <L*B> --model-out frozen/model_B.json
python3 - <<'EOF' | tee results/eligibility.md
import json
A = json.load(open("frozen/model_A.json"))
B = json.load(open("frozen/model_B.json"))
name = {"0": "S0 run-WFI", "1": "S1 idle-132", "2": "S2 PLL-off", "3": "S3 low-V"}
ok = lambda m, v: "eligible" if v["usable"] and v["lat_us"] <= m["budget_us"] else "excluded"
print(f"| State | Set A latency µs | Set A, L*A = {A['budget_us']} µs | Set B latency µs | Set B, L*B = {B['budget_us']} µs |")
print("| --- | ---: | --- | ---: | --- |")
for s in sorted(A["states"]):
    a, b = A["states"][s], B["states"][s]
    print(f"| {name[s]} | {a['lat_us']} | {ok(A, a)} | {b['lat_us']} | {ok(B, b)} |")
EOF
cp results/wake_summary.json results/energy_summary.json frozen/
for p in light energy deadline; do
  RUN --spec frozen/taskspec.json btrial $p --model frozen/model_B.json --pilot --seconds 10
done
AN btrace --taskspec frozen/taskspec.json --out-trace frozen/btrace_B.json
```

Check: both sets pass at L = 0, S0 is eligible in both, at least one deeper state is excluded from set B, and every policy's entry and wake get 32 distinct offsets with none dropped.

**Freeze.** Commit and tag everything the trials depend on, then reflash in DEV so every trial provably runs the same code and inputs:

```
cd ../..
git add .gitignore CMakeLists.txt arch bsp kernel include app linker bench
git commit -m "feat: deadline-aware sleep selection with frozen task sets"
git tag -a frozen-task-sets \
  -m "Task sets A and B, models and traces frozen before the comparative trials"
make flash
cd bench/tools
```

Back in MEASURE:

```
RUN setup
head -1 "$(ls -d data/*_setup | tail -1)/info.txt"
```

It must print exactly `I,git,frozen-task-sets`. From here on nothing changes: not the code, the models or the task parameters.

### Phase 7: comparative trials (MEASURE, frozen image)

Three rounds of 125 s trials, every policy on both sets in the same order, so slow drift touches every policy alike. Then six boundary trials, which replay events aimed at each policy's own moments of falling asleep and waking.

```
for i in 1 2 3; do
  for p in light energy deadline; do
    RUN --spec frozen/taskspec.json trial A $p --model frozen/model_A.json --index $i
    RUN --spec frozen/taskspec.json trial B $p --model frozen/model_B.json \
      --trace frozen/trace_B.json --index $i
  done
done
for i in 1 2; do
  for p in light energy deadline; do
    RUN --spec frozen/taskspec.json btrial $p --model frozen/model_B.json \
      --trace frozen/btrace_B.json --index $i
  done
done
AN failures --taskspec frozen/taskspec.json
AN samples --taskspec frozen/taskspec.json
```

Check: `AN failures` names one build, `frozen-task-sets`; every set B trial at the same index fires the same number of events (the first number of its `S` line); no drops, resets or SYNC problems. If a run aborts, press Ctrl-C, power-cycle the Teensy and rerun the missing trials one at a time with the same `--index`.

### Phase 8: results and the submission (host only)

Compute every trial's energy, misses, response times and residency, then regenerate everything from the raw runs in one pass. `cmp` proves that the wake and energy summaries are still exactly the ones the models were frozen from.

```
AN wake --uncertainty-us <u>
AN energy --wake results/wake_summary.json
AN drift
AN timers
AN stateregs
AN trials --taskspec frozen/taskspec.json --model frozen/model_A.json frozen/model_B.json
AN observed --kinds pilot
AN observed --kinds trial btrial
AN failures --taskspec frozen/taskspec.json
cmp results/wake_summary.json frozen/wake_summary.json \
  && cmp results/energy_summary.json frozen/energy_summary.json \
  && echo "summaries match the frozen models"
```

Pack the firmware archive, configuration, raw data, results and checksums into `submission/`:

```
python3 package.py --cronus ../.. --build ../../build --tag frozen-task-sets \
  --uncertainty-us <u> --offset-uv <offset> --gain <gain>
```

## Reading the results

| File in `results/` | What it holds |
| --- | --- |
| `wake_table.md`, `fig_wake_*.png` | each state's wake timing, bounds and the logger cross-check |
| `energy_tables.md`, `fig_energy_vs_duration.png` | steady power, the E = A + P H fits, crossings and the five-point check |
| `rta_A.txt`, `rta_B.txt`, `eligibility.md` | response times, budgets and the states each set may use |
| `trials_table.md`, `fig_policy_comparison.png` | energy, misses, response times and residency per policy |
| `fig_response_ratio_trial_B.png` | every job's response divided by its deadline; anything right of 1 missed |
| `failures.md` | every run with something to explain |

Read `trials_table.md` in this order: can the row be trusted (no SYNC problems, invalid jobs, lost events or wake errors), did it meet every deadline (DEADLINE should show no misses, and `ineligible_sleeps` shows ENERGY's exposure even without misses), is the energy difference real (several times the trial-to-trial spread), and where did the time go (the `resid_` columns).

## When something goes wrong

| You see | Do this |
| --- | --- |
| `run aborted` | Keep the folder, power-cycle the Teensy and repeat the command (same `--index` for a trial). |
| no answer from the DUT to `info` | Check MEASURE: supply on, adapter plugged in, console wiring. |
| no answer from the Seeeduino | Check `$SEEED`, the 3V3 switch, and reflash the logger. |
| `Resource busy` | Another program holds the port: quit picocom or the other terminal. |
| `A,-1,…` instead of `A,0,40960,511` | The meter didn't answer: check its VCC, SDA, SCL, GND and address switches. |
| a large third number in `S` and a window that can't be evaluated | The sleep cycles are too short for the logger: use the SLEEP workaround. |
| `seeed: E,rx_lost` | A command line reached the logger damaged. `run.py` resends it automatically; only an aborted run needs repeating. |
| `I,git,…-dirty` | Commit, `make flash` in DEV, then `RUN setup` again. |
| the supply's CC lamp | The 300 mA limit was hit: switch off and look for a short. |

## Values used in this campaign

| Quantity | Value |
| --- | --- |
| Meter corrections | offset 0.0 µV, gain 0.9861 |
| Timing uncertainty `u` | 1.416 µs |
| External-event latency bounds | S0 6.51, S1 10.78, S2 74.58, S3 3007.55 µs |
| Set A budget L\*A | 19 497 µs, limited by p0; all four states eligible |
| Set B cut, deadline D and budget L\*B | cut between S2 and S3 (keep-bound 75 µs), D = 227 µs, L\*B = 75 µs; S3 excluded |
| Trial firmware | git tag `frozen-task-sets` |

## Acknowledgements

The command-parsing code in `app/sleepsel/` and the Python scripts in `bench/tools/` were developed with the assistance of a large language model, and so were the comments in both.
