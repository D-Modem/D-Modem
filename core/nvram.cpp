/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    nvram.cpp - the stored profile of the modem (dcore.h's Nvram):
 *                AT&W writes it, ATZ and the power-on (set_nvram())
 *                read it, AT&F sets the factory settings, AT&Y0 selects
 *                the one profile
 *
 *    The profile is text: lines of AT commands, as AT!R gives them,
 *    then one AT&Zn= line for each stored number.  The country is not
 *    in it: the program sets the country (dmodemd -c), and ATZ keeps
 *    it.  The program keeps the text (a file for dmodemd, the desktop
 *    app's file for the built-in modem) or has no NVRAM (dmodem-ari).
 *    With no NVRAM, AT&W stores nothing and gives OK, as before.  With
 *    an NVRAM that cannot be written (a read-only file, or a file that
 *    cannot be read), AT&W gives ERROR and the modem continues.
 *
 */

#include <cstring>
#include <string>
#include <vector>

#include "dm_types.h"
#include "dcore.h"
#include "config.h"
#include "log.h"

namespace dcore {

/* the length of the longest line of a profile that is run */
static const size_t NV_LINE_MAX = 255;

/* Gives true if c is a decimal digit. */
static bool is_digit_(char c)
{
	return c >= '0' && c <= '9';
}

/* Sets the NVRAM of the modem and runs its stored profile, as at the
   power-on. NULL removes the NVRAM. */
void Modem::set_nvram(Nvram *nv)
{
	nvram_ = nv;
	nv_settings_.clear();
	if (!nv)
		return;
	std::string text;
	if (!nv->read(&text)) {
		logf("nvram: no stored profile\n");
		return;
	}
	/* the setting lines kept for the next write; the stored numbers
	   are the modem's own (stored_) */
	size_t at = 0;
	while (at < text.size()) {
		size_t e = text.find('\n', at);
		if (e == std::string::npos)
			e = text.size();
		std::string line = text.substr(at, e - at);
		at = e + 1;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.size() < 2 || line[0] == '#')
			continue;
		if (line.size() > 3 && (line[2] == '&') &&
		    (line[3] == 'Z' || line[3] == 'z')) {
			nv_run(line);
			continue;
		}
		nv_settings_.push_back(line);
	}
	nv_restore();
	logf("nvram: stored profile read, %u lines\n",
	     static_cast<unsigned>(nv_settings_.size()));
}

/* Runs one line of the stored profile as a command line. The line runs
   with no result code. Returns 0 for OK, less than 0 for ERROR. */
s16 Modem::nv_run(const std::string &line)
{
	if (line.size() > NV_LINE_MAX)
		return -1;
	char buf[NV_LINE_MAX + 1];
	memcpy(buf, line.c_str(), line.size() + 1);
	nv_busy_ = true;
	s16 r = at_command(buf);
	nv_busy_ = false;
	if (r < 0)
		logf("nvram: line not accepted: %s\n", line.c_str());
	return r;
}

/* Runs the setting lines of the stored profile (ATZ, the power-on). */
void Modem::nv_restore()
{
	for (const auto &l : nv_settings_)
		nv_run(l);
}

/* Gives the stored profile as text: the setting lines, then the stored
   numbers. */
std::string Modem::nv_text() const
{
	std::string t = "# D-Modem stored profile (AT&W). Lines of AT commands.\n";
	for (const auto &l : nv_settings_)
		t += l + "\n";
	for (u16 i = 0; i < ZyxelSecurity::SLOTS; i++) {
		if (stored_[i].empty() ||
		    stored_[i].find('"') != std::string::npos)
			continue;
		t += "AT&Z" + std::to_string(i) + "=\"" + stored_[i] + "\"\n";
	}
	return t;
}

/* Writes the stored profile to the NVRAM. Returns 0 on success, -1 if
   there is no NVRAM or the write failed. */
s16 Modem::nv_write()
{
	if (!nvram_)
		return -1;
	if (!nvram_->write(nv_text())) {
		logf("nvram: cannot write the stored profile\n");
		return -1;
	}
	return 0;
}

/* AT&W, AT&W0, AT&W1: the active settings (but the country) become the
   one stored profile, with the stored numbers.  With no NVRAM (the
   program gave none) the command is accepted and stores nothing, as
   before, for the setup strings of other modems.  ERROR when the NVRAM
   cannot be written (read-only, or disabled), or in a stored profile
   that runs. */
s16 Modem::at_ampW(char *p, s16 *len)
{
	*len = static_cast<s16>(2 + is_digit_(p[2]));
	if (is_digit_(p[2]) && p[2] > '1')
		return -1;
	if (nv_busy_)
		return -1;
	if (!nvram_)
		return 0;
	std::vector<Setting> s = Config::model(*this);
	std::vector<std::string> vals = Config::values(*this, s);
	std::vector<std::string> defs = Config::defaults(*this, s);
	/* (the country is the program's: the same value, thus no
	   command) */
	for (size_t i = 0; i < s.size(); i++)
		if (s[i].key == "country")
			vals[i] = defs[i];
	std::vector<std::string> old = nv_settings_;
	nv_settings_ = Config::init_lines(s, vals, defs, 63);
	if (nv_write() < 0) {
		nv_settings_ = old;
		return -1;
	}
	return 0;
}

/* AT&Y, AT&Y0, AT&Y1: the profile that ATZ and the power-on read.  The
   modem has one profile: the command changes nothing; AT&Y2 and more
   give ERROR. */
s16 Modem::at_ampY(char *p, s16 *len)
{
	*len = static_cast<s16>(2 + is_digit_(p[2]));
	return is_digit_(p[2]) && p[2] > '1' ? -1 : 0;
}

/* AT&F, AT&F0: the factory settings, as ATZ sets them with no stored
   profile, with no change to the call, the country or the stored
   numbers. */
void Modem::factory()
{
	sregs_init();
	kept_init();
	sregs_[SREG_DIAL_PAUSE_TIME] = homolog_->params->DialPauseTime;
	sregs_[SREG_FLASH_TIMER] = homolog_->params->HookFlashTime;
	min_rate_ = MODEM_MIN_RATE;
	max_rate_ = MODEM_MAX_RATE;
	moh_off_ = 0;
	moh_timer_ = 5;
	cid_requested_ = 0;
	sec_channel_ = 0;
}

} // namespace dcore
