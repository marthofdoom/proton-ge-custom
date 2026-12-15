#!/bin/bash
# 12-ch stream (tone in one channel) into an N-ch null sink in an isolated PipeWire; prints captured levels.
set -u
T=$(cd "$(dirname "$0")" && pwd); ISO=${PSA_DIR:-/tmp/psa-mix}
[ -e $ISO ] && { echo "$ISO exists"; exit 2; }
export PYTHONUSERBASE=$(python3 -m site --user-base)
mkdir -m 700 -p $ISO/run $ISO/home
export XDG_RUNTIME_DIR=$ISO/run PIPEWIRE_RUNTIME_DIR=$ISO/run HOME=$ISO/home XDG_CONFIG_HOME=$ISO/home/.config XDG_STATE_HOME=$ISO/home/.state XDG_DATA_HOME=$ISO/home/.local/share XDG_CACHE_HOME=$ISO/home/.cache DBUS_SESSION_BUS_ADDRESS=disabled:
unset PIPEWIRE_NODE PULSE_SINK PULSE_SERVER PIPEWIRE_REMOTE PIPEWIRE_CONFIG_DIR WAYLAND_DISPLAY DISPLAY
PIDS=()
trap 'for p in "${PIDS[@]}"; do kill -INT $p 2>/dev/null; done; sleep 0.4; for p in "${PIDS[@]}"; do kill -9 $p 2>/dev/null; done; rm -rf $ISO' EXIT
mkdir -p $XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d
echo 'wireplumber.profiles = { main = { hardware.audio = disabled, hardware.bluetooth = disabled, hardware.video-capture = disabled } }' > $XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d/90-iso.conf
pipewire >$ISO/pw.log 2>&1 & PIDS+=($!)
for _ in $(seq 50); do pw-cli info 0 >/dev/null 2>&1 && break; sleep 0.1; done
wireplumber >$ISO/wp.log 2>&1 & PIDS+=($!)
pipewire-pulse >$ISO/pp.log 2>&1 & PIDS+=($!)
P12=FL,FR,FC,LFE,RL,RR,SL,SR,TFL,TFR,TRL,TRR
for sink in "8 FL,FR,FC,LFE,RL,RR,SL,SR" "6 FL,FR,FC,LFE,RL,RR" "2 FL,FR"; do
  set -- $sink; N=$1; POS=$2
  pw-cli create-node adapter "{ factory.name=support.null-audio-sink node.name=null$N media.class=Audio/Sink object.linger=true audio.position=[$POS] priority.session=3000 priority.driver=3000 }" >/dev/null 2>&1
  sleep 0.5
  pw-metadata -n default 0 default.configured.audio.sink "{\"name\":\"null$N\"}" Spa:String:JSON >/dev/null 2>&1
  sleep 1.2
  for ch in 8 9 10 11 6 4; do
    python3 - $ISO/in.wav $ch <<'PY'
import sys, struct, numpy as np
path, ch = sys.argv[1], int(sys.argv[2])
n = 48000; a = np.zeros((n, 12), dtype='<f4'); a[:, ch] = 0.5 * np.sin(2 * np.pi * 1000 * np.arange(n) / 48000)
mask = 0x3f | 0x600 | 0x5000 | 0x28000
hdr = struct.pack('<4sI4s4sIHHIIHHHHIH14s4sI', b'RIFF', 60 + a.nbytes, b'WAVE', b'fmt ', 40, 0xfffe, 12, 48000, 48000*48, 48, 32, 22, 32, mask, 3, bytes.fromhex('0000100080000000aa00389b71'[:0]) + b'\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71', b'data', a.nbytes)
open(path, 'wb').write(hdr + a.tobytes())
PY
    for how in pw pulse; do
      pw-record --target null$N -P '{ stream.capture.sink=true }' --format f32 --rate 48000 --channels $N --channel-map $POS $ISO/out.wav >/dev/null 2>&1 & R=$!
      sleep 0.6
      if [ $how = pw ]; then pw-cat --playback --target null$N --channel-map $P12 $ISO/in.wav >/dev/null 2>&1
      else paplay --device=null$N --channel-map=front-left,front-right,front-center,lfe,rear-left,rear-right,side-left,side-right,top-front-left,top-front-right,top-rear-left,top-rear-right $ISO/in.wav >/dev/null 2>&1; fi
      sleep 0.3; kill -INT $R; wait $R 2>/dev/null
      printf 'sink %s ch, source ch %s (%s) via %s: ' $N $ch "$(echo $P12 | cut -d, -f$((ch+1)))" $how; python3 $T/levels.py $ISO/out.wav $POS
    done
  done
done
