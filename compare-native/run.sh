#!/bin/sh
# Builds every program, runs each ROUNDS times in turn on this machine, and
# prints one table of medians. Needs Blood, Rust, clang, and three source
# folders: IMGUI, CLAY and LVGL.
set -eu
cd "$(dirname "$0")/.."
out=${OUT:-compare-native/out}
rounds=${ROUNDS:-5}
root=$PWD
mkdir -p "$out/bin" "$out/log" "$out/ppm"
export PPM_DIR="$root/$out/ppm"

blood build ovel_compare.main --release -o "$out/bin/ovel"
# One crate at a time: built together, they would share each other's features.
for name in egui iced masonry gpui slint; do
    (cd compare-native && cargo build --release --locked -p "bench-$name")
    cp "compare-native/target/release/bench-$name" "$out/bin/$name"
done

font="-DFONT_FILE=\"$root/fonts/Inter-Regular.ttf\""
clang++ -O3 "$font" -I"$IMGUI" compare-native/c/imgui.cpp "$IMGUI/imgui.cpp" "$IMGUI/imgui_draw.cpp" \
    "$IMGUI/imgui_tables.cpp" "$IMGUI/imgui_widgets.cpp" -o "$out/bin/imgui" -lm
clang -O3 "$font" -I"$CLAY" -I"$IMGUI" compare-native/c/clay.c -o "$out/bin/clay" -lm
lv="-DLV_CONF_SKIP -DLV_COLOR_DEPTH=32 -DLV_FONT_MONTSERRAT_14=1 -DLV_USE_STDLIB_MALLOC=LV_STDLIB_CLIB -DLV_USE_STDLIB_STRING=LV_STDLIB_CLIB -I$LVGL"
mkdir -p "$out/lvgl"
find "$LVGL/src" -name '*.c' | xargs -P "$(nproc)" -I{} sh -c \
    'clang -O3 -w '"$lv"' -c "$1" -o "$2/$(printf %s "$1" | cksum | cut -d" " -f1).o"' _ {} "$out/lvgl"
clang -O3 $lv compare-native/c/lvgl.c "$out"/lvgl/*.o -o "$out/bin/lvgl" -lm

for round in $(seq "$rounds"); do
    for program in "$out"/bin/*; do
        "$program" > "$out/log/$(basename "$program").$round.md"
    done
done
python3 compare-native/report.py "$out/log"
