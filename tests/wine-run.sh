#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# A Windows test's program under Wine, for ctest (tests/CMakeLists.txt: the emulator).
#
#   wine-run.sh WINE PROGRAM.exe [ARGUMENTS...]     exit: the program's (Wine's) status
#
# Wine's own processes (services.exe, winedevice, rpcss... started by the first program of a session)
# inherit that program's output and live as long as Wine's session does. Given ctest's pipe, they
# keep it open after the test has ended, and ctest waits for the pipe, not the program: a test that
# passed runs into its timeout. So Wine writes to a file of ours, followed onto ctest's output as it
# grows (a test that hangs still shows what it said), and this script ends with the program.
out=$(mktemp "${TMPDIR:-/tmp}/hk-wine-run.XXXXXX") || exit 1
pid= follow=
trap 'rm -f "$out"' EXIT
stop() {
    [ -n "$pid" ] && kill "$pid" 2> /dev/null
    [ -n "$follow" ] && kill "$follow" 2> /dev/null
    exit "$1"
}
trap 'stop 143' TERM
trap 'stop 130' INT
# (stdin passed on by hand: a program started in the background gets /dev/null otherwise)
exec 3<&0
"$@" <&3 3<&- > "$out" 2>&1 &
pid=$!
exec 3<&-
# (--pid: tail reads what is left once the program has gone, then ends)
tail -n +1 -f --pid="$pid" -s 0.05 "$out" &
follow=$!
wait "$pid"
status=$?
wait "$follow"
exit "$status"
