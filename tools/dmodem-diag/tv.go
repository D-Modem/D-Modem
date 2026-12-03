// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"strings"
	"time"
	"unicode/utf8"
)

// The colours of the Turbo Vision style display.
var (
	tvMenu      = attr{black, lightGray}
	tvMenuHot   = attr{red, lightGray}
	tvDesk      = attr{lightGray, blue}
	tvFrame     = attr{white, blue}
	tvLabel     = attr{lightGray, blue}
	tvValue     = attr{yellow, blue}
	tvDlg       = attr{black, lightGray}
	tvDlgFrame  = attr{white, lightGray}
	tvDlgHot    = attr{red, lightGray}
	tvMessage   = attr{lightCyan, blue}
	tvBarEmpty  = attr{darkGray, blue}
	tvMenuItems = " ~≡~  ~R~etrain  re~N~eg  s~P~eed  noi~Z~e  ~M~odulation  " +
		"~T~est  ~Q~uit"
	tvStatus = " ~R~ Retrain  ~N~ Reneg  ~P~ Speed  ~Z~ Noise  " +
		"~M~ Modulation  ~T~/~U~ Test  ~L~ Redraw  ~Q~ Quit"
)

// tvRow is one row of a window: its label and the name of its value in
// fullValues().
type tvRow struct{ label, name string }

// tvWindow is one window of the display: its place, its title and its
// rows.
type tvWindow struct {
	row, col, h, w int
	title          string
	rows           []tvRow
}

// tvWindows are the four windows of statistics, tiled as Turbo Vision's
// Tile command puts them.
var tvWindows = []tvWindow{
	{1, 0, 11, 40, "Connection", []tvRow{
		{"Modulation", "modulation"}, {"Protocol", "protocol"},
		{"Compression", "compression"}, {"Rate tx/rx", "rate"},
		{"At connect", "rate0"}, {"Symbol rate", "symrate"},
		{"Carrier Hz", "carrier"}, {"Online", "online"},
		{"Tried", "tried"}}},
	{1, 40, 11, 40, "Line", []tvRow{
		{"SNR", "snr"}, {"NMSE", "nmse"}, {"Rx/Tx level", "levels"},
		{"Round trip", "rtd"}, {"Echo near/far", "echoes"},
		{"Freq offset", "freqoffset"}, {"Timing off.", "timingoffset"},
		{"PCM", "pcm"}, {"Robbed bits", "robbedbits"}}},
	{12, 0, 7, 40, "Events", []tvRow{
		{"Retrains l/r", "retrains"}, {"Renegs l/r", "renegs"},
		{"Carrier lost", "carrierloss"}, {"V.8", "v8"},
		{"Noise to/from", "noise"}}},
	{12, 40, 7, 40, "Link", []tvRow{
		{"Frames tx/rx", "frames"}, {"Resent/Rx bad", "errors"},
		{"Timeouts/NAK", "timeouts"}, {"Chars tx/rx", "chars"},
		{"Symbols rx", "symbols"}}},
}

// tvDialog is a dialog box over the windows: a title and its lines.
type tvDialog struct {
	title string
	lines []string
}

// tvValues returns the values of the windows: those of the plain full
// screen, and the combined ones of the Turbo Vision display.
func tvValues(st Stats, env map[string]string) map[string]string {
	v := fullValues(st, env)
	if st == nil {
		return v
	}
	v["levels"] = st.Get("rxlevel", "-") + "/" + st.Get("txlevel", "-") +
		" dBm0"
	v["echoes"] = st.Get("nearecho", "-") + "/" + st.Get("farecho", "-")
	v["errors"] = st.Get("resent", "-") + " / " + st.Get("rxerrors", "-")
	return v
}

// tvCompose draws the display for the statistics st, with the message
// msg and the dialog dlg (nil for none) on top.
func (s *Session) tvCompose(st Stats, msg string, dlg *tvDialog) *Buffer {
	b := &Buffer{}
	v := tvValues(st, s.env)
	b.fill(0, 0, rows, cols, '░', tvDesk)
	// the menu bar, with the clock at its right
	b.fill(0, 0, 1, cols, ' ', tvMenu)
	b.text(0, 0, tvMenuItems, tvMenu, tvMenuHot)
	b.text(0, cols-20, v["clock"], tvMenu, tvMenu)
	for _, w := range tvWindows {
		b.frame(w.row, w.col, w.h, w.w, w.title, tvFrame, tvLabel)
		for i, r := range w.rows {
			b.text(w.row+1+i, w.col+2, r.label, tvLabel, tvLabel)
			val := v[r.name]
			if val == "" {
				val = "-"
			}
			if n := w.w - 18; utf8.RuneCountInString(val) > n {
				val = string([]rune(val)[:n])
			}
			b.text(w.row+1+i, w.col+16, val, tvValue, tvValue)
			if r.name == "snr" && st != nil {
				tvBar(b, w.row+1+i, w.col+16, st)
			}
		}
	}
	// the call: the caller line and the message
	b.frame(19, 0, 4, cols, "Call", tvFrame, tvLabel)
	b.text(20, 2, v["caller"], tvValue, tvValue)
	if msg == "" {
		msg = v["status"]
	}
	b.text(21, 2, msg, tvMessage, tvMessage)
	// the status line
	b.fill(rows-1, 0, 1, cols, ' ', tvMenu)
	b.text(rows-1, 0, tvStatus, tvMenu, tvMenuHot)
	if dlg != nil {
		w := utf8.RuneCountInString(dlg.title) + 6
		for _, l := range dlg.lines {
			if n := utf8.RuneCountInString(strings.ReplaceAll(l, "~",
				"")) + 6; n > w {
				w = n
			}
		}
		h := len(dlg.lines) + 4
		row, col := (rows-h)/2, (cols-w)/2
		b.frame(row, col, h, w, dlg.title, tvDlgFrame, tvDlg)
		b.shadow(row, col, h, w)
		for i, l := range dlg.lines {
			b.text(row+2+i, col+3, l, tvDlg, tvDlgHot)
		}
	}
	return b
}

// tvBar draws the SNR as "29.9 dB" and a bar of 12 cells, full at 45 dB:
// green from 33 dB, yellow from 24 dB, else red.
func tvBar(b *Buffer, row, col int, st Stats) {
	snr, ok := st.Float("snr")
	if !ok {
		return
	}
	text := fmt.Sprintf("%4.1f dB ", snr)
	b.fill(row, col, 1, 22, ' ', tvValue)
	b.text(row, col, text, tvValue, tvValue)
	n := int(snr/45*12 + 0.5)
	if n < 0 {
		n = 0
	}
	if n > 12 {
		n = 12
	}
	colour := attr{lightRed, blue}
	if snr >= 33 {
		colour = attr{lightGreen, blue}
	} else if snr >= 24 {
		colour = attr{yellow, blue}
	}
	c := col + len(text)
	b.fill(row, c, 1, n, '█', colour)
	b.fill(row, c+n, 1, 12-n, '░', tvBarEmpty)
}

// TV is the Turbo Vision style display of a call: the terminal, the
// message and the statistics shown last.
type TV struct {
	s    *Session
	term *Terminal
	msg  string
	st   Stats
}

// show sends the changes for the statistics st, the message and the
// dialog dlg (nil for none). The cursor then waits at the end of the
// message line.
func (t *TV) show(st Stats, dlg *tvDialog) {
	if st != nil {
		t.st = st
	}
	out := t.term.flush(t.s.tvCompose(t.st, t.msg, dlg))
	t.term.row = -1
	t.s.say("%s\x1b[%d;%dH", out, 22, 3+utf8.RuneCountInString(t.msg))
}

// ask shows a dialog and returns the key that the caller pushes, as an
// upper case letter. It returns false when the call ends.
func (t *TV) ask(title string, lines []string) (byte, bool) {
	t.show(nil, &tvDialog{title, lines})
	k, ok := t.s.menuKey()
	t.show(nil, nil)
	return k, ok
}

// runTV is the Turbo Vision style display: the values each interval,
// and the keys at any time.
func (s *Session) runTV(charset string) {
	t := &TV{s: s, term: &Terminal{charset: charset, row: -1},
		msg: "Ready. Push a hot key."}
	t.show(s.ctl.Stats(), nil)
	tick := time.NewTicker(s.interval)
	defer tick.Stop()
	lastKey := time.Now()
	for {
		select {
		case k, ok := <-s.keys:
			if !ok {
				return
			}
			lastKey = time.Now()
			if k >= 'a' && k <= 'z' {
				k -= 'a' - 'A'
			}
			if t.key(k) {
				return
			}
		case <-tick.C:
			if time.Since(lastKey) > s.idle {
				t.msg = "No key for a long time. Goodbye."
				t.show(nil, nil)
				return
			}
			t.show(s.ctl.Stats(), nil)
		}
	}
}

// key does the command of key k. It returns true when the call is to
// end.
func (t *TV) key(k byte) bool {
	s := t.s
	switch k {
	case 'R':
		t.msg = okText("Retrain", s.ctl.Command("RETRAIN"))
	case 'N':
		t.msg = okText("Renegotiation", s.ctl.Command("RENEG"))
	case 'P':
		var lines []string
		for i := 0; i < len(rateCaps); i += 4 {
			var l []string
			for j := i; j < i+4 && j < len(rateCaps); j++ {
				l = append(l, fmt.Sprintf("~%c~ %-6d", 'A'+j,
					rateCaps[j]))
			}
			lines = append(lines, strings.Join(l, " "))
		}
		lines = append(lines, "", "Esc: no change")
		b, ok := t.ask("Highest rate (bit/s)", lines)
		if !ok {
			return true
		}
		i := int(b - 'A')
		if i < 0 || i >= len(rateCaps) {
			t.msg = "No change."
			break
		}
		r := rateCaps[i]
		t.msg = fmt.Sprintf("Highest rate %d: %s", r, okText(
			"renegotiation", s.ctl.Command(fmt.Sprintf("RATE=%d,%d",
				r, r))))
	case 'Z':
		var lines []string
		for i, l := range noiseLevels {
			if l != "off" {
				l += " dBm0"
			}
			lines = append(lines, fmt.Sprintf("~%c~ %s", 'A'+i, l))
		}
		b, ok := t.ask("Noise level", lines)
		if !ok {
			return true
		}
		level, ok := noiseLevel(b)
		if !ok {
			t.msg = "No change."
			break
		}
		d, ok := t.ask("Noise to", []string{"~1~ Both directions",
			"~2~ Your modem", "~3~ D-Modem"})
		if !ok {
			return true
		}
		t.msg = s.setNoise(level, d)
	case 'M':
		lines := []string{"For your next call only:", ""}
		for _, m := range nextModulations {
			lines = append(lines, fmt.Sprintf("~%c~ %s", m.Key, m.Name))
		}
		b, ok := t.ask("Modulation", lines)
		if !ok {
			return true
		}
		for _, m := range nextModulations {
			if m.Key != b {
				continue
			}
			if err := saveNext(s.env, m); err != nil {
				t.msg = "Not saved: " + err.Error()
				t.show(nil, nil)
				return false
			}
			t.msg = "Saved: " + m.Name + ". Hang up and call again."
			t.show(nil, nil)
			return true
		}
		t.msg = "No change."
	case 'T':
		s.say("\x1b[0m\x1b[2J\x1b[H")
		t.msg = s.downstream()
		t.term.invalidate()
	case 'U':
		s.say("\x1b[0m\x1b[2J\x1b[HSend data now. The test ends after " +
			"3 s with no data.\r\n")
		t.msg = s.upstream()
		t.term.invalidate()
	case 'L', 12:
		t.term.invalidate()
	case 'Q':
		t.msg = "Goodbye."
		t.show(nil, nil)
		s.say("\x1b[0m\r\n")
		return true
	default:
		return false
	}
	t.show(s.ctl.Stats(), nil)
	return false
}
