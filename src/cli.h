#pragma once

// The commands that need no window, for scripts, key bindings and agents:
// devices, key, text, launch, pair and session.
namespace cli {

// Whether the arguments name such a command (or ask for help or the version).
bool handles(int argc, char *argv[]);

// Runs it, and returns the exit code: 0 when it worked, 1 with the reason on
// stderr when it didn't.
int run(int argc, char *argv[]);

} // namespace cli
