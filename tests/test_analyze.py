from __future__ import annotations

import json
from pathlib import Path

import cv2
import numpy as np
import pytest

from aquatrack import analyze


def _write_video(path: Path, frames: int, size=(64, 48), fps=10.0) -> None:
    writer = cv2.VideoWriter(str(path), cv2.VideoWriter_fourcc(*"mp4v"), fps, size)
    assert writer.isOpened()
    for index in range(frames):
        image = np.full((size[1], size[0], 3), index * 7 % 255, dtype=np.uint8)
        writer.write(image)
    writer.release()


class _StubTracker:
    """One fish per frame; the tracker restarts its ids at 1 on reset."""

    def __init__(self) -> None:
        self.resets = 0

    def reset(self) -> None:
        self.resets += 1

    def update(self, image: np.ndarray) -> list[analyze.TrackedBox]:
        return [analyze.TrackedBox(1, "object", 0.9, 5, 5, 25, 20)]


def _args(source: Path, output: Path) -> list[str]:
    return ["--source", str(source), "--weights", "stub.pt", "--output", str(output),
            "--model-name", "Stub detector"]


def test_video_sequence_frames_continue_and_tracks_stay_unique(tmp_path, monkeypatch, capsys):
    _write_video(tmp_path / "a.mp4", 6)
    _write_video(tmp_path / "b.mp4", 4)
    folder = tmp_path / "media" / "Transect"
    folder.mkdir(parents=True)
    (folder / "sequence.json").write_text(json.dumps({
        "format": "aquatrack-video-sequence", "version": 1, "name": "Transect",
        "clips": [{"path": "../../a.mp4", "frames": 6}, {"path": "../../b.mp4", "frames": 4}],
    }), encoding="utf-8")
    stub = _StubTracker()
    monkeypatch.setattr(analyze, "build_tracker", lambda args, device: stub)
    output = tmp_path / "out.json"

    assert analyze.main(_args(folder, output)) == 0

    result = json.loads(output.read_text(encoding="utf-8"))
    assert result["format"] == "aquatrack-analysis"
    assert result["frames"] == 10
    assert result["classes"] == ["Fish"], "a generic class name is shown as Fish"
    frames = [row[0] for row in result["observations"]]
    assert frames == list(range(1, 11)), "frames are 1-based and continue across clips"
    tracks = {row[0]: row[1] for row in result["observations"]}
    assert tracks[6] == 1 and tracks[7] == 2, "the second clip's track does not reuse id 1"
    assert stub.resets == 1, "the tracker restarts at the clip boundary"

    events = [json.loads(line) for line in capsys.readouterr().out.splitlines() if line.startswith("{")]
    assert events[0]["event"] == "start" and events[0]["total"] == 10
    assert events[-1]["event"] == "done" and events[-1]["observations"] == 10


def test_one_video_of_a_sequence_keeps_its_frame_numbers(tmp_path, monkeypatch, capsys):
    for name, frames in (("a", 6), ("b", 4), ("c", 5)):
        _write_video(tmp_path / f"{name}.mp4", frames)
    (tmp_path / "sequence.json").write_text(json.dumps({
        "format": "aquatrack-video-sequence", "version": 1, "name": "Transect",
        "clips": [{"path": "a.mp4", "frames": 6}, {"path": "b.mp4", "frames": 4},
                  {"path": "c.mp4", "frames": 5}],
    }), encoding="utf-8")
    monkeypatch.setattr(analyze, "build_tracker", lambda args, device: _StubTracker())
    output = tmp_path / "out.json"
    assert analyze.main([*_args(tmp_path, output), "--clip", "2"]) == 0
    result = json.loads(output.read_text(encoding="utf-8"))
    assert result["frames"] == 15
    assert [row[0] for row in result["observations"]] == [7, 8, 9, 10]
    progress = [json.loads(line) for line in capsys.readouterr().out.splitlines()
                if '"progress"' in line]
    assert (progress[-1]["done"], progress[-1]["total"]) == (4, 4)
    assert analyze.main([*_args(tmp_path, output), "--clip", "4"]) == 1


def test_image_sequence_reads_seqinfo(tmp_path, monkeypatch):
    sequence = tmp_path / "seq"
    (sequence / "img1").mkdir(parents=True)
    (sequence / "seqinfo.ini").write_text(
        "[Sequence]\nname=seq-x\nimDir=img1\nimExt=.png\nseqLength=3\n", encoding="utf-8")
    for index in range(1, 4):
        cv2.imwrite(str(sequence / "img1" / f"{index:06d}.png"), np.zeros((20, 30, 3), np.uint8))
    media = analyze.open_media(sequence)
    assert media.kind == "image-sequence" and media.name == "seq-x" and media.total_frames == 3
    monkeypatch.setattr(analyze, "build_tracker", lambda args, device: _StubTracker())
    output = tmp_path / "out.json"
    assert analyze.main(_args(sequence, output)) == 0
    rows = json.loads(output.read_text(encoding="utf-8"))["observations"]
    assert [row[0] for row in rows] == [1, 2, 3]
    assert all(row[6] <= 29 and row[7] <= 19 for row in rows), "boxes are clipped to the frame"


def test_missing_clip_is_reported_as_an_error_event(tmp_path, capsys):
    folder = tmp_path / "Broken"
    folder.mkdir()
    (folder / "sequence.json").write_text(json.dumps({
        "format": "aquatrack-video-sequence", "clips": [{"path": "gone.mp4", "frames": 3}],
    }), encoding="utf-8")
    assert analyze.main(_args(folder, tmp_path / "out.json")) == 1
    last = json.loads(capsys.readouterr().out.strip().splitlines()[-1])
    assert last["event"] == "error" and "missing" in last["message"]


@pytest.mark.parametrize("name, expected", [("object", "Fish"), ("fish", "Fish"), ("0", "Fish"),
                                            ("crab", "Crab"), ("Small fish", "Small fish")])
def test_display_class_names(name, expected):
    assert analyze.display_class_name(name) == expected


def test_short_gaps_inside_a_track_are_filled():
    # Track 7 is missed for frames 3-4, track 8 for frames 3-9 (too long).
    rows = [[1, 7, 0, 0.9, 0, 0, 10, 10], [2, 7, 0, 0.8, 2, 0, 12, 10],
            [5, 7, 0, 0.6, 8, 0, 18, 10],
            [1, 8, 0, 0.9, 50, 50, 60, 60], [10, 8, 0, 0.9, 50, 50, 60, 60]]
    added = analyze.fill_short_gaps(rows, max_gap=3)
    assert added == 2
    filled = [row for row in rows if row[1] == 7 and row[0] in (3, 4)]
    assert [row[0] for row in filled] == [3, 4]
    # Linear between frame 2 (x1=2) and frame 5 (x1=8), at the lower confidence.
    assert [row[4] for row in filled] == [4.0, 6.0]
    assert all(row[3] == 0.6 for row in filled)
    assert not [row for row in rows if row[1] == 8 and 1 < row[0] < 10]
    assert rows == sorted(rows, key=lambda row: (row[0], row[1]))
    assert analyze.fill_short_gaps(rows, max_gap=0) == 0


def test_botsort_compensates_for_camera_motion(monkeypatch, tmp_path):
    class _Model:
        def __init__(self) -> None:
            self.names = {0: "fish"}

    monkeypatch.setattr(analyze, "_load_ultralytics", lambda weights: _Model())
    args = analyze.build_parser().parse_args(
        ["--source", "x", "--weights", "w.pt", "--output", str(tmp_path / "o.json")])
    assert args.tracker == "botsort" and args.fill_gaps == 0.5
    tracker = analyze.UltralyticsTracker("w.pt", args, "cpu")
    config = Path(tracker.tracker_config).read_text(encoding="utf-8")
    tracker.close()
    assert "tracker_type: botsort" in config
    assert "gmc_method: sparseOptFlow" in config
    assert "match_thresh: 0.9" in config


def test_media_knows_its_frame_rate(tmp_path):
    video = tmp_path / "clip.mp4"
    _write_video(video, 5, fps=12.0)
    assert analyze.open_media(video).frame_rate == pytest.approx(12.0, abs=0.5)
    sequence = tmp_path / "seq"
    (sequence / "img1").mkdir(parents=True)
    (sequence / "seqinfo.ini").write_text(
        "[Sequence]\nname=seq\nimDir=img1\nframeRate=15\nseqLength=0\nimExt=.jpg\n", encoding="utf-8")
    assert analyze.open_media(sequence).frame_rate == 15.0


def test_tracks_are_renumbered_in_order_of_appearance():
    rows = [[1, 9123, 0, 0.9, 0, 0, 1, 1], [1, 40, 0, 0.9, 0, 0, 1, 1],
            [2, 9123, 0, 0.9, 0, 0, 1, 1], [3, 7, 0, 0.9, 0, 0, 1, 1]]
    analyze.renumber_tracks(rows)
    assert [row[1] for row in rows] == [1, 2, 1, 3]


def test_a_cut_off_clip_is_reported_and_not_padded(tmp_path, monkeypatch, capsys):
    _write_video(tmp_path / "a.mp4", 6)
    _write_video(tmp_path / "b.mp4", 4)
    folder = tmp_path / "Cut"
    folder.mkdir()
    # The container claims 20 frames; only 6 can be read.
    (folder / "sequence.json").write_text(json.dumps({
        "format": "aquatrack-video-sequence", "version": 1, "name": "Cut",
        "clips": [{"path": "../a.mp4", "frames": 20}, {"path": "../b.mp4", "frames": 4}],
    }), encoding="utf-8")
    monkeypatch.setattr(analyze, "build_tracker", lambda args, device: _StubTracker())
    output = tmp_path / "out.json"
    assert analyze.main(_args(folder, output)) == 0
    result = json.loads(output.read_text(encoding="utf-8"))
    frames = [row[0] for row in result["observations"]]
    assert frames == [1, 2, 3, 4, 5, 6, 21, 22, 23, 24], "no frozen frames; the next clip keeps its place"
    assert result["frames"] == 24
    assert len(result["warnings"]) == 1 and "first 6 of 20" in result["warnings"][0]
    assert '"event": "warning"' in capsys.readouterr().out


def test_an_unreadable_clip_is_an_error(tmp_path, monkeypatch, capsys):
    (tmp_path / "bad.mp4").write_bytes(b"not a video")
    folder = tmp_path / "Bad"
    folder.mkdir()
    (folder / "sequence.json").write_text(json.dumps({
        "format": "aquatrack-video-sequence", "version": 1, "name": "Bad",
        "clips": [{"path": "../bad.mp4", "frames": 5}],
    }), encoding="utf-8")
    monkeypatch.setattr(analyze, "build_tracker", lambda args, device: _StubTracker())
    assert analyze.main(_args(folder, tmp_path / "out.json")) == 1
    assert '"event": "error"' in capsys.readouterr().out
