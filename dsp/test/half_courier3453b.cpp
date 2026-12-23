/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    half_courier3453b.cpp - a USRobotics Courier V.Everything on the
 *    3453B board (supervisor and DSP 2.1.1) as a test peer
 *    (modem_half.hpp): line audio from fd 3 and to fd 4 (16 bit,
 *    COURIER3453B_RATE, 8000 by default), AT commands on a pty whose name
 *    is printed ("created courier3453b: /dev/pts/N"); COURIER3453B_SYNC as
 *    the others'.
 *
 *    The whole modem is emulated (hw/courier3453b.hpp): its 80C186EB
 *    running the supervisor out of the XMF image, the ASIC, the
 *    TMS320C51 running its own mask ROM and the DSP's code that the
 *    supervisor downloads through the ROM's loader, the Si3034 at the
 *    rate the DSP programs (MCLK 2.88 MHz; hw/codec_line.hpp between it
 *    and the line), the parameter flash.
 *
 *    Its files are not distributed: the 2.1.1 update image
 *    (3453Bv2.1.1.xmf), the DSP's mask ROM read from a board
 *    (courier-3453b-dsp-rom.bin, 16384 bytes) and a parameter sector
 *    (courier-3453b-params.bin, 4096 or 16384 bytes), in the directory
 *    -DDMODEM_USR3453B_DIR=<dir> names (the program is built only if they
 *    are there); COURIER3453B_XMF, COURIER3453B_ROM and
 *    COURIER3453B_PARAMS for other files.  The parameter flash is read,
 *    never written (AT&W changes it for the run only).
 *
 *    COURIER3453B_DTE_BAUD: the DTE's rate (115200 by default; the
 *    supervisor finds it from the "AT").  COURIER3453B_ATZ_WAIT: the
 *    time (ms, 2500) the DTE waits after an ATZ before its next command:
 *    the supervisor starts the DSP again, and a command too soon is
 *    lost.  COURIER3453B_MCLK: the codec's
 *    master clock (Hz, 2880000).  COURIER3453B_DSP_MIPS: the DSP's
 *    instructions a second (millions, 20.16).
 *
 *    COURIER3453B_DUMP=<file>: the codec's samples, 16 bit triples of the
 *    ADC's, the DAC's and the codec's rate (Hz, rounded), at the codec's
 *    rate ("%d" in the name: the process's ID).
 *
 *    COURIER3453B_DWATCH=<lo>-<hi> (hex): the DSP's writes that change
 *    its data words lo to hi logged, the first 20000 (with the DSP's
 *    address and the line's time); COURIER3453B_DWATCH_FROM=<s>: only
 *    from that line time (seconds) on.
 *
 *    COURIER3453B_PCS=<hex>,...: each time the DSP comes to one of those
 *    addresses (the first 50 times each), its time, ACC, the data page,
 *    ARP and AR0-AR7 logged, and with COURIER3453B_PEEK=<lo>-<hi> those
 *    data words too (p<lo>-<hi>: on the data page then);
 *    COURIER3453B_PCS_FROM=<s>: only from that line time (seconds) on;
 *    COURIER3453B_PCS_MAX=<n>: the first n times (50).
 *
 *    COURIER3453B_RING=<n>:<hex>: the DSP's last n jumps (from, to and
 *    the line's time) logged the first time it comes to that address.
 *
 *    COURIER3453B_DUMPAT=<hex>:<lo>-<hi>:<file>: the DSP's data words lo
 *    to hi written to that file (16 bit, little-endian) the first time
 *    it comes to that address; with <hex>+ each time (the first 20), to
 *    <file>.1, <file>.2, ...
 *
 *    COURIER3453B_WMAP=<file>: which DSP data words (program 0x8000 up
 *    included: the same RAM) have been written, a byte each (0 or 1, 65536
 *    of them), the file rewritten each second of the line; with
 *    COURIER3453B_WMAP_READS=1 also bit 1 for a data read and bit 2 for a
 *    program read (fetched or read as a table) of program 0x8000 up.  Only from
 *    COURIER3453B_WMAP_START (<hex>: the first time the DSP comes to that
 *    address; t<s>: that line time) until COURIER3453B_WMAP_STOP (<hex>:
 *    the first time it comes there after the start), if they are given.
 *
 *    COURIER3453B_DEBUG=1 prints the DTE's traffic, the hook and the
 *    codec's rate, 2 the supervisor's messages to the DSP and the DSP's
 *    to it too, 3 the CPU's interrupts as well; COURIER3453B_HW_DEBUG=
 *    <mask> what hw/courier3453b.hpp logs (its dbg).
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "dm_types.h"
#include "hw/codec_line.hpp"
#include "hw/courier3453b.hpp"
#include "modem_half.hpp"

using namespace half;

#ifndef COURIER3453B_XMF
#define COURIER3453B_XMF "3453Bv2.1.1.xmf"
#endif
#ifndef COURIER3453B_ROM
#define COURIER3453B_ROM "courier-3453b-dsp-rom.bin"
#endif
#ifndef COURIER3453B_PARAMS
#define COURIER3453B_PARAMS "courier-3453b-params.bin"
#endif

class Courier3453BPeer : public HalfModem, public CodecLine<Courier3453BPeer> {
public:
	/* the peer is "courier3453b", its variables COURIER3453B_* */
	Courier3453BPeer() : HalfModem("courier3453b", "COURIER3453B") {}

protected:
	int start() override;
	short line_sample(short in) override;
	void dte_poll() override;

private:
	Courier3453B m;
	std::vector<byte> out_;         /* to the DTE, since the last poll */
	FILE *dump_ = nullptr;          /* COURIER3453B_DUMP's */
	std::vector<byte> wmap_;        /* COURIER3453B_WMAP's */
	bool wmap_on_ = true;           /* in its window */
	f64 wmap_t0_ = -1;              /* COURIER3453B_WMAP_START=t<s> */
	f64 rate_ = 0;                  /* the codec's rate last logged */
	unsigned long long hold_ = 0;   /* no DTE input before (ms) */
	unsigned atz_wait_ = 2500;      /* COURIER3453B_ATZ_WAIT */
	std::string line_;              /* the DTE's line being sent */
	std::string shown_[2];          /* the DTE's lines being logged */

	/* the DTE's traffic logged a line at a time */
	void show(const char *dir, const void *p, size_t n);
};

static Courier3453BPeer courier;

/* the files loaded, the modem booted (3 s of its own time, on hook:
   the supervisor's power-on, the DSP's code downloaded and started) */
int Courier3453BPeer::start()
{
	const char *xmf = env("XMF") ? env("XMF") : COURIER3453B_XMF;
	const char *rom = env("ROM") ? env("ROM") : COURIER3453B_ROM;
	const char *par = env("PARAMS") ? env("PARAMS") : COURIER3453B_PARAMS;
	m.dte_baud = env("DTE_BAUD") ? atof(env("DTE_BAUD")) : 115200;
	if (env("ATZ_WAIT"))
		atz_wait_ = (unsigned)atoi(env("ATZ_WAIT"));
	if (env("MCLK"))
		m.si3034_mclk = atof(env("MCLK"));
	if (env("DSP_MIPS"))
		m.dsp_ips = atof(env("DSP_MIPS")) * 1e6;
	m.dbg = dbg >= 3 ? 1 | 4 | 8 : dbg >= 2 ? 1 | 8 : 0;
	if (env("HW_DEBUG"))
		m.dbg = (int)strtol(env("HW_DEBUG"), nullptr, 0);
	m.on_log = [this](const char *s) {
		log("<%07.3f> %s\n", ms() / 1000.0, s);
	};
	m.to_dte = [this](Courier3453B::u8 b) { out_.push_back(b); };
	m.on_hook = [this](bool off) {
		if (dbg)
			log("%s hook\n", off ? "off" : "on");
	};
	if (env("DUMP")) {
		/* "%d" in the name: the process's ID (two Couriers in a
		   call) */
		char name[512];
		snprintf(name, sizeof(name), env("DUMP"), (int)getpid());
		if (!(dump_ = fopen(name, "wb"))) {
			log("%s: cannot write\n", name);
			return -1;
		}
	}
	if (env("DWATCH")) {
		const char *s = env("DWATCH"), *d = strchr(s, '-');
		m.dsp.d_wr_lo = (unsigned)strtoul(s, nullptr, 16) & 0xffff;
		m.dsp.d_wr_hi = d ? (unsigned)strtoul(d + 1, nullptr, 16) & 0xffff :
				    m.dsp.d_wr_lo;
		f64 t0 = env("DWATCH_FROM") ? atof(env("DWATCH_FROM")) : 0;
		m.dsp.d_wr = [this, t0](C5x::u32 a, C5x::w16 v) {
			static unsigned n;
			if (ms() / 1000.0 >= t0 && m.dsp.D[a & 0xffff] != v &&
			    n++ < 20000)
				log("<%07.3f> dsp %04x = %04x at %04x\n",
				    ms() / 1000.0, (unsigned)a, v, m.dsp.pc);
		};
	}
	if (env("PCS")) {
		unsigned lo = 0, hi = 0;
		bool page = false;
		if (env("PEEK")) {
			const char *p = env("PEEK");
			page = *p == 'p';
			lo = (unsigned)strtoul(p + page, nullptr, 16);
			const char *d = strchr(p, '-');
			hi = d ? (unsigned)strtoul(d + 1, nullptr, 16) : lo;
		}
		std::string w = env("PCS");
		for (size_t i = 0; i < w.size();) {
			size_t j = w.find(',', i);
			if (j == std::string::npos)
				j = w.size();
			unsigned a = (unsigned)strtoul(w.substr(i, j - i).c_str(),
						       nullptr, 16);
			auto n = std::make_shared<unsigned>(0);
			f64 t0 = env("PCS_FROM") ? atof(env("PCS_FROM")) : 0;
			unsigned nmax = env("PCS_MAX") ?
				(unsigned)atoi(env("PCS_MAX")) : 50;
			m.dsp.hook(a, [this, a, n, lo, hi, page, t0, nmax](C5x &d) {
				if (ms() / 1000.0 < t0 || (*n)++ >= nmax)
					return;
				char b[512];
				int k = snprintf(b, sizeof(b), "<%07.3f> pc %04x acc %08x dp %03x arp %d ar",
						 ms() / 1000.0, a, (unsigned)d.acc, d.dp, d.arp);
				for (int r = 0; r < 8; r++)
					k += snprintf(b + k, sizeof(b) - (size_t)k, " %04x", d.ar(r));
				if (hi >= lo && env("PEEK")) {
					unsigned base = page ? (unsigned)d.dp << 7 : 0;
					k += snprintf(b + k, sizeof(b) - (size_t)k, " |");
					for (unsigned x = lo; x <= hi && k < 480; x++)
						k += snprintf(b + k, sizeof(b) - (size_t)k, " %04x",
							      d.D[(base + x) & 0xffff]);
				}
				log("%s\n", b);
			});
			i = j + 1;
		}
	}
	if (env("RING")) {
		/* the jumps: each step whose address is not the one after
		   the last (a delay slot's two words count as one) */
		size_t n = (size_t)atoi(env("RING"));
		const char *c = strchr(env("RING"), ':');
		unsigned at = c ? (unsigned)strtoul(c + 1, nullptr, 16) : 0;
		auto ring = std::make_shared<std::vector<std::pair<unsigned,
			unsigned long long>>>(n ? n : 1);
		auto pos = std::make_shared<size_t>(0);
		auto last = std::make_shared<unsigned>(0);
		auto shown = std::make_shared<bool>(false);
		m.dsp.on_step = [this, ring, pos, last, shown, at](C5x &d) {
			unsigned pc = d.pc;
			if (pc - *last > 3u) {
				(*ring)[(*pos)++ % ring->size()] = {
					*last << 16 | pc, m.samples };
			}
			*last = pc;
			if (pc != at || *shown)
				return;
			*shown = true;
			for (size_t i = 0; i < ring->size(); i++) {
				auto &r = (*ring)[(*pos + i) % ring->size()];
				log("ring %04x -> %04x at %.4f\n", r.first >> 16,
				    r.first & 0xffff, r.second / m.rate());
			}
		};
	}
	if (env("DUMPAT")) {
		const char *s = env("DUMPAT");
		unsigned at = (unsigned)strtoul(s, nullptr, 16);
		const char *c = strchr(s, ':');
		unsigned lo = c ? (unsigned)strtoul(c + 1, nullptr, 16) : 0;
		const char *d = c ? strchr(c, '-') : nullptr;
		unsigned hi = d ? (unsigned)strtoul(d + 1, nullptr, 16) : lo;
		const char *f = d ? strchr(d, ':') : nullptr;
		std::string file = f ? f + 1 : "dsp-dump.bin";
		bool every = strchr(s, '+') && strchr(s, '+') < c;
		auto done = std::make_shared<unsigned>(0);
		m.dsp.hook(at, [this, lo, hi, file, done, at, every](C5x &x) {
			if (*done >= (every ? 20u : 1u))
				return;
			++*done;
			std::string name = every ? file + "." + std::to_string(*done) : file;
			FILE *o = fopen(name.c_str(), "wb");
			if (!o) {
				log("%s: cannot write\n", name.c_str());
				return;
			}
			for (unsigned a = lo; a <= hi; a++) {
				byte w[2] = { (byte)x.D[a & 0xffff],
					      (byte)(x.D[a & 0xffff] >> 8) };
				fwrite(w, 2, 1, o);
			}
			fclose(o);
			log("<%07.3f> dsp %04x: data %04x-%04x to %s\n",
			    ms() / 1000.0, at, lo, hi, name.c_str());
		});
	}
	if (env("WMAP")) {
		wmap_.assign(0x10000, 0);
		const char *st = env("WMAP_START"), *sp = env("WMAP_STOP");
		if (st) {
			wmap_on_ = false;
			if (*st == 't') {
				wmap_t0_ = atof(st + 1);
			} else {
				unsigned a = (unsigned)strtoul(st, nullptr, 16);
				m.dsp.hook(a, [this, a](C5x &) {
					if (!wmap_on_ && wmap_t0_ != -2) {
						wmap_on_ = true;
						wmap_t0_ = -2;  /* (started once) */
						log("<%07.3f> wmap from dsp %04x\n", ms() / 1000.0, a);
					}
				});
			}
		}
		if (sp) {
			unsigned a = (unsigned)strtoul(sp, nullptr, 16);
			m.dsp.hook(a, [this, a](C5x &) {
				if (wmap_on_ && (wmap_t0_ == -2 || !env("WMAP_START"))) {
					wmap_on_ = false;
					wmap_t0_ = -3;  /* (stopped for good) */
					log("<%07.3f> wmap until dsp %04x\n", ms() / 1000.0, a);
				}
			});
		}
		auto prev = m.dsp.d_wr;
		if (!prev) {
			m.dsp.d_wr_lo = 0;
			m.dsp.d_wr_hi = 0xffff;
		}
		m.dsp.d_wr = [this, prev](C5x::u32 a, C5x::w16 v) {
			if (wmap_on_)
				wmap_[a & 0xffff] |= 1;
			if (prev)
				prev(a, v);
		};
		if (env("WMAP_READS")) {
			m.dsp.dr_lo = 0x8000;
			m.dsp.dr_hi = 0x10000;
			m.dsp.d_read = [this](C5x::u32 a) {
				if (wmap_on_)
					wmap_[a & 0xffff] |= 2;
			};
			m.dsp.pr_read = [this](C5x::u32 a) {
				if (a >= 0x8000 && wmap_on_)
					wmap_[a & 0xffff] |= 4;
			};
		}
		m.dsp.pr_wr = [this](C5x::u32 a) {
			/* the board's RAM: program 0x8000 up is data 0x8000 up */
			if (a >= 0x8000 && wmap_on_)
				wmap_[a & 0xffff] |= 1;
		};
	}
	std::string err;
	if (!m.load(xmf, rom, par, err)) {
		log("%s\n", err.c_str());
		return -1;
	}
	for (long n = (long)(3 * m.rate()); n > 0; n--)
		m.sample(0);
	if (m.cpu.stopped) {
		log("the supervisor stopped at %05x\n", m.cpu.stop_at);
		return -1;
	}
	return 0;
}

/* one line sample each way through the resampler, a codec sample each
   way through the modem; the line is the modem's only off hook */
short Courier3453BPeer::line_sample(short in)
{
	if (dbg && m.rate() != rate_) {
		rate_ = m.rate();
		log("codec at %.2f Hz\n", rate_);
	}
	short out = codec_line_sample(in, (f64)line_rate / m.rate(),
				      [this](short adc) {
		if (!m.off_hook)
			adc = 0;
		short dac = m.sample(adc);
		if (!m.off_hook)
			dac = 0;
		if (dump_) {
			short s[3] = { adc, dac, (short)(m.rate() + 0.5) };
			fwrite(s, sizeof(s), 1, dump_);
		}
		return dac;
	});
	if (wmap_t0_ >= 0 && !wmap_on_ && ms() >= wmap_t0_ * 1000) {
		wmap_on_ = true;
		wmap_t0_ = -2;
		log("<%07.3f> wmap from now\n", ms() / 1000.0);
	}
	if (!wmap_.empty() && line_n % (unsigned long)line_rate == 0) {
		FILE *f = fopen(env("WMAP"), "wb");
		if (f) {
			fwrite(wmap_.data(), 1, wmap_.size(), f);
			fclose(f);
		}
	}
	line_n++;
	return out;
}

/* the modem's output to the pty; the DTE's input to the modem, a few
   octets ahead of its UART (the modem's CTS is not modelled) */
void Courier3453BPeer::dte_poll()
{
	if (!out_.empty()) {
		show("dte <-", out_.data(), out_.size());
		pty.write(out_.data(), out_.size());
		results.scan(out_.data(), out_.size());
		out_.clear();
	}
	pty.flush();
	if (dte_waits() || m.dte_queued() >= 16 || ms() < hold_)
		return;
	pty.read(16 - (int)m.dte_queued(), [this](const void *p, int n) {
		if (ms() < hold_)
			return 0;
		int i = 0;
		while (i < n) {
			byte c = ((const byte *)p)[i++];
			m.from_dte(c);
			/* an ATZ: the next command after the wait */
			if (c == '\r' || c == '\n') {
				bool z = line_.size() >= 3 && (line_[0] | 0x20) == 'a' &&
					 (line_[1] | 0x20) == 't' &&
					 (line_[2] | 0x20) == 'z';
				line_.clear();
				if (z) {
					hold_ = ms() + atz_wait_;
					break;
				}
			} else if (line_.size() < 8) {
				line_ += (char)c;
			}
		}
		show("dte ->", p, (size_t)i);
		return i;
	});
}

/* the DTE's traffic logged a line at a time (to its CR or LF) */
void Courier3453BPeer::show(const char *dir, const void *p, size_t n)
{
	if (!dbg)
		return;
	std::string &t = dir[4] == '<' ? shown_[0] : shown_[1];
	for (size_t i = 0; i < n; i++) {
		byte c = ((const byte *)p)[i];
		if (c == '\r' || c == '\n' || t.size() >= 76) {
			if (!t.empty())
				log("%s %s\n", dir, t.c_str());
			t.clear();
			if (c == '\r' || c == '\n')
				continue;
		}
		t += c >= 32 && c < 127 ? (char)c : '.';
	}
}

/* the Courier on the line until it ends (HalfModem::run) */
int main()
{
	return courier.run();
}
