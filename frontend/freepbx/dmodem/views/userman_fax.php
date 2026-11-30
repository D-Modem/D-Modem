<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// views/userman_fax.php - the "Fax (D-Modem)" tab of a User Manager user
// or group (Dmodem::usermanShowPage()): the user is a fax recipient, and
// what goes with the message.  Given $mode (user or group), $recipient
// (true, false, or null: not set), $attach ('' the default), $id (the
// user's recipient id, '' for a group) and $settings.

if (!defined('FREEPBX_IS_AUTH')) {
	die('No direct script access allowed');
}
use FreePBX\modules\Dmodem as D;

$opts = ['yes' => _('Yes'), 'no' => _('No')];
if ($mode === 'user')
	$opts['inherit'] = _('Inherit');
$cur = $recipient === null ? ($mode === 'user' ? 'inherit' : 'no') : ($recipient ? 'yes' : 'no');
$attachOpts = ['' => sprintf(_('Default (%s)'), $settings['fax_attach']),
	       'pdf' => 'PDF', 'tiff' => 'TIFF', 'both' => _('PDF and TIFF')];
?>
<div class="element-container">
	<div class="row form-group">
		<div class="col-md-3"><label class="control-label" for="dmodem_um_recipient_yes"><?php echo _('Fax recipient'); ?></label></div>
		<div class="col-md-9">
			<span class="radioset">
			<?php foreach ($opts as $k => $label): ?>
				<input type="radio" name="dmodem_um_recipient" id="dmodem_um_recipient_<?php echo $k; ?>" value="<?php echo $k; ?>"<?php echo $k === $cur ? ' checked' : ''; ?>>
				<label for="dmodem_um_recipient_<?php echo $k; ?>"><?php echo D::h($label); ?></label>
			<?php endforeach; ?>
			</span>
			<span class="help-block"><?php
			if ($mode === 'user')
				echo D::h(sprintf(_('The user is a D-Modem fax recipient: the destination "%s" mails each fax to the email address of the user.'),
						  $id !== '' ? D::recipientDestination($id) : 'app-dmodem,fax-u_<user>,1'));
			else
				echo D::h(_('The users of the group are D-Modem fax recipients, unless a user has its own setting.'));
			?></span>
		</div>
	</div>
</div>
<div class="element-container">
	<div class="row form-group">
		<div class="col-md-3"><label class="control-label" for="dmodem_um_attach"><?php echo _('Attach'); ?></label></div>
		<div class="col-md-9">
			<select class="form-control" id="dmodem_um_attach" name="dmodem_um_attach">
			<?php foreach ($attachOpts as $k => $label): ?>
				<option value="<?php echo D::h($k); ?>"<?php echo $k === $attach ? ' selected' : ''; ?>><?php echo D::h($label); ?></option>
			<?php endforeach; ?>
			</select>
			<span class="help-block"><?php echo _('What goes with the message: the fax as a PDF file, a TIFF file or both.'); ?></span>
		</div>
	</div>
</div>
