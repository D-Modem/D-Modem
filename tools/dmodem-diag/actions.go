// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"math/rand"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// Modulation is one choice of the "next call" menu: its key, its name
// and the AT command that the debug line adds for the next call.
type Modulation struct {
	Key  byte
	Name string
	Init string
}

// nextModulations are the modulations that the caller can choose for
// the next call. ",0" turns automode off, so that the modems use only
// that modulation.
var nextModulations = []Modulation{
	{'1', "V.92", "+MS=V92,0"},
	{'2', "V.90", "+MS=V90,0"},
	{'3', "V.34", "+MS=V34,0"},
	{'4', "V.32bis", "+MS=V32B,0"},
	{'5', "V.22bis", "+MS=V22B,0"},
	{'6', "V.22", "+MS=V22,0"},
	{'7', "V.23", "+MS=V23C,0"},
	{'8', "V.21", "+MS=V21,0"},
	{'9', "Bell 212A", "+MS=B212,0"},
	{'0', "Bell 103", "+MS=B103,0"},
}

// rateCaps are the highest rates that the caller can choose with the
// speed menu, in bit/s. The modem renegotiates to the highest rate that
// the modulation has at or below the cap.
var rateCaps = []int{2400, 4800, 9600, 14400, 19200, 24000, 28800, 33600,
	40000, 48000, 56000}

// noiseLevels are the noise levels of the noise menu, in dBm0. "off"
// is the first.
var noiseLevels = []string{"off", "-60", "-50", "-45", "-40", "-35", "-30",
	"-25", "-20"}

// noiseChoices returns the noise menu: "A off B -60 ...".
func noiseChoices() string {
	var b []string
	for i, l := range noiseLevels {
		b = append(b, fmt.Sprintf("%c %s", 'A'+i, l))
	}
	return strings.Join(b, " ")
}

// noiseLevel returns the level of menu key k, and false for a key that
// is not in the menu.
func noiseLevel(k byte) (string, bool) {
	i := int(k - 'A')
	if i < 0 || i >= len(noiseLevels) {
		return "", false
	}
	return noiseLevels[i], true
}

// setNoise sends the NOISE command for level in the direction of key d
// (1 both, 2 to the caller's modem, 3 to D-Modem). It keeps the level
// of the other direction. It returns a result line.
func (s *Session) setNoise(level string, d byte) string {
	rx, tx := "off", "off"
	if st := s.ctl.Stats(); st != nil && st.Has("noise") {
		rx, tx, _ = strings.Cut(st["noise"], "/")
	}
	switch d {
	case '1':
		rx, tx = level, level
	case '2':
		tx = level
	case '3':
		rx = level
	default:
		return "No change."
	}
	if !s.ctl.Command("NOISE=" + rx + "," + tx) {
		return "Noise: not possible (not a diagnostic engine)."
	}
	return fmt.Sprintf("Noise to your modem %s, to D-Modem %s (dBm0).", tx,
		rx)
}

// stateDir is the directory of the "next call" files. The dialplan reads
// them (docs/debug-line.md).
var stateDir = "/var/lib/dmodem-diag"

// callerKey returns the key of the caller for the "next call" file: the
// caller ID, or else the address of the caller (DMODEM_PEER without its
// port). Only letters, digits and + * # . - stay in it. It returns ""
// when the call has neither.
func callerKey(env map[string]string) string {
	k := env["CALLERID"]
	if k == "" || k == "unknown" {
		k = env["PEER"]
		if i := strings.LastIndexByte(k, ':'); i > 0 &&
			!strings.Contains(k, "]") {
			k = k[:i]
		}
	}
	var b strings.Builder
	for _, c := range k {
		if c >= '0' && c <= '9' || c >= 'a' && c <= 'z' ||
			c >= 'A' && c <= 'Z' || strings.ContainsRune("+*#.-", c) {
			b.WriteRune(c)
		}
	}
	return b.String()
}

// saveNext writes the AT command of modulation m for the next call of
// the caller. It returns an error when the caller has no key or the
// file cannot be written.
func saveNext(env map[string]string, m Modulation) error {
	key := callerKey(env)
	if key == "" {
		return fmt.Errorf("no caller ID and no address")
	}
	dir := filepath.Join(stateDir, "next")
	if err := os.MkdirAll(dir, 0o775); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(dir, key), []byte(m.Init), 0o664)
}

// testPattern returns n bytes of printable text in lines of 64
// characters. The text is random, so that the data compression cannot
// make it smaller.
func testPattern(n int) []byte {
	const chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz" +
		"0123456789!$%&()*+-./:;<=>?@[]^_{|}~"
	r := rand.New(rand.NewSource(time.Now().UnixNano()))
	b := make([]byte, 0, n)
	for len(b) < n {
		if len(b)%66 == 64 {
			b = append(b, '\r', '\n')
			continue
		}
		b = append(b, chars[r.Intn(len(chars))])
	}
	return b[:n]
}

// testSize returns the size of the downstream test for a receive rate
// of rate bit/s: about 8 seconds of data, from 256 to 65536 bytes.
func testSize(rate int) int {
	n := rate / 10 * 8
	if n < 256 {
		n = 256
	}
	if n > 65536 {
		n = 65536
	}
	return n
}

// downstream sends the test pattern to the caller, then waits until the
// modem has sent all of it (STATS pending=0). It returns a result line.
func (s *Session) downstream() string {
	data := testPattern(testSize(rxRate(s.env)))
	start := time.Now()
	if _, err := s.out.Write(data); err != nil {
		return "Downstream test: the call ended."
	}
	for time.Since(start) < 120*time.Second {
		st := s.ctl.Stats()
		if st == nil || st.Get("pending", "0") == "0" {
			break
		}
		time.Sleep(100 * time.Millisecond)
	}
	return rateLine("Downstream", len(data), time.Since(start))
}

// upstream counts the caller's bytes until there are none for 3
// seconds. It returns a result line.
func (s *Session) upstream() string {
	var n int
	var first, last time.Time
	timeout := 60 * time.Second
	for {
		select {
		case _, ok := <-s.keys:
			if !ok {
				return "Upstream test: the call ended."
			}
			if n == 0 {
				first = time.Now()
			}
			n++
			last = time.Now()
			timeout = 3 * time.Second
			continue
		case <-time.After(timeout):
		}
		break
	}
	if n == 0 {
		return "Upstream test: no data came."
	}
	return rateLine("Upstream", n, last.Sub(first))
}

// rateLine returns a result of a throughput test: the bytes, the time,
// and the rate in characters a second and in bits a second (10 bits for
// each character, as on an asynchronous line).
func rateLine(what string, n int, d time.Duration) string {
	sec := d.Seconds()
	if sec < 0.001 {
		sec = 0.001
	}
	cps := float64(n) / sec
	return fmt.Sprintf("%s: %d bytes in %.1f s = %.0f cps (%.1f kbit/s)",
		what, n, sec, cps, cps*10/1000)
}
