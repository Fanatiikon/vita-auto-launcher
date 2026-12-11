#include <ctype.h>
#include <string.h>
#include "taiconfig.h"

static int same(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
            return 0;
    return 1;
}

// The line without the spaces around it.
static const char *trimmed(const char *line, size_t *length) {
    size_t n = *length;
    while (n && isspace((unsigned char)*line))
        line++, n--;
    while (n && isspace((unsigned char)line[n - 1]))
        n--;
    *length = n;
    return line;
}

// 1 if this line is the path of a plugin file with this name, wherever it is kept.
// With `commented`, a switched-off line counts too.
static int names(const char *line, size_t length, const char *file, int commented) {
    line = trimmed(line, &length);
    if (length && *line == '#') {
        if (!commented)
            return 0;
        while (length && (*line == '#' || isspace((unsigned char)*line)))
            line++, length--;
    }
    size_t f = strlen(file);
    if (length <= f || !same(line + length - f, file, f))
        return 0;
    char before = line[length - f - 1];
    if (before != '/' && before != ':')
        return 0;
    // a path, not a sentence that happens to end with the file's name
    int colon = 0;
    for (size_t i = 0; i < length; i++) {
        if (isspace((unsigned char)line[i]))
            return 0;
        colon |= line[i] == ':';
    }
    return colon;
}

static int is_heading(const char *line, size_t length, const char *heading) {
    line = trimmed(line, &length);
    return length == strlen(heading) && memcmp(line, heading, length) == 0;
}

// The next line, without its ending. Returns NULL after the last one.
static const char *next_line(const char **at, size_t *length) {
    const char *line = *at;
    if (!*line)
        return NULL;
    const char *end = strchr(line, '\n');
    *at = end ? end + 1 : line + strlen(line);
    size_t n = end ? (size_t)(end - line) : strlen(line);
    if (n && line[n - 1] == '\r')
        n--;
    *length = n;
    return line;
}

int tai_loads(const char *config, const char *file) {
    const char *line;
    size_t n;
    while ((line = next_line(&config, &n)))
        if (names(line, n, file, 0))
            return 1;
    return 0;
}

typedef struct {
    char *out;
    size_t room, used;
    const char *ending;         // for lines we add
    int full;
} Text;

static void put(Text *t, const char *s, size_t n) {
    if (t->used + n + 1 > t->room) {
        t->full = 1;
        return;
    }
    memcpy(t->out + t->used, s, n);
    t->used += n;
    t->out[t->used] = 0;
}

static void put_line(Text *t, const char *s) {
    if (t->used && t->out[t->used - 1] != '\n')
        put(t, t->ending, strlen(t->ending));
    put(t, s, strlen(s));
    put(t, t->ending, strlen(t->ending));
}

int tai_edit(const char *config, int plugin, int cover, char *out, size_t room) {
    Text t = { out, room, 0, strstr(config, "\r\n") ? "\r\n" : "\n", 0 };
    if (!room)
        return -1;
    out[0] = 0;
    const char *at = config, *line;
    size_t n;
    int plugin_due = plugin, cover_due = cover;
    while ((line = next_line(&at, &n))) {
        if (names(line, n, PLUGIN_FILE, 1) || names(line, n, COVER_FILE, 1))
            continue;
        put(&t, line, at - line);           // exactly as it was, ending and all
        // first in its section, so it comes before the user's other plugins
        if (plugin_due && is_heading(line, n, "*main")) {
            put_line(&t, PLUGIN_LINE);
            plugin_due = 0;
        }
        if (cover_due && is_heading(line, n, "*KERNEL")) {
            put_line(&t, COVER_LINE);
            cover_due = 0;
        }
    }
    if (cover_due) {
        put_line(&t, "*KERNEL");
        put_line(&t, COVER_LINE);
    }
    if (plugin_due) {
        put_line(&t, "*main");
        put_line(&t, PLUGIN_LINE);
    }
    return t.full ? -1 : (int)t.used;
}
