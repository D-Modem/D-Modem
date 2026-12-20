/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 * mod_dmodem.c - a data modem on a FreeSWITCH channel
 *
 * The call is answered by a software modem (V.21 to V.34, and V.90 as the
 * digital modem when the channel is G.711 end to end); once the modems
 * are connected, the data goes to a TCP server (a BBS, a telnet host) or
 * to a program on a pty (pppd, a getty, a door) as dmodem.conf's profile
 * says.  The module is also a group 3 fax machine.
 *
 * The modem is libdmodem (../dmodemd/dmodem.h): D-Modem's modem core
 * with the open data pumps, no binary-only parts.  The same as Asterisk's
 * app_dmodem (../asterisk), on FreeSWITCH's API; the call between the
 * modem and the server or program is theirs (../pbx/dmodem_bridge.c).
 */

#include <switch.h>

#include <ctype.h>
#include <stdlib.h>
#include <time.h>

#include "dmodem_bridge.h"

#ifdef DMODEM_DIAG
/* the diagnostic module (mod_dmodem_diag.so, docs/debug-line.md): its
   own module name and functions, so that it loads beside mod_dmodem.so */
#define mod_dmodem_load mod_dmodem_diag_load
#define mod_dmodem_shutdown mod_dmodem_diag_shutdown
SWITCH_MODULE_LOAD_FUNCTION(mod_dmodem_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_dmodem_shutdown);
SWITCH_MODULE_DEFINITION(mod_dmodem_diag, mod_dmodem_diag_load,
			 mod_dmodem_diag_shutdown, NULL);
#else
SWITCH_MODULE_LOAD_FUNCTION(mod_dmodem_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_dmodem_shutdown);
SWITCH_MODULE_DEFINITION(mod_dmodem, mod_dmodem_load, mod_dmodem_shutdown,
			 NULL);
#endif

static const char config_file[] = "dmodem.conf";

#define LINE_MAX_SAMPLES 1600   /* in one frame, 200 ms */

/* <settings> and a profile: the jitter buffer (ms, 0 none) */
#define DEFAULT_JB_MS 60

/* the bridge's profile and the jitter buffer */
struct profile {
	struct dmbridge_profile b;
	int jb_ms;
};

/* the line: the channel's frames in G.711 (the channel's own codec, the
   octets as they come) or, on another codec, linear through FreeSWITCH's
   transcoding */
struct line {
	switch_core_session_t *session;
	switch_channel_t *channel;
	enum dmodem_law law;
	int linear;
	switch_codec_t codec;   /* linear: our L16 codec */
	int packet;             /* samples in a frame we make */
	unsigned char out[LINE_MAX_SAMPLES * 2];
};

/* libdmodem's log lines: "err: " ones as warnings, the rest as debug */
static void log_line(const char *line)
{
	if (!strncmp(line, "err: ", 5))
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
				  "dmodem: %s", line + 5);
	else
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_DEBUG,
				  "dmodem: %s", line);
}

/* the bridge's log lines: a call's (call: its session) in the session's
   log */
static void bridge_log(void *call, enum dmbridge_level level, const char *line)
{
	static const switch_log_level_t lv[] = {
		[DMBRIDGE_ERROR] = SWITCH_LOG_ERROR,
		[DMBRIDGE_WARNING] = SWITCH_LOG_WARNING,
		[DMBRIDGE_INFO] = SWITCH_LOG_INFO,
		[DMBRIDGE_DEBUG] = SWITCH_LOG_DEBUG,
	};
	switch_core_session_t *session = call;

	if (session)
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), lv[level],
				  "dmodem: %s\n", line);
	else
		switch_log_printf(SWITCH_CHANNEL_LOG, lv[level], "dmodem: %s\n",
				  line);
}

/* yes, true, on, ... */
static int bridge_true(const char *value)
{
	return switch_true(value);
}

/* fork() and pthread_create() */
static const struct dmbridge_host host = {
	.log = bridge_log,
	.is_true = bridge_true,
};

/* <settings>: debug, the jitter buffer, the fax defaults (no cfg: the
   built-in ones) */
static void load_settings(switch_xml_t cfg, struct dmbridge_fax *f, int *jb_ms,
			  int *debug)
{
	switch_xml_t settings, param;
	char dir[256];

	snprintf(dir, sizeof(dir), "%s%sfax", SWITCH_GLOBAL_dirs.storage_dir,
		 SWITCH_PATH_SEPARATOR);
	dmbridge_fax_defaults(f, dir);
	*jb_ms = DEFAULT_JB_MS;
	if (debug)
		*debug = 0;
	if (!cfg || !(settings = switch_xml_child(cfg, "settings")))
		return;
	for (param = switch_xml_child(settings, "param"); param;
	     param = param->next) {
		const char *name = switch_xml_attr_soft(param, "name");
		const char *value = switch_xml_attr_soft(param, "value");
		if (dmbridge_fax_option(&host, f, name, value))
			continue;
		if (dmbridge_option_is(name, "jitter-buffer"))
			*jb_ms = atoi(value);
		else if (dmbridge_option_is(name, "debug") && debug)
			*debug = atoi(value);
	}
}

/* the settings of <settings> alone (for the fax applications) */
static void load_fax_settings(struct dmbridge_fax *f, int *jb_ms)
{
	switch_xml_t xml, cfg = NULL;

	xml = switch_xml_open_cfg(config_file, &cfg, NULL);
	load_settings(xml ? cfg : NULL, f, jb_ms, NULL);
	if (xml)
		switch_xml_free(xml);
}

/* <profiles><profile name="name"> of dmodem.conf into *p (fax and
   jitter buffer: <settings>, then the profile's own); -1 if there is no
   such profile or it lacks host and port (tcp) or command (exec) */
static int load_profile(const char *name, struct profile *p)
{
	switch_xml_t xml, cfg, profiles, prof, param;
	char where[96];

	dmbridge_profile_init(&p->b);
	if (!(xml = switch_xml_open_cfg(config_file, &cfg, NULL))) {
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_ERROR,
				  "cannot load %s\n", config_file);
		return -1;
	}
	load_settings(cfg, &p->b.fax, &p->jb_ms, NULL);
	prof = NULL;
	if ((profiles = switch_xml_child(cfg, "profiles")))
		prof = switch_xml_find_child(profiles, "profile", "name",
					     name);
	if (!prof) {
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_ERROR,
				  "%s: no profile %s\n", config_file, name);
		switch_xml_free(xml);
		return -1;
	}
	snprintf(where, sizeof(where), "profile %s", name);
	for (param = switch_xml_child(prof, "param"); param;
	     param = param->next) {
		const char *n = switch_xml_attr_soft(param, "name");
		const char *v = switch_xml_attr_soft(param, "value");
		if (dmbridge_profile_option(&host, &p->b, where, n, v))
			continue;
		if (dmbridge_option_is(n, "jitter-buffer"))
			p->jb_ms = atoi(v);
	}
	switch_xml_free(xml);
	return dmbridge_profile_check(&host, &p->b, where);
}

/*
 *    the line
 */

/* a jitter buffer of jb_ms on the channel, without packet loss
   concealment, unless the channel has one of its own (jitterbuffer_msec):
   the modem needs a frame of the line at each tick of the clock, and a
   packet a few ms late would otherwise be a frame of silence, and then a
   frame too many (the modem loses its training) */
static void line_jitter_buffer(switch_core_session_t *session, int jb_ms)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_core_session_message_t msg = { 0 };

	if (jb_ms <= 0 ||
	    switch_channel_get_variable(channel, "jitterbuffer_msec"))
		return;
	switch_channel_set_variable(channel, "rtp_jitter_buffer_plc", "false");
	msg.from = __FILE__;
	msg.string_arg = switch_core_session_sprintf(session, "%d", jb_ms);
	msg.message_id = SWITCH_MESSAGE_INDICATE_JITTER_BUFFER;
	switch_core_session_receive_message(session, &msg);
}

/* the line on the session: law (DMODEM_LAW_UNKNOWN: the channel's);
   linear: linear samples whatever the codec (no G.711 octets) */
static int line_open(struct line *l, switch_core_session_t *session,
		     enum dmodem_law law, int jb_ms, int linear)
{
	switch_codec_t *rc = switch_core_session_get_read_codec(session);
	const char *name = rc && rc->implementation ?
		rc->implementation->iananame : "";
	enum dmodem_law chan_law =
		!strcasecmp(name, "PCMU") ? DMODEM_LAW_ULAW :
		!strcasecmp(name, "PCMA") ? DMODEM_LAW_ALAW :
		DMODEM_LAW_UNKNOWN;

	memset(l, 0, sizeof(*l));
	l->session = session;
	l->channel = switch_core_session_get_channel(session);
	if (!rc || !rc->implementation) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING, "dmodem: no codec\n");
		return -1;
	}
	l->law = law ? law : chan_law ? chan_law : DMODEM_LAW_ULAW;
	line_jitter_buffer(session, jb_ms);
	if (!linear && chan_law == l->law &&
	    rc->implementation->actual_samples_per_second == DMODEM_RATE) {
		l->packet = rc->implementation->samples_per_packet;
		if (l->packet <= 0 || l->packet > LINE_MAX_SAMPLES)
			l->packet = 160;
		return 0;
	}
	/* another codec (or law): linear samples, FreeSWITCH transcodes;
	   no V.90, and the modem loses some speed */
	if (!linear)
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem: the channel's codec is %s@%d, not %s: transcoding\n",
				  name, rc->implementation->actual_samples_per_second,
				  l->law == DMODEM_LAW_ALAW ? "PCMA" : "PCMU");
	l->packet = 160;
	if (switch_core_codec_init(&l->codec, "L16", NULL, NULL, DMODEM_RATE,
				   20, 1, SWITCH_CODEC_FLAG_ENCODE |
				   SWITCH_CODEC_FLAG_DECODE, NULL,
				   switch_core_session_get_pool(session)) !=
	    SWITCH_STATUS_SUCCESS) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem: no L16 codec\n");
		return -1;
	}
	switch_core_session_set_read_codec(session, &l->codec);
	l->linear = 1;
	return 0;
}

/* the channel's own read codec back, ours destroyed (if linear) */
static void line_close(struct line *l)
{
	if (!l->linear)
		return;
	/* the channel's own again */
	switch_core_session_set_read_codec(l->session, NULL);
	switch_core_codec_destroy(&l->codec);
	l->linear = 0;
}

/* the modem's samples on the line */
static void line_write(struct line *l, int n)
{
	switch_frame_t wf = { 0 };

	wf.codec = l->linear ? &l->codec :
		switch_core_session_get_write_codec(l->session);
	wf.data = l->out;
	wf.datalen = l->linear ? n * 2 : n;
	wf.samples = n;
	wf.rate = DMODEM_RATE;
	switch_core_session_write_frame(l->session, &wf, SWITCH_IO_FLAG_NONE,
					0);
}

/* the next frame from the line (silence for a frame that is missing or
   comfort noise) through process, its answer written back: the samples,
   -1 when the channel is gone */
typedef void (*line_fn)(void *obj, const void *in, void *out, int n,
			int linear);

/* fn(obj, in, l->out, n, l->linear): the modem or the fax machine on
   the frame, n samples (linear) or G.711 octets */
static int line_step(struct line *l, line_fn fn, void *obj)
{
	static const short zeros[LINE_MAX_SAMPLES];
	unsigned char sil[LINE_MAX_SAMPLES];
	switch_frame_t *f = NULL;
	switch_status_t s;
	const void *in;
	int n;

	if (!switch_channel_ready(l->channel))
		return -1;
	s = switch_core_session_read_frame(l->session, &f, SWITCH_IO_FLAG_NONE,
					   0);
	if (!SWITCH_READ_ACCEPTABLE(s))
		return -1;
	if (!f || switch_test_flag(f, SFF_CNG) || !f->datalen ||
	    !f->data) {
		/* nothing from the line (silence suppression, a lost
		   packet): the modem goes on with silence */
		n = f && f->samples > 0 && f->samples <= LINE_MAX_SAMPLES ?
			(int)f->samples : l->packet;
		if (l->linear) {
			in = zeros;
		} else {
			memset(sil, l->law == DMODEM_LAW_ALAW ? 0xD5 : 0xFF,
			       n);
			in = sil;
		}
	} else {
		n = l->linear ? (int)f->datalen / 2 : (int)f->datalen;
		if (n > LINE_MAX_SAMPLES)
			n = LINE_MAX_SAMPLES;
		in = f->data;
	}
	fn(obj, in, l->out, n, l->linear);
	line_write(l, n);
	return n;
}

/* line_fn of the modem (obj: struct dmodem) */
static void modem_fn(void *obj, const void *in, void *out, int n, int linear)
{
	if (linear)
		dmodem_process(obj, in, out, n);
	else
		dmodem_process_g711(obj, in, out, n);
}

/* line_fn of the fax machine (obj: struct dmodem_fax) */
static void fax_fn(void *obj, const void *in, void *out, int n, int linear)
{
	if (linear)
		dmodem_fax_process(obj, in, out, n);
	else
		dmodem_fax_process_g711(obj, in, out, n);
}

/* line_fn of silence (obj: the struct line, for its law) */
static void silence_fn(void *obj, const void *in, void *out, int n,
		       int linear)
{
	const struct line *l = obj;
	(void)in;
	if (linear)
		memset(out, 0, (size_t)n * 2);
	else
		memset(out, l->law == DMODEM_LAW_ALAW ? 0xD5 : 0xFF, n);
}

/*
 *    voice: a person's call to an extension, a DSVD or ASVD caller's voice
 */

/* the leg to the profile's voice extension, all of it in a thread of its
   own: the call (which waits for the answer) and then the leg's frames,
   read and written (a loopback leg's reads keep its clock), never
   holding up the line's loop; linear samples through two rings */
struct ext_leg {
	switch_core_session_t *s;       /* the leg, once answered */
	switch_channel_t *ch;
	char *dial;
	switch_event_t *vars;           /* the call's variables */
	switch_codec_t codec;           /* L16 on the leg */
	switch_codec_t line_codec;      /* L16 to the caller's line */
	int line_codec_ok;
	switch_mutex_t *mutex;
	switch_thread_t *thread;
	struct dmbridge_ring in, out;   /* from the leg, to it */
	switch_call_cause_t cancel;     /* the call given up (ext_stop()) */
	volatile int ready, gone, stop;
};

/* the leg's thread: the call, then the leg's frames into in, out's
   samples (silence when short) back, until it hangs up or stop; the leg
   hung up and let go at the end */
static void *SWITCH_THREAD_FUNC ext_run(switch_thread_t *thread, void *obj)
{
	struct ext_leg *e = obj;
	switch_core_session_t *s = NULL;
	switch_call_cause_t cause = SWITCH_CAUSE_NONE;
	int16_t pcm[LINE_MAX_SAMPLES];
	int codec_ok = 0;
	(void)thread;

	if (switch_ivr_originate(NULL, &s, &cause, e->dial, 60, NULL, NULL,
				 NULL, NULL, e->vars, SOF_NONE, &e->cancel,
				 NULL) != SWITCH_STATUS_SUCCESS || !s) {
		switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
				  "dmodem: %s: %s\n", e->dial,
				  switch_channel_cause2str(cause));
		e->gone = 1;
		return NULL;
	}
	codec_ok = switch_core_codec_init(&e->codec, "L16", NULL, NULL,
		DMODEM_RATE, 20, 1, SWITCH_CODEC_FLAG_ENCODE |
		SWITCH_CODEC_FLAG_DECODE, NULL,
		switch_core_session_get_pool(s)) == SWITCH_STATUS_SUCCESS;
	if (codec_ok)
		switch_core_session_set_read_codec(s, &e->codec);
	switch_mutex_lock(e->mutex);
	e->s = s;
	e->ch = switch_core_session_get_channel(s);
	e->ready = codec_ok;
	switch_mutex_unlock(e->mutex);
	while (codec_ok && !e->stop && switch_channel_ready(e->ch)) {
		switch_frame_t *f = NULL, wf = { 0 };
		switch_status_t st;
		int n = 160, k;

		st = switch_core_session_read_frame(s, &f, SWITCH_IO_FLAG_NONE,
						    0);
		if (!SWITCH_READ_ACCEPTABLE(st))
			break;
		if (f && f->samples > 0 && f->samples <= LINE_MAX_SAMPLES)
			n = (int)f->samples;
		switch_mutex_lock(e->mutex);
		if (f && f->data && f->datalen && !switch_test_flag(f, SFF_CNG))
			dmbridge_ring_put(&e->in, f->data,
					  (int)f->datalen / 2);
		k = dmbridge_ring_get(&e->out, pcm, n);
		switch_mutex_unlock(e->mutex);
		memset(pcm + k, 0, (size_t)(n - k) * 2);
		wf.codec = &e->codec;
		wf.data = pcm;
		wf.datalen = (uint32_t)n * 2;
		wf.buflen = sizeof(pcm);
		wf.samples = (uint32_t)n;
		wf.rate = DMODEM_RATE;
		switch_core_session_write_frame(s, &wf, SWITCH_IO_FLAG_NONE, 0);
	}
	switch_mutex_lock(e->mutex);
	e->ready = 0;
	e->ch = NULL;
	e->s = NULL;
	switch_mutex_unlock(e->mutex);
	switch_channel_hangup(switch_core_session_get_channel(s),
			      SWITCH_CAUSE_NORMAL_CLEARING);
	if (codec_ok) {
		switch_core_session_set_read_codec(s, NULL);
		switch_core_codec_destroy(&e->codec);
	}
	switch_core_session_rwunlock(s);
	e->gone = 1;
	return NULL;
}

/* the leg over: the call given up or hung up, its thread joined */
static void ext_stop(struct ext_leg *e)
{
	switch_status_t st;

	if (!e->thread)
		return;
	e->stop = 1;
	e->cancel = SWITCH_CAUSE_ORIGINATOR_CANCEL;
	switch_mutex_lock(e->mutex);
	if (e->ch)
		switch_channel_hangup(e->ch, SWITCH_CAUSE_NORMAL_CLEARING);
	switch_mutex_unlock(e->mutex);
	switch_thread_join(&st, e->thread);
	if (e->line_codec_ok)
		switch_core_codec_destroy(&e->line_codec);
	if (e->vars)
		switch_event_destroy(&e->vars);
	memset(e, 0, sizeof(*e));
}

/* the profile's voice extension called (exten@context: loopback/exten/
   context, exten alone in the channel's own context; a dial string, one
   with a '/', as it is) in the leg's thread, the caller's caller ID its;
   0, or -1 if the thread did not start */
static int ext_start(switch_core_session_t *session, const char *voice,
		     struct ext_leg *e)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_memory_pool_t *pool = switch_core_session_get_pool(session);
	switch_threadattr_t *attr = NULL;
	const char *at = strchr(voice, '@'), *v;

	memset(e, 0, sizeof(*e));
	if (strchr(voice, '/'))
		e->dial = switch_core_session_strdup(session, voice);
	else if (at)
		e->dial = switch_core_session_sprintf(session,
			"loopback/%.*s/%s", (int)(at - voice), voice, at + 1);
	else
		e->dial = switch_core_session_sprintf(session, "loopback/%s/%s",
			voice, switch_str_nil(switch_channel_get_variable(
				channel, "context")));
	switch_event_create_plain(&e->vars, SWITCH_EVENT_CHANNEL_DATA);
	if (e->vars) {
		if ((v = switch_channel_get_variable(channel,
						      "caller_id_number")))
			switch_event_add_header_string(e->vars,
				SWITCH_STACK_BOTTOM,
				"origination_caller_id_number", v);
		if ((v = switch_channel_get_variable(channel,
						      "caller_id_name")))
			switch_event_add_header_string(e->vars,
				SWITCH_STACK_BOTTOM,
				"origination_caller_id_name", v);
		switch_event_add_header_string(e->vars, SWITCH_STACK_BOTTOM,
			"dmodem_caller_uuid",
			switch_core_session_get_uuid(session));
	}
	e->line_codec_ok = switch_core_codec_init(&e->line_codec, "L16", NULL,
		NULL, DMODEM_RATE, 20, 1, SWITCH_CODEC_FLAG_ENCODE |
		SWITCH_CODEC_FLAG_DECODE, NULL, pool) == SWITCH_STATUS_SUCCESS;
	switch_mutex_init(&e->mutex, SWITCH_MUTEX_NESTED, pool);
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem: voice to %s\n", e->dial);
	switch_threadattr_create(&attr, pool);
	if (switch_thread_create(&e->thread, attr, ext_run, e, pool) !=
	    SWITCH_STATUS_SUCCESS) {
		e->thread = NULL;
		if (e->line_codec_ok)
			switch_core_codec_destroy(&e->line_codec);
		if (e->vars)
			switch_event_destroy(&e->vars);
		return -1;
	}
	return 0;
}

/* a G.711 octet as a linear sample */
static int16_t g711_linear(unsigned char o, enum dmodem_law law)
{
	int t, seg;

	if (law == DMODEM_LAW_ALAW) {
		o ^= 0x55;
		t = (o & 0x0F) << 4;
		seg = (o & 0x70) >> 4;
		if (seg == 0)
			t += 8;
		else
			t = (t + 0x108) << (seg - 1);
		return (int16_t)(o & 0x80 ? t : -t);
	}
	o = (unsigned char)~o;
	t = (((o & 0x0F) << 3) + 0x84) << ((o & 0x70) >> 4);
	return (int16_t)(o & 0x80 ? 0x84 - t : t - 0x84);
}

/* the voice leg: a person on the line through to the extension (e), its
   speech back, the caller's DTMF too, the caller's audio also through
   the modem for its calling tones; 1 when the leg is over (the extension
   gone, or the caller's modem asking for data), -1 if the channel hung
   up */
static int voice_leg(struct line *l, struct dmbridge_call *c,
		     struct ext_leg *e)
{
	int16_t pcm[LINE_MAX_SAMPLES];
	unsigned char scratch[LINE_MAX_SAMPLES * 2];
	long ring = 0;

	for (;;) {
		switch_frame_t *f = NULL, wf = { 0 };
		switch_status_t st;
		int n, k;

		if (!switch_channel_ready(l->channel))
			return -1;
		if (e->gone) {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(l->session),
					  SWITCH_LOG_INFO,
					  "dmodem: the extension's leg ended: "
					  "the modem answers\n");
			return 1;
		}
		st = switch_core_session_read_frame(l->session, &f,
						    SWITCH_IO_FLAG_NONE, 0);
		if (!SWITCH_READ_ACCEPTABLE(st))
			return -1;
		n = f && f->samples > 0 && f->samples <= LINE_MAX_SAMPLES ?
			(int)f->samples : l->packet;
		if (!f || switch_test_flag(f, SFF_CNG) || !f->datalen ||
		    !f->data) {
			memset(pcm, 0, (size_t)n * 2);
			if (l->linear)
				memset(scratch, 0, (size_t)n * 2);
			else
				memset(scratch, l->law == DMODEM_LAW_ALAW ?
				       0xD5 : 0xFF, (size_t)n);
		} else {
			n = l->linear ? (int)f->datalen / 2 : (int)f->datalen;
			if (n > LINE_MAX_SAMPLES)
				n = LINE_MAX_SAMPLES;
			memcpy(scratch, f->data, (size_t)(l->linear ? n * 2 : n));
			for (k = 0; k < n; k++)
				pcm[k] = l->linear ? ((int16_t *)f->data)[k] :
					g711_linear(((unsigned char *)f->data)[k],
						    l->law);
		}
		/* (the modem is on hook: what it gives back is silence) */
		modem_fn(c->d, scratch, l->out, n, l->linear);
		switch_mutex_lock(e->mutex);
		dmbridge_ring_put(&e->out, pcm, n);
		k = dmbridge_ring_get(&e->in, pcm, n);
		switch_mutex_unlock(e->mutex);
		memset(pcm + k, 0, (size_t)(n - k) * 2);
		if (!e->ready) {
			/* the extension not answered yet: its ringing,
			   440 + 480 Hz 2 s on, 4 s off */
			for (k = 0; k < n; k++, ring++) {
				double t = (double)ring / DMODEM_RATE;
				pcm[k] = ring % (6 * DMODEM_RATE) <
					2 * DMODEM_RATE ? (int16_t)(2000 *
					(sin(2 * M_PI * 440 * t) +
					 sin(2 * M_PI * 480 * t))) : 0;
			}
		}
		if (e->line_codec_ok) {
			wf.codec = &e->line_codec;
			wf.data = pcm;
			wf.datalen = (uint32_t)n * 2;
			wf.buflen = sizeof(pcm);
			wf.samples = (uint32_t)n;
			wf.rate = DMODEM_RATE;
			switch_core_session_write_frame(l->session, &wf,
							SWITCH_IO_FLAG_NONE, 0);
		}
		while (switch_channel_has_dtmf(l->channel)) {
			switch_dtmf_t dtmf = { 0 };
			switch_channel_dequeue_dtmf(l->channel, &dtmf);
			switch_mutex_lock(e->mutex);
			if (e->s)
				switch_core_session_send_dtmf(e->s, &dtmf);
			switch_mutex_unlock(e->mutex);
		}
		/* (the bridge's log says why) */
		if (dmbridge_voice_step(c, n) == DMBRIDGE_DATA)
			return 1;
	}
}

/* a DSVD voice channel's leg after n samples of the line: the
   extension's speech to the voice channel, the far end's to it */
static void dsvd_move(struct dmbridge_call *c, struct ext_leg *e, int n)
{
	int16_t pcm[LINE_MAX_SAMPLES];
	int k;

	if (n > LINE_MAX_SAMPLES)
		n = LINE_MAX_SAMPLES;
	switch_mutex_lock(e->mutex);
	k = dmbridge_ring_get(&e->in, pcm, n);
	dmbridge_dsvd_mic(c, pcm, k);
	k = dmbridge_dsvd_ear(c, pcm, n);
	dmbridge_ring_put(&e->out, pcm, k);
	switch_mutex_unlock(e->mutex);
}

/*
 *    fax
 */

/* where a received fax goes: <dir>/<date>-<time>-<caller>-<uuid>.tif */
static void fax_file_name(switch_core_session_t *session, const char *dir,
			  char *path, size_t len)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	const char *num = switch_channel_get_variable(channel,
						      "caller_id_number");
	char when[32], caller[32] = "", id[64];
	time_t now = time(NULL);
	struct tm tm;
	size_t k, n = 0;

	localtime_r(&now, &tm);
	strftime(when, sizeof(when), "%Y%m%d-%H%M%S", &tm);
	for (k = 0; num && num[k] && n < sizeof(caller) - 1; k++)
		if (isalnum((unsigned char)num[k]) || num[k] == '+')
			caller[n++] = num[k];
	caller[n] = 0;
	switch_copy_string(id, switch_core_session_get_uuid(session),
			   sizeof(id));
	for (k = 0; id[k]; k++)
		if (!isalnum((unsigned char)id[k]) && id[k] != '-')
			id[k] = '_';
	snprintf(path, len, "%s%s%s-%s-%s.tif", dir, SWITCH_PATH_SEPARATOR,
		 when, *caller ? caller : "unknown", id);
}

/*
 *    a call's own fax settings: the channel variables
 *    dmodem_faxopt_<item> (the items of DMODEMFAXOPT() of app_dmodem), and
 *    before them mod_spandsp's (fax_ident, fax_header, fax_use_ecm,
 *    fax_disable_v17), over <settings> and the profile
 */

/* the channel's fax settings over *f (a value that is not valid is left
   out, with a warning) */
static void faxopt_apply(switch_channel_t *channel, struct dmbridge_fax *f)
{
	char var[64];
	const char *v;
	size_t k;

	if ((v = switch_channel_get_variable(channel, "fax_ident")) && *v)
		switch_copy_string(f->ident, v, sizeof(f->ident));
	if ((v = switch_channel_get_variable(channel, "fax_header")) && *v &&
	    strcmp(v, "_undef_"))
		switch_copy_string(f->header, v, sizeof(f->header));
	if ((v = switch_channel_get_variable(channel, "fax_use_ecm")) && *v)
		f->ecm = switch_true(v);
	if ((v = switch_channel_get_variable(channel, "fax_disable_v17")) &&
	    switch_true(v))
		f->modems = (f->modems ? f->modems :
			     DMODEM_FAX_V27 | DMODEM_FAX_V29 | DMODEM_FAX_V17) &
			~DMODEM_FAX_V17;
	for (k = 0; dmbridge_faxopt_items[k]; k++) {
		snprintf(var, sizeof(var), "dmodem_faxopt_%s",
			 dmbridge_faxopt_items[k]);
		v = switch_channel_get_variable(channel, var);
		if (!zstr(v) &&
		    dmbridge_faxopt(&host, f, dmbridge_faxopt_items[k], v))
			switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
					  SWITCH_LOG_WARNING,
					  "dmodem fax: %s: not valid: '%s'\n",
					  var, v);
	}
}

/* how a fax call runs: the letters of dmodem_fax_options (the options of
   app_dmodem's fax applications) */
struct fax_run {
	int debug;              /* d: each phase in the log */
	int audio_only;         /* F: no T.38 */
	int ask_t38;            /* z: ask for T.38 (a receiver always asks) */
	int need_t38;           /* T: T.38 or no fax */
	int status_events;      /* s: a dmodem::faxstatus event at each phase
				   and page */
};

/* *ro from the channel's dmodem_fax_options (and mod_spandsp's
   fax_verbose and fax_enable_t38_request); -1 if a letter is unknown or
   F and T are together */
static int fax_run_options(switch_channel_t *channel, struct fax_run *ro)
{
	const char *v;

	memset(ro, 0, sizeof(*ro));
	if ((v = switch_channel_get_variable(channel, "fax_verbose")) &&
	    switch_true(v))
		ro->debug = 1;
	if ((v = switch_channel_get_variable(channel,
					     "fax_enable_t38_request")) &&
	    switch_true(v))
		ro->ask_t38 = 1;
	v = switch_channel_get_variable(channel, "dmodem_fax_options");
	for (; v && *v; v++) {
		switch (*v) {
		case 'd': ro->debug = 1; break;
		case 'f': break;        /* audio after a failed T.38: always */
		case 'F': ro->audio_only = 1; break;
		case 'z': ro->ask_t38 = 1; break;
		case 'T': ro->need_t38 = 1; break;
		case 's': ro->status_events = 1; break;
		case ' ': case ',': break;
		default:
			switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
					  SWITCH_LOG_WARNING,
					  "dmodem fax: unknown option '%c' in "
					  "dmodem_fax_options\n", *v);
			return -1;
		}
	}
	if (ro->audio_only && ro->need_t38) {
		switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
				  SWITCH_LOG_WARNING,
				  "dmodem fax: options F and T together\n");
		return -1;
	}
	return 0;
}

/*
 *    the fax sessions: the ones that run (for "dmodem fax show"), and the
 *    totals since the module loaded
 */

/* a fax that runs: what "dmodem fax show session" tells */
struct fax_session {
	int id;
	char channel[128];
	char uuid[SWITCH_UUID_FORMATTED_LENGTH + 1];
	char file[1024];
	int sending;
	switch_time_t start;
	struct dmodem_fax_status st;    /* the last status (st.result,
					   st.error and st.phase point into
					   libdmodem's constant strings) */
	char remote[21];
	char local[21];
	int t38;
	struct fax_session *next;
};

/* the list, the totals and the session numbers, under mutex */
static struct {
	switch_mutex_t *mutex;
	struct fax_session *sessions;
	int seq;                        /* the last fax session's number */
	int tx_attempts, rx_attempts;
	int completed, failed;
	/* the failures by code (dmodem_fax_error) */
	struct {
		char code[16];
		int n;
	} reasons[16];
} faxg;

#define EVENT_TX_RESULT "dmodem::txfaxresult"
#define EVENT_RX_RESULT "dmodem::rxfaxresult"
#define EVENT_FAX_STATUS "dmodem::faxstatus"
#define EVENT_FAX_DETECT "dmodem::faxdetect"
#define EVENT_GW_RESULT "dmodem::faxgwresult"

/* the next fax session's number */
static int fax_session_next(void)
{
	int id;

	switch_mutex_lock(faxg.mutex);
	id = ++faxg.seq;
	switch_mutex_unlock(faxg.mutex);
	return id;
}

/* a new session in the list, an attempt counted (NULL when out of
   memory: the fax runs, not in the list) */
static struct fax_session *fax_session_add(switch_channel_t *channel, int id,
					   int sending, const char *file,
					   const char *local)
{
	struct fax_session *fs = calloc(1, sizeof(*fs));

	switch_mutex_lock(faxg.mutex);
	if (sending)
		faxg.tx_attempts++;
	else
		faxg.rx_attempts++;
	if (fs) {
		fs->id = id;
		switch_copy_string(fs->channel, switch_channel_get_name(channel),
				   sizeof(fs->channel));
		switch_copy_string(fs->uuid, switch_channel_get_uuid(channel),
				   sizeof(fs->uuid));
		switch_copy_string(fs->file, file, sizeof(fs->file));
		switch_copy_string(fs->local, local ? local : "",
				   sizeof(fs->local));
		fs->sending = sending;
		fs->start = switch_micro_time_now();
		fs->st.result = "in progress";
		fs->next = faxg.sessions;
		faxg.sessions = fs;
	}
	switch_mutex_unlock(faxg.mutex);
	return fs;
}

/* the session's status now (fs may be NULL) */
static void fax_session_update(struct fax_session *fs,
			       const struct dmodem_fax_status *st, int t38)
{
	if (!fs)
		return;
	switch_mutex_lock(faxg.mutex);
	fs->st = *st;
	switch_copy_string(fs->remote, st->remote_ident, sizeof(fs->remote));
	fs->t38 = t38;
	switch_mutex_unlock(faxg.mutex);
}

/* the session out of the list, its result in the totals (fs may be
   NULL: the result counted all the same) */
static void fax_session_end(struct fax_session *fs, int ok, const char *error)
{
	struct fax_session **p;
	size_t k;

	switch_mutex_lock(faxg.mutex);
	if (ok) {
		faxg.completed++;
	} else {
		faxg.failed++;
		if (!error || !*error)
			error = "UNKNOWN";
		for (k = 0; k < sizeof(faxg.reasons) / sizeof(faxg.reasons[0]);
		     k++) {
			if (!faxg.reasons[k].code[0])
				switch_copy_string(faxg.reasons[k].code, error,
					sizeof(faxg.reasons[k].code));
			if (!strcmp(faxg.reasons[k].code, error)) {
				faxg.reasons[k].n++;
				break;
			}
		}
	}
	for (p = &faxg.sessions; fs && *p; p = &(*p)->next)
		if (*p == fs) {
			*p = fs->next;
			break;
		}
	switch_mutex_unlock(faxg.mutex);
	free(fs);
}

/* the seconds since the session started */
static long fax_session_secs(const struct fax_session *fs)
{
	return (long)((switch_micro_time_now() - fs->start) / 1000000);
}

/* the nearest result code of mod_spandsp (spandsp's T30_ERR_...) for a
   code of dmodem_fax_error */
static int fax_spandsp_code(const char *error)
{
	static const struct {
		const char *error;
		int code;
	} map[] = {
		{ "NO_ERROR", 0 },      /* T30_ERR_OK */
		{ "NO_FAX", 2 },        /* T30_ERR_T0_EXPIRED */
		{ "TRAINING", 6 },      /* T30_ERR_CANNOT_TRAIN */
		{ "INCOMPATIBLE", 8 },  /* T30_ERR_INCOMPATIBLE */
		{ "NO_RESPONSE", 21 },  /* T30_ERR_TX_PHDDEAD */
		{ "DOCUMENT", 41 },     /* T30_ERR_FILEERROR */
		{ "FILE", 41 },
		{ "PAGE", 48 },         /* T30_ERR_RETRYDCN */
		{ "HANGUP", 49 },       /* T30_ERR_CALLDROPPED */
	};
	size_t k;

	for (k = 0; error && k < sizeof(map) / sizeof(map[0]); k++)
		if (!strcmp(error, map[k].error))
			return map[k].code;
	return 13;                      /* T30_ERR_UNEXPECTED */
}

/* the fax's results in the channel's variables: dmodem_fax_*, and
   mod_spandsp's (fax_success and the rest) with res_vars */
static void fax_variables(switch_channel_t *channel,
			  const struct dmbridge_fax *fs,
			  const struct dmodem_fax_status *st, int t38,
			  int session)
{
	const char *status = st->ok ? "SUCCESS" : "FAILED";
	const char *res = st->fine ? "8040x7700" : "8040x3850";
	const char *error = st->error && *st->error ? st->error : "UNKNOWN";
	const char *result = st->result ? st->result : "";

	switch_channel_set_variable(channel, "dmodem_fax_status", status);
	switch_channel_set_variable(channel, "dmodem_fax_result", result);
	switch_channel_set_variable(channel, "dmodem_fax_error", error);
	switch_channel_set_variable_printf(channel, "dmodem_fax_pages", "%d",
					   st->pages);
	switch_channel_set_variable_printf(channel, "dmodem_fax_rate", "%d",
					   (int)st->bps);
	switch_channel_set_variable(channel, "dmodem_fax_resolution", res);
	switch_channel_set_variable(channel, "dmodem_fax_remote",
				    st->remote_ident);
	switch_channel_set_variable(channel, "dmodem_fax_ecm",
				    st->ecm ? "true" : "false");
	switch_channel_set_variable(channel, "dmodem_fax_t38",
				    t38 ? "true" : "false");
	switch_channel_set_variable_printf(channel, "dmodem_fax_session", "%d",
					   session);
	if (!fs->res_vars)
		return;
	switch_channel_set_variable(channel, "fax_success", st->ok ? "1" : "0");
	switch_channel_set_variable_printf(channel, "fax_result_code", "%d",
					   fax_spandsp_code(st->error));
	switch_channel_set_variable(channel, "fax_result_text", result);
	switch_channel_set_variable_printf(channel,
					   "fax_document_transferred_pages",
					   "%d", st->pages);
	switch_channel_set_variable_printf(channel, "fax_transfer_rate", "%d",
					   (int)st->bps);
	switch_channel_set_variable(channel, "fax_ecm_used",
				    st->ecm ? "on" : "off");
	switch_channel_set_variable(channel, "fax_t38_status",
				    t38 ? "negotiated" : "off");
	switch_channel_set_variable(channel, "fax_image_resolution",
				    st->fine ? "204x196" : "204x98");
	switch_channel_set_variable(channel, "fax_local_station_id", fs->ident);
	switch_channel_set_variable(channel, "fax_remote_station_id",
				    st->remote_ident);
}

/* the event dmodem::txfaxresult or dmodem::rxfaxresult: the result at the
   end of a fax, with the channel's data */
static void fax_result_event(switch_channel_t *channel, int session,
			     int sending, const struct dmbridge_fax *fs,
			     const struct dmodem_fax_status *st, int t38,
			     const char *file)
{
	switch_event_t *ev;

	if (switch_event_create_subclass(&ev, SWITCH_EVENT_CUSTOM,
		sending ? EVENT_TX_RESULT : EVENT_RX_RESULT) !=
	    SWITCH_STATUS_SUCCESS)
		return;
	switch_channel_event_set_data(channel, ev);
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Session", "%d",
				session);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-Status",
				       st->ok ? "SUCCESS" : "FAILED");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-Error",
		st->error && *st->error ? st->error : "UNKNOWN");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Result-Text", st->result ? st->result : "");
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Pages", "%d",
				st->pages);
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Rate", "%d",
				(int)st->bps);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Resolution", st->fine ? "8040x7700" : "8040x3850");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-ECM",
				       st->ecm ? "true" : "false");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Transport", t38 ? "T.38" : "audio");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Local-Station-ID", fs->ident);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Remote-Station-ID", st->remote_ident);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-File", file);
	switch_event_fire(&ev);
}

/* the event dmodem::faxstatus (option s): a phase or a page */
static void fax_status_event(switch_channel_t *channel, int session,
			     int sending, const struct dmodem_fax_status *st,
			     const char *file)
{
	switch_event_t *ev;

	if (switch_event_create_subclass(&ev, SWITCH_EVENT_CUSTOM,
					 EVENT_FAX_STATUS) !=
	    SWITCH_STATUS_SUCCESS)
		return;
	switch_channel_event_set_data(channel, ev);
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Session", "%d",
				session);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
		"Fax-Operation", sending ? "send" : "receive");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-Phase",
				       st->phase ? st->phase : "");
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Pages", "%d",
				st->pages);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-File",
				       file);
	switch_event_fire(&ev);
}

/* a fax that did not start or stopped (error the code, result its
   text): the variables, the totals and the event; sess (or NULL: an
   attempt counted here) out of the list */
static void fax_failed(switch_channel_t *channel,
		       const struct dmbridge_fax *fs, const char *error,
		       const char *result, int session, int sending,
		       const char *file, struct fax_session *sess)
{
	struct dmodem_fax_status st = { 0 };

	st.error = error;
	st.result = result;
	fax_variables(channel, fs, &st, 0, session);
	if (!sess) {
		switch_mutex_lock(faxg.mutex);
		if (sending)
			faxg.tx_attempts++;
		else
			faxg.rx_attempts++;
		switch_mutex_unlock(faxg.mutex);
	}
	fax_session_end(sess, 0, error);
	fax_result_event(channel, session, sending, fs, &st, 0, file);
}

/*
 *    T.38: sofia's (a re-INVITE either way, the options in the channel's
 *    t38_options, the T38 application flags), its UDPTL packets as
 *    SFF_UDPTL_PACKET frames, as mod_spandsp has them
 */

#define T38_ASK_AFTER_MS 1000   /* our request no sooner (a re-INVITE
				   before the call's ACK: 491, sofia hangs
				   up) */
#define T38_TICK_MS 20          /* the fax machine's time in steps of */
#define T38_MAX_DATAGRAM 400    /* the longest UDPTL packet we take */

/* the fax machine over T.38: its clock a thread of its own (a read
   waits for the next packet), under a lock with the packets that come */
struct fax_t38 {
	switch_core_session_t *session;
	struct dmodem_fax *f;
	switch_mutex_t *lock;
	switch_thread_t *thread;
	volatile int stop;              /* the clock to end */
	volatile int done;              /* the fax call is over */
};

/* a UDPTL packet (pkt, len octets) to the session's channel */
static void t38_write(switch_core_session_t *session, const unsigned char *pkt,
		      int len)
{
	switch_frame_t wf = { 0 };

	wf.flags = SFF_UDPTL_PACKET | SFF_PROXY_PACKET;
	wf.packet = (void *)pkt;
	wf.packetlen = len;
	wf.buflen = len;
	switch_core_session_write_frame(session, &wf, SWITCH_IO_FLAG_NONE, 0);
}

/* a UDPTL packet of the fax machine's to the channel (ctx: the struct
   fax_t38) */
static void t38_send(void *ctx, const unsigned char *pkt, int len)
{
	struct fax_t38 *t = ctx;

	t38_write(t->session, pkt, len);
}

/* the clock: T38_TICK_MS at a time to the fax machine until it is done
   (the read that waits broken then) or told to stop */
static void *SWITCH_THREAD_FUNC t38_clock(switch_thread_t *thread, void *obj)
{
	struct fax_t38 *t = obj;
	switch_timer_t timer = { 0 };
	int n = DMODEM_RATE / 1000 * T38_TICK_MS;

	(void)thread;
	if (switch_core_timer_init(&timer, "soft", T38_TICK_MS, n, NULL) !=
	    SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(t->lock);
		dmodem_fax_hangup(t->f);
		switch_mutex_unlock(t->lock);
		t->done = 1;
		switch_core_session_kill_channel(t->session, SWITCH_SIG_BREAK);
		return NULL;
	}
	while (!t->stop) {
		struct dmodem_fax_status st;
		switch_mutex_lock(t->lock);
		dmodem_fax_t38_time(t->f, n);
		dmodem_fax_status(t->f, &st);
		switch_mutex_unlock(t->lock);
		if (st.done) {
			t->done = 1;
			switch_core_session_kill_channel(t->session,
							 SWITCH_SIG_BREAK);
			break;
		}
		switch_core_timer_next(&timer);
	}
	switch_core_timer_destroy(&timer);
	return NULL;
}

/* our side of T.38 into *o (the other end's address in it left as it
   is): version, the fax's top rate, TCF made locally (local_tcf) or
   sent, our longest datagram, T38FaxUdpEC udp_ec (NULL: none) */
static void t38_ours(switch_t38_options_t *o, int version, int max_bps,
		     const char *udp_ec, int local_tcf)
{
	o->T38FaxVersion = (uint16_t)version;
	o->T38MaxBitRate = max_bps > 0 && max_bps < 14400 ? max_bps : 14400;
	o->T38FaxFillBitRemoval = SWITCH_FALSE;
	o->T38FaxTranscodingMMR = SWITCH_FALSE;
	o->T38FaxTranscodingJBIG = SWITCH_FALSE;
	o->T38FaxRateManagement = local_tcf ? "localTCF" : "transferredTCF";
	o->T38FaxMaxBuffer = 2000;
	o->T38FaxMaxDatagram = T38_MAX_DATAGRAM;
	o->T38FaxUdpEC = udp_ec;
	o->T38VendorInfo = "0 0 0";
}

/* the T38FaxUdpEC of an error recovery */
static const char *t38_ec_name(enum dmodem_t38_ec ec)
{
	return ec == DMODEM_T38_EC_FEC ? "t38UDPFEC" :
		ec == DMODEM_T38_EC_REDUNDANCY ? "t38UDPRedundancy" : NULL;
}

/* the other end's T.38 (its options, as sofia has them): the version
   (ours at most), the error recovery, the longest datagram and its
   T38FaxRateManagement localTCF (UDPTL: none is transferredTCF) */
static void t38_theirs(const switch_t38_options_t *o, int version,
		       int *ver, enum dmodem_t38_ec *ec, int *max_datagram,
		       int *local_tcf)
{
	*ver = o->T38FaxVersion < version ? o->T38FaxVersion : version;
	*ec = !o->T38FaxUdpEC ? DMODEM_T38_EC_NONE :
		!strcasecmp(o->T38FaxUdpEC, "t38UDPFEC") ? DMODEM_T38_EC_FEC :
		!strcasecmp(o->T38FaxUdpEC, "t38UDPRedundancy") ?
		DMODEM_T38_EC_REDUNDANCY : DMODEM_T38_EC_NONE;
	*max_datagram = (int)o->T38FaxMaxDatagram;
	*local_tcf = o->T38FaxRateManagement &&
		!strcasecmp(o->T38FaxRateManagement, "localTCF");
}

/* T.38 for the call: fax-t38, and fax_enable_t38 not false (the call's
   variable, as mod_spandsp has it); then it is true (without it sofia
   refuses an offer) */
static int t38_allowed(switch_channel_t *channel, const struct dmbridge_fax *fs)
{
	const char *v = switch_channel_get_variable(channel, "fax_enable_t38");

	if (!fs->t38 || (v && !switch_true(v)))
		return 0;
	if (!v)
		switch_channel_set_variable(channel, "fax_enable_t38", "true");
	return 1;
}

/* a request for T.38 to the session's other end (version 0, T38MaxBitRate
   max_bps): the re-INVITE */
static void t38_request(switch_core_session_t *session, int max_bps)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_core_session_message_t msg = { 0 };
	switch_t38_options_t *o = switch_core_session_alloc(session, sizeof(*o));

	t38_ours(o, 0, max_bps, "t38UDPRedundancy", 0);
	switch_channel_set_private(channel, "t38_options", o);
	switch_channel_set_app_flag_key("T38", channel, CF_APP_T38_REQ);
	msg.from = __FILE__;
	msg.message_id = SWITCH_MESSAGE_INDICATE_REQUEST_IMAGE_MEDIA;
	switch_core_session_receive_message(session, &msg);
}

/* T.38 is on for the session (CF_APP_T38 up, its options o): our
   request's answer (asked) to the UDPTL mode, or the other end's offer
   answered with our side (version ours, at most 3; its rate management
   if local_ok, the fax machine's, which makes the TCF itself, else
   transferredTCF); *ver, *ec, *max_datagram and *local_tcf what the two
   ends agreed */
static void t38_accept(switch_core_session_t *session, switch_t38_options_t *o,
		       int asked, int max_bps, int local_ok, int *ver,
		       enum dmodem_t38_ec *ec, int *max_datagram,
		       int *local_tcf)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_core_session_message_t msg = { 0 };

	if (asked) {
		t38_theirs(o, 0, ver, ec, max_datagram, local_tcf);
		msg.message_id = SWITCH_MESSAGE_INDICATE_UDPTL_MODE;
	} else {
		t38_theirs(o, 3, ver, ec, max_datagram, local_tcf);
		if (!local_ok)
			*local_tcf = 0;
		t38_ours(o, *ver, max_bps, t38_ec_name(*ec), *local_tcf);
		msg.message_id = SWITCH_MESSAGE_INDICATE_T38_DESCRIPTION;
	}
	switch_channel_set_app_flag_key("T38", channel, CF_APP_T38_NEGOTIATED);
	msg.from = __FILE__;
	switch_core_session_receive_message(session, &msg);
}

/* the phase or the page count changed since *phase, *pages: the log
   line (option d) and the event (option s) */
static void fax_progress(switch_channel_t *channel, const struct fax_run *ro,
			 int session, enum dmodem_fax_dir dir,
			 const struct dmodem_fax_status *st, const char *file,
			 const char **phase, int *pages)
{
	if (!st->phase ||
	    (*phase && !strcmp(*phase, st->phase) && st->pages == *pages))
		return;
	if (ro->debug)
		switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
				  SWITCH_LOG_INFO, "dmodem fax %d: %s\n",
				  session, st->phase);
	if (ro->status_events)
		fax_status_event(channel, session, dir == DMODEM_FAX_SEND, st,
				 file);
	*phase = st->phase;
	*pages = st->pages;
}

/* a fax call on the line until it ends; -1 if the channel hung up.

   With T.38 (t38_allowed(), not option F) the fax goes over to it when
   the channel does, before a page has gone (the fax machine anew on
   UDPTL, its time by the clock): a receiver asks for it as rxfax does
   when told to (after T38_ASK_AFTER_MS), and a sender with option z or
   T; then it waits for the answer (fax-t38-timeout ms at most, silence
   on the line) before it starts on the audio; a sender takes it when the
   other end asks (an offer that came before, the channel's T.38 flag up,
   too).  Option T: no T.38, no fax.  The results in the variables, the
   totals and the result event */
static int run_fax(struct line *l, enum dmodem_fax_dir dir, const char *file,
		   const struct dmbridge_fax *fs, const struct fax_run *ro)
{
	struct dmodem_fax_config cfg = { 0 };
	struct dmodem_fax_status st = { 0 };
	struct dmodem_fax *f;
	struct fax_t38 t = { 0 };
	struct fax_session *sess;
	switch_core_session_t *session = l->session;
	switch_channel_t *channel = l->channel;
	switch_time_t asked = switch_micro_time_now();
	const char *phase = NULL;
	int res = 0, t38 = 0, ask = 0, asking = 0, pages = 0;
	int sending = dir == DMODEM_FAX_SEND;
	int id = fax_session_next();
	int may_switch = !ro->audio_only && t38_allowed(channel, fs);

	cfg.law = l->law;
	cfg.dir = dir;
	cfg.file = file;
	cfg.ident = fs->ident;
	cfg.header = fs->header[0] ? fs->header : NULL;
	cfg.max_bps = fs->max_bps;
	cfg.min_bps = fs->min_bps;
	cfg.no_ecm = !fs->ecm;
	cfg.modems = fs->modems;
	switch_channel_set_variable(channel, "dmodem_fax_file", file);
	if (fs->res_vars)
		switch_channel_set_variable(channel, "fax_filename", file);
	if (ro->need_t38 && !may_switch) {
		switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
				  SWITCH_LOG_WARNING,
				  "dmodem fax: T.38 needed, and the call "
				  "cannot have it\n");
		fax_failed(channel, fs, "T38", "no T.38", id, sending, file,
			   NULL);
		return 0;
	}
	f = dmodem_fax_create(&cfg);
	if (!f) {
		switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
				  SWITCH_LOG_WARNING,
				  "dmodem: cannot %s fax file %s\n",
				  sending ? "read" : "use", file);
		fax_failed(channel, fs, "DOCUMENT", "no document", id, sending,
			   file, NULL);
		return 0;
	}
	sess = fax_session_add(channel, id, sending, file, fs->ident);
	switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
			  SWITCH_LOG_INFO, "dmodem fax %d: %s %s\n", id,
			  sending ? "sending" : "receiving", file);
	if (may_switch) {
		/* sofia waits for this to take an offer */
		switch_channel_set_app_flag_key("T38", channel,
						CF_APP_T38_POSSIBLE);
		/* a receiver asks, a sender with z or T (silence on the
		   line till then) */
		ask = asking = (!sending || ro->ask_t38 || ro->need_t38) &&
			!switch_channel_test_app_flag_key("T38", channel,
							  CF_APP_T38) &&
			!switch_channel_get_private(channel, "t38_options");
	}
	for (;;) {
		if (ask && !switch_channel_test_app_flag_key("T38", channel,
							     CF_APP_T38) &&
		    switch_micro_time_now() - asked >
		    (switch_time_t)T38_ASK_AFTER_MS * 1000) {
			t38_request(session, fs->max_bps);
			ask = 0;
			asked = switch_micro_time_now();
			switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
					  SWITCH_LOG_INFO,
					  "dmodem fax: T.38 asked for\n");
		}
		if (may_switch && !t38 &&
		    switch_channel_test_app_flag_key("T38", channel, CF_APP_T38)) {
			/* T.38: our request's answer, or the other end's
			   offer (answered: our side in its options) */
			switch_t38_options_t *o =
				switch_channel_get_private(channel, "t38_options");
			int max_datagram;
			if (!o) {
				may_switch = asking = 0;
				continue;
			}
			dmodem_fax_destroy(f);
			t38_accept(session, o, asking && !ask, fs->max_bps, 1,
				   &cfg.t38_version, &cfg.t38_ec, &max_datagram,
				   &cfg.t38_local_tcf);
			cfg.t38 = 1;
			cfg.t38_max_datagram = max_datagram;
			t.session = session;
			cfg.t38_send = t38_send;
			cfg.t38_ctx = &t;
			f = dmodem_fax_create(&cfg);
			if (!f) {
				switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
						  SWITCH_LOG_WARNING,
						  "dmodem: cannot %s fax file %s\n",
						  sending ? "read" : "use", file);
				switch_channel_clear_app_flag_key("T38", channel,
					CF_APP_T38_POSSIBLE);
				fax_failed(channel, fs, "DOCUMENT", "no document",
					   id, sending, file, sess);
				return 0;
			}
			t.f = f;
			switch_mutex_init(&t.lock, SWITCH_MUTEX_NESTED,
					  switch_core_session_get_pool(session));
			switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
					  SWITCH_LOG_INFO,
					  "dmodem fax: T.38 (version %d, %s:%d%s%s)\n",
					  cfg.t38_version,
					  switch_str_nil(o->remote_ip),
					  o->remote_port,
					  cfg.t38_ec == DMODEM_T38_EC_FEC ? ", FEC" :
					  cfg.t38_ec == DMODEM_T38_EC_REDUNDANCY ?
					  ", redundancy" : "",
					  cfg.t38_local_tcf ? ", local TCF" : "");
			t38 = 1;
			ask = asking = may_switch = 0;
			{
				switch_threadattr_t *attr = NULL;
				switch_memory_pool_t *pool =
					switch_core_session_get_pool(session);
				switch_threadattr_create(&attr, pool);
				switch_threadattr_stacksize_set(attr,
					SWITCH_THREAD_STACKSIZE);
				if (switch_thread_create(&t.thread, attr, t38_clock,
							 &t, pool) !=
				    SWITCH_STATUS_SUCCESS) {
					t.thread = NULL;
					dmodem_fax_hangup(f);
					break;
				}
			}
		} else if (asking && !ask &&
			   (switch_channel_test_app_flag_key("T38", channel,
							     CF_APP_T38_FAIL) ||
			    switch_micro_time_now() - asked >
			    (switch_time_t)fs->t38_timeout * 1000)) {
			/* refused, or no answer: on the audio (option T: no
			   fax) */
			asking = 0;
			if (ro->need_t38) {
				switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
						  SWITCH_LOG_WARNING,
						  "dmodem fax: no T.38\n");
				dmodem_fax_destroy(f);
				switch_channel_clear_app_flag_key("T38", channel,
					CF_APP_T38_POSSIBLE);
				fax_failed(channel, fs, "T38", "no T.38", id,
					   sending, file, sess);
				return 0;
			}
		}
		if (t38) {
			/* the packets that come (a read waits for the next;
			   the clock breaks it when the fax is done) */
			switch_frame_t *fr = NULL;
			switch_status_t s;
			if (t.done)
				break;
			s = switch_channel_ready(channel) ?
				switch_core_session_read_frame(session, &fr,
					SWITCH_IO_FLAG_NONE, 0) :
				SWITCH_STATUS_FALSE;
			if (!SWITCH_READ_ACCEPTABLE(s)) {
				switch_mutex_lock(t.lock);
				dmodem_fax_hangup(f);
				switch_mutex_unlock(t.lock);
				res = -1;
				break;
			}
			switch_mutex_lock(t.lock);
			if (fr && switch_test_flag(fr, SFF_UDPTL_PACKET) &&
			    fr->packet && fr->packetlen > 0)
				dmodem_fax_t38_rx(f, fr->packet,
						  (int)fr->packetlen);
			dmodem_fax_status(f, &st);
			switch_mutex_unlock(t.lock);
			fax_session_update(sess, &st, t38);
			fax_progress(channel, ro, id, dir, &st, file, &phase,
				     &pages);
			continue;
		}
		/* the audio (T.38 asked for: silence, the fax machine
		   waits) */
		if (asking ? line_step(l, silence_fn, l) < 0 :
		    line_step(l, fax_fn, f) < 0) {
			dmodem_fax_hangup(f);
			res = -1;
			break;
		}
		dmodem_fax_status(f, &st);
		fax_session_update(sess, &st, t38);
		fax_progress(channel, ro, id, dir, &st, file, &phase, &pages);
		if (may_switch && (st.pages || st.complete)) {
			/* a page has gone on audio: it stays (sofia refuses
			   an offer now) */
			switch_channel_clear_app_flag_key("T38", channel,
							  CF_APP_T38_POSSIBLE);
			may_switch = 0;
		}
		if (st.done)
			break;
	}
	if (t.thread) {
		switch_status_t ts;
		t.stop = 1;
		switch_thread_join(&ts, t.thread);
	}
	dmodem_fax_status(f, &st);
	dmodem_fax_destroy(f);
	switch_channel_clear_app_flag_key("T38", channel, CF_APP_T38_POSSIBLE);
	switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
			  SWITCH_LOG_INFO,
			  "dmodem fax %s: %s, %d pages at %d bit/s%s%s, remote '%s'\n",
			  sending ? "sent" : "received",
			  st.result, st.pages, st.bps, st.ecm ? " (ECM)" : "",
			  t38 ? " over T.38" : "", st.remote_ident);
	fax_variables(channel, fs, &st, t38, id);
	fax_session_end(sess, st.ok, st.error);
	fax_result_event(channel, id, sending, fs, &st, t38, file);
	return res;
}

/*
 *    the applications
 */

#define DMODEM_SYNTAX "[profile][,o]"
#define DMODEM_DESC \
	"Answers the call with a software modem (V.21 to V.34, V.90 as the\n" \
	"digital modem); once connected, the data goes to the TCP server\n" \
	"(mode tcp) or the program on a pty (mode exec) of the profile in\n" \
	"dmodem.conf (\"default\" if none is given).  o, after a comma or a\n" \
	"space: originate, the modem calls instead of answering.  Sets\n" \
	"dmodem_status (NOCARRIER, REMOTE, LOCAL, HANGUP, FAX or ERROR) and\n" \
	"dmodem_rate (transmit/receive bit/s).  The channel should be G.711\n" \
	"end to end, without echo cancellation, jitter buffer or silence\n" \
	"suppression.\n"

/* dmodem [profile][,o]: the modem on the channel until the call, the
   session or the time to connect ends (a calling fax machine goes to
   run_fax()); dmodem_status and dmodem_rate set */
SWITCH_STANDARD_APP(dmodem_function)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	struct profile p;
	struct line l;
	struct dmbridge_call c;
	enum dmodem_law law;
	char *argv[3] = { 0 }, *mydata, name[64];
	const char *profile, *status = "ERROR";
	int orig, line_ok = 0, t38_fax = 0, t38_ok;
	/* a DSVD voice channel's leg */
	struct ext_leg *dsvd = switch_core_session_alloc(session,
							 sizeof(*dsvd));

	dmbridge_call_init(&c);
	mydata = switch_core_session_strdup(session, data ? data : "");
	/* "profile o" or "profile,o" (no space to quote in an originate) */
	for (char *ch = mydata; *ch; ch++)
		if (*ch == ',')
			*ch = ' ';
	switch_separate_string(mydata, ' ', argv, 3);
	profile = !zstr(argv[0]) ? argv[0] : "default";
	orig = argv[1] && strchr(argv[1], 'o');
	if (load_profile(profile, &p))
		goto out;

	if (switch_channel_answer(channel) != SWITCH_STATUS_SUCCESS) {
		status = "HANGUP";
		goto out;
	}
	if (line_open(&l, session, p.b.law, p.jb_ms, 0))
		goto out;
	line_ok = 1;
	/* transcoded: whatever law the network has, the modem does not see
	   its octets (no V.90) */
	law = l.linear ? DMODEM_LAW_UNKNOWN : l.law;

	switch_copy_string(name, switch_channel_get_name(channel),
			   sizeof(name));
#ifdef DMODEM_DIAG
	/* the debug line's modulation for this call (docs/debug-line.md) */
	dmbridge_diag_init(&p.b, switch_channel_get_variable(channel,
							      "dmodem_diag_init"));
#endif
	if (dmbridge_call_start(&c, &host, session, &p.b, name, law, orig))
		goto out;
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem %s (profile %s, %s%s)\n",
			  orig ? "calling" : "answering", profile,
			  law == DMODEM_LAW_ALAW ? "PCMA" : "PCMU",
			  l.linear ? " transcoded" : "");
	/* a T.38 offer before the modems are connected: a fax machine (a
	   gateway's), taken (sofia waits for the flag to take it) */
	t38_ok = !orig && p.b.fax.on && t38_allowed(channel, &p.b.fax);
	if (t38_ok)
		switch_channel_set_app_flag_key("T38", channel,
						CF_APP_T38_POSSIBLE);

	for (;;) {
		enum dmbridge_event ev;
		int n = line_step(&l, modem_fn, c.d);

		if (n < 0) {
			c.status = "HANGUP";
			break;
		}
		if (dsvd->thread) {
			/* the DSVD leg: gone (the voice channel closed), or
			   its speech both ways */
			if (dsvd->gone) {
				ext_stop(dsvd);
				dmbridge_dsvd_close(&c);
			} else if (dsvd->ready) {
				dsvd_move(&c, dsvd, n);
			}
		}
		if (t38_ok && !c.online &&
		    switch_channel_test_app_flag_key("T38", channel, CF_APP_T38)) {
			t38_fax = 1;
			c.status = "FAX";
			ev = DMBRIDGE_FAX;
		} else {
			ev = dmbridge_call_step(&c, n);
		}
		if (ev == DMBRIDGE_VOICE) {
			/* a person: to the extension until its leg is over,
			   then the modem answers */
			struct ext_leg *e = switch_core_session_alloc(session,
								sizeof(*e));
			int r = ext_start(session, p.b.voice, e) ? 1 :
				voice_leg(&l, &c, e);
			ext_stop(e);
			if (r < 0) {
				c.status = "HANGUP";
				break;
			}
			if (dmbridge_call_resume(&c))
				break;
			continue;
		}
		if (ev == DMBRIDGE_DSVD_OPEN && !dsvd->thread) {
			/* a DSVD or ASVD caller's voice channel: its leg to
			   the extension */
			if (ext_start(session, p.b.voice, dsvd))
				dmbridge_dsvd_close(&c);
			continue;
		}
		if (ev == DMBRIDGE_DSVD_CLOSED) {
			ext_stop(dsvd);
			continue;
		}
		if (ev == DMBRIDGE_CONNECTED) {
			const char *cid = switch_channel_get_variable(channel,
							"caller_id_number");
			const char *dialed = switch_channel_get_variable(
				channel, "destination_number");
			/* the address the call came from by SIP: the BBS
			   places a caller with no caller ID by it */
			const char *peer = switch_channel_get_variable(channel,
							"sip_network_ip");
			const char *codec = switch_channel_get_variable(channel,
							"read_codec");
			const char *cname = switch_channel_get_variable(channel,
							"caller_id_name");
			char connected[24];
			const char *env[] = {
				"DMODEM_CHANNEL", name,
				"DMODEM_UUID", switch_core_session_get_uuid(session),
				"DMODEM_PROFILE", profile,
				"DMODEM_RATE", c.rate,
				"DMODEM_MODULATION", c.modulation,
				"DMODEM_PROTOCOL", c.protocol,
				"DMODEM_COMPRESSION", c.compression,
				"DMODEM_CALLERID", cid ? cid : "",
				"DMODEM_DIALED", dialed ? dialed : "",
				"DMODEM_CONNECTED", connected,
				"DMODEM_PEER", peer ? peer : "",
				"DMODEM_CODEC", codec ? codec : "",
				"DMODEM_CALLERNAME", cname ? cname : "",
				NULL
			};
			snprintf(connected, sizeof(connected), "%lld",
				 (long long)time(NULL));
			switch_channel_set_variable(channel, "dmodem_rate",
						    c.rate);
			switch_channel_set_variable(channel,
				"dmodem_modulation", c.modulation);
			switch_channel_set_variable(channel,
				"dmodem_protocol", c.protocol);
			switch_channel_set_variable(channel,
				"dmodem_compression", c.compression);
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
					  SWITCH_LOG_INFO,
					  "dmodem connected at %s bit/s\n", c.rate);
			if (t38_ok)
				switch_channel_clear_app_flag_key("T38", channel,
					CF_APP_T38_POSSIBLE);
			ev = dmbridge_call_serve(&c, env);
		}
		if (ev == DMBRIDGE_FAX) {
			/* a fax machine calling: a fax receiver instead of
			   the modem */
			char path[1024];
			struct fax_run ro;
			switch_dir_make_recursive(p.b.fax.dir,
				SWITCH_DEFAULT_DIR_PERMS,
				switch_core_session_get_pool(session));
			fax_file_name(session, p.b.fax.dir, path, sizeof(path));
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
					  SWITCH_LOG_INFO,
					  "dmodem: a fax machine is calling%s\n",
					  t38_fax ? " (T.38)" : "");
			faxopt_apply(channel, &p.b.fax);
			if (fax_run_options(channel, &ro))
				memset(&ro, 0, sizeof(ro));
			run_fax(&l, DMODEM_FAX_RECEIVE, path, &p.b.fax, &ro);
			break;
		}
		if (ev == DMBRIDGE_END)
			break;
	}
	ext_stop(dsvd);
	if (dmbridge_call_hangup(&c)) {
		/* the line kept until the modem's goodbye (the link's DISC,
		   V.34's cleardown) is out, or the channel goes (issue
		   #294) */
		int n;
		while ((n = line_step(&l, modem_fn, c.d)) > 0 &&
		       dmbridge_call_drain(&c, n))
			;
	}
	status = c.status;
	if (t38_ok)
		switch_channel_clear_app_flag_key("T38", channel,
						  CF_APP_T38_POSSIBLE);
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem done: %s\n", status);
#ifdef DMODEM_DIAG
	{
		/* the call's statistics, also for a call that did not
		   connect (docs/debug-line.md) */
		char stats[1024];
		dmbridge_stats_text(&c, 1, stats, sizeof(stats));
		switch_channel_set_variable(channel, "dmodem_stats", stats);
	}
#endif

out:
	dmbridge_call_end(&c);
	if (line_ok)
		line_close(&l);
	switch_channel_set_variable(channel, "dmodem_status", status);
}

#define FAX_SYNTAX "<file>[&file2...] [ident]"

/* dmodem_send_fax / dmodem_receive_fax <file> [ident] in direction dir:
   the settings of <settings>, then the channel's (faxopt_apply()), then
   ident; the options of dmodem_fax_options */
static void fax_app(switch_core_session_t *session, const char *data,
		    enum dmodem_fax_dir dir)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	struct dmbridge_fax fs;
	struct fax_run ro;
	struct line l;
	char *argv[3] = { 0 }, *mydata;
	int argc, jb_ms;

	mydata = switch_core_session_strdup(session, data ? data : "");
	/* the file, the rest the ident (it may have spaces) */
	argc = switch_separate_string(mydata, ' ', argv, 2);
	if (argc < 1 || zstr(argv[0])) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem fax: a file name is needed\n");
		switch_channel_set_variable(channel, "dmodem_fax_status",
					    "FAILED");
		return;
	}
	load_fax_settings(&fs, &jb_ms);
	faxopt_apply(channel, &fs);
	if (argc > 1 && !zstr(argv[1]))
		switch_copy_string(fs.ident, argv[1], sizeof(fs.ident));
	if (fax_run_options(channel, &ro)) {
		switch_channel_set_variable(channel, "dmodem_fax_status",
					    "FAILED");
		return;
	}
	if (switch_channel_answer(channel) != SWITCH_STATUS_SUCCESS)
		return;
	if (line_open(&l, session, DMODEM_LAW_UNKNOWN, jb_ms, 0)) {
		switch_channel_set_variable(channel, "dmodem_fax_status",
					    "FAILED");
		return;
	}
	run_fax(&l, dir, argv[0], &fs, &ro);
	line_close(&l);
}

/* dmodem_send_fax */
SWITCH_STANDARD_APP(send_fax_function)
{
	fax_app(session, data, DMODEM_FAX_SEND);
}

/* dmodem_receive_fax */
SWITCH_STANDARD_APP(receive_fax_function)
{
	fax_app(session, data, DMODEM_FAX_RECEIVE);
}

/*
 *    dmodem_fax_detect: a fax machine that calls (its CNG, or its request
 *    for T.38) found before the call goes to a person or to an IVR, in
 *    the application or in the background (a media bug)
 */

#define DETECT_SYNTAX "[seconds] [options]"

/* the detection's end: what (CNG or T38) in dmodem_fax_detected, the
   extension in dmodem_fax_exten, and the event dmodem::faxdetect */
static void fax_detected(switch_channel_t *channel, const char *what)
{
	switch_caller_profile_t *cp = switch_channel_get_caller_profile(channel);
	switch_event_t *ev;

	switch_channel_set_variable(channel, "dmodem_fax_detected", what);
	if (strcmp(what, "NONE") && cp)
		switch_channel_set_variable(channel, "dmodem_fax_exten",
					    cp->destination_number);
	if (switch_event_create_subclass(&ev, SWITCH_EVENT_CUSTOM,
					 EVENT_FAX_DETECT) ==
	    SWITCH_STATUS_SUCCESS) {
		switch_channel_event_set_data(channel, ev);
		switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
					       "Fax-Detected", what);
		switch_event_fire(&ev);
	}
}

/* T.38 requests heard for the call: fax-t38 and fax_enable_t38 not
   false (then true), and sofia takes the offer (CF_APP_T38_POSSIBLE)
   for the fax application to answer; 1 if so */
static int detect_t38_on(switch_channel_t *channel)
{
	struct dmbridge_fax fs;
	int jb_ms;

	load_fax_settings(&fs, &jb_ms);
	if (!t38_allowed(channel, &fs))
		return 0;
	switch_channel_set_app_flag_key("T38", channel, CF_APP_T38_POSSIBLE);
	return 1;
}

/* the line's frames through the detector, and silence or the ring tone
   back (obj: struct detect_line) */
struct detect_line {
	struct dmodem_faxdetect *d;
	int heard;
	int ring;               /* the ring tone to the caller */
	long rung;              /* its samples so far */
};

/* line_fn of the detection (linear samples) */
static void detect_fn(void *obj, const void *in, void *out, int n, int linear)
{
	struct detect_line *dl = obj;
	int16_t *pcm = out;
	int k;

	(void)linear;
	if (dl->d && !dl->heard &&
	    dmodem_faxdetect_process(dl->d, in, n))
		dl->heard = 1;
	for (k = 0; k < n; k++, dl->rung++) {
		double t = (double)dl->rung / DMODEM_RATE;
		/* 440 + 480 Hz, 2 s on and 4 s off */
		pcm[k] = dl->ring && dl->rung % (6 * DMODEM_RATE) <
			2 * DMODEM_RATE ? (int16_t)(2000 *
			(sin(2 * M_PI * 440 * t) + sin(2 * M_PI * 480 * t))) :
			0;
	}
}

/* listens on the line (linear) for up to ms: "CNG" when the detector
   heard a fax machine's tone (unless no_cng), "T38" when the other end
   asked for T.38 (unless no_t38; the fax application answers the
   request), "NONE" when the time ended, NULL when the channel hung up;
   ring: the ring tone to the caller meanwhile */
static const char *fax_listen(struct line *l, long ms, int no_cng, int no_t38,
			      int ring)
{
	struct detect_line dl = { 0 };
	switch_time_t start = switch_micro_time_now();
	const char *what = "NONE";

	dl.d = no_cng ? NULL : dmodem_faxdetect_create(DMODEM_LAW_ULAW);
	dl.ring = ring;
	for (;;) {
		if (!no_t38 && switch_channel_test_app_flag_key("T38",
				l->channel, CF_APP_T38)) {
			what = "T38";
			break;
		}
		if (dl.heard) {
			what = "CNG";
			break;
		}
		if (switch_micro_time_now() - start >= (switch_time_t)ms * 1000)
			break;
		if (line_step(l, detect_fn, &dl) < 0) {
			what = NULL;
			break;
		}
	}
	if (dl.d)
		dmodem_faxdetect_destroy(dl.d);
	return what;
}

/* the state of a background detection (option b) */
struct fax_bg {
	switch_core_session_t *session;
	struct dmodem_faxdetect *cng;   /* the CNG detector, 8000 Hz */
	switch_audio_resampler_t *resampler;    /* to 8000 Hz */
	switch_time_t start;            /* when the listening started */
	long ms;                        /* how long it listens, 0: always */
	int no_cng, no_t38;             /* options t and c */
	int t38_on;                     /* we let sofia take an offer */
	const char *heard;              /* CNG or T38, once heard */
};

/* the media bug of a background detection: the caller's frames read;
   a fax heard, the call goes to the fax extension of its dialplan and
   context at that time (the transfer application, when the session's
   thread next takes its events: in a playback, a wait, between two
   applications) */
static switch_bool_t fax_bg_callback(switch_media_bug_t *bug, void *user_data,
				     switch_abc_type_t type)
{
	struct fax_bg *b = user_data;
	switch_channel_t *channel = switch_core_session_get_channel(b->session);
	switch_caller_profile_t *cp;
	switch_frame_t *fr;
	const char *what = NULL;

	switch (type) {
	case SWITCH_ABC_TYPE_CLOSE:
		if (b->cng)
			dmodem_faxdetect_destroy(b->cng);
		b->cng = NULL;
		if (b->resampler)
			switch_resample_destroy(&b->resampler);
		if (b->t38_on && !b->heard)
			switch_channel_clear_app_flag_key("T38", channel,
							  CF_APP_T38_POSSIBLE);
		if (switch_channel_get_private(channel, "dmodem_fax_bg") == bug)
			switch_channel_set_private(channel, "dmodem_fax_bg",
						   NULL);
		return SWITCH_TRUE;
	case SWITCH_ABC_TYPE_READ_REPLACE:
		break;
	default:
		return SWITCH_TRUE;
	}
	if (b->heard)
		return SWITCH_FALSE;
	if (b->ms > 0 && switch_micro_time_now() - b->start >
	    (switch_time_t)b->ms * 1000) {
		switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel),
				  SWITCH_LOG_INFO, "dmodem fax detect: the "
				  "background listening ended, no fax\n");
		return SWITCH_FALSE;
	}
	fr = switch_core_media_bug_get_read_replace_frame(bug);
	if (!b->no_t38 &&
	    switch_channel_test_app_flag_key("T38", channel, CF_APP_T38)) {
		what = "T38";
	} else if (!b->no_cng && b->cng && fr && fr->data && fr->samples > 0 &&
		   !switch_test_flag(fr, SFF_CNG)) {
		int16_t *pcm = fr->data;
		uint32_t n = fr->samples;
		if (fr->rate && fr->rate != DMODEM_RATE) {
			if (!b->resampler &&
			    switch_resample_create(&b->resampler, fr->rate,
						   DMODEM_RATE,
						   SWITCH_RECOMMENDED_BUFFER_SIZE,
						   SWITCH_RESAMPLE_QUALITY, 1) !=
			    SWITCH_STATUS_SUCCESS)
				b->resampler = NULL;
			if (!b->resampler)
				return SWITCH_TRUE;
			switch_resample_process(b->resampler, pcm, n);
			pcm = b->resampler->to;
			n = b->resampler->to_len;
		}
		if (dmodem_faxdetect_process(b->cng, pcm, (int32_t)n))
			what = "CNG";
	}
	if (!what)
		return SWITCH_TRUE;
	b->heard = what;
	cp = switch_channel_get_caller_profile(channel);
	switch_log_printf(SWITCH_CHANNEL_CHANNEL_LOG(channel), SWITCH_LOG_INFO,
			  "dmodem fax detect: %s in the background, to the "
			  "fax extension of %s\n", what,
			  cp ? switch_str_nil(cp->context) : "");
	fax_detected(channel, what);
	if (cp)
		switch_core_session_execute_application_async(b->session,
			"transfer", switch_core_session_sprintf(b->session,
			"fax %s %s", switch_str_nil(cp->dialplan),
			switch_str_nil(cp->context)));
	return SWITCH_FALSE;
}

/* the background detection on the session (it replaces one that is on):
   ms (0: always), options c and t, T.38 offers taken (t38_on); 0, or -1
   if the media bug did not start */
static int fax_bg_start(switch_core_session_t *session, long ms, int no_cng,
			int no_t38, int t38_on)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_media_bug_t *bug = switch_channel_get_private(channel,
							     "dmodem_fax_bg");
	struct fax_bg *b = switch_core_session_alloc(session, sizeof(*b));

	if (bug) {
		switch_channel_set_private(channel, "dmodem_fax_bg", NULL);
		switch_core_media_bug_remove(session, &bug);
	}
	b->session = session;
	b->start = switch_micro_time_now();
	b->ms = ms;
	b->no_cng = no_cng;
	b->no_t38 = no_t38;
	b->t38_on = t38_on;
	if (!no_cng && !(b->cng = dmodem_faxdetect_create(DMODEM_LAW_ULAW)))
		return -1;
	if (switch_core_media_bug_add(session, "dmodem_fax_detect", NULL,
				      fax_bg_callback, b, 0,
				      SMBF_READ_REPLACE | SMBF_NO_PAUSE,
				      &bug) != SWITCH_STATUS_SUCCESS) {
		if (b->cng)
			dmodem_faxdetect_destroy(b->cng);
		return -1;
	}
	switch_channel_set_private(channel, "dmodem_fax_bg", bug);
	return 0;
}

/* dmodem_fax_detect [seconds] [options]: a fax machine heard, the call
   to the fax extension; or NONE, the dialplan goes on.  Options: c (CNG
   only), t (T.38 only), n (no answer: early media), r (the ring tone
   meanwhile), x (no transfer), b (in the background) */
SWITCH_STANDARD_APP(detect_function)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_caller_profile_t *cp;
	struct line l;
	char *argv[3] = { 0 }, *mydata;
	const char *opts = "", *what, *o;
	double secs = 4;
	int no_cng = 0, no_t38 = 0, no_answer = 0, ring = 0, no_goto = 0;
	int bg = 0, t38_on = 0, jb_ms;
	struct dmbridge_fax fs;

	mydata = switch_core_session_strdup(session, data ? data : "");
	for (char *ch = mydata; *ch; ch++)
		if (*ch == ',')
			*ch = ' ';
	switch_separate_string(mydata, ' ', argv, 3);
	if (!zstr(argv[0]) && (sscanf(argv[0], "%lf", &secs) != 1 ||
			       secs < 0)) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem_fax_detect: bad time '%s'\n", argv[0]);
		secs = 4;
	}
	if (!zstr(argv[1]))
		opts = argv[1];
	for (o = opts; *o; o++) {
		switch (*o) {
		case 'c': no_t38 = 1; break;
		case 't': no_cng = 1; break;
		case 'n': no_answer = 1; break;
		case 'r': ring = 1; break;
		case 'x': no_goto = 1; break;
		case 'b': bg = 1; break;
		default:
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
					  SWITCH_LOG_WARNING,
					  "dmodem_fax_detect: bad options '%s'\n",
					  opts);
			return;
		}
	}
	if (no_cng && no_t38) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem_fax_detect: options c and t together\n");
		return;
	}
	if (secs == 0 && !bg)
		secs = 4;
	if ((no_answer ? switch_channel_pre_answer(channel) :
	     switch_channel_answer(channel)) != SWITCH_STATUS_SUCCESS)
		return;
	if (!no_t38)
		t38_on = detect_t38_on(channel);
	if (bg) {
		fax_detected(channel, "NONE");
		if (fax_bg_start(session, (long)(secs * 1000), no_cng, no_t38,
				 t38_on)) {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
					  SWITCH_LOG_WARNING,
					  "dmodem fax detect: no background "
					  "detection\n");
			return;
		}
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_INFO, "dmodem fax detect: "
				  "listening in the background\n");
		return;
	}
	load_fax_settings(&fs, &jb_ms);
	if (line_open(&l, session, DMODEM_LAW_UNKNOWN, jb_ms, 1))
		return;
	what = fax_listen(&l, (long)(secs * 1000), no_cng, no_t38, ring);
	line_close(&l);
	if (!what)
		return;
	if (t38_on && strcmp(what, "T38"))
		switch_channel_clear_app_flag_key("T38", channel,
						  CF_APP_T38_POSSIBLE);
	fax_detected(channel, what);
	if (!strcmp(what, "NONE")) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_INFO, "dmodem fax detect: no fax\n");
		return;
	}
	cp = switch_channel_get_caller_profile(channel);
	if (no_goto || !cp || !strcmp(cp->destination_number, "fax")) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_INFO, "dmodem fax detect: %s\n",
				  what);
		return;
	}
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem fax detect: %s, to the fax extension\n", what);
	switch_ivr_session_transfer(session, "fax", cp->dialplan, cp->context);
}

/*
 *    dmodem_fax_gateway: a T.38 gateway between the caller and a call it
 *    places, one leg on T.38 and the other on audio.  Each leg is read in
 *    a thread of its own (the caller's in the application's), as
 *    FreeSWITCH's bridge and mod_spandsp's gateway do; the shared state
 *    under a lock
 */

#define GATEWAY_SYNTAX "<dialstring> [timeout] [options]"

/* a leg of the gateway: its session, our L16 codec on its reads, what
   listens on its audio for a fax before T.38, and its T.38 state */
struct gw_leg {
	switch_core_session_t *s;
	switch_channel_t *ch;
	const char *who;                /* "caller" or "called" */
	switch_codec_t codec;
	int codec_ok;
	struct dmodem_faxdetect *cng;   /* its calling tone */
	struct dmodem_faxgw *ear;       /* its V.21 frames (status fax) */
	int heard;                      /* a fax heard on its audio */
	int asked;                      /* we asked it for T.38 */
	switch_time_t asked_at;
	int refused;                    /* it refused T.38 (or no answer) */
};

/* the gateway */
struct gw {
	struct gw_leg leg[2];
	switch_mutex_t *lock;
	struct dmodem_faxgw *g;         /* once a leg is on T.38 */
	int t38;                        /* that leg, -1 for none */
	int any_t38;
	struct dmodem_faxgw_status st;  /* the last status */
	struct dmbridge_fax fs;
	int no_ask, debug;
	volatile int stop;              /* a leg has gone */
};

/* a UDPTL packet of the gateway's to the T.38 leg (ctx: its session) */
static void gw_t38_send(void *ctx, const unsigned char *pkt, int len)
{
	t38_write(ctx, pkt, len);
}

/* the listeners of the leg freed */
static void gw_leg_free(struct gw_leg *l)
{
	if (l->cng)
		dmodem_faxdetect_destroy(l->cng);
	if (l->ear)
		dmodem_faxgw_destroy(l->ear);
	l->cng = NULL;
	l->ear = NULL;
}

/* the leg may go on T.38: not refused, fax_enable_t38 not false (then
   true), not failed */
static int gw_may_t38(struct gw_leg *l)
{
	const char *v = switch_channel_get_variable(l->ch, "fax_enable_t38");

	if (l->refused || (v && !switch_true(v)) ||
	    switch_channel_test_app_flag_key("T38", l->ch, CF_APP_T38_FAIL))
		return 0;
	if (!v)
		switch_channel_set_variable(l->ch, "fax_enable_t38", "true");
	return 1;
}

/* we ask leg l for T.38 */
static void gw_ask(struct gw *g, struct gw_leg *l)
{
	t38_request(l->s, g->fs.max_bps);
	l->asked = 1;
	l->asked_at = switch_micro_time_now();
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(g->leg[0].s),
			  SWITCH_LOG_INFO,
			  "dmodem_fax_gateway: T.38 asked of the %s\n", l->who);
}

/* leg i's T.38 state, in its own thread with the lock: its answer to our
   request, or its offer, puts the gateway between the legs; a refusal,
   or no answer in time, is noted */
static void gw_negotiate(struct gw *g, int i)
{
	struct gw_leg *l = &g->leg[i], *other = &g->leg[1 - i];
	struct dmodem_faxgw_config c = { 0 };
	switch_t38_options_t *o;
	int ver, max_datagram, local_tcf;
	enum dmodem_t38_ec ec;

	if (g->t38 < 0 &&
	    switch_channel_test_app_flag_key("T38", l->ch, CF_APP_T38) &&
	    (o = switch_channel_get_private(l->ch, "t38_options"))) {
		/* (the gateway passes the TCF through: transferredTCF) */
		t38_accept(l->s, o, l->asked, g->fs.max_bps, 0, &ver, &ec,
			   &max_datagram, &local_tcf);
		c.law = DMODEM_LAW_ULAW;
		c.t38_version = ver;
		c.t38_ec = ec;
		c.t38_max_datagram = max_datagram;
		c.t38_send = gw_t38_send;
		c.t38_ctx = l->s;
		c.no_ecm = !g->fs.ecm;
		c.max_bps = g->fs.max_bps < 14400 ? g->fs.max_bps : 0;
		if (!(g->g = dmodem_faxgw_create(&c))) {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(l->s),
					  SWITCH_LOG_WARNING,
					  "dmodem_fax_gateway: no memory\n");
			g->stop = 1;
			return;
		}
		g->t38 = i;
		g->any_t38 = 1;
		g->leg[0].asked = g->leg[1].asked = 0;
		gw_leg_free(&g->leg[0]);
		gw_leg_free(&g->leg[1]);
		/* the other leg's offers refused from now on */
		switch_channel_clear_app_flag_key("T38", other->ch,
						  CF_APP_T38_POSSIBLE);
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(g->leg[0].s),
				  SWITCH_LOG_INFO,
				  "dmodem_fax_gateway: T.38 on the %s (version "
				  "%d, %s:%d), the %s on audio\n", l->who, ver,
				  switch_str_nil(o->remote_ip), o->remote_port,
				  other->who);
		return;
	}
	if (l->asked &&
	    (switch_channel_test_app_flag_key("T38", l->ch, CF_APP_T38_FAIL) ||
	     switch_micro_time_now() - l->asked_at >
	     (switch_time_t)g->fs.t38_timeout * 1000)) {
		l->asked = 0;
		l->refused = 1;
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(g->leg[0].s),
				  SWITCH_LOG_INFO,
				  "dmodem_fax_gateway: the %s refused T.38\n",
				  l->who);
	}
}

/* the leg's audio (n linear samples) heard for a fax: its CNG, its V.21
   frames */
static void gw_listen(struct gw *g, struct gw_leg *l, const int16_t *pcm,
		      int n)
{
	int16_t scratch[LINE_MAX_SAMPLES];
	struct dmodem_faxgw_status st;

	if (l->heard || n <= 0)
		return;
	if (n > LINE_MAX_SAMPLES)
		n = LINE_MAX_SAMPLES;
	if (l->cng && dmodem_faxdetect_process(l->cng, pcm, n))
		l->heard = 1;
	if (l->ear) {
		dmodem_faxgw_process(l->ear, pcm, scratch, n);
		dmodem_faxgw_status(l->ear, &st);
		if (st.fax)
			l->heard = 1;
	}
	if (l->heard)
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(g->leg[0].s),
				  SWITCH_LOG_INFO,
				  "dmodem_fax_gateway: a fax on the %s's audio\n",
				  l->who);
}

/* the frames of leg i until a leg goes: through to the other leg (no
   T.38), into the gateway (i on T.38), or through it (the other leg on
   T.38) */
static void gw_run(struct gw *g, int i)
{
	struct gw_leg *l = &g->leg[i], *other = &g->leg[1 - i];
	static const int16_t zeros[LINE_MAX_SAMPLES];
	int16_t out[LINE_MAX_SAMPLES];
	int k;

	while (!g->stop && switch_channel_ready(l->ch)) {
		switch_frame_t *f = NULL;
		switch_status_t s = switch_core_session_read_frame(l->s, &f,
			SWITCH_IO_FLAG_NONE, 0);
		int cng, n;

		if (!SWITCH_READ_ACCEPTABLE(s) || g->stop)
			break;
		cng = !f || switch_test_flag(f, SFF_CNG) || !f->data ||
			!f->datalen;
		switch_mutex_lock(g->lock);
		gw_negotiate(g, i);
		if (g->t38 == i) {
			/* the T.38 leg's packets */
			if (f && switch_test_flag(f, SFF_UDPTL_PACKET) &&
			    f->packet && f->packetlen > 0)
				dmodem_faxgw_t38_rx(g->g, f->packet,
						    (int)f->packetlen);
		} else if (f && !switch_test_flag(f, SFF_UDPTL_PACKET)) {
			n = cng ? (f && f->samples ? (int)f->samples : 160) :
				(int)f->datalen / 2;
			if (n > LINE_MAX_SAMPLES)
				n = LINE_MAX_SAMPLES;
			if (g->t38 == 1 - i) {
				/* the audio leg through the gateway, a frame
				   out for each in */
				switch_frame_t wf = { 0 };
				dmodem_faxgw_process(g->g, cng ? zeros :
						     f->data, out, n);
				wf.codec = &l->codec;
				wf.data = out;
				wf.datalen = (uint32_t)n * 2;
				wf.buflen = sizeof(out);
				wf.samples = (uint32_t)n;
				wf.rate = DMODEM_RATE;
				switch_core_session_write_frame(l->s, &wf,
					SWITCH_IO_FLAG_NONE, 0);
			} else if (!cng) {
				/* no T.38: the audio through, heard for a
				   fax */
				gw_listen(g, l, f->data, n);
				switch_core_session_write_frame(other->s, f,
					SWITCH_IO_FLAG_NONE, 0);
			}
		}
		while (switch_channel_has_dtmf(l->ch)) {
			switch_dtmf_t dtmf = { 0 };
			switch_channel_dequeue_dtmf(l->ch, &dtmf);
			if (g->t38 < 0)
				switch_core_session_send_dtmf(other->s, &dtmf);
		}
		if (g->g) {
			struct dmodem_faxgw_status st;
			dmodem_faxgw_status(g->g, &st);
			if (g->debug && (st.pages != g->st.pages ||
					 st.bps != g->st.bps ||
					 st.done != g->st.done))
				switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(
						  g->leg[0].s), SWITCH_LOG_INFO,
						  "dmodem_fax_gateway: %d pages, "
						  "%d bit/s%s%s\n", st.pages,
						  (int)st.bps,
						  st.ecm ? " (ECM)" : "",
						  st.done ? ", DCN" : "");
			g->st = st;
		}
		/* a fax heard and no T.38: ask the other leg, else this
		   one */
		if (g->t38 < 0 && !g->no_ask && g->fs.t38 &&
		    !g->leg[0].asked && !g->leg[1].asked) {
			for (k = 0; k < 2; k++) {
				if (!g->leg[k].heard)
					continue;
				if (gw_may_t38(&g->leg[1 - k]))
					gw_ask(g, &g->leg[1 - k]);
				else if (gw_may_t38(&g->leg[k]))
					gw_ask(g, &g->leg[k]);
				break;
			}
		}
		switch_mutex_unlock(g->lock);
	}
	/* the other leg's read (on T.38 it waits for a packet) broken */
	g->stop = 1;
	switch_core_session_kill_channel(other->s, SWITCH_SIG_BREAK);
}

/* the called leg's thread */
static void *SWITCH_THREAD_FUNC gw_called(switch_thread_t *thread, void *obj)
{
	(void)thread;
	gw_run(obj, 1);
	return NULL;
}

/* our L16 codec on the leg's reads (FreeSWITCH transcodes from and to
   the leg's own codec); 0, or -1 */
static int gw_leg_open(struct gw_leg *l, switch_core_session_t *s,
		       const char *who, int jb_ms)
{
	memset(l, 0, sizeof(*l));
	l->s = s;
	l->ch = switch_core_session_get_channel(s);
	l->who = who;
	line_jitter_buffer(s, jb_ms);
	if (switch_core_codec_init(&l->codec, "L16", NULL, NULL, DMODEM_RATE,
				   20, 1, SWITCH_CODEC_FLAG_ENCODE |
				   SWITCH_CODEC_FLAG_DECODE, NULL,
				   switch_core_session_get_pool(s)) !=
	    SWITCH_STATUS_SUCCESS)
		return -1;
	l->codec_ok = 1;
	switch_core_session_set_read_codec(s, &l->codec);
	l->cng = dmodem_faxdetect_create(DMODEM_LAW_ULAW);
	{
		struct dmodem_faxgw_config c = { 0 };
		c.law = DMODEM_LAW_ULAW;
		l->ear = dmodem_faxgw_create(&c);
	}
	switch_channel_set_app_flag_key("T38", l->ch, CF_APP_T38_POSSIBLE);
	return 0;
}

/* the leg's codec back and the listeners freed */
static void gw_leg_close(struct gw_leg *l)
{
	gw_leg_free(l);
	if (!l->ch)
		return;
	switch_channel_clear_app_flag_key("T38", l->ch, CF_APP_T38_POSSIBLE);
	if (l->codec_ok) {
		switch_core_session_set_read_codec(l->s, NULL);
		switch_core_codec_destroy(&l->codec);
		l->codec_ok = 0;
	}
}

/* the gateway's result as the variables dmodem_faxgw_* and the event
   dmodem::faxgwresult */
static void gw_variables(switch_channel_t *channel, const char *status,
			 const struct dmodem_faxgw_status *st, const char *t38)
{
	switch_event_t *ev;

	switch_channel_set_variable(channel, "dmodem_faxgw_status", status);
	switch_channel_set_variable_printf(channel, "dmodem_faxgw_pages", "%d",
					   st->pages);
	switch_channel_set_variable_printf(channel, "dmodem_faxgw_rate", "%d",
					   (int)st->bps);
	switch_channel_set_variable(channel, "dmodem_faxgw_ecm",
				    st->ecm ? "true" : "false");
	switch_channel_set_variable(channel, "dmodem_faxgw_t38", t38);
	switch_channel_set_variable(channel, "dmodem_faxgw_audio_id",
				    st->audio_ident);
	switch_channel_set_variable(channel, "dmodem_faxgw_t38_id",
				    st->t38_ident);
	if (switch_event_create_subclass(&ev, SWITCH_EVENT_CUSTOM,
					 EVENT_GW_RESULT) !=
	    SWITCH_STATUS_SUCCESS)
		return;
	switch_channel_event_set_data(channel, ev);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
				       "Fax-Gateway-Status", status);
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Pages", "%d",
				st->pages);
	switch_event_add_header(ev, SWITCH_STACK_BOTTOM, "Fax-Rate", "%d",
				(int)st->bps);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-ECM",
				       st->ecm ? "true" : "false");
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM, "Fax-T38-Leg",
				       t38);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
				       "Fax-Audio-Station-ID", st->audio_ident);
	switch_event_add_header_string(ev, SWITCH_STACK_BOTTOM,
				       "Fax-T38-Station-ID", st->t38_ident);
	switch_event_fire(&ev);
}

/* the dial status of an originate that failed with cause */
static const char *gw_dial_status(switch_call_cause_t cause)
{
	switch (cause) {
	case SWITCH_CAUSE_USER_BUSY:
		return "BUSY";
	case SWITCH_CAUSE_NO_ANSWER:
	case SWITCH_CAUSE_NO_USER_RESPONSE:
	case SWITCH_CAUSE_ALLOTTED_TIMEOUT:
	case SWITCH_CAUSE_ORIGINATOR_CANCEL:
		return "NOANSWER";
	case SWITCH_CAUSE_NORMAL_CIRCUIT_CONGESTION:
	case SWITCH_CAUSE_SWITCH_CONGESTION:
		return "CONGESTION";
	default:
		return "CHANUNAVAIL";
	}
}

/* dmodem_fax_gateway <dialstring> [timeout] [options]: the called leg,
   the audio through, and the gateway once a leg is on T.38.  Options: n
   (never ask for T.38), d (the pages and the rate in the log) */
SWITCH_STANDARD_APP(gateway_function)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_memory_pool_t *pool = switch_core_session_get_pool(session);
	switch_core_session_t *b = NULL;
	switch_call_cause_t cause = SWITCH_CAUSE_NONE;
	switch_threadattr_t *attr = NULL;
	switch_thread_t *thread = NULL;
	switch_event_t *vars = NULL;
	struct dmodem_faxgw_status none = { 0 };
	struct gw *g = switch_core_session_alloc(session, sizeof(*g));
	char *argv[4] = { 0 }, *mydata;
	const char *status = "AUDIO", *o;
	int timeout = 60, jb_ms, argc;

	mydata = switch_core_session_strdup(session, data ? data : "");
	argc = switch_separate_string(mydata, ' ', argv, 3);
	if (argc < 1 || zstr(argv[0])) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem_fax_gateway needs a dial string\n");
		gw_variables(channel, "CHANUNAVAIL", &none, "no");
		return;
	}
	if (argc > 1 && atoi(argv[1]) > 0)
		timeout = atoi(argv[1]);
	for (o = argc > 2 ? argv[2] : ""; *o; o++) {
		if (*o == 'n') {
			g->no_ask = 1;
		} else if (*o == 'd') {
			g->debug = 1;
		} else {
			switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
					  SWITCH_LOG_WARNING,
					  "dmodem_fax_gateway: bad options '%s'\n",
					  argv[2]);
			gw_variables(channel, "CHANUNAVAIL", &none, "no");
			return;
		}
	}
	load_fax_settings(&g->fs, &jb_ms);
	faxopt_apply(channel, &g->fs);
	g->t38 = -1;

	/* the called leg may take T.38 (sofia refuses it without) */
	switch_event_create_plain(&vars, SWITCH_EVENT_CHANNEL_DATA);
	if (vars)
		switch_event_add_header_string(vars, SWITCH_STACK_BOTTOM,
					       "fax_enable_t38", "true");
	if (switch_ivr_originate(session, &b, &cause, argv[0], timeout, NULL,
				 NULL, NULL, NULL, vars, SOF_NONE, NULL,
				 NULL) != SWITCH_STATUS_SUCCESS || !b) {
		if (vars)
			switch_event_destroy(&vars);
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem_fax_gateway: %s: %s\n", argv[0],
				  switch_channel_cause2str(cause));
		gw_variables(channel, gw_dial_status(cause), &none, "no");
		return;
	}
	if (vars)
		switch_event_destroy(&vars);
	if (switch_channel_answer(channel) != SWITCH_STATUS_SUCCESS) {
		switch_channel_hangup(switch_core_session_get_channel(b),
				      SWITCH_CAUSE_ORIGINATOR_CANCEL);
		switch_core_session_rwunlock(b);
		return;
	}
	t38_allowed(channel, &g->fs);
	switch_mutex_init(&g->lock, SWITCH_MUTEX_NESTED, pool);
	if (gw_leg_open(&g->leg[0], session, "caller", jb_ms) ||
	    gw_leg_open(&g->leg[1], b, "called", jb_ms)) {
		switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session),
				  SWITCH_LOG_WARNING,
				  "dmodem_fax_gateway: no L16 codec\n");
		status = "CHANUNAVAIL";
		goto out;
	}
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem_fax_gateway: %s answered, the audio through\n",
			  switch_channel_get_name(g->leg[1].ch));
	switch_threadattr_create(&attr, pool);
	switch_threadattr_stacksize_set(attr, SWITCH_THREAD_STACKSIZE);
	if (switch_thread_create(&thread, attr, gw_called, g, pool) !=
	    SWITCH_STATUS_SUCCESS) {
		thread = NULL;
		status = "CHANUNAVAIL";
		goto out;
	}
	gw_run(g, 0);
	{
		switch_status_t ts;
		switch_channel_hangup(g->leg[1].ch, SWITCH_CAUSE_NORMAL_CLEARING);
		switch_thread_join(&ts, thread);
	}
	if (g->g) {
		dmodem_faxgw_status(g->g, &g->st);
		dmodem_faxgw_destroy(g->g);
		g->g = NULL;
	}
	if (g->any_t38)
		status = g->st.pages > 0 ? "SUCCESS" : "FAILED";
out:
	gw_leg_close(&g->leg[0]);
	gw_leg_close(&g->leg[1]);
	switch_channel_hangup(switch_core_session_get_channel(b),
			      SWITCH_CAUSE_NORMAL_CLEARING);
	switch_core_session_rwunlock(b);
	switch_log_printf(SWITCH_CHANNEL_SESSION_LOG(session), SWITCH_LOG_INFO,
			  "dmodem_fax_gateway: %s, %d pages at %d bit/s%s, "
			  "T.38 on the %s, audio fax '%s', T.38 fax '%s'\n",
			  status, g->st.pages, (int)g->st.bps,
			  g->st.ecm ? " (ECM)" : "",
			  g->t38 >= 0 ? g->leg[g->t38].who : "no",
			  g->st.audio_ident, g->st.t38_ident);
	gw_variables(channel, status, &g->st,
		     g->t38 >= 0 ? g->leg[g->t38].who : "no");
}

/*
 *    the API command "dmodem fax show ...": the fax sessions, the totals,
 *    the settings, what the fax can do
 */

#define API_SYNTAX "fax show sessions|session <id>|stats|settings|capabilities"

/* "dmodem fax show sessions": one line for each fax that runs */
static void api_sessions(switch_stream_handle_t *stream)
{
	struct fax_session *fs;
	int n = 0;

	stream->write_function(stream, "%-6s %-40s %-4s %-5s %-5s %-6s %-6s %s\n",
			       "ID", "Channel", "Dir", "T.38", "Pages", "Rate",
			       "Secs", "Phase");
	switch_mutex_lock(faxg.mutex);
	for (fs = faxg.sessions; fs; fs = fs->next, n++)
		stream->write_function(stream,
			"%-6d %-40.40s %-4s %-5s %-5d %-6d %-6ld %s\n",
			fs->id, fs->channel, fs->sending ? "TX" : "RX",
			fs->t38 ? "yes" : "no", fs->st.pages, (int)fs->st.bps,
			fax_session_secs(fs),
			fs->st.phase ? fs->st.phase : "");
	switch_mutex_unlock(faxg.mutex);
	stream->write_function(stream, "%d active DModem fax session%s\n", n,
			       n == 1 ? "" : "s");
}

/* "dmodem fax show session <id>": the details of one fax */
static void api_session(switch_stream_handle_t *stream, int id)
{
	struct fax_session *fs;

	switch_mutex_lock(faxg.mutex);
	for (fs = faxg.sessions; fs && fs->id != id; fs = fs->next)
		;
	if (fs) {
		stream->write_function(stream, "Session:          %d\n", fs->id);
		stream->write_function(stream, "Channel:          %s\n",
				       fs->channel);
		stream->write_function(stream, "UUID:             %s\n", fs->uuid);
		stream->write_function(stream, "Direction:        %s\n",
				       fs->sending ? "send" : "receive");
		stream->write_function(stream, "File:             %s\n", fs->file);
		stream->write_function(stream, "Transport:        %s\n",
				       fs->t38 ? "T.38" : "audio");
		stream->write_function(stream, "Phase:            %s\n",
				       fs->st.phase ? fs->st.phase : "");
		stream->write_function(stream, "Pages:            %d\n",
				       fs->st.pages);
		stream->write_function(stream, "Rate:             %d\n",
				       (int)fs->st.bps);
		stream->write_function(stream, "ECM:              %s\n",
				       fs->st.ecm ? "yes" : "no");
		stream->write_function(stream, "Resolution:       %s\n",
				       fs->st.fine ? "fine" : "standard");
		stream->write_function(stream, "Local station:    %s\n",
				       fs->local);
		stream->write_function(stream, "Remote station:   %s\n",
				       fs->remote);
		stream->write_function(stream, "Seconds:          %ld\n",
				       fax_session_secs(fs));
	} else {
		stream->write_function(stream, "No DModem fax session %d\n", id);
	}
	switch_mutex_unlock(faxg.mutex);
}

/* "dmodem fax show stats": the totals since the module loaded */
static void api_stats(switch_stream_handle_t *stream)
{
	struct fax_session *fs;
	int active = 0;
	size_t k;

	switch_mutex_lock(faxg.mutex);
	for (fs = faxg.sessions; fs; fs = fs->next)
		active++;
	stream->write_function(stream, "Current sessions:      %d\n", active);
	stream->write_function(stream, "Transmit attempts:     %d\n",
			       faxg.tx_attempts);
	stream->write_function(stream, "Receive attempts:      %d\n",
			       faxg.rx_attempts);
	stream->write_function(stream, "Completed faxes:       %d\n",
			       faxg.completed);
	stream->write_function(stream, "Failed faxes:          %d\n",
			       faxg.failed);
	for (k = 0; k < sizeof(faxg.reasons) / sizeof(faxg.reasons[0]) &&
	     faxg.reasons[k].code[0]; k++)
		stream->write_function(stream, "  %-20s %d\n",
				       faxg.reasons[k].code,
				       faxg.reasons[k].n);
	switch_mutex_unlock(faxg.mutex);
}

/* "dmodem fax show settings": the fax settings of <settings> */
static void api_settings(switch_stream_handle_t *stream)
{
	struct dmbridge_fax f;
	char m[32];
	int jb_ms;

	load_fax_settings(&f, &jb_ms);
	dmbridge_fax_modems_text(f.modems, m, sizeof(m));
	stream->write_function(stream, "Receive in dmodem:     %s\n",
			       f.on ? "yes" : "no");
	stream->write_function(stream, "Fax directory:         %s\n", f.dir);
	stream->write_function(stream, "Local station:         %s\n", f.ident);
	stream->write_function(stream, "Maximum rate:          %d\n", f.max_bps);
	stream->write_function(stream, "Minimum rate:          %d\n", f.min_bps);
	stream->write_function(stream, "ECM:                   %s\n",
			       f.ecm ? "yes" : "no");
	stream->write_function(stream, "Modems:                %s\n", m);
	stream->write_function(stream, "Header:                %s\n", f.header);
	stream->write_function(stream, "T.38:                  %s\n",
			       f.t38 ? "yes" : "no");
	stream->write_function(stream, "T.38 timeout (ms):     %d\n",
			       f.t38_timeout);
	stream->write_function(stream, "mod_spandsp variables: %s\n",
			       f.res_vars ? "yes" : "no");
}

/* "dmodem fax show capabilities": what the fax machine can do */
static void api_capabilities(switch_stream_handle_t *stream)
{
	stream->write_function(stream,
		"Technology:   DModem (libdmodem T.30)\n"
		"Directions:   send, receive, T.38 gateway\n"
		"Transports:   audio (G.711, or transcoded), T.38 on UDPTL "
		"(versions 0 to 3)\n"
		"Modems:       V.17, V.29, V.27ter, 2400 to 14400 bit/s\n"
		"ECM:          yes\n"
		"Coding:       MH, MR, MMR, T.85 (with ECM)\n"
		"Files:        TIFF (several in one fax)\n"
		"Detection:    CNG, T.38 request (also in the background)\n");
}

/* dmodem fax show ... */
SWITCH_STANDARD_API(dmodem_api)
{
	char *argv[5] = { 0 }, *mycmd;
	int argc;

	(void)session;
	mycmd = strdup(cmd ? cmd : "");
	argc = mycmd ? switch_separate_string(mycmd, ' ', argv, 5) : 0;
	if (argc >= 3 && !strcasecmp(argv[0], "fax") &&
	    !strcasecmp(argv[1], "show")) {
		if (argc == 3 && !strcasecmp(argv[2], "sessions"))
			api_sessions(stream);
		else if (argc == 4 && !strcasecmp(argv[2], "session"))
			api_session(stream, atoi(argv[3]));
		else if (argc == 3 && !strcasecmp(argv[2], "stats"))
			api_stats(stream);
		else if (argc == 3 && !strcasecmp(argv[2], "settings"))
			api_settings(stream);
		else if (argc == 3 && !strcasecmp(argv[2], "capabilities"))
			api_capabilities(stream);
		else
			stream->write_function(stream, "-USAGE: dmodem %s\n",
					       API_SYNTAX);
	} else {
		stream->write_function(stream, "-USAGE: dmodem %s\n",
				       API_SYNTAX);
	}
	free(mycmd);
	return SWITCH_STATUS_SUCCESS;
}

/* libdmodem's log level: debug of <settings> (0 if none) */
static void load_config(void)
{
	switch_xml_t xml, cfg;
	struct dmbridge_fax f;
	int debug = 0, jb_ms;

	if ((xml = switch_xml_open_cfg(config_file, &cfg, NULL))) {
		load_settings(cfg, &f, &jb_ms, &debug);
		switch_xml_free(xml);
	}
	dmodem_set_debug(debug);
}

/* the event subclasses of the module */
static const char *const event_subclasses[] = {
	EVENT_TX_RESULT, EVENT_RX_RESULT, EVENT_FAX_STATUS, EVENT_FAX_DETECT,
	EVENT_GW_RESULT, NULL
};

/* the log hook, the pumps, <settings>, the five applications, the API
   command and the event subclasses */
SWITCH_MODULE_LOAD_FUNCTION(mod_dmodem_load)
{
	switch_application_interface_t *app_interface;
	switch_api_interface_t *api_interface;
	size_t k;

	*module_interface = switch_loadable_module_create_module_interface(pool,
								      modname);
	memset(&faxg, 0, sizeof(faxg));
	switch_mutex_init(&faxg.mutex, SWITCH_MUTEX_NESTED, pool);
#ifdef DMODEM_DIAG
	/* the diagnostic module has the application dmodem_diag alone: the
	   fax applications, the API command and the event subclasses stay
	   mod_dmodem.so's */
	(void)api_interface;
	(void)k;
	(void)send_fax_function;
	(void)receive_fax_function;
	(void)detect_function;
	(void)gateway_function;
	(void)dmodem_api;
	dmodem_set_log(log_line);
	dmodem_init();
	load_config();
	SWITCH_ADD_APP(app_interface, "dmodem_diag",
		       "dmodem with the live statistics of the debug line",
		       "The application dmodem of the diagnostic build "
		       "(docs/debug-line.md).\n"
		       "A program of an exec profile also has the control commands\n"
		       "STATS, RETRAIN, RENEG, RATE and NOISE.  Sets dmodem_stats at\n"
		       "the end.  dmodem_diag_init: AT commands (without AT) added to\n"
		       "the init of the profile for this call.\n",
		       dmodem_function, DMODEM_SYNTAX, SAF_NONE);
	return SWITCH_STATUS_SUCCESS;
#endif
	for (k = 0; event_subclasses[k]; k++)
		if (switch_event_reserve_subclass(event_subclasses[k]) !=
		    SWITCH_STATUS_SUCCESS)
			switch_log_printf(SWITCH_CHANNEL_LOG, SWITCH_LOG_WARNING,
					  "dmodem: cannot reserve the event "
					  "%s\n", event_subclasses[k]);
	dmodem_set_log(log_line);
	dmodem_init();
	load_config();
	SWITCH_ADD_APP(app_interface, "dmodem",
		       "Answer the call with a data modem, connect it to a BBS or pppd",
		       DMODEM_DESC, dmodem_function, DMODEM_SYNTAX, SAF_NONE);
	SWITCH_ADD_APP(app_interface, "dmodem_send_fax",
		       "Send a fax (TIFF file) with DModem's fax",
		       "Sends the TIFF files (& between them) as one group 3 fax on\n"
		       "a call placed to a fax machine.  ident: our number (TSI), else\n"
		       "dmodem_faxopt_localstationid or fax_ident, else fax-ident of\n"
		       "dmodem.conf.  dmodem_fax_options: d (the phases in the log),\n"
		       "F (audio only), z (ask for T.38 first), T (T.38 or no fax),\n"
		       "s (dmodem::faxstatus events).  Sets dmodem_fax_status (SUCCESS\n"
		       "or FAILED), dmodem_fax_result, dmodem_fax_error, dmodem_fax_pages,\n"
		       "dmodem_fax_rate, dmodem_fax_resolution, dmodem_fax_remote,\n"
		       "dmodem_fax_ecm, dmodem_fax_t38, dmodem_fax_session, dmodem_fax_file,\n"
		       "and mod_spandsp's fax_success, fax_result_code and the others.\n",
		       send_fax_function, FAX_SYNTAX, SAF_NONE);
	SWITCH_ADD_APP(app_interface, "dmodem_receive_fax",
		       "Receive a fax into a TIFF file with DModem's fax",
		       "Answers the call as a group 3 fax machine and writes what it receives\n"
		       "to the TIFF file.  ident: our number (CSI).  The same options and\n"
		       "variables as dmodem_send_fax.\n",
		       receive_fax_function, "<file> [ident]", SAF_NONE);
	SWITCH_ADD_APP(app_interface, "dmodem_fax_detect",
		       "Detect a fax machine that calls, and go to the fax extension",
		       "Answers the call and listens for up to seconds (default 4) for a\n"
		       "fax machine: its CNG, or its request for T.38.  Sets\n"
		       "dmodem_fax_detected (CNG, T38 or NONE) and dmodem_fax_exten, and\n"
		       "transfers the call to the extension fax of its dialplan and\n"
		       "context.  Options: c (CNG only), t (T.38 only), n (do not answer),\n"
		       "r (ring tone), x (no transfer), b (in the background: seconds 0 is\n"
		       "the whole call).\n",
		       detect_function, DETECT_SYNTAX, SAF_NONE);
	SWITCH_ADD_APP(app_interface, "dmodem_fax_gateway",
		       "Call a number, and be a T.38 gateway between the two legs",
		       "Calls the dial string and connects the two legs.  The audio goes\n"
		       "through until one leg is on T.38: then the gateway demodulates\n"
		       "the fax on the audio leg into T.38 packets, and the other way\n"
		       "round.  When it hears a fax, it asks the other leg for T.38, else\n"
		       "the leg itself.  timeout: seconds for the answer (default 60).\n"
		       "Options: n (never ask for T.38), d (the pages in the log).  Sets\n"
		       "dmodem_faxgw_status (SUCCESS, FAILED, AUDIO, BUSY, NOANSWER,\n"
		       "CONGESTION, CHANUNAVAIL), dmodem_faxgw_pages, dmodem_faxgw_rate,\n"
		       "dmodem_faxgw_ecm, dmodem_faxgw_t38 (caller, called or no),\n"
		       "dmodem_faxgw_audio_id, dmodem_faxgw_t38_id.\n",
		       gateway_function, GATEWAY_SYNTAX, SAF_NONE);
	SWITCH_ADD_API(api_interface, "dmodem", "DModem fax sessions and totals",
		       dmodem_api, API_SYNTAX);
	switch_console_set_complete("add dmodem fax show sessions");
	switch_console_set_complete("add dmodem fax show session");
	switch_console_set_complete("add dmodem fax show stats");
	switch_console_set_complete("add dmodem fax show settings");
	switch_console_set_complete("add dmodem fax show capabilities");
	return SWITCH_STATUS_SUCCESS;
}

/* the event subclasses given back, the sessions' list freed */
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_dmodem_shutdown)
{
	size_t k;

#ifdef DMODEM_DIAG
	(void)k;
	return SWITCH_STATUS_SUCCESS;
#endif
	switch_console_set_complete("del dmodem");
	for (k = 0; event_subclasses[k]; k++)
		switch_event_free_subclass(event_subclasses[k]);
	return SWITCH_STATUS_SUCCESS;
}
