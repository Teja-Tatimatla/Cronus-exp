"""INA219 conversion, window energy and uncertainty.

Register scaling from the INA219 datasheet (SBOS448G):
  shunt voltage LSB 10 uV, bus voltage LSB 4 mV (register bits 15..3),
  Current_LSB = 0.04096 / (Cal * R_shunt), Power_LSB = 20 * Current_LSB.
"""
from dataclasses import dataclass

import numpy as np
import pandas as pd

from .parse import SEEED_HZ

SHUNT_LSB = 10e-6
BUS_LSB = 4e-3
T_SHUNT_128 = 68.10e-3
T_BUS_12 = 0.532e-3


# The INA219 setup and the corrections from its calibration. The tolerances go into the uncertainty.
@dataclass
class Meter:
    r_shunt: float = 0.010    # DFRobot SEN0291: 10 mOhm alloy shunt
    cal: int = 40960
    gain: float = 1.0
    offset_uv: float = 0.0
    r_tol: float = 0.01
    gain_tol: float = 0.005

    # The INA219's current and power steps, from the datasheet's formulas for our calibration value and shunt.
    @property
    def current_lsb(self):
        return 0.04096 / (self.cal * self.r_shunt)

    @property
    def power_lsb(self):
        return 20 * self.current_lsb

    # The smallest current the shunt ADC can tell apart: one 10 uV step across the shunt.
    @property
    def current_res(self):
        return SHUNT_LSB / self.r_shunt


# Turns raw P lines into volts, amps and watts with the calibration corrections applied. Bit 0 of the bus
# register is the INA219's overflow flag.
def convert(power_df, meter):
    df = power_df.copy()
    df["t_s"] = df["t"] / SEEED_HZ
    bus = df["bus"].to_numpy(dtype="int64")
    df["ovf"] = (bus & 1).astype(bool)
    df["v_bus"] = (bus >> 3) * BUS_LSB
    df["v_shunt"] = df["shunt"] * SHUNT_LSB - meter.offset_uv * 1e-6
    df["i"] = df["v_shunt"] / meter.r_shunt * meter.gain
    df["p"] = df["v_bus"] * df["i"]
    df["p_reg"] = df["power"] * meter.power_lsb * meter.gain
    df["dt"] = df["t_s"].diff()
    return df


# One measurement window: the mean power with its standard error and spread, the energy with its uncertainty,
# and how often the meter updated.
@dataclass
class Window:
    t0: float
    t1: float
    n: int
    p_mean: float
    p_sem: float
    p_sd: float
    energy: float
    energy_u: float
    v_mean: float
    i_mean: float
    update_s: float


def window(conv, t0, t1, meter):
    """Mean power over [t0, t1] (seconds, Seeeduino time) from updates whose shunt window lies inside."""
    upd = T_SHUNT_128 + T_BUS_12
    sel = conv[(conv["t_s"] - upd >= t0) & (conv["t_s"] <= t1) & (conv["rc"] == 0) & (~conv["ovf"])]
    n = len(sel)
    if n < 2:
        return Window(t0, t1, n, float("nan"), float("nan"), float("nan"), float("nan"), float("nan"),
                      float("nan"), float("nan"), upd)
    p = sel["p"].to_numpy()
    dur = t1 - t0
    p_mean = float(p.mean())
    p_sd = float(p.std(ddof=1))
    p_sem = p_sd / np.sqrt(n)
    # The shunt register steps by 10 uV, 1 mA with the 10 mOhm shunt. When the current moves by a step or
    # more between updates, successive updates round independently and the rounding averages down over
    # the window. When it does not (a steady state under the 128-sample average), every update rounds the
    # same way: the error is up to half a step for the whole window, and n does not reduce it.
    step = meter.current_res * meter.gain
    q = step * float(sel["v_bus"].mean()) / np.sqrt(12 * (n if float(sel["i"].std(ddof=1)) >= step else 1))
    cal = abs(p_mean) * np.hypot(meter.r_tol, meter.gain_tol)
    e = p_mean * dur
    e_u = dur * np.sqrt(p_sem ** 2 + q ** 2 + cal ** 2)
    return Window(t0, t1, n, p_mean, p_sem, p_sd, e, e_u, float(sel["v_bus"].mean()), float(sel["i"].mean()),
                  float(sel["t_s"].diff().median()))


# Start and end of a window in seconds on the logger's clock, taken from two of its SYNC pulses.
def sync_bounds(seeed, first=0, last=-1):
    s = seeed["sync"]
    if len(s) < 2:
        raise ValueError("need two SYNC pulses to bound a window")
    return s.iloc[first] / SEEED_HZ, s.iloc[last] / SEEED_HZ


# Everything about the meter setup, saved with the results so the numbers can be checked later.
def meter_record(meter, conv):
    return {
        "shunt_ohm": meter.r_shunt,
        "calibration_register": meter.cal,
        "current_lsb_A": meter.current_lsb,
        "power_lsb_W": meter.power_lsb,
        "current_resolution_A": meter.current_res,
        "range_A": 0.040 / meter.r_shunt,
        "current_register_range_A": 32767 * meter.current_lsb,
        "bus_range_V": 16,
        "pga": "/1 (+-40 mV)",
        "shunt_adc": "12-bit, 128-sample average, 68.10 ms",
        "bus_adc": "12-bit, 1 sample, 0.532 ms",
        "mode": "shunt and bus, continuous",
        "median_update_s": float(conv["t_s"].diff().median()) if len(conv) > 2 else None,
        "shunt_drop_V_at_mean": float(conv["v_shunt"].mean()) if len(conv) else None,
        "gain_correction": meter.gain,
        "offset_uV": meter.offset_uv,
    }
