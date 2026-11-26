import json

from aquatrack.datasets.ozfish import prepare_dataset


def _make_ozfish(root, deployments=8):
    manifests = root / "labelled" / "manifests"
    frames = root / "labelled" / "frames" / "batch01"
    manifests.mkdir(parents=True)
    frames.mkdir(parents=True)
    lines = []
    for number in range(deployments):
        for side in "LR":  # both cameras of one stereo drop
            ref = f"A{number:06d}_{side}.avi.100.png"
            (frames / f"{ref}-1-1.png").write_bytes(b"png")
            lines.append(json.dumps({
                "source-ref": ref,
                "batch01": {"annotations": [{"class_id": 0, "left": 100, "top": 50,
                                             "width": 200, "height": 100},
                                            {"class_id": 0, "left": 1900, "top": 10,
                                             "width": 50, "height": 20}],  # crosses the edge
                            "image_size": [{"width": 1920, "height": 1080, "depth": 3}]}}))
    (manifests / "batch01.json-1-1").write_text("\n".join(lines), encoding="utf-8")


def test_ozfish_converts_boxes_and_keeps_stereo_pairs_together(tmp_path):
    _make_ozfish(tmp_path / "src")
    report = prepare_dataset(tmp_path / "src", tmp_path / "out", method="copy",
                             validation_fraction=0.25, test_fraction=0.25)
    splits = report["splits"]
    assert sum(s["images"] for s in splits.values()) == 16
    assert all(s["missing_frames"] == 0 for s in splits.values())
    deployments = [set(splits[s]["deployments"]) for s in ("train", "val", "test")]
    assert not (deployments[0] & deployments[1] or deployments[0] & deployments[2]
                or deployments[1] & deployments[2])
    # Each deployment's two cameras share a split: images are even per split.
    assert all(s["images"] == 2 * len(s["deployments"]) for s in splits.values())

    label = next((tmp_path / "out" / "labels" / "train").glob("*.txt")).read_text().split("\n")
    cls, cx, cy, w, h = map(float, label[0].split())
    assert cls == 0 and abs(cx - 200 / 1920) < 1e-6 and abs(w - 200 / 1920) < 1e-6
    assert abs(cy - 100 / 1080) < 1e-6 and abs(h - 100 / 1080) < 1e-6
    # The edge-crossing box is clipped to the frame, not dropped.
    assert abs(float(label[1].split()[3]) - 20 / 1920) < 1e-6
