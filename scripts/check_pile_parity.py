#!/usr/bin/env python3
"""Validate `linux-snow --pile-parity --json` output against regression bands.

Reads the JSON from `--json PATH` or from stdin (default / "-") and exits
non-zero if any scenario median lands outside its band.

Bands are re-centered on the Config v14 shipped defaults with rounded drift
relaxation and calmer gusts (flakeDensity 750, windowMeltScale 0.65,
autoGustCooldownSec 45): measured at t=120 s default 6.601/5.343,
quiescent 7.239/6.544, ratio 0.904.
"""

import argparse
import json
import sys

T_CHECK_SEC = 120.0

# (metric, low, high)
BANDS = (
    ("default.bottom_med", 6.15, 7.05),
    ("default.window_med", 4.85, 5.80),
    ("quiescent.bottom_med", 6.75, 7.70),
    ("quiescent.window_med", 6.05, 7.00),
)
RATIO_NAME = "quiescent.ratio(window_med/bottom_med)"
RATIO_LOW = 0.85
RATIO_HIGH = 1.15


def load_json(path):
    try:
        if path in (None, "-"):
            return json.load(sys.stdin)
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, json.JSONDecodeError) as exc:
        sys.exit(f"pile parity: could not read JSON: {exc}")


def final_row(scenarios, label):
    scenario = scenarios.get(label)
    if scenario is None:
        sys.exit(f"pile parity: missing scenario '{label}'")
    rows = [r for r in scenario["rows"] if abs(float(r["t"]) - T_CHECK_SEC) < 1e-6]
    if not rows:
        sys.exit(f"pile parity: scenario '{label}' has no t={T_CHECK_SEC} row")
    return rows[-1]


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Check --pile-parity --json output against the pile regression bands."
    )
    parser.add_argument(
        "--json",
        dest="json_path",
        default="-",
        help="path to the --pile-parity --json output (default: stdin)",
    )
    args = parser.parse_args(argv)

    data = load_json(args.json_path)
    if not isinstance(data, dict) or "scenarios" not in data:
        sys.exit("pile parity: JSON has no 'scenarios' list")
    scenarios = {s["label"]: s for s in data["scenarios"]}

    default = final_row(scenarios, "default")
    quiescent = final_row(scenarios, "quiescent")

    values = {
        "default.bottom_med": float(default["bottom_med"]),
        "default.window_med": float(default["window_med"]),
        "quiescent.bottom_med": float(quiescent["bottom_med"]),
        "quiescent.window_med": float(quiescent["window_med"]),
    }

    failures = []

    def check(name, value, lo, hi):
        if not (lo <= value <= hi):
            failures.append(f"{name}={value:.3f} outside [{lo:.2f}, {hi:.2f}]")

    for name, lo, hi in BANDS:
        check(name, values[name], lo, hi)

    q_bottom = values["quiescent.bottom_med"]
    q_window = values["quiescent.window_med"]
    ratio = q_window / q_bottom if q_bottom > 0.0 else 0.0
    check(RATIO_NAME, ratio, RATIO_LOW, RATIO_HIGH)

    if failures:
        sys.exit("pile parity regression:\n  " + "\n  ".join(failures))

    print(
        "pile parity OK: "
        f"default bottom_med={values['default.bottom_med']:.3f} "
        f"window_med={values['default.window_med']:.3f}; "
        f"quiescent bottom_med={q_bottom:.3f} window_med={q_window:.3f} "
        f"ratio={ratio:.3f}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
