/* DS Style Card Companion — native Win32 GUI. */
#include <windows.h>
#include <commctrl.h>
#include <direct.h>
#include <shobjidl.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "internal.h"
#include "fs_walk.h"
#include "dsscc/bmp.h"
#include "dsscc/goomba.h"
#include "dsscc/hash.h"
#include "dsscc/image_ops.h"
#include "dsscc/json.h"
#include "dsscc/local_pack.h"
#include "dsscc/matching.h"
#include "dsscc/providers.h"
#include "dsscc/sd_scan.h"

#pragma comment(lib, "comctl32.lib")

#define WM_APP_SEARCH_DONE (WM_APP + 101)
#define WM_APP_PROGRESS    (WM_APP + 102)
#define WM_APP_BUILD_DONE  (WM_APP + 103)
#define WM_APP_SCAN_DONE   (WM_APP + 104)
#define WM_APP_PROMPT      (WM_APP + 105)
#define WM_APP_STATUS      (WM_APP + 106)
#define WM_APP_ESV_DONE    (WM_APP + 107)

enum {
    IDC_TAB = 100,
    IDC_STATUS = 101,
    IDC_PROGRESS = 102,
    /* Search */
    IDC_S_PROVIDER = 200, IDC_S_SYSTEM, IDC_S_SOURCE, IDC_S_QUERY, IDC_S_SEARCH,
    IDC_S_SIZE, IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY, IDC_S_PREVIEW,
    IDC_S_RESULTS, IDC_S_LOCAL, IDC_S_ADD_CUSTOM, IDC_S_ADD_EXCEPTION,
    IDC_S_LOCALPACK_LABEL, IDC_S_LOCALPACK_BROWSE_2,
    /* GBA Pack */
    IDC_B_PROVIDER, IDC_B_SOURCE, IDC_B_REGION_USA, IDC_B_REGION_EU,
    IDC_B_REGION_JP, IDC_B_REGION_OTHER, IDC_B_EXC_ONLY, IDC_B_SIZE,
    IDC_B_BUILD, IDC_B_CANCEL,
    /* Custom Pack */
    IDC_C_LIST, IDC_C_NAME, IDC_C_SIZE, IDC_C_ADD_NAME, IDC_C_REMOVE,
    IDC_C_LAYOUT, IDC_C_SYSTEM_FILTER, IDC_C_BUILD,
    IDC_C_SCAN_SOURCE, IDC_C_SCAN_80, IDC_C_SCAN_120, IDC_C_SCAN_GBA,
    IDC_C_SCAN_HASH, IDC_C_SCAN_AUTO, IDC_C_SCAN, IDC_C_SCAN_CANCEL,
    IDC_C_LOCALPACK,
    /* Exceptions */
    IDC_X_LIST, IDC_X_NOTE,
    /* ESV */
    IDC_E_FOLDER, IDC_E_BROWSE, IDC_E_LIST, IDC_E_STATUS,
    IDC_E_TO_SAV, IDC_E_TO_ESV, IDC_E_REFRESH,
    /* Image Converter */
    IDC_I_IMPORT, IDC_I_SOURCE, IDC_I_SIZE, IDC_I_ZOOM, IDC_I_MOVEX,
    IDC_I_MOVEY, IDC_I_PREVIEW, IDC_I_EXPORT, IDC_I_INFO, IDC_I_RESET,
    /* Settings */
    IDC_SET_TGDB, IDC_SET_SS_ID, IDC_SET_SS_PASS, IDC_SET_SS_USER,
    IDC_SET_SS_USERPASS, IDC_SET_IGDB_ID, IDC_SET_IGDB_SECRET, IDC_SET_IGDB_TOKEN,
    IDC_SET_LOCALPACK, IDC_SET_LOCALPACK_BROWSE, IDC_SET_LOCAL_PRIORITY,
    IDC_SET_SAVE, IDC_SET_TEST_TGDB, IDC_SET_TEST_SS, IDC_SET_TEST_IGDB,
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} StrBuf;

static int sb_putc(StrBuf *sb, char c) {
    if (sb->len + 1 >= sb->cap) {
        size_t new_cap = sb->cap ? sb->cap * 2 : 128;
        char *grown = realloc(sb->buf, new_cap);
        if (!grown) return -1;
        sb->buf = grown;
        sb->cap = new_cap;
    }
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = '\0';
    return 0;
}

static int sb_puts(StrBuf *sb, const char *s) {
    for (; *s; s++) {
        if (sb_putc(sb, *s) != 0) return -1;
    }
    return 0;
}

static void sb_free(StrBuf *sb) {
    free(sb->buf);
    sb->buf = NULL;
    sb->len = sb->cap = 0;
}

static wchar_t *utf8_to_wide(const char *text) {
    int needed = MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t *wide = malloc((size_t)needed * sizeof(wchar_t));
    if (!wide) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, wide, needed);
    return wide;
}

static char *wide_to_utf8(const wchar_t *text) {
    int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (needed <= 0) return NULL;
    char *out = malloc((size_t)needed);
    if (!out) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, needed, NULL, NULL);
    return out;
}

static void set_text(HWND hwnd, const char *utf8) {
    wchar_t *wide = utf8_to_wide(utf8 ? utf8 : "");
    if (wide) {
        SetWindowTextW(hwnd, wide);
        free(wide);
    }
}

static char *get_text(HWND hwnd) {
    int len = GetWindowTextLengthW(hwnd);
    wchar_t *wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!wide) return xstrdup("");
    GetWindowTextW(hwnd, wide, len + 1);
    char *utf8 = wide_to_utf8(wide);
    free(wide);
    return utf8 ? utf8 : xstrdup("");
}

static HWND make_control(const wchar_t *cls, const wchar_t *text, DWORD style,
                         int x, int y, int w, int h, HWND parent, int id) {
    HWND hwnd = CreateWindowExW(0, cls, text, style, x, y, w, h, parent,
                                (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    return hwnd;
}

static HWND make_label(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    wchar_t *wide = utf8_to_wide(utf8);
    HWND hwnd = make_control(L"STATIC", wide ? wide : L"", WS_CHILD | WS_VISIBLE,
                             x, y, w, h, parent, id);
    free(wide);
    return hwnd;
}

static HWND make_button(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    wchar_t *wide = utf8_to_wide(utf8);
    HWND hwnd = make_control(L"BUTTON", wide ? wide : L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             x, y, w, h, parent, id);
    free(wide);
    return hwnd;
}

static HWND make_combo(int x, int y, int w, HWND parent, int id) {
    return make_control(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                        x, y, w, 200, parent, id);
}

static void combo_add(HWND combo, const char *utf8) {
    wchar_t *wide = utf8_to_wide(utf8);
    if (wide) {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)wide);
        free(wide);
    }
}

static char *combo_text(HWND combo) {
    LRESULT sel = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR) return xstrdup("");
    int len = (int)SendMessageW(combo, CB_GETLBTEXTLEN, (WPARAM)sel, 0);
    wchar_t *wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!wide) return xstrdup("");
    SendMessageW(combo, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)wide);
    char *utf8 = wide_to_utf8(wide);
    free(wide);
    return utf8 ? utf8 : xstrdup("");
}

static void combo_set_text(HWND combo, const char *utf8) {
    wchar_t *wide = utf8_to_wide(utf8);
    if (!wide) return;
    LRESULT idx = SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)wide);
    if (idx != CB_ERR) SendMessageW(combo, CB_SETCURSEL, (WPARAM)idx, 0);
    free(wide);
}

static int mkdir_one(const char *path) {
    return _mkdir(path);
}

static void mkdirs_for(const char *path) {
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';
            mkdir_one(buf);
            *p = '/';
        }
    }
    mkdir_one(buf);
}

static int write_bytes_atomic_file(const char *path, const uint8_t *data, size_t len) {
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    char *bslash = strrchr(parent, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        *slash = '\0';
        mkdirs_for(parent);
    }
    char temp_path[1024];
    static unsigned long counter = 0;
    snprintf(temp_path, sizeof(temp_path), "%s.tmp%ld.%lu", path,
             (long)time(NULL), counter++);
    FILE *file = fopen(temp_path, "wb");
    if (!file) return -1;
    int ok = len == 0 || fwrite(data, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    if (!ok) { remove(temp_path); return -1; }
    /* CRT rename may refuse to replace an existing file on Windows. */
    if (!MoveFileExA(temp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(temp_path);
        return -1;
    }
    return 0;
}

static int form_encode_append(char **buf, size_t *len, size_t *cap, const char *value) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; p++) {
        unsigned char c = *p;
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
        char tmp[4];
        const char *chunk = tmp;
        size_t chunk_len;
        if (unreserved) { tmp[0] = (char)c; tmp[1] = '\0'; chunk_len = 1; }
        else if (c == ' ') { tmp[0] = '+'; tmp[1] = '\0'; chunk_len = 1; }
        else {
            tmp[0] = '%'; tmp[1] = hex[c >> 4]; tmp[2] = hex[c & 0xF]; tmp[3] = '\0';
            chunk_len = 3;
        }
        for (size_t i = 0; i < chunk_len; i++) {
            if (*len + 1 >= *cap) {
                size_t nc = *cap ? *cap * 2 : 128;
                char *grown = realloc(*buf, nc);
                if (!grown) return -1;
                *buf = grown; *cap = nc;
            }
            (*buf)[(*len)++] = chunk[i];
        }
    }
    if (*len + 1 >= *cap) {
        char *grown = realloc(*buf, *cap + 16);
        if (!grown) return -1;
        *buf = grown;
        *cap += 16;
    }
    (*buf)[*len] = '\0';
    return 0;
}

/* ------------------------------------------------------------------ */
/* App state                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    char *rom_path;
    char *title;
    char *old_code;
    char *new_code;
    char *image_path;
    char *size;
    char *system;
    char *relative;
    char *crop_json;
} CustomEntry;

typedef struct {
    char *title;
    char *size;
    char *provider;
    char *label;
    char *source;
    char *local_path;
    char *crop_json;
} ExceptionEntry;

typedef struct {
    HWND main;
    HWND tabs;
    HWND panes[7];
    HWND status;
    HWND progress;

    char *exe_dir;
    char *cache_dir;
    char *config_path;
    DssccJson *settings_root;

    DssccProviders providers;
    int providers_ready;

    /* Credentials (owned strings; providers points at these). */
    char *cred_tgdb;
    char *cred_ss_id;
    char *cred_ss_pass;
    char *cred_ss_user;
    char *cred_ss_pass2;
    char *cred_igdb_id;
    char *cred_igdb_secret;
    char *cred_igdb_token;

    char *local_pack_path;
    char *local_pack_loaded_root;
    DssccLocalPack *local_pack;

    int region_selected[4]; /* USA Europe Japan Other */

    /* Search */
    DssccProviderResults search_results;
    DssccPixels search_source;
    int search_has_source;
    int search_generation;

    /* Custom pack */
    CustomEntry *customs;
    size_t customs_len, customs_cap;
    int scan_cancel_flag;
    HANDLE scan_thread;
    HANDLE build_thread;
    int build_cancel;

    /* Exceptions */
    ExceptionEntry *exceptions;
    size_t exceptions_len, exceptions_cap;

    /* GBA library (borrowed strings owned here) */
    char **gba_titles;
    char **gba_codes;
    size_t gba_len;

    /* Converter */
    DssccPixels converter_source;
    int converter_has_source;
    char *converter_path;

    /* ESV conversion */
    int esv_running;

    /* Scan prompt synchronization */
    HANDLE prompt_event;
    int prompt_answer;
    char *prompt_system;
    char *prompt_art;
    char *prompt_error;
} App;

static App g_app;

/* Region callbacks over the app's selected buckets. */
static int app_region_allowed(void *ctx, const char *title) {
    App *app = (App *)ctx;
    DssccStrSet regions;
    dsscc_strset_init(&regions);
    dsscc_title_regions(title, &regions);
    static const char *const names[] = {"USA", "Europe", "Japan", "Other"};
    int allowed = 0;
    int any_selected = app->region_selected[0] || app->region_selected[1] ||
                       app->region_selected[2] || app->region_selected[3];
    if (!any_selected) allowed = 1;
    for (int i = 0; i < 4 && !allowed; i++) {
        if (app->region_selected[i] && dsscc_strset_contains(&regions, names[i])) allowed = 1;
    }
    /* Untouched default (no checkbox state read yet) allows everything. */
    if (!app->region_selected[0] && !app->region_selected[1] &&
        !app->region_selected[2] && !app->region_selected[3]) {
        allowed = 1;
    }
    dsscc_strset_free(&regions);
    return allowed;
}

static int app_region_priority(void *ctx, const char *title) {
    App *app = (App *)ctx;
    (void)app;
    DssccStrSet regions;
    dsscc_strset_init(&regions);
    dsscc_title_regions(title, &regions);
    static const char *const names[] = {"USA", "Europe", "Japan", "Other"};
    int priority = 99;
    for (int i = 0; i < 4; i++) {
        if (dsscc_strset_contains(&regions, names[i])) { priority = i; break; }
    }
    dsscc_strset_free(&regions);
    return priority;
}

static char *gui_igdb_refresh_token(void *ctx) {
    App *app = (App *)ctx;
    char *body = NULL;
    size_t len = 0, cap = 0;
    form_encode_append(&body, &len, &cap, "");
    /* Rebuild body properly: client_id=..&client_secret=..&grant_type=.. */
    free(body);
    body = NULL; len = 0; cap = 0;
    const char *parts[][2] = {
        {"client_id", app->cred_igdb_id},
        {"client_secret", app->cred_igdb_secret},
        {"grant_type", "client_credentials"},
    };
    for (size_t i = 0; i < 3; i++) {
        if (i) {
            if (len + 1 >= cap) { body = realloc(body, cap + 64); cap += 64; }
            body[len++] = '&'; body[len] = '\0';
        }
        /* key is a known-safe literal */
        size_t kl = strlen(parts[i][0]);
        while (len + kl + 1 >= cap) { cap = cap ? cap * 2 : 128; body = realloc(body, cap); }
        memcpy(body + len, parts[i][0], kl);
        len += kl; body[len] = '\0';
        if (len + 1 >= cap) { cap += 32; body = realloc(body, cap); }
        body[len++] = '=';
        form_encode_append(&body, &len, &cap, parts[i][1] ? parts[i][1] : "");
    }
    uint8_t *out = NULL;
    size_t out_len = 0;
    int status = 0;
    const char *headers[] = {"User-Agent", "DS Style Card Companion/2.0.10"};
    int rc = dsscc_winhttp_post(NULL, "https://id.twitch.tv/oauth2/token", body,
                                "application/x-www-form-urlencoded", headers, 1,
                                &out, &out_len, &status);
    free(body);
    if (rc != 0 || status >= 400) { free(out); return NULL; }
    DssccJson *root = NULL;
    char *token = NULL;
    if (dsscc_json_parse((const char *)out, out_len, &root, NULL, 0) == 0 && root) {
        const char *tok = dsscc_json_string(dsscc_json_get(root, "access_token"));
        if (tok) token = xstrdup(tok);
    }
    dsscc_json_free(root);
    free(out);
    return token;
}

static void providers_sync_credentials(void) {
    g_app.providers.credentials.tgdb_key = g_app.cred_tgdb;
    g_app.providers.credentials.ss_dev_id = g_app.cred_ss_id;
    g_app.providers.credentials.ss_dev_pass = g_app.cred_ss_pass;
    g_app.providers.credentials.ss_user = g_app.cred_ss_user;
    g_app.providers.credentials.ss_pass = g_app.cred_ss_pass2;
    g_app.providers.credentials.igdb_client_id = g_app.cred_igdb_id;
    g_app.providers.credentials.igdb_secret = g_app.cred_igdb_secret;
    g_app.providers.credentials.igdb_token = g_app.cred_igdb_token;
    g_app.providers.credentials.igdb_refresh_token = gui_igdb_refresh_token;
    g_app.providers.credentials.igdb_ctx = &g_app;
}

static void set_owned(char **slot, const char *value) {
    free(*slot);
    *slot = xstrdup(value ? value : "");
}

/* ------------------------------------------------------------------ */
/* Settings load/save (Python-compatible JSON)                         */
/* ------------------------------------------------------------------ */

static const char *json_get_string(const DssccJson *obj, const char *key, const char *fallback) {
    const char *value = dsscc_json_string(dsscc_json_get(obj, key));
    return value ? value : fallback;
}

static char *crop_json_of(const DssccJson *obj) {
    const DssccJson *crop = dsscc_json_get(obj, "crop");
    if (!crop || crop->type == DSSCC_JSON_NULL) return xstrdup("null");
    char *text = dsscc_json_stringify(crop);
    return text ? text : xstrdup("null");
}

static void load_settings(void) {
    g_app.settings_root = dsscc_json_new(DSSCC_JSON_OBJECT);
    FILE *file = fopen(g_app.config_path, "rb");
    if (!file) return;
    char *content = NULL;
    size_t len = 0, cap = 0;
    char chunk[8192];
    size_t read;
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        if (len + read + 1 > cap) {
            size_t nc = cap ? cap * 2 : 16384;
            while (nc < len + read + 1) nc *= 2;
            char *grown = realloc(content, nc);
            if (!grown) break;
            content = grown; cap = nc;
        }
        memcpy(content + len, chunk, read);
        len += read;
    }
    fclose(file);
    if (!content) return;
    DssccJson *parsed = NULL;
    if (dsscc_json_parse(content, len, &parsed, NULL, 0) == 0 && parsed &&
        parsed->type == DSSCC_JSON_OBJECT) {
        dsscc_json_free(g_app.settings_root);
        g_app.settings_root = parsed;
    } else {
        dsscc_json_free(parsed);
    }
    free(content);
    const DssccJson *root = g_app.settings_root;
    set_owned(&g_app.cred_tgdb, json_get_string(root, "tgdb_key", ""));
    set_owned(&g_app.cred_ss_id, json_get_string(root, "ss_dev_id", ""));
    set_owned(&g_app.cred_ss_pass, json_get_string(root, "ss_dev_pass", ""));
    set_owned(&g_app.cred_ss_user, json_get_string(root, "ss_user", ""));
    set_owned(&g_app.cred_ss_pass2, json_get_string(root, "ss_pass", ""));
    set_owned(&g_app.cred_igdb_id, json_get_string(root, "igdb_client", ""));
    set_owned(&g_app.cred_igdb_secret, json_get_string(root, "igdb_secret", ""));
    set_owned(&g_app.cred_igdb_token, json_get_string(root, "igdb_token", ""));
    set_owned(&g_app.local_pack_path, json_get_string(root, "local_pack", ""));
    /* Custom art entries. */
    const DssccJson *custom = dsscc_json_get(root, "custom_art");
    if (!custom) custom = dsscc_json_get(root, "custom_roms");
    if (custom && custom->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < custom->len; i++) {
            const DssccJson *item = custom->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            if (g_app.customs_len == g_app.customs_cap) {
                size_t nc = g_app.customs_cap ? g_app.customs_cap * 2 : 32;
                CustomEntry *grown = realloc(g_app.customs, nc * sizeof(CustomEntry));
                if (!grown) break;
                g_app.customs = grown; g_app.customs_cap = nc;
            }
            CustomEntry *entry = &g_app.customs[g_app.customs_len++];
            memset(entry, 0, sizeof(*entry));
            entry->rom_path = xstrdup(json_get_string(item, "rom_path", ""));
            entry->title = xstrdup(json_get_string(item, "title", json_get_string(item, "new_code", "")));
            entry->old_code = xstrdup(json_get_string(item, "old_code", "----"));
            entry->new_code = xstrdup(json_get_string(item, "new_code", entry->title));
            entry->image_path = xstrdup(json_get_string(item, "image_path", ""));
            entry->size = xstrdup(json_get_string(item, "size", "80x80"));
            entry->system = xstrdup(json_get_string(item, "system", ""));
            entry->relative = xstrdup(json_get_string(item, "rom_relative_path", ""));
            entry->crop_json = crop_json_of(item);
            if (!entry->system[0] && entry->rom_path[0]) {
                const char *dot = strrchr(entry->rom_path, '.');
                if (dot) {
                    char ext[32];
                    snprintf(ext, sizeof(ext), "%s", dot);
                    for (char *p = ext; *p; p++) *p = (char)tolower((unsigned char)*p);
                    const char *sys = dsscc_system_for_extension(ext);
                    if (sys) {
                        free(entry->system);
                        entry->system = xstrdup(sys);
                    }
                }
            }
            if (strcmp(entry->system, "SG-1000") == 0) {
                /* Legacy combined name never shipped; keep as-is. */
            }
        }
    }
    const DssccJson *exceptions = dsscc_json_get(root, "exceptions");
    if (exceptions && exceptions->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < exceptions->len; i++) {
            const DssccJson *item = exceptions->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            if (g_app.exceptions_len == g_app.exceptions_cap) {
                size_t nc = g_app.exceptions_cap ? g_app.exceptions_cap * 2 : 16;
                ExceptionEntry *grown = realloc(g_app.exceptions, nc * sizeof(ExceptionEntry));
                if (!grown) break;
                g_app.exceptions = grown; g_app.exceptions_cap = nc;
            }
            ExceptionEntry *entry = &g_app.exceptions[g_app.exceptions_len++];
            memset(entry, 0, sizeof(*entry));
            entry->title = xstrdup(json_get_string(item, "title", ""));
            entry->size = xstrdup(json_get_string(item, "size", "80x80"));
            entry->provider = xstrdup(json_get_string(item, "provider", ""));
            entry->label = xstrdup(json_get_string(item, "label", ""));
            entry->source = xstrdup(json_get_string(item, "source", ""));
            entry->local_path = xstrdup(json_get_string(item, "local_path", ""));
            entry->crop_json = crop_json_of(item);
        }
    }
    providers_sync_credentials();
}

static DssccJson *crop_node_from_text(const char *crop_json) {
    if (!crop_json) return dsscc_json_new(DSSCC_JSON_NULL);
    DssccJson *node = NULL;
    if (dsscc_json_parse(crop_json, strlen(crop_json), &node, NULL, 0) == 0 && node) {
        return node;
    }
    dsscc_json_free(node);
    return dsscc_json_new(DSSCC_JSON_NULL);
}

/* Returns 0 on success, -1 when the settings file could not be written. */
static int save_settings(void) {
    DssccJson *root = g_app.settings_root;
    if (!root) return -1;
    dsscc_json_object_set(root, "local_pack", dsscc_json_new_string(g_app.local_pack_path ? g_app.local_pack_path : ""));
    HWND prio = GetDlgItem(g_app.panes[6], IDC_SET_LOCAL_PRIORITY);
    int prio_on = prio && SendMessageW(prio, BM_GETCHECK, 0, 0) == BST_CHECKED;
    dsscc_json_object_set(root, "local_pack_priority", dsscc_json_new_bool(prio_on));
    dsscc_json_object_set(root, "tgdb_key", dsscc_json_new_string(g_app.cred_tgdb ? g_app.cred_tgdb : ""));
    dsscc_json_object_set(root, "ss_dev_id", dsscc_json_new_string(g_app.cred_ss_id ? g_app.cred_ss_id : ""));
    dsscc_json_object_set(root, "ss_dev_pass", dsscc_json_new_string(g_app.cred_ss_pass ? g_app.cred_ss_pass : ""));
    dsscc_json_object_set(root, "ss_user", dsscc_json_new_string(g_app.cred_ss_user ? g_app.cred_ss_user : ""));
    dsscc_json_object_set(root, "ss_pass", dsscc_json_new_string(g_app.cred_ss_pass2 ? g_app.cred_ss_pass2 : ""));
    dsscc_json_object_set(root, "igdb_client", dsscc_json_new_string(g_app.cred_igdb_id ? g_app.cred_igdb_id : ""));
    dsscc_json_object_set(root, "igdb_secret", dsscc_json_new_string(g_app.cred_igdb_secret ? g_app.cred_igdb_secret : ""));
    dsscc_json_object_set(root, "igdb_token", dsscc_json_new_string(g_app.cred_igdb_token ? g_app.cred_igdb_token : ""));
    DssccJson *custom = dsscc_json_new(DSSCC_JSON_ARRAY);
    if (custom) {
        for (size_t i = 0; i < g_app.customs_len; i++) {
            CustomEntry *e = &g_app.customs[i];
            DssccJson *item = dsscc_json_new(DSSCC_JSON_OBJECT);
            if (!item) continue;
            dsscc_json_object_set(item, "rom_path", dsscc_json_new_string(e->rom_path ? e->rom_path : ""));
            dsscc_json_object_set(item, "title", dsscc_json_new_string(e->title ? e->title : ""));
            dsscc_json_object_set(item, "old_code", dsscc_json_new_string(e->old_code ? e->old_code : "----"));
            dsscc_json_object_set(item, "new_code", dsscc_json_new_string(e->new_code ? e->new_code : ""));
            dsscc_json_object_set(item, "image_path", dsscc_json_new_string(e->image_path ? e->image_path : ""));
            dsscc_json_object_set(item, "size", dsscc_json_new_string(e->size ? e->size : "80x80"));
            dsscc_json_object_set(item, "system", dsscc_json_new_string(e->system ? e->system : ""));
            dsscc_json_object_set(item, "rom_relative_path", dsscc_json_new_string(e->relative ? e->relative : ""));
            dsscc_json_object_set(item, "crop", crop_node_from_text(e->crop_json));
            dsscc_json_array_push(custom, item);
        }
        dsscc_json_object_set(root, "custom_art", custom);
    }
    DssccJson *exceptions = dsscc_json_new(DSSCC_JSON_ARRAY);
    if (exceptions) {
        for (size_t i = 0; i < g_app.exceptions_len; i++) {
            ExceptionEntry *e = &g_app.exceptions[i];
            DssccJson *item = dsscc_json_new(DSSCC_JSON_OBJECT);
            if (!item) continue;
            dsscc_json_object_set(item, "title", dsscc_json_new_string(e->title ? e->title : ""));
            dsscc_json_object_set(item, "code", dsscc_json_new_string(""));
            dsscc_json_object_set(item, "size", dsscc_json_new_string(e->size ? e->size : "80x80"));
            dsscc_json_object_set(item, "provider", dsscc_json_new_string(e->provider ? e->provider : ""));
            dsscc_json_object_set(item, "label", dsscc_json_new_string(e->label ? e->label : ""));
            dsscc_json_object_set(item, "source", dsscc_json_new_string(e->source ? e->source : ""));
            dsscc_json_object_set(item, "local_path", dsscc_json_new_string(e->local_path ? e->local_path : ""));
            dsscc_json_object_set(item, "crop", crop_node_from_text(e->crop_json));
            dsscc_json_array_push(exceptions, item);
        }
        dsscc_json_object_set(root, "exceptions", exceptions);
    }
    char *text = dsscc_json_stringify(root);
    int result = -1;
    if (text) {
        result = write_bytes_atomic_file(g_app.config_path,
                                         (const uint8_t *)text, strlen(text));
        free(text);
    }
    providers_sync_credentials();
    return result;
}

/* ------------------------------------------------------------------ */
/* Preview rendering                                                   */
/* ------------------------------------------------------------------ */

static HBITMAP bitmap_from_pixels(const DssccPixels *pixels) {
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)pixels->width;
    info.bmiHeader.biHeight = -(LONG)pixels->height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HDC screen = GetDC(NULL);
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return NULL;
    }
    /* Composite over the pane background colour (16,24,41). */
    size_t total = (size_t)pixels->width * pixels->height;
    uint32_t *dst = (uint32_t *)bits;
    for (size_t i = 0; i < total; i++) {
        const uint8_t *px = pixels->rgba + i * 4;
        uint32_t a = px[3];
        uint32_t r = (px[0] * a + 16 * (255 - a)) / 255;
        uint32_t g = (px[1] * a + 24 * (255 - a)) / 255;
        uint32_t b = (px[2] * a + 41 * (255 - a)) / 255;
        dst[i] = (b << 16) | (g << 8) | r;
    }
    return bitmap;
}

static void draw_preview(HWND hwnd, DRAWITEMSTRUCT *draw, HBITMAP bitmap) {
    (void)hwnd;
    HDC dc = draw->hDC;
    RECT rect = draw->rcItem;
    HBRUSH bg = CreateSolidBrush(RGB(16, 24, 41));
    FillRect(dc, &rect, bg);
    DeleteObject(bg);
    if (!bitmap) return;
    BITMAP bmp_info;
    GetObjectW(bitmap, sizeof(bmp_info), &bmp_info);
    int dst_w = rect.right - rect.left;
    int dst_h = rect.bottom - rect.top;
    int scaled_w = bmp_info.bmWidth * 3;
    int scaled_h = bmp_info.bmHeight * 3;
    if (scaled_w > dst_w) scaled_w = dst_w;
    if (scaled_h > dst_h) scaled_h = dst_h;
    int dx = rect.left + (dst_w - scaled_w) / 2;
    int dy = rect.top + (dst_h - scaled_h) / 2;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, bitmap);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchBlt(dc, dx, dy, scaled_w, scaled_h, mem, 0, 0,
               bmp_info.bmWidth, bmp_info.bmHeight, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
}

/* Renders the current search source (if any) into the preview control. */
static HBITMAP g_search_bitmap = NULL;
static HBITMAP g_converter_bitmap = NULL;

static void refresh_search_preview(void) {
    HWND preview = GetDlgItem(g_app.panes[1], IDC_S_PREVIEW);
    if (!preview) return;
    if (g_search_bitmap) { DeleteObject(g_search_bitmap); g_search_bitmap = NULL; }
    if (!g_app.search_has_source) {
        InvalidateRect(preview, NULL, TRUE);
        return;
    }
    char *size_text = combo_text(GetDlgItem(g_app.panes[1], IDC_S_SIZE));
    uint32_t tw = 80, th = 80;
    if (size_text && strcmp(size_text, "120x80") == 0) { tw = 120; th = 80; }
    free(size_text);
    HWND zoom_h = GetDlgItem(g_app.panes[1], IDC_S_ZOOM);
    HWND move_x_h = GetDlgItem(g_app.panes[1], IDC_S_MOVEX);
    HWND move_y_h = GetDlgItem(g_app.panes[1], IDC_S_MOVEY);
    double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
    double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    DssccPixels thumb;
    memset(&thumb, 0, sizeof(thumb));
    if (dsscc_crop_image(&g_app.search_source, tw, th, zoom, mx, my, &thumb) == 0) {
        g_search_bitmap = bitmap_from_pixels(&thumb);
        dsscc_pixels_free(&thumb);
    }
    InvalidateRect(preview, NULL, TRUE);
}

static void refresh_converter_preview(void) {
    HWND preview = GetDlgItem(g_app.panes[5], IDC_I_PREVIEW);
    if (!preview) return;
    if (g_converter_bitmap) { DeleteObject(g_converter_bitmap); g_converter_bitmap = NULL; }
    if (!g_app.converter_has_source) {
        InvalidateRect(preview, NULL, TRUE);
        return;
    }
    char *size_text = combo_text(GetDlgItem(g_app.panes[5], IDC_I_SIZE));
    uint32_t tw = 80, th = 80;
    if (size_text && strcmp(size_text, "120x80") == 0) { tw = 120; th = 80; }
    free(size_text);
    HWND zoom_h = GetDlgItem(g_app.panes[5], IDC_I_ZOOM);
    HWND move_x_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEX);
    HWND move_y_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEY);
    double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
    double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    DssccPixels thumb;
    memset(&thumb, 0, sizeof(thumb));
    if (dsscc_fit_to_canvas(&g_app.converter_source, tw, th, zoom, mx, my, &thumb) == 0) {
        g_converter_bitmap = bitmap_from_pixels(&thumb);
        dsscc_pixels_free(&thumb);
    }
    InvalidateRect(preview, NULL, TRUE);
}

static char *current_crop_json(HWND pane, int zoom_id, int move_x_id, int move_y_id) {
    HWND zoom_h = GetDlgItem(pane, zoom_id);
    HWND move_x_h = GetDlgItem(pane, move_x_id);
    HWND move_y_h = GetDlgItem(pane, move_y_id);
    double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
    double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    DssccJson *crop = dsscc_json_new(DSSCC_JSON_OBJECT);
    if (!crop) return xstrdup("null");
    dsscc_json_object_set(crop, "zoom", dsscc_json_new_number(zoom));
    dsscc_json_object_set(crop, "x", dsscc_json_new_number(mx));
    dsscc_json_object_set(crop, "y", dsscc_json_new_number(my));
    char *text = dsscc_json_stringify(crop);
    dsscc_json_free(crop);
    return text ? text : xstrdup("null");
}

/* ------------------------------------------------------------------ */
/* File dialogs (IFileDialog)                                          */
/* ------------------------------------------------------------------ */

static int pick_file(HWND owner, int save, const wchar_t *filter_name,
                     const wchar_t *filter_spec, char *out_utf8, size_t out_size) {
    IFileDialog *dialog = NULL;
    HRESULT hr = CoCreateInstance(save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog,
                                  NULL, CLSCTX_INPROC_SERVER,
                                  save ? &IID_IFileSaveDialog : &IID_IFileOpenDialog,
                                  (void **)&dialog);
    if (FAILED(hr) || !dialog) return 0;
    COMDLG_FILTERSPEC filters[] = {{filter_name, filter_spec}};
    dialog->lpVtbl->SetFileTypes(dialog, 1, filters);
    dialog->lpVtbl->SetFileTypeIndex(dialog, 1);
    hr = dialog->lpVtbl->Show(dialog, owner);
    int ok = 0;
    if (SUCCEEDED(hr)) {
        IShellItem *item = NULL;
        if (SUCCEEDED(dialog->lpVtbl->GetResult(dialog, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                char *utf8 = wide_to_utf8(path);
                if (utf8) {
                    snprintf(out_utf8, out_size, "%s", utf8);
                    free(utf8);
                    ok = 1;
                }
                CoTaskMemFree(path);
            }
            item->lpVtbl->Release(item);
        }
    }
    dialog->lpVtbl->Release(dialog);
    return ok;
}

static int pick_folder(HWND owner, char *out_utf8, size_t out_size) {
    IFileDialog *dialog = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileOpenDialog, (void **)&dialog);
    if (FAILED(hr) || !dialog) return 0;
    DWORD options = 0;
    dialog->lpVtbl->GetOptions(dialog, &options);
    dialog->lpVtbl->SetOptions(dialog, options | FOS_PICKFOLDERS);
    hr = dialog->lpVtbl->Show(dialog, owner);
    int ok = 0;
    if (SUCCEEDED(hr)) {
        IShellItem *item = NULL;
        if (SUCCEEDED(dialog->lpVtbl->GetResult(dialog, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                char *utf8 = wide_to_utf8(path);
                if (utf8) {
                    snprintf(out_utf8, out_size, "%s", utf8);
                    free(utf8);
                    ok = 1;
                }
                CoTaskMemFree(path);
            }
            item->lpVtbl->Release(item);
        }
    }
    dialog->lpVtbl->Release(dialog);
    return ok;
}

static int pick_save_file_esv(HWND owner, const char *initial_dir_utf8,
                              const char *default_name_utf8,
                              char *out_utf8, size_t out_size) {
    IFileSaveDialog *dialog = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileSaveDialog, (void **)&dialog);
    if (FAILED(hr) || !dialog) return 0;
    COMDLG_FILTERSPEC filters[] = {{L"Jagoomba Color saves", L"*.esv"}};
    dialog->lpVtbl->SetFileTypes(dialog, 1, filters);
    dialog->lpVtbl->SetFileTypeIndex(dialog, 1);
    dialog->lpVtbl->SetDefaultExtension(dialog, L"esv");
    if (default_name_utf8 && default_name_utf8[0]) {
        wchar_t *wide = utf8_to_wide(default_name_utf8);
        if (wide) {
            dialog->lpVtbl->SetFileName(dialog, wide);
            free(wide);
        }
    }
    if (initial_dir_utf8 && initial_dir_utf8[0]) {
        wchar_t *wide = utf8_to_wide(initial_dir_utf8);
        if (wide) {
            IShellItem *folder_item = NULL;
            if (SUCCEEDED(SHCreateItemFromParsingName(wide, NULL, &IID_IShellItem,
                                                     (void **)&folder_item)) && folder_item) {
                dialog->lpVtbl->SetFolder(dialog, folder_item);
                folder_item->lpVtbl->Release(folder_item);
            }
            free(wide);
        }
    }
    hr = dialog->lpVtbl->Show(dialog, owner);
    int ok = 0;
    if (SUCCEEDED(hr)) {
        IShellItem *item = NULL;
        if (SUCCEEDED(dialog->lpVtbl->GetResult(dialog, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                char *utf8 = wide_to_utf8(path);
                if (utf8) {
                    snprintf(out_utf8, out_size, "%s", utf8);
                    free(utf8);
                    ok = 1;
                }
                CoTaskMemFree(path);
            }
            item->lpVtbl->Release(item);
        }
    }
    dialog->lpVtbl->Release(dialog);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Search worker                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    int generation;
    DssccProviderResults results;
    char *error;
} SearchDone;

static int ensure_local_pack_loaded(void);

static int run_provider_search(const char *provider, const char *query,
                               const char *system, const char *source,
                               int max_results, DssccProviderResults *out) {
    if (strcmp(provider, "Local Pack") == 0) {
        if (!ensure_local_pack_loaded()) {
            snprintf(g_app.providers.last_error, sizeof(g_app.providers.last_error),
                     "Could not load the local artwork pack. Check the Local Artwork Pack folder in Settings.");
            return -1;
        }
        return dsscc_local_pack_search(g_app.local_pack, query, system, 1,
                                       &g_app.providers.regions, max_results, out);
    }
    if (strcmp(provider, "Libretro") == 0) {
        int rc = dsscc_search_libretro(&g_app.providers, query, system, source,
                                       max_results, out);
        if (rc == 0 && out->len > 0) return 0;
        return dsscc_search_fallback(&g_app.providers, query, system, source,
                                     "Libretro", g_app.providers.last_error,
                                     max_results, out);
    }
    if (strcmp(provider, "TheGamesDB") == 0) {
        return dsscc_search_thegamesdb(&g_app.providers, query, system, max_results, out);
    }
    if (strcmp(provider, "ScreenScraper") == 0) {
        return dsscc_search_screenscraper(&g_app.providers, query, system, max_results, out);
    }
    if (strcmp(provider, "IGDB") == 0) {
        return dsscc_search_igdb(&g_app.providers, query, system, max_results, out);
    }
    return -1;
}

static int ensure_local_pack_loaded(void) {
    if (!g_app.local_pack_path || !g_app.local_pack_path[0]) return 0;
    if (g_app.local_pack && g_app.local_pack_loaded_root &&
        strcmp(g_app.local_pack_loaded_root, g_app.local_pack_path) == 0) {
        return 1;
    }
    if (g_app.local_pack) {
        dsscc_local_pack_free(g_app.local_pack);
        g_app.local_pack = NULL;
    }
    free(g_app.local_pack_loaded_root);
    g_app.local_pack_loaded_root = NULL;
    g_app.local_pack = dsscc_local_pack_load(g_app.local_pack_path);
    if (!g_app.local_pack) return 0;
    if (g_app.providers.transport.validate_image) {
        dsscc_local_pack_set_validator(g_app.local_pack, g_app.providers.transport.validate_image,
                                       g_app.providers.transport.ctx);
    }
    g_app.local_pack_loaded_root = xstrdup(g_app.local_pack_path);
    return 1;
}

typedef struct {
    int generation;
    char *provider;
    char *query;
    char *source;
    char *system;
} SearchJob;

static DWORD WINAPI search_thread(LPVOID param) {
    SearchJob *job = (SearchJob *)param;
    SearchDone *done = calloc(1, sizeof(SearchDone));
    if (!done) { free(job->provider); free(job->query); free(job->source); free(job->system); free(job); return 0; }
    done->generation = job->generation;
    int rc = -1;
    HWND prio = GetDlgItem(g_app.panes[6], IDC_SET_LOCAL_PRIORITY);
    int local_priority = prio && SendMessageW(prio, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (local_priority && strcmp(job->provider, "Local Pack") != 0 && ensure_local_pack_loaded()) {
        DssccProviderResults local_results = {0};
        if (dsscc_local_pack_search(g_app.local_pack, job->query, job->system, 1,
                                    &g_app.providers.regions, 64, &local_results) == 0 &&
            local_results.len > 0) {
            done->results = local_results;
            rc = 0;
        } else {
            dsscc_provider_results_free(&local_results);
        }
    }
    if (rc != 0) {
        rc = run_provider_search(job->provider, job->query, job->system, job->source, 64, &done->results);
    }
    if (rc != 0) {
        done->error = xstrdup(g_app.providers.last_error);
    }
    free(job->provider);
    free(job->query);
    free(job->source);
    free(job->system);
    free(job);
    PostMessageW(g_app.main, WM_APP_SEARCH_DONE, 0, (LPARAM)done);
    return 0;
}

static void start_search(void) {
    HWND pane = g_app.panes[1];
    SearchJob *job = calloc(1, sizeof(SearchJob));
    if (!job) return;
    job->generation = ++g_app.search_generation;
    job->provider = combo_text(GetDlgItem(pane, IDC_S_PROVIDER));
    job->query = get_text(GetDlgItem(pane, IDC_S_QUERY));
    char *source_label = combo_text(GetDlgItem(pane, IDC_S_SOURCE));
    job->source = xstrdup(source_label && strcmp(source_label, "Gameplay Screenshot") == 0
                               ? "Named_Snaps"
                               : (source_label && strcmp(source_label, "Title Screen") == 0
                                      ? "Named_Titles" : "Named_Boxarts"));
    free(source_label);
    job->system = combo_text(GetDlgItem(pane, IDC_S_SYSTEM));
    dsscc_provider_results_free(&g_app.search_results);
    memset(&g_app.search_results, 0, sizeof(g_app.search_results));
    dsscc_pixels_free(&g_app.search_source);
    g_app.search_has_source = 0;
    HWND list = GetDlgItem(pane, IDC_S_RESULTS);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    set_text(g_app.status, "Searching for artwork...");
    HANDLE thread = CreateThread(NULL, 0, search_thread, job, 0, NULL);
    if (thread) CloseHandle(thread);
    else { free(job->provider); free(job->query); free(job->source); free(job->system); free(job); }
}

static void apply_search_done(SearchDone *done) {
    if (done->generation != g_app.search_generation) {
        dsscc_provider_results_free(&done->results);
        free(done->error);
        free(done);
        return;
    }
    if (done->error) {
        wchar_t *wide = utf8_to_wide(done->error);
        MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
        free(wide);
        set_text(g_app.status, "Preview failed.");
        free(done->error);
        free(done);
        return;
    }
    g_app.search_results = done->results;
    HWND list = GetDlgItem(g_app.panes[1], IDC_S_RESULTS);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < g_app.search_results.len; i++) {
        wchar_t *wide = utf8_to_wide(g_app.search_results.items[i].label);
        if (wide) {
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
            free(wide);
        }
    }
    if (g_app.search_results.len > 0) {
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        /* Decode the first result for preview. */
        DssccProviderResult *first = &g_app.search_results.items[0];
        dsscc_pixels_free(&g_app.search_source);
        if (dsscc_wic_decode(first->image_data, first->image_len, &g_app.search_source) == 0) {
            g_app.search_has_source = 1;
        } else {
            g_app.search_has_source = 0;
        }
        refresh_search_preview();
    }
    set_text(g_app.status, "Preview ready.");
    free(done);
}

static void on_search_selection_changed(void) {
    HWND list = GetDlgItem(g_app.panes[1], IDC_S_RESULTS);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || (size_t)sel >= g_app.search_results.len) return;
    DssccProviderResult *result = &g_app.search_results.items[sel];
    dsscc_pixels_free(&g_app.search_source);
    if (dsscc_wic_decode(result->image_data, result->image_len, &g_app.search_source) == 0) {
        g_app.search_has_source = 1;
    } else {
        g_app.search_has_source = 0;
    }
    refresh_search_preview();
}

/* Writes a provider result into the matched-artwork cache and returns the
 * cache path (malloc'd) mirroring cache_provider_result. */
static char *cache_result_bytes(const char *system, const char *source,
                                const char *label, const uint8_t *data, size_t len) {
    /* Digest over system|source|label + raw bytes. */
    size_t seed_len = strlen(system) + 1 + strlen(source) + 1 + strlen(label);
    uint8_t *combined = malloc(seed_len + len);
    if (!combined) return NULL;
    char *p = (char *)combined;
    memcpy(p, system, strlen(system)); p += strlen(system); *p++ = '|';
    memcpy(p, source, strlen(source)); p += strlen(source); *p++ = '|';
    memcpy(p, label, strlen(label)); p += strlen(label);
    memcpy(p, data, len);
    char hex[65];
    dsscc_sha256_hex(combined, seed_len + len, hex);
    hex[24] = '\0';
    free(combined);
    StrBuf path = {0};
    sb_puts(&path, g_app.cache_dir);
    sb_puts(&path, "/matched artwork/");
    sb_puts(&path, hex);
    sb_puts(&path, ".png");
    if (!path.buf) return NULL;
    if (write_bytes_atomic_file(path.buf, data, len) != 0) {
        sb_free(&path);
        return NULL;
    }
    return path.buf;
}

static void refresh_custom_list(void);
static void refresh_exceptions_list(void);
static void refresh_custom_system_filter(void);

static void add_search_result_to_custom(void) {
    HWND pane = g_app.panes[1];
    HWND list = GetDlgItem(pane, IDC_S_RESULTS);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || (size_t)sel >= g_app.search_results.len) {
        MessageBoxW(g_app.main, L"Search for artwork first.", L"DS Style Card Companion", MB_OK);
        return;
    }
    DssccProviderResult *result = &g_app.search_results.items[sel];
    char *query = get_text(GetDlgItem(pane, IDC_S_QUERY));
    char *system = combo_text(GetDlgItem(pane, IDC_S_SYSTEM));
    char *size_text = combo_text(GetDlgItem(pane, IDC_S_SIZE));
    char *cache_path = cache_result_bytes(system, result->provider, result->label,
                                          result->image_data, result->image_len);
    if (!cache_path) {
        free(query); free(system); free(size_text);
        MessageBoxW(g_app.main, L"Could not cache the selected artwork.", L"DS Style Card Companion", MB_OK);
        return;
    }
    if (g_app.customs_len == g_app.customs_cap) {
        size_t nc = g_app.customs_cap ? g_app.customs_cap * 2 : 32;
        CustomEntry *grown = realloc(g_app.customs, nc * sizeof(CustomEntry));
        if (!grown) { free(cache_path); free(query); free(system); free(size_text); return; }
        g_app.customs = grown; g_app.customs_cap = nc;
    }
    CustomEntry *entry = &g_app.customs[g_app.customs_len++];
    memset(entry, 0, sizeof(*entry));
    entry->rom_path = xstrdup("");
    entry->title = xstrdup(query && query[0] ? query : result->label);
    entry->old_code = xstrdup("----");
    entry->new_code = xstrdup(query && query[0] ? query : result->label);
    entry->image_path = cache_path;
    entry->size = xstrdup(size_text && size_text[0] ? size_text : "80x80");
    entry->system = xstrdup(system);
    entry->relative = xstrdup("");
    entry->crop_json = current_crop_json(pane, IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY);
    free(query); free(system); free(size_text);
    refresh_custom_list();
    save_settings();
    set_text(g_app.status, "Added to Custom Pack.");
}

static void add_search_exception(void) {
    HWND pane = g_app.panes[1];
    char *system = combo_text(GetDlgItem(pane, IDC_S_SYSTEM));
    if (strcmp(system, "Game Boy Advance") != 0) {
        free(system);
        MessageBoxW(g_app.main, L"Exceptions only apply to Game Boy Advance artwork.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    free(system);
    HWND list = GetDlgItem(pane, IDC_S_RESULTS);
    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (sel == LB_ERR || (size_t)sel >= g_app.search_results.len) {
        MessageBoxW(g_app.main, L"Search for artwork or choose an image first.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    DssccProviderResult *result = &g_app.search_results.items[sel];
    char *title = get_text(GetDlgItem(pane, IDC_S_QUERY));
    char *size_text = combo_text(GetDlgItem(pane, IDC_S_SIZE));
    char *cleaned = dsscc_clean_title(title);
    /* Drop existing rule for same clean title + size. */
    {
        size_t write = 0;
        for (size_t i = 0; i < g_app.exceptions_len; i++) {
            ExceptionEntry *e = &g_app.exceptions[i];
            char *ec = dsscc_clean_title(e->title);
            int same = ec && cleaned && _stricmp(ec, cleaned) == 0 &&
                       strcmp(e->size, size_text) == 0;
            free(ec);
            if (same) {
                free(e->title); free(e->size); free(e->provider); free(e->label);
                free(e->source); free(e->local_path); free(e->crop_json);
                continue;
            }
            if (write != i) g_app.exceptions[write] = *e;
            write++;
        }
        g_app.exceptions_len = write;
    }
    if (g_app.exceptions_len == g_app.exceptions_cap) {
        size_t nc = g_app.exceptions_cap ? g_app.exceptions_cap * 2 : 16;
        ExceptionEntry *grown = realloc(g_app.exceptions, nc * sizeof(ExceptionEntry));
        if (!grown) { free(cleaned); free(title); free(size_text); return; }
        g_app.exceptions = grown; g_app.exceptions_cap = nc;
    }
    ExceptionEntry *entry = &g_app.exceptions[g_app.exceptions_len++];
    memset(entry, 0, sizeof(*entry));
    entry->title = xstrdup(title);
    entry->size = xstrdup(size_text && size_text[0] ? size_text : "80x80");
    entry->provider = xstrdup(result->provider);
    entry->label = xstrdup(result->label);
    entry->source = strcmp(result->provider, "Libretro") == 0
                        ? combo_text(GetDlgItem(pane, IDC_S_SOURCE)) : xstrdup("");
    entry->local_path = xstrdup("");
    entry->crop_json = current_crop_json(pane, IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY);
    free(cleaned);
    free(title);
    free(size_text);
    refresh_exceptions_list();
    save_settings();
    set_text(g_app.status, "Exception saved.");
}

/* ------------------------------------------------------------------ */
/* Custom list / exceptions list                                       */
/* ------------------------------------------------------------------ */

static void refresh_custom_list(void) {
    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
    if (!list) return;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    char *filter = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SYSTEM_FILTER));
    for (size_t i = 0; i < g_app.customs_len; i++) {
        CustomEntry *e = &g_app.customs[i];
        if (filter && filter[0] && strcmp(filter, "All") != 0 &&
            (!e->system || strcmp(e->system, filter) != 0)) {
            continue;
        }
        char line[1024];
        snprintf(line, sizeof(line), "%s | %s | %s", e->new_code ? e->new_code : "",
                 e->size ? e->size : "", e->system ? e->system : "");
        wchar_t *wide = utf8_to_wide(line);
        if (wide) {
            LRESULT idx = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
            SendMessageW(list, LB_SETITEMDATA, (WPARAM)idx, (LPARAM)i);
            free(wide);
        }
    }
    free(filter);
}

static void refresh_exceptions_list(void) {
    HWND list = GetDlgItem(g_app.panes[3], IDC_X_LIST);
    if (!list) return;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < g_app.exceptions_len; i++) {
        ExceptionEntry *e = &g_app.exceptions[i];
        char line[1024];
        snprintf(line, sizeof(line), "%s | %s | %s | %s",
                 e->title ? e->title : "", e->size ? e->size : "",
                 e->provider ? e->provider : "", e->label ? e->label : "");
        wchar_t *wide = utf8_to_wide(line);
        if (wide) {
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
            free(wide);
        }
    }
}

static void refresh_custom_system_filter(void) {
    HWND combo = GetDlgItem(g_app.panes[2], IDC_C_SYSTEM_FILTER);
    if (!combo) return;
    char *current = combo_text(combo);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    combo_add(combo, "All");
    for (size_t i = 0; i < g_app.customs_len; i++) {
        const char *sys = g_app.customs[i].system;
        if (!sys || !sys[0]) continue;
        int exists = 0;
        int count = (int)SendMessageW(combo, CB_GETCOUNT, 0, 0);
        for (int k = 0; k < count; k++) {
            int len = (int)SendMessageW(combo, CB_GETLBTEXTLEN, (WPARAM)k, 0);
            wchar_t *wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (!wide) continue;
            SendMessageW(combo, CB_GETLBTEXT, (WPARAM)k, (LPARAM)wide);
            char *utf8 = wide_to_utf8(wide);
            free(wide);
            if (utf8 && strcmp(utf8, sys) == 0) exists = 1;
            free(utf8);
            if (exists) break;
        }
        if (!exists) combo_add(combo, sys);
    }
    combo_set_text(combo, current && current[0] ? current : "All");
    if (SendMessageW(combo, CB_GETCURSEL, 0, 0) == CB_ERR) {
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
    }
    free(current);
}

/* ------------------------------------------------------------------ */
/* Progress / status posting from workers                              */
/* ------------------------------------------------------------------ */

typedef struct {
    char *heading;
    char *detail;
    long current;
    long total;
} ProgressMsg;

static void post_progress(const char *heading, long current, long total, const char *detail) {
    ProgressMsg *msg = calloc(1, sizeof(ProgressMsg));
    if (!msg) return;
    msg->heading = xstrdup(heading ? heading : "");
    msg->detail = xstrdup(detail ? detail : "");
    msg->current = current;
    msg->total = total;
    PostMessageW(g_app.main, WM_APP_PROGRESS, 0, (LPARAM)msg);
}

static void worker_progress(void *ctx, const char *heading, long current, long total,
                            const char *detail) {
    (void)ctx;
    post_progress(heading, current, total, detail);
}

static void handle_progress_msg(ProgressMsg *msg) {
    if (msg->total > 0) {
        SendMessageW(g_app.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        int pct = msg->current >= 0 ? (int)((msg->current * 100) / (msg->total > 0 ? msg->total : 1)) : 0;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        SendMessageW(g_app.progress, PBM_SETPOS, (WPARAM)pct, 0);
    }
    char line[1024];
    snprintf(line, sizeof(line), "%s - %s", msg->heading ? msg->heading : "",
             msg->detail ? msg->detail : "");
    set_text(g_app.status, line);
    free(msg->heading);
    free(msg->detail);
    free(msg);
}

/* ------------------------------------------------------------------ */
/* SD scan worker                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char *root;
    char *folder;
    char **sizes;
    size_t size_count;
    int include_gba;
    int use_hash;
    int auto_fallback;
    int local_priority;
} ScanJob;

static int scan_prompt(void *ctx, const char *system, const char *art_name, const char *error) {
    (void)ctx;
    free(g_app.prompt_system);
    free(g_app.prompt_art);
    free(g_app.prompt_error);
    g_app.prompt_system = xstrdup(system);
    g_app.prompt_art = xstrdup(art_name);
    g_app.prompt_error = xstrdup(error);
    g_app.prompt_answer = 0;
    ResetEvent(g_app.prompt_event);
    PostMessageW(g_app.main, WM_APP_PROMPT, 0, 0);
    WaitForSingleObject(g_app.prompt_event, INFINITE);
    return g_app.prompt_answer;
}

static DWORD WINAPI scan_thread(LPVOID param) {
    ScanJob *job = (ScanJob *)param;
    /* Build existing entries from the custom list (borrowed strings). */
    DssccExistingEntry *existing_entries = calloc(g_app.customs_len ? g_app.customs_len : 1,
                                                  sizeof(DssccExistingEntry));
    for (size_t i = 0; i < g_app.customs_len; i++) {
        existing_entries[i].relative = g_app.customs[i].relative;
        existing_entries[i].size = g_app.customs[i].size;
        existing_entries[i].image_path = g_app.customs[i].image_path;
    }
    DssccSdScanOptions options;
    memset(&options, 0, sizeof(options));
    options.providers = &g_app.providers;
    options.base_dir = g_app.exe_dir;
    options.folder = job->folder;
    options.local_pack_root = g_app.local_pack_path;
    options.local_priority = job->local_priority;
    options.include_gba = job->include_gba;
    options.use_hash_matching = job->use_hash;
    options.auto_fallback = job->auto_fallback;
    options.existing = existing_entries;
    options.existing_len = g_app.customs_len;
    options.prompt_fallback = scan_prompt;
    options.progress = worker_progress;
    options.cancel_flag = &g_app.scan_cancel_flag;

    DssccSdScanResult *result = calloc(1, sizeof(DssccSdScanResult));
    if (result) {
        int rc = dsscc_sd_scan(&options, job->root, (const char *const *)job->sizes,
                               job->size_count, result);
        if (rc != 0) {
            post_progress("SD scan failed", -1, -1, g_app.providers.last_error);
            free(result);
            result = NULL;
        }
    }
    free(existing_entries);
    for (size_t i = 0; i < job->size_count; i++) free(job->sizes[i]);
    free(job->sizes);
    free(job->root);
    free(job->folder);
    free(job);
    PostMessageW(g_app.main, WM_APP_SCAN_DONE, 0, (LPARAM)result);
    return 0;
}

static void insert_custom_entry(const char *rom_path, const char *title,
                                const char *new_code, const char *image_path,
                                const char *size, const char *system,
                                const char *relative, const char *crop_json) {
    if (g_app.customs_len == g_app.customs_cap) {
        size_t nc = g_app.customs_cap ? g_app.customs_cap * 2 : 32;
        CustomEntry *grown = realloc(g_app.customs, nc * sizeof(CustomEntry));
        if (!grown) return;
        g_app.customs = grown; g_app.customs_cap = nc;
    }
    CustomEntry *entry = &g_app.customs[g_app.customs_len++];
    memset(entry, 0, sizeof(*entry));
    entry->rom_path = xstrdup(rom_path ? rom_path : "");
    entry->title = xstrdup(title ? title : "");
    entry->old_code = xstrdup("----");
    entry->new_code = xstrdup(new_code ? new_code : "");
    entry->image_path = xstrdup(image_path ? image_path : "");
    entry->size = xstrdup(size ? size : "80x80");
    entry->system = xstrdup(system ? system : "");
    entry->relative = xstrdup(relative ? relative : "");
    entry->crop_json = xstrdup(crop_json ? crop_json : "null");
}

static void apply_scan_done(DssccSdScanResult *result) {
    g_app.scan_thread = NULL;
    EnableWindow(GetDlgItem(g_app.panes[2], IDC_C_SCAN), TRUE);
    EnableWindow(GetDlgItem(g_app.panes[2], IDC_C_SCAN_CANCEL), FALSE);
    if (!result) {
        set_text(g_app.status, "SD scan failed.");
        return;
    }
    /* Updates first (existing entries matched by relative+size). */
    for (size_t u = 0; u < result->updates_len; u++) {
        DssccSdUpdate *update = &result->updates[u];
        for (size_t i = 0; i < g_app.customs_len; i++) {
            CustomEntry *entry = &g_app.customs[i];
            if (entry->relative && update->relative &&
                _stricmp(entry->relative, update->relative) == 0 &&
                entry->size && update->size &&
                _stricmp(entry->size, update->size) == 0) {
                free(entry->image_path);
                entry->image_path = xstrdup(update->image_path);
            }
        }
    }
    for (size_t a = 0; a < result->additions_len; a++) {
        DssccSdAddition *add = &result->additions[a];
        insert_custom_entry(add->rom_path, add->title, add->title, add->image_path,
                            add->size, add->system, add->relative, "null");
    }
    char status[256];
    snprintf(status, sizeof(status), "%sSD scan complete. Added %zu custom artwork entries (%zu files, %zu matched).",
             result->cancelled ? "Cancelled. " : "",
             result->additions_len, result->files, result->matched_files);
    set_text(g_app.status, status);
    refresh_custom_system_filter();
    refresh_custom_list();
    save_settings();
    dsscc_sd_scan_result_free(result);
    free(result);
}

/* ------------------------------------------------------------------ */
/* Custom pack build worker                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    char *image_path;
    char *name;
    char *size;
    long width;
    long height;
    char *target_relative;
    int mirrored;
    DssccPixels source; /* decoded pixels, owned (empty when not yet decoded) */
    int source_loaded;
    char *crop_json;
} BuildTask;

typedef struct {
    BuildTask *tasks;
    size_t count;
    char *run_dir;
    int layout_mirrored;
} BuildJob;

static void parse_crop_values(const char *crop_json, double *zoom, double *x, double *y) {
    *zoom = 1.0; *x = 0.0; *y = 0.0;
    if (!crop_json) return;
    DssccJson *root = NULL;
    if (dsscc_json_parse(crop_json, strlen(crop_json), &root, NULL, 0) != 0 || !root) {
        dsscc_json_free(root);
        return;
    }
    const DssccJson *z = dsscc_json_get(root, "zoom");
    const DssccJson *cx = dsscc_json_get(root, "x");
    const DssccJson *cy = dsscc_json_get(root, "y");
    if (z && z->type == DSSCC_JSON_NUMBER) *zoom = z->number;
    if (cx && cx->type == DSSCC_JSON_NUMBER) *x = cx->number;
    if (cy && cy->type == DSSCC_JSON_NUMBER) *y = cy->number;
    dsscc_json_free(root);
}

static DWORD WINAPI build_thread(LPVOID param) {
    BuildJob *job = (BuildJob *)param;
    size_t made_mirrored = 0, made_custom = 0, failed = 0;
    char *last_path = NULL;
    DssccPixels last_image;
    memset(&last_image, 0, sizeof(last_image));
    int last_loaded = 0;
    for (size_t i = 0; i < job->count; i++) {
        BuildTask *task = &job->tasks[i];
        char heading[128];
        snprintf(heading, sizeof(heading), "Building thumbnail %zu of %zu", i + 1, job->count);
        post_progress(heading, (long)i, (long)job->count, task->name);
        const DssccPixels *source = NULL;
        int ok = 0;
        if (last_loaded && last_path && strcmp(last_path, task->image_path) == 0) {
            source = &last_image;
            ok = 1;
        } else {
            FILE *file = fopen(task->image_path, "rb");
            if (file) {
                uint8_t *data = NULL;
                size_t len = 0, cap = 0;
                uint8_t chunk[65536];
                size_t readn;
                int oom = 0;
                while ((readn = fread(chunk, 1, sizeof(chunk), file)) > 0) {
                    if (len + readn + 1 > cap) {
                        size_t nc = cap ? cap * 2 : 65536;
                        while (nc < len + readn + 1) nc *= 2;
                        uint8_t *grown = realloc(data, nc);
                        if (!grown) { oom = 1; break; }
                        data = grown; cap = nc;
                    }
                    memcpy(data + len, chunk, readn);
                    len += readn;
                }
                fclose(file);
                if (!oom && data) {
                    DssccPixels decoded;
                    memset(&decoded, 0, sizeof(decoded));
                    if (dsscc_wic_decode(data, len, &decoded) == 0) {
                        dsscc_pixels_free(&last_image);
                        last_image = decoded;
                        free(last_path);
                        last_path = xstrdup(task->image_path);
                        last_loaded = 1;
                        source = &last_image;
                        ok = 1;
                    }
                }
                free(data);
            }
        }
        if (!ok || !source) {
            failed++;
            continue;
        }
        double zoom = 1.0, mx = 0.0, my = 0.0;
        parse_crop_values(task->crop_json, &zoom, &mx, &my);
        DssccPixels thumb;
        memset(&thumb, 0, sizeof(thumb));
        if (dsscc_crop_image(source, (uint32_t)task->width, (uint32_t)task->height,
                             zoom, mx, my, &thumb) != 0) {
            failed++;
            continue;
        }
        char target[1024];
        snprintf(target, sizeof(target), "%s/%s", job->run_dir, task->target_relative);
        DssccImage image = {thumb.width, thumb.height, thumb.rgba};
        if (dsscc_write_bmp_file(&image, target, -1) == 0) {
            if (task->mirrored) made_mirrored++;
            else made_custom++;
        } else {
            failed++;
        }
        dsscc_pixels_free(&thumb);
    }
    dsscc_pixels_free(&last_image);
    free(last_path);
    post_progress("Build complete", (long)job->count, (long)job->count, "");
    /* Pack counts into the done message via a heap struct. */
    typedef struct { size_t mirrored; size_t custom; size_t failed; char *run_dir; } BuildDone;
    BuildDone *done = calloc(1, sizeof(BuildDone));
    if (done) {
        done->mirrored = made_mirrored;
        done->custom = made_custom;
        done->failed = failed;
        done->run_dir = job->run_dir;
        job->run_dir = NULL;
        PostMessageW(g_app.main, WM_APP_BUILD_DONE, 0, (LPARAM)done);
    } else {
        free(job->run_dir);
    }
    for (size_t i = 0; i < job->count; i++) {
        free(job->tasks[i].image_path);
        free(job->tasks[i].name);
        free(job->tasks[i].size);
        free(job->tasks[i].target_relative);
        free(job->tasks[i].crop_json);
    }
    free(job->tasks);
    free(job->run_dir);
    free(job);
    return 0;
}

typedef struct { size_t mirrored; size_t custom; size_t failed; char *run_dir; } BuildDoneMsg;

static void apply_build_done(BuildDoneMsg *done) {
    g_app.build_thread = NULL;
    EnableWindow(GetDlgItem(g_app.panes[2], IDC_C_BUILD), TRUE);
    char status[512];
    snprintf(status, sizeof(status),
             "Art pack created: %s (mirrored %zu, custom %zu%s)",
             done->run_dir ? done->run_dir : "", done->mirrored, done->custom,
             done->failed ? "" : "");
    set_text(g_app.status, status);
    if (done->failed) {
        char extra[256];
        snprintf(extra, sizeof(extra), "Art pack created with %zu failed entries:\n%s",
                 done->failed, done->run_dir ? done->run_dir : "");
        wchar_t *wide = utf8_to_wide(extra);
        MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
        free(wide);
    }
    free(done->run_dir);
    free(done);
}

static void start_custom_build(void) {
    HWND pane = g_app.panes[2];
    if (g_app.build_thread) return;
    char *filter = combo_text(GetDlgItem(pane, IDC_C_SYSTEM_FILTER));
    char *layout = combo_text(GetDlgItem(pane, IDC_C_LAYOUT));
    int mirrored_layout = layout && strcmp(layout, "Mirrored") == 0;
    free(layout);
    /* Selected entries. */
    typedef struct { CustomEntry *entry; char *relative; } SelItem;
    SelItem *selected = NULL;
    size_t sel_len = 0, sel_cap = 0;
    for (size_t i = 0; i < g_app.customs_len; i++) {
        CustomEntry *e = &g_app.customs[i];
        if (filter && filter[0] && strcmp(filter, "All") != 0 &&
            (!e->system || strcmp(e->system, filter) != 0)) {
            continue;
        }
        if (sel_len == sel_cap) {
            size_t nc = sel_cap ? sel_cap * 2 : 32;
            SelItem *grown = realloc(selected, nc * sizeof(SelItem));
            if (!grown) break;
            selected = grown; sel_cap = nc;
        }
        selected[sel_len].entry = e;
        selected[sel_len].relative = NULL;
        if (mirrored_layout && e->relative && e->relative[0]) {
            selected[sel_len].relative = xstrdup(e->relative);
        }
        sel_len++;
    }
    free(filter);
    if (sel_len == 0) {
        free(selected);
        MessageBoxW(g_app.main, L"Add artwork entries first.", L"DS Style Card Companion", MB_OK);
        return;
    }
    /* Missing image check. */
    for (size_t i = 0; i < sel_len; i++) {
        CustomEntry *e = selected[i].entry;
        struct stat st;
        if (!e->image_path || !e->image_path[0] || stat(e->image_path, &st) != 0) {
            MessageBoxW(g_app.main, L"Set an image for each entry before building the art pack.",
                        L"DS Style Card Companion", MB_OK);
            for (size_t k = 0; k < sel_len; k++) free(selected[k].relative);
            free(selected);
            return;
        }
    }
    /* CUSTOM 256-file limits (non-mirrored only). */
    if (!mirrored_layout) {
        size_t counts[2] = {0, 0};
        for (size_t i = 0; i < sel_len; i++) {
            if (strcmp(selected[i].entry->size, "120x80") == 0) counts[0]++;
            else counts[1]++;
        }
        if (counts[0] > 256 || counts[1] > 256) {
            MessageBoxW(g_app.main,
                        L"Custom output exceeds the kernel's 256-file limit for a size. Use Mirrored output for ROM-matched artwork, or reduce the number of Custom entries.",
                        L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
            for (size_t k = 0; k < sel_len; k++) free(selected[k].relative);
            free(selected);
            return;
        }
    }
    /* Build tasks with duplicate-target check. */
    BuildTask *tasks = calloc(sel_len, sizeof(BuildTask));
    if (!tasks) {
        for (size_t k = 0; k < sel_len; k++) free(selected[k].relative);
        free(selected);
        return;
    }
    int duplicate = 0;
    for (size_t i = 0; i < sel_len && !duplicate; i++) {
        CustomEntry *e = selected[i].entry;
        long width = 80, height = 80;
        const char *folder = "IMGS2";
        if (strcmp(e->size, "120x80") == 0) { width = 120; height = 80; folder = "IMGS"; }
        char target[1024];
        if (selected[i].relative) {
            /* Mirror: relative dir + stem + .bmp */
            char *stem_source = xstrdup(selected[i].relative);
            /* Strip last extension from the basename portion. */
            char *base = strrchr(stem_source, '/');
            char *dot = base ? strrchr(base, '.') : strrchr(stem_source, '.');
            if (dot && dot != stem_source) *dot = '\0';
            snprintf(target, sizeof(target), "%s/%s.bmp", folder, stem_source);
            free(stem_source);
        } else {
            snprintf(target, sizeof(target), "%s/CUSTOM/%s.bmp", folder, e->new_code);
        }
        for (size_t j = 0; j < i; j++) {
            if (strcmp(tasks[j].target_relative, target) == 0 &&
                strcmp(tasks[j].size, e->size) == 0) {
                duplicate = 1;
            }
        }
        tasks[i].image_path = xstrdup(e->image_path);
        tasks[i].name = xstrdup(e->new_code);
        tasks[i].size = xstrdup(e->size);
        tasks[i].width = width;
        tasks[i].height = height;
        tasks[i].target_relative = xstrdup(target);
        tasks[i].mirrored = selected[i].relative != NULL;
        tasks[i].crop_json = xstrdup(e->crop_json ? e->crop_json : "null");
    }
    for (size_t k = 0; k < sel_len; k++) free(selected[k].relative);
    free(selected);
    if (duplicate) {
        MessageBoxW(g_app.main,
                    L"Two entries would write to the same artwork filename. Use mirrored folders or remove/rename the duplicate entry before building.",
                    L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
        for (size_t i = 0; i < sel_len; i++) {
            free(tasks[i].image_path); free(tasks[i].name); free(tasks[i].size);
            free(tasks[i].target_relative); free(tasks[i].crop_json);
        }
        free(tasks);
        return;
    }
    /* Run directory. */
    char run_dir[1024];
    {
        char stamp[64];
        time_t now = time(NULL);
        struct tm local_now;
        localtime_s(&local_now, &now);
        strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &local_now);
        snprintf(run_dir, sizeof(run_dir), "%s/DS Style Thumbnail Scraper Output/Thumbnail Packs/%s",
                 g_app.exe_dir, stamp);
        mkdirs_for(run_dir);
    }
    BuildJob *job = calloc(1, sizeof(BuildJob));
    if (!job) {
        for (size_t i = 0; i < sel_len; i++) {
            free(tasks[i].image_path); free(tasks[i].name); free(tasks[i].size);
            free(tasks[i].target_relative); free(tasks[i].crop_json);
        }
        free(tasks);
        return;
    }
    job->tasks = tasks;
    job->count = sel_len;
    job->run_dir = xstrdup(run_dir);
    job->layout_mirrored = mirrored_layout;
    EnableWindow(GetDlgItem(pane, IDC_C_BUILD), FALSE);
    g_app.build_thread = CreateThread(NULL, 0, build_thread, job, 0, NULL);
    if (!g_app.build_thread) {
        EnableWindow(GetDlgItem(pane, IDC_C_BUILD), TRUE);
    }
}

/* ------------------------------------------------------------------ */
/* GBA pack build                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    char *title;
    char *code;
} GbaEntry;

typedef struct {
    GbaEntry *entry;
    char *size_name;
    int rule_index; /* -1 none */
} GbaTask;

typedef struct {
    GbaTask *tasks;
    size_t count;
    GbaEntry *views; /* borrowed-entry views backing tasks[i].entry; freed by the worker */
    char *run_dir;
    char *provider;
    char *source;
} GbaBuildJob;

typedef struct { size_t made; size_t missed; char *run_dir; int cancelled; } GbaDone;

static char *read_file_text(const char *path, size_t *len_out) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    StrBuf sb = {0};
    char chunk[8192];
    size_t readn;
    while ((readn = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        for (size_t i = 0; i < readn; i++) {
            if (sb_putc(&sb, chunk[i]) != 0) { fclose(file); sb_free(&sb); return NULL; }
        }
    }
    fclose(file);
    if (len_out) *len_out = sb.len;
    if (!sb.buf) return xstrdup("");
    return sb.buf;
}

static int load_gba_library(GbaEntry **out_entries, size_t *out_count) {
    *out_entries = NULL;
    *out_count = 0;
    char cache_path[1024];
    snprintf(cache_path, sizeof(cache_path), "%s/libretro_nointro_gba_library.json", g_app.cache_dir);
    size_t len = 0;
    char *text = read_file_text(cache_path, &len);
    if (text) {
        DssccJson *root = NULL;
        if (dsscc_json_parse(text, len, &root, NULL, 0) == 0 && root &&
            root->type == DSSCC_JSON_ARRAY && root->len > 0) {
            GbaEntry *entries = calloc(root->len, sizeof(GbaEntry));
            int ok = entries != NULL;
            size_t count = 0;
            if (ok) {
                for (size_t i = 0; i < root->len; i++) {
                    const DssccJson *item = root->items[i];
                    const char *title = item ? dsscc_json_string(dsscc_json_get(item, "title")) : NULL;
                    const char *code = item ? dsscc_json_string(dsscc_json_get(item, "code")) : NULL;
                    if (!title || !title[0] || !code || strlen(code) != 4) { ok = 0; break; }
                    entries[count].title = xstrdup(title);
                    entries[count].code = xstrdup(code);
                    count++;
                }
            }
            dsscc_json_free(root);
            free(text);
            if (ok && count > 0) {
                *out_entries = entries;
                *out_count = count;
                return 0;
            }
            for (size_t i = 0; i < count; i++) { free(entries[i].title); free(entries[i].code); }
            free(entries);
        } else {
            dsscc_json_free(root);
            free(text);
        }
    }
    /* Fetch the No-Intro DAT and parse game blocks. */
    uint8_t *data = NULL;
    size_t data_len = 0;
    static const char *const headers[] = {"User-Agent", "DS Style Card Companion/2.0.10"};
    int rc = dsscc_winhttp_get(NULL,
        "https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/no-intro/Nintendo%20-%20Game%20Boy%20Advance.dat",
        headers, 1, &data, &data_len, NULL);
    if (rc != 0) return -1;
    /* Parse: find "game (" blocks ending with "\n)" */
    GbaEntry *entries = NULL;
    size_t count = 0, cap = 0;
    const char *p = (const char *)data;
    const char *end = p + data_len;
    while (p < end) {
        const char *game = strstr(p, "game");
        if (!game) break;
        const char *open = strchr(game, '(');
        if (!open) break;
        const char *close = strstr(open, "\n)");
        if (!close) break;
        /* Within block: name "..." and serial "XXXX" (first occurrences). */
        const char *name_at = NULL, *serial_at = NULL;
        for (const char *q = open; q < close; q++) {
            if (!name_at && strncmp(q, "name \"", 6) == 0) name_at = q + 6;
            if (!serial_at && strncmp(q, "serial \"", 8) == 0) serial_at = q + 8;
            if (name_at && serial_at) break;
        }
        if (name_at && serial_at && serial_at < close) {
            const char *name_end = name_at;
            while (name_end < close && *name_end != '"') {
                if (*name_end == '\\' && name_end + 1 < close) name_end++;
                name_end++;
            }
            size_t serial_len = 0;
            while (serial_at + serial_len < close && serial_at[serial_len] != '"') serial_len++;
            if (serial_len == 4 && name_end > name_at) {
                if (count == cap) {
                    size_t nc = cap ? cap * 2 : 1024;
                    GbaEntry *grown = realloc(entries, nc * sizeof(GbaEntry));
                    if (!grown) break;
                    entries = grown; cap = nc;
                }
                char *title = malloc((size_t)(name_end - name_at) + 1);
                /* DAT escapes: \" -> " and \\ -> \ (simple left-to-right). */
                size_t tlen = 0;
                for (const char *q = name_at; q < name_end; q++) {
                    if (*q == '\\' && q + 1 < name_end && (q[1] == '"' || q[1] == '\\')) q++;
                    title[tlen++] = *q;
                }
                title[tlen] = '\0';
                char *code = malloc(5);
                memcpy(code, serial_at, 4);
                code[4] = '\0';
                entries[count].title = title;
                entries[count].code = code;
                count++;
            }
        }
        p = close + 2;
    }
    free(data);
    if (count == 0) {
        free(entries);
        return -1;
    }
    /* Write JSON cache. */
    {
        StrBuf out = {0};
        sb_puts(&out, "[\n");
        for (size_t i = 0; i < count; i++) {
            sb_puts(&out, "  {\"title\": ");
            char *buf = out.buf; size_t l = out.len, c = out.cap;
            dsscc_json_escape_append(&buf, &l, &c, entries[i].title);
            out.buf = buf; out.len = l; out.cap = c;
            sb_puts(&out, ", \"code\": ");
            buf = out.buf; l = out.len; c = out.cap;
            dsscc_json_escape_append(&buf, &l, &c, entries[i].code);
            out.buf = buf; out.len = l; out.cap = c;
            sb_puts(&out, "}");
            if (i + 1 < count) sb_putc(&out, ',');
            sb_putc(&out, '\n');
        }
        sb_puts(&out, "]\n");
        if (out.buf) write_bytes_atomic_file(cache_path, (const uint8_t *)out.buf, out.len);
        sb_free(&out);
    }
    *out_entries = entries;
    *out_count = count;
    return 0;
}

static void free_gba_entries(GbaEntry *entries, size_t count) {
    if (!entries) return;
    for (size_t i = 0; i < count; i++) {
        free(entries[i].title);
        free(entries[i].code);
    }
    free(entries);
}

static DWORD WINAPI gba_build_thread(LPVOID param) {
    GbaBuildJob *job = (GbaBuildJob *)param;
    size_t made = 0, missed = 0;
    for (size_t i = 0; i < job->count; i++) {
        if (g_app.build_cancel) break;
        GbaTask *task = &job->tasks[i];
        GbaEntry *entry = task->entry;
        char heading[128];
        snprintf(heading, sizeof(heading), "Converting %zu of %zu: %s", i + 1, job->count, entry->title);
        post_progress(heading, (long)(45 + (i * 55) / (job->count ? job->count : 1)), 100, "");
        int is_rule = task->rule_index >= 0;
        ExceptionEntry *rule = is_rule ? &g_app.exceptions[task->rule_index] : NULL;
        DssccPixels source;
        memset(&source, 0, sizeof(source));
        int have_source = 0;
        if (rule && strcmp(rule->provider, "Local Image") == 0 && rule->local_path && rule->local_path[0]) {
            FILE *file = fopen(rule->local_path, "rb");
            if (file) {
                uint8_t *data = NULL;
                size_t len = 0, cap = 0;
                uint8_t chunk[65536];
                size_t readn;
                while ((readn = fread(chunk, 1, sizeof(chunk), file)) > 0) {
                    if (len + readn + 1 > cap) {
                        size_t nc = cap ? cap * 2 : 65536;
                        while (nc < len + readn + 1) nc *= 2;
                        uint8_t *grown = realloc(data, nc);
                        if (!grown) break;
                        data = grown; cap = nc;
                    }
                    memcpy(data + len, chunk, readn);
                    len += readn;
                }
                fclose(file);
                if (data && dsscc_wic_decode(data, len, &source) == 0) have_source = 1;
                free(data);
            }
        } else {
            const char *provider = is_rule ? rule->provider : job->provider;
            const char *source_label = is_rule && rule->source && rule->source[0] ? rule->source : job->source;
            const char *query = is_rule ? rule->title : entry->title;
            /* Local-pack priority for non-rule GBA builds. */
            int use_local = 0;
            HWND prio = GetDlgItem(g_app.panes[6], IDC_SET_LOCAL_PRIORITY);
            int local_priority = prio && SendMessageW(prio, BM_GETCHECK, 0, 0) == BST_CHECKED;
            DssccProviderResults results = {0};
            int rc = -1;
            if (!is_rule && local_priority && ensure_local_pack_loaded()) {
                rc = dsscc_local_pack_search(g_app.local_pack, entry->title, "Game Boy Advance", 1,
                                             &g_app.providers.regions, 1, &results);
            }
            if (rc != 0) {
                dsscc_provider_results_free(&results);
                memset(&results, 0, sizeof(results));
                rc = run_provider_search(provider, query, "Game Boy Advance", source_label, 1, &results);
                use_local = 0;
                (void)use_local;
            }
            if (rc == 0 && results.len > 0) {
                if (dsscc_wic_decode(results.items[0].image_data, results.items[0].image_len, &source) == 0) {
                    have_source = 1;
                }
            }
            dsscc_provider_results_free(&results);
        }
        if (!have_source) {
            missed++;
            continue;
        }
        long tw = 80, th = 80;
        if (task->size_name && strcmp(task->size_name, "120x80") == 0) { tw = 120; th = 80; }
        double zoom = 1.0, mx = 0.0, my = 0.0;
        if (is_rule && rule) parse_crop_values(rule->crop_json, &zoom, &mx, &my);
        DssccPixels thumb;
        memset(&thumb, 0, sizeof(thumb));
        int converted = dsscc_crop_image(&source, (uint32_t)tw, (uint32_t)th, zoom, mx, my, &thumb) == 0;
        dsscc_pixels_free(&source);
        if (!converted) {
            missed++;
            continue;
        }
        const char *folder_name = tw == 120 ? "IMGS" : "IMGS2";
        char target[1024];
        snprintf(target, sizeof(target), "%s/%s/%c/%c/%s.bmp", job->run_dir, folder_name,
                 entry->code[0], entry->code[1], entry->code);
        DssccImage image = {thumb.width, thumb.height, thumb.rgba};
        if (dsscc_write_bmp_file(&image, target, -1) == 0) made++;
        else missed++;
        dsscc_pixels_free(&thumb);
    }
    GbaDone *done = calloc(1, sizeof(GbaDone));
    if (done) {
        done->made = made;
        done->missed = missed;
        done->run_dir = job->run_dir;
        job->run_dir = NULL;
        done->cancelled = g_app.build_cancel;
        PostMessageW(g_app.main, WM_APP_BUILD_DONE, 1, (LPARAM)done);
    }
    for (size_t i = 0; i < job->count; i++) free(job->tasks[i].size_name);
    free(job->tasks);
    free(job->views);
    free(job->run_dir);
    free(job->provider);
    free(job->source);
    free(job);
    return 0;
}

static void start_gba_build(void) {
    HWND pane = g_app.panes[0];
    if (g_app.build_thread) return;
    /* Load library (fetch DAT on first use). */
    if (!g_app.gba_titles) {
        GbaEntry *entries = NULL;
        size_t count = 0;
        set_text(g_app.status, "Loading GBA library...");
        if (load_gba_library(&entries, &count) != 0) {
            MessageBoxW(g_app.main, L"Could not load the GBA library. Check the network connection and try again.",
                        L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
            return;
        }
        g_app.gba_titles = malloc(count * sizeof(char *));
        g_app.gba_codes = malloc(count * sizeof(char *));
        if (!g_app.gba_titles || !g_app.gba_codes) {
            free_gba_entries(entries, count);
            return;
        }
        for (size_t i = 0; i < count; i++) {
            g_app.gba_titles[i] = entries[i].title;
            g_app.gba_codes[i] = entries[i].code;
        }
        g_app.gba_len = count;
        free(entries);
        g_app.providers.gba_titles = (const char *const *)g_app.gba_titles;
        g_app.providers.gba_codes = (const char *const *)g_app.gba_codes;
        g_app.providers.gba_library_len = g_app.gba_len;
    }
    int selected_regions[4];
    selected_regions[0] = SendMessageW(GetDlgItem(pane, IDC_B_REGION_USA), BM_GETCHECK, 0, 0) == BST_CHECKED;
    selected_regions[1] = SendMessageW(GetDlgItem(pane, IDC_B_REGION_EU), BM_GETCHECK, 0, 0) == BST_CHECKED;
    selected_regions[2] = SendMessageW(GetDlgItem(pane, IDC_B_REGION_JP), BM_GETCHECK, 0, 0) == BST_CHECKED;
    selected_regions[3] = SendMessageW(GetDlgItem(pane, IDC_B_REGION_OTHER), BM_GETCHECK, 0, 0) == BST_CHECKED;
    int exceptions_only = SendMessageW(GetDlgItem(pane, IDC_B_EXC_ONLY), BM_GETCHECK, 0, 0) == BST_CHECKED;
    char *build_size = combo_text(GetDlgItem(pane, IDC_B_SIZE));
    GbaTask *tasks = NULL;
    size_t tasks_len = 0, tasks_cap = 0;
    for (size_t i = 0; i < g_app.gba_len; i++) {
        const char *title = g_app.gba_titles[i];
        char *cleaned = dsscc_clean_title(title);
        /* Matching rules. */
        int rule_indices[64];
        size_t rule_count = 0;
        int main_rule = -1;
        for (size_t r = 0; r < g_app.exceptions_len; r++) {
            char *rclean = dsscc_clean_title(g_app.exceptions[r].title);
            int same = rclean && cleaned && _stricmp(rclean, cleaned) == 0;
            free(rclean);
            if (!same) continue;
            if (rule_count < 64) rule_indices[rule_count] = (int)r;
            rule_count++;
            if (g_app.exceptions[r].size && build_size &&
                strcmp(g_app.exceptions[r].size, build_size) == 0) {
                main_rule = (int)r;
            }
        }
        free(cleaned);
        DssccStrSet regions;
        dsscc_strset_init(&regions);
        dsscc_title_regions(title, &regions);
        static const char *const names[] = {"USA", "Europe", "Japan", "Other"};
        int region_included = 0;
        for (int b = 0; b < 4; b++) {
            if (selected_regions[b] && dsscc_strset_contains(&regions, names[b])) region_included = 1;
        }
        dsscc_strset_free(&regions);
        if (!region_included && rule_count == 0) continue;
        /* Append helper inline. */
        struct TaskToAdd { const char *size; int rule; };
        struct TaskToAdd to_add[66];
        size_t to_add_len = 0;
        if (exceptions_only) {
            for (size_t r = 0; r < rule_count && r < 64; r++) {
                to_add[to_add_len].size = g_app.exceptions[rule_indices[r]].size;
                to_add[to_add_len].rule = rule_indices[r];
                to_add_len++;
            }
        } else if (!region_included) {
            for (size_t r = 0; r < rule_count && r < 64; r++) {
                to_add[to_add_len].size = g_app.exceptions[rule_indices[r]].size;
                to_add[to_add_len].rule = rule_indices[r];
                to_add_len++;
            }
        } else {
            to_add[to_add_len].size = build_size;
            to_add[to_add_len].rule = main_rule;
            to_add_len++;
            for (size_t r = 0; r < rule_count && r < 64; r++) {
                if (strcmp(g_app.exceptions[rule_indices[r]].size, build_size) != 0) {
                    to_add[to_add_len].size = g_app.exceptions[rule_indices[r]].size;
                    to_add[to_add_len].rule = rule_indices[r];
                    to_add_len++;
                }
            }
        }
        for (size_t t = 0; t < to_add_len; t++) {
            if (tasks_len == tasks_cap) {
                size_t nc = tasks_cap ? tasks_cap * 2 : 256;
                GbaTask *grown = realloc(tasks, nc * sizeof(GbaTask));
                if (!grown) break;
                tasks = grown; tasks_cap = nc;
            }
            GbaTask *task = &tasks[tasks_len++];
            /* Borrowed entry view: point at a GbaEntry view in a stable array.
             * We instead store index via a scratch entry array: simplest is
             * to reference gba_titles/gba_codes through a static thread-local
             * shim entry owned by the job (allocated below per task). */
            task->entry = NULL; /* filled after loop via index map below */
            task->size_name = xstrdup(to_add[t].size ? to_add[t].size : build_size);
            task->rule_index = to_add[t].rule;
            /* Stash library index in size_name-adjacent storage: reuse rule_index high bits? No:
             * we store index in a parallel array allocated with tasks. */
            (void)0;
            /* The entry pointer is reconstructed in the loop below. */
            /* Marker: encode index by stealing the entry pointer slot with a
             * tagged integer cast, fixed up right after this loop. */
            task->entry = (GbaEntry *)(INT_PTR)(i + 1);
        }
    }
    free(build_size);
    if (tasks_len == 0) {
        free(tasks);
        MessageBoxW(g_app.main, L"No matching games found for this build.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    /* Materialize borrowed GbaEntry views owned by the job. */
    GbaEntry *views = calloc(tasks_len, sizeof(GbaEntry));
    if (!views) {
        for (size_t i = 0; i < tasks_len; i++) free(tasks[i].size_name);
        free(tasks);
        return;
    }
    for (size_t i = 0; i < tasks_len; i++) {
        size_t lib_index = (size_t)(INT_PTR)tasks[i].entry - 1;
        views[i].title = g_app.gba_titles[lib_index];
        views[i].code = g_app.gba_codes[lib_index];
        tasks[i].entry = &views[i];
    }
    /* Ownership of views[] transfers to the job; the worker frees it after
     * the last task (entries borrow g_app strings, which outlive the build). */
    char run_dir[1024];
    {
        char stamp[64];
        time_t now = time(NULL);
        struct tm local_now;
        localtime_s(&local_now, &now);
        strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &local_now);
        snprintf(run_dir, sizeof(run_dir), "%s/DS Style Thumbnail Scraper Output/Thumbnail Packs/%s",
                 g_app.exe_dir, stamp);
        mkdirs_for(run_dir);
    }
    GbaBuildJob *job = calloc(1, sizeof(GbaBuildJob));
    if (!job) {
        for (size_t i = 0; i < tasks_len; i++) free(tasks[i].size_name);
        free(tasks);
        free(views);
        return;
    }
    job->tasks = tasks;
    job->count = tasks_len;
    job->views = views;
    job->run_dir = xstrdup(run_dir);
    job->provider = combo_text(GetDlgItem(pane, IDC_B_PROVIDER));
    char *source_label = combo_text(GetDlgItem(pane, IDC_B_SOURCE));
    job->source = xstrdup(source_label && strcmp(source_label, "Gameplay Screenshot") == 0
                              ? "Named_Snaps"
                              : (source_label && strcmp(source_label, "Title Screen") == 0
                                     ? "Named_Titles" : "Named_Boxarts"));
    free(source_label);
    g_app.build_cancel = 0;
    EnableWindow(GetDlgItem(pane, IDC_B_BUILD), FALSE);
    EnableWindow(GetDlgItem(pane, IDC_B_CANCEL), TRUE);
    g_app.build_thread = CreateThread(NULL, 0, gba_build_thread, job, 0, NULL);
    if (!g_app.build_thread) {
        EnableWindow(GetDlgItem(pane, IDC_B_BUILD), TRUE);
        EnableWindow(GetDlgItem(pane, IDC_B_CANCEL), FALSE);
        for (size_t i = 0; i < tasks_len; i++) free(tasks[i].size_name);
        free(tasks);
        free(views);
        free(job->run_dir);
        free(job->provider);
        free(job->source);
        free(job);
    }
}

static void apply_gba_done(void *opaque) {
    GbaDone *done = (GbaDone *)opaque;
    g_app.build_thread = NULL;
    EnableWindow(GetDlgItem(g_app.panes[0], IDC_B_BUILD), TRUE);
    EnableWindow(GetDlgItem(g_app.panes[0], IDC_B_CANCEL), FALSE);
    char status[512];
    snprintf(status, sizeof(status), "%s. Created %zu thumbnails. %zu could not be found. Output: %s",
             done->cancelled ? "Cancelled" : "Success", done->made, done->missed,
             done->run_dir ? done->run_dir : "");
    set_text(g_app.status, status);
    wchar_t *wide = utf8_to_wide(status);
    MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion", MB_OK);
    free(wide);
    free(done->run_dir);
    free(done);
}

/* ------------------------------------------------------------------ */
/* Pane construction                                                   */
/* ------------------------------------------------------------------ */

static void build_search_pane(HWND pane) {
    int y = 14;
    make_label("Artwork Source", 14, y, 200, 20, pane, -1); y += 24;
    HWND provider = make_combo(14, y, 220, pane, IDC_S_PROVIDER);
    combo_add(provider, "Libretro");
    combo_add(provider, "Local Pack");
    combo_add(provider, "TheGamesDB");
    combo_add(provider, "ScreenScraper");
    combo_add(provider, "IGDB");
    SendMessageW(provider, CB_SETCURSEL, 0, 0);
    y += 34;
    make_label("System", 14, y, 200, 20, pane, -1); y += 24;
    HWND system = make_combo(14, y, 220, pane, IDC_S_SYSTEM);
    size_t count = 0;
    const DssccSystemInfo *systems = dsscc_systems(&count);
    for (size_t i = 0; i < count; i++) combo_add(system, systems[i].name);
    SendMessageW(system, CB_SETCURSEL, 0, 0);
    y += 34;
    make_label("Artwork Type", 14, y, 200, 20, pane, -1); y += 24;
    HWND source = make_combo(14, y, 220, pane, IDC_S_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    y += 34;
    make_button("Choose Local Pack...", 14, y, 220, 28, pane, IDC_S_LOCALPACK_BROWSE_2);
    y += 40;
    make_label("Thumbnail Size", 14, y, 200, 20, pane, -1); y += 24;
    HWND size_combo = make_combo(14, y, 220, pane, IDC_S_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    y += 40;
    make_label("Game", 14, y, 200, 20, pane, -1); y += 24;
    make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
                 14, y, 220, 24, pane, IDC_S_QUERY);
    y += 34;
    make_button("Search Artwork", 14, y, 220, 32, pane, IDC_S_SEARCH);
    y += 44;
    make_button("Use Local Image...", 14, y, 220, 28, pane, IDC_S_LOCAL);
    y += 36;
    make_button("Add to Custom Pack", 14, y, 220, 28, pane, IDC_S_ADD_CUSTOM);
    y += 36;
    make_button("Add GBA Exception", 14, y, 220, 28, pane, IDC_S_ADD_EXCEPTION);

    make_label(g_app.local_pack_path && g_app.local_pack_path[0] ? g_app.local_pack_path
                                                                 : "No local pack selected",
               14, y + 36, 220, 40, pane, IDC_S_LOCALPACK_LABEL);

    /* Preview + crop controls. */
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 290, 40, 430, 300, pane, IDC_S_PREVIEW);
    make_label("Crop", 290, 356, 430, 20, pane, -1);
    const char *labels[] = {"Zoom", "Move X", "Move Y"};
    int ids[] = {IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY};
    for (int i = 0; i < 3; i++) {
        int x = 290 + i * 147;
        make_label(labels[i], x, 382, 130, 18, pane, -1);
        HWND slider = make_control(L"msctls_trackbar32", L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_AUTOTICKS,
                                   x, 402, 130, 28, pane, ids[i]);
        if (i == 0) {
            SendMessageW(slider, TBM_SETRANGEMIN, TRUE, 100);
            SendMessageW(slider, TBM_SETRANGEMAX, TRUE, 300);
            SendMessageW(slider, TBM_SETPOS, TRUE, 100);
        } else {
            SendMessageW(slider, TBM_SETRANGEMIN, TRUE, 0);
            SendMessageW(slider, TBM_SETRANGEMAX, TRUE, 200);
            SendMessageW(slider, TBM_SETPOS, TRUE, 100);
        }
    }
    make_label("Search Results", 750, 40, 380, 20, pane, -1);
    make_control(L"LISTBOX", L"",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | LBS_NOTIFY | LBS_HASSTRINGS | WS_VSCROLL,
                 750, 64, 380, 300, pane, IDC_S_RESULTS);
}

static void build_gba_pane(HWND pane) {
    int y = 14;
    make_label("Artwork Source", 14, y, 240, 20, pane, -1); y += 24;
    HWND provider = make_combo(14, y, 240, pane, IDC_B_PROVIDER);
    combo_add(provider, "Libretro");
    combo_add(provider, "Local Pack");
    combo_add(provider, "TheGamesDB");
    combo_add(provider, "ScreenScraper");
    combo_add(provider, "IGDB");
    SendMessageW(provider, CB_SETCURSEL, 0, 0);
    y += 34;
    make_label("Artwork Type", 14, y, 240, 20, pane, -1); y += 24;
    HWND source = make_combo(14, y, 240, pane, IDC_B_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    y += 38;
    make_label("ROM Regions", 14, y, 240, 20, pane, -1); y += 24;
    const char *region_names[] = {"USA", "Europe", "Japan", "Other"};
    int region_ids[] = {IDC_B_REGION_USA, IDC_B_REGION_EU, IDC_B_REGION_JP, IDC_B_REGION_OTHER};
    for (int i = 0; i < 4; i++) {
        wchar_t *wide = utf8_to_wide(region_names[i]);
        HWND check = make_control(L"BUTTON", wide ? wide : L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  14, y, 240, 22, pane, region_ids[i]);
        free(wide);
        SendMessageW(check, BM_SETCHECK, BST_CHECKED, 0);
        y += 24;
    }
    y += 8;
    HWND exc_only = make_control(L"BUTTON", L"Exceptions only",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 14, y, 240, 22, pane, IDC_B_EXC_ONLY);
    (void)exc_only;
    y += 34;
    make_label("Thumbnail Size", 14, y, 240, 20, pane, -1); y += 24;
    HWND size_combo = make_combo(14, y, 240, pane, IDC_B_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    y += 44;
    make_button("Build GBA Pack", 14, y, 240, 36, pane, IDC_B_BUILD);
    y += 48;
    HWND cancel = make_button("Cancel", 14, y, 240, 32, pane, IDC_B_CANCEL);
    EnableWindow(cancel, FALSE);
    make_label("Builds a complete GBA thumbnail pack from the No-Intro library. "
               "Artwork is fetched from the selected provider (Libretro by default) "
               "and written as kernel BMPs under the output folder.",
               290, 14, 700, 60, pane, -1);
}

static void build_custom_pane(HWND pane) {
    make_label("Custom Art entries", 14, 14, 500, 20, pane, -1);
    make_control(L"LISTBOX", L"",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | LBS_NOTIFY | LBS_HASSTRINGS | WS_VSCROLL,
                 14, 40, 560, 320, pane, IDC_C_LIST);
    make_label("Name", 20, 376, 60, 20, pane, -1);
    make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
                 84, 374, 240, 24, pane, IDC_C_NAME);
    HWND size_combo = make_combo(334, 374, 110, pane, IDC_C_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    make_button("Add Name", 454, 372, 120, 28, pane, IDC_C_ADD_NAME);
    make_button("Remove Selected", 20, 412, 180, 28, pane, IDC_C_REMOVE);
    make_label("Output Layout", 220, 412, 110, 20, pane, -1);
    HWND layout = make_combo(334, 412, 140, pane, IDC_C_LAYOUT);
    combo_add(layout, "Mirrored");
    combo_add(layout, "Custom");
    SendMessageW(layout, CB_SETCURSEL, 0, 0);
    make_label("System Filter", 20, 452, 120, 20, pane, -1);
    HWND filter_combo = make_combo(150, 452, 220, pane, IDC_C_SYSTEM_FILTER);
    combo_add(filter_combo, "All");
    SendMessageW(filter_combo, CB_SETCURSEL, 0, 0);
    make_button("Build Art Pack", 390, 448, 184, 32, pane, IDC_C_BUILD);

    /* SD scan controls (right column). */
    int x = 620;
    make_label("Scan SD Card", x, 14, 400, 22, pane, -1);
    make_label("Artwork Type", x, 44, 200, 20, pane, -1);
    HWND source = make_combo(x, 68, 300, pane, IDC_C_SCAN_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    HWND c80 = make_control(L"BUTTON", L"Square, 80x80",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                            x, 108, 240, 22, pane, IDC_C_SCAN_80);
    SendMessageW(c80, BM_SETCHECK, BST_CHECKED, 0);
    HWND c120 = make_control(L"BUTTON", L"Wide, 120x80",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, 134, 240, 22, pane, IDC_C_SCAN_120);
    SendMessageW(c120, BM_SETCHECK, 0, 0);
    HWND cgba = make_control(L"BUTTON", L"Include Game Boy Advance files",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, 164, 320, 22, pane, IDC_C_SCAN_GBA);
    (void)cgba;
    HWND chash = make_control(L"BUTTON", L"Use ROM hashes if name searches fail (slower; reads ROM files)",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                              x, 192, 420, 22, pane, IDC_C_SCAN_HASH);
    (void)chash;
    HWND caut = make_control(L"BUTTON", L"Try fallback providers automatically if artwork cannot be downloaded",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, 220, 480, 22, pane, IDC_C_SCAN_AUTO);
    (void)caut;
    make_button("Scan SD Card...", x, 256, 200, 34, pane, IDC_C_SCAN);
    HWND cancel = make_button("Cancel Scan", x + 214, 256, 140, 34, pane, IDC_C_SCAN_CANCEL);
    EnableWindow(cancel, FALSE);
    make_button("Choose Local Pack...", x, 306, 240, 30, pane, IDC_C_LOCALPACK);
    make_label("Search order: Libretro -> TheGamesDB -> ScreenScraper -> IGDB. "
               "Mirrored artwork follows ROM folders under IMGS and IMGS2.",
               x, 350, 500, 44, pane, -1);
}

static void build_exceptions_pane(HWND pane) {
    make_label("GBA Exceptions", 14, 14, 400, 22, pane, -1);
    make_control(L"LISTBOX", L"",
                 WS_CHILD | WS_VISIBLE | WS_BORDER | LBS_HASSTRINGS | WS_VSCROLL,
                 14, 44, 800, 300, pane, IDC_X_LIST);
    make_label("Exceptions pin a specific provider/comment crop for a GBA title. "
               "Add them from the Search tab while the intended artwork is selected.",
               14, 360, 800, 44, pane, IDC_X_NOTE);
}

static void build_esv_pane(HWND pane) {
    make_label("ESV <-> SAV Conversion", 14, 14, 500, 22, pane, -1);
    make_label("SAVER folder", 14, 48, 100, 20, pane, -1);
    make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP,
                 120, 46, 460, 24, pane, IDC_E_FOLDER);
    make_button("Choose SD Root...", 592, 44, 160, 28, pane, IDC_E_BROWSE);
    make_button("Refresh Scan", 764, 44, 140, 28, pane, IDC_E_REFRESH);
    make_control(L"LISTBOX", L"",
                 WS_CHILD | WS_VISIBLE | WS_BORDER | LBS_HASSTRINGS | WS_VSCROLL |
                 LBS_NOTIFY | LBS_EXTENDEDSEL,
                 14, 86, 890, 280, pane, IDC_E_LIST);
    HWND sav_btn = make_button("Convert ESV -> SAV", 14, 384, 240, 32, pane, IDC_E_TO_SAV);
    HWND esv_btn = make_button("Convert SAV -> ESV", 270, 384, 240, 32, pane, IDC_E_TO_ESV);
    EnableWindow(sav_btn, FALSE);
    EnableWindow(esv_btn, FALSE);
    make_label("SAVER folder not found; choose an SD card root.",
               14, 430, 800, 40, pane, IDC_E_STATUS);
}

static void build_converter_pane(HWND pane) {
    int y = 14;
    make_label("Source", 14, y, 200, 20, pane, -1); y += 24;
    make_button("Import Image...", 14, y, 220, 30, pane, IDC_I_IMPORT); y += 40;
    make_label("No image imported.", 14, y, 240, 40, pane, IDC_I_SOURCE); y += 48;
    make_label("Output Size", 14, y, 200, 20, pane, -1); y += 24;
    HWND size_combo = make_combo(14, y, 220, pane, IDC_I_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    y += 40;
    make_label("Crop", 14, y, 200, 20, pane, -1); y += 24;
    const char *labels[] = {"Zoom", "Move X", "Move Y"};
    int ids[] = {IDC_I_ZOOM, IDC_I_MOVEX, IDC_I_MOVEY};
    for (int i = 0; i < 3; i++) {
        make_label(labels[i], 14, y, 200, 18, pane, -1); y += 20;
        HWND slider = make_control(L"msctls_trackbar32", L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_AUTOTICKS,
                                   14, y, 220, 28, pane, ids[i]);
        if (i == 0) {
            SendMessageW(slider, TBM_SETRANGEMIN, TRUE, 100);
            SendMessageW(slider, TBM_SETRANGEMAX, TRUE, 300);
            SendMessageW(slider, TBM_SETPOS, TRUE, 100);
        } else {
            SendMessageW(slider, TBM_SETRANGEMIN, TRUE, 0);
            SendMessageW(slider, TBM_SETRANGEMAX, TRUE, 200);
            SendMessageW(slider, TBM_SETPOS, TRUE, 100);
        }
        y += 38;
    }
    make_button("Reset Crop", 14, y, 220, 28, pane, IDC_I_RESET); y += 40;
    make_button("Export .bmp...", 14, y, 220, 34, pane, IDC_I_EXPORT);
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 290, 40, 430, 300, pane, IDC_I_PREVIEW);
    make_label("Import an image to begin.", 290, 356, 500, 40, pane, IDC_I_INFO);
}

static void build_settings_pane(HWND pane) {
    int y = 14;
    make_label("Provider Credentials", 14, y, 400, 22, pane, -1); y += 30;
    struct { const char *label; int id; } fields[] = {
        {"TheGamesDB API key", IDC_SET_TGDB},
        {"ScreenScraper Developer ID", IDC_SET_SS_ID},
        {"ScreenScraper Developer Password", IDC_SET_SS_PASS},
        {"ScreenScraper Username (optional)", IDC_SET_SS_USER},
        {"ScreenScraper Password (optional)", IDC_SET_SS_USERPASS},
        {"IGDB Client ID", IDC_SET_IGDB_ID},
        {"IGDB Client Secret", IDC_SET_IGDB_SECRET},
        {"IGDB Access Token (legacy)", IDC_SET_IGDB_TOKEN},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        make_label(fields[i].label, 14, y, 320, 20, pane, -1); y += 22;
        DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
        if (strstr(fields[i].label, "Password") || strstr(fields[i].label, "Secret") ||
            strstr(fields[i].label, "Token") || strstr(fields[i].label, "API key")) {
            style |= ES_PASSWORD;
        }
        make_control(L"EDIT", L"", style, 14, y, 420, 24, pane, fields[i].id);
        y += 34;
    }
    make_button("Test TheGamesDB", 14, y, 150, 28, pane, IDC_SET_TEST_TGDB);
    make_button("Test ScreenScraper", 174, y, 170, 28, pane, IDC_SET_TEST_SS);
    make_button("Test IGDB", 354, y, 130, 28, pane, IDC_SET_TEST_IGDB);
    y += 48;
    make_label("Local Artwork Pack", 14, y, 400, 20, pane, -1); y += 24;
    make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP,
                 14, y, 420, 24, pane, IDC_SET_LOCALPACK);
    make_button("Browse...", 444, y, 120, 26, pane, IDC_SET_LOCALPACK_BROWSE);
    y += 36;
    HWND prio = make_control(L"BUTTON", L"Prefer matching local-pack art over caches and online results",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             14, y, 560, 22, pane, IDC_SET_LOCAL_PRIORITY);
    (void)prio;
    y += 40;
    make_button("Save Settings", 14, y, 180, 34, pane, IDC_SET_SAVE);
}

static LRESULT CALLBACK pane_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        RECT rect;
        GetClientRect(hwnd, &rect);
        HBRUSH brush = CreateSolidBrush(RGB(21, 34, 53));
        FillRect((HDC)wp, &rect, brush);
        DeleteObject(brush);
        return 1;
    }
    /* Controls inside a pane send notifications to the pane, not the main
     * window; Win32 does not bubble them, so forward the ones the main
     * window proc handles. Without this every pane button is dead. */
    if (msg == WM_COMMAND || msg == WM_NOTIFY || msg == WM_HSCROLL ||
        msg == WM_VSCROLL || msg == WM_DRAWITEM) {
        HWND parent = GetParent(hwnd);
        if (parent) return SendMessageW(parent, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void fill_settings_controls(void) {
    HWND pane = g_app.panes[6];
    struct { int id; char **slot; } fields[] = {
        {IDC_SET_TGDB, &g_app.cred_tgdb},
        {IDC_SET_SS_ID, &g_app.cred_ss_id},
        {IDC_SET_SS_PASS, &g_app.cred_ss_pass},
        {IDC_SET_SS_USER, &g_app.cred_ss_user},
        {IDC_SET_SS_USERPASS, &g_app.cred_ss_pass2},
        {IDC_SET_IGDB_ID, &g_app.cred_igdb_id},
        {IDC_SET_IGDB_SECRET, &g_app.cred_igdb_secret},
        {IDC_SET_IGDB_TOKEN, &g_app.cred_igdb_token},
        {IDC_SET_LOCALPACK, &g_app.local_pack_path},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        set_text(GetDlgItem(pane, fields[i].id), *fields[i].slot ? *fields[i].slot : "");
    }
    const DssccJson *root = g_app.settings_root;
    int prio = root && dsscc_json_get(root, "local_pack_priority") &&
               dsscc_json_get(root, "local_pack_priority")->type == DSSCC_JSON_BOOL &&
               dsscc_json_get(root, "local_pack_priority")->boolean;
    SendMessageW(GetDlgItem(pane, IDC_SET_LOCAL_PRIORITY), BM_SETCHECK,
                 prio ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void read_settings_controls(void) {
    HWND pane = g_app.panes[6];
    struct { int id; char **slot; } fields[] = {
        {IDC_SET_TGDB, &g_app.cred_tgdb},
        {IDC_SET_SS_ID, &g_app.cred_ss_id},
        {IDC_SET_SS_PASS, &g_app.cred_ss_pass},
        {IDC_SET_SS_USER, &g_app.cred_ss_user},
        {IDC_SET_SS_USERPASS, &g_app.cred_ss_pass2},
        {IDC_SET_IGDB_ID, &g_app.cred_igdb_id},
        {IDC_SET_IGDB_SECRET, &g_app.cred_igdb_secret},
        {IDC_SET_IGDB_TOKEN, &g_app.cred_igdb_token},
        {IDC_SET_LOCALPACK, &g_app.local_pack_path},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        char *value = get_text(GetDlgItem(pane, fields[i].id));
        set_owned(fields[i].slot, value);
        free(value);
    }
    providers_sync_credentials();
}

/* ------------------------------------------------------------------ */
/* ESV <-> SAV listing and conversion                                  */
/* ------------------------------------------------------------------ */

static const char *esv_base_name(const char *path) {
    const char *base = path;
    const char *slash = strrchr(path, '\\');
    const char *fwd = strrchr(path, '/');
    if (fwd && (!slash || fwd > slash)) slash = fwd;
    if (slash) base = slash + 1;
    return base;
}

static char *esv_dir_name(const char *path) {
    const char *base = esv_base_name(path);
    size_t len = (size_t)(base - path);
    while (len > 0 && (path[len - 1] == '\\' || path[len - 1] == '/')) {
        if (len == 1) break; /* keep a bare root slash */
        len--;
    }
    if (len == 0) return xstrdup(".");
    char *dir = malloc(len + 1);
    if (!dir) return NULL;
    memcpy(dir, path, len);
    dir[len] = '\0';
    return dir;
}

static char *esv_stem_of(const char *path) {
    const char *base = esv_base_name(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return xstrdup(base);
    size_t len = (size_t)(dot - base);
    char *stem = malloc(len + 1);
    if (!stem) return NULL;
    memcpy(stem, base, len);
    stem[len] = '\0';
    return stem;
}

static char *esv_join_path(const char *dir, const char *name) {
    size_t ld = strlen(dir), ln = strlen(name);
    int slash = ld == 0 || (dir[ld - 1] != '\\' && dir[ld - 1] != '/');
    char *out = malloc(ld + ln + 2);
    if (!out) return NULL;
    memcpy(out, dir, ld);
    size_t pos = ld;
    if (slash) out[pos++] = '\\';
    memcpy(out + pos, name, ln + 1);
    return out;
}

static int esv_is_dir(const char *path) {
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static int esv_file_exists(const char *path) {
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static int esv_has_suffix(const char *path, const char *suffix) {
    const char *base = esv_base_name(path);
    const char *dot = strrchr(base, '.');
    return dot && _stricmp(dot, suffix) == 0;
}

static int esv_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static char *esv_with_esv_suffix(const char *path) {
    const char *base = esv_base_name(path);
    const char *dot = strrchr(base, '.');
    size_t stem_len = (dot && dot != base) ? (size_t)(dot - path) : strlen(path);
    char *out = malloc(stem_len + 5);
    if (!out) return NULL;
    memcpy(out, path, stem_len);
    memcpy(out + stem_len, ".esv", 5);
    return out;
}

static char *esv_trimmed(const char *text) {
    const char *start = text ? text : "";
    while (*start && isspace((unsigned char)*start)) start++;
    size_t len = strlen(start);
    while (len > 0 && isspace((unsigned char)start[len - 1])) len--;
    char *out = malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, start, len);
    out[len] = '\0';
    return out;
}

static char **esv_selected_files(size_t *count_out) {
    *count_out = 0;
    HWND list = GetDlgItem(g_app.panes[4], IDC_E_LIST);
    if (!list) return NULL;
    int total = (int)SendMessageW(list, LB_GETCOUNT, 0, 0);
    if (total <= 0) return NULL;
    int *selected = malloc((size_t)total * sizeof(int));
    if (!selected) return NULL;
    int count = (int)SendMessageW(list, LB_GETSELITEMS, (WPARAM)total, (LPARAM)selected);
    if (count <= 0) {
        free(selected);
        return NULL;
    }
    char **files = calloc((size_t)count, sizeof(char *));
    if (!files) {
        free(selected);
        return NULL;
    }
    size_t filled = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)SendMessageW(list, LB_GETTEXTLEN, (WPARAM)selected[i], 0);
        if (len < 0) continue;
        wchar_t *wide = malloc(((size_t)len + 1) * sizeof(wchar_t));
        if (!wide) continue;
        SendMessageW(list, LB_GETTEXT, (WPARAM)selected[i], (LPARAM)wide);
        char *utf8 = wide_to_utf8(wide);
        free(wide);
        if (utf8) files[filled++] = utf8;
    }
    free(selected);
    if (filled == 0) {
        free(files);
        return NULL;
    }
    *count_out = filled;
    return files;
}

static void esv_free_files(char **files, size_t count) {
    if (!files) return;
    for (size_t i = 0; i < count; i++) free(files[i]);
    free(files);
}

static void esv_update_buttons(void) {
    HWND pane = g_app.panes[4];
    if (!pane) return;
    int has_esv = 0, has_sav = 0;
    if (!g_app.esv_running) {
        size_t count = 0;
        char **files = esv_selected_files(&count);
        for (size_t i = 0; i < count; i++) {
            if (esv_has_suffix(files[i], ".esv")) has_esv = 1;
            else if (esv_has_suffix(files[i], ".sav")) has_sav = 1;
        }
        esv_free_files(files, count);
    }
    HWND extract_btn = GetDlgItem(pane, IDC_E_TO_SAV);
    HWND build_btn = GetDlgItem(pane, IDC_E_TO_ESV);
    if (extract_btn) EnableWindow(extract_btn, has_esv && !has_sav);
    if (build_btn) EnableWindow(build_btn, has_sav);
}

typedef struct {
    HWND list;
    size_t esv_count;
    size_t sav_count;
} EsvWalkCtx;

/* Direct children only, matching the Python scan: prune subdirectories. */
static int esv_walk_cb(void *ctx, const char *path, int is_dir) {
    EsvWalkCtx *walk = (EsvWalkCtx *)ctx;
    if (is_dir) return 1;
    int is_esv = esv_has_suffix(path, ".esv");
    int is_sav = esv_has_suffix(path, ".sav");
    if (!is_esv && !is_sav) return 0;
    if (is_esv) walk->esv_count++;
    else walk->sav_count++;
    wchar_t *wide = utf8_to_wide(path);
    if (wide) {
        SendMessageW(walk->list, LB_ADDSTRING, 0, (LPARAM)wide);
        free(wide);
    }
    return 0;
}

static void refresh_esv_list(void) {
    HWND pane = g_app.panes[4];
    if (!pane) return;
    HWND list = GetDlgItem(pane, IDC_E_LIST);
    HWND folder_edit = GetDlgItem(pane, IDC_E_FOLDER);
    char *folder = folder_edit ? esv_trimmed(get_text(folder_edit)) : NULL;
    if (folder_edit && !folder) folder = xstrdup("");
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    EsvWalkCtx walk = {0};
    walk.list = list;
    int found = folder && folder[0] && esv_is_dir(folder);
    if (found) dsscc_walk_tree(folder, esv_walk_cb, &walk);
    if (!found) {
        set_text(GetDlgItem(pane, IDC_E_STATUS),
                 "SAVER folder not found; choose an SD card root.");
    } else {
        char status[256];
        snprintf(status, sizeof(status), "Found %zu ESV and %zu SAV files.",
                 walk.esv_count, walk.sav_count);
        set_text(GetDlgItem(pane, IDC_E_STATUS), status);
    }
    free(folder);
    esv_update_buttons();
}

static void esv_append_failure(StrBuf *failures, int *failure_count, const char *line) {
    if (sb_puts(failures, line) != 0) return;
    sb_putc(failures, '\n');
    (*failure_count)++;
}

typedef struct {
    char *status;
    char *failures; /* newline-joined lines, or NULL */
    char *error;
} EsvDone;

static void esv_post_done(const char *status, const char *failures, const char *error) {
    EsvDone *done = calloc(1, sizeof(EsvDone));
    if (!done) return;
    done->status = xstrdup(status ? status : "");
    done->failures = failures && failures[0] ? xstrdup(failures) : NULL;
    done->error = error && error[0] ? xstrdup(error) : NULL;
    PostMessageW(g_app.main, WM_APP_ESV_DONE, 0, (LPARAM)done);
}

static void apply_esv_done(EsvDone *done) {
    HWND pane = g_app.panes[4];
    g_app.esv_running = 0;
    if (pane) {
        EnableWindow(GetDlgItem(pane, IDC_E_BROWSE), TRUE);
        EnableWindow(GetDlgItem(pane, IDC_E_REFRESH), TRUE);
    }
    refresh_esv_list();
    if (pane && done->status && done->status[0]) {
        set_text(GetDlgItem(pane, IDC_E_STATUS), done->status);
    }
    esv_update_buttons();
    if (done->error) {
        char text[1536];
        snprintf(text, sizeof(text), "Save conversion failed:\n%s", done->error);
        wchar_t *wide = utf8_to_wide(text);
        MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion",
                    MB_OK | MB_ICONERROR);
        free(wide);
    } else if (done->failures) {
        /* Mirror the Python warning: status plus the first 12 failures. */
        StrBuf text = {0};
        sb_puts(&text, done->status ? done->status : "");
        sb_puts(&text, "\n\n");
        int shown = 0;
        const char *cursor = done->failures;
        while (*cursor && shown < 12) {
            const char *newline = strchr(cursor, '\n');
            size_t line_len = newline ? (size_t)(newline - cursor) : strlen(cursor);
            for (size_t i = 0; i < line_len; i++) sb_putc(&text, cursor[i]);
            if (newline) sb_putc(&text, '\n');
            shown++;
            cursor = newline ? newline + 1 : cursor + line_len;
        }
        wchar_t *wide = utf8_to_wide(text.buf ? text.buf : "");
        MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion",
                    MB_OK | MB_ICONWARNING);
        free(wide);
        sb_free(&text);
    }
    free(done->status);
    free(done->failures);
    free(done->error);
    free(done);
}

static int esv_begin_conversion(const char *heading) {
    if (g_app.esv_running) return 0;
    g_app.esv_running = 1;
    HWND pane = g_app.panes[4];
    if (pane) {
        EnableWindow(GetDlgItem(pane, IDC_E_BROWSE), FALSE);
        EnableWindow(GetDlgItem(pane, IDC_E_REFRESH), FALSE);
        set_text(GetDlgItem(pane, IDC_E_STATUS), heading);
    }
    esv_update_buttons();
    post_progress("ESV <-> SAV Conversion", 0, 1, heading);
    return 1;
}

static int esv_confirm_conversion(HWND owner) {
    return MessageBoxW(owner,
                       L"Save conversion can lose data, especially when overwriting or merging. "
                       L"RTC data is not preserved between SAV and ESV files. Back up your .sav and .esv files "
                       L"before continuing. Proceed?",
                       L"DS Style Card Companion", MB_YESNO | MB_ICONWARNING) == IDYES;
}

typedef struct {
    char **files;
    size_t count;
} EsvExtractJob;

static DWORD WINAPI esv_extract_thread(LPVOID param) {
    EsvExtractJob *job = (EsvExtractJob *)param;
    StrBuf failures = {0};
    int failure_count = 0;
    size_t converted = 0;
    char err[512];
    char line[1200];
    for (size_t i = 0; i < job->count; i++) {
        const char *path = job->files[i];
        post_progress("ESV <-> SAV Conversion", (long)i, (long)job->count,
                      esv_base_name(path));
        err[0] = '\0';
        uint8_t *data = NULL;
        size_t len = 0;
        if (dsscc_read_bounded_file(path, DSSCC_MAX_ARCHIVE_INPUT_SIZE, "The ESV archive",
                                    &data, &len, err, sizeof(err)) != 0) {
            snprintf(line, sizeof(line), "%s: %s", esv_base_name(path), err);
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        DssccGoombaSaves saves = {0};
        int extract_rc = dsscc_extract_goomba_saves(data, len, &saves, err, sizeof(err));
        free(data);
        if (extract_rc != 0) {
            snprintf(line, sizeof(line), "%s: %s", esv_base_name(path), err);
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        char *archive_stem = esv_stem_of(path);
        char *dir = esv_dir_name(path);
        for (size_t s = 0; s < saves.len; s++) {
            DssccGoombaSave *save = &saves.items[s];
            char dest_name[1100];
            if (saves.len == 1) {
                snprintf(dest_name, sizeof(dest_name), "%s.sav",
                         archive_stem ? archive_stem : "");
            } else {
                char *title_filename = dsscc_save_filename(save->title);
                int duplicates = 0;
                for (size_t k = 0; k < saves.len; k++) {
                    char *other = dsscc_save_filename(saves.items[k].title);
                    if (other && title_filename && esv_ieq(other, title_filename)) duplicates++;
                    free(other);
                }
                size_t core_len = title_filename ? strlen(title_filename) : 0;
                if (core_len >= 4 && _stricmp(title_filename + core_len - 4, ".sav") == 0) {
                    core_len -= 4;
                }
                if (duplicates > 1) {
                    snprintf(dest_name, sizeof(dest_name), "%s_%.*s_%08X.sav",
                             archive_stem ? archive_stem : "", (int)core_len,
                             title_filename ? title_filename : "", save->checksum);
                } else {
                    snprintf(dest_name, sizeof(dest_name), "%s_%.*s.sav",
                             archive_stem ? archive_stem : "", (int)core_len,
                             title_filename ? title_filename : "");
                }
                free(title_filename);
            }
            char *dest = dir ? esv_join_path(dir, dest_name) : NULL;
            if (!dest) continue;
            if (esv_file_exists(dest)) {
                snprintf(line, sizeof(line), "%s: already exists; left unchanged", dest);
                esv_append_failure(&failures, &failure_count, line);
            } else if (dsscc_write_bytes_atomic(dest, save->data, save->len) != 0) {
                snprintf(line, sizeof(line), "%s: could not be written", dest);
                esv_append_failure(&failures, &failure_count, line);
            } else {
                converted++;
            }
            free(dest);
        }
        free(archive_stem);
        free(dir);
        dsscc_goomba_saves_free(&saves);
    }
    char status[1024];
    if (failure_count > 0) {
        snprintf(status, sizeof(status),
                 "Extracted %zu SAV file(s) beside the selected ESV archive(s). "
                 "%d item(s) were not converted.",
                 converted, failure_count);
    } else {
        snprintf(status, sizeof(status),
                 "Extracted %zu SAV file(s) beside the selected ESV archive(s).",
                 converted);
    }
    esv_free_files(job->files, job->count);
    free(job);
    esv_post_done(status, failures.buf, NULL);
    sb_free(&failures);
    return 0;
}

typedef struct {
    char **files;
    size_t count;
    char *destination;
    char *rom_root;
} EsvBuildJob;

static void esv_rom_progress(void *ctx, size_t current, size_t total, const char *path) {
    (void)ctx;
    char detail[1024];
    if (current == 0) {
        snprintf(detail, sizeof(detail), "Searching %s", path ? path : "");
    } else {
        snprintf(detail, sizeof(detail), "%s", path ? esv_base_name(path) : "");
    }
    post_progress("Indexing GB/GBC ROMs", (long)current, (long)total, detail);
}

static DWORD WINAPI esv_build_thread(LPVOID param) {
    EsvBuildJob *job = (EsvBuildJob *)param;
    StrBuf failures = {0};
    int failure_count = 0;
    char err[512];
    char line[1200];
    DssccGbRomIndex index;
    memset(&index, 0, sizeof(index));
    err[0] = '\0';
    if (dsscc_scan_gb_rom_index(job->rom_root, esv_rom_progress, NULL,
                                &index, err, sizeof(err)) != 0) {
        esv_free_files(job->files, job->count);
        free(job->destination);
        free(job->rom_root);
        free(job);
        esv_post_done("", NULL, err);
        sb_free(&failures);
        return 0;
    }
    DssccGoombaSave *saves = NULL;
    size_t saves_len = 0, saves_cap = 0;
    uint32_t *seen = NULL;
    size_t seen_len = 0, seen_cap = 0;
    int rtc_omitted = 0;
    int gameboy_mode = DSSCC_GB_MODE_GB;
    for (size_t i = 0; i < job->count; i++) {
        const char *save_path = job->files[i];
        post_progress("ESV <-> SAV Conversion", (long)i, (long)job->count,
                      esv_base_name(save_path));
        err[0] = '\0';
        const DssccGbRomInfo *info = NULL;
        if (dsscc_match_save_to_rom_info(&index, save_path, &info,
                                         err, sizeof(err)) != 0) {
            snprintf(line, sizeof(line), "%s: %s",
                     esv_base_name(save_path), err);
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        int duplicate = 0;
        for (size_t s = 0; s < seen_len; s++) {
            if (seen[s] == info->checksum) duplicate = 1;
        }
        if (duplicate) {
            snprintf(line, sizeof(line), "%s: another .sav for %s is already included",
                     esv_base_name(save_path), info->title ? info->title : "");
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        uint8_t *raw = NULL;
        size_t raw_len = 0;
        if (dsscc_read_bounded_file(save_path,
                                    DSSCC_MAX_SAVE_SIZE + DSSCC_FLASHGBX_MBC3_RTC_SIZE,
                                    "The SAV file", &raw, &raw_len,
                                    err, sizeof(err)) != 0) {
            snprintf(line, sizeof(line), "%s: %s",
                     esv_base_name(save_path), err);
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        uint8_t *converted = NULL;
        size_t converted_len = 0;
        int stripped = 0;
        if (dsscc_strip_mbc3_rtc_trailer(raw, raw_len, info,
                                         &converted, &converted_len, &stripped) != 0) {
            free(raw);
            snprintf(line, sizeof(line), "%s: could not process the save data",
                     esv_base_name(save_path));
            esv_append_failure(&failures, &failure_count, line);
            continue;
        }
        free(raw);
        if (stripped) rtc_omitted = 1;
        if (info->cgb_compatible) gameboy_mode = DSSCC_GB_MODE_GBC_SGB;
        if (seen_len == seen_cap) {
            size_t nc = seen_cap ? seen_cap * 2 : 16;
            uint32_t *grown = realloc(seen, nc * sizeof(uint32_t));
            if (!grown) {
                free(converted);
                continue;
            }
            seen = grown;
            seen_cap = nc;
        }
        seen[seen_len++] = info->checksum;
        if (saves_len == saves_cap) {
            size_t nc = saves_cap ? saves_cap * 2 : 16;
            DssccGoombaSave *grown = realloc(saves, nc * sizeof(DssccGoombaSave));
            if (!grown) {
                free(converted);
                continue;
            }
            saves = grown;
            saves_cap = nc;
        }
        saves[saves_len].title = xstrdup(info->title ? info->title : "");
        saves[saves_len].data = converted;
        saves[saves_len].len = converted_len;
        saves[saves_len].checksum = info->checksum;
        saves_len++;
    }
    char status[1200];
    const char *fatal_error = NULL;
    if (saves_len == 0) {
        if (failure_count > 0) {
            snprintf(status, sizeof(status),
                     "No selected SAV files could be matched to GB/GBC ROMs. "
                     "%d SAV file(s) were skipped.",
                     failure_count);
        } else {
            snprintf(status, sizeof(status),
                     "No selected SAV files could be matched to GB/GBC ROMs.");
        }
        esv_post_done(status, failures.buf, NULL);
    } else {
        uint8_t *archive = NULL;
        size_t archive_len = 0;
        err[0] = '\0';
        int have_archive = 0;
        if (esv_file_exists(job->destination)) {
            uint8_t *existing = NULL;
            size_t existing_len = 0;
            if (dsscc_read_bounded_file(job->destination,
                                        DSSCC_MAX_ARCHIVE_INPUT_SIZE,
                                        "The ESV archive", &existing, &existing_len,
                                        err, sizeof(err)) == 0) {
                have_archive = dsscc_merge_goomba_archive(
                                   existing, existing_len, saves, saves_len,
                                   gameboy_mode, &archive, &archive_len,
                                   err, sizeof(err)) == 0;
                free(existing);
                if (!have_archive) fatal_error = err;
            } else {
                fatal_error = err;
            }
        } else {
            have_archive = dsscc_build_goomba_archive(
                               saves, saves_len, gameboy_mode,
                               &archive, &archive_len, err, sizeof(err)) == 0;
            if (!have_archive) fatal_error = err;
        }
        if (!have_archive) {
            esv_post_done("", NULL, fatal_error);
        } else if (dsscc_write_bytes_atomic(job->destination, archive,
                                            archive_len) != 0) {
            snprintf(err, sizeof(err), "%s: could not be written", job->destination);
            esv_post_done("", NULL, err);
        } else {
            char tail[1024];
            tail[0] = '\0';
            if (rtc_omitted) {
                strncat(tail, " RTC metadata was excluded because ESV archives store SRAM only.",
                        sizeof(tail) - strlen(tail) - 1);
            }
            if (failure_count > 0) {
                char skipped[128];
                snprintf(skipped, sizeof(skipped), " %d SAV file(s) were skipped.",
                         failure_count);
                strncat(tail, skipped, sizeof(tail) - strlen(tail) - 1);
            }
            snprintf(status, sizeof(status), "Added %zu selected save(s) to %s.%s",
                     saves_len, esv_base_name(job->destination), tail);
            post_progress("ESV <-> SAV Conversion", 1, 1,
                          esv_base_name(job->destination));
            esv_post_done(status, failures.buf, NULL);
        }
        free(archive);
    }
    for (size_t i = 0; i < saves_len; i++) {
        free(saves[i].title);
        free(saves[i].data);
    }
    free(saves);
    free(seen);
    dsscc_gb_rom_index_free(&index);
    esv_free_files(job->files, job->count);
    free(job->destination);
    free(job->rom_root);
    free(job);
    sb_free(&failures);
    return 0;
}

static void start_esv_extract(HWND owner) {
    if (g_app.esv_running) return;
    size_t selected_count = 0;
    char **selected = esv_selected_files(&selected_count);
    char **files = NULL;
    size_t count = 0, cap = 0;
    for (size_t i = 0; i < selected_count; i++) {
        if (!esv_has_suffix(selected[i], ".esv")) continue;
        if (count == cap) {
            size_t nc = cap ? cap * 2 : 8;
            char **grown = realloc(files, nc * sizeof(char *));
            if (!grown) break;
            files = grown;
            cap = nc;
        }
        files[count++] = selected[i];
        selected[i] = NULL;
    }
    esv_free_files(selected, selected_count);
    if (count == 0) {
        free(files);
        MessageBoxW(owner, L"Select one or more .esv files in the scanned list first.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    if (!esv_confirm_conversion(owner)) {
        esv_free_files(files, count);
        return;
    }
    char heading[256];
    snprintf(heading, sizeof(heading), "Preparing to extract %zu selected ESV archive(s)...",
             count);
    if (!esv_begin_conversion(heading)) {
        esv_free_files(files, count);
        return;
    }
    EsvExtractJob *job = calloc(1, sizeof(EsvExtractJob));
    if (!job) {
        g_app.esv_running = 0;
        esv_update_buttons();
        esv_free_files(files, count);
        return;
    }
    job->files = files;
    job->count = count;
    HANDLE thread = CreateThread(NULL, 0, esv_extract_thread, job, 0, NULL);
    if (!thread) {
        g_app.esv_running = 0;
        esv_update_buttons();
        esv_free_files(files, count);
        free(job);
        return;
    }
    CloseHandle(thread);
}

static void start_esv_build(HWND owner) {
    if (g_app.esv_running) return;
    size_t selected_count = 0;
    char **selected = esv_selected_files(&selected_count);
    char **sav_files = NULL;
    size_t sav_count = 0, sav_cap = 0;
    char *esv_selection = NULL;
    size_t esv_count = 0;
    for (size_t i = 0; i < selected_count; i++) {
        if (esv_has_suffix(selected[i], ".sav")) {
            if (sav_count == sav_cap) {
                size_t nc = sav_cap ? sav_cap * 2 : 8;
                char **grown = realloc(sav_files, nc * sizeof(char *));
                if (!grown) break;
                sav_files = grown;
                sav_cap = nc;
            }
            sav_files[sav_count++] = selected[i];
            selected[i] = NULL;
        } else if (esv_has_suffix(selected[i], ".esv")) {
            esv_count++;
            if (!esv_selection) {
                esv_selection = selected[i];
            } else {
                free(selected[i]);
            }
            selected[i] = NULL;
        }
    }
    esv_free_files(selected, selected_count);
    if (sav_count == 0) {
        free(sav_files);
        free(esv_selection);
        MessageBoxW(owner, L"Select one or more .sav files in the scanned list first.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    if (esv_count > 1) {
        esv_free_files(sav_files, sav_count);
        free(esv_selection);
        MessageBoxW(owner, L"Select at most one existing .esv archive as the merge destination.",
                    L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
        return;
    }

    HWND pane = g_app.panes[4];
    char *folder_raw = pane ? get_text(GetDlgItem(pane, IDC_E_FOLDER)) : NULL;
    char *saver_folder = esv_trimmed(folder_raw ? folder_raw : "");
    free(folder_raw);
    if (!saver_folder) saver_folder = xstrdup("");
    /* ROM root: two levels above SYSTEM/SAVER, else the folder itself. */
    char *rom_root = NULL;
    {
        const char *folder_base = esv_base_name(saver_folder);
        char *parent = esv_dir_name(saver_folder);
        const char *parent_base = parent ? esv_base_name(parent) : "";
        if (parent && esv_ieq(folder_base, "saver") && esv_ieq(parent_base, "system")) {
            rom_root = esv_dir_name(parent);
        }
        free(parent);
        if (!rom_root) rom_root = xstrdup(saver_folder);
    }
    /* Default archive name stem follows the emulator plugin when present. */
    const char *emulator_stem = "gbc";
    {
        static const char *const stems[] = {"gbc", "gb", "jagoombacolor"};
        char *parent = esv_dir_name(saver_folder);
        char *plugin_dir = parent ? esv_join_path(parent, "PLUG") : NULL;
        free(parent);
        for (size_t i = 0; plugin_dir && i < sizeof(stems) / sizeof(stems[0]); i++) {
            char plugin_name[64];
            snprintf(plugin_name, sizeof(plugin_name), "%s.gba", stems[i]);
            char *candidate = esv_join_path(plugin_dir, plugin_name);
            if (candidate && esv_file_exists(candidate)) {
                emulator_stem = stems[i];
                free(candidate);
                break;
            }
            free(candidate);
        }
        free(plugin_dir);
    }

    char *destination = NULL;
    if (esv_selection) {
        destination = esv_selection;
        esv_selection = NULL;
    } else {
        char default_name[1100];
        if (sav_count == 1) {
            char *stem = esv_stem_of(sav_files[0]);
            snprintf(default_name, sizeof(default_name), "%s.esv", stem ? stem : "");
            free(stem);
        } else {
            snprintf(default_name, sizeof(default_name), "%s.esv", emulator_stem);
        }
        char *initial_dir = esv_dir_name(sav_files[0]);
        char chosen[1100];
        int picked = pick_save_file_esv(owner, initial_dir, default_name,
                                        chosen, sizeof(chosen));
        free(initial_dir);
        if (!picked) {
            free(saver_folder);
            free(rom_root);
            esv_free_files(sav_files, sav_count);
            return;
        }
        destination = esv_with_esv_suffix(chosen);
    }
    if (!destination) {
        free(saver_folder);
        free(rom_root);
        esv_free_files(sav_files, sav_count);
        return;
    }
    if (esv_file_exists(destination)) {
        char text[1200];
        snprintf(text, sizeof(text),
                 "Merge these saves into %s?\nExisting saves and savestates will be kept.",
                 esv_base_name(destination));
        wchar_t *wide = utf8_to_wide(text);
        int answer = MessageBoxW(owner, wide ? wide : L"",
                                 L"DS Style Card Companion", MB_YESNO | MB_ICONWARNING);
        free(wide);
        if (answer != IDYES) {
            free(destination);
            free(saver_folder);
            free(rom_root);
            esv_free_files(sav_files, sav_count);
            return;
        }
    }
    if (!esv_confirm_conversion(owner)) {
        free(destination);
        free(saver_folder);
        free(rom_root);
        esv_free_files(sav_files, sav_count);
        return;
    }
    char heading[256];
    snprintf(heading, sizeof(heading),
             "Indexing GB/GBC ROMs for %zu selected SAV file(s)...", sav_count);
    if (!esv_begin_conversion(heading)) {
        free(destination);
        free(saver_folder);
        free(rom_root);
        esv_free_files(sav_files, sav_count);
        return;
    }
    free(saver_folder);
    EsvBuildJob *job = calloc(1, sizeof(EsvBuildJob));
    if (!job) {
        g_app.esv_running = 0;
        esv_update_buttons();
        free(destination);
        free(rom_root);
        esv_free_files(sav_files, sav_count);
        return;
    }
    job->files = sav_files;
    job->count = sav_count;
    job->destination = destination;
    job->rom_root = rom_root;
    HANDLE thread = CreateThread(NULL, 0, esv_build_thread, job, 0, NULL);
    if (!thread) {
        g_app.esv_running = 0;
        esv_update_buttons();
        esv_free_files(sav_files, sav_count);
        free(destination);
        free(rom_root);
        free(job);
        return;
    }
    CloseHandle(thread);
}

/* ------------------------------------------------------------------ */
/* Window procedure                                                    */
/* ------------------------------------------------------------------ */

static void select_tab(int index) {
    SendMessageW(g_app.tabs, TCM_SETCURSEL, (WPARAM)index, 0);
    for (int i = 0; i < 7; i++) {
        ShowWindow(g_app.panes[i], i == index ? SW_SHOW : SW_HIDE);
    }
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            /* Header */
            HFONT header_font = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                           DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HWND title = make_label("DS Style Card Companion", 18, 10, 500, 28, hwnd, -1);
            SendMessageW(title, WM_SETFONT, (WPARAM)header_font, TRUE);
            HWND subtitle = make_label("DS Style Merkin's Mix", 18, 40, 500, 20, hwnd, -1);
            SendMessageW(subtitle, WM_SETFONT, (WPARAM)header_font, TRUE);
            /* Tabs */
            g_app.tabs = make_control(L"SysTabControl32", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                                      0, 70, 1160, 760, hwnd, IDC_TAB);
            const char *tab_names[] = {
                "GBA Pack", "Search", "Custom Pack", "GBA Exceptions",
                "ESV <-> SAV", "Image Converter", "Settings",
            };
            TCITEMW item;
            memset(&item, 0, sizeof(item));
            item.mask = TCIF_TEXT;
            for (int i = 0; i < 7; i++) {
                item.pszText = utf8_to_wide(tab_names[i]);
                TabCtrl_InsertItem(g_app.tabs, i, &item);
                free(item.pszText);
            }
            /* Panes inside the tab display area. Tab item rects are in
             * tab-control client coordinates, so offset by the tab
             * control's top edge (70) before placing the panes. */
            RECT tab_rect;
            TabCtrl_GetItemRect(g_app.tabs, 0, &tab_rect);
            int pane_x = 12;
            int pane_y = 70 + (tab_rect.bottom - tab_rect.top) + 6;
            int pane_w = 1136;
            int pane_h = 800 - pane_y - 4;
            if (pane_h < 200) pane_h = 200;
            for (int i = 0; i < 7; i++) {
                g_app.panes[i] = CreateWindowExW(0, L"DssccPane", L"",
                                                 WS_CHILD, pane_x, pane_y, pane_w, pane_h,
                                                 hwnd, NULL, GetModuleHandleW(NULL), NULL);
            }
            build_gba_pane(g_app.panes[0]);
            build_search_pane(g_app.panes[1]);
            build_custom_pane(g_app.panes[2]);
            build_exceptions_pane(g_app.panes[3]);
            build_esv_pane(g_app.panes[4]);
            build_converter_pane(g_app.panes[5]);
            build_settings_pane(g_app.panes[6]);
            /* Footer status + progress. */
            g_app.status = make_label("Ready.", 18, 800, 900, 22, hwnd, IDC_STATUS);
            g_app.progress = make_control(L"msctls_progress32", L"",
                                          WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                          930, 800, 220, 18, hwnd, IDC_PROGRESS);
            SendMessageW(g_app.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
            select_tab(1);
            fill_settings_controls();
            refresh_custom_system_filter();
            refresh_custom_list();
            refresh_exceptions_list();
            return 0;
        }
        case WM_NOTIFY: {
            LPNMHDR notify = (LPNMHDR)lp;
            if (notify->idFrom == IDC_TAB && notify->code == TCN_SELCHANGE) {
                select_tab(TabCtrl_GetCurSel(g_app.tabs));
            }
            return 0;
        }
        case WM_DRAWITEM: {
            LPDRAWITEMSTRUCT draw = (LPDRAWITEMSTRUCT)lp;
            if (draw->CtlID == IDC_S_PREVIEW) {
                draw_preview(hwnd, draw, g_search_bitmap);
                return TRUE;
            }
            if (draw->CtlID == IDC_I_PREVIEW) {
                draw_preview(hwnd, draw, g_converter_bitmap);
                return TRUE;
            }
            break;
        }
        case WM_HSCROLL: {
            HWND slider = (HWND)lp;
            int id = GetDlgCtrlID(slider);
            if (id == IDC_S_ZOOM || id == IDC_S_MOVEX || id == IDC_S_MOVEY) {
                refresh_search_preview();
            } else if (id == IDC_I_ZOOM || id == IDC_I_MOVEX || id == IDC_I_MOVEY) {
                refresh_converter_preview();
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            HWND pane = g_app.panes[1];
            switch (id) {
                case IDC_S_SEARCH:
                    start_search();
                    return 0;
                case IDC_S_RESULTS:
                    if (code == LBN_SELCHANGE) on_search_selection_changed();
                    return 0;
                case IDC_S_ADD_CUSTOM:
                    add_search_result_to_custom();
                    return 0;
                case IDC_S_ADD_EXCEPTION:
                    add_search_exception();
                    return 0;
                case IDC_S_LOCAL: {
                    char path[1024];
                    if (pick_file(hwnd, 0, L"Images", L"*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif;*.tif;*.tiff",
                                  path, sizeof(path))) {
                        FILE *file = fopen(path, "rb");
                        if (file) {
                            uint8_t *data = NULL;
                            size_t len = 0, cap = 0;
                            uint8_t chunk[65536];
                            size_t readn;
                            int oom = 0;
                            while ((readn = fread(chunk, 1, sizeof(chunk), file)) > 0) {
                                if (len + readn + 1 > cap) {
                                    size_t nc = cap ? cap * 2 : 65536;
                                    while (nc < len + readn + 1) nc *= 2;
                                    uint8_t *grown = realloc(data, nc);
                                    if (!grown) { oom = 1; break; }
                                    data = grown; cap = nc;
                                }
                                memcpy(data + len, chunk, readn);
                                len += readn;
                                if (len > 25 * 1024 * 1024) break;
                            }
                            fclose(file);
                            if (!oom && data && len <= 25 * 1024 * 1024 &&
                                dsscc_wic_validate_image(NULL, data, len)) {
                                dsscc_pixels_free(&g_app.search_source);
                                if (dsscc_wic_decode(data, len, &g_app.search_source) == 0) {
                                    g_app.search_has_source = 1;
                                }
                                dsscc_provider_results_free(&g_app.search_results);
                                memset(&g_app.search_results, 0, sizeof(g_app.search_results));
                                char *system = combo_text(GetDlgItem(pane, IDC_S_SYSTEM));
                                const char *base_name = path;
                                const char *slash = strrchr(path, '\\');
                                if (!slash) slash = strrchr(path, '/');
                                if (slash) base_name = slash + 1;
                                dsscc_results_push(&g_app.search_results, "Local Image",
                                                   base_name, system, data, len);
                                data = NULL;
                                free(system);
                                HWND list = GetDlgItem(pane, IDC_S_RESULTS);
                                SendMessageW(list, LB_RESETCONTENT, 0, 0);
                                wchar_t *wide = utf8_to_wide(base_name);
                                if (wide) {
                                    SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
                                    free(wide);
                                }
                                SendMessageW(list, LB_SETCURSEL, 0, 0);
                                refresh_search_preview();
                            } else {
                                MessageBoxW(hwnd, L"Could not open that image.",
                                            L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                            }
                            free(data);
                        }
                    }
                    return 0;
                }
                case IDC_S_LOCALPACK_BROWSE_2:
                case IDC_C_LOCALPACK:
                case IDC_SET_LOCALPACK_BROWSE: {
                    char path[1024];
                    if (pick_folder(hwnd, path, sizeof(path))) {
                        set_owned(&g_app.local_pack_path, path);
                        if (g_app.local_pack) {
                            dsscc_local_pack_free(g_app.local_pack);
                            g_app.local_pack = NULL;
                        }
                        free(g_app.local_pack_loaded_root);
                        g_app.local_pack_loaded_root = NULL;
                        HWND edit = GetDlgItem(g_app.panes[6], IDC_SET_LOCALPACK);
                        if (edit) set_text(edit, path);
                        HWND label = GetDlgItem(g_app.panes[1], IDC_S_LOCALPACK_LABEL);
                        if (label) set_text(label, path);
                        save_settings();
                    }
                    return 0;
                }
                case IDC_B_BUILD:
                    start_gba_build();
                    return 0;
                case IDC_B_CANCEL:
                    g_app.build_cancel = 1;
                    set_text(g_app.status, "Cancelling after the current thumbnail...");
                    return 0;
                case IDC_C_ADD_NAME: {
                    char *name = get_text(GetDlgItem(g_app.panes[2], IDC_C_NAME));
                    char *size_text = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SIZE));
                    if (name && name[0]) {
                        char *validated = dsscc_validate_custom_art_name(name);
                        if (validated) {
                            insert_custom_entry("", validated, validated, "",
                                                size_text && size_text[0] ? size_text : "80x80",
                                                "", "", "null");
                            free(validated);
                            refresh_custom_system_filter();
                            refresh_custom_list();
                            save_settings();
                        } else {
                            MessageBoxW(hwnd, L"Invalid custom artwork name.",
                                        L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                        }
                    }
                    free(name);
                    free(size_text);
                    return 0;
                }
                case IDC_C_REMOVE: {
                    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                    LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
                    if (sel != LB_ERR) {
                        LRESULT data = SendMessageW(list, LB_GETITEMDATA, (WPARAM)sel, 0);
                        if (data >= 0 && (size_t)data < g_app.customs_len) {
                            CustomEntry *e = &g_app.customs[data];
                            free(e->rom_path); free(e->title); free(e->old_code);
                            free(e->new_code); free(e->image_path); free(e->size);
                            free(e->system); free(e->relative); free(e->crop_json);
                            memmove(&g_app.customs[data], &g_app.customs[data + 1],
                                    (g_app.customs_len - (size_t)data - 1) * sizeof(CustomEntry));
                            g_app.customs_len--;
                            refresh_custom_system_filter();
                            refresh_custom_list();
                            save_settings();
                        }
                    }
                    return 0;
                }
                case IDC_C_SYSTEM_FILTER:
                    if (code == CBN_SELCHANGE) refresh_custom_list();
                    return 0;
                case IDC_C_BUILD:
                    start_custom_build();
                    return 0;
                case IDC_C_SCAN: {
                    char folder[1024];
                    if (!pick_folder(hwnd, folder, sizeof(folder))) return 0;
                    ScanJob *job = calloc(1, sizeof(ScanJob));
                    if (!job) return 0;
                    HWND cpane = g_app.panes[2];
                    char *source_label = combo_text(GetDlgItem(cpane, IDC_C_SCAN_SOURCE));
                    job->folder = xstrdup(source_label && strcmp(source_label, "Gameplay Screenshot") == 0
                                              ? "Named_Snaps"
                                              : (source_label && strcmp(source_label, "Title Screen") == 0
                                                     ? "Named_Titles" : "Named_Boxarts"));
                    free(source_label);
                    job->root = xstrdup(folder);
                    job->sizes = malloc(2 * sizeof(char *));
                    job->size_count = 0;
                    if (SendMessageW(GetDlgItem(cpane, IDC_C_SCAN_80), BM_GETCHECK, 0, 0) == BST_CHECKED) {
                        job->sizes[job->size_count++] = xstrdup("80x80");
                    }
                    if (SendMessageW(GetDlgItem(cpane, IDC_C_SCAN_120), BM_GETCHECK, 0, 0) == BST_CHECKED) {
                        job->sizes[job->size_count++] = xstrdup("120x80");
                    }
                    if (job->size_count == 0) job->sizes[job->size_count++] = xstrdup("80x80");
                    job->include_gba = SendMessageW(GetDlgItem(cpane, IDC_C_SCAN_GBA), BM_GETCHECK, 0, 0) == BST_CHECKED;
                    job->use_hash = SendMessageW(GetDlgItem(cpane, IDC_C_SCAN_HASH), BM_GETCHECK, 0, 0) == BST_CHECKED;
                    job->auto_fallback = SendMessageW(GetDlgItem(cpane, IDC_C_SCAN_AUTO), BM_GETCHECK, 0, 0) == BST_CHECKED;
                    HWND prio = GetDlgItem(g_app.panes[6], IDC_SET_LOCAL_PRIORITY);
                    job->local_priority = prio && SendMessageW(prio, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    g_app.scan_cancel_flag = 0;
                    EnableWindow(GetDlgItem(cpane, IDC_C_SCAN), FALSE);
                    EnableWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), TRUE);
                    g_app.scan_thread = CreateThread(NULL, 0, scan_thread, job, 0, NULL);
                    if (!g_app.scan_thread) {
                        EnableWindow(GetDlgItem(cpane, IDC_C_SCAN), TRUE);
                        EnableWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), FALSE);
                    }
                    return 0;
                }
                case IDC_C_SCAN_CANCEL:
                    g_app.scan_cancel_flag = 1;
                    set_text(g_app.status, "Cancelling SD scan after the current item...");
                    return 0;
                case IDC_E_BROWSE: {
                    char folder[1024];
                    if (pick_folder(hwnd, folder, sizeof(folder))) {
                        /* The picker chooses the SD root; saves live in SYSTEM/SAVER. */
                        char saver[1200];
                        size_t flen = strlen(folder);
                        int trailing = flen > 0 && (folder[flen - 1] == '\\' || folder[flen - 1] == '/');
                        snprintf(saver, sizeof(saver), "%s%sSYSTEM\\SAVER",
                                 folder, trailing ? "" : "\\");
                        set_text(GetDlgItem(g_app.panes[4], IDC_E_FOLDER), saver);
                        refresh_esv_list();
                    }
                    return 0;
                }
                case IDC_E_REFRESH:
                    refresh_esv_list();
                    return 0;
                case IDC_E_LIST:
                    if (code == LBN_SELCHANGE) esv_update_buttons();
                    return 0;
                case IDC_E_TO_SAV:
                    start_esv_extract(hwnd);
                    return 0;
                case IDC_E_TO_ESV:
                    start_esv_build(hwnd);
                    return 0;
                case IDC_I_IMPORT: {
                    char path[1024];
                    if (pick_file(hwnd, 0, L"Images", L"*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.gif;*.tif;*.tiff",
                                  path, sizeof(path))) {
                        FILE *file = fopen(path, "rb");
                        if (file) {
                            uint8_t *data = NULL;
                            size_t len = 0, cap = 0;
                            uint8_t chunk[65536];
                            size_t readn;
                            while ((readn = fread(chunk, 1, sizeof(chunk), file)) > 0) {
                                if (len + readn + 1 > cap) {
                                    size_t nc = cap ? cap * 2 : 65536;
                                    while (nc < len + readn + 1) nc *= 2;
                                    uint8_t *grown = realloc(data, nc);
                                    if (!grown) break;
                                    data = grown; cap = nc;
                                }
                                memcpy(data + len, chunk, readn);
                                len += readn;
                            }
                            fclose(file);
                            dsscc_pixels_free(&g_app.converter_source);
                            memset(&g_app.converter_source, 0, sizeof(g_app.converter_source));
                            if (data && len > 0 &&
                                dsscc_wic_decode(data, len, &g_app.converter_source) == 0 &&
                                (uint64_t)g_app.converter_source.width *
                                    g_app.converter_source.height <= 16000000ull) {
                                g_app.converter_has_source = 1;
                                free(g_app.converter_path);
                                g_app.converter_path = xstrdup(path);
                                const char *base = path;
                                const char *slash = strrchr(path, '\\');
                                if (!slash) slash = strrchr(path, '/');
                                if (slash) base = slash + 1;
                                set_text(GetDlgItem(g_app.panes[5], IDC_I_SOURCE), base);
                                refresh_converter_preview();
                            } else {
                                g_app.converter_has_source = 0;
                                MessageBoxW(hwnd, L"Could not open that image.",
                                            L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                                dsscc_pixels_free(&g_app.converter_source);
                            }
                            free(data);
                        }
                    }
                    return 0;
                }
                case IDC_I_RESET: {
                    HWND zoom_h = GetDlgItem(g_app.panes[5], IDC_I_ZOOM);
                    HWND move_x_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEX);
                    HWND move_y_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEY);
                    if (zoom_h) SendMessageW(zoom_h, TBM_SETPOS, TRUE, 100);
                    if (move_x_h) SendMessageW(move_x_h, TBM_SETPOS, TRUE, 100);
                    if (move_y_h) SendMessageW(move_y_h, TBM_SETPOS, TRUE, 100);
                    refresh_converter_preview();
                    return 0;
                }
                case IDC_I_EXPORT: {
                    if (!g_app.converter_has_source) {
                        MessageBoxW(hwnd, L"Import an image first.", L"DS Style Card Companion", MB_OK);
                        return 0;
                    }
                    char path[1024];
                    if (!pick_file(hwnd, 1, L"BMP image", L"*.bmp", path, sizeof(path))) return 0;
                    char *size_text = combo_text(GetDlgItem(g_app.panes[5], IDC_I_SIZE));
                    uint32_t tw = 80, th = 80;
                    if (size_text && strcmp(size_text, "120x80") == 0) { tw = 120; th = 80; }
                    free(size_text);
                    HWND zoom_h = GetDlgItem(g_app.panes[5], IDC_I_ZOOM);
                    HWND move_x_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEX);
                    HWND move_y_h = GetDlgItem(g_app.panes[5], IDC_I_MOVEY);
                    double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
                    double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
                    double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
                    DssccPixels thumb;
                    memset(&thumb, 0, sizeof(thumb));
                    if (dsscc_fit_to_canvas(&g_app.converter_source, tw, th, zoom, mx, my, &thumb) != 0) {
                        MessageBoxW(hwnd, L"Could not render the image.", L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    DssccImage image = {thumb.width, thumb.height, thumb.rgba};
                    int rc = dsscc_write_bmp_file(&image, path, -1);
                    dsscc_pixels_free(&thumb);
                    if (rc != 0) {
                        MessageBoxW(hwnd, L"Could not export the BMP.", L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    char status[1024];
                    snprintf(status, sizeof(status), "Created %s (%ux%u).", path, tw, th);
                    set_text(g_app.status, status);
                    return 0;
                }
                case IDC_SET_SAVE: {
                    read_settings_controls();
                    if (save_settings() != 0) {
                        char status[1200];
                        snprintf(status, sizeof(status),
                                 "Could not save settings: %s",
                                 g_app.config_path ? g_app.config_path : "?");
                        set_text(g_app.status, status);
                    } else {
                        set_text(g_app.status, "Saved.");
                    }
                    return 0;
                }
                case IDC_SET_TEST_TGDB:
                case IDC_SET_TEST_SS:
                case IDC_SET_TEST_IGDB: {
                    read_settings_controls();
                    const char *provider = id == IDC_SET_TEST_TGDB ? "TheGamesDB"
                                           : id == IDC_SET_TEST_SS ? "ScreenScraper" : "IGDB";
                    DssccProviderResults out = {0};
                    int rc = run_provider_search(provider, "Mario", "Game Boy Advance",
                                                 "Named_Boxarts", 1, &out);
                    if (rc == 0 && out.len > 0) {
                        char status[256];
                        snprintf(status, sizeof(status), "%s credentials verified.", provider);
                        set_text(g_app.status, status);
                    } else {
                        set_text(g_app.status, g_app.providers.last_error);
                    }
                    dsscc_provider_results_free(&out);
                    return 0;
                }
            }
            break;
        }
        case WM_APP_SEARCH_DONE:
            apply_search_done((SearchDone *)lp);
            return 0;
        case WM_APP_PROGRESS:
            handle_progress_msg((ProgressMsg *)lp);
            return 0;
        case WM_APP_BUILD_DONE:
            if (wp == 1) {
                apply_gba_done((void *)lp);
            } else {
                apply_build_done((BuildDoneMsg *)lp);
            }
            return 0;
        case WM_APP_SCAN_DONE:
            apply_scan_done((DssccSdScanResult *)lp);
            return 0;
        case WM_APP_ESV_DONE:
            apply_esv_done((EsvDone *)lp);
            return 0;
        case WM_APP_PROMPT: {
            char text[1024];
            snprintf(text, sizeof(text),
                     "Could not download usable artwork for %s\nSystem: %s\n\n%s\n\nTry the next artwork provider?\nFallback order: TheGamesDB -> ScreenScraper -> IGDB.\n\nYes = try fallback, No = skip image.",
                     g_app.prompt_art ? g_app.prompt_art : "",
                     g_app.prompt_system ? g_app.prompt_system : "",
                     g_app.prompt_error ? g_app.prompt_error : "");
            wchar_t *wide = utf8_to_wide(text);
            int answer = MessageBoxW(hwnd, wide ? wide : L"", L"Artwork Image Unavailable",
                                     MB_YESNO | MB_ICONWARNING);
            free(wide);
            g_app.prompt_answer = answer == IDYES ? 1 : 0;
            SetEvent(g_app.prompt_event);
            return 0;
        }
        case WM_CLOSE:
            /* Stop background workers promptly so they do not keep
             * downloading/building (and posting to a destroyed window)
             * after the user closes the app. */
            g_app.build_cancel = 1;
            g_app.scan_cancel_flag = 1;
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_DESTROY:
            save_settings();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static char *exe_directory_utf8(void) {
    wchar_t wide_path[1024];
    DWORD len = GetModuleFileNameW(NULL, wide_path, 1024);
    if (len == 0 || len >= 1024) return xstrdup(".");
    wchar_t *slash = wcsrchr(wide_path, L'\\');
    if (!slash) slash = wcsrchr(wide_path, L'/');
    if (slash) *slash = L'\0';
    char *utf8 = wide_to_utf8(wide_path);
    return utf8 ? utf8 : xstrdup(".");
}

static int gui_main(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd;
    memset(&g_app, 0, sizeof(g_app));
    g_app.region_selected[0] = 1;
    g_app.region_selected[1] = 1;
    g_app.region_selected[2] = 1;
    g_app.region_selected[3] = 1;
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    (void)com_hr;

    INITCOMMONCONTROLSEX icc;
    memset(&icc, 0, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    g_app.exe_dir = exe_directory_utf8();
    {
        StrBuf sb = {0};
        sb_puts(&sb, g_app.exe_dir);
        sb_puts(&sb, "/DS Style Thumbnail Scraper Cache");
        g_app.cache_dir = sb.buf;
        mkdirs_for(g_app.cache_dir);
    }
    {
        StrBuf sb = {0};
        sb_puts(&sb, g_app.exe_dir);
        sb_puts(&sb, "/thumbnail_scraper_settings.json");
        g_app.config_path = sb.buf;
    }
    g_app.prompt_event = CreateEventW(NULL, TRUE, FALSE, NULL);

    load_settings();

    DssccTransport transport;
    memset(&transport, 0, sizeof(transport));
    transport.get = dsscc_winhttp_get;
    transport.post = dsscc_winhttp_post;
    transport.validate_image = dsscc_wic_validate_image;
    transport.sleep = dsscc_winhttp_sleep;
    DssccCredentials credentials;
    memset(&credentials, 0, sizeof(credentials));
    credentials.igdb_refresh_token = gui_igdb_refresh_token;
    credentials.igdb_ctx = &g_app;
    dsscc_providers_init(&g_app.providers, &transport, &credentials, g_app.cache_dir);
    g_app.providers.regions.ctx = &g_app;
    g_app.providers.regions.region_allowed = app_region_allowed;
    g_app.providers.regions.region_priority = app_region_priority;
    providers_sync_credentials();
    g_app.providers_ready = 1;

    WNDCLASSW pane_class;
    memset(&pane_class, 0, sizeof(pane_class));
    pane_class.lpfnWndProc = pane_proc;
    pane_class.hInstance = instance;
    pane_class.lpszClassName = L"DssccPane";
    pane_class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&pane_class);

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = main_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"DssccMainWindow";
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    if (!RegisterClassW(&wc)) return 1;

    g_app.main = CreateWindowExW(0, L"DssccMainWindow", L"DS Style Card Companion",
                                 WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 1180, 860,
                                 NULL, NULL, instance, NULL);
    if (!g_app.main) return 1;
    ShowWindow(g_app.main, show);
    UpdateWindow(g_app.main);

    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return (int)message.wParam;
}

#undef WinMain
int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show) {
    return gui_main(instance, prev, cmd, show);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)cmd;
    return gui_main(instance, prev, NULL, show);
}
