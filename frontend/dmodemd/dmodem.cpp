/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    dmodem.cpp - the modem as a library (see dmodem.h)
 *
 *    The modem core (../core, dcore::Modem) with this program as its
 *    Host: the audio comes and goes through dmodem_process(), the DTE
 *    through a file descriptor of the caller's, and the time is the
 *    audio's.
 *
 */

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <dcore.h>
#include <log.h>
#include "dm_types.h"
#include "dmodem.h"
#include "dmodem_g711.h"
#include "dsp.h"
#include "dsplibs.h"
#include "portable.h"

/* one modem: the core with the library as its Host */
struct dmodem final : public dcore::Host {
	dcore::Modem *m = nullptr;
	int dte_fd = -1;
	enum dmodem_law law = DMODEM_LAW_UNKNOWN;
	enum dmodem_law g711_law = DMODEM_LAW_UNKNOWN; /* the config's */
	u64 samples = 0; /* the modem's clock: its audio */
	s32 rate = DMODEM_RATE;         /* its samples a second */
	char name[32] = {};
	/* a calling fax machine's CNG (on the line before the modem's
	   own detector, which runs as it answers) */
	dsp::CngDetect cng;
	/* a person's speech or a calling modem's tones, as cng */
	dsp::CallerListen listen;
#ifdef DMODEM_DIAG
	/* the debug line's noise (dmodem_set_noise()): the RMS of white
	   Gaussian noise added to the samples the modem hears (rx) and
	   sends (tx), 0 for none; the levels as set (dBm0); the random
	   numbers' state */
	float noise_rx = 0, noise_tx = 0;
	float noise_rx_db = 0, noise_tx_db = 0;
	u64 noise_seed = 0x9e3779b97f4a7c15ull;
#endif

	/* the line is the caller's: nothing to start */
	s16 start(dcore::Modem &) override { return 0; }
	/* nor to stop */
	s16 stop(dcore::Modem &) override { return 0; }
	/* for ATI3 */
	const char *driver_name() override { return "dmodem"; }
	/* the program's hook flash, if it gave one */
	void (*flash)(void *, unsigned) = nullptr;
	void *flash_arg = nullptr;
	/* a clear 64 kbit/s channel (dmodem_set_clear()) */
	bool clear = false;
	/* (see clear) */
	bool clear_line(dcore::Modem &) override { return clear; }
	/* a hook flash if the program gave one */
	bool can_flash(dcore::Modem &) override { return flash != nullptr; }
	/* the program's hook flash, ms long */
	void hook_flash(dcore::Modem &, u16 ms) override {
		if (flash)
			flash(flash_arg, ms);
	}
	/* to the DTE's fd (non-blocking): what it took, 0 if nothing */
	s32 dte_write(dcore::Modem &, const char *buf, s32 n) override {
		int ret = dmd::fd_write(dte_fd, buf, n);
		return ret < 0 ? 0 : ret;
	}
	/* the program's voice path (dmodem_set_voice()); state NULL: none */
	struct dmodem_voice voice = {};
	/* (see voice) */
	bool dsvd_voice(dcore::Modem &) override {
		return voice.state != nullptr;
	}
	/* (see voice) */
	bool dsvd_voice_opens(dcore::Modem &) override { return !voice.wait; }
	/* (see voice) */
	void dsvd_voice_state(dcore::Modem &, bool on) override {
		if (voice.state)
			voice.state(voice.arg, on ? 1 : 0);
	}
	/* (see voice) */
	s16 dsvd_mic(dcore::Modem &, s16 *pcm, s16 n) override {
		if (!voice.mic)
			return 0;
		int k = voice.mic(voice.arg, pcm, n);
		return static_cast<s16>(k < 0 ? 0 : k > n ? n : k);
	}
	/* (see voice) */
	void dsvd_ear(dcore::Modem &, const s16 *pcm, s16 n) override {
		if (voice.ear)
			voice.ear(voice.arg, pcm, n);
	}
	/* the clock: the samples processed so far, in ms */
	u64 now_ms() override {
		return samples * 1000 / static_cast<u64>(rate);
	}
};

/*
 *    the library
 */

static std::once_flag init_once;

/* the data pumps registered (once: std::call_once) */
static void init_all(void)
{
	prop_dp_init();
}

/* the pumps, once whatever the threads; 0 */
int dmodem_init(void)
{
	std::call_once(init_once, init_all);
	return 0;
}

/* the core's log hook: one for all the modems of the process */
void dmodem_set_log(void (*fn)(const char *line))
{
	dcore::log_set_hook(fn);
}

/* the core's and the pumps' log levels (globals of the process) */
void dmodem_set_debug(int level)
{
	dcore::log_level = level;
	dsplibs_debug_level = level;
}

/* the core with d as its Host at DMODEM_RATE */
struct dmodem *dmodem_create(const struct dmodem_config *cfg)
{
	return dmodem_create_rate(cfg, DMODEM_RATE);
}

/* the core with d as its Host at rate, the name cut to 31 characters;
   cfg->init goes in as the DTE's input */
struct dmodem *dmodem_create_rate(const struct dmodem_config *cfg,
				  int32_t rate)
{
	struct dmodem *d;
	dcore::Options o;

	if (rate != 8000 && rate != 9600 && rate != 48000 && rate != 96000 &&
	    rate != 192000)
		return nullptr;
	dmodem_init();
	d = new dmodem;
	d->rate = rate;
	strncpy(d->name, cfg->name ? cfg->name : "dmodem",
		sizeof(d->name) - 1);
	d->dte_fd = cfg->dte_fd;
	d->law = d->g711_law = cfg->law;
	d->flash = cfg->hook_flash;
	d->flash_arg = cfg->hook_flash_arg;
	o.name = d->name;
	o.dev_name = d->name;
	o.rate = rate;
	/* a fax caller is the program's (dmodem_status()'s fax_caller):
	   the core finds out a V.8 fax call too */
	o.fax_detect = true;
	d->cng.init(rate);
	d->listen.init(rate);
	d->m = new dcore::Modem(*d, o);
	if (!d->m->ok()) {
		delete d->m;
		delete d;
		return nullptr;
	}
	/* (enum dmodem_law is the pumps' code: 1 mu-law, 2 A-law) */
	d->m->set_line_law(d->law);
	dmodem_set_clear(d, cfg->clear);
	if (cfg->init) {
		d->m->dte_input(cfg->init, strlen(cfg->init));
		d->m->poll();
	}
	return d;
}

/* on hook first if a call is on; d->dte_fd is left open */
void dmodem_destroy(struct dmodem *d)
{
	if (!d)
		return;
	if (d->m->started())
		d->m->hangup();
	delete d->m;
	delete d;
}

/* ATA: the core's answer() */
int dmodem_answer(struct dmodem *d)
{
	return d->m->answer();
}

/* line and \r as the DTE's command line, its events run; 0 (what it
   did is the link's state), -1 for a line too long for the modem */
int dmodem_command(struct dmodem *d, const char *line)
{
	char cmd[128];
	int n = snprintf(cmd, sizeof(cmd), "%s\r", line);
	if (n < 0 || n >= static_cast<int>(sizeof(cmd)))
		return -1;
	d->m->dte_input(cmd, n);
	d->m->poll();
	return 0;
}

/* ATD<number>\r as the DTE's command line; 0 (how it goes is the
   link's state), -1 for a number too long for a command line */
int dmodem_dial(struct dmodem *d, const char *number)
{
	char cmd[128];
	int n = snprintf(cmd, sizeof(cmd), "ATD%s", number);
	if (n < 0 || n >= static_cast<int>(sizeof(cmd)) - 1)
		return -1;
	return dmodem_command(d, cmd);
}

/* see dmodem.h */
void dmodem_set_voice(struct dmodem *d, const struct dmodem_voice *v)
{
	d->voice = v ? *v : dmodem_voice{};
}

/* see dmodem.h */
void dmodem_voice_close(struct dmodem *d)
{
	d->m->dsvd_close_voice();
	d->m->poll();
}

/* see dmodem.h */
int dmodem_x2up(struct dmodem *d, int mode, int enable, int disable)
{
	const bool ok = d->m->usr_feature_now(mode, enable, disable);
	d->m->poll();
	return ok ? 0 : -1;
}

/* see dmodem.h */
int dmodem_set_sreg(struct dmodem *d, int num, int val)
{
	if (num < 0 || val < 0 || val > 255)
		return -1;
	return d->m->set_sreg(static_cast<u32>(num), val) ? -1 : 0;
}

/* see dmodem.h */
void dmodem_listen(struct dmodem *d)
{
	d->listen.init(d->rate);
}

/* ATH: the core's hangup(), its events run */
void dmodem_hangup(struct dmodem *d)
{
	d->m->hangup();
	d->m->poll();
}

/* see dmodem.h */
void dmodem_ring(struct dmodem *d, int first, const char *number)
{
	if (first)
		d->m->caller_id("", number, "");
	d->m->ring_signal(true);
	d->m->poll();
}

#ifdef DMODEM_DIAG
/* Returns a random number with a normal distribution (mean 0, variance
   1), from the state *seed (xorshift64*, then the Box-Muller method). */
static float noise_gauss(u64 *seed)
{
	auto uniform = [seed]() {
		u64 x = *seed;
		x ^= x >> 12;
		x ^= x << 25;
		x ^= x >> 27;
		*seed = x;
		return ((x * 0x2545f4914f6cdd1dull) >> 11) * (1.0 / 9007199254740992.0);
	};
	double u1 = uniform(), u2 = uniform();
	if (u1 < 1e-300)
		u1 = 1e-300;
	return static_cast<float>(sqrt(-2 * log(u1)) * cos(2 * M_PI * u2));
}

/* Adds white noise of RMS rms to the n samples of buf, clipped to 16
   bits. */
static void noise_add(s16 *buf, s32 n, float rms, u64 *seed)
{
	for (s32 i = 0; i < n; i++) {
		long v = lrintf(buf[i] + rms * noise_gauss(seed));
		buf[i] = static_cast<s16>(v > 32767 ? 32767 :
					  v < -32768 ? -32768 : v);
	}
}

/* Sets the noise of the debug line: each level in dBm0, or off (a level
   below -100). */
void dmodem_set_noise(struct dmodem *d, float rx_dbm0, float tx_dbm0)
{
	auto rms = [](float db) {
		return db < -100 ? 0.0f : static_cast<float>(
			sqrt(DP_DBM0_POWER * pow(10.0, db / 10.0)));
	};
	d->noise_rx = rms(rx_dbm0);
	d->noise_tx = rms(tx_dbm0);
	d->noise_rx_db = rx_dbm0;
	d->noise_tx_db = tx_dbm0;
}
#endif

/* n samples of the line: the CNG and caller detectors while not
   online, the core (silence out while on hook); the clock moves by n
   samples and the timers run (diagnostic build: the noise of
   dmodem_set_noise() added to in and out) */
void dmodem_process(struct dmodem *d, const s16 *in, s16 *out,
		    s32 n)
{
	dcore::Modem *m = d->m;
#ifdef DMODEM_DIAG
	/* the debug line's noise on what the modem hears (blocks of at
	   most 1024 samples: the PBX modules send 160) */
	s16 noisy[1024];
	if (d->noise_rx > 0 && n <= 1024) {
		std::copy_n(in, n, noisy);
		noise_add(noisy, n, d->noise_rx, &d->noise_seed);
		in = noisy;
	}
#endif

	/* a fax machine calling, while there is no connection */
	if (m->link_state() != dcore::LinkState::Online) {
		s32 i;
		for (i = 0; i < n; i++) {
			d->cng.sample(in[i]);
			d->listen.sample(in[i]);
		}
	}
	if (m->started())
		m->process(in, out, n);
	else
		std::fill_n(out, n, 0);
#ifdef DMODEM_DIAG
	if (d->noise_tx > 0)
		noise_add(out, n, d->noise_tx, &d->noise_seed);
#endif
	d->samples += n;
	m->poll();
}

/* the line clear or not: on a clear one the octets are A-law samples
   (each octet one of its own), for the core and dmodem_process_g711()
   alike */
void dmodem_set_clear(struct dmodem *d, int clear)
{
	d->clear = clear != 0;
	d->law = d->clear ? DMODEM_LAW_ALAW : d->g711_law;
	d->m->set_line_law(d->law);
}

/* see dmodem.h: through dmodem_process(), 256 frames at a time */
void dmodem_process_frames(struct dmodem *d, const s16 *in, s16 *out,
			   s32 n, int channels)
{
	if (channels <= 1) {
		dmodem_process(d, in, out, n);
		return;
	}
	s16 one[256], said[256];
	const size_t ch = static_cast<size_t>(channels);
	for (s32 at = 0; at < n; at += 256) {
		s32 k = std::min<s32>(256, n - at);
		const s16 *p = in + static_cast<size_t>(at) * ch;
		for (s32 i = 0; i < k; i++) {
			s32 sum = 0;
			for (size_t c = 0; c < ch; c++)
				sum += p[static_cast<size_t>(i) * ch + c];
			one[i] = static_cast<s16>(std::lround(
				static_cast<double>(sum) / channels));
		}
		dmodem_process(d, one, said, k);
		s16 *q = out + static_cast<size_t>(at) * ch;
		for (s32 i = 0; i < k; i++)
			for (size_t c = 0; c < ch; c++)
				q[static_cast<size_t>(i) * ch + c] = said[i];
	}
}

/* G.711 octets through dmodem_process(), 160 at a time */
void dmodem_process_g711(struct dmodem *d, const unsigned char *in,
			 unsigned char *out, s32 n)
{
	auto process = [d](const s16 *li, s16 *lo, s16 k) {
		dmodem_process(d, li, lo, k);
	};
	dmodem_g711_blocks(d->law == DMODEM_LAW_ALAW, in, out, n, process);
}

/* what the DTE wrote, up to the room the core has (1024 at most): the
   bytes taken, 0 if none (or no room), -1 at end of file or on an
   error */
int dmodem_poll_dte(struct dmodem *d)
{
	dcore::Modem *m = d->m;
	char buf[1024];
	int n = m->dte_space();

	m->poll();
	if (n <= 0)
		return 0;
	if (n > static_cast<int>(sizeof(buf)))
		n = sizeof(buf);
	n = dmd::fd_read(d->dte_fd, buf, n);
	if (n < 0)
		return errno == EAGAIN || errno == EINTR ? 0 : -1;
	if (n == 0)
		return -1;
	m->dte_input(buf, n);
	m->poll();
	return n;
}

/* src into dst (size octets, a 0 at the end), "" for NULL */
static void copy_name(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

/* the core's modulation, error correction and compression into *c,
   all "" while the call is not online */
void dmodem_connection(struct dmodem *d, struct dmodem_connection *c)
{
	dcore::Modem *m = d->m;
	memset(c, 0, sizeof(*c));
	if (m->link_state() != dcore::LinkState::Online)
		return;
	copy_name(c->modulation, sizeof(c->modulation), m->modulation_name());
	copy_name(c->protocol, sizeof(c->protocol), m->link_protocol());
	copy_name(c->compression, sizeof(c->compression),
		  m->link_compression());
}

#ifdef DMODEM_DIAG
/* Copies the core's snapshot of the call (Modem::snapshot()) into *s,
   in the C layout of dmodem.h. */
void dmodem_stats(struct dmodem *d, struct dmodem_stats *s)
{
	dcore::Modem::Snapshot k;
	d->m->snapshot(k);
	memset(s, 0, sizeof(*s));
	s->call = k.call;
	s->connected = k.connected;
	s->ended = k.ended;
	s->fax = k.fax;
	s->caller = k.caller;
	copy_name(s->modulation, sizeof(s->modulation), k.modulation);
	copy_name(s->protocol, sizeof(s->protocol), k.protocol);
	copy_name(s->compression, sizeof(s->compression), k.compression);
	copy_name(s->cause, sizeof(s->cause), k.cause);
	copy_name(s->tried, sizeof(s->tried), k.tried);
	s->tx_rate0 = k.tx_rate0;
	s->rx_rate0 = k.rx_rate0;
	s->tx_rate = k.tx_rate;
	s->rx_rate = k.rx_rate;
	s->elapsed_ms = k.elapsed_ms;
	s->online_ms = k.online_ms;
	const struct dp_stats &p = k.dp;
	const unsigned h = k.dp_have;
	struct {
		unsigned dp, ours;
	} const map[] = {
		{ DP_STATS_SNR, DMODEM_HAVE_SNR },
		{ DP_STATS_NMSE, DMODEM_HAVE_NMSE },
		{ DP_STATS_RTD, DMODEM_HAVE_RTD },
		{ DP_STATS_NEAR_ECHO | DP_STATS_FAR_ECHO, DMODEM_HAVE_ECHO },
		{ DP_STATS_LINE, DMODEM_HAVE_LINE },
		{ DP_STATS_FREQ_OFFSET, DMODEM_HAVE_FREQ },
		{ DP_STATS_TIMING_OFFSET, DMODEM_HAVE_TIMING },
		{ DP_STATS_PCM, DMODEM_HAVE_PCM },
		{ DP_STATS_DIL, DMODEM_HAVE_DIL },
	};
	for (const auto &m : map)
		if (h & m.dp)
			s->have |= m.ours;
	if (k.have & dcore::Modem::SNAP_LEVELS)
		s->have |= DMODEM_HAVE_LEVELS;
	if (k.have & dcore::Modem::SNAP_TRAIN)
		s->have |= DMODEM_HAVE_TRAIN;
	if (k.have & dcore::Modem::SNAP_LINK)
		s->have |= DMODEM_HAVE_LINK;
	s->snr = p.snr;
	s->nmse = p.nmse;
	s->rtd_ms = p.rtd;
	s->near_echo = p.near_echo;
	s->far_echo = p.far_echo;
	s->sym_tx = p.sym_tx;
	s->sym_rx = p.sym_rx;
	s->carrier_tx = p.carrier_tx;
	s->carrier_rx = p.carrier_rx;
	s->freq_offset = p.freq_offset;
	s->timing_offset = p.timing_offset;
	s->pcm_alaw = p.pcm_alaw;
	s->digital_loss = p.digital_loss;
	s->robbed_bits = p.robbed_bits;
	s->rx_level = k.rx_level;
	s->tx_level = k.tx_level;
	s->train_peak = k.train_peak;
	s->retrains_local = p.retrains_local;
	s->retrains_remote = p.retrains_remote;
	s->renegs_local = p.renegs_local;
	s->renegs_remote = p.renegs_remote;
	s->carrier_losses = p.carrier_losses;
	s->v8_cm = p.v8_cm_n > 0;
	s->v8_jm = p.v8_jm_n > 0;
	s->tx_chars = k.tx_chars;
	s->rx_chars = k.rx_chars;
	s->tx_lost = k.tx_lost;
	s->tx_frames = k.tx_frames;
	s->tx_resent = k.tx_resent;
	s->rx_frames = k.rx_frames;
	s->rx_errors = k.rx_errors;
	s->timeouts = k.timeouts;
	s->naks = k.naks;
	s->rx_lost = k.rx_lost;
	if (d->noise_rx > 0 || d->noise_tx > 0) {
		s->have |= DMODEM_HAVE_NOISE;
		s->noise_rx = d->noise_rx > 0 ? d->noise_rx_db : -999;
		s->noise_tx = d->noise_tx > 0 ? d->noise_tx_db : -999;
	}
	if (s->have & DMODEM_HAVE_LINE)
		s->symbols_rx = static_cast<uint64_t>(
			static_cast<double>(s->sym_rx) * s->online_ms / 1000);
}

/* Asks the pump for a retrain or a rate renegotiation
   (Modem::link_req()). */
int dmodem_retrain(struct dmodem *d, int reneg)
{
	return d->m->link_req(reneg ? 2 : 1) ? 0 : -1;
}

/* Caps the rates of the call and renegotiates (Modem::rate_limit()). */
int dmodem_rate_limit(struct dmodem *d, uint32_t tx, uint32_t rx)
{
	return d->m->rate_limit(tx, rx) ? 0 : -1;
}
#endif

/* the core's state into *s: tx_pending one more while V.42 has frames
   unacknowledged; fax_caller latched by a CNG burst (or 0.4 s of one),
   or the core's finding (its CNG detector, a V.8 CM of a fax call) */
void dmodem_status(struct dmodem *d, struct dmodem_status *s)
{
	dcore::Modem *m = d->m;
	s->link = static_cast<enum dmodem_link>(m->link_state());
	s->offhook = m->started();
	s->tx_rate = m->tx_rate();
	s->rx_rate = m->rx_rate();
	s->tx_pending = m->xmit_count();
	/* V.42: frames not sent yet or not acknowledged */
	if (m->link_tx_pending())
		s->tx_pending++;
	s->fax_caller = d->cng.bursts > 0 || d->cng.run_ms() >= 400 ||
		m->fax_caller();
	s->caller_speech_ms = d->listen.speech_ms();
	s->caller_modem = d->listen.modem;
}
