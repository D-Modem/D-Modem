#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# diag.sh [AT+MS=.. (default AT+MS=34)]: the debug line's diagnostic module
# for FreeSWITCH (docs/debug-line.md).  mod_dmodem.so and
# mod_dmodem_diag.so load side by side in a private FreeSWITCH (fs.sh).
# dmodem(term,o) of mod_dmodem.so calls dmodem_diag(diagexec) of
# mod_dmodem_diag.so over SIP.  The answering program (diag_probe.py of
# the Asterisk tests) serves the test BBS and asks for STATS on its
# control channel while the call goes on.  The test passes when the BBS
# session completes, the STATS answers show the call online with its
# modulation and SNR, and dmodem_stats is set at the end.  Then a second
# call with silence on the far end must leave dmodem_stats with
# state=ended and the cause of a call that did not connect.
#   DMODEM_BUILD=dir   the CMake build (default <repo>/build), with the
#                      targets mod_dmodem and mod_dmodem_diag built
. "$(dirname "$0")/fs.sh"
TERM_INIT=$(echo "${1:-AT+MS=34}" | sed 's/^AT//')
[ -f "$build/freeswitch/mod_dmodem_diag.so" ] || {
	echo "diag.sh: $build/freeswitch/mod_dmodem_diag.so is not built"; exit 1; }
export DIAG_LOG=${TMPDIR:-/tmp}/dmodem-fs-diag.log
rm -f "$DIAG_LOG"
fs_start diag
ln -sf "$build/freeswitch/mod_dmodem_diag.so" "$run/mod/mod_dmodem_diag.so"
fs_cli "load mod_dmodem_diag"
fs_cli "module_exists mod_dmodem_diag" | grep -q true ||
	{ echo "diag.sh: mod_dmodem_diag did not load"; grep -A1 CRIT "$run/log/freeswitch.log"; exit 1; }
r=0
# 1: a call that connects
"$asterisk_test/bbs_sim.py" 150 &
sim=$!
sleep 0.5
fs_cli "bgapi originate {absolute_codec_string=PCMU,origination_caller_id_number=5550100}sofia/modem/diag-answer@127.0.0.1:5080 &dmodem(term,o)"
wait $sim || r=1
fs_wait "DIAGANSWER dmodem_status=[A-Z]" 1 20 || r=1
cat "$DIAG_LOG"
grep -o "DIAGANSWER.*" "$run/log/freeswitch.log"
grep -q "^ENV codec=PCMU" "$DIAG_LOG" ||
	{ echo "diag.sh: no DMODEM_CODEC"; r=1; }
grep -q "^STATS state=online .*modulation=[A-Z0-9]" "$DIAG_LOG" ||
	{ echo "diag.sh: no STATS line while online"; r=1; }
grep -q "^STATS .* snr=[0-9]" "$DIAG_LOG" ||
	{ echo "diag.sh: no SNR in STATS"; r=1; }
grep -q "^RETRAIN OK" "$DIAG_LOG" ||
	{ echo "diag.sh: RETRAIN did not answer OK"; r=1; }
grep -q "DIAGANSWER dmodem_status=[A-Z]* dmodem_stats=state=ended status=[A-Z]* .*modulation=" \
	"$run/log/freeswitch.log" || { echo "diag.sh: no dmodem_stats at the end"; r=1; }
# 2: a call that does not connect (silence; the profile's timeout)
fs_cli "bgapi originate {absolute_codec_string=PCMU,origination_caller_id_number=5550100}sofia/modem/diag-answer@127.0.0.1:5080 &sleep(90000)"
fs_wait "DIAGANSWER dmodem_status=NOCARRIER" 1 60
grep -q "DIAGANSWER dmodem_status=NOCARRIER dmodem_stats=state=ended status=NOCARRIER .*tried=[A-Z0-9].*cause=no_carrier" \
	"$run/log/freeswitch.log" || { echo "diag.sh: the silent call did not end NOCARRIER with tried= and cause="; r=1; }
fs_stop
exit $r
