// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"fmt"
	"io"
	"strings"
	"time"
)

// slowHelp is the menu of the slow screen. It is short, because at 300
// bit/s each character takes 33 ms.
const slowHelp = "S stats D details W watch R retrain N reneg\r\n" +
	"P speed M modulation Z noise T/U test Q quit\r\n"

// say writes text to the caller with CR LF line ends.
func (s *Session) say(format string, a ...any) {
	text := fmt.Sprintf(format, a...)
	text = strings.ReplaceAll(text, "\r\n", "\n")
	io.WriteString(s.out, strings.ReplaceAll(text, "\n", "\r\n"))
}

// key waits for the caller's next key, for at most d. It returns false
// when the time ends or the call ends.
func (s *Session) key(d time.Duration) (byte, bool) {
	select {
	case b, ok := <-s.keys:
		return b, ok
	case <-time.After(d):
		return 0, false
	}
}

// menuKey waits for a key that is not a line end, as an upper case
// letter, for at most the idle time.
func (s *Session) menuKey() (byte, bool) {
	for {
		b, ok := s.key(s.idle)
		if !ok {
			return 0, false
		}
		if b == '\r' || b == '\n' || b == 0 {
			continue
		}
		if b >= 'a' && b <= 'z' {
			b -= 'a' - 'A'
		}
		return b, true
	}
}

// runSlow is the slow screen: one key for each command, and short plain
// lines.
func (s *Session) runSlow() {
	s.say("\nD-Modem debug line %s\n%s\n",
		now().Format("2006-01-02 15:04:05"), callerLine(s.env))
	if s.ctl == nil || s.ctl.Stats() == nil {
		s.say("No live statistics: use DModemDiag() or dmodem-ari-diag.\n")
	}
	s.say(slowHelp + "> ")
	for {
		k, ok := s.menuKey()
		if !ok {
			return
		}
		s.say("%c\n", k)
		switch k {
		case 'S':
			s.say("%s\n", summaryLine(s.ctl.Stats()))
		case 'D':
			for _, r := range details(s.ctl.Stats(), s.env) {
				s.say("%s: %s\n", r.label, r.value)
			}
		case 'W':
			s.slowWatch()
		case 'R':
			s.say("%s\n", okText("Retrain", s.ctl.Command("RETRAIN")))
		case 'N':
			s.say("%s\n", okText("Renegotiation",
				s.ctl.Command("RENEG")))
		case 'P':
			s.speedMenu()
		case 'M':
			if s.modulationMenu() {
				return
			}
		case 'Z':
			s.say("Noise dBm0: %s\n? ", noiseChoices())
			b, ok := s.menuKey()
			if !ok {
				return
			}
			level, ok := noiseLevel(b)
			if !ok {
				s.say("%c\nNo change.\n", b)
				break
			}
			s.say("%c\nTo: 1 both, 2 your modem, 3 D-Modem? ", b)
			d, ok := s.menuKey()
			if !ok {
				return
			}
			s.say("%c\n%s\n", d, s.setNoise(level, d))
		case 'T':
			s.say("%s\n", s.downstream())
		case 'U':
			s.say("Send data now. The test ends after 3 s with no data.\n")
			s.say("%s\n", s.upstream())
		case 'Q':
			s.say("Goodbye.\n")
			return
		default:
			s.say(slowHelp)
		}
		s.say("> ")
	}
}

// slowWatch sends the summary line each 10 seconds until the caller
// pushes a key or hangs up.
func (s *Session) slowWatch() {
	s.say("Any key stops.\n")
	for {
		s.say("%s %s\n", now().Format("15:04:05"),
			summaryLine(s.ctl.Stats()))
		select {
		case <-s.keys:
			return
		case <-time.After(10 * time.Second):
		}
	}
}

// okText returns "<what>: started." or "<what>: not possible now."
func okText(what string, ok bool) string {
	if ok {
		return what + ": started."
	}
	return what + ": not possible now (no live link, or the modulation " +
		"cannot)."
}

// speedMenu asks for the highest rate, then asks the modem to
// renegotiate to it.
func (s *Session) speedMenu() {
	for i, r := range rateCaps {
		s.say("%c %d  ", 'A'+i, r)
		if i%5 == 4 {
			s.say("\n")
		}
	}
	s.say("\nHighest rate? ")
	k, ok := s.menuKey()
	if !ok {
		return
	}
	i := int(k - 'A')
	if i < 0 || i >= len(rateCaps) {
		s.say("\nNo change.\n")
		return
	}
	r := rateCaps[i]
	s.say("%d\n%s\n", r, okText("Renegotiation", s.ctl.Command(
		fmt.Sprintf("RATE=%d,%d", r, r))))
}

// modulationMenu asks for the modulation of the next call, saves it,
// and tells the caller to call again. It returns true when the call is
// to end.
func (s *Session) modulationMenu() bool {
	s.say("The modulation changes on the next call.\n")
	for i, m := range nextModulations {
		s.say("%c %-9s", m.Key, m.Name)
		if i%4 == 3 {
			s.say("\n")
		}
	}
	s.say("\nNext call? ")
	k, ok := s.menuKey()
	if !ok {
		return false
	}
	for _, m := range nextModulations {
		if m.Key == k {
			if err := saveNext(s.env, m); err != nil {
				s.say("%c\nNot saved: %v\n", k, err)
				return false
			}
			s.say("%c\nSaved: %s. Hang up and call again.\n", k,
				m.Name)
			return true
		}
	}
	s.say("\nNo change.\n")
	return false
}
