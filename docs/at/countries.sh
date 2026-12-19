#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# countries.sh: the rows of the manual's table of countries (its
# appendix, at_commands.tex) from the table of the modem
# (core/homolog_data.cpp's homolog_set), on stdout.  build.sh writes them
# to <build>/docs/at/dmcountries.tex, in the order of the names that
# the manual shows.  Each row: the country, its +GCI
# code as +GCI? gives it, its dmodemd -c name, and the country whose
# line settings it shares ("Own" for its own).
#
# usage: countries.sh [homolog_data.cpp]
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=${1:-$here/../../core/homolog_data.cpp}
[ -r "$src" ] || { echo "countries.sh: cannot read $src" >&2; exit 1; }
LC_ALL=C awk '
# show(n): the name of the table, n, as the manual writes it
function show(n,    w, i, j, s, out) {
	if (n in fixed)
		return fixed[n]
	s = tolower(n)
	i = split(s, w, "_")
	out = ""
	for (j = 1; j <= i; j++)
		out = out (j > 1 ? " " : "") toupper(substr(w[j], 1, 1)) \
			substr(w[j], 2)
	return out
}
# tex(s): s with the characters that LaTeX gives a meaning escaped
function tex(s) {
	gsub(/_/, "\\_", s)
	return s
}
BEGIN {
	fixed["BAHREIN"] = "Bahrain"
	fixed["CTR21EUROPE"] = "Europe (CTR 21)"
	fixed["SAUDIARABIA"] = "Saudi Arabia"
	fixed["SOUTHAFRICA"] = "South Africa"
	fixed["SOUTHKOREA"] = "South Korea"
	fixed["SRILANKA"] = "Sri Lanka"
	fixed["UAE"] = "United Arab Emirates"
	fixed["UK"] = "United Kingdom"
	fixed["USA"] = "United States"
	# the records whose names are not those of a country of the table
	record["ctr21"] = "CTR21EUROPE"
}
/^const struct homolog_set homolog_set\[\]/ { inset = 1; next }
inset && /^};/ { inset = 0; next }
# { 0xb5,  "USA",             &usa },
inset && /\{ *0x[0-9a-fA-F]+, *"[A-Z0-9_]+", *&[a-z0-9_]+ *\}/ {
	line = $0
	sub(/^[^{]*\{ */, "", line)
	split(line, f, ",")
	code = f[1]; name = f[2]; rec = f[3]
	gsub(/[ "]/, "", name)
	gsub(/[ &}]/, "", rec)
	sub(/^0x/, "", code)
	code = tolower(code)
	sub(/^0+/, "", code)
	if (code == "")
		code = "0"
	n++
	names[n] = name; codes[n] = code; recs[n] = rec
	next
}
END {
	if (n == 0) {
		print "countries.sh: no countries in the table" > "/dev/stderr"
		exit 1
	}
	# in the order of the names that the manual shows
	for (i = 1; i <= n; i++)
		order[i] = i
	for (i = 2; i <= n; i++)
		for (j = i; j > 1 && show(names[order[j - 1]]) > \
		     show(names[order[j]]); j--) {
			k = order[j]; order[j] = order[j - 1]; order[j - 1] = k
		}
	for (o = 1; o <= n; o++) {
		i = order[o]
		owner = (recs[i] in record) ? record[recs[i]] : toupper(recs[i])
		share = owner == names[i] ? "Own" : show(owner)
		printf "%s & \\cmd{%s} & \\cmd{%s} & %s \\\\ \\hline\n", \
			show(names[i]), codes[i], tex(names[i]), share
	}
}
' "$src"
