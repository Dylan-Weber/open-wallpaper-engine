#!/usr/bin/env bash
# Runs a command inside a throwaway headless GNOME Shell (nothing appears on the real screen) whose virtual monitor has
# a chosen size and refresh rate, so the presented path (swapchain, present, compositor) can be measured at 60 and 120 Hz
# whatever the real display does.
#
#   bench/headless-shell.sh 1920x1080@120 command [args...]
#
# The command sees WAYLAND_DISPLAY of the headless shell (DISPLAY unset). The shell is stopped when it exits.
set -euo pipefail
monitor=$1; shift
tmp=$(mktemp -d /tmp/owe-headless-XXXXXX)
mkdir -p "$tmp"/{config,data,cache,state}
export XDG_CONFIG_HOME=$tmp/config XDG_DATA_HOME=$tmp/data XDG_CACHE_HOME=$tmp/cache XDG_STATE_HOME=$tmp/state
unset WAYLAND_DISPLAY DISPLAY
MONITOR=$monitor TMP=$tmp dbus-run-session -- bash -c '
    gsettings set org.gnome.shell welcome-dialog-last-shown-version "999"
    display=owe-headless-$$
    gnome-shell --headless --virtual-monitor "$MONITOR" --wayland-display $display > "$TMP/shell.log" 2>&1 &
    shell=$!
    for _ in $(seq 40); do [[ -S $XDG_RUNTIME_DIR/$display ]] && break; sleep 0.5; done
    sleep 2
    export WAYLAND_DISPLAY=$display
    "$@"
    status=$?
    kill $shell 2>/dev/null || true
    wait 2>/dev/null || true
    exit $status
' bash "$@"
status=$?
rm -rf "$tmp"
exit $status
