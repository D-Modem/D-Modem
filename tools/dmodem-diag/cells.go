// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"strings"
	"unicode/utf8"
)

// The size of the screen of the Turbo Vision style display.
const (
	cols = 80
	rows = 24
)

// The 16 colours of the PC text mode, in ANSI order (0 black, 1 red,
// 2 green, 3 yellow or brown, 4 blue, 5 magenta, 6 cyan, 7 light gray;
// 8 to 15 the bright ones).
const (
	black = iota
	red
	green
	brown
	blue
	magenta
	cyan
	lightGray
	darkGray
	lightRed
	lightGreen
	yellow
	lightBlue
	lightMagenta
	lightCyan
	white
)

// attr is the colour of a cell: its foreground (0 to 15) and its
// background (0 to 7).
type attr struct {
	fg, bg uint8
}

// cell is one character position of the screen.
type cell struct {
	ch rune
	a  attr
}

// Buffer is a screen of cells, in memory.
type Buffer [rows][cols]cell

// fill sets the cells of the rectangle (row, col, height, width, from 0)
// to ch in colour a.
func (b *Buffer) fill(row, col, h, w int, ch rune, a attr) {
	for r := row; r < row+h && r < rows; r++ {
		for c := col; c < col+w && c < cols; c++ {
			if r >= 0 && c >= 0 {
				b[r][c] = cell{ch, a}
			}
		}
	}
}

// text writes s at row and col in colour a. A "~" switches to colour hot
// and back, for the hot letters of the menus.
func (b *Buffer) text(row, col int, s string, a, hot attr) {
	cur := a
	for _, ch := range s {
		if ch == '~' {
			if cur == a {
				cur = hot
			} else {
				cur = a
			}
			continue
		}
		if row >= 0 && row < rows && col >= 0 && col < cols {
			b[row][col] = cell{ch, cur}
		}
		col++
	}
}

// frame draws a window: a double-line frame in colour fa, its title in
// the top line, and the inside filled with spaces in colour a.
func (b *Buffer) frame(row, col, h, w int, title string, fa, a attr) {
	b.fill(row, col, h, w, ' ', a)
	for c := col + 1; c < col+w-1; c++ {
		b[row][c] = cell{'═', fa}
		b[row+h-1][c] = cell{'═', fa}
	}
	for r := row + 1; r < row+h-1; r++ {
		b[r][col] = cell{'║', fa}
		b[r][col+w-1] = cell{'║', fa}
	}
	b[row][col] = cell{'╔', fa}
	b[row][col+w-1] = cell{'╗', fa}
	b[row+h-1][col] = cell{'╚', fa}
	b[row+h-1][col+w-1] = cell{'╝', fa}
	if title != "" {
		t := " " + title + " "
		b.text(row, col+(w-utf8.RuneCountInString(t))/2, t, fa, fa)
	}
}

// shadow darkens the cells below and to the right of a window, as
// Turbo Vision does: the characters stay, in dark gray on black.
func (b *Buffer) shadow(row, col, h, w int) {
	dark := attr{darkGray, black}
	for r := row + 1; r <= row+h && r < rows; r++ {
		for c := col + w; c < col+w+2 && c < cols; c++ {
			b[r][c].a = dark
		}
	}
	if row+h < rows {
		for c := col + 2; c < col+w+2 && c < cols; c++ {
			b[row+h][c].a = dark
		}
	}
}

// charsets maps the box characters to a terminal's character set:
// "cp437" (the PC's, for DOS and BBS terminals), "utf8", or "ascii".
var cp437 = map[rune]byte{
	'═': 0xCD, '║': 0xBA, '╔': 0xC9, '╗': 0xBB, '╚': 0xC8, '╝': 0xBC,
	'─': 0xC4, '│': 0xB3, '░': 0xB0, '▒': 0xB1, '█': 0xDB, '■': 0xFE,
	'≡': 0xF0, '►': 0x10, '◄': 0x11,
}

// asciiBox maps the box characters to ASCII.
var asciiBox = map[rune]byte{
	'═': '=', '║': '|', '╔': '+', '╗': '+', '╚': '+', '╝': '+',
	'─': '-', '│': '|', '░': ' ', '▒': ':', '█': '#', '■': '*',
	'≡': '=', '►': '>', '◄': '<',
}

// encode returns the bytes of ch in charset cs.
func encode(ch rune, cs string) string {
	if ch < 0x80 {
		return string(ch)
	}
	switch cs {
	case "utf8":
		return string(ch)
	case "ascii":
		if b, ok := asciiBox[ch]; ok {
			return string(rune(b))
		}
	default:
		if b, ok := cp437[ch]; ok {
			return string([]byte{b})
		}
	}
	return "?"
}

// Terminal is what the caller's terminal shows now: its cells, its
// colour and its cursor. flush() sends the differences only.
type Terminal struct {
	shown   Buffer
	valid   bool // shown is what the terminal has
	cur     attr
	curOK   bool // cur is the terminal's colour
	row     int  // the cursor, -1: not known
	col     int
	charset string
}

// sgr returns the ANSI sequence for colour a. A bright foreground is
// bold, as on the PC terminals of BBS callers.
func sgr(a attr) string {
	fg := int(a.fg)
	bold := ""
	if fg >= 8 {
		bold = ";1"
		fg -= 8
	}
	return fmt.Sprintf("\x1b[0;%d;%d%sm", 30+fg, 40+int(a.bg), bold)
}

// flush returns the bytes that change the terminal from what it shows
// to want. The first flush (or one after invalidate()) clears it and
// draws it all.
func (t *Terminal) flush(want *Buffer) string {
	var b strings.Builder
	if !t.valid {
		b.WriteString("\x1b[0m\x1b[2J")
		t.curOK = false
		t.row = -1
		for r := range t.shown {
			for c := range t.shown[r] {
				// (a cell that differs from all others)
				t.shown[r][c] = cell{0, attr{255, 255}}
			}
		}
		t.valid = true
	}
	for r := 0; r < rows; r++ {
		for c := 0; c < cols; c++ {
			w := want[r][c]
			if t.shown[r][c] == w {
				continue
			}
			// (the last cell is not written: a terminal can scroll
			// when the cursor leaves it)
			if r == rows-1 && c == cols-1 {
				continue
			}
			if t.row != r || t.col != c {
				fmt.Fprintf(&b, "\x1b[%d;%dH", r+1, c+1)
			}
			if !t.curOK || t.cur != w.a {
				b.WriteString(sgr(w.a))
				t.cur = w.a
				t.curOK = true
			}
			ch := w.ch
			if ch == 0 {
				ch = ' '
			}
			b.WriteString(encode(ch, t.charset))
			t.shown[r][c] = w
			t.row, t.col = r, c+1
		}
	}
	return b.String()
}

// invalidate makes the next flush draw all of the screen again (after
// the screen was changed outside, for example by a throughput test).
func (t *Terminal) invalidate() {
	t.valid = false
}
