// Shows docs/CLI.md, which is embedded as a resource, as plain console text.

#include "Manual.hpp"

#include "Core.hpp"

#include <algorithm>

namespace rm {
namespace {

std::string LoadManual() {
    std::string text = EmbeddedManual();
    std::erase(text, '\r');
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    return text;
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        const size_t end = std::min(text.find('\n', start), text.size());
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

void ReplaceAll(std::string& text, std::string_view from, std::string_view to) {
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
}

// Removes emphasis, code marks and link targets.
std::string PlainInline(std::string text) {
    for (size_t open = 0; (open = text.find('[', open)) != std::string::npos;) {
        const size_t middle = text.find("](", open);
        const size_t close = middle == std::string::npos ? middle : text.find(')', middle);
        if (close == std::string::npos) break;
        // Brackets of an optional argument can stand before a link.
        const size_t inner = text.rfind('[', middle);
        const std::string label = text.substr(inner + 1, middle - inner - 1);
        text.replace(inner, close - inner + 1, label);
        open = inner + label.size();
    }
    ReplaceAll(text, "**", "");
    ReplaceAll(text, "`", "");
    ReplaceAll(text, "\\|", "|");
    return text;
}

// Columns of a console: Chinese characters and full-width marks take two.
size_t DisplayWidth(const std::string& text) {
    size_t width = 0;
    for (const wchar_t ch : Utf8ToWide(text))
        width += ch >= 0x2E80 || ch == L'→' || ch == L'“' || ch == L'”' ? 2 : 1;
    return width;
}

std::vector<std::string> TableCells(const std::string& line) {
    std::vector<std::string> cells;
    std::string cell;
    for (size_t index = 1; index < line.size(); ++index) {
        if (line[index] != '|' || line[index - 1] == '\\') {
            cell.push_back(line[index]);
            continue;
        }
        const size_t first = cell.find_first_not_of(' ');
        cells.push_back(first == std::string::npos ? std::string{}
            : PlainInline(cell.substr(first, cell.find_last_not_of(' ') - first + 1)));
        cell.clear();
    }
    return cells;
}

void AppendTable(const std::vector<std::vector<std::string>>& rows, std::string& output) {
    constexpr size_t widest = 34;
    std::vector<size_t> widths;
    for (const auto& row : rows)
        for (size_t column = 0; column < row.size(); ++column) {
            if (widths.size() <= column) widths.push_back(0);
            widths[column] = std::max(widths[column],
                                      std::min(widest, DisplayWidth(row[column])));
        }
    for (size_t index = 0; index < rows.size(); ++index) {
        std::string line = "  ";
        for (size_t column = 0; column < rows[index].size(); ++column) {
            line += rows[index][column];
            if (column + 1 == rows[index].size()) break;
            const size_t used = DisplayWidth(rows[index][column]);
            line.append((used < widths[column] ? widths[column] - used : 0) + 2, ' ');
        }
        output += line + "\n";
        if (index == 0) {
            size_t total = 0;
            for (const size_t width : widths) total += width + 2;
            output += "  " + std::string(std::min<size_t>(total, 76), '-') + "\n";
        }
    }
}

std::string RenderPlain(const std::vector<std::string>& lines) {
    std::string output;
    std::vector<std::vector<std::string>> table;
    bool code = false;
    for (size_t index = 0; index <= lines.size(); ++index) {
        const std::string line = index < lines.size() ? lines[index] : std::string{};
        if (!code && line.starts_with("|")) {
            // The second row only separates the header.
            if (line.find_first_not_of("|- :") != std::string::npos)
                table.push_back(TableCells(line));
            continue;
        }
        if (!table.empty()) {
            AppendTable(table, output);
            table.clear();
        }
        if (index == lines.size()) break;
        if (line.starts_with("```")) {
            code = !code;
        } else if (code) {
            output += line.empty() ? "\n" : "    " + line + "\n";
        } else if (line.starts_with("<!--")) {
            continue;
        } else if (line.starts_with("#")) {
            const size_t level = line.find_first_not_of('#');
            const std::string title = PlainInline(line.substr(level + 1));
            if (level >= 3) {
                output += "[ " + title + " ]\n";
            } else {
                output += "\n" + title + "\n" +
                    std::string(DisplayWidth(title), level == 1 ? '=' : '-') + "\n";
            }
        } else {
            output += PlainInline(line) + "\n";
        }
    }
    return output;
}

// "### start、stop、resume：开始、停止、恢复" describes three commands.
bool HeadingNames(const std::string& line, std::string_view command) {
    if (!line.starts_with("### ")) return false;
    const size_t end = line.find("：");
    if (end == std::string::npos) return false;
    std::string names = line.substr(4, end - 4);
    ReplaceAll(names, "、", ",");
    return ("," + names + ",").find("," + std::string(command) + ",") != std::string::npos;
}

}  // namespace

std::string PlatformText(std::string text) {
#ifndef _WIN32
    // The note about cmd.exe and PowerShell of the general help.
    const size_t console = text.find("  In cmd.exe, use");
    const size_t consoleEnd = text.find("  Use \"RenderMesh.exe help <command>\"");
    if (console != std::string::npos && consoleEnd != std::string::npos)
        text.erase(console, consoleEnd - console);
    ReplaceAll(text, ".\\RenderMesh.exe", "RenderMesh");
    ReplaceAll(text, "RenderMesh.exe", "RenderMesh");
    ReplaceAll(text, "%LOCALAPPDATA%\\RenderMesh\\", "~/Library/Application Support/RenderMesh/");
    ReplaceAll(text, "%LOCALAPPDATA%\\RenderMesh", "~/Library/Application Support/RenderMesh");
    ReplaceAll(text, "blender.exe", "Blender.app");
    ReplaceAll(text, " | Out-Host", "");
#endif
    return text;
}

std::string ManualText(std::string_view command) {
    std::vector<std::string> lines = SplitLines(LoadManual());
    if (!command.empty()) {
        const auto first = std::find_if(lines.begin(), lines.end(), [&](const auto& line) {
            return HeadingNames(line, command);
        });
        if (first == lines.end()) return {};
        const auto last = std::find_if(first + 1, lines.end(), [](const auto& line) {
            return line.starts_with("## ") || line.starts_with("### ");
        });
        lines = std::vector<std::string>(first, last);
    }
    std::string text = RenderPlain(lines);
#ifndef _WIN32
    if (command.empty())
        text = "本手册的示例按 Windows 的 PowerShell 编写。命令、选项、JSON 和退出码在 Mac 上相同；\n"
               "\\\\nas\\media 对应 /Volumes/media，$变量 和管道要改成 zsh 的写法。\n" + text;
#endif
    return text;
}

}  // namespace rm
