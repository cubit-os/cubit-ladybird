/* The hosted browser window's SDL2 glue (browser_window.adb): a window
 * whose surface the view draws into, events flattened into one struct,
 * presents of the damaged rectangle only, the host clipboard, and a wake
 * the core may post from its own thread. C only as glue.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <SDL2/SDL.h>
#include <stdint.h>
#include <string.h>

enum browser_sdl_kind {
    BROWSER_SDL_NONE = 0,
    BROWSER_SDL_KEY_DOWN = 1,
    BROWSER_SDL_KEY_UP = 2,
    BROWSER_SDL_TEXT = 3,
    BROWSER_SDL_BUTTON_DOWN = 4,
    BROWSER_SDL_BUTTON_UP = 5,
    BROWSER_SDL_MOTION = 6,
    BROWSER_SDL_WHEEL = 7,
    BROWSER_SDL_RESIZED = 8,
    BROWSER_SDL_QUIT = 9,
    BROWSER_SDL_WAKE = 10,
};

enum { BROWSER_SDL_TEXT_BYTES = 32 };

/* Keep in step with SDL_Event in browser_window.adb. */
struct browser_sdl_event {
    int32_t kind;
    int32_t scancode; /* USB HID usage (SDL_Scancode) */
    int32_t shift, control, alt;
    int32_t repeat;
    int32_t x, y;
    int32_t wheel; /* positive: away from the user */
    int32_t button; /* SDL_BUTTON_LEFT, _MIDDLE, _RIGHT */
    uint32_t time_ms;
    char text[BROWSER_SDL_TEXT_BYTES];
};

static SDL_Window* window;
static Uint32 wake_event;

int browser_sdl_open(int width, int height)
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
        return 0;
    window = SDL_CreateWindow("CuBit browser (hosted)", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, width,
        height, SDL_WINDOW_RESIZABLE);
    if (!window)
        return 0;
    wake_event = SDL_RegisterEvents(1);
    SDL_StartTextInput();
    return 1;
}

/* The window's pixels (XRGB8888, as the toolkit draws); 0 for another format. */
int browser_sdl_surface(void** pixels, int* width, int* height, int* pitch)
{
    SDL_Surface* s = SDL_GetWindowSurface(window);
    if (!s || s->format->BytesPerPixel != 4)
        return 0;
    *pixels = s->pixels;
    *width = s->w;
    *height = s->h;
    *pitch = s->pitch;
    return 1;
}

void browser_sdl_present(int x, int y, int w, int h)
{
    SDL_Rect r = { x, y, w, h };
    SDL_UpdateWindowSurfaceRects(window, &r, 1);
}

static void modifiers(struct browser_sdl_event* e, uint16_t mod)
{
    e->shift = (mod & KMOD_SHIFT) != 0;
    e->control = (mod & KMOD_CTRL) != 0;
    e->alt = (mod & KMOD_ALT) != 0;
}

/* Waits at most timeout_ms (0: only what is queued) and flattens one event. */
int browser_sdl_next(struct browser_sdl_event* e, int timeout_ms)
{
    SDL_Event ev;
    memset(e, 0, sizeof *e);
    if (timeout_ms > 0 ? !SDL_WaitEventTimeout(&ev, timeout_ms) : !SDL_PollEvent(&ev))
        return 0;
    e->time_ms = ev.common.timestamp;
    if (ev.type == wake_event) {
        e->kind = BROWSER_SDL_WAKE;
        return 1;
    }
    switch (ev.type) {
    case SDL_QUIT:
        e->kind = BROWSER_SDL_QUIT;
        break;
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        e->kind = ev.type == SDL_KEYDOWN ? BROWSER_SDL_KEY_DOWN : BROWSER_SDL_KEY_UP;
        e->scancode = ev.key.keysym.scancode;
        e->repeat = ev.key.repeat != 0;
        modifiers(e, ev.key.keysym.mod);
        break;
    case SDL_TEXTINPUT:
        e->kind = BROWSER_SDL_TEXT;
        SDL_strlcpy(e->text, ev.text.text, sizeof e->text);
        modifiers(e, SDL_GetModState());
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        e->kind = ev.type == SDL_MOUSEBUTTONDOWN ? BROWSER_SDL_BUTTON_DOWN : BROWSER_SDL_BUTTON_UP;
        e->x = ev.button.x;
        e->y = ev.button.y;
        e->button = ev.button.button;
        modifiers(e, SDL_GetModState());
        break;
    case SDL_MOUSEMOTION:
        e->kind = BROWSER_SDL_MOTION;
        e->x = ev.motion.x;
        e->y = ev.motion.y;
        modifiers(e, SDL_GetModState());
        break;
    case SDL_MOUSEWHEEL: {
        int x, y;
        SDL_GetMouseState(&x, &y);
        e->kind = BROWSER_SDL_WHEEL;
        e->wheel = ev.wheel.y;
        e->x = x;
        e->y = y;
        modifiers(e, SDL_GetModState());
        break;
    }
    case SDL_WINDOWEVENT:
        if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_EXPOSED) {
            e->kind = BROWSER_SDL_RESIZED;
            SDL_GetWindowSize(window, &e->x, &e->y);
        }
        break;
    default:
        break;
    }
    return 1;
}

/* The core's wake, from its thread: SDL_PushEvent is safe from any thread. */
void browser_sdl_wake(void* context)
{
    SDL_Event ev;
    (void)context;
    memset(&ev, 0, sizeof ev);
    ev.type = wake_event;
    SDL_PushEvent(&ev);
}

void browser_sdl_set_clipboard(const char* text, int bytes)
{
    char* copy = SDL_malloc((size_t)bytes + 1);
    if (!copy)
        return;
    memcpy(copy, text, (size_t)bytes);
    copy[bytes] = 0;
    SDL_SetClipboardText(copy);
    SDL_free(copy);
}

/* Up to capacity bytes of the clipboard's text; how many. */
int browser_sdl_get_clipboard(char* text, int capacity)
{
    char* held = SDL_GetClipboardText();
    int length = 0;
    if (held) {
        length = (int)strlen(held);
        if (length > capacity)
            length = capacity;
        memcpy(text, held, (size_t)length);
        SDL_free(held);
    }
    return length;
}

void browser_sdl_close(void)
{
    if (window)
        SDL_DestroyWindow(window);
    SDL_Quit();
}
