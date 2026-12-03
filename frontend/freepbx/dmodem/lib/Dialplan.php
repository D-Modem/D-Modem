<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// Dialplan.php - the module's context, app-dmodem: an extension for each
// profile (the destination app-dmodem,<profile>,1), receivefax, the fax
// destination, and fax-<id> for each fax recipient (the fax received,
// then mailed by the hangup handler, app-dmodem-fax2mail).  build() gives the steps; Dmodem::doDialplanHook()
// hands them to FreePBX, render() writes them as extensions.conf would
// (for the tests and the page that shows them).  A diagnostic profile
// also has the contexts of diagContexts().

namespace FreePBX\modules\Dmodem;

class Dialplan
{
	const CONTEXT = 'app-dmodem';
	/* the fax destination's extension */
	const FAX_EXTEN = 'receivefax';
	/* a fax recipient's extension: this and its id */
	const RECIPIENT_PREFIX = 'fax-';
	/* the hangup handler's context: a received fax into the fax log,
	   and to email for a recipient */
	const MAIL_CONTEXT = 'app-dmodem-fax2mail';

	/* the received fax's file name, in fax_dir: as app_dmodem names
	   the faxes it takes by itself, <date>-<time>-<caller>-<uniqueid> */
	public static function faxFile($dir)
	{
		return rtrim($dir, '/') .
			'/${STRFTIME(${EPOCH},,%Y%m%d-%H%M%S)}' .
			'-${FILTER(0-9A-Za-z+,${CALLERID(num)})}-${UNIQUEID}.tif';
	}

	/* the step that pushes the hangup handler (the fax log, and the
	   mail to recipient id: '' for none) */
	public static function pushHandler($id = '')
	{
		return ['Set', 'CHANNEL(hangup_handler_push)=' . self::MAIL_CONTEXT .
			',s,1(' . $id . ')'];
	}

	/* the steps that receive a fax into fax_dir (s the settings), the
	   fax log's (and recipient id's mail) hangup handler first */
	private static function receive(array $s, $label, $id = '')
	{
		$file = self::faxFile($s['fax_dir']);
		return [
			['NoOp', $label],
			self::pushHandler($id),
			$s['engine'] === 'ari' ?
				['Stasis', $s['ari_app'] . ',receivefax,' . $file] :
				['DModemReceiveFax', $file],
			['NoOp', 'D-Modem fax: ${DMODEMFAXSTATUS} ' .
			 '${DMODEMFAXPAGES} pages ${DMODEMFAXFILE}'],
			['Hangup', ''],
		];
	}

	/* the hangup handler (MAIL_CONTEXT, s): nothing for a call without
	   a fax (no DMODEMFAXSTATUS); else fwconsole (its path) dmodem
	   fax2mail with the recipient's id (ARG1, empty for none) and the
	   call's results.  Each value is filtered to the characters it can
	   have, inside '...', so that nothing of the call reaches the shell
	   as such */
	public static function mailHandler($fwconsole)
	{
		$q = function ($v) {
			return "'" . $v . "'";
		};
		return [
			['ExecIf', '$["${DMODEMFAXSTATUS}" = ""]?Return()'],
			['System', $fwconsole . ' dmodem fax2mail ' . implode(' ', [
				$q('${FILTER(a-z0-9_,${ARG1})}'),
				$q('${FILTER(0-9.,${UNIQUEID})}'),
				$q('${FILTER(A-Z_,${DMODEMFAXSTATUS})}'),
				$q('${FILTER(0-9,${DMODEMFAXPAGES})}'),
				$q('${FILTER(0-9+,${CALLERID(num)})}'),
				$q('${FILTER(0-9+ ,${DMODEMFAXREMOTE})}'),
				$q('${FILTER(A-Za-z0-9 .,${CALLERID(name)})}'),
				$q('${FILTER(0-9,${DMODEMFAXRATE})}'),
			])],
			['Return', ''],
		];
	}

	/* a sent fax's context (FaxSend::originate()): s when the far end
	   answers, failed when it does not */
	const FAXOUT_CONTEXT = 'app-dmodem-faxout';
	/* its hangup handler's context: the try's result to the queue */
	const SENT_CONTEXT = 'app-dmodem-faxsent';

	/* the extensions of FAXOUT_CONTEXT (s the settings; fwconsole its
	   path): the fax file of job DMODEMFAXJOB sent, its hangup handler
	   first; failed: the try's result without a call */
	public static function faxOut(array $s, $fwconsole)
	{
		$s = array_merge(Config::defaultSettings(), $s);
		$job = '${FILTER(a-z0-9,${DMODEMFAXJOB})}';
		$file = rtrim($s['fax_dir'], '/') . '/out-' . $job . '.tif';
		return [
			's' => [
				['NoOp', 'D-Modem fax job ' . $job],
				['Set', 'CHANNEL(hangup_handler_push)=' . self::SENT_CONTEXT .
				 ',s,1(' . $job . ')'],
				$s['engine'] === 'ari' ?
					['Stasis', $s['ari_app'] . ',sendfax,' . $file] :
					['DModemSendFax', $file],
				['NoOp', 'D-Modem fax job ' . $job .
				 ': ${DMODEMFAXSTATUS} ${DMODEMFAXPAGES} ${DMODEMFAXERROR}'],
				['Hangup', ''],
			],
			'failed' => [
				['System', $fwconsole . " dmodem faxsent '" . $job . "' " .
				 '\'${FILTER(0-9.,${UNIQUEID})}\' \'NOANSWER\' \'0\' \'0\' ' .
				 '\'REASON_${FILTER(0-9,${REASON})}\' \'\''],
				['Hangup', ''],
			],
		];
	}

	/* the hangup handler of a sent fax (SENT_CONTEXT, s): fwconsole
	   dmodem faxsent with the job (ARG1) and the try's results, each
	   filtered as mailHandler() does */
	public static function sentHandler($fwconsole)
	{
		$q = function ($v) {
			return "'" . $v . "'";
		};
		return [
			['System', $fwconsole . ' dmodem faxsent ' . implode(' ', [
				$q('${FILTER(a-z0-9,${ARG1})}'),
				$q('${FILTER(0-9.,${UNIQUEID})}'),
				$q('${IF($["${DMODEMFAXSTATUS}" = ""]?FAILED:${FILTER(A-Z,${DMODEMFAXSTATUS})})}'),
				$q('${FILTER(0-9,${DMODEMFAXPAGES})}'),
				$q('${FILTER(0-9,${DMODEMFAXRATE})}'),
				$q('${FILTER(A-Za-z0-9_,${DMODEMFAXERROR})}'),
				$q('${FILTER(0-9+ ,${DMODEMFAXREMOTE})}'),
			])],
			['Return', ''],
		];
	}

	/* the diagnostic profiles' contexts (docs/debug-line.md): the
	   caller's keys, the modulation the caller chose for the next call,
	   and the hangup handler that saves the call's result */
	const DIAG_KEY_CONTEXT = 'app-dmodem-diag-key';
	const DIAG_NEXT_CONTEXT = 'app-dmodem-diag-next';
	const DIAG_SAVE_CONTEXT = 'app-dmodem-diag-save';
	/* where dmodem-diag writes the next call's modem commands, a file
	   for each caller key */
	const DIAG_NEXT_DIR = '/var/lib/dmodem-diag/next';

	/* the steps of DIAG_KEY_CONTEXT (a Gosub): DMDIAG_CID (the caller
	   ID) and DMDIAG_IP (the caller's IPv4 address, PJSIP or chan_sip).
	   Only the characters that dmodem-diag keeps in a key stay */
	public static function diagKey()
	{
		return [
			['Set', 'DMDIAG_CID=${FILTER(0-9A-Za-z+*#.\x2d,${CALLERID(num)})}'],
			['ExecIf', '$["${DMDIAG_CID}" = "unknown"]?Set(DMDIAG_CID=)'],
			['Set', 'DMDIAG_IP='],
			['GotoIf', '$["${CHANNEL(channeltype)}" = "PJSIP"]?pjsip'],
			['GotoIf', '$["${CHANNEL(channeltype)}" = "SIP"]?sip'],
			['Return', ''],
			['Set', 'DMDIAG_IP=${CUT(CHANNEL(pjsip,remote_addr),:,1)}', 'pjsip'],
			['Goto', 'clean'],
			['Set', 'DMDIAG_IP=${CHANNEL(peerip)}', 'sip'],
			['Set', 'DMDIAG_IP=${FILTER(0-9A-Za-z.,${DMDIAG_IP})}', 'clean'],
			['Return', ''],
		];
	}

	/* the steps of DIAG_NEXT_CONTEXT (a Gosub, after diagKey()): the
	   modem commands that the caller chose on the debug line for the
	   next call (its key M) into DMODEMDIAGINIT.  The file of the caller
	   ID comes first, then the file of the address.  The file is for one
	   call: it is deleted */
	public static function diagNext()
	{
		$d = self::DIAG_NEXT_DIR . '/';
		return [
			['GotoIf', '$["${DMDIAG_CID}" = ""]?ip'],
			['Set', 'DMDIAG_NEXT=' . $d . '${DMDIAG_CID}'],
			['GotoIf', '${STAT(e,${DMDIAG_NEXT})}?found'],
			['GotoIf', '$["${DMDIAG_IP}" = ""]?done', 'ip'],
			['Set', 'DMDIAG_NEXT=' . $d . '${DMDIAG_IP}'],
			['GotoIf', '${STAT(e,${DMDIAG_NEXT})}?found:done'],
			['Set', 'DMODEMDIAGINIT=${FILTER(0-9A-Za-z+=\x2c,${FILE(${DMDIAG_NEXT})})}', 'found'],
			['System', 'rm -f ${DMDIAG_NEXT}'],
			['Verbose', '2,D-Modem diagnostics: this call with ${DMODEMDIAGINIT}'],
			['Return', '', 'done'],
		];
	}

	/* the steps of DIAG_SAVE_CONTEXT (a hangup handler): "<time>
	   <status> <DMODEMSTATS>" into AstDB, under dmodem-diag/cid/<caller
	   ID> and dmodem-diag/ip/<address>.  The spoken report reads them */
	public static function diagSave()
	{
		return [
			['Gosub', self::DIAG_KEY_CONTEXT . ',s,1'],
			['Set', 'DMDIAG_STATUS=${IF($["${DMODEMSTATUS}" = ""]?HANGUP:${DMODEMSTATUS})}'],
			['Set', 'DMDIAG_REC=${EPOCH} ${DMDIAG_STATUS} ${DMODEMSTATS}'],
			['GotoIf', '$["${DMDIAG_CID}" = ""]?ip'],
			['Set', 'DB(dmodem-diag/cid/${DMDIAG_CID})=${DMDIAG_REC}'],
			['GotoIf', '$["${DMDIAG_IP}" = ""]?done', 'ip'],
			['Set', 'DB(dmodem-diag/ip/${DMDIAG_IP})=${DMDIAG_REC}'],
			['Return', '', 'done'],
		];
	}

	/* the diagnostic contexts, name => [exten => steps] */
	public static function diagContexts()
	{
		return [
			self::DIAG_KEY_CONTEXT => ['s' => self::diagKey()],
			self::DIAG_NEXT_CONTEXT => ['s' => self::diagNext()],
			self::DIAG_SAVE_CONTEXT => ['s' => self::diagSave()],
		];
	}

	/* true if a profile of profiles is a diagnostic profile */
	public static function hasDiag(array $profiles)
	{
		foreach ($profiles as $p)
			if (!empty($p['diag']))
				return true;
		return false;
	}

	/* the context: exten => [[application, data(, label)], ...] in
	   order; recipients: id => recipient.  A diagnostic profile runs
	   on the diagnostic engine (DModemDiag(), or the Stasis app of
	   dmodem-ari-diag) */
	public static function build(array $settings, array $profiles,
				     array $recipients = [])
	{
		$s = array_merge(Config::defaultSettings(), $settings);
		$ari = $s['engine'] === 'ari';
		$x = [];
		ksort($profiles, SORT_STRING);
		foreach ($profiles as $name => $p) {
			$diag = !empty($p['diag']);
			if ($diag)
				$run = $ari ? ['Stasis', $s['diag_ari_app'] . ',' . $name]
					    : ['DModemDiag', $name];
			else
				$run = $ari ? ['Stasis', $s['ari_app'] . ',' . $name]
					    : ['DModem', $name];
			$steps = [
				['NoOp', 'D-Modem profile ' . $name .
				 ($diag ? ' (diagnostics)' : '')],
				$run,
				['NoOp', 'D-Modem ' . $name .
				 ': ${DMODEMSTATUS} ${DMODEMRATE}'],
				['Hangup', ''],
			];
			/* a fax that the profile takes goes into the log */
			if (!empty($p['fax']))
				array_splice($steps, 1, 0, [self::pushHandler()]);
			/* diagnostics: the next call's modem commands, and the
			   result saved for the spoken report */
			if ($diag)
				array_splice($steps, 1, 0, [
					['Gosub', self::DIAG_KEY_CONTEXT . ',s,1'],
					['Gosub', self::DIAG_NEXT_CONTEXT . ',s,1'],
					['Set', 'CHANNEL(hangup_handler_push)=' .
					 self::DIAG_SAVE_CONTEXT . ',s,1'],
				]);
			$x[$name] = $steps;
		}
		if ($s['fax_destination'])
			$x[self::FAX_EXTEN] = self::receive($s, 'D-Modem fax');
		ksort($recipients, SORT_STRING);
		foreach ($recipients as $id => $r) {
			$x[self::RECIPIENT_PREFIX . $id] =
				self::receive($s, 'D-Modem fax to ' . $id, $id);
		}
		return $x;
	}

	/* the feature code's context, in from-internal-additional */
	const FC_CONTEXT = 'app-dmodem-fc';

	/* the feature code's extension (code: the active code, '' for
	   none): to the fax destination; empty if there is no code or no
	   fax destination */
	public static function featureCode(array $settings, $code)
	{
		$s = array_merge(Config::defaultSettings(), $settings);
		if ($code === '' || !preg_match('/^[0-9*#]{1,20}$/', $code) ||
		    !$s['fax_destination'])
			return [];
		return [$code => [
			['NoOp', 'D-Modem fax feature code'],
			['Answer', ''],
			['Goto', self::CONTEXT . ',' . self::FAX_EXTEN . ',1'],
		]];
	}

	/* the contexts where FreePBX's inbound routes are (Core) */
	const DID_CONTEXTS = ['ext-did-0001', 'ext-did-0002'];
	/* the label in a route's extension before which the fax detection
	   goes (Core's "CallerID Entry Point") */
	const DID_HOOK = 'did-cid-hook';

	/* the extension of the inbound route did/cid in ext-did-000x, as
	   Core names it: <did>[/<cid>], s for no DID, s/<cid> for a route
	   of the caller ID alone */
	public static function didExten($did, $cid)
	{
		if ($did === '' && $cid !== '')
			return 's/' . $cid;
		return ($did === '' ? 's' : $did) . ($cid === '' ? '' : '/' . $cid);
	}

	/* the variable that holds the fax destination of the call while
	   the engine listens during the call (its commas as ^) */
	const DEST_VAR = 'DMODEMFAXDEST';

	/* the steps of the fax detection f of an inbound route (s the
	   settings): the engine listens (option x: it does not go to a fax
	   extension), then a fax goes to f's destination; no fax: the route
	   goes on.  With f's "during" (app_dmodem only), the engine then
	   listens in the background for the rest of the call, and a fax
	   heard in an IVR or an announcement goes to the destination
	   (duringFax()) */
	public static function didFax(array $s, array $f)
	{
		$only = $f['listen'] === 'cng' ? 'c' : ($f['listen'] === 't38' ? 't' : '');
		$o = 'x' . ($f['ring'] ? 'r' : '') . $only;
		$st = [
			$s['engine'] === 'ari' ?
				['Stasis', $s['ari_app'] . ',faxdetect,' . $f['wait'] . ',' . $o] :
				['DModemFaxDetect', $f['wait'] . ',' . $o],
			['GotoIf', '$["${DMODEMFAXDETECTED}" = "CNG" | ' .
			 '"${DMODEMFAXDETECTED}" = "T38"]?' . $f['dest']],
		];
		if (!empty($f['during']) && $s['engine'] !== 'ari') {
			$st[] = ['Set', self::DEST_VAR . '=' . str_replace(',', '^', $f['dest'])];
			$st[] = ['DModemFaxDetect', '0,b' . $only];
		}
		return $st;
	}

	/* the steps of the fax extension of an IVR or announcement context:
	   the call (that the background detection sent there) to the fax
	   destination of its inbound route */
	public static function duringFax()
	{
		$v = self::DEST_VAR;
		return [['Goto', '${CUT(' . $v . ',^,1)},${CUT(' . $v . ',^,2)},' .
			 '${CUT(' . $v . ',^,3)}']];
	}

	/* the context as extensions.conf text (name: the context's) */
	public static function render(array $context, $name = self::CONTEXT)
	{
		$o = ['[' . $name . ']'];
		foreach ($context as $exten => $steps) {
			foreach ($steps as $i => $st)
				$o[] = ($i === 0 ? 'exten => ' . $exten . ',1,'
					    : ' same => n' .
					    (empty($st[2]) ? '' : '(' . $st[2] . ')') . ',') .
					$st[0] . '(' . $st[1] . ')';
		}
		return implode("\n", $o) . "\n";
	}
}
