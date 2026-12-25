"""Detect and track fish over any media AquaTrack+ can review.

Run by the desktop app as ``python -m aquatrack.analyze --source PATH ...``.
``PATH`` is what Review opens: a video file, a video sequence folder
(``sequence.json``) or a BrackishMOT image sequence (``seqinfo.ini``).

Frames are numbered exactly as the app numbers them: 1-based and continuous
across the clips of a video sequence. Track IDs stay unique across clips (the
tracker restarts at each clip boundary, because objects cannot be followed
across a cut).

Progress is written to stdout as one JSON object per line, so the app can show
it without parsing log text::

    {"event": "start", "total": 1067, "model": "...", "device": "cuda:0"}
    {"event": "stage", "text": "Loading the model"}
    {"event": "progress", "done": 120, "total": 1067, "fps": 41.2}
    {"event": "warning", "message": "..."}
    {"event": "done", "observations": 8123, "tracks": 57, "output": "..."}
    {"event": "error", "message": "..."}

Results are written as compact JSON (see ``write_results``).
"""

from __future__ import annotations

import argparse
import configparser
import json
import math
import sys
import tempfile
import time
from collections import defaultdict
from collections.abc import Iterator
from dataclasses import dataclass, field
from itertools import pairwise
from pathlib import Path
from typing import Any, Protocol

import numpy as np

from aquatrack.tracking import IoUTracker
from aquatrack.tracklets import distinct_boxes, drop_brief_tracks, rejoin_tracks
from aquatrack.types import GENERIC_CLASS_NAMES, BoundingBox, Detection

RESULTS_FORMAT = "aquatrack-analysis"


def emit(event: str, **payload: Any) -> None:
    print(json.dumps({"event": event, **payload}), flush=True)


# ---------------------------------------------------------------------------
# Media


@dataclass(slots=True)
class Clip:
    path: Path
    frames: int


@dataclass(slots=True)
class Media:
    kind: str  # "video", "video-sequence" or "image-sequence"
    name: str
    clips: list[Clip] = field(default_factory=list)
    images: list[Path] = field(default_factory=list)
    frame_rate: float = 30.0  # turns time-based settings (gap filling) into frames

    @property
    def total_frames(self) -> int:
        if self.kind == "image-sequence":
            return len(self.images)
        return sum(clip.frames for clip in self.clips)


def _video_frame_count(path: Path) -> int:
    import cv2

    capture = cv2.VideoCapture(str(path))
    try:
        return max(0, int(capture.get(cv2.CAP_PROP_FRAME_COUNT)))
    finally:
        capture.release()


def _video_frame_rate(path: Path) -> float:
    import cv2

    capture = cv2.VideoCapture(str(path))
    try:
        rate = float(capture.get(cv2.CAP_PROP_FPS) or 0.0)
    finally:
        capture.release()
    return rate if math.isfinite(rate) and rate > 0 else 30.0


def open_media(source: Path) -> Media:
    source = source.resolve()
    if source.is_dir() and (source / "seqinfo.ini").is_file():
        parser = configparser.ConfigParser()
        parser.read(source / "seqinfo.ini", encoding="utf-8")
        section = parser["Sequence"]
        image_dir = source / section.get("imDir", "img1")
        extension = section.get("imExt", ".jpg")
        length = int(section.get("seqLength", "0"))
        images = [image_dir / f"{index:06d}{extension}" for index in range(1, length + 1)]
        return Media("image-sequence", section.get("name", source.name), images=images,
                     frame_rate=float(section.get("frameRate", "30") or 30))
    if source.is_dir() and (source / "sequence.json").is_file():
        manifest = json.loads((source / "sequence.json").read_text(encoding="utf-8"))
        if manifest.get("format") != "aquatrack-video-sequence":
            raise ValueError(f"{source / 'sequence.json'} is not an AquaTrack video sequence")
        clips = []
        for entry in manifest.get("clips", []):
            path = Path(entry["path"])
            path = path if path.is_absolute() else (source / path)
            path = path.resolve()
            if not path.is_file():
                raise FileNotFoundError(f"A video in this sequence is missing: {path}")
            frames = int(entry.get("frames") or 0) or _video_frame_count(path)
            clips.append(Clip(path, frames))
        if not clips:
            raise ValueError("The video sequence lists no videos")
        return Media("video-sequence", manifest.get("name") or source.name, clips=clips,
                     frame_rate=_video_frame_rate(clips[0].path))
    if source.is_file():
        return Media("video", source.stem, clips=[Clip(source, _video_frame_count(source))],
                     frame_rate=_video_frame_rate(source))
    raise FileNotFoundError(f"Nothing reviewable at {source}")


# Containers often claim a frame or two more than the stream holds.
FRAMES_MISSING_TOLERATED = 2


def iterate_frames(
    media: Media, problems: list[str] | None = None, only_clip: int = 0
) -> Iterator[tuple[int, int, np.ndarray]]:
    """Yields (global 1-based frame, clip index, BGR image).

    A clip that ends early (a damaged or cut-off recording) yields only the
    frames it has; the next clip still starts at its own frame number. What
    was left out is described in `problems`. `only_clip` (1-based) reads just
    that clip, under the same frame numbers.
    """
    import cv2

    if media.kind == "image-sequence":
        for index, path in enumerate(media.images, start=1):
            image = cv2.imread(str(path), cv2.IMREAD_COLOR)
            if image is None:
                raise OSError(f"Could not read {path}")
            yield index, 0, image
        return

    first = 1
    for clip_index, clip in enumerate(media.clips):
        if only_clip and clip_index != only_clip - 1:
            first += clip.frames
            continue
        capture = cv2.VideoCapture(str(clip.path))
        if not capture.isOpened():
            raise OSError(f"Could not open {clip.path}")
        local = 0
        try:
            # Never more frames than the app shows for this clip, so frame
            # numbers line up even if a container miscounts.
            while local < clip.frames:
                ok, image = capture.read()
                if not ok:
                    break
                yield first + local, clip_index, image
                local += 1
        finally:
            capture.release()
        if local == 0 and clip.frames > 0:
            raise OSError(f"No frame of {clip.path} could be read; the file may be damaged")
        if problems is not None and clip.frames - local > FRAMES_MISSING_TOLERATED:
            problems.append(
                f"{clip.path.name}: only the first {local} of {clip.frames} frames could be read; "
                "the file may be damaged. The rest was not analysed.")
        first += clip.frames


# ---------------------------------------------------------------------------
# Detection + tracking


@dataclass(slots=True)
class TrackedBox:
    track_id: int
    class_name: str
    confidence: float
    x1: float
    y1: float
    x2: float
    y2: float


class FrameTracker(Protocol):
    def update(self, image: np.ndarray) -> list[TrackedBox]: ...
    def reset(self) -> None: ...


def _resolve_device(requested: str) -> str:
    if requested != "auto":
        return requested
    try:
        import torch

        return "cuda:0" if torch.cuda.is_available() else "cpu"
    except ImportError:  # pragma: no cover - torch is a hard dependency in practice
        return "cpu"


def _load_ultralytics(weights: str):
    from ultralytics import RTDETR, YOLO

    model = YOLO(weights)
    # RT-DETR checkpoints load into YOLO() but need RT-DETR's own predictor.
    if type(model.model).__name__.startswith("RTDETR"):
        model = RTDETR(weights)
    return model


class UltralyticsTracker:
    """Ultralytics detector with its ByteTrack or BoT-SORT tracker.

    BoT-SORT adds global motion compensation (sparse optical flow): it
    corrects each track's predicted box for the camera's own movement, so a
    pan or a diver's drift no longer separates a fish from its track. On
    BrackishMOT ground truth (five sequences, 225 fish) it raised IDF1 from
    0.164 (ByteTrack, 1 s memory) to 0.209 with a 3 s memory, and on survey
    footage cut new IDs by about 60 %.
    """

    def __init__(self, weights: str, args: argparse.Namespace, device: str) -> None:
        self.model = _load_ultralytics(weights)
        self.names = self.model.names
        self.args = args
        self.device = device
        self.allowed = {name.casefold() for name in args.classes}
        # ByteTrack associates low-scoring detections with existing tracks,
        # so the detector runs at a low floor and the user's threshold
        # decides which detections may start or confirm a track.
        botsort = args.tracker == "botsort"
        config = {
            "tracker_type": "botsort" if botsort else "bytetrack",
            "track_high_thresh": float(args.confidence),
            "track_low_thresh": min(0.1, float(args.confidence)),
            "new_track_thresh": float(args.confidence),
            "track_buffer": int(args.max_missed),
            # BoT-SORT's motion-corrected boxes can match on less overlap
            # (IoU >= 0.1); small, quick fish rarely overlap their last box much.
            "match_thresh": 0.9 if botsort else 0.8,
            "fuse_score": True,
        }
        if botsort:
            config.update({
                "gmc_method": "sparseOptFlow",
                "proximity_thresh": 0.5,
                "appearance_thresh": 0.8,
                "with_reid": False,
                "model": "auto",
            })
        # Kept after closing (delete=False): Ultralytics reads it by path;
        # close() removes it.
        with tempfile.NamedTemporaryFile(
            "w", suffix=".yaml", prefix="aquatrack_bytetrack_", delete=False, encoding="utf-8"
        ) as handle:
            for key, value in config.items():
                handle.write(f"{key}: {value}\n")
        self.tracker_config = handle.name
        self._persist = False
        self.camera_step: np.ndarray | None = None  # how the picture moved since the last frame
        if hasattr(self.model, "add_callback"):
            # Registered before Ultralytics' own, so its tracker gets the boxes left.
            self.model.add_callback("on_predict_postprocess_end", self._keep_distinct_boxes)

    @staticmethod
    def _keep_distinct_boxes(predictor) -> None:
        for index, result in enumerate(predictor.results):
            if result.boxes is not None and len(result.boxes) > 1:
                keep = distinct_boxes(result.boxes.xyxy.cpu().numpy(), result.boxes.conf.cpu().numpy())
                if not keep.all():
                    predictor.results[index] = result[np.flatnonzero(keep)]

    def _note_camera_steps(self) -> None:
        """Have BoT-SORT's motion estimate, made for each frame anyway, noted here."""
        for tracker in getattr(getattr(self.model, "predictor", None), "trackers", []):
            motion = getattr(tracker, "gmc", None)
            if motion is None or getattr(motion, "noted_by", None) is self:
                continue
            estimate = motion.apply

            def apply(*args, estimate=estimate, **kwargs):
                self.camera_step = np.asarray(estimate(*args, **kwargs), dtype=float)
                return self.camera_step

            motion.apply = apply
            motion.noted_by = self

    def reset(self) -> None:
        self._persist = False  # a fresh tracker for the next clip

    def update(self, image: np.ndarray) -> list[TrackedBox]:
        self.camera_step = None
        results = self.model.track(
            source=image,
            persist=self._persist,
            tracker=self.tracker_config,
            conf=min(0.1, float(self.args.confidence)),
            iou=float(self.args.iou),
            imgsz=int(self.args.imgsz),
            device=self.device,
            verbose=False,
        )
        self._persist = True
        self._note_camera_steps()  # from the second frame on; the first has nothing before it
        boxes: list[TrackedBox] = []
        for result in results:
            if result.boxes is None or result.boxes.id is None:
                continue
            ids = result.boxes.id.int().cpu().tolist()
            classes = result.boxes.cls.int().cpu().tolist()
            confidences = result.boxes.conf.cpu().tolist()
            coordinates = result.boxes.xyxy.cpu().tolist()
            for track_id, class_id, confidence, (x1, y1, x2, y2) in zip(
                ids, classes, confidences, coordinates, strict=True
            ):
                name = str(self.names.get(class_id, class_id))
                if self.allowed and name.casefold() not in self.allowed:
                    continue
                boxes.append(TrackedBox(track_id, name, confidence, x1, y1, x2, y2))
        return boxes

    def close(self) -> None:
        Path(self.tracker_config).unlink(missing_ok=True)


class DetectorWithIoUTracker:
    """Any per-frame detector followed by the transparent IoU tracker."""

    def __init__(self, detect, args: argparse.Namespace) -> None:
        self.detect = detect
        self.args = args
        self.reset()

    def reset(self) -> None:
        self.tracker = IoUTracker(
            match_iou=float(self.args.match_iou),
            max_missed=int(self.args.max_missed),
            min_hits=int(self.args.min_hits),
        )

    def update(self, image: np.ndarray) -> list[TrackedBox]:
        detections = self.detect(image)
        if len(detections) > 1:
            keep = distinct_boxes(
                np.array([(d.bbox.x1, d.bbox.y1, d.bbox.x2, d.bbox.y2) for d in detections]),
                np.array([d.confidence for d in detections]))
            detections = [d for d, kept in zip(detections, keep, strict=True) if kept]
        tracks = self.tracker.update(detections)
        return [
            TrackedBox(
                track.track_id, track.class_name, track.confidence,
                track.bbox.x1, track.bbox.y1, track.bbox.x2, track.bbox.y2,
            )
            for track in tracks
            if track.confirmed
        ]

    def close(self) -> None:
        pass


def ultralytics_detector(weights: str, args: argparse.Namespace, device: str):
    model = _load_ultralytics(weights)
    allowed = {name.casefold() for name in args.classes}

    def detect(image: np.ndarray) -> list[Detection]:
        detections = []
        for result in model.predict(
            source=image, conf=float(args.confidence), iou=float(args.iou),
            imgsz=int(args.imgsz), device=device, verbose=False,
        ):
            for box in result.boxes:
                class_id = int(box.cls.item())
                name = str(result.names[class_id])
                if allowed and name.casefold() not in allowed:
                    continue
                x1, y1, x2, y2 = (float(value) for value in box.xyxy[0].tolist())
                detections.append(
                    Detection(BoundingBox(x1, y1, x2, y2), float(box.conf.item()), class_id, name)
                )
        return detections

    return detect


def torchvision_detector(weights: str, args: argparse.Namespace, device: str):
    """Faster R-CNN (ResNet50-FPN-v2) trained with tools/train_faster_rcnn.py."""
    import torch
    from torchvision.models.detection import fasterrcnn_resnet50_fpn_v2
    from torchvision.models.detection.faster_rcnn import FastRCNNPredictor

    state = torch.load(weights, map_location=device, weights_only=True)
    if isinstance(state, dict) and "model" in state and isinstance(state["model"], dict):
        state = state["model"]
    class_count = int(state["roi_heads.box_predictor.cls_score.weight"].shape[0])
    names = list(args.class_names) or ["fish"]
    model = fasterrcnn_resnet50_fpn_v2(weights=None, weights_backbone=None,
                                      min_size=int(args.imgsz), max_size=int(args.imgsz))
    model.roi_heads.box_predictor = FastRCNNPredictor(
        model.roi_heads.box_predictor.cls_score.in_features, class_count
    )
    model.load_state_dict(state)
    model.to(device).eval()

    @torch.no_grad()
    def detect(image: np.ndarray) -> list[Detection]:
        rgb = np.ascontiguousarray(image[:, :, ::-1])
        tensor = torch.from_numpy(rgb).permute(2, 0, 1).float().div(255).to(device)
        prediction = model([tensor])[0]
        detections = []
        for box, score, label in zip(
            prediction["boxes"].cpu().tolist(), prediction["scores"].cpu().tolist(),
            prediction["labels"].cpu().tolist(), strict=True,
        ):
            if score < float(args.confidence):
                continue
            index = int(label) - 1  # 0 is background
            name = names[index] if 0 <= index < len(names) else "fish"
            detections.append(Detection(BoundingBox(*box), float(score), index, name))
        return detections

    return detect


def build_tracker(args: argparse.Namespace, device: str):
    backend = args.backend.lower()
    if "torchvision" in backend or "faster" in backend:
        return DetectorWithIoUTracker(torchvision_detector(args.weights, args, device), args)
    if args.tracker in ("bytetrack", "botsort"):
        return UltralyticsTracker(args.weights, args, device)
    return DetectorWithIoUTracker(ultralytics_detector(args.weights, args, device), args)


# ---------------------------------------------------------------------------
# Results


def fill_short_gaps(rows: list[list[float]], max_gap: int) -> int:
    """Fill gaps of up to `max_gap` frames inside each track, in place.

    A fish the detector misses for a few frames otherwise vanishes and comes
    back under the same ID, its box and name blinking out on screen. The
    missing boxes are interpolated linearly between the two sides, with the
    lower of their confidences. Against BrackishMOT ground truth, filling up
    to half a second raised IDF1 slightly (0.209 to 0.214); a full second
    did not help. Returns how many boxes were added.
    """
    if max_gap < 1:
        return 0
    by_track: dict[int, list[list[float]]] = defaultdict(list)
    for row in rows:
        by_track[int(row[1])].append(row)
    added: list[list[float]] = []
    for path in by_track.values():
        path.sort(key=lambda row: row[0])
        for a, b in pairwise(path):
            gap = int(b[0] - a[0])
            if 1 < gap <= max_gap + 1:
                for step in range(1, gap):
                    t = step / gap
                    added.append([a[0] + step, a[1], a[2], min(a[3], b[3])] +
                                 [round(a[i] + (b[i] - a[i]) * t, 1) for i in range(4, 8)])
    rows.extend(added)
    rows.sort(key=lambda row: (row[0], row[1]))
    return len(added)


def renumber_tracks(rows: list[list[float]]) -> None:
    """Number tracks 1, 2, 3... in the order fish first appear, in place.

    Trackers spend an ID on every tentative track, including the many they
    drop a frame later, so a 23-second clip with 147 tracks came back with
    IDs up to 9,123 - which reads as thousands of fish. Rows must be sorted
    by frame (fill_short_gaps leaves them so).
    """
    mapping: dict[int, int] = {}
    for row in rows:
        row[1] = mapping.setdefault(int(row[1]), len(mapping) + 1)


def display_class_name(name: str) -> str:
    """Fish-dataset models often call their only class "object" or "0"."""
    cleaned = name.strip()
    if cleaned.casefold() in GENERIC_CLASS_NAMES or cleaned.casefold() == "fish":
        return "Fish"
    return cleaned[:1].upper() + cleaned[1:]


def write_results(path: Path, media: Media, args: argparse.Namespace,
                  rows: list[list[float]], classes: list[str], elapsed: float,
                  filled: int = 0, problems: list[str] | None = None,
                  rejoined: int = 0, brief: int = 0) -> None:
    """Rows are [frame, track, class index, confidence, x1, y1, x2, y2]."""
    payload = {
        "format": RESULTS_FORMAT,
        "version": 1,
        "source": str(Path(args.source).resolve()),
        "name": media.name,
        "frames": media.total_frames,
        "model": {"name": args.model_name or Path(args.weights).name, "weights": args.weights,
                  "backend": args.backend},
        "tracker": args.tracker,
        "filledGaps": filled,  # boxes interpolated inside short gaps (see fill_short_gaps)
        "rejoinedTracks": rejoined,  # given their earlier ID back (see tracklets.py)
        "briefTracksLeftOut": brief,
        "settings": {"confidence": args.confidence, "iou": args.iou, "imgsz": args.imgsz,
                     "minTrackSeconds": args.min_track_seconds, "rejoinSeconds": args.rejoin_seconds},
        "elapsedSeconds": round(elapsed, 2),
        "warnings": problems or [],
        "classes": classes,
        "columns": ["frame", "track", "class", "confidence", "x1", "y1", "x2", "y2"],
        "observations": rows,
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".part")
    temporary.write_text(json.dumps(payload, separators=(",", ":")), encoding="utf-8")
    temporary.replace(path)


def run(args: argparse.Namespace) -> int:
    media = open_media(Path(args.source))
    total = media.total_frames
    before = 0  # frames ahead of the ones to analyse
    if args.clip:
        if not 1 <= args.clip <= len(media.clips):
            raise ValueError(f"There is no video {args.clip} in {media.name}")
        before = sum(clip.frames for clip in media.clips[: args.clip - 1])
        total = media.clips[args.clip - 1].frames
    device = _resolve_device(args.device)
    emit("start", total=total, name=media.name, device=device,
         model=args.model_name or Path(args.weights).name, clips=1 if args.clip else len(media.clips) or 1)

    emit("stage", text="Loading the model")
    tracker = build_tracker(args, device)
    emit("stage", text="Detecting and tracking")
    rows: list[list[float]] = []
    clip_rows: list[list[float]] = []  # of the clip being analysed
    camera: dict[int, np.ndarray] = {}  # the clip's frames, against its first one
    moved = np.eye(3)
    rejoined = brief = 0
    problems: list[str] = []
    classes: list[str] = []
    class_index: dict[str, int] = {}
    track_offset = 0
    clip_max_id = 0
    current_clip = 0
    started = time.perf_counter()
    last_report = 0.0
    done = 0

    def finish_clip(frames: int) -> None:
        nonlocal rejoined, brief, moved
        rejoined += rejoin_tracks(clip_rows, round(args.rejoin_seconds * media.frame_rate), camera)
        # A clip of a second or two has only short tracks: a third of it will do.
        brief += drop_brief_tracks(
            clip_rows, min(round(args.min_track_seconds * media.frame_rate), frames // 3))
        rows.extend(clip_rows)
        clip_rows.clear()
        camera.clear()
        moved = np.eye(3)

    clip_first = 0
    try:
        for frame, clip_index, image in iterate_frames(media, problems, args.clip):
            if clip_index != current_clip:
                finish_clip(frame - clip_first)
                clip_first = 0
                tracker.reset()
                track_offset += clip_max_id
                clip_max_id = 0
                current_clip = clip_index
            height, width = image.shape[:2]
            clip_first = clip_first or frame
            boxes = tracker.update(image)
            step = getattr(tracker, "camera_step", None)
            if step is not None and np.isfinite(step).all():
                moved = np.vstack([step, [0.0, 0.0, 1.0]]) @ moved
            camera[frame] = moved
            for box in boxes:
                clip_max_id = max(clip_max_id, int(box.track_id))
                name = display_class_name(box.class_name)
                if name not in class_index:
                    class_index[name] = len(classes)
                    classes.append(name)
                x1 = max(0.0, min(float(box.x1), width - 1.0))
                y1 = max(0.0, min(float(box.y1), height - 1.0))
                x2 = max(0.0, min(float(box.x2), width - 1.0))
                y2 = max(0.0, min(float(box.y2), height - 1.0))
                if x2 - x1 < 1.0 or y2 - y1 < 1.0 or not math.isfinite(box.confidence):
                    continue
                clip_rows.append([frame, track_offset + int(box.track_id), class_index[name],
                             round(float(box.confidence), 4), round(x1, 1), round(y1, 1),
                             round(x2, 1), round(y2, 1)])
            done = frame - before
            now = time.perf_counter()
            if now - last_report >= 0.4 or done == total:
                last_report = now
                emit("progress", done=done, total=total,
                     fps=round(done / max(now - started, 1e-6), 1))
        if clip_first:
            finish_clip(before + done - clip_first + 1)
    finally:
        close = getattr(tracker, "close", None)
        if close:
            close()

    elapsed = time.perf_counter() - started
    filled = fill_short_gaps(rows, round(float(args.fill_gaps) * media.frame_rate))
    renumber_tracks(rows)
    output = Path(args.output)
    for problem in problems:
        emit("warning", message=problem)
    write_results(output, media, args, rows, classes, elapsed, filled, problems, rejoined, brief)
    emit("done", observations=len(rows), tracks=len({row[1] for row in rows}),
         rejoined=rejoined, brief=brief,
         frames=done, seconds=round(elapsed, 1), output=str(output))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="aquatrack.analyze", description=__doc__.split("\n")[0])
    parser.add_argument("--source", required=True, help="Video, video sequence or image sequence")
    parser.add_argument("--clip", type=int, default=0,
                        help="Only this video of a sequence, counted from 1 (0 = all)")
    parser.add_argument("--weights", required=True)
    parser.add_argument("--backend", default="ultralytics")
    parser.add_argument("--model-name", default="")
    parser.add_argument("--output", required=True)
    parser.add_argument("--confidence", type=float, default=0.35)
    parser.add_argument("--iou", type=float, default=0.7)
    parser.add_argument("--imgsz", type=int, default=640)
    parser.add_argument("--device", default="auto")
    parser.add_argument("--tracker", choices=["botsort", "bytetrack", "iou"], default="botsort")
    parser.add_argument("--fill-gaps", type=float, default=0.5,
                        help="Interpolate gaps inside a track up to this many seconds (0 = off)")
    parser.add_argument("--rejoin-seconds", type=float, default=1.5,
                        help="Join a track to one that starts within this many seconds of its end, "
                             "where the fish was heading (0 = off)")
    parser.add_argument("--min-track-seconds", type=float, default=1.0,
                        help="Leave out tracks shorter than this (0 = keep all)")
    parser.add_argument("--match-iou", type=float, default=0.3)
    parser.add_argument("--min-hits", type=int, default=3)
    # Frames a lost track keeps its ID (3 s at 30 fps); matches the app's default.
    parser.add_argument("--max-missed", type=int, default=90)
    parser.add_argument("--classes", nargs="*", default=[],
                        help="Keep only these detector classes (case-insensitive)")
    parser.add_argument("--class-names", nargs="*", default=[],
                        help="Names for a torchvision model's classes, in index order")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return run(args)
    except KeyboardInterrupt:
        emit("error", message="Cancelled")
        return 130
    except Exception as error:  # noqa: BLE001 - any failure is reported to the app, verbatim
        emit("error", message=f"{type(error).__name__}: {error}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
