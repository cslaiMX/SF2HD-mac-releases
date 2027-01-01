#pragma once

#include "options.h"
#include <string>

// App-only path setup.  Explicit command-line paths never reach this function's
// paths.txt code; headless and frame modes are excluded by the program body.
bool SF2HDConfigureAppPaths(Options& options, std::string& error);
