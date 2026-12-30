# Helen is a lite and flexible HTTP server
### It supports:
* HTTP/1.1 (for now)
* SSL
* Virtual hosts
* gzip and deflate compression
* Ranges
* Proxy requests (danger because of anonimus for now)
* url and error handling
* JSON configurable

### Dependencies:
* libssl-dev
* libz-dev

### How to get
~~~
git clone https://github.com/agrigomi/helen.git
~~~

### How to build
~~~
cd helen
./configure
make
~~~

### How to configure
The configuration is stored in JSON files with fixed names `http.json` and `mapping.json`.
The JSON files (`http.json` and `mapping.json`) are the source files.
Since it is stupid to parse JSON files every time, they are `compiled` into .dat (hash files) optimized for fast searching.

* Virtual hosts.

In your home folder or somewhere else, create a new directory called for example `http_cfg`. 
It should contain the file `http.json`. The contents of `http_cfg/http.json` look like this:
```json
{
	"http": {
		"default": {
			"root": "<full path to documents root>"
		},

		"vhost": [
			{
				"host":	"www.example.com",
				"root": "<full path to documents root>"
			},
			{
				"host":	"www.example.net",
				"root": "<full path to documents root>"
			}
		]
	}
}
```

* Mapping

The mapping file `mapping.json` should be located in the document root directory and is used for URL handling, error handling, and file extension mapping.
`<document root>/mapping.json`

The structure of `mapping.json` is:
```json
{
	"mapping": {
		"url": [
			{
				"method": "GET",
				"url": "/api/test",
				"protocol": "HTTP/1.1",
				"header": true,
				"no-stderr": false,
				"input": false,
				"response-code": 200,
				"exec": "/path/to/cgi-bin/script",
				"response": "Alternative response text if not exec",
				"header-append": [
					"X-Custom-Header: value",
					"Cache-Control: no-cache"
				],
				"ext": ".html"
			}
		],
		"err": [
			{
				"code": 404,
				"header": true,
				"no-stderr": true,
				"input": false,
				"exec": "/usr/bin/cat $(DOC_ROOT)/404.html",
				"header-append": [
					"X-Error-Reason: Not Found"
				],
				"ext": ".html"
			}
		],
		"ext": [
			{ "ident": ".css", "compression": "gzip, deflate", "header-append": [] },
			{ "ident": ".txt", "compression": "gzip, deflate" },
			{ "ident": ".xml", "compression": "gzip, deflate" },
			{ "ident": ".html", "compression": "gzip", "header-append": [ "X-Powered-By: Helen" ] },
			{ "ident": ".txt", "compression": "gzip, deflate" }
		]
	}
}
```

### Mapping tags description:

#### URL mapping (`url` array):
* `method`: HTTP method (GET, POST, etc.)
* `url`: The URL pattern to match.
* `protocol`: Protocol string.
* `header`: Boolean, whether to include headers.
* `no-stderr`: Boolean, suppress stderr for executed processes.
* `input`: Boolean, whether to provide input to the executed process.
* `response-code`: Forced HTTP response code.
* `exec`: Path to executable (CGI) for this URL.
* `response`: Static response content (used if `exec` is not provided).
* `header-append`: Array of strings to append to HTTP headers.
* `ext`: Extension hint.

#### Error mapping (`err` array):
* `code`: HTTP error code (e.g., 404, 500).
* `header`: Boolean, include headers in error response.
* `no-stderr`: Boolean, suppress stderr for error handler.
* `input`: Boolean, provide input to error handler.
* `exec`: Path to error handler executable.
* `response`: Static error response content.
* `header-append`: Array of headers to append.
* `ext`: Extension hint.

#### Extension mapping (`ext` array):
* `ident`: File extension (e.g., ".html", ".php").
* `compression`: Compression type (e.g., "gzip", "deflate").
* `header-append`: Array of headers to append for this extension.

### How to run `http`
`http` can run standalone in listen mode (`-l`) or over stdin/stdout (used when launched by `hl`).

#### Usage:
~~~
http [options]
~~~

Options:
* `-h`, `--help`: Print help.
* `-v`: Print version.
* `-x`: Run executable files in documents root.
* `-l`: Listen mode (standalone TCP/SSL server).
* `-p<port>`: Listen port (default: `8080`).
* `--dir=<path>`: Settings directory containing `http.json` (default: `.`).
* `--if=<interface>`: Interface name (for listen mode).
* `--timeout=<sec>`: Socket timeout in seconds (default: `30`).
* `--ssl-cert=<path>`: SSL certificate file (PEM only).
* `--ssl-key=<path>`: SSL private key file (PEM only).
* `--ssl-method=<method>`: SSL server method (`SSLv23`, `TLSv1_2`, `DTLS`, `TLS`).
* `--proxy`: Enable proxy.
* `--cache=<path>`: Cache location (default: `/tmp/http_cache`).

#### Examples:
Standalone HTTP server:
~~~
http -l -p8080 --dir=/path/to/http_cfg --timeout=30 --cache=/tmp/http_cache
~~~

Standalone HTTPS server with executable scripts enabled:
~~~
http -l -p8443 --dir=/path/to/http_cfg -x --ssl-method=TLS --ssl-cert=cert.pem --ssl-key=key.pem
~~~
###### NOTE: http looking for `cert.pem` and `key.pem` in configuration directory passed by `--dir` option.


Under `hl` (stdin/stdout mode — listening and SSL are handled by `hl`):
~~~
http --dir=/path/to/http_cfg --timeout=30 --cache=/tmp/http_cache
~~~

### Listener (`hl`) configuration
The listener daemon (`listener/hl`) accepts incoming TCP/SSL connections and spawns the configured command per connection.

#### Usage:
~~~
hl --config=<filename>.json
~~~

Options:
* `-h`, `--help`: Print help.
* `-v`: Print version.
* `--config=<filename>.json`: Load listener configuration from a JSON file.

#### Example `listen.json`:
```json
{
	"listen": {
		"http": {
			"port": "8080",
			"interface": "eth0",
			"timeout": "30",
			"no-stderr": true,
			"exec": "/path/to/http --dir=/path/to/http_cfg",
			"env": {
				"PATH": "/usr/local/bin:/usr/bin:/bin",
				"MY_VAR": "value"
			}
		},
		"https": {
			"port": "8443",
			"timeout": "30",
			"no-stderr": true,
			"exec": "/path/to/http --dir=/path/to/http_cfg",
			"env": [
				"PATH=/usr/local/bin:/usr/bin:/bin",
				"MY_VAR=value"
			],
			"ssl": {
				"enable": true,
				"method": "TLS",
				"certificate": "/path/to/cert.pem",
				"key": "/path/to/key.pem"
			}
		}
	}
}
```

#### Listener tags description:
Each key under `"listen"` is a listener name (up to 63 characters) mapped to its settings object:
* `port` (required, string): TCP port to listen on. Must be a JSON string (e.g., `"8080"`), not a number.
* `exec` (required, string): Command and space-separated arguments to execute via `execve` (up to 256 arguments).
* `interface` (optional, string): Network interface name to bind to via `SO_BINDTODEVICE` (up to 31 characters).
* `timeout` (optional, string or number): Client socket send/receive timeout (`SO_SNDTIMEO`/`SO_RCVTIMEO`) in seconds.
* `no-stderr` (optional, boolean): When `true`, do not redirect `stderr` to the client socket (non-SSL mode). Defaults to `false`.
* `env` (optional, object or array): Environment variables for the spawned process (up to 256 entries). Supports either an object (`{"KEY": "VALUE"}`, string values) or an array of `"KEY=VALUE"` strings. `PEER_IP` is automatically set to the client's IPv4 address for each connection.
* `ssl` (optional, object): Enable TLS/SSL termination. All four fields must be present:
  * `enable` (boolean): Enable or disable SSL.
  * `method` (string): Supported methods are `"SSLv23"`, `"TLSv1_2"`, `"TLS"`, and `"DTLS"`.
  * `certificate` (string): Path to the PEM certificate file.
  * `key` (string): Path to the PEM private key file (must match the certificate).
