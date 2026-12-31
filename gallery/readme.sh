#!/bin/sh
# Draws the pictures of the README into docs/images, with the numbers that
# docs/benchmarks.md has. Needs Blood and ffmpeg.
set -eu
cd "$(dirname "$0")/.."
raw=$(mktemp -d ./out-readme.XXXXXX)
trap 'rm -rf "$raw"' EXIT
mkdir -p docs/images
blood run ovel_gallery.main --release -- --readme "$raw"

pack() {
    name=$(basename "$1" .rgba)
    size=${name#*.}
    name=${name%.*}
    # The race moves, and is flat enough to lose nothing.
    case $name in
        race) how="-c:v libwebp_anim -lossless 1 -compression_level 4 -loop 0" ;;
        *) how="-c:v libwebp -quality 92 -compression_level 6 -pix_fmt yuva420p" ;;
    esac
    ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgba -s "$size" -r 25 -i "$1" $how "docs/images/$name.webp"
}

packing=
for file in "$raw"/*.rgba; do
    pack "$file" &
    packing="$packing $!"
done
for id in $packing; do wait "$id"; done
