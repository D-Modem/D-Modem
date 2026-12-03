// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"strings"
)

// duration formats seconds as h:mm:ss.
func duration(sec float64) string {
	t := int(sec + 0.5)
	return fmt.Sprintf("%d:%02d:%02d", t/3600, t/60%60, t%60)
}

// summaryLine returns the statistics as one short line (at most about
// 70 characters), for the slow screen and its watch.
func summaryLine(s Stats) string {
	if s == nil {
		return "No statistics: this modem is not a diagnostic build."
	}
	if s["state"] == "training" {
		return fmt.Sprintf("Training %ss, tried %s", s.Get("elapsed", "0"),
			strings.Join(s.Tried(), " "))
	}
	var b strings.Builder
	fmt.Fprintf(&b, "%s %s", s.Get("modulation", "?"), s.Get("rate", "?"))
	if v := s["snr"]; v != "" {
		fmt.Fprintf(&b, " SNR %s", v)
	}
	if v := s["rtd"]; v != "" {
		fmt.Fprintf(&b, " RTD %s", v)
	}
	fmt.Fprintf(&b, " RT %s RN %s", s.Get("retrains", "0/0"),
		s.Get("renegs", "0/0"))
	if s.Has("rxerrors") {
		fmt.Fprintf(&b, " ERR %s RES %s", s["rxerrors"], s["resent"])
	}
	if v, ok := s.Float("online"); ok {
		fmt.Fprintf(&b, " UP %s", duration(v))
	}
	return b.String()
}

// detailRow is one label and its value in the details list.
type detailRow struct{ label, value string }

// details returns the statistics as labelled rows, with units, for the
// slow screen's details. The rows that s does not have are not there.
func details(s Stats, env map[string]string) []detailRow {
	var rows []detailRow
	add := func(label, value string) {
		if value != "" {
			rows = append(rows, detailRow{label, value})
		}
	}
	unit := func(name, u string) string {
		if v := s[name]; v != "" {
			return v + u
		}
		return ""
	}
	add("Time", now().Format("2006-01-02 15:04:05"))
	add("Caller ID", env["CALLERID"])
	add("Caller name", env["CALLERNAME"])
	add("Caller address", env["PEER"])
	add("Dialled", env["DIALED"])
	add("Codec", env["CODEC"])
	add("State", s["state"])
	add("Pumps tried", strings.Join(s.Tried(), " "))
	add("V.8", s["v8"])
	add("Modulation", s["modulation"])
	add("Protocol", s["protocol"])
	add("Compression", s["compression"])
	add("Rate tx/rx", unit("rate", " bit/s"))
	add("Rate at connect", unit("rate0", " bit/s"))
	add("Symbol rate", unit("symrate", " Bd"))
	add("Carrier", unit("carrier", " Hz"))
	add("Symbols received", s["symbols"])
	add("SNR", unit("snr", " dB"))
	add("NMSE", s["nmse"])
	add("Receive level", unit("rxlevel", " dBm0"))
	add("Transmit level", unit("txlevel", " dBm0"))
	add("Training peak", unit("trainpeak", " dBm0"))
	add("Round trip delay", unit("rtd", " ms"))
	add("Near echo", unit("nearecho", " dBm0"))
	add("Far echo", unit("farecho", " dBm0"))
	add("Frequency offset", unit("freqoffset", " Hz"))
	add("Timing offset", unit("timingoffset", " ppm"))
	add("PCM law", s["law"])
	add("Digital loss", unit("digitalloss", " dB"))
	if s.Has("robbedbits") {
		add("Robbed bit frames", robbedBits(s.Int("robbedbits")))
	}
	if s.Has("noise") {
		rx, tx, _ := strings.Cut(s["noise"], "/")
		add("Noise to your modem", tx+" dBm0")
		add("Noise to D-Modem", rx+" dBm0")
	}
	add("Retrains loc/rem", s["retrains"])
	add("Renegs loc/rem", s["renegs"])
	add("Carrier losses", s["carrierloss"])
	add("Chars tx/rx", s["chars"])
	add("Frames tx/rx", s["frames"])
	add("Frames resent", s["resent"])
	add("Frames rx bad", s["rxerrors"])
	add("Timeouts", s["timeouts"])
	add("NAKs", s["naks"])
	if v, ok := s.Float("online"); ok {
		add("Online", duration(v))
	}
	add("Ended by", s["cause"])
	return rows
}

// robbedBits returns the frames with a robbed bit (bit 0: the first of
// 6) as "1,4", or "none".
func robbedBits(mask int64) string {
	var f []string
	for i := 0; i < 6; i++ {
		if mask&(1<<i) != 0 {
			f = append(f, fmt.Sprint(i+1))
		}
	}
	if len(f) == 0 {
		return "none"
	}
	return strings.Join(f, ",")
}
