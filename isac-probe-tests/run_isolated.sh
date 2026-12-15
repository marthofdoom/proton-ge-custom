#!/bin/bash
# run_isolated.sh SINK OUTDIR PLAN - run isac_probe.exe under the locally built Wine against an ISOLATED
# PipeWire + WirePlumber instance with a null sink, capture the sink monitor and print channel levels.
#
#   SINK   12 (7.1.4), 8 (7.1) or 2 (stereo) channels for the null sink that is the default device
#   PLAN   text file, one run per line:  NAME [VAR=value ...] -- isac_probe arguments
# env: PSA_DIR isolated root (default /tmp/psa, must not exist), WINE_BUILD (default ../build),
#      PROBE (default ./isac_probe.exe), KEEP_WAV=1 keeps captures in OUTDIR,
#      MMDEVAPI_DLL=file is copied over the build tree's mmdevapi.dll first (to compare baseline and patched).
#
# Safety: own XDG_RUNTIME_DIR/HOME/WINEPREFIX; the real session's PipeWire, default sink, ~/.config, Wine
# prefixes and Steam are not touched; only PIDs started here are signalled; the tree is removed at exit.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SINK=${1:?sink channels}; OUT=${2:?outdir}; PLAN=${3:?plan}
ISO=${PSA_DIR:-/tmp/psa}
BUILD=$(cd "${WINE_BUILD:-$HERE/../build}" && pwd)
PROBE=${PROBE:-$HERE/isac_probe.exe}
[ -e "$ISO" ] && { echo "$ISO exists; remove it or set PSA_DIR" >&2; exit 2; }
[ -x "$BUILD/wine" ] || { echo "no built wine in $BUILD" >&2; exit 2; }
case $SINK in
    12) POS=FL,FR,FC,LFE,RL,RR,SL,SR,TFL,TFR,TRL,TRR ;;
    8) POS=FL,FR,FC,LFE,RL,RR,SL,SR ;;
    6) POS=FL,FR,FC,LFE,RL,RR ;;
    2) POS=FL,FR ;;
    *) echo "sink must be 12, 8, 6 or 2" >&2; exit 2 ;;
esac
if [ -n "${MMDEVAPI_DLL:-}" ]; then cp "$MMDEVAPI_DLL" "$BUILD/dlls/mmdevapi/x86_64-windows/mmdevapi.dll" || exit 2; fi
mkdir -p "$OUT" && OUT=$(cd "$OUT" && pwd)
PLAN=$(cd "$(dirname "$PLAN")" && pwd)/$(basename "$PLAN")
export PYTHONUSERBASE=${PYTHONUSERBASE:-$(python3 -m site --user-base)}
mkdir -m 700 -p "$ISO" "$ISO/run" "$ISO/home"
export XDG_RUNTIME_DIR=$ISO/run PIPEWIRE_RUNTIME_DIR=$ISO/run
export HOME=$ISO/home XDG_CONFIG_HOME=$ISO/home/.config XDG_STATE_HOME=$ISO/home/.state XDG_DATA_HOME=$ISO/home/.local/share
export XDG_CACHE_HOME=$ISO/home/.cache DBUS_SESSION_BUS_ADDRESS=disabled:
unset PIPEWIRE_NODE PULSE_SINK PULSE_SERVER PIPEWIRE_REMOTE PIPEWIRE_CONFIG_DIR WAYLAND_DISPLAY DISPLAY
export WINEPREFIX=$ISO/pfx WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' WINEDEBUG=${WINEDEBUG:--all}
export WINE_AUDIO_DRIVER=pipewire
PIDS=()
cleanup() {
    "$BUILD/wine" wineboot -k >/dev/null 2>&1
    "$BUILD/server/wineserver" -k >/dev/null 2>&1
    for p in "${PIDS[@]}"; do kill -INT "$p" 2>/dev/null; done
    sleep 0.5
    for p in "${PIDS[@]}"; do kill -9 "$p" 2>/dev/null; done
    case $ISO in /tmp/*) rm -rf "$ISO" ;; esac
}
trap cleanup EXIT
trap 'exit 130' INT TERM

mkdir -p "$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d"
cat >"$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d/90-iso.conf" <<'EOF2'
wireplumber.profiles = { main = { hardware.audio = disabled, hardware.bluetooth = disabled, hardware.video-capture = disabled } }
EOF2
pipewire >"$OUT/pipewire.log" 2>&1 & PIDS+=($!)
for _ in $(seq 50); do pw-cli info 0 >/dev/null 2>&1 && break; sleep 0.1; done
pw-cli info 0 >/dev/null 2>&1 || { echo "isolated pipewire did not start" >&2; exit 2; }
wireplumber >"$OUT/wireplumber.log" 2>&1 & PIDS+=($!)
pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=psa.null media.class=Audio/Sink object.linger=true audio.position=[$POS] priority.session=3000 priority.driver=3000 }" >/dev/null 2>&1
for _ in $(seq 50); do pw-link -i 2>/dev/null | grep -q '^psa.null:playback_FL' && break; sleep 0.1; done
pw-metadata -n default 0 default.configured.audio.sink '{"name":"psa.null"}' Spa:String:JSON >/dev/null 2>&1
sleep 1.5

echo "== wine: $("$BUILD/wine" --version 2>/dev/null)  mmdevapi.dll: $(md5sum <"$BUILD/dlls/mmdevapi/x86_64-windows/mmdevapi.dll" | cut -c1-12) ($(basename "${MMDEVAPI_DLL:-build tree}"))  sink: $SINK ch [$POS]"
"$BUILD/wine" wineboot -u >"$OUT/wineboot.log" 2>&1
"$BUILD/server/wineserver" -w

while IFS= read -r line; do
    case $line in ''|'#'*) continue ;; esac
    name=${line%% *}; rest=${line#* }
    envs=${rest%%-- *}; args=${rest#*-- }
    [ "$envs" = "$rest" ] && envs=
    wav=$OUT/$name.wav
    pw-record --target psa.null -P '{ stream.capture.sink=true node.name=psa.rec }' --format f32 --rate 48000 \
        --channels "$SINK" --channel-map "$POS" "$wav" >/dev/null 2>&1 & REC=$!; PIDS+=($REC)
    sleep 0.7
    # shellcheck disable=SC2086
    env $envs "$BUILD/wine" "$PROBE" $args >"$OUT/$name.txt" 2>"$OUT/$name.err" </dev/null
    rc=$?
    if [ -n "${DUMP_LINKS:-}" ]; then pw-link -l >"$OUT/$name.links" 2>&1; fi
    sleep 0.4
    kill -INT "$REC" 2>/dev/null; wait "$REC" 2>/dev/null
    printf '%-28s rc=%d [%s] %s\n' "$name" "$rc" "${envs% }" "$args"
    grep -v '^object format\|^played ok' "$OUT/$name.txt" | sed 's/^/    /'
    case $args in info*|api*) ;; *) printf '    levels: '; python3 "$HERE/levels.py" "$wav" "$POS" ${LEVELS_ARGS:-} ;; esac
    [ -n "${KEEP_WAV:-}" ] || rm -f "$wav"
done <"$PLAN"
