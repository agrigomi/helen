#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <pthread.h>
#include "http.h"
#include "trace.h"

_err_t proxy_http(const char *hdr, size_t sz) {
	_err_t r = E_FAIL;
	_cstr_t method = getenv(REQ_METHOD);
	_cstr_t domain = getenv(REQ_DOMAIN);
	_cstr_t port = getenv(REQ_PORT);
	_cstr_t uri = getenv(REQ_URI);
	_cstr_t path = getenv(REQ_PATH);
	_cstr_t proto = getenv(REQ_PROTOCOL);
	_char_t lb[MAX_BUFFER_LEN] = "";
	int sfd = -1;
	_cstr_t _path = (!uri) ? path : uri;

	if (!_path)
		_path = "/";

	int sz_lb = snprintf(lb, sizeof(lb), "%s %s %s\r\n", method, _path, proto);

	// add header — copy only as many bytes as fit, track actual copied count
	int _avail = (int)sizeof(lb) - sz_lb - 1;
	int _copied = (_avail > 0) ? (((int)sz < _avail) ? (int)sz : _avail) : 0;
	if (_copied > 0)
		memcpy(lb + sz_lb, hdr, _copied);
	lb[sz_lb + _copied] = '\0';
	sz_lb += _copied;

	if ((r = io_create_raw_client_connection(domain, (port) ? atoi(port) : 80, &sfd)) == E_OK) {
		// write request
		if (write(sfd, lb, sz_lb) < 0) {
			LOG_ERR("http: proxy_http: write failed\n");
			close(sfd);
			return E_FAIL;
		}

		// read ...
		if (wait_input(sfd, 30)) {
			int sz_respb = 256 * 1024;
			_str_t respb = (_str_t)malloc(sz_respb);
			int t = 100;
			size_t in = 0;
			size_t td = 0;

			memset(respb, 0, sz_respb);

			// Trans data
			while (t--) {
				if (verify_input(sfd) > 0) {
					if ((in = read(sfd, respb, sz_respb)) > 0) {
						if (io_write(respb, in) <= 0)
							break;
					} else
						break;

					t = 100;
					td += in;
				} else
					usleep(10000);
			}

			TRACE("End of transfer (%u bytes)\n", td);
			free(respb);
			r = E_DONE;
		}

		close(sfd);
	} else {
		switch (r) {
			case E_FAIL:
				send_error_response(NULL, HTTPRC_INTERNAL_SERVER_ERROR);
				break;
			case E_RESOLVE:
				send_error_response(NULL, HTTPRC_NOT_FOUND);
				break;
		}
	}

	return r;
}

_err_t proxy_https(const char *hdr, size_t sz) {
	_err_t r = E_FAIL;
	_cstr_t method = getenv(REQ_METHOD);
	_cstr_t domain = getenv(REQ_DOMAIN);
	_cstr_t port = getenv(REQ_PORT);
	_cstr_t uri = getenv(REQ_URI);
	_cstr_t path = getenv(REQ_PATH);
	_cstr_t proto = getenv(REQ_PROTOCOL);
	_char_t lb[MAX_BUFFER_LEN] = "";
	SSL *ssl = NULL;
	_cstr_t _path = (!uri) ? path : uri;

	if (!_path)
		_path = "/";

	int sz_lb = snprintf(lb, sizeof(lb), "%s %s %s\r\n", method, _path, proto);

	// add header — copy only as many bytes as fit, track actual copied count
	int _avail = (int)sizeof(lb) - sz_lb - 1;
	int _copied = (_avail > 0) ? (((int)sz < _avail) ? (int)sz : _avail) : 0;
	if (_copied > 0)
		memcpy(lb + sz_lb, hdr, _copied);
	lb[sz_lb + _copied] = '\0';
	sz_lb += _copied;

	if ((r = io_create_ssl_client_connection(domain, (port) ? atoi(port) : 443, &ssl)) == E_OK) {
		// write request
		if (SSL_write(ssl, (void *)lb, sz_lb) <= 0) {
			LOG_ERR("http: proxy_https: SSL_write failed\n");
			io_close_ssl_client_connection(ssl);
			return E_FAIL;
		}

		// read ...
		if (wait_input(SSL_get_fd(ssl), 30)) {
			int sz_respb = 256 * 1024;
			_str_t respb = (_str_t)malloc(sz_respb);
			int t = 100;
			size_t in = 0;
			size_t td = 0;

			memset(respb, 0, sz_respb);

			// Transfer data
			while (t--) {
				if (verify_input(SSL_get_fd(ssl)) > 0) {
					if ((in = SSL_read(ssl, respb, sz_respb)) > 0) {
						if (io_write(respb, in) <= 0)
							break;
					} else
						break;

					t = 100;
					td += in;
				} else
					usleep(10000);
			}

			TRACE("End of transfer (%u bytes)\n", td);
			free(respb);
			r = E_DONE;
		}

		io_close_ssl_client_connection(ssl);
	} else {
		switch (r) {
			case E_FAIL:
				send_error_response(NULL, HTTPRC_INTERNAL_SERVER_ERROR);
				break;
			case E_RESOLVE:
				send_error_response(NULL, HTTPRC_NOT_FOUND);
				break;
		}
	}

	return r;
}

_err_t proxy_raw_connect(_cstr_t domain, int port) {
	_err_t r = E_FAIL;
	int sfd  = -1;
	_char_t lb[128] = "";

	if ((r = io_create_raw_client_connection(domain, port, &sfd)) == E_OK) {
		pthread_t pt;
		size_t nb_in = 0;
		int sz_reqb = 256 * 1024;
		_str_t reqb = (_str_t)malloc(sz_reqb);
		_cstr_t proto = getenv(REQ_PROTOCOL);
		int sz = snprintf(lb, sizeof(lb), "%s %d Connection Established\r\n\r\n", (proto) ? proto : "HTTP/1.1", HTTPRC_OK);

		io_write(lb, sz);

		TRACE(">> Connection established\n");
		LOG_INF("Start proxy '%s' >>> '%s:%d'\n", io_get_peer_ip(), domain, port);

		pthread_create(&pt, NULL, [] (void *udata) -> void * {
			int nb_out = 0;
			int p = (int)(long)udata;
			int sz_respb = 256 * 1024;
			_str_t respb = (_str_t)malloc(sz_respb);
			size_t td = 0;

			while ((nb_out = read(p, respb, sz_respb)) > 0) {
				if (io_write(respb, nb_out) <= 0)
					break;

				td += nb_out;
			}

			TRACE("End of input (%u bytes)\n", td);
			free(respb);

			return NULL;
		}, (void *)(long)sfd);

		pthread_setname_np(pt, "RAW connection");
		pthread_detach(pt);

		int rd = 0;
		while ((nb_in = io_read(reqb, sz_reqb)) > 0) {
			if (write(sfd, reqb, nb_in) <= 0)
				break;

			rd += nb_in;
		}

		TRACE("End of output (%d bytes)\n", rd);
		LOG_INF("End proxy '%s' >>> '%s:%d'\n", io_get_peer_ip(), domain, port);

		free(reqb);
		close(sfd);
	} else {
		_vhost_t *pvhost = cfg_get_vhost(getenv(REQ_HOST));
		switch (r) {
			case E_FAIL:
				send_error_response(pvhost, HTTPRC_INTERNAL_SERVER_ERROR);
				break;
			case E_RESOLVE:
				send_error_response(pvhost, HTTPRC_NOT_FOUND);
				break;
		}
	}

	return r;
}

_err_t proxy_ssl_connect(_cstr_t domain, int port) {
	_err_t r = E_FAIL;
	SSL *ssl = NULL;
	_char_t lb[128] = "";

	if ((r = io_create_ssl_client_connection(domain, port, &ssl)) == E_OK) {
		pthread_t pt;
		size_t nb_in = 0;
		int sz_reqb = 256 * 1024;
		_str_t reqb = (_str_t)malloc(sz_reqb);

		if (reqb) {
			_cstr_t proto = getenv(REQ_PROTOCOL);
			// format the response
			int sz = snprintf(lb, sizeof(lb), "%s %d Connection Established\r\n\r\n", (proto) ? proto : "HTTP/1.1", HTTPRC_OK);
			io_write(lb, sz);

			TRACE(">> Connection established\n");
			LOG_INF("Start proxy '%s' >>> '%s:%d'\n", io_get_peer_ip(), domain, port);

			pthread_create(&pt, NULL, [] (void *udata) -> void * {
				int nb_out = 0;
				SSL *p = (SSL *)udata;
				int sz_respb = 256 * 1024;
				_str_t respb = (_str_t)malloc(sz_respb);
				size_t td = 0;

				if (respb) {
					TRACE("-- in proxy loop (receive) --\n");
					while ((nb_out = SSL_read(p, respb, sz_respb)) > 0) {
						if (io_write(respb, nb_out) <= 0)
							break;

						td += nb_out;
					}

					TRACE("End of input (%u bytes)\n", td);
					free(respb);
				} else {
					LOG_ERR("Proxy SSL connection thread (memory allocation error)\n");
				}

				return NULL;
			}, ssl);

			pthread_setname_np(pt, "SSL connection");
			pthread_detach(pt);

			TRACE("-- in proxy loop (transmit) --\n");

			int rd = 0;
			while ((nb_in = io_read(reqb, sz_reqb)) > 0) {
				if (SSL_write(ssl, reqb, nb_in) <= 0)
					break;
				rd += nb_in; // amount of output data
			}

			TRACE("End of output (%u bytes)\n", rd);
			LOG_INF("End proxy '%s' >>> '%s:%d'\n", io_get_peer_ip(), domain, port);
			free(reqb);
			io_close_ssl_client_connection(ssl);
		} else {
			LOG_ERR("Proxy SSL connection (memory allocation error)\n");
		}
	} else {
		_vhost_t *pvhost = cfg_get_vhost(getenv(REQ_HOST));
		switch (r) {
			case E_FAIL:
				send_error_response(pvhost, HTTPRC_INTERNAL_SERVER_ERROR);
				break;
			case E_RESOLVE:
				send_error_response(pvhost, HTTPRC_NOT_FOUND);
				break;
		}
	}

	return r;
}

