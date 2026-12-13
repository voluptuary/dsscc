/* DS Style Card Companion — native Win32 GUI. */
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <direct.h>
#include <shellapi.h>
#include <dwmapi.h>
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
#define WM_APP_BUILD_PREVIEW_DONE (WM_APP + 108)

#define APP_VERSION_STR "2.0.10"
#define IDI_APPICON 1001
#define IDR_LOGO_PNG 201

/* Dark palette mirroring the Python app's ttk clam theme. */
#define THEME_BASE     RGB(13, 22, 36)    /* #0d1624 window/header/footer */
#define THEME_SURFACE  RGB(21, 34, 53)    /* #152235 panels, selected tab */
#define THEME_CONTROL  RGB(32, 49, 74)    /* #20314a buttons */
#define THEME_FIELD    RGB(16, 26, 41)    /* #101a29 entries/lists/preview */
#define THEME_TEXT     RGB(244, 248, 252) /* #f4f8fc */
#define THEME_TEXTMAIN RGB(255, 255, 255)
#define THEME_TEXTFIELD RGB(237, 244, 251) /* #edf4fb */
#define THEME_MUTED    RGB(174, 191, 210) /* #aebfd2 */
#define THEME_SUB      RGB(184, 199, 216) /* #b8c7d8 */
#define THEME_VERSION  RGB(44, 64, 95)    /* #2c405f */
#define THEME_TABFG    RGB(143, 161, 181) /* #8fa1b5 */
#define THEME_DISABLED RGB(113, 129, 150) /* #718196 */
#define THEME_ACCENT   RGB(42, 92, 170)   /* #2a5caa */
#define THEME_ACCENT_HOT RGB(50, 105, 191)  /* #3269bf */
#define THEME_ACCENT_PRESS RGB(36, 79, 148) /* #244f94 */
#define THEME_HOVER    RGB(38, 58, 87)    /* #263a57 */
#define THEME_PRESSED  RGB(28, 43, 65)    /* #1c2b41 */
#define THEME_SELECTHDR RGB(38, 62, 93)   /* #263e5d */
#ifndef SS_WORDBREAK
#define SS_WORDBREAK 0x0010L
#endif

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
    /* GBA Pack (rebuilt layout) */
    IDC_B_LOCALPACK_BTN, IDC_B_PREVIEW, IDC_B_PREVIEW_INFO,
    IDC_B_ZOOM, IDC_B_MOVEX, IDC_B_MOVEY,
    IDC_B_ZOOM_VAL, IDC_B_MOVEX_VAL, IDC_B_MOVEY_VAL,
    IDC_B_REFRESH_PREVIEW, IDC_B_PROGRESSBAR, IDC_B_STATUSLBL, IDC_B_OUTPUTLBL,
    IDC_B_LOADBAR, IDC_B_LOCALPACK_LABEL,
    IDC_B_REGION_LIST, IDC_B_REGION_UP, IDC_B_REGION_DOWN, IDC_B_REGION_TOGGLE,
    IDC_B_LEFTSCROLL,
    /* Search (rebuilt layout) */
    IDC_S_REGION_LIST, IDC_S_REGION_UP, IDC_S_REGION_DOWN, IDC_S_REGION_TOGGLE,
    IDC_S_UNMATCHED, IDC_S_IMPORT_REPORT, IDC_S_CLEAR_UNMATCHED,
    IDC_S_PREVIEW_INFO, IDC_S_ZOOM_VAL, IDC_S_MOVEX_VAL, IDC_S_MOVEY_VAL,
    IDC_S_LEFTSCROLL, IDC_S_LOADBAR,
    /* Custom Pack (rebuilt layout) */
    IDC_C_ADD_ROMS, IDC_C_SET_IMAGE, IDC_C_CLEAR_ALL, IDC_C_APPLY_NAME,
    IDC_C_PREVIEW, IDC_C_PREVIEW_INFO,
    IDC_C_ZOOM, IDC_C_MOVEX, IDC_C_MOVEY,
    IDC_C_ZOOM_VAL, IDC_C_MOVEX_VAL, IDC_C_MOVEY_VAL,
    /* Exceptions */
    IDC_X_REMOVE,
    /* Settings (rebuilt layout) */
    IDC_SET_SHOW_TGDB, IDC_SET_SHOW_IGDB_SECRET, IDC_SET_SHOW_SS_PASS,
    IDC_SET_SHOW_SS_PASS2, IDC_SET_LINK_TGDB, IDC_SET_LINK_IGDB, IDC_SET_LINK_SS,
    IDC_I_ZOOM_VAL, IDC_I_MOVEX_VAL, IDC_I_MOVEY_VAL,
    /* Search-tab Game Regions checkboxes (carried over from GBA Pack) */
    IDC_S_REGION_USA, IDC_S_REGION_EU, IDC_S_REGION_JP, IDC_S_REGION_OTHER,
    /* Heading/label IDs used by the responsive layout */
    IDC_S_H_RESULTS,
    IDC_S_CROP_L0, IDC_S_CROP_L1, IDC_S_CROP_L2,
    IDC_C_H_PREVIEW, IDC_C_L_THUMB, IDC_C_L_NAME, IDC_C_L_LAYOUT,
    IDC_C_L_LAYOUTDESC, IDC_C_CROP_L0, IDC_C_CROP_L1, IDC_C_CROP_L2,
    IDC_E_DESC, IDC_SET_HELP, IDC_C_DESC, IDC_E_FOLDER_LBL,
    IDC_C_MIDSCROLL, IDC_S_H_CROP, IDC_B_H_CROP,
    IDC_B_CROP_L0, IDC_B_CROP_L1, IDC_B_CROP_L2,
    IDC_I_H_CROP, IDC_I_L_SIZE, IDC_I_CROP_L0, IDC_I_CROP_L1, IDC_I_CROP_L2,
    IDC_SET_L0, IDC_SET_L1, IDC_SET_L2, IDC_SET_L3,
    IDC_SET_L4, IDC_SET_L5, IDC_SET_L6, IDC_SET_L7,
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

static HFONT g_theme_font_normal = NULL;
static HFONT g_theme_font_bold = NULL;
static HFONT g_theme_font_section = NULL;
static HFONT g_theme_font_title = NULL;
static HFONT g_theme_font_muted = NULL;
static HFONT g_theme_font_small = NULL;

/* Accent (primary action) buttons mirroring Python's Accent.TButton use. */
static int theme_is_accent(int id) {
    switch (id) {
        case IDC_B_BUILD:
        case IDC_S_SEARCH:
        case IDC_C_SCAN:
        case IDC_C_BUILD:
        case IDC_E_TO_SAV:
        case IDC_E_TO_ESV:
        case IDC_I_EXPORT:
        case IDC_SET_SAVE:
            return 1;
        default:
            return 0;
    }
}

/* The GBA pane ROM-region checkboxes keep their native look on purpose. */
static int theme_keep_native_checkbox(int id) {
    return id == IDC_B_REGION_USA || id == IDC_B_REGION_EU ||
           id == IDC_B_REGION_JP || id == IDC_B_REGION_OTHER ||
           id == IDC_S_REGION_USA || id == IDC_S_REGION_EU ||
           id == IDC_S_REGION_JP || id == IDC_S_REGION_OTHER ||
           id == IDC_B_EXC_ONLY;
}

static HWND make_control(const wchar_t *cls, const wchar_t *text, DWORD style,
                         int x, int y, int w, int h, HWND parent, int id) {
    if (wcscmp(cls, L"BUTTON") == 0 &&
        (style & BS_TYPEMASK) == BS_AUTOCHECKBOX &&
        !theme_keep_native_checkbox(id)) {
        style |= BS_OWNERDRAW;
    }
    HWND hwnd = CreateWindowExW(0, cls, text, style, x, y, w, h, parent,
                                (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (hwnd && g_theme_font_normal) {
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_theme_font_normal, TRUE);
    }
    if (hwnd && wcscmp(cls, L"LISTBOX") == 0) {
        SetWindowTheme(hwnd, L"DarkMode_ItemsView", NULL);
    }
    if (hwnd && theme_keep_native_checkbox(id)) {
        /* Kept as standard checkboxes, but rendered dark by the OS. */
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    }
    if (hwnd && wcscmp(cls, L"COMBOBOX") == 0) {
        SetWindowTheme(hwnd, L"DarkMode_CFD", NULL);
    }
    if (hwnd && wcscmp(cls, L"msctls_progress32") == 0) {
        /* Unthemed so PBM_SETBKCOLOR/PBM_SETBARCOLOR are honored. */
        SetWindowTheme(hwnd, L"", L"");
    }
    if (hwnd && wcscmp(cls, L"SCROLLBAR") == 0) {
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    }
    return hwnd;
}

static HWND make_label(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    wchar_t *wide = utf8_to_wide(utf8);
    HWND hwnd = make_control(L"STATIC", wide ? wide : L"", WS_CHILD | WS_VISIBLE,
                             x, y, w, h, parent, id);
    free(wide);
    return hwnd;
}

/* Section heading (Python Section.TLabel: Segoe UI 12 bold, white). */
static HWND make_heading(const char *utf8, int x, int y, int w, int h, HWND parent) {
    HWND hwnd = make_label(utf8, x, y, w, h, parent, -1);
    if (hwnd && g_theme_font_section) {
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_theme_font_section, TRUE);
    }
    return hwnd;
}

static HWND make_heading_id(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    HWND hwnd = make_label(utf8, x, y, w, h, parent, id);
    if (hwnd && g_theme_font_section) {
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_theme_font_section, TRUE);
    }
    return hwnd;
}

/* Muted helper text (Python Muted.TLabel). Distinct font handle lets the
 * CTLCOLORSTATIC handler pick the muted foreground. */
static HWND make_label_muted(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    wchar_t *wide = utf8_to_wide(utf8);
    HWND hwnd = make_control(L"STATIC", wide ? wide : L"",
                             WS_CHILD | WS_VISIBLE | SS_LEFT,
                             x, y, w, h, parent, id);
    free(wide);
    if (hwnd && g_theme_font_muted) {
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_theme_font_muted, TRUE);
    }
    return hwnd;
}

static HWND make_button(const char *utf8, int x, int y, int w, int h, HWND parent, int id) {
    wchar_t *wide = utf8_to_wide(utf8);
    HWND hwnd = make_control(L"BUTTON", wide ? wide : L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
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
    int region_order[4];    /* indices into USA/Europe/Japan/Other, priority order */
    int region_enabled[4];
    HWND gba_preview_info;
    HWND gba_status_label;
    HWND gba_output_label;
    DssccPixels build_source;
    int build_has_source;
    DssccPixels custom_source;
    int custom_has_source;
    char **esv_files;
    size_t esv_files_len;
    char **sd_scan_games;
    size_t sd_scan_games_len;
    HWND settings_saved_label;
    HWND custom_preview_info;
    /* Search tab left-panel scrolling */
    HWND *scroll_items;
    RECT *scroll_orig;
    size_t scroll_count;
    int scroll_offset;
    int scroll_max;
    HWND scroll_bar;
    /* GBA Pack tab left-panel scrolling */
    HWND *gba_scroll_items;
    RECT *gba_scroll_orig;
    size_t gba_scroll_count;
    int gba_scroll_offset;
    int gba_scroll_max;
    HWND gba_scroll_bar;
    /* Custom Pack middle column (scrolls only when it exceeds the pane) */
    HWND *cust_scroll_items;
    RECT *cust_scroll_orig;
    size_t cust_scroll_count;
    int cust_scroll_offset;
    int cust_scroll_max;
    int cust_content_max;
    HWND cust_scroll_bar;
    int cust_scroll_dx;
    int cust_scroll_dw;
    /* Unmatched SD-scan games queue */
    struct SdGame { char *title; char *system; char *path; char *relative; } *sd_games;
    size_t sd_games_len;
    int sd_active_index;
    char *sd_ctx_title;
    char *sd_ctx_system;
    char *sd_ctx_path;
    char *sd_ctx_relative;
    int cur_tab;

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

    /* Theme (mirrors the Python ttk clam palette) */
    HFONT font_normal;
    HFONT font_bold;
    HFONT font_section;
    HFONT font_title;
    HFONT font_muted;
    HBRUSH brush_base;
    HBRUSH brush_surface;
    HBRUSH brush_control;
    HBRUSH brush_field;
    HBITMAP logo_bitmap;
    HWND hdr_title;
    HWND hdr_subtitle;
    HWND hdr_version;
    HWND hdr_version2;
    int pane_y;
    int pane_h;
    int pane_w;
    int min_w;
    int min_h;
    int tabs_top;
    int tab_header_h;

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
    int any_selected = app->region_enabled[0] || app->region_enabled[1] ||
                       app->region_enabled[2] || app->region_enabled[3];
    if (!any_selected) allowed = 1;
    for (int i = 0; i < 4 && !allowed; i++) {
        if (app->region_enabled[i] && dsscc_strset_contains(&regions, names[i])) allowed = 1;
    }
    dsscc_strset_free(&regions);
    return allowed;
}

static int app_region_priority(void *ctx, const char *title) {
    App *app = (App *)ctx;
    DssccStrSet regions;
    dsscc_strset_init(&regions);
    dsscc_title_regions(title, &regions);
    static const char *const names[] = {"USA", "Europe", "Japan", "Other"};
    int priority = 99;
    for (int pos = 0; pos < 4; pos++) {
        int idx = app->region_order[pos];
        if (idx >= 0 && idx < 4 && dsscc_strset_contains(&regions, names[idx])) {
            priority = pos;
            break;
        }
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
    /* Region priority order/enabled (shared with the Python settings file). */
    {
        static const char *const names[4] = {"USA", "Europe", "Japan", "Other"};
        const DssccJson *order = dsscc_json_get(root, "region_order");
        if (order && order->type == DSSCC_JSON_ARRAY && order->len > 0) {
            int next[4];
            int count = 0;
            for (size_t i = 0; i < order->len && count < 4; i++) {
                const DssccJson *item = order->items[i];
                if (!item || item->type != DSSCC_JSON_STRING || !item->string) continue;
                for (int r = 0; r < 4; r++) {
                    if (strcmp(item->string, names[r]) != 0) continue;
                    int dup = 0;
                    for (int k = 0; k < count; k++) if (next[k] == r) dup = 1;
                    if (!dup) next[count++] = r;
                    break;
                }
            }
            if (count > 0) {
                int pos = 0;
                for (int k = 0; k < count; k++) g_app.region_order[pos++] = next[k];
                for (int r = 0; r < 4; r++) {
                    int dup = 0;
                    for (int k = 0; k < count; k++) if (next[k] == r) dup = 1;
                    if (!dup) g_app.region_order[pos++] = r;
                }
            }
        }
        const DssccJson *enabled = dsscc_json_get(root, "region_enabled");
        if (!enabled || enabled->type != DSSCC_JSON_OBJECT)
            enabled = dsscc_json_get(root, "rom_region_enabled");
        if (enabled && enabled->type == DSSCC_JSON_OBJECT) {
            for (int r = 0; r < 4; r++) {
                const DssccJson *value = dsscc_json_get(enabled, names[r]);
                if (value && value->type == DSSCC_JSON_BOOL)
                    g_app.region_enabled[r] = value->boolean ? 1 : 0;
            }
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
    {
        /* Region priority order/enabled, mirroring the Python settings keys. */
        static const char *const names[4] = {"USA", "Europe", "Japan", "Other"};
        DssccJson *order = dsscc_json_new(DSSCC_JSON_ARRAY);
        if (order) {
            for (int pos = 0; pos < 4; pos++) {
                int idx = g_app.region_order[pos];
                if (idx < 0 || idx > 3) idx = pos;
                dsscc_json_array_push(order, dsscc_json_new_string(names[idx]));
            }
            dsscc_json_object_set(root, "region_order", order);
        }
        DssccJson *enabled = dsscc_json_new(DSSCC_JSON_OBJECT);
        DssccJson *rom_enabled = dsscc_json_new(DSSCC_JSON_OBJECT);
        if (enabled) {
            for (int r = 0; r < 4; r++)
                dsscc_json_object_set(enabled, names[r],
                                      dsscc_json_new_bool(g_app.region_enabled[r] != 0));
            dsscc_json_object_set(root, "region_enabled", enabled);
        }
        if (rom_enabled) {
            for (int r = 0; r < 4; r++)
                dsscc_json_object_set(rom_enabled, names[r],
                                      dsscc_json_new_bool(g_app.region_enabled[r] != 0));
            dsscc_json_object_set(root, "rom_region_enabled", rom_enabled);
        }
    }
    {
        HWND layout_combo = GetDlgItem(g_app.panes[2], IDC_C_LAYOUT);
        if (layout_combo) {
            char *layout = combo_text(layout_combo);
            dsscc_json_object_set(root, "custom_output_layout",
                                  dsscc_json_new_string(layout ? layout : "Mirrored"));
            free(layout);
        }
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

static void draw_preview_ex(HWND hwnd, DRAWITEMSTRUCT *draw, HBITMAP bitmap,
                            const wchar_t *placeholder) {
    (void)hwnd;
    HDC dc = draw->hDC;
    RECT rect = draw->rcItem;
    HBRUSH bg = CreateSolidBrush(THEME_FIELD);
    FillRect(dc, &rect, bg);
    DeleteObject(bg);
    if (!bitmap) {
        if (placeholder) {
            HFONT old_font = (HFONT)SelectObject(dc, g_theme_font_normal);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, THEME_MUTED);
            int lines = 1;
            for (const wchar_t *p = placeholder; *p; p++) if (*p == L'\n') lines++;
            TEXTMETRICW tm;
            GetTextMetricsW(dc, &tm);
            int y = (rect.top + rect.bottom - lines * tm.tmHeight) / 2;
            const wchar_t *start = placeholder;
            while (1) {
                const wchar_t *nl = wcschr(start, L'\n');
                size_t len = nl ? (size_t)(nl - start) : wcslen(start);
                wchar_t line[128];
                if (len >= 127) len = 127;
                memcpy(line, start, len * sizeof(wchar_t));
                line[len] = L'\0';
                RECT lr = {rect.left, y, rect.right, y + tm.tmHeight};
                DrawTextW(dc, line, -1, &lr, DT_CENTER | DT_TOP | DT_SINGLELINE);
                y += tm.tmHeight;
                if (!nl) break;
                start = nl + 1;
            }
            SelectObject(dc, old_font);
        }
        return;
    }
    BITMAP bmp_info;
    GetObjectW(bitmap, sizeof(bmp_info), &bmp_info);
    int dst_w = rect.right - rect.left;
    int dst_h = rect.bottom - rect.top;
    /* Scale by up to 3x like the Python preview, preserving aspect. */
    double scale = 3.0;
    if (bmp_info.bmWidth > 0 && bmp_info.bmWidth * scale > (double)dst_w)
        scale = (double)dst_w / (double)bmp_info.bmWidth;
    if (bmp_info.bmHeight > 0 && bmp_info.bmHeight * scale > (double)dst_h)
        scale = (double)dst_h / (double)bmp_info.bmHeight;
    int scaled_w = (int)(bmp_info.bmWidth * scale);
    int scaled_h = (int)(bmp_info.bmHeight * scale);
    if (scaled_w < 1) scaled_w = 1;
    if (scaled_h < 1) scaled_h = 1;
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

static void draw_preview(HWND hwnd, DRAWITEMSTRUCT *draw, HBITMAP bitmap) {
    draw_preview_ex(hwnd, draw, bitmap, NULL);
}

/* Renders the current search source (if any) into the preview control. */
static HBITMAP g_search_bitmap = NULL;
static HBITMAP g_converter_bitmap = NULL;
static HBITMAP g_build_bitmap = NULL;
static HBITMAP g_custom_bitmap = NULL;
static int *listview_selected_data(HWND list, size_t *count_out);

static void update_slider_value_labels(HWND pane, int zoom_id, int zoom_val_id,
                                       int move_x_id, int move_x_val_id,
                                       int move_y_id, int move_y_val_id);
static char *current_crop_json(HWND pane, int zoom_id, int move_x_id, int move_y_id);

static void refresh_build_preview(void);
static void refresh_custom_preview(void);
static void layout_panes(void);
static void on_custom_selection_changed(void);
static int g_custom_refreshing = 0;
static int run_provider_search(const char *provider, const char *query,
                               const char *system, const char *source,
                               int max_results, DssccProviderResults *out);
static void gallery_clear(void);
static void sd_games_populate_combo(void);
static void sd_games_clear_ctx(void);
static HBRUSH theme_ctlcolor_static(HWND top_parent, HDC dc, HWND ctl);
static HWND make_listview(HWND parent, int id, int x, int y, int w, int h,
                          const char *const *titles, const int *widths, int column_count);
static int *listview_selected_data(HWND list, size_t *count_out);
static void listview_stretch_last_column(HWND list);
static void listview_set_text(HWND list, int row, int col, const char *utf8);

static void refresh_custom_preview(void) {
    HWND pane = g_app.panes[2];
    if (!pane) return;
    update_slider_value_labels(pane, IDC_C_ZOOM, IDC_C_ZOOM_VAL,
                               IDC_C_MOVEX, IDC_C_MOVEX_VAL,
                               IDC_C_MOVEY, IDC_C_MOVEY_VAL);
    HWND preview = GetDlgItem(pane, IDC_C_PREVIEW);
    HWND list = GetDlgItem(pane, IDC_C_LIST);
    size_t sel_count = 0;
    int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
    if (g_custom_bitmap) { DeleteObject(g_custom_bitmap); g_custom_bitmap = NULL; }
    dsscc_pixels_free(&g_app.custom_source);
    g_app.custom_has_source = 0;
    if (sel_count == 0 || !selected) {
        free(selected);
        if (g_app.custom_preview_info) {
            set_text(g_app.custom_preview_info, "Select an entry to preview its image.");
        }
        if (preview) InvalidateRect(preview, NULL, TRUE);
        layout_panes(); return;
    }
    int entry_index = selected[0];
    {
        char *crop = current_crop_json(pane, IDC_C_ZOOM, IDC_C_MOVEX, IDC_C_MOVEY);
        for (size_t si = 0; si < sel_count; si++) {
            int ei = selected[si];
            if (ei >= 0 && (size_t)ei < g_app.customs_len) {
                free(g_app.customs[ei].crop_json);
                g_app.customs[ei].crop_json = xstrdup(crop ? crop : "null");
            }
        }
        free(crop);
    }
    free(selected);
    if (entry_index < 0 || (size_t)entry_index >= g_app.customs_len) { layout_panes(); return; }
    CustomEntry *entry = &g_app.customs[entry_index];
    if (!entry->image_path || !entry->image_path[0]) {
        char info[700];
        snprintf(info, sizeof(info), "%s.bmp — no image set",
                 entry->new_code ? entry->new_code : "");
        if (g_app.custom_preview_info) set_text(g_app.custom_preview_info, info);
        if (preview) InvalidateRect(preview, NULL, TRUE);
        layout_panes(); return;
    }
    uint8_t *data = NULL;
    size_t len = 0;
    char err[256];
    if (dsscc_read_bounded_file(entry->image_path, 64 * 1024 * 1024, "The image",
                                &data, &len, err, sizeof(err)) != 0 ||
        dsscc_wic_decode(data, len, &g_app.custom_source) != 0) {
        free(data);
        char info[1200];
        snprintf(info, sizeof(info), "Could not preview image: %s", entry->image_path);
        if (g_app.custom_preview_info) set_text(g_app.custom_preview_info, info);
        if (preview) InvalidateRect(preview, NULL, TRUE);
        layout_panes(); return;
    }
    free(data);
    g_app.custom_has_source = 1;
    uint32_t tw = 80, th = 80;
    if (entry->size && strcmp(entry->size, "120x80") == 0) { tw = 120; th = 80; }
    HWND zoom_h = GetDlgItem(pane, IDC_C_ZOOM);
    HWND move_x_h = GetDlgItem(pane, IDC_C_MOVEX);
    HWND move_y_h = GetDlgItem(pane, IDC_C_MOVEY);
    double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
    double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
    DssccPixels thumb;
    memset(&thumb, 0, sizeof(thumb));
    if (dsscc_crop_image(&g_app.custom_source, tw, th, zoom, mx, my, &thumb) == 0) {
        g_custom_bitmap = bitmap_from_pixels(&thumb);
        dsscc_pixels_free(&thumb);
    }
    {
        char info[1100];
        const char *folder = tw == 120 ? "IMGS" : "IMGS2";
        char *layout = combo_text(GetDlgItem(pane, IDC_C_LAYOUT));
        if (layout && strcmp(layout, "Mirrored") == 0 && entry->relative && entry->relative[0]) {
            char rel_bmp[900];
            snprintf(rel_bmp, sizeof(rel_bmp), "%s", entry->relative);
            char *dot = strrchr(rel_bmp, '.');
            char *slash = strrchr(rel_bmp, '/');
            if (dot && (!slash || dot > slash)) strcpy(dot, ".bmp");
            else strncat(rel_bmp, ".bmp", sizeof(rel_bmp) - strlen(rel_bmp) - 1);
            snprintf(info, sizeof(info), "%s/%s (%s)", folder, rel_bmp,
                     entry->size ? entry->size : "80x80");
        } else {
            snprintf(info, sizeof(info), "%s/CUSTOM/%s.bmp (%s)", folder,
                     entry->new_code ? entry->new_code : "",
                     entry->size ? entry->size : "80x80");
        }
        free(layout);
        if (g_app.custom_preview_info) set_text(g_app.custom_preview_info, info);
    }
    if (preview) InvalidateRect(preview, NULL, TRUE);
    layout_panes();
}

static void on_custom_selection_changed(void) {
    if (g_custom_refreshing) return;
    HWND pane = g_app.panes[2];
    HWND list = GetDlgItem(pane, IDC_C_LIST);
    if (!list) return;
    size_t count = 0;
    int *selected = listview_selected_data(list, &count);
    if (count == 1 && selected && selected[0] >= 0 &&
        (size_t)selected[0] < g_app.customs_len) {
        CustomEntry *entry = &g_app.customs[selected[0]];
        HWND size_combo = GetDlgItem(pane, IDC_C_SIZE);
        if (size_combo && entry->size) {
            wchar_t *wide = utf8_to_wide(entry->size);
            if (wide) {
                LRESULT found = SendMessageW(size_combo, CB_FINDSTRINGEXACT,
                                             (WPARAM)-1, (LPARAM)wide);
                if (found != CB_ERR) SendMessageW(size_combo, CB_SETCURSEL, (WPARAM)found, 0);
                free(wide);
            }
        }
        double zoom = 1.0, cx = 0.0, cy = 0.0;
        if (entry->crop_json && strcmp(entry->crop_json, "null") != 0) {
            DssccJson *crop = NULL;
            if (dsscc_json_parse(entry->crop_json, strlen(entry->crop_json), &crop, NULL, 0) == 0 && crop) {
                const DssccJson *node;
                node = dsscc_json_get(crop, "zoom");
                if (node && node->type == DSSCC_JSON_NUMBER) zoom = node->number;
                node = dsscc_json_get(crop, "x");
                if (node && node->type == DSSCC_JSON_NUMBER) cx = node->number;
                node = dsscc_json_get(crop, "y");
                if (node && node->type == DSSCC_JSON_NUMBER) cy = node->number;
                dsscc_json_free(crop);
            }
        }
        HWND zoom_h = GetDlgItem(pane, IDC_C_ZOOM);
        HWND move_x_h = GetDlgItem(pane, IDC_C_MOVEX);
        HWND move_y_h = GetDlgItem(pane, IDC_C_MOVEY);
        if (zoom_h) SendMessageW(zoom_h, TBM_SETPOS, TRUE, (int)(zoom * 100.0));
        if (move_x_h) SendMessageW(move_x_h, TBM_SETPOS, TRUE, (int)(cx + 100.0));
        if (move_y_h) SendMessageW(move_y_h, TBM_SETPOS, TRUE, (int)(cy + 100.0));
        HWND name_edit = GetDlgItem(pane, IDC_C_NAME);
        if (name_edit) set_text(name_edit, entry->new_code ? entry->new_code : "");
    } else if (count == 0) {
        HWND zoom_h = GetDlgItem(pane, IDC_C_ZOOM);
        HWND move_x_h = GetDlgItem(pane, IDC_C_MOVEX);
        HWND move_y_h = GetDlgItem(pane, IDC_C_MOVEY);
        if (zoom_h) SendMessageW(zoom_h, TBM_SETPOS, TRUE, 100);
        if (move_x_h) SendMessageW(move_x_h, TBM_SETPOS, TRUE, 100);
        if (move_y_h) SendMessageW(move_y_h, TBM_SETPOS, TRUE, 100);
    }
    free(selected);
    refresh_custom_preview();
}


static HBITMAP *g_gallery_bitmaps = NULL;
static size_t g_gallery_count = 0;
static int g_build_preview_generation = 0;

static void refresh_search_preview(void) {
    HWND preview = GetDlgItem(g_app.panes[1], IDC_S_PREVIEW);
    if (!preview) return;
    update_slider_value_labels(g_app.panes[1], IDC_S_ZOOM, IDC_S_ZOOM_VAL,
                               IDC_S_MOVEX, IDC_S_MOVEX_VAL,
                               IDC_S_MOVEY, IDC_S_MOVEY_VAL);
    if (g_search_bitmap) { DeleteObject(g_search_bitmap); g_search_bitmap = NULL; }
    if (!g_app.search_has_source) {
        HWND info = GetDlgItem(g_app.panes[1], IDC_S_PREVIEW_INFO);
        if (info) set_text(info, "");
        InvalidateRect(preview, NULL, TRUE);
        layout_panes();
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
    {
        HWND info = GetDlgItem(g_app.panes[1], IDC_S_PREVIEW_INFO);
        HWND results = GetDlgItem(g_app.panes[1], IDC_S_RESULTS);
        LRESULT sel = results ? SendMessageW(results, LB_GETCURSEL, 0, 0) : LB_ERR;
        if (info && sel != LB_ERR && (size_t)sel < g_app.search_results.len) {
            DssccProviderResult *item = &g_app.search_results.items[sel];
            char info_text[512];
            char *size_now = combo_text(GetDlgItem(g_app.panes[1], IDC_S_SIZE));
            snprintf(info_text, sizeof(info_text), "%s - %s - %s",
                     item->provider ? item->provider : "",
                     item->label ? item->label : "",
                     size_now && size_now[0] ? size_now : "80x80");
            free(size_now);
            set_text(info, info_text);
        }
    }
    InvalidateRect(preview, NULL, TRUE);
    layout_panes();
}

static void refresh_converter_preview(void) {
    HWND preview = GetDlgItem(g_app.panes[5], IDC_I_PREVIEW);
    if (!preview) return;
    update_slider_value_labels(g_app.panes[5], IDC_I_ZOOM, IDC_I_ZOOM_VAL,
                               IDC_I_MOVEX, IDC_I_MOVEX_VAL,
                               IDC_I_MOVEY, IDC_I_MOVEY_VAL);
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

/* ------------------------------------------------------------------ */
/* GBA pack build preview (sample artwork per enabled region)          */
/* ------------------------------------------------------------------ */

static void update_slider_value_labels(HWND pane, int zoom_id, int zoom_val_id,
                                       int move_x_id, int move_x_val_id,
                                       int move_y_id, int move_y_val_id) {
    struct { int slider; int label; int is_zoom; } rows[] = {
        {zoom_id, zoom_val_id, 1},
        {move_x_id, move_x_val_id, 0},
        {move_y_id, move_y_val_id, 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        HWND slider = GetDlgItem(pane, rows[i].slider);
        HWND label = GetDlgItem(pane, rows[i].label);
        if (!slider || !label) continue;
        int pos = (int)SendMessageW(slider, TBM_GETPOS, 0, 0);
        char text[32];
        if (rows[i].is_zoom) snprintf(text, sizeof(text), "%.2f", pos / 100.0);
        else snprintf(text, sizeof(text), "%d", pos - 100);
        set_text(label, text);
    }
}

static void refresh_build_preview(void) {
    HWND pane = g_app.panes[0];
    if (!pane) return;
    update_slider_value_labels(pane, IDC_B_ZOOM, IDC_B_ZOOM_VAL,
                               IDC_B_MOVEX, IDC_B_MOVEX_VAL,
                               IDC_B_MOVEY, IDC_B_MOVEY_VAL);
    HWND preview = GetDlgItem(pane, IDC_B_PREVIEW);
    if (!preview) return;
    if (g_build_bitmap) { DeleteObject(g_build_bitmap); g_build_bitmap = NULL; }
    if (g_app.build_has_source) {
        char *size_text = combo_text(GetDlgItem(pane, IDC_B_SIZE));
        uint32_t tw = 80, th = 80;
        if (size_text && strcmp(size_text, "120x80") == 0) { tw = 120; th = 80; }
        free(size_text);
        HWND zoom_h = GetDlgItem(pane, IDC_B_ZOOM);
        HWND move_x_h = GetDlgItem(pane, IDC_B_MOVEX);
        HWND move_y_h = GetDlgItem(pane, IDC_B_MOVEY);
        double zoom = zoom_h ? (double)SendMessageW(zoom_h, TBM_GETPOS, 0, 0) / 100.0 : 1.0;
        double mx = move_x_h ? (double)((int)SendMessageW(move_x_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
        double my = move_y_h ? (double)((int)SendMessageW(move_y_h, TBM_GETPOS, 0, 0) - 100) : 0.0;
        DssccPixels thumb;
        memset(&thumb, 0, sizeof(thumb));
        if (dsscc_crop_image(&g_app.build_source, tw, th, zoom, mx, my, &thumb) == 0) {
            g_build_bitmap = bitmap_from_pixels(&thumb);
            dsscc_pixels_free(&thumb);
        }
    }
    InvalidateRect(preview, NULL, TRUE);
}

typedef struct {
    int generation;
    char *provider;
    char *folder;
    char *label;
    DssccPixels *pixels;
} BuildPreviewJob;

static DWORD WINAPI build_preview_thread(LPVOID param) {
    BuildPreviewJob *job = (BuildPreviewJob *)param;
    static const char *const samples[4][4] = {
        {"Mario Kart - Super Circuit", NULL, NULL},
        {"Mario Kart - Super Circuit", NULL, NULL},
        {"Mario Kart Advance", "Pokemon Pinball - Ruby & Sapphire", NULL},
        {"Mario Golf - Advance Tour (Australia)", "Billy Hatcher Hyper Shoot (World)",
         "Chaoji Maliou 2"},
    };
    const char *queries[16];
    size_t query_count = 0;
    for (int pos = 0; pos < 4; pos++) {
        int idx = g_app.region_order[pos];
        if (idx < 0 || idx > 3 || !g_app.region_enabled[idx]) continue;
        for (int s = 0; samples[idx][s]; s++) {
            const char *q = samples[idx][s];
            int dup = 0;
            for (size_t k = 0; k < query_count; k++) if (strcmp(queries[k], q) == 0) dup = 1;
            if (!dup && query_count < 16) queries[query_count++] = q;
        }
    }
    if (query_count == 0) queries[query_count++] = "Mario Kart - Super Circuit";
    for (size_t qi = 0; qi < query_count && !job->pixels; qi++) {
        DssccProviderResults results;
        memset(&results, 0, sizeof(results));
        int rc = run_provider_search(job->provider, queries[qi], "Game Boy Advance",
                                     job->folder, 1, &results);
        if (rc == 0 && results.len > 0) {
            DssccPixels *pixels = calloc(1, sizeof(DssccPixels));
            if (pixels && dsscc_wic_decode(results.items[0].image_data,
                                           results.items[0].image_len, pixels) == 0) {
                job->pixels = pixels;
                job->label = xstrdup(results.items[0].label ? results.items[0].label : "");
            } else {
                free(pixels);
            }
        }
        dsscc_provider_results_free(&results);
    }
    PostMessageW(g_app.main, WM_APP_BUILD_PREVIEW_DONE, 0, (LPARAM)job);
    return 0;
}

static void start_build_preview(void) {
    HWND pane = g_app.panes[0];
    if (!pane) return;
    int any_enabled = g_app.region_enabled[0] || g_app.region_enabled[1] ||
                      g_app.region_enabled[2] || g_app.region_enabled[3];
    if (!any_enabled) {
        if (g_app.gba_preview_info) {
            set_text(g_app.gba_preview_info,
                     "Select at least one region to load the build preview.");
        }
        set_text(g_app.status, "No game regions are enabled.");
        return;
    }
    BuildPreviewJob *job = calloc(1, sizeof(BuildPreviewJob));
    if (!job) return;
    job->generation = ++g_build_preview_generation;
    job->provider = combo_text(GetDlgItem(pane, IDC_B_PROVIDER));
    char *source_label = combo_text(GetDlgItem(pane, IDC_B_SOURCE));
    job->folder = xstrdup(source_label && strcmp(source_label, "Gameplay Screenshot") == 0
                              ? "Named_Snaps"
                              : (source_label && strcmp(source_label, "Title Screen") == 0
                                     ? "Named_Titles" : "Named_Boxarts"));
    free(source_label);
    HWND loading = GetDlgItem(pane, IDC_B_LOADBAR);
    if (loading) {
        ShowWindow(loading, SW_SHOW);
        SendMessageW(loading, PBM_SETMARQUEE, TRUE, 50);
    }
    if (g_app.gba_preview_info) {
        set_text(g_app.gba_preview_info, "Refreshing build preview…");
    }
    set_text(g_app.status, "Refreshing build preview…");
    HANDLE thread = CreateThread(NULL, 0, build_preview_thread, job, 0, NULL);
    if (!thread) {
        if (loading) ShowWindow(loading, SW_HIDE);
        free(job->provider);
        free(job->folder);
        free(job);
    } else {
        CloseHandle(thread);
    }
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

static int pick_files_multi(HWND owner, const wchar_t *filter_name,
                            const wchar_t *filter_spec, char ***out_paths,
                            size_t *count_out) {
    *out_paths = NULL;
    *count_out = 0;
    IFileOpenDialog *dialog = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileOpenDialog, (void **)&dialog);
    if (FAILED(hr) || !dialog) return 0;
    COMDLG_FILTERSPEC filters[] = {{filter_name, filter_spec}};
    dialog->lpVtbl->SetFileTypes(dialog, 1, filters);
    dialog->lpVtbl->SetFileTypeIndex(dialog, 1);
    DWORD options = 0;
    dialog->lpVtbl->GetOptions(dialog, &options);
    dialog->lpVtbl->SetOptions(dialog, options | FOS_ALLOWMULTISELECT);
    hr = dialog->lpVtbl->Show(dialog, owner);
    int ok = 0;
    if (SUCCEEDED(hr)) {
        IShellItemArray *items = NULL;
        if (SUCCEEDED(dialog->lpVtbl->GetResults(dialog, &items)) && items) {
            DWORD count = 0;
            if (SUCCEEDED(items->lpVtbl->GetCount(items, &count)) && count > 0) {
                char **paths = calloc(count, sizeof(char *));
                if (paths) {
                    size_t filled = 0;
                    for (DWORD i = 0; i < count; i++) {
                        IShellItem *item = NULL;
                        if (FAILED(items->lpVtbl->GetItemAt(items, i, &item)) || !item) continue;
                        PWSTR path = NULL;
                        if (SUCCEEDED(item->lpVtbl->GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                            char *utf8 = wide_to_utf8(path);
                            if (utf8) paths[filled++] = utf8;
                            CoTaskMemFree(path);
                        }
                        item->lpVtbl->Release(item);
                    }
                    if (filled > 0) {
                        *out_paths = paths;
                        *count_out = filled;
                        ok = 1;
                    } else {
                        free(paths);
                    }
                }
            }
            items->lpVtbl->Release(items);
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

static void draw_theme_button(LPDRAWITEMSTRUCT dis);

typedef struct {
    HWND dlg_hwnd;
    int result;
    void *ctx;
    int (*on_ok)(HWND dlg, void *ctx); /* returns TRUE to close with result 1 */
} ModalDialog;

static LRESULT CALLBACK themed_dialog_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ModalDialog *modal = (ModalDialog *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, THEME_TEXTFIELD);
            SetBkColor(dc, THEME_FIELD);
            return (LRESULT)g_app.brush_field;
        }
        case WM_CTLCOLORSTATIC:
            return (LRESULT)theme_ctlcolor_static(hwnd, (HDC)wp, (HWND)lp);
        case WM_DRAWITEM: {
            LPDRAWITEMSTRUCT draw = (LPDRAWITEMSTRUCT)lp;
            if (draw->CtlType == ODT_BUTTON) {
                draw_theme_button(draw);
                return TRUE;
            }
            break;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (id == IDCANCEL) {
                if (modal) modal->result = 0;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDOK && modal && modal->on_ok) {
                if (modal->on_ok(hwnd, modal->ctx)) {
                    modal->result = 1;
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN:
            if (wp == VK_RETURN && modal && modal->on_ok) {
                if (modal->on_ok(hwnd, modal->ctx)) {
                    modal->result = 1;
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            break;
        case WM_CLOSE:
            if (modal) modal->result = 0;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int run_modal_dialog(HWND owner, ModalDialog *modal) {
    HWND dlg = modal->dlg_hwnd;
    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetWindowPos(dlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(dlg);
    MSG message;
    int quit_code = -1;
    while (IsWindow(dlg)) {
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                quit_code = (int)message.wParam;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
            if (!IsWindow(dlg)) break;
        }
        if (!IsWindow(dlg) || quit_code >= 0) break;
        Sleep(1);
    }
    SetWindowPos(dlg, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    if (quit_code >= 0) PostQuitMessage(quit_code);
    return modal->result;
}

static HWND create_themed_dialog(HWND owner, const wchar_t *title, int w, int h,
                                 const wchar_t *class_name) {
    RECT owner_rect;
    GetWindowRect(owner, &owner_rect);
    int x = owner_rect.left + ((owner_rect.right - owner_rect.left) - w) / 2;
    int y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) - h) / 2;
    return CreateWindowExW(WS_EX_DLGMODALFRAME, class_name, title,
                           WS_POPUP | WS_CAPTION | WS_SYSMENU,
                           x, y, w, h, owner, NULL, GetModuleHandleW(NULL), NULL);
}


/* ------------------------------------------------------------------ */
/* Add Name and Scan option dialogs                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    char *name;
} AddNameCtx;

static int add_name_on_ok(HWND dlg, void *ctx_v) {
    AddNameCtx *ctx = (AddNameCtx *)ctx_v;
    char *name = get_text(GetDlgItem(dlg, IDC_C_NAME));
    char *validated = name ? dsscc_validate_custom_art_name(name) : NULL;
    free(name);
    if (!validated) {
        MessageBoxW(dlg, L"Invalid custom artwork name.",
                    L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
        return FALSE;
    }
    char *size_text = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SIZE));
    int duplicate = 0;
    for (size_t i = 0; i < g_app.customs_len; i++) {
        CustomEntry *e = &g_app.customs[i];
        if (e->relative && e->relative[0]) continue;
        if (_stricmp(e->new_code ? e->new_code : "", validated) == 0 &&
            strcmp(e->size ? e->size : "", size_text && size_text[0] ? size_text : "80x80") == 0) {
            duplicate = 1;
        }
    }
    free(size_text);
    if (duplicate) {
        free(validated);
        MessageBoxW(dlg, L"That name and size are already in the list.",
                    L"DS Style Card Companion", MB_OK);
        return FALSE;
    }
    ctx->name = validated;
    return TRUE;
}

static int show_add_name_dialog(HWND owner, char **name_out) {
    AddNameCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ModalDialog modal;
    memset(&modal, 0, sizeof(modal));
    modal.ctx = &ctx;
    modal.on_ok = add_name_on_ok;
    HWND dlg = create_themed_dialog(owner, L"Add Custom Art Name", 400, 190, L"DssccDialog");
    if (!dlg) return 0;
    modal.dlg_hwnd = dlg;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)&modal);
    make_label("ROM filename (without extension) or system folder", 16, 14, 368, 20, dlg, -1);
    HWND entry = make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP,
                              16, 38, 368, 24, dlg, IDC_C_NAME);
    make_label_muted("For example: Pokemon Emerald Rogue or Game Boy Advance",
                     16, 68, 368, 20, dlg, -1);
    make_button("Cancel", 196, 116, 88, 30, dlg, IDCANCEL);
    make_button("Add", 292, 116, 92, 30, dlg, IDOK);
    SetFocus(entry);
    int result = run_modal_dialog(owner, &modal);
    *name_out = result ? ctx.name : NULL;
    if (!result) free(ctx.name);
    return result;
}

typedef struct {
    char *root;
    char *folder;
    char **sizes;
    size_t size_count;
    int include_gba;
    int use_hash;
    int auto_fallback;
} ScanDialogResult;

enum { IDC_SCAN_SIZES = 4001 };

static int scan_dialog_on_ok(HWND dlg, void *ctx_v) {
    ScanDialogResult *out = (ScanDialogResult *)ctx_v;
    char *source_label = combo_text(GetDlgItem(dlg, IDC_C_SCAN_SOURCE));
    free(out->folder);
    out->folder = xstrdup(source_label && strcmp(source_label, "Gameplay Screenshot") == 0
                              ? "Named_Snaps"
                              : (source_label && strcmp(source_label, "Title Screen") == 0
                                     ? "Named_Titles" : "Named_Boxarts"));
    free(source_label);
    char *sizes_text = combo_text(GetDlgItem(dlg, IDC_SCAN_SIZES));
    for (size_t i = 0; i < out->size_count; i++) free(out->sizes[i]);
    free(out->sizes);
    out->sizes = NULL;
    out->size_count = 0;
    if (sizes_text && strcmp(sizes_text, "Wide and square") == 0) {
        out->sizes = malloc(2 * sizeof(char *));
        out->sizes[0] = xstrdup("120x80");
        out->sizes[1] = xstrdup("80x80");
        out->size_count = 2;
    } else if (sizes_text && strcmp(sizes_text, "Square, 80x80") == 0) {
        out->sizes = malloc(sizeof(char *));
        out->sizes[0] = xstrdup("80x80");
        out->size_count = 1;
    } else {
        out->sizes = malloc(sizeof(char *));
        out->sizes[0] = xstrdup("120x80");
        out->size_count = 1;
    }
    free(sizes_text);
    out->include_gba = SendMessageW(GetDlgItem(dlg, IDC_C_SCAN_GBA), BM_GETCHECK, 0, 0) == BST_CHECKED;
    out->use_hash = SendMessageW(GetDlgItem(dlg, IDC_C_SCAN_HASH), BM_GETCHECK, 0, 0) == BST_CHECKED;
    out->auto_fallback = SendMessageW(GetDlgItem(dlg, IDC_C_SCAN_AUTO), BM_GETCHECK, 0, 0) == BST_CHECKED;
    return TRUE;
}

static int show_scan_dialog(HWND owner, const char *root, ScanDialogResult *out) {
    ModalDialog modal;
    memset(&modal, 0, sizeof(modal));
    modal.ctx = out;
    modal.on_ok = scan_dialog_on_ok;
    HWND dlg = create_themed_dialog(owner, L"Scan SD Card", 560, 400, L"DssccDialog");
    if (!dlg) return 0;
    modal.dlg_hwnd = dlg;
    SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)&modal);
    make_heading("Find artwork for games found on the SD card", 18, 14, 524, 22, dlg);
    char root_text[1200];
    snprintf(root_text, sizeof(root_text),
             "SD card: %s\nChoose the SD card root to preserve the folder paths used by your ROM browser.",
             root);
    make_label_muted(root_text, 18, 40, 524, 40, dlg, -1);
    make_label("Artwork Type", 18, 90, 150, 20, dlg, -1);
    HWND source = make_combo(176, 88, 240, dlg, IDC_C_SCAN_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    make_label("Thumbnail Sizes", 18, 126, 150, 20, dlg, -1);
    HWND sizes = make_combo(176, 124, 240, dlg, IDC_SCAN_SIZES);
    combo_add(sizes, "Wide and square");
    combo_add(sizes, "Wide, 120x80");
    combo_add(sizes, "Square, 80x80");
    SendMessageW(sizes, CB_SETCURSEL, 2, 0); /* Box Art default: Square, 80x80 */
    make_control(L"BUTTON", L"Include Game Boy Advance files",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                 18, 162, 360, 22, dlg, IDC_C_SCAN_GBA);
    make_control(L"BUTTON", L"Use ROM hashes if name searches fail (slower; reads ROM files)",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                 18, 190, 524, 22, dlg, IDC_C_SCAN_HASH);
    make_control(L"BUTTON", L"Try fallback providers automatically if artwork cannot be downloaded",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                 18, 218, 524, 22, dlg, IDC_C_SCAN_AUTO);
    make_label_muted("Search order: Libretro → TheGamesDB → ScreenScraper → IGDB. "
                     "Automatic fallback skips the prompt after a download fails. "
                     "ROM hash searches check TheGamesDB and ScreenScraper. "
                     "Mirrored artwork follows ROM folders under IMGS and IMGS2.",
                     18, 248, 524, 66, dlg, -1);
    make_button("Cancel", 322, 330, 100, 32, dlg, IDCANCEL);
    make_button("Scan", 430, 330, 112, 32, dlg, IDOK);
    int result = run_modal_dialog(owner, &modal);
    if (!result) {
        free(out->folder);
        out->folder = NULL;
        for (size_t i = 0; i < out->size_count; i++) free(out->sizes[i]);
        free(out->sizes);
        out->sizes = NULL;
        out->size_count = 0;
    }
    return result;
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
    gallery_clear();
    if (g_app.sd_active_index >= 0 &&
        (size_t)g_app.sd_active_index < g_app.sd_games_len) {
        int idx = g_app.sd_active_index;
        free(g_app.sd_ctx_title);
        free(g_app.sd_ctx_system);
        free(g_app.sd_ctx_path);
        free(g_app.sd_ctx_relative);
        g_app.sd_ctx_title = g_app.sd_games[idx].title;
        g_app.sd_ctx_system = g_app.sd_games[idx].system;
        g_app.sd_ctx_path = g_app.sd_games[idx].path;
        g_app.sd_ctx_relative = g_app.sd_games[idx].relative;
        memmove(&g_app.sd_games[idx], &g_app.sd_games[idx + 1],
                (g_app.sd_games_len - (size_t)idx - 1) * sizeof(*g_app.sd_games));
        g_app.sd_games_len--;
        g_app.sd_active_index = -1;
        sd_games_populate_combo();
    }
    dsscc_provider_results_free(&g_app.search_results);
    memset(&g_app.search_results, 0, sizeof(g_app.search_results));
    dsscc_pixels_free(&g_app.search_source);
    g_app.search_has_source = 0;
    HWND list = GetDlgItem(pane, IDC_S_RESULTS);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    {
        HWND loading = GetDlgItem(pane, IDC_S_LOADBAR);
        if (loading) {
            ShowWindow(loading, SW_SHOW);
            SendMessageW(loading, PBM_SETMARQUEE, TRUE, 50);
        }
    }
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
    {
        HWND loading = GetDlgItem(g_app.panes[1], IDC_S_LOADBAR);
        if (loading) {
            SendMessageW(loading, PBM_SETMARQUEE, FALSE, 0);
            ShowWindow(loading, SW_HIDE);
        }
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
    entry->rom_path = xstrdup(g_app.sd_ctx_path ? g_app.sd_ctx_path : "");
    entry->title = xstrdup(query && query[0] ? query : result->label);
    entry->old_code = xstrdup("----");
    entry->new_code = xstrdup(query && query[0] ? query : result->label);
    entry->image_path = cache_path;
    entry->size = xstrdup(size_text && size_text[0] ? size_text : "80x80");
    entry->system = xstrdup(g_app.sd_ctx_system && g_app.sd_ctx_system[0]
                                ? g_app.sd_ctx_system : system);
    entry->relative = xstrdup(g_app.sd_ctx_relative ? g_app.sd_ctx_relative : "");
    entry->crop_json = current_crop_json(pane, IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY);
    free(query); free(system); free(size_text);
    sd_games_clear_ctx();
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

static void free_custom_entry_fields(CustomEntry *e) {
    free(e->rom_path); free(e->title); free(e->old_code);
    free(e->new_code); free(e->image_path); free(e->size);
    free(e->system); free(e->relative); free(e->crop_json);
    memset(e, 0, sizeof(*e));
}

static void refresh_custom_list(void) {
    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
    if (!list) return;
    g_custom_refreshing = 1;
    size_t sel_count = 0;
    int *selected = listview_selected_data(list, &sel_count);
    ListView_DeleteAllItems(list);
    char *filter = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SYSTEM_FILTER));
    LVITEMW item;
    for (size_t i = 0; i < g_app.customs_len; i++) {
        CustomEntry *e = &g_app.customs[i];
        const char *source = e->system;
        if (!source || !source[0]) source = e->rom_path && e->rom_path[0] ? "Other" : "Manual";
        const char *image_name = "";
        char image_name_buf[512];
        if (e->image_path && e->image_path[0]) {
            const char *slash = strrchr(e->image_path, '\\');
            const char *fwd = strrchr(e->image_path, '/');
            if (fwd && (!slash || fwd > slash)) slash = fwd;
            image_name = slash ? slash + 1 : e->image_path;
        }
        (void)image_name_buf;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.lParam = (LPARAM)i;
        item.iItem = (int)i;
        item.iSubItem = 0;
        wchar_t *wide = utf8_to_wide(e->new_code ? e->new_code : "");
        item.pszText = wide ? wide : L"";
        ListView_InsertItem(list, &item);
        free(wide);
        int row = ListView_GetItemCount(list) - 1;
        listview_set_text(list, row, 1, source);
        listview_set_text(list, row, 2, e->size ? e->size : "");
        listview_set_text(list, row, 3, image_name);
    }
    for (size_t s = 0; s < sel_count; s++) {
        for (int row = 0; row < ListView_GetItemCount(list); row++) {
            LVITEMW existing;
            memset(&existing, 0, sizeof(existing));
            existing.mask = LVIF_PARAM;
            existing.iItem = row;
            if (ListView_GetItem(list, &existing) && (int)existing.lParam == selected[s]) {
                ListView_SetItemState(list, row, LVIS_SELECTED, LVIS_SELECTED);
            }
        }
    }
    free(selected);
    free(filter);
    listview_stretch_last_column(list);
    g_custom_refreshing = 0;
}

static void refresh_exceptions_list(void) {
    HWND list = GetDlgItem(g_app.panes[3], IDC_X_LIST);
    if (!list) return;
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < g_app.exceptions_len; i++) {
        ExceptionEntry *e = &g_app.exceptions[i];
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.lParam = (LPARAM)i;
        item.iItem = (int)i;
        item.iSubItem = 0;
        wchar_t *wide = utf8_to_wide(e->title ? e->title : "");
        item.pszText = wide ? wide : L"";
        ListView_InsertItem(list, &item);
        free(wide);
        int row = ListView_GetItemCount(list) - 1;
        listview_set_text(list, row, 1, e->size ? e->size : "");
        listview_set_text(list, row, 2, e->provider ? e->provider : "");
        listview_set_text(list, row, 3, e->label ? e->label : "");
    }
    listview_stretch_last_column(list);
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
    if (g_app.gba_status_label && msg->heading &&
        strncmp(msg->heading, "Converting", 10) == 0) {
        HWND bar = GetDlgItem(g_app.panes[0], IDC_B_PROGRESSBAR);
        if (bar) {
            ShowWindow(bar, SW_SHOW);
            if (msg->total > 0) {
                int pct = (int)((msg->current * 100) / msg->total);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                SendMessageW(bar, PBM_SETPOS, (WPARAM)pct, 0);
            }
        }
        set_text(g_app.gba_status_label, msg->heading);
    }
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
    ShowWindow(GetDlgItem(g_app.panes[2], IDC_C_SCAN_CANCEL), SW_HIDE);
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
    for (int i = 0; i < 4; i++) {
        g_app.region_selected[i] = selected_regions[i];
        g_app.region_enabled[i] = selected_regions[i];
    }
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
    ShowWindow(GetDlgItem(pane, IDC_B_CANCEL), SW_SHOW);
    EnableWindow(GetDlgItem(pane, IDC_B_CANCEL), TRUE);
    {
        HWND bar = GetDlgItem(pane, IDC_B_PROGRESSBAR);
        if (bar) {
            ShowWindow(bar, SW_SHOW);
            SendMessageW(bar, PBM_SETPOS, 0, 0);
        }
        if (g_app.gba_status_label) set_text(g_app.gba_status_label, "Ready to build.");
        if (g_app.gba_output_label) set_text(g_app.gba_output_label, "");
    }
    g_app.build_thread = CreateThread(NULL, 0, gba_build_thread, job, 0, NULL);
    if (!g_app.build_thread) {
        EnableWindow(GetDlgItem(pane, IDC_B_BUILD), TRUE);
        EnableWindow(GetDlgItem(pane, IDC_B_CANCEL), FALSE);
        ShowWindow(GetDlgItem(pane, IDC_B_CANCEL), SW_HIDE);
        ShowWindow(GetDlgItem(pane, IDC_B_PROGRESSBAR), SW_HIDE);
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
    ShowWindow(GetDlgItem(g_app.panes[0], IDC_B_CANCEL), SW_HIDE);
    if (g_app.gba_status_label) {
        char short_status[256];
        snprintf(short_status, sizeof(short_status), "%s. Created %zu thumbnails. %zu could not be found.",
                 done->cancelled ? "Cancelled" : "Success", done->made, done->missed);
        set_text(g_app.gba_status_label, short_status);
    }
    if (g_app.gba_output_label) {
        char output_text[1100];
        snprintf(output_text, sizeof(output_text), "%s", done->run_dir ? done->run_dir : "");
        set_text(g_app.gba_output_label, output_text);
    }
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

/* Batched window moves: moving dozens of controls one-by-one repaints
 * intermediate overlaps and leaves ghost fragments. DeferWindowPos
 * applies the whole batch atomically, and the explicit redraw after
 * scrolling erases any stale pixels from previous positions. */
static HDWP g_defer = NULL;
static int g_defer_depth = 0;

static void defer_begin(void) {
    if (g_defer_depth == 0) {
        g_defer = BeginDeferWindowPos(256);
    }
    g_defer_depth++;
}

static void defer_end(void) {
    if (g_defer_depth <= 0) return;
    if (--g_defer_depth == 0 && g_defer) {
        EndDeferWindowPos(g_defer);
        g_defer = NULL;
    }
}

static void move_ctl(HWND hwnd, int x, int y, int w, int h, UINT flags) {
    if (!hwnd) return;
    if (g_defer) {
        DeferWindowPos(g_defer, hwnd, NULL, x, y, w, h, flags);
    } else {
        SetWindowPos(hwnd, NULL, x, y, w, h, flags);
    }
}

static void redraw_pane(HWND pane) {
    if (pane) {
        RedrawWindow(pane, NULL, NULL,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
}

/* Track a control for manual scrolling of the Search left panel. */
static void scroll_track(HWND pane, HWND hwnd) {
    if (!hwnd) return;
    RECT rect;
    GetWindowRect(hwnd, &rect);
    MapWindowPoints(HWND_DESKTOP, pane, (LPPOINT)&rect, 2);
    HWND *items = realloc(g_app.scroll_items, (g_app.scroll_count + 1) * sizeof(HWND));
    RECT *orig = realloc(g_app.scroll_orig, (g_app.scroll_count + 1) * sizeof(RECT));
    if (!items || !orig) return;
    g_app.scroll_items = items;
    g_app.scroll_orig = orig;
    g_app.scroll_items[g_app.scroll_count] = hwnd;
    g_app.scroll_orig[g_app.scroll_count] = rect;
    g_app.scroll_count++;
    if (rect.bottom > g_app.scroll_max) g_app.scroll_max = rect.bottom;
}

static void scroll_apply(void) {
    HWND pane = g_app.panes[1];
    if (!pane) return;
    if (g_app.scroll_offset < 0) g_app.scroll_offset = 0;
    int max_off = g_app.scroll_max - g_app.pane_h;
    if (max_off < 0) max_off = 0;
    if (g_app.scroll_offset > max_off) g_app.scroll_offset = max_off;
    defer_begin();
    for (size_t i = 0; i < g_app.scroll_count; i++) {
        RECT *r = &g_app.scroll_orig[i];
        move_ctl(g_app.scroll_items[i], r->left, r->top - g_app.scroll_offset,
                 r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    }
    defer_end();
    redraw_pane(pane);
    if (g_app.scroll_bar) {
        SCROLLINFO info;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nMax = g_app.scroll_max;
        info.nPage = g_app.pane_h;
        info.nPos = g_app.scroll_offset;
        SetScrollInfo(g_app.scroll_bar, SB_CTL, &info, TRUE);
        ShowWindow(g_app.scroll_bar, max_off > 0 ? SW_SHOW : SW_HIDE);
    }
}

/* Track a control for manual scrolling of the GBA Pack left panel. */
static void gba_scroll_track(HWND pane, HWND hwnd) {
    if (!hwnd) return;
    RECT rect;
    GetWindowRect(hwnd, &rect);
    MapWindowPoints(HWND_DESKTOP, pane, (LPPOINT)&rect, 2);
    HWND *items = realloc(g_app.gba_scroll_items, (g_app.gba_scroll_count + 1) * sizeof(HWND));
    RECT *orig = realloc(g_app.gba_scroll_orig, (g_app.gba_scroll_count + 1) * sizeof(RECT));
    if (!items || !orig) return;
    g_app.gba_scroll_items = items;
    g_app.gba_scroll_orig = orig;
    g_app.gba_scroll_items[g_app.gba_scroll_count] = hwnd;
    g_app.gba_scroll_orig[g_app.gba_scroll_count] = rect;
    g_app.gba_scroll_count++;
    if (rect.bottom > g_app.gba_scroll_max) g_app.gba_scroll_max = rect.bottom;
}

static void gba_scroll_apply(void) {
    if (g_app.gba_scroll_offset < 0) g_app.gba_scroll_offset = 0;
    int max_off = g_app.gba_scroll_max - g_app.pane_h;
    if (max_off < 0) max_off = 0;
    if (g_app.gba_scroll_offset > max_off) g_app.gba_scroll_offset = max_off;
    defer_begin();
    for (size_t i = 0; i < g_app.gba_scroll_count; i++) {
        RECT *r = &g_app.gba_scroll_orig[i];
        move_ctl(g_app.gba_scroll_items[i], r->left, r->top - g_app.gba_scroll_offset,
                 r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    }
    defer_end();
    redraw_pane(g_app.panes[0]);
    if (g_app.gba_scroll_bar) {
        SCROLLINFO info;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nMax = g_app.gba_scroll_max;
        info.nPage = g_app.pane_h;
        info.nPos = g_app.gba_scroll_offset;
        SetScrollInfo(g_app.gba_scroll_bar, SB_CTL, &info, TRUE);
        ShowWindow(g_app.gba_scroll_bar, max_off > 0 ? SW_SHOW : SW_HIDE);
    }
}

/* Track a control for manual scrolling of the Custom middle column.
 * The scrollbar is only shown when the column exceeds the pane. */
static void cust_scroll_track(HWND pane, HWND hwnd) {
    if (!hwnd) return;
    RECT rect;
    GetWindowRect(hwnd, &rect);
    MapWindowPoints(HWND_DESKTOP, pane, (LPPOINT)&rect, 2);
    HWND *items = realloc(g_app.cust_scroll_items, (g_app.cust_scroll_count + 1) * sizeof(HWND));
    RECT *orig = realloc(g_app.cust_scroll_orig, (g_app.cust_scroll_count + 1) * sizeof(RECT));
    if (!items || !orig) return;
    g_app.cust_scroll_items = items;
    g_app.cust_scroll_orig = orig;
    g_app.cust_scroll_items[g_app.cust_scroll_count] = hwnd;
    g_app.cust_scroll_orig[g_app.cust_scroll_count] = rect;
    g_app.cust_scroll_count++;
    if (rect.bottom > g_app.cust_content_max) g_app.cust_content_max = rect.bottom;
}

static double cust_y_scale(void) {
    int vh = g_app.pane_h - 130;
    int full = g_app.cust_content_max - 72;
    if (vh < 60) vh = 60;
    if (full <= 0 || vh >= full) return 1.0;
    double ys = (double)vh / (double)full;
    return ys < 0.84 ? 0.84 : ys;
}

static void cust_scroll_apply(void) {
    double ys = cust_y_scale();
    g_app.cust_scroll_max = 72 + (int)((g_app.cust_content_max - 72) * ys);
    int vh = g_app.pane_h - 130;
    if (vh < 60) vh = 60;
    if (g_app.cust_scroll_offset < 0) g_app.cust_scroll_offset = 0;
    int max_off = g_app.cust_scroll_max - (g_app.pane_h - 58);
    if (max_off < 0) max_off = 0;
    if (g_app.cust_scroll_offset > max_off) g_app.cust_scroll_offset = max_off;
    defer_begin();
    for (size_t i = 0; i < g_app.cust_scroll_count; i++) {
        RECT *r = &g_app.cust_scroll_orig[i];
        int w = (r->right - r->left) + g_app.cust_scroll_dw;
        if (w < 40) w = 40;
        int top = 72 + (int)((r->top - 72) * ys) - g_app.cust_scroll_offset;
        int bottom = top + (r->bottom - r->top);
        /* Hide items outside (or straddling) the middle viewport so they
         * do not paint fragments over the heading/footer areas. The
         * Cancel Scan button stays hidden unless a scan is running. */
        int outside = top < 72 || bottom > g_app.pane_h - 52;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
        if (outside) {
            flags |= SWP_HIDEWINDOW;
        } else if (GetDlgCtrlID(g_app.cust_scroll_items[i]) != IDC_C_SCAN_CANCEL) {
            flags |= SWP_SHOWWINDOW;
        }
        move_ctl(g_app.cust_scroll_items[i],
                 r->left + g_app.cust_scroll_dx, top,
                 w, r->bottom - r->top, flags);
    }
    defer_end();
    if (g_app.cust_scroll_bar) {
        SCROLLINFO info;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nMax = g_app.cust_scroll_max - 72;
        if (info.nMax < 0) info.nMax = 0;
        info.nPage = vh;
        info.nPos = g_app.cust_scroll_offset;
        SetScrollInfo(g_app.cust_scroll_bar, SB_CTL, &info, TRUE);
        ShowWindow(g_app.cust_scroll_bar, max_off > 0 ? SW_SHOW : SW_HIDE);
    }
    /* Deferred moves are atomic, but repaint the whole pane so no
     * stale pixels from previous control positions can survive. */
    redraw_pane(g_app.panes[2]);
}

static void gallery_clear(void) {
    for (size_t i = 0; i < g_gallery_count; i++) {
        if (g_gallery_bitmaps[i]) DeleteObject(g_gallery_bitmaps[i]);
    }
    free(g_gallery_bitmaps);
    g_gallery_bitmaps = NULL;
    g_gallery_count = 0;
}

static HBITMAP gallery_bitmap_for(size_t index) {
    if (index >= g_app.search_results.len) return NULL;
    if (g_gallery_count != g_app.search_results.len) {
        gallery_clear();
        g_gallery_bitmaps = calloc(g_app.search_results.len ? g_app.search_results.len : 1,
                                   sizeof(HBITMAP));
        g_gallery_count = g_app.search_results.len;
        if (!g_gallery_bitmaps) return NULL;
    }
    if (g_gallery_bitmaps[index]) return g_gallery_bitmaps[index];
    DssccProviderResult *result = &g_app.search_results.items[index];
    DssccPixels decoded;
    memset(&decoded, 0, sizeof(decoded));
    if (dsscc_wic_decode(result->image_data, result->image_len, &decoded) != 0) return NULL;
    DssccPixels thumb;
    memset(&thumb, 0, sizeof(thumb));
    HBITMAP bitmap = NULL;
    if (dsscc_prepare_image(&decoded, 80, 80, 1, 0.5, 0.5, &thumb) == 0) {
        bitmap = bitmap_from_pixels(&thumb);
        dsscc_pixels_free(&thumb);
    }
    dsscc_pixels_free(&decoded);
    g_gallery_bitmaps[index] = bitmap;
    return bitmap;
}

static void sd_games_populate_combo(void) {
    HWND combo = GetDlgItem(g_app.panes[1], IDC_S_UNMATCHED);
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < g_app.sd_games_len; i++) {
        char text[640];
        const char *path = g_app.sd_games[i].path;
        const char *name = g_app.sd_games[i].title;
        if (path && path[0]) {
            const char *slash = strrchr(path, '\\');
            const char *fwd = strrchr(path, '/');
            if (fwd && (!slash || fwd > slash)) slash = fwd;
            if (slash) name = slash + 1;
        }
        snprintf(text, sizeof(text), "%s — %s", name ? name : "",
                 g_app.sd_games[i].system ? g_app.sd_games[i].system : "");
        wchar_t *wide = utf8_to_wide(text);
        if (wide) {
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)wide);
            free(wide);
        }
    }
    HWND clear_btn = GetDlgItem(g_app.panes[1], IDC_S_CLEAR_UNMATCHED);
    if (clear_btn) EnableWindow(clear_btn, g_app.sd_games_len > 0);
}

static void sd_games_free_all(void) {
    for (size_t i = 0; i < g_app.sd_games_len; i++) {
        free(g_app.sd_games[i].title);
        free(g_app.sd_games[i].system);
        free(g_app.sd_games[i].path);
        free(g_app.sd_games[i].relative);
    }
    free(g_app.sd_games);
    g_app.sd_games = NULL;
    g_app.sd_games_len = 0;
    g_app.sd_active_index = -1;
}

static void sd_games_clear_ctx(void) {
    free(g_app.sd_ctx_title);
    free(g_app.sd_ctx_system);
    free(g_app.sd_ctx_path);
    free(g_app.sd_ctx_relative);
    g_app.sd_ctx_title = NULL;
    g_app.sd_ctx_system = NULL;
    g_app.sd_ctx_path = NULL;
    g_app.sd_ctx_relative = NULL;
    g_app.sd_active_index = -1;
}

static int sd_game_key_exists(const char *path, const char *title, const char *system) {
    for (size_t i = 0; i < g_app.sd_games_len; i++) {
        if (_stricmp(g_app.sd_games[i].path ? g_app.sd_games[i].path : "", path ? path : "") == 0 &&
            _stricmp(g_app.sd_games[i].title ? g_app.sd_games[i].title : "", title ? title : "") == 0 &&
            _stricmp(g_app.sd_games[i].system ? g_app.sd_games[i].system : "",
                     system ? system : "") == 0) {
            return 1;
        }
    }
    return 0;
}

static int sd_games_append(const char *title, const char *system,
                           const char *path, const char *relative) {
    if (!title || !title[0]) return 0;
    if (sd_game_key_exists(path, title, system)) return 0;
    struct SdGame *grown = realloc(g_app.sd_games, (g_app.sd_games_len + 1) * sizeof(*grown));
    if (!grown) return 0;
    g_app.sd_games = grown;
    struct SdGame *game = &g_app.sd_games[g_app.sd_games_len++];
    game->title = xstrdup(title);
    game->system = xstrdup(system && system[0] ? system : "Game Boy Advance");
    game->path = xstrdup(path ? path : "");
    game->relative = xstrdup(relative ? relative : "");
    return 1;
}

static char *path_stem_dup(const char *path) {
    const char *base = path ? path : "";
    const char *slash = strrchr(base, '\\');
    const char *fwd = strrchr(base, '/');
    if (fwd && (!slash || fwd > slash)) slash = fwd;
    if (slash) base = slash + 1;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return xstrdup(base);
    size_t len = (size_t)(dot - base);
    char *stem = malloc(len + 1);
    if (!stem) return NULL;
    memcpy(stem, base, len);
    stem[len] = '\0';
    return stem;
}

static void import_sd_scan_report(const char *report_path) {
    uint8_t *data = NULL;
    size_t len = 0;
    char err[256];
    int imported = 0;
    /* Sibling JSON metadata takes precedence when present. */
    char json_path[1100];
    snprintf(json_path, sizeof(json_path), "%s", report_path);
    char *dot = strrchr(json_path, '.');
    char *slash = strrchr(json_path, '\\');
    char *fwd = strrchr(json_path, '/');
    if (fwd && (!slash || fwd > slash)) slash = fwd;
    if (dot && (!slash || dot > slash)) {
        strcpy(dot, ".json");
        char *dot2 = strrchr(json_path, '.');
        (void)dot2;
    } else {
        strncat(json_path, ".json", sizeof(json_path) - strlen(json_path) - 1);
    }
    FILE *probe = fopen(json_path, "rb");
    if (probe) {
        fclose(probe);
        if (dsscc_read_bounded_file(json_path, 16 * 1024 * 1024, "The scan report metadata",
                                    &data, &len, err, sizeof(err)) == 0) {
            DssccJson *root = NULL;
            if (dsscc_json_parse((const char *)data, len, &root, err, sizeof(err)) == 0 && root) {
                const DssccJson *list = dsscc_json_get(root, "unmatched_games");
                if (list && list->type == DSSCC_JSON_ARRAY) {
                    for (size_t i = 0; i < list->len; i++) {
                        const DssccJson *item = list->items[i];
                        if (!item || item->type != DSSCC_JSON_OBJECT) continue;
                        const DssccJson *title = dsscc_json_get(item, "title");
                        if (!title || title->type != DSSCC_JSON_STRING || !title->string) continue;
                        const DssccJson *system = dsscc_json_get(item, "system");
                        const DssccJson *path = dsscc_json_get(item, "path");
                        const DssccJson *relative = dsscc_json_get(item, "relative");
                        const char *sys_name = system && system->type == DSSCC_JSON_STRING
                                                   ? system->string : "Game Boy Advance";
                        const DssccSystemInfo *sys_info = dsscc_system_by_name(sys_name);
                        const char *canonical = sys_info ? sys_info->name : NULL;
                        if (sd_games_append(title->string, canonical ? canonical : sys_name,
                                            path && path->type == DSSCC_JSON_STRING ? path->string : "",
                                            relative && relative->type == DSSCC_JSON_STRING
                                                ? relative->string : "")) {
                            imported++;
                        }
                    }
                }
                dsscc_json_free(root);
            }
            free(data);
            data = NULL;
        }
    }
    if (imported == 0) {
        if (dsscc_read_bounded_file(report_path, 16 * 1024 * 1024, "The scan report",
                                    &data, &len, err, sizeof(err)) != 0) {
            char text[900];
            snprintf(text, sizeof(text), "Could not read scan report:\n%s", err);
            wchar_t *wide = utf8_to_wide(text);
            MessageBoxW(g_app.main, wide ? wide : L"", L"DS Style Card Companion",
                        MB_OK | MB_ICONWARNING);
            free(wide);
            return;
        }
        const char *prefix = "No artwork match found for ";
        const char *suffix = " on any of the media providers.";
        size_t prefix_len = strlen(prefix), suffix_len = strlen(suffix);
        char *cursor = (char *)data;
        char *end = (char *)data + len;
        while (cursor < end) {
            char *line_end = memchr(cursor, '\n', (size_t)(end - cursor));
            size_t line_len = line_end ? (size_t)(line_end - cursor) : (size_t)(end - cursor);
            while (line_len > 0 && (cursor[line_len - 1] == '\r' || cursor[line_len - 1] == ' ' ||
                                    cursor[line_len - 1] == '\t')) line_len--;
            size_t lead = 0;
            while (lead < line_len && (cursor[lead] == ' ' || cursor[lead] == '\t')) lead++;
            if (line_len >= lead + prefix_len + suffix_len &&
                memcmp(cursor + lead, prefix, prefix_len) == 0 &&
                memcmp(cursor + line_len - suffix_len, suffix, suffix_len) == 0) {
                size_t title_len = line_len - lead - prefix_len - suffix_len;
                char *title = malloc(title_len + 1);
                if (title) {
                    memcpy(title, cursor + lead + prefix_len, title_len);
                    title[title_len] = '\0';
                    const char *dot = strrchr(title, '.');
                    const char *system = dot ? dsscc_system_for_extension(dot) : NULL;
                    if (sd_games_append(title, system ? system : "Game Boy Advance", "", "")) {
                        imported++;
                    }
                    free(title);
                }
            }
            cursor = line_end ? line_end + 1 : end;
        }
        free(data);
    }
    if (imported == 0) {
        MessageBoxW(g_app.main, L"No unmatched game entries were found in that report.",
                    L"DS Style Card Companion", MB_OK);
        return;
    }
    sd_games_populate_combo();
    char status[256];
    snprintf(status, sizeof(status), "Imported %d unmatched game(s) from the scan report.", imported);
    set_text(g_app.status, status);
}

static HWND make_trackbar(HWND parent, int id, int x, int y, int w,
                          int range_min, int range_max, int pos);

static void build_search_pane(HWND pane) {
    int y = 2;
    HWND h;
    h = make_heading("Search", 6, y, 252, 22, pane); scroll_track(pane, h); y += 28;
    h = make_label("Artwork Source", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND provider = make_combo(6, y, 240, pane, IDC_S_PROVIDER);
    combo_add(provider, "Libretro");
    combo_add(provider, "Local Pack");
    combo_add(provider, "TheGamesDB");
    combo_add(provider, "ScreenScraper");
    combo_add(provider, "IGDB");
    SendMessageW(provider, CB_SETCURSEL, 0, 0);
    scroll_track(pane, provider); y += 36;
    h = make_label("System", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND system = make_combo(6, y, 240, pane, IDC_S_SYSTEM);
    size_t count = 0;
    const DssccSystemInfo *systems = dsscc_systems(&count);
    for (size_t i = 0; i < count; i++) combo_add(system, systems[i].name);
    SendMessageW(system, CB_SETCURSEL, 0, 0);
    scroll_track(pane, system); y += 36;
    h = make_label("Artwork Type", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND source = make_combo(6, y, 240, pane, IDC_S_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    scroll_track(pane, source); y += 36;
    h = make_button("Choose Local Pack…", 6, y, 244, 28, pane, IDC_S_LOCALPACK_BROWSE_2);
    scroll_track(pane, h); y += 36;
    h = make_label("Thumbnail Size", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND size_combo = make_combo(6, y, 240, pane, IDC_S_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    scroll_track(pane, size_combo); y += 36;
    h = make_label("Artwork Priority", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND region_list = make_control(L"LISTBOX", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER |
                                    LBS_NOTIFY | LBS_HASSTRINGS,
                                    6, y, 140, 72, pane, IDC_S_REGION_LIST);
    scroll_track(pane, region_list);
    h = make_button("Move Up", 152, y, 104, 22, pane, IDC_S_REGION_UP); scroll_track(pane, h);
    h = make_button("Move Down", 152, y + 26, 104, 22, pane, IDC_S_REGION_DOWN); scroll_track(pane, h);
    h = make_button("Toggle Region", 152, y + 52, 104, 22, pane, IDC_S_REGION_TOGGLE); scroll_track(pane, h);
    y += 84;
    h = make_heading("Regions", 6, y, 252, 22, pane); scroll_track(pane, h); y += 28;
    h = make_label("Game Regions", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    {
        const char *s_region_names[] = {"USA", "Europe", "Japan", "Other"};
        int s_region_ids[] = {IDC_S_REGION_USA, IDC_S_REGION_EU, IDC_S_REGION_JP, IDC_S_REGION_OTHER};
        for (int i = 0; i < 4; i++) {
            wchar_t *wide = utf8_to_wide(s_region_names[i]);
            HWND check = make_control(L"BUTTON", wide ? wide : L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      6, y, 244, 22, pane, s_region_ids[i]);
            free(wide);
            SendMessageW(check, BM_SETCHECK,
                         g_app.region_enabled[i] ? BST_CHECKED : BST_UNCHECKED, 0);
            scroll_track(pane, check);
            y += 24;
        }
    }
    y += 10;
    h = make_label("Game", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    h = make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
                     6, y, 244, 24, pane, IDC_S_QUERY);
    scroll_track(pane, h); y += 34;
    h = make_label("Games Without Artwork Matches", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    HWND unmatched = make_combo(6, y, 244, pane, IDC_S_UNMATCHED);
    scroll_track(pane, unmatched); y += 34;
    h = make_button("Import Scan Report…", 6, y, 244, 28, pane, IDC_S_IMPORT_REPORT);
    scroll_track(pane, h); y += 34;
    HWND clear_btn = make_button("Clear Unmatched Games", 6, y, 244, 28, pane, IDC_S_CLEAR_UNMATCHED);
    EnableWindow(clear_btn, FALSE);
    scroll_track(pane, clear_btn); y += 38;
    h = make_button("Search Artwork", 6, y, 244, 32, pane, IDC_S_SEARCH);
    scroll_track(pane, h); y += 44;
    h = make_label("Artwork", 6, y, 252, 18, pane, -1); scroll_track(pane, h); y += 22;
    h = make_button("Use Local Image…", 6, y, 244, 28, pane, IDC_S_LOCAL);
    scroll_track(pane, h); y += 34;
    h = make_button("Add to Custom Pack", 6, y, 244, 28, pane, IDC_S_ADD_CUSTOM);
    scroll_track(pane, h); y += 34;
    h = make_button("Add GBA Exception", 6, y, 244, 28, pane, IDC_S_ADD_EXCEPTION);
    scroll_track(pane, h); y += 36;
    make_label_muted(g_app.local_pack_path && g_app.local_pack_path[0]
                         ? g_app.local_pack_path : "No local pack selected",
                     6, y, 244, 34, pane, IDC_S_LOCALPACK_LABEL);

    g_app.scroll_bar = make_control(L"SCROLLBAR", L"",
                                    WS_CHILD | SBS_VERT, 262, 2, 14,
                                    g_app.pane_h - 4, pane, IDC_S_LEFTSCROLL);

    /* Center column: preview and crop. */
    int cx = 284;
    make_heading("Preview", cx, 2, 420, 22, pane);
    /* Python preview label requests a huge height and fills the column,
     * pushing info/crop below the fold at the default window size. */
    int preview_h = g_app.pane_h - 34;
    if (preview_h < 200) preview_h = 200;
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 cx, 30, 420, preview_h, pane, IDC_S_PREVIEW);
    int info_y = 38 + preview_h;
    make_label_muted("", cx, info_y, 420, 20, pane, IDC_S_PREVIEW_INFO);
    make_control(L"msctls_progress32", L"", WS_CHILD | PBS_MARQUEE,
                 cx, info_y + 24, 240, 16, pane, IDC_S_LOADBAR);
    make_heading_id("Crop", cx, info_y + 52, 420, 22, pane, IDC_S_H_CROP);
    struct { const char *label; int slider_id; int value_id; int lo; int hi; int pos; } crops[] = {
        {"Zoom", IDC_S_ZOOM, IDC_S_ZOOM_VAL, 100, 300, 100},
        {"Move X", IDC_S_MOVEX, IDC_S_MOVEX_VAL, 0, 200, 100},
        {"Move Y", IDC_S_MOVEY, IDC_S_MOVEY_VAL, 0, 200, 100},
    };
    static const int s_crop_label_ids[3] = {IDC_S_CROP_L0, IDC_S_CROP_L1, IDC_S_CROP_L2};
    for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
        int bx = cx + (int)i * 147;
        make_label(crops[i].label, bx, info_y + 80, 70, 18, pane, s_crop_label_ids[i]);
        make_label(i == 0 ? "1.00" : "0", bx + 90, info_y + 80, 50, 18, pane, crops[i].value_id);
        make_trackbar(pane, crops[i].slider_id, bx, info_y + 100, 135,
                      crops[i].lo, crops[i].hi, crops[i].pos);
    }

    /* Right column: search results gallery. */
    int rx = 728;
    make_heading_id("Search Results", rx, 2, 380, 22, pane, IDC_S_H_RESULTS);
    HWND results = make_control(L"LISTBOX", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER |
                                LBS_NOTIFY | LBS_HASSTRINGS | WS_VSCROLL | LBS_OWNERDRAWFIXED,
                                rx, 30, 382, g_app.pane_h - 34, pane, IDC_S_RESULTS);
    SendMessageW(results, LB_SETITEMHEIGHT, 0, 104);
}

static HWND make_trackbar(HWND parent, int id, int x, int y, int w,
                          int range_min, int range_max, int pos) {
    HWND slider = make_control(L"msctls_trackbar32", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                               x, y, w, 24, parent, id);
    SendMessageW(slider, TBM_SETRANGEMIN, TRUE, range_min);
    SendMessageW(slider, TBM_SETRANGEMAX, TRUE, range_max);
    SendMessageW(slider, TBM_SETPOS, TRUE, pos);
    return slider;
}

static const char *const REGION_NAMES[4] = {"USA", "Europe", "Japan", "Other"};

/* Keeps the GBA checkboxes and the Search priority list in sync with the
 * shared region_order/region_enabled state. */
static void sync_region_ui(void) {
    static const int check_specs[2][5] = {
        {0, IDC_B_REGION_USA, IDC_B_REGION_EU, IDC_B_REGION_JP, IDC_B_REGION_OTHER},
        {1, IDC_S_REGION_USA, IDC_S_REGION_EU, IDC_S_REGION_JP, IDC_S_REGION_OTHER}};
    for (int s = 0; s < 2; s++) {
        for (int i = 0; i < 4; i++) {
            HWND check = GetDlgItem(g_app.panes[check_specs[s][0]], check_specs[s][1 + i]);
            if (check) {
                SendMessageW(check, BM_SETCHECK,
                             g_app.region_enabled[i] ? BST_CHECKED : BST_UNCHECKED, 0);
            }
        }
    }
    for (int i = 0; i < 4; i++) {
        g_app.region_selected[i] = g_app.region_enabled[i];
    }
    static const int list_specs[2][2] = {{1, IDC_S_REGION_LIST}, {0, IDC_B_REGION_LIST}};
    for (int li = 0; li < 2; li++) {
        HWND list = GetDlgItem(g_app.panes[list_specs[li][0]], list_specs[li][1]);
        if (!list) continue;
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (int pos = 0; pos < 4; pos++) {
            int idx = g_app.region_order[pos];
            char text[48];
            snprintf(text, sizeof(text), "[%c] %s",
                     g_app.region_enabled[idx] ? 'x' : ' ', REGION_NAMES[idx]);
            wchar_t *wide = utf8_to_wide(text);
            if (wide) {
                LRESULT item = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide);
                if (item != LB_ERR) {
                    SendMessageW(list, LB_SETITEMDATA, (WPARAM)item, (LPARAM)(intptr_t)idx);
                }
                free(wide);
            }
        }
    }
}

static void build_gba_pane(HWND pane) {
    int y = 2;
    HWND h;
    h = make_heading("Pack Options", 6, y, 244, 22, pane); gba_scroll_track(pane, h); y += 30;
    h = make_label("Artwork Source", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 22;
    HWND provider = make_combo(6, y, 244, pane, IDC_B_PROVIDER);
    combo_add(provider, "Libretro");
    combo_add(provider, "Local Pack");
    combo_add(provider, "TheGamesDB");
    combo_add(provider, "ScreenScraper");
    combo_add(provider, "IGDB");
    SendMessageW(provider, CB_SETCURSEL, 0, 0);
    gba_scroll_track(pane, provider);
    y += 34;
    h = make_label("Artwork Type", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 22;
    HWND source = make_combo(6, y, 244, pane, IDC_B_SOURCE);
    combo_add(source, "Box Art");
    combo_add(source, "Gameplay Screenshot");
    combo_add(source, "Title Screen");
    SendMessageW(source, CB_SETCURSEL, 0, 0);
    gba_scroll_track(pane, source);
    y += 38;
    h = make_label("Local Pack", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 22;
    h = make_button("Choose Folder…", 6, y, 244, 28, pane, IDC_B_LOCALPACK_BTN); gba_scroll_track(pane, h);
    y += 36;
    h = make_label_muted(g_app.local_pack_path && g_app.local_pack_path[0]
                         ? g_app.local_pack_path : "No local pack selected",
                         6, y, 244, 34, pane, IDC_B_LOCALPACK_LABEL); gba_scroll_track(pane, h); y += 40;
    h = make_label("Thumbnail Size", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 22;
    HWND size_combo = make_combo(6, y, 244, pane, IDC_B_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    gba_scroll_track(pane, size_combo);
    y += 38;
    /* Native checkboxes kept for this group on purpose. */
    h = make_control(L"BUTTON", L"Build exceptions only",
                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                     6, y, 244, 22, pane, IDC_B_EXC_ONLY); gba_scroll_track(pane, h);
    y += 36;
    h = make_button("Build Pack", 6, y, 244, 34, pane, IDC_B_BUILD); gba_scroll_track(pane, h);
    y += 42;
    HWND cancel = make_button("Cancel Build", 6, y, 244, 32, pane, IDC_B_CANCEL);
    ShowWindow(cancel, SW_HIDE);
    gba_scroll_track(pane, cancel);
    y += 48;
    h = make_heading("Regions", 6, y, 244, 22, pane); gba_scroll_track(pane, h); y += 28;
    h = make_label("Game Regions", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 22;
    const char *region_names[] = {"USA", "Europe", "Japan", "Other"};
    int region_ids[] = {IDC_B_REGION_USA, IDC_B_REGION_EU, IDC_B_REGION_JP, IDC_B_REGION_OTHER};
    for (int i = 0; i < 4; i++) {
        wchar_t *wide = utf8_to_wide(region_names[i]);
        HWND check = make_control(L"BUTTON", wide ? wide : L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  6, y, 244, 22, pane, region_ids[i]);
        free(wide);
        SendMessageW(check, BM_SETCHECK,
                     g_app.region_enabled[i] ? BST_CHECKED : BST_UNCHECKED, 0);
        gba_scroll_track(pane, check);
        y += 24;
    }
    y += 2;
    h = make_label("Artwork Priority", 6, y, 244, 18, pane, -1); gba_scroll_track(pane, h); y += 20;
    HWND region_list = make_control(L"LISTBOX", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                    LBS_NOTIFY | LBS_HASSTRINGS,
                                    6, y, 130, 76, pane, IDC_B_REGION_LIST);
    gba_scroll_track(pane, region_list);
    h = make_button("Move Up", 144, y, 106, 22, pane, IDC_B_REGION_UP); gba_scroll_track(pane, h);
    h = make_button("Move Down", 144, y + 26, 106, 22, pane, IDC_B_REGION_DOWN); gba_scroll_track(pane, h);
    h = make_button("Toggle Region", 144, y + 52, 106, 22, pane, IDC_B_REGION_TOGGLE); gba_scroll_track(pane, h);

    g_app.gba_scroll_bar = make_control(L"SCROLLBAR", L"",
                                        WS_CHILD | SBS_VERT, 254, 2, 14,
                                        g_app.pane_h - 4, pane, IDC_B_LEFTSCROLL);

    /* Center column: preview and crop. */
    int cx = 274;
    make_heading("Preview", cx, 2, 340, 22, pane);
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 cx, 30, 340, 210, pane, IDC_B_PREVIEW);
    g_app.gba_preview_info = make_label_muted(
        "Change an artwork option or click\nRefresh Preview.",
        cx, 248, 340, 36, pane, IDC_B_PREVIEW_INFO);
    HWND loading = make_control(L"msctls_progress32", L"",
                                WS_CHILD | PBS_MARQUEE,
                                cx, 288, 180, 16, pane, IDC_B_LOADBAR);
    SendMessageW(loading, PBM_SETBKCOLOR, 0, (LPARAM)THEME_FIELD);
    SendMessageW(loading, PBM_SETBARCOLOR, 0, (LPARAM)THEME_ACCENT);
    (void)loading;
    make_heading_id("Preview Crop", cx, 316, 340, 22, pane, IDC_B_H_CROP);
    struct { const char *label; int slider_id; int value_id; int lo; int hi; int pos; } crops[] = {
        {"Zoom", IDC_B_ZOOM, IDC_B_ZOOM_VAL, 100, 300, 100},
        {"Move X", IDC_B_MOVEX, IDC_B_MOVEX_VAL, 0, 200, 100},
        {"Move Y", IDC_B_MOVEY, IDC_B_MOVEY_VAL, 0, 200, 100},
    };
    int cy = 344;
    static const int b_crop_label_ids[3] = {IDC_B_CROP_L0, IDC_B_CROP_L1, IDC_B_CROP_L2};
    for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
        make_label(crops[i].label, cx, cy, 120, 18, pane, b_crop_label_ids[i]);
        make_label(i == 0 ? "1.00" : "0", cx + 240, cy, 100, 18, pane, crops[i].value_id);
        make_trackbar(pane, crops[i].slider_id, cx, cy + 20, 340,
                      crops[i].lo, crops[i].hi, crops[i].pos);
        cy += 58;
    }
    make_button("Refresh Preview", cx, cy + 4, 340, 32, pane, IDC_B_REFRESH_PREVIEW);

    /* Right column: build progress. */
    int rx = 632;
    make_heading("Build Progress", rx, 2, 460, 22, pane);
    HWND bar = make_control(L"msctls_progress32", L"",
                            WS_CHILD | PBS_SMOOTH,
                            rx, 34, 460, 18, pane, IDC_B_PROGRESSBAR);
    SendMessageW(bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(bar, PBM_SETBKCOLOR, 0, (LPARAM)THEME_FIELD);
    SendMessageW(bar, PBM_SETBARCOLOR, 0, (LPARAM)THEME_ACCENT);
    ShowWindow(bar, SW_HIDE);
    g_app.gba_status_label = make_label_muted("Ready to build.", rx, 62, 460, 44,
                                              pane, IDC_B_STATUSLBL);
    g_app.gba_output_label = make_label_muted("", rx, 114, 460, 40,
                                              pane, IDC_B_OUTPUTLBL);
}
static void build_custom_pane(HWND pane) {
    make_heading("Artwork Entries", 6, 2, 600, 22, pane);
    make_label_muted("Add artwork for games found on your SD card. 'Mirrored' preserves full game library paths; "
                     "'Custom' uses a single folder with a 255 total file limit.",
                     6, 30, 1100, 36, pane, IDC_C_DESC);

    /* Left: entries list with column headings. */
    static const char *const custom_titles[] = {"Artwork name", "System", "Size", "Image"};
    static const int custom_widths[] = {189, 90, 63, 108};
    make_listview(pane, IDC_C_LIST, 6, 72, 470, g_app.pane_h - 72 - 58,
                  custom_titles, custom_widths, 4);

    /* Middle action column. */
    int ax = 500;
    int ay = 72;
    HWND mh;
    mh = make_button("Scan SD Card…", ax, ay, 190, 32, pane, IDC_C_SCAN); cust_scroll_track(pane, mh); ay += 44;
    HWND scan_cancel = make_button("Cancel Scan", ax, ay, 190, 28, pane, IDC_C_SCAN_CANCEL);
    ShowWindow(scan_cancel, SW_HIDE); cust_scroll_track(pane, scan_cancel); ay += 36;
    mh = make_button("Add ROMs…", ax, ay, 190, 28, pane, IDC_C_ADD_ROMS); cust_scroll_track(pane, mh); ay += 36;
    mh = make_button("Add Name…", ax, ay, 190, 28, pane, IDC_C_ADD_NAME); cust_scroll_track(pane, mh); ay += 36;
    mh = make_button("Set Image…", ax, ay, 190, 28, pane, IDC_C_SET_IMAGE); cust_scroll_track(pane, mh); ay += 36;
    mh = make_button("Remove Selected", ax, ay, 190, 28, pane, IDC_C_REMOVE); cust_scroll_track(pane, mh); ay += 36;
    mh = make_button("Clear All", ax, ay, 190, 28, pane, IDC_C_CLEAR_ALL); cust_scroll_track(pane, mh); ay += 44;
    mh = make_label("Thumbnail Size", ax, ay, 190, 18, pane, IDC_C_L_THUMB); cust_scroll_track(pane, mh); ay += 22;
    HWND size_combo = make_combo(ax, ay, 190, pane, IDC_C_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    cust_scroll_track(pane, size_combo);
    ay += 38;
    mh = make_label("Name (Custom)", ax, ay, 190, 18, pane, IDC_C_L_NAME); cust_scroll_track(pane, mh); ay += 22;
    mh = make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER,
                      ax, ay, 190, 24, pane, IDC_C_NAME); cust_scroll_track(pane, mh);
    ay += 34;
    mh = make_label("Output Layout", ax, ay, 190, 18, pane, IDC_C_L_LAYOUT); cust_scroll_track(pane, mh); ay += 22;
    HWND layout = make_combo(ax, ay, 190, pane, IDC_C_LAYOUT);
    combo_add(layout, "Mirrored");
    combo_add(layout, "Custom");
    SendMessageW(layout, CB_SETCURSEL, 0, 0);
    cust_scroll_track(pane, layout);
    ay += 34;
    mh = make_label_muted("Mirrored artwork follows game library paths. Custom artwork uses one folder and supports up to 255 files.",
                            ax, ay, 190, 88, pane, IDC_C_L_LAYOUTDESC); cust_scroll_track(pane, mh);
    ay += 96;
    mh = make_button("Apply Name", ax, ay, 190, 28, pane, IDC_C_APPLY_NAME); cust_scroll_track(pane, mh);

    g_app.cust_scroll_bar = make_control(L"SCROLLBAR", L"",
                                         WS_CHILD | SBS_VERT, 698, 72, 14,
                                         g_app.pane_h - 72 - 58, pane, IDC_C_MIDSCROLL);

    /* Right column: entry preview and crop. */
    int rx = 714;
    make_heading_id("Entry Preview", rx, 72, 340, 22, pane, IDC_C_H_PREVIEW);
    /* Python preview label fills the column (pack_propagate False with a
     * large requested size), pushing info/crop below the fold by default. */
    int entry_preview_h = g_app.pane_h - 158;
    if (entry_preview_h < 200) entry_preview_h = 200;
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 rx, 100, 390, entry_preview_h, pane, IDC_C_PREVIEW);
    int entry_info_y = 108 + entry_preview_h;
    g_app.custom_preview_info = make_label_muted(
        "Select an entry to preview its image.", rx, entry_info_y, 390, 36, pane, IDC_C_PREVIEW_INFO);
    struct { const char *label; int slider_id; int value_id; int lo; int hi; int pos; } crops[] = {
        {"Zoom", IDC_C_ZOOM, IDC_C_ZOOM_VAL, 100, 300, 100},
        {"Move X", IDC_C_MOVEX, IDC_C_MOVEX_VAL, 0, 200, 100},
        {"Move Y", IDC_C_MOVEY, IDC_C_MOVEY_VAL, 0, 200, 100},
    };
    static const int c_crop_label_ids[3] = {IDC_C_CROP_L0, IDC_C_CROP_L1, IDC_C_CROP_L2};
    for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
        int bx = rx + (int)i * 132;
        make_label(crops[i].label, bx, entry_info_y + 48, 60, 18, pane, c_crop_label_ids[i]);
        make_label(i == 0 ? "1.00" : "0", bx + 60, entry_info_y + 48, 50, 18, pane, crops[i].value_id);
        make_trackbar(pane, crops[i].slider_id, bx, entry_info_y + 68, 120,
                      crops[i].lo, crops[i].hi, crops[i].pos);
    }

    /* Footer: build button and system filter. */
    int fy = g_app.pane_h - 46;
    make_button("Build Pack", 6, fy, 130, 32, pane, IDC_C_BUILD);
    make_label("For", 144, fy + 6, 24, 18, pane, -1);
    HWND filter_combo = make_combo(172, fy, 200, pane, IDC_C_SYSTEM_FILTER);
    combo_add(filter_combo, "All");
    SendMessageW(filter_combo, CB_SETCURSEL, 0, 0);
}

static void build_exceptions_pane(HWND pane) {
    make_heading("Per-game Exceptions", 6, 2, 600, 22, pane);
    static const char *const exc_titles[] = {"Game", "Size", "Source", "Artwork"};
    static const int exc_widths[] = {370, 109, 174, 435};
    make_listview(pane, IDC_X_LIST, 6, 34, 1108, g_app.pane_h - 34 - 48,
                  exc_titles, exc_widths, 4);
    make_button("Remove Selected", 6, g_app.pane_h - 42, 1108, 32, pane, IDC_X_REMOVE);
}

static void build_esv_pane(HWND pane) {
    make_heading("Jagoomba Color Save Converter", 6, 2, 600, 22, pane);
    make_label_muted("Scan SYSTEM\\SAVER for Jagoomba .esv archives and .sav files. "
                     "ESV archives can contain multiple game saves. Extracted .sav "
                     "files are placed beside their source .esv; .sav files need matching "
                     "GB/GBC ROMs on the SD card to build an ESV archive. "
                     "Existing archives are merged so other saves and savestates are kept. "
                     "Select the files you want to convert; for SAV → ESV, you "
                     "can also select one existing ESV archive to merge into.",
                     6, 28, 1108, 54, pane, IDC_E_DESC);
    make_label("SAVER folder", 6, 90, 100, 20, pane, IDC_E_FOLDER_LBL);
    make_control(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP,
                 112, 88, 700, 26, pane, IDC_E_FOLDER);
    make_button("Choose SD Root…", 820, 86, 140, 28, pane, IDC_E_BROWSE);
    make_button("Refresh Scan", 968, 86, 140, 28, pane, IDC_E_REFRESH);
    static const char *const esv_titles[] = {"File", "Format", "Size"};
    static const int esv_widths[] = {740, 185, 163};
    make_listview(pane, IDC_E_LIST, 6, 122, 1108, g_app.pane_h - 122 - 52,
                  esv_titles, esv_widths, 3);
    int by = g_app.pane_h - 44;
    HWND sav_btn = make_button("Convert ESV → SAV", 6, by, 170, 32, pane, IDC_E_TO_SAV);
    HWND esv_btn = make_button("Convert SAV → ESV", 184, by, 170, 32, pane, IDC_E_TO_ESV);
    EnableWindow(sav_btn, FALSE);
    EnableWindow(esv_btn, FALSE);
    make_label_muted("Choose an SD card root and scan SYSTEM\\SAVER.",
                     366, by + 6, 740, 20, pane, IDC_E_STATUS);
}

static void build_converter_pane(HWND pane) {
    make_heading("Image to GBA BMP Converter", 6, 2, 700, 22, pane);
    make_label_muted("Crop and position an image, then export a GBA-ready 16-bit BMP. "
                     "Transparent areas use the\nkernel's black color key.",
                     6, 28, 900, 36, pane, -1);
    int y = 72;
    make_heading("Source", 6, y, 252, 22, pane); y += 28;
    make_button("Import Image…", 6, y, 252, 28, pane, IDC_I_IMPORT); y += 36;
    make_label("No image imported.", 6, y, 252, 20, pane, IDC_I_SOURCE); y += 30;
    make_label("Output Size", 6, y, 252, 18, pane, IDC_I_L_SIZE); y += 22;
    HWND size_combo = make_combo(6, y, 180, pane, IDC_I_SIZE);
    combo_add(size_combo, "80x80");
    combo_add(size_combo, "120x80");
    SendMessageW(size_combo, CB_SETCURSEL, 0, 0);
    y += 36;
    make_heading_id("Crop", 6, y, 252, 22, pane, IDC_I_H_CROP); y += 30;
    struct { const char *label; int slider_id; int value_id; int lo; int hi; int pos; } crops[] = {
        {"Zoom", IDC_I_ZOOM, IDC_I_ZOOM_VAL, 100, 300, 100},
        {"Move X", IDC_I_MOVEX, IDC_I_MOVEX_VAL, 0, 200, 100},
        {"Move Y", IDC_I_MOVEY, IDC_I_MOVEY_VAL, 0, 200, 100},
    };
    static const int i_crop_label_ids[3] = {IDC_I_CROP_L0, IDC_I_CROP_L1, IDC_I_CROP_L2};
    for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
        make_label(crops[i].label, 6, y, 60, 18, pane, i_crop_label_ids[i]);
        make_label(i == 0 ? "1.00" : "0", 66, y, 60, 18, pane, crops[i].value_id);
        make_trackbar(pane, crops[i].slider_id, 6, y + 20, 252,
                      crops[i].lo, crops[i].hi, crops[i].pos);
        y += 52;
    }
    make_button("Reset Crop", 6, y, 122, 32, pane, IDC_I_RESET);
    make_button("Export .bmp…", 136, y, 122, 32, pane, IDC_I_EXPORT);

    make_heading("Preview", 274, 72, 400, 22, pane);
    make_control(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                 274, 98, 834, g_app.pane_h - 98 - 14, pane, IDC_I_PREVIEW);
}

static HWND make_settings_edit(HWND pane, int id, int x, int y, int w, int password) {
    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
    if (password) style |= ES_PASSWORD;
    return make_control(L"EDIT", L"", style, x, y, w, 26, pane, id);
}

static void build_settings_pane(HWND pane) {
    make_heading("Provider Credentials", 6, 2, 500, 22, pane);
    int y = 36;
    make_label("Local pack folder", 6, y + 4, 256, 18, pane, IDC_SET_L0);
    make_settings_edit(pane, IDC_SET_LOCALPACK, 264, y, 486, 0);
    make_button("Browse", 762, y - 2, 120, 28, pane, IDC_SET_LOCALPACK_BROWSE);
    y += 36;
    make_control(L"BUTTON", L"Prefer local-pack matches over cached or online artwork",
                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                 264, y, 560, 22, pane, IDC_SET_LOCAL_PRIORITY);
    y += 36;
    make_label("IGDB Client ID", 6, y + 4, 256, 18, pane, IDC_SET_L1);
    make_settings_edit(pane, IDC_SET_IGDB_ID, 264, y, 486, 0);
    y += 36;
    make_label("IGDB Client Secret", 6, y + 4, 256, 18, pane, IDC_SET_L2);
    make_settings_edit(pane, IDC_SET_IGDB_SECRET, 264, y, 366, 1);
    make_button("Show", 638, y - 2, 80, 28, pane, IDC_SET_SHOW_IGDB_SECRET);
    make_button("Test Credentials", 762, y - 2, 160, 28, pane, IDC_SET_TEST_IGDB);
    y += 36;
    make_label("TheGamesDB API key", 6, y + 4, 256, 18, pane, IDC_SET_L3);
    make_settings_edit(pane, IDC_SET_TGDB, 264, y, 366, 1);
    make_button("Show", 638, y - 2, 80, 28, pane, IDC_SET_SHOW_TGDB);
    make_button("Test Key", 762, y - 2, 160, 28, pane, IDC_SET_TEST_TGDB);
    y += 36;
    make_label("ScreenScraper developer ID", 6, y + 4, 256, 18, pane, IDC_SET_L4);
    make_settings_edit(pane, IDC_SET_SS_ID, 264, y, 486, 0);
    make_button("Test Credentials", 762, y - 2, 160, 28, pane, IDC_SET_TEST_SS);
    y += 36;
    make_label("ScreenScraper developer password", 6, y + 4, 256, 18, pane, IDC_SET_L5);
    make_settings_edit(pane, IDC_SET_SS_PASS, 264, y, 366, 1);
    make_button("Show", 638, y - 2, 80, 28, pane, IDC_SET_SHOW_SS_PASS);
    y += 36;
    make_label("ScreenScraper username (optional)", 6, y + 4, 256, 18, pane, IDC_SET_L6);
    make_settings_edit(pane, IDC_SET_SS_USER, 264, y, 486, 0);
    y += 36;
    make_label("ScreenScraper password (optional)", 6, y + 4, 256, 18, pane, IDC_SET_L7);
    make_settings_edit(pane, IDC_SET_SS_USERPASS, 264, y, 366, 1);
    make_button("Show", 638, y - 2, 80, 28, pane, IDC_SET_SHOW_SS_PASS2);
    y += 42;
    make_label_muted("Fallback order: Libretro → TheGamesDB → ScreenScraper → IGDB. IGDB uses your Twitch Client ID "
                     "and Secret; the app handles access tokens. ScreenScraper requires developer credentials. "
                     "Account username and password are optional, but must be entered together. Providers without "
                     "valid credentials or a matching system are skipped.",
                     264, y, 708, 64, pane, IDC_SET_HELP);
    y += 72;
    make_button("Get TheGamesDB API key", 264, y, 190, 30, pane, IDC_SET_LINK_TGDB);
    make_button("Get IGDB credentials", 462, y, 170, 30, pane, IDC_SET_LINK_IGDB);
    make_button("ScreenScraper API access", 640, y, 200, 30, pane, IDC_SET_LINK_SS);
    make_button("Save Settings", 848, y, 140, 30, pane, IDC_SET_SAVE);
    g_app.settings_saved_label = make_label("", 996, y + 4, 30, 22, pane, -1);
    if (g_app.settings_saved_label && g_theme_font_section) {
        SendMessageW(g_app.settings_saved_label, WM_SETFONT,
                     (WPARAM)g_theme_font_section, TRUE);
    }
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
        msg == WM_VSCROLL || msg == WM_MOUSEWHEEL || msg == WM_DRAWITEM ||
        msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX ||
        msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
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
        HWND edit = GetDlgItem(pane, fields[i].id);
        if (edit) set_text(edit, *fields[i].slot ? *fields[i].slot : "");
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
        HWND edit = GetDlgItem(pane, fields[i].id);
        if (!edit) continue;
        char *value = get_text(edit);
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
    size_t sel_count = 0;
    int *selected = listview_selected_data(list, &sel_count);
    if (sel_count == 0) {
        free(selected);
        return NULL;
    }
    char **files = calloc(sel_count, sizeof(char *));
    if (!files) {
        free(selected);
        return NULL;
    }
    size_t filled = 0;
    for (size_t i = 0; i < sel_count; i++) {
        int idx = selected[i];
        if (idx < 0 || (size_t)idx >= g_app.esv_files_len) continue;
        files[filled++] = xstrdup(g_app.esv_files[idx]);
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
    char **paths;
    size_t len;
    size_t cap;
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
    if (walk->len == walk->cap) {
        size_t nc = walk->cap ? walk->cap * 2 : 16;
        char **grown = realloc(walk->paths, nc * sizeof(char *));
        if (!grown) return 0;
        walk->paths = grown;
        walk->cap = nc;
    }
    walk->paths[walk->len++] = xstrdup(path);
    return 0;
}

static void format_size_with_commas(long long size, char *out, size_t out_size) {
    char digits[32];
    snprintf(digits, sizeof(digits), "%lld", size);
    size_t len = strlen(digits);
    size_t wpos = 0;
    for (size_t i = 0; i < len; i++) {
        if (i > 0 && (len - i) % 3 == 0 && wpos + 1 < out_size) out[wpos++] = ',';
        if (wpos + 1 < out_size) out[wpos++] = digits[i];
    }
    out[wpos] = '\0';
}

static void refresh_esv_list(void) {
    HWND pane = g_app.panes[4];
    if (!pane) return;
    HWND list = GetDlgItem(pane, IDC_E_LIST);
    HWND folder_edit = GetDlgItem(pane, IDC_E_FOLDER);
    char *folder = folder_edit ? esv_trimmed(get_text(folder_edit)) : NULL;
    if (folder_edit && !folder) folder = xstrdup("");
    for (size_t i = 0; i < g_app.esv_files_len; i++) free(g_app.esv_files[i]);
    free(g_app.esv_files);
    g_app.esv_files = NULL;
    g_app.esv_files_len = 0;
    if (list) ListView_DeleteAllItems(list);
    EsvWalkCtx walk = {0};
    int found = folder && folder[0] && esv_is_dir(folder);
    if (found) dsscc_walk_tree(folder, esv_walk_cb, &walk);
    g_app.esv_files = walk.paths;
    g_app.esv_files_len = walk.len;
    if (list) {
        for (size_t i = 0; i < walk.len; i++) {
            const char *path = walk.paths[i];
            const char *name = esv_base_name(path);
            int is_esv = esv_has_suffix(path, ".esv");
            LVITEMW item;
            memset(&item, 0, sizeof(item));
            item.mask = LVIF_TEXT | LVIF_PARAM;
            item.lParam = (LPARAM)i;
            item.iItem = (int)i;
            item.iSubItem = 0;
            wchar_t *wide = utf8_to_wide(name);
            item.pszText = wide ? wide : L"";
            ListView_InsertItem(list, &item);
            free(wide);
            int row = ListView_GetItemCount(list) - 1;
            listview_set_text(list, row, 1, is_esv ? "ESV" : "SAV");
            struct stat st;
            char size_text[48];
            if (stat(path, &st) == 0) {
                char number[32];
                format_size_with_commas((long long)st.st_size, number, sizeof(number));
                snprintf(size_text, sizeof(size_text), "%s bytes", number);
            } else {
                snprintf(size_text, sizeof(size_text), "Unavailable");
            }
            listview_set_text(list, row, 2, size_text);
        }
    }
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
    listview_stretch_last_column(list);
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
    g_app.cur_tab = index;
    SendMessageW(g_app.tabs, TCM_SETCURSEL, (WPARAM)index, 0);
    for (int i = 0; i < 7; i++) {
        ShowWindow(g_app.panes[i], i == index ? SW_SHOW : SW_HIDE);
    }
    if (g_app.panes[index]) {
        SetWindowPos(g_app.panes[index], HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

/* Decodes the embedded header logo (Python resizes it to 210x78). */
static HBITMAP load_logo_bitmap(HINSTANCE instance) {
    HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(IDR_LOGO_PNG), RT_RCDATA);
    if (!res) return NULL;
    HGLOBAL loaded = LoadResource(instance, res);
    const uint8_t *data = (const uint8_t *)LockResource(loaded);
    DWORD len = SizeofResource(instance, res);
    if (!data || len == 0) return NULL;
    DssccPixels src;
    memset(&src, 0, sizeof(src));
    if (dsscc_wic_decode(data, len, &src) != 0) return NULL;
    DssccPixels resized;
    memset(&resized, 0, sizeof(resized));
    if (dsscc_resize_bilinear(&src, 210, 78, &resized) != 0) {
        dsscc_pixels_free(&src);
        return NULL;
    }
    dsscc_pixels_free(&src);
    HDC screen_dc = GetDC(NULL);
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 210;
    info.bmiHeader.biHeight = -78;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(screen_dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen_dc);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        dsscc_pixels_free(&resized);
        return NULL;
    }
    uint8_t *dst = (uint8_t *)bits;
    size_t count = (size_t)resized.width * resized.height;
    for (size_t i = 0; i < count; i++) {
        dst[i * 4] = resized.rgba[i * 4 + 2];
        dst[i * 4 + 1] = resized.rgba[i * 4 + 1];
        dst[i * 4 + 2] = resized.rgba[i * 4];
        dst[i * 4 + 3] = resized.rgba[i * 4 + 3];
    }
    dsscc_pixels_free(&resized);
    return bitmap;
}

static void theme_fill(HDC dc, const RECT *rc, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, rc, brush);
    DeleteObject(brush);
}

static void draw_theme_button(LPDRAWITEMSTRUCT dis) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    HFONT old_font = (HFONT)SelectObject(dc, g_theme_font_normal);
    wchar_t text[256];
    GetWindowTextW(dis->hwndItem, text, 256);
    int disabled = (dis->itemState & ODS_DISABLED) != 0;
    /* BS_OWNERDRAW overlaps the type bits, so identify checkboxes by ID. */
    int is_check = dis->CtlID == IDC_C_SCAN_80 || dis->CtlID == IDC_C_SCAN_120 ||
                   dis->CtlID == IDC_C_SCAN_GBA || dis->CtlID == IDC_C_SCAN_HASH ||
                   dis->CtlID == IDC_C_SCAN_AUTO || dis->CtlID == IDC_SET_LOCAL_PRIORITY;
    if (is_check) {
        int checked = (dis->itemState & ODS_CHECKED) != 0 ||
                      SendMessageW(dis->hwndItem, BM_GETCHECK, 0, 0) == BST_CHECKED;
        theme_fill(dc, &rc, THEME_SURFACE);
        int box = 13;
        RECT box_rect = {rc.left + 1, (rc.top + rc.bottom - box) / 2,
                         rc.left + 1 + box, (rc.top + rc.bottom - box) / 2 + box};
        theme_fill(dc, &box_rect, disabled ? THEME_CONTROL : THEME_FIELD);
        HBRUSH edge = CreateSolidBrush(RGB(143, 161, 181));
        FrameRect(dc, &box_rect, edge);
        DeleteObject(edge);
        if (checked) {
            HPEN pen = CreatePen(PS_SOLID, 2, THEME_TEXTMAIN);
            HGDIOBJ old_pen = SelectObject(dc, pen);
            POINT pts[3] = {{box_rect.left + 2, (box_rect.top + box_rect.bottom) / 2},
                            {(box_rect.left + box_rect.right) / 2, box_rect.bottom - 3},
                            {box_rect.right - 2, box_rect.top + 2}};
            Polyline(dc, pts, 3);
            SelectObject(dc, old_pen);
            DeleteObject(pen);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? THEME_DISABLED : THEME_TEXT);
        RECT text_rect = rc;
        text_rect.left += 20;
        DrawTextW(dc, text, -1, &text_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else {
        int accent = theme_is_accent((int)dis->CtlID);
        COLORREF bg = THEME_CONTROL;
        if (accent) bg = THEME_ACCENT;
        if (dis->itemState & ODS_SELECTED) bg = accent ? THEME_ACCENT_PRESS : THEME_PRESSED;
        else if (dis->itemState & ODS_HOTLIGHT) bg = accent ? THEME_ACCENT_HOT : THEME_HOVER;
        theme_fill(dc, &rc, bg);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? THEME_DISABLED : THEME_TEXTMAIN);
        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (dis->itemState & ODS_FOCUS) {
            RECT focus_rect = rc;
            InflateRect(&focus_rect, -3, -3);
            SetTextColor(dc, THEME_TEXTMAIN);
            DrawFocusRect(dc, &focus_rect);
        }
    }
    SelectObject(dc, old_font);
}

static void draw_theme_tab(LPDRAWITEMSTRUCT dis) {
    HDC dc = dis->hDC;
    HFONT old_font = (HFONT)SelectObject(dc, g_theme_font_normal);
    int selected = (int)SendMessageW(dis->hwndItem, TCM_GETCURSEL, 0, 0) == (int)dis->itemID;
    COLORREF bg = selected ? THEME_SURFACE : THEME_BASE;
    COLORREF fg = selected ? THEME_TEXTMAIN : THEME_TABFG;
    if (!selected && (dis->itemState & ODS_HOTLIGHT)) {
        bg = RGB(16, 28, 45);
        fg = RGB(196, 208, 220);
    }
    theme_fill(dc, &dis->rcItem, bg);
    wchar_t text[128];
    TCITEMW item;
    memset(&item, 0, sizeof(item));
    item.mask = TCIF_TEXT;
    item.pszText = text;
    item.cchTextMax = 128;
    TabCtrl_GetItem(dis->hwndItem, (int)dis->itemID, &item);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    RECT rc = dis->rcItem;
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, old_font);
}

static void draw_gallery_item(LPDRAWITEMSTRUCT dis) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    int selected = (dis->itemState & ODS_SELECTED) != 0;
    theme_fill(dc, &rc, selected ? THEME_SELECTHDR : THEME_FIELD);
    if (dis->itemID < 0) return;
    HBITMAP bitmap = gallery_bitmap_for((size_t)dis->itemID);
    if (bitmap) {
        BITMAP info;
        GetObjectW(bitmap, sizeof(info), &info);
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, bitmap);
        int dx = rc.left + ((rc.right - rc.left) - 80) / 2;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchBlt(dc, dx, rc.top + 4, 80, 80, mem, 0, 0,
                   info.bmWidth, info.bmHeight, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
    }
    wchar_t text[256];
    SendMessageW(dis->hwndItem, LB_GETTEXT, (WPARAM)dis->itemID, (LPARAM)text);
    HFONT old_font = (HFONT)SelectObject(dc, g_theme_font_small);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, selected ? THEME_TEXTMAIN : THEME_MUTED);
    RECT caption = {rc.left + 4, rc.top + 86, rc.right - 4, rc.bottom - 2};
    DrawTextW(dc, text, -1, &caption, DT_CENTER | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
    SelectObject(dc, old_font);
    if (dis->itemState & ODS_FOCUS) {
        RECT focus_rect = rc;
        InflateRect(&focus_rect, -2, -2);
        DrawFocusRect(dc, &focus_rect);
    }
}

static HBRUSH theme_ctlcolor_static(HWND top_parent, HDC dc, HWND ctl) {
    int on_base = GetParent(ctl) == top_parent;
    COLORREF fg = THEME_TEXT;
    if (ctl == g_app.hdr_title) fg = THEME_TEXTMAIN;
    else if (ctl == g_app.hdr_subtitle || ctl == g_app.status) fg = THEME_SUB;
    else if (ctl == g_app.hdr_version || ctl == g_app.hdr_version2) fg = THEME_VERSION;
    else if (ctl == g_app.settings_saved_label) fg = RGB(101, 214, 138);
    else if (!on_base) {
        HFONT font = (HFONT)SendMessageW(ctl, WM_GETFONT, 0, 0);
        if (font == g_theme_font_section) fg = THEME_TEXTMAIN;
        else if (font == g_theme_font_muted) fg = THEME_MUTED;
    }
    SetTextColor(dc, fg);
    SetBkColor(dc, on_base ? THEME_BASE : THEME_SURFACE);
    return on_base ? g_app.brush_base : g_app.brush_surface;
}

static HWND make_listview(HWND parent, int id, int x, int y, int w, int h,
                          const char *const *titles, const int *widths, int column_count) {
    HWND list = make_control(L"SysListView32", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER |
                             LVS_REPORT | LVS_SHOWSELALWAYS | WS_VSCROLL,
                             x, y, w, h, parent, id);
    if (!list) return NULL;
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT);
    ListView_SetBkColor(list, THEME_FIELD);
    ListView_SetTextBkColor(list, THEME_FIELD);
    ListView_SetTextColor(list, THEME_TEXTFIELD);
    SetWindowTheme(list, L"DarkMode_ItemsView", NULL);
    for (int i = 0; i < column_count; i++) {
        LVCOLUMNW column;
        memset(&column, 0, sizeof(column));
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.fmt = HDF_CENTER | HDF_STRING;
        column.cx = widths[i];
        wchar_t *wide = utf8_to_wide(titles[i]);
        column.pszText = wide ? wide : L"";
        ListView_InsertColumn(list, i, &column);
        free(wide);
    }
    /* Stretch the last column to the header width (Python Treeview columns
     * restretch to the widget width) so no blank header tail or horizontal
     * scrollbar appears. */
    {
        HWND header = ListView_GetHeader(list);
        if (header && column_count > 0) {
            RECT rc;
            GetClientRect(header, &rc);
            int sum = 0;
            for (int i = 0; i + 1 < column_count; i++) sum += widths[i];
            int last = (rc.right - rc.left) - sum;
            if (last >= 20) ListView_SetColumnWidth(list, column_count - 1, last);
        }
    }
    return list;
}

static void listview_stretch_last_column(HWND list) {
    if (!list) return;
    HWND header = ListView_GetHeader(list);
    if (!header) return;
    int count = Header_GetItemCount(header);
    if (count < 1) return;
    RECT rc;
    GetClientRect(header, &rc);
    int avail = rc.right - rc.left;
    if (avail < 40) return;
    int widths[8];
    int sum = 0;
    for (int i = 0; i < count && i < 8; i++) {
        widths[i] = ListView_GetColumnWidth(list, i);
        sum += widths[i];
    }
    if (sum <= 0 || count > 8) return;
    if (sum == avail) return;
    /* Scale every column proportionally (like Python's _sync_tree_columns)
     * so narrow panes shrink all columns instead of hiding the last. */
    int used = 0;
    for (int i = 0; i + 1 < count; i++) {
        int w = widths[i] * avail / sum;
        if (w < 24) w = 24;
        ListView_SetColumnWidth(list, i, w);
        used += w;
    }
    int last = avail - used;
    if (last < 24) last = 24;
    ListView_SetColumnWidth(list, count - 1, last);
}

/* Selected LVITEM lParam values (ascending). Caller frees. */
static int *listview_selected_data(HWND list, size_t *count_out) {
    *count_out = 0;
    int *result = NULL;
    size_t count = 0, cap = 0;
    int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    while (index >= 0) {
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_PARAM;
        item.iItem = index;
        if (ListView_GetItem(list, &item)) {
            if (count == cap) {
                size_t nc = cap ? cap * 2 : 8;
                int *grown = realloc(result, nc * sizeof(int));
                if (!grown) break;
                result = grown;
                cap = nc;
            }
            result[count++] = (int)(intptr_t)item.lParam;
        }
        index = ListView_GetNextItem(list, index, LVNI_SELECTED);
    }
    *count_out = count;
    return result;
}

static void listview_set_text(HWND list, int row, int col, const char *utf8) {
    wchar_t *wide = utf8_to_wide(utf8 ? utf8 : "");
    ListView_SetItemText(list, row, col, wide ? wide : L"");
    free(wide);
}

/* ------------------------------------------------------------------ */
/* Themed modal dialogs (manual windows over a nested message loop)    */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK tabs_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                           UINT_PTR subclass_id, DWORD_PTR ref_data) {
    (void)subclass_id;
    (void)ref_data;
    if (msg == WM_ERASEBKGND) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        theme_fill((HDC)wp, &rc, THEME_BASE);
        return 1;
    }
    LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_PAINT) {
        /* Repaint the strip around the owner-drawn items with the base
         * color (the themed tab body paints it light otherwise). */
        RECT first_item;
        RECT last_item;
        int count = TabCtrl_GetItemCount(hwnd);
        if (count > 0 && TabCtrl_GetItemRect(hwnd, 0, &first_item) &&
            TabCtrl_GetItemRect(hwnd, count - 1, &last_item)) {
            RECT client;
            GetClientRect(hwnd, &client);
            HDC dc = GetDC(hwnd);
            if (dc) {
                RECT below = {client.left, first_item.bottom, client.right, client.bottom};
                RECT right = {last_item.right, client.top, client.right, first_item.bottom};
                RECT above = {client.left, client.top, client.right, first_item.top};
                theme_fill(dc, &below, THEME_BASE);
                theme_fill(dc, &right, THEME_BASE);
                theme_fill(dc, &above, THEME_BASE);
                ReleaseDC(hwnd, dc);
            }
        }
    }
    return result;
}


/* ------------------------------------------------------------------ */
/* Responsive pane layout: repositions flexible/right-hand columns     */
/* for the current pane size so the window works down to the Python   */
/* minimum size (960x620 on a 1024x768 screen). Left scrollable       */
/* columns are owned by the scroll handlers and left alone.           */
/* ------------------------------------------------------------------ */

static void layout_place(HWND pane, int id, int x, int y, int w, int h) {
    HWND ctl = GetDlgItem(pane, id);
    if (ctl) {
        move_ctl(ctl, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static int clamp_int(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void layout_panes(void) {
    if (!g_app.panes[0]) return;
    int pw = g_app.pane_w;
    int ph = g_app.pane_h;
    if (pw <= 0 || ph <= 0) return;
    defer_begin();

    /* GBA Pack: fixed left (scrollable) and center columns; the right
     * Build Progress column absorbs the width change. */
    {
        HWND pane = g_app.panes[0];
        int cx = 274;
        int right_w = clamp_int(pw - 656, 240, 460);
        int rx = pw - 28 - right_w;
        int cw = rx - 18 - cx;
        if (cw < 200) cw = 200;
        {
            int shortv = ph < 560;
            int preview_h = ph < 430 ? 100 : (shortv ? 170 : 210);
            int info_y = preview_h + 38;
            int crop_y = info_y + 68;
            int row0 = crop_y + 28;
            int pitch = ph < 430 ? 34 : (shortv ? 44 : 58);
            static const int b_slider_ids[3] = {IDC_B_ZOOM, IDC_B_MOVEX, IDC_B_MOVEY};
            static const int b_value_ids[3] = {IDC_B_ZOOM_VAL, IDC_B_MOVEX_VAL, IDC_B_MOVEY_VAL};
            static const int b_label_ids[3] = {IDC_B_CROP_L0, IDC_B_CROP_L1, IDC_B_CROP_L2};
            layout_place(pane, IDC_B_PREVIEW, cx, 30, cw, preview_h);
            layout_place(pane, IDC_B_PREVIEW_INFO, cx, info_y, cw, 36);
            layout_place(pane, IDC_B_LOADBAR, cx, info_y + 40, 180, 16);
            layout_place(pane, IDC_B_H_CROP, cx, crop_y, cw, 22);
            for (int i = 0; i < 3; i++) {
                layout_place(pane, b_label_ids[i], cx, row0 + i * pitch, 120, 18);
                layout_place(pane, b_value_ids[i], cx + cw - 100, row0 + i * pitch, 100, 18);
                layout_place(pane, b_slider_ids[i], cx, row0 + i * pitch + 20, cw, 24);
            }
            layout_place(pane, IDC_B_REFRESH_PREVIEW, cx, row0 + 3 * pitch + 4, cw, 32);
        }
        layout_place(pane, IDC_B_PROGRESSBAR, rx, 34, right_w, 18);
        layout_place(pane, IDC_B_STATUSLBL, rx, 62, right_w, 44);
        layout_place(pane, IDC_B_OUTPUTLBL, rx, 114, right_w, 64);
    }

    /* Search: fixed left (scrollable); results column anchored right,
     * center preview/crop take the remaining width. */
    {
        HWND pane = g_app.panes[1];
        int cx = 284;
        int res_w = clamp_int(pw - 738, 220, 382);
        int rx = pw - 10 - res_w;
        int cw = rx - 24 - cx;
        if (cw < 200) cw = 200;
        /* Empty preview fills the column (like the Python label before an
         * image loads); with artwork loaded it shrinks to the image size
         * so the info/crop controls below become reachable. */
        int preview_h = g_search_bitmap ? (ph < 430 ? 200 : 244) : ph - 34;
        if (preview_h < 200) preview_h = 200;
        int info_y = 38 + preview_h;
        layout_place(pane, IDC_S_H_RESULTS, rx, 2, res_w, 22);
        layout_place(pane, IDC_S_RESULTS, rx, 30, res_w, ph - 34);
        layout_place(pane, IDC_S_PREVIEW, cx, 30, cw, preview_h);
        layout_place(pane, IDC_S_PREVIEW_INFO, cx, info_y, cw, 20);
        layout_place(pane, IDC_S_LOADBAR, cx, info_y + 24, 240, 16);
        layout_place(pane, IDC_S_H_CROP, cx, info_y + 52, cw, 22);
        int spacing = cw / 3;
        static const int s_slider_ids[3] = {IDC_S_ZOOM, IDC_S_MOVEX, IDC_S_MOVEY};
        static const int s_value_ids[3] = {IDC_S_ZOOM_VAL, IDC_S_MOVEX_VAL, IDC_S_MOVEY_VAL};
        static const int s_label_ids[3] = {IDC_S_CROP_L0, IDC_S_CROP_L1, IDC_S_CROP_L2};
        for (int i = 0; i < 3; i++) {
            int bx = cx + i * spacing;
            int val_x = bx + (spacing >= 140 ? 90 : 62);
            layout_place(pane, s_label_ids[i], bx, info_y + 80, 70, 18);
            layout_place(pane, s_value_ids[i], val_x, info_y + 80, 50, 18);
            layout_place(pane, s_slider_ids[i], bx, info_y + 100, spacing - 12, 24);
        }
    }

    /* Custom Pack: entries list flexes with width; middle action
     * column and right preview column scale/shift with it. */
    {
        HWND pane = g_app.panes[2];
        int list_w, mx, mw, rx, rw;
        if (pw >= 1120) {
            list_w = 470 + (pw - 1120);
            mx = 6 + list_w + 24;
            mw = 190;
            rx = mx + mw + 24;
            rw = 390;
        } else {
            double s = (double)(pw - 12) / 1114.0;
            if (s < 0.55) s = 0.55;
            list_w = (int)(470 * s);
            mx = 6 + list_w + 24;
            mw = (int)(190 * s);
            if (mw < 130) mw = 130;
            rx = mx + mw + 24;
            rw = pw - rx - 16;
            if (rw < 220) rw = 220;
        }
        layout_place(pane, IDC_C_DESC, 6, 30, pw - 20, 36);
        layout_place(pane, IDC_C_LIST, 6, 72, list_w, ph - 72 - 58);
        g_app.cust_scroll_dx = mx - 500;
        g_app.cust_scroll_dw = mw - 190;
        layout_place(pane, IDC_C_MIDSCROLL, mx + mw + 6, 72, 14, ph - 72 - 58);
        cust_scroll_apply();
        int entry_preview_h = g_custom_bitmap ? (ph < 430 ? 180 : 244) : ph - 158;
        if (entry_preview_h < 200) entry_preview_h = 200;
        int entry_info_y = 108 + entry_preview_h;
        layout_place(pane, IDC_C_H_PREVIEW, rx, 72, rw, 22);
        layout_place(pane, IDC_C_PREVIEW, rx, 100, rw, entry_preview_h);
        layout_place(pane, IDC_C_PREVIEW_INFO, rx, entry_info_y, rw, 36);
        static const int c_slider_ids[3] = {IDC_C_ZOOM, IDC_C_MOVEX, IDC_C_MOVEY};
        static const int c_value_ids[3] = {IDC_C_ZOOM_VAL, IDC_C_MOVEX_VAL, IDC_C_MOVEY_VAL};
        static const int c_label_ids[3] = {IDC_C_CROP_L0, IDC_C_CROP_L1, IDC_C_CROP_L2};
        int spacing = rw / 3;
        for (int i = 0; i < 3; i++) {
            int bx = rx + i * spacing;
            int val_x = bx + 60;
            if (val_x + 50 > bx + spacing) val_x = bx + spacing - 50;
            layout_place(pane, c_label_ids[i], bx, entry_info_y + 48, 60, 18);
            layout_place(pane, c_value_ids[i], val_x, entry_info_y + 48, 50, 18);
            layout_place(pane, c_slider_ids[i], bx, entry_info_y + 68, spacing - 12, 24);
        }
        layout_place(pane, IDC_C_BUILD, 6, ph - 46, 130, 32);
        layout_place(pane, IDC_C_SYSTEM_FILTER, 172, ph - 46, 200, 24);
    }

    /* Exceptions: full-width list and button. */
    {
        HWND pane = g_app.panes[3];
        layout_place(pane, IDC_X_LIST, 6, 34, pw - 12, ph - 34 - 48);
        layout_place(pane, IDC_X_REMOVE, 6, ph - 42, pw - 12, 32);
    }

    /* ESV: description/folder row/list stretch; buttons anchored right. */
    {
        HWND pane = g_app.panes[4];
        int narrow = pw < 1000;
        int desc_h = narrow ? 70 : 54;
        int row_y = narrow ? 102 : 90;
        int list_y = row_y + 32;
        layout_place(pane, IDC_E_DESC, 6, 28, pw - 12, desc_h);
        int edit_w = pw - 112 - 308;
        if (edit_w < 220) edit_w = 220;
        layout_place(pane, IDC_E_FOLDER_LBL, 6, row_y + 2, 100, 20);
        layout_place(pane, IDC_E_FOLDER, 112, row_y, edit_w, 26);
        layout_place(pane, IDC_E_BROWSE, pw - 12 - 288, row_y - 2, 140, 28);
        layout_place(pane, IDC_E_REFRESH, pw - 12 - 140, row_y - 2, 140, 28);
        layout_place(pane, IDC_E_LIST, 6, list_y, pw - 12, ph - list_y - 52);
        layout_place(pane, IDC_E_TO_SAV, 6, ph - 44, 170, 32);
        layout_place(pane, IDC_E_TO_ESV, 184, ph - 44, 170, 32);
        layout_place(pane, IDC_E_STATUS, 366, ph - 38, pw - 366 - 12, 20);
    }

    /* Converter: preview fills the remaining width/height; the left
     * column compresses vertically at short pane heights. */
    {
        HWND pane = g_app.panes[5];
        int prev_h = ph - 98 - 14;
        if (prev_h < 160) prev_h = 160;
        layout_place(pane, IDC_I_PREVIEW, 274, 98, pw - 274 - 12, prev_h);
        int shortv = ph < 500;
        int import_y = 100;
        int src_y = shortv ? 132 : 136;
        int size_label_y = shortv ? 156 : 166;
        int combo_y = shortv ? 176 : 188;
        int crop_h_y = ph < 430 ? 206 : (shortv ? 212 : 224);
        int row0 = ph < 430 ? 232 : (shortv ? 242 : 254);
        int pitch = ph < 430 ? 34 : (shortv ? 40 : 52);
        static const int i_slider_ids[3] = {IDC_I_ZOOM, IDC_I_MOVEX, IDC_I_MOVEY};
        static const int i_value_ids[3] = {IDC_I_ZOOM_VAL, IDC_I_MOVEX_VAL, IDC_I_MOVEY_VAL};
        static const int i_label_ids[3] = {IDC_I_CROP_L0, IDC_I_CROP_L1, IDC_I_CROP_L2};
        layout_place(pane, IDC_I_IMPORT, 6, import_y, 252, 28);
        layout_place(pane, IDC_I_SOURCE, 6, src_y, 252, 20);
        layout_place(pane, IDC_I_L_SIZE, 6, size_label_y, 252, 18);
        layout_place(pane, IDC_I_SIZE, 6, combo_y, 180, 24);
        layout_place(pane, IDC_I_H_CROP, 6, crop_h_y, 252, 22);
        for (int i = 0; i < 3; i++) {
            layout_place(pane, i_label_ids[i], 6, row0 + i * pitch, 60, 18);
            layout_place(pane, i_value_ids[i], 66, row0 + i * pitch, 60, 18);
            layout_place(pane, i_slider_ids[i], 6, row0 + i * pitch + 18, 252, 24);
        }
        layout_place(pane, IDC_I_RESET, 6, row0 + 3 * pitch + (ph < 430 ? 6 : 0), 122, 32);
        layout_place(pane, IDC_I_EXPORT, 136, row0 + 3 * pitch + (ph < 430 ? 6 : 0), 122, 32);
    }

    /* Settings: entry column fixed; editors/buttons shrink at the
     * right edge when the pane is narrower than the design width. */
    {
        HWND pane = g_app.panes[6];
        int pitch = ph < 400 ? 24 : (ph < 440 ? 27 : (ph < 560 ? 32 : 36));
        int row_y0 = 36;
        int full_w = clamp_int(pw - 264 - 180, 280, 486);
        int pass_w = full_w - 120;
        int show_x = 264 + pass_w + 8;
        int test_x = pw - 172;
        if (test_x > 762) test_x = 762;
        if (test_x < show_x + 88) test_x = show_x + 88;
        static const int full_ids[4] = {IDC_SET_LOCALPACK, IDC_SET_IGDB_ID,
                                         IDC_SET_SS_ID, IDC_SET_SS_USER};
        static const int full_rows[4] = {0, 2, 5, 7};
        for (int i = 0; i < 4; i++)
            layout_place(pane, full_ids[i], 264, row_y0 + full_rows[i] * pitch, full_w, 26);
        {
            static const int pass_ids[4] = {IDC_SET_IGDB_SECRET, IDC_SET_TGDB,
                                             IDC_SET_SS_PASS, IDC_SET_SS_USERPASS};
            static const int pass_rows[4] = {3, 4, 6, 8};
            static const int show_ids[4] = {IDC_SET_SHOW_IGDB_SECRET, IDC_SET_SHOW_TGDB,
                                             IDC_SET_SHOW_SS_PASS, IDC_SET_SHOW_SS_PASS2};
            static const int test_ids[3] = {IDC_SET_TEST_IGDB, IDC_SET_TEST_TGDB, IDC_SET_TEST_SS};
            static const int test_rows[3] = {3, 4, 5};
            for (int i = 0; i < 4; i++) {
                int ry = row_y0 + pass_rows[i] * pitch;
                layout_place(pane, pass_ids[i], 264, ry, pass_w, 26);
                layout_place(pane, show_ids[i], show_x, ry - 2, 80, 28);
            }
            for (int i = 0; i < 3; i++)
                layout_place(pane, test_ids[i], test_x, row_y0 + test_rows[i] * pitch - 2, 160, 28);
        }
        {
            static const int set_label_ids[8] = {IDC_SET_L0, IDC_SET_L1, IDC_SET_L2, IDC_SET_L3,
                                                 IDC_SET_L4, IDC_SET_L5, IDC_SET_L6, IDC_SET_L7};
            static const int set_label_rows[8] = {0, 2, 3, 4, 5, 6, 7, 8};
            for (int i = 0; i < 8; i++)
                layout_place(pane, set_label_ids[i], 6, row_y0 + set_label_rows[i] * pitch + 4, 256, 18);
        }
        layout_place(pane, IDC_SET_LOCAL_PRIORITY, 264, row_y0 + pitch, 560, 22);
        layout_place(pane, IDC_SET_LOCALPACK_BROWSE, 762 < pw - 132 ? 762 : pw - 132, row_y0 - 2, 120, 28);
        int help_y = row_y0 + 8 * pitch + 42;
        int help_w = pw - 288;
        if (help_w > 708) help_w = 708;
        if (help_w < 280) help_w = 280;
        layout_place(pane, IDC_SET_HELP, 264, help_y, help_w, pitch < 36 ? 72 : 64);
        {
            int start_x = pw < 1040 ? 6 : 264;
            int avail = pw - start_x - 40;
            int widths[4] = {190, 170, 200, 140};
            int total = 190 + 170 + 200 + 140 + 24;
            if (avail < total) {
                for (int i = 0; i < 4; i++) {
                    widths[i] = widths[i] * avail / total;
                    if (widths[i] < 80) widths[i] = 80;
                }
            }
            static const int btn_ids[4] = {IDC_SET_LINK_TGDB, IDC_SET_LINK_IGDB,
                                           IDC_SET_LINK_SS, IDC_SET_SAVE};
            int bx = start_x;
            int btn_y = help_y + 72;
            for (int i = 0; i < 4; i++) {
                layout_place(pane, btn_ids[i], bx, btn_y, widths[i], 30);
                bx += widths[i] + 8;
            }
            if (g_app.settings_saved_label) {
                move_ctl(g_app.settings_saved_label, bx, btn_y + 4, 30, 22,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    defer_end();
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            RECT client;
            GetClientRect(hwnd, &client);
            int client_w = client.right - client.left;
            int client_h = client.bottom - client.top;
            /* Header: logo at left, title/subtitle, dim version block at
             * the upper right — mirroring the Python layout. */
            HWND logo = make_control(L"STATIC", L"",
                                     WS_CHILD | WS_VISIBLE | SS_BITMAP,
                                     18, 16, 210, 78, hwnd, -1);
            if (logo && g_app.logo_bitmap) {
                SendMessageW(logo, STM_SETIMAGE, IMAGE_BITMAP,
                             (LPARAM)g_app.logo_bitmap);
            }
            g_app.hdr_title = make_label("DS Style Card Companion", 244, 24, 560, 32, hwnd, -1);
            SendMessageW(g_app.hdr_title, WM_SETFONT, (WPARAM)g_theme_font_title, TRUE);
            g_app.hdr_subtitle = make_label("Find, preview, and build DS Style artwork.",
                                            244, 62, 560, 20, hwnd, -1);
            {
                char version_text[64];
                snprintf(version_text, sizeof(version_text),
                         "DS Style Card Companion v%s", APP_VERSION_STR);
                int ver_x = client_w - 18 - 260;
                g_app.hdr_version = make_control(L"STATIC", L"",
                                                 WS_CHILD | WS_VISIBLE | SS_RIGHT,
                                                 ver_x, 18, 260, 20, hwnd, -1);
                set_text(g_app.hdr_version, version_text);
                g_app.hdr_version2 = make_control(L"STATIC", L"",
                                                  WS_CHILD | WS_VISIBLE | SS_RIGHT,
                                                  ver_x, 42, 260, 20, hwnd, -1);
                set_text(g_app.hdr_version2, "for DS Style Merkin's Mix");
            }
            /* Tabs */
            g_app.tabs_top = 110;
            g_app.tabs = make_control(L"SysTabControl32", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS |
                                      TCS_OWNERDRAWFIXED,
                                      18, g_app.tabs_top, client_w - 36,
                                      36, hwnd, IDC_TAB);
            SetWindowSubclass(g_app.tabs, tabs_subclass_proc, 1, 0);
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
             * control's top edge before placing the panes. */
            RECT tab_rect;
            TabCtrl_GetItemRect(g_app.tabs, 0, &tab_rect);
            g_app.tab_header_h = tab_rect.bottom + 4;
            SetWindowPos(g_app.tabs, NULL, 18, g_app.tabs_top,
                         client_w - 36, g_app.tab_header_h, SWP_NOZORDER);
            int pane_x = 30;
            int pane_y = g_app.tabs_top + g_app.tab_header_h + 2;
            int pane_w = client_w - 60;
            int pane_h = (client_h - 44) - pane_y - 6;
            if (pane_h < 200) pane_h = 200;
            g_app.pane_y = pane_y;
            g_app.pane_h = pane_h;
            g_app.pane_w = pane_w;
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
            g_app.status = make_control(L"STATIC", L"Ready.",
                                        WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
                                        18, client_h - 36, client_w - 258, 20,
                                        hwnd, IDC_STATUS);
            g_app.progress = make_control(L"msctls_progress32", L"",
                                          WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                          client_w - 238, client_h - 40, 220, 18,
                                          hwnd, IDC_PROGRESS);
            SendMessageW(g_app.progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
            SendMessageW(g_app.progress, PBM_SETBKCOLOR, 0, (LPARAM)THEME_FIELD);
            SendMessageW(g_app.progress, PBM_SETBARCOLOR, 0, (LPARAM)THEME_ACCENT);
            select_tab(0);
            {
                const DssccJson *layout_node = g_app.settings_root
                    ? dsscc_json_get(g_app.settings_root, "custom_output_layout") : NULL;
                HWND layout_combo = GetDlgItem(g_app.panes[2], IDC_C_LAYOUT);
                if (layout_combo && layout_node && layout_node->type == DSSCC_JSON_STRING &&
                    layout_node->string) {
                    wchar_t *wide = utf8_to_wide(layout_node->string);
                    if (wide) {
                        LRESULT found = SendMessageW(layout_combo, CB_FINDSTRINGEXACT,
                                                     (WPARAM)-1, (LPARAM)wide);
                        if (found != CB_ERR) {
                            SendMessageW(layout_combo, CB_SETCURSEL, (WPARAM)found, 0);
                        }
                        free(wide);
                    }
                }
            }
            fill_settings_controls();
            refresh_custom_system_filter();
            refresh_custom_list();
            refresh_exceptions_list();
            sync_region_ui();
            scroll_apply();
            gba_scroll_apply();
            layout_panes();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            LPMINMAXINFO mmi = (LPMINMAXINFO)lp;
            mmi->ptMinTrackSize.x = g_app.min_w > 0 ? g_app.min_w : 1040;
            mmi->ptMinTrackSize.y = g_app.min_h > 0 ? g_app.min_h : 620;
            return 0;
        }
        case WM_SIZE: {
            int w = LOWORD(lp);
            int h = HIWORD(lp);
            if (w > 300 && h > 300 && g_app.tabs) {
                int footer_top = h - 44;
                int new_pane_h = footer_top - g_app.pane_y - 6;
                if (new_pane_h < 100) new_pane_h = 100;
                SetWindowPos(g_app.tabs, NULL, 18, g_app.tabs_top, w - 36,
                             g_app.tab_header_h, SWP_NOZORDER);
                for (int i = 0; i < 7; i++) {
                    if (g_app.panes[i]) {
                        SetWindowPos(g_app.panes[i], NULL, 30, g_app.pane_y,
                                     w - 60, new_pane_h, SWP_NOZORDER);
                    }
                }
                if (g_app.status) {
                    SetWindowPos(g_app.status, NULL, 18, h - 36, w - 258, 20,
                                 SWP_NOZORDER);
                }
                if (g_app.progress) {
                    SetWindowPos(g_app.progress, NULL, w - 238, h - 40, 220, 18,
                                 SWP_NOZORDER);
                }
                if (g_app.scroll_bar) {
                    SetWindowPos(g_app.scroll_bar, NULL, 262, 2, 14, new_pane_h - 4,
                                 SWP_NOZORDER);
                    g_app.pane_h = new_pane_h;
                    scroll_apply();
                }
                if (g_app.gba_scroll_bar) {
                    SetWindowPos(g_app.gba_scroll_bar, NULL, 254, 2, 14, new_pane_h - 4,
                                 SWP_NOZORDER);
                    g_app.pane_h = new_pane_h;
                    gba_scroll_apply();
                }
                g_app.pane_w = w - 60;
                if (g_app.hdr_version)
                    SetWindowPos(g_app.hdr_version, NULL, w - 18 - 260, 18, 260, 20,
                                 SWP_NOZORDER);
                if (g_app.hdr_version2)
                    SetWindowPos(g_app.hdr_version2, NULL, w - 18 - 260, 42, 260, 20,
                                 SWP_NOZORDER);
                layout_panes();
                listview_stretch_last_column(GetDlgItem(g_app.panes[2], IDC_C_LIST));
                listview_stretch_last_column(GetDlgItem(g_app.panes[3], IDC_X_LIST));
                listview_stretch_last_column(GetDlgItem(g_app.panes[4], IDC_E_LIST));
            }
            return 0;
        }
        case WM_NOTIFY: {
            LPNMHDR notify = (LPNMHDR)lp;
            if (notify->idFrom == IDC_TAB && notify->code == TCN_SELCHANGE) {
                select_tab(TabCtrl_GetCurSel(g_app.tabs));
            }
            if (notify->idFrom == IDC_C_LIST && notify->code == LVN_ITEMCHANGED) {
                on_custom_selection_changed();
                return 0;
            }
            if (notify->idFrom == IDC_E_LIST && notify->code == LVN_ITEMCHANGED) {
                esv_update_buttons();
                return 0;
            }
            if (notify->code == NM_CUSTOMDRAW) {
                HWND header = NULL;
                static const int list_ids[3] = {IDC_C_LIST, IDC_X_LIST, IDC_E_LIST};
                for (int i = 0; i < 3 && !header; i++) {
                    HWND lw = GetDlgItem(g_app.main, list_ids[i]);
                    if (!lw) {
                        for (int p = 0; p < 7 && !lw; p++) {
                            lw = GetDlgItem(g_app.panes[p], list_ids[i]);
                        }
                    }
                    if (lw && ListView_GetHeader(lw) == notify->hwndFrom) header = notify->hwndFrom;
                }
                if (header) {
                    LPNMCUSTOMDRAW custom = (LPNMCUSTOMDRAW)lp;
                    if (custom->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                    if ((custom->dwDrawStage & CDDS_ITEMPREPAINT) != 0) {
                        HDC dc = custom->hdc;
                        HFONT old_font = (HFONT)SelectObject(dc, g_theme_font_bold);
                        theme_fill(dc, &custom->rc, THEME_CONTROL);
                        wchar_t text[128];
                        HDITEMW item;
                        memset(&item, 0, sizeof(item));
                        item.mask = HDI_TEXT;
                        item.pszText = text;
                        item.cchTextMax = 128;
                        Header_GetItem(header, (int)custom->dwItemSpec, &item);
                        SetBkMode(dc, TRANSPARENT);
                        SetTextColor(dc, THEME_TEXTMAIN);
                        RECT rc = custom->rc;
                        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        SelectObject(dc, old_font);
                        return CDRF_SKIPDEFAULT;
                    }
                    return 0;
                }
            }
            if (notify->code == NM_CUSTOMDRAW) {
                int track_id = (int)notify->idFrom;
                if (track_id == IDC_S_ZOOM || track_id == IDC_S_MOVEX ||
                    track_id == IDC_S_MOVEY || track_id == IDC_I_ZOOM ||
                    track_id == IDC_I_MOVEX || track_id == IDC_I_MOVEY ||
                    track_id == IDC_B_ZOOM || track_id == IDC_B_MOVEX ||
                    track_id == IDC_B_MOVEY || track_id == IDC_C_ZOOM ||
                    track_id == IDC_C_MOVEX || track_id == IDC_C_MOVEY) {
                    LPNMCUSTOMDRAW custom = (LPNMCUSTOMDRAW)lp;
                    if (custom->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                    if ((custom->dwDrawStage & CDDS_ITEMPREPAINT) != 0) {
                        RECT client;
                        GetClientRect(custom->hdr.hwndFrom, &client);
                        theme_fill(custom->hdc, &client, THEME_SURFACE);
                        RECT thumb;
                        if (SendMessageW(custom->hdr.hwndFrom, TBM_GETTHUMBRECT, 0,
                                         (LPARAM)&thumb) != 0) {
                            RECT channel = {client.left + (thumb.right - thumb.left) / 2,
                                            (thumb.top + thumb.bottom) / 2 - 1,
                                            client.right - (thumb.right - thumb.left) / 2,
                                            (thumb.top + thumb.bottom) / 2 + 2};
                            theme_fill(custom->hdc, &channel, THEME_FIELD);
                            theme_fill(custom->hdc, &thumb, THEME_CONTROL);
                            HBRUSH edge = CreateSolidBrush(RGB(143, 161, 181));
                            FrameRect(custom->hdc, &thumb, edge);
                            DeleteObject(edge);
                        }
                        return CDRF_SKIPDEFAULT;
                    }
                }
            }
            return 0;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, THEME_TEXTFIELD);
            SetBkColor(dc, THEME_FIELD);
            return (LRESULT)g_app.brush_field;
        }
        case WM_CTLCOLORSTATIC: {
            return (LRESULT)theme_ctlcolor_static(hwnd, (HDC)wp, (HWND)lp);
        }
        case WM_DRAWITEM: {
            LPDRAWITEMSTRUCT draw = (LPDRAWITEMSTRUCT)lp;
            if (draw->CtlType == ODT_TAB) {
                draw_theme_tab(draw);
                return TRUE;
            }
            if (draw->CtlType == ODT_BUTTON) {
                draw_theme_button(draw);
                return TRUE;
            }
            if (draw->CtlType == ODT_LISTBOX && draw->CtlID == IDC_S_RESULTS) {
                draw_gallery_item(draw);
                return TRUE;
            }
            if (draw->CtlID == IDC_S_PREVIEW) {
                draw_preview(hwnd, draw, g_search_bitmap);
                return TRUE;
            }
            if (draw->CtlID == IDC_I_PREVIEW) {
                draw_preview_ex(hwnd, draw, g_converter_bitmap,
                                g_app.converter_has_source ? NULL
                                                           : L"Import an image to begin.");
                return TRUE;
            }
            if (draw->CtlID == IDC_B_PREVIEW) {
                draw_preview_ex(hwnd, draw, g_build_bitmap,
                                g_app.build_has_source
                                    ? NULL
                                    : L"Preview loads when you\nchange a pack option or\nclick Refresh Preview.");
                return TRUE;
            }
            if (draw->CtlID == IDC_C_PREVIEW) {
                draw_preview(hwnd, draw, g_custom_bitmap);
                return TRUE;
            }
            break;
        }
        case WM_VSCROLL: {
            if ((HWND)lp == g_app.scroll_bar) {
                int code = LOWORD(wp);
                int pos = HIWORD(wp);
                int max_off = g_app.scroll_max - g_app.pane_h;
                if (max_off < 0) max_off = 0;
                switch (code) {
                    case SB_LINEUP: g_app.scroll_offset -= 24; break;
                    case SB_LINEDOWN: g_app.scroll_offset += 24; break;
                    case SB_PAGEUP: g_app.scroll_offset -= g_app.pane_h / 2; break;
                    case SB_PAGEDOWN: g_app.scroll_offset += g_app.pane_h / 2; break;
                    case SB_THUMBTRACK: g_app.scroll_offset = pos; break;
                    default: break;
                }
                if (g_app.scroll_offset < 0) g_app.scroll_offset = 0;
                if (g_app.scroll_offset > max_off) g_app.scroll_offset = max_off;
                scroll_apply();
            } else if ((HWND)lp == g_app.gba_scroll_bar) {
                int code = LOWORD(wp);
                int pos = HIWORD(wp);
                int max_off = g_app.gba_scroll_max - g_app.pane_h;
                if (max_off < 0) max_off = 0;
                switch (code) {
                    case SB_LINEUP: g_app.gba_scroll_offset -= 24; break;
                    case SB_LINEDOWN: g_app.gba_scroll_offset += 24; break;
                    case SB_PAGEUP: g_app.gba_scroll_offset -= g_app.pane_h / 2; break;
                    case SB_PAGEDOWN: g_app.gba_scroll_offset += g_app.pane_h / 2; break;
                    case SB_THUMBTRACK: g_app.gba_scroll_offset = pos; break;
                    default: break;
                }
                if (g_app.gba_scroll_offset < 0) g_app.gba_scroll_offset = 0;
                if (g_app.gba_scroll_offset > max_off) g_app.gba_scroll_offset = max_off;
                gba_scroll_apply();
            } else if ((HWND)lp == g_app.cust_scroll_bar) {
                int code = LOWORD(wp);
                int pos = HIWORD(wp);
                int vh = g_app.pane_h - 130;
                if (vh < 60) vh = 60;
                int max_off = g_app.cust_scroll_max - (g_app.pane_h - 58);
                if (max_off < 0) max_off = 0;
                switch (code) {
                    case SB_LINEUP: g_app.cust_scroll_offset -= 24; break;
                    case SB_LINEDOWN: g_app.cust_scroll_offset += 24; break;
                    case SB_PAGEUP: g_app.cust_scroll_offset -= vh / 2; break;
                    case SB_PAGEDOWN: g_app.cust_scroll_offset += vh / 2; break;
                    case SB_THUMBTRACK: g_app.cust_scroll_offset = pos; break;
                    default: break;
                }
                if (g_app.cust_scroll_offset < 0) g_app.cust_scroll_offset = 0;
                if (g_app.cust_scroll_offset > max_off) g_app.cust_scroll_offset = max_off;
                cust_scroll_apply();
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            if (g_app.cur_tab == 1 && g_app.scroll_bar &&
                IsWindowVisible(g_app.scroll_bar)) {
                if (pt.x >= 0 && pt.x < 330) {
                    int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    g_app.scroll_offset -= (delta / 120) * 48;
                    scroll_apply();
                    return 0;
                }
            } else if (g_app.cur_tab == 0 && g_app.gba_scroll_bar &&
                       IsWindowVisible(g_app.gba_scroll_bar)) {
                if (pt.x >= 0 && pt.x < 330) {
                    int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    g_app.gba_scroll_offset -= (delta / 120) * 48;
                    gba_scroll_apply();
                    return 0;
                }
            } else if (g_app.cur_tab == 2 && g_app.cust_scroll_bar &&
                       IsWindowVisible(g_app.cust_scroll_bar)) {
                int mx = 500 + g_app.cust_scroll_dx;
                int mw = 190 + g_app.cust_scroll_dw;
                if (pt.x >= 30 + mx - 6 && pt.x <= 30 + mx + mw + 20) {
                    int delta = GET_WHEEL_DELTA_WPARAM(wp);
                    g_app.cust_scroll_offset -= (delta / 120) * 48;
                    cust_scroll_apply();
                    return 0;
                }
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
            } else if (id == IDC_B_ZOOM || id == IDC_B_MOVEX || id == IDC_B_MOVEY) {
                refresh_build_preview();
            } else if (id == IDC_C_ZOOM || id == IDC_C_MOVEX || id == IDC_C_MOVEY) {
                refresh_custom_preview();
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            HWND pane = g_app.panes[1];
            switch (id) {
                case IDC_S_REGION_UP:
                case IDC_S_REGION_DOWN:
                case IDC_S_REGION_TOGGLE:
                case IDC_B_REGION_UP:
                case IDC_B_REGION_DOWN:
                case IDC_B_REGION_TOGGLE: {
                    int is_build = id == IDC_B_REGION_UP || id == IDC_B_REGION_DOWN ||
                                   id == IDC_B_REGION_TOGGLE;
                    HWND list = GetDlgItem(g_app.panes[is_build ? 0 : 1],
                                           is_build ? IDC_B_REGION_LIST : IDC_S_REGION_LIST);
                    if (list) {
                        LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
                        if (sel != LB_ERR) {
                            int pos = (int)sel;
                            int idx = g_app.region_order[pos];
                            if (id == IDC_S_REGION_TOGGLE || id == IDC_B_REGION_TOGGLE) {
                                g_app.region_enabled[idx] = !g_app.region_enabled[idx];
                            } else if ((id == IDC_S_REGION_UP || id == IDC_B_REGION_UP) && pos > 0) {
                                g_app.region_order[pos] = g_app.region_order[pos - 1];
                                g_app.region_order[pos - 1] = idx;
                                pos--;
                            } else if ((id == IDC_S_REGION_DOWN || id == IDC_B_REGION_DOWN) && pos < 3) {
                                g_app.region_order[pos] = g_app.region_order[pos + 1];
                                g_app.region_order[pos + 1] = idx;
                                pos++;
                            }
                            sync_region_ui();
                            SendMessageW(list, LB_SETCURSEL, (WPARAM)pos, 0);
                        }
                    }
                    return 0;
                }
                case IDC_S_UNMATCHED: {
                    if (code == CBN_SELCHANGE) {
                        LRESULT sel = SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
                        if (sel != CB_ERR && (size_t)sel < g_app.sd_games_len) {
                            struct SdGame *game = &g_app.sd_games[sel];
                            sd_games_clear_ctx();
                            g_app.sd_active_index = (int)sel;
                            g_app.sd_ctx_title = xstrdup(game->title ? game->title : "");
                            g_app.sd_ctx_system = xstrdup(game->system ? game->system : "");
                            g_app.sd_ctx_path = xstrdup(game->path ? game->path : "");
                            g_app.sd_ctx_relative = xstrdup(game->relative ? game->relative : "");
                            char *stem = path_stem_dup(game->path && game->path[0]
                                                           ? game->path : game->title);
                            HWND query = GetDlgItem(g_app.panes[1], IDC_S_QUERY);
                            if (query && stem) set_text(query, stem);
                            free(stem);
                            HWND system_combo = GetDlgItem(g_app.panes[1], IDC_S_SYSTEM);
                            if (system_combo && game->system) {
                                wchar_t *wide = utf8_to_wide(game->system);
                                if (wide) {
                                    LRESULT found = SendMessageW(system_combo, CB_FINDSTRINGEXACT,
                                                                 (WPARAM)-1, (LPARAM)wide);
                                    if (found != CB_ERR) {
                                        SendMessageW(system_combo, CB_SETCURSEL,
                                                     (WPARAM)found, 0);
                                    }
                                    free(wide);
                                }
                            }
                            set_text(g_app.status,
                                     "Search for artwork for this SD card game, then add the result to Custom Art.");
                        }
                    }
                    return 0;
                }
                case IDC_S_IMPORT_REPORT: {
                    char path[1024];
                    if (pick_file(hwnd, 0, L"SD scan reports", L"*.txt", path, sizeof(path))) {
                        import_sd_scan_report(path);
                        scroll_apply();
                    }
                    return 0;
                }
                case IDC_S_CLEAR_UNMATCHED:
                    sd_games_free_all();
                    sd_games_clear_ctx();
                    sd_games_populate_combo();
                    set_text(g_app.status, "Cleared unmatched SD card games.");
                    return 0;
                case IDC_S_QUERY:
                    if (code == EN_CHANGE) sd_games_clear_ctx();
                    return 0;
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
                case IDC_B_LOCALPACK_BTN: {
                    char path[1024];
                    if (pick_folder(hwnd, path, sizeof(path))) {
                        set_owned(&g_app.local_pack_path, path);
                        if (g_app.local_pack) {
                            dsscc_local_pack_free(g_app.local_pack);
                            g_app.local_pack = NULL;
                        }
                        free(g_app.local_pack_loaded_root);
                        g_app.local_pack_loaded_root = NULL;
                        HWND label = GetDlgItem(g_app.panes[0], IDC_B_LOCALPACK_LABEL);
                        if (label) set_text(label, path);
                        HWND edit = GetDlgItem(g_app.panes[6], IDC_SET_LOCALPACK);
                        if (edit) set_text(edit, path);
                        HWND search_label = GetDlgItem(g_app.panes[1], IDC_S_LOCALPACK_LABEL);
                        if (search_label) set_text(search_label, path);
                        save_settings();
                    }
                    return 0;
                }
                case IDC_B_REFRESH_PREVIEW:
                    start_build_preview();
                    return 0;
                case IDC_B_PROVIDER:
                case IDC_B_SOURCE:
                    if (code == CBN_SELCHANGE) start_build_preview();
                    return 0;
                case IDC_B_SIZE:
                    if (code == CBN_SELCHANGE) {
                        if (g_app.build_has_source) refresh_build_preview();
                        else start_build_preview();
                    }
                    return 0;
                case IDC_B_REGION_USA:
                case IDC_B_REGION_EU:
                case IDC_B_REGION_JP:
                case IDC_B_REGION_OTHER:
                case IDC_S_REGION_USA:
                case IDC_S_REGION_EU:
                case IDC_S_REGION_JP:
                case IDC_S_REGION_OTHER: {
                    if (code == BN_CLICKED) {
                        int from_search = id >= IDC_S_REGION_USA && id <= IDC_S_REGION_OTHER;
                        static const int check_ids[4] = {IDC_B_REGION_USA, IDC_B_REGION_EU,
                                                         IDC_B_REGION_JP, IDC_B_REGION_OTHER};
                        static const int check_ids_s[4] = {IDC_S_REGION_USA, IDC_S_REGION_EU,
                                                           IDC_S_REGION_JP, IDC_S_REGION_OTHER};
                        int pane_idx = from_search ? 1 : 0;
                        const int *ids = from_search ? check_ids_s : check_ids;
                        for (int i = 0; i < 4; i++) {
                            HWND check = GetDlgItem(g_app.panes[pane_idx], ids[i]);
                            g_app.region_enabled[i] =
                                check && SendMessageW(check, BM_GETCHECK, 0, 0) == BST_CHECKED;
                        }
                        sync_region_ui();
                        if (!from_search) start_build_preview();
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
                    char *name = NULL;
                    if (show_add_name_dialog(hwnd, &name) && name) {
                        char *size_text = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SIZE));
                        insert_custom_entry("", name, name, "",
                                            size_text && size_text[0] ? size_text : "80x80",
                                            "", "", "null");
                        free(size_text);
                        char status[700];
                        snprintf(status, sizeof(status), "Added %s.", name);
                        free(name);
                        refresh_custom_system_filter();
                        refresh_custom_list();
                        save_settings();
                        set_text(g_app.status, status);
                        HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                        if (list && g_app.customs_len > 0) {
                            for (int row = 0; row < ListView_GetItemCount(list); row++) {
                                LVITEMW existing;
                                memset(&existing, 0, sizeof(existing));
                                existing.mask = LVIF_PARAM;
                                existing.iItem = row;
                                if (ListView_GetItem(list, &existing) &&
                                    (size_t)existing.lParam == g_app.customs_len - 1) {
                                    ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED,
                                                          LVIS_SELECTED | LVIS_FOCUSED);
                                    ListView_EnsureVisible(list, row, FALSE);
                                }
                            }
                        }
                    }
                    return 0;
                }
                case IDC_C_ADD_ROMS: {
                    char **paths = NULL;
                    size_t path_count = 0;
                    if (pick_files_multi(hwnd, L"All files", L"*.*", &paths, &path_count)) {
                        char *size_text = combo_text(GetDlgItem(g_app.panes[2], IDC_C_SIZE));
                        const char *selected_size = size_text && size_text[0] ? size_text : "80x80";
                        int added = 0;
                        for (size_t pi = 0; pi < path_count; pi++) {
                            const char *path = paths[pi];
                            int duplicate = 0;
                            for (size_t i = 0; i < g_app.customs_len; i++) {
                                if (g_app.customs[i].rom_path &&
                                    strcmp(g_app.customs[i].rom_path, path) == 0 &&
                                    strcmp(g_app.customs[i].size ? g_app.customs[i].size : "",
                                           selected_size) == 0) {
                                    duplicate = 1;
                                }
                            }
                            if (duplicate) continue;
                            char *stem = path_stem_dup(path);
                            char *validated = stem ? dsscc_validate_custom_art_name(stem) : NULL;
                            if (!validated) {
                                const char *base = path;
                                const char *slash = strrchr(base, '\\');
                                const char *fwd = strrchr(base, '/');
                                if (fwd && (!slash || fwd > slash)) slash = fwd;
                                if (slash) base = slash + 1;
                                char warning[900];
                                snprintf(warning, sizeof(warning),
                                         "%s: Invalid custom artwork name.", base);
                                wchar_t *wide = utf8_to_wide(warning);
                                MessageBoxW(hwnd, wide ? wide : L"", L"DS Style Card Companion",
                                            MB_OK | MB_ICONWARNING);
                                free(wide);
                                free(stem);
                                continue;
                            }
                            const char *dot = strrchr(path, '.');
                            const char *system = dot ? dsscc_system_for_extension(dot) : NULL;
                            char *relative = xstrdup("");
                            if (system) {
                                const char *p = path;
                                while (*p) {
                                    const char *slash = strchr(p, '\\');
                                    const char *fwd = strchr(p, '/');
                                    const char *next = slash && fwd ? (slash < fwd ? slash : fwd)
                                                                    : (slash ? slash : fwd);
                                    size_t part_len = next ? (size_t)(next - p) : strlen(p);
                                    int matches = 0;
                                    {
                                        const char *sys_cursor = system;
                                        while (*sys_cursor && !matches) {
                                            const char *sep = strchr(sys_cursor, '/');
                                            size_t want = sep ? (size_t)(sep - sys_cursor) : strlen(sys_cursor);
                                            const char *want_start = sys_cursor;
                                            while (want > 0 && *want_start == ' ') { want_start++; want--; }
                                            while (want > 0 && want_start[want - 1] == ' ') want--;
                                            if (want == part_len &&
                                                _strnicmp(p, want_start, part_len) == 0) {
                                                matches = 1;
                                            }
                                            if (!sep) break;
                                            sys_cursor = sep + 1;
                                        }
                                    }
                                    if (matches) {
                                        free(relative);
                                        relative = xstrdup(p);
                                        for (char *q = relative; *q; q++) if (*q == '\\') *q = '/';
                                        break;
                                    }
                                    if (!next) break;
                                    p = next + 1;
                                }
                            }
                            int rel_duplicate = 0;
                            if (relative[0]) {
                                for (size_t i = 0; i < g_app.customs_len; i++) {
                                    if (g_app.customs[i].relative &&
                                        _stricmp(g_app.customs[i].relative, relative) == 0 &&
                                        strcmp(g_app.customs[i].size ? g_app.customs[i].size : "",
                                               selected_size) == 0) {
                                        rel_duplicate = 1;
                                    }
                                }
                            } else {
                                for (size_t i = 0; i < g_app.customs_len; i++) {
                                    CustomEntry *e = &g_app.customs[i];
                                    if ((!e->relative || !e->relative[0]) &&
                                        _stricmp(e->new_code ? e->new_code : "", validated) == 0 &&
                                        strcmp(e->size ? e->size : "", selected_size) == 0) {
                                        rel_duplicate = 1;
                                    }
                                }
                            }
                            if (rel_duplicate) {
                                free(stem);
                                free(validated);
                                free(relative);
                                continue;
                            }
                            char *title = NULL;
                            char *code = NULL;
                            {
                                FILE *rom = fopen(path, "rb");
                                if (rom) {
                                    if (fseek(rom, 0xA0, SEEK_SET) == 0) {
                                        uint8_t header[16];
                                        if (fread(header, 1, sizeof(header), rom) == sizeof(header)) {
                                            char raw_title[16];
                                            memcpy(raw_title, header, 12);
                                            raw_title[12] = '\0';
                                            char raw_code[8];
                                            memcpy(raw_code, header + 12, 4);
                                            raw_code[4] = '\0';
                                            /* Strip spaces/NULs (ASCII decode with replacement). */
                                            char clean[40];
                                            size_t wpos = 0;
                                            for (int i = 0; i < 12; i++) {
                                                unsigned char c = (unsigned char)raw_title[i];
                                                if (c == 0) break;
                                                if (c >= 0x80) {
                                                    memcpy(clean + wpos, "\xEF\xBF\xBD", 3);
                                                    wpos += 3;
                                                } else {
                                                    clean[wpos++] = (char)c;
                                                }
                                            }
                                            clean[wpos] = '\0';
                                            while (wpos > 0 && (clean[wpos - 1] == ' ')) clean[--wpos] = '\0';
                                            char *lead = clean;
                                            while (*lead == ' ') lead++;
                                            if (lead != clean) memmove(clean, lead, strlen(lead) + 1);
                                            char code_buf[8];
                                            size_t cpos = 0;
                                            for (int i = 0; i < 4; i++) {
                                                unsigned char c = (unsigned char)raw_code[i];
                                                if (c == 0) break;
                                                code_buf[cpos++] = c >= 0x80 ? '?' : (char)c;
                                            }
                                            code_buf[cpos] = '\0';
                                            if (clean[0]) title = xstrdup(clean);
                                            if (code_buf[0]) code = xstrdup(code_buf);
                                        }
                                    }
                                    fclose(rom);
                                }
                            }
                            insert_custom_entry(path, title ? title : stem,
                                                code ? code : "----", validated,
                                                selected_size,
                                                system ? system : "", relative, "null");
                            free(title);
                            free(code);
                            free(stem);
                            free(validated);
                            free(relative);
                            added++;
                        }
                        free(size_text);
                        for (size_t pi = 0; pi < path_count; pi++) free(paths[pi]);
                        free(paths);
                        if (added > 0) {
                            refresh_custom_system_filter();
                            refresh_custom_list();
                            save_settings();
                            char status[128];
                            snprintf(status, sizeof(status), "Added %d custom art names.", added);
                            set_text(g_app.status, status);
                        }
                    }
                    return 0;
                }
                case IDC_C_SET_IMAGE: {
                    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                    size_t sel_count = 0;
                    int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
                    if (sel_count == 0) {
                        free(selected);
                        MessageBoxW(hwnd, L"Select one or more entries first.",
                                    L"DS Style Card Companion", MB_OK);
                        return 0;
                    }
                    char path[1024];
                    if (pick_file(hwnd, 0, L"Images", L"*.png;*.jpg;*.jpeg;*.bmp;*.webp",
                                  path, sizeof(path))) {
                        for (size_t s = 0; s < sel_count; s++) {
                            int idx = selected[s];
                            if (idx >= 0 && (size_t)idx < g_app.customs_len) {
                                free(g_app.customs[idx].image_path);
                                g_app.customs[idx].image_path = xstrdup(path);
                                free(g_app.customs[idx].crop_json);
                                g_app.customs[idx].crop_json = xstrdup("null");
                            }
                        }
                        HWND pane2 = g_app.panes[2];
                        HWND zoom_h = GetDlgItem(pane2, IDC_C_ZOOM);
                        HWND move_x_h = GetDlgItem(pane2, IDC_C_MOVEX);
                        HWND move_y_h = GetDlgItem(pane2, IDC_C_MOVEY);
                        if (zoom_h) SendMessageW(zoom_h, TBM_SETPOS, TRUE, 100);
                        if (move_x_h) SendMessageW(move_x_h, TBM_SETPOS, TRUE, 100);
                        if (move_y_h) SendMessageW(move_y_h, TBM_SETPOS, TRUE, 100);
                        refresh_custom_list();
                        save_settings();
                        on_custom_selection_changed();
                    }
                    free(selected);
                    return 0;
                }
                case IDC_C_REMOVE: {
                    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                    size_t sel_count = 0;
                    int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
                    if (sel_count > 0) {
                        int min_removed = selected[0];
                        for (size_t s = 0; s < sel_count; s++) {
                            if (selected[s] < min_removed) min_removed = selected[s];
                        }
                        /* Remove in descending order to keep indices valid. */
                        for (size_t s = sel_count; s-- > 0;) {
                            int idx = selected[s];
                            if (idx < 0 || (size_t)idx >= g_app.customs_len) continue;
                            free_custom_entry_fields(&g_app.customs[idx]);
                            memmove(&g_app.customs[idx], &g_app.customs[idx + 1],
                                    (g_app.customs_len - (size_t)idx - 1) * sizeof(CustomEntry));
                            g_app.customs_len--;
                        }
                        refresh_custom_system_filter();
                        refresh_custom_list();
                        if (g_app.customs_len > 0 && min_removed >= 0) {
                            int wanted = min_removed < (int)g_app.customs_len
                                             ? min_removed : (int)g_app.customs_len - 1;
                            for (int row = 0; row < ListView_GetItemCount(list); row++) {
                                LVITEMW existing;
                                memset(&existing, 0, sizeof(existing));
                                existing.mask = LVIF_PARAM;
                                existing.iItem = row;
                                if (ListView_GetItem(list, &existing) &&
                                    (int)existing.lParam == wanted) {
                                    ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED,
                                                          LVIS_SELECTED | LVIS_FOCUSED);
                                }
                            }
                        }
                        save_settings();
                        on_custom_selection_changed();
                    }
                    free(selected);
                    return 0;
                }
                case IDC_C_CLEAR_ALL: {
                    for (size_t i = 0; i < g_app.customs_len; i++) {
                        free_custom_entry_fields(&g_app.customs[i]);
                    }
                    g_app.customs_len = 0;
                    refresh_custom_system_filter();
                    refresh_custom_list();
                    save_settings();
                    on_custom_selection_changed();
                    return 0;
                }
                case IDC_C_APPLY_NAME: {
                    HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                    size_t sel_count = 0;
                    int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
                    if (sel_count != 1) {
                        free(selected);
                        MessageBoxW(hwnd, L"Select one entry to edit its name.",
                                    L"DS Style Card Companion", MB_OK);
                        return 0;
                    }
                    int idx = selected[0];
                    free(selected);
                    if (idx < 0 || (size_t)idx >= g_app.customs_len) return 0;
                    CustomEntry *entry = &g_app.customs[idx];
                    char *name = get_text(GetDlgItem(g_app.panes[2], IDC_C_NAME));
                    char *validated = name ? dsscc_validate_custom_art_name(name) : NULL;
                    free(name);
                    if (!validated) {
                        MessageBoxW(hwnd, L"Invalid custom artwork name.",
                                    L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    char *layout = combo_text(GetDlgItem(g_app.panes[2], IDC_C_LAYOUT));
                    if (layout && strcmp(layout, "Mirrored") == 0 &&
                        entry->relative && entry->relative[0]) {
                        free(layout);
                        free(validated);
                        MessageBoxW(hwnd,
                                    L"Mirrored artwork always uses the ROM's actual filename and relative folder. "
                                    L"Rename the ROM and scan again to change its path. The custom name applies to Custom artwork.",
                                    L"DS Style Card Companion", MB_OK);
                        return 0;
                    }
                    free(layout);
                    int duplicate = 0;
                    char *layout2 = combo_text(GetDlgItem(g_app.panes[2], IDC_C_LAYOUT));
                    for (size_t i = 0; i < g_app.customs_len; i++) {
                        if ((int)i == idx) continue;
                        CustomEntry *other = &g_app.customs[i];
                        int counts = !(layout2 && strcmp(layout2, "Custom") != 0 &&
                                       other->relative && other->relative[0]);
                        if (counts && _stricmp(other->new_code ? other->new_code : "", validated) == 0 &&
                            strcmp(other->size ? other->size : "", entry->size ? entry->size : "") == 0) {
                            duplicate = 1;
                        }
                    }
                    free(layout2);
                    if (duplicate) {
                        free(validated);
                        MessageBoxW(hwnd, L"That name and size is already used by another custom entry.",
                                    L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    free(entry->new_code);
                    entry->new_code = validated;
                    refresh_custom_list();
                    save_settings();
                    return 0;
                }
                case IDC_C_SIZE: {
                    if (code == CBN_SELCHANGE) {
                        HWND list = GetDlgItem(g_app.panes[2], IDC_C_LIST);
                        size_t sel_count = 0;
                        int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
                        char *new_size = combo_text((HWND)lp);
                        int duplicate = 0;
                        for (size_t i = 0; i < g_app.customs_len && !duplicate; i++) {
                            int is_selected = 0;
                            for (size_t s = 0; s < sel_count; s++) if (selected[s] == (int)i) is_selected = 1;
                            const char *size_i = is_selected ? new_size : g_app.customs[i].size;
                            for (size_t j = i + 1; j < g_app.customs_len; j++) {
                                int j_selected = 0;
                                for (size_t s = 0; s < sel_count; s++) if (selected[s] == (int)j) j_selected = 1;
                                const char *size_j = j_selected ? new_size : g_app.customs[j].size;
                                if (strcmp(size_i ? size_i : "80x80", size_j ? size_j : "80x80") == 0 &&
                                    _stricmp(g_app.customs[i].new_code ? g_app.customs[i].new_code : "",
                                             g_app.customs[j].new_code ? g_app.customs[j].new_code : "") == 0) {
                                    duplicate = 1;
                                }
                            }
                        }
                        if (duplicate) {
                            MessageBoxW(hwnd, L"That change would create a duplicate custom name and size.",
                                        L"DS Style Card Companion", MB_OK | MB_ICONWARNING);
                            free(new_size);
                            free(selected);
                            refresh_custom_list();
                            return 0;
                        }
                        for (size_t s = 0; s < sel_count; s++) {
                            int idx = selected[s];
                            if (idx >= 0 && (size_t)idx < g_app.customs_len) {
                                free(g_app.customs[idx].size);
                                g_app.customs[idx].size = xstrdup(new_size && new_size[0] ? new_size : "80x80");
                                free(g_app.customs[idx].crop_json);
                                g_app.customs[idx].crop_json = xstrdup("null");
                            }
                        }
                        free(new_size);
                        free(selected);
                        HWND pane2 = g_app.panes[2];
                        HWND zoom_h = GetDlgItem(pane2, IDC_C_ZOOM);
                        HWND move_x_h = GetDlgItem(pane2, IDC_C_MOVEX);
                        HWND move_y_h = GetDlgItem(pane2, IDC_C_MOVEY);
                        if (zoom_h) SendMessageW(zoom_h, TBM_SETPOS, TRUE, 100);
                        if (move_x_h) SendMessageW(move_x_h, TBM_SETPOS, TRUE, 100);
                        if (move_y_h) SendMessageW(move_y_h, TBM_SETPOS, TRUE, 100);
                        refresh_custom_list();
                        save_settings();
                        on_custom_selection_changed();
                    }
                    return 0;
                }
                case IDC_C_LAYOUT:
                    if (code == CBN_SELCHANGE) {
                        refresh_custom_preview();
                        save_settings();
                    }
                    return 0;
                case IDC_X_REMOVE: {
                    HWND list = GetDlgItem(g_app.panes[3], IDC_X_LIST);
                    size_t sel_count = 0;
                    int *selected = list ? listview_selected_data(list, &sel_count) : NULL;
                    for (size_t s = sel_count; s-- > 0;) {
                        int idx = selected[s];
                        if (idx < 0 || (size_t)idx >= g_app.exceptions_len) continue;
                        ExceptionEntry *e = &g_app.exceptions[idx];
                        free(e->title); free(e->size); free(e->provider); free(e->label);
                        free(e->source); free(e->local_path); free(e->crop_json);
                        memmove(&g_app.exceptions[idx], &g_app.exceptions[idx + 1],
                                (g_app.exceptions_len - (size_t)idx - 1) * sizeof(ExceptionEntry));
                        g_app.exceptions_len--;
                    }
                    free(selected);
                    if (sel_count > 0) {
                        refresh_exceptions_list();
                        save_settings();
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
                    if (g_app.scan_thread) return 0;
                    char folder[1024];
                    if (!pick_folder(hwnd, folder, sizeof(folder))) return 0;
                    ScanDialogResult options;
                    memset(&options, 0, sizeof(options));
                    options.root = xstrdup(folder);
                    if (!show_scan_dialog(hwnd, folder, &options)) {
                        free(options.root);
                        return 0;
                    }
                    ScanJob *job = calloc(1, sizeof(ScanJob));
                    if (!job) {
                        free(options.root);
                        free(options.folder);
                        for (size_t i = 0; i < options.size_count; i++) free(options.sizes[i]);
                        free(options.sizes);
                        return 0;
                    }
                    HWND cpane = g_app.panes[2];
                    job->folder = options.folder;
                    options.folder = NULL;
                    job->root = options.root;
                    options.root = NULL;
                    job->sizes = options.sizes;
                    options.sizes = NULL;
                    job->size_count = options.size_count;
                    job->include_gba = options.include_gba;
                    job->use_hash = options.use_hash;
                    job->auto_fallback = options.auto_fallback;
                    HWND prio = GetDlgItem(g_app.panes[6], IDC_SET_LOCAL_PRIORITY);
                    job->local_priority = prio && SendMessageW(prio, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    g_app.scan_cancel_flag = 0;
                    EnableWindow(GetDlgItem(cpane, IDC_C_SCAN), FALSE);
                    ShowWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), SW_SHOW);
                    EnableWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), TRUE);
                    g_app.scan_thread = CreateThread(NULL, 0, scan_thread, job, 0, NULL);
                    if (!g_app.scan_thread) {
                        EnableWindow(GetDlgItem(cpane, IDC_C_SCAN), TRUE);
                        EnableWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), FALSE);
                        ShowWindow(GetDlgItem(cpane, IDC_C_SCAN_CANCEL), SW_HIDE);
                        for (size_t i = 0; i < job->size_count; i++) free(job->sizes[i]);
                        free(job->sizes);
                        free(job->root);
                        free(job->folder);
                        free(job);
                    }
                    free(options.root);
                    free(options.folder);
                    for (size_t i = 0; i < options.size_count; i++) free(options.sizes[i]);
                    free(options.sizes);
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
                        if (g_app.settings_saved_label) set_text(g_app.settings_saved_label, "");
                    } else {
                        set_text(g_app.status, "Saved.");
                        if (g_app.settings_saved_label) set_text(g_app.settings_saved_label, "\xE2\x9C\x93");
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
                case IDC_SET_SHOW_TGDB:
                case IDC_SET_SHOW_IGDB_SECRET:
                case IDC_SET_SHOW_SS_PASS:
                case IDC_SET_SHOW_SS_PASS2: {
                    int edit_id = id == IDC_SET_SHOW_TGDB ? IDC_SET_TGDB
                                  : id == IDC_SET_SHOW_IGDB_SECRET ? IDC_SET_IGDB_SECRET
                                  : id == IDC_SET_SHOW_SS_PASS ? IDC_SET_SS_PASS
                                                               : IDC_SET_SS_USERPASS;
                    HWND settings_pane = g_app.panes[6];
                    HWND edit = settings_pane ? GetDlgItem(settings_pane, edit_id) : NULL;
                    HWND btn = settings_pane ? GetDlgItem(settings_pane, id) : NULL;
                    if (edit && btn) {
                        LRESULT pw = SendMessageW(edit, EM_GETPASSWORDCHAR, 0, 0);
                        int show = pw != 0;
                        SendMessageW(edit, EM_SETPASSWORDCHAR, show ? 0 : (WPARAM)'*', 0);
                        SetWindowTextW(btn, show ? L"Hide" : L"Show");
                        InvalidateRect(btn, NULL, TRUE);
                        InvalidateRect(edit, NULL, TRUE);
                    }
                    return 0;
                }
                case IDC_SET_LINK_TGDB:
                case IDC_SET_LINK_IGDB:
                case IDC_SET_LINK_SS: {
                    const wchar_t *url = id == IDC_SET_LINK_TGDB
                                             ? L"https://thegamesdb.net/?tab=api"
                                             : id == IDC_SET_LINK_IGDB
                                                   ? L"https://dev.twitch.tv/console/apps"
                                                   : L"https://www.screenscraper.fr/webapi2.php";
                    ShellExecuteW(hwnd, L"open", url, NULL, NULL, SW_SHOWNORMAL);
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
        case WM_APP_BUILD_PREVIEW_DONE: {
            BuildPreviewJob *job = (BuildPreviewJob *)lp;
            HWND pane = g_app.panes[0];
            HWND loading = pane ? GetDlgItem(pane, IDC_B_LOADBAR) : NULL;
            if (loading) {
                SendMessageW(loading, PBM_SETMARQUEE, FALSE, 0);
                ShowWindow(loading, SW_HIDE);
            }
            if (job->generation == g_build_preview_generation && job->pixels) {
                dsscc_pixels_free(&g_app.build_source);
                g_app.build_source = *job->pixels;
                free(job->pixels);
                job->pixels = NULL;
                g_app.build_has_source = 1;
                refresh_build_preview();
                if (g_app.gba_preview_info) {
                    char *size_text = pane ? combo_text(GetDlgItem(pane, IDC_B_SIZE)) : NULL;
                    char info[512];
                    snprintf(info, sizeof(info), "%s - %s - %s",
                             job->provider ? job->provider : "",
                             job->label ? job->label : "",
                             size_text && size_text[0] ? size_text : "80x80");
                    set_text(g_app.gba_preview_info, info);
                    free(size_text);
                }
                set_text(g_app.status, "Build preview ready.");
            } else if (job->generation == g_build_preview_generation) {
                if (g_app.gba_preview_info) {
                    set_text(g_app.gba_preview_info,
                             "Change an artwork option or click Refresh Preview.");
                }
                if (g_app.providers.last_error[0]) {
                    set_text(g_app.status, g_app.providers.last_error);
                }
            }
            if (job->pixels) {
                dsscc_pixels_free(job->pixels);
                free(job->pixels);
            }
            free(job->provider);
            free(job->folder);
            free(job->label);
            free(job);
            return 0;
        }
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
    for (int i = 0; i < 4; i++) {
        g_app.region_order[i] = i;
        g_app.region_enabled[i] = 1;
    }
    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    (void)com_hr;

    /* Theme fonts and brushes (Segoe UI, mirroring the Python styles). */
    g_theme_font_normal = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_theme_font_bold = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_theme_font_section = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_theme_font_title = CreateFontW(-27, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_theme_font_muted = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_theme_font_small = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_app.brush_base = CreateSolidBrush(THEME_BASE);
    g_app.brush_surface = CreateSolidBrush(THEME_SURFACE);
    g_app.brush_control = CreateSolidBrush(THEME_CONTROL);
    g_app.brush_field = CreateSolidBrush(THEME_FIELD);
    g_app.logo_bitmap = load_logo_bitmap(instance);

    INITCOMMONCONTROLSEX icc;
    memset(&icc, 0, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES |
                ICC_LISTVIEW_CLASSES;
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
    pane_class.hbrBackground = g_app.brush_surface;
    RegisterClassW(&pane_class);

    WNDCLASSW dialog_class;
    memset(&dialog_class, 0, sizeof(dialog_class));
    dialog_class.lpfnWndProc = themed_dialog_proc;
    dialog_class.hInstance = instance;
    dialog_class.lpszClassName = L"DssccDialog";
    dialog_class.hbrBackground = g_app.brush_surface;
    RegisterClassW(&dialog_class);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"DssccMainWindow";
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
    wc.hbrBackground = g_app.brush_base;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) return 1;

    {
        RECT work = {0, 0, 1280, 720};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, sizeof(work))) {
            work.right = GetSystemMetrics(SM_CXSCREEN);
            work.bottom = GetSystemMetrics(SM_CYSCREEN);
        }
        int sw = work.right - work.left;
        int sh = work.bottom - work.top;
        int want_w = sw - 80 > 960 ? sw - 80 : 960;
        int want_h = sh - 80 > 620 ? sh - 80 : 620;
        int init_w = 1180 < want_w ? 1180 : want_w;
        if (init_w > sw) init_w = sw;
        int init_h = 830 < want_h ? 830 : want_h;
        if (init_h > sh) init_h = sh;
        g_app.min_w = 1040 < init_w ? 1040 : init_w;
        g_app.min_h = 620 < init_h ? 620 : init_h;
        int win_x = work.left + (sw - init_w) / 2;
        int win_y = work.top + (sh - init_h) / 2;
        g_app.main = CreateWindowExW(0, L"DssccMainWindow", L"DS Style Card Companion",
                                     WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                     win_x, win_y, init_w, init_h,
                                     NULL, NULL, instance, NULL);
    }
    if (!g_app.main) return 1;
    ShowWindow(g_app.main, show);
    /* Dark title bar, mirroring the Python app's DWM immersive dark mode. */
    {
        BOOL dark = TRUE;
        if (DwmSetWindowAttribute(g_app.main, 20, &dark, sizeof(dark)) != S_OK) {
            DwmSetWindowAttribute(g_app.main, 19, &dark, sizeof(dark));
        }
    }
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
