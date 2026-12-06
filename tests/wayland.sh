#!/usr/bin/env bash
set -euo pipefail

app=$1
test_app=$2
ffmpeg=$3
weston=$4
scratch=$(mktemp -d)
compositor=
client=
cleanup() {
    if [[ -n $client ]]; then kill "$client" 2>/dev/null || true; wait "$client" 2>/dev/null || true; fi
    if [[ -n $compositor ]]; then kill "$compositor" 2>/dev/null || true; wait "$compositor" 2>/dev/null || true; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
export HOME="$scratch/home"
export XDG_RUNTIME_DIR="$scratch/runtime"
export XDG_CONFIG_HOME="$scratch/config"
export XDG_DATA_HOME="$scratch/data"
export XDG_CACHE_HOME="$scratch/cache"
export XDG_STATE_HOME="$scratch/state"
export WAYLAND_DISPLAY=pinboard-test
export QT_MEDIA_BACKEND=ffmpeg
unset DISPLAY WAYLAND_SOCKET QT_QUICK_BACKEND QT_QPA_PLATFORM DBUS_SESSION_BUS_ADDRESS
mkdir -m 700 "$HOME" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME"
"$weston" --backend=headless-backend.so --renderer=pixman --shell=kiosk-shell.so     --socket="$WAYLAND_DISPLAY" --idle-time=0 --no-config --log="$scratch/weston.log" &
compositor=$!
for ((attempt=0; attempt<100; ++attempt)); do
    if [[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]]; then break; fi
    sleep 0.05
done
if [[ ! -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]]; then
    cat "$scratch/weston.log"
    exit 1
fi
filter='[0:v][1:v]concat=n=2:v=1:a=0'
for loops in -1 1; do
    "$ffmpeg" -hide_banner -loglevel error -filter_complex_threads 1 \
        -f lavfi -i 'color=red:s=160x90:r=10:d=0.4' \
        -f lavfi -i 'color=blue:s=160x90:r=10:d=0.4' \
        -filter_complex "$filter" -threads 1 -loop "$loops" "$scratch/loop-$loops.gif"
done
"$ffmpeg" -hide_banner -loglevel error -f lavfi -i 'color=red:s=160x90:r=10:d=0.7' \
    -c:v mpeg4 -threads 1 "$scratch/red.mp4"
export PINBOARD_VIDEO_FIXTURE="$scratch/red.mp4"
export PINBOARD_ANIMATION_DIR="$scratch"
QT_QPA_PLATFORM=wayland "$test_app" waylandVideo finiteAnimation
WAYLAND_DEBUG=client "$app" --app-id org.example.PinboardSmoke >"$scratch/client.log" 2>&1 &
client=$!
for ((attempt=0; attempt<100; ++attempt)); do
    if grep -E -q 'set_app_id\("org.example.PinboardSmoke"\)' "$scratch/client.log" &&
       grep -E -q 'wl_shm_pool.*create_buffer\(.*, 0\)$' "$scratch/client.log" &&
       grep -E -q 'wl_surface.*attach\(wl_buffer' "$scratch/client.log"; then
        grep -E -m 1 'set_app_id\("org.example.PinboardSmoke"\)' "$scratch/client.log"
        grep -E -m 1 'wl_shm_pool.*create_buffer\(.*, 0\)$' "$scratch/client.log"
        grep -E -m 1 'wl_surface.*attach\(wl_buffer' "$scratch/client.log"
        exit 0
    fi
    if ! kill -0 "$client" 2>/dev/null; then break; fi
    sleep 0.05
done
cat "$scratch/client.log"
exit 1
