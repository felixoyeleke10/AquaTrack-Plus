from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pytest

from aquatrack import retrain
from aquatrack.scoring import FrameScore, best_threshold, improvement, match


def _frame(confidences, hits, fish) -> FrameScore:
    return FrameScore(np.array(confidences, dtype=float), np.array(hits, dtype=bool), fish)


def test_each_fish_is_found_once_by_its_most_confident_box():
    truth = np.array([[0, 0, 10, 10], [50, 50, 60, 60]], dtype=float)
    boxes = np.array([[0, 0, 10, 9], [0, 0, 10, 10], [80, 80, 90, 90]], dtype=float)
    score = match(boxes, np.array([0.4, 0.9, 0.6]), truth)
    assert score.hits.tolist() == [True, False, False]
    assert score.at(0.5) == (1, 1, 2)
    assert match(np.zeros((0, 4)), np.zeros(0), truth).at(0.1) == (0, 0, 2)
    assert match(boxes, np.array([0.4, 0.9, 0.6]), np.zeros((0, 4))).at(0.1) == (0, 3, 0)


def test_threshold_is_where_f1_peaks():
    best = best_threshold([_frame([0.6, 0.3, 0.1], [True, True, False], 2)])
    assert 0.1 < best["threshold"] <= 0.3 and best["f1"] == pytest.approx(1.0)


def test_verdict_needs_a_difference_beyond_chance():
    weak = [_frame([0.9], [True], 4) for _ in range(20)]
    strong = [_frame([0.9] * 4, [True] * 4, 4) for _ in range(20)]
    groups = [f"v{i // 2}" for i in range(20)]
    low, high = improvement(weak, strong, groups, (0.5, 0.5))
    assert retrain.judge(20, 80, low, high) == "better"
    low, high = improvement(strong, weak, groups, (0.5, 0.5))
    assert retrain.judge(20, 80, low, high) == "worse"
    # Better on half of the videos and worse on the other half: no telling.
    mixed = [weak[i] if i < 10 else strong[i] for i in range(20)]
    other = [strong[i] if i < 10 else weak[i] for i in range(20)]
    low, high = improvement(mixed, other, groups, (0.5, 0.5))
    assert retrain.judge(20, 80, low, high) == "unclear"
    assert retrain.judge(3, 80, 0.2, 0.4) == "too_few"
    assert retrain.judge(20, 5, 0.2, 0.4) == "too_few"


def _dataset(root: Path, held_out: int) -> Path:
    for split, count in (("train", 3), ("val", held_out)):
        (root / "images" / split).mkdir(parents=True)
        (root / "labels" / split).mkdir(parents=True)
        for index in range(count):
            (root / "images" / split / f"dive_{split}_{index}.jpg").write_bytes(b"")
    data = root / "dataset.yaml"
    data.write_text("names: {0: fish}\n", encoding="utf-8")
    (root / "manifest.json").write_text(json.dumps(
        {"videoOf": {f"dive_val_{i}": f"video{i % 6}" for i in range(held_out)}}), encoding="utf-8")
    return data


def test_run_scores_both_models_and_reports(tmp_path, monkeypatch, capsys):
    data = _dataset(tmp_path / "set", 12)
    weights = tmp_path / "last.pt"
    weights.write_bytes(b"weights")
    monkeypatch.setattr(retrain, "choose_device", lambda requested: "cpu")
    monkeypatch.setattr(retrain, "fine_tune", lambda *a, **k: weights)
    monkeypatch.setattr(retrain, "score", lambda path, images, *a, **k: [
        _frame([0.6] * (4 if path == str(weights) else 1),
               [True] * (4 if path == str(weights) else 1), 4) for _ in images])
    output = tmp_path / "results.json"
    code = retrain.main(["--data", str(data), "--weights", "old.pt", "--work", str(tmp_path / "work"),
                         "--output", str(output), "--confidence", "0.16"])
    assert code == 0
    results = json.loads(output.read_text(encoding="utf-8"))
    assert results["verdict"] == "better" and results["testVideos"] == 6
    assert results["new"]["recall"] == 1.0 and results["current"]["recall"] == 0.25
    assert results["confidence"] == results["new"]["threshold"]
    assert json.loads(capsys.readouterr().out.splitlines()[-1])["event"] == "done"


def test_no_held_out_footage_is_explained(tmp_path, capsys):
    code = retrain.main(["--data", str(_dataset(tmp_path / "set", 0)), "--weights", "old.pt",
                         "--work", str(tmp_path / "work"), "--output", str(tmp_path / "r.json")])
    assert code == 1
    assert "other videos" in json.loads(capsys.readouterr().out)["message"]


def test_a_full_graphics_card_is_reported_before_training(monkeypatch):
    torch = pytest.importorskip("torch")
    monkeypatch.setattr(torch.cuda, "is_available", lambda: True)
    monkeypatch.setattr(torch.cuda, "mem_get_info", lambda *a: (1 * 1024**3, 16 * 1024**3))
    with pytest.raises(RuntimeError, match=r"only 1\.0 GB of its 16 GB free"):
        retrain.choose_device("auto")
    monkeypatch.setattr(torch.cuda, "is_available", lambda: False)
    with pytest.raises(RuntimeError, match="NVIDIA"):
        retrain.choose_device("auto")


def test_fewer_frames_get_more_rounds():
    assert retrain.rounds_for(20) == 60
    assert retrain.rounds_for(480) == 20
    assert retrain.rounds_for(5000) == 10
