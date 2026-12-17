#!/usr/bin/env python3
"""Export the research workbook's data sheets to CSV, one file per sheet.

    pip install openpyxl
    python3 tools/xlsx_to_csv.py [path/to/workbook.xlsx]

Defaults to data/Top300_DAO_Governance_Hyperliquid.xlsx and writes next to it.
The CSVs are what the other tools read and what diffs well in git.
"""
import csv
import sys
from pathlib import Path

import openpyxl

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_XLSX = ROOT / "data" / "Top300_DAO_Governance_Hyperliquid.xlsx"

SHEETS = {
    "02_Eligible_DAOs": "eligible_daos.csv",
    "03_Gov_Surfaces_Long": "gov_surfaces.csv",
    "04_Top300_Universe": "top300_universe.csv",
    "05_Platform_Catalog": "platform_catalog.csv",
    "06_HL_Perps": "hl_perps.csv",
}
# Each sheet opens with a few title/notes rows; its header is the first row
# whose first cell is one of these column names.
HEADER_FIRST_CELLS = {"rank", "platform", "hl_name"}


def export(ws, out_path):
    rows = ws.iter_rows(values_only=True)
    header = next((r for r in rows if r and r[0] in HEADER_FIRST_CELLS), None)
    if header is None:
        raise SystemExit(f"{ws.title}: header row not found")
    width = max(i for i, h in enumerate(header) if h is not None) + 1
    n = 0
    with open(out_path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(header[:width])
        for r in rows:
            r = r[:width]
            if all(v is None for v in r):
                continue
            w.writerow("" if v is None else v for v in r)
            n += 1
    return n


def main():
    xlsx = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_XLSX
    wb = openpyxl.load_workbook(xlsx, read_only=True, data_only=True)
    for sheet, name in SHEETS.items():
        out = xlsx.parent / name
        print(f"{sheet} -> {out.relative_to(ROOT) if out.is_relative_to(ROOT) else out}: {export(wb[sheet], out)} rows")


if __name__ == "__main__":
    main()
