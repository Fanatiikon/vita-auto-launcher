// Reading GitHub's description of a release.
#ifndef RELEASE_H
#define RELEASE_H

// The version of the plugins this app comes with. Release tags are "v" and this.
#define VAL_VERSION "1.4.0"

typedef struct {
    char tag[32];       // e.g. "v1.2.0"
    long size;          // of the file, in bytes
    char sha256[65];    // of the file, as GitHub computed it
} Release;

// Finds the file called `asset` in a release. Returns 1 if the release has it,
// with its size and checksum.
int release_parse(const char *json, const char *asset, Release *out);

// 1 if version `tag` ("v1.2.0") is newer than `current` ("1.1.0").
int release_newer(const char *tag, const char *current);

#endif
