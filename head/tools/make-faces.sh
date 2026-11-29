#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo "usage: make-faces.sh <narsil-pet-dir> <LVGLImage.py>" >&2
    exit 2
fi

pet="$1"
converter="$2"
out="$(cd "$(dirname "$0")/.." && pwd)/main/faces.bin"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

pip install --quiet pypng lz4

files=""
for stage in 1 2 3 4 5; do
    if [ "$stage" -gt 1 ]; then folder="$pet/assets/etapa$stage"; else folder="$pet/assets"; fi
    for pose in parada trabajando necesita terminado error; do
        python "$converter" --ofmt BIN --cf RGB565_SWAPPED --background 0x000000 \
            -o "$work/s$stage" "$folder/$pose-oscuro.png"
        files="$files $work/s$stage/$pose-oscuro.bin"
    done
done

cat $files > "$out"
echo "wrote $out ($(wc -c < "$out") bytes)"
