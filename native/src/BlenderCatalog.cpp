#include "BlenderCatalog.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace rm {

namespace {

constexpr size_t kCatalogBranchLimit = 6;

std::array<int, 3> VersionParts(const std::string& version) {
    std::array<int, 3> parts{};
    size_t index = 0;
    for (size_t position = 0; index < parts.size() && position <= version.size(); ++index) {
        const size_t dot = std::min(version.find('.', position), version.size());
        parts[index] = std::atoi(version.substr(position, dot - position).c_str());
        position = dot + 1;
    }
    return parts;
}

bool VersionGreater(const std::string& left, const std::string& right) {
    return VersionParts(left) > VersionParts(right);
}

bool StartsWithIgnoreCase(const std::string& text, size_t position, std::string_view prefix) {
    if (position + prefix.size() > text.size()) return false;
    for (size_t index = 0; index < prefix.size(); ++index)
        if (std::tolower(static_cast<unsigned char>(text[position + index])) !=
            std::tolower(static_cast<unsigned char>(prefix[index])))
            return false;
    return true;
}

// Reads "<digits>.<digits>" (and ".<digits>" again when `parts` is 3) at
// `position`; advances `position` past it.
std::string ReadVersion(const std::string& text, size_t& position, int parts) {
    const size_t start = position;
    for (int part = 0; part < parts; ++part) {
        if (part && (position >= text.size() || text[position++] != '.')) return {};
        const size_t digits = position;
        while (position < text.size() && std::isdigit(static_cast<unsigned char>(text[position])))
            ++position;
        if (position == digits) return {};
    }
    return text.substr(start, position - start);
}

void SkipSpaces(const std::string& text, size_t& position) {
    while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position])))
        ++position;
}

}  // namespace

std::set<std::string> ParseLtsBranches(const std::string& html) {
    std::set<std::string> values;
    for (size_t position = 0; position < html.size(); ++position) {
        if (!StartsWithIgnoreCase(html, position, "blender")) continue;
        size_t cursor = position + 7;
        const size_t gap = cursor;
        SkipSpaces(html, cursor);
        if (cursor == gap) continue;
        const std::string branch = ReadVersion(html, cursor, 2);
        const size_t afterVersion = cursor;
        SkipSpaces(html, cursor);
        if (!branch.empty() && cursor > afterVersion && StartsWithIgnoreCase(html, cursor, "lts"))
            values.insert(branch);
    }
    return values;
}

std::vector<std::string> ParseBranches(const std::string& html) {
    std::set<std::string> unique;
    constexpr std::string_view prefix = "href=\"./Blender";
    for (size_t position = html.find(prefix); position != std::string::npos;
         position = html.find(prefix, position + 1)) {
        size_t cursor = position + prefix.size();
        const std::string branch = ReadVersion(html, cursor, 2);
        if (!branch.empty() && html.compare(cursor, 2, "/\"") == 0 &&
            VersionParts(branch)[0] >= 4)
            unique.insert(branch);
    }
    std::vector<std::string> values(unique.begin(), unique.end());
    std::sort(values.begin(), values.end(), VersionGreater);
    if (values.size() > kCatalogBranchLimit) values.resize(kCatalogBranchLimit);
    return values;
}

std::string LatestPackageVersion(const std::string& html, const std::string& branch,
                                 std::string_view suffix) {
    std::vector<std::string> versions;
    for (size_t position = 0; position < html.size(); ++position) {
        if (!StartsWithIgnoreCase(html, position, "blender-")) continue;
        size_t cursor = position + 8;
        const std::string version = ReadVersion(html, cursor, 3);
        if (version.empty() || !StartsWithIgnoreCase(html, cursor, suffix)) continue;
        cursor += suffix.size();
        if (cursor < html.size() && (html[cursor] == '"' || html[cursor] == '<') &&
            version.rfind(branch + ".", 0) == 0)
            versions.push_back(version);
    }
    if (versions.empty()) return {};
    std::sort(versions.begin(), versions.end(), VersionGreater);
    return versions.front();
}

std::string FindChecksum(const std::string& list, const std::string& filename) {
    size_t position = 0;
    while (position < list.size()) {
        size_t end = list.find('\n', position);
        if (end == std::string::npos) end = list.size();
        std::string line = list.substr(position, end - position);
        position = end + 1;
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
            line.pop_back();
        if (line.size() < 66 || line.find_first_not_of("0123456789abcdefABCDEF") != 64) continue;
        size_t name = 64;
        while (name < line.size() && (line[name] == ' ' || line[name] == '\t')) ++name;
        if (name == 64) continue;
        if (name < line.size() && line[name] == '*') ++name;
        if (line.size() - name == filename.size() && StartsWithIgnoreCase(line, name, filename)) {
            std::string sha = line.substr(0, 64);
            std::transform(sha.begin(), sha.end(), sha.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return sha;
        }
    }
    return {};
}

bool ReadBlenderCatalog(
    std::string_view packageSuffix,
    const std::function<bool(const std::wstring&, std::string&, std::wstring&)>& download,
    std::atomic<bool>& cancel, std::vector<BlenderCatalogEntry>& entries,
    std::wstring& error) {
    entries.clear();
    std::string rootHtml;
    if (!download(L"https://mirror.blender.org/release/", rootHtml, error)) return false;
    // blender.org can refuse automated requests, so the released LTS branches
    // are also listed here. The label is information only.
    std::set<std::string> ltsBranches = {"4.2", "4.5", "5.2"};
    std::string ltsHtml;
    std::wstring ltsError;
    if (download(L"https://www.blender.org/download/lts/", ltsHtml, ltsError))
        ltsBranches.merge(ParseLtsBranches(ltsHtml));
    else
        LogWarning("Blender LTS labels could not be refreshed: " + WideToUtf8(ltsError));
    for (const std::string& branch : ParseBranches(rootHtml)) {
        if (cancel.load()) {
            error = L"Blender 版本读取已取消";
            return false;
        }
        const std::wstring directory =
            L"https://mirror.blender.org/release/Blender" + Utf8ToWide(branch) + L"/";
        std::string page;
        std::wstring pageError;
        if (!download(directory, page, pageError)) {
            LogWarning("Blender catalog skipped branch " + branch + ": " + WideToUtf8(pageError));
            continue;
        }
        const std::string version = LatestPackageVersion(page, branch, packageSuffix);
        if (version.empty()) continue;
        const std::string base = "blender-" + version;
        entries.push_back({branch, version, ltsBranches.contains(branch),
                           directory + Utf8ToWide(base + std::string(packageSuffix)),
                           directory + Utf8ToWide(base + ".sha256")});
    }
    return true;
}

}  // namespace rm
