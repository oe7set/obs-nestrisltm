// What NestrisLTM may do in OBS, and what it is told about it.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>

// All functions: UI thread only.

// {"type":"state", ...}: scenes, what is live, where NestrisLTM sources are.
std::string obsStateJson();

// Run one {"type":"command"} message; returns the {"type":"result"} message.
std::string runCommand(const std::string &json);
