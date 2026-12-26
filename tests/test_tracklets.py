from __future__ import annotations

import importlib.util
from pathlib import Path

import numpy as np

from aquatrack.tracklets import distinct_boxes, drop_brief_tracks, rejoin_tracks


def _swim(track, frames, x, speed=2.0, y=100.0, size=40.0):
    start = frames[0]
    return [[frame, track, 0, 0.8, x + speed * (frame - start), y,
             x + speed * (frame - start) + size, y + size] for frame in frames]


def _ids(rows):
    return {row[1] for row in rows}


def test_the_surer_of_two_boxes_on_a_fish_is_kept():
    boxes = np.array([[0, 0, 100, 50], [3, 2, 101, 52],  # one fish, twice
                      [70, 10, 95, 40],  # its tail
                      [80, 0, 180, 50]], dtype=float)  # a neighbour overlapping a little
    keep = distinct_boxes(boxes, np.array([0.5, 0.9, 0.4, 0.6]))
    assert keep.tolist() == [False, True, False, True]
    assert distinct_boxes(np.zeros((0, 4)), np.zeros(0)).tolist() == []


def test_a_small_fish_surer_than_the_big_one_behind_it_stays():
    boxes = np.array([[0, 0, 100, 100], [40, 40, 60, 60]], dtype=float)
    assert distinct_boxes(boxes, np.array([0.5, 0.9])).tolist() == [True, True]


def test_a_fish_lost_for_a_moment_keeps_its_id():
    rows = _swim(1, range(1, 21), 100) + _swim(2, range(31, 51), 160) + _swim(3, range(61, 81), 220)
    assert rejoin_tracks(rows, 45) == 2
    assert _ids(rows) == {1}


def test_fish_elsewhere_or_later_or_of_another_size_stay_apart():
    first = _swim(1, range(1, 21), 100)
    for other in (_swim(2, range(31, 51), 600), _swim(2, range(80, 99), 160),
                  _swim(2, range(31, 51), 160, size=120), _swim(2, range(15, 40), 130)):
        rows = [list(row) for row in first + other]
        assert rejoin_tracks(rows, 45) == 0 and _ids(rows) == {1, 2}


def test_a_pan_does_not_break_a_track():
    # The camera turns while the fish is lost: 300 px, far from where it was.
    rows = _swim(1, range(1, 21), 100, speed=0) + _swim(2, range(31, 51), 400, speed=0)
    assert rejoin_tracks([list(row) for row in rows], 45) == 0
    camera = {frame: np.array([[1, 0, 300.0 if frame > 25 else 0.0], [0, 1, 0], [0, 0, 1]])
              for frame in range(1, 51)}
    assert rejoin_tracks(rows, 45, camera) == 1


def test_brief_tracks_are_left_out():
    rows = _swim(1, range(1, 31), 100) + _swim(2, range(5, 14), 400)
    assert drop_brief_tracks(rows, 30) == 1 and _ids(rows) == {1}
    assert drop_brief_tracks(rows, 0) == 0


def test_tracking_score_counts_fish_and_ghosts():
    spec = importlib.util.spec_from_file_location(
        "evaluate_tracking", Path(__file__).parents[1] / "tools" / "evaluate_tracking.py")
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    truth = {frame: np.array([[7, 0, 0, 40, 40], [8, 500, 0, 540, 40]], dtype=float) for frame in range(1, 11)}
    # Fish 7 under two IDs, fish 8 missed, and one track on nothing.
    found = {frame: np.array([[1 if frame <= 6 else 2, 0, 0, 40, 40], [3, 900, 0, 940, 40]], dtype=float)
             for frame in range(1, 13)}
    result = tool.summary([tool.score(found, truth)])
    assert (result["fish"], result["tracks"], result["found"], result["ghosts"]) == (2, 3, 1, 1)
    assert result["precision"] == 0.5 and result["recall"] == 0.5 and result["IDF1"] == 0.3
