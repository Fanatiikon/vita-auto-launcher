// The screen that installs, updates and removes the plugins.
#ifndef SETUP_H
#define SETUP_H

#include <vita2d.h>

// 1 if the Vita is set to load Vita Auto Launcher.
int setup_installed(void);

// Runs until the user goes back.
void setup_screen(vita2d_pgf *pgf);

#endif
