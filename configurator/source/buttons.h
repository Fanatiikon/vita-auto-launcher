// Which button confirms and which one cancels follows the system setting (Settings >
// System > Button Assignment): X confirms on most Vitas, O on Japanese ones.
#ifndef BUTTONS_H
#define BUTTONS_H

#include <psp2/apputil.h>
#include <psp2/system_param.h>
#include <psp2/ctrl.h>

static inline int buttons_cross_confirms(void) {
    static int cached = -1;
    if (cached < 0) {
        int value = 0;
        cached = sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, &value) >= 0 &&
                 value == SCE_SYSTEM_PARAM_ENTER_BUTTON_CROSS;
    }
    return cached;
}

#define BTN_CONFIRM  (buttons_cross_confirms() ? SCE_CTRL_CROSS : SCE_CTRL_CIRCLE)
#define BTN_CANCEL   (buttons_cross_confirms() ? SCE_CTRL_CIRCLE : SCE_CTRL_CROSS)
#define NAME_CONFIRM (buttons_cross_confirms() ? "X" : "O")
#define NAME_CANCEL  (buttons_cross_confirms() ? "O" : "X")

#endif
