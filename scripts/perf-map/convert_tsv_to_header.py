#!/usr/bin/env python3
"""
Convert the TSV produced from hp_perf_map_v2_data.h back into a C++ header
with the same layout as the original file.

Usage:
    python3 convert_tsv_to_header.py hp_perf_map_v2.tsv > hp_perf_map_v2_generated.h
"""

import csv
import pathlib
import sys
from collections import defaultdict

TSV_PATH = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(
    "hp_perf_map_v2.tsv"
)

# ----------------------------------------------------------------------
# 1️⃣  Read the TSV
# ----------------------------------------------------------------------
supply_set = set()
ambient_set = set()
freq_set = set()
power_grid = defaultdict(dict)   # (sup, amb, freq) -> power
cop_grid   = defaultdict(dict)   # (sup, amb, freq) -> cop

with TSV_PATH.open(newline="") as f:
    reader = csv.DictReader(f, delimiter="\t")
    for row in reader:
        sup = float(row["Supply temp"])
        amb = float(row["Ambient temp"])
        freq = float(row["Frequency"])
        power = row["Power"]
        cop = row["COP"]

        supply_set.add(sup)
        ambient_set.add(amb)
        freq_set.add(freq)

        if power:
            power_grid[(sup, amb, freq)] = float(power)
        if cop:
            cop_grid[(sup, amb, freq)] = float(cop)

# Sort the axis values (they must match the original ordering)
SUPPLY = sorted(supply_set)
AMBIENT = sorted(ambient_set)
FREQ = sorted(freq_set)

# Helper to format a float – keep the original “f” suffix for C++ literals
def fmt(v: float) -> str:
    return f"{v:.6g}f"

# ----------------------------------------------------------------------
# 2️⃣  Build the C++ initializer blocks for the 3‑D arrays
# ----------------------------------------------------------------------
def build_3d(grid):
    lines = []
    for i, sup in enumerate(SUPPLY):
        lines.append("    {")
        for j, amb in enumerate(AMBIENT):
            row_vals = []
            for k, freq in enumerate(FREQ):
                key = (sup, amb, freq)
                if key in grid:
                    row_vals.append(fmt(grid[key]))
                else:
                    row_vals.append("MISSING")
            # split long rows for readability (20 values → two lines)
            joined = ", ".join(row_vals)
            lines.append(f"        {{{joined}}},")
        lines.append("    },")
    return "\n".join(lines)


pth_initializer = build_3d(power_grid)
cop_initializer = build_3d(cop_grid)

# ----------------------------------------------------------------------
# 3️⃣  Emit the header
# ----------------------------------------------------------------------
header = f"""// Auto‑generated from hp_perf_map_v2.tsv – do not edit manually.
#pragma once
#include <cstddef>
#include <limits>
namespace oq_v2_model::data {{
inline constexpr char MODEL_ID[] = "oq-v2-heating-r2";
inline constexpr double PTH_MIN_W = 577.14;
inline constexpr double PTH_MAX_W = 9172.15;
inline constexpr double COP_MIN = 0.48;
inline constexpr double COP_MAX = 13.24;
inline constexpr float MISSING = std::numeric_limits<float>::quiet_NaN();

inline constexpr double REFERENCE_FREQUENCY_HZ[10] = {{
    20.0, 26.0, 30.0, 48.0, 55.0, 61.0, 72.0, 80.0, 85.0, 90.0,
}};

inline constexpr double FREQUENCY_HZ[{len(FREQ)}] = {{
    {", ".join(fmt(f) for f in FREQ)}
}};

inline constexpr double AMBIENT_C[{len(AMBIENT)}] = {{
    {", ".join(fmt(a) for a in AMBIENT)}
}};

inline constexpr double SUPPLY_C[{len(SUPPLY)}] = {{
    {", ".join(fmt(s) for s in SUPPLY)}
}};

inline constexpr size_t N_FREQUENCY = {len(FREQ)};
inline constexpr size_t N_AMBIENT    = {len(AMBIENT)};
inline constexpr size_t N_SUPPLY     = {len(SUPPLY)};

inline constexpr float PTH_W[N_SUPPLY][N_AMBIENT][N_FREQUENCY] = {{
{pth_initializer}
}};

inline constexpr float COP[N_SUPPLY][N_AMBIENT][N_FREQUENCY] = {{
{cop_initializer}
}};
}} // namespace oq_v2_model::data
"""
print(header)