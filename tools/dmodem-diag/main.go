// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

// Command dmodem-diag is the debug line of D-Modem (docs/debug-line.md).
//
// A caller's modem connects to D-Modem, and D-Modem runs this program on
// the call (an exec profile). The program shows the statistics of the
// connection while the call goes on: the modulation, the rates, the
// signal-to-noise ratio, the levels, the echoes, the retrains, the
// symbols and the errors of the link. It gets them from the STATS
// command of the control channel (descriptor 3). Only the diagnostic
// engines have this command: app_dmodem_diag.so (DModemDiag()) and
// dmodem-ari-diag.
//
// It has three screens:
//
//	-mode tv     a Turbo Vision style display: windows, a menu bar,
//	             dialogs and colours. It sends only the cells that change.
//	-mode full   a plain full-screen ANSI display. It changes only the
//	             values that change, so that it can operate at 2400 bit/s.
//	-mode slow   plain text lines, sent only when the caller asks. It is
//	             for 300 and 1200 bit/s, and for terminals with no ANSI.
//	-mode auto   tv at 9600 bit/s and up, full at 2400, else slow (the
//	             default).
//
// The other use of the program is the spoken report of the last call
// (-speak). It reads a record that the dialplan saved (refer to
// docs/debug-line.md), and makes a WAV file that tells the caller what
// occurred.
//
// Options:
//
//	-mode M       tv, full, slow or auto
//	-charset C    the box characters of tv: cp437 (the default), utf8 or
//	              ascii
//	-interval S   seconds between two updates of the full screen (0: from
//	              the rate)
//	-idle S       seconds with no key before the call ends (default 900)
//	-log FILE     add the last STATS line of each call to FILE
//	-speak REC    make the spoken report of the record REC
//	-text         with -speak: write the report as text, not as a WAV
//	-out FILE     with -speak: the WAV file to write
//	-tts CMD      with -speak: the text-to-speech command (default
//	              "flite -t {text} -o {out}")
package main

import (
	"bufio"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

// Control is the control channel to the modem (DMODEM_CONTROL).
type Control struct {
	mu sync.Mutex
	w  io.Writer
	r  *bufio.Reader
}

// OpenControl opens the control channel that DMODEM_CONTROL names. It
// returns nil when the program has no control channel.
func OpenControl() *Control {
	fd := os.Getenv("DMODEM_CONTROL")
	if fd == "" {
		return nil
	}
	var n uintptr
	if _, err := fmt.Sscanf(fd, "%d", &n); err != nil {
		return nil
	}
	f := os.NewFile(n, "control")
	if f == nil {
		return nil
	}
	return &Control{w: f, r: bufio.NewReader(f)}
}

// Ask sends one command line and returns the line of the answer,
// without its line break.
func (c *Control) Ask(cmd string) (string, error) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if _, err := io.WriteString(c.w, cmd+"\n"); err != nil {
		return "", err
	}
	line, err := c.r.ReadString('\n')
	return strings.TrimRight(line, "\r\n"), err
}

// Stats asks for the statistics of the call. It returns nil when the
// modem does not know the STATS command (not a diagnostic engine).
func (c *Control) Stats() Stats {
	if c == nil {
		return nil
	}
	line, err := c.Ask("STATS")
	if err != nil || !strings.HasPrefix(line, "STATS") {
		return nil
	}
	return ParseStats(strings.TrimPrefix(line, "STATS"))
}

// Command sends a command (RETRAIN, RENEG) and tells if the modem
// answered OK.
func (c *Control) Command(cmd string) bool {
	if c == nil {
		return false
	}
	line, err := c.Ask(cmd)
	return err == nil && line == "OK"
}

// Session is one call on the debug line: the caller's terminal, the
// control channel and the settings.
type Session struct {
	out      io.Writer
	keys     <-chan byte
	ctl      *Control
	env      map[string]string
	idle     time.Duration
	interval time.Duration
	last     Stats
}

// readKeys copies the caller's bytes from r into a channel, and closes
// the channel when r ends (the caller hung up).
func readKeys(r io.Reader) <-chan byte {
	ch := make(chan byte, 256)
	go func() {
		buf := make([]byte, 256)
		for {
			n, err := r.Read(buf)
			for _, b := range buf[:n] {
				ch <- b
			}
			if err != nil {
				close(ch)
				return
			}
		}
	}()
	return ch
}

// callEnv returns the details of the call that D-Modem gives in the
// environment (DMODEM_*), without the prefix.
func callEnv() map[string]string {
	m := map[string]string{}
	for _, kv := range os.Environ() {
		k, v, _ := strings.Cut(kv, "=")
		if strings.HasPrefix(k, "DMODEM_") {
			m[strings.TrimPrefix(k, "DMODEM_")] = v
		}
	}
	return m
}

// rxRate returns the receive rate of the call from DMODEM_RATE
// ("tx/rx"), or 0.
func rxRate(env map[string]string) int {
	var tx, rx int
	if _, err := fmt.Sscanf(env["RATE"], "%d/%d", &tx, &rx); err != nil {
		return 0
	}
	if rx < tx {
		return rx
	}
	return tx
}

// pickMode returns the screen for the call: the -mode flag, or for
// "auto" the Turbo Vision style one at 9600 bit/s and up, the plain full
// screen at 2400 and up, else the slow screen.
func pickMode(mode string, env map[string]string) string {
	if mode != "auto" {
		return mode
	}
	switch r := rxRate(env); {
	case r >= 9600:
		return "tv"
	case r >= 2400:
		return "full"
	}
	return "slow"
}

// pickInterval returns the time between two updates of the full
// screen: the -interval flag, else 1 s at 9600 bit/s and up, 2 s at
// 4800 and 3 s below.
func pickInterval(sec float64, env map[string]string) time.Duration {
	if sec > 0 {
		return time.Duration(sec * float64(time.Second))
	}
	switch r := rxRate(env); {
	case r >= 9600:
		return time.Second
	case r >= 4800:
		return 2 * time.Second
	default:
		return 3 * time.Second
	}
}

// writeLog adds the last statistics of the call to the file path, one
// line for each call.
func writeLog(path string, env map[string]string, s Stats) {
	if path == "" || s == nil {
		return
	}
	os.MkdirAll(filepath.Dir(path), 0o775)
	f, err := os.OpenFile(path, os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o644)
	if err != nil {
		return
	}
	defer f.Close()
	var b strings.Builder
	for _, k := range statsOrder(s) {
		fmt.Fprintf(&b, " %s=%s", k, s[k])
	}
	fmt.Fprintf(f, "%s callerid=%s peer=%s codec=%s%s\n",
		time.Now().Format(time.RFC3339), env["CALLERID"], env["PEER"],
		env["CODEC"], b.String())
}

// main parses the options and runs the debug line, or the spoken report
// with -speak.
func main() {
	mode := flag.String("mode", "auto", "tv, full, slow or auto")
	charset := flag.String("charset", "cp437", "cp437, utf8 or ascii")
	interval := flag.Float64("interval", 0, "seconds between updates")
	idle := flag.Float64("idle", 900, "seconds with no key before the end")
	logPath := flag.String("log", "", "file for one line for each call")
	speak := flag.String("speak", "", "the record to tell")
	text := flag.Bool("text", false, "with -speak: write text, not WAV")
	outPath := flag.String("out", "", "with -speak: the WAV file")
	tts := flag.String("tts", "flite -t {text} -o {out}",
		"with -speak: the text-to-speech command")
	flag.Parse()

	speakSet := false
	flag.Visit(func(f *flag.Flag) {
		if f.Name == "speak" {
			speakSet = true
		}
	})
	if speakSet || *text {
		os.Exit(speakMain(*speak, *text, *outPath, *tts))
	}
	env := callEnv()
	s := &Session{
		out:      os.Stdout,
		keys:     readKeys(os.Stdin),
		ctl:      OpenControl(),
		env:      env,
		idle:     time.Duration(*idle * float64(time.Second)),
		interval: pickInterval(*interval, env),
	}
	switch pickMode(*mode, env) {
	case "tv":
		s.runTV(*charset)
	case "full":
		s.runFull()
	default:
		s.runSlow()
	}
	if st := s.ctl.Stats(); st != nil {
		s.last = st
	}
	writeLog(*logPath, env, s.last)
}
