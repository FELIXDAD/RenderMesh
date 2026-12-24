#pragma once

// Moves the files of this computer (project copies, or in NAS mode the
// temporary files and logs) for the desktop program and for `serve`.

#include "../src/Core.hpp"

namespace rm {

// Why the files cannot move there; empty when they can. A disk or a folder
// with other content gets a folder of its own, so `destination` can change.
std::wstring PrepareLocalFilesFolder(const NodeApp& app, fs::path& destination);

// Progress and result for "RenderMesh storage move". The node is stopped while
// files move, so the command reads this file instead of asking it.
void WriteStorageMoveState(const NodeApp& app, const char* state, int percent,
                           const std::wstring& message);

// Lets the current work end, stops the node, moves the files and starts it
// again. `progress` gets a percentage, or -1 while the computer still renders.
bool MoveLocalFiles(NodeApp& app, const fs::path& destination, std::atomic<bool>* cancel,
                    const std::function<void(int)>& progress, std::wstring& message);

}  // namespace rm
