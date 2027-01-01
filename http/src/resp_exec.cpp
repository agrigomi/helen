#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include "http.h"
#include "trace.h"
#include "argv.h"

_err_t resp_exec_v(_cstr_t argv[],
		int (*out)(unsigned char *buf, unsigned int sz, void *udata),
		int (*in)(unsigned char *buf, unsigned int sz, void *udata),
		void *udata, int timeout_s) {
	_err_t r = E_FAIL;
	_proc_t proc;
	unsigned char bin[4096];
	unsigned char bout[4096];
	int timeout_ms = timeout_s * 1000;

	signal(SIGCHLD, [](__attribute__((unused)) int sig) {});

	if ((r = proc_exec_v(&proc, argv[0], argv)) == E_OK) {
		while (proc_status(&proc) == -1) {
			bool activity = false;
			short event = POLLIN;
			int pr = io_poll_fd(proc.PREAD_FD, &event, 100); // 100ms wait

			if (pr < 0) {
				if (errno == EINTR) continue;
				break;
			} else if (pr > 0) {
				if (event == POLLIN) { // possible read from process
					int nread = proc_read(&proc, bout, sizeof(bout));

					if (nread > 0) {
						// Have output from the process (call out callback)
						out(bout, nread, udata);
						activity = true;
					} else if (nread < 0) {
						proc_break(&proc);
						break;
					}
				}

				if (event & (POLLHUP | POLLERR))
					break;
			}

			event = POLLOUT;
			pr = io_poll_fd(proc.PWRITE_FD, &event, 100);

			if (pr < 0) {
				if (errno == EINTR) continue;
				break;
			} else if (pr > 0) {
				if (event == POLLOUT) { // possible write to process
					int nin = in(bin, sizeof(bin), udata);

					if (nin > 0) {
						// Have input (write to process)
						if (proc_write(&proc, bin, nin) <= 0)
							break;
						activity = true;
					} else if (nin < 0) {
						proc_break(&proc);
						break;
					}
				}

				if (event & (POLLHUP | POLLERR))
					break;
			}

			if (activity) {
				timeout_ms = timeout_s * 1000;
			} else {
				timeout_ms -= 100;
			}

			if (timeout_ms <= 0) {
				proc_break(&proc);
				break;
			}
		}

		proc_close_pipe(&proc);
	}

	return r;
}

static void split_by_space(_cstr_t str, _u32 str_size, _str_t dst_arr[], _u32 arr_size) {
	_str_t p_str = (_str_t)malloc(str_size + 1);

	if (p_str) {
		_str_t rest = NULL;
		_str_t token;
		_u32 i = 0, l = 0;

		memset(p_str, 0, str_size + 1);
		strncpy(p_str, str, str_size);

		for (token = strtok_r(p_str, " ", &rest); token != NULL; token = strtok_r(NULL, " ", &rest)) {
			l = strlen(token) + 1;
			if ((dst_arr[i] = (_str_t)malloc(l))) {
				strcpy(dst_arr[i], token);
				i++;
				if (i >= arr_size)
					break;
			} else {
				LOG_ERR("Unable to allocate memory !\n");
			}
		}

		free(p_str);
	}
}

_err_t resp_exec(_cstr_t cmd,
		int (*out)(unsigned char *buf, unsigned int sz, void *udata),
		int (*in)(unsigned char *buf, unsigned int sz, void *udata),
		void *udata) {
	_err_t r = E_FAIL;
	_str_t argv[256];
	int i = 0;

	memset(argv, 0, sizeof(argv));
	split_by_space(cmd, strlen(cmd), argv, 256);

	TRACE("http: Execute (proxy) '%s'\n", cmd);
	if ((r = resp_exec_v((_cstr_t *)argv, out, in, udata, atoi(argv_value(OPT_TIMEOUT)))) != E_OK) {
		LOG_ERR("http: Failed to execute '%s'\n", cmd);
	}

	while (argv[i]) {
		free(argv[i]);
		i++;
	}

	return r;
}

_err_t resp_exec(_cstr_t cmd, _proc_t *proc) {
	_err_t r = E_FAIL;
	_str_t argv[256];
	int i = 0;

	memset(argv, 0, sizeof(argv));
	split_by_space(cmd, strlen(cmd), argv, 256);

	signal(SIGCHLD, [](__attribute__((unused)) int sig) {});
	TRACE("http: Execute '%s'\n", cmd);
	r = proc_exec_v(proc, argv[0], argv);

	while (argv[i]) {
		free(argv[i]);
		i++;
	}

	return r;
}

