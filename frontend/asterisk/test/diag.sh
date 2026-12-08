#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# diag.sh [AT+MS=.. (default AT+MS=34)]: the debug line's diagnostic module
# (docs/debug-line.md).  app_dmodem.so and app_dmodem_diag.so load side
# by side in a private Asterisk.  DModem(term,o) of app_dmodem.so calls
# DModemDiag(diagexec) of app_dmodem_diag.so over a Local channel.  The
# answering program (diag_probe.py) serves the test BBS and asks for
# STATS on its control channel while the call goes on.  The test
# passes when the BBS session completes, the STATS answers show the call
# online with its modulation and SNR, and DMODEMSTATS is set at the end.
# Then a second call with no modem on the far end (silence) must leave
# DMODEMSTATS with state=ended and the cause of a call that did not
# connect.
#   DMODEM_BUILD=dir   the CMake build (default <repo>/build), with the
#                      targets app_dmodem and app_dmodem_diag built
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=${DMODEM_BUILD:-$here/../../../build}
run=${TMPDIR:-/tmp}/dmodem-ast-diag
rm -rf "$run"; mkdir -p "$run/etc" "$run/run" "$run/log" "$run/spool" "$run/lib" "$run/mod"
for f in app_dmodem app_dmodem_diag; do
	[ -f "$build/asterisk/$f.so" ] || {
		echo "diag.sh: $build/asterisk/$f.so is not built"; exit 1; }
done
export DMODEM_TEST="$here" DIAG_LOG="$run/diag.log" BBS_EXEC=1
{ cat "$here/modules.conf"; echo "load = app_dmodem_diag.so"
  echo "load = app_playtones.so"; } > "$run/etc/modules.conf"
{ cat "$here/extensions.conf"; cat <<'EOT'

; diag.sh: the diagnostic module answers
[diag-answer]
exten => s,1,DModemDiag(diagexec)
 same => n,Hangup()
exten => h,1,Verbose(1,DIAGANSWER DMODEMSTATUS=${DMODEMSTATUS} DMODEMSTATS=${DMODEMSTATS})

; silence on the far end: the modems never connect
[diag-silent]
exten => s,1,Answer()
 same => n,Playtones(0)
 same => n,Wait(90)
 same => n,Hangup()
EOT
} > "$run/etc/extensions.conf"
{ sed -e "s/^\[term\]/[term]\ninit = ${1:-AT+MS=34}/" "$here/dmodem.conf"
  cat <<'EOT'

; diag.sh: the debug line's probe on the pty and the control channel
[diagexec]
mode = exec
command = exec python3 -I "$DMODEM_TEST/diag_probe.py"
timeout = 20
EOT
} > "$run/etc/dmodem.conf"
astmod=${AST_MODULES:-$(pkg-config --variable=modulesdir asterisk 2>/dev/null || true)}
for d in /usr/lib/*/asterisk/modules /usr/lib/asterisk/modules; do
	[ -n "$astmod" ] || [ ! -d "$d" ] || astmod=$d
done
astdata=${AST_DATA:-}
for d in /usr/share/asterisk /var/lib/asterisk; do
	[ -n "$astdata" ] || [ ! -f "$d/documentation/core-en_US.xml" ] ||
		astdata=$d
done
for m in "$astmod"/*.so; do ln -s "$m" "$run/mod/"; done
ln -sf "$build/asterisk/app_dmodem.so" "$run/mod/app_dmodem.so"
ln -sf "$build/asterisk/app_dmodem_diag.so" "$run/mod/app_dmodem_diag.so"
cat > "$run/etc/asterisk.conf" <<EOT
[directories]
astetcdir => $run/etc
astmoddir => $run/mod
astvarlibdir => $run/lib
astdbdir => $run/lib
astkeydir => $run/lib
astdatadir => ${astdata:-/var/lib/asterisk}
astagidir => $run/lib
astspooldir => $run/spool
astrundir => $run/run
astlogdir => $run/log
[options]
EOT
ast="asterisk -C $run/etc/asterisk.conf"
$ast -f -n -vvvvv > "$run/console.log" 2>&1 &
pid=$!
trap 'kill $pid 2>/dev/null' EXIT
i=0; until $ast -rx "core waitfullybooted" >/dev/null 2>&1; do
	sleep 0.5; i=$((i+1)); [ $i -lt 40 ] || { tail "$run/console.log"; exit 1; }
done
$ast -rx "module show like dmodem"
r=0
# 1: a call that connects
"$here/bbs_sim.py" 150 &
sim=$!
sleep 0.5
$ast -rx "channel originate Local/s@diag-answer/n extension s@modem-call"
set +e
wait $sim || r=1
sleep 3
cat "$DIAG_LOG"
grep -E "DIAGANSWER" "$run/console.log"
grep -q "^STATS state=online .*modulation=[A-Z0-9]" "$DIAG_LOG" ||
	{ echo "diag.sh: no STATS line while online"; r=1; }
grep -q "^STATS .* snr=[0-9]" "$DIAG_LOG" ||
	{ echo "diag.sh: no SNR in STATS"; r=1; }
grep -q "DIAGANSWER DMODEMSTATUS=[A-Z]* DMODEMSTATS=state=ended status=[A-Z]* .*modulation=" \
	"$run/console.log" || { echo "diag.sh: no DMODEMSTATS at the end"; r=1; }
# 2: a call that does not connect (silence; the profile's timeout)
$ast -rx "channel originate Local/s@diag-answer/n extension s@diag-silent"
i=0; until grep -q "DIAGANSWER DMODEMSTATUS=NOCARRIER" "$run/console.log"; do
	sleep 1; i=$((i+1)); [ $i -lt 60 ] || break
done
grep "DIAGANSWER DMODEMSTATUS=NOCARRIER" "$run/console.log" ||
	{ echo "diag.sh: the silent call did not end NOCARRIER"; r=1; }
grep -q "DIAGANSWER DMODEMSTATUS=NOCARRIER DMODEMSTATS=state=ended status=NOCARRIER .*tried=[A-Z0-9].*cause=no_carrier" \
	"$run/console.log" || { echo "diag.sh: no tried= on the failed call"; r=1; }
$ast -rx "core stop now" >/dev/null 2>&1
exit $r
