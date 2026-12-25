import json

import pytest

from aquatrack.datasets.sfishtrack import prepare_dataset


def _make_dataset(root, videos=10, frames=6):
    """A tiny SFISHTRACK: each frame has one tight box and one loose box
    (a diagonal fish fills little of its rectangle)."""
    (root / "Annotations").mkdir(parents=True)
    for number in range(1, videos + 1):
        frames_dir = root / "Frames" / f"video_{number:03d}"
        frames_dir.mkdir(parents=True)
        images, annotations = [], []
        for frame in range(frames):
            (frames_dir / f"frame_{frame:06d}.jpg").write_bytes(b"jpg")
            images.append({"id": frame + 1, "file_name": f"{frame:06d}.png", "height": 100,
                           "width": 200, "frame_id": frame, "video_id": 1})
            annotations.append({"id": 2 * frame + 1, "image_id": frame + 1, "category_id": 1,
                                "bbox": [10, 10, 20, 10], "area": 120, "iscrowd": 0, "track_id": 1})
            annotations.append({"id": 2 * frame + 2, "image_id": frame + 1, "category_id": 1,
                                "bbox": [50, 50, 40, 40], "area": 320, "iscrowd": 0, "track_id": 2})
        (root / "Annotations" / f"video{number:03d}.json").write_text(json.dumps({
            "videos": [{"id": 1, "name": "video_1"}],
            "categories": [{"id": 1, "name": "object"}],
            "images": images, "annotations": annotations}), encoding="utf-8")


def test_every_box_is_kept_by_default(tmp_path):
    _make_dataset(tmp_path / "src", videos=4)
    report = prepare_dataset(tmp_path / "src", tmp_path / "out", method="copy")
    train = report["splits"]["train"]
    assert train["low_fill_ratio_boxes"] == 0
    assert train["annotations"] == 2 * train["images"]
    # The old filter is still available, and drops the loose (20% fill) box.
    filtered = prepare_dataset(tmp_path / "src", tmp_path / "out2", method="copy", min_fill_ratio=0.3)
    assert filtered["splits"]["train"]["low_fill_ratio_boxes"] == filtered["splits"]["train"]["images"]


def test_whole_videos_are_held_out_for_test(tmp_path):
    _make_dataset(tmp_path / "src", videos=10)
    report = prepare_dataset(tmp_path / "src", tmp_path / "out", method="copy",
                             validation_fraction=0.2, test_fraction=0.1)
    names = {split: set(stats["video_names"]) for split, stats in report["splits"].items()}
    assert len(names["val"]) == 2 and len(names["test"]) == 1 and len(names["train"]) == 7
    assert not (names["train"] & names["val"] or names["train"] & names["test"]
                or names["val"] & names["test"])
    assert len(list((tmp_path / "out" / "images" / "test").iterdir())) == 6


def test_frame_stride_keeps_every_nth_frame(tmp_path):
    _make_dataset(tmp_path / "src", videos=4, frames=7)
    report = prepare_dataset(tmp_path / "src", tmp_path / "out", method="copy", frame_stride=3)
    # Frames 0, 3 and 6 of each video.
    assert report["splits"]["train"]["images"] == 3 * report["splits"]["train"]["videos"]
    assert report["frame_stride"] == 3


def test_bad_fractions_are_rejected(tmp_path):
    _make_dataset(tmp_path / "src", videos=4)
    with pytest.raises(ValueError):
        prepare_dataset(tmp_path / "src", tmp_path / "out", validation_fraction=0.5, test_fraction=0.5)
    with pytest.raises(ValueError):
        prepare_dataset(tmp_path / "src", tmp_path / "out", frame_stride=0)
