#pragma once

// SceShell calls this once, so the kernel knows whose screen to paint.
int valCoverSetShell(void);
// Black out LiveArea for up to this many milliseconds (at most 5000), or until another app draws.
int valCoverShow(unsigned int ms);
int valCoverHide(void);
// Like valCoverShow, with the PS5ita logo in the middle.
int valCoverBoot(unsigned int ms);
// Cover as soon as the app with this process ID ends. 0 stops watching.
int valCoverWatch(int pid);
