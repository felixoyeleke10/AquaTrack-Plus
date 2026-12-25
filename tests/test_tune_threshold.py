import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from tune_threshold import sweep


def test_sweep_picks_the_threshold_with_the_best_f1():
    # 4 labelled fish. True detections score 0.2-0.3; false alarms 0.1 and 0.6.
    confidences = np.array([0.6, 0.3, 0.25, 0.2, 0.1])
    hits = np.array([False, True, True, True, False])
    rows = {row["threshold"]: row for row in sweep(confidences, hits, total=4)}
    best = max(rows.values(), key=lambda row: row["f1"])
    assert best["threshold"] == 0.11  # keeps the three real fish, drops the 0.1 alarm
    assert best["recall"] == 0.75 and best["precision"] == 0.75
    # At the old one-size 0.35 only the false alarm survives.
    assert rows[0.35]["recall"] == 0.0
