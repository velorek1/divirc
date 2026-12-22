#include "alert.h"
#include "display.h"
#include "graphics.h"
#include "irc.h"
#include "utf8.h"

#include <gio/gio.h>
#include <time.h>
#include "div_icons.h"

#define W UI_WIDTH
#define H UI_HEIGHT
#define DOCK_Y (H - 31)

enum { CONVERSATIONS = 7, HISTORY = 256, CONSOLE_HISTORY = 2048,
       LINE_BYTES = IRC_EVENT_TEXT, HISTORY_BYTES = LINE_BYTES + 12, MIN_WIDTH = 320, MIN_HEIGHT = 164,
       ROW_HEIGHT = 16, TITLE_HEIGHT = 24,
       MIN_ZOOM_WIDTH = 6, MAX_ZOOM_WIDTH = 16, MIN_MEMBER_WIDTH = 116,
       MIN_CHAT_COLUMNS = (MIN_WIDTH - MIN_MEMBER_WIDTH - 52) / MAX_ZOOM_WIDTH, WRAPPED_ROWS = (HISTORY_BYTES + MIN_CHAT_COLUMNS - 1) / MIN_CHAT_COLUMNS };
enum { WELL = 5, DESKTOP, STIPPLE, BLUE, GREEN, AMBER, SHADOW, STEEL,
       LIGHT, WHITE, SELECTED, TRACK = 40, EVEN, PINK };
enum { STATUS, FIRST_CHANNEL, CHANNELS = CONVERSATIONS, CLOCK, MENU, HELP, SERVERS, DISPLAY, OPTIONS, WINDOWS };
enum { LIST_LIMIT = 20000, LIST_ROW_HEIGHT = 19, LIST_TOP = 100 };
enum { MOVE_WINDOW, RESIZE_WINDOW, SCROLL_WINDOW, SCROLL_CHANNEL_LIST, SCROLL_MEMBERS, SCROLL_HELP, SELECT_TRANSCRIPT, SELECT_INPUT };
enum { MINIMIZE, MAXIMIZE, CLOSE };
typedef enum { OFFLINE, CONNECTING, REGISTERING, ONLINE, STOPPING, FAILED } LinkState;

static const struct {
    const char *name, *host;
    uint16_t port;
} networks[] = {
    {"DALnet", "irc.dal.net", 6697},
    {"IRC-Hispano", "irc.chathispano.com", 6697},
    {"Libera.Chat", "irc.libera.chat", 6697},
    {"OFTC", "irc.oftc.net", 6697}
};
enum { CUSTOM_NETWORK = sizeof networks / sizeof networks[0], NETWORKS };
enum { SERVER_NO_FIELD, SERVER_NICK, SERVER_HOST, SERVER_PORT };
static const SDL_Point resolutions[] = {{800, 600}, {960, 600}, {1024, 768}, {1280, 720},
                                        {1280, 800}, {1600, 900}, {1920, 1080}};
enum { DEFAULT_PRESET = 1 };
static int display_preset = DEFAULT_PRESET, requested_preset = -1;
static const char *link_labels[] = {"OFFLINE", "CONNECTING", "REGISTERING", "CONNECTED", "CLOSING", "FAILED"};
static IrcSession *session;
static LinkState link_state;
static int selected_network, server_field;
static char custom_host[254], custom_port[6] = "6697";
static char confirmed_nick[IRC_EVENT_TEXT];
static char nickname[IRC_NICK_MAX + 1];
static char link_detail[IRC_EVENT_TEXT] = "Choose a network, then enter your nickname.";
static const SDL_Rect servers_button = {92, 6, 105, 21};
static const SDL_Rect channels_button = {205, 6, 120, 21};
static const SDL_Rect display_button = {333, 6, 113, 21};

typedef struct {
    char name[IRC_CHANNEL_MAX + 1], topic[IRC_EVENT_TEXT];
    unsigned users;
} ListedChannel;

static ListedChannel *listed;
static int list_sort, list_dirty;
static size_t listed_count, listed_capacity, matches[LIST_LIMIT], match_count, list_first;
static int list_selected = -1, list_waiting, list_complete, editing_channel;
static Uint32 list_activity, join_started;
static char channel_filter[IRC_CHANNEL_MAX + 1], pending_join[IRC_CHANNEL_MAX + 1];
static char list_notice[100];

typedef struct {
    SDL_Rect rect, restore;
    int visible, maximized;
    Uint32 opened;
    int animating;
} Pane;

typedef struct {
    int id, mode;
    SDL_Point mouse;
    SDL_Rect rect;
    int scroll_offset;
} Gesture;

typedef struct {
    const char *text;
    int first;
    size_t line, offset, length;
} TranscriptRow;
typedef struct { size_t line, byte; } ChatPosition;

typedef struct {
    char name[IRC_MEMBER_BYTES];
    char role;
} Member;

typedef struct {
    char name[IRC_CHANNEL_MAX + 1], topic[IRC_EVENT_TEXT];
    char (*lines)[HISTORY_BYTES];
    uint16_t stamp[CONSOLE_HISTORY];
    size_t capacity, count, next, scroll;
    int leaving, private_chat, unread, font_width;
    Member *members;
    size_t member_count, member_capacity, member_first;
    char selected_member[IRC_MEMBER_BYTES];
    int names_ready;
} Conversation;

static char channel_history[CONVERSATIONS - 1][HISTORY][HISTORY_BYTES];
static Conversation rooms[CONVERSATIONS] = {
    [STATUS] = {.name = "Status",
        .lines = (char [CONSOLE_HISTORY][HISTORY_BYTES]){"* Open Servers (F2), choose a network and enter your nickname.",
                                                     "* Press F4 to browse channels once connected."},
        .capacity = CONSOLE_HISTORY, .count = 2, .next = 2}
};

static int active = STATUS;
typedef struct {
    size_t caret, first, anchor;
    int selecting;
} InputPosition;

typedef struct {
    char *value;
    size_t capacity;
    InputPosition *position;
} InputField;

static InputPosition server_positions[SERVER_PORT + 1] = {
    [SERVER_PORT] = {.caret = sizeof "6697" - 1}
};
static InputPosition filter_position, draft_positions[CONVERSATIONS];
static Uint32 last_input_change;
static char zoom_shortcut;
static int list_font = FONT_WIDTH, help_font = FONT_WIDTH, help_first;
static char drafts[CONVERSATIONS][LINE_BYTES];
enum { COMMAND_HISTORY = 64 };
static char command_history[COMMAND_HISTORY][LINE_BYTES], console_saved_draft[LINE_BYTES];
static size_t history_next, history_count, history_back;
static InputPosition console_saved_position;

static byte indexed[UI_MAX_WIDTH * UI_MAX_HEIGHT];
static Uint32 frame[UI_MAX_WIDTH * UI_MAX_HEIGHT], palette[256];

static const SDL_Rect defaults[WINDOWS] = {
    [STATUS] = {239, 55, 609, 409}, [CHANNELS] = {142, 64, 614, 457},
    [CLOCK] = {0, 6, 111, 21}, [MENU] = {18, 39, 200, 221},
    [HELP] = {263, 115, 425, 292}, [SERVERS] = {172, 67, 454, 405},
    [DISPLAY] = {215, 72, 254, 228}, [OPTIONS] = {228, 140, 200, 119}
};
static const char *titles[WINDOWS] = {
    [STATUS] = "Status", [CHANNELS] = "Channel List", [CLOCK] = "Clock", [MENU] = "Desktop",
    [HELP] = "Desktop controls", [SERVERS] = "Server Directory", [DISPLAY] = "Display", [OPTIONS] = "Options"
};
enum { MENU_HELP = 3, MENU_OPTIONS, MENU_RESET, MENU_EXIT };
static const char *menu_items[] = {"Servers   F2", "Channels  F4", "Display   F8", "Desktop Controls", "Options...", "Reset Layout", "Exit DivIRC"};
static int sounds_enabled = 1, timestamps_enabled = 1;
static int clock_theme;
static const int menu_targets[] = {SERVERS, CHANNELS, DISPLAY, HELP, OPTIONS};
static Pane panes[WINDOWS];
/* Back to front. Stable IDs keep a room's history and draft with its window. */
static int stack[WINDOWS];
static Gesture gesture = {.id = -1};
static SDL_Point pointer = {-1, -1};
static int selected_chat = -1, copy_menu, input_menu;
static const SDL_Keycode input_actions[] = {SDLK_x, SDLK_c, SDLK_v, SDLK_a};
static ChatPosition chat_anchor, chat_caret;
static SDL_Rect member_menu;
static char member_menu_nick[IRC_MEMBER_BYTES];
enum { MEMBER_WHOIS, MEMBER_PRIVATE, MEMBER_ACTIONS };
enum { QUIT_YES, QUIT_NO, QUIT_CLOSE };
static int quit_dialog, quit_focus, quit_pressed = -1, quit_dragging;
static SDL_Rect quit_window;
static SDL_Point quit_offset;
static Uint32 quit_opened;
static int pressed_id = -1, pressed_control = -1;
static int composer_focus = 1;
static SDL_Window *pointer_window;
static int system_cursor = -1;

static int room_open(int id)
{
    return id == STATUS || (id >= FIRST_CHANNEL && id < CONVERSATIONS && rooms[id].name[0]);
}

static SDL_Rect room_geometry(int id)
{
    int step = id - FIRST_CHANNEL;
    return (SDL_Rect){52 + step * 23, 87 + step * 15, SDL_min(W - 194, 850), SDL_min(376, H - 195)};
}

static void reset_layout(void)
{
    clock_theme = 0;
    for (int id = 0; id < WINDOWS; id++) {
        stack[id] = id;
        SDL_Rect r = defaults[id];
        int visible = id == STATUS || id == CLOCK || id == MENU || (id > STATUS && room_open(id));
        if (id > STATUS && room_open(id)) r = room_geometry(id);
        if (id == CLOCK) r.x = W - r.w - 18;
        if (id == STATUS) {
            r.w = SDL_min(W - r.x - 24, W * 3 / 4);
            r.h = SDL_min(H - 108, H * 3 / 4);
        }
        panes[id] = (Pane){.rect = r, .visible = visible};
    }
    memmove(stack, stack + 1, (WINDOWS - 1) * sizeof stack[0]);
    stack[WINDOWS - 1] = STATUS;
    active = STATUS;
    server_field = SERVER_NO_FIELD;
    editing_channel = 0;
    for (int id = 0; id < CONVERSATIONS; id++) rooms[id].scroll = 0;
    composer_focus = 1;
    gesture.id = pressed_id = -1;
    member_menu_nick[0] = '\0';
}

static void box(byte color, int x, int y, int width, int height)
{
    wbox(indexed, W, H, color, x, y, width, height);
}

static void fill(SDL_Rect r, byte color)
{
    box(color, r.x, r.y, r.w, r.h);
}

static void outline(SDL_Rect r, byte color)
{
    wrectangulo(indexed, W, H, color, r.x, r.y, r.w, r.h);
}

static void bevel(SDL_Rect r, byte body, byte top, byte bottom)
{
    fill(r, body);
    box(top, r.x, r.y, r.w, 1);
    box(top, r.x, r.y + 1, 1, r.h - 1);
    box(bottom, r.x + 1, r.y + r.h - 1, r.w - 1, 1);
    box(bottom, r.x + r.w - 1, r.y + 1, 1, r.h - 1);
}

static void scaled_text(int x, int y, const char *s, byte color, int width, int font)
{
    if (width >= font) graphics_text_scaled(indexed, x, y, s, color, (size_t)width / font, font);
}

static void text(int x, int y, const char *s, byte color, int width)
{
    if (width >= FONT_WIDTH) graphics_text(indexed, x, y, s, color, (size_t)width / FONT_WIDTH);
}

static void title(int x, int y, const char *s, byte color)
{
    wwrite(indexed, W, H, x + 1, y + 1, 0, (byte *)s, SHADOW);
    wwrite(indexed, W, H, x, y, 0, (byte *)s, color);
}

static int pane_at(SDL_Point point)
{
    for (int i = WINDOWS - 1; i >= 0; i--) {
        int id = stack[i];
        if (panes[id].visible && SDL_PointInRect(&point, &panes[id].rect)) return id;
    }
    return -1;
}

static void raise_pane(int id, int animate)
{
    input_menu = 0;
    int i = 0;
    while (stack[i] != id) i++;
    memmove(stack + i, stack + i + 1, (size_t)(WINDOWS - i - 1) * sizeof stack[0]);
    stack[WINDOWS - 1] = id;
    if (!panes[id].visible && animate) {
        panes[id].opened = SDL_GetTicks();
        panes[id].animating = 1;
    }
    panes[id].visible = 1;
    if (id < CONVERSATIONS) {
        active = id;
        rooms[id].unread = 0;
    }
    composer_focus = id < CONVERSATIONS;
    if (id != SERVERS) server_field = SERVER_NO_FIELD;
    if (id != CHANNELS) editing_channel = 0;
}

static void hide_pane(int id)
{
    input_menu = 0;
    panes[id].visible = panes[id].animating = 0;
    if (id == SERVERS) server_field = SERVER_NO_FIELD;
    if (id == CHANNELS) editing_channel = 0;
    if (id != active) return;
    composer_focus = 0;
    for (int layer = WINDOWS - 1; layer >= 0; layer--) {
        int next = stack[layer];
        if (next < CONVERSATIONS && panes[next].visible) {
            active = next;
            composer_focus = 1;
            return;
        }
    }
}

static SDL_Rect control_rect(SDL_Rect r, int control)
{
    return (SDL_Rect){r.x + r.w - 20 - 19 * (CLOSE - control), r.y + 5, 14, 14};
}

static SDL_Rect dock_button(int slot)
{
    int width = SDL_min(126, (W - 20) / (CONVERSATIONS + 2));
    return (SDL_Rect){10 + width * slot, DOCK_Y + 5, width - 5, 21};
}

static int dock_ids(int ids[])
{
    int count = 0;
    ids[count++] = -1;
    ids[count++] = STATUS;
    ids[count++] = CHANNELS;
    for (int id = FIRST_CHANNEL; id < CONVERSATIONS; id++)
        if (room_open(id)) ids[count++] = id;
    return count;
}

static const char *pane_name(int id)
{
    return id > STATUS && id < CONVERSATIONS ? rooms[id].name : titles[id];
}

static SDL_Rect composer(SDL_Rect r)
{
    return (SDL_Rect){r.x + 8, r.y + r.h - 45, r.w - 16, 25};
}

static SDL_Rect send_button(SDL_Rect r)
{
    SDL_Rect field = composer(r);
    return (SDL_Rect){field.x + field.w - 52, field.y + 2, 50, field.h - 4};
}

static int member_width(SDL_Rect r)
{
    return SDL_clamp(r.w / 4, MIN_MEMBER_WIDTH, 190);
}

static SDL_Rect track_rect(int id, SDL_Rect r)
{
    int inset = id == STATUS || rooms[id].private_chat ? 0 : member_width(r) + 6;
    return (SDL_Rect){r.x + r.w - 20 - inset, r.y + 52, 12, r.h - 104};
}

static int chat_font_width(int id)
{
    return rooms[id].font_width ? rooms[id].font_width : FONT_WIDTH;
}

static int chat_row_height(int id)
{
    return graphics_font_height(chat_font_width(id)) + ROW_HEIGHT - FONT_HEIGHT;
}

static int chat_columns(int id, SDL_Rect r)
{
    return (track_rect(id, r).x - r.x - 26) / chat_font_width(id);
}

static int chat_rows(int id, SDL_Rect r)
{
    return (r.h - 112) / chat_row_height(id);
}

static size_t chat_slot(const Conversation *room, size_t line)
{
    return (room->next + room->capacity - room->count + line) % room->capacity;
}

static size_t chat_length(const Conversation *room, size_t line)
{
    size_t slot = chat_slot(room, line);
    return !timestamps_enabled && room->stamp[slot] ? room->stamp[slot] : strlen(room->lines[slot]);
}

static size_t transcript(const Conversation *room, int columns, TranscriptRow rows[])
{
    size_t count = 0;
    for (size_t i = 0; i < room->count; i++) {
        size_t slot = (room->next + room->capacity - room->count + i) % room->capacity;
        const char *line = room->lines[slot];
        size_t length = chat_length(room, i), offset = 0;
        do {
            size_t start = offset;
            for (int column = 0; column < columns && offset < length; column++)
                offset = utf8_next(line, length, offset);
            if (rows) rows[count] = (TranscriptRow){line + start, start == 0, i, start, offset - start};
            count++;
        } while (offset < length);
    }
    return count;
}

static int chat_before(ChatPosition a, ChatPosition b)
{
    return a.line < b.line || (a.line == b.line && a.byte < b.byte);
}

static int chat_selected(void)
{
    return selected_chat >= 0 && (chat_before(chat_anchor, chat_caret) || chat_before(chat_caret, chat_anchor));
}

static const char *chat_line(const Conversation *room, size_t line)
{
    return room->lines[(room->next + room->capacity - room->count + line) % room->capacity];
}

static void copy_transcript(void)
{
    if (!chat_selected()) return;
    Conversation *room = &rooms[selected_chat];
    ChatPosition start = chat_anchor, end = chat_caret;
    if (chat_before(end, start)) { start = chat_caret; end = chat_anchor; }
    if (end.line >= room->count) return;
    GString *copy = g_string_new(NULL);
    for (size_t line = start.line; line <= end.line; line++) {
        const char *value = chat_line(room, line);
        size_t from = line == start.line ? start.byte : 0;
        size_t to = line == end.line ? end.byte : chat_length(room, line);
        g_string_append_len(copy, value + from, (gssize)(to - from));
        if (line != end.line) g_string_append_c(copy, '\n');
    }
    SDL_SetClipboardText(copy->str);
    g_string_free(copy, TRUE);
}

static int transcript_hit(int id, SDL_Point point)
{
    if (id < 0 || id >= CONVERSATIONS) return 0;
    SDL_Rect r = panes[id].rect, track = track_rect(id, r);
    return point.x >= r.x + 8 && point.x < track.x && point.y >= track.y && point.y < track.y + track.h;
}

static int transcript_position(int id, SDL_Point point, ChatPosition *position)
{
    SDL_Rect r = panes[id].rect, track = track_rect(id, r);
    Conversation *room = &rooms[id];
    int columns = chat_columns(id, r);
    static TranscriptRow rows[CONSOLE_HISTORY * WRAPPED_ROWS];
    size_t count = transcript(room, columns, rows);
    size_t shown = (size_t)chat_rows(id, r);
    size_t end = count - SDL_min(room->scroll, count > shown ? count - shown : 0);
    size_t first = end > shown ? end - shown : 0;
    if (first == end) return 0;
    int row = SDL_clamp((point.y - track.y - 4) / chat_row_height(id), 0, (int)(end - first) - 1);
    TranscriptRow *entry = &rows[first + (size_t)row];
    int column = SDL_clamp((point.x - r.x - 15 + chat_font_width(id) / 2) / chat_font_width(id), 0, columns);
    *position = (ChatPosition){entry->line, entry->offset + utf8_offset(entry->text, entry->length, (size_t)column)};
    return 1;
}

static void highlight_transcript(int id, TranscriptRow row, int x, int y)
{
    if (selected_chat != id || !chat_selected()) return;
    ChatPosition start = chat_anchor, end = chat_caret;
    if (chat_before(end, start)) { start = chat_caret; end = chat_anchor; }
    if (row.line < start.line || row.line > end.line) return;
    size_t length = row.length;
    size_t from = row.line == start.line ? SDL_max(row.offset, start.byte) : row.offset;
    size_t to = row.line == end.line ? SDL_min(row.offset + length, end.byte) : row.offset + length;
    if (to <= from) return;
    int font = chat_font_width(id);
    int left = (int)utf8_count(row.text, from - row.offset);
    int width = (int)utf8_count(row.text + from - row.offset, to - from);
    box(SELECTED, x + left * font, y, width * font, chat_row_height(id));
}

static size_t scroll_limit(int id, size_t count, SDL_Rect r)
{
    size_t visible = (size_t)chat_rows(id, r);
    return count > visible ? count - visible : 0;
}

static void scroll_to(int id, Sint64 position)
{
    SDL_Rect r = panes[id].rect;
    size_t limit = scroll_limit(id, transcript(&rooms[id], chat_columns(id, r), NULL), r);
    rooms[id].scroll = (size_t)SDL_clamp(position, 0, (Sint64)limit);
}

static SDL_Rect scrollbar_thumb(SDL_Rect track, size_t count, int visible, size_t scroll)
{
    track.x += 2;
    track.y += 2;
    track.w -= 4;
    track.h -= 4;
    if (count > (size_t)visible) {
        int thumb = SDL_max(12, track.h * visible / (int)count);
        track.y += (track.h - thumb) * ((int)count - visible - (int)scroll) / ((int)count - visible);
        track.h = thumb;
    }
    return track;
}

static byte link_color(void)
{
    return link_state == ONLINE ? GREEN : link_state == FAILED ? PINK : AMBER;
}

static void append_record(int id, const char *line, int stamp)
{
    Conversation *room = &rooms[id];
    if (selected_chat == id && room->count == room->capacity) {
        if (!chat_anchor.line || !chat_caret.line) selected_chat = -1;
        else { chat_anchor.line--; chat_caret.line--; }
    }
    size_t size = SDL_min(strlen(line), (size_t)LINE_BYTES - 1);
    while (((unsigned char)line[size] & 0xc0) == 0x80) size--;
    memcpy(room->lines[room->next], line, size);
    room->lines[room->next][size] = '\0';
    room->stamp[room->next] = 0;
    if (stamp && size) {
        time_t now = time(NULL);
        struct tm *local = localtime(&now);
        if (local && strftime(room->lines[room->next] + size, HISTORY_BYTES - size, " [%H:%M]", local))
            room->stamp[room->next] = (uint16_t)size;
    }
    room->next = (room->next + 1) % room->capacity;
    if (room->count < room->capacity) room->count++;
}

static void append_line(int id, const char *line)
{
    append_record(id, line, 0);
}

static void status_line(const char *line)
{
    append_line(STATUS, line);
}

static void set_link(LinkState state, const char *detail)
{
    link_state = state;
    snprintf(link_detail, sizeof link_detail, "%s", detail);
    char summary[LINE_BYTES + 2];
    snprintf(summary, sizeof summary, "* %s", detail);
    status_line(summary);
}

static const char *network_name(int index)
{
    return index == CUSTOM_NETWORK ? "Custom" : networks[index].name;
}

static int valid_host(const char *host)
{
    if (g_hostname_is_ip_address(host)) return 1;
    size_t label = 0;
    for (const char *p = host; ; p++) {
        if (!*p || *p == '.') {
            if (!label || p[-1] == '-') return 0;
            if (!*p) return 1;
            label = 0;
        } else {
            if ((!g_ascii_isalnum(*p) && *p != '-') || (!label && *p == '-') || ++label > 63)
                return 0;
        }
    }
}

static uint16_t parse_port(const char *text)
{
    unsigned value = 0;
    for (const char *p = text; *p; p++) {
        if (!g_ascii_isdigit(*p)) return 0;
        value = value * 10 + (unsigned)(*p - '0');
        if (value > 65535) return 0;
    }
    return (uint16_t)value;
}

static char *settings_path(const char *name)
{
    char *directory = SDL_GetPrefPath("DivIRC", "DivIRC");
    char *file = directory ? g_build_filename(directory, name, NULL) : NULL;
    SDL_free(directory);
    return file;
}

static void load_sound_settings(void)
{
    char *file = settings_path("sound.ini");
    if (!file) return;
    GKeyFile *settings = g_key_file_new();
    if (g_key_file_load_from_file(settings, file, G_KEY_FILE_NONE, NULL)) {
        GError *error = NULL;
        int enabled = g_key_file_get_boolean(settings, "Notifications", "Sound", &error);
        if (!error) sounds_enabled = enabled;
        g_clear_error(&error);
        enabled = g_key_file_get_boolean(settings, "Notifications", "Timestamps", &error);
        if (!error) timestamps_enabled = enabled;
        g_clear_error(&error);
    }
    g_key_file_unref(settings);
    g_free(file);
}

static void save_options(void)
{
    if (!pointer_window) return;
    char *file = settings_path("sound.ini");
    GKeyFile *settings = g_key_file_new();
    g_key_file_set_boolean(settings, "Notifications", "Sound", sounds_enabled);
    g_key_file_set_boolean(settings, "Notifications", "Timestamps", timestamps_enabled);
    if (!file || !g_key_file_save_to_file(settings, file, NULL))
        status_line("* Could not save options.");
    g_key_file_unref(settings);
    g_free(file);
}

static void toggle_sound(void)
{
    sounds_enabled = !sounds_enabled;
    if (sounds_enabled) {
        if (!pointer_window || alert_open()) alert_play();
        else status_line("* Sound enabled, but the audio device could not be opened.");
    } else alert_silence();

    save_options();
}

static void load_custom_server(void)
{
    char *file = settings_path("custom-server.ini");
    if (!file) return;
    GKeyFile *settings = g_key_file_new();
    if (g_key_file_load_from_file(settings, file, G_KEY_FILE_NONE, NULL)) {
        char *host = g_key_file_get_string(settings, "Server", "Host", NULL);
        int port = g_key_file_get_integer(settings, "Server", "Port", NULL);
        if (host && strlen(host) < sizeof custom_host && valid_host(host) && port > 0 && port <= 65535) {
            SDL_strlcpy(custom_host, host, sizeof custom_host);
            SDL_snprintf(custom_port, sizeof custom_port, "%d", port);
            server_positions[SERVER_HOST] = (InputPosition){.caret = strlen(custom_host)};
            server_positions[SERVER_PORT] = (InputPosition){.caret = strlen(custom_port)};
        }
        g_free(host);
    }
    g_key_file_unref(settings);
    g_free(file);
}

static int save_custom_server(const char *host, uint16_t port)
{
    char *file = settings_path("custom-server.ini");
    if (!file) return 0;
    GKeyFile *settings = g_key_file_new();
    g_key_file_set_string(settings, "Server", "Host", host);
    g_key_file_set_integer(settings, "Server", "Port", port);
    int saved = g_key_file_save_to_file(settings, file, NULL);
    g_key_file_unref(settings);
    g_free(file);
    return saved;
}

static void format_endpoint(char *out, size_t size, const char *host, uint16_t port)
{
    SDL_snprintf(out, size, strchr(host, ':') ? "[%s]:%u" : "%s:%u", host, (unsigned)port);
}

static void select_network(int index)
{
    if (session || selected_network == index) return;
    selected_network = index;
    if (link_state == FAILED) {
        link_state = OFFLINE;
        snprintf(link_detail, sizeof link_detail, "Ready to connect to %s.", network_name(index));
    }
}

static void connection_action(void)
{
    if (session) {
        if (link_state != STOPPING) {
            set_link(STOPPING, "Closing connection...");
            irc_cancel(session);
        }
        return;
    }
    if (!irc_valid_nick(nickname)) {
        set_link(FAILED, "Enter a valid IRC nickname.");
        server_field = SERVER_NICK;
        return;
    }
    int custom = selected_network == CUSTOM_NETWORK;
    const char *host = custom ? custom_host : networks[selected_network].host;
    uint16_t port = custom ? parse_port(custom_port) : networks[selected_network].port;
    if (custom && !valid_host(host)) {
        set_link(FAILED, "Enter a hostname or IP address without a port.");
        server_field = SERVER_HOST;
        return;
    }
    if (!port) {
        set_link(FAILED, "Enter a TLS port from 1 to 65535.");
        server_field = SERVER_PORT;
        return;
    }
    session = irc_start(host, port, nickname);
    if (!session) {
        set_link(FAILED, "Could not start the network worker.");
        return;
    }
    server_field = SERVER_NO_FIELD;
    char address[270], detail[300];
    format_endpoint(address, sizeof address, host, port);
    snprintf(detail, sizeof detail, "Connecting to %s...", address);
    set_link(CONNECTING, detail);
    if (custom && !save_custom_server(host, port))
        status_line("* Could not save the custom server for next time.");
}

static void open_console(void)
{
    raise_pane(STATUS, 1);
}

static int find_room(const char *name)
{
    for (int id = FIRST_CHANNEL; id < CONVERSATIONS; id++)
        if (room_open(id) && irc_name_equal(rooms[id].name, name)) return id;
    return -1;
}

static size_t member_position(const Conversation *room, const char *name)
{
    size_t low = 0, high = room->member_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (irc_name_compare(room->members[mid].name, name) < 0) low = mid + 1;
        else high = mid;
    }
    return low;
}

static void add_member(Conversation *room, const char *name, char role)
{
    if (!*name) return;
    size_t pos = member_position(room, name);
    if (pos < room->member_count && irc_name_equal(room->members[pos].name, name)) {
        if (role) room->members[pos].role = role;
        return;
    }
    if (room->member_count == room->member_capacity) {
        size_t capacity = room->member_capacity ? room->member_capacity * 2 : 32;
        Member *members = SDL_realloc(room->members, capacity * sizeof *members);
        if (!members) return;
        room->members = members;
        room->member_capacity = capacity;
    }
    memmove(room->members + pos + 1, room->members + pos, (room->member_count - pos) * sizeof(Member));
    SDL_strlcpy(room->members[pos].name, name, sizeof room->members[pos].name);
    room->members[pos].role = role;
    room->member_count++;
}

static void roster_event(const IrcEvent *event)
{
    for (int id = FIRST_CHANNEL; id < CONVERSATIONS; id++) {
        Conversation *room = &rooms[id];
        if (!room_open(id) || room->private_chat || (*event->channel && !irc_name_equal(event->channel, room->name))) continue;
        if (event->kind == IRC_NAMES_END) {
            room->names_ready = 1;
        } else if (event->kind == IRC_MEMBER) {
            add_member(room, event->actor, *event->text);
        } else {
            size_t pos = member_position(room, event->actor);
            if (pos == room->member_count || !irc_name_equal(room->members[pos].name, event->actor)) continue;
            char role = room->members[pos].role;
            room->member_count--;
            memmove(room->members + pos, room->members + pos + 1, (room->member_count - pos) * sizeof(Member));
            if (event->kind == IRC_MEMBER_RENAMED) add_member(room, event->text, role);
            if (irc_name_equal(room->selected_member, event->actor)) {
                if (event->kind == IRC_MEMBER_RENAMED)
                    SDL_strlcpy(room->selected_member, event->text, sizeof room->selected_member);
                else
                    room->selected_member[0] = '\0';
            }
        }
    }
}

static void forget_room(int id)
{
    if (selected_chat == id) { selected_chat = -1; copy_menu = 0; }
    hide_pane(id);
    SDL_free(rooms[id].members);
    rooms[id] = (Conversation){0};
    drafts[id][0] = '\0';
    draft_positions[id] = (InputPosition){0};
    if (active == id) open_console();
}

static int private_room(const char *nick, int focus)
{
    if (!irc_valid_nick(nick) || irc_name_equal(nick, confirmed_nick)) return -1;
    int id = find_room(nick);
    if (id < 0) {
        for (id = FIRST_CHANNEL; id < CONVERSATIONS && room_open(id); id++) {}
        if (id == CONVERSATIONS) return -1;
        rooms[id] = (Conversation){.lines = channel_history[id - FIRST_CHANNEL],
                                   .capacity = HISTORY, .private_chat = 1};
        SDL_strlcpy(rooms[id].name, nick, sizeof rooms[id].name);
        panes[id] = (Pane){.rect = room_geometry(id)};
        append_line(id, "* Private conversation.");
    }
    if (focus) raise_pane(id, 1);
    return id;
}

static void notify_message(int id, const char *sender)
{
    if (irc_name_equal(sender, confirmed_nick)) return;
    int focused = id >= FIRST_CHANNEL && panes[id].visible && id == active && composer_focus &&
                  !quit_dialog && !*member_menu_nick &&
                  (!pointer_window || (SDL_GetWindowFlags(pointer_window) & SDL_WINDOW_INPUT_FOCUS));
    if (focused) return;
    if (id >= FIRST_CHANNEL) rooms[id].unread = 1;
    if (sounds_enabled) alert_play();
}

static void private_event(const IrcEvent *event)
{
    if (event->kind == IRC_PRIVATE_ERROR) {
        int id = find_room(event->actor);
        if (id >= FIRST_CHANNEL && rooms[id].private_chat) append_line(id, event->text);
        else status_line(event->text);
        return;
    }
    int id = private_room(event->actor, 0);
    char line[LINE_BYTES + IRC_MEMBER_BYTES + 4];
    SDL_snprintf(line, sizeof line, "<%s> %s", event->actor, event->text);
    if (id < FIRST_CHANNEL) {
        status_line("* Incoming private message. No conversation window is available.");
        append_record(STATUS, line, 1);
        notify_message(-1, event->actor);
        return;
    }
    append_record(id, line, 1);
    notify_message(id, event->actor);
}

static int send_chat(int id, const char *message)
{
    Conversation *room = &rooms[id];
    char wire[LINE_BYTES + IRC_CHANNEL_MAX + 16];
    SDL_snprintf(wire, sizeof wire, "PRIVMSG %s :%s", room->name, message);
    if (strlen(wire) > 510) {
        append_line(id, "* Message is too long for IRC.");
        return 0;
    }
    if (room->leaving || link_state != ONLINE || !irc_send(session, wire)) {
        append_line(id, "* Message could not be queued.");
        return 0;
    }
    char echo[LINE_BYTES + IRC_EVENT_TEXT + 4];
    SDL_snprintf(echo, sizeof echo, "<%s> %s", confirmed_nick, message);
    append_record(id, echo, 1);
    room->scroll = 0;
    return 1;
}

static int contains_filter(const char *name)
{
    size_t size = strlen(channel_filter);
    for (const char *p = name; *p; p++)
        if (!SDL_strncasecmp(p, channel_filter, size)) return 1;
    return !size;
}

static int compare_users(const void *a, const void *b)
{
    size_t x = *(const size_t *)a, y = *(const size_t *)b;
    unsigned first = listed[x].users, second = listed[y].users;
    if (first != second) return (first > second ? 1 : -1) * list_sort;
    return (x > y) - (x < y);
}

static void sort_list(void)
{
    if (!list_dirty) return;
    list_dirty = 0;
    if (!list_sort) return;
    size_t selected = list_selected >= 0 ? matches[list_selected] : LIST_LIMIT;
    qsort(matches, match_count, sizeof matches[0], compare_users);
    if (selected != LIST_LIMIT)
        for (size_t i = 0; i < match_count; i++)
            if (matches[i] == selected) { list_selected = (int)i; break; }
}

static void filter_list(void)
{
    match_count = list_first = 0;
    list_selected = -1;
    for (size_t i = 0; i < listed_count; i++)
        if (contains_filter(listed[i].name)) matches[match_count++] = i;
    list_dirty = 1;
}

static void list_entry(const IrcEvent *event)
{
    if (listed_count == LIST_LIMIT) return;
    if (listed_count == listed_capacity) {
        size_t capacity = SDL_min(LIST_LIMIT, listed_capacity ? listed_capacity * 2 : 128);
        ListedChannel *entries = SDL_realloc(listed, capacity * sizeof *listed);
        if (!entries) return;
        listed = entries;
        listed_capacity = capacity;
    }
    ListedChannel *entry = &listed[listed_count];
    SDL_strlcpy(entry->name, event->channel, sizeof entry->name);
    SDL_strlcpy(entry->topic, event->text, sizeof entry->topic);
    entry->users = event->users;
    if (contains_filter(entry->name)) { matches[match_count++] = listed_count; list_dirty = 1; }
    listed_count++;
}

static void request_list(const char *args)
{
    if (link_state != ONLINE) {
        SDL_strlcpy(list_notice, "Connect to a server first (F2).", sizeof list_notice);
        status_line("* Connect to a server first (F2).");
        return;
    }
    if (list_waiting) return;
    char command[LINE_BYTES + 8];
    SDL_snprintf(command, sizeof command, "LIST%s%s", args ? " " : "", args ? args : "");
    if (!irc_send(session, command)) {
        SDL_strlcpy(list_notice, "Could not queue LIST.", sizeof list_notice);
        return;
    }
    listed_count = 0;
    filter_list();
    list_waiting = 1;
    list_complete = 0;
    list_activity = SDL_GetTicks();
    list_notice[0] = '\0';
}

static void open_channels(void)
{
    raise_pane(CHANNELS, 1);
    editing_channel = 1;
    if (link_state == ONLINE && !list_waiting && !list_complete) request_list(NULL);
}

static void request_join(const char *name)
{
    const char *error = NULL;
    int id = find_room(name);
    if (link_state != ONLINE) error = "Connect to a server first (F2).";
    else if (!irc_valid_channel(name)) error = "Enter a channel name such as #channel.";
    else if (id >= 0) {
        raise_pane(id, 1);
        return;
    } else if (*pending_join) error = "A join is already pending.";
    else {
        for (id = FIRST_CHANNEL; id < CONVERSATIONS && room_open(id); id++) {}
        if (id == CONVERSATIONS) error = "Leave a channel before opening another.";
        else {
            char command[IRC_CHANNEL_MAX + 6];
            SDL_snprintf(command, sizeof command, "JOIN %s", name);
            if (irc_send(session, command)) {
                SDL_strlcpy(pending_join, name, sizeof pending_join);
                join_started = SDL_GetTicks();
                list_notice[0] = '\0';
                return;
            }
            error = "Could not queue JOIN.";
        }
    }
    SDL_strlcpy(list_notice, error, sizeof list_notice);
    status_line(error);
}

static void part_room(int id)
{
    if (rooms[id].private_chat) {
        forget_room(id);
        return;
    }
    if (rooms[id].leaving) return;
    char command[IRC_CHANNEL_MAX + 6];
    SDL_snprintf(command, sizeof command, "PART %s", rooms[id].name);
    if (link_state == ONLINE && irc_send(session, command)) rooms[id].leaving = 1;
    else if (link_state != ONLINE) forget_room(id);
    else append_line(id, "* Could not queue PART.");
}

static void channel_event(const IrcEvent *event)
{
    int id = find_room(event->channel);
    if (event->kind == IRC_JOIN) {
        if (irc_name_equal(pending_join, event->channel)) pending_join[0] = '\0';
        if (id < 0) {
            for (id = FIRST_CHANNEL; id < CONVERSATIONS && room_open(id); id++) {}
            if (id == CONVERSATIONS) {
                char command[IRC_CHANNEL_MAX + 6];
                SDL_snprintf(command, sizeof command, "PART %s", event->channel);
                irc_send(session, command);
                return;
            }
            rooms[id] = (Conversation){.lines = channel_history[id - FIRST_CHANNEL], .capacity = HISTORY};
            SDL_strlcpy(rooms[id].name, event->channel, sizeof rooms[id].name);
            panes[id] = (Pane){.rect = room_geometry(id)};
            append_line(id, "* You joined the channel.");
            add_member(&rooms[id], event->actor, 0);
        }
        raise_pane(id, 1);
    } else if (event->kind == IRC_JOIN_ERROR) {
        if (irc_name_equal(pending_join, event->channel)) {
            pending_join[0] = '\0';
            SDL_strlcpy(list_notice, event->text, sizeof list_notice);
        }
        status_line(event->text);
    } else if (id >= FIRST_CHANNEL && event->kind == IRC_PART) {
        status_line(event->text);
        forget_room(id);
    } else if (id >= FIRST_CHANNEL && event->kind == IRC_TOPIC) {
        SDL_strlcpy(rooms[id].topic, event->text, sizeof rooms[id].topic);
    } else if (id >= FIRST_CHANNEL && event->kind == IRC_CHANNEL_MESSAGE) {
        char line[LINE_BYTES + 68];
        SDL_snprintf(line, sizeof line, "<%s> %s", event->actor, event->text);
        append_record(id, line, 1);
        notify_message(id, event->actor);
    }
}

static void poll_connection(void)
{
    IrcEvent event;
    for (int i = 0; i < 128 && session && irc_poll(session, &event); i++) {
        switch (event.kind) {
        case IRC_REGISTERING:
            if (link_state != STOPPING) set_link(REGISTERING, event.text);
            break;
        case IRC_ONLINE:
            if (link_state != STOPPING) {
                SDL_strlcpy(confirmed_nick, event.text, sizeof confirmed_nick);
                set_link(ONLINE, "IRC registration accepted");
                status_line("* /list lists channels. /help shows console commands.");
                if (stack[WINDOWS - 1] == SERVERS || active == STATUS) open_console();
            }
            break;
        case IRC_NICK:
            SDL_strlcpy(confirmed_nick, event.text, sizeof confirmed_nick);
            status_line("* Server confirmed your nickname change.");
            break;
        case IRC_LINE:
            status_line(event.text);
            break;
        case IRC_LIST_START:
            list_activity = SDL_GetTicks();
            break;
        case IRC_LIST_ENTRY:
            list_activity = SDL_GetTicks();
            list_entry(&event);
            break;
        case IRC_LIST_END:
            list_waiting = 0;
            list_complete = 1;
            break;
        case IRC_MEMBER:
        case IRC_NAMES_END:
        case IRC_MEMBER_LEFT:
        case IRC_MEMBER_RENAMED:
            if (link_state == ONLINE) {
                roster_event(&event);
                if (event.kind == IRC_MEMBER_RENAMED) {
                    int id = find_room(event.actor);
                    if (id >= FIRST_CHANNEL && rooms[id].private_chat)
                        SDL_strlcpy(rooms[id].name, event.text, sizeof rooms[id].name);
                }
            }
            break;
        case IRC_PRIVATE_MESSAGE:
        case IRC_PRIVATE_ERROR:
            if (link_state == ONLINE) private_event(&event);
            break;
        case IRC_JOIN:
        case IRC_JOIN_ERROR:
        case IRC_PART:
        case IRC_TOPIC:
        case IRC_CHANNEL_MESSAGE:
            if (link_state == ONLINE) channel_event(&event);
            break;
        case IRC_ERROR:
            if (link_state != STOPPING) set_link(FAILED, event.text);
            break;
        case IRC_STOPPED:
            irc_free(session);
            session = NULL;
            member_menu_nick[0] = '\0';
            *confirmed_nick = pending_join[0] = '\0';
            list_waiting = list_complete = 0;
            listed_count = 0;
            filter_list();
            for (int id = FIRST_CHANNEL; id < CONVERSATIONS; id++)
                if (room_open(id)) forget_room(id);
            if (link_state == STOPPING) set_link(OFFLINE, "Disconnected.");
            else if (event.text[0]) set_link(FAILED, event.text);
            else if (link_state != FAILED) set_link(OFFLINE, "Disconnected.");
            break;
        }
    }
    Uint32 now = SDL_GetTicks();
    if (list_waiting && now - list_activity > 45000) {
        list_waiting = 0;
        SDL_strlcpy(list_notice, "The server did not finish LIST.", sizeof list_notice);
    }
    if (*pending_join && now - join_started > 25000) {
        pending_join[0] = '\0';
        SDL_strlcpy(list_notice, "No join confirmation received.", sizeof list_notice);
        status_line("* No join confirmation received.");
    }
}

static SDL_Rect network_row(SDL_Rect r, int index)
{
    return (SDL_Rect){r.x + 14, r.y + 61 + index * 29, r.w - 28, 25};
}

static SDL_Rect nick_field(SDL_Rect r)
{
    return (SDL_Rect){r.x + 124, r.y + 214, r.w - 138, 25};
}

static SDL_Rect host_field(SDL_Rect r)
{
    return (SDL_Rect){r.x + 59, r.y + 248, r.w - 183, 25};
}

static SDL_Rect port_field(SDL_Rect r)
{
    return (SDL_Rect){r.x + r.w - 72, r.y + 248, 58, 25};
}

static void input_selection(const InputPosition *position, size_t length, size_t *start, size_t *end)
{
    size_t caret = SDL_min(position->caret, length);
    size_t anchor = position->selecting ? SDL_min(position->anchor, length) : caret;
    *start = SDL_min(caret, anchor);
    *end = SDL_max(caret, anchor);
}

static void draw_input_value(int x, int y, int width, const char *value, const char *placeholder,
                             InputPosition *position, int focused, byte color, int font_width)
{
    size_t length = strlen(value);
    size_t columns = (size_t)width / font_width;
    size_t caret = SDL_min(position->caret, length);
    size_t first = SDL_min(position->first, caret);
    size_t total = utf8_count(value, length);
    if (total <= columns) first = 0;
    size_t visible = utf8_count(value + first, caret - first);
    if (visible > columns) {
        first += utf8_offset(value + first, caret - first, visible - columns);
        visible = columns;
    }
    position->first = first;
    size_t start, end;
    input_selection(position, length, &start, &end);
    if (focused && start != end && end > first) {
        size_t left = SDL_min(columns, utf8_count(value + first, SDL_max(start, first) - first));
        size_t right = SDL_min(columns, utf8_count(value + first, end - first));
        if (right > left)
            box(SELECTED, x + (int)left * font_width, y, (int)(right - left) * font_width,
                graphics_font_height(font_width));
    }
    graphics_text_scaled(indexed, x, y, length ? value + first : placeholder,
                         length ? color : c3, columns, font_width);
    if (focused && (SDL_GetTicks() - last_input_change) % 1000 < 500)
        box(AMBER, x + font_width * (int)visible, y, 1, graphics_font_height(font_width));
}

static void server_input(SDL_Rect field, const char *value, const char *placeholder, int id)
{
    int focused = server_field == id;
    bevel(field, WELL, SHADOW, focused ? BLUE : c2);
    draw_input_value(field.x + 8, field.y + 7, field.w - 16, value, placeholder,
                     &server_positions[id], focused && !session, session ? c3 : c4, FONT_WIDTH);
}

static SDL_Rect server_action(SDL_Rect r)
{
    return (SDL_Rect){r.x + 14, r.y + r.h - 42, 138, 27};
}

static SDL_Rect log_button(SDL_Rect r)
{
    return (SDL_Rect){r.x + r.w - 144, r.y + r.h - 42, 130, 27};
}

static void draw_button(SDL_Rect r, const char *label, int hot)
{
    bevel(r, hot ? SELECTED : STEEL, hot ? BLUE : LIGHT, SHADOW);
    text(r.x + 8, r.y + (r.h - FONT_HEIGHT) / 2, label, WHITE, r.w - 16);
}

static void draw_directory(SDL_Rect r)
{
    int hot = pane_at(pointer) == SERVERS;
    text(r.x + 14, r.y + 38, "IRC NETWORK", c3, 104);
    text(r.x + 148, r.y + 38, "TLS ENDPOINT", c3, 104);
    for (int i = 0; i < NETWORKS; i++) {
        SDL_Rect row = network_row(r, i);
        int selected = i == selected_network;
        int hover = hot && !session && SDL_PointInRect(&pointer, &row);
        bevel(row, selected || hover ? SELECTED : WELL, selected ? BLUE : c2, SHADOW);
        text(row.x + 8, row.y + 7, selected ? ">" : "+", selected ? AMBER : c2, 8);
        text(row.x + 23, row.y + 7, network_name(i), selected || hover ? WHITE : c4, 104);
        char address[270];
        if (i == CUSTOM_NETWORK && !*custom_host)
            SDL_strlcpy(address, "Enter your own endpoint", sizeof address);
        else if (i == CUSTOM_NETWORK)
            format_endpoint(address, sizeof address, custom_host, parse_port(custom_port));
        else
            format_endpoint(address, sizeof address, networks[i].host, networks[i].port);
        text(row.x + 134, row.y + 7, address, selected ? BLUE : c3, row.w - 144);
    }

    SDL_Rect field = nick_field(r);
    text(r.x + 14, field.y + 7, "Nickname", c4, 100);
    server_input(field, nickname, "Required before connecting", SERVER_NICK);
    if (selected_network == CUSTOM_NETWORK) {
        SDL_Rect host = host_field(r), port = port_field(r);
        text(r.x + 14, host.y + 7, "Host", c4, 40);
        text(port.x - 42, port.y + 7, "Port", c4, 40);
        server_input(host, custom_host, "irc.example.net", SERVER_HOST);
        server_input(port, custom_port, "", SERVER_PORT);
    } else {
        text(r.x + 14, r.y + 255, "TLS checks the certificate and hostname", c3, r.w - 28);
    }

    SDL_Rect meter = {r.x + 14, r.y + 292, r.w - 28, 55};
    bevel(meter, WELL, SHADOW, c2);
    box(link_color(), meter.x + 10, meter.y + 13, 5, 5);
    text(meter.x + 23, meter.y + 10, link_labels[link_state], link_color(), meter.w - 33);
    size_t width = (size_t)(meter.w - 20) / FONT_WIDTH;
    size_t offset = utf8_offset(link_detail, strlen(link_detail), width);
    text(meter.x + 10, meter.y + 25, link_detail, c4, meter.w - 20);
    text(meter.x + 10, meter.y + 39, link_detail + offset, c4, meter.w - 20);

    SDL_Rect action = server_action(r), log = log_button(r);
    const char *label = !session ? "Connect" : link_state == ONLINE ? "Disconnect" :
                        link_state == STOPPING ? "Closing..." : "Cancel";
    draw_button(action, label, hot && SDL_PointInRect(&pointer, &action));
    draw_button(log, "Open console", hot && SDL_PointInRect(&pointer, &log));
}

static void remember_command(const char *command)
{
    history_back = 0;
    if (!command[strspn(command, " \t")]) return;
    size_t last = (history_next + COMMAND_HISTORY - 1) % COMMAND_HISTORY;
    if (history_count && !strcmp(command_history[last], command)) return;
    SDL_strlcpy(command_history[history_next], command, LINE_BYTES);
    history_next = (history_next + 1) % COMMAND_HISTORY;
    if (history_count < COMMAND_HISTORY) history_count++;
}

static void recall_command(int older)
{
    char *draft = drafts[STATUS];
    if (older) {
        if (history_back == history_count) return;
        if (!history_back) {
            SDL_strlcpy(console_saved_draft, draft, sizeof console_saved_draft);
            console_saved_position = draft_positions[STATUS];
        }
        history_back++;
    } else {
        if (!history_back) return;
        history_back--;
    }
    if (!history_back) {
        SDL_strlcpy(draft, console_saved_draft, LINE_BYTES);
        draft_positions[STATUS] = console_saved_position;
    } else {
        size_t slot = (history_next + COMMAND_HISTORY - history_back) % COMMAND_HISTORY;
        SDL_strlcpy(draft, command_history[slot], LINE_BYTES);
        draft_positions[STATUS] = (InputPosition){.caret = strlen(draft)};
    }
    last_input_change = SDL_GetTicks();
}

static void submit_console(char *draft)
{
    char *command = draft;
    while (*command == ' ') command++;
    if (*command == '/') command++;
    char *args = strchr(command, ' ');
    size_t length = args ? (size_t)(args - command) : strlen(command);
    while (args && *args == ' ') args++;
    if (args && !*args) args = NULL;

    int help = length == 4 && !SDL_strncasecmp(command, "help", length);
    int join = length == 4 && !SDL_strncasecmp(command, "join", length);
    int list = length == 4 && !SDL_strncasecmp(command, "list", length);
    int msg = length == 3 && !SDL_strncasecmp(command, "msg", length);
    int query = length == 5 && !SDL_strncasecmp(command, "query", length);
    int nick = length == 4 && !SDL_strncasecmp(command, "nick", length);
    int whois = length == 5 && !SDL_strncasecmp(command, "whois", length);
    rooms[STATUS].scroll = 0;
    if (help) {
        status_line("* /list [#channel]  Open the channel list.");
        status_line("* /join #channel   Join a channel.");
        status_line("* /msg Nick [text] or /query Nick   Open a private chat.");
        status_line("* /nick [nickname]  Show or change your nickname.");
        status_line("* /whois nickname   Look up a user.");
    } else if (nick && !args) {
        char identity[IRC_EVENT_TEXT + 16];
        snprintf(identity, sizeof identity, "* Nickname: %s", *confirmed_nick ? confirmed_nick : "(offline)");
        status_line(identity);
    } else if (list) {
        raise_pane(CHANNELS, 1);
        request_list(args);
    } else if (join) {
        request_join(args ? args : "");
    } else if (msg || query) {
        char target[IRC_MEMBER_BYTES];
        size_t nick_length = args ? strcspn(args, " ") : 0;
        if (!nick_length || nick_length >= sizeof target) {
            status_line("* Usage: /msg Nick [message] or /query Nick");
        } else if (link_state != ONLINE) {
            status_line("* Connect to a server first (F2).");
        } else {
            memcpy(target, args, nick_length);
            target[nick_length] = '\0';
            int id = private_room(target, 1);
            if (id < 0) status_line("* Could not open a private chat. Check the nickname and free a window.");
            else if (msg) {
                const char *message = args + nick_length;
                while (*message == ' ') message++;
                if (*message && !send_chat(id, message)) {
                    SDL_strlcpy(drafts[id], message, sizeof drafts[id]);
                    draft_positions[id] = (InputPosition){.caret = strlen(drafts[id])};
                }
            }
        }
    } else if (!nick && !whois) {
        status_line("* Unknown command. Type /help.");
    } else if ((nick || whois) && (!args || !irc_valid_nick(args))) {
        status_line(nick ? "* Usage: /nick nickname" : "* Usage: /whois nickname");
    } else if (link_state != ONLINE) {
        status_line("* Connect to a server first (F2).");
    } else {
        const char *verb = nick ? "NICK" : "WHOIS";
        char wire[LINE_BYTES + 8], echo[LINE_BYTES + 10];
        snprintf(wire, sizeof wire, "%s%s%s", verb, args ? " " : "", args ? args : "");
        if (!irc_send(session, wire)) {
            status_line("* Command could not be queued. Try again.");
            return;
        }
        snprintf(echo, sizeof echo, "> %s", wire);
        status_line(echo);
    }
    *draft = '\0';
}

static void submit(int id)
{
    Conversation *room = &rooms[id];
    char *draft = drafts[id];
    if (!*draft) return;
    if (id == STATUS) {
        remember_command(draft);
        submit_console(draft);
        if (!*draft) draft_positions[id] = (InputPosition){0};
        return;
    }
    if (!SDL_strcasecmp(draft, "/part")) {
        part_room(id);
    } else if (!send_chat(id, draft)) {
        return;
    }
    room->scroll = 0;
    *draft = '\0';
    draft_positions[id] = (InputPosition){0};
}

static SDL_Rect member_panel(SDL_Rect r)
{
    int width = member_width(r);
    return (SDL_Rect){r.x + r.w - width - 8, r.y + 52, width, r.h - 104};
}

static SDL_Rect member_track(SDL_Rect panel)
{
    return (SDL_Rect){panel.x + panel.w - 13, panel.y + 19, 12, panel.h - 20};
}

static int member_rows(int id, SDL_Rect panel)
{
    return (panel.h - 22) / chat_row_height(id);
}

static size_t member_limit(int id, SDL_Rect panel)
{
    const Conversation *room = &rooms[id];
    size_t rows = (size_t)member_rows(id, panel);
    return room->member_count > rows ? room->member_count - rows : 0;
}

static SDL_Rect member_thumb(int id, SDL_Rect panel)
{
    const Conversation *room = &rooms[id];
    size_t limit = member_limit(id, panel);
    return scrollbar_thumb(member_track(panel), room->member_count, member_rows(id, panel),
                           limit - SDL_min(room->member_first, limit));
}

static const Member *member_at(int id, SDL_Point point)
{
    if (id < FIRST_CHANNEL || id >= CONVERSATIONS || rooms[id].private_chat) return NULL;
    const Conversation *room = &rooms[id];
    SDL_Rect panel = member_panel(panes[id].rect);
    SDL_Rect track = member_track(panel);
    int offset = point.y - panel.y - 20;
    if (!SDL_PointInRect(&point, &panel) || point.x >= track.x ||
        offset < 0 || offset / chat_row_height(id) >= member_rows(id, panel)) return NULL;
    size_t index = SDL_min(room->member_first, member_limit(id, panel)) + (size_t)(offset / chat_row_height(id));
    return index < room->member_count ? &room->members[index] : NULL;
}

static void scroll_members(int id, Sint64 delta)
{
    Conversation *room = &rooms[id];
    SDL_Rect panel = member_panel(panes[id].rect);
    size_t limit = member_limit(id, panel);
    room->member_first = (size_t)SDL_clamp((Sint64)SDL_min(room->member_first, limit) + delta, 0, (Sint64)limit);
}

static void draw_members(int id, SDL_Rect panel)
{
    const Conversation *room = &rooms[id];
    int font = chat_font_width(id), row_height = chat_row_height(id);
    bevel(panel, WELL, SHADOW, c2);
    bevel((SDL_Rect){panel.x + 1, panel.y + 1, panel.w - 2, 17}, SELECTED, c2, SHADOW);
    char label[32];
    SDL_snprintf(label, sizeof label, room->names_ready ? "Nicks  %zu" : "Nicks  %zu+", room->member_count);
    text(panel.x + 8, panel.y + 4, label, BLUE, panel.w - 16);
    size_t first = SDL_min(room->member_first, member_limit(id, panel));
    size_t end = SDL_min(room->member_count, first + (size_t)member_rows(id, panel));
    if (!room->member_count && !room->names_ready)
        text(panel.x + 8, panel.y + 25, "Loading...", c3, panel.w - 24);
    for (size_t i = first; i < end; i++) {
        const Member *member = &room->members[i];
        int y = panel.y + 20 + row_height * (int)(i - first);
        int self = irc_name_equal(member->name, confirmed_nick);
        int selected = irc_name_equal(member->name, room->selected_member);
        if (selected || self || i % 2 == 0)
            box(selected ? SELECTED : self ? c1 : EVEN, panel.x + 2, y, panel.w - 16, row_height);
        if (selected) box(AMBER, panel.x + 2, y + 3, 2, row_height - 6);
        char role[2] = {member->role ? member->role : self ? '>' : ' ', '\0'};
        scaled_text(panel.x + 7, y + 2, role, member->role == '+' ? GREEN : AMBER, font, font);
        scaled_text(panel.x + 11 + font, y + 2, member->name, selected || self ? WHITE : c4, panel.w - 27 - font, font);
    }
    bevel(member_track(panel), TRACK, SHADOW, c2);
    bevel(member_thumb(id, panel), STEEL, LIGHT, SHADOW);
}

static void draw_chat(int id, SDL_Rect r)
{
    Conversation *room = &rooms[id];
    int columns = chat_columns(id, r);
    int font_width = chat_font_width(id), row_height = chat_row_height(id);
    SDL_Rect track = track_rect(id, r), field = composer(r), send = send_button(r);
    static TranscriptRow rows[CONSOLE_HISTORY * WRAPPED_ROWS];
    size_t count = transcript(room, columns, rows);
    size_t limit = scroll_limit(id, count, r);
    size_t end = count - SDL_min(room->scroll, limit);
    size_t first = end > (size_t)chat_rows(id, r) ? end - chat_rows(id, r) : 0;

    bevel((SDL_Rect){r.x + 8, r.y + 30, r.w - 16, 17}, c1, SHADOW, c2);
    if (id == STATUS) {
        char identity[IRC_EVENT_TEXT + 64];
        if (*confirmed_nick)
            snprintf(identity, sizeof identity, "Nick: %s   |   %s", confirmed_nick, network_name(selected_network));
        else
            snprintf(identity, sizeof identity, "%s   |   F2 Servers", link_labels[link_state]);
        text(r.x + 14, r.y + 33, identity, link_color(), r.w - 28);
    } else {
        text(r.x + 14, r.y + 33, room->private_chat ? "Private conversation" : room->leaving ? "Leaving channel..." : *room->topic ? room->topic : "No channel topic", BLUE, r.w - 28);
    }
    int chat_width = track.x + track.w - r.x;
    bevel((SDL_Rect){r.x + 8, track.y, chat_width - 8, track.h}, WELL, SHADOW, c2);
    if (id != STATUS && !room->private_chat) draw_members(id, member_panel(r));
    int line_y = track.y + 4;
    for (size_t i = first; i < end; i++, line_y += row_height) {
        if (i % 2 == 0) box(EVEN, r.x + 9, line_y - 1, track.x - r.x - 10, row_height);
        const char *line = rows[i].text;
        int line_x = r.x + 15;
        highlight_transcript(id, rows[i], line_x, line_y - 1);
        size_t stamp = room->stamp[chat_slot(room, rows[i].line)];
        size_t normal = rows[i].length;
        if (timestamps_enabled && stamp)
            normal = stamp > rows[i].offset ? SDL_min(normal, stamp - rows[i].offset) : 0;
        size_t normal_columns = utf8_count(line, normal);
        size_t stamp_columns = utf8_count(line + normal, rows[i].length - normal);
        if (stamp_columns)
            graphics_text_scaled(indexed, line_x + (int)normal_columns * font_width, line_y + 1,
                                 line + normal, c3, stamp_columns, font_width);
        if (!normal_columns) continue;
        if (rows[i].first && *line == '<') {
            const char *nick_end = strchr(line, '>');
            size_t nick_columns = nick_end ? utf8_count(line, (size_t)(nick_end - line + 1)) : 0;
            if (nick_columns && nick_columns <= normal_columns) {
                graphics_text_scaled(indexed, line_x, line_y + 1, line, PINK, nick_columns, font_width);
                graphics_text_scaled(indexed, line_x + (int)nick_columns * font_width, line_y + 1,
                                     nick_end + 1, c4, normal_columns - nick_columns, font_width);
                continue;
            }
        }
        byte color = rows[i].first && *line == '*' ? GREEN :
                     id == STATUS && rows[i].first && *line == '>' ? BLUE : c4;
        graphics_text_scaled(indexed, line_x, line_y + 1, line, color, normal_columns, font_width);
    }
    bevel(track, TRACK, SHADOW, c2);
    bevel(scrollbar_thumb(track, count, chat_rows(id, r), SDL_min(room->scroll, limit)),
          STEEL, LIGHT, SHADOW);

    bevel(field, WELL, SHADOW, c2);
    box(id == active && composer_focus ? BLUE : c2, field.x + 2, field.y + 3, 2, field.h - 6);
    text(field.x + 8, field.y + 7, ">", BLUE, 8);
    int input_x = field.x + 24;
    int input_y = field.y + (field.h - graphics_font_height(font_width)) / 2;
    draw_input_value(input_x, input_y, send.x - input_x - 8,
                     drafts[id], id == STATUS ? "/list   /nick   /help" : "",
                     &draft_positions[id], id == active && composer_focus, c4, font_width);
    int hot = pane_at(pointer) == id && SDL_PointInRect(&pointer, &send);
    draw_button(send, id == STATUS ? "Run" : "Send", hot);

    char footer[40];
    snprintf(footer, sizeof footer, "%zu %s%s", room->count, room->count == 1 ? "entry" : "entries",
             room->scroll ? " / scrolled" : "");
    text(r.x + 9, r.y + r.h - 16, footer, c3, r.w - 36);
    if (!panes[id].maximized) {
        SDL_Rect grip = {r.x + r.w - 16, r.y + r.h - 16, 13, 13};
        bevel(grip, STEEL, c2, SHADOW);
        for (int step = 0; step < 3; step++) {
            int x = grip.x + 4 + 3 * step, y = grip.y + 10 - 3 * step;
            box(LIGHT, x, y, 2, 1);
            box(LIGHT, x + 1, y + 1, 1, 1);
        }
    }
}

static SDL_Rect filter_field(SDL_Rect r) { return (SDL_Rect){r.x + 14, r.y + 35, r.w - 245, 24}; }
static SDL_Rect refresh_button(SDL_Rect r) { return (SDL_Rect){r.x + r.w - 219, r.y + 35, 101, 24}; }
static SDL_Rect join_button(SDL_Rect r) { return (SDL_Rect){r.x + r.w - 107, r.y + 35, 93, 24}; }
static int list_row_height(void) { return LIST_ROW_HEIGHT - FONT_HEIGHT + graphics_font_height(list_font); }
static int list_rows(SDL_Rect r) { return (r.h - LIST_TOP - 31) / list_row_height(); }

static SDL_Rect list_track(SDL_Rect r)
{
    return (SDL_Rect){r.x + r.w - 28, r.y + LIST_TOP - 1, 13,
                      list_rows(r) * list_row_height() + 2};
}

static size_t list_scroll_limit(void)
{
    size_t rows = (size_t)list_rows(panes[CHANNELS].rect);
    return match_count > rows ? match_count - rows : 0;
}

static void scroll_list(int delta)
{
    list_first = (size_t)SDL_clamp((int)list_first + delta, 0, (int)list_scroll_limit());
}

static SDL_Rect list_thumb(SDL_Rect r)
{
    return scrollbar_thumb(list_track(r), match_count, list_rows(r),
                           list_scroll_limit() - list_first);
}

static const char *selected_channel(void)
{
    sort_list();
    if (list_selected >= 0) return listed[matches[list_selected]].name;
    return channel_filter;
}

static void draw_channel_list(SDL_Rect r)
{
    sort_list();
    SDL_Rect entry = filter_field(r), refresh = refresh_button(r), join = join_button(r);
    int hot = pane_at(pointer) == CHANNELS;
    bevel(entry, WELL, SHADOW, editing_channel ? BLUE : c2);
    draw_input_value(entry.x + 9, entry.y + (entry.h - graphics_font_height(list_font)) / 2, entry.w - 24,
                     channel_filter, "Filter or enter #channel",
                     &filter_position, editing_channel, c4, list_font);
    draw_button(refresh, list_waiting ? "Loading" : "Refresh", hot && SDL_PointInRect(&pointer, &refresh));
    draw_button(join, "Join", hot && SDL_PointInRect(&pointer, &join));

    int left = r.x + 17, users = r.x + 212, topic = users + SDL_max(66, list_font * 5 + 8);
    bevel((SDL_Rect){r.x + 14, r.y + 70, r.w - 28, 22}, SELECTED, c2, SHADOW);
    text(left + 8, r.y + 76, "CHANNEL", BLUE, 168);
    text(users, r.y + 76, list_sort < 0 ? "USERS v" : list_sort > 0 ? "USERS ^" : "USERS", BLUE, 64);
    text(topic, r.y + 76, "TOPIC", BLUE, r.w - 293);
    int rows = list_rows(r);
    int list_y = r.y + LIST_TOP;
    bevel((SDL_Rect){r.x + 14, list_y - 2, r.w - 28, list_row_height() * rows + 4}, WELL, SHADOW, c2);
    if (!match_count)
        text(left + 8, list_y + 10, list_waiting ? "Waiting for channel replies..." :
             link_state != ONLINE ? "Connect to a server to load its channels." : "No matching channels.",
             c3, r.w - 46);
    for (int i = 0; i < rows && list_first + (size_t)i < match_count; i++) {
        int position = (int)list_first + i;
        const ListedChannel *row = &listed[matches[position]];
        SDL_Rect line = {left, list_y + i * list_row_height(), r.w - 47, list_row_height()};
        int selected = position == list_selected;
        fill(line, selected ? SELECTED : i % 2 ? WELL : EVEN);
        if (selected) box(AMBER, line.x, line.y + 4, 2, 11);
        scaled_text(left + 8, line.y + 4, row->name, selected ? WHITE : c4, users - left - 12, list_font);
        char count[16];
        SDL_snprintf(count, sizeof count, "%u", row->users);
        scaled_text(users, line.y + 4, count, GREEN, topic - users - 5, list_font);
        scaled_text(topic, line.y + 4, row->topic, c3, r.x + r.w - 35 - topic, list_font);
    }
    bevel(list_track(r), TRACK, SHADOW, c2);
    bevel(list_thumb(r), STEEL, LIGHT, SHADOW);
    char info[112];
    if (*pending_join) SDL_snprintf(info, sizeof info, "Joining %.74s...", pending_join);
    else if (*list_notice) SDL_strlcpy(info, list_notice, sizeof info);
    else SDL_snprintf(info, sizeof info, "%zu of %zu channels%s   |   Wheel to browse",
                      match_count, listed_count, list_waiting ? " (loading)" : "");
    text(left + 2, r.y + r.h - 20, info, *pending_join || *list_notice ? AMBER : c3, r.w - 40);
}

static SDL_Rect preset_row(SDL_Rect r, int index)
{
    return (SDL_Rect){r.x + 12, r.y + 33 + index * 26, r.w - 24, 22};
}

static const char *controls[][2] = {
    {"Title bar", "Move / double-click to maximize"},
    {"Lower corner", "Resize a conversation"},
    {"Dock", "Raise / restore a window"},
    {"Tab / Shift+Tab", "Cycle conversations"},
    {"Wheel / scrollbar", "Browse transcript"},
    {"F2", "Open Server Directory"},
    {"F3", "Open server console"},
    {"F4", "Browse channels"},
    {"F8", "Choose desktop resolution"},
    {"Alt+Enter", "Toggle fullscreen"},
    {"F9", "Reset layout"},
    {"Ctrl+Plus / Minus", "Zoom text in this window"},
    {"Esc", "Confirm quit"}
};

static int help_visible(SDL_Rect r)
{
    return (r.h - 38) / (graphics_font_height(help_font) + 10);
}

static int help_columns(SDL_Rect r)
{
    return (r.w - 190) / help_font;
}

static int help_total(SDL_Rect r)
{
    int columns = help_columns(r), key_columns = 144 / help_font, rows = 0;
    for (size_t i = 0; i < SDL_arraysize(controls); i++) {
        int key_rows = ((int)strlen(controls[i][0]) + key_columns - 1) / key_columns;
        int detail_rows = ((int)strlen(controls[i][1]) + columns - 1) / columns;
        rows += SDL_max(key_rows, detail_rows);
    }
    return rows;
}

static int help_limit(SDL_Rect r)
{
    return SDL_max(0, help_total(r) - help_visible(r));
}

static void scroll_help(int step)
{
    SDL_Rect r = panes[HELP].rect;
    help_first = SDL_clamp(help_first + step, 0, help_limit(r));
}

static SDL_Rect help_track(SDL_Rect r)
{
    return (SDL_Rect){r.x + r.w - 20, r.y + 29, 12,
                      help_visible(r) * (graphics_font_height(help_font) + 10)};
}

static SDL_Rect help_thumb(SDL_Rect r)
{
    return scrollbar_thumb(help_track(r), (size_t)help_total(r), help_visible(r),
                           (size_t)(help_limit(r) - help_first));
}

static void draw_help(SDL_Rect r)
{
    int visible = help_visible(r), columns = help_columns(r), key_columns = 144 / help_font;
    int row_height = graphics_font_height(help_font) + 10;
    int position = 0;
    SDL_Rect track = help_track(r);
    for (size_t i = 0; i < SDL_arraysize(controls); i++) {
        const char *description = controls[i][1];
        const char *key = controls[i][0];
        size_t length = strlen(description), key_length = strlen(key);
        for (size_t offset = 0, key_offset = 0; offset < length || key_offset < key_length;
             offset += (size_t)columns, key_offset += (size_t)key_columns, position++) {
            if (position < help_first || position >= help_first + visible) continue;
            int y = r.y + 29 + (position - help_first) * row_height;
            box(i % 2 ? EVEN : WELL, r.x + 8, y, r.w - 30, row_height);
            if (key_offset < key_length)
                scaled_text(r.x + 14, y + 5, key + key_offset, BLUE, key_columns * help_font, help_font);
            if (offset < length)
                scaled_text(r.x + 164, y + 5, description + offset, c4, columns * help_font, help_font);
        }
    }
    bevel(track, TRACK, SHADOW, c2);
    bevel(help_thumb(r), STEEL, LIGHT, SHADOW);
}

static void draw_utility(int id, SDL_Rect r)
{
    if (id == SERVERS) {
        draw_directory(r);
    } else if (id == CHANNELS) {
        draw_channel_list(r);
    } else if (id == DISPLAY) {
        for (int i = 0; i < (int)SDL_arraysize(resolutions); i++) {
            SDL_Rect row = preset_row(r, i);
            char size[36];
            SDL_snprintf(size, sizeof size, "%s  %d x %d", i == display_preset ? ">" : " ",
                         resolutions[i].x, resolutions[i].y);
            draw_button(row, size, i == display_preset ||
                        (pane_at(pointer) == id && SDL_PointInRect(&pointer, &row)));
        }
    } else if (id == MENU) {
        for (int i = 0; i < (int)SDL_arraysize(menu_items); i++) {
            SDL_Rect row = {r.x + 8, r.y + 31 + 26 * i, r.w - 16, 22};
            int hot = pane_at(pointer) == id && SDL_PointInRect(&pointer, &row);
            bevel(row, hot ? SELECTED : c1, c2, SHADOW);
            const char *label = menu_items[i];
            text(row.x + 8, row.y + 6, label, c4, row.w - 16);
        }
    } else if (id == OPTIONS) {
        const char *labels[] = {"Sound alerts", "Timestamps", "Clock"};
        int enabled[] = {sounds_enabled, timestamps_enabled, panes[CLOCK].visible};
        for (int i = 0; i < 3; i++) {
            SDL_Rect row = {r.x + 8, r.y + 31 + 26 * i, r.w - 16, 22};
            int hot = pane_at(pointer) == id && SDL_PointInRect(&pointer, &row);
            bevel(row, hot ? SELECTED : c1, c2, SHADOW);
            text(row.x + 8, row.y + 6, labels[i], c4, row.w - 54);
            text(row.x + row.w - 37, row.y + 6, enabled[i] ? "On" : "Off", enabled[i] ? GREEN : c3, 32);
        }
    } else if (id == HELP) {
        draw_help(r);
    }
}

static int draw_opening(SDL_Rect r, Uint32 elapsed)
{
    if (elapsed >= 180) return 0;
    int step = 1 + (int)(elapsed / 20);
    int w = r.w * step / 10, h = r.h * step / 10;
    outline((SDL_Rect){r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h}, WHITE);
    return 1;
}

static void window_frame(SDL_Rect r, int bar_width, int clock)
{
    fill((SDL_Rect){r.x + 5, r.y + 5, r.w, r.h}, SHADOW);
    bevel(r, clock ? c1 : c0, c2, SHADOW);
    bevel((SDL_Rect){r.x + 2, r.y + 2, r.w - 4, r.h - 4}, c1, STEEL, c0);
    wgra(indexed, W, H, c_b_low, r.x + 4, r.y + 4, bar_width, clock ? 13 : 16);
}

static void window_caption(SDL_Rect r, int bar_width, const char *caption)
{
    int x = r.x + 4 + (bar_width - text_len((byte *)caption)) / 2;
    title(x, r.y + 5, caption, WHITE);
}

static void draw_pane(int id, int layer, Uint32 now)
{
    Pane *pane = &panes[id];
    SDL_Rect r = pane->rect;
    if (pane->animating) {
        if (draw_opening(r, now - pane->opened)) return;
        pane->animating = 0;
    }
    int bar_width = r.w - (id < CONVERSATIONS ? 64 : id == CLOCK ? 8 : 26);
    window_frame(r, bar_width, id == CLOCK);
    if (id == CLOCK) {
        if (clock_theme) {
            int base = CLOCK_PALETTE + (clock_theme - 1) * GRADIENT_SHADES;
            for (int y = r.y + 4; y < r.y + 17; y++)
                for (int x = r.x + 4; x < r.x + 4 + bar_width; x++)
                    indexed[y * W + x] = (byte)(base + indexed[y * W + x] - c_b_low);
        }
        time_t instant = time(NULL);
        const struct tm *local = localtime(&instant);
        char clock[9] = "--:--:--";
        if (local) strftime(clock, sizeof clock, "%H:%M:%S", local);
        text(r.x + 24, r.y + 5, clock, WHITE, 64);
    } else {
        const char *caption = id == STATUS ? "Server Console" : pane_name(id);
        if (id >= FIRST_CHANNEL && id < CONVERSATIONS) {
            int columns = (bar_width - 12) / FONT_WIDTH;
            int width = (int)SDL_min((size_t)columns, utf8_count(caption, strlen(caption))) * FONT_WIDTH;
            text(r.x + 4 + (bar_width - width) / 2, r.y + 7, caption, WHITE, width);
        } else {
            window_caption(r, bar_width, caption);
        }
        int first = id < CONVERSATIONS ? MINIMIZE : CLOSE;
        for (int control = first; control <= CLOSE; control++) {
            SDL_Rect b = control_rect(r, control);
            int code = control == CLOSE ? 35 : control == MINIMIZE ? 37 : pane->maximized ? 39 : 56;
            icon(indexed, W, H, b.x, b.y, code);
            if (pressed_id == id && pressed_control == control && SDL_PointInRect(&pointer, &b))
                outline(b, AMBER);
        }
        if (id < CONVERSATIONS) draw_chat(id, r);
        else draw_utility(id, r);
    }

    int covered = quit_dialog && SDL_HasIntersection(&r, &quit_window);
    for (int above = layer + 1; !covered && above < WINDOWS; above++) {
        Pane *other = &panes[stack[above]];
        covered = other->visible && SDL_HasIntersection(&r, &other->rect);
    }
    if (covered) {
        for (int y = r.y; y < r.y + r.h; y++)
            for (int x = r.x; x < r.x + r.w; x++)
                indexed[y * W + x] += 64;
    }
    if (gesture.id == id) outline(r, gesture.mode == RESIZE_WINDOW ? AMBER : BLUE);
}

static SDL_Rect member_action_rect(int action)
{
    return (SDL_Rect){member_menu.x + 5, member_menu.y + 24 + action * 24,
                      member_menu.w - 10, 22};
}

static InputField focused_input(void);
static void clipboard_edit(InputField field, SDL_Keycode key);

static int input_action_enabled(InputField field, int action)
{
    if (!field.value) return 0;
    size_t start, end, length = strlen(field.value);
    input_selection(field.position, length, &start, &end);
    if (action < 2) return start != end;
    return action == 2 || length != 0;
}

static InputField mouse_input;
static int mouse_input_x, mouse_input_width, mouse_input_font, mouse_input_dragged;

static size_t input_at_x(InputField field, int x, int extend)
{
    size_t length = strlen(field.value), first = SDL_min(field.position->first, length);
    int column = SDL_max(0, (x - mouse_input_x + mouse_input_font / 2) / mouse_input_font);
    int visible = mouse_input_width / mouse_input_font;
    if (extend && x < mouse_input_x && first)
        return utf8_prev(field.value, first);
    if (extend && column > visible) column = visible + 1;
    else column = SDL_min(column, visible);
    return first + utf8_offset(field.value + first, length - first, (size_t)column);
}

static int focus_input_at(int id, SDL_Point point, int preserve_selection)
{
    if (id < 0) return 0;
    SDL_Rect r = panes[id].rect;
    int field = SERVER_NO_FIELD, x = 0, width = 0, font = FONT_WIDTH;
    if (id < CONVERSATIONS) {
        SDL_Rect input = composer(r), send = send_button(r);
        if (!SDL_PointInRect(&point, &input) || point.x >= send.x) return 0;
        x = input.x + 24;
        width = send.x - x - 8;
        font = chat_font_width(id);
    } else if (id == CHANNELS) {
        SDL_Rect input = filter_field(r);
        if (!SDL_PointInRect(&point, &input)) return 0;
        x = input.x + 9;
        width = input.w - 24;
        font = list_font;
    } else if (id == SERVERS && !session) {
        SDL_Rect nick = nick_field(r), host = host_field(r), port = port_field(r);
        if (SDL_PointInRect(&point, &nick)) { field = SERVER_NICK; x = nick.x + 8; width = nick.w - 16; }
        else if (selected_network == CUSTOM_NETWORK && SDL_PointInRect(&point, &host)) {
            field = SERVER_HOST; x = host.x + 8; width = host.w - 16;
        } else if (selected_network == CUSTOM_NETWORK && SDL_PointInRect(&point, &port)) {
            field = SERVER_PORT; x = port.x + 8; width = port.w - 16;
        } else return 0;
    } else return 0;
    raise_pane(id, 0);
    if (id == CHANNELS) editing_channel = 1;
    if (id == SERVERS) server_field = field;
    selected_chat = -1;
    InputField target = focused_input();
    if (!target.value) return 0;
    size_t length = strlen(target.value), start, end;
    input_selection(target.position, length, &start, &end);
    mouse_input = target;
    mouse_input_x = x;
    mouse_input_width = width;
    mouse_input_font = font;
    if (!preserve_selection || start == end) {
        size_t old = target.position->caret;
        target.position->caret = input_at_x(target, point.x, 0);
        if (!preserve_selection && (SDL_GetModState() & KMOD_SHIFT)) {
            if (!target.position->selecting) target.position->anchor = old;
            target.position->selecting = 1;
        } else {
            target.position->anchor = target.position->caret;
            target.position->selecting = 0;
        }
    }
    last_input_change = SDL_GetTicks();
    return 1;
}

static void draw_member_menu(void)
{
    if (!*member_menu_nick && !copy_menu && !input_menu) return;
    SDL_Rect r = member_menu;
    box(SHADOW, r.x + 4, r.y + 4, r.w, r.h);
    bevel(r, c1, LIGHT, SHADOW);
    wgra(indexed, W, H, c_b_low, r.x + 3, r.y + 3, r.w - 6, 16);
    text(r.x + 9, r.y + 6, input_menu ? "Edit text" : copy_menu ? "Transcript" : member_menu_nick, WHITE, r.w - 18);
    if (input_menu) {
        static const char *labels[] = {"Cut     Ctrl+X", "Copy    Ctrl+C", "Paste   Ctrl+V", "Select all"};
        InputField field = focused_input();
        for (int action = 0; action < (int)SDL_arraysize(input_actions); action++) {
            SDL_Rect row = member_action_rect(action);
            if (input_action_enabled(field, action))
                draw_button(row, labels[action], SDL_PointInRect(&pointer, &row));
            else {
                bevel(row, c1, c2, SHADOW);
                text(row.x + 8, row.y + 6, labels[action], c3, row.w - 16);
            }
        }
        return;
    }
    if (copy_menu) {
        SDL_Rect row = member_action_rect(0);
        draw_button(row, "Copy   Ctrl+C", SDL_PointInRect(&pointer, &row));
        return;
    }
    for (int action = 0; action < MEMBER_ACTIONS; action++) {
        SDL_Rect row = member_action_rect(action);
        draw_button(row, action == MEMBER_WHOIS ? "WHOIS" : "Private chat",
                    SDL_PointInRect(&pointer, &row));
    }
}

static void open_member_menu(SDL_Point point)
{
    member_menu_nick[0] = '\0';
    copy_menu = input_menu = 0;
    if (gesture.id >= 0) return;
    int id = pane_at(point);
    if (focus_input_at(id, point, 1)) {
        input_menu = 1;
        member_menu = (SDL_Rect){SDL_clamp(point.x, 0, W - 164),
                                 SDL_clamp(point.y, 0, DOCK_Y - 128), 160, 124};
        return;
    }
    if (transcript_hit(id, point)) {
        ChatPosition position;
        if (!transcript_position(id, point, &position)) return;
        raise_pane(id, 0);
        if (selected_chat != id || !chat_selected()) {
            selected_chat = id;
            chat_anchor = (ChatPosition){position.line, 0};
            chat_caret = (ChatPosition){position.line, chat_length(&rooms[id], position.line)};
        }
        copy_menu = 1;
        member_menu = (SDL_Rect){SDL_clamp(point.x, 0, W - 164),
                                 SDL_clamp(point.y, 0, DOCK_Y - 56), 160, 52};
        return;
    }
    const Member *member = member_at(id, point);
    if (!member) return;
    SDL_strlcpy(rooms[id].selected_member, member->name, sizeof rooms[id].selected_member);
    SDL_strlcpy(member_menu_nick, member->name, sizeof member_menu_nick);
    member_menu = (SDL_Rect){point.x, point.y, 160, 76};
    member_menu.x = SDL_clamp(member_menu.x, 0, W - member_menu.w - 4);
    member_menu.y = SDL_clamp(member_menu.y, 0, DOCK_Y - member_menu.h - 4);
}

static int click_member_menu(SDL_Point point)
{
    if (input_menu) {
        input_menu = 0;
        InputField field = focused_input();
        for (int action = 0; action < (int)SDL_arraysize(input_actions); action++) {
            SDL_Rect row = member_action_rect(action);
            if (SDL_PointInRect(&point, &row) && input_action_enabled(field, action)) {
                clipboard_edit(field, input_actions[action]);
                break;
            }
        }
        return 1;
    }
    if (copy_menu) {
        copy_menu = 0;
        SDL_Rect row = member_action_rect(0);
        if (SDL_PointInRect(&point, &row)) copy_transcript();
        return 1;
    }
    if (!*member_menu_nick) return 0;
    char nick[IRC_MEMBER_BYTES];
    SDL_strlcpy(nick, member_menu_nick, sizeof nick);
    member_menu_nick[0] = '\0';
    for (int action = 0; action < MEMBER_ACTIONS; action++) {
        SDL_Rect row = member_action_rect(action);
        if (!SDL_PointInRect(&point, &row)) continue;
        if (action == MEMBER_WHOIS) {
            open_console();
            char command[IRC_MEMBER_BYTES + 7];
            SDL_snprintf(command, sizeof command, "WHOIS %s", nick);
            rooms[STATUS].scroll = 0;
            if (link_state == ONLINE && irc_send(session, command)) {
                char echo[sizeof command + 2];
                SDL_snprintf(echo, sizeof echo, "> %s", command);
                status_line(echo);
            } else {
                status_line("* WHOIS could not be sent.");
            }
        } else if (link_state != ONLINE || private_room(nick, 1) < 0) {
            open_console();
            status_line("* Could not open a private chat.");
        }
        break;
    }
    return 1;
}

static SDL_Rect quit_button(int choice)
{
    if (choice == QUIT_CLOSE) return control_rect(quit_window, CLOSE);
    return (SDL_Rect){quit_window.x + 157 + choice * 104, quit_window.y + 88, 92, 24};
}

static void draw_quit_dialog(Uint32 now)
{
    if (!quit_dialog) return;
    SDL_Rect r = quit_window;
    if (draw_opening(r, now - quit_opened)) return;

    int bar_width = r.w - 26;
    window_frame(r, bar_width, 0);
    window_caption(r, bar_width, "Quit DivIRC");
    SDL_Rect close = quit_button(QUIT_CLOSE);
    icon(indexed, W, H, close.x, close.y, 35);
    if (quit_pressed == QUIT_CLOSE && SDL_PointInRect(&pointer, &close)) outline(close, AMBER);

    SDL_Rect message = {r.x + 12, r.y + 31, r.w - 24, 45};
    bevel(message, WELL, SHADOW, c2);
    box(AMBER, message.x + 12, message.y + 11, 3, 23);
    text(message.x + 28, message.y + 17, "Are you sure you want to quit?", c4, message.w - 40);

    for (int choice = QUIT_YES; choice <= QUIT_NO; choice++) {
        SDL_Rect button = quit_button(choice);
        int selected = choice == quit_focus;
        int hot = SDL_PointInRect(&pointer, &button);
        int pressed = hot && quit_pressed == choice;
        bevel(button, pressed ? WELL : selected || hot ? SELECTED : STEEL,
              pressed ? SHADOW : selected ? BLUE : LIGHT, pressed ? LIGHT : SHADOW);
        text(button.x + 12, button.y + 6, choice == QUIT_YES ? "Yes" : "No",
             WHITE, button.w - 20);
        if (selected) box(AMBER, button.x + 4, button.y + 5, 2, button.h - 10);
    }

    if (quit_dragging) outline(r, BLUE);
}

static void draw(void)
{
    Uint32 now = SDL_GetTicks();
    box(DESKTOP, 0, 0, W, H);
    for (int y = 0; y < DOCK_Y; y += 2)
        for (int x = y % 4; x < W; x += 4) indexed[y * W + x] = STIPPLE;
    bevel((SDL_Rect){0, 0, W, 33}, c1, c2, SHADOW);
    title(13, 9, "DivIRC", c4);
    box(c2, 77, 7, 1, 19);
    draw_button(servers_button, "Servers F2",
                pane_at(pointer) < 0 && SDL_PointInRect(&pointer, &servers_button));
    draw_button(channels_button, "Channels F4", pane_at(pointer) < 0 && SDL_PointInRect(&pointer, &channels_button));
    draw_button(display_button, "Display F8", pane_at(pointer) < 0 && SDL_PointInRect(&pointer, &display_button));
    box(link_color(), 467, 14, 4, 4);
    text(481, 11, link_state == OFFLINE ? "IRC" : network_name(selected_network), c4, 110);
    text(579, 11, link_labels[link_state], link_color(), SDL_min(104, W - 710));
    for (int i = 0; i < WINDOWS; i++)
        if (panes[stack[i]].visible) draw_pane(stack[i], i, now);

    bevel((SDL_Rect){0, DOCK_Y, W, H - DOCK_Y}, c1, c2, SHADOW);
    int ids[CONVERSATIONS + 2], count = dock_ids(ids);
    for (int slot = 0; slot < count; slot++) {
        SDL_Rect r = dock_button(slot);
        int id = ids[slot];
        int selected = id < 0 ? panes[MENU].visible : id == stack[WINDOWS - 1] && panes[id].visible;
        int visible = id < 0 || panes[id].visible;
        int unread = id >= FIRST_CHANNEL && id < CONVERSATIONS && rooms[id].unread;
        bevel(r, selected ? SELECTED : c1, selected ? BLUE : c2, SHADOW);
        text(r.x + 8, r.y + 5, id < 0 ? "+" : unread ? "!" : visible ? "*" : "-", selected || unread ? AMBER : c3, 8);
        text(r.x + 23, r.y + 5, id < 0 ? "Desktop" : id == CHANNELS ? "Channels" : pane_name(id), visible || unread ? c4 : c3, r.w - 27);
    }
    if (dock_button(count - 1).x + dock_button(count - 1).w < W - 175)
        text(W - 170, DOCK_Y + 11, "F3 Console  F9 Reset", c3, 160);
    draw_member_menu();
    draw_quit_dialog(now);
}

static void toggle_maximize(int id)
{
    Pane *pane = &panes[id];
    if (pane->maximized) pane->rect = pane->restore;
    else {
        pane->restore = pane->rect;
        pane->rect = (SDL_Rect){2, 2, W - 4, DOCK_Y - 4};
    }
    pane->maximized = !pane->maximized;
    scroll_to(id, (Sint64)rooms[id].scroll);
}

static void begin_gesture(int id, int mode, int offset)
{
    gesture = (Gesture){id, mode, pointer, panes[id].rect, offset};
    SDL_CaptureMouse(SDL_TRUE);
}

static void end_gesture(void)
{
    gesture.id = -1;
    SDL_CaptureMouse(SDL_FALSE);
}

static void request_quit(void)
{
    end_gesture();
    pressed_id = -1;
    quit_window = (SDL_Rect){(W - 365) / 2, (DOCK_Y - 125) / 2, 365, 125};
    quit_opened = SDL_GetTicks();
    quit_dialog = 1;
    quit_focus = QUIT_NO;
    quit_pressed = -1;
}

static void click_desktop(SDL_Point point, int clicks)
{
    selected_chat = -1;
    int ids[CONVERSATIONS + 2], count = dock_ids(ids);
    for (int slot = 0; slot < count; slot++) {
        SDL_Rect b = dock_button(slot);
        if (!SDL_PointInRect(&point, &b)) continue;
        int id = ids[slot] < 0 ? MENU : ids[slot];
        if (id == MENU && panes[id].visible) hide_pane(id);
        else if (id == CHANNELS) open_channels();
        else raise_pane(id, 1);
        return;
    }

    int id = pane_at(point);
    if (id < 0) {
        if (SDL_PointInRect(&point, &servers_button)) {
            raise_pane(SERVERS, 1);
            server_field = session ? SERVER_NO_FIELD : SERVER_NICK;
        } else if (SDL_PointInRect(&point, &channels_button)) open_channels();
        else if (SDL_PointInRect(&point, &display_button)) raise_pane(DISPLAY, 1);
        return;
    }
    if (focus_input_at(id, point, 0)) {
        if (clicks == 2) {
            clipboard_edit(focused_input(), SDLK_a);
        } else {
            mouse_input_dragged = 0;
            begin_gesture(id, SELECT_INPUT, 0);
        }
        return;
    }
    raise_pane(id, 0);
    Pane *pane = &panes[id];
    SDL_Rect r = pane->rect, grip = {r.x + r.w - 17, r.y + r.h - 17, 17, 17};
    int local_y = point.y - r.y;
    if (id != CLOCK && local_y < TITLE_HEIGHT) {
        for (int control = id < CONVERSATIONS ? MINIMIZE : CLOSE; control <= CLOSE; control++) {
            SDL_Rect b = control_rect(r, control);
            if (SDL_PointInRect(&point, &b)) {
                pressed_id = id;
                pressed_control = control;
                return;
            }
        }
    }
    if (local_y < TITLE_HEIGHT) {
        if (id == CLOCK && clicks == 2) clock_theme = (clock_theme + 1) % CLOCK_THEMES;
        else if (id < CONVERSATIONS && clicks == 2) toggle_maximize(id);
        else if (!pane->maximized) begin_gesture(id, MOVE_WINDOW, 0);
    } else if (id < CONVERSATIONS) {
        SDL_Rect send = send_button(r), track = track_rect(id, r);
        SDL_Rect nick_track = member_track(member_panel(r));
        const Member *member = member_at(id, point);
        if (!pane->maximized && SDL_PointInRect(&point, &grip))
            begin_gesture(id, RESIZE_WINDOW, 0);
        else if (SDL_PointInRect(&point, &send)) {
            submit(id);
        }
        else if (id != STATUS && !rooms[id].private_chat && SDL_PointInRect(&point, &nick_track)) {
            SDL_Rect panel = member_panel(r), thumb = member_thumb(id, panel);
            if (SDL_PointInRect(&point, &thumb)) begin_gesture(id, SCROLL_MEMBERS, point.y - thumb.y);
            else scroll_members(id, point.y < thumb.y ? -member_rows(id, panel) : member_rows(id, panel));
        } else if (member) {
            SDL_strlcpy(rooms[id].selected_member, member->name, sizeof rooms[id].selected_member);
            if (clicks == 2 && !irc_name_equal(member->name, confirmed_nick) && private_room(member->name, 1) < 0)
                append_line(id, "* Could not open a private chat. Free a conversation window.");
        } else if (transcript_hit(id, point)) {
            if (transcript_position(id, point, &chat_anchor)) {
                selected_chat = id;
                chat_caret = chat_anchor;
                begin_gesture(id, SELECT_TRANSCRIPT, 0);
            }
        } else if (SDL_PointInRect(&point, &track)) {
            size_t count = transcript(&rooms[id], chat_columns(id, r), NULL);
            SDL_Rect thumb = scrollbar_thumb(track, count, chat_rows(id, r),
                                             SDL_min(rooms[id].scroll, scroll_limit(id, count, r)));
            if (point.y >= thumb.y && point.y < thumb.y + thumb.h)
                begin_gesture(id, SCROLL_WINDOW, point.y - thumb.y);
            else scroll_to(id, (Sint64)rooms[id].scroll + (point.y < thumb.y ? chat_rows(id, r) : -chat_rows(id, r)));
        }
    } else if (id == SERVERS) {
        SDL_Rect field = nick_field(r), action = server_action(r), log = log_button(r);
        server_field = SERVER_NO_FIELD;
        SDL_Rect host = host_field(r), port = port_field(r);
        if (!session && SDL_PointInRect(&point, &field)) server_field = SERVER_NICK;
        if (!session && selected_network == CUSTOM_NETWORK) {
            if (SDL_PointInRect(&point, &host)) server_field = SERVER_HOST;
            if (SDL_PointInRect(&point, &port)) server_field = SERVER_PORT;
        }
        if (!session) {
            for (int i = 0; i < NETWORKS; i++) {
                SDL_Rect row = network_row(r, i);
                if (SDL_PointInRect(&point, &row)) {
                    select_network(i);
                    server_field = i == CUSTOM_NETWORK && !*custom_host ? SERVER_HOST : SERVER_NICK;
                }
            }
        }
        if (SDL_PointInRect(&point, &action)) connection_action();
        if (SDL_PointInRect(&point, &log)) open_console();
    } else if (id == CHANNELS) {
        sort_list();
        SDL_Rect field = filter_field(r), refresh = refresh_button(r), join = join_button(r);
        SDL_Rect track = list_track(r), thumb = list_thumb(r);
        editing_channel = SDL_PointInRect(&point, &field);
        if (SDL_PointInRect(&point, &refresh)) request_list(NULL);
        else if (SDL_PointInRect(&point, &join)) request_join(selected_channel());
        else if (local_y >= 70 && local_y < 92 && point.x >= r.x + 204 &&
                 point.x < r.x + 212 + SDL_max(66, list_font * 5 + 8)) {
            list_sort = list_sort < 0 ? 1 : -1;
            list_dirty = 1;
            sort_list();
            list_first = 0;
        }
        else if (SDL_PointInRect(&point, &track)) {
            if (SDL_PointInRect(&point, &thumb)) begin_gesture(id, SCROLL_CHANNEL_LIST, point.y - thumb.y);
            else scroll_list(point.y < thumb.y ? -list_rows(r) : list_rows(r));
        } else if (local_y >= LIST_TOP && point.x >= r.x + 14 && point.x < r.x + r.w - 14) {
            int row = (local_y - LIST_TOP) / list_row_height();
            size_t index = list_first + (size_t)row;
            if (row < list_rows(r) && index < match_count) {
                list_selected = (int)index;
                if (clicks == 2) request_join(selected_channel());
            }
        }
    } else if (id == HELP) {
        SDL_Rect track = help_track(r);
        if (SDL_PointInRect(&point, &track)) {
            SDL_Rect thumb = help_thumb(r);
            if (SDL_PointInRect(&point, &thumb)) {
                if (help_limit(r)) begin_gesture(id, SCROLL_HELP, point.y - thumb.y);
            } else {
                scroll_help(point.y < thumb.y ? -help_visible(r) : help_visible(r));
            }
        }
    } else if (id == DISPLAY) {
        for (int i = 0; i < (int)SDL_arraysize(resolutions); i++) {
            SDL_Rect row = preset_row(r, i);
            if (SDL_PointInRect(&point, &row)) requested_preset = i;
        }
    } else if (id == OPTIONS && point.x >= r.x + 8 && point.x < r.x + r.w - 8 && local_y >= 31) {
        int row = (local_y - 31) / 26;
        if ((local_y - 31) % 26 < 22) {
            if (row == 0) toggle_sound();
            else if (row == 1) {
                timestamps_enabled = !timestamps_enabled;
                selected_chat = -1;
                copy_menu = 0;
                save_options();
            } else if (row == 2) {
                if (panes[CLOCK].visible) hide_pane(CLOCK);
                else raise_pane(CLOCK, 1);
            }
        }
    } else if (id == MENU && point.x >= r.x + 8 && point.x < r.x + r.w - 8 && local_y >= 31) {
        int row = (local_y - 31) / 26;
        if (row < (int)SDL_arraysize(menu_items) && (local_y - 31) % 26 < 22) {
            if (row == MENU_RESET) reset_layout();
            else if (row == MENU_EXIT) request_quit();
            else if (menu_targets[row] == CHANNELS) open_channels();
            else {
                raise_pane(menu_targets[row], 1);
                if (menu_targets[row] == SERVERS) server_field = session ? SERVER_NO_FIELD : SERVER_NICK;
            }
        }
    }
}

static void move_pointer(void)
{
    int id = gesture.id;
    if (id < 0) return;
    SDL_Rect start = gesture.rect;
    SDL_Rect *r = &panes[id].rect;
    int dx = pointer.x - gesture.mouse.x, dy = pointer.y - gesture.mouse.y;
    if (gesture.mode == SELECT_INPUT) {
        if (pointer.x != gesture.mouse.x) mouse_input_dragged = 1;
        if (!mouse_input_dragged) return;
        InputField field = focused_input();
        if (field.value && field.value == mouse_input.value && field.position == mouse_input.position) {
            field.position->caret = input_at_x(field, pointer.x, 1);
            field.position->selecting = 1;
            last_input_change = SDL_GetTicks();
        }
    } else if (gesture.mode == SELECT_TRANSCRIPT) {
        if (selected_chat == id) {
            SDL_Rect track = track_rect(id, *r);
            if (pointer.y < track.y) scroll_to(id, (Sint64)rooms[id].scroll + 1);
            else if (pointer.y >= track.y + track.h) scroll_to(id, (Sint64)rooms[id].scroll - 1);
            transcript_position(id, pointer, &chat_caret);
        }
    } else if (gesture.mode == MOVE_WINDOW) {
        r->x = SDL_clamp(start.x + dx, 0, W - r->w);
        r->y = SDL_clamp(start.y + dy, 0, DOCK_Y - r->h);
    } else if (gesture.mode == RESIZE_WINDOW) {
        r->w = SDL_clamp(start.w + dx, MIN_WIDTH, W - r->x);
        r->h = SDL_clamp(start.h + dy, MIN_HEIGHT, DOCK_Y - r->y);
    } else if (gesture.mode == SCROLL_MEMBERS) {
        SDL_Rect panel = member_panel(*r), track = member_track(panel), thumb = member_thumb(id, panel);
        int travel = track.h - 4 - thumb.h;
        if (travel > 0) {
            int from_top = SDL_clamp(pointer.y - gesture.scroll_offset - track.y - 2, 0, travel);
            rooms[id].member_first = member_limit(id, panel) * (size_t)from_top / (size_t)travel;
        }
    } else if (gesture.mode == SCROLL_HELP) {
        SDL_Rect track = help_track(*r), thumb = help_thumb(*r);
        int travel = track.h - 4 - thumb.h;
        if (travel > 0) {
            int from_top = SDL_clamp(pointer.y - gesture.scroll_offset - track.y - 2, 0, travel);
            help_first = help_limit(*r) * from_top / travel;
        }
    } else if (gesture.mode == SCROLL_CHANNEL_LIST) {
        SDL_Rect track = list_track(*r), thumb = list_thumb(*r);
        int travel = track.h - 4 - thumb.h;
        if (travel > 0) {
            int from_top = SDL_clamp(pointer.y - gesture.scroll_offset - track.y - 2, 0, travel);
            list_first = list_scroll_limit() * (size_t)from_top / (size_t)travel;
        }
    } else {
        SDL_Rect track = track_rect(id, *r);
        size_t count = transcript(&rooms[id], chat_columns(id, *r), NULL);
        SDL_Rect thumb = scrollbar_thumb(track, count, chat_rows(id, *r), 0);
        int travel = track.h - 4 - thumb.h;
        if (travel > 0) {
            int from_top = SDL_clamp(pointer.y - gesture.scroll_offset - track.y - 2, 0, travel);
            scroll_to(id, (Sint64)scroll_limit(id, count, *r) * (travel - from_top) / travel);
        }
    }
}

static int quit_choice_at(SDL_Point point)
{
    for (int choice = QUIT_YES; choice <= QUIT_CLOSE; choice++) {
        SDL_Rect button = quit_button(choice);
        if (SDL_PointInRect(&point, &button)) return choice;
    }
    return -1;
}

static void move_quit_dialog(void)
{
    quit_window.x = SDL_clamp(pointer.x - quit_offset.x, 0, W - quit_window.w);
    quit_window.y = SDL_clamp(pointer.y - quit_offset.y, 0, DOCK_Y - quit_window.h);
}

static void stop_quit_drag(void)
{
    if (!quit_dragging) return;
    quit_dragging = 0;
    end_gesture();
}

static int choose_quit(int choice)
{
    stop_quit_drag();
    quit_dialog = 0;
    return choice != QUIT_YES;
}

static int handle_quit_dialog(const SDL_Event *event)
{
    switch (event->type) {
    case SDL_QUIT:
        return choose_quit(QUIT_YES);
    case SDL_KEYDOWN:
        if (event->key.repeat) break;
        switch (event->key.keysym.sym) {
        case SDLK_TAB:
            quit_focus = quit_focus == QUIT_NO ? QUIT_YES : QUIT_NO;
            break;
        case SDLK_ESCAPE:
            return choose_quit(QUIT_NO);
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            return choose_quit(quit_focus);
        default:
            break;
        }
        break;
    case SDL_MOUSEMOTION:
        pointer = (SDL_Point){event->motion.x, event->motion.y};
        if (quit_dragging) move_quit_dialog();
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        pointer = (SDL_Point){event->button.x, event->button.y};
        if (event->button.button == SDL_BUTTON_LEFT) {
            int choice = quit_choice_at(pointer);
            if (event->type == SDL_MOUSEBUTTONDOWN) {
                quit_pressed = choice;
                if (choice == QUIT_YES || choice == QUIT_NO) quit_focus = choice;
                if (choice < 0 && SDL_PointInRect(&pointer, &quit_window) &&
                    pointer.y < quit_window.y + TITLE_HEIGHT) {
                    quit_offset = (SDL_Point){pointer.x - quit_window.x, pointer.y - quit_window.y};
                    quit_dragging = 1;
                    SDL_CaptureMouse(SDL_TRUE);
                }
            } else if (quit_dragging) {
                move_quit_dialog();
                stop_quit_drag();
            } else {
                if (choice >= 0 && choice == quit_pressed) return choose_quit(choice);
                quit_pressed = -1;
            }
        }
        break;
    case SDL_WINDOWEVENT:
        if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            stop_quit_drag();
            quit_pressed = -1;
            pointer = (SDL_Point){-1, -1};
        }
        break;
    default:
        break;
    }
    return 1;
}

static InputField focused_input(void)
{
    if (!session) {
        switch (server_field) {
        case SERVER_NICK: return (InputField){nickname, sizeof nickname, &server_positions[SERVER_NICK]};
        case SERVER_HOST: return (InputField){custom_host, sizeof custom_host, &server_positions[SERVER_HOST]};
        case SERVER_PORT: return (InputField){custom_port, sizeof custom_port, &server_positions[SERVER_PORT]};
        default: break;
        }
    }
    if (editing_channel) return (InputField){channel_filter, sizeof channel_filter, &filter_position};
    if (composer_focus) return (InputField){drafts[active], LINE_BYTES - sizeof "<you> ", &draft_positions[active]};
    return (InputField){0};
}

static int input_accepts(InputField field, const char *added, size_t length, size_t start, size_t end)
{
    if (field.value == nickname) {
        char candidate[sizeof nickname];
        SDL_snprintf(candidate, sizeof candidate, "%.*s%s%s", (int)start, field.value, added, field.value + end);
        return irc_valid_nick(candidate);
    }
    if (field.value == custom_host || field.value == custom_port) {
        for (size_t i = 0; i < length; i++)
            if (field.value == custom_port ? !g_ascii_isdigit(added[i]) :
                !g_ascii_isalnum(added[i]) && !strchr(".-:", added[i])) return 0;
        return 1;
    }
    return utf8_valid(added, length, 0);
}

static void input_changed(InputField field, size_t caret)
{
    field.position->caret = caret;
    field.position->selecting = 0;
    last_input_change = SDL_GetTicks();
    if (field.value == channel_filter) filter_list();
}

static void insert_input(InputField field, const char *added)
{
    if (!field.value) return;
    size_t length = strlen(field.value), count = strlen(added), start, end;
    input_selection(field.position, length, &start, &end);
    if (!count || count >= field.capacity || length - (end - start) >= field.capacity - count ||
        !input_accepts(field, added, count, start, end)) return;
    memmove(field.value + start + count, field.value + end, length - end + 1);
    memcpy(field.value + start, added, count);
    input_changed(field, start + count);
}

static void move_input(InputField field, SDL_Keycode key, int extend)
{
    if (!field.value) return;
    size_t length = strlen(field.value), caret = SDL_min(field.position->caret, length), start, end;
    input_selection(field.position, length, &start, &end);
    if (extend && !field.position->selecting) field.position->anchor = caret;
    field.position->selecting = extend;
    switch (key) {
    case SDLK_LEFT: caret = !extend && start != end ? start : utf8_prev(field.value, caret); break;
    case SDLK_RIGHT: caret = !extend && start != end ? end : utf8_next(field.value, length, caret); break;
    case SDLK_HOME: caret = 0; break;
    case SDLK_END: caret = length; break;
    default: break;
    }
    field.position->caret = caret;
    last_input_change = SDL_GetTicks();
}

static void delete_input(InputField field, SDL_Keycode key)
{
    if (!field.value) return;
    size_t length = strlen(field.value), start, end;
    input_selection(field.position, length, &start, &end);
    if (start == end) {
        if (key == SDLK_BACKSPACE) start = utf8_prev(field.value, start);
        else end = utf8_next(field.value, length, end);
    }
    if (start == end) return;
    memmove(field.value + start, field.value + end, length - end + 1);
    input_changed(field, start);
}

static void clipboard_edit(InputField field, SDL_Keycode key)
{
    if (!field.value) return;
    size_t length = strlen(field.value), start, end;
    input_selection(field.position, length, &start, &end);
    if (key == SDLK_a) {
        field.position->anchor = 0;
        field.position->caret = length;
        field.position->selecting = 1;
        last_input_change = SDL_GetTicks();
    } else if (key == SDLK_v) {
        char *text = SDL_GetClipboardText();
        if (!text) return;
        /* Pasting into an IRC input must never submit extra lines. */
        for (char *src = text, *dst = text;; src++, dst++) {
            char c = *src;
            if (c == '\r' || c == '\n') {
                *dst = ' ';
                if (c == '\r' && src[1] == '\n') src++;
            } else {
                *dst = c;
                if (!c) break;
            }
        }
        insert_input(field, text);
        SDL_free(text);
    } else if (start != end) {
        char *selection = SDL_malloc(end - start + 1);
        if (!selection) return;
        memcpy(selection, field.value + start, end - start);
        selection[end - start] = '\0';
        if (!SDL_SetClipboardText(selection) && key == SDLK_x) delete_input(field, SDLK_DELETE);
        SDL_free(selection);
    }
}

static int handle_event(SDL_Window *window, const SDL_Event *event)
{
    if (quit_dialog) return handle_quit_dialog(event);
    switch (event->type) {
    case SDL_QUIT:
        return 0;
    case SDL_WINDOWEVENT:
        if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            end_gesture();
            pressed_id = -1;
            member_menu_nick[0] = '\0';
            copy_menu = input_menu = 0;
            pointer = (SDL_Point){-1, -1};
        }
        if (event->window.event == SDL_WINDOWEVENT_LEAVE && gesture.id < 0)
            pointer = (SDL_Point){-1, -1};
        break;
    case SDL_MOUSEMOTION:
        pointer = (SDL_Point){event->motion.x, event->motion.y};
        move_pointer();
        break;
    case SDL_MOUSEBUTTONDOWN:
        pointer = (SDL_Point){event->button.x, event->button.y};
        if (event->button.button == SDL_BUTTON_LEFT) {
            if (!click_member_menu(pointer)) click_desktop(pointer, event->button.clicks);
        } else if (event->button.button == SDL_BUTTON_RIGHT) {
            open_member_menu(pointer);
        }
        break;
    case SDL_MOUSEBUTTONUP:
        if (event->button.button == SDL_BUTTON_LEFT) {
            pointer = (SDL_Point){event->button.x, event->button.y};
            move_pointer();
            if (gesture.id >= 0 && gesture.mode == RESIZE_WINDOW)
                scroll_to(gesture.id, (Sint64)rooms[gesture.id].scroll);
            end_gesture();
            int id = pressed_id;
            pressed_id = -1;
            if (id >= 0 && pane_at(pointer) == id) {
                SDL_Rect b = control_rect(panes[id].rect, pressed_control);
                if (SDL_PointInRect(&pointer, &b)) {
                    if (pressed_control == MAXIMIZE) toggle_maximize(id);
                    else if (pressed_control == CLOSE && id >= FIRST_CHANNEL && id < CONVERSATIONS) part_room(id);
                    else hide_pane(id);
                }
            }
        }
        break;
    case SDL_MOUSEWHEEL: {
        if (*member_menu_nick || copy_menu || input_menu) break;
        int id = pane_at(pointer);
        Sint64 step = event->wheel.y;
        if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) step = -step;
        if (id == CHANNELS) scroll_list((int)SDL_clamp(-3 * step, -LIST_LIMIT, LIST_LIMIT));
        else if (id == HELP) scroll_help((int)SDL_clamp(-3 * step, -100, 100));
        else if (id >= 0 && id < CONVERSATIONS) {
            SDL_Rect panel = member_panel(panes[id].rect);
            if (id != STATUS && !rooms[id].private_chat && SDL_PointInRect(&pointer, &panel)) scroll_members(id, -3 * step);
            else scroll_to(id, (Sint64)rooms[id].scroll + 3 * step);
        }
        break;
    }
    case SDL_TEXTINPUT:
        if (!*member_menu_nick && !copy_menu && !input_menu &&
            !(zoom_shortcut && !event->text.text[1] &&
              (event->text.text[0] == zoom_shortcut ||
               (zoom_shortcut == '+' && event->text.text[0] == '=')))) {
            selected_chat = -1;
            insert_input(focused_input(), event->text.text);
        }
        zoom_shortcut = 0;
        break;
    case SDL_KEYUP:
        zoom_shortcut = 0;
        break;
    case SDL_KEYDOWN:
        zoom_shortcut = 0;
        if (copy_menu && event->key.keysym.sym == SDLK_c && (event->key.keysym.mod & KMOD_CTRL)) {
            copy_transcript();
            copy_menu = 0;
            break;
        }
        if (input_menu && (event->key.keysym.mod & KMOD_CTRL)) {
            for (size_t i = 0; i < SDL_arraysize(input_actions); i++) {
                if (event->key.keysym.sym == input_actions[i]) {
                    input_menu = 0;
                    clipboard_edit(focused_input(), input_actions[i]);
                    break;
                }
            }
            break;
        }
        if ((*member_menu_nick || copy_menu || input_menu) && event->key.keysym.sym != SDLK_ESCAPE) break;
        switch (event->key.keysym.sym) {
        case SDLK_ESCAPE:
            if (*member_menu_nick || copy_menu || input_menu) {
                copy_menu = input_menu = 0;
                member_menu_nick[0] = '\0';
                break;
            }
            if (!event->key.repeat) request_quit();
            break;
        case SDLK_F1:
            if (!event->key.repeat) raise_pane(HELP, 1);
            break;
        case SDLK_F4:
            if (!event->key.repeat) open_channels();
            break;
        case SDLK_F8:
            if (!event->key.repeat) raise_pane(DISPLAY, 1);
            break;
        case SDLK_F3:
            if (!event->key.repeat) open_console();
            break;
        case SDLK_F2:
            if (!event->key.repeat) {
                raise_pane(SERVERS, 1);
                server_field = session ? SERVER_NO_FIELD : SERVER_NICK;
            }
            break;
        case SDLK_UP:
        case SDLK_DOWN:
            if (stack[WINDOWS - 1] == SERVERS && panes[SERVERS].visible && !session) {
                int step = event->key.keysym.sym == SDLK_UP ? NETWORKS - 1 : 1;
                select_network((selected_network + step) % NETWORKS);
                server_field = selected_network == CUSTOM_NETWORK && !*custom_host ? SERVER_HOST : SERVER_NICK;
            } else if (active == STATUS && composer_focus && panes[STATUS].visible && !(event->key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL | KMOD_ALT | KMOD_GUI))) {
                recall_command(event->key.keysym.sym == SDLK_UP);
            }
            break;
        case SDLK_PAGEUP:
        case SDLK_PAGEDOWN:
            if (stack[WINDOWS - 1] == CHANNELS)
                scroll_list(list_rows(panes[CHANNELS].rect) *
                            (event->key.keysym.sym == SDLK_PAGEUP ? -1 : 1));
            else if (stack[WINDOWS - 1] == HELP)
                scroll_help(help_visible(panes[HELP].rect) *
                            (event->key.keysym.sym == SDLK_PAGEUP ? -1 : 1));
            break;
        case SDLK_a:
        case SDLK_c:
        case SDLK_x:
        case SDLK_v:
            if ((event->key.keysym.mod & KMOD_CTRL) && !event->key.repeat) {
                if (event->key.keysym.sym == SDLK_c && composer_focus && active == selected_chat && chat_selected())
                    copy_transcript();
                else {
                    selected_chat = -1;
                    clipboard_edit(focused_input(), event->key.keysym.sym);
                }
            }
            break;
        case SDLK_F9:
            if (!event->key.repeat) {
                end_gesture();
                reset_layout();
            }
            break;
        case SDLK_TAB:
            if (!event->key.repeat && stack[WINDOWS - 1] == SERVERS && panes[SERVERS].visible && !session) {
                if (selected_network != CUSTOM_NETWORK) server_field = SERVER_NICK;
                else {
                    int backwards = event->key.keysym.mod & KMOD_SHIFT;
                    int field = server_field == SERVER_NO_FIELD ? SERVER_NICK :
                                SERVER_NICK + (server_field - SERVER_NICK + (backwards ? 2 : 1)) % 3;
                    server_field = field;
                }
            } else if (!event->key.repeat) {
                int step = event->key.keysym.mod & KMOD_SHIFT ? CONVERSATIONS - 1 : 1;
                int next = (active + step) % CONVERSATIONS;
                while (!room_open(next)) next = (next + step) % CONVERSATIONS;
                raise_pane(next, 1);
            }
            break;
        case SDLK_PLUS:
        case SDLK_EQUALS:
        case SDLK_KP_PLUS:
        case SDLK_MINUS:
        case SDLK_KP_MINUS:
            if (event->key.keysym.mod & KMOD_CTRL) {
                int id = stack[WINDOWS - 1];
                int step = event->key.keysym.sym == SDLK_MINUS || event->key.keysym.sym == SDLK_KP_MINUS ? -1 : 1;
                if (composer_focus && panes[active].visible) {
                    rooms[active].font_width = SDL_clamp(chat_font_width(active) + step, MIN_ZOOM_WIDTH, MAX_ZOOM_WIDTH);
                    scroll_to(active, (Sint64)rooms[active].scroll);
                    if (active != STATUS && !rooms[active].private_chat) scroll_members(active, 0);
                } else if (id == CHANNELS && panes[id].visible) {
                    list_font = SDL_clamp(list_font + step, MIN_ZOOM_WIDTH, MAX_ZOOM_WIDTH);
                    scroll_list(0);
                } else if (id == HELP && panes[id].visible) {
                    help_font = SDL_clamp(help_font + step, MIN_ZOOM_WIDTH, MAX_ZOOM_WIDTH);
                    scroll_help(0);
                } else break;
                zoom_shortcut = step < 0 ? '-' : '+';
            }
            break;
        case SDLK_LEFT:
        case SDLK_RIGHT:
        case SDLK_HOME:
        case SDLK_END:
            selected_chat = -1;
            move_input(focused_input(), event->key.keysym.sym, (event->key.keysym.mod & KMOD_SHIFT) != 0);
            break;
        case SDLK_BACKSPACE:
        case SDLK_DELETE:
            selected_chat = -1;
            delete_input(focused_input(), event->key.keysym.sym);
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (event->key.repeat) break;
            if (event->key.keysym.mod & KMOD_ALT) {
                if (!display_toggle_fullscreen(window)) SDL_Log("%s", SDL_GetError());
            } else if (stack[WINDOWS - 1] == SERVERS && panes[SERVERS].visible) {
                connection_action();
            } else if (stack[WINDOWS - 1] == CHANNELS && panes[CHANNELS].visible) {
                request_join(selected_channel());
            } else if (composer_focus) submit(active);
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return 1;
}

/* Consume consecutive motion samples together, before the next button or key event. */
static int handle_event_batch(SDL_Window *window, SDL_Event event, int *device_reset)
{
    SDL_Event motion = {0};
    Uint32 until = SDL_GetTicks() + 4;
    for (int i = 0; ; i++) {
        if (event.type == SDL_MOUSEMOTION) {
            motion = event;
        } else {
            if (motion.type) {
                handle_event(window, &motion);
                motion.type = 0;
            }
            if (!handle_event(window, &event)) return 0;
            if (event.type == SDL_RENDER_DEVICE_RESET) *device_reset = 1;
        }
        if (i == 511 || SDL_TICKS_PASSED(SDL_GetTicks(), until) || !SDL_PollEvent(&event)) break;
    }
    if (motion.type) handle_event(window, &motion);
    return 1;
}

static SDL_Texture *create_texture(SDL_Renderer *renderer)
{
    SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                            SDL_TEXTUREACCESS_STREAMING, W, H);
    if (texture && !display_configure(renderer, texture)) {
        SDL_DestroyTexture(texture);
        return NULL;
    }
    return texture;
}

static int change_resolution(SDL_Window *window, SDL_Renderer *renderer, SDL_Texture **texture, int preset)
{
    int old_w = W, old_h = H;
    W = resolutions[preset].x;
    H = resolutions[preset].y;
    SDL_Texture *next = create_texture(renderer);
    if (!next) {
        W = old_w;
        H = old_h;
        display_configure(renderer, *texture);
        return 0;
    }
    SDL_DestroyTexture(*texture);
    *texture = next;
    display_preset = preset;
    member_menu_nick[0] = '\0';
    copy_menu = input_menu = 0;
    end_gesture();
    pressed_id = -1;
    for (int id = 0; id < WINDOWS; id++) {
        Pane *pane = &panes[id];
        SDL_Rect *r = pane->maximized ? &pane->restore : &pane->rect;
        r->w = SDL_min(r->w, W);
        r->h = SDL_min(r->h, DOCK_Y);
        r->x = SDL_clamp(r->x, 0, W - r->w);
        r->y = SDL_clamp(r->y, 0, DOCK_Y - r->h);
        if (pane->maximized) pane->rect = (SDL_Rect){2, 2, W - 4, DOCK_Y - 4};
        if (id == CLOCK && r->x == old_w - r->w - 18) r->x = W - r->w - 18;
    }
    if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP))
        SDL_SetWindowSize(window, W, H);
    return 1;
}

static void draw_pointer(SDL_Renderer *renderer)
{
    if (!pointer_window) return;
    int x, y;
    float logical_x, logical_y;
    SDL_GetMouseState(&x, &y);
    SDL_RenderWindowToLogical(renderer, x, y, &logical_x, &logical_y);
    int inside = SDL_GetMouseFocus() == pointer_window &&
                 logical_x >= 0 && logical_y >= 0 && logical_x < W && logical_y < H;
    int visibility = inside ? SDL_DISABLE : SDL_ENABLE;
    if (system_cursor != visibility && SDL_ShowCursor(visibility) >= 0)
        system_cursor = visibility;
    if (inside) {
        int moving = quit_dragging || (gesture.id >= 0 && gesture.mode == MOVE_WINDOW);
        icon(indexed, W, H, (int)logical_x - (moving ? 2 : 1), (int)logical_y - 1, moving ? 2 : 1);
    }
}

static int present(SDL_Renderer *renderer, SDL_Texture *texture)
{
    poll_connection();
    draw();
    draw_pointer(renderer);
    for (size_t i = 0; i < (size_t)W * H; i++) frame[i] = palette[indexed[i]];
    if (SDL_UpdateTexture(texture, NULL, frame, W * sizeof frame[0]) ||
        SDL_RenderClear(renderer) || SDL_RenderCopy(renderer, texture, NULL, NULL))
        return 0;
    SDL_RenderPresent(renderer);
    return 1;
}

static void smoke_mouse(SDL_Window *window, Uint32 type, int x, int y)
{
    SDL_Event event = {.button = {.type = type, .button = SDL_BUTTON_LEFT, .x = x, .y = y}};
    if (type == SDL_MOUSEMOTION)
        event = (SDL_Event){.motion = {.type = type, .x = x, .y = y}};
    handle_event(window, &event);
}

static void smoke_click(SDL_Window *window, SDL_Rect r)
{
    smoke_mouse(window, SDL_MOUSEBUTTONDOWN, r.x + 3, r.y + 3);
    smoke_mouse(window, SDL_MOUSEBUTTONUP, r.x + 3, r.y + 3);
}

static void smoke_drag(SDL_Window *window, int x, int y, int dx, int dy)
{
    smoke_mouse(window, SDL_MOUSEBUTTONDOWN, x, y);
    smoke_mouse(window, SDL_MOUSEMOTION, x + dx, y + dy);
    smoke_mouse(window, SDL_MOUSEBUTTONUP, x + dx, y + dy);
}

static int smoke_test(SDL_Window *window, SDL_Renderer *renderer, SDL_Texture **texture)
{
    if (!panes[MENU].visible) return 0;
    SDL_Rect menu_rect = panes[MENU].rect;
    smoke_click(window, (SDL_Rect){menu_rect.x + 8, menu_rect.y + 31 + MENU_OPTIONS * 26, menu_rect.w - 16, 22});
    SDL_Rect options = panes[OPTIONS].rect;
    SDL_Rect clock_toggle = {options.x + 8, options.y + 31 + 2 * 26, options.w - 16, 22};
    smoke_click(window, clock_toggle);
    if (panes[CLOCK].visible) return 0;
    smoke_click(window, clock_toggle);
    if (!panes[CLOCK].visible) return 0;
    panes[CLOCK].animating = 0;
    SDL_Rect clock_rect = panes[CLOCK].rect;
    SDL_Event double_click = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_LEFT, .clicks = 2,
                                          .x = clock_rect.x + 12, .y = clock_rect.y + 9}};
    for (int i = 1; i <= CLOCK_THEMES; i++) {
        handle_event(window, &double_click);
        if (clock_theme != i % CLOCK_THEMES || gesture.id >= 0 || !present(renderer, *texture)) return 0;
        int expected = clock_theme ? CLOCK_PALETTE + (clock_theme - 1) * GRADIENT_SHADES : c_b_low;
        if (indexed[(clock_rect.y + 4) * W + clock_rect.x + 4] != expected) return 0;
    }
    handle_event(window, &double_click);
    smoke_click(window, (SDL_Rect){menu_rect.x + 8, menu_rect.y + 31 + MENU_RESET * 26, menu_rect.w - 16, 22});
    if (clock_theme || !panes[CLOCK].visible) return 0;

    SDL_Rect original = panes[STATUS].rect;
    SDL_Event down = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_LEFT,
                                  .x = original.x + 46, .y = original.y + 8}};
    if (!handle_event(window, &down) || gesture.id != STATUS) return 0;
    SDL_FlushEvent(SDL_MOUSEMOTION);
    SDL_Event motion = {.motion = {.type = SDL_MOUSEMOTION, .x = down.button.x - 1, .y = down.button.y}};
    for (int i = 2; i <= 24; i++) {
        SDL_Event queued = {.motion = {.type = SDL_MOUSEMOTION, .x = down.button.x - i,
                                        .y = down.button.y + i * 16 / 24}};
        if (SDL_PushEvent(&queued) != 1) return 0;
    }
    int device_reset = 0;
    if (!handle_event_batch(window, motion, &device_reset) || panes[STATUS].rect.x >= original.x) return 0;
    smoke_mouse(window, SDL_MOUSEBUTTONUP, down.button.x - 24, down.button.y + 16);
    SDL_Rect moved = panes[STATUS].rect;
    if (moved.x != original.x - 24 || moved.y != original.y + 16) return 0;
    smoke_drag(window, moved.x + moved.w - 8, moved.y + moved.h - 8, 20, -120);
    SDL_Rect resized = panes[STATUS].rect;
    if (resized.w != moved.w + 20 || resized.h != moved.h - 120) return 0;

    smoke_click(window, control_rect(resized, MAXIMIZE));
    if (!panes[STATUS].maximized || !change_resolution(window, renderer, texture, 3) ||
        W != 1280 || H != 720 || panes[STATUS].rect.w != W - 4 || !present(renderer, *texture)) return 0;
    if (!change_resolution(window, renderer, texture, 0) || W != 800 ||
        !present(renderer, *texture) || !change_resolution(window, renderer, texture, DEFAULT_PRESET)) return 0;
    smoke_click(window, control_rect(panes[STATUS].rect, MAXIMIZE));
    resized.x = SDL_min(resized.x, 800 - resized.w);
    if (!SDL_RectEquals(&panes[STATUS].rect, &resized)) return 0;

    SDL_Event event = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_F2}};
    handle_event(window, &event);
    if (!panes[SERVERS].visible || server_field != SERVER_NICK || *nickname || !present(renderer, *texture)) return 0;
    smoke_click(window, server_action(panes[SERVERS].rect));
    if (session || link_state != FAILED || server_field != SERVER_NICK) return 0;
    SDL_Event input = {.text.type = SDL_TEXTINPUT};
    strcpy(input.text.text, "bad nick");
    handle_event(window, &input);
    if (*nickname || irc_valid_nick("bad\r\nNICK other")) return 0;
    strcpy(input.text.text, "DivTest");
    handle_event(window, &input);
    event.key.keysym.sym = SDLK_HOME;
    handle_event(window, &event);
    event.key.keysym.sym = SDLK_RIGHT;
    handle_event(window, &event);
    strcpy(input.text.text, "x");
    handle_event(window, &input);
    if (strcmp(nickname, "DxivTest")) return 0;
    event.key.keysym.sym = SDLK_BACKSPACE;
    handle_event(window, &event);
    if (strcmp(nickname, "DivTest")) return 0;

    SDL_Rect directory = panes[SERVERS].rect;
    smoke_click(window, network_row(directory, CUSTOM_NETWORK));
    if (selected_network != CUSTOM_NETWORK || server_field != SERVER_HOST) return 0;
    strcpy(input.text.text, "irc.example.net");
    handle_event(window, &input);
    if (strcmp(custom_host, "irc.example.net") || !valid_host(custom_host) || !valid_host("::1") ||
        valid_host("ircs://invalid") || valid_host("bad-.example")) return 0;
    event.key.keysym.sym = SDLK_TAB;
    handle_event(window, &event);
    if (server_field != SERVER_PORT) return 0;
    event.key.keysym.sym = SDLK_a;
    event.key.keysym.mod = KMOD_CTRL;
    handle_event(window, &event);
    strcpy(input.text.text, "65536");
    handle_event(window, &input);
    smoke_click(window, server_action(directory));
    if (session || server_field != SERVER_PORT || link_state != FAILED ||
        parse_port(custom_port) || parse_port("65535") != 65535) return 0;
    event.key.keysym.mod = 0;

    event.key.keysym.sym = SDLK_F4;
    handle_event(window, &event);
    if (!panes[CHANNELS].visible || !editing_channel) return 0;
    IrcEvent row = {.kind = IRC_LIST_ENTRY, .users = 23, .text = "Test topic", .channel = "#first"};
    list_entry(&row);
    strcpy(row.channel, "#other");
    row.users = 91;
    list_entry(&row);
    SDL_Rect header = {panes[CHANNELS].rect.x + 212, panes[CHANNELS].rect.y + 70, 60, 22};
    smoke_click(window, header);
    if (listed[matches[0]].users != 91) return 0;
    smoke_click(window, header);
    if (listed[matches[0]].users != 23) return 0;
    smoke_click(window, filter_field(panes[CHANNELS].rect));
    strcpy(input.text.text, "fr");
    handle_event(window, &input);
    event.key.keysym.sym = SDLK_LEFT;
    handle_event(window, &event);
    strcpy(input.text.text, "i");
    handle_event(window, &input);
    if (strcmp(channel_filter, "fir")) return 0;
    if (listed_count != 2 || match_count != 1 || strcmp(listed[matches[0]].name, "#first")) return 0;
    SDL_Rect r = panes[CHANNELS].rect;
    smoke_click(window, (SDL_Rect){r.x + 19, r.y + LIST_TOP, 40, LIST_ROW_HEIGHT});
    if (strcmp(selected_channel(), "#first") || !present(renderer, *texture)) return 0;

    SDL_Event utility_zoom = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_PLUS, .keysym.mod = KMOD_CTRL}};
    for (int step = 0; step < MAX_ZOOM_WIDTH; step++) handle_event(window, &utility_zoom);
    if (list_font != MAX_ZOOM_WIDTH || !present(renderer, *texture)) return 0;
    smoke_click(window, (SDL_Rect){r.x + 19, r.y + LIST_TOP, 40, list_row_height()});
    if (strcmp(selected_channel(), "#first")) return 0;
    raise_pane(MENU, 0);
    smoke_click(window, (SDL_Rect){menu_rect.x + 8, menu_rect.y + 31 + MENU_HELP * 26, menu_rect.w - 16, 22});
    if (!panes[HELP].visible || stack[WINDOWS - 1] != HELP) return 0;
    for (int step = 0; step < MAX_ZOOM_WIDTH; step++) handle_event(window, &utility_zoom);
    SDL_Rect help = panes[HELP].rect, thumb = help_thumb(help), track = help_track(help);
    int travel = track.h - 4 - thumb.h;
    if (help_font != MAX_ZOOM_WIDTH || travel <= 0) return 0;
    smoke_drag(window, thumb.x + 2, thumb.y + 2, 0, travel);
    if (help_first != help_limit(help) || gesture.id >= 0 || !present(renderer, *texture)) return 0;
    thumb = help_thumb(help);
    smoke_drag(window, thumb.x + 2, thumb.y + 2, 0, -travel);
    if (help_first || gesture.id >= 0) return 0;

    IrcEvent join = {.kind = IRC_JOIN, .channel = "#first"};
    channel_event(&join);
    int id = find_room("#FIRST");
    if (id < FIRST_CHANNEL || !panes[id].visible || active != id || !present(renderer, *texture)) return 0;
    strcpy(input.text.text, "aéz");
    handle_event(window, &input);
    event.key.keysym.sym = SDLK_LEFT;
    handle_event(window, &event);
    event.key.keysym.sym = SDLK_LEFT;
    handle_event(window, &event);
    if (draft_positions[id].caret != 1) return 0;
    event.key.keysym.sym = SDLK_DELETE;
    handle_event(window, &event);
    strcpy(input.text.text, "ñ");
    handle_event(window, &input);
    if (strcmp(drafts[id], "añz") || draft_positions[id].caret != 3) return 0;
    if (!strcmp(SDL_GetCurrentVideoDriver(), "dummy")) {
        SDL_Event edit = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_LEFT, .keysym.mod = KMOD_SHIFT}};
        handle_event(window, &edit);
        edit.key.keysym.sym = SDLK_c;
        edit.key.keysym.mod = KMOD_CTRL;
        handle_event(window, &edit);
        char *copied = SDL_GetClipboardText();
        int correct = copied && !strcmp(copied, "ñ");
        SDL_free(copied);
        if (!correct || strcmp(drafts[id], "añz")) return 0;
        edit.key.keysym.sym = SDLK_x;
        handle_event(window, &edit);
        if (strcmp(drafts[id], "az")) return 0;
        edit.key.keysym.sym = SDLK_v;
        handle_event(window, &edit);
        if (strcmp(drafts[id], "añz")) return 0;
        edit.key.keysym.sym = SDLK_a;
        handle_event(window, &edit);
        if (SDL_SetClipboardText("dos\r\nlinéas")) return 0;
        edit.key.keysym.sym = SDLK_v;
        handle_event(window, &edit);
        if (strcmp(drafts[id], "dos linéas")) return 0;
    }
    SDL_Event zoom = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_EQUALS, .keysym.mod = KMOD_CTRL}};
    for (int step = 0; step < MAX_ZOOM_WIDTH; step++) handle_event(window, &zoom);
    if (chat_font_width(id) != MAX_ZOOM_WIDTH || chat_font_width(STATUS) != FONT_WIDTH ||
        !present(renderer, *texture)) return 0;
    strcpy(input.text.text, "=");
    size_t draft_length = strlen(drafts[id]);
    handle_event(window, &input);
    if (strlen(drafts[id]) != draft_length) return 0;
    zoom.key.keysym.sym = SDLK_KP_MINUS;
    for (int step = 0; step < MAX_ZOOM_WIDTH; step++) handle_event(window, &zoom);
    if (chat_font_width(id) != MIN_ZOOM_WIDTH || !present(renderer, *texture)) return 0;
    IrcEvent message = {.kind = IRC_CHANNEL_MESSAGE, .channel = "#first",
                        .actor = "TestNick", .text = "Hello"};
    channel_event(&message);
    if (rooms[id].unread) return 0;
    open_console();
    channel_event(&message);
    if (!rooms[id].unread) return 0;
    IrcEvent pm = {.kind = IRC_PRIVATE_MESSAGE, .actor = "Visitor", .text = "Hello"};
    private_event(&pm);
    int pm_id = find_room("Visitor");
    if (pm_id < FIRST_CHANNEL || !rooms[pm_id].unread || active != STATUS) return 0;
    forget_room(pm_id);
    raise_pane(id, 0);
    if (rooms[id].unread) return 0;
    if (!strcmp(SDL_GetCurrentVideoDriver(), "dummy")) {
        SDL_Rect field = composer(panes[id].rect);
        SDL_Event edit_menu = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_RIGHT,
                                          .x = field.x + 30, .y = field.y + 8}};
        handle_event(window, &edit_menu);
        if (!input_menu || !present(renderer, *texture)) return 0;
        smoke_click(window, member_action_rect(3));
        size_t count = rooms[id].count;
        if (SDL_SetClipboardText("pasted en español")) return 0;
        handle_event(window, &edit_menu);
        smoke_click(window, member_action_rect(2));
        if (input_menu || strcmp(drafts[id], "pasted en español") || rooms[id].count != count) return 0;
        handle_event(window, &edit_menu);
        smoke_click(window, member_action_rect(3));
        handle_event(window, &edit_menu);
        smoke_click(window, member_action_rect(0));
        char *cut = SDL_GetClipboardText();
        int correct_cut = cut && !strcmp(cut, "pasted en español");
        SDL_free(cut);
        if (!correct_cut || *drafts[id]) return 0;
        strcpy(drafts[id], "aéz");
        draft_positions[id] = (InputPosition){.caret = strlen(drafts[id])};
        SDL_Rect input_box = composer(panes[id].rect);
        int input_x = input_box.x + 24, input_y = input_box.y + 8;
        int cell = chat_font_width(id);
        smoke_drag(window, input_x + cell, input_y, cell, 0);
        size_t selection_start, selection_end;
        input_selection(&draft_positions[id], strlen(drafts[id]), &selection_start, &selection_end);
        if (selection_start != 1 || selection_end != 3 || !present(renderer, *texture)) return 0;
        SDL_Event mouse_copy = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_c, .keysym.mod = KMOD_CTRL}};
        handle_event(window, &mouse_copy);
        char *mouse_text = SDL_GetClipboardText();
        int mouse_correct = mouse_text && !strcmp(mouse_text, "é");
        SDL_free(mouse_text);
        if (!mouse_correct) return 0;
        smoke_mouse(window, SDL_MOUSEBUTTONDOWN, input_x + 2 * cell, input_y);
        smoke_mouse(window, SDL_MOUSEBUTTONUP, input_x + 2 * cell, input_y);
        input_selection(&draft_positions[id], strlen(drafts[id]), &selection_start, &selection_end);
        if (selection_start != 3 || selection_end != 3) return 0;
        SDL_Event double_text = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_LEFT,
                                            .clicks = 2, .x = input_x + cell, .y = input_y}};
        handle_event(window, &double_text);
        smoke_mouse(window, SDL_MOUSEBUTTONUP, input_x + cell, input_y);
        input_selection(&draft_positions[id], strlen(drafts[id]), &selection_start, &selection_end);
        if (selection_start || selection_end != strlen(drafts[id]) || gesture.id >= 0) return 0;

        append_line(id, "aéz");
        append_line(id, "second");
        SDL_Rect chat = panes[id].rect, track = track_rect(id, chat);
        size_t rows = transcript(&rooms[id], chat_columns(id, chat), NULL);
        int start_y = track.y + 5 + ((int)rows - 2) * chat_row_height(id);
        int x = chat.x + 15, font = chat_font_width(id);
        smoke_drag(window, x + font, start_y, 2 * font, chat_row_height(id));
        if (selected_chat != id || !chat_selected()) return 0;
        SDL_Event copy = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_c, .keysym.mod = KMOD_CTRL}};
        handle_event(window, &copy);
        char *value = SDL_GetClipboardText();
        int correct = value && !strcmp(value, "éz\nsec");
        SDL_free(value);
        if (!correct) return 0;
        SDL_Event context = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_RIGHT,
                                       .x = x + font, .y = start_y}};
        handle_event(window, &context);
        if (!copy_menu || !present(renderer, *texture) || SDL_SetClipboardText("before")) return 0;
        smoke_click(window, member_action_rect(0));
        value = SDL_GetClipboardText();
        correct = value && !strcmp(value, "éz\nsec");
        SDL_free(value);
        if (!correct || copy_menu) return 0;
    }
    add_member(&rooms[id], "TestNick", '@');
    SDL_Rect panel = member_panel(panes[id].rect);
    smoke_click(window, (SDL_Rect){panel.x + 22, panel.y + 21, 40, ROW_HEIGHT});
    if (strcmp(rooms[id].selected_member, "TestNick") || *member_menu_nick) return 0;
    IrcEvent roster = {.kind = IRC_MEMBER_RENAMED, .actor = "TestNick", .text = "Renamed"};
    roster_event(&roster);
    if (strcmp(rooms[id].selected_member, "Renamed")) return 0;
    SDL_Event right = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_RIGHT,
                                   .x = panel.x + 23, .y = panel.y + 24}};
    handle_event(window, &right);
    if (strcmp(member_menu_nick, "Renamed") || !present(renderer, *texture)) return 0;
    smoke_click(window, member_action_rect(MEMBER_WHOIS));
    size_t last = (rooms[STATUS].next + rooms[STATUS].capacity - 1) % rooms[STATUS].capacity;
    if (*member_menu_nick || active != STATUS ||
        strcmp(rooms[STATUS].lines[last], "* WHOIS could not be sent.")) return 0;
    roster = (IrcEvent){.kind = IRC_MEMBER_LEFT, .actor = "Renamed"};
    roster_event(&roster);
    if (*rooms[id].selected_member) return 0;
    join.kind = IRC_PART;
    channel_event(&join);
    if (room_open(id) || active != STATUS) return 0;

    SDL_Event history_key = {.key = {.type = SDL_KEYDOWN, .keysym.sym = SDLK_RETURN}};
    strcpy(drafts[STATUS], "/help");
    handle_event(window, &history_key);
    strcpy(drafts[STATUS], "/nick");
    handle_event(window, &history_key);
    strcpy(drafts[STATUS], "/whois draft");
    draft_positions[STATUS] = (InputPosition){.caret = 4};
    size_t console_count = rooms[STATUS].count;
    history_key.key.keysym.sym = SDLK_UP;
    handle_event(window, &history_key);
    if (strcmp(drafts[STATUS], "/nick")) return 0;
    handle_event(window, &history_key);
    handle_event(window, &history_key);
    if (strcmp(drafts[STATUS], "/help")) return 0;
    history_key.key.keysym.sym = SDLK_DOWN;
    handle_event(window, &history_key);
    if (strcmp(drafts[STATUS], "/nick")) return 0;
    handle_event(window, &history_key);
    if (strcmp(drafts[STATUS], "/whois draft") || draft_positions[STATUS].caret != 4 ||
        rooms[STATUS].count != console_count) return 0;

    raise_pane(MENU, 0);
    SDL_Rect menu = panes[MENU].rect;
    smoke_click(window, (SDL_Rect){menu.x + 8, menu.y + 31 + MENU_OPTIONS * 26, menu.w - 16, 22});
    options = panes[OPTIONS].rect;
    SDL_Rect sound = {options.x + 8, options.y + 31, options.w - 16, 22};
    if (!sounds_enabled) return 0;
    smoke_click(window, sound);
    if (sounds_enabled) return 0;
    smoke_click(window, sound);
    if (!sounds_enabled) return 0;
    SDL_Rect timestamps = {options.x + 8, options.y + 57, options.w - 16, 22};
    append_record(STATUS, "<test> hello", 1);
    size_t last_message = rooms[STATUS].count - 1;
    if (chat_length(&rooms[STATUS], last_message) != strlen("<test> hello [00:00]")) return 0;
    smoke_click(window, timestamps);
    if (timestamps_enabled || chat_length(&rooms[STATUS], last_message) != strlen("<test> hello")) return 0;
    smoke_click(window, timestamps);
    if (!timestamps_enabled || chat_length(&rooms[STATUS], last_message) != strlen("<test> hello [00:00]")) return 0;
    smoke_click(window, (SDL_Rect){menu.x + 8, menu.y + 31 + MENU_EXIT * 26, menu.w - 16, 22});
    if (!quit_dialog || quit_focus != QUIT_NO) return 0;
    event.key.keysym.sym = SDLK_ESCAPE;
    handle_event(window, &event);
    if (quit_dialog) return 0;

    event.key.keysym.sym = SDLK_ESCAPE;
    if (!handle_event(window, &event) || !quit_dialog || quit_focus != QUIT_NO ||
        !present(renderer, *texture)) return 0;
    SDL_Rect initial_quit = quit_window;
    smoke_drag(window, initial_quit.x + 30, initial_quit.y + 10, 70, 35);
    if (quit_dragging || quit_window.x != initial_quit.x + 70 ||
        quit_window.y != initial_quit.y + 35) return 0;
    event.key.keysym.sym = SDLK_TAB;
    if (!handle_event(window, &event) || quit_focus != QUIT_YES) return 0;
    event.key.keysym.mod = KMOD_SHIFT;
    if (!handle_event(window, &event) || quit_focus != QUIT_NO) return 0;
    event.key.keysym.sym = SDLK_RETURN;
    if (!handle_event(window, &event) || quit_dialog) return 0;

    event.key.keysym.sym = SDLK_ESCAPE;
    if (!handle_event(window, &event) || !quit_dialog) return 0;
    smoke_click(window, quit_button(QUIT_NO));
    if (quit_dialog || !handle_event(window, &event) || !quit_dialog) return 0;
    event.key.keysym.sym = SDLK_TAB;
    if (!handle_event(window, &event) || quit_focus != QUIT_YES) return 0;
    event.key.keysym.sym = SDLK_RETURN;
    return !handle_event(window, &event);
}

int main(int argc, char **argv)
{
    int smoke = argc == 2 && !strcmp(argv[1], "--smoke-test");
    if (argc != 1 && !smoke) {
        fprintf(stderr, "Usage: %s [--smoke-test]\n", argv[0]);
        return 2;
    }
    if (SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
        return 1;
    }

    int result = 1;
    const char *error = NULL;
    SDL_Renderer *renderer = NULL;
    SDL_Texture *texture = NULL;
    int previous_cursor = -1;
    SDL_Window *window = SDL_CreateWindow("DivIRC", SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED, W, H, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) goto done;
    SDL_SetWindowMinimumSize(window, 640, 400);
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) goto done;
    texture = create_texture(renderer);
    if (!texture) goto done;
    if (!graphics_init()) {
        error = "Unable to load the DivSeed bitmap fonts from assets beside the executable";
        goto done;
    }
    graphics_palette(palette);
    reset_layout();

    if (smoke) {
        if (!smoke_test(window, renderer, &texture)) {
            error = "Desktop smoke test failed";
            goto done;
        }
    } else {
        load_custom_server();
        pointer_window = window;
        load_sound_settings();
        if (sounds_enabled && !alert_open()) SDL_Log("Sound alerts unavailable: %s", SDL_GetError());
        previous_cursor = system_cursor = SDL_ShowCursor(SDL_QUERY);
        SDL_RendererInfo renderer_info = {0};
        SDL_GetRendererInfo(renderer, &renderer_info);
        int synchronized = (renderer_info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
        SDL_StartTextInput();
        if (!present(renderer, texture)) goto done;
        Uint32 last_frame = SDL_GetTicks();
        SDL_Event event;
        for (;;) {
            int device_reset = 0;
            if (SDL_WaitEventTimeout(&event, 33)) {
                if (!synchronized) {
                    Uint32 elapsed = SDL_GetTicks() - last_frame;
                    if (elapsed < 16) SDL_Delay(16 - elapsed);
                }
                if (!handle_event_batch(window, event, &device_reset)) break;
            }
            if (requested_preset >= 0) {
                if (requested_preset != display_preset &&
                    !change_resolution(window, renderer, &texture, requested_preset))
                    status_line("* Could not change desktop resolution.");
                requested_preset = -1;
            }
            if (device_reset) {
                SDL_DestroyTexture(texture);
                texture = create_texture(renderer);
                if (!texture) goto done;
            }
            if (!present(renderer, texture)) goto done;
            last_frame = SDL_GetTicks();
        }
    }
    result = 0;

done:
    irc_free(session);
    SDL_free(listed);
    for (int id = FIRST_CHANNEL; id < CONVERSATIONS; id++) SDL_free(rooms[id].members);
    if (result) fprintf(stderr, "DivIRC: %s\n", error ? error : SDL_GetError());
    SDL_StopTextInput();
    if (previous_cursor >= 0 && previous_cursor != system_cursor) SDL_ShowCursor(previous_cursor);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    alert_close();
    SDL_Quit();
    return result;
}
