#pragma once

#include "options.h"
#include <string>

using SF2HDPathSetup = bool (*)(Options&, std::string&);

// The same program body is used by the command-line and bundled App entries.
// setup is null for sf2hd-mac; the App entry supplies SF2HDConfigureAppPaths.
int SF2HDProgramMain(int argc, char** argv, SF2HDPathSetup setup, std::string* error);
