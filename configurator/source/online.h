// Getting a newer version of the plugins from GitHub.
#ifndef ONLINE_H
#define ONLINE_H

#include <stddef.h>
#include "release.h"

typedef struct {
    unsigned char *data;
    size_t size;
} Download;

enum { ONLINE_NEWER, ONLINE_CURRENT, ONLINE_OFFLINE, ONLINE_FAILED };

// Looks at the newest release. For ONLINE_NEWER, `plugin` and `cover` describe its two files.
int online_check(Release *plugin, Release *cover);

// Downloads one file of a release, and checks it is exactly the file GitHub described.
// Returns 1 on success; free(out->data) afterwards.
int online_get(const Release *release, const char *file, Download *out);

#endif
