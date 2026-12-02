/*
 * CuBit browser core: the C interface between the browser window (Ada, the
 * CuBit.UI toolkit: frontend/app) and Ladybird's Hub (C++, LibIPC and
 * LibWebView: frontend/core). The window owns no Ladybird object and the core
 * draws no pixel of chrome: everything that crosses is plain data.
 *
 * Threads: the core runs Ladybird's event loop on a thread of its own, which
 * owns the Hub connection. Every function here is called from the window's
 * thread; each posts its work to the core and returns at once, except
 * cubit_browser_new_tab, which waits for the Hub to make the view. The core
 * calls the wake function (from its own thread) whenever a notice or a frame
 * is waiting, and the window then drains them on its thread.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CUBIT_BROWSER_H
#define CUBIT_BROWSER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {

/* The first tab's address the platform names, checked (http, https, file
 * or data), copied into into: its length, or 0 for none or a refused one
 * (about:blank). */
size_t cubit_browser_start_url(char* into, size_t maximum);
/* A line on the program's standard error (its logstore records). */
void cubit_browser_note(const char* text);
#endif

/* Text limits. A longer title or URL is cut at a UTF-8 boundary and its
 * state says so (truncated), never overrun. 4096 is CuBit's path limit,
 * which URLs in the location field share. */
enum {
    CB_TITLE_BYTES = 512,
    CB_URL_BYTES = 4096,
    CB_NOTICE_TEXT_BYTES = 4096,
    CB_NOTICE_DETAIL_BYTES = 1024,
};

/* A tab is the Hub's view: its id is the Hub's view id, never 0. */
typedef uint64_t cb_tab;
enum { CB_NO_TAB = 0 };

/* What the core tells the window (cubit_browser_next_notice). */
enum cb_notice_kind {
    CB_NOTICE_NONE = 0,
    CB_NOTICE_STATE = 1,           /* the tab's state changed: read cubit_browser_tab_state */
    CB_NOTICE_FRAME = 2,           /* the tab has a new frame: call cubit_browser_copy_frame */
    CB_NOTICE_OPEN_TAB = 3,        /* open text (a URL) in a new tab; flags: CB_OPEN_ACTIVATE */
    CB_NOTICE_ADOPT_TAB = 4,       /* the Hub made view `tab` for a page (window.open): show it */
    CB_NOTICE_CLOSE_TAB = 5,       /* the page closed its tab */
    CB_NOTICE_ACTIVATE_TAB = 6,    /* the page asked for its tab to be shown */
    CB_NOTICE_CONTEXT_MENU = 7,    /* show the context menu at x, y (tab coordinates); text: the link */
    CB_NOTICE_CLIPBOARD_WRITE = 8, /* put text on the clipboard */
    CB_NOTICE_CLIPBOARD_READ = 9,  /* answer request with cubit_browser_answer_clipboard */
    CB_NOTICE_UNHANDLED_KEY = 10,  /* the page did not take the key: the window's shortcuts may */
    CB_NOTICE_DIALOG = 11,         /* alert (dialog_kind), text: the message */
    CB_NOTICE_HUB_GONE = 12,       /* the Hub ended: the browser cannot go on */
};

enum cb_open_flags {
    CB_OPEN_ACTIVATE = 1,
};

/* Context menu targets (flags of a CB_NOTICE_CONTEXT_MENU). */
enum cb_context_flags {
    CB_CONTEXT_LINK = 1,
    CB_CONTEXT_IMAGE = 2,
    CB_CONTEXT_EDITABLE = 4,
    CB_CONTEXT_SELECTION = 8,
};

enum cb_dialog_kind {
    CB_DIALOG_ALERT = 0,
    CB_DIALOG_CONFIRM = 1,
    CB_DIALOG_PROMPT = 2,
};

struct cb_notice {
    uint32_t kind;          /* enum cb_notice_kind */
    uint32_t flags;         /* cb_open_flags, cb_context_flags, cb_dialog_kind */
    cb_tab tab;
    int32_t x, y;           /* context menu position, tab coordinates */
    uint32_t scancode;      /* unhandled key: its set-1 scancode */
    uint32_t modifiers;     /* unhandled key: CB_MOD_* */
    uint64_t request;       /* clipboard read: the Hub's request id */
    uint32_t text_bytes;
    uint32_t text_truncated;
    char text[CB_NOTICE_TEXT_BYTES];
    uint32_t detail_bytes;  /* a prompt's default answer */
    uint32_t detail_truncated;
    char detail[CB_NOTICE_DETAIL_BYTES];
};

/* The mouse pointer the page asks for. */
enum cb_cursor {
    CB_CURSOR_DEFAULT = 0,
    CB_CURSOR_TEXT = 1,
    CB_CURSOR_LINK = 2,
    CB_CURSOR_HIDDEN = 3,
    CB_CURSOR_RESIZE_HORIZONTAL = 4,
    CB_CURSOR_RESIZE_VERTICAL = 5,
    CB_CURSOR_RESIZE_DIAGONAL = 6,
};

struct cb_tab_state {
    cb_tab tab;
    uint8_t loading;
    uint8_t can_go_back;
    uint8_t can_go_forward;
    uint8_t crashed;
    uint32_t cursor;        /* enum cb_cursor */
    uint32_t background;    /* the page's background, 0xRRGGBB */
    uint32_t frames;        /* frames presented so far */
    uint32_t title_bytes, url_bytes, hover_bytes;
    uint8_t title_truncated, url_truncated, hover_truncated;
    uint8_t bookmarked;     /* the page is one of the bookmarks */
    char title[CB_TITLE_BYTES];
    char url[CB_URL_BYTES];
    char hover[CB_URL_BYTES]; /* the link under the pointer, or empty */
};

/* Modifiers, as the toolkit's KEYMOD_* (CuBit.UI.App). */
enum cb_modifiers {
    CB_MOD_SHIFT = 1,
    CB_MOD_CTRL = 2,
    CB_MOD_ALT = 4,
    CB_MOD_SUPER = 16,
};

enum cb_key_action {
    CB_KEY_DOWN = 0,
    CB_KEY_UP = 1,
};

struct cb_key {
    uint32_t action;        /* enum cb_key_action */
    uint32_t scancode;      /* set 1, as the desktop protocol (CuBit.UI.Keys) */
    uint32_t modifiers;     /* CB_MOD_* */
    uint32_t code_point;    /* the character the key typed, 0 for none */
    uint32_t repeat;        /* an auto-repeat */
    uint32_t reserved;
    uint64_t stamp_us;      /* when the input happened, cubit_browser_now_us's clock */
    uint64_t tag;           /* the window's input serial (0: none): cubit_browser_unsettled_input */
};

enum cb_pointer_action {
    CB_POINTER_MOVE = 0,
    CB_POINTER_DOWN = 1,
    CB_POINTER_UP = 2,
    CB_POINTER_LEAVE = 3,
    CB_POINTER_WHEEL = 4,
};

enum cb_buttons {
    CB_BUTTON_PRIMARY = 1,
    CB_BUTTON_SECONDARY = 2,
    CB_BUTTON_MIDDLE = 4,
};

struct cb_pointer {
    uint32_t action;        /* enum cb_pointer_action */
    uint32_t button;        /* the button that went down or up (CB_BUTTON_*) */
    uint32_t buttons;       /* the buttons held */
    uint32_t modifiers;     /* CB_MOD_* */
    int32_t x, y;           /* tab coordinates */
    int32_t wheel_notches;  /* wheel: positive scrolls toward the top */
    uint32_t click_count;   /* 1, 2 for a double click, ... */
    uint64_t stamp_us;
    uint64_t tag;           /* as cb_key's */
};

struct cb_rect {
    int32_t x, y, w, h;
};

/* Input-to-present latency (LAT-002), per stage, in microseconds. */
enum cb_stage {
    CB_STAGE_INPUT_TO_SENT = 0,     /* the window's event to the Hub message */
    CB_STAGE_SENT_TO_HANDLED = 1,   /* the Hub, WebContent and back (keys and clicks) */
    CB_STAGE_SENT_TO_FRAME = 2,     /* the message to the first frame after it */
    CB_STAGE_FRAME_TO_COPY = 3,     /* the frame's arrival to the window's copy */
    CB_STAGE_COPY_TO_PRESENT = 4,   /* the copy to the window's present */
    CB_STAGE_INPUT_TO_PRESENT = 5,  /* the headline: input to the present that showed it */
    CB_STAGE_COUNT = 6,
};

struct cb_stage_stats {
    uint64_t count;
    uint64_t p50_us, p90_us, p99_us, max_us;
};

struct cb_latency_report {
    struct cb_stage_stats stage[CB_STAGE_COUNT];
    uint64_t inputs;            /* inputs followed */
    uint64_t unshown;           /* inputs no frame followed within the expiry */
    uint64_t frames;            /* frames presented */
    uint64_t damage_pixels;     /* pixels copied for them */
    uint64_t full_frame_pixels; /* what full-frame copies would have cost */
};

typedef void (*cb_wake_function)(void* context);

struct cb_start {
    const char* hub_path;           /* the Hub executable */
    const char* const* arguments;   /* extra Hub arguments, argument_count of them */
    uint32_t argument_count;
    uint32_t dark;                  /* websites prefer a dark scheme */
    const char* theme_path;         /* Ladybird's system theme (.ini) for pages; NULL: the platform's (CuBit: install_root's) */
    cb_wake_function wake;
    void* wake_context;
    const char* latency_log;        /* a CSV of every input's stamps, or null */
    double frames_per_second;       /* the display's refresh: the Compositor's frame grid (0: 60) */
    const char* data_directory;     /* history and bookmarks (the window's own place); null: in memory */
};

/* 1 once the Hub answered, 0 if it could not start (the reason is logged). */
int cubit_browser_start(const struct cb_start* options);
void cubit_browser_stop(void);

/* Microseconds of the monotonic clock the stamps use. */
uint64_t cubit_browser_now_us(void);

/* A new tab of width x height pixels showing text (a URL or words to search
 * for; empty for a blank page). CB_NO_TAB if the Hub refused. */
cb_tab cubit_browser_new_tab(const char* text, uint32_t text_bytes, int32_t width, int32_t height);
void cubit_browser_close_tab(cb_tab tab);
/* Navigate to text, as typed in the location field. */
void cubit_browser_load(cb_tab tab, const char* text, uint32_t text_bytes);
void cubit_browser_go_back(cb_tab tab);
void cubit_browser_go_forward(cb_tab tab);
void cubit_browser_reload(cb_tab tab);
void cubit_browser_stop_loading(cb_tab tab);
void cubit_browser_zoom(cb_tab tab, int32_t steps); /* 0: reset */
/* Bookmark the tab's page, or remove its bookmark (tab state's bookmarked
 * says which, with a STATE notice). about:history and about:bookmarks show
 * the stores; load them as any address. */
void cubit_browser_toggle_bookmark(cb_tab tab);
/* Device pixels per CSS pixel: the window's density (2 on a HiDPI output).
 * Tab sizes, frames, damage and pointer positions are in device pixels.
 * Every page lays out again at a new ratio. */
void cubit_browser_set_device_pixel_ratio(double ratio);
/* The tab on display, with the window's keyboard focus or not. */
void cubit_browser_show(cb_tab tab, int32_t focused);
void cubit_browser_resize(cb_tab tab, int32_t width, int32_t height);

void cubit_browser_key(cb_tab tab, const struct cb_key* key);
void cubit_browser_pointer(cb_tab tab, const struct cb_pointer* pointer);
/* Text an input method committed (several characters at once). */
void cubit_browser_commit_text(cb_tab tab, const char* text, uint32_t text_bytes, uint64_t stamp_us);
void cubit_browser_copy_selection(cb_tab tab);
void cubit_browser_cut_selection(cb_tab tab);
void cubit_browser_undo(cb_tab tab);
void cubit_browser_redo(cb_tab tab);
void cubit_browser_paste(cb_tab tab);
void cubit_browser_select_all(cb_tab tab);
/* Open the link of the tab's last context menu in a new tab. */
void cubit_browser_open_context_link(cb_tab tab);
void cubit_browser_answer_clipboard(uint64_t request, const char* text, uint32_t text_bytes);
void cubit_browser_answer_dialog(cb_tab tab, int32_t accepted);
/* A prompt's answer: accepted with text, or cancelled (text ignored). */
void cubit_browser_answer_prompt(cb_tab tab, int32_t accepted, const char* text, uint32_t text_bytes);

/* The next notice: 1 and *notice filled, or 0 when none is waiting. */
int cubit_browser_next_notice(struct cb_notice* notice);
/* The tab's state: 1, or 0 for an unknown tab. */
int cubit_browser_tab_state(cb_tab tab, struct cb_tab_state* state);

/* What changed in the tab's frame since it was last copied, in the tab's
 * coordinates, clipped to its area (width x height): 1 and *damage, or 0
 * when nothing did. The whole area after a resize or a new page's stores.
 * Ask before painting, so the window repaints (and presents) it. */
int cubit_browser_frame_damage(cb_tab tab, int32_t width, int32_t height, struct cb_rect* damage);

/* Copy region (tab coordinates) of the tab's frame into the window's
 * pixels: destination is the tab's area, width x height pixels
 * (0x00RRGGBB, pitch_bytes apart). Where the frame is smaller than the
 * area, the page's background shows. The frame's damage is cleared when
 * region covers it. Returns 1 if anything was copied. */
int cubit_browser_copy_frame(cb_tab tab, uint32_t* destination, int32_t pitch_bytes, int32_t width, int32_t height,
    const struct cb_rect* region);
/* The window presented the last copy at now_us: closes inputs' samples. */
void cubit_browser_presented(cb_tab tab, uint64_t now_us);

void cubit_browser_latency(struct cb_latency_report* report);

/* The tag of the first followed input (a key or button press, a wheel
 * notch) the page has not shown yet, or 0: the window's frames should not
 * claim it, or any input after it (CuBit.UI.App.Hold_Inputs_From). An
 * input is shown once a frame after it is presented, or settles unshown
 * when the page finished with it and no frame came within
 * Latency::UNSHOWN_AFTER_US. */
uint64_t cubit_browser_unsettled_input(void);

/* Whether tab's page has had a frame of its own (1), not only the page
 * before it (0). */
int cubit_browser_page_frame_current(cb_tab tab);

#ifdef __cplusplus
}
#endif

#endif
