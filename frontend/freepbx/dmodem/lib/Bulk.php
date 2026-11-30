<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// Bulk.php - the module's columns in FreePBX's Bulk Handler (CSV export
// and import): the fax detection of the inbound routes (dids), and the
// fax recipient setting of the User Manager users and groups
// (usermanusers, usermangroups).  Rows in, rows out: Dmodem's hooks do
// the reading and the keeping.

namespace FreePBX\modules\Dmodem;

class Bulk
{
	/* the columns of the inbound routes */
	const DID_COLUMNS = ['dmodem_fax_detect', 'dmodem_fax_listen',
			     'dmodem_fax_wait', 'dmodem_fax_ring', 'dmodem_fax_dest',
			     'dmodem_fax_during'];
	/* the columns of the users and the groups */
	const USER_COLUMNS = ['dmodem_fax_recipient', 'dmodem_fax_attach'];

	/* the Bulk Handler's headers of type: column => [identifier,
	   description]; null for a type without our columns */
	public static function headers($type)
	{
		if ($type === 'dids')
			return [
				'dmodem_fax_detect' => ['identifier' => _('D-Modem Fax Detect'),
					'description' => _('Detect faxes with D-Modem: yes or no')],
				'dmodem_fax_listen' => ['identifier' => _('D-Modem Fax Listen For'),
					'description' => _('both, cng or t38')],
				'dmodem_fax_wait' => ['identifier' => _('D-Modem Fax Time'),
					'description' => _('Seconds of listening, 1 to 30')],
				'dmodem_fax_ring' => ['identifier' => _('D-Modem Fax Ring'),
					'description' => _('Ring tone while listening: yes or no')],
				'dmodem_fax_dest' => ['identifier' => _('D-Modem Fax Destination'),
					'description' => _('Where a fax goes (a destination)')],
				'dmodem_fax_during' => ['identifier' => _('D-Modem Fax During Call'),
					'description' => _('Listen during the call (IVRs, announcements): yes or no')],
			];
		if ($type === 'usermanusers' || $type === 'usermangroups')
			return [
				'dmodem_fax_recipient' => ['identifier' => _('D-Modem Fax Recipient'),
					'description' => $type === 'usermanusers' ?
						_('yes, no or inherit') : _('yes or no')],
				'dmodem_fax_attach' => ['identifier' => _('D-Modem Fax Attach'),
					'description' => _('pdf, tiff, both, or empty for the default')],
			];
		return null;
	}

	/* the export row of the fax detection f of an inbound route (null:
	   none, the columns empty) */
	public static function didRow(?array $f)
	{
		if ($f === null || !$f['detect'])
			return array_fill_keys(self::DID_COLUMNS, '');
		return [
			'dmodem_fax_detect' => 'yes',
			'dmodem_fax_listen' => $f['listen'],
			'dmodem_fax_wait' => (string)$f['wait'],
			'dmodem_fax_ring' => $f['ring'] ? 'yes' : 'no',
			'dmodem_fax_dest' => $f['dest'],
			'dmodem_fax_during' => $f['during'] ? 'yes' : 'no',
		];
	}

	/* the fax detection of an imported row (its key with it), as
	   [key, f]; null if the row has none of our columns or is not
	   right (why into *why) */
	public static function didImport(array $row, &$why = null)
	{
		$why = null;
		if (!array_intersect(self::DID_COLUMNS, array_keys($row)))
			return null;
		$key = Config::didKey(isset($row['extension']) ? $row['extension'] : '',
				      isset($row['cidnum']) ? $row['cidnum'] : '');
		if ($key === null) {
			$why = _('not an inbound route');
			return null;
		}
		$get = function ($k, $def) use ($row) {
			return isset($row[$k]) && trim((string)$row[$k]) !== '' ?
				$row[$k] : $def;
		};
		$f = Config::normalizeDidFax([
			'detect' => $get('dmodem_fax_detect', 'no'),
			'listen' => $get('dmodem_fax_listen', 'both'),
			'wait' => $get('dmodem_fax_wait', 4),
			'ring' => $get('dmodem_fax_ring', 'yes'),
			'dest' => $get('dmodem_fax_dest', ''),
			'during' => $get('dmodem_fax_during', 'no'),
		]);
		if ($f['detect'] && ($e = Config::validateDidFax($f))) {
			$why = implode('; ', $e);
			return null;
		}
		return [$key, $f];
	}

	/* the export row of a user's or group's settings: recipient (true,
	   false or null: not set) and attach (null: not set) */
	public static function userRow($recipient, $attach, $group = false)
	{
		return [
			'dmodem_fax_recipient' => $recipient === null ?
				($group ? 'no' : 'inherit') :
				(Config::flagValue($recipient) ? 'yes' : 'no'),
			'dmodem_fax_attach' => $attach === null ? '' : (string)$attach,
		];
	}

	/* an imported row's settings: [recipient (true, false, null:
	   inherit), attach (null: the default)]; null if it has neither
	   column */
	public static function userImport(array $row, $group = false)
	{
		if (!array_intersect(self::USER_COLUMNS, array_keys($row)))
			return null;
		$r = strtolower(trim(isset($row['dmodem_fax_recipient']) ?
				     (string)$row['dmodem_fax_recipient'] : ''));
		$a = strtolower(trim(isset($row['dmodem_fax_attach']) ?
				     (string)$row['dmodem_fax_attach'] : ''));
		return [
			$r === 'inherit' || $r === '' ? ($group ? false : null) :
				Config::flagValue($r),
			in_array($a, FaxMail::ATTACH, true) ? $a : null,
		];
	}
}
