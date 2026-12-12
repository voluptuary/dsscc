#include "internal.h"

#include <windows.h>
#include <winhttp.h>

#include <stdlib.h>
#include <string.h>

static wchar_t *utf8_to_wide(const char *text) {
    int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t *wide = malloc((size_t)needed * sizeof(wchar_t));
    if (!wide) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, needed) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

static int append_bytes(uint8_t **buf, size_t *len, size_t *cap,
                        const uint8_t *chunk, size_t chunk_len) {
    if (*len + chunk_len + 1 > *cap) {
        size_t new_cap = *cap ? *cap : 65536;
        while (new_cap < *len + chunk_len + 1) new_cap *= 2;
        uint8_t *grown = realloc(*buf, new_cap);
        if (!grown) return -1;
        *buf = grown;
        *cap = new_cap;
    }
    memcpy(*buf + *len, chunk, chunk_len);
    *len += chunk_len;
    return 0;
}

static int winhttp_request(const char *method, const char *url, const char *body,
                           const char *content_type, const char *const *headers,
                           size_t header_count, uint8_t **out, size_t *out_len,
                           int *http_status) {
    *out = NULL;
    *out_len = 0;
    if (http_status) *http_status = 0;
    wchar_t *url_wide = utf8_to_wide(url);
    if (!url_wide) return -1;

    wchar_t host[512] = {0};
    wchar_t path[8192] = {0};
    URL_COMPONENTS parts;
    memset(&parts, 0, sizeof(parts));
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = (DWORD)(sizeof(host) / sizeof(host[0]) - 1);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = (DWORD)(sizeof(path) / sizeof(path[0]) - 1);
    parts.lpszExtraInfo = path + sizeof(path) / sizeof(path[0]) - 2048;
    parts.dwExtraInfoLength = 2047;
    if (!WinHttpCrackUrl(url_wide, 0, 0, &parts)) {
        free(url_wide);
        return -1;
    }
    int is_https = parts.nScheme == INTERNET_SCHEME_HTTPS;
    /* Full path = UrlPath + ExtraInfo. */
    wchar_t full_path[8192];
    full_path[0] = L'\0';
    if (parts.lpszUrlPath) {
        size_t plen = 0;
        while (parts.lpszUrlPath[plen] && plen < sizeof(full_path) / sizeof(full_path[0]) - 1) {
            full_path[plen] = parts.lpszUrlPath[plen];
            plen++;
        }
        full_path[plen] = L'\0';
    }
    if (parts.lpszExtraInfo && parts.lpszExtraInfo[0]) {
        wcscat_s(full_path, sizeof(full_path) / sizeof(full_path[0]), parts.lpszExtraInfo);
    }
    if (full_path[0] == L'\0') wcscpy_s(full_path, sizeof(full_path) / sizeof(full_path[0]), L"/");

    /* User-Agent from caller headers when present. */
    wchar_t default_ua[] = L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) DS Style Card Companion/2.0.10";
    wchar_t *ua_wide = default_ua;
    wchar_t *ua_owned = NULL;
    for (size_t i = 0; i < header_count; i += 2) {
        if (headers[i] && _stricmp(headers[i], "User-Agent") == 0 && headers[i + 1]) {
            ua_owned = utf8_to_wide(headers[i + 1]);
            if (ua_owned) ua_wide = ua_owned;
            break;
        }
    }

    HINTERNET session = WinHttpOpen(ua_wide, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    free(ua_owned);
    free(url_wide);
    if (!session) return -1;
    HINTERNET connect = WinHttpConnect(session, host, parts.nPort, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        return -1;
    }
    wchar_t *method_wide = utf8_to_wide(method);
    HINTERNET request = WinHttpOpenRequest(
        connect, method_wide, full_path, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, is_https ? WINHTTP_FLAG_SECURE : 0);
    free(method_wide);
    if (!request) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return -1;
    }
    /* Combined extra headers (excluding User-Agent, handled by WinHttpOpen). */
    {
        wchar_t combined[8192];
        combined[0] = L'\0';
        for (size_t i = 0; i + 1 < header_count + 1 && i + 1 <= header_count; i += 2) {
            if (i + 1 >= header_count + 1) break;
            if (!headers[i]) continue;
            if (_stricmp(headers[i], "User-Agent") == 0) continue;
            wchar_t *name_w = utf8_to_wide(headers[i]);
            wchar_t *value_w = utf8_to_wide(headers[i + 1] ? headers[i + 1] : "");
            if (name_w && value_w) {
                if (combined[0]) wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), L"\r\n");
                wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), name_w);
                wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), L": ");
                wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), value_w);
            }
            free(name_w);
            free(value_w);
        }
        if (content_type) {
            if (combined[0]) wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), L"\r\n");
            wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), L"Content-Type: ");
            wchar_t *ct = utf8_to_wide(content_type);
            if (ct) wcscat_s(combined, sizeof(combined) / sizeof(combined[0]), ct);
            free(ct);
        }
        BOOL added = TRUE;
        if (combined[0]) {
            added = WinHttpAddRequestHeaders(request, combined, (DWORD)-1L,
                                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }
        if (!added) {
            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connect);
            WinHttpCloseHandle(session);
            return -1;
        }
    }
    DWORD body_len = body ? (DWORD)strlen(body) : 0;
    BOOL sent = WinHttpSendRequest(request, NULL, 0, (LPVOID)body, body_len, body_len, 0);
    if (!sent || !WinHttpReceiveResponse(request, NULL)) {
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return -1;
    }
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(request,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX)) {
        if (http_status) *http_status = (int)status;
    }
    uint8_t *buffer = NULL;
    size_t len = 0, cap = 0;
    int failed = 0;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) { failed = 1; break; }
        if (available == 0) break;
        uint8_t chunk[65536];
        DWORD to_read = available < sizeof(chunk) ? available : (DWORD)sizeof(chunk);
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk, to_read, &read)) { failed = 1; break; }
        if (append_bytes(&buffer, &len, &cap, chunk, read) != 0) { failed = 1; break; }
        if (len > 26 * 1024 * 1024) { failed = 1; break; }
    }
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (failed) {
        free(buffer);
        return -1;
    }
    if (!buffer) {
        buffer = malloc(1);
        if (!buffer) return -1;
    }
    *out = buffer;
    *out_len = len;
    return 0;
}

int dsscc_winhttp_get(void *ctx, const char *url, const char *const *headers,
                      size_t header_count, uint8_t **out, size_t *out_len, int *http_status) {
    (void)ctx;
    return winhttp_request("GET", url, NULL, NULL, headers, header_count, out, out_len, http_status);
}

int dsscc_winhttp_post(void *ctx, const char *url, const char *body, const char *content_type,
                       const char *const *headers, size_t header_count,
                       uint8_t **out, size_t *out_len, int *http_status) {
    (void)ctx;
    return winhttp_request("POST", url, body, content_type, headers, header_count,
                           out, out_len, http_status);
}

void dsscc_winhttp_sleep(void *ctx, double seconds) {
    (void)ctx;
    if (seconds > 0) Sleep((DWORD)(seconds * 1000.0));
}
