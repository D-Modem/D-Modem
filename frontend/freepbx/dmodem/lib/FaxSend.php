<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// lib/FaxSend.php - a fax that D-Modem sends: the job (the number, the
// cover page, the tries, the email of the result), its fax file (the
// documents and the cover page made into fax pages by Ghostscript, an
// Office document first made into a PDF file by LibreOffice), the
// manager's Originate action of a try, and the job's next state after a
// try.  The queue is in Dmodem.class.php (queueFax(), runFaxQueue(),
// faxSent()); the dialplan of a try is in Dialplan.php (faxOut()).

namespace FreePBX\modules\Dmodem;

class FaxSend
{
	/* when the result of a job goes by email */
	const NOTIFY = ['never', 'always', 'success', 'failure'];
	/* the states of a job in the queue */
	const STATES = ['queued', 'sending', 'retry'];
	/* the most documents in a job, and the most bytes of each */
	const MAX_DOCS = 10;
	const MAX_BYTES = 20971520;
	/* the fax pages: resolution (fine) and size in pixels for each
	   paper (1728 dots a line, as T.4 has it) */
	const RES = '204x196';
	const PAGE = ['letter' => '1728x2156', 'a4' => '1728x2292'];
	/* the seconds after the ring time that a try may take, after which
	   a try without a result is a failure */
	const MAX_TRY = 3600;
	/* the file name extensions of the Office documents that LibreOffice
	   makes into PDF files */
	const OFFICE = ['doc', 'docx', 'odt', 'rtf', 'txt', 'xls', 'xlsx', 'ods',
			'ppt', 'pptx', 'odp'];
	/* the first bytes that an Office file of each kind must have:
	   OLE2 (the old Word, Excel and PowerPoint files; a .doc can also
	   be RTF), ZIP (OOXML and OpenDocument), RTF.  Other content (for
	   example HTML or flat XML with an Office name) is refused, so
	   that LibreOffice uses only these import filters */
	const OLE2 = "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1";
	const ZIP = "PK\x03\x04";
	const RTF = '{\\rtf';
	/* the most seconds that LibreOffice may take for one document, and
	   Ghostscript for the fax pages of a job */
	const OFFICE_TIMEOUT = 120;
	const GS_TIMEOUT = 300;
	/* the most bytes of a program's output that are kept */
	const MAX_OUTPUT = 65536;
	/* the seconds in which fax_rate_limit counts the faxes of a sender */
	const RATE_WINDOW = 3600;
	/* LibreOffice's settings for each conversion (the user profile's
	   registrymodifications.xcu): no macros, no active content (OLE
	   objects, DDE), no update of linked content (sections, images,
	   fields and charts in Writer, links in Calc) and no links of
	   documents from places that are not trusted */
	const OFFICE_PROFILE = <<<'XCU'
<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="DisableMacrosExecution" oor:op="fuse"><value>true</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="MacroSecurityLevel" oor:op="fuse"><value>3</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="DisableActiveContent" oor:op="fuse"><value>true</value></prop></item>
<item oor:path="/org.openoffice.Office.Common/Security/Scripting"><prop oor:name="BlockUntrustedRefererLinks" oor:op="fuse"><value>true</value></prop></item>
<item oor:path="/org.openoffice.Office.Writer/Content/Update"><prop oor:name="Link" oor:op="fuse"><value>0</value></prop></item>
<item oor:path="/org.openoffice.Office.Writer/Content/Update"><prop oor:name="Field" oor:op="fuse"><value>false</value></prop></item>
<item oor:path="/org.openoffice.Office.Writer/Content/Update"><prop oor:name="Chart" oor:op="fuse"><value>false</value></prop></item>
<item oor:path="/org.openoffice.Office.Calc/Content/Update"><prop oor:name="Link" oor:op="fuse"><value>1</value></prop></item>
</oor:items>

XCU;

	/* a new job id: letters and digits only (the dialplan filters it
	   so), not a call's uniqueid */
	public static function newId($now)
	{
		return 'j' . (int)$now . bin2hex(random_bytes(3));
	}

	/* true if id is a job id */
	public static function idOk($id)
	{
		return preg_match('/^j[0-9]{1,12}[0-9a-f]{6}$/', (string)$id) === 1;
	}

	/* the fax file's name of job id, in fax_dir */
	public static function fileName($id)
	{
		return 'out-' . $id . '.tif';
	}

	/* a new job's fields, the settings' defaults (s) for what the form
	   leaves out */
	public static function defaultJob(array $s)
	{
		return [
			'number' => '',
			'cover' => false,
			'to' => '',
			'from' => '',
			'message' => '',
			'retries' => (int)$s['fax_retries'],
			'notify' => $s['fax_notify'],
			'email' => $s['fax_notify_email'],
		];
	}

	/* a job from a form or the command line (in) over defaultJob() */
	public static function normalizeJob(array $in, array $s)
	{
		$j = self::defaultJob($s);
		foreach ($j as $k => $def) {
			if (!array_key_exists($k, $in)) {
				if (is_bool($def))
					$j[$k] = false;
				continue;
			}
			$v = $in[$k];
			if (is_bool($def))
				$j[$k] = in_array(strtolower(trim((string)$v)),
						  ['1', 'yes', 'on', 'true'], true);
			elseif (is_int($def))
				$j[$k] = is_numeric($v) ? (int)$v : -1;
			else
				$j[$k] = trim((string)$v);
		}
		$j['message'] = str_replace("\r\n", "\n", $j['message']);
		return $j;
	}

	/* what is wrong with job j, field => message; ndocs: the number of
	   documents */
	public static function validateJob(array $j, $ndocs, ?array $s = null)
	{
		$e = [];
		if (!preg_match('/^[0-9*#+]{1,40}$/', $j['number']))
			$e['number'] = _('The fax number: digits, *, # and +');
		elseif ($s !== null && ($why = self::dialError($j['number'], $s)) !== '')
			$e['number'] = $why;
		if ($ndocs < 1 && !$j['cover'])
			$e['docs'] = _('A document, or a cover page');
		if ($ndocs > self::MAX_DOCS)
			$e['docs'] = sprintf(_('%d documents at most'), self::MAX_DOCS);
		foreach (['to', 'from'] as $k)
			if (preg_match('/[\x00-\x1f]/', $j[$k]) || strlen($j[$k]) > 100)
				$e[$k] = _('One line of 100 characters at most');
		if (strpos($j['message'], "\0") !== false || strlen($j['message']) > 3000)
			$e['message'] = _('3000 characters at most');
		if (!is_int($j['retries']) || $j['retries'] < 0 || $j['retries'] > 3)
			$e['retries'] = _('From 0 to 3');
		if (!in_array($j['notify'], self::NOTIFY, true))
			$e['notify'] = _('Never, always, on success or on failure');
		elseif ($j['notify'] !== 'never' && !FaxMail::addressOk($j['email']))
			$e['email'] = _('An email address for the result');
		return $e;
	}

	/* pattern p (fax_dial_allow, without delimiters: it has no ~) as
	   a PCRE pattern */
	private static function dialRegex($p)
	{
		return '~' . (string)$p . '~';
	}

	/* preg_match() of pattern p (fax_dial_allow) on s: 1, 0, or false
	   when p is not a good pattern (with no PHP warning: an error
	   handler of FreePBX can make a warning into an exception) */
	private static function dialMatch($p, $s)
	{
		set_error_handler(function () {
			return true;
		});
		try {
			return preg_match(self::dialRegex($p), (string)$s);
		} finally {
			restore_error_handler();
		}
	}

	/* true if p is a good fax_dial_allow: empty, or a regular
	   expression of 200 characters at most, without ~ and control
	   characters, that PHP can use */
	public static function dialPatternOk($p)
	{
		$p = (string)$p;
		if ($p === '')
			return true;
		if (strlen($p) > 200 || preg_match('/[\x00-\x1f~]/', $p))
			return false;
		return self::dialMatch($p, '') !== false;
	}

	/* why number n may not be dialled for a fax with settings s (the
	   allow pattern fax_dial_allow and the block list fax_dial_block),
	   '' if it may */
	public static function dialError($n, array $s)
	{
		$n = (string)$n;
		$allow = isset($s['fax_dial_allow']) ? (string)$s['fax_dial_allow'] : '';
		if ($allow !== '' && self::dialMatch($allow, $n) !== 1)
			return _('Faxes may not go to this number (Settings: Numbers allowed)');
		$block = isset($s['fax_dial_block']) ? (string)$s['fax_dial_block'] : '';
		/* (a number with * or # never matches a list entry of digits:
		   the digits of n are compared only for a number of digits) */
		if (preg_match('/^\+?[0-9]+$/', $n) && FaxJunk::listed($n, $block))
			return _('Faxes may not go to this number (Settings: Numbers blocked)');
		return '';
	}

	/* the kind of document bytes b: pdf, tiff, or null for neither */
	public static function kind($b)
	{
		if (strncmp($b, '%PDF-', 5) === 0)
			return 'pdf';
		if (strncmp($b, "II*\0", 4) === 0 || strncmp($b, "MM\0*", 4) === 0)
			return 'tiff';
		return null;
	}

	/* the kind of document name with bytes b: pdf, tiff, office (an
	   OFFICE name extension), or null for none of them */
	public static function docKind($name, $b)
	{
		$k = self::kind($b);
		if ($k !== null)
			return $k;
		return in_array(self::extension($name), self::OFFICE, true) ? 'office' : null;
	}

	/* the file name extension of name, in lower case ('' for none) */
	public static function extension($name)
	{
		return strtolower((string)pathinfo((string)$name, PATHINFO_EXTENSION));
	}

	/* true if bytes b have the first bytes of an Office file with name
	   extension ext (OLE2, ZIP or RTF; a text file: no NUL byte and
	   not markup) */
	public static function officeContentOk($ext, $b)
	{
		$b = (string)$b;
		switch ($ext) {
		case 'doc':
			return strncmp($b, self::OLE2, 8) === 0 || strncmp($b, self::RTF, 5) === 0;
		case 'xls':
		case 'ppt':
			return strncmp($b, self::OLE2, 8) === 0;
		case 'docx':
		case 'xlsx':
		case 'pptx':
		case 'odt':
		case 'ods':
		case 'odp':
			return strncmp($b, self::ZIP, 4) === 0;
		case 'rtf':
			return strncmp($b, self::RTF, 5) === 0;
		case 'txt':
			return strpos($b, "\0") === false &&
				!preg_match('/^(\xef\xbb\xbf)?\s*</', $b);
		}
		return false;
	}

	/* the command (a list: no shell) of LibreOffice soffice that makes
	   the document file (an absolute path) into a PDF file in outdir,
	   with its own new profile in outdir (no profile of a user: the
	   profile has OFFICE_PROFILE); a text file is read as plain
	   UTF-8 text */
	public static function officeCommand($soffice, $file, $outdir)
	{
		$cmd = [$soffice, '-env:UserInstallation=file://' . $outdir . '/profile',
			'--headless', '--invisible', '--nologo', '--nodefault',
			'--nolockcheck', '--norestore'];
		if (self::extension($file) === 'txt')
			$cmd[] = '--infilter=Text (encoded):UTF8';
		return array_merge($cmd, ['--convert-to', 'pdf', '--outdir', $outdir, $file]);
	}

	/* the environment of a converter that runs in folder d: only a
	   search path, and d as its home and its temporary folder */
	public static function env($d)
	{
		return ['PATH' => '/usr/local/bin:/usr/bin:/bin', 'HOME' => $d,
			'TMPDIR' => $d, 'LANG' => 'C.UTF-8'];
	}

	/* the command (a list: no shell) of Ghostscript gs that makes the
	   PDF files pdfs (absolute paths: none starts with -) into the fax
	   pages of out on paper: -dSAFER (no file access but these files),
	   -dNOPAUSE -dBATCH (no prompt), -dNOPROMPT */
	public static function gsCommand($gs, array $pdfs, $out, $paper)
	{
		return array_merge([$gs, '-q', '-dNOPAUSE', '-dBATCH', '-dNOPROMPT', '-dSAFER',
			'-sDEVICE=tiffg4', '-r' . self::RES,
			'-g' . (isset(self::PAGE[$paper]) ? self::PAGE[$paper] : self::PAGE['letter']),
			'-dPDFFitPage', '-dFIXEDMEDIA', '-sOutputFile=' . $out], $pdfs);
	}

	/* command cmd (a list) run without a shell: [exit code, output].
	   o: 'cwd' (its folder), 'env' (its environment, see env()),
	   'timeout' (the most seconds: then it is stopped, with its child
	   processes when the timeout program is there) */
	public static function exec(array $cmd, array $o = [])
	{
		/* a program that is not there: no warning from proc_open() */
		if (strpos($cmd[0], '/') !== false && !is_executable($cmd[0]))
			return [127, 'cannot run ' . $cmd[0]];
		$secs = isset($o['timeout']) ? (int)$o['timeout'] : 0;
		/* timeout(1) stops the program's process group too
		   (LibreOffice starts a second process) */
		if ($secs > 0 && is_executable('/usr/bin/timeout'))
			$cmd = array_merge(['/usr/bin/timeout', '-k', '10', (string)$secs], $cmd);
		$p = @proc_open($cmd, [0 => ['file', '/dev/null', 'r'],
				       1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes,
				isset($o['cwd']) ? $o['cwd'] : null,
				isset($o['env']) ? $o['env'] : null);
		if (!is_resource($p))
			return [127, 'cannot run ' . $cmd[0]];
		$out = '';
		$end = $secs > 0 ? time() + $secs + 20 : 0;
		stream_set_blocking($pipes[1], false);
		while (!feof($pipes[1])) {
			$r = [$pipes[1]];
			$w = $x = null;
			if (@stream_select($r, $w, $x, 1) === false)
				break;
			$b = (string)fread($pipes[1], 8192);
			if (strlen($out) < self::MAX_OUTPUT)
				$out .= substr($b, 0, self::MAX_OUTPUT - strlen($out));
			if ($end && time() > $end) {
				proc_terminate($p, 9);
				$out .= "\n(stopped after $secs seconds)";
				break;
			}
		}
		fclose($pipes[1]);
		return [proc_close($p), $out];
	}

	/* the fax file out of job j: the cover page (c: its company lines
	   and the date) and the documents docs (a list of [name, bytes],
	   PDF, TIFF or Office) as fax pages, with settings s; run: the runner of
	   the commands (exec() if null).  [ok, message, pages] */
	public static function make(array $s, array $j, array $docs, array $c, $out,
				    ?callable $run = null)
	{
		if ($run === null)
			$run = [self::class, 'exec'];
		$tmp = $out . '.d';
		if (!is_dir($tmp) && !@mkdir($tmp, 0700, true))
			return [false, sprintf(_('Cannot make %s'), $tmp), 0];
		$pdfs = [];
		$r = null;
		foreach ($docs as $i => $d) {
			list($name, $b) = $d;
			$kind = self::docKind($name, $b);
			if ($kind === 'office') {
				$why = self::office($s, $tmp, $i, $name, $b, $run);
				if ($why !== '') {
					$r = [false, $why, 0];
					break;
				}
			} elseif ($kind === 'tiff') {
				try {
					$b = FaxPdf::fromTiff($b, $s['fax_paper']);
				} catch (\RuntimeException $x) {
					$r = [false, sprintf(_('%s: not a TIFF file that D-Modem reads (%s)'),
							     $name, $x->getMessage()), 0];
					break;
				}
			} elseif ($kind === null) {
				$r = [false, sprintf(_('%s is not a PDF, TIFF or Office file'), $name), 0];
				break;
			}
			$f = sprintf('%s/doc-%d.pdf', $tmp, $i);
			file_put_contents($f, $b);
			$pdfs[] = $f;
		}
		$pages = 0;
		if ($r === null && $pdfs) {
			/* the documents' pages first: the cover page counts them */
			$r = self::convert($s, $pdfs, "$tmp/docs.tif", $run, $pages);
			self::remove("$tmp/docs.tif");
		}
		if ($r === null || $r[0]) {
			if ($j['cover']) {
				$f = "$tmp/cover.pdf";
				file_put_contents($f, FaxCover::pdf($c + [
					'to' => $j['to'], 'number' => $j['number'],
					'from' => $j['from'], 'message' => $j['message'],
					'pages' => $pages + 1], $s['fax_paper']));
				array_unshift($pdfs, $f);
			}
			$all = 0;
			$r = self::convert($s, $pdfs, $out, $run, $all);
			$pages = $all;
		}
		self::removeTree($tmp);
		if (!$r[0])
			self::remove($out);
		return [$r[0], $r[1], $r[0] ? $pages : 0];
	}

	/* Office document i (name, bytes b) made into a PDF file by
	   LibreOffice (settings s, the runner run) in the folder tmp: b
	   becomes the PDF.  '' if it is done, else why not */
	private static function office(array $s, $tmp, $i, $name, &$b, callable $run)
	{
		if ($s['fax_office'] === '')
			return sprintf(_('%s: Office documents need LibreOffice (Settings)'), $name);
		$ext = self::extension($name);
		if (!self::officeContentOk($ext, $b))
			return sprintf(_('%s: the content is not that of a .%s file'), $name, $ext);
		/* a new private folder for each document: its own profile
		   (OFFICE_PROFILE), home and temporary files, deleted after */
		$d = sprintf('%s/office-%d', $tmp, $i);
		if (!@mkdir("$d/profile/user", 0700, true) ||
		    file_put_contents("$d/profile/user/registrymodifications.xcu",
				      self::OFFICE_PROFILE) === false) {
			self::removeTree($d);
			return sprintf(_('Cannot make %s'), $d);
		}
		$src = "$d/src.$ext";
		$pdf = "$d/src.pdf";
		file_put_contents($src, $b);
		list($code, $text) = $run(self::officeCommand($s['fax_office'], $src, $d),
					  ['cwd' => $d, 'env' => self::env($d),
					   'timeout' => self::OFFICE_TIMEOUT]);
		$out = is_file($pdf) && !is_link($pdf) ? (string)file_get_contents($pdf) : '';
		self::removeTree($d);
		if ($code !== 0 || self::kind($out) !== 'pdf')
			return sprintf(_('LibreOffice (%s) did not make a PDF file of %s: %s'),
				       $s['fax_office'], $name, trim(substr((string)$text, 0, 300)));
		$b = $out;
		return '';
	}

	/* folder d deleted with all that is in it, if it is there */
	private static function removeTree($d)
	{
		if (!is_dir($d) || is_link($d))
			return;
		foreach (array_merge(glob("$d/*") ?: [], glob("$d/.[!.]*") ?: []) as $f) {
			if (is_dir($f) && !is_link($f))
				self::removeTree($f);
			else
				unlink($f);
		}
		rmdir($d);
	}

	/* file f deleted if it is there */
	private static function remove($f)
	{
		if (is_file($f))
			unlink($f);
	}

	/* the PDF files pdfs made into the fax file out (run the runner);
	   *pages its pages.  [ok, message] */
	private static function convert(array $s, array $pdfs, $out, callable $run, &$pages)
	{
		$pages = 0;
		$tmp = dirname($pdfs[0]);
		list($code, $text) = $run(self::gsCommand($s['fax_ghostscript'], $pdfs, $out,
							 $s['fax_paper']),
					  ['cwd' => $tmp, 'env' => self::env($tmp),
					   'timeout' => self::GS_TIMEOUT]);
		$b = is_file($out) ? (string)@file_get_contents($out) : '';
		if ($code !== 0 || self::kind($b) !== 'tiff')
			return [false, sprintf(_('Ghostscript (%s) did not make the fax pages: %s'),
					       $s['fax_ghostscript'],
					       trim(substr((string)$text, 0, 300)))];
		try {
			$pages = count(FaxPdf::pages($b));
		} catch (\RuntimeException $x) {
			return [false, sprintf(_('The fax pages are not readable: %s'), $x->getMessage())];
		}
		return [true, sprintf(_('%d fax pages'), $pages)];
	}

	/* the manager's Originate action for a try of job j (settings s):
	   the number through the dial-out context; when the far end
	   answers, the call runs Dialplan::FAXOUT_CONTEXT (s), else its
	   failed extension */
	public static function originate(array $s, array $j)
	{
		$o = [
			'Channel' => 'Local/' . $j['number'] . '@' . $s['dialout_context'],
			'Context' => Dialplan::FAXOUT_CONTEXT,
			'Exten' => 's',
			'Priority' => '1',
			'Timeout' => (string)((int)$s['dialout_ring'] * 1000),
			'Async' => 'true',
			'Variable' => 'DMODEMFAXJOB=' . $j['id'],
		];
		if ($s['dialout_callerid'] !== '')
			$o['CallerID'] = $s['dialout_callerid'];
		return $o;
	}

	/* job j after the try with status (SUCCESS, FAILED, NOANSWER ...)
	   at the time now (s the settings): [job, final].  Not final: the
	   job waits (retry) for its next try */
	public static function after(array $j, $status, array $s, $now)
	{
		$j['state'] = 'retry';
		$final = $status === 'SUCCESS' || $j['attempts'] > $j['retries'];
		if (!$final)
			$j['next'] = (int)$now + (int)$s['fax_retry_delay'] * 60;
		return [$j, $final];
	}

	/* true if the result of a job that ended with status goes by email
	   (its notify setting) */
	public static function notifies(array $j, $status)
	{
		$ok = $status === 'SUCCESS';
		return $j['notify'] === 'always' ||
			($j['notify'] === 'success' && $ok) ||
			($j['notify'] === 'failure' && !$ok && $status !== 'CANCELLED');
	}
}
