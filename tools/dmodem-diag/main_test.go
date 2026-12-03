// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"bufio"
	"bytes"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

const onlineLine = "STATS state=online role=answerer elapsed=13.4 " +
	"tried=V92,V34 trainpeak=-8.4 v8=cm+jm modulation=V34 protocol=LAPM " +
	"compression=V42bis online=65.2 pending=0 rate=33600/31200 " +
	"rate0=33600/33600 symrate=3429/3429 carrier=1959/1959 symbols=2057 " +
	"snr=37.3 nmse=0.0327 rxlevel=-15.1 txlevel=-15.1 rtd=18 " +
	"retrains=1/0 renegs=0/2 carrierloss=0 chars=10/20 frames=2/3 " +
	"resent=1 rxerrors=4 timeouts=0 naks=0 rxlost=0"

// fakeModem answers the commands of a Control like the bridge does: a
// STATS line, OK for RETRAIN, RENEG, RATE= and NOISE=, else ERROR. It
// records the commands.
type fakeModem struct {
	mu   sync.Mutex
	cmds []string
}

// control returns a Control that talks to the fake modem.
func (f *fakeModem) control() *Control {
	toModem, fromProg := io.Pipe()
	toProg, fromModem := io.Pipe()
	go func() {
		r := bufio.NewReader(toModem)
		for {
			line, err := r.ReadString('\n')
			if err != nil {
				return
			}
			line = strings.TrimSpace(line)
			f.mu.Lock()
			f.cmds = append(f.cmds, line)
			f.mu.Unlock()
			switch {
			case line == "STATS":
				io.WriteString(fromModem, onlineLine+"\n")
			case line == "RETRAIN", line == "RENEG",
				strings.HasPrefix(line, "RATE="),
				strings.HasPrefix(line, "NOISE="):
				io.WriteString(fromModem, "OK\n")
			default:
				io.WriteString(fromModem, "ERROR\n")
			}
		}
	}()
	return &Control{w: fromProg, r: bufio.NewReader(toProg)}
}

// sent returns the commands that the fake modem got.
func (f *fakeModem) sent() []string {
	f.mu.Lock()
	defer f.mu.Unlock()
	return append([]string(nil), f.cmds...)
}

// keysOf returns a key channel that gives the bytes of s, then closes.
func keysOf(s string) <-chan byte {
	ch := make(chan byte, len(s))
	for i := 0; i < len(s); i++ {
		ch <- s[i]
	}
	close(ch)
	return ch
}

// TestParseStats checks the split of a STATS line and the item readers.
func TestParseStats(t *testing.T) {
	s := ParseStats(onlineLine)
	if s["modulation"] != "V34" || !s.Has("snr") || s.Has("STATS") {
		t.Fatalf("parse: %v", s)
	}
	if tx, rx, ok := s.Pair("rate"); !ok || tx != 33600 || rx != 31200 {
		t.Errorf("rate: %v %v %v", tx, rx, ok)
	}
	if v, ok := s.Float("snr"); !ok || v != 37.3 {
		t.Errorf("snr: %v", v)
	}
	if got := strings.Join(s.Tried(), " "); got != "V92 V34" {
		t.Errorf("tried: %q", got)
	}
	if order := statsOrder(s); order[0] != "state" {
		t.Errorf("order: %v", order)
	}
}

// TestSummaryLine checks the slow screen's line, which must stay short.
func TestSummaryLine(t *testing.T) {
	got := summaryLine(ParseStats(onlineLine))
	want := "V34 33600/31200 SNR 37.3 RTD 18 RT 1/0 RN 0/2 ERR 4 RES 1 " +
		"UP 0:01:05"
	if got != want {
		t.Errorf("got  %q\nwant %q", got, want)
	}
	if len(got) > 79 {
		t.Errorf("too long: %d", len(got))
	}
	if !strings.HasPrefix(summaryLine(nil), "No statistics") {
		t.Error("nil stats")
	}
}

// TestPickMode checks the choice of the screen and the interval by rate.
func TestPickMode(t *testing.T) {
	for _, c := range []struct {
		rate, mode string
		every      time.Duration
	}{
		{"300/300", "slow", 3 * time.Second},
		{"1200/1200", "slow", 3 * time.Second},
		{"2400/2400", "full", 3 * time.Second},
		{"4800/4800", "full", 2 * time.Second},
		{"9600/9600", "tv", time.Second},
		{"33600/31200", "tv", time.Second},
	} {
		env := map[string]string{"RATE": c.rate}
		if m := pickMode("auto", env); m != c.mode {
			t.Errorf("%s: mode %s", c.rate, m)
		}
		if d := pickInterval(0, env); d != c.every {
			t.Errorf("%s: interval %v", c.rate, d)
		}
	}
	if pickMode("full", map[string]string{"RATE": "300/300"}) != "full" {
		t.Error("-mode full")
	}
}

// TestCallerKey checks the key of the "next call" file.
func TestCallerKey(t *testing.T) {
	for _, c := range []struct{ id, peer, want string }{
		{"5551000", "", "5551000"},
		{"", "192.0.2.1:5060", "192.0.2.1"},
		{"unknown", "192.0.2.1", "192.0.2.1"},
		{"../../etc", "", "....etc"},
		{"", "", ""},
	} {
		got := callerKey(map[string]string{"CALLERID": c.id,
			"PEER": c.peer})
		if got != c.want {
			t.Errorf("%q %q: %q", c.id, c.peer, got)
		}
	}
}

// TestSlowSession runs the slow screen with the keys S, R, P B, Z E 1,
// M 3 and checks the output and the commands to the modem. M saves the
// next call's modulation and ends the call.
func TestSlowSession(t *testing.T) {
	dir := t.TempDir()
	stateDir = dir
	f := &fakeModem{}
	var out bytes.Buffer
	s := &Session{out: &out, keys: keysOf("sRpBzE1m3"), ctl: f.control(),
		env:  map[string]string{"CALLERID": "5551000"},
		idle: time.Second, interval: time.Second}
	s.runSlow()
	text := out.String()
	for _, want := range []string{"V34 33600/31200 SNR 37.3",
		"Retrain: started.", "Renegotiation: started.",
		"Noise to your modem -40, to D-Modem -40",
		"Saved: V.34. Hang up and call again."} {
		if !strings.Contains(text, want) {
			t.Errorf("no %q in:\n%s", want, text)
		}
	}
	cmds := strings.Join(f.sent(), "|")
	for _, want := range []string{"RETRAIN", "RATE=4800,4800",
		"NOISE=-40,-40"} {
		if !strings.Contains(cmds, want) {
			t.Errorf("no %s in %s", want, cmds)
		}
	}
	b, err := os.ReadFile(filepath.Join(dir, "next", "5551000"))
	if err != nil || string(b) != "+MS=V34,0" {
		t.Errorf("next call file: %q %v", b, err)
	}
}

// TestFullScreen checks that the full screen sends a value once, and
// not again when it does not change.
func TestFullScreen(t *testing.T) {
	var out bytes.Buffer
	now = func() time.Time { return time.Date(2026, 12, 3, 14, 30, 5, 0, time.UTC) }
	defer func() { now = time.Now }()
	s := &Session{out: &out, env: map[string]string{"CALLERID": "42",
		"CALLERNAME": "Sydney", "PEER": "192.0.2.1", "DIALED": "9920",
		"CODEC": "ulaw"}}
	sc := &Screen{s: s}
	sc.draw()
	st := ParseStats(onlineLine)
	sc.update(st, "Ready.")
	first := out.String()
	if !strings.Contains(first, `Caller 42 "Sydney" from 192.0.2.1 to 9920, codec ulaw`) ||
		!strings.Contains(first, "2026-12-03 14:30:05") ||
		!strings.Contains(first, "37.3 dB [##########..]") ||
		!strings.Contains(first, "33600/31200 bit/s") {
		t.Errorf("first update:\n%q", first)
	}
	out.Reset()
	sc.update(st, "")
	if strings.Contains(out.String(), "33600") {
		t.Errorf("second update sent the same values: %q", out.String())
	}
}

// TestReport checks the spoken report of a call that connected and of
// one that did not.
func TestReport(t *testing.T) {
	now := time.Unix(1_000_000, 0)
	ok := Report("999700 LOCAL "+strings.TrimPrefix(onlineLine, "STATS "),
		now)
	for _, want := range []string{"5 minutes ago", "V 34",
		"33600 bits per second to your modem", "37 decibels",
		"1 retrain", "4 frames with errors", "tried V 92 and V 34"} {
		if !strings.Contains(ok, want) {
			t.Errorf("no %q in %q", want, ok)
		}
	}
	fail := Report("1000000 NOCARRIER state=ended tried=V92,V34 "+
		"trainpeak=-90.0 elapsed=20", now)
	if !strings.Contains(fail, "did not connect") ||
		!strings.Contains(fail, "No signal came") {
		t.Errorf("failed call: %q", fail)
	}
	if !strings.Contains(Report("", now), "no modem call on record") {
		t.Error("empty record")
	}
}

// TestResample checks the WAV round trip and the rate change.
func TestResample(t *testing.T) {
	dir := t.TempDir()
	in := filepath.Join(dir, "in.wav")
	pcm := make([]int16, 16000)
	for i := range pcm {
		pcm[i] = 1000
	}
	if err := writeWAV(in, pcm, 16000); err != nil {
		t.Fatal(err)
	}
	out := filepath.Join(dir, "out.wav")
	if err := ResampleWAV(in, out, 8000); err != nil {
		t.Fatal(err)
	}
	got, rate, err := readWAV(out)
	if err != nil || rate != 8000 || len(got) != 8000 || got[100] != 1000 {
		t.Errorf("%d samples at %d (%v), sample %d", len(got), rate, err,
			got[100])
	}
}

// TestTerminalDiff checks that a second flush of the same screen sends
// nothing, and that one changed cell sends only a move, a colour and
// the character.
func TestTerminalDiff(t *testing.T) {
	s := &Session{env: map[string]string{"CALLERID": "42"}}
	term := &Terminal{charset: "cp437", row: -1}
	st := ParseStats(onlineLine)
	first := term.flush(s.tvCompose(st, "Ready.", nil))
	if !strings.Contains(first, "\xc9") || !strings.Contains(first,
		" Connection ") {
		t.Errorf("no CP437 frame or title in the first draw")
	}
	if again := term.flush(s.tvCompose(st, "Ready.", nil)); again != "" {
		t.Errorf("second flush sent %q", again)
	}
	st["rtd"] = "19"
	diff := term.flush(s.tvCompose(st, "Ready.", nil))
	if len(diff) > 40 || !strings.Contains(diff, "9") {
		t.Errorf("one value changed, sent %q", diff)
	}
	dlg := term.flush(s.tvCompose(st, "Ready.", &tvDialog{"Noise level",
		[]string{"~A~ off"}}))
	if !strings.Contains(dlg, "Noise level") {
		t.Errorf("no dialog: %q", dlg)
	}
	back := term.flush(s.tvCompose(st, "Ready.", nil))
	if back == "" || len(back) > len(dlg)+400 {
		t.Errorf("closing the dialog sent %d bytes", len(back))
	}
}
