/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* Tests mfd_fetch_get against an HTTP server inside the test on 127.0.0.1: no network traffic leaves the host. */

#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>

#include "obs/mfd-fetch.h"

#ifndef _WIN32
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define SD_SEND SHUT_WR
#define closesocket close
#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif
#else
#define SEND_FLAGS 0
#endif

#define BIG_SIZE (300 * 1024)

static SOCKET listener = INVALID_SOCKET;
static uint16_t port;
static os_event_t *release_hangs;
static volatile long connections;
static volatile long accepted_total;
static volatile long ok_hits;

static void send_all(SOCKET s, const char *data, size_t size)
{
	while (size) {
		int sent = (int)send(s, data, size > 65536 ? 65536 : (int)size, SEND_FLAGS);
		if (sent <= 0)
			return;
		data += sent;
		size -= (size_t)sent;
	}
}

static void send_text(SOCKET s, const char *text)
{
	send_all(s, text, strlen(text));
}

static void hang(void)
{
	for (int i = 0; i < 300 && os_event_try(release_hangs) != 0; i++)
		os_sleep_ms(100);
}

static void extract_header(const char *request, const char *prefix, char *out, size_t out_size)
{
	out[0] = '\0';
	const char *p = request;
	size_t plen = strlen(prefix);
	while ((p = strstr(p, "\r\n")) != NULL) {
		p += 2;
		if (p[0] == '\r' && p[1] == '\n')
			break;
		if (astrcmpi_n(p, prefix, plen) == 0) {
			p += plen;
			while (*p == ' ' || *p == '\t')
				p++;
			const char *end = strstr(p, "\r\n");
			size_t len = end ? (size_t)(end - p) : strlen(p);
			if (len >= out_size)
				len = out_size - 1;
			memcpy(out, p, len);
			out[len] = '\0';
			return;
		}
	}
}

static void *serve(void *param)
{
	SOCKET s = (SOCKET)(uintptr_t)param;
	char request[8192];
	size_t got = 0;
	while (got < sizeof(request) - 1) {
		int n = (int)recv(s, request + got, (int)(sizeof(request) - 1 - got), 0);
		if (n <= 0)
			break;
		got += (size_t)n;
		request[got] = '\0';
		if (strstr(request, "\r\n\r\n"))
			break;
	}
	request[got] = '\0';

	char path[1024] = "";
	sscanf(request, "GET %1023s", path);
	struct dstr reply = {0};

	if (strcmp(path, "/ok") == 0) {
		os_atomic_inc_long(&ok_hits);
		send_text(s, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello");
	} else if (strcmp(path, "/headers") == 0) {
		char accept[256];
		char agent[256];
		extract_header(request, "Accept:", accept, sizeof(accept));
		extract_header(request, "User-Agent:", agent, sizeof(agent));
		struct dstr body = {0};
		dstr_printf(&body, "%s|%s", accept, agent);
		dstr_printf(&reply, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", body.len,
			    body.array ? body.array : "");
		send_text(s, reply.array);
		dstr_free(&body);
	} else if (strcmp(path, "/redirect") == 0) {
		send_text(s,
			  "HTTP/1.1 302 Found\r\nLocation: /ok\r\nContent-Length: 5\r\nConnection: close\r\n\r\nmoved");
	} else if (strcmp(path, "/status/403") == 0) {
		send_text(s, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	} else if (strcmp(path, "/big") == 0) {
		dstr_printf(&reply, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", BIG_SIZE);
		send_text(s, reply.array);
		char *big = bmalloc(BIG_SIZE);
		memset(big, 'b', BIG_SIZE);
		send_all(s, big, BIG_SIZE);
		bfree(big);
	} else if (strcmp(path, "/big-403") == 0) {
		dstr_printf(&reply, "HTTP/1.1 403 Forbidden\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
			    BIG_SIZE);
		send_text(s, reply.array);
		char *big = bmalloc(BIG_SIZE);
		memset(big, 'b', BIG_SIZE);
		send_all(s, big, BIG_SIZE);
		bfree(big);
	} else if (strcmp(path, "/hang-headers") == 0) {
		hang();
	} else if (strcmp(path, "/hang-body") == 0) {
		send_text(s, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n0123456789");
		hang();
	} else {
		send_text(s, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
	}

	dstr_free(&reply);
	shutdown(s, SD_SEND);
	closesocket(s);
	os_atomic_dec_long(&connections);
	return NULL;
}

static void *accept_loop(void *param)
{
	SOCKET from = *(SOCKET *)param;
	for (;;) {
		SOCKET s = accept(from, NULL, NULL);
		if (s == INVALID_SOCKET)
			return NULL;
		os_atomic_inc_long(&connections);
		os_atomic_inc_long(&accepted_total);
		pthread_t thread;
		if (pthread_create(&thread, NULL, serve, (void *)(uintptr_t)s) == 0)
			pthread_detach(thread);
		else
			os_atomic_dec_long(&connections);
	}
}

static uint16_t bound_port(SOCKET s)
{
	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	getsockname(s, (struct sockaddr *)&address, &length);
	return ntohs(address.sin_port);
}

static SOCKET listen_on_loopback(uint16_t *bound)
{
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	struct sockaddr_in address = {0};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	assert(bind(s, (struct sockaddr *)&address, sizeof(address)) == 0);
	assert(listen(s, 16) == 0);
	*bound = bound_port(s);
	return s;
}

static pthread_t start_server(void)
{
#ifdef _WIN32
	WSADATA wsa;
	assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
	listener = listen_on_loopback(&port);
	assert(os_event_init(&release_hangs, OS_EVENT_TYPE_MANUAL) == 0);
	pthread_t thread;
	assert(pthread_create(&thread, NULL, accept_loop, &listener) == 0);
	return thread;
}

static void stop_server(pthread_t thread)
{
	os_event_signal(release_hangs);
#ifndef _WIN32
	shutdown(listener, SHUT_RDWR);
#endif
	closesocket(listener);
	pthread_join(thread, NULL);
	for (int i = 0; i < 200 && os_atomic_load_long(&connections); i++)
		os_sleep_ms(25);
	assert(os_atomic_load_long(&connections) == 0);
	os_event_destroy(release_hangs);
#ifdef _WIN32
	WSACleanup();
#endif
}

static char *get_environment(const char *name)
{
#ifdef _WIN32
	DWORD n = GetEnvironmentVariableA(name, NULL, 0);
	if (!n)
		return NULL;
	char *val = malloc(n);
	assert(val != NULL);
	GetEnvironmentVariableA(name, val, n);
	return val;
#else
	const char *v = getenv(name);
	return v ? strdup(v) : NULL;
#endif
}

static void set_environment(const char *name, const char *value)
{
#ifdef _WIN32
	SetEnvironmentVariableA(name, value);
#else
	if (value)
		setenv(name, value, 1);
	else
		unsetenv(name);
#endif
}

static void make_url(char *buf, size_t size, const char *path)
{
	snprintf(buf, size, "http://127.0.0.1:%u%s", (unsigned)port, path);
}

static struct mfd_fetch_request default_req(const char *url)
{
	struct mfd_fetch_request req = {0};
	req.url = url;
	req.user_agent = "midi-fadester/test";
	req.accept = "application/vnd.github+json";
	req.connect_ms = 5000;
	req.total_ms = 5000;
	req.max_bytes = 256 * 1024;
	return req;
}

struct stopper {
	struct mfd_fetch_stop *stop;
	uint32_t delay_ms;
	uint64_t set_at_ns;
};

static void *set_later(void *param)
{
	struct stopper *st = (struct stopper *)param;
	os_sleep_ms(st->delay_ms);
	st->set_at_ns = os_gettime_ns();
	mfd_fetch_stop_set(st->stop);
	return NULL;
}

static double seconds_since(uint64_t start)
{
	return (double)(os_gettime_ns() - start) / 1e9;
}

int main(void)
{
	const char *proxies[] = {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY",
				 "all_proxy",  "ALL_PROXY",  "no_proxy",    "NO_PROXY"};
	char *kept[sizeof(proxies) / sizeof(proxies[0])];
	for (size_t i = 0; i < sizeof(proxies) / sizeof(proxies[0]); i++) {
		kept[i] = get_environment(proxies[i]);
		set_environment(proxies[i], NULL);
	}
#ifndef _WIN32
	signal(SIGPIPE, SIG_IGN);
#endif
	long allocations = bnum_allocs();
	pthread_t server = start_server();

	char url[128];
	char *body = NULL;
	size_t size = 0;
	long status = 0;

	/* 1. /ok */
	make_url(url, sizeof(url), "/ok");
	struct mfd_fetch_request req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_OK);
	assert(status == 200 && size == 5 && body != NULL && strcmp(body, "hello") == 0 && body[5] == '\0');
	bfree(body);

	/* 2. /headers */
	make_url(url, sizeof(url), "/headers");
	req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_OK);
	assert(status == 200 && body != NULL && strcmp(body, "application/vnd.github+json|midi-fadester/test") == 0);
	bfree(body);

	/* 3. /redirect refused (not followed) */
	long hits_before = os_atomic_load_long(&ok_hits);
	make_url(url, sizeof(url), "/redirect");
	req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_HTTP_STATUS);
	assert(status == 302 && body == NULL && size == 0);
	assert(os_atomic_load_long(&ok_hits) == hits_before);

	/* 4. /status/403 and /big-403 */
	make_url(url, sizeof(url), "/status/403");
	req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_HTTP_STATUS);
	assert(status == 403 && body == NULL);

	make_url(url, sizeof(url), "/big-403");
	req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_HTTP_STATUS);
	assert(status == 403 && body == NULL);

	/* 5. /big over 256 KiB, then within 300 KiB */
	make_url(url, sizeof(url), "/big");
	req = default_req(url);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_TOO_LARGE);
	assert(status == 200 && body == NULL);

	req.max_bytes = BIG_SIZE;
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_OK);
	assert(status == 200 && size == BIG_SIZE && body != NULL && body[0] == 'b' && body[BIG_SIZE - 1] == 'b' &&
	       body[BIG_SIZE] == '\0');
	bfree(body);

	/* 6. Stop during /hang-headers */
	make_url(url, sizeof(url), "/hang-headers");
	req = default_req(url);
	req.total_ms = 20000;
	struct stopper st = {mfd_fetch_stop_create(), 300, 0};
	assert(st.stop != NULL);
	req.stop = st.stop;
	pthread_t th;
	assert(pthread_create(&th, NULL, set_later, &st) == 0);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_CANCELLED);
	uint64_t done_ns = os_gettime_ns();
	pthread_join(th, NULL);
	assert(status == 0 && body == NULL);
	assert(done_ns >= st.set_at_ns && (done_ns - st.set_at_ns) < 1000000000ULL);
	mfd_fetch_stop_destroy(st.stop);

	/* 7. Timeout during /hang-headers */
	req = default_req(url);
	req.total_ms = 1500;
	uint64_t t0 = os_gettime_ns();
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_TIMEOUT);
	double elapsed = seconds_since(t0);
	assert(status == 0 && body == NULL && elapsed >= 1.4 && elapsed < 8.0);

	/* 8. Stop already set before call: zero new connections */
	make_url(url, sizeof(url), "/ok");
	struct mfd_fetch_stop *pre_stop = mfd_fetch_stop_create();
	mfd_fetch_stop_set(pre_stop);
	req = default_req(url);
	req.stop = pre_stop;
	long accepted_before = os_atomic_load_long(&accepted_total);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_CANCELLED);
	assert(body == NULL && status == 0 && os_atomic_load_long(&accepted_total) == accepted_before);
	mfd_fetch_stop_destroy(pre_stop);

	/* 9. ftp:// refused */
	req = default_req("ftp://127.0.0.1/x");
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_REFUSED);
	assert(status == 0 && body == NULL);

	/* 10. mfd_fetch_result_name non-empty for every result */
	enum mfd_fetch_result all_res[] = {
		MFD_FETCH_OK,        MFD_FETCH_CANCELLED, MFD_FETCH_TIMEOUT,       MFD_FETCH_HTTP_STATUS,
		MFD_FETCH_TOO_LARGE, MFD_FETCH_REFUSED,   MFD_FETCH_NETWORK_ERROR,
	};
	for (size_t i = 0; i < sizeof(all_res) / sizeof(all_res[0]); i++) {
		const char *name = mfd_fetch_result_name(all_res[i]);
		assert(name != NULL && name[0] != '\0');
	}
	assert(strcmp(mfd_fetch_result_name((enum mfd_fetch_result)999), "unknown") == 0);

	/* 11. Argument rules: REFUSED, outputs reset, no new connection */
	accepted_before = os_atomic_load_long(&accepted_total);
	make_url(url, sizeof(url), "/ok");
	struct mfd_fetch_request bad_reqs[7];
	for (int i = 0; i < 7; i++)
		bad_reqs[i] = default_req(url);
	bad_reqs[0].url = NULL;
	bad_reqs[1].url = "";
	bad_reqs[2].accept = NULL;
	bad_reqs[3].user_agent = NULL;
	bad_reqs[4].connect_ms = 0;
	bad_reqs[5].total_ms = 0;
	bad_reqs[6].max_bytes = 0;
	for (int i = 0; i < 7; i++) {
		body = (char *)0x1;
		size = 42;
		status = 200;
		assert(mfd_fetch_get(&bad_reqs[i], &body, &size, &status) == MFD_FETCH_REFUSED);
		assert(body == NULL && size == 0 && status == 0);
	}
	body = (char *)0x1;
	size = 42;
	status = 200;
	assert(mfd_fetch_get(NULL, &body, &size, &status) == MFD_FETCH_REFUSED);
	assert(body == NULL && size == 0 && status == 0);
	assert(os_atomic_load_long(&accepted_total) == accepted_before);

	/* 12. Stop during /hang-body: CANCELLED with status 200 */
	make_url(url, sizeof(url), "/hang-body");
	req = default_req(url);
	req.total_ms = 20000;
	st.stop = mfd_fetch_stop_create();
	st.delay_ms = 300;
	st.set_at_ns = 0;
	req.stop = st.stop;
	assert(pthread_create(&th, NULL, set_later, &st) == 0);
	assert(mfd_fetch_get(&req, &body, &size, &status) == MFD_FETCH_CANCELLED);
	pthread_join(th, NULL);
	assert(status == 200 && body == NULL && size == 0);
	mfd_fetch_stop_destroy(st.stop);

	stop_server(server);
	assert(bnum_allocs() == allocations);

	for (size_t i = 0; i < sizeof(proxies) / sizeof(proxies[0]); i++) {
		if (kept[i])
			set_environment(proxies[i], kept[i]);
		free(kept[i]);
	}
	printf("test-fetch: all passed\n");
	return 0;
}
