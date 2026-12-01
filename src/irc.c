#include "irc.h"

#include <gio/gio.h>
#include <string.h>

enum { WIRE_LIMIT = 8192, EVENT_LIMIT = 4096, SEND_LIMIT = 16, REGISTER_SECONDS = 65 };

struct IrcSession {
    char *host;
    guint16 port;
    char nick[IRC_EVENT_TEXT];
    GCancellable *cancel;
    GAsyncQueue *events, *outgoing;
    unsigned skipped_lines;
    GThread *thread;
    gint64 deadline;
    gboolean registered, stopping, timed_out;
};

static unsigned char name_fold(unsigned char c)
{
    if (c >= '[' && c <= '^') return c + 32;
    return g_ascii_tolower(c);
}

int irc_name_compare(const char *a, const char *b)
{
    while (*a && name_fold(*a) == name_fold(*b)) {
        a++;
        b++;
    }
    return name_fold(*a) - name_fold(*b);
}

int irc_name_equal(const char *a, const char *b)
{
    return irc_name_compare(a, b) == 0;
}

int irc_valid_channel(const char *name)
{
    if (!*name || !strchr("#&+!", *name) || !name[1] ||
        strlen(name) > IRC_CHANNEL_MAX || !g_utf8_validate(name, -1, NULL)) return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p <= 32 || *p == 127 || *p == ',' || *p == ':') return 0;
    return 1;
}

int irc_valid_nick(const char *nick)
{
    size_t size = strlen(nick);
    if (!size || size > IRC_NICK_MAX) return 0;
    for (size_t i = 0; i < size; i++) {
        char c = nick[i];
        if (!g_ascii_isalpha(c) && !strchr("[]\\`_^{|}", c) &&
            !(i && (g_ascii_isdigit(c) || c == '-'))) return 0;
    }
    return 1;
}

static void emit_event(IrcSession *session, IrcEventKind kind, const char *text,
                       const char *channel, const char *actor, unsigned users)
{
    if ((kind == IRC_LINE || kind == IRC_LIST_ENTRY || kind == IRC_CHANNEL_MESSAGE || kind == IRC_PRIVATE_MESSAGE) && g_async_queue_length(session->events) >= EVENT_LIMIT) {
        session->skipped_lines++;
        return;
    }
    if (session->skipped_lines) {
        IrcEvent *notice = g_new0(IrcEvent, 1);
        notice->kind = IRC_LINE;
        g_snprintf(notice->text, sizeof notice->text, "* Skipped %u lines during a server burst.",
                   session->skipped_lines);
        g_async_queue_push(session->events, notice);
        session->skipped_lines = 0;
    }
    IrcEvent *event = g_new0(IrcEvent, 1);
    event->kind = kind;
    if (channel) g_strlcpy(event->channel, channel, sizeof event->channel);
    if (actor) g_strlcpy(event->actor, actor, sizeof event->actor);
    event->users = users;
    char *valid = g_utf8_make_valid(text, -1);
    size_t size = MIN(strlen(valid), sizeof event->text - 1);
    while (((unsigned char)valid[size] & 0xc0) == 0x80) size--;
    for (size_t i = 0; i < size; i++)
        event->text[i] = (unsigned char)valid[i] < 32 ? ' ' : valid[i];
    g_free(valid);
    g_async_queue_push(session->events, event);
}

static void emit(IrcSession *session, IrcEventKind kind, const char *text)
{
    emit_event(session, kind, text, NULL, NULL, 0);
}

static void copy_word(char *out, size_t capacity, const char *word, const char *separators)
{
    size_t size = strcspn(word, separators);
    if (size >= capacity) size = 0;
    memcpy(out, word, size);
    out[size] = '\0';
}

static const char *after_word(const char *word)
{
    while (*word && *word != ' ') word++;
    while (*word == ' ') word++;
    return word;
}

static gboolean command_is(const char *command, const char *expected)
{
    size_t length = strlen(expected);
    return !g_ascii_strncasecmp(command, expected, length) &&
           (!command[length] || command[length] == ' ');
}

static gboolean send_wire(IrcSession *session, GOutputStream *output, const char *wire, GError **error)
{
    return g_output_stream_write_all(output, wire, strlen(wire), NULL, session->cancel, error);
}

static gboolean handle_line(IrcSession *session, GOutputStream *output,
                            char *line, gboolean *online, GError **error)
{
    const char *command = line;
    if (*command == '@') command = after_word(command);
    const char *prefix = NULL;
    if (*command == ':') {
        prefix = command + 1;
        command = after_word(command);
    }
    if (!*command) return TRUE;
    const char *params = after_word(command);
    if (command_is(command, "PING")) {
        char pong[513];
        if (!*params || strlen(params) > 505) return TRUE;
        g_snprintf(pong, sizeof pong, "PONG %s\r\n", params);
        return send_wire(session, output, pong, error);
    }
    if (!*online && command_is(command, "001")) {
        *online = TRUE;
        size_t length = strcspn(params, " ");
        if (length && length < sizeof session->nick) {
            memcpy(session->nick, params, length);
            session->nick[length] = '\0';
        }
        emit(session, IRC_ONLINE, session->nick);
    }
    if (*online && prefix && command_is(command, "NICK")) {
        char old[IRC_MEMBER_BYTES], next[IRC_MEMBER_BYTES];
        copy_word(old, sizeof old, prefix, "!@ ");
        copy_word(next, sizeof next, params + (*params == ':'), " ");
        if (*old && *next) {
            emit_event(session, IRC_MEMBER_RENAMED, next, NULL, old, 0);
            if (irc_name_equal(old, session->nick)) {
                g_strlcpy(session->nick, next, sizeof session->nick);
                emit(session, IRC_NICK, session->nick);
            }
        }
        return TRUE;
    }
    if (command_is(command, "ERROR") ||
        (!*online && (command_is(command, "431") || command_is(command, "432") ||
                      command_is(command, "433") || command_is(command, "436") ||
                      command_is(command, "464") || command_is(command, "465")))) {
        const char *message = strstr(params, " :");
        if (message) message += 2;
        else message = *params == ':' ? params + 1 : params;
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                    *message ? message : "IRC server rejected the session");
        return FALSE;
    }
    const char *body = strstr(params, " :");
    char channel[IRC_CHANNEL_MAX + 1], actor[IRC_MEMBER_BYTES] = "";
    if (prefix) copy_word(actor, sizeof actor, prefix, "!@ ");
    copy_word(channel, sizeof channel, params + (*params == ':'), " ");
    if (command_is(command, "321") || command_is(command, "323")) {
        emit(session, command_is(command, "321") ? IRC_LIST_START : IRC_LIST_END, "");
    } else if (command_is(command, "322")) {
        const char *name = after_word(params);
        const char *users = after_word(name);
        const char *topic = after_word(users);
        copy_word(channel, sizeof channel, name, " ");
        if (irc_valid_channel(channel))
            emit_event(session, IRC_LIST_ENTRY, topic + (*topic == ':'), channel, NULL,
                       (unsigned)MIN(g_ascii_strtoull(users, NULL, 10), G_MAXUINT));
    } else if (command_is(command, "353") && body) {
        copy_word(channel, sizeof channel, after_word(after_word(params)), " ");
        if (irc_valid_channel(channel)) {
            for (const char *name = body + 2; *name; name = after_word(name)) {
                size_t marks = strspn(name, "~&@%+");
                char nick[IRC_MEMBER_BYTES];
                copy_word(nick, sizeof nick, name + marks, "!@ ");
                char role[2] = {marks ? *name : '\0', '\0'};
                if (*nick && g_utf8_validate(nick, -1, NULL))
                    emit_event(session, IRC_MEMBER, role, channel, nick, 0);
            }
        }
    } else if (command_is(command, "366")) {
        copy_word(channel, sizeof channel, after_word(params), " ");
        if (irc_valid_channel(channel)) emit_event(session, IRC_NAMES_END, "", channel, NULL, 0);
    } else if (command_is(command, "JOIN") && irc_valid_channel(channel) && *actor) {
        if (irc_name_equal(actor, session->nick))
            emit_event(session, IRC_JOIN, "", channel, actor, 0);
        else
            emit_event(session, IRC_MEMBER, "", channel, actor, 0);
    } else if (irc_valid_channel(channel) && command_is(command, "PART")) {
        if (irc_name_equal(actor, session->nick))
            emit_event(session, IRC_PART, "You left the channel.", channel, NULL, 0);
        else
            emit_event(session, IRC_MEMBER_LEFT, "", channel, actor, 0);
    } else if (command_is(command, "QUIT") && *actor) {
        emit_event(session, IRC_MEMBER_LEFT, "", NULL, actor, 0);
    } else if (irc_valid_channel(channel) && command_is(command, "KICK")) {
        char target[IRC_MEMBER_BYTES];
        copy_word(target, sizeof target, after_word(params), " ");
        if (irc_name_equal(target, session->nick))
            emit_event(session, IRC_PART, "You were removed from the channel.", channel, NULL, 0);
        else
            emit_event(session, IRC_MEMBER_LEFT, "", channel, target, 0);
    } else if (irc_valid_channel(channel) && command_is(command, "PRIVMSG") && body) {
        emit_event(session, IRC_CHANNEL_MESSAGE, body + 2, channel, actor, 0);
    } else if (*actor && irc_name_equal(channel, session->nick) && command_is(command, "PRIVMSG") && body) {
        emit_event(session, IRC_PRIVATE_MESSAGE, body + 2, NULL, actor, 0);
    } else if (command_is(command, "401") || command_is(command, "716")) {
        char target[IRC_MEMBER_BYTES];
        copy_word(target, sizeof target, after_word(params), " ");
        emit_event(session, IRC_PRIVATE_ERROR, body ? body + 2 : "Message was not delivered.",
                   NULL, target, 0);
    } else if (irc_valid_channel(channel) && command_is(command, "TOPIC")) {
        emit_event(session, IRC_TOPIC, body ? body + 2 : "", channel, NULL, 0);
    } else if (command_is(command, "332") || command_is(command, "331")) {
        copy_word(channel, sizeof channel, after_word(params), " ");
        if (irc_valid_channel(channel))
            emit_event(session, IRC_TOPIC, command_is(command, "332") && body ? body + 2 : "",
                       channel, NULL, 0);
    } else if (command_is(command, "403") || command_is(command, "405") ||
               command_is(command, "471") || command_is(command, "473") ||
               command_is(command, "474") || command_is(command, "475") ||
               command_is(command, "476") || command_is(command, "477") ||
               command_is(command, "489")) {
        copy_word(channel, sizeof channel, after_word(params), " ");
        emit_event(session, IRC_JOIN_ERROR, body ? body + 2 : "Server rejected the join.", channel, NULL, 0);
    } else if (command_is(command, "311") && body) {
        const char *nick = after_word(params);
        const char *user = after_word(nick);
        const char *host = after_word(user);
        char whois[IRC_EVENT_TEXT];
        g_snprintf(whois, sizeof whois, "%.*s (%.*s@%.*s) - %s",
                   (int)strcspn(nick, " "), nick, (int)strcspn(user, " "), user,
                   (int)strcspn(host, " "), host, body + 2);
        emit(session, IRC_LINE, whois);
    } else if (command_is(command, "312") && body) {
        const char *server = after_word(after_word(params));
        char whois[IRC_EVENT_TEXT];
        g_snprintf(whois, sizeof whois, "Server: %.*s - %s",
                   (int)strcspn(server, " "), server, body + 2);
        emit(session, IRC_LINE, whois);
    } else if (command_is(command, "319") && body) {
        char whois[IRC_EVENT_TEXT];
        g_snprintf(whois, sizeof whois, "Channels: %s", body + 2);
        emit(session, IRC_LINE, whois);
    } else if (body && (command_is(command, "NOTICE") ||
                 (g_ascii_isdigit(command[0]) && g_ascii_isdigit(command[1]) &&
                  g_ascii_isdigit(command[2]) && command[3] == ' ')))
        emit(session, IRC_LINE, body + 2);
    else
        emit(session, IRC_LINE, command);
    return TRUE;
}

static gboolean send_pending(IrcSession *session, GOutputStream *output, char *wire, GError **error)
{
    if (!wire) return TRUE;
    gboolean sent = send_wire(session, output, wire, error);
    g_free(wire);
    return sent;
}

static void run_session(IrcSession *session, GSocketConnection *connection, GError **error)
{
    GIOStream *stream = G_IO_STREAM(connection);
    GInputStream *input = g_io_stream_get_input_stream(stream);
    if (!G_IS_POLLABLE_INPUT_STREAM(input) ||
        !g_pollable_input_stream_can_poll(G_POLLABLE_INPUT_STREAM(input))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "TLS backend does not support a responsive console");
        return;
    }
    GPollableInputStream *reader = G_POLLABLE_INPUT_STREAM(input);
    GOutputStream *output = g_io_stream_get_output_stream(stream);
    char registration[128];
    g_snprintf(registration, sizeof registration, "NICK %.*s\r\nUSER divirc 0 * :DivIRC\r\n",
               IRC_NICK_MAX, session->nick);
    emit(session, IRC_REGISTERING, "TLS verified; registering with IRC");
    if (!send_wire(session, output, registration, error)) return;

    char chunk[1024], line[WIRE_LIMIT + 1];
    size_t used = 0;
    gboolean online = FALSE;
    while (!g_cancellable_is_cancelled(session->cancel)) {
        char *wire = g_async_queue_try_pop(session->outgoing);
        if (!send_pending(session, output, wire, error)) return;
        gssize size = g_pollable_input_stream_read_nonblocking(
            reader, chunk, sizeof chunk, session->cancel, error);
        if (size < 0 && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
            g_clear_error(error);
            wire = g_async_queue_timeout_pop(session->outgoing, 25 * G_TIME_SPAN_MILLISECOND);
            if (!send_pending(session, output, wire, error)) return;
            continue;
        }
        if (size <= 0) {
            if (!size) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED,
                                          "Server closed the connection");
            return;
        }
        for (gssize i = 0; i < size; i++) {
            if (chunk[i] == '\n') {
                if (used && line[used - 1] == '\r') used--;
                line[used] = '\0';
                if (!handle_line(session, output, line, &online, error)) return;
                used = 0;
            } else {
                if (used == WIRE_LIMIT || !chunk[i] || (used && line[used - 1] == '\r')) {
                    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                        "Server sent an invalid IRC line");
                    return;
                }
                line[used++] = chunk[i];
            }
        }
    }
}

static gpointer worker(gpointer data)
{
    IrcSession *session = data;
    GError *error = NULL;
    GSocketClient *client = g_socket_client_new();
    g_socket_client_set_timeout(client, 15);
    g_socket_client_set_tls(client, TRUE);
    /* GIO verifies the certificate chain and the hostname using the system trust store. */
    GSocketConnectable *address = g_network_address_new(session->host, session->port);
    GSocketConnection *connection = g_socket_client_connect(client, address, session->cancel, &error);
    g_object_unref(address);
    if (connection) {
        run_session(session, connection, &error);
        g_object_unref(connection);
    }
    if (error && !g_cancellable_is_cancelled(session->cancel))
        emit(session, IRC_ERROR, error->message);
    g_clear_error(&error);
    g_object_unref(client);
    emit(session, IRC_STOPPED, "");
    return NULL;
}

IrcSession *irc_start(const char *host, uint16_t port, const char *nick)
{
    if (!irc_valid_nick(nick)) return NULL;
    IrcSession *session = g_new0(IrcSession, 1);
    session->host = g_strdup(host);
    session->port = port;
    g_strlcpy(session->nick, nick, sizeof session->nick);
    session->deadline = g_get_monotonic_time() + REGISTER_SECONDS * G_TIME_SPAN_SECOND;
    session->cancel = g_cancellable_new();
    session->events = g_async_queue_new_full(g_free);
    session->outgoing = g_async_queue_new_full(g_free);
    session->thread = g_thread_try_new("divirc-network", worker, session, NULL);
    if (!session->thread) {
        irc_free(session);
        return NULL;
    }
    return session;
}

int irc_send(IrcSession *session, const char *command)
{
    size_t size = strlen(command);
    if (!session || !session->registered || session->stopping || size > 510 || !size ||
        strpbrk(command, "\r\n") || g_async_queue_length(session->outgoing) >= SEND_LIMIT) return 0;
    g_async_queue_push(session->outgoing, g_strconcat(command, "\r\n", NULL));
    return 1;
}

int irc_poll(IrcSession *session, IrcEvent *event)
{
    IrcEvent *pending = g_async_queue_try_pop(session->events);
    if (pending) {
        *event = *pending;
        g_free(pending);
        if (event->kind == IRC_ONLINE) session->registered = TRUE;
        if (event->kind == IRC_STOPPED && session->timed_out)
            g_strlcpy(event->text, "Connection or IRC registration timed out", sizeof event->text);
        return 1;
    }
    if (!session->registered && !session->stopping && g_get_monotonic_time() >= session->deadline) {
        session->timed_out = TRUE;
        irc_cancel(session);
    }
    return 0;
}

void irc_cancel(IrcSession *session)
{
    session->stopping = TRUE;
    g_cancellable_cancel(session->cancel);
}

void irc_free(IrcSession *session)
{
    if (!session) return;
    irc_cancel(session);
    if (session->thread) g_thread_join(session->thread);
    g_async_queue_unref(session->events);
    g_async_queue_unref(session->outgoing);
    g_object_unref(session->cancel);
    g_free(session->host);
    g_free(session);
}
