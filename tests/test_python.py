"""Python API checks: a strategy written in Python behaves exactly like the
same strategy in C++ (identical event log), and the bindings round-trip.

    PYTHONPATH=build python tests/test_python.py
"""
import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "strategies"))

import tickreplay as tr  # noqa: E402
from mm import PyMarketMaker  # noqa: E402


def main():
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "t.itch")
        tr.generate(path, messages=300_000, symbols=3, seed=5)
        for model in (tr.FillModel.Naive, tr.FillModel.QueueAware):
            cfg = tr.SimConfig()
            cfg.symbols = ["SYNA", "SYNB"]
            cfg.fill_model = model
            cfg.latency_jitter_ns = 3_000
            py = tr.run(path, cfg, PyMarketMaker(), return_log=True)
            cc = tr.run(path, cfg, tr.MarketMaker(), return_log=True)
            assert py["fills"] > 0, py
            assert py["log"] == cc["log"], f"{model}: Python and C++ strategies diverge"
            assert py["log_hash"] == cc["log_hash"]
            again = tr.run(path, cfg, PyMarketMaker())
            assert again["log_hash"] == py["log_hash"], "not deterministic"
            print(f"ok  {model.name}: python == c++  hash={py['log_hash']} fills={py['fills']}")

    g = tr.Gbdt.from_string("gbdt 1\nfeatures 1\nbase 1\ntrees 1\ntree 3\n0 0.5 1 2 0\n-1 0 0 0 -1\n-1 0 0 0 2\n")
    assert g.predict([0.0]) == 0.0 and g.predict([1.0]) == 3.0
    print("ok  gbdt binding")


if __name__ == "__main__":
    main()
