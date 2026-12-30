/**
 *
 * the desktop's clipboard, through the tools that own it on linux: wl-copy on wayland, xclip or xsel on x11
 */
#pragma once
#include <cstdlib>
#include <string>

#include "process.h"

namespace vm {

/**
 *
 * UTF-8 text onto the clipboard: the About page's "Copy for bug report"
 *
 * @param utf8 the text
 *
 * @returns {bool} true when a clipboard tool took it
 */
inline bool copyText(const std::string& utf8) {
    const char* wayland = getenv("WAYLAND_DISPLAY");
    const char* x11 = getenv("DISPLAY");
    // the tool stays behind to hand the text out: its output goes nowhere, so no pipe is held open
    if (wayland && *wayland && onPath("wl-copy") && run({"wl-copy", "--type", "text/plain;charset=utf-8"}, &utf8, nullptr, 3000) == 0)
        return true;
    if (x11 && *x11 && onPath("xclip") && run({"xclip", "-selection", "clipboard", "-in"}, &utf8, nullptr, 3000) == 0) return true;
    return x11 && *x11 && onPath("xsel") && run({"xsel", "--clipboard", "--input"}, &utf8, nullptr, 3000) == 0;
}

/**
 *
 * the clipboard's text, for the offline test
 *
 * @param out the text
 *
 * @returns {bool} false when no clipboard tool answered
 */
inline bool pasteText(std::string* out) {
    const char* wayland = getenv("WAYLAND_DISPLAY");
    const char* x11 = getenv("DISPLAY");
    out->clear();
    if (wayland && *wayland && onPath("wl-paste")) return run({"wl-paste", "--no-newline"}, nullptr, out, 3000) == 0;
    if (x11 && *x11 && onPath("xclip")) return run({"xclip", "-selection", "clipboard", "-out"}, nullptr, out, 3000) == 0;
    return x11 && *x11 && onPath("xsel") && run({"xsel", "--clipboard", "--output"}, nullptr, out, 3000) == 0;
}

/**
 *
 * whether this desktop has a clipboard tool both ways
 *
 * @returns {bool} true when copyText and pasteText can work
 */
inline bool clipboardThere() {
    const char* wayland = getenv("WAYLAND_DISPLAY");
    const char* x11 = getenv("DISPLAY");
    if (wayland && *wayland && onPath("wl-copy") && onPath("wl-paste")) return true;
    return x11 && *x11 && (onPath("xclip") || onPath("xsel"));
}

}  // namespace vm
