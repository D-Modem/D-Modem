<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// fpbx_env.php - what the module uses of FreePBX, for the tests: the
// kvstore (DB_Helper's rules: false deletes, scalars come back as
// strings, arrays as JSON), BMO, the manager (canned CLI output),
// WriteConfig, needreload(), the destination usage, the IVRs and the
// announcements, and the dialplan's extensions class.  With FREEPBX_FRAMEWORK=<a checkout of FreePBX's
// framework> its own extensions.class.php is used instead of ours.

error_reporting(E_ALL);
set_error_handler(function ($no, $str, $file, $line) {
	throw new ErrorException($str, 0, $no, $file, $line);
});

define('FREEPBX_IS_AUTH', true);

if (!function_exists('_')) {
	/* gettext's _() */
	function _($s)
	{
		return $s;
	}
}

interface BMO
{
	public function install();
	public function uninstall();
}

/* DB_Helper's kvstore, in memory: a table per class, rows (id, key) */
class FreePBX_Helpers
{
	public static $kv = [];

	/* this class's table */
	private function &table()
	{
		$t = get_class($this);
		if (!isset(self::$kv[$t]))
			self::$kv[$t] = [];
		return self::$kv[$t];
	}

	/* key of group id, false if none */
	public function getConfig($key, $id = 'noid')
	{
		$t = &$this->table();
		if (!isset($t[$id][$key]))
			return false;
		list($type, $val) = $t[$id][$key];
		return $type === 'json-arr' ? json_decode($val, true) : $val;
	}

	/* key of group id set to val; false deletes it */
	public function setConfig($key, $val = false, $id = 'noid')
	{
		$t = &$this->table();
		if ($val === false) {
			unset($t[$id][$key]);
			return true;
		}
		if (is_array($val))
			$t[$id][$key] = ['json-arr', json_encode($val)];
		else
			/* as PDO stores and gives it back: a string ("1" for true) */
			$t[$id][$key] = [null, (string)$val];
		return true;
	}

	/* group id, key => value in key order */
	public function getAll($id = 'noid')
	{
		$t = &$this->table();
		$out = [];
		if (isset($t[$id])) {
			$keys = array_keys($t[$id]);
			sort($keys, SORT_STRING);
			foreach ($keys as $k)
				$out[$k] = $this->getConfig($k, $id);
		}
		return $out;
	}

	/* group id gone */
	public function delById($id)
	{
		$t = &$this->table();
		unset($t[$id]);
	}
}

/* the manager: CLI command => output */
class FakeAstman
{
	public $out = [];
	public $up = true;

	/* the connection is up */
	public function connected()
	{
		return $this->up;
	}

	/* the manager actions sent: [action, fields]; the reply to the next */
	public $sent = [];
	public $reply = ['Response' => 'Success', 'Message' => 'Originate successfully queued'];

	/* action with its fields sent, as php-asmanager's send_request() */
	public function send_request($action, $fields = [])
	{
		$this->sent[] = [$action, $fields];
		return $this->reply;
	}

	/* cmd's output, as php-asmanager hands Command back */
	public function Command($cmd)
	{
		return ['Response' => 'Follows', 'data' =>
			"Privilege: Command\n" .
			(isset($this->out[$cmd]) ? $this->out[$cmd] : "No such command '$cmd'\n")];
	}
}

/* FreePBX's object: the manager, and the files WriteConfig was given */
/* FreePBX's jobs (BMO Job, fwconsole job): the jobs added */
class FakeJob
{
	public $jobs = [];

	/* a job that runs command on schedule (cron syntax) */
	public function addCommand($module, $name, $command, $schedule, $max = 30)
	{
		$this->jobs[$module . '/' . $name] = [$command, $schedule, $max];
	}

	/* job name of module gone */
	public function remove($module, $name)
	{
		unset($this->jobs[$module . '/' . $name]);
	}
}

class FakeFreePBX
{
	public $astman;
	public $written = [];

	/* a manager with no output yet */
	public function __construct()
	{
		$this->astman = new FakeAstman();
	}

	/* FreePBX->Dmodem and the like: the module objects */
	public function __get($name)
	{
		return FreePBX::$modules[$name];
	}

	/* isset(FreePBX->Userman) and the like: the module is there */
	public function __isset($name)
	{
		return isset(FreePBX::$modules[$name]);
	}

	/* files filename => contents written */
	public function WriteConfig($conf)
	{
		foreach ($conf as $f => $c)
			$this->written[$f] = $c;
	}
}

/* User Manager: its users and groups (each group's 'users': user
   ids), and the modules' settings of each, as User Manager keeps them */
class FakeUserman
{
	public $users = [];
	public $groups = [];
	public $byId = [];
	public $byGid = [];

	/* the users: each an array of username, email and more */
	public function getAllUsers()
	{
		return $this->users;
	}

	/* user id (its 'id'), an empty array if there is none */
	public function getUserByID($id)
	{
		foreach ($this->users as $u)
			if (isset($u['id']) && (int)$u['id'] === (int)$id)
				return $u;
		return [];
	}

	/* the user of username name, an empty array if there is none */
	public function getUserByUsername($name)
	{
		foreach ($this->users as $u)
			if (isset($u['username']) && $u['username'] === $name)
				return $u;
		return [];
	}

	/* the groups: each an array of id, groupname and users */
	public function getAllGroups()
	{
		return $this->groups;
	}

	/* the group of name (User Manager's name for it), [] if none */
	public function getGroupByUsername($name)
	{
		foreach ($this->groups as $g)
			if (isset($g['groupname']) && $g['groupname'] === $name)
				return $g;
		return [];
	}

	/* setting of module for user id, null if not set */
	public function getModuleSettingByID($id, $module, $setting, $null = false)
	{
		return isset($this->byId[$id][$module][$setting]) ? $this->byId[$id][$module][$setting] : null;
	}

	/* setting of module for group gid, null if not set */
	public function getModuleSettingByGID($gid, $module, $setting)
	{
		return isset($this->byGid[$gid][$module][$setting]) ? $this->byGid[$gid][$module][$setting] : null;
	}

	/* the user's setting, else that of the first of its groups that
	   has it */
	public function getCombinedModuleSettingByID($id, $module, $setting)
	{
		$v = $this->getModuleSettingByID($id, $module, $setting);
		if ($v !== null)
			return $v;
		foreach ($this->groups as $g)
			if (in_array($id, $g['users'], false) &&
			    ($v = $this->getModuleSettingByGID($g['id'], $module, $setting)) !== null)
				return $v;
		return null;
	}

	/* setting of module for user id kept (null: not set) */
	public function setModuleSettingByID($id, $module, $setting, $value)
	{
		if ($value === null)
			unset($this->byId[$id][$module][$setting]);
		else
			$this->byId[$id][$module][$setting] = $value;
	}

	/* setting of module for group gid kept (null: not set) */
	public function setModuleSettingByGID($gid, $module, $setting, $value)
	{
		if ($value === null)
			unset($this->byGid[$gid][$module][$setting]);
		else
			$this->byGid[$gid][$module][$setting] = $value;
	}
}

/* Core: the inbound routes, as getAllDIDs() gives them */
class FakeCore
{
	public $dids = [];

	/* the inbound routes: each an array of extension, cidnum and more */
	public function getAllDIDs()
	{
		return $this->dids;
	}
}

/* FreePBX's featurecode: module and name, the default code, and the
   code that the admin set (custom) */
class featurecode
{
	public static $codes = [];
	private $key;

	/* the feature code name of module */
	public function __construct($module, $name)
	{
		$this->key = $module . '/' . $name;
	}

	/* its description */
	public function setDescription($d)
	{
		self::$codes[$this->key]['description'] = $d;
	}

	/* its default code */
	public function setDefault($c)
	{
		self::$codes[$this->key]['default'] = $c;
	}

	/* it is also a destination */
	public function setProvideDest()
	{
		self::$codes[$this->key]['dest'] = true;
	}

	/* kept */
	public function update()
	{
		self::$codes[$this->key]['kept'] = true;
	}

	/* removed */
	public function delete()
	{
		unset(self::$codes[$this->key]);
	}

	/* the code in use: the custom one, else the default ('' if the
	   code is off or not there) */
	public function getCodeActive()
	{
		$c = isset(self::$codes[$this->key]) ? self::$codes[$this->key] : [];
		if (!empty($c['off']))
			return '';
		return isset($c['custom']) ? $c['custom'] : (isset($c['default']) ? $c['default'] : '');
	}
}

/* FreePBX's settings (Config): name => value */
class FakeConfig
{
	public $values = [];

	/* setting name's value, null if it is not set */
	public function get($name)
	{
		return isset($this->values[$name]) ? $this->values[$name] : null;
	}
}

/* FreePBX::Dmodem() for functions.inc.php */
class FreePBX
{
	public static $modules = [];

	/* FreePBX::<Module>() */
	public static function __callStatic($name, $args)
	{
		return self::$modules[$name];
	}
}

$GLOBALS['needreload'] = 0;
/* the Apply Config button shown */
function needreload()
{
	$GLOBALS['needreload']++;
}

/* FreePBX's destination picker: its module select (goto<i>) and the
   destination (<module><i>), as drawselects() posts them */
function drawselects($goto, $i, $show_custom = false, $table = true)
{
	return '<select name="goto' . $i . '"><option value="dest" selected>dest</option></select>' .
		'<input type="text" name="dest' . $i . '" value="' .
		htmlspecialchars((string)$goto, ENT_QUOTES) . '">';
}

$GLOBALS['dest_usage'] = [];
/* the IVR module's IVRs (ids 3 and 7) */
function ivr_get_details($id = '')
{
	return [['id' => 3, 'name' => 'Main'], ['id' => 7, 'name' => 'Night']];
}

/* the Announcements module's announcements (id 2) */
function announcement_list()
{
	return [['announcement_id' => 2, 'description' => 'Closed']];
}

/* what uses the destinations dest (a list, as FreePBX's Destinations
   takes them; true: all): module => uses, as the test says */
function framework_check_destination_usage($dest = true, $module_hash = false)
{
	if (!is_array($dest))
		throw new Exception('framework_check_destination_usage: not a list of destinations');
	$out = [];
	foreach ($dest as $d)
		if (isset($GLOBALS['dest_usage'][$d]))
			$out = array_merge_recursive($out, $GLOBALS['dest_usage'][$d]);
	return $out;
}

$fw = getenv('FREEPBX_FRAMEWORK');
$fwext = $fw ? $fw . '/amp_conf/htdocs/admin/libraries/extensions.class.php' : '';
if ($fwext !== '' && is_file($fwext)) {
	require_once $fwext;
	define('DMODEM_TEST_REAL_EXTENSIONS', true);
} else {
	define('DMODEM_TEST_REAL_EXTENSIONS', false);

	/* FreePBX's extension: a dialplan step */
	class extension
	{
		public $data;

		/* the step's data */
		public function __construct($data = '')
		{
			$this->data = $data;
		}

		/* the step's text */
		public function output()
		{
			return $this->data;
		}
	}

	/* FreePBX's extensions: add() and the dialplan's text, as
	   extensions.class.php writes it */
	class extensions
	{
		public $_exts = [];
		public $_includes = [];

		/* context inc included in section */
		public function addInclude($section, $inc, $comment = '')
		{
			$this->_includes[$section][] = $inc;
		}

		/* command added to extension of section (1 first, then n) */
		public function add($section, $extension, $tag, $command)
		{
			$extension = ' ' . $extension . ' ';
			$basetag = empty($this->_exts[$section][$extension]) ? '1' : 'n';
			$this->_exts[$section][$extension][] = ['basetag' => $basetag,
				'tag' => $tag, 'cmd' => $command];
		}

		/* command put before the first step of extension of section
		   with tag priority (at the end if none has it), as
		   extensions.class.php's splice() does for a tag */
		public function splice($section, $extension, $priority, $command)
		{
			$extension = ' ' . $extension . ' ';
			$steps = isset($this->_exts[$section][$extension]) ?
				$this->_exts[$section][$extension] : [];
			$at = count($steps);
			foreach ($steps as $i => $st)
				if ($st['tag'] === $priority) {
					$at = $i;
					break;
				}
			array_splice($steps, $at, 0, [['basetag' => $at === 0 ? '1' : 'n',
				'tag' => '', 'cmd' => $command]]);
			if ($at === 0 && count($steps) > 1)
				$steps[1]['basetag'] = 'n';
			$this->_exts[$section][$extension] = $steps;
		}

		/* the dialplan's text */
		public function generateConf()
		{
			$o = '';
			foreach ($this->_exts as $section => $exts) {
				$o .= "[$section]\n";
				$o .= "include => {$section}-custom\n";
				foreach ($exts as $extension => $steps) {
					foreach ($steps as $st)
						$o .= 'exten => ' . trim($extension) . ',' .
							$st['basetag'] .
							($st['tag'] ? '(' . $st['tag'] . ')' : '') .
							',' . $st['cmd']->output() . "\n";
					$o .= "\n";
				}
				$o .= ";--== end of [$section] ==--;\n\n\n";
			}
			foreach ($this->_includes as $section => $incs) {
				$o .= "[$section]\n";
				foreach ($incs as $inc)
					$o .= "include => $inc\n";
				$o .= "\n";
			}
			return $o;
		}
	}
}

require_once __DIR__ . '/backup_env.php';
require_once __DIR__ . '/../dmodem/Dmodem.class.php';
require_once __DIR__ . '/../dmodem/functions.inc.php';

/* a new module object on a fresh store */
function dmodem_new()
{
	FreePBX_Helpers::$kv = [];
	$fp = new FakeFreePBX();
	$m = new \FreePBX\modules\Dmodem($fp);
	FreePBX::$modules['Dmodem'] = $m;
	$m->install();
	return $m;
}

/* the session of the signed-in administrator (the form token) */
$_SESSION = [];

/* the page's form posted: request r through doConfigPageInit(), with
   the form token of the session */
function dmodem_post($m, array $r)
{
	$_REQUEST = $_POST = $r + ['display' => 'dmodem',
				   \FreePBX\modules\Dmodem::CSRF_FIELD => \FreePBX\modules\Dmodem::csrfToken()];
	$_SERVER['REQUEST_METHOD'] = 'POST';
	$m->errors = [];
	$m->posted = null;
	$m->message = null;
	$m->doConfigPageInit('dmodem');
}

/* the page for GET request r */
function dmodem_get($m, array $r)
{
	$_REQUEST = $_GET = $r + ['display' => 'dmodem'];
	$_POST = [];
	$_SERVER['REQUEST_METHOD'] = 'GET';
	/* (a new request: nothing of the last post's) */
	$m->errors = [];
	$m->posted = null;
	$m->message = null;
	return $m->showPage();
}

/* the dialplan FreePBX would write for the module */
function dmodem_dialplan($m)
{
	$ext = new extensions();
	$m->doDialplanHook($ext, 'asterisk', 500);
	return $ext->generateConf();
}
