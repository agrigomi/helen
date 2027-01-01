#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <netdb.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include "http.h"
#include "argv.h"
#include "trace.h"

static SSL_CTX *_g_ssl_context_ = NULL;
static SSL	*_g_ssl_in_ = NULL;
static SSL	*_g_ssl_out_ = NULL;
static bool	_g_fork_ = false;
static bool	_g_listening_ = false;
static int	_g_server_fd_ = -1;
static char	_g_peer_ip_[32] = "";

static _err_t setup_ssl_context(const char *method, const char *cert, const char *key) {
	_err_t r = E_FAIL;
	const SSL_METHOD *ssl_method = ssl_select_method(method);

	if (ssl_method) {
		if ((_g_ssl_context_ = ssl_create_context(ssl_method))) {
			if (ssl_load_cert(_g_ssl_context_, cert)) {
				if (ssl_load_key(_g_ssl_context_, key))
					r = E_OK;
				else {
					LOG_ERR("http: Failed to load SSL key '%s'\n", key);
					SSL_CTX_free(_g_ssl_context_);
					_g_ssl_context_ = NULL;
				}
			} else {
				LOG_ERR("http: Failed to load SSL certificate '%s'\n", cert);
				SSL_CTX_free(_g_ssl_context_);
				_g_ssl_context_ = NULL;
			}
		} else {
			LOG_ERR("http: Unable to allocate SSL context\n");
		}
	} else {
		LOG_ERR("http: Unsupported SSL method '%s'\n", method);
	}

	return r;
}

static _err_t setup_ssl_io(int fd, SSL **pp_ssl) {
	_err_t r = E_FAIL;

	if (_g_ssl_context_) {
		SSL *pssl = SSL_new(_g_ssl_context_);

		if (pssl) {
			int aerr = 0;

			SSL_set_fd(pssl, fd);
			SSL_set_accept_state(pssl);
			if ((aerr = SSL_accept(pssl)) == 1) {
				*pp_ssl = pssl;
				r = E_OK;
			} else {
				unsigned long err = ERR_get_error();
				char buf[256];

				ERR_error_string_n(err, buf, sizeof(buf));
				LOG_WRN("http: SSL_accept failed (%d): %s\n", aerr, buf);
				SSL_free(pssl);
			}
		}
	}

	return r;
}

static _err_t setup_server_socket(int *p_fd) {
	_err_t r = E_FAIL;

	if ((*p_fd = socket(AF_INET, SOCK_STREAM, 0)) > 0) {
		static struct sockaddr_in serv;
		struct ifreq ifr;
		_s32 opt = 1;
		int port = atoi(argv_value(OPT_PORT));
		_cstr_t ifc = argv_value(OPT_INTERFACE);

		setsockopt(*p_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
		setsockopt(*p_fd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));

		if (ifc) {
			memset(&ifr, 0, sizeof(ifr));
			snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifc);
			if (setsockopt(*p_fd, SOL_SOCKET, SO_BINDTODEVICE, (void *)&ifr, sizeof(ifr)) < 0) {
				LOG_WRN("http: Can't bind to interface '%s'\n", ifc);
			} else {
				LOG_INF("http: Listening on interface '%s'\n", ifc);
			}
		}

		serv.sin_family = AF_INET;
		serv.sin_port = htons(port);
		serv.sin_addr.s_addr = htonl(INADDR_ANY);

		if ((bind(*p_fd, (struct sockaddr *)&serv, sizeof(struct sockaddr_in))) == 0) {
			if (listen(*p_fd, SOMAXCONN) == 0)
				r = E_OK;
			else
				close(*p_fd);
		} else
			close(*p_fd);
	}

	return r;
}

static void server_accept(int server_fd, int tmout) {
	_g_listening_ = true;

	while (_g_listening_) {
		int sl;
		struct sockaddr_in client;
		socklen_t clen = sizeof(struct sockaddr_in);
		pid_t cpid;

		if ((sl = accept(server_fd, (struct sockaddr *) &client, &clen)) > 0) {
			struct sockaddr_storage addr;
			struct sockaddr_in *s = (struct sockaddr_in *)&addr;
			socklen_t _len = sizeof addr;

			getpeername(sl, (struct sockaddr*)&addr, &_len);
			inet_ntop(AF_INET, &s->sin_addr, _g_peer_ip_, sizeof(_g_peer_ip_));

			_s32 opt = 1;
			setsockopt(sl, SOL_SOCKET, SO_KEEPALIVE, &opt, sizeof(opt));
			setsockopt(sl, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));
			setsockopt(sl, IPPROTO_TCP, TCP_QUICKACK, &opt, sizeof(opt));
			opt = 10;
			setsockopt(sl, IPPROTO_TCP, TCP_KEEPIDLE, &opt, sizeof(opt));
			opt = 3;
			setsockopt(sl, SOL_TCP, TCP_KEEPCNT, &opt, sizeof(opt));

			if (tmout > 0) {
				struct timeval timeout;

				timeout.tv_sec = tmout;
				timeout.tv_usec = 0;

				setsockopt(sl, SOL_SOCKET, SO_SNDTIMEO, (char *)&timeout, sizeof(timeout));
				setsockopt(sl, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout));
			}

			TRACE_INF("http: Incoming connection from %s\n", _g_peer_ip_);
			setenv("PEER_IP", _g_peer_ip_, 1);

			if ((cpid = fork()) == 0) { // child
				_g_fork_ = true;
				if (_g_ssl_context_) { // SSL case
					SSL *cl_cxt = NULL;

					if (setup_ssl_io(sl, &cl_cxt) == E_OK)
						_g_ssl_in_ = _g_ssl_out_ = cl_cxt;
					else {
						LOG_WRN("http: Failed to setup SSL I/O with peer '%s'\n", _g_peer_ip_);
					}
				} else {
					dup2(sl, STDIN_FILENO);
					dup2(sl, STDOUT_FILENO);
				}

				close(_g_server_fd_);
				break;
			} else if (cpid < 0) {
				LOG_ERR("http: Failed to fork #%d '%s'\n", errno, strerror(errno));
			} else { // after successful creation of child process
				TRACE_INF("http: Fork PID = %d\n", cpid);
			}

			close(sl);
		} else {
			LOG("http: Stop listening\n");
			break;
		}
	}

	_g_listening_ = false;
}

int wait_input(int fd, int tmout) {
	fd_set selectset;
	struct timeval timeout = {tmout, 0}; //timeout in sec.

	FD_ZERO(&selectset);
	FD_SET(fd, &selectset);

	return select(fd + 1, &selectset, NULL, NULL, &timeout);
}

/**
Wait for input with timeout in seconds
return number of bytes  */
int io_wait_input(int timeout) {
	int r = 0;

	if (_g_ssl_in_)
		r = wait_input(SSL_get_fd(_g_ssl_in_), timeout);
	else
		r = wait_input(STDIN_FILENO, timeout);

	return r;
}

int io_get_stdin_fd(void) {
	int r = STDIN_FILENO;

	if (_g_ssl_in_)
		r = SSL_get_fd(_g_ssl_in_);

	return r;
}

const char *io_get_peer_ip(void) {
	return _g_peer_ip_;
}

int io_validate_fd(int fd) {
	int r = -1;

	if (fcntl(fd, F_GETFD) != -1 || errno != EBADF)
		r = 0;

	return r;
}

int io_poll_fd(int fd, short *events, int timeout_ms) {
	int r = -1;
	struct pollfd fds[1];

	if (io_validate_fd(fd) == 0) {
		fds[0].fd = fd;
		fds[0].events = *events;

		r = poll(fds, 1, timeout_ms);
		*events = fds[0].revents;
	}

	return r;
}

int verify_input(int fd) {
	int r = -1;

	if (ioctl(fd, FIONREAD, &r) < 0)
		r = -1;

	return r;
}

int io_verify_input(void) {
	int r = 0;

	if (_g_ssl_in_)
		r = verify_input(SSL_get_fd(_g_ssl_in_));
	else
		r = verify_input(STDIN_FILENO);

	return r;
}

/**
return >0 for number of received bytes <=0 means fail */
int io_read(char *buffer, int size) {
	int r = -1;

	if (_g_ssl_in_)
		r = ssl_read(_g_ssl_in_, buffer, size);
	else
		r = read(STDIN_FILENO, buffer, size);

	return r;
}

/**
return >0 for number of sent bytes <=0 means fail */
int io_write(const char *buffer, int size) {
	int r = -1;

	if (_g_ssl_out_)
		r = ssl_write(_g_ssl_out_, buffer, size);
	else
		r = write(STDOUT_FILENO, buffer, size);

	return r;
}

/**
formatted output
return >0 for number of sent bytes <=0 means fail */
int io_fwrite(const char *fmt, ...) {
	int r = -1;
	va_list va;

	va_start(va, fmt);

	if (_g_ssl_out_) {
		char lb[2048];

		r = vsnprintf(lb, sizeof(lb), fmt, va);
		r = ssl_write(_g_ssl_out_, lb, r);
	} else
		r = vdprintf(STDOUT_FILENO, fmt, va);

	va_end(va);

	return r;
}

_err_t io_create_raw_client_connection(_cstr_t domain, int port, int *socket_fd) {
	_err_t r = E_FAIL;
	struct hostent *hp;

	if ((hp = gethostbyname(domain))) {
		if ((*socket_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) > 0) {
			struct sockaddr_in server;

			memset(&server, 0, sizeof(server));
			server.sin_family = AF_INET;
			memcpy(&server.sin_addr, hp->h_addr, hp->h_length);
			server.sin_port = htons(port);
			int set_opt = 1;

			setsockopt(*socket_fd, SOL_SOCKET, SO_KEEPALIVE, &set_opt, sizeof(set_opt));

			if (connect(*socket_fd, (struct sockaddr *) &server, sizeof(server)) == 0)
				r = E_OK;
		}
	} else {
		r = E_RESOLVE;
		*socket_fd = -1;
	}

	return r;
}

static SSL_CTX *_g_ssl_ctx_ = NULL;

static SSL_CTX *create_ssl_context(void) {
	SSL_CTX *r = _g_ssl_ctx_;

	if (!r) {
		const SSL_METHOD *method;

		OpenSSL_add_all_algorithms();  /* Load cryptos, et.al. */
		SSL_load_error_strings();   /* Bring in and register error messages */
		method = TLS_client_method();  /* Create new client-method instance */

		r =  _g_ssl_ctx_ = SSL_CTX_new(method);
	}

	return r;
}

_err_t io_create_ssl_client_connection(_cstr_t domain, int port, SSL **ssl_ctx) {
	_err_t r = E_FAIL;
	int socket_fd = -1;
	SSL_CTX *ssl_context = create_ssl_context();

	if (ssl_context) {
		if ((r = io_create_raw_client_connection(domain, port, &socket_fd)) == E_OK) {
			*ssl_ctx = SSL_new(ssl_context);

			if (*ssl_ctx) {
				SSL_set_fd(*ssl_ctx, socket_fd);
				SSL_set_tlsext_host_name(*ssl_ctx, domain);
				if (SSL_connect(*ssl_ctx) == 1)
					r = E_OK;
				else {
					SSL_free(*ssl_ctx);
					close(socket_fd);
					r = E_FAIL;
					*ssl_ctx = NULL;
				}
			} else {
				close(socket_fd);
				r = E_FAIL;
			}
		}
	}

	return r;
}

void io_close_ssl_client_connection(SSL *ssl) {
	if (ssl) {
		int socket_fd = SSL_get_fd(ssl);

		SSL_free(ssl);
		close(socket_fd);
	}
}

static int peek_line(int fd) {
	int r = -1;
	char peek_buf[2048];
	int peek_bytes = 0;
	bool complete = false;
	struct pollfd pfd;
	int timeout_ms = 5000;

	pfd.fd = fd;
	pfd.events = POLLIN;

	while (!complete && timeout_ms > 0) {
		int pr = poll(&pfd, 1, 100);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			timeout_ms -= 100;
			continue;
		}

		if ((peek_bytes = recv(fd, peek_buf, sizeof(peek_buf), MSG_PEEK)) > 0) {
			for (r = 0; r < peek_bytes; r++) {
				if (peek_buf[r] == '\n') {
					r++; // include LF
					complete = true;
					break;
				}
			}

			if (!complete) {
				if (peek_bytes == (int)sizeof(peek_buf)) {
					TRACE_WRN("peek_line: line too long\n");
					r = -1;
					break;
				}
				usleep(10000);
				timeout_ms -= 10;
			}
		} else {
			r = -1;
			break;
		}
	}

	if (!complete && timeout_ms <= 0) {
		TRACE_WRN("peek_line: timeout\n");
		r = -1;
	}

	return r;
}

/**
Read line from input stream
return line size (without \r\n) */
int io_read_line(char *buffer, int size) {
	int r = 0;

	if (_g_ssl_in_)
		// SSL input
		r = ssl_read_line(_g_ssl_in_, buffer, size);
	else { // STDIO input
		int lsz = peek_line(STDIN_FILENO);

		// Look into the kernel socket buffer without removing the content
		if (lsz > 0) {
			int n = 0;

			memset(buffer, 0, size);
			// Now perform the actual read slice consuming exactly one line out of the stream
			if ((n = read(STDIN_FILENO, buffer, (lsz < size) ? lsz : size)) > 0)
				r = n;
		} else
			r = -1;
	}

	if (r == size) {
		LOG_WRN("http[%d] Buffer overflow IP=%s\n", getpid(), _g_peer_ip_);
		r = 0;
	}

	return r;
}

static _err_t io_loop(int timeout) {
	_err_t r = E_OK;
	int req_len = 0;

	while ((r = req_receive(timeout, &req_len)) == E_OK) {
		if (req_len > 0) {
			if ((r = res_processing()) == E_OK) {
				_cstr_t connection = getenv(REQ_CONNECTION);
				_cstr_t proxy_connection = getenv(REQ_PROXY_CONNECTION);

				if (connection) {
					if (strcasecmp(connection, "keep-alive") != 0)
						 break;
				} else if (proxy_connection) {
					if (strcasecmp(proxy_connection, "keep-alive") != 0)
						break;
				} else
					break;
			} else
				break;
		}
	}

	return r;
}

bool io_is_ssl(void) {
	return (_g_ssl_in_) ? true : false;
}

SSL_CTX *io_get_ssl_context(void) {
	return _g_ssl_context_;
}

_err_t io_start(void) {
	_err_t r = E_OK;
	const char *ssl_method = NULL;
	const char *ssl_cert = NULL;
	const char *ssl_key = NULL;
	int timeout = atoi(argv_value(OPT_TIMEOUT));

	if (!(ssl_method = argv_value(OPT_SSL_METHOD)))
		ssl_method = getenv(OPT_SSL_METHOD);
	if (!(ssl_cert = argv_value(OPT_SSL_CERT)))
		ssl_cert = getenv(OPT_SSL_CERT);
	if (!(ssl_key = argv_value(OPT_SSL_KEY)))
		ssl_key = getenv(OPT_SSL_KEY);

	if (ssl_method && ssl_cert && ssl_key) {
		static char b_cert[MAX_PATH] = "";
		static char b_key[MAX_PATH] = "";
		const char *dir = argv_value(OPT_DIR);

		snprintf(b_cert, sizeof(b_cert), "%s/%s", dir, ssl_cert);
		snprintf(b_key, sizeof(b_key), "%s/%s", dir, ssl_key);

		// setup SSL context
		setup_ssl_context(ssl_method, b_cert, b_key);
	}

	if (argv_check(OPT_LISTEN)) {
		// setup server
		if ((r = setup_server_socket(&_g_server_fd_)) == E_OK)
			// start listening
			server_accept(_g_server_fd_, timeout);
	} else {
		if (_g_ssl_context_) {
			// SSL through STDIO
			SSL *pssl = NULL;

			if (setup_ssl_io(STDIN_FILENO, &pssl) == E_OK)
				_g_ssl_in_ = _g_ssl_out_ = pssl;
		}

		// Assume that the fork is outside initiated.
		_g_fork_ = true;
	}

	if (_g_fork_)
		r = io_loop(timeout);

	if (_g_ssl_in_)
		SSL_free(_g_ssl_in_);

	if (_g_ssl_context_)
		SSL_CTX_free(_g_ssl_context_);
	TRACE_INF("--- Done ---\n");
	return r;
}
