#!/usr/bin/env bash
# Play Resistance: Retribution natively (SDL2 window). Extra args pass through:
# --scale 1|2|3|4|6|8 --texture-filter original|enhanced --anisotropy off|2x|4x|8x|16x
# --fxaa 0|1 --sharpen 0|1 --fullscreen 0|1 --twin-stick face|dpad|off
# --preset original|hd|ultra --performance-overlay 0|1 --budget 25.
# F11 toggles borderless fullscreen; the aspect-preserving viewport is retained.
# F10 opens settings. Precedence: CLI options > PSPWEB_* environment >
# $XDG_CONFIG_HOME/resistance-recomp/native-settings.ini > built-in defaults.
# Settings environment: PSPWEB_PRESET, SCALE, TEXTURE_FILTER, ANISOTROPY,
# FXAA, SHARPEN, FULLSCREEN, TWINSTICK and PERFORMANCE_OVERLAY.
# Set MS0 to use an isolated save directory. Logs are timestamped and retained on exit or crash.
# Optional filtering: PSPWEB_TEXTURE_FILTER=original|enhanced and PSPWEB_ANISOTROPY=off|2x|4x|8x|16x.
set -euo pipefail
R="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${BIN:-$R/dev/psp/build/native-resistance/profiles/web/pspweb_resistance}"
DISC="${DISC:-$R/scratch/disc}"
MS0="${MS0:-$HOME/.local/share/resistance-recomp/ms0}"
LOG_DIR="${LOG_DIR:-$R/logs/native}"
mkdir -p "$MS0" "$LOG_DIR"
stamp="$(date +%Y%m%d-%H%M%S)"
log="$LOG_DIR/campaign-$stamp.log"
export PSPWEB_TWINSTICK="${PSPWEB_TWINSTICK:-face}"
# Performance-heavy GE snapshots and per-import counters are opt-in. Set
# PSPWEB_GE_DIAG=1 / PSPWEB_HLE_COUNT=1 explicitly when diagnosing those paths.
echo "[launcher] binary=$BIN" | tee "$log"
echo "[launcher] disc=$DISC" | tee -a "$log"
echo "[launcher] memstick=$MS0" | tee -a "$log"
echo "[launcher] log=$log" | tee -a "$log"
set +e
"$BIN" "$DISC/PSP_GAME/USRDIR/RS.PRX" --disc "$DISC" --ms "$MS0" --window "$@" 2>&1 | tee -a "$log"
status=${PIPESTATUS[0]}
set -e
echo "[launcher] exit_status=$status" | tee -a "$log"
exit "$status"
