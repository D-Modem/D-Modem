<?php
// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors
//
// api_env.php - stand-ins for the parts of FreePBX's API module that
// Api/Rest/Dmodem.php uses, for unit.php: its Base class (the scope
// checks: here, middleware that records the scope), a Slim app that keeps
// the routes, and PSR-7's request and response as far as the routes use
// them.  api_call() runs one route.

namespace FreePBX\modules\Api\Rest {

/* the API module's base class of a module's REST routes */
class Base
{
	/* a middleware that needs scope read:<s> */
	protected function checkReadScopeMiddleware($s)
	{
		return 'read:' . $s;
	}

	/* a middleware that needs scope write:<s> */
	protected function checkWriteScopeMiddleware($s)
	{
		return 'write:' . $s;
	}
}

}

namespace {

/* one route of FakeSlim: its handler and its scope */
class FakeRoute
{
	public $handler;
	public $scope;

	/* the route's handler */
	public function __construct($handler)
	{
		$this->handler = $handler;
	}

	/* a middleware (here: the scope it needs) */
	public function add($m)
	{
		$this->scope = $m;
		return $this;
	}
}

/* Slim's app: method path => FakeRoute */
class FakeSlim
{
	public $routes = [];

	/* a route of method and path */
	private function route($method, $path, $handler)
	{
		return $this->routes[$method . ' ' . $path] = new FakeRoute($handler);
	}

	/* GET path */
	public function get($path, $h) { return $this->route('GET', $path, $h); }
	/* POST path */
	public function post($path, $h) { return $this->route('POST', $path, $h); }
	/* PUT path */
	public function put($path, $h) { return $this->route('PUT', $path, $h); }
	/* DELETE path */
	public function delete($path, $h) { return $this->route('DELETE', $path, $h); }
}

/* PSR-7's body: what was written */
class FakeBody
{
	public $text = '';

	/* s written */
	public function write($s)
	{
		$this->text .= $s;
	}
}

/* PSR-7's response */
class FakeResponse
{
	public $body;
	public $headers = [];
	public $status = 200;

	/* an empty body */
	public function __construct()
	{
		$this->body = new FakeBody();
	}

	/* the body */
	public function getBody()
	{
		return $this->body;
	}

	/* header name: value */
	public function withHeader($name, $value)
	{
		$this->headers[$name] = $value;
		return $this;
	}

	/* the status code */
	public function withStatus($code)
	{
		$this->status = $code;
		return $this;
	}
}

/* PSR-7's request: its parsed body */
class FakeRequest
{
	public $parsed;

	/* a request with body parsed */
	public function __construct($parsed = null)
	{
		$this->parsed = $parsed;
	}

	/* the parsed body */
	public function getParsedBody()
	{
		return $this->parsed;
	}
}

/* route "METHOD path" of app run with args and body: [status, decoded
   JSON, scope] */
function api_call(FakeSlim $app, $route, array $args = [], $body = null)
{
	$r = $app->routes[$route];
	$res = call_user_func($r->handler, new FakeRequest($body), new FakeResponse(), $args);
	return [$res->status, json_decode($res->body->text, true), $r->scope];
}

}
