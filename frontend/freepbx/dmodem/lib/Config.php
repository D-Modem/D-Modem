<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// Config.php - the module's settings and profiles: their defaults, their
// checks, and dmodem.conf made from them (as app_dmodem and dmodem-ari
// read it: frontend/asterisk/dmodem.conf.sample).

namespace FreePBX\modules\Dmodem;

require_once __DIR__ . '/Dialout.php';
require_once __DIR__ . '/FaxMail.php';
require_once __DIR__ . '/Dialplan.php';
require_once __DIR__ . '/FaxSend.php';
require_once __DIR__ . '/FaxJunk.php';
require_once __DIR__ . '/MailParse.php';
require_once __DIR__ . '/Mail2Fax.php';

class Config
{
	/* where a profile's data goes (dmodem.conf mode) */
	const MODES = ['tcp', 'unix', 'exec'];
	/* the network's G.711 law (auto: the channel's) */
	const LAWS = ['auto', 'ulaw', 'alaw'];
	/* the clear 64 kbit/s channel (an ISDN data call): for a call with
	   a digital bearer or in CLEARMODE (auto), every call, or none */
	const CLEARS = ['auto', 'yes', 'no'];
	/* a DSVD or ASVD modem's voice channel: none, to the extension,
	   opened by ours at once */
	const VOICE_DSVD = ['no', 'yes', 'open'];
	/* what answers the calls: dmodem-ari beside Asterisk through Stasis()
	   (the default), or app_dmodem's DModem() in an Asterisk that built
	   it itself (LICENSING.md: a built app_dmodem isn't distributed) */
	const ENGINES = ['app', 'ari'];
	/* the fax rates T.30 can be held to */
	const FAX_RATES = [14400, 12000, 9600, 7200, 4800, 2400];
	/* names a profile can't have: dmodem.conf's [general], and the
	   commands of dmodem-ari's Stasis() and the fax destination */
	const RESERVED = ['general', 'receivefax', 'sendfax', 'faxdetect'];
	/* the paper sizes of the PDF of a fax (FaxPdf::PAPER) */
	const PAPERS = ['letter', 'a4'];

	/* the settings of a new install */
	public static function defaultSettings()
	{
		return [
			'engine' => 'ari',
			'debug' => 0,
			'fax_dir' => '/var/spool/asterisk/fax',
			'fax_ident' => '',
			/* the header line on each page sent (empty: none) */
			'fax_header' => '',
			'fax_max_rate' => 14400,
			/* no page below this rate (0: none) */
			'fax_min_rate' => 0,
			'fax_ecm' => true,
			'fax_t38' => true,
			'fax_destination' => true,
			/* the fax log: days that a received fax is kept, its
			   file too (0: all kept) */
			'fax_keep_days' => 0,
			/* junk fax control (FaxJunk): the caller IDs that are
			   blocked, those that are never blocked, and "only the
			   allow list" */
			'fax_block' => '',
			'fax_allow' => '',
			'fax_allow_only' => false,
			/* fax-to-email (FaxMail): the PDF's paper, what goes
			   with the message, its sender, subject and text */
			'fax_paper' => 'letter',
			'fax_attach' => 'pdf',
			'fax_email_from' => '',
			'fax_email_subject' => 'Fax from {cid} ({pages} pages)',
			'fax_email_body' => "A fax came from {cid} (fax number {remote}): {pages} pages, {status}.\nReceived {date} for {recipient}.",
			/* sending faxes (FaxSend): the tries after the first,
			   the minutes between tries, when the result goes by
			   email and to whom, Ghostscript (PDF to fax pages),
			   and the cover page's company lines */
			'fax_retries' => 1,
			'fax_retry_delay' => 5,
			'fax_notify' => 'failure',
			'fax_notify_email' => '',
			'fax_ghostscript' => '/usr/bin/gs',
			/* LibreOffice: Office documents to PDF ('': none,
			   the default: an administrator turns it on) */
			'fax_office' => '',
			/* the numbers that a fax may go to: a regular
			   expression that the number must match ('': all
			   numbers that the form takes), and a block list
			   (the form of fax_block) of prefixes that it must
			   not start with.  The defaults: digits only (no *
			   feature codes, no # and no +), and not the usual
			   international and premium-rate prefixes */
			'fax_dial_allow' => '^[0-9]{3,15}$',
			'fax_dial_block' => "00*\n011*\n1900*\n1976*\n900*\n0900*",
			/* the most faxes that one sender (a UCP user, the
			   send API, an email sender) may queue in one hour
			   (0: no limit; the administrator's page has none) */
			'fax_rate_limit' => 20,
			/* the send API (the Ajax commands sendfax and
			   faxstatus with a token): on, and its token */
			'fax_api' => false,
			'fax_api_token' => '',
			/* email to fax (Mail2Fax): on, the spool folder (the
			   mail system writes it), the domain of the addresses
			   ('': all), the senders that may send, a PIN in the
			   subject ('': none), and the mail's text on a cover
			   page */
			'mail2fax' => false,
			'mail2fax_spool' => '/var/spool/asterisk/fax/mail2fax',
			'mail2fax_domain' => '',
			'mail2fax_senders' => '',
			'mail2fax_pin' => '',
			/* the authserv-id of the mail server's own
			   Authentication-Results header: when set, a
			   message must pass DMARC, or DKIM or SPF for the
			   domain of its From address ('': no check) */
			'mail2fax_auth' => '',
			/* the old rule: the From address on the senders
			   list is enough, with no PIN and no check of the
			   mail server (not recommended) */
			'mail2fax_trust_from' => false,
			/* Office files of a message go to LibreOffice too
			   (off: only its PDF and TIFF files are sent) */
			'mail2fax_office' => false,
			'mail2fax_cover' => true,
			'fax_cover_name' => '',
			'fax_cover_address' => '',
			'fax_cover_phone' => '',
			'fax_cover_web' => '',
			'fax_cover_footer' => '',
			'ari_url' => 'http://127.0.0.1:8088',
			'ari_user' => 'dmodem',
			'ari_password' => '',
			'ari_app' => 'dmodem',
			/* the Stasis app of dmodem-ari-diag, for the
			   diagnostic profiles */
			'diag_ari_app' => 'dmodem-diag',
			'ari_t38' => false,
			'sip_endpoint' => 'dmodem',
			'sip_bind' => '127.0.0.1:5090',
			/* dialling out (Dialout): the context the number is
			   dialled in (FreePBX's outbound routes), the caller ID,
			   how long it may ring */
			'dialout_context' => 'from-internal',
			'dialout_callerid' => '',
			'dialout_ring' => 60,
		];
	}

	/* a new profile's fields */
	public static function defaultProfile()
	{
		return [
			'name' => '',
			'description' => '',
			'mode' => 'tcp',
			'host' => '127.0.0.1',
			'port' => 2323,
			'path' => '',
			'command' => '',
			'header' => false,
			'handoff' => false,
			'law' => 'auto',
			'clear' => 'auto',
			'init' => '',
			'answer' => '',
			'timeout' => 60,
			'fax' => true,
			'voice' => '',
			'voice_listen' => 3,
			'voice_dsvd' => 'no',
			/* the call runs on the diagnostic engine
			   (docs/debug-line.md) */
			'diag' => false,
		];
	}

	/* a checkbox or yes/no value as a bool */
	private static function flag($v)
	{
		if (is_bool($v))
			return $v;
		return in_array(strtolower(trim((string)$v)),
				['1', 'yes', 'on', 'true'], true);
	}

	/* v (a form's or the store's yes, no, 1, true and the like) as a
	   bool */
	public static function flagValue($v)
	{
		return self::flag($v);
	}

	/* a form's (or the store's) values over the defaults, as the store
	   keeps them: strings trimmed, numbers as ints, flags as bools.
	   Fields the defaults don't have are dropped */
	private static function normalize(array $in, array $defaults)
	{
		$out = [];
		foreach ($defaults as $k => $def) {
			if (!array_key_exists($k, $in)) {
				/* an unchecked checkbox is not posted at all */
				$out[$k] = is_bool($def) ? false : $def;
				continue;
			}
			$v = $in[$k];
			if (is_bool($def))
				$out[$k] = self::flag($v);
			elseif (is_int($def))
				$out[$k] = is_numeric($v) ? (int)$v : $v;
			else
				$out[$k] = trim((string)$v);
		}
		return $out;
	}

	/* a profile from the form: see normalize() */
	public static function normalizeProfile(array $in)
	{
		$p = self::normalize($in, self::defaultProfile());
		$p['name'] = strtolower($p['name']);
		return $p;
	}

	/* the settings from the form: see normalize() */
	public static function normalizeSettings(array $in)
	{
		return self::normalize($in, self::defaultSettings());
	}

	/* true if s holds a character that would end or break a dmodem.conf
	   line (a newline, a NUL) */
	private static function breaksLine($s)
	{
		return preg_match('/[\x00\r\n]/', (string)$s) === 1;
	}

	/* an int in [lo, hi] */
	private static function intIn($v, $lo, $hi)
	{
		return is_int($v) && $v >= $lo && $v <= $hi;
	}

	/* what is wrong with profile p, field => message (empty: nothing);
	   taken: the names of the other profiles */
	public static function validateProfile(array $p, array $taken = [])
	{
		$e = [];
		if (!preg_match('/^[a-z0-9][a-z0-9_-]{0,39}$/', $p['name']))
			$e['name'] = _('A name of 1 to 40 letters, digits, - and _, starting with a letter or digit');
		elseif (in_array($p['name'], self::RESERVED, true) ||
			strpos($p['name'], Dialplan::RECIPIENT_PREFIX) === 0)
			$e['name'] = sprintf(_('"%s" is reserved'), $p['name']);
		elseif (in_array($p['name'], $taken, true))
			$e['name'] = _('There is a profile of that name already');
		if (self::breaksLine($p['description']) ||
		    strlen($p['description']) > 100)
			$e['description'] = _('One line of 100 characters at most');
		if (!in_array($p['mode'], self::MODES, true))
			$e['mode'] = _('tcp, unix or exec');
		if ($p['mode'] === 'tcp') {
			if (!preg_match('/^[A-Za-z0-9._:-]{1,253}$/', $p['host']))
				$e['host'] = _('A host name or an IP address');
			if (!self::intIn($p['port'], 1, 65535))
				$e['port'] = _('A port from 1 to 65535');
		} elseif ($p['mode'] === 'unix') {
			if (!preg_match('#^/[^\x00\r\n;]{1,200}$#', $p['path']))
				$e['path'] = _('An absolute path to the socket');
		} elseif ($p['mode'] === 'exec') {
			if ($p['command'] === '' || self::breaksLine($p['command']))
				$e['command'] = _('The program to run, on one line');
		}
		if ($p['handoff'] && ($p['mode'] !== 'unix' || !$p['header']))
			$e['handoff'] = _('The line itself goes only to a unix socket server, with the call details first');
		if (!in_array($p['law'], self::LAWS, true))
			$e['law'] = _('auto, ulaw or alaw');
		if (!in_array($p['clear'], self::CLEARS, true))
			$e['clear'] = _('auto, yes or no');
		foreach (['init', 'answer'] as $k)
			if (self::breaksLine($p[$k]) || strlen($p[$k]) > 200)
				$e[$k] = _('One line of AT commands, 200 characters at most');
			elseif ($p[$k] !== '' && stripos($p[$k], 'AT') !== 0)
				$e[$k] = _('AT commands, starting with AT');
		if (!self::intIn($p['timeout'], 5, 600))
			$e['timeout'] = _('From 5 to 600 seconds');
		if ($p['voice'] !== '' && !preg_match(
			'/^[A-Za-z0-9_*#+.-]{1,40}(@[A-Za-z0-9_.-]{1,79})?$/',
			$p['voice']))
			$e['voice'] = _('An extension, or extension@context');
		if (!self::intIn($p['voice_listen'], 0, 30))
			$e['voice_listen'] = _('From 0 to 30 seconds');
		if (!in_array($p['voice_dsvd'], self::VOICE_DSVD, true))
			$e['voice_dsvd'] = _('no, yes or open');
		if ($p['voice'] === '' && $p['voice_dsvd'] !== 'no')
			$e['voice_dsvd'] = _('The voice channel goes to the voice extension: set one');
		return $e;
	}

	/* what is wrong with settings s, field => message */
	public static function validateSettings(array $s)
	{
		$e = [];
		if (!in_array($s['engine'], self::ENGINES, true))
			$e['engine'] = _('app or ari');
		if (!self::intIn($s['debug'], 0, 3))
			$e['debug'] = _('0 to 3');
		/* (its name goes into the fax-to-email command line) */
		if (!preg_match('#^/[A-Za-z0-9/._-]{0,200}$#', $s['fax_dir']))
			$e['fax_dir'] = _('An absolute path of letters, digits, /, ., _ and -');
		if (!preg_match('/^[0-9+ ]{0,20}$/', $s['fax_ident']))
			$e['fax_ident'] = _('Up to 20 digits, + and spaces');
		if (!preg_match('/^[\x20-\x7e]{0,63}$/', $s['fax_header']))
			$e['fax_header'] = _('Up to 63 characters, no line breaks');
		if (!in_array($s['fax_max_rate'], self::FAX_RATES, true))
			$e['fax_max_rate'] = _('One of the fax rates');
		if ($s['fax_min_rate'] !== 0 &&
		    !in_array($s['fax_min_rate'], self::FAX_RATES, true))
			$e['fax_min_rate'] = _('None, or one of the fax rates');
		elseif (!isset($e['fax_max_rate']) &&
			$s['fax_min_rate'] > $s['fax_max_rate'])
			$e['fax_min_rate'] = _('Not above the fastest rate');
		if (!self::intIn($s['fax_keep_days'], 0, 3650))
			$e['fax_keep_days'] = _('From 0 (keep all) to 3650 days');
		foreach (['fax_block', 'fax_allow'] as $k) {
			$why = FaxJunk::listError($s[$k]);
			if ($why !== '')
				$e[$k] = $why;
		}
		if ($s['fax_allow_only'] && !FaxJunk::parse($s['fax_allow']))
			$e['fax_allow'] = _('Only the allow list: put a number on it');
		if (!in_array($s['fax_paper'], self::PAPERS, true))
			$e['fax_paper'] = _('Letter or A4');
		if (!in_array($s['fax_attach'], FaxMail::ATTACH, true))
			$e['fax_attach'] = _('PDF, TIFF or both');
		if ($s['fax_email_from'] !== '' && !self::fromOk($s['fax_email_from']))
			$e['fax_email_from'] = _('An email address, or Name <address>');
		if (self::breaksLine($s['fax_email_subject']) ||
		    strlen($s['fax_email_subject']) > 200)
			$e['fax_email_subject'] = _('One line of 200 characters at most');
		if (strpos($s['fax_email_body'], "\0") !== false ||
		    strlen($s['fax_email_body']) > 4000)
			$e['fax_email_body'] = _('4000 characters at most');
		if (!self::intIn($s['fax_retries'], 0, 3))
			$e['fax_retries'] = _('From 0 to 3');
		if (!self::intIn($s['fax_retry_delay'], 1, 120))
			$e['fax_retry_delay'] = _('From 1 to 120 minutes');
		if (!in_array($s['fax_notify'], FaxSend::NOTIFY, true))
			$e['fax_notify'] = _('Never, always, on success or on failure');
		if ($s['fax_notify_email'] !== '' && !FaxMail::addressOk($s['fax_notify_email']))
			$e['fax_notify_email'] = _('An email address, or empty');
		if (!preg_match('#^/[A-Za-z0-9/._-]{1,200}$#', $s['fax_ghostscript']))
			$e['fax_ghostscript'] = _('An absolute path of letters, digits, /, ., _ and -');
		if ($s['fax_office'] !== '' && !preg_match('#^/[A-Za-z0-9/._-]{1,200}$#', $s['fax_office']))
			$e['fax_office'] = _('Empty, or an absolute path of letters, digits, /, ., _ and -');
		if ($s['fax_api_token'] !== '' && !self::tokenHashOk($s['fax_api_token']) &&
		    !self::tokenOk($s['fax_api_token']))
			$e['fax_api_token'] = _('32 to 128 letters, digits, _ and -, with 8 different characters at least');
		elseif ($s['fax_api'] && $s['fax_api_token'] === '')
			$e['fax_api_token'] = _('The send API needs a token');
		if (!preg_match('#^/[A-Za-z0-9/._-]{1,200}$#', $s['mail2fax_spool']))
			$e['mail2fax_spool'] = _('An absolute path of letters, digits, /, ., _ and -');
		if ($s['mail2fax_domain'] !== '' &&
		    !preg_match('/^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$/', $s['mail2fax_domain']))
			$e['mail2fax_domain'] = _('A domain, for example fax.example.com, or empty');
		$why = Mail2Fax::sendersError($s['mail2fax_senders']);
		if ($why !== '')
			$e['mail2fax_senders'] = $why;
		elseif ($s['mail2fax'] && !Mail2Fax::senders($s['mail2fax_senders']))
			$e['mail2fax_senders'] = _('Email to fax needs a sender on the list');
		if ($s['mail2fax_pin'] !== '' && !preg_match('/^[A-Za-z0-9]{4,32}$/', $s['mail2fax_pin']))
			$e['mail2fax_pin'] = _('4 to 32 letters and digits, or empty');
		elseif ($s['mail2fax'] && !$s['mail2fax_trust_from'] &&
			$s['mail2fax_pin'] === '' && $s['mail2fax_auth'] === '')
			$e['mail2fax_pin'] = _('Email to fax needs a PIN, or a check of the mail server');
		if ($s['mail2fax_auth'] !== '' &&
		    !preg_match('/^[A-Za-z0-9.-]{1,253}$/', $s['mail2fax_auth']))
			$e['mail2fax_auth'] = _('The mail server\'s host name, as its Authentication-Results header has it, or empty');
		if (!FaxSend::dialPatternOk($s['fax_dial_allow']))
			$e['fax_dial_allow'] = _('A regular expression of 200 characters at most, or empty');
		$why = FaxJunk::listError($s['fax_dial_block']);
		if ($why !== '')
			$e['fax_dial_block'] = $why;
		if (!self::intIn($s['fax_rate_limit'], 0, 10000))
			$e['fax_rate_limit'] = _('From 0 (no limit) to 10000 faxes');
		foreach (['fax_cover_name', 'fax_cover_phone', 'fax_cover_web',
			  'fax_cover_footer'] as $k)
			if (self::breaksLine($s[$k]) || strlen($s[$k]) > 100)
				$e[$k] = _('One line of 100 characters at most');
		if (strpos($s['fax_cover_address'], "\0") !== false ||
		    strlen($s['fax_cover_address']) > 300 ||
		    substr_count($s['fax_cover_address'], "\n") > 4)
			$e['fax_cover_address'] = _('5 lines and 300 characters at most');
		if (!preg_match('/^[A-Za-z0-9_.-]{1,79}$/', $s['dialout_context']))
			$e['dialout_context'] = _('A dialplan context, e.g. from-internal');
		if (!Dialout::callerIdOk($s['dialout_callerid']))
			$e['dialout_callerid'] = _('A number, or "Name" <number>');
		if (!self::intIn($s['dialout_ring'], 5, 300))
			$e['dialout_ring'] = _('From 5 to 300 seconds');
		if ($s['engine'] === 'ari') {
			if (!preg_match('#^https?://[^\s;]{1,200}$#', $s['ari_url']))
				$e['ari_url'] = _('http://host:port of Asterisk\'s HTTP server');
			if (!preg_match('/^[A-Za-z0-9._-]{1,64}$/', $s['ari_user']))
				$e['ari_user'] = _('The ARI user of ari.conf');
			if (self::breaksLine($s['ari_password']) ||
			    strlen($s['ari_password']) > 128)
				$e['ari_password'] = _('One line, 128 characters at most');
			if (!preg_match('/^[A-Za-z0-9._-]{1,64}$/', $s['ari_app']))
				$e['ari_app'] = _('Letters, digits, ., - and _');
			if (!preg_match('/^[A-Za-z0-9._-]{1,64}$/', $s['diag_ari_app']))
				$e['diag_ari_app'] = _('Letters, digits, ., - and _');
			elseif ($s['diag_ari_app'] === $s['ari_app'])
				$e['diag_ari_app'] = _('A different app from the Stasis app');
			if ($s['ari_t38']) {
				if (!preg_match('/^[A-Za-z0-9._-]{1,64}$/',
						$s['sip_endpoint']))
					$e['sip_endpoint'] = _('A PJSIP endpoint name');
				if (!preg_match('/^[A-Za-z0-9.:\[\]-]{1,64}:[0-9]{1,5}$/',
						$s['sip_bind']))
					$e['sip_bind'] = _('address:port');
			}
		}
		return $e;
	}

	/* the prefix of a send API token that is kept as its SHA-256 hash */
	const TOKEN_HASH = 'sha256:';

	/* true if t is a good send API token as an administrator types
	   it: 32 to 128 letters, digits, _ and -, with 8 different
	   characters at least (not "aaaa...") */
	public static function tokenOk($t)
	{
		$t = (string)$t;
		return preg_match('/^[A-Za-z0-9_-]{32,128}$/', $t) === 1 &&
			count(array_unique(str_split($t))) >= 8;
	}

	/* true if t is a token as the store keeps it: TOKEN_HASH and the
	   64 hex digits of the SHA-256 hash of the token */
	public static function tokenHashOk($t)
	{
		return preg_match('/^' . preg_quote(self::TOKEN_HASH, '/') . '[0-9a-f]{64}$/',
				  (string)$t) === 1;
	}

	/* token t as the store keeps it: its hash (a hash, or '', stays as
	   it is) */
	public static function tokenHash($t)
	{
		$t = (string)$t;
		if ($t === '' || self::tokenHashOk($t))
			return $t;
		return self::TOKEN_HASH . hash('sha256', $t);
	}

	/* true if token t (as a program gives it) is the token that the
	   store keeps as stored (a hash, or the token itself from an older
	   version); the comparison takes the same time for each value */
	public static function tokenMatches($stored, $t)
	{
		$stored = (string)$stored;
		$t = (string)$t;
		if ($stored === '' || $t === '')
			return false;
		if (self::tokenHashOk($stored))
			return hash_equals($stored, self::TOKEN_HASH . hash('sha256', $t));
		return hash_equals($stored, $t);
	}

	/* true if f is a sender: an address, or Name <address> */
	public static function fromOk($f)
	{
		if (FaxMail::addressOk($f))
			return true;
		return preg_match('/^([^<>"\x00-\x1f]{1,100}) <([^<>\s]+)>$/', $f, $m) === 1 &&
			FaxMail::addressOk($m[2]);
	}

	/* a new fax recipient's fields: the id of its destination
	   (app-dmodem,fax-<id>,1), its name, its email address (or its User
	   Manager user's), what goes with the message ('' the settings'),
	   and whether the User Manager page of its user made it */
	public static function defaultRecipient()
	{
		return [
			'id' => '',
			'name' => '',
			'email' => '',
			'user' => '',
			'attach' => '',
			'userman' => false,
		];
	}

	/* a recipient from the form: see normalize() */
	public static function normalizeRecipient(array $in)
	{
		$r = self::normalize($in, self::defaultRecipient());
		$r['id'] = strtolower($r['id']);
		return $r;
	}

	/* what is wrong with recipient r, field => message; taken: the ids
	   of the others; users: User Manager's users (username => email),
	   null if it is not installed */
	public static function validateRecipient(array $r, array $taken = [],
						 ?array $users = null)
	{
		$e = [];
		if (!preg_match('/^[a-z0-9][a-z0-9_]{0,31}$/', $r['id']))
			$e['id'] = _('An id of 1 to 32 letters, digits and _, starting with a letter or digit');
		elseif (in_array($r['id'], $taken, true))
			$e['id'] = _('There is a recipient of that id already');
		if ($r['name'] === '' || self::breaksLine($r['name']) ||
		    strlen($r['name']) > 100)
			$e['name'] = _('A name, one line of 100 characters at most');
		if ($r['user'] !== '' && ($users === null ||
					  !array_key_exists($r['user'], $users)))
			$e['user'] = _('A user of User Manager');
		if ($r['email'] === '' && $r['user'] === '')
			$e['email'] = _('An email address, or a User Manager user');
		elseif ($r['email'] !== '' && !FaxMail::addressOk($r['email']))
			$e['email'] = _('One email address');
		if ($r['attach'] !== '' && !in_array($r['attach'], FaxMail::ATTACH, true))
			$e['attach'] = _('The default, PDF, TIFF or both');
		return $e;
	}

	/* the fax detection of an inbound route (its DID and caller ID
	   number): on or off, what it listens for (both, cng or t38), how
	   long (seconds), ring tone to the caller while it listens, where a
	   fax goes (a destination), and listening during the rest of the
	   call (in IVRs and announcements; app_dmodem only) */
	public static function defaultDidFax()
	{
		return [
			'detect' => false,
			'listen' => 'both',
			'wait' => 4,
			'ring' => true,
			'dest' => '',
			'during' => false,
		];
	}

	/* an inbound route's fax detection from the form or the store: see
	   normalize() */
	public static function normalizeDidFax(array $in)
	{
		return self::normalize($in, self::defaultDidFax());
	}

	/* what is wrong with the fax detection f, field => message */
	public static function validateDidFax(array $f)
	{
		$e = [];
		if (!in_array($f['listen'], ['both', 'cng', 't38'], true))
			$e['listen'] = _('CNG and T.38, CNG only or T.38 only');
		if (!self::intIn($f['wait'], 1, 30))
			$e['wait'] = _('1 to 30 seconds');
		if ($f['detect'] &&
		    !preg_match('/^[A-Za-z0-9_.+*#-]+,[A-Za-z0-9_.+*#\/-]+,[0-9]+$/', $f['dest']))
			$e['dest'] = _('A destination for the faxes');
		return $e;
	}

	/* the key of an inbound route's fax detection: <DID>/<caller ID
	   number>, as FreePBX's inbound routes name a route (extdisplay);
	   null if the route's numbers have characters that a key cannot have */
	public static function didKey($did, $cid)
	{
		$did = trim(str_replace(['<', '>'], '', (string)$did));
		$cid = trim(str_replace(['<', '>'], '', (string)$cid));
		if (!preg_match('/^[A-Za-z0-9_.+*#\[\]!-]{0,80}$/', $did) ||
		    !preg_match('/^[A-Za-z0-9_.+*#\[\]!-]{0,80}$/', $cid))
			return null;
		return $did . '/' . $cid;
	}

	/* v as a dmodem.conf value: its ';' written '\;' (else the rest is
	   a comment), the line breaks gone */
	public static function escape($v)
	{
		if (is_bool($v))
			return $v ? 'yes' : 'no';
		$v = preg_replace('/[\x00\r\n]+/', ' ', (string)$v);
		return str_replace(';', '\\;', $v);
	}

	/* a profile's voice extension as dmodem.conf has it: a bare
	   extension is FreePBX's, in from-internal */
	public static function voiceTarget($v)
	{
		return strpos($v, '@') === false ? $v . '@from-internal' : $v;
	}

	/* "name = value" */
	private static function line($name, $value)
	{
		return $name . ' = ' . self::escape($value);
	}

	/* dmodem.conf of the settings and the profiles (name => profile),
	   the profiles in name order */
	public static function render(array $settings, array $profiles)
	{
		$s = array_merge(self::defaultSettings(), $settings);
		$o = [];
		$o[] = '; dmodem.conf: the profiles of DModem() (app_dmodem) and dmodem-ari';
		$o[] = '; Made by the FreePBX module D-Modem (Applications > D-Modem):';
		$o[] = '; edit the profiles there, not here.';
		$o[] = '';
		$o[] = '[general]';
		$o[] = self::line('debug', (int)$s['debug']);
		$o[] = self::line('fax_dir', $s['fax_dir']);
		if ($s['fax_ident'] !== '')
			$o[] = self::line('fax_ident', $s['fax_ident']);
		if ($s['fax_header'] !== '')
			$o[] = self::line('fax_header', $s['fax_header']);
		$o[] = self::line('fax_max_rate', (int)$s['fax_max_rate']);
		if ((int)$s['fax_min_rate'] > 0)
			$o[] = self::line('fax_min_rate', (int)$s['fax_min_rate']);
		$o[] = self::line('fax_ecm', (bool)$s['fax_ecm']);
		$o[] = self::line('fax_t38', (bool)$s['fax_t38']);
		if ($s['engine'] === 'ari') {
			$o[] = self::line('ari_url', $s['ari_url']);
			$o[] = self::line('ari_user', $s['ari_user']);
			$o[] = self::line('ari_password', $s['ari_password']);
			$o[] = self::line('ari_app', $s['ari_app']);
			if ($s['ari_t38']) {
				$o[] = self::line('t38', true);
				$o[] = self::line('sip_endpoint', $s['sip_endpoint']);
				$o[] = self::line('sip_bind', $s['sip_bind']);
			}
		}
		ksort($profiles, SORT_STRING);
		foreach ($profiles as $name => $p) {
			$p = array_merge(self::defaultProfile(), $p);
			$o[] = '';
			if ($p['description'] !== '')
				$o[] = '; ' . preg_replace('/[\x00\r\n]+/', ' ',
							   $p['description']);
			$o[] = '[' . $name . ']';
			$o[] = self::line('mode', $p['mode']);
			if ($p['mode'] === 'tcp') {
				$o[] = self::line('host', $p['host']);
				$o[] = self::line('port', (int)$p['port']);
			} elseif ($p['mode'] === 'unix') {
				$o[] = self::line('path', $p['path']);
			} else {
				$o[] = self::line('command', $p['command']);
			}
			if ($p['mode'] !== 'exec')
				$o[] = self::line('header', (bool)$p['header']);
			if ($p['mode'] === 'unix')
				$o[] = self::line('handoff', (bool)$p['handoff']);
			$o[] = self::line('law', $p['law']);
			$o[] = self::line('clear', $p['clear']);
			if ($p['init'] !== '')
				$o[] = self::line('init', $p['init']);
			if ($p['answer'] !== '')
				$o[] = self::line('answer', $p['answer']);
			$o[] = self::line('timeout', (int)$p['timeout']);
			$o[] = self::line('fax', (bool)$p['fax']);
			if ($p['voice'] !== '') {
				$o[] = self::line('voice', self::voiceTarget($p['voice']));
				$o[] = self::line('voice_listen', (int)$p['voice_listen']);
				if ($p['voice_dsvd'] !== 'no')
					$o[] = self::line('voice_dsvd', $p['voice_dsvd']);
			}
		}
		return implode("\n", $o) . "\n";
	}
}
