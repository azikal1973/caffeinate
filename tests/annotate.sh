#!/bin/sh
# For the CI: the log of a run is shown to signed-in users only, its annotations
# to everybody. Put the failed checks of the log $1 into one error annotation.
msg=$(grep -E '^(FAIL|     \| )' "$1" | tr -d '\r' | head -n 60 | awk '{ gsub(/%/, "%25"); printf "%s%%0A", $0 }')
[ -n "$msg" ] || msg=$(tail -n 20 "$1" | tr -d '\r' | awk '{ gsub(/%/, "%25"); printf "%s%%0A", $0 }')
echo "::error::$msg"
