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
set -euo pipefail

AC_INSTALL=${AC_INSTALL:-$HOME/git/cpp/azerothcore-wotlk/build/install}
BIN=$AC_INSTALL/bin
ETC=$AC_INSTALL/etc

running() { tmux has-session -t "$1" 2>/dev/null; }
port_open() { (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null; }

case ${1:-status} in
start)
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
    port_open 8085 && echo "world port 8085 open" || true ;;
cmd)
    running ow-world || { echo "worldserver not running"; exit 1; }
    tmux send-keys -t ow-world "${2:?command}" Enter
    sleep 1
    tmux capture-pane -p -t ow-world | tail -n 5 ;;
log)
    s=ow-${2:-world}; running "$s" || { echo "$s not running"; exit 1; }
    tmux capture-pane -p -S -"${3:-50}" -t "$s" | tail -n "${3:-50}" ;;
warden)
    conf=$ETC/worldserver.conf
    case ${2:-} in
    on)  sed -i 's/^Warden.Enabled *= *.*/Warden.Enabled = 1/' "$conf" ;;
    off) sed -i 's/^Warden.Enabled *= *.*/Warden.Enabled = 0/' "$conf" ;;
    "")  ;;
    *)   echo "usage: $0 warden [on|off]"; exit 2 ;;
    esac
    grep '^Warden.Enabled' "$conf"
    [[ -n ${2:-} ]] && running ow-world && echo "restart the server to apply" || true ;;
*) sed -n '2,11p' "$0"; exit 2 ;;
esac
