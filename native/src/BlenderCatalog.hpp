#pragma once

// Reads the release directories of the official Blender mirror. Windows uses
// the MSI packages and macOS the disk images; the pages are the same.

#include "Core.hpp"

#include <set>

namespace rm {

struct BlenderCatalogEntry {
    std::string branch;   // "5.2"
    std::string version;  // "5.2.6"
    bool lts = false;
    std::wstring packageUrl;
    std::wstring sha256Url;
};

// "Blender 5.2 LTS" headings on blender.org/download/lts.
std::set<std::string> ParseLtsBranches(const std::string& html);
// href="./Blender5.2/" directory links on mirror.blender.org/release.
std::vector<std::string> ParseBranches(const std::string& html);
// Newest blender-X.Y.Z<suffix> of `branch` in a release directory.
std::string LatestPackageVersion(const std::string& html, const std::string& branch,
                                 std::string_view suffix);
// Finds "<sha256> [*]<filename>" in a sha256sum-style list.
std::string FindChecksum(const std::string& list, const std::string& filename);

// Newest package of each recent branch. `download` receives (url, text, error).
bool ReadBlenderCatalog(
    std::string_view packageSuffix,
    const std::function<bool(const std::wstring&, std::string&, std::wstring&)>& download,
    std::atomic<bool>& cancel, std::vector<BlenderCatalogEntry>& entries,
    std::wstring& error);

}  // namespace rm
