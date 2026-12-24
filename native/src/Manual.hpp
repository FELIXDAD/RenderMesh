#pragma once

#include <string>
#include <string_view>

namespace rm {

// The complete command line manual. docs/CLI.md is embedded in the executable,
// so the program, the repository and the tests use the same text.
//
// Without a command, returns the whole manual as plain text for a console.
// With a command, returns its section; empty when it has none.
std::string ManualText(std::string_view command = {});

// The help and the manual are written for Windows. Adapts names and paths to
// the system of this build; does nothing on Windows.
std::string PlatformText(std::string text);

}  // namespace rm
