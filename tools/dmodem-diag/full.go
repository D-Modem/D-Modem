// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"math"
	"strings"
	"time"
)

// field is one value on the full screen: its row and column (from 1)
// and its width.
type field struct {
	row, col, width int
}

// fullLabels are the fixed texts of the full screen, by row and column.
var fullLabels = []struct {
	row, col int
	text     string
}{
	{1, 2, "D-Modem debug line"},
	{3, 2, "CONNECTION"}, {3, 42, "LINE"},
	{4, 2, "Modulation"}, {4, 42, "SNR"},
	{5, 2, "Protocol"}, {5, 42, "NMSE"},
	{6, 2, "Compression"}, {6, 42, "Rx level"},
	{7, 2, "Rate tx/rx"}, {7, 42, "Tx level"},
	{8, 2, "At connect"}, {8, 42, "Round trip"},
	{9, 2, "Symbol rate"}, {9, 42, "Near echo"},
	{10, 2, "Carrier Hz"}, {10, 42, "Far echo"},
	{11, 2, "Online"}, {11, 42, "Freq offset"},
	{12, 2, "Noise to/from"}, {12, 42, "Timing off."},
	{13, 2, "V.8"}, {13, 42, "PCM"},
	{14, 2, "EVENTS"}, {14, 42, "Robbed bits"},
	{15, 2, "Retrains l/r"}, {15, 42, "LINK"},
	{16, 2, "Renegs l/r"}, {16, 42, "Frames tx/rx"},
	{17, 2, "Carrier lost"}, {17, 42, "Resent"},
	{18, 2, "Symbols rx"}, {18, 42, "Rx bad"},
	{19, 2, "Chars tx/rx"}, {19, 42, "Timeouts/NAK"},
	{20, 2, "Tried"}, {20, 42, "Rx lost"},
	{22, 2, "R retrain N reneg P speed M modulation Z noise T/U test " +
		"L redraw Q quit"},
}

// fullFields are the values of the full screen.
var fullFields = map[string]field{
	"clock":      {1, 61, 19},
	"caller":     {2, 2, 78},
	"modulation": {4, 16, 24}, "snr": {4, 56, 24},
	"protocol": {5, 16, 24}, "nmse": {5, 56, 24},
	"compression": {6, 16, 24}, "rxlevel": {6, 56, 24},
	"rate": {7, 16, 24}, "txlevel": {7, 56, 24},
	"rate0": {8, 16, 24}, "rtd": {8, 56, 24},
	"symrate": {9, 16, 24}, "nearecho": {9, 56, 24},
	"carrier": {10, 16, 24}, "farecho": {10, 56, 24},
	"online": {11, 16, 24}, "freqoffset": {11, 56, 24},
	"noise": {12, 16, 24}, "timingoffset": {12, 56, 24},
	"v8": {13, 16, 24}, "pcm": {13, 56, 24},
	"robbedbits": {14, 56, 24},
	"retrains":   {15, 16, 24},
	"renegs":     {16, 16, 24}, "frames": {16, 56, 24},
	"carrierloss": {17, 16, 24}, "resent": {17, 56, 24},
	"symbols": {18, 16, 24}, "rxerrors": {18, 56, 24},
	"chars": {19, 16, 24}, "timeouts": {19, 56, 24},
	"tried": {20, 16, 24}, "rxlost": {20, 56, 24},
	"status": {23, 2, 78},
}

// Screen keeps what the caller's terminal shows now, so that an update
// sends only the values that changed.
type Screen struct {
	s     *Session
	shown map[string]string
}

// now is the clock of the screens (the tests set it).
var now = time.Now

// callerLine returns the caller ID information of the call on one
// line: the number, the name, the address, the number dialled and the
// codec. The parts that the call does not have are not in it.
func callerLine(env map[string]string) string {
	who := env["CALLERID"]
	if who == "" {
		who = "unknown"
	}
	line := "Caller " + who
	if n := env["CALLERNAME"]; n != "" && n != who {
		line += " \"" + n + "\""
	}
	if p := env["PEER"]; p != "" {
		line += " from " + p
	}
	if d := env["DIALED"]; d != "" {
		line += " to " + d
	}
	if c := env["CODEC"]; c != "" {
		line += ", codec " + c
	}
	return line
}

// at returns the ANSI sequence that moves the cursor to row and col.
func at(row, col int) string {
	return fmt.Sprintf("\x1b[%d;%dH", row, col)
}

// rule returns a line of 78 dashes at row.
func rule(row int) string {
	return at(row, 2) + strings.Repeat("-", 78)
}

// draw clears the terminal and draws the fixed texts. The values are
// drawn again at the next update.
func (sc *Screen) draw() {
	var b strings.Builder
	b.WriteString("\x1b[0m\x1b[2J")
	b.WriteString(rule(21))
	for _, l := range fullLabels {
		b.WriteString(at(l.row, l.col) + l.text)
	}
	sc.s.say("%s", b.String())
	sc.shown = map[string]string{}
}

// set shows value in the field name when it is not on the screen yet.
// The value is cut or padded to the width of the field.
func (sc *Screen) set(b *strings.Builder, name, value string) {
	f, ok := fullFields[name]
	if !ok {
		return
	}
	if len(value) > f.width {
		value = value[:f.width]
	}
	value += strings.Repeat(" ", f.width-len(value))
	if sc.shown[name] == value {
		return
	}
	sc.shown[name] = value
	b.WriteString(at(f.row, f.col) + value)
}

// snrBar returns the SNR with a bar of 12 characters, full at 45 dB.
func snrBar(snr float64) string {
	n := int(math.Round(snr / 45 * 12))
	if n < 0 {
		n = 0
	}
	if n > 12 {
		n = 12
	}
	return fmt.Sprintf("%.1f dB [%s%s]", snr, strings.Repeat("#", n),
		strings.Repeat(".", 12-n))
}

// fullValues returns the value of each field of the full screen for the
// statistics st.
func fullValues(st Stats, env map[string]string) map[string]string {
	v := map[string]string{}
	u := func(name, unit string) string {
		if x := st[name]; x != "" {
			return x + unit
		}
		return "-"
	}
	v["clock"] = now().Format("2006-01-02 15:04:05")
	v["caller"] = callerLine(env)
	if st == nil {
		v["status"] = "No live statistics: use DModemDiag() or " +
			"dmodem-ari-diag."
		return v
	}
	for _, k := range []string{"modulation", "protocol", "compression",
		"v8", "retrains", "renegs", "carrierloss", "symbols", "chars",
		"frames", "resent", "rxerrors", "rxlost", "nmse"} {
		v[k] = st.Get(k, "-")
	}
	v["rate"] = u("rate", " bit/s")
	v["rate0"] = u("rate0", " bit/s")
	v["symrate"] = u("symrate", " Bd")
	v["carrier"] = st.Get("carrier", "-")
	if x, ok := st.Float("online"); ok {
		v["online"] = duration(x)
	}
	if x, ok := st.Float("snr"); ok {
		v["snr"] = snrBar(x)
	} else {
		v["snr"] = "-"
	}
	v["rxlevel"] = u("rxlevel", " dBm0")
	v["txlevel"] = u("txlevel", " dBm0")
	v["rtd"] = u("rtd", " ms")
	v["nearecho"] = u("nearecho", " dBm0")
	v["farecho"] = u("farecho", " dBm0")
	v["freqoffset"] = u("freqoffset", " Hz")
	v["timingoffset"] = u("timingoffset", " ppm")
	v["pcm"] = "-"
	if st.Has("law") {
		v["pcm"] = st["law"]
		if st.Has("digitalloss") {
			v["pcm"] += ", loss " + st["digitalloss"] + " dB"
		}
	}
	v["robbedbits"] = "-"
	if st.Has("robbedbits") {
		v["robbedbits"] = robbedBits(st.Int("robbedbits"))
	}
	v["timeouts"] = st.Get("timeouts", "-") + " / " + st.Get("naks", "-")
	v["tried"] = strings.Join(st.Tried(), " ")
	v["noise"] = "off"
	if st.Has("noise") {
		rx, tx, _ := strings.Cut(st["noise"], "/")
		v["noise"] = tx + " / " + rx + " dBm0"
	}
	return v
}

// update sends the values that changed since the last update, and the
// message msg on the status line ("" keeps the line as it is).
func (sc *Screen) update(st Stats, msg string) {
	var b strings.Builder
	vals := fullValues(st, sc.s.env)
	if msg != "" {
		vals["status"] = msg
	}
	for name := range fullFields {
		if x, ok := vals[name]; ok {
			sc.set(&b, name, x)
		}
	}
	// (the cursor waits on the status line)
	b.WriteString(at(23, 2))
	sc.s.say("%s", b.String())
}

// runFull is the full screen: the values each interval, and the keys
// at any time.
func (s *Session) runFull() {
	sc := &Screen{s: s}
	sc.draw()
	sc.update(s.ctl.Stats(), "Ready.")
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
			if s.fullKey(sc, k) {
				return
			}
		case <-tick.C:
			if time.Since(lastKey) > s.idle {
				sc.update(nil, "No key for a long time. Goodbye.")
				return
			}
			sc.update(s.ctl.Stats(), "")
		}
	}
}

// fullKey does the command of key k on the full screen. It returns true
// when the call is to end.
func (s *Session) fullKey(sc *Screen, k byte) bool {
	switch k {
	case 'R':
		sc.update(s.ctl.Stats(), okText("Retrain", s.ctl.Command("RETRAIN")))
	case 'N':
		sc.update(s.ctl.Stats(), okText("Renegotiation",
			s.ctl.Command("RENEG")))
	case 'P':
		var opts []string
		for i, r := range rateCaps {
			opts = append(opts, fmt.Sprintf("%c=%d", 'A'+i, r/100))
		}
		sc.update(nil, "Max x100: "+strings.Join(opts, " "))
		b, ok := s.menuKey()
		if !ok {
			return true
		}
		i := int(b - 'A')
		if i < 0 || i >= len(rateCaps) {
			sc.update(s.ctl.Stats(), "No change.")
			break
		}
		r := rateCaps[i]
		sc.update(s.ctl.Stats(), fmt.Sprintf("Highest rate %d: %s", r,
			okText("renegotiation", s.ctl.Command(
				fmt.Sprintf("RATE=%d,%d", r, r)))))
	case 'M':
		var opts []string
		for _, m := range nextModulations {
			opts = append(opts, fmt.Sprintf("%c=%s", m.Key,
				strings.ReplaceAll(m.Name, " ", "")))
		}
		sc.update(nil, "Next call: "+strings.Join(opts, " "))
		b, ok := s.menuKey()
		if !ok {
			return true
		}
		for _, m := range nextModulations {
			if m.Key != b {
				continue
			}
			if err := saveNext(s.env, m); err != nil {
				sc.update(s.ctl.Stats(), "Not saved: "+err.Error())
				return false
			}
			sc.update(nil, "Saved: "+m.Name+
				". Hang up and call again.")
			return true
		}
		sc.update(s.ctl.Stats(), "No change.")
	case 'Z':
		sc.update(nil, "Noise dBm0: "+noiseChoices())
		b, ok := s.menuKey()
		if !ok {
			return true
		}
		level, ok := noiseLevel(b)
		if !ok {
			sc.update(s.ctl.Stats(), "No change.")
			break
		}
		sc.update(nil, "To: 1=both 2=your modem 3=D-Modem")
		d, ok := s.menuKey()
		if !ok {
			return true
		}
		sc.update(s.ctl.Stats(), s.setNoise(level, d))
	case 'T':
		s.say("\x1b[2J\x1b[H")
		res := s.downstream()
		sc.draw()
		sc.update(s.ctl.Stats(), res)
	case 'U':
		s.say("\x1b[2J\x1b[HSend data now. The test ends after 3 s " +
			"with no data.\r\n")
		res := s.upstream()
		sc.draw()
		sc.update(s.ctl.Stats(), res)
	case 'L', 12:
		sc.draw()
		sc.update(s.ctl.Stats(), "")
	case 'Q':
		sc.update(nil, "Goodbye.")
		s.say("\r\n")
		return true
	}
	return false
}
