#!/usr/bin/env bash
# Save a frame of the ORIGINAL client (started with tools/run-original.sh --hook).
#   tools/orig-capture.sh out.png|out.ppm [timeout-seconds]
# The hook writes a PPM on the next Present; .png output is converted with ImageMagick.
set -euo pipefail
RUN=${OW_RUN_DIR:-/home/zan/git/cpp/openwow/.re-cache/client-run}
out=$(realpath -m "${1:?output path}")
ppm=${out%.*}.ppm
rm -f "$ppm"
printf '%s' "$(winepath -w "$ppm" 2>/dev/null || echo "$ppm")" > "$RUN/ow-capture.req"
for _ in $(seq 1 $(( ${2:-10} * 10 ))); do
    if [[ ! -e $RUN/ow-capture.req && -s $ppm ]]; then
        [[ $out == *.png ]] && { magick "$ppm" "$out"; rm -f "$ppm"; }
        echo "$out"; exit 0
    fi
    sleep 0.1
done
echo "timed out (is the client running with --hook and rendering?)" >&2; exit 1
