/*
 * SPDX-License-Identifier: AGPL-3.0-only
 * Copyright (C) 2026 D-Modem Authors
 *
 *    usb_line.h - the modem's line a Smart Link SmartUSB56 (ST7554, USB
 *                 0483:7554 with an STLC7550 codec), a pico-serial Line
 *                 stick (USB 1209:0002, a Si3056 DAA behind an RP2040), a
 *                 pico-serial WB stick (USB 1209:0003, a TLV320AIC3204
 *                 codec on a bare pair), an Agere USB 2.0 soft modem
 *                 (USB 047E:2892 or 047E:2828, an Agere "USS" ARM
 *                 controller with a Mercury codec), an Apple USB Modem
 *                 (USB 05AC:1401 or 05AC:8220, Motorola's SM56 USB: a
 *                 Si3056 DAA) or a Conexant USB HSF modem (USB 0572:1300
 *                 and others: the Cadmus 2 bridge) through libusb: no
 *                 kernel driver
 *
 *    The ST7554 is a USB bridge to a codec and a DAA: its registers are
 *    vendor control requests, its samples isochronous transfers both
 *    ways (S16 little-endian, mono, at 8000, 9600 or 16000 Hz), its
 *    GPIOs the hook (an output) and the ring detector (an input, whose
 *    changes come on its interrupt endpoint).  The samples run both ways
 *    from open() on; each IN transfer's byte count is the next OUT
 *    transfer's, so the modem's samples go out at the codec's own clock.
 *    Each ring signal's change on the ring detector is a pulse to the
 *    modem's ring().  On hook the codec hears the line only with GPIO 5
 *    (CID1) set: while the modem listens for caller ID
 *    (MODEM_HOOK_SNOOPING, AT#CID=1, from the first ring).  The codec is
 *    an STLC7550 or an ST75951/2 silicon DAA (GPIO_STATUS bit 14), whose
 *    start-up differs (docs/smartusb56-windows.md).  The modem dials
 *    itself, in DTMF.  Time is the codec's: the samples it has given.
 *
 *    The pico-serial Line stick (github.com/D-Modem/hardware,
 *    SPEC-L.md and firmware/PROTOCOL.md "Line stick") is shaped the same
 *    way on purpose: its samples isochronous both ways in alternate
 *    setting 1 (S16 little-endian, mono, at any of the Si3056's rates,
 *    9600 Hz by default), its events on an interrupt endpoint (the ring
 *    detector's changes counted, a pulse each to ring()), its hook, hook
 *    flash and line monitor vendor requests.  It hears the line on hook
 *    with its monitor on, so caller ID comes in the samples as on an ALSA
 *    codec.  The country's line settings (termination, current limit,
 *    ringer, on-hook speed: si3056.h) go into its DAA's registers.
 *
 *    The pico-serial WB stick (SPEC-WB.md and firmware/PROTOCOL.md "WB
 *    stick", usb_wb.cpp) is the Line stick's sibling for a bare copper
 *    pair: the same interface, endpoints and framing (S16 little-endian,
 *    mono, at 48000, 96000 or 192000 Hz, 96000 by default), its own
 *    requests (the rate, the LINK LED, the codec's gains, which ADC is
 *    streamed).  It has no hook, ring or caller ID: the wideband mode
 *    (V.wb, DP_VWB) runs on it, a leased line's (AT&L1).
 *
 *    The Agere modem (docs/agere-usb.md, usb_agere.cpp) is a USB
 *    controller with an ARM in it whose ROM streams the codec's samples on
 *    isochronous endpoints (alternate setting 1, high speed): an OUT
 *    packet every 2 microframes of a header (the samples' count) and
 *    samples, S16 little-endian at 8000 Hz, each answered with an IN
 *    packet of the same kind whose status word's bit 0 is the ring
 *    detector.  Its codec's registers, its ARM's memory and its commands
 *    are vendor requests; its hook is codec register 0xc0.  It hears the
 *    line on hook, so caller ID comes in the samples.
 *
 *    The Apple USB Modem (docs/apple-usb-modem.md, usb_apple.cpp) is
 *    Motorola's SM56 USB soft modem: a USB audio device (its samples on
 *    two audio streaming interfaces, S16 little-endian, mono, at the
 *    rates its descriptors list) with a Si3056 DAA, whose hook is a CDC
 *    Direct Line Control request (SET_HOOK_STATE), whose ring detector's
 *    changes come as CDC RING_DETECT notifications, and whose DAA's
 *    registers are 3-octet encapsulated commands on a vendor interface.
 *    It hears the line on hook with the Si3056's on-hook line monitor
 *    (ONHM) set, so caller ID comes in the samples.
 *
 *    A Conexant USB HSF modem (docs/hardware-details.md, usb_cadmus2.cpp)
 *    is Conexant's Cadmus 2 bridge: its firmware the host's (uploaded,
 *    DMODEM_CD2_FIRMWARE, before its interfaces are claimed: the chip's
 *    load()), its codec and hook driven by scripts the host sends
 *    (vendor requests) whose reports come on its interrupt endpoint, its
 *    samples bulk transfers each way at 16000 Hz, converted to and from
 *    the modem's 9600.  On hook its samples are silence.
 *
 */
#ifndef DMODEMD_USB_LINE_H
#define DMODEMD_USB_LINE_H

#include <deque>
#include <memory>
#include <string>
#include <cstdio>
#include <vector>

#ifdef _WIN32
/* (Winsock 2 before libusb.h's windows.h, which would take Winsock 1) */
#include <winsock2.h>
#endif
#include <libusb.h>
#include <dcore.h>

#include "dm_types.h"
#include "analog_hook.h"
#include "dte.h"
#include "run_loop.h"
#include "si3056.h"

namespace dmd {

class UsbLine final : public AnalogHook<UsbLine> {
public:
	/* the line of dte's modem (a pty, or on Windows any of its DTEs),
	   not yet open */
	explicit UsbLine(Dte &dte);
	~UsbLine();
	UsbLine(const UsbLine &) = delete;
	UsbLine &operator=(const UsbLine &) = delete;

	/* a SmartUSB56's LEDs, GPIO 6 (carrier: the call online) and 13
	   (data: some has passed in the call), lit, as Smart Link's
	   Windows driver lights them with Options.ExtraLeds; both off on
	   hook.  Not every board has them: off by default */
	void set_leds(bool on) { leds_ = on; }
	/* a ring wakes the computer: the SmartUSB56's USB remote wakeup
	   armed (SET_FEATURE) at open() and after a resume, cleared at
	   the end; on Linux the kernel's power/wakeup of the device enabled
	   too (as root).  The ring detector's interrupt stays enabled on
	   hook, as always */
	void set_wake(bool on) { wake_ = on; }
	/* the SmartUSB56's handset detector (GPIO 2, its interrupt
	   enabled): a phone on its PHONE jack off hook (the GPIO set) or on
	   hook, to the modem's local_phone() */
	void set_handset(bool on) { handset_ = on; }
	/* the SmartUSB56's international line controls, as Smart Link's
	   Windows driver drives them with Options.International: DP (GPIO
	   10) set off hook, DP and RFC (GPIO 8) cleared on hook; DC (GPIO
	   12) off hook for France, Algeria and Tunisia (the country
	   record's byte 90, bit 0; the other way on an ST75951); RFC for
	   350 ms after each off hook in Australia (bit 1), and all through
	   pulse dialling */
	void set_international(bool on) { intl_ = on; }
	/* the SmartUSB56's second codec, on the ST7554's SSI2, as a handset
	   (V.253's H0: +VLS=14 and 15): alternate setting 3, its own
	   isochronous endpoints both ways, 8000 samples a second of an
	   octet each, in law.  Smart Link's Windows driver has it
	   (K7554VoiceCodecInterface) but streams it only for its tests;
	   which law the octets are is not known: VoiceLaw::None, none */
	enum class VoiceLaw { None, Ulaw, Alaw, Linear };
	/* (see VoiceLaw) */
	void set_voice_codec(VoiceLaw law) { voice_law_ = law; }
	/* the ST7554's "RHOM" (FIFO_CONTROL2 bit 15, the voice codec's bit
	   7 too if it streams) set while the modem runs (start() to
	   stop()), as Smart Link's Windows driver does with Options.RHOM
	   (ConfigureRHOM); never on a chip whose revision (register 0) is
	   below 0x200.  What it does is not known */
	void set_rhom(bool on) { rhom_ = on; }
	/* the SmartUSB56's buzzer (GPIO 11, BUZEN) as the modem's speaker:
	   on while the core has it on (ATM, ATL: any volume but 0), as Smart
	   Link's Windows driver drives it with Options.Buzzer
	   (SetSpeakerVolume).  Not every board has one: off by default */
	void set_buzzer(bool on) { buzzer_ = on; }
	/* the WB stick's transmit level (the DAC's volume, SET_TX_GAIN: -63.5
	   to +24 dB) and its hybrid input's gain (the MicPGA, SET_RX_GAIN: 0
	   to 47.5 dB), in dB, rounded to its 0.5 dB steps; 0 (its reset
	   values) by default */
	void set_wb_gains(f64 tx_db, f64 rx_db) {
		wb_tx_db_ = tx_db;
		wb_rx_db_ = rx_db;
	}
	/* the modem dev ("" or "auto": the first SmartUSB56, pico-serial
	   Line or WB, or Agere modem; <bus>:<address> one of them, as lsusb
	   shows them) opened at rate (an Agere modem at 8000 Hz whatever it
	   is), its samples running, on hook; false with the reason on
	   stderr */
	bool open(const char *dev, u32 rate);
	/* libusb's descriptors watched this turn (POSIX: Windows' libusb
	   has none, and the caller polls every POLL_MS instead) */
	void watch(RunLoop &loop);
	enum { POLL_MS = 2 };
	/* libusb's events (the transfers done), then the samples that have
	   come, a frame (20 ms) at a time, through the modem; 0, or -1 if
	   the modem has gone (unplugged) */
	s16 pump(dcore::Modem &m);

	/* Host */
	s16 start(dcore::Modem &) override {
		running_ = true;
		update_rhom();
		return 0;
	}
	/* the samples no longer through the modem */
	s16 stop(dcore::Modem &) override {
		running_ = false;
		update_rhom();
		return 0;
	}
	s16 set_hook(dcore::Modem &m, s16 state) override;
	/* the local phone sensed (set_handset(), a SmartUSB56) */
	bool senses_local_phone(dcore::Modem &) override {
		return handset_ && chip_->smart();
	}
	/* the handset on the voice codec (set_voice_codec(), a SmartUSB56
	   whose alternate setting 3 has its endpoints) */
	bool has_handset(dcore::Modem &) override {
		return voice_law_ != VoiceLaw::None && chip_->smart() &&
			viso_.ep_in;
	}
	/* where the modem's samples are (pump()): the line's, the
	   handset's, or the line's with the handset on the call */
	s16 voice_route(dcore::Modem &, u16 device) override;
	/* DSVD's voice (V.70) on the handset, where there is one: its
	   microphone to the voice channel, the far end's speech to its
	   earpiece, the line's samples the modem's alone meanwhile */
	bool dsvd_voice(dcore::Modem &m) override { return has_handset(m); }
	/* (see dsvd_voice()) */
	void dsvd_voice_state(dcore::Modem &m, bool on) override;
	/* (see dsvd_voice()) */
	s16 dsvd_mic(dcore::Modem &m, s16 *pcm, s16 n) override;
	/* (see dsvd_voice()) */
	void dsvd_ear(dcore::Modem &m, const s16 *pcm, s16 n) override;
	/* the speaker's volume (set_buzzer()): the buzzer on or off */
	void speaker(dcore::Modem &m, s16 volume) override;
	/* an analogue line, the modem dialling it itself */
	bool analog_line(dcore::Modem &) override { return true; }
	/* a hook flash it can make (hook_flash()): not on the WB stick,
	   which has no hook */
	bool can_flash(dcore::Modem &) override { return chip_->can_flash(); }
	/* (see set_international()) */
	void pulse_dialling(dcore::Modem &m, bool on) override;
	/* the playback's lead, in samples */
	s32 io_delay(dcore::Modem &) override { return delay_; }
	/* the country: the stick's line settings (si3056.h), written now
	   on hook, else once the line is on hook again */
	void country(dcore::Modem &m, const char *name) override;
	/* for ATI3 */
	const char *driver_name() override { return chip_->model(); }
	/* the modem's characters to the DTE: how many it took (data, for
	   the data LED, once the call has been seen online: not its
	   CONNECT) */
	s32 dte_write(dcore::Modem &m, const char *buf, s32 n) override {
		if (n > 0 && online_seen_ &&
		    m.link_state() == dcore::LinkState::Online) {
			data_seen_ = true;
			agere_data_ms_ = now_ms();
		}
		return dte_.write(buf, n);
	}

	/* the rate the line dev (as open() takes it) will run at, asked
	   for rate (given: by -r, else the default): an Agere modem's 8000
	   Hz; a WB stick's 96000 Hz unless given; else rate (the bus looked
	   at, nothing opened) */
	static u32 line_rate(const char *dev, u32 rate, bool given = true);
	/* "<bus>:<address>" into bus and addr; false if it is not that */
	static bool parse_dev(const char *dev, int *bus, int *addr);
	/* --usb list: each SmartUSB56, pico-serial Line and WB, and Agere
	   modem on stdout, its
	   <bus>:<address> and whether it can be opened (on Windows: whether
	   WinUSB is its driver); 0, or -1 if libusb can't start */
	static s16 list();

	/* a device's transmit level for DMODEM_USB_TX_GAIN=auto: the gain
	   (dB) for the remote's answer tone at TONE_REF dBFS (ref), its
	   least and most, and the gain to start with */
	struct TxCal { f64 ref, min, max, start; };

private:
	friend class AnalogHook<UsbLine>;
	static constexpr const char *LOG_TAG = "usb";
	/* (AnalogHook's) the device's hook switch; pulse dialling's break
	   (broken) or make (-1 on the WB stick: no hook); a flash the
	   stick times itself, or none on the WB stick */
	void hw_hook(bool off);
	s16 hw_pulse(bool broken);
	bool hw_flash(u16 ms);

	enum { ISO_TRANSFERS = 3, ISO_PACKETS = 5 };
	/* the most transfers a stream has each way (the Agere's: agere_transfers_) */
	enum { MAX_TRANSFERS = 32 };
	/* an isochronous stream both ways: the codec's (the modem's line,
	   S16 little-endian) or the voice codec's (set_voice_codec(): an
	   octet a sample, at VOICE_RATE).  An OUT transfer goes when an
	   IN one is done, with its packets' lengths */
	struct Iso {
		UsbLine *line = nullptr;
		bool voice = false;
		u8 ep_out = 0, ep_in = 0;
		s16 max_out = 0, max_in = 0;
		libusb_transfer *in[MAX_TRANSFERS] = {}, *out[MAX_TRANSFERS] = {};
		/* each IN transfer's packets' lengths, for the OUT one it
		   frees; the OUT ones not in flight */
		std::deque<std::vector<s16>> out_lengths;
		std::deque<libusb_transfer *> idle_out;
		std::vector<s16> in_buf;        /* the samples come, not taken */
		std::deque<s16> out_buf;        /* the samples to send */
	};

	/* what one device does its own way: a subclass for each (St7554 and
	   Stick in usb_line.cpp, Wb in usb_wb.cpp, Agere in usb_agere.cpp,
	   Apple in usb_apple.cpp), the device found by find(); its state
	   the UsbLine's (l) */
	struct Chip {
		/* the chip of line */
		explicit Chip(UsbLine &line) : l(line) {}
		virtual ~Chip() = default;
		Chip(const Chip &) = delete;
		Chip &operator=(const Chip &) = delete;
		/* in the messages; for ATI3; in "not the endpoints of ..." */
		virtual const char *name() const = 0;
		virtual const char *model() const = 0;
		virtual const char *a_name() const = 0;
		/* the rate it runs at, rate asked for */
		virtual u32 rate(u32 asked) { return asked; }
		/* before its interfaces are claimed (the Cadmus 2's firmware) */
		virtual bool load() { return true; }
		/* its start-up, its interface claimed */
		virtual bool open(u32 rate) = 0;
		/* its transfers started (start_isos()'s, and on the SmartUSB56
		   its FIFOs) */
		virtual bool start_streams() { return l.start_isos(); }
		/* its interrupt transfer's len octets */
		virtual void event(const u8 *b, s16 len) = 0;
		/* the core's hook state (set_hook()'s; was_off: off hook
		   before): 0, or -1 */
		virtual s16 set_hook(s16 state, bool was_off) = 0;
		/* AnalogHook's hw_hook(), hw_pulse() and hw_flash() */
		virtual void hook(bool off) = 0;
		virtual s16 pulse(bool broken) = 0;
		/* a hook flash the device makes itself, or cannot make: true
		   (none timed by AnalogHook) */
		virtual bool flash(u16 ms) { (void)ms; return false; }
		/* a hook flash it can make */
		virtual bool can_flash() const { return true; }
		/* the country's line settings now, on hook (country()'s) */
		virtual void country() {}
		/* its LEDs (update_leds()'s) */
		virtual void leds(dcore::Modem &m) { (void)m; }
		/* the SmartUSB56's: its handset, voice codec, buzzer, RHOM
		   and international line controls */
		virtual bool smart() const { return false; }
		/* set up again after a suspend (resume()'s); false: not yet */
		virtual bool resume() { return true; }
		/* its own transfers (the Agere's): an OUT one filled; one sent
		   (on s); an IN one come; true if it took it */
		virtual bool fill_out(libusb_transfer *t) { (void)t; return false; }
		/* an OUT transfer sent */
		virtual bool out_sent(Iso &s, libusb_transfer *t)
		{
			(void)s;
			(void)t;
			return false;
		}
		/* an IN transfer come */
		virtual bool in_come(libusb_transfer *t) { (void)t; return false; }
		/* after a pump's frames, used of the line's samples taken */
		virtual void pumped(size_t used) { (void)used; }
		/* the playback's samples ahead it may have past 3 frames */
		virtual size_t ahead() const { return 0; }
		/* its transmit level (see TxCal) */
		virtual const TxCal &tx_cal() const;
		/* close()'s: before its transfers are cancelled; after */
		virtual void stop() {}
		/* after its transfers are freed */
		virtual void close() {}

		UsbLine &l;
	};
	struct St7554;
	struct Stick;
	struct Wb;
	struct Agere;
	struct Apple;
	struct Cadmus2;
	static std::unique_ptr<Chip> st7554_chip(UsbLine &l);
	static std::unique_ptr<Chip> stick_chip(UsbLine &l);
	static std::unique_ptr<Chip> wb_chip(UsbLine &l);
	static std::unique_ptr<Chip> agere_chip(UsbLine &l);
	static std::unique_ptr<Chip> apple_chip(UsbLine &l);
	static std::unique_ptr<Chip> cadmus2_chip(UsbLine &l);

	bool find(const char *dev);
	bool endpoints(s16 alt);
	bool set_reg(u8 reg, u16 v);
	bool get_reg(u8 reg, u16 *v);
	bool set_gpio(u16 v);
	/* the ST7554's start-up (its registers), and the stick's (its rate,
	   the line side checked) */
	bool open_st7554(u32 rate);
	bool start_st75951();
	bool init_st7554_regs();
	void arm_wake(bool on, bool kernel = false);
	void park(libusb_transfer *t, int err);
	void resume();
	bool open_stick(u32 rate);
	/* a vendor request to the stick's interface: OUT with value, or IN
	   into buf (len octets, all of them wanted); false (logged) */
	bool stick_out(u8 req, u16 value);
	bool stick_in(u8 req, u16 value, u8 *buf, u16 len);
	/* an event from the stick's interrupt endpoint */
	void stick_event(const u8 *b, s16 len);
	/* the country's settings into the stick's DAA (each register read,
	   its own bits changed); false (logged) */
	bool stick_country();
	/* the WB stick's (usb_wb.cpp): whether a USB ID is one, and a rate
	   its codec has (48000, 96000, 192000); its start-up (its version
	   and board checked, the loopback off, the hybrid streamed, the
	   rate, the gains, the LINK LED off, then alternate setting 1); an
	   event from its interrupt endpoint; the LINK LED as the modem's
	   carrier (each pump: SET_CARRIER on while the call is online, off
	   otherwise); the LED back to its own (auto) and the samples
	   stopped, at close() */
	static bool wb_device(u16 vendor, u16 product);
	static bool wb_rate(u32 rate);
	bool open_wb(u32 rate);
	void wb_event(const u8 *b, s16 len);
	void wb_carrier(dcore::Modem &m);
	void wb_close();
	/* the interrupt's transfer and the streams' (start_iso()) */
	bool start_isos();
	/* the Agere modem's (usb_agere.cpp): its start-up (the settings,
	   then agere_init(): again after a USB reset), a vendor command
	   (cmd, wLength, wIndex, wValue: IN or OUT as the command is), its
	   ARM's memory and its codec's registers, the ROM's clock, the
	   codec's start-up, the ROM's function table put back as it has it,
	   its stream started and stopped (commands 0x0c, 0x0d), the
	   transfers, an IN one done, an OUT one filled; DMODEM_AGERE_DUMP=1:
	   its descriptors and memory logged */
	bool open_agere();
	bool agere_init();
	bool agere_cmd(u8 cmd, u16 len, u16 index, u16 value, u8 *buf);
	bool agere_read(u32 addr, u8 *buf, u16 len);
	bool agere_read16(u32 addr, u16 *v);
	bool agere_write16(u32 addr, u16 v);
	bool codec_read(u16 reg, u16 *v);
	bool codec_write(u16 reg, u16 v);
	bool agere_clock(bool boost);
	bool agere_mercury();
	bool agere_table();
	/* the stream's settings from the environment (DMODEM_AGERE_ALT,
	   DMODEM_AGERE_START), each one not correct logged and not used */
	void agere_settings();
	bool agere_start();
	void agere_stop();
	/* DMODEM_USB_REC=<path>: each time off hook, the line recorded to
	   <path>-<date>-<time>.wav until on hook (stereo, the line's rate:
	   left what came from the line, right what the modem sent to it) */
	void rec_start();
	void rec_frame(const s16 *in, const s16 *out, s16 n);
	void rec_stop();
	/* the hook (true: off), a Mercury's or a Polaris's */
	bool agere_hook(bool off);
	/* a Polaris DAA: started, caller ID on or off, its DAA registers */
	bool agere_polaris();
	bool agere_caller_id(bool on);
	bool daa_write(u8 reg, u8 v);
	bool daa_read(u8 reg, u8 *v);
	/* the GPIOs flipped one by one, if asked (DMODEM_AGERE_LED_PROBE) */
	void agere_led_probe();
	/* the controller's and codec's registers logged (-d2) */
	void agere_regs(const char *when);
	bool agere_streams();
	void agere_dump();
	void agere_in(libusb_transfer *t);
	/* many IN packets failed and none came (the last one's libusb
	   status): the stream started again with each of the other words
	   in turn, then the log told once; a device that stops answering
	   after a word reset and started again (false: not brought back);
	   the ring indices and FIFOs' status logged (false: no answer) */
	void agere_in_dead(int status);
	void agere_retry();
	bool agere_recover();
	bool agere_fifo_log(const char *when);
	void agere_fill(libusb_transfer *t);
	/* an OUT transfer filled (agere_fill()) and submitted (parked if
	   that fails); whether the playback has a transfer's samples (else
	   out_done() holds it for pump(): after a stall the device's packets
	   come in a burst, its OUT transfers done before the modem has made
	   their samples from the IN ones done with them, and filled at once
	   they would be silence, a gap in what goes to the line; all but 4
	   of the transfers at most, the device kept in OUT packets) */
	void agere_send(libusb_transfer *t);
	bool agere_out_ready() const;
	/* an OUT transfer done: its samples counted (agere_lead_) */
	void agere_sent(libusb_transfer *t);
	void agere_rate_check();
	/* on hook, every 100 ms: codec register 0x0a8 read, a ring while
	   its ring bit is set (a Polaris's 1, a Mercury's 2); its changes
	   said (a few); whether it rang at the last read; the reads not
	   traced */
	void agere_ring_poll();
	u64 agere_poll_ms_ = 0;
	u16 agere_0a8_ = 0xffff, agere_0c4_ = 0xffff;
	/* when 0x0c4's bit 7 and bit 6 (a Polaris's ring's halves) were last
	   seen set; when the modem last went on hook */
	u64 agere_half7_ms_ = 0, agere_half6_ms_ = 0, agere_onhook_ms_ = 0;
	u32 agere_poll_said_ = 0;
	bool agere_ringing_ = false, agere_quiet_ = false;
	/* since when the ring bit has been set; whether it was set too long
	   to be a ring (stuck: not a ring until it clears) */
	u64 agere_ring_since_ = 0;
	bool agere_ring_stuck_ = false;
	void agere_leds(dcore::Modem &m);
	static bool agere_device(u16 vendor, u16 product);
	/* the Apple USB Modem's (usb_apple.cpp): whether a USB ID is one;
	   its start-up (its interfaces found and claimed, the audio
	   streams' formats checked and the rate set on both, the DAA's
	   line side powered up and checked, on hook with the line monitor
	   on, the country's settings); the streams' interfaces and
	   endpoints for a rate (its descriptors); a command to the DAA (3
	   octets: SEND_ENCAPSULATED_COMMAND), a register written, a
	   register read (only before the streams: the notification waited
	   for on the interrupt endpoint, then GET_ENCAPSULATED_RESPONSE);
	   its hook (SET_HOOK_STATE, or register 5's OH once the device has
	   stalled it) and line monitor; a notification from
	   its interrupt endpoint; the country's settings into its DAA (the
	   registers as read at the start, changed); its interfaces released
	   at close() */
	static bool apple_device(u16 vendor, u16 product);
	/* a Conexant USB HSF modem's (usb_cadmus2.cpp): whether a USB ID
	   is one */
	static bool cadmus2_device(u16 vendor, u16 product);
	bool open_apple(u32 rate);
	bool apple_find_streams(u32 rate);
	bool apple_cmd(u8 cmd, u8 reg, u8 value);
	bool apple_write(u8 reg, u8 value);
	bool apple_read(u8 reg, u8 *value);
	bool apple_hook(bool off);
	bool apple_monitor(bool on);
	void apple_event(const u8 *b, s16 len);
	bool apple_country();
	void apple_close();
	/* its interfaces: the Direct Line Control one (the hook, the
	   notifications), the vendor one of the DAA's commands, the audio
	   control one, the streams' (OUT, IN) and their alternate settings;
	   those claimed; the DAA's country registers as read at the start
	   (16, 26, 30, 31, 59: country() changes them, on hook); the ring
	   detector as last told */
	s16 apple_dlc_ = 0, apple_mgmt_ = 1, apple_ac_ = -1;
	s16 apple_out_if_ = 3, apple_in_if_ = 4, apple_out_alt_ = 1, apple_in_alt_ = 1;
	std::vector<s16> apple_claimed_;
	Si3056Regs apple_regs_ = {};
	bool apple_regs_read_ = false;
	bool apple_ringing_ = false;
	/* SET_HOOK_STATE stalled: the hook is register 5's OH from then on */
	bool apple_hook_reg_ = false;
	/* on hook, each pump: a ring pulse every RING_PULSE_MS of the
	   device's clock while it rings (its ring notifications coming),
	   its end when they stop, none past a ring longer than any
	   cadence's; when it began, the last pulse */
	void apple_ring_tick();
	u64 apple_ring_since_ = 0, apple_ring_pulse_ = 0;
	/* the last ring notification (0 never), the ring detector's
	   reports so far */
	u64 apple_ring_last_ = 0, apple_ring_reports_ = 0;
	bool start_iso(Iso &s, s16 pkt);
	bool start_fifos();
	void close();

	static void LIBUSB_CALL in_done(libusb_transfer *t);
	static void LIBUSB_CALL out_done(libusb_transfer *t);
	static void LIBUSB_CALL intr_done(libusb_transfer *t);
	void in_complete(Iso &s, libusb_transfer *t);
	void out_fill(Iso &s, libusb_transfer *t, const s16 *lengths);
	void send_out(Iso &s);
	void voice_frame(dcore::Modem &m);
	u16 fifo_control2() const;
	void update_rhom();
	void gone(const char *why);
	void update_leds(dcore::Modem &m);
	u16 intl_hook(u16 v, bool off, bool now_off);

	Dte &dte_;
	std::unique_ptr<Chip> chip_;
	const char *name_ = "SmartUSB56";   /* in the messages */
	libusb_context *ctx_ = nullptr;
	libusb_device_handle *h_ = nullptr;
	bool claimed_ = false;
	u8 ep_intr_ = 0;
	libusb_transfer *intr_ = nullptr;
	/* the codec's stream, and the voice codec's (set_voice_codec()) */
	Iso iso_, viso_;
	s16 in_flight_ = 0;             /* transfers submitted */
	u8 intr_buf_[64] = {};          /* the ST7554's 4 octets, the sticks' 8, the Apple's endpoint's packet (64 at most, full speed) */
	s16 intr_len_ = 4;
	s16 fifo_samples_ = 0;          /* the device's own delay */
	/* the stick: its ring detector's changes (mod 256) so far, its
	   errors last seen */
	u8 ring_edges_ = 0;
	u16 underruns_ = 0, overruns_ = 0;
	/* its line side a Si3019 (else a Si3018); the country's settings,
	   its name, and whether they are still to be written */
	bool si3019_ = false;
	const Si3056Country *daa_ = &si3056_usa();
	std::string daa_name_ = "USA";
	bool daa_due_ = true;
	/* the WB stick: its gains (set_wb_gains()), dB; its LINK LED as
	   last set (-1: not yet) */
	f64 wb_tx_db_ = 0, wb_rx_db_ = 0;
	s16 wb_carrier_ = -1;
	s16 frame_ = 192;               /* 20 ms */
	s16 delay_ = 0;
	std::vector<s16> frame_in_, frame_out_;
	/* set_voice_codec(); +VLS's device (voice_route()); the handset's
	   microphone at the line's rate, not yet taken; the rate changes
	   between the two codecs (their phases), and a frame's samples for
	   the handset */
	VoiceLaw voice_law_ = VoiceLaw::None;
	/* set_rhom(), and whether the chip takes it (its revision); the
	   FIFO_CONTROL2 written last */
	bool rhom_ = false, rhom_ok_ = false;
	bool buzzer_ = false;           /* set_buzzer() */
	u16 fifo2_ = 0;
	u16 route_ = VOICE_DEVICE_LINE;
	std::deque<s16> mic_;
	f64 mic_pos_ = 0, ear_pos_ = 0;
	s16 mic_last_ = 0, ear_last_ = 0;
	std::vector<s16> frame_mic_, frame_ear_;
	/* DSVD's voice channel open on the handset (dsvd_voice_state()):
	   the microphone's samples for it (8000 a second) */
	bool dsvd_ = false;
	std::deque<s16> dsvd_mic_;
	/* DMODEM_USB_REC: the line recorded while off hook (rec_start()) */
	FILE *rec_ = nullptr;
	u64 rec_frames_ = 0;
	/* DMODEM_USB_TX_GAIN=<dB> (-20 to 20): the modem's samples to the
	   line scaled (in 1/4096ths: 4096 none), the samples clipped */
	s32 tx_gain_ = 4096;
	u64 tx_clipped_ = 0;
	/* DMODEM_USB_TX_GAIN=auto: the gain from the remote's answer tone
	   (tx_auto_frame()), in dB: set for this call yet; the tone's frames
	   heard (their levels, dBFS); the clipped samples at the start of
	   this second, its frames, the loudest of its samples before the
	   gain */
	bool tx_auto_ = false;
	bool tx_auto_set_ = false;
	f64 tx_auto_db_ = 0;
	s16 tx_tone_n_ = 0;
	f64 tx_tone_db_[10] = {};
	u64 tx_clip_mark_ = 0;
	s16 tx_clip_frames_ = 0;
	s32 tx_clip_peak_ = 0;
	/* the gain, dB */
	/* the device's configuration: the active one's, else its first
	   (Android: libusb asks the device for the active one when it wraps
	   the app's fd; the Agere, started again, gave none: "not found") */
	int config(libusb_config_descriptor **cfg);
	void tx_gain_db(f64 db);
	/* auto: the gain from the start of the call or the last one's tone */
	void tx_auto_start();
	/* auto: a frame looked at (the remote's 2100 Hz tone while the modem
	   is quiet; clipping), the call online or not */
	void tx_auto_frame(bool online);
	bool running_ = false;
	bool dead_ = false;
	u16 gpio_ = 0;
	bool st75951_ = false;          /* the ST7554's codec an ST75951/2 */
	bool leds_ = false;             /* set_leds() */
	bool data_seen_ = false;        /* data in this call (the data LED) */
	bool online_seen_ = false;      /* the call online at a pump's end */
	bool wake_ = false;             /* set_wake() */
	bool handset_ = false;          /* set_handset() */
	bool handset_due_ = false;      /* GPIO 2 changed: to be read */
	/* set_international(); the country's DC bit and Australian timer
	   (country()); pulse dialling under way; the timer's end (the
	   samples' count; 0: none) */
	bool intl_ = false, intl_dc_ = false, intl_aus_ = false;
	bool pulse_active_ = false;
	u64 aus_end_ = 0;
	/* transfers that could not be submitted again (the device
	   suspended): retried every RESUME_MS by resume(), the time of the
	   first (ms of the system's clock) */
	std::vector<libusb_transfer *> parked_;
	u64 parked_since_ = 0, resume_tried_ = 0;
	enum { RESUME_MS = 1000, RESUME_GIVE_UP_MS = 30000 };
	u16 rings_ = 0;                 /* ring detector changes not given */
	/* the Agere modem: its ROM's version (0xffff unknown); the samples
	   sent (OUT transfers done) less those come (IN), which sets each OUT
	   transfer's 46, 48 or 50 (agere_fill()); its transfers each way
	   (DMODEM_AGERE_TRANSFERS, 2 to MAX_TRANSFERS: 16); the ring bit last
	   seen; the status words logged; the samples' count and the clock
	   when they started (the rate checked once), their range then */
	u16 agere_rom_ = 0xffff;
	/* its codec a Polaris DAA (else a Mercury) */
	bool agere_polaris_ = false;
	/* its codec found (agere_polaris_ known): close() may put it on hook */
	bool agere_codec_ = false;
	s64 agere_lead_ = 0;
	/* the transfers done each way, their samples, not yet paired: the
	   k-th OUT transfer with the k-th IN one, the same packets' times
	   (the ROM answers each OUT packet with an IN one); the paired ones'
	   OUT samples less IN, the modem's transmit ring's lead past its 24;
	   the OUT transfers made one longer or shorter */
	std::deque<s32> agere_ins_, agere_outs_;
	s64 agere_drift_ = 0;
	/* the corrections of the OUT transfers in flight (not yet in
	   agere_drift_) */
	s64 agere_pending_ = 0;
	u64 agere_longer_ = 0, agere_shorter_ = 0;
	void agere_pair();
	s16 agere_transfers_ = 16;
	/* the playback's lead it may have past pump()'s (4 frames: more is
	   a stall caught up, dropped) */
	s32 agere_ahead_ = 0;
	bool agere_ring_ = false;
	/* the line's clock when the ring bit was last seen (0: never); the
	   GPIO outputs as last written (the LEDs' bits, agere_leds()) */
	u64 agere_ring_ms_ = 0;
	u16 agere_gpio_ = 0;
	/* the line's clock when data last passed online (READY/DATA's
	   flicker) */
	u64 agere_data_ms_ = 0;
	u16 agere_status_ = 0;
	u64 agere_t0_ = 0, agere_n0_ = 0;
	bool agere_rate_said_ = false;
	/* the stream's counts for the log: samples in and out, the lead's
	   least and most since the last log, OUT packets of silence (the
	   playback had none), odd IN packets; when samples last came, the
	   last log of them, the stream stopped */
	u64 agere_in_n_ = 0, agere_out_n_ = 0, agere_short_ = 0;
	s64 agere_lead_lo_ = 0, agere_lead_hi_ = 0;
	u32 agere_odd_ = 0;
	u64 agere_in_bad_ = 0, agere_in_short_ = 0;
	/* the IN packets that came; the log told that none come */
	u64 agere_in_good_ = 0;
	bool agere_in_dead_said_ = false;
	/* the stream to be started again with the next word (by pump():
	   not in a transfer's callback); the next of the words to try (-1:
	   none); IN packets come after a try (logged by pump()) */
	bool agere_retry_ = false, agere_came_ = false;
	s16 agere_try_ = -1;
	/* the words of 0x0c after which the device stopped answering */
	std::vector<u16> agere_hung_;
	/* the isochronous alternate setting (1, or 3 with
	   DMODEM_AGERE_ALT), command 0x0c's four words (Windows', or
	   DMODEM_AGERE_START's) */
	u8 agere_alt_ = 1;
	u16 agere_start_words_[4] = { 2, 0, 24, 0x2aaa };
	/* the samples' range since the last log of the counts; the status
	   words' changes said (a few) */
	s16 agere_win_lo_ = 0, agere_win_hi_ = 0;
	bool agere_win_seen_ = false;
	u32 agere_status_said_ = 0;
	u64 agere_last_in_ms_ = 0, agere_stats_ms_ = 0;
	bool agere_stopped_ = false;
	s16 agere_lo_ = 0, agere_hi_ = 0;
	bool agere_seen_ = false;
};

} // namespace dmd

#endif
