#!/usr/bin/env python3
"""Determinism check, run in CI.

Generates a synthetic ITCH day, replays it under several configurations, twice
each, and checks that (1) both runs of a configuration produce byte-identical
logs and (2) the input file, the log hash and the book digest all match the
golden values committed in tests/golden/determinism.json, which were produced
on a different machine (Apple M4, clang). So the check is cross-platform and
cross-compiler, not just run-to-run.

    python tools/determinism.py            # check
    python tools/determinism.py --update   # rewrite the golden file
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile

GOLDEN = os.path.join(os.path.dirname(__file__), "..", "tests", "golden", "determinism.json")
SYMBOLS = "SYNA,SYNB,SYNC,SYND"
CONFIGS = {
    "naive_20us": ["--fill", "naive", "--latency-us", "20"],
    "queue_20us": ["--fill", "queue", "--latency-us", "20"],
    "queue_jitter": ["--fill", "queue", "--latency-us", "50", "--jitter-us", "30", "--seed", "7"],
    "queue_model": ["--fill", "queue", "--latency-us", "20", "--model", "models/mid.gbdt",
                    "--use-signal", "--threshold", "0.1"],
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default="build")
    ap.add_argument("--update", action="store_true")
    a = ap.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        itch = os.path.join(tmp, "det.itch")
        subprocess.run([f"{a.bin}/tr_gen", "--out", itch, "--messages", "2000000", "--symbols", "4",
                        "--seed", "3"], check=True, capture_output=True)
        got = {"input_sha256": sha256(itch), "runs": {}}
        for name, args in CONFIGS.items():
            outs = []
            for k in range(2):
                log = os.path.join(tmp, f"{name}.{k}.log")
                r = subprocess.run([f"{a.bin}/tr_replay", "--file", itch, "--symbols", SYMBOLS, "--json",
                                    "--log", log, *args], check=True, capture_output=True, text=True)
                j = json.loads(r.stdout)
                outs.append((sha256(log), j["log_hash"], j["book_digest"], j["fills"]))
            if outs[0] != outs[1]:
                sys.exit(f"FAIL {name}: two runs differ: {outs}")
            got["runs"][name] = {"log_sha256": outs[0][0], "log_hash": outs[0][1],
                                 "book_digest": outs[0][2], "fills": outs[0][3]}
            print(f"{name:14s} log={outs[0][1]} book={outs[0][2]} fills={outs[0][3]}  (2 runs identical)")

    if a.update:
        with open(GOLDEN, "w") as f:
            json.dump(got, f, indent=2)
            f.write("\n")
        print(f"wrote {GOLDEN}")
        return
    with open(GOLDEN) as f:
        want = json.load(f)
    if got != want:
        print("FAIL: output differs from golden")
        print(json.dumps({"want": want, "got": got}, indent=2))
        sys.exit(1)
    print("OK: matches golden values")


if __name__ == "__main__":
    main()
