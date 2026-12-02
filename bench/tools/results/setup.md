## Platform and instruments

| Item | Value |
| --- | --- |
| Device under test | Teensy 4.1: NXP i.MX RT1062, part MIMXRT1062DVJ6B, silicon revision B (mask set 1N00X, DIGPROG 0x006C0001), Arm Cortex-M7 at 600 MHz, running Cronus (register-level, no vendor SDK) |
| Characterization firmware (phases 1–6) | build `p2-07-spi-fixed-13-gb3f157b`, built Dec 2 2026 08:37:59 with GCC 15.3.1 20260627 |
| Trial firmware (phases 7–8) | build `frozen-task-sets` |
| DUT timestamps | GPT2 at 24000000 Hz, 41.67 ns per count: the 24 MHz crystal oscillator, prescaler 1, free-running, set to keep counting in WAIT, DOZE and STOP (GPT2_CR 0x0000077B) |
| Logger and event generator | Seeeduino V4.2 (ATmega328P, 16 MHz, 62.5 ns per count), set to 3.3 V |
| Power meter | DFRobot SEN0291: TI INA219 with a 10 mΩ shunt, I²C address 0x45 |
| Meter settings | calibration 40960, configuration 0x01FF: ±40 mV shunt range, shunt 12-bit with 128-sample averaging (68.10 ms), bus 12-bit single sample (0.532 ms), continuous; one update every 65.5 ms as measured (68.6 ms nominal; the INA219's internal clock runs about 4.6 % fast); 10 µV (1 mA) per shunt count, 4 mV per bus count |
| Measurement point | supply current through the shunt into VIN; power = bus voltage × current; the shunt drops 10 µV per mA (0.56 mV at the 56 mA busy load); the whole Teensy board is inside the boundary |
| Bench supply | Jesverty SPS-3010V (switching, 0–32 V, 0–10 A), 5.00 V, 300 mA current limit |
| Multimeter | AstroAI DM6000AR; DC current ±(0.8 % + 5 digits) on the 60 mA range (10 µA resolution); DC voltage ±(0.8 % + 3 digits) on the 6 V range (1 mV resolution) |
| Logic analyzer | Unbranded Cypress FX2-based USB analyzer that identifies as a Saleae Logic clone (sigrok fx2lafw driver), 24 MS/s (41.67 ns per sample), sigrok-cli 0.7.2 with libsigrok 0.5.2 |
| Firmware toolchain | arm-none-eabi-gcc (Arm GNU Toolchain 15.3.Rel2 (Build arm-15.181)) 15.3.1 20260627 |
| Analysis | Python 3.15.2, numpy 2.5.5, pandas 3.1.2, pyserial 3.5, matplotlib 3.11.2 |
| Room temperature | 22 °C (72 °F) on Dec 2 2026, unchanged at 05:08 |

### Measurement boundary

The meter must see all of the current that enters the Teensy. If another cable also carried current to or from the board, part of its power would bypass the shunt and every energy figure would read low. To check this, the Teensy was held at a constant load with `cycle spin 0 120000`, a 120 s busy loop, while the meter logged the shunt current at every update. At constant load the averaged reading varied by at most one count, where one count is 10 µV across the 10 mΩ shunt, or 1 mA.

With every cable connected, the meter read 56 mA. Unplugging the console adapter's USB raised it by one count, to 57 mA, for as long as the adapter was out, and it returned to 56 mA when the adapter was plugged back in; this is explained under Console adapter signal level, below. Unplugging the logic analyzer's USB changed neither the current nor the bus voltage, which moved by less than one 4 mV count. Removing the analyzer's probe clips {left the current unchanged}. No other path carries current to the board around the shunt.

#### Console adapter signal level

The console adapter, an HW-597 USB-to-TTL board, holds the Teensy's RX pin (pin 0) at 3.67 V, about 0.4 V above the board's 3.29 V I/O supply, even with its level jumper in the 3.3 V position. A second unit of the same model behaved the same way. Neither a 3.3 V adapter nor a resistor for a level shifter was available, so the adapter was used as is. The excess voltage lets the pin's input protection pass a small current into the board without going through the shunt. The pin is designed for 3.3 V signals; it continued to work normally throughout.

The measurement-boundary check bounds this current at about one count (1 mA): the reading rose from 56 to 57 mA only while the adapter was unplugged. At the board's 4.94 V input, this would make every power reading low by at most about 5 mW. The adapter is connected for every run, so the offset is the same in all of them and cancels in the comparisons between policies. It affects only the absolute energy figures.

### Meter calibration

With no current through the shunt, the meter read a mean offset of 0.0 µV (0.00 mA) over 91 updates. The analysis subtracts it from every update. With the Teensy as a steady load and the AstroAI DM6000AR in series, the multimeter read 55.22 mA and the meter 56.00 mA, so the gain correction is 55.22 ÷ 56.00 = 0.9861. The bus voltage read 4.890 V against 4.914 V on the multimeter.

Each meter update is converted as

- V_bus = ⌊bus ÷ 8⌋ × 4 mV
- I = (shunt × 10 µV − offset) ÷ 10 mΩ × gain
- P = V_bus × I

The gain carries the multimeter's stated accuracy (±0.9 %). The meter read 56 mA on all 97 updates, so up to half a count of rounding (±0.9 %) adds to that. The bus voltage sits 24 mV (0.49 %) below the multimeter's, more than the few millivolts expected, but within the multimeter's stated accuracy (±42 mV at this voltage) and the INA219's bus voltage error (±0.5 % maximum), so the analysis uses it uncorrected. These scale errors apply to every policy alike, so they do not change the differences between policies.
