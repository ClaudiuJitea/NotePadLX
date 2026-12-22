// This file is part of the NotePadLX port of DSpellCheck (GPL-2.0-or-later).
// NPLX: upstream's common/PrecompiledHeader.h (Windows.h, Shlobj.h, ppltasks.h...) for Linux: the standard headers it
// pulled in, the Win32 shim (dsc_win32.h), then Plugin.h and resource.h, which upstream makes available everywhere.
#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <regex>
#include <set>
#include <stack>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dsc_win32.h"

#include "plugin/Plugin.h"
#include "plugin/resource.h"

using namespace std::literals;
