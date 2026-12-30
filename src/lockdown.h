#pragma once

#include <string>

namespace t4lk
{

// Restarts the program in a scope that may not be swapped to disk. Returns when it already runs in one, or when
// that is not possible (swapAllowed is then true).
void leaveSwap(char** argv, bool& swapAllowed);

// From here on the kernel refuses internet sockets and every file write outside configDir, for this process and its
// children. It cannot be undone. False when the kernel refuses a part.
bool lockDown(const std::string& configDir, std::string& error);

} // namespace t4lk
