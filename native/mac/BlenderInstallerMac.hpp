#pragma once

#include "../src/BlenderCatalog.hpp"

namespace rm {

using InstallProgress = std::function<void(double fraction, const std::wstring& detail)>;

bool FetchMacBlenderCatalog(std::vector<BlenderCatalogEntry>& releases, std::atomic<bool>& cancel,
                            std::wstring& error);

// Downloads the official disk image (resumable), checks its SHA-256 and the
// signature of the Blender Foundation, and copies Blender.app to
// `applications`. An existing application of another version stays in place.
// Returns the executable, or an empty path and `error`.
fs::path InstallMacBlender(const BlenderCatalogEntry& release, const fs::path& cacheDirectory,
                           const fs::path& applications, std::atomic<bool>& cancel,
                           const InstallProgress& progress, std::wstring& error);

// /Applications, or ~/Applications for users who may not write there.
fs::path DefaultApplicationsDirectory();

}  // namespace rm
