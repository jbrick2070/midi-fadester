/*
 * Midi Fadester
 * Copyright (C) 2026 Jeffrey A. Brick
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* Windows WinHTTP backend for mfd-fetch.h. Runs asynchronously so cancellation never closes a handle from another
 * thread: the calling thread issues one step at a time and waits on completion, the stop event or the deadline. */

#include "obs/mfd-fetch.h"

#include <string.h>

#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <windows.h>
#include <winhttp.h>

#define MFD_FETCH_CHUNK (16 * 1024)

struct mfd_fetch_stop {
	HANDLE event;
};

struct mfd_fetch_stop *mfd_fetch_stop_create(void)
{
	HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!ev)
		return NULL;
	struct mfd_fetch_stop *stop = bzalloc(sizeof(*stop));
	stop->event = ev;
	return stop;
}

void mfd_fetch_stop_set(struct mfd_fetch_stop *stop)
{
	if (stop && stop->event)
		SetEvent(stop->event);
}

bool mfd_fetch_stop_is_set(const struct mfd_fetch_stop *stop)
{
	return stop && stop->event && WaitForSingleObject(stop->event, 0) == WAIT_OBJECT_0;
}

void mfd_fetch_stop_destroy(struct mfd_fetch_stop *stop)
{
	if (!stop)
		return;
	if (stop->event)
		CloseHandle(stop->event);
	bfree(stop);
}

struct mfd_fetch {
	HINTERNET session;
	HINTERNET connect;
	HINTERNET request;
	HANDLE completed;
	HANDLE all_closed;
	volatile LONG open_handles;
	bool tracked;
	DWORD done_status;
	DWORD done_bytes;
	DWORD done_error;
	HANDLE stop_event;
	uint64_t deadline_ns;
	char buffer[MFD_FETCH_CHUNK];
};

static void CALLBACK on_fetch_status(HINTERNET handle, DWORD_PTR context, DWORD status, LPVOID info, DWORD length)
{
	(void)handle;
	struct mfd_fetch *fetch = (struct mfd_fetch *)context;
	if (!fetch)
		return;

	switch (status) {
	case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: {
		HANDLE all_closed = fetch->all_closed;
		if (InterlockedDecrement(&fetch->open_handles) == 0)
			SetEvent(all_closed);
		break;
	}
	case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
	case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
		fetch->done_status = status;
		fetch->done_bytes = 0;
		fetch->done_error = 0;
		SetEvent(fetch->completed);
		break;
	case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
		fetch->done_status = status;
		fetch->done_bytes = length;
		fetch->done_error = 0;
		SetEvent(fetch->completed);
		break;
	case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
		const WINHTTP_ASYNC_RESULT *res = (const WINHTTP_ASYNC_RESULT *)info;
		fetch->done_status = status;
		fetch->done_bytes = 0;
		fetch->done_error = res ? res->dwError : ERROR_WINHTTP_INTERNAL_ERROR;
		SetEvent(fetch->completed);
		break;
	}
	default:
		break;
	}
}

static enum mfd_fetch_result map_winhttp_error(DWORD error)
{
	if (error == ERROR_WINHTTP_TIMEOUT)
		return MFD_FETCH_TIMEOUT;
	if (error == ERROR_WINHTTP_OPERATION_CANCELLED)
		return MFD_FETCH_CANCELLED;
	return MFD_FETCH_NETWORK_ERROR;
}

static enum mfd_fetch_result await_callback(struct mfd_fetch *fetch, DWORD expected)
{
	HANDLE handles[2] = {fetch->completed, fetch->stop_event};
	DWORD count = fetch->stop_event ? 2 : 1;
	if (fetch->stop_event && WaitForSingleObject(fetch->stop_event, 0) == WAIT_OBJECT_0)
		return MFD_FETCH_CANCELLED;
	uint64_t now = os_gettime_ns();
	if (now >= fetch->deadline_ns)
		return MFD_FETCH_TIMEOUT;
	DWORD ms = (DWORD)((fetch->deadline_ns - now + 999999ULL) / 1000000ULL);

	DWORD signaled = WaitForMultipleObjects(count, handles, FALSE, ms);
	if (signaled == WAIT_OBJECT_0 + 1)
		return MFD_FETCH_CANCELLED;
	if (signaled != WAIT_OBJECT_0)
		return MFD_FETCH_TIMEOUT;
	if (fetch->done_status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
		return map_winhttp_error(fetch->done_error);
	if (fetch->done_status != expected)
		return MFD_FETCH_NETWORK_ERROR;
	return MFD_FETCH_OK;
}

static wchar_t *to_wide(const char *text)
{
	wchar_t *wide = NULL;
	os_utf8_to_wcs_ptr(text, 0, &wide);
	return wide;
}

static bool track_handle(struct mfd_fetch *fetch, HINTERNET handle)
{
	DWORD_PTR context = (DWORD_PTR)fetch;
	if (WinHttpSetOption(handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))) {
		InterlockedIncrement(&fetch->open_handles);
		fetch->tracked = true;
		return true;
	}
	DWORD error = GetLastError();
	DWORD_PTR inherited = 0;
	DWORD size = sizeof(inherited);
	if (WinHttpQueryOption(handle, WINHTTP_OPTION_CONTEXT_VALUE, &inherited, &size) && inherited == context) {
		InterlockedIncrement(&fetch->open_handles);
		fetch->tracked = true;
	}
	SetLastError(error);
	return false;
}

static void close_fetch(struct mfd_fetch *fetch)
{
	if (!fetch)
		return;
	if (fetch->request)
		WinHttpCloseHandle(fetch->request);
	if (fetch->connect)
		WinHttpCloseHandle(fetch->connect);
	if (fetch->session)
		WinHttpCloseHandle(fetch->session);
	if (fetch->tracked)
		WaitForSingleObject(fetch->all_closed, INFINITE);
	if (fetch->completed)
		CloseHandle(fetch->completed);
	if (fetch->all_closed)
		CloseHandle(fetch->all_closed);
	bfree(fetch);
}

enum mfd_fetch_result mfd_fetch_get(const struct mfd_fetch_request *req, char **body, size_t *size, long *http_status)
{
	if (body)
		*body = NULL;
	if (size)
		*size = 0;
	if (http_status)
		*http_status = 0;

	if (!req || !body || !size || !http_status || !req->url || !req->url[0] || !req->user_agent ||
	    !req->user_agent[0] || !req->accept || !req->accept[0] || req->connect_ms == 0 || req->total_ms == 0 ||
	    req->max_bytes == 0)
		return MFD_FETCH_REFUSED;

	if (astrcmpi_n(req->url, "http://", 7) != 0 && astrcmpi_n(req->url, "https://", 8) != 0)
		return MFD_FETCH_REFUSED;

	if (mfd_fetch_stop_is_set(req->stop))
		return MFD_FETCH_CANCELLED;

	wchar_t *wide_url = to_wide(req->url);
	if (!wide_url)
		return MFD_FETCH_REFUSED;

	URL_COMPONENTS parts = {0};
	parts.dwStructSize = sizeof(parts);
	parts.dwSchemeLength = (DWORD)-1;
	parts.dwHostNameLength = (DWORD)-1;
	parts.dwUrlPathLength = (DWORD)-1;
	parts.dwExtraInfoLength = (DWORD)-1;
	if (!WinHttpCrackUrl(wide_url, 0, 0, &parts) || !parts.dwHostNameLength ||
	    (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) {
		bfree(wide_url);
		return MFD_FETCH_REFUSED;
	}

	wchar_t *host = bzalloc(((size_t)parts.dwHostNameLength + 1) * sizeof(wchar_t));
	memcpy(host, parts.lpszHostName, (size_t)parts.dwHostNameLength * sizeof(wchar_t));

	size_t object_len = (size_t)parts.dwUrlPathLength + (size_t)parts.dwExtraInfoLength;
	wchar_t *object = bzalloc((object_len + 2) * sizeof(wchar_t));
	if (parts.dwUrlPathLength)
		memcpy(object, parts.lpszUrlPath, (size_t)parts.dwUrlPathLength * sizeof(wchar_t));
	else
		object[0] = L'/';
	if (parts.dwExtraInfoLength) {
		size_t extra = 0;
		while (extra < parts.dwExtraInfoLength && parts.lpszExtraInfo[extra] != L'#')
			extra++;
		memcpy(object + wcslen(object), parts.lpszExtraInfo, extra * sizeof(wchar_t));
	}
	bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
	INTERNET_PORT port = parts.nPort;
	bfree(wide_url);

	struct mfd_fetch *fetch = bzalloc(sizeof(*fetch));
	fetch->completed = CreateEventW(NULL, FALSE, FALSE, NULL);
	fetch->all_closed = CreateEventW(NULL, TRUE, FALSE, NULL);
	fetch->stop_event = req->stop ? req->stop->event : NULL;
	fetch->deadline_ns = os_gettime_ns() + (uint64_t)req->total_ms * 1000000ULL;

	enum mfd_fetch_result result = MFD_FETCH_NETWORK_ERROR;
	wchar_t *agent = NULL;
	wchar_t *accept_hdr = NULL;
	struct dstr data = {0};

	if (!fetch->completed || !fetch->all_closed)
		goto done;

	agent = to_wide(req->user_agent);
	if (!agent)
		goto done;

	fetch->session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
				     WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
	DWORD flags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES;
	if (!fetch->session ||
	    WinHttpSetStatusCallback(fetch->session, on_fetch_status, flags, 0) == WINHTTP_INVALID_STATUS_CALLBACK ||
	    !track_handle(fetch, fetch->session)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}

	if (!WinHttpSetTimeouts(fetch->session, (int)req->connect_ms, (int)req->connect_ms, (int)req->total_ms,
				(int)req->total_ms)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}

	fetch->connect = WinHttpConnect(fetch->session, host, port, 0);
	if (!fetch->connect || !track_handle(fetch, fetch->connect)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}

	fetch->request = WinHttpOpenRequest(fetch->connect, L"GET", object, NULL, WINHTTP_NO_REFERER,
					    WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
	if (!fetch->request || !track_handle(fetch, fetch->request)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}

	DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
	if (!WinHttpSetOption(fetch->request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}

	struct dstr hdr = {0};
	dstr_printf(&hdr, "Accept: %s\r\n", req->accept);
	accept_hdr = to_wide(hdr.array);
	dstr_free(&hdr);
	if (!accept_hdr)
		goto done;

	if (!WinHttpSendRequest(fetch->request, accept_hdr, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0,
				(DWORD_PTR)fetch)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}
	result = await_callback(fetch, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
	if (result != MFD_FETCH_OK)
		goto done;

	if (!WinHttpReceiveResponse(fetch->request, NULL)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}
	result = await_callback(fetch, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
	if (result != MFD_FETCH_OK)
		goto done;

	DWORD status = 0;
	DWORD status_bytes = sizeof(status);
	if (!WinHttpQueryHeaders(fetch->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				 WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_bytes, WINHTTP_NO_HEADER_INDEX)) {
		result = map_winhttp_error(GetLastError());
		goto done;
	}
	*http_status = (long)status;
	if (status < 200 || status > 299) {
		result = MFD_FETCH_HTTP_STATUS;
		goto done;
	}

	for (;;) {
		size_t room = req->max_bytes + 1 - data.len;
		if (!room) {
			result = MFD_FETCH_TOO_LARGE;
			break;
		}
		DWORD chunk = (DWORD)(room < sizeof(fetch->buffer) ? room : sizeof(fetch->buffer));
		if (!WinHttpReadData(fetch->request, fetch->buffer, chunk, NULL)) {
			result = map_winhttp_error(GetLastError());
			break;
		}
		result = await_callback(fetch, WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
		if (result != MFD_FETCH_OK)
			break;
		if (fetch->done_bytes == 0)
			break;
		dstr_ensure_capacity(&data, data.len + fetch->done_bytes + 1);
		memcpy(data.array + data.len, fetch->buffer, fetch->done_bytes);
		data.len += fetch->done_bytes;
		data.array[data.len] = '\0';
		if (data.len > req->max_bytes) {
			result = MFD_FETCH_TOO_LARGE;
			break;
		}
	}

done:
	if (result == MFD_FETCH_OK) {
		if (!data.array)
			data.array = bzalloc(1);
		*body = data.array;
		*size = data.len;
	} else {
		dstr_free(&data);
	}
	bfree(accept_hdr);
	bfree(agent);
	bfree(host);
	bfree(object);
	close_fetch(fetch);
	return result;
}
