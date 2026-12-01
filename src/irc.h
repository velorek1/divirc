#ifndef DIVIRC_IRC_H
#define DIVIRC_IRC_H

#include <stdint.h>

enum { IRC_NICK_MAX = 24, IRC_EVENT_TEXT = 512, IRC_CHANNEL_MAX = 200, IRC_MEMBER_BYTES = 64 };

typedef enum {
    IRC_REGISTERING, IRC_ONLINE, IRC_NICK, IRC_LINE, IRC_ERROR, IRC_STOPPED,
    IRC_LIST_START, IRC_LIST_ENTRY, IRC_LIST_END, IRC_JOIN, IRC_JOIN_ERROR,
    IRC_PART, IRC_TOPIC, IRC_CHANNEL_MESSAGE, IRC_PRIVATE_MESSAGE, IRC_PRIVATE_ERROR, IRC_MEMBER, IRC_NAMES_END, IRC_MEMBER_LEFT, IRC_MEMBER_RENAMED
} IrcEventKind;

typedef struct {
    IrcEventKind kind;
    char text[IRC_EVENT_TEXT];
    char channel[IRC_CHANNEL_MAX + 1], actor[IRC_MEMBER_BYTES];
    unsigned users;
} IrcEvent;

typedef struct IrcSession IrcSession;

int irc_name_compare(const char *a, const char *b);
int irc_name_equal(const char *a, const char *b);
int irc_valid_channel(const char *name);
int irc_valid_nick(const char *nick);
IrcSession *irc_start(const char *host, uint16_t port, const char *nick);
int irc_send(IrcSession *session, const char *command);
int irc_poll(IrcSession *session, IrcEvent *event);
void irc_cancel(IrcSession *session);
void irc_free(IrcSession *session);

#endif
