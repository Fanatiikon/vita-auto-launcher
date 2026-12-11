// The pause menu's picture. A launcher may write one just before it starts a game:
// ValCover shows it instead of its plain menu when PS is pressed twice in that game.
// The file is this header followed by 960x544 pixels, four bytes each (red, green,
// blue, alpha).
#pragma once

#define VALMENU_PATH  "ux0:data/VitaAutoLauncher/menu.bin"
#define VALMENU_MAGIC 0x314E4D56        // "VMN1"
#define VALMENU_GAMES 5
#define VALMENU_W     960
#define VALMENU_H     544

// A launcher may also leave a picture (just the pixels, the same size) to be shown in place
// of black while the app it starts is loading. It is used once, then deleted.
#define VALCOVER_PICTURE "ux0:data/VitaAutoLauncher/cover.bin"

typedef struct {
    unsigned short x, y, w, h;
} ValMenuBox;

typedef struct {
    unsigned int magic;
    char game[12];                          // the game this was made for
    unsigned int count;                     // how many games can be switched to
    char ids[VALMENU_GAMES][12];            // their title IDs
    ValMenuBox box[2 + VALMENU_GAMES];      // where to draw the frame: Resume, Close, the games
} ValMenuHeader;
