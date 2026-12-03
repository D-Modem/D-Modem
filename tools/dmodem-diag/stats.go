// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"strconv"
	"strings"
)

// Stats is one STATS line or one DMODEMSTATS value: NAME=value items.
// The items are in docs/debug-line.md.
type Stats map[string]string

// ParseStats splits a line of NAME=value items, with spaces between
// them, into a Stats. It ignores a leading "STATS" word and items with
// no "=".
func ParseStats(line string) Stats {
	s := Stats{}
	for _, f := range strings.Fields(line) {
		k, v, ok := strings.Cut(f, "=")
		if !ok {
			continue
		}
		s[k] = v
	}
	return s
}

// Has tells if the item name is in s.
func (s Stats) Has(name string) bool {
	_, ok := s[name]
	return ok
}

// Get returns the value of item name, or def when s does not have it.
func (s Stats) Get(name, def string) string {
	if v, ok := s[name]; ok && v != "" {
		return v
	}
	return def
}

// Float returns item name as a number, and false when s does not have
// it or it is not a number.
func (s Stats) Float(name string) (float64, bool) {
	v, ok := s[name]
	if !ok {
		return 0, false
	}
	f, err := strconv.ParseFloat(v, 64)
	return f, err == nil
}

// Pair returns the two numbers of an item "a/b" (transmit/receive, or
// local/remote). Each is 0 when it is not a number.
func (s Stats) Pair(name string) (float64, float64, bool) {
	v, ok := s[name]
	if !ok {
		return 0, 0, false
	}
	a, b, _ := strings.Cut(v, "/")
	x, _ := strconv.ParseFloat(a, 64)
	y, _ := strconv.ParseFloat(b, 64)
	return x, y, true
}

// Int returns item name as an integer, or 0.
func (s Stats) Int(name string) int64 {
	n, _ := strconv.ParseInt(s[name], 10, 64)
	return n
}

// Tried returns the pumps that the call tried, in order.
func (s Stats) Tried() []string {
	v := s["tried"]
	if v == "" {
		return nil
	}
	return strings.Split(v, ",")
}

// knownOrder is the order of the items in docs/debug-line.md. A log
// line and the details list them in this order.
var knownOrder = []string{
	"state", "status", "role", "elapsed", "tried", "trainpeak", "cause",
	"fax", "noise", "v8", "modulation", "protocol", "compression", "online",
	"rate", "rate0", "symrate", "carrier", "symbols", "snr", "nmse",
	"rxlevel", "txlevel", "rtd", "nearecho", "farecho", "freqoffset",
	"timingoffset", "law", "digitalloss", "robbedbits", "retrains",
	"renegs", "carrierloss", "pending", "chars", "txlost", "frames",
	"resent", "rxerrors", "timeouts", "naks", "rxlost",
}

// statsOrder returns the names of the items of s: the known ones in
// their order, then the others.
func statsOrder(s Stats) []string {
	var keys []string
	seen := map[string]bool{}
	for _, k := range knownOrder {
		if s.Has(k) {
			keys = append(keys, k)
			seen[k] = true
		}
	}
	var rest []string
	for k := range s {
		if !seen[k] {
			rest = append(rest, k)
		}
	}
	sortStrings(rest)
	return append(keys, rest...)
}

// sortStrings sorts a in place (insertion sort: the lists are short).
func sortStrings(a []string) {
	for i := 1; i < len(a); i++ {
		for j := i; j > 0 && a[j] < a[j-1]; j-- {
			a[j], a[j-1] = a[j-1], a[j]
		}
	}
}
