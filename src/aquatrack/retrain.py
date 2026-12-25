"""Fine-tune the detector in use on frames checked in AquaTrack+.

Run by the desktop app as ``python -m aquatrack.retrain --data dataset.yaml
--weights best.pt ...`` on a training set it exported (single class "fish",
whole videos held out for validation). In order:

1. score the current model on the held-out videos,
2. train a copy of it on the rest: gently, with its first layers fixed, so
   that a few hundred frames add to what it knows instead of replacing it,
3. score the copy on the same held-out frames, and say whether it is better.

The held-out videos are looked at only to score: not to stop training or pick
a checkpoint, which would favour the new model. Progress is reported as in
``aquatrack.analyze``; the results are written as JSON to ``--output``.
"""

from __future__ import annotations

import argparse
import gc
import json
import logging
import math
import sys
import time
from pathlib import Path

import yaml

from aquatrack.analyze import _load_ultralytics, emit
from aquatrack.scoring import (
    IMAGE_SUFFIXES,
    FrameScore,
    best_threshold,
    improvement,
    labels,
    match,
)

RESULTS_FORMAT = "aquatrack-retrain"
# Below this, a difference between two models says nothing about either.
MINIMUM_FRAMES = 10
MINIMUM_FISH = 30
# Less free graphics memory than this cannot hold even one picture in training.
MINIMUM_GPU_GB = 4.0


def choose_device(requested: str) -> str:
    """The device to train on; explains itself when there is none to use."""
    import torch

    if requested != "auto":
        return requested
    if not torch.cuda.is_available():
        raise RuntimeError("Retraining needs an NVIDIA graphics card, and none was found. "
                           "On the processor it would take days.")
    free, total = (value / 1024**3 for value in torch.cuda.mem_get_info(0))
    if free < MINIMUM_GPU_GB:
        raise RuntimeError(
            f"The graphics card has only {free:.1f} GB of its {total:.0f} GB free, and retraining "
            f"needs at least {MINIMUM_GPU_GB:.0f} GB. Close other programs that use it, such as "
            "local AI servers or games, then try again.")
    # Going over then fails cleanly (and the batch is halved), instead of
    # spilling into system memory and crawling.
    torch.cuda.set_per_process_memory_fraction(min(1.0, 0.95 * free / total), 0)
    return "cuda:0"


def images_of(root: Path, split: str) -> list[Path]:
    return sorted(p for p in (root / "images" / split).glob("*")
                  if p.suffix.lower() in IMAGE_SUFFIXES)


def rounds_for(images: int) -> int:
    """Passes over the training frames: more when there are fewer of them."""
    return max(10, min(60, math.ceil(9600 / max(1, images))))


def score(weights: str, images: list[Path], label_dir: Path, imgsz: int, device: str,
          text: str) -> list[FrameScore]:
    model = _load_ultralytics(weights)
    frames = []
    for index, path in enumerate(images, start=1):
        result = model.predict(str(path), imgsz=imgsz, conf=0.05, verbose=False, device=device)[0]
        height, width = result.orig_shape
        frames.append(match(result.boxes.xyxy.cpu().numpy(), result.boxes.conf.cpu().numpy(),
                            labels(label_dir / f"{path.stem}.txt", width, height)))
        emit("progress", done=index, total=len(images),
             text=f"{text}: frame {index} of {len(images)}")
    del model
    release_memory()
    return frames


def release_memory() -> None:
    import torch

    gc.collect()
    if torch.cuda.is_available():
        torch.cuda.empty_cache()


def fine_tune(weights: str, data: Path, imgsz: int, epochs: int, batch: int, device: str,
              folder: Path) -> Path:
    """Trains a copy of `weights` and returns its checkpoint."""
    import ultralytics.engine.trainer as trainer_module

    # Its mixed-precision check downloads a model; this must work offline.
    trainer_module.check_amp = lambda model: device != "cpu"
    # Its progress bars share a line with ours, which the app could not read.
    logging.getLogger("ultralytics").setLevel(logging.WARNING)
    model = _load_ultralytics(weights)
    names = getattr(model, "names", {})
    if len(names) != 1:
        raise RuntimeError("Only a detector with a single class, fish, can be retrained on "
                           f"checked frames; this one knows {len(names)}.")
    backbone = len((getattr(model.model, "yaml", None) or {}).get("backbone", []))
    started = time.monotonic()

    def batch_done(trainer) -> None:
        per_round = len(trainer.train_loader)
        steps = trainer.epochs * per_round
        batch_done.count += 1
        done = min(steps, batch_done.count)
        text = f"Training: round {min(trainer.epochs, trainer.epoch + 1)} of {trainer.epochs}"
        if done >= max(5, per_round // 2) and done < steps:
            left = (time.monotonic() - started) / done * (steps - done)
            text += (f"  ·  about {math.ceil(left / 60)} min left" if left >= 60
                     else "  ·  less than a minute left")
        emit("progress", done=done, total=steps, text=text)

    batch_done.count = 0
    model.add_callback("on_train_batch_end", batch_done)
    model.train(
        data=str(data), epochs=epochs, imgsz=imgsz, batch=batch, device=device,
        workers=0 if device == "cpu" else 2,
        optimizer="AdamW", lr0=1e-4, lrf=0.1, warmup_epochs=1.0, nbs=16, freeze=backbone,
        val=False, plots=False, seed=42, deterministic=False, verbose=False,
        project=str(folder), name="train", exist_ok=True)
    last = Path(model.trainer.last)
    del model
    release_memory()
    if not last.is_file():
        raise RuntimeError("Training ended without a model")
    return last


def judge(frames: int, fish: int, low: float, high: float) -> str:
    if frames < MINIMUM_FRAMES or fish < MINIMUM_FISH:
        return "too_few"
    if low > 0:
        return "better"
    return "worse" if high < 0 else "unclear"


def run(args: argparse.Namespace) -> dict:
    started = time.monotonic()
    root = args.data.resolve().parent
    train, held_out = images_of(root, "train"), images_of(root, "val")
    if not train or not held_out:
        raise RuntimeError("Retraining needs complete frames both to train on and, from other "
                           "videos, to test on.")
    # The exported folder is where it says it is; one that moved still works.
    data = args.work / "data.yaml"
    args.work.mkdir(parents=True, exist_ok=True)
    data.write_text(yaml.safe_dump({"path": root.as_posix(), "train": "images/train",
                                    "val": "images/val", "names": {0: "fish"}}), encoding="utf-8")
    manifest = root / "manifest.json"
    videos = (json.loads(manifest.read_text(encoding="utf-8")).get("videoOf", {})
              if manifest.is_file() else {})
    groups = [videos.get(path.stem, path.stem) for path in held_out]

    device = choose_device(args.device)
    emit("start", total=0, model=args.model_name, device=device)
    label_dir = root / "labels" / "val"
    current = score(args.weights, held_out, label_dir, args.imgsz, device,
                    "Testing the current model")
    epochs = args.epochs or rounds_for(len(train))
    emit("stage", text=f"Training on {len(train)} frames, {epochs} rounds")
    weights = fine_tune(args.weights, data, args.imgsz, epochs, args.batch, device, args.work)
    new = score(str(weights), held_out, label_dir, args.imgsz, device, "Testing the new model")

    before, after = best_threshold(current), best_threshold(new)
    low, high = improvement(current, new, groups, (before["threshold"], after["threshold"]))
    fish = sum(frame.fish for frame in current)
    verdict = judge(len(held_out), fish, low, high)
    return {
        "format": RESULTS_FORMAT,
        "weights": weights.resolve().as_posix(),
        "verdict": verdict,
        "current": before,
        "new": after,
        "difference": {"f1": after["f1"] - before["f1"], "low": low, "high": high},
        # Too few frames to choose a threshold by: keep the one in use.
        "confidence": args.confidence if verdict == "too_few" else after["threshold"],
        "trainFrames": len(train),
        "testFrames": len(held_out),
        "testVideos": len(set(groups)),
        "testFish": fish,
        "epochs": epochs,
        "imageSize": args.imgsz,
        "seconds": round(time.monotonic() - started, 1),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--data", type=Path, required=True, help="dataset.yaml of the export")
    parser.add_argument("--weights", required=True, help="the model to start from")
    parser.add_argument("--model-name", default="the current model")
    parser.add_argument("--imgsz", type=int, default=640)
    parser.add_argument("--confidence", type=float, default=0.0,
                        help="threshold the current model is used at")
    parser.add_argument("--work", type=Path, required=True, help="folder for checkpoints")
    parser.add_argument("--output", type=Path, required=True, help="results JSON to write")
    parser.add_argument("--epochs", type=int, default=0, help="0: by the number of frames")
    parser.add_argument("--batch", type=int, default=8)
    parser.add_argument("--device", default="auto", help="auto, cpu or cuda:0")
    args = parser.parse_args(argv)
    try:
        results = run(args)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(results, indent=2), encoding="utf-8")
    except ImportError as failure:
        emit("error", message=f"Retraining needs a Python package that is missing: {failure.name}")
        return 2
    except Exception as failure:  # noqa: BLE001 - any failure is reported to the app
        message = str(failure) or type(failure).__name__
        if "out of memory" in message.lower():
            message = ("The graphics card ran out of memory. Close other programs that use it, "
                       "then try again.")
        emit("error", message=message)
        return 1
    emit("done", output=str(args.output), verdict=results["verdict"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
