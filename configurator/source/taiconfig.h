// Editing taiHEN's config.txt. Only our own two lines are ever touched.
#ifndef TAICONFIG_H
#define TAICONFIG_H

#include <stddef.h>

#define COVER_FILE  "ValCover.skprx"
#define PLUGIN_FILE "VitaAutoLauncher.suprx"
#define COVER_LINE  "ur0:tai/" COVER_FILE
#define PLUGIN_LINE "ur0:tai/" PLUGIN_FILE

// 1 if the config loads a plugin with this file name.
int tai_loads(const char *config, const char *file);

// Writes to `out` the config with our lines replaced: `plugin` and `cover` say which
// of the two it should load. Returns the new length, or -1 if it doesn't fit.
int tai_edit(const char *config, int plugin, int cover, char *out, size_t room);

#endif
