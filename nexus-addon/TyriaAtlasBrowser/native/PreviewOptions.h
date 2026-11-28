#pragma once

#include <windows.h>

namespace yaozhu {

struct PreviewHotkey {
    UINT modifiers = MOD_ALT | MOD_SHIFT;
    UINT key = 'P';

    bool operator==(const PreviewHotkey&) const = default;
};

struct PreviewOptions {
    bool passMouse = false;
    int opacity = 100;
    PreviewHotkey hotkey;
    unsigned hotkeyRevision = 0;
};

struct PreviewHotkeyStatus {
    PreviewHotkey current;
    bool available = false;
    bool conflict = false;
};

using ReadPreviewOptions = void (*)(PreviewOptions*, const PreviewHotkeyStatus*);

}
