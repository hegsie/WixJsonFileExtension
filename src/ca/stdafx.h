#pragma once

#include "targetver.h"

#define WIN32_LEAN_AND_MEAN             // Exclude rarely-used stuff from Windows headers
// Windows Header Files:
#include <windows.h>
#include <msiquery.h>
#include <strsafe.h>
#include <msidefs.h>

// WiX Header Files:
#include <wcautil.h>
#include <memutil.h>
#include <fileutil.h>

#include <strutil.h>
#include <iostream>
#include <fstream>
#include <sstream>
// msidefs.h and comdef.h (via propidlbase.h) both define PID_SECURITY; neither is used here.
#undef PID_SECURITY
#include <comdef.h>
#include <regex>
#include <cstdint>
#include <filesystem>

// TODO: reference additional headers your program requires here
#include "jsoncons/json.hpp"
#include "jsoncons_ext/jsonpath/jsonpath.hpp"
#include "jsoncons_ext/jsonpointer/jsonpointer.hpp"
