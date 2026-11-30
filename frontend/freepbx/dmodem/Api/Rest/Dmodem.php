<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// Api/Rest/Dmodem.php - the module in FreePBX's REST API (the API
// module, /admin/api/api/rest/dmodem): the settings and the fax
// recipients, read and written with the scopes below.  The work is
// Dmodem's own (apiSettings(), apiSaveSettings(), apiSaveRecipient(),
// apiDeleteRecipient()), with the same checks as the page.

namespace FreePBX\modules\Dmodem\Api\Rest;

use FreePBX\modules\Api\Rest\Base;

class Dmodem extends Base
{
	protected $module = 'dmodem';

	/* the scopes that an application can be given */
	public static function getScopes()
	{
		return [
			'read:settings' => ['description' => _('Read the D-Modem settings (not the passwords, tokens and PIN)')],
			'write:settings' => ['description' => _('Change the D-Modem settings')],
			'read:recipients' => ['description' => _('Read the D-Modem fax recipients')],
			'write:recipients' => ['description' => _('Add, change and delete D-Modem fax recipients')],
		];
	}

	/* response with value as JSON, status code */
	private static function json($response, $value, $code = 200)
	{
		$response->getBody()->write(json_encode($value));
		return $response->withHeader('Content-Type', 'application/json')->withStatus($code);
	}

	/* the routes of app (Slim) */
	public function setupRoutes($app)
	{
		$json = function ($response, $value, $code = 200) {
			return self::json($response, $value, $code);
		};
		/* GET /: the settings */
		$app->get('/', function ($request, $response, $args) use ($json) {
			return $json($response, \FreePBX::Dmodem()->apiSettings());
		})->add($this->checkReadScopeMiddleware('settings'));

		/* POST /: some or all settings changed */
		$app->post('/', function ($request, $response, $args) use ($json) {
			$r = \FreePBX::Dmodem()->apiSaveSettings((array)$request->getParsedBody());
			return $json($response, $r, $r['ok'] ? 200 : 400);
		})->add($this->checkWriteScopeMiddleware('settings'));

		/* GET /recipients: the fax recipients */
		$app->get('/recipients', function ($request, $response, $args) use ($json) {
			return $json($response, array_values(\FreePBX::Dmodem()->getRecipients()));
		})->add($this->checkReadScopeMiddleware('recipients'));

		/* GET /recipients/{id}: one */
		$app->get('/recipients/{id}', function ($request, $response, $args) use ($json) {
			$r = \FreePBX::Dmodem()->getRecipient((string)$args['id']);
			return $r === null ? $json($response, ['error' => 'not found'], 404) :
				$json($response, $r);
		})->add($this->checkReadScopeMiddleware('recipients'));

		/* POST /recipients/{id}: one added or changed */
		$app->post('/recipients/{id}', function ($request, $response, $args) use ($json) {
			$r = \FreePBX::Dmodem()->apiSaveRecipient((string)$args['id'],
								  (array)$request->getParsedBody());
			return $json($response, $r, $r['ok'] ? 200 : 400);
		})->add($this->checkWriteScopeMiddleware('recipients'));

		/* DELETE /recipients/{id}: one deleted */
		$app->delete('/recipients/{id}', function ($request, $response, $args) use ($json) {
			list($ok, $msg) = \FreePBX::Dmodem()->apiDeleteRecipient((string)$args['id']);
			return $json($response, ['ok' => $ok, 'message' => $msg], $ok ? 200 : 409);
		})->add($this->checkWriteScopeMiddleware('recipients'));
	}
}
