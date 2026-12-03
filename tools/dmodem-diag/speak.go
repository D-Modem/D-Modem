// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"time"
)

// spokenNames are the names of the pumps as the voice says them.
var spokenNames = map[string]string{
	"V92": "V 92", "V90": "V 90", "V91": "V 91", "V34": "V 34",
	"V32bis": "V 32 biss", "V32": "V 32", "V32terbo": "V 32 terbo",
	"V22bis": "V 22 biss", "V22": "V 22", "V23": "V 23", "V21": "V 21",
	"Bell103": "Bell 103", "Bell212A": "Bell 212 A", "K56Flex": "K 56 flex",
	"X2": "X 2", "V17": "V 17", "V29": "V 29", "V27ter": "V 27 ter",
	"V8": "V 8", "HST": "H S T", "PEP": "pep", "VFC": "V fast class",
	"LAPM": "V 42 L A P M", "MNP": "M N P", "V42bis": "V 42 biss",
	"V44": "V 44", "MNP5": "M N P 5",
}

// number returns v rounded, as the voice says it: "minus 16" for -16.
func number(v float64) string {
	n := int64(v + 0.5)
	if v < 0 {
		n = int64(v - 0.5)
	}
	if n < 0 {
		return fmt.Sprintf("minus %d", -n)
	}
	return fmt.Sprint(n)
}

// spoken returns the name of a pump as the voice says it.
func spoken(name string) string {
	if s, ok := spokenNames[name]; ok {
		return s
	}
	return name
}

// spokenList returns names joined with commas and "and".
func spokenList(names []string) string {
	var s []string
	for _, n := range names {
		s = append(s, spoken(n))
	}
	switch len(s) {
	case 0:
		return "no modulation"
	case 1:
		return s[0]
	}
	return strings.Join(s[:len(s)-1], ", ") + " and " + s[len(s)-1]
}

// plural returns "1 retrain" or "2 retrains".
func plural(n int64, word string) string {
	if n == 1 {
		return "1 " + word
	}
	return fmt.Sprintf("%d %ss", n, word)
}

// statusText returns what a DMODEMSTATUS value means, for the report.
var statusText = map[string]string{
	"NOCARRIER": "the modems did not connect",
	"REMOTE":    "your modem hung up",
	"LOCAL":     "the server ended the session",
	"HANGUP":    "the telephone call ended",
	"FAX":       "a fax machine called",
	"ERROR":     "the system had an error",
}

// Report returns the spoken report of a record that the dialplan saved:
// "<time> <DMODEMSTATUS> <DMODEMSTATS items>" (docs/debug-line.md). now
// is the time to count the age of the record from.
func Report(record string, now time.Time) string {
	f := strings.Fields(record)
	if len(f) < 2 {
		return "There is no modem call on record for your line."
	}
	var b strings.Builder
	sentence := func(format string, a ...any) {
		b.WriteString(fmt.Sprintf(format, a...))
		b.WriteString(" ")
	}
	if t, err := strconv.ParseInt(f[0], 10, 64); err == nil {
		age := now.Sub(time.Unix(t, 0))
		switch m := int(age.Minutes()); {
		case m < 1:
			sentence("Your last modem call was less than a minute ago.")
		case m < 120:
			sentence("Your last modem call was %s ago.",
				plural(int64(m), "minute"))
		default:
			sentence("Your last modem call was %s ago.",
				plural(int64(age.Hours()), "hour"))
		}
	}
	status := f[1]
	st := ParseStats(strings.Join(f[2:], " "))
	tried := st.Tried()
	if st.Has("modulation") {
		tx, rx, _ := st.Pair("rate")
		sentence("It connected with %s, at %.0f bits per second to your "+
			"modem and %.0f bits per second from your modem.",
			spoken(st["modulation"]), tx, rx)
		if v, ok := st.Float("online"); ok {
			sentence("It stayed connected for %s.",
				plural(int64(v+0.5), "second"))
		}
		if t, ok := statusText[status]; ok {
			sentence("It ended because %s.", t)
		}
		if p := st["protocol"]; p != "" && p != "NONE" {
			sentence("Error correction was %s.", spoken(p))
		} else {
			sentence("There was no error correction.")
		}
		if v, ok := st.Float("snr"); ok {
			sentence("The signal to noise ratio was %.0f decibels.", v)
			if v < 28 {
				sentence("That is low. The line is noisy.")
			}
		}
		if v, ok := st.Float("rxlevel"); ok {
			sentence("The received level was %s d B m zero.", number(v))
		}
		if v, ok := st.Float("rtd"); ok {
			sentence("The round trip delay was %.0f milliseconds.", v)
		}
		l, r, _ := st.Pair("retrains")
		nl, nr, _ := st.Pair("renegs")
		sentence("The modems did %s and %s.",
			plural(int64(l+r), "retrain"),
			plural(int64(nl+nr), "rate renegotiation"))
		if st.Has("rxerrors") {
			sentence("The link received %s with errors, and sent "+
				"%s again.", plural(st.Int("rxerrors"), "frame"),
				plural(st.Int("resent"), "frame"))
		}
		if v, ok := st.Float("digitalloss"); ok && v > 0.5 {
			sentence("The network has %.0f decibels of digital loss.", v)
		}
		if st.Has("robbedbits") && st.Int("robbedbits") != 0 {
			sentence("The network robs bits. This makes PCM rates lower.")
		}
		if len(tried) > 1 {
			sentence("Before it connected, the modem tried %s.",
				spokenList(tried))
		}
		return strings.TrimSpace(b.String())
	}
	if status == "FAX" {
		sentence("A fax machine called, not a modem.")
		return strings.TrimSpace(b.String())
	}
	sentence("It did not connect.")
	if v, ok := st.Float("elapsed"); ok {
		sentence("The modem tried for %s.", plural(int64(v+0.5), "second"))
	}
	if len(tried) > 0 {
		sentence("It tried %s.", spokenList(tried))
	}
	peak, ok := st.Float("trainpeak")
	switch {
	case ok && peak < -55:
		sentence("No signal came from your modem. Make sure that " +
			"your modem dials and that the line has audio.")
	case st["v8"] == "cm+jm" || st["v8"] == "cm":
		sentence("The modems agreed on a modulation, but the training " +
			"failed. Try a lower speed or a different modulation.")
	case ok:
		sentence("A signal came from your modem at %s d B m zero, but "+
			"the modems did not agree. Try a different modulation.",
			number(peak))
	}
	return strings.TrimSpace(b.String())
}

// speakMain makes the spoken report of record: the text on the standard
// output (text), or a WAV file at 8000 Hz from the command tts. It
// returns the exit status.
func speakMain(record string, text bool, out, tts string) int {
	words := Report(record, time.Now())
	if text {
		fmt.Println(words)
		return 0
	}
	if out == "" {
		fmt.Fprintln(os.Stderr, "dmodem-diag: -speak needs -out FILE")
		return 2
	}
	raw := out + ".tts.wav"
	var args []string
	for _, a := range strings.Fields(tts) {
		a = strings.ReplaceAll(a, "{text}", words)
		a = strings.ReplaceAll(a, "{out}", raw)
		args = append(args, a)
	}
	if len(args) == 0 {
		fmt.Fprintln(os.Stderr, "dmodem-diag: no -tts command")
		return 2
	}
	cmd := exec.Command(args[0], args[1:]...)
	cmd.Stderr = os.Stderr
	if err := cmd.Run(); err != nil {
		fmt.Fprintf(os.Stderr, "dmodem-diag: %s: %v\n", args[0], err)
		return 1
	}
	defer os.Remove(raw)
	if err := ResampleWAV(raw, out, 8000); err != nil {
		fmt.Fprintf(os.Stderr, "dmodem-diag: %v\n", err)
		return 1
	}
	return 0
}
