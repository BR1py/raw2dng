#pragma once
// Adobe SDK calls isfinite unqualified. Ensure the standard C++ overload is
// available even when distribution math headers expose it only in std.
#include <cmath>
using std::isfinite;
