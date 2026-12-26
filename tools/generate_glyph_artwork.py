"""Regenerate src/ui/common/GlyphArtwork.cpp from the Phosphor icon set.

The desktop app draws its icons from Phosphor (https://phosphoricons.com,
MIT licence): the regular weight for everyday icons and the duotone weight
for active and feature icons. Rather than shipping SVG files as a Qt
resource, the inner markup of each icon is embedded as text so the build
stays free of binary assets and every glyph is reviewable in a diff.

Usage:
    npm pack @phosphor-icons/core@<version>      # or download the tarball
    tar -xzf phosphor-icons-core-<version>.tgz
    python tools/generate_glyph_artwork.py package/assets --version <version>
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "src" / "ui" / "common" / "GlyphArtwork.cpp"

# Glyph enumerator -> Phosphor icon name. Order follows enum class Glyph.
GLYPHS: list[tuple[str, str]] = [
    ("Dashboard", "squares-four"),
    ("Video", "video-camera"),
    ("Review", "monitor-play"),
    ("Analytics", "chart-bar"),
    ("Datasets", "database"),
    ("Models", "brain"),
    ("Settings", "sliders-horizontal"),
    ("Help", "question"),
    ("Theme", "circle-half"),
    ("Bell", "bell-simple"),
    ("User", "user"),
    ("Search", "magnifying-glass"),
    ("Filter", "funnel-simple"),
    ("Camera", "camera"),
    ("Expand", "arrows-out-simple"),
    ("More", "dots-three"),
    ("Play", "play"),
    ("Pause", "pause"),
    ("Previous", "skip-back"),
    ("Next", "skip-forward"),
    ("Volume", "speaker-high"),
    ("Fullscreen", "corners-out"),
    ("ChevronRight", "caret-right"),
    ("Annotations", "bounding-box"),
    ("Tracks", "path"),
    ("Species", "fish"),
    ("Events", "pulse"),
    ("Environment", "waves"),
    ("Files", "folder-open"),
    ("Clock", "clock"),
    ("Alert", "warning"),
    ("Refresh", "arrows-clockwise"),
    ("Send", "paper-plane-tilt"),
    ("Sparkle", "sparkle"),
    ("Merge", "arrows-merge"),
    ("Split", "scissors"),
    ("Undo", "arrow-u-up-left"),
    ("Redo", "arrow-u-up-right"),
    ("Save", "floppy-disk"),
    ("Export", "download-simple"),
    ("Drop", "drop"),
    ("Minimize", "minus"),
    ("Maximize", "square"),
    ("Restore", "copy"),
    ("Close", "x"),
    ("ListView", "list-bullets"),
    ("GridView", "grid-four"),
    ("Inspect", "magnifying-glass-plus"),
    ("JumpStart", "skip-back"),
    ("JumpEnd", "skip-forward"),
    ("StepBack", "caret-left"),
    ("StepForward", "caret-right"),
    # Tools and commands (menu bar and page toolbars).
    ("Cursor", "cursor"),
    ("Accept", "check-circle"),
    ("Reject", "x-circle"),
    ("Trash", "trash"),
    ("Add", "plus"),
    ("NewFile", "file-plus"),
    ("Import", "file-arrow-down"),
    ("FrameDone", "check-square"),
    ("Detect", "scan"),
    ("Train", "graduation-cap"),
    ("AddFolder", "folder-plus"),
    ("NewSequence", "film-strip"),
    ("SequenceFolder", "stack"),
    ("Relabel", "tag"),
    ("TrainingSet", "package"),
    ("ArrowLeft", "arrow-left"),
    ("ArrowRight", "arrow-right"),
    ("Keyboard", "keyboard"),
    ("Columns", "table"),
    ("History", "clock-counter-clockwise"),
    ("Report", "clipboard-text"),
    ("Comment", "chat"),
    ("Bookmark", "bookmark-simple"),
]

# Transport controls read better solid than outlined, in every style.
SOLID = {"Play", "Pause", "JumpStart", "JumpEnd", "StepBack", "StepForward"}

ALLOWED_ELEMENTS = {"path", "circle", "rect", "line", "polyline", "polygon", "ellipse"}


def inner_markup(svg: str, name: str) -> str:
    """The drawing elements of one icon, minus the <svg> wrapper and comments."""
    svg = re.sub(r"<!--.*?-->", "", svg, flags=re.DOTALL)
    match = re.search(r"<svg\b[^>]*>(.*)</svg>", svg, flags=re.DOTALL)
    if not match:
        raise ValueError(f"{name}: no <svg> element")
    body = " ".join(match.group(1).split())
    # Phosphor pads some icons with an invisible full-size rectangle.
    body = re.sub(r'<rect width="256" height="256" fill="none"\s*/>', "", body).strip()
    for element in re.findall(r"<\s*([a-zA-Z]+)", body):
        if element not in ALLOWED_ELEMENTS:
            raise ValueError(f"{name}: unexpected <{element}> element")
    if ')svg"' in body:
        raise ValueError(f"{name}: would terminate the raw string literal")
    return body


def artwork(assets: Path, weight: str, icon: str) -> str:
    suffix = "" if weight == "regular" else f"-{weight}"
    path = assets / weight / f"{icon}{suffix}.svg"
    return inner_markup(path.read_text(encoding="utf-8"), f"{icon}{suffix}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("assets", type=Path, help="@phosphor-icons/core package/assets directory")
    parser.add_argument("--version", required=True, help="Phosphor version, for the header")
    arguments = parser.parse_args()

    cases = []
    for enumerator, icon in GLYPHS:
        regular = artwork(arguments.assets, "fill" if enumerator in SOLID else "regular", icon)
        duotone = artwork(arguments.assets, "fill" if enumerator in SOLID else "duotone", icon)
        cases.append(
            f"    case Glyph::{enumerator}:  // {icon}\n"
            f"        return duotone\n"
            f'            ? QByteArrayLiteral(R"svg({duotone})svg")\n'
            f'            : QByteArrayLiteral(R"svg({regular})svg");'
        )

    OUTPUT.write_text(
        "// Generated by tools/generate_glyph_artwork.py. Do not edit by hand.\n"
        f"//\n// Icon artwork from Phosphor Icons v{arguments.version} (https://phosphoricons.com).\n"
        "// MIT License. Copyright (c) 2023 Phosphor Icons.\n"
        "// See third_party/phosphor/LICENSE for the full licence text.\n\n"
        '#include "ui/common/GlyphArtwork.h"\n\n'
        "namespace aquatrack::ui {\n\n"
        "QByteArray glyphArtwork(Glyph glyph, GlyphStyle style)\n{\n"
        "    const bool duotone = style == GlyphStyle::Duotone;\n"
        "    switch (glyph) {\n"
        + "\n".join(cases)
        + "\n    }\n    return {};\n}\n\n}  // namespace aquatrack::ui\n",
        encoding="utf-8",
        newline="\n",
    )
    print(f"wrote {OUTPUT.relative_to(ROOT)} ({len(GLYPHS)} glyphs)")


if __name__ == "__main__":
    main()
