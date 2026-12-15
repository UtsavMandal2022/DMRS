#!/usr/bin/env python3
"""Fidelity study: one market-making strategy, one day of data, several fill
models and latencies. Prints a markdown table (and optionally writes JSON).

    python tools/fidelity.py --file data/test.itch --symbols SYNA,SYNB,SYNC,SYND \
        --model models/mid.gbdt --out docs/fidelity.md
"""
import argparse
import json
import subprocess


def run(binary, file, symbols, fill, latency_us, model=None, threshold=None, extra=()):
    cmd = [binary, "--file", file, "--symbols", symbols, "--fill", fill,
           "--latency-us", str(latency_us), "--ack-latency-us", str(latency_us), "--json", *extra]
    if model:
        cmd += ["--model", model, "--use-signal", "--threshold", str(threshold)]
    return json.loads(subprocess.run(cmd, check=True, capture_output=True, text=True).stdout)


def row(label, r):
    mk = {m["horizon_ns"]: m["per_share_cents"] for m in r["markouts"]}
    shares = max(r["volume"], 1)
    gross = r["pnl"] + r["fees"]  # pnl excluding fees/rebates
    return (f"| {label} | {r['fills']:,} | {r['volume']:,} | {100.0 * r['maker_shares'] / shares:.1f}% "
            f"| {mk.get(1_000_000, 0):+.3f} | {mk.get(1_000_000_000, 0):+.3f} "
            f"| {gross:,.0f} | {-r['fees']:,.0f} | **{r['pnl']:,.0f}** |")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default="build/tr_replay")
    ap.add_argument("--file", required=True)
    ap.add_argument("--symbols", required=True)
    ap.add_argument("--model")
    ap.add_argument("--threshold", type=float, default=0.1)
    ap.add_argument("--latencies", default="1,20,100,500")
    ap.add_argument("--out")
    ap.add_argument("--json-out")
    ap.add_argument("--extra", default="", help="extra tr_replay flags, e.g. '--rth'")
    a = ap.parse_args()

    header = ("| configuration | fills | shares | maker % | markout 1ms (c/sh) | markout 1s (c/sh) "
              "| gross PnL ($) | rebates ($) | net PnL ($) |\n|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    lines, raw = [header], []
    for lat in [int(x) for x in a.latencies.split(",")]:
        for fill, name in (("naive", "naive"), ("queue", "queue-aware")):
            r = run(a.bin, a.file, a.symbols, fill, lat, extra=a.extra.split())
            raw.append({"fill": fill, "latency_us": lat, "signal": False, **r})
            lines.append(row(f"{name}, {lat} us", r))
        if a.model:
            r = run(a.bin, a.file, a.symbols, "queue", lat, a.model, a.threshold, extra=a.extra.split())
            raw.append({"fill": "queue", "latency_us": lat, "signal": True, **r})
            lines.append(row(f"queue-aware + model, {lat} us", r))
    text = "\n".join(lines)
    print(text)
    if a.out:
        with open(a.out, "w") as f:
            f.write(text + "\n")
    if a.json_out:
        with open(a.json_out, "w") as f:
            json.dump(raw, f, indent=1)


if __name__ == "__main__":
    main()
