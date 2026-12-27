/* What went wrong with a page that did not come, twice over: in technical
 * words, then in human ones.
 *
 * A server's answer code: the names are the official ones (IANA's register
 * of HTTP status codes; RFC 9110, 6585, 7725, 8470, 4918, 5842; 418 is RFC
 * 2324's joke, kept because servers do send it), the technical line is what
 * those say of it, in our words.  The human one is not official.
 *
 * Each is three strings after one another: three digits and the name, the
 * technical line, the human one, that last short enough that the code, the
 * name and it fit the status line.  One long text and no table of pointers:
 * browzer's memory is nearly full. */
#include "web.h"
#pragma GCC optimize("Os")       /* small over fast: once a failure */

static const char s_codes[] =
    "204No Content\0" "The request worked, and there is nothing to show for it.\0"
        "It worked. There's just nothing to look at.\0"
    "300Multiple Choices\0" "The page comes in several versions, and none was chosen.\0"
        "There are several of these, and it can't decide.\0"
    "400Bad Request\0" "The server found the request faulty.\0"
        "It didn't understand a word we said.\0"
    "401Unauthorized\0" "The page wants a login, and got no valid one.\0"
        "Members only. What's the password?\0"
    "402Payment Required\0" "The server wants to be paid first.\0"
        "They want money first. Nice try, though.\0"
    "403Forbidden\0" "The server understood the request and refuses it.\0"
        "It knows exactly what you want. The answer is no.\0"
    "404Not Found\0" "The server found no page at this address.\0"
        "Nobody here by that name. It moved out, or never lived here.\0"
    "405Method Not Allowed\0" "This address does not take this kind of request.\0"
        "You can't do that here. Not like that, anyway.\0"
    "406Not Acceptable\0" "The server has no version in a format browzer accepts.\0"
        "It has the page, but in no flavour we can eat.\0"
    "407Proxy Authentication Required\0" "A proxy on the way wants a login.\0"
        "The middleman wants to see some ID.\0"
    "408Request Timeout\0" "The request did not arrive in time.\0"
        "We took too long to ask. It got bored.\0"
    "409Conflict\0" "The request clashes with the state the page is in.\0"
        "Somebody else got there first. Now it's awkward.\0"
    "410Gone\0" "The page was removed, most likely for good.\0"
        "It was here once. It's not coming back.\0"
    "411Length Required\0" "The request did not say how long it is.\0"
        "It won't listen until it knows how long this takes.\0"
    "413Content Too Large\0" "More was sent than the server takes.\0"
        "You sent too much. It choked.\0"
    "414URI Too Long\0" "The address is longer than the server takes.\0"
        "The address is so long that it fell asleep halfway.\0"
    "415Unsupported Media Type\0" "What was sent is in a format the server does not take.\0"
        "It has no idea what you just sent it.\0"
    "416Range Not Satisfiable\0" "The part of the file asked for can't be sent.\0"
        "We asked for a slice from beyond the cake.\0"
    "418I'm a Teapot\0" "An April Fools' code from 1998, never in the standard.\0"
        "It's a teapot. It can't make coffee. Really.\0"
    "421Misdirected Request\0" "This server does not answer for this address.\0"
        "Wrong house. Try the neighbours.\0"
    "422Unprocessable Content\0" "What was sent is in order, but can't be acted on.\0"
        "It read every word, and none of it made sense.\0"
    "423Locked\0" "The page is locked.\0"
        "Somebody locked it and walked off with the key.\0"
    "425Too Early\0" "The request could be a replay, so it was not acted on.\0"
        "Too soon! Give it a moment.\0"
    "426Upgrade Required\0" "The server wants another protocol than ours.\0"
        "We're too old-fashioned for it. Rude.\0"
    "429Too Many Requests\0" "Too many requests came in too short a time.\0"
        "Slow down! You're asking too often.\0"
    "431Request Header Fields Too Large\0" "The request's headers are larger than the server takes.\0"
        "Too many cookies, probably.\0"
    "451Unavailable For Legal Reasons\0" "Access is denied because of a legal demand.\0"
        "The lawyers got here before you.\0"
    "500Internal Server Error\0" "The server ran into an unexpected fault.\0"
        "The site tripped over its own feet. Not your fault.\0"
    "501Not Implemented\0" "The server can't do this kind of request at all.\0"
        "Nobody ever taught it how to do that.\0"
    "502Bad Gateway\0" "The server got an invalid answer from one behind it.\0"
        "It asked another server, and got gibberish back.\0"
    "503Service Unavailable\0" "The server is overloaded or down for maintenance.\0"
        "It's overworked, or being repaired. Try later.\0"
    "504Gateway Timeout\0" "The server got no answer in time from one behind it.\0"
        "It asked another server, which never answered.\0"
    "505HTTP Version Not Supported\0" "The server does not take our version of HTTP.\0"
        "It doesn't speak our dialect.\0"
    "507Insufficient Storage\0" "The server has no room to store what it needs to.\0"
        "Its disk is full. Somebody should tidy up.\0"
    "508Loop Detected\0" "The server found itself in an endless loop.\0"
        "It ran in circles until it got dizzy.\0"
    "511Network Authentication Required\0" "The network itself wants a login first.\0"
        "Sign in to the network first, like at a hotel.\0"
    /* Any other of its hundred: no name. */
    "2xx\0" "The request worked, but the answer was empty.\0"
        "It said yes, and then sent an empty page.\0"
    "3xx\0" "The server redirects, without saying where to.\0"
        "It moved, and forgot to say where.\0"
    "4xx\0" "The server finds fault with the request.\0"
        "It says this is our fault, but not what we did.\0"
    "5xx\0" "The server reports a fault of its own.\0"
        "It broke in a way nobody has a name for.\0"
    "?xx\0" "There is no such code in the standard.\0"
        "It made that number up.\0";

static const char *after(const char *p) { while (*p++) { } return p; }

const char *http_code_says(int status, const char **name, const char **tech)
{
    const char *p;
    int c = status / 100;
    for (p = s_codes; p[0] != '?'; p = after(after(after(p))))       /* the last: always there to stop at */
        if (p[0] == '0' + c && (p[1] == 'x' || (p[1] == '0' + status / 10 % 10 && p[2] == '0' + status % 10))) break;
    *name = p + 3;
    *tech = after(p);
    return after(*tech);
}

/* "404 Not Found: Nobody here by that name. ..." */
void http_code_line(char *out, u32 cap, int status)
{
    const char *name, *tech, *says = http_code_says(status, &name, &tech);
    fmt_str(out, cap, "%u%s%s: %s", (u32)status, name[0] ? " " : "", name, says);
}

/* No answer at all: how the note about it begins (web.c's, or conn.c's own
 * words for why), what kind of failure that is, and the human words. */
static const char s_fails[] =
    "Nobody knows\0" "DNS lookup failed\0"
        "We asked for directions, and nobody has heard of the place. A typo, perhaps?\0"
    "Could not reach\0" "Connection failed\0"
        "We knocked. Nobody came to the door.\0"
    "It could not prove\0" "Certificate revoked (withdrawn)\0"
        "Whoever vouched for this site has taken it back. Nobody gets in, not even by asking nicely.\0"
    "The secure\0" "TLS/SSL handshake failed\0"
        "We could not agree on a secret language, so nobody said anything.\0"
    "The server hung\0" "Connection closed\0"
        "It hung up on us. Rude.\0"
    "Cut off\0" "Connection lost\0"
        "It was in the middle of a sentence, and then it was gone.\0"
    "It went quiet\0" "Timeout\0"
        "We waited. And waited. It had nothing to say.\0"
    "That does not read\0" "Invalid address\0"
        "That is no address we have ever seen. A typo, perhaps?\0"
    "It wants the form\0" "Unsafe redirect\0"
        "It wanted your form shouted across the street. We kept it to ourselves.\0"
    "It keeps sending\0" "Too many redirects\0"
        "Every door says to try the next door.\0"
    "Stopped\0" "\0" "\0"                                        /* by Esc: nothing went wrong */
    "\0" "No answer\0"
        "Something on the way there went wrong, and it is not saying what.\0";

/* A certificate not proved is the one failure with a way round it, and its
 * page says so itself: what is left of "It could not prove" is final.
 * An empty kind: it was stopped by Esc. */
const char *web_fail_says(const char *why, const char **kind)
{
    const char *p, *a, *b;
    for (p = s_fails; ; p = after(after(after(p)))) {
        for (a = p, b = why; *a && *a == *b; a++, b++) { }
        if (!*a) break;                                              /* the last begins as anything does */
    }
    *kind = after(p);
    return after(*kind);
}
