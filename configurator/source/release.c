#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "release.h"

// The value after the next "key": at or after `from`, or NULL. Stops looking at `end`.
static const char *value_of(const char *from, const char *end, const char *key) {
    char quoted[40];
    snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    for (const char *at = from; (at = strstr(at, quoted)) != NULL && (!end || at < end);) {
        at += strlen(quoted);
        const char *v = at + strspn(at, " \t\r\n");
        if (*v != ':')
            continue;               // those letters were a value, not a key
        v++;
        return v + strspn(v, " \t\r\n");
    }
    return NULL;
}

// Copies a "string" value, allowing only the characters in `allowed` (all letters and digits too).
static int plain_string(const char *v, char *out, int room, const char *allowed) {
    if (!v || *v != '"')
        return 0;
    int n = 0;
    for (v++; *v && *v != '"'; v++) {
        char c = *v;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(allowed, c);
        if (!ok || n >= room - 1)
            return 0;
        out[n++] = c;
    }
    out[n] = 0;
    return *v == '"' && n > 0;
}

int release_parse(const char *json, const char *asset, Release *out) {
    memset(out, 0, sizeof(*out));
    // the tag goes into a web address, so nothing unusual is accepted in it
    if (!plain_string(value_of(json, NULL, "tag_name"), out->tag, sizeof(out->tag), "._-"))
        return 0;
    size_t length = strlen(asset);
    for (const char *name = json; (name = value_of(name, NULL, "name")) != NULL;) {
        if (*name != '"' || strncmp(name + 1, asset, length) != 0 || name[1 + length] != '"')
            continue;
        // size and checksum come after the name, before the file's download address
        const char *end = strstr(name, "\"browser_download_url\"");
        const char *size = value_of(name, end, "size");
        const char *digest = value_of(name, end, "digest");
        if (!size || !digest || strncmp(digest, "\"sha256:", 8) != 0)
            return 0;
        out->size = strtol(size, NULL, 10);
        const char *hex = digest + 8;
        if (strspn(hex, "0123456789abcdef") != 64 || hex[64] != '"')
            return 0;
        memcpy(out->sha256, hex, 64);
        return out->size > 0;
    }
    return 0;
}

int release_newer(const char *tag, const char *current) {
    int a[3] = { 0 }, b[3] = { 0 };
    if (*tag == 'v' || *tag == 'V')
        tag++;
    if (sscanf(tag, "%d.%d.%d", &a[0], &a[1], &a[2]) < 1)
        return 0;
    sscanf(current, "%d.%d.%d", &b[0], &b[1], &b[2]);
    for (int i = 0; i < 3; i++)
        if (a[i] != b[i])
            return a[i] > b[i];
    return 0;
}
