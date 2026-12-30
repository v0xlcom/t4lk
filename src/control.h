#pragma once

#include <string>

namespace t4lk
{

// Local socket for the MCP server: $XDG_RUNTIME_DIR/t4lk.sock, one JSON object per line, same user only.
std::string controlPath();

// Opens the socket. -1 when another t4lk already answers there. Call before the lock, which forbids removing files.
int openControl();

// Accepts one client and reads its request. Returns the connection, or -1.
int readControl(int listener, std::string& request);
void answerControl(int connection, const std::string& reply);

// Client side. False when no t4lk answers.
bool askControl(const std::string& request, std::string& reply);

} // namespace t4lk
