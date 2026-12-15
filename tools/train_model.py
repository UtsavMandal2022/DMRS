#!/usr/bin/env python3
"""Train the in-path mid-price model and export it in tickreplay's GBDT format.

    build/tr_features --file data/train.itch --symbols SYNA,SYNB --out feats.csv
    python tools/train_model.py feats.csv models/mid.gbdt

The model predicts the mid-price change (cents) over the next N book updates
from the 6 order-book features in include/tr/model/features.hpp. It is a
scikit-learn GradientBoostingRegressor exported tree by tree; the C++
evaluator reproduces sklearn's predictions bit for bit up to float32 rounding
(checked at the end of this script when the Python module is importable).
"""
import argparse
import sys

import numpy as np
from sklearn.ensemble import GradientBoostingRegressor


def f32_threshold(t: float) -> np.float32:
    # sklearn splits on float32 features with float64 thresholds: x <= t.
    # Round toward -inf so that, for every float32 x, x <= f  <=>  x <= t.
    f = np.float32(t)
    if float(f) > t:
        f = np.nextafter(f, np.float32(-np.inf))
    return f


def export(model: GradientBoostingRegressor, n_features: int) -> str:
    lr = model.learning_rate
    base = float(model.init_.constant_.ravel()[0])
    lines = ["gbdt 1", f"features {n_features}", f"base {base:.9g}", f"trees {len(model.estimators_)}"]
    for est in model.estimators_[:, 0]:
        t = est.tree_
        lines.append(f"tree {t.node_count}")
        for i in range(t.node_count):
            if t.children_left[i] == -1:
                lines.append(f"-1 0 0 0 {float(t.value[i].ravel()[0] * lr):.9g}")
            else:
                thr = f32_threshold(float(t.threshold[i]))
                lines.append(f"{t.feature[i]} {float(thr):.9g} {t.children_left[i]} {t.children_right[i]} 0")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("out")
    ap.add_argument("--trees", type=int, default=100)
    ap.add_argument("--depth", type=int, default=4)
    ap.add_argument("--lr", type=float, default=0.1)
    a = ap.parse_args()

    data = np.loadtxt(a.csv, delimiter=",", skiprows=1, dtype=np.float64)
    X, y = data[:, :-1].astype(np.float32), data[:, -1]
    n = len(y)
    cut = int(n * 0.8)  # time-ordered split: no look-ahead
    model = GradientBoostingRegressor(n_estimators=a.trees, max_depth=a.depth, learning_rate=a.lr,
                                      subsample=1.0, random_state=0)
    model.fit(X[:cut], y[:cut])
    pred = model.predict(X[cut:])
    resid = y[cut:] - pred
    r2 = 1 - resid.var() / y[cut:].var()
    corr = np.corrcoef(pred, y[cut:])[0, 1]
    sign_acc = np.mean(np.sign(pred[y[cut:] != 0]) == np.sign(y[cut:][y[cut:] != 0]))
    print(f"rows={n} train={cut} test={n - cut}  out-of-sample R^2={r2:.4f} corr={corr:.4f} "
          f"sign-acc(nonzero)={sign_acc:.3f}")

    text = export(model, X.shape[1])
    with open(a.out, "w") as f:
        f.write(text)
    print(f"wrote {a.out}: {len(model.estimators_)} trees, depth {a.depth}")

    try:
        import tickreplay
    except ImportError:
        print("(tickreplay module not on PYTHONPATH; skipping C++ parity check)")
        return
    g = tickreplay.Gbdt.load(a.out)
    sample = X[cut:cut + 2000]
    ref = model.predict(sample)
    got = np.array([g.predict(list(map(float, row))) for row in sample])
    err = np.max(np.abs(ref - got))
    print(f"C++ vs sklearn max abs diff over {len(sample)} rows: {err:.2e}")
    if err > 1e-3:
        sys.exit("parity check failed")


if __name__ == "__main__":
    main()
