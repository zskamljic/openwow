#!/usr/bin/env bash
# Manage the local AzerothCore test server in detached tmux sessions.
#   tools/server.sh start            start authserver + worldserver (no-op if running)
#   tools/server.sh stop             graceful shutdown
#   tools/server.sh status
#   tools/server.sh cmd "<console command>"   e.g. cmd "account create foo bar"
#   tools/server.sh log [auth|world] [N]      last N lines of the console
#   tools/server.sh wait             block until the world server accepts connections
#   tools/server.sh warden [on|off]  show/set Warden.Enabled (restart the server to apply).
#                                    Off only while actively testing; turn it back on afterwards.
#   tools/server.sh bots [on|off]    show/set Playerbots.Enabled (AiPlayerbot.Enabled in older module
#                                    versions; whichever the config has; restart to apply). With 500 bots the
#                                    worldserver takes ~7.5 GB and was OOM-killed mid-test; turn bots off
#                                    while testing (the user allows it) and back on afterwards.
#   tools/server.sh testing on|off   both at once: on = Warden off + bots off, off = both back on.
# `start` refuses to start with bots on when less than OW_SERVER_MIN_GB (default 12) GB of memory is
# available, and with bots off below 4 GB; set OW_FORCE=1 to start anyway.
set -euo pipefail

AC_INSTALL=${AC_INSTALL:-$HOME/git/cpp/azerothcore-wotlk/build/install}
BIN=$AC_INSTALL/bin
ETC=$AC_INSTALL/etc

WORLD_CONF=$ETC/worldserver.conf
BOTS_CONF=$ETC/modules/playerbots.conf

running() { tmux has-session -t "$1" 2>/dev/null; }
available_gb() { awk '/^MemAvailable:/ { printf "%d", $2 / 1048576 }' /proc/meminfo; }
# mod-playerbots renamed its keys from AiPlayerbot.* to Playerbots.*; use whichever this config has.
bots_key() {
    local k
    for k in Playerbots.Enabled AiPlayerbot.Enabled; do
        [[ -f $BOTS_CONF ]] && grep -q "^$k *=" "$BOTS_CONF" && { echo "$k"; return 0; }
    done
    return 1
}
bots_enabled() { local k; k=$(bots_key) && grep -q "^$k *= *1" "$BOTS_CONF"; }
set_conf() { # file key value
    grep -q "^$2 *=" "$1" || { echo "$2 not found in $1"; exit 1; }
    sed -i "s/^$2 *= *.*/$2 = $3/" "$1"
}
port_open() { (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null; }

case ${1:-status} in
start)
    if ! running ow-world; then
        need=4; bots_enabled && need=${OW_SERVER_MIN_GB:-12}
        have=$(available_gb)
        if (( have < need )) && [[ ${OW_FORCE:-0} != 1 ]]; then
            echo "only ${have} GB of memory available, the worldserver needs ~${need} GB$(bots_enabled && echo ' with playerbots on')."
            bots_enabled && echo "turn bots off for testing: '$0 bots off' (or '$0 testing on'), or set OW_FORCE=1."
            exit 1
        fi
    fi
    running ow-auth  || tmux new-session -d -s ow-auth  -c "$BIN" "./authserver -c $ETC/authserver.conf"
    running ow-world || tmux new-session -d -s ow-world -c "$BIN" "./worldserver -c $ETC/worldserver.conf"
    echo "started (tmux sessions ow-auth, ow-world); use '$0 wait' to wait for readiness" ;;
wait)
    for _ in $(seq 1 300); do
        if port_open 3724 && port_open 8085; then echo "server ready"; exit 0; fi
        sleep 1
    done
    echo "timed out waiting for ports 3724/8085"; exit 1 ;;
stop)
    if running ow-world; then
        tmux send-keys -t ow-world "server shutdown 1" Enter
        for _ in $(seq 1 60); do running ow-world || break; sleep 1; done
        running ow-world && tmux kill-session -t ow-world
    fi
    running ow-auth && tmux kill-session -t ow-auth
    echo "stopped" ;;
status)
    for s in ow-auth ow-world; do running $s && echo "$s: running" || echo "$s: stopped"; done
    port_open 3724 && echo "auth port 3724 open" || true
    port_open 8085 && echo "world port 8085 open" || true
    grep '^Warden.Enabled' "$WORLD_CONF" || true
    if k=$(bots_key); then grep "^$k" "$BOTS_CONF"; else echo "playerbots: no enable key in $BOTS_CONF"; fi
    rss=$(ps -C worldserver -o rss= 2>/dev/null | awk '{ s += $1 } END { if (s) printf "%.1f", s / 1048576 }' || true)
    if [[ -n $rss ]]; then echo "worldserver RSS ${rss} GB"; fi
    echo "memory available $(available_gb) GB" ;;
cmd)
    running ow-world || { echo "worldserver not running"; exit 1; }
    tmux send-keys -t ow-world "${2:?command}" Enter
    sleep 1
    tmux capture-pane -p -t ow-world | tail -n 5 ;;
log)
    s=ow-${2:-world}; running "$s" || { echo "$s not running"; exit 1; }
    tmux capture-pane -p -S -"${3:-50}" -t "$s" | tail -n "${3:-50}" ;;
warden)
    case ${2:-} in
    on)  set_conf "$WORLD_CONF" Warden.Enabled 1 ;;
    off) set_conf "$WORLD_CONF" Warden.Enabled 0 ;;
    "")  ;;
    *)   echo "usage: $0 warden [on|off]"; exit 2 ;;
    esac
    grep '^Warden.Enabled' "$WORLD_CONF"
    [[ -n ${2:-} ]] && running ow-world && echo "restart the server to apply" || true ;;
bots)
    key=$(bots_key) || { echo "no Playerbots.Enabled / AiPlayerbot.Enabled in $BOTS_CONF"; exit 1; }
    case ${2:-} in
    on)  set_conf "$BOTS_CONF" "$key" 1 ;;
    off) set_conf "$BOTS_CONF" "$key" 0 ;;
    "")  ;;
    *)   echo "usage: $0 bots [on|off]"; exit 2 ;;
    esac
    grep "^$key" "$BOTS_CONF"
    [[ -n ${2:-} ]] && running ow-world && echo "restart the server to apply" || true ;;
testing)
    case ${2:-} in
    on)  "$0" warden off; "$0" bots off ;;
    off) "$0" warden on; "$0" bots on ;;
    *)   echo "usage: $0 testing on|off"; exit 2 ;;
    esac ;;
*) sed -n '2,17p' "$0"; exit 2 ;;
esac
