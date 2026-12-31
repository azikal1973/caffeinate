#!/bin/sh
# Smoke test without D-Bus (also runs in CI containers):
# options, messages and exit codes as with Apple's caffeinate.
C=${1:-./caffeinate}
# take no real locks, not even on a desktop
export DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent
export XDG_RUNTIME_DIR=/nonexistent
unset DISPLAY WAYLAND_DISPLAY
USAGE='usage: caffeinate [-dilsu] [-t timeout] [-w Process ID] [command arguments...]'
fail=0

check() {	# description, expected, actual
	if [ "$2" = "$3" ]; then
		echo "ok   $1"
	else
		echo "FAIL $1: erwartet '$2', bekommen '$3'"
		fail=1
	fi
}

out=$("$C" -h 2>&1); rc=$?
check "-h: Exit 0" 0 "$rc"
check "-h: Usage-Text" "$USAGE" "$(echo "$out" | head -n 1)"
for flag in i d s l u m t w; do
	check "-h: the guide explains -$flag" 1 "$(echo "$out" | grep -c -- "^  -$flag ")"
done

long=$("$C" --help 2>&1); rc=$?
check "--help: exit 0" 0 "$rc"
check "--help: same text as -h" "$out" "$long"
long=$("$C" -d --help 2>&1); rc=$?
check "--help after an option: exit 0" 0 "$rc"
check "--help after an option: same text" "$out" "$long"
# through the shell's own printf: echo and printf of some coreutils take --help
check "--help of the command stays the command's" "--help" "$("$C" -i sh -c 'printf "%s\n" "$1"' sh --help 2>/dev/null)"
check "an error prints the usage line only" 2 "$("$C" -x 2>&1 | wc -l | tr -d ' ')"

out=$("$C" -x 2>&1); rc=$?
check "-x: Exit 1" 1 "$rc"
check "-x: Meldung" "caffeinate: illegal option -- x" "$(echo "$out" | head -n 1)"

out=$("$C" -t 2>&1); rc=$?
check "-t ohne Wert: Exit 1" 1 "$rc"
check "-t ohne Wert: Meldung" "caffeinate: option requires an argument -- t" "$(echo "$out" | head -n 1)"

"$C" -t abc 2>/dev/null; check "-t abc: Exit 1" 1 "$?"
"$C" -w abc 2>/dev/null; check "-w abc: Exit 1" 1 "$?"

"$C" sh -c 'exit 7' 2>/dev/null; check "command: Exit-Status durchgereicht" 7 "$?"
"$C" -i -t 5 sh -c 'exit 0' 2>/dev/null; check "command mit -t: Exit 0" 0 "$?"
"$C" /nonexistent/cmd 2>/dev/null; check "command fehlt: Exit 127" 127 "$?"
"$C" sh -c 'kill -TERM $$' 2>/dev/null; check "command stirbt an SIGTERM: 143" 143 "$?"

# like Apple: the parent exec()s the command, so $! is the PID of the command
pids=$(C="$C" sh -c '"$C" sh -c "echo \$\$" 2>/dev/null & echo $!; wait' | sort -u | wc -l)
check "command behaelt die PID von caffeinate" 1 "$pids"

out=$("$C" ls -d / 2>/dev/null)
check "Flags des command bleiben unberuehrt" "/" "$out"

exit $fail
