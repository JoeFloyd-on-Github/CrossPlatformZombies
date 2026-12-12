#pragma once
// The few OS calls the command-line tools need, kept in one file so <windows.h> (and its macros: near, far,
// ERROR, ...) never reaches the rest of the code.
#include <string>

namespace gisdata {

// Folder of the running program, UTF-8 (empty where not known: only Windows and Linux are implemented).
std::string ExecutableDir();

// Windows: make the console show UTF-8 output (names, the OSM copyright sign). Elsewhere it already does.
void UseUtf8Console();

// Windows GUI programs have no console: when started from one (and output isn't redirected), print to it, so
// test aids (--screenshot "Saved ...", load errors) are seen. Does nothing elsewhere.
void AttachParentConsole();

}  // namespace gisdata
