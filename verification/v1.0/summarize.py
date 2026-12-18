"""Summarize completed runs. Separate end-of-cycle and once-per-second samples."""
import csv
import json
import re
from pathlib import Path
from statistics import median


if not __debug__:
    raise SystemExit("Run without -O to keep verification checks enabled")


def load(file):
    with file.open(encoding="utf-8-sig", newline="") as f:
        return [{key: int(value) for key, value in row.items()} for row in csv.DictReader(f)]


def mib(value):
    return round(value / 1048576, 3)


def stats(rows):
    return dict(samples=len(rows),
                private_median=mib(median(x["private_bytes"] for x in rows)),
                private_peak=mib(max(x["private_bytes"] for x in rows)),
                working_set_peak=mib(max(x["working_set"] for x in rows)),
                handle_median=median(x["handles"] for x in rows))


def summary(folder):
    log = (folder / "checks.txt").read_text()
    status = (folder / "status.txt").read_text().strip()
    assert log.endswith("PASS window close\n") and "FAIL" not in log
    target = int(re.fullmatch(r"PASS exit 0, PID \d+, requested (\d+) seconds", status)[1])
    rows = load(folder / "cycles.csv")
    assert all(i == row["cycle"] for i, row in enumerate(rows))
    assert rows[-1]["ms"] >= target * 1000
    assert all(a["ms"] < b["ms"] for a, b in zip(rows, rows[1:]))
    assert f"PASS cycles {len(rows)-1}\n" in log
    mode = re.search(r"Mode (\w+)", log)
    process = load(folder / "process.csv")
    assert process[-1]["ms"] >= target * 1000 - 3000
    windows = []
    for start in range(0, target, 60):
        end = min(target, start+60)
        batch = [r for r in rows if start*1000 < r["ms"] <= end*1000]
        if end == target and rows[-1]["ms"] > end*1000:
            batch.append(rows[-1])
        windows.append(dict(start=start, end=end, **stats(batch)))
    assert sum(w["samples"] for w in windows) == len(rows)-1
    return dict(mode=mode[1] if mode else "full", directory=folder.name,
                elapsed_sec=rows[-1]["ms"]/1000, cycles=len(rows)-1,
                cycle_end=stats(rows[1:]), process=stats(process), periods=windows)


root = Path(__file__).resolve().parent / "results"
runs = [summary(path.parent) for path in sorted(root.glob("*/status.txt"))]
if not runs:
    raise SystemExit("No completed runs in results/")
for r in runs:
    print(r["mode"], r["elapsed_sec"], r["cycles"], r["cycle_end"], r["process"])
    print("Private MiB by interval:", [w["private_median"] for w in r["periods"]])
out = root / "results.json"
out.write_text(json.dumps(runs, indent=2) + "\n", encoding="utf-8")
