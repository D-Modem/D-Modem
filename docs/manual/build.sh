#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 D-Modem Authors
# build.sh: docs/technical_reference.pdf (A4 pages), the D-Modem
# Technical Reference Manual, from manual.tex and the Markdown pages of
# docs/, and docs/technical_reference-cover.pdf (the covers and the spine
# on one sheet) from manual_cover.tex.  build.py converts the pages with pandoc into body.tex; latexmk
# builds the PDF with pdflatex.
# (Debian's pandoc, python3, texlive-latex-recommended,
# texlive-latex-extra, texlive-fonts-recommended, texlive-pictures,
# lmodern, latexmk and librsvg2-bin for the figures.)  The intermediate files go to
# <build>/docs/manual (DMODEM_BUILD, default <repo>/build).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${DMODEM_BUILD:-$here/../../build}/docs/manual
mkdir -p "$out"
# the version on the title page: CMakeLists.txt's project() version,
ver=$(sed -n 's/^project(dmodem VERSION \([0-9.]*\).*/\1/p' \
	"$here/../../CMakeLists.txt")
# and its date: the month of the last commit to change docs/
date=$(git -C "$here" log -1 --format=%cd --date=format:'%B %Y' \
	-- .. 2>/dev/null || true)
[ -n "$date" ] || date=$(LC_ALL=C date +'%B %Y')
{
	printf '\\newcommand{\\dmversion}{%s}\n' "${ver:-unknown}"
	printf '\\newcommand{\\dmdate}{%s}\n' "$date"
} > "$out/dmversion.tex"
python3 "$here/build.py" "$here/.." "$out"
# the cover's spine: one leaf's thickness (DMODEM_LEAF, default 0.1mm)
printf '\\newcommand{\\dmleaf}{%s}\n' "${DMODEM_LEAF:-0.1mm}" > "$out/dmcover.tex"
# make name: latexmk on name.tex, its log's end on a failure
make() {
	if ! TEXINPUTS="$out:$here:" latexmk -g -pdf -interaction=nonstopmode \
		-halt-on-error -outdir="$out" "$here/$1.tex" \
		> "$out/$1-build.log" 2>&1; then
		tail -40 "$out/$1-build.log"
		exit 1
	fi
}
make manual
make manual_cover
cp "$out/manual.pdf" "$here/../technical_reference.pdf"
cp "$out/manual_cover.pdf" "$here/../technical_reference-cover.pdf"
echo "docs/technical_reference.pdf docs/technical_reference-cover.pdf"
