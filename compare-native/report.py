"""Reads the table rows of every round and prints the median of each number."""

import pathlib
import statistics
import sys

FRAMES = ["color", "text", "grow", "append", "scroll"]
TABLES = {
    "Until the frame is ready for the GPU": [
        "Ovel, window", "Ovel, window, Inter", "pkg/ui, list (window)", "Clay 0.14", "Dear ImGui 1.93",
        "egui 0.38", "GPUI 0.3", "Masonry 0.5 (Xilem)", "iced 0.14",
    ],
    "Until the pixels are painted on the CPU": [
        "Ovel, window + CPU raster", "Ovel, window + CPU raster, Inter", "LVGL 9.6, software",
        "Slint 1.19, software", "iced 0.14, tiny-skia",
    ],
}


def read(folder):
    rows = {}
    for path in sorted(pathlib.Path(folder).glob("*.md")):
        for line in path.read_text(encoding="utf-8").splitlines():
            cells = [c.strip() for c in line.strip("|").split("|")]
            if len(cells) == 6 and cells[0] in FRAMES:
                rows.setdefault((cells[1], cells[0]), []).append((float(cells[2]), float(cells[3]), cells[5]))
    return rows


def main():
    rows = read(sys.argv[1])
    for title, names in TABLES.items():
        print(f"\n### {title}\n\nMedian us a frame, the 95th percentile in brackets.\n")
        print("| | " + " | ".join(FRAMES) + " |\n|---|" + "---:|" * len(FRAMES))
        for name in names:
            cells = []
            for frame in FRAMES:
                samples = rows[name, frame]
                median, p95 = (statistics.median(s[i] for s in samples) for i in (0, 1))
                cells.append(f"{median:.2f} ({p95:.2f})")
            print(f"| {name} | " + " | ".join(cells) + " |")
    print("\n### What the last frame put out, and the spread of the medians between rounds\n")
    print("| | frame | output | lowest | highest |\n|---|---|---|---:|---:|")
    for (name, frame), samples in sorted(rows.items()):
        medians = [s[0] for s in samples]
        print(f"| {name} | {frame} | {samples[-1][2]} | {min(medians):.2f} | {max(medians):.2f} |")


main()
