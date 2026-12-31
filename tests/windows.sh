#!/bin/sh
# Windows test, run with Git Bash (also on the GitHub Windows runner):
# options, messages, exit codes, command start, -w, -t. In an elevated shell
# also the power requests (powercfg /requests) and the -r lease in the
# registry, including a killed caffeinate and a handover between two. The -l
# lease (lid, sleep timeout) needs no rights and is always tested.
C=${1:-./caffeinate-x86_64-windows.exe}
case $C in */*) ;; *) C=./$C ;; esac
C=$(cd "$(dirname "$C")" && pwd)/$(basename "$C")	# some tests run in another directory
USAGE='usage: caffeinate [-dilrsu] [-t timeout] [-w Process ID] [command arguments...]'
# Git Bash would turn /c into C:/ in the arguments of Windows programs
export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
fail=0
TMP=$(mktemp -d)
restore=:	# set once the elevated part has taken its snapshot
restore_lid=:	# the same for the power scheme
cleanup() {
	# stray caffeinate from an interrupted test, then the registry as it was
	for pid in $(jobs -p); do
		taskkill /F /PID "$(cat /proc/$pid/winpid 2>/dev/null)" >/dev/null 2>&1
	done
	wait 2>/dev/null	# none may still write while the values go back
	$restore
	$restore_lid
	rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

check() {	# description, expected, actual
	if [ "$2" = "$3" ]; then
		echo "ok   $1"
	else
		echo "FAIL $1: erwartet '$2', bekommen '$3'"
		fail=1
	fi
}

# drop the \r of Windows programs
crlf() { tr -d '\r'; }

out=$("$C" -h 2>&1 | crlf)
check "-h: Usage-Text" "$USAGE" "$(echo "$out" | head -n 1)"
"$C" -h >/dev/null 2>&1; check "-h: Exit 0" 0 "$?"
for flag in i d s l r u m t w; do
	check "-h: the guide explains -$flag" 1 "$(echo "$out" | grep -c -- "^  -$flag ")"
done
check "--help: same text as -h" "$out" "$("$C" --help 2>&1 | crlf)"
"$C" --help >/dev/null 2>&1; check "--help: exit 0" 0 "$?"
check "--help of the command stays the command's" "--help" "$("$C" cmd /c echo --help 2>/dev/null | crlf)"

out=$("$C" -x 2>&1 | crlf | head -n 1)
check "-x: Meldung" "caffeinate: illegal option -- x" "$out"
"$C" -x 2>/dev/null; check "-x: Exit 1" 1 "$?"

out=$("$C" -t 2>&1 | crlf | head -n 1)
check "-t ohne Wert: Meldung" "caffeinate: option requires an argument -- t" "$out"
"$C" -t 2>/dev/null; check "-t ohne Wert: Exit 1" 1 "$?"

"$C" -t abc 2>/dev/null; check "-t abc: Exit 1" 1 "$?"
"$C" -w abc 2>/dev/null; check "-w abc: Exit 1" 1 "$?"
"$C" -t 0x cmd /c "exit 0" 2>/dev/null; check "-t 0x: wie auf macOS und Linux 0" 0 "$?"

"$C" cmd /c "exit 7" 2>/dev/null; check "command: Exit-Status durchgereicht" 7 "$?"
"$C" -i -t 5 cmd /c "exit 0" 2>/dev/null; check "command mit -t: Exit 0" 0 "$?"
"$C" nonexistent-command-4711 2>/dev/null; check "command fehlt: Exit 127" 127 "$?"

# the command line reaches the command as typed: quotes, double blanks, its own flags
out=$("$C" cmd /c echo "a  b" -t 2>/dev/null | crlf)
check "Befehlszeile bleibt unberuehrt" '"a  b" -t' "$out"

# a name without extension is found along PATH with PATHEXT, like npm.cmd
mkdir "$TMP/bin"
printf '@exit /b 5\r\n' > "$TMP/bin/caffeinate-test-tool.cmd"
PATH="$TMP/bin:$PATH" "$C" caffeinate-test-tool 2>/dev/null
check "command.cmd ueber PATHEXT gefunden" 5 "$?"

# the batch file that was found runs, not one of the same name in the current directory
printf '@echo %%~1\r\n@exit /b 6\r\n' > "$TMP/bin/caffeinate-test-echo.cmd"
mkdir "$TMP/cwd"
printf '@echo falsch\r\n@exit /b 9\r\n' > "$TMP/cwd/caffeinate-test-echo.bat"
printf '@exit /b 9\r\n' > "$TMP/cwd/caffeinate-test-cwd.bat"
out=$(cd "$TMP/cwd" && PATH="$TMP/bin:$PATH" "$C" caffeinate-test-echo "a b" 2>/dev/null | crlf)
check "Batchdatei aus PATH, nicht aus dem aktuellen Verzeichnis" "a b" "$out"
(cd "$TMP/cwd" && PATH="$TMP/bin:$PATH" "$C" caffeinate-test-echo x >/dev/null 2>&1)
check "Batchdatei: Exit-Status durchgereicht" 6 "$?"
(cd "$TMP/bin" && "$C" ./caffeinate-test-echo x >/dev/null 2>&1)
check "Batchdatei mit ./ davor" 6 "$?"
(cd "$TMP/cwd" && "$C" caffeinate-test-cwd 2>/dev/null)
check "nur im aktuellen Verzeichnis: nicht gefunden, Exit 127" 127 "$?"

# -t without command: ends after the timeout
start=$(date +%s)
"$C" -t 2 2>/dev/null; rc=$?
took=$(( $(date +%s) - start ))
check "-t 2: Exit 0" 0 "$rc"
check "-t 2: endet nach 2-3 s" 1 "$([ "$took" -ge 2 ] && [ "$took" -le 3 ] && echo 1)"

# -w: a process that does not exist ends caffeinate at once
start=$(date +%s)
"$C" -w 2147483644 -t 3 2>/dev/null; rc=$?
check "-w ohne Prozess: Exit 0" 0 "$rc"
check "-w ohne Prozess: sofort" 1 "$([ $(( $(date +%s) - start )) -le 1 ] && echo 1)"

# -w: Windows ignores the low two bits of a pid; 5 is no process, not System (4)
start=$(date +%s)
"$C" -w 5 -t 3 2>/dev/null; rc=$?
check "-w 5: Exit 0" 0 "$rc"
check "-w 5: sofort" 1 "$([ $(( $(date +%s) - start )) -le 1 ] && echo 1)"

# -w: ends with the process it watches
ping -n 3 127.0.0.1 >/dev/null &
winpid=$(cat /proc/$!/winpid)
start=$(date +%s)
"$C" -w "$winpid" 2>/dev/null; rc=$?
took=$(( $(date +%s) - start ))
check "-w: Exit 0" 0 "$rc"
check "-w: endet mit dem Prozess (1-3 s)" 1 "$([ "$took" -ge 1 ] && [ "$took" -le 3 ] && echo 1)"
wait

# ---- -l: the lid and the sleep timeout of the power scheme. Needs no rights.
EXE=$(basename "$C")
LID_STORE='HKCU\SOFTWARE\caffeinate\LidLease'
indices() {	# scheme, subgroup, setting: "ac dc". The output is translated, only the numbers are not.
	powercfg /qh "$1" "$2" "$3" 2>/dev/null | crlf | grep -o '0x[0-9a-f]\{8\}' | tail -n 2 | tr '\n' ' '
}
lid_values() {	# [scheme]: lid action and sleep timeout, each on mains and on battery
	echo "$(indices "${1:-SCHEME_CURRENT}" SUB_BUTTONS LIDACTION)$(indices "${1:-SCHEME_CURRENT}" SUB_SLEEP STANDBYIDLE)"
}
lid_store() { reg query "$LID_STORE" >/dev/null 2>&1 && echo 1 || echo 0; }
active_scheme() { powercfg /getactivescheme | crlf | grep -o '[0-9a-f]\{8\}-[0-9a-f-]\{27\}' | head -n 1; }
running() { tasklist /FI "IMAGENAME eq $EXE" /NH 2>/dev/null | grep -ci '^caffeinate'; }
set_lid() {	# scheme, values as lid_values prints them
	s=$1
	# shellcheck disable=SC2086	# the four values
	set -- $2
	powercfg /setacvalueindex "$s" SUB_BUTTONS LIDACTION "$1"
	powercfg /setdcvalueindex "$s" SUB_BUTTONS LIDACTION "$2"
	powercfg /setacvalueindex "$s" SUB_SLEEP STANDBYIDLE "$3"
	powercfg /setdcvalueindex "$s" SUB_SLEEP STANDBYIDLE "$4"
	powercfg /setactive "$(active_scheme)"
}
wait_lid() {	# expected values, seconds: wait until they are there, print the last ones seen
	n=0
	while now=$(lid_values); [ "$now" != "$1" ] && [ "$n" -lt "$(( $2 * 2 ))" ]; do
		n=$((n + 1))
		sleep 0.5
	done
	echo "$now"
}
OFF='0x00000000 0x00000000 0x00000000 0x00000000 '

"$C" -t 1 2>/dev/null	# gives back what an earlier run that was torn down left behind
lid_before=$(lid_values)
if [ "$(echo "$lid_before" | wc -w)" -ne 4 ]; then
	echo "FAIL -l: powercfg zeigt die Deckel-Einstellung nicht: '$lid_before'"
	fail=1
elif [ "$(lid_store)" = 1 ]; then
	echo "FAIL -l nicht geprueft: ein anderes caffeinate -l laeuft gerade"
	fail=1
else
	scheme=$(active_scheme)
	other=
	lid_restore() {
		powercfg /setactive "$scheme"
		if [ -n "$other" ]; then powercfg /delete "$other"; fi
		set_lid "$scheme" "$lid_before"
		reg delete "$LID_STORE" /f >/dev/null 2>&1
	}
	restore_lid=lid_restore
	# values that differ from what -l writes, or the checks below would prove nothing
	mine='0x00000001 0x00000002 0x00000e10 0x00000708 '
	set_lid "$scheme" "$mine"
	check "-l: Ausgangswerte des Tests gesetzt" "$mine" "$(lid_values)"

	"$C" -l -t 5 2>"$TMP/err" &
	check "-l: Zuklappen und Standby-Zeit abgestellt" "$OFF" "$(wait_lid "$OFF" 3)"
	check "-l: Sicherung angelegt" 1 "$(lid_store)"
	wait
	check "-l -t: alte Werte wieder da" "$mine" "$(lid_values)"
	check "-l -t: Sicherung geloescht" 0 "$(lid_store)"
	check "-l: still" "" "$(cat "$TMP/err")"
	sleep 1
	check "-l: auch der Waechter ist weg" 0 "$(running)"

	out=$("$C" -l cmd /c "powercfg /qh SCHEME_CURRENT SUB_BUTTONS LIDACTION & exit 7" 2>/dev/null); rc=$?
	check "-l command: Exit-Status durchgereicht" 7 "$rc"
	check "-l command: gilt, solange es laeuft" "0x00000000 0x00000000 " \
		"$(echo "$out" | crlf | grep -o '0x[0-9a-f]\{8\}' | tail -n 2 | tr '\n' ' ')"
	check "-l command: danach alles zurueck" "$mine" "$(lid_values)"

	# killed: the guard gives the values back, without another caffeinate
	"$C" -l 2>/dev/null &
	wait_lid "$OFF" 3 >/dev/null
	sleep 1
	taskkill /F /PID "$(cat /proc/$!/winpid)" >/dev/null 2>&1
	wait
	check "-l kill: der Waechter setzt zurueck" "$mine" "$(wait_lid "$mine" 5)"
	check "-l kill: Sicherung geloescht" 0 "$(sleep 1; lid_store)"

	# the guard killed as well: any later caffeinate does it
	"$C" -l 2>/dev/null &
	wait_lid "$OFF" 3 >/dev/null
	sleep 1
	taskkill /F /IM "$EXE" >/dev/null 2>&1
	wait
	sleep 1
	check "-l kill samt Waechter: Werte bleiben stehen" "$OFF" "$(lid_values)"
	out=$("$C" -i -t 1 2>&1 | crlf)
	check "-l kill samt Waechter: der naechste Lauf meldet es" \
		"caffeinate: PreventLidSleep: Einstellungen eines abgebrochenen caffeinate -l zurückgesetzt" "$out"
	check "-l kill samt Waechter: und setzt zurueck" "$mine" "$(lid_values)"

	# two at once: the second takes over when the first ends
	"$C" -l -t 3 2>/dev/null &
	first=$!
	wait_lid "$OFF" 3 >/dev/null
	"$C" -l -t 9 2>"$TMP/err" &
	second=$!
	wait $first
	sleep 1
	check "-l Uebergabe: der zweite sagt, dass er wartet" 1 "$(grep -c 'übernehme, wenn es endet' "$TMP/err")"
	check "-l Uebergabe: der zweite haelt die Sperre" "$OFF" "$(wait_lid "$OFF" 2)"
	check "-l Uebergabe: mit Sicherung" 1 "$(lid_store)"
	wait $second
	check "-l Uebergabe: danach alles zurueck" "$mine" "$(lid_values)"

	# a value the user changes during the run stays, the others go back
	"$C" -l -t 10 2>"$TMP/err" &
	wait_lid "$OFF" 3 >/dev/null
	sleep 1
	powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS LIDACTION 3
	powercfg /setactive SCHEME_CURRENT
	wait
	check "-l: vom Nutzer geaenderter Wert bleibt" '0x00000003 0x00000002 0x00000e10 0x00000708 ' "$(lid_values)"
	check "-l: und wird gemeldet" 1 "$(grep -c 'wurde von außen geändert' "$TMP/err")"
	set_lid "$scheme" "$mine"

	# another power scheme becomes active: it is changed, the first one given back
	other=$(powercfg /duplicatescheme "$scheme" 2>/dev/null | crlf | grep -o '[0-9a-f]\{8\}-[0-9a-f-]\{27\}' | head -n 1)
	if [ -n "$other" ]; then
		"$C" -l -t 14 2>/dev/null &
		wait_lid "$OFF" 3 >/dev/null
		sleep 1
		powercfg /setactive "$other"
		check "-l Schemawechsel: das neue Schema gilt" "$other" "$(active_scheme)"
		check "-l Schemawechsel: das neue wird nachgezogen" "$OFF" "$(wait_lid "$OFF" 8)"
		check "-l Schemawechsel: das alte ist zurueckgesetzt" "$mine" "$(lid_values "$scheme")"
		wait
		check "-l Schemawechsel: am Ende auch das neue" "$mine" "$(lid_values "$other")"
	else
		echo "skip -l Schemawechsel: powercfg /duplicatescheme ging nicht"
	fi
	lid_restore
	restore_lid=:
	check "-l: Testwerte aufgeraeumt" "$lid_before" "$(lid_values)"
fi

if ! net session >/dev/null 2>&1; then
	out=$("$C" -r -t 1 2>&1 | crlf | head -n 1)
	check "-r ohne Admin: Meldung" "caffeinate: Windows Update lässt sich nur mit Administratorrechten aufhalten (Terminal als Administrator starten)" "$out"
	"$C" -r -t 1 2>/dev/null; check "-r ohne Admin: Exit 1" 1 "$?"
	"$C" -r cmd /c "exit 4" 2>/dev/null; check "-r ohne Admin: command laeuft trotzdem" 4 "$?"
	"$C" --update-helper 4 0 2>/dev/null; check "Hilfsprozess ohne Admin: Exit 1, keine zweite Frage" 1 "$?"
	echo "skip Power Requests und -r: brauchen ein Terminal mit Administratorrechten"
	exit $fail
fi

# ---- elevated from here on

# the request is listed under the right type, with the reason, and gone afterwards
requests() { powercfg /requests | crlf; }
section() {	# type: the lines of that section of powercfg /requests
	requests | awk -v t="$1:" '$0 == t { on = 1; next } /^[A-Z]+:$/ { on = 0 } on'
}
"$C" -i -t 3 2>/dev/null &
sleep 1
check "-i: SYSTEM-Request mit Grund" 1 "$(section SYSTEM | grep -c 'caffeinate asserting for 3 secs')"
wait
check "-i: Request nach dem Ende weg" 0 "$(requests | grep -c 'caffeinate asserting')"

"$C" -d -t 3 2>/dev/null &
sleep 1
check "-d: DISPLAY-Request" 1 "$(section DISPLAY | grep -c 'caffeinate asserting for 3 secs')"
check "-d: SYSTEM-Request dazu" 1 "$(section SYSTEM | grep -c 'caffeinate asserting for 3 secs')"
wait

"$C" -l -t 3 2>/dev/null &
sleep 1
check "-l: SYSTEM-Request" 1 "$(section SYSTEM | grep -c 'caffeinate asserting for 3 secs')"
wait

# killed: Windows drops the request with the process
"$C" -t 30 2>/dev/null &
sleep 1
taskkill /F /PID "$(cat /proc/$!/winpid)" >/dev/null 2>&1
wait
sleep 1
check "kill: Request weg" 0 "$(requests | grep -c 'caffeinate asserting')"

# ---- -r: the lease in the registry
POL='HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate'
UX='HKLM\SOFTWARE\Microsoft\WindowsUpdate\UX\Settings'
STORE='HKLM\SOFTWARE\caffeinate\UpdateLease'
VALUES='SetActiveHours ActiveHoursStart ActiveHoursEnd PauseUpdatesStartTime PauseUpdatesExpiryTime
PauseFeatureUpdatesStartTime PauseFeatureUpdatesEndTime PauseQualityUpdatesStartTime PauseQualityUpdatesEndTime'
snapshot() {	# the values -r touches, one per line: two reg calls, so that it takes little time
	{ reg query "$POL" 2>/dev/null; reg query "$UX" 2>/dev/null; } | crlf | awk -v names="$VALUES" '
		/^HKEY/ { key = ($0 ~ /UX.Settings$/) ? "ux" : "pol"; next }	# UX has ActiveHours* of its own
		{ v[key, $1] = $3 }
		END {
			n = split(names, k)
			for (i = 1; i <= n; i++)
				print k[i] "=" v[(i <= 3 ? "pol" : "ux"), k[i]]
		}'
}
pick() { echo "$1" | sed -n "s/^$2=//p"; }	# snapshot, name
value() { pick "$(snapshot)" "$1"; }
has_store() { reg query "$STORE" >/dev/null 2>&1 && echo 1 || echo 0; }
put_back() {	# every value as in $before
	echo "$before" | while IFS== read -r v d; do
		case $v in Set*|Active*) key=$POL t=REG_DWORD ;; *) key=$UX t=REG_SZ ;; esac
		if [ -n "$d" ]; then
			reg add "$key" /v "$v" /t $t /d "$d" /f >/dev/null
		else
			reg delete "$key" /v "$v" /f >/dev/null 2>&1
		fi
	done
	reg delete 'HKLM\SOFTWARE\caffeinate' /f >/dev/null 2>&1
}

# A run of caffeinate -r below lasts several seconds longer than the checks
# made while it runs: reg.exe is slow to start, all the more in an elevated
# MSYS2 shell. Each check during a run reads one snapshot taken at once.

# a record left by an earlier run that was torn down: give its values back
# first, or they would pass for the originals here
if [ "$(has_store)" = 1 ]; then
	echo "Sicherung eines frueheren Laufs gefunden, wird zurueckgesetzt"
	"$C" -r -t 1 2>/dev/null
fi
before=$(snapshot)
restore=put_back
"$C" -r -t 8 2>/dev/null &
sleep 1
now=$(snapshot) store=$(has_store)
hour=$(date +%H | sed 's/^0//')
check "-r: SetActiveHours gesetzt" 0x1 "$(pick "$now" SetActiveHours)"
check "-r: Nutzungszeit beginnt eine Stunde vor jetzt" "0x$(printf %x $(( (hour + 23) % 24 )))" "$(pick "$now" ActiveHoursStart)"
check "-r: Pause bis morgen" "$(date -u -d tomorrow +%Y-%m-%d)" "$(pick "$now" PauseUpdatesExpiryTime | cut -c1-10)"
check "-r: Sicherung angelegt" 1 "$store"
wait
check "-r: alte Werte wieder da" "$before" "$(snapshot)"
check "-r: Sicherung geloescht" 0 "$(has_store)"

# killed: the next caffeinate -r puts the old values back
"$C" -r -t 30 2>/dev/null &
sleep 1
taskkill /F /PID "$(cat /proc/$!/winpid)" >/dev/null 2>&1
wait
check "-r kill: Sicherung bleibt" 1 "$(has_store)"
"$C" -r -t 1 2>/dev/null
check "-r kill: naechstes -r setzt zurueck" "$before" "$(snapshot)"
check "-r kill: Sicherung danach geloescht" 0 "$(has_store)"

# two at once: the second takes over when the first ends
"$C" -r -t 2 2>/dev/null &
first=$!
sleep 1
"$C" -r -t 10 2>/dev/null &
second=$!
wait $first
sleep 1
# the first one has dropped its record; only a second that took over has one
store=$(has_store) now=$(snapshot)
check "-r Uebergabe: der zweite haelt die Sperre" 1 "$store"
check "-r Uebergabe: Nutzungszeit gesetzt" 0x1 "$(pick "$now" SetActiveHours)"
wait $second
check "-r Uebergabe: danach alles zurueck" "$before" "$(snapshot)"

# the owner killed while a second one waits: the second takes over
"$C" -r -t 30 2>/dev/null &
first=$!
sleep 1
"$C" -r -t 10 2>/dev/null &
second=$!
sleep 1
first_start=$(value PauseUpdatesStartTime)
sleep 1		# the second one's start of the pause is a later second
taskkill /F /PID "$(cat /proc/$first/winpid)" >/dev/null 2>&1
wait $first
sleep 1
# the second one renews on taking over: a later start of the pause
second_start=$(value PauseUpdatesStartTime)
check "-r Uebernahme nach kill: der zweite hat erneuert" 1 \
	"$([ -n "$second_start" ] && [ "$second_start" != "$first_start" ] && echo 1)"
wait $second
check "-r Uebernahme nach kill: danach alles zurueck" "$before" "$(snapshot)"

# the elevated helper behind the UAC question: it works for another caffeinate,
# gives back when that one is killed, and after its own -t
"$C" -i -t 30 2>/dev/null &
user=$!
sleep 1
"$C" --update-helper "$(cat /proc/$user/winpid)" 0 2>/dev/null &
helper=$!
sleep 1
now=$(snapshot)
check "Hilfsprozess: Nutzungszeit gesetzt" 0x1 "$(pick "$now" SetActiveHours)"
taskkill /F /PID "$(cat /proc/$user/winpid)" >/dev/null 2>&1
wait $helper
check "Hilfsprozess: endet mit dem anderen caffeinate, alles zurueck" "$before" "$(snapshot)"
check "Hilfsprozess: Sicherung geloescht" 0 "$(has_store)"
"$C" -i -t 6 2>/dev/null &
user=$!
sleep 1
"$C" --update-helper "$(cat /proc/$user/winpid)" 1 2>/dev/null; rc=$?
check "Hilfsprozess mit Zeit: Exit 0" 0 "$rc"
check "Hilfsprozess mit Zeit: alles zurueck" "$before" "$(snapshot)"
wait $user

# active hours changed during the run: the whole group stays as the user left it.
# Their value must not be the one -r writes itself (the hour before now), or
# there would be no change to see
theirs=$(( ($(date +%H | sed 's/^0//') + 5) % 24 ))
"$C" -r -t 5 2>/dev/null &
sleep 1
reg add "$POL" /v ActiveHoursStart /t REG_DWORD /d "$theirs" /f >/dev/null
wait
now=$(snapshot)
check "-r: geaenderte Nutzungszeit bleibt" "0x$(printf %x "$theirs")" "$(pick "$now" ActiveHoursStart)"
check "-r: mit ihrer Gruppe" 0x1 "$(pick "$now" SetActiveHours)"
check "-r: Sicherung trotzdem geloescht" 0 "$(has_store)"
put_back

# a longer pause of the user's own stays
reg add "$UX" /v PauseUpdatesExpiryTime /t REG_SZ /d 2099-01-01T00:00:00Z /f >/dev/null
"$C" -r -t 8 2>/dev/null &
sleep 1
now=$(snapshot)
check "-r: laengere Pause des Nutzers bleibt waehrend des Laufs" 2099-01-01T00:00:00Z "$(pick "$now" PauseUpdatesExpiryTime)"
check "-r: ihr Beginn auch" "$(pick "$before" PauseUpdatesStartTime)" "$(pick "$now" PauseUpdatesStartTime)"
check "-r: aber die Nutzungszeit gesetzt" 0x1 "$(pick "$now" SetActiveHours)"
wait
check "-r: laengere Pause des Nutzers bleibt danach" 2099-01-01T00:00:00Z "$(value PauseUpdatesExpiryTime)"
put_back
check "-r: Testwerte aufgeraeumt" "$before" "$(snapshot)"

exit $fail
