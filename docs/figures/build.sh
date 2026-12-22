#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# build.sh: the SVG file of each TikZ figure, for the pages on GitHub and
# on the site.  Each docs/<folder>/fig/<name>.tex holds one tikzpicture;
# this script puts it in a standalone document with dmfig.sty, runs latex
# and converts the DVI to docs/<folder>/fig/<name>.svg with dvisvgm.
# dvisvgm changes the text to paths, so the SVG needs no fonts.
# (Debian's texlive-latex-recommended, texlive-latex-extra,
# texlive-fonts-recommended, texlive-pictures and dvisvgm, which is in
# texlive-binaries.)  The intermediate files go to <build>/docs/figures
# (DMODEM_BUILD, default <repo>/build).
#
# Usage: build.sh [figure.tex ...]   (default: all figures)
set -e
here=$(cd "$(dirname "$0")" && pwd)
docs=$(dirname "$here")
out=${DMODEM_BUILD:-$docs/../build}/docs/figures
mkdir -p "$out"
[ $# -gt 0 ] || set -- "$docs"/*/fig/*.tex
for tex in "$@"; do
	tex=$(cd "$(dirname "$tex")" && pwd)/$(basename "$tex")
	name=$(basename "$tex" .tex)
	# the same fonts as the manual; the dvisvgm driver of PGF
	cat > "$out/$name-page.tex" <<-DOC
	\\documentclass[border=3pt]{standalone}
	\\def\\pgfsysdriver{pgfsys-dvisvgm.def}
	\\usepackage[T1]{fontenc}
	\\usepackage[utf8]{inputenc}
	\\usepackage[scaled=0.92]{helvet}
	\\usepackage{amssymb}
	\\usepackage{dmfig}
	\\pagecolor{white}
	\\begin{document}
	\\input{$tex}
	\\end{document}
	DOC
	if ! TEXINPUTS="$here:" latex -interaction=nonstopmode -halt-on-error \
		-output-directory="$out" "$out/$name-page.tex" > "$out/$name.log" 2>&1; then
		grep -A5 '^!' "$out/$name.log" >&2
		echo "build.sh: $tex: LaTeX failed" >&2
		exit 1
	fi
	# 1.4 times the size, for the width of a page on GitHub.  The page
	# colour (white) is the background.
	if ! dvisvgm --no-fonts --zoom=1.4 --bbox=papersize --precision=3 \
		--page=1 --output="$out/$name.svg" "$out/$name-page.dvi" \
		> "$out/$name-dvisvgm.log" 2>&1; then
		cat "$out/$name-dvisvgm.log" >&2
		exit 1
	fi
	# the colours of a dark theme (dark.css), after the <svg> tag
	awk -v css="$here/dark.css" '
		{ print }
		/<svg / && !done { print "<style>"; while ((getline l < css) > 0) print l
			print "</style>"; done = 1 }' "$out/$name.svg" \
		> "$(dirname "$tex")/$name.svg"
	echo "${tex#"$docs"/}"
done
