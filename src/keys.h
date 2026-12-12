#pragma once

#include <QString>
#include <QStringList>

// The buttons of a remote by name, as the window, the command line and the
// tests call them.
namespace keys {

// The Android key code for a name ("up", "home", "play"), an Android name
// ("KEYCODE_DPAD_UP", "dpad_up"), a lone digit or letter for that key, or a
// code of two digits or more; -1 when it is none of those.
int code(const QString &name);

// Every short name, for --help.
QStringList names();

} // namespace keys
