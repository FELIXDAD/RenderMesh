// Command line interface for people, scripts and agents.
//
// RenderMesh.exe <command> [arguments] [options]
//
// `inspect` works alone. The job commands send the operation to the RenderMesh
// process that runs on this computer (desktop window or `serve`) through its
// local control API on 127.0.0.1, authenticated with the node secret stored in
// config.json. The help text follows ASD-STE100 Simplified Technical English.

#include "Cli.hpp"

#include "Http.hpp"
#include "Library.hpp"
#include "Manual.hpp"
#include "Render.hpp"

namespace rm {
namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
constexpr int kExitNotRunning = 3;

// ------------------------------------------------------------------ output

#ifdef _WIN32
// A GUI-subsystem program has no console of its own. Write to redirected
// handles (pipes and files from scripts or agents) directly; otherwise attach
// to the console of the parent process.
class Output {
public:
    Output() {
        out_ = Resolve(STD_OUTPUT_HANDLE);
        err_ = Resolve(STD_ERROR_HANDLE);
    }
    void Out(std::string_view text) { Write(out_, text); }
    void Err(std::string_view text) { Write(err_ ? err_ : out_, text); }
    // The manual is Chinese. PowerShell decodes a pipe with the code page of
    // its console, so convert the text to it; without a console use UTF-8.
    void Manual(const std::string& text) {
        DWORD mode = 0;
        if (!out_ || GetConsoleMode(out_, &mode)) {
            size_t start = 0;  // one write per line; long writes can fail
            while (start < text.size()) {
                const size_t end = std::min(text.find('\n', start), text.size() - 1) + 1;
                Write(out_, std::string_view(text).substr(start, end - start));
                start = end;
            }
            return;
        }
        if (!attached_) attached_ = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        const UINT page = GetConsoleOutputCP();
        if (page == 0 || page == CP_UTF8) return Write(out_, text);
        const std::wstring wide = Utf8ToWide(text);
        const int size = WideCharToMultiByte(page, 0, wide.data(), static_cast<int>(wide.size()),
                                             nullptr, 0, nullptr, nullptr);
        std::string encoded(static_cast<size_t>(std::max(0, size)), '\0');
        WideCharToMultiByte(page, 0, wide.data(), static_cast<int>(wide.size()),
                            encoded.data(), size, nullptr, nullptr);
        Write(out_, encoded);
    }

private:
    HANDLE Resolve(DWORD which) {
        HANDLE handle = GetStdHandle(which);
        if (handle && handle != INVALID_HANDLE_VALUE &&
            GetFileType(handle) != FILE_TYPE_UNKNOWN)
            return handle;
        if (!attached_) attached_ = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;
        if (!attached_) return nullptr;
        handle = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, 0, nullptr);
        return handle == INVALID_HANDLE_VALUE ? nullptr : handle;
    }

    static void Write(HANDLE handle, std::string_view text) {
        if (!handle) return;
        DWORD mode = 0;
        if (GetConsoleMode(handle, &mode)) {
            const std::wstring wide = Utf8ToWide(std::string(text));
            DWORD written = 0;
            WriteConsoleW(handle, wide.data(), static_cast<DWORD>(wide.size()), &written,
                          nullptr);
            return;
        }
        DWORD written = 0;
        WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    }

    HANDLE out_ = nullptr;
    HANDLE err_ = nullptr;
    bool attached_ = false;
};
#else
class Output {
public:
    void Out(std::string_view text) { Write(stdout, text); }
    void Err(std::string_view text) { Write(stderr, text); }
    void Manual(const std::string& text) { Out(text); }

private:
    static void Write(FILE* stream, std::string_view text) {
        std::fwrite(text.data(), 1, text.size(), stream);
        std::fflush(stream);
    }
};
#endif

// ------------------------------------------------------------------ help

const char* kGeneralHelp = R"(RenderMesh %VERSION%
RenderMesh is a render farm for computers on a local network.
It sends the frames of a project to other computers and collects the images.

USAGE
  RenderMesh.exe
      Start the desktop application.
  RenderMesh.exe <command> [arguments] [options]
      Do one operation, write the result, and stop.

THE COMPLETE MANUAL (Chinese)
  RenderMesh.exe -help
      Show all commands, options, default values, examples, JSON fields and
      common errors.
  RenderMesh.exe <command> -help
      Show the manual of one command, for example "RenderMesh.exe submit -help".
  The options --help, -h, /help and /? operate as -help.

COMMANDS
  help [<command>]    Show this help, or the help for one command.
  version             Show the version of this program.

  Jobs
  inspect <project>   Read a project and examine its external files.
                      This command does not create a job.
  submit <project>    Read a project, make a copy of it, and create a job.
  test <job-id>       Set the frame range of a job and render its test frames.
  start <job-id>      Render all frames of a job after the test frames are complete.
  wait <job-id>       Wait until a job stops its current work.
  jobs                Show all jobs.
  job <job-id>        Show one job and the status of each frame.
  log <job-id>        Show the Blender log of one frame.
  output <job-id>     Show the output folder and the images of a job.
  stop <job-id>|all   Stop a job, or all jobs. Complete frames stay complete.
  resume <job-id>     Render the stopped frames of a job again.
  retry <job-id>      Render the failed frames of a job again.
  priority <job-id>   Change the priority of a job.
  workers <job-id>    Show or change the computers that render a job.
  save <job-id>       Copy the images of a complete job to a folder.
  delete <job-id>     Stop a job and remove its files from the project storage.

  This computer
  pause               Stop all rendering on this computer at once.
  unpause             Let this computer render again.
  serve               Run this computer as a node without the desktop window.
  status              Show this computer and the other computers in the farm.
  settings            Show or change the settings of this computer.
  profiles            Show or change the Blender profiles.
  storage             Show or change where projects and images are stored.
  peers               Show the other computers, or connect to one.
  update              Find or install a new version from another computer.
  contributions       Show the frames that this computer rendered for others.

OPTIONS FOR ALL COMMANDS
  --json              Write the result as one JSON object on one line.
                      Use this option in scripts and agents.
  --data-dir <folder> Use this data folder. The default is the environment
                      variable RENDERMESH_DATA_DIR, or
                      %LOCALAPPDATA%\RenderMesh.
  --port <port>       Connect to the node on this TCP port. Use it only when
                      the node runs with "serve --port". The default is the
                      port in the settings.

EXIT CODES
  0  The operation is complete.
  1  The operation failed. The output gives the cause.
  2  The command or an argument is not correct.
  3  RenderMesh is not running on this computer.
     Start the desktop application or run "RenderMesh.exe serve".

NOTES
  All commands except help, version, inspect and serve send the operation to
  the RenderMesh process on this computer.
  With --json, the key "ok" tells if the operation is complete.
  If "ok" is false, the key "error" gives the cause.
  In cmd.exe, use "start /wait RenderMesh.exe <command>" to see the output
  before the next prompt. In PowerShell, use "RenderMesh.exe <command> | Out-Host".
  Use "RenderMesh.exe help <command>" to see the options of one command.
)";

struct CommandHelp {
    const char* name;
    const char* text;
};

const CommandHelp kCommandHelp[] = {
    {"status", R"(RenderMesh.exe status [--json]
  Show the status of this computer and of the other computers in the farm.
  The output gives the version, the shared state, the idle time, the
  renderer path and the project storage folder of this computer.
  For each other computer, the output gives the address, the version and the
  state. The text output does not show the matching ID.
)"},
    {"jobs", R"(RenderMesh.exe jobs [--json]
  Show all jobs, the newest job first.
  For each job, the output gives the job ID, the stage and the frame counts.
  Stages: uploading, upload_failed, ready, testing, test_completed,
  test_failed, rendering, completed, failed, stopped.
)"},
    {"wait", R"(RenderMesh.exe wait <job-id> [--timeout <seconds>] [--json]
  Wait while a job is in the stage uploading, testing or rendering.
  Exit code 0: the stage is ready, test_completed or completed.
  Exit code 1: the stage is upload_failed, test_failed, failed or stopped, or
  the time is over. The job continues after a timeout.
  --timeout <seconds>  Wait no longer than this time. Without this option, the
                       command waits until the job stops its current work.
)"},
    {"log", R"(RenderMesh.exe log <job-id> --frame <n> [--tail <lines>] [--json]
  Show the Blender log of one frame. While the frame renders, the output is the
  log until now.
  --frame <n>         The frame number.
  --tail <lines>      Show only the last lines.
)"},
    {"output", R"(RenderMesh.exe output <job-id> [--json]
  Show the output folder of a job and the image of each complete frame.
)"},
    {"priority", R"(RenderMesh.exe priority <job-id> high|normal [--json]
  Change the priority of a job. Jobs with high priority get computers first.
  Frames that render now continue.
)"},
    {"workers", R"(RenderMesh.exe workers <job-id> [--add <list>] [--remove <list>]
                        [--retry <list>] [--json]
  Show or change the computers that render a job.
  Without options, the output gives each computer, its state and the cause when
  it cannot render the job or does not get frames now.
  A list contains computer names or node IDs with commas between them. In
  PowerShell, put a list with commas in quotes.
  --add <list>        Let these computers render the job.
  --remove <list>     Do not give new frames to these computers.
  --retry <list>      Examine or copy the project again after a failure, or
                      try a computer again that could not render the job.
)"},
    {"save", R"(RenderMesh.exe save <job-id> <folder> [--json]
  Copy the images of a complete job to a folder. RenderMesh makes a folder for
  the job in it. The original images stay in the output folder.
)"},
    {"settings", R"(RenderMesh.exe settings [--show-matching-id] [--json]
RenderMesh.exe settings set [<options>] [--json]
  Show or change the settings of this computer. The settings page of the
  desktop application uses the same rules.
  --show-matching-id     Show the matching ID. Without this option, the output
                         only tells that the ID is set.
  Options of "settings set":
  --name <name>          The name that other computers see.
  --share on|off         Render frames for other computers. The default is off.
                         A change from on to off has the effect of "pause".
  --idle <seconds>       Accept frames after this time without mouse and
                         keyboard input. Use 1 to 86400. The default is 180.
  --matching-id <id>|new The six digits that connect the computers of a farm.
                         All computers must use the same ID. "new" makes one.
  --blender <path>       The path of blender.exe for the active profile.
  --auto-start on|off    Start the desktop application when you sign in.
  --silent-start on|off  With auto-start, start in the notification area.
)"},
    {"profiles", R"(RenderMesh.exe profiles [--json]
RenderMesh.exe profiles add --name <name> --path <blender.exe> [--json]
RenderMesh.exe profiles edit <id> [--name <name>] [--path <blender.exe>] [--json]
RenderMesh.exe profiles use <id> [--json]
RenderMesh.exe profiles delete <id> [--json]
  Show or change the Blender profiles. New jobs use the active profile.
  "add" makes the new profile active.
)"},
    {"peers", R"(RenderMesh.exe peers [--json]
RenderMesh.exe peers connect <address>:<port> [--json]
  Show the other computers, or connect to one by its IPv4 address. Use this
  command when RenderMesh does not find the computer. The two computers must
  have the same matching ID. The default port of RenderMesh is 8391.
)"},
    {"update", R"(RenderMesh.exe update [--json]
RenderMesh.exe update install [--json]
  Find a new version on the other computers of the farm.
  "install" downloads the program, verifies it, and starts RenderMesh again.
  If the new version does not start, the old version comes back.
  Stop the frames that render on this computer before you install.
  A version with a suffix, for example "0.3.0-nas.4", does not take updates.
)"},
    {"contributions", R"(RenderMesh.exe contributions [--json]
RenderMesh.exe contributions clear <package-id>|all [--json]
  Show the frame packages that this computer rendered for other computers.
  "clear" removes records from the list. It does not remove images.
)"},
    {"job", R"(RenderMesh.exe job <job-id> [--json]
  Show one job and the status of each frame.
  Frame states: pending, dispatching, queued, rendering, completed, failed,
  stopped.
)"},
    {"inspect", R"(RenderMesh.exe inspect <project> [--ignore-warnings] [--json]
  Read a project and examine its external files.
  This command does not create a job and does not change the project.
  The output gives the frame range, the render engine, the output format, the
  missing files and the files that the job copy cannot contain.
  --ignore-warnings   Accept missing files and files that cannot be packed.
  Exit code 0 tells that "submit" can create a job from this project.
)"},
    {"submit", R"(RenderMesh.exe submit <project> [--name <name>] [--ignore-warnings]
                       [--wait] [--json]
  Read a project, make a copy of it, and create a job.
  RenderMesh opens the project one time. It packs external files into the copy
  only when necessary. Files in a "tex" folder next to the project go to the
  other computers in a project bundle.
  After this command, RenderMesh sends the copy to the participating
  computers. Then the job stage changes to "ready".
  In NAS mode, RenderMesh writes the copy to the shared library. Files that are
  already on the NAS stay in their folders. The computers read the project from
  the NAS and do not copy it.
  --name <name>       Use this job name. The default is the project file name.
  --ignore-warnings   Create the job also when files are missing.
                      Make sure that the missing files are not necessary.
  --wait              Wait until the copy is on all participating computers.
)"},
    {"test", R"(RenderMesh.exe test <job-id> [--frames <first>-<last>] [--step <n>]
                     [--package <n>] [--test-frames <list>]
                     [--output <folder>] [--then-start] [--wait]
                     [--timeout <seconds>] [--json]
  Set the frame range of a job and render its test frames.
  Use this command when the job stage is "ready".
  The job then stops in the stage "test_completed" until somebody runs the
  command "start". With --then-start, it does not stop.
  --frames <first>-<last>  Render only these frames.
                           The default is the frame range of the project.
  --step <n>               Render each n-th frame. The default is the step of
                           the project.
  --package <n>            Send n frames to a computer in one package.
                           Use a value from 1 to 20. The default is 5.
  --test-frames <list>     Render these frames first, for example "1,50,100"
                           or "1-3". The default is the first frame. In
                           PowerShell, put a list with commas in quotes.
  --output <folder>        NAS mode only. Write the images below this folder.
                           RenderMesh makes a folder for the job in it.
  --then-start             Render all frames as soon as all test frames are
                           complete. RenderMesh does this itself, also when the
                           script or agent that ran this command is gone.
  --wait                   Wait until the test frames are complete, or with
                           --then-start until the job is complete. The exit
                           code is 1 if a frame failed.
  --timeout <seconds>      Wait no longer than this time.
)"},
    {"start", R"(RenderMesh.exe start <job-id> [--wait] [--timeout <seconds>] [--json]
  Render all frames of a job.
  Use this command when the job stage is "test_completed". In the stage
  "testing", the start follows automatically when all test frames are complete.
  --wait               Wait until the job is complete. The exit code is 1 if a
                       frame failed or the job stopped.
  --timeout <seconds>  Wait no longer than this time.
)"},
    {"stop", R"(RenderMesh.exe stop <job-id>|all [--now] [--json]
  Stop a job on all computers. Complete frames stay complete.
  A computer that renders a frame completes that frame and then stops.
  "all" stops all jobs of this computer that render or wait for a computer.
  Use "resume <job-id>" to continue a job.
  --now               Do not complete the current frames. Blender ends at once
                      on this computer and on other computers with version 0.4.1
                      or later. "resume" renders these frames again.
)"},
    {"pause", R"(RenderMesh.exe pause [--json]
  Stop all rendering on this computer at once. The command does not wait for
  the current frame. The switch at the top left of the window does the same.
  The frames that are not complete go back to their jobs, and other computers
  render them. This is not a failure of the frames.
  This computer then takes no frames, also not from its own jobs, until you run
  "unpause" or open the switch. It stays paused after a restart.
  Jobs of this computer continue on the other computers. Use "stop all --now"
  to stop these jobs too.
)"},
    {"unpause", R"(RenderMesh.exe unpause [--json]
  Let this computer render again after "pause" or after somebody closed the
  switch. The sharing with other computers is as it was before.
)"},
    {"resume", R"(RenderMesh.exe resume <job-id> [--wait] [--timeout <seconds>] [--json]
  Render the stopped frames of a job again.
  --wait and --timeout operate as for the command "start".
)"},
    {"retry", R"(RenderMesh.exe retry <job-id> [--frame <n>] [--wait]
                      [--timeout <seconds>] [--json]
  Render the failed frames of a job again.
  RenderMesh already rendered each of them again 3 times, if possible on
  another computer, before it gave the frame the state "failed".
  --frame <n>          Render only this failed frame again. With --wait, the
                       exit code gives the result of this frame only.
  --wait and --timeout operate as for the command "start".
)"},
    {"delete", R"(RenderMesh.exe delete <job-id> [--json]
  Stop a job and remove its files from the project storage.
  This command does not remove the source project or the rendered images in
  the output folders of the project.
)"},
    {"storage", R"(RenderMesh.exe storage [--json]
RenderMesh.exe storage nas [<folder>] [--json]
RenderMesh.exe storage output [<folder>] [--json]
RenderMesh.exe storage local [--json]
RenderMesh.exe storage check [<folder>] [--json]
RenderMesh.exe storage move <folder> [--json]
  Show or change where this computer stores projects and images.
  storage               Show the current mode and the status of the NAS library.
  storage nas <folder>  Use a folder on a NAS as the shared library. All
                        computers must use the same folder. The folder can have
                        a drive letter or the form \\server\share\folder.
                        If the folder contains other files, RenderMesh uses its
                        subfolder "RenderMesh".
  storage nas           Use the library of the file RenderMesh.company.ini next
                        to the program. This never creates a library.
  storage output <folder>  Write the images of new jobs below this NAS folder.
                        Without a folder, use "outputs" in the shared library.
  storage local         Copy projects to the computers, without a NAS.
  storage check         Examine the NAS library now: connection, permission to
                        write, free space and the computers that use it.
  storage check <folder>  Examine a folder before you select it.
  storage move <folder> Select where this computer stores its local files. The
                        folder must be empty and on a disk of this computer.
                        In NAS mode, the local files are only the temporary
                        files of Blender, frame logs and control files. The
                        projects and the images stay on the NAS. In local mode,
                        they include the copies of the projects.
                        A computer that renders first completes its current
                        frame (local mode: its current package). Then the node
                        stops while the files move, and starts again.
)"},
    {"serve", R"(RenderMesh.exe serve [--port <port>] [--data-dir <folder>]
  Run this computer as a node without the desktop window.
  The node finds other computers, receives jobs and renders frames.
  Press Ctrl+C or stop the process to stop the node.
  Only one RenderMesh process can use a data folder at one time.
  --port <port>       Use this TCP port. The default is 8391.
)"},
    {"version", R"(RenderMesh.exe version [--json]
  Show the version of this program.
)"},
};

std::string GeneralHelp() {
    std::string text = kGeneralHelp;
    const size_t token = text.find("%VERSION%");
    text.replace(token, 9, kRenderMeshAppVersion);
    return PlatformText(std::move(text));
}

// ------------------------------------------------------------------ arguments

struct Arguments {
    std::string command;
    std::vector<std::wstring> positional;
    std::map<std::string, std::wstring> options;
    std::set<std::string> flags;
    bool json = false;
    fs::path dataDir;
    std::wstring error;

    std::wstring Option(const char* name, std::wstring fallback = {}) const {
        auto found = options.find(name);
        return found == options.end() ? fallback : found->second;
    }
};

const std::set<std::string> kValueOptions = {
    "--data-dir", "--name", "--frames", "--step", "--package", "--test-frames", "--port",
    "--output", "--timeout", "--frame", "--tail", "--add", "--remove", "--retry", "--share",
    "--idle", "--matching-id", "--blender", "--auto-start", "--silent-start", "--path"};
const std::set<std::string> kFlagOptions = {
    "--json", "--ignore-warnings", "--wait", "--then-start", "--now",
    "--show-matching-id"};

Arguments Parse(int count, wchar_t** values) {
    Arguments arguments;
    arguments.dataDir = DefaultDataDirectory();
    arguments.command = WideToUtf8(values[1]);
    for (int index = 2; index < count; ++index) {
        const std::string text = WideToUtf8(values[index]);
        if (IsHelpOption(values[index])) {
            arguments.flags.insert("-help");
        } else if (kFlagOptions.contains(text)) {
            arguments.flags.insert(text);
        } else if (kValueOptions.contains(text)) {
            if (index + 1 >= count) {
                arguments.error = L"Option " + std::wstring(values[index]) + L" needs a value.";
                break;
            }
            arguments.options[text] = values[++index];
        } else if (text.starts_with("--")) {
            arguments.error = L"Unknown option: " + std::wstring(values[index]);
            break;
        } else {
            arguments.positional.push_back(values[index]);
        }
    }
    arguments.json = arguments.flags.contains("--json");
    if (auto dir = arguments.options.find("--data-dir"); dir != arguments.options.end())
        // Blender runs with another working directory.
        arguments.dataDir = fs::absolute(dir->second);
    return arguments;
}

bool ParseInt(const std::wstring& text, int& value) {
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of(L"0123456789") != std::wstring::npos)
        return false;
    value = std::stoi(text);
    return true;
}

// ------------------------------------------------------------------ results

class Reporter {
public:
    Reporter(Output& output, bool json) : output_(output), json_(json) {}

    int Success(const json& value, const std::string& text) {
        if (json_) {
            json body = value;
            body["ok"] = true;
            output_.Out(body.dump() + "\n");
        } else {
            output_.Out(PlatformText(text));
        }
        return kExitOk;
    }

    int Failure(int code, const std::string& message, const json& details = json::object()) {
        const std::string error = PlatformText(message);
        if (json_) {
            json body = details;
            body["ok"] = false;
            body["error"] = error;
            body["exit_code"] = code;
            output_.Out(body.dump() + "\n");
        } else {
            output_.Err("Error: " + error + "\n");
        }
        return code;
    }

private:
    Output& output_;
    bool json_;
};

// ------------------------------------------------------------------ local node

class LocalNode {
public:
    LocalNode(const fs::path& dataDir, int port) : dataDir_(dataDir) {
        const fs::path configPath = dataDir / L"config.json";
        if (!fs::is_regular_file(configPath)) return;
        config_ = ConfigStore(dataDir).Load();
        if (port) config_.httpPort = port;
        available_ = true;
    }

    const fs::path& DataDir() const { return dataDir_; }

    bool Configured() const { return available_; }
    const Config& Settings() const { return config_; }

    // Returns false and sets `error` when RenderMesh does not answer.
    bool Call(const char* method, const std::string& path, const json& body,
              json& reply, std::string& error, int& status, time_t timeoutSeconds = 30) {
        http::Client client("127.0.0.1", config_.httpPort);
        client.set_connection_timeout(2);
        client.set_read_timeout(timeoutSeconds);
        client.set_write_timeout(30);
        const http::Headers headers = {{"X-RM-Local-Token", config_.clusterToken}};
        const http::Result result = std::string_view(method) == "GET"
            ? client.Get(path, headers)
            : client.Post(path, headers, body.dump(), "application/json");
        if (!result) {
            error = "RenderMesh does not answer on 127.0.0.1:" +
                std::to_string(config_.httpPort) + " (" + http::to_string(result.error()) + ")";
            return false;
        }
        status = result->status;
        reply = json::parse(result->body, nullptr, false);
        if (status == 401) {
            error = "RenderMesh refused the local request. The data folder belongs to a "
                    "different RenderMesh process.";
            return false;
        }
        if (!reply.is_object()) {
            error = "RenderMesh sent a reply that is not correct (HTTP " +
                std::to_string(status) + "). Update RenderMesh to version " +
                std::string(kRenderMeshAppVersion) + " or later.";
            return false;
        }
        return true;
    }

private:
    fs::path dataDir_;
    Config config_;
    bool available_ = false;
};

std::string FormatTime(int64_t milliseconds) {
    if (milliseconds <= 0) return "-";
    const auto seconds = static_cast<time_t>(milliseconds / 1000);
    const std::tm local = LocalTime(seconds);
    char text[32]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

// The test frames are complete, and somebody has to release the other frames.
bool NeedsStart(const json& job) { return job.value("stage", "") == "test_completed"; }

std::string JobLine(const json& job) {
    return job.value("id", "") + "  " + job.value("stage", "") + "  " +
        std::to_string(job.value("frames_completed", 0)) + "/" +
        std::to_string(job.value("frames_total", 0)) + " frames" +
        (job.value("frames_failed", 0) ? "  failed " +
            std::to_string(job.value("frames_failed", 0)) : std::string{}) +
        "  " + job.value("name", "") + "\n" +
        (job.value("waiting", "").empty() ? std::string{}
            : "    waiting: " + job.value("waiting", "") + "\n") +
        (NeedsStart(job) ? "    next: the other frames start with \"RenderMesh.exe start " +
            job.value("id", "") + "\"\n" : std::string{});
}

std::string JobText(const json& job, bool frames) {
    std::string text =
        "Job:        " + job.value("id", "") + "\n" +
        "Name:       " + job.value("name", "") + "\n" +
        "Stage:      " + job.value("stage", "") + "\n" +
        "Software:   " + job.value("software", "") + " " + job.value("version", "") + " (" +
            job.value("render_engine", "") + ")\n" +
        "Source:     " + job.value("source", "") + "\n" +
        "Frames:     " + std::to_string(job.value("frame_first", 0)) + "-" +
            std::to_string(job.value("frame_last", 0)) + ", " +
            std::to_string(job.value("frames_completed", 0)) + " of " +
            std::to_string(job.value("frames_total", 0)) + " complete, " +
            std::to_string(job.value("frames_failed", 0)) + " failed\n" +
        (job.value("output_directory", "").empty() ? std::string{}
            : "Output:     " + job.value("output_directory", "") + "\n") +
        "Created:    " + FormatTime(job.value("created_at", int64_t{0})) + "\n" +
        (job.value("waiting", "").empty() ? std::string{}
            : "Waiting:    " + job.value("waiting", "") + "\n") +
        (NeedsStart(job) ? "Next:       The test frames are complete. The other frames start with"
            " \"RenderMesh.exe start " + job.value("id", "") + "\".\n"
         : job.value("stage", "") == "testing" && job.value("start_after_test", false)
            ? "Next:       All frames start when the test frames are complete.\n" : std::string{});
    for (const auto& transfer : job.value("transfers", json::array()))
        text += "Copy to:    " + transfer.value("node_name", "") + "  " +
            transfer.value("state", "") + "  " +
            std::to_string(transfer.value("transferred_bytes", uint64_t{0}) >> 20) + "/" +
            std::to_string(transfer.value("total_bytes", uint64_t{0}) >> 20) + " MiB" +
            (transfer.value("error", "").empty() ? "" : "  " + transfer.value("error", "")) +
            "\n";
    if (frames) {
        text += "\nFRAME  STATE        COMPUTER              ERROR\n";
        for (const auto& frame : job.value("frames", json::array())) {
            std::string row = std::to_string(frame.value("frame", 0));
            row.resize(7, ' ');
            std::string state = frame.value("state", "");
            state.resize(13, ' ');
            std::string node = frame.value("node", "");
            if (node.size() < 22) node.resize(22, ' ');
            text += row + state + node + frame.value("error", "") + "\n";
        }
    }
    return text;
}

std::string StorageText(const json& values) {
    std::string company = values.value("company_library", "");
    if (!company.empty()) company = "Company:    " + company + "\n";
    if (const std::string error = values.value("company_library_error", ""); !error.empty())
        company += "Problem:    " + error + "\n";
    if (values.value("storage_mode", "local") != "nas")
        return "Mode:       local\n" + company;
    const json library = values.value("library", json::object());
    const std::string message = library.value("message", "");
    return "Mode:       NAS library\n"
           "Library:    " + library.value("path", "") + "\n" +
        "State:      " + library.value("state", "") +
            (message.empty() ? "" : " - " + message) + "\n" +
        "Free space: " + std::to_string(library.value("free_bytes", uint64_t{0}) >> 30) +
            " GiB\n" +
        "Images:     " + library.value("default_output", "") + "\n" +
        "Local:      " + values.value("project_storage", "") +
            " (temporary files and logs only)\n" + company;
}

std::string PeerLine(const json& peer) {
    return "Peer:       " + peer.value("name", "") + "  " + peer.value("address", "") + "  " +
        peer.value("app_version", "") + "  " +
        (peer.value("share", false) ? "sharing" : "not sharing") +
        (peer.value("renderer_ready", false) ? "" : ", no renderer") +
        (peer.value("library_id", "").empty() ? ""
             : peer.value("library_ready", false) ? ", NAS library" : ", NAS not available") +
        "\n";
}

// ------------------------------------------------------------------ commands

int Inspect(const Arguments& arguments, Reporter& reporter, const fs::path& project) {
    const RenderAdapter* adapter = RenderAdapterForProject(project);
    if (!adapter || !fs::is_regular_file(project))
        return reporter.Failure(kExitUsage, "The project file does not exist or its type is "
                                "not supported: " + WideToUtf8(project.wstring()));
    const Config config = fs::is_regular_file(arguments.dataDir / L"config.json")
        ? ConfigStore(arguments.dataDir).Load() : Config{};
    const fs::path work = fs::temp_directory_path() /
        Utf8ToWide("RenderMesh-inspect-" + NewRandomHex(6));
    LibraryPreparation library;
    if (config.UsesLibrary()) {
        const SharedLibrary shared =
            LibraryAt(config.sharedLibraryPath, config.sharedLibraryId);
        library = {.enabled = true, .root = shared.root, .shareRoot = shared.shareRoot,
                   .jobId = "inspect", .work = work, .assets = {}, .fixedAssets = {},
                   .copies = {}, .unreadable = {}};
    }
    PreflightReport report = adapter->Prepare(
        config, arguments.dataDir, project, work, arguments.flags.contains("--ignore-warnings"),
        nullptr, true, library.enabled ? &library : nullptr);
    std::error_code ignored;
    fs::remove_all(work, ignored);
    json value = PreflightReportToJson(report);
    value.erase("prepared");
    value.erase("prepared_copy");
    if (!report.passed)
        return reporter.Failure(kExitFailed, WideToUtf8(report.summary), value);
    return reporter.Success(value, WideToUtf8(report.summary) + "\n");
}

int Submit(const Arguments& arguments, Reporter& reporter, LocalNode& node,
           const fs::path& project, Output& output) {
    const RenderAdapter* adapter = RenderAdapterForProject(project);
    if (!adapter || !fs::is_regular_file(project))
        return reporter.Failure(kExitUsage, "The project file does not exist or its type is "
                                "not supported: " + WideToUtf8(project.wstring()));
    json status;
    std::string error;
    int code = 0;
    if (!node.Call("GET", "/v5/local/status", {}, status, error, code))
        return reporter.Failure(kExitNotRunning, error);
    // The copy goes to the preflight folder of the node's project storage, so
    // the node can move it into the job folder without copying the data again.
    const fs::path storage = Utf8ToWide(status["node"].value("project_storage", ""));
    const fs::path work = storage / L"preflight" / Utf8ToWide("cli-" + NewRandomHex(6));
    LibraryPreparation library;
    if (status["node"].value("storage_mode", "local") == "nas") {
        json prepared;
        if (!node.Call("POST", "/v5/local/preparation", json::object(), prepared, error, code))
            return reporter.Failure(kExitNotRunning, error);
        if (!prepared.value("ok", false))
            return reporter.Failure(kExitFailed,
                                    prepared.value("error", "The NAS library is not available."));
        library.enabled = true;
        library.jobId = prepared.value("job_id", "");
        library.root = Utf8ToWide(prepared.value("root", ""));
        library.shareRoot = Utf8ToWide(prepared.value("share", ""));
        library.work = Utf8ToWide(prepared.value("work", ""));
    }
    if (!arguments.json) output.Out("Reading the project...\n");
    PreflightReport report = adapter->Prepare(
        node.Settings(), arguments.dataDir, project, work,
        arguments.flags.contains("--ignore-warnings"), nullptr, false,
        library.enabled ? &library : nullptr);
    std::error_code ignored;
    if (!report.passed) {
        fs::remove_all(work, ignored);
        if (library.enabled) RemoveTree(library.work);
        return reporter.Failure(kExitFailed, WideToUtf8(report.summary),
                                {{"report", PreflightReportToJson(report)}});
    }
    if (!arguments.json) output.Out("Creating the job...\n");
    json reply;
    const std::string name = WideToUtf8(arguments.Option("--name", project.stem().wstring()));
    const bool called = node.Call(
        "POST", "/v5/local/jobs", {{"name", name}, {"report", PreflightReportToJson(report)}},
        reply, error, code, 3600);
    fs::remove_all(work, ignored);
    // Gone already when the job was created; the folder became the job.
    if (library.enabled && called) RemoveTree(library.work);
    if (!called) return reporter.Failure(kExitNotRunning, error);
    if (!reply.value("ok", false))
        return reporter.Failure(kExitFailed, reply.value("error", "The job was not created."));
    json job = reply["job"];
    const std::string id = job.value("id", "");
    if (arguments.flags.contains("--wait")) {
        // Wait while the copy goes to the participating computers.
        while (job.value("stage", "") == "uploading") {
            SleepMilliseconds(1000);
            if (!node.Call("GET", "/v5/local/job?id=" + id, {}, reply, error, code))
                return reporter.Failure(kExitNotRunning, error);
            if (!reply.value("ok", false))
                return reporter.Failure(kExitFailed, reply.value("error", "The job is not found."));
            job = reply["job"];
            job.erase("frames");
        }
        if (job.value("stage", "") == "upload_failed")
            return reporter.Failure(kExitFailed, "The copy did not go to all computers.",
                                    {{"job", job}});
    }
    return reporter.Success({{"job", job}, {"report", PreflightReportToJson(report)}},
                            WideToUtf8(report.summary) + "\nJob " + id + " created. Stage: " +
                                job.value("stage", "") + "\n");
}

int StorageCheck(const Arguments& arguments, Reporter& reporter, LocalNode& node);
int StorageMove(const Arguments& arguments, Reporter& reporter, LocalNode& node, Output& output);

int Storage(const Arguments& arguments, Reporter& reporter, LocalNode& node, Output& output) {
    const auto& words = arguments.positional;
    const std::string mode = words.empty() ? "" : WideToUtf8(words.front());
    if (mode == "check" && words.size() <= 2) return StorageCheck(arguments, reporter, node);
    if (mode == "move" && words.size() == 2)
        return StorageMove(arguments, reporter, node, output);
    const bool valid = words.empty() || (mode == "local" && words.size() == 1) ||
        (mode == "nas" && words.size() <= 2) || (mode == "output" && words.size() <= 2);
    if (!valid)
        return reporter.Failure(kExitUsage, "The arguments are not correct. Run "
                                "\"RenderMesh.exe help storage\".");
    json reply;
    std::string error;
    int code = 0;
    const bool called = words.empty()
        ? node.Call("GET", "/v5/local/status", {}, reply, error, code)
        : node.Call("POST", "/v5/local/storage",
                    {{"mode", mode},
                     {"folder", words.size() < 2 ? std::string{}
                          : WideToUtf8(AbsolutePath(words[1]).wstring())}},
                    reply, error, code, 300);
    if (!called) return reporter.Failure(kExitNotRunning, error);
    if (!reply.value("ok", false))
        return reporter.Failure(kExitFailed, reply.value("error", "The operation failed."));
    const json& values = words.empty() ? reply["node"] : reply;
    const json result = {{"storage_mode", values.value("storage_mode", "local")},
                         {"project_storage", values.value("project_storage", "")},
                         {"library", values.value("library", json::object())},
                         {"company_library", values.value("company_library", "")},
                         {"company_library_error", values.value("company_library_error", "")}};
    return reporter.Success(result, StorageText(result));
}

// Polls a job until it is no longer in an active stage. The job itself is not
// changed by a timeout. Writes progress in text mode.
// With `frame`, only the result of that frame counts: other failed frames of the
// job do not make the wait fail.
int WaitForJob(const Arguments& arguments, Reporter& reporter, LocalNode& node,
               const std::string& id, Output& output, json details = json::object(),
               std::optional<int> frame = std::nullopt) {
    int timeout = 0;
    if (const auto value = arguments.Option("--timeout");
        !value.empty() && (!ParseInt(value, timeout) || timeout < 1))
        return reporter.Failure(kExitUsage, "--timeout needs a number of seconds.");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout);
    std::string shown;
    int unanswered = 0;
    for (;;) {
        json reply;
        std::string error;
        int code = 0;
        // The node does not answer for some seconds while an update restarts it.
        if (!node.Call("GET", std::string("/v5/local/job?frames=") + (frame ? "1" : "0") +
                           "&id=" + id, {}, reply, error, code)) {
            if (++unanswered >= 15) return reporter.Failure(kExitNotRunning, error, details);
            SleepMilliseconds(1000);
            continue;
        }
        unanswered = 0;
        if (!reply.value("ok", false))
            return reporter.Failure(kExitFailed, reply.value("error", "The job is not found."));
        json job = reply["job"];
        json single;
        for (const auto& row : job.value("frames", json::array()))
            if (frame && row.value("frame", -1) == *frame) single = row;
        job.erase("frames");
        const std::string stage = job.value("stage", "");
        details["job"] = job;
        if (!single.is_null()) {
            details["frame"] = single;
            const std::string state = single.value("state", "");
            const std::string text = "Frame " + std::to_string(*frame) + ": " + state;
            if (state == "completed")
                return reporter.Success(details, text + "  " + single.value("output", "") + "\n");
            if (state == "failed" || state == "stopped")
                return reporter.Failure(kExitFailed, text + ". " + single.value("error", ""),
                                        details);
        }
        if (!frame && stage != "uploading" && stage != "testing" && stage != "rendering") {
            const bool success =
                stage == "ready" || stage == "test_completed" || stage == "completed";
            if (success) return reporter.Success(details, JobText(job, false));
            const int failed = job.value("frames_failed", 0);
            return reporter.Failure(
                kExitFailed, "The job stage is " + stage +
                    (failed ? ". Failed frames: " + std::to_string(failed) +
                         ". Run \"RenderMesh.exe job " + id + "\" to see the cause" : "") + ".",
                details);
        }
        const std::string progress = stage + " " +
            std::to_string(job.value("frames_completed", 0)) + "/" +
            std::to_string(job.value("frames_total", 0)) +
            (job.value("waiting", "").empty() ? ""
                 : "  waiting: " + job.value("waiting", ""));
        if (!arguments.json && progress != shown) output.Out(progress + "\n");
        shown = progress;
        if (timeout && std::chrono::steady_clock::now() >= deadline)
            return reporter.Failure(kExitFailed, "The time is over. The job continues; its "
                                    "stage is " + stage + ".", details);
        SleepMilliseconds(1000);
    }
}

// Sends a request and reports a refusal. Returns nothing when it failed; the
// exit code is then in `exitCode`.
std::optional<json> Request(LocalNode& node, Reporter& reporter, const char* method,
                            const std::string& path, const json& body, int& exitCode,
                            time_t timeoutSeconds = 60) {
    json reply;
    std::string error;
    int code = 0;
    if (!node.Call(method, path, body, reply, error, code, timeoutSeconds)) {
        exitCode = reporter.Failure(kExitNotRunning, error);
        return std::nullopt;
    }
    if (!reply.value("ok", false)) {
        exitCode = reporter.Failure(kExitFailed, reply.value("error", "The operation failed."));
        return std::nullopt;
    }
    reply.erase("ok");
    return reply;
}

int JobAction(const Arguments& arguments, Reporter& reporter, LocalNode& node,
              const std::string& action, const std::string& id, Output& output) {
    json body = {{"action", action}, {"id", id}};
    int number = 0;
    if (action == "test") {
        const std::wstring frames = arguments.Option("--frames");
        if (!frames.empty()) {
            const size_t dash = frames.find(L'-');
            int first = 0, last = 0;
            if (dash == std::wstring::npos || !ParseInt(frames.substr(0, dash), first) ||
                !ParseInt(frames.substr(dash + 1), last))
                return reporter.Failure(kExitUsage, "--frames needs the form <first>-<last>.");
            body["frame_start"] = first;
            body["frame_end"] = last;
        }
        if (const auto step = arguments.Option("--step"); !step.empty()) {
            if (!ParseInt(step, number) || number < 1)
                return reporter.Failure(kExitUsage, "--step needs a number of 1 or more.");
            body["frame_step"] = number;
        }
        if (const auto package = arguments.Option("--package"); !package.empty()) {
            if (!ParseInt(package, number) || number < 1 || number > 20)
                return reporter.Failure(kExitUsage, "--package needs a number from 1 to 20.");
            body["package_size"] = number;
        }
        if (const auto tests = arguments.Option("--test-frames"); !tests.empty())
            body["test_frames"] = WideToUtf8(tests);
        if (const auto folder = arguments.Option("--output"); !folder.empty())
            body["output"] = WideToUtf8(AbsolutePath(folder).wstring());
        body["start_after_test"] = arguments.flags.contains("--then-start");
    } else if (action == "stop") {
        body["now"] = arguments.flags.contains("--now");
    } else if (action == "retry") {
        if (const auto frame = arguments.Option("--frame"); !frame.empty()) {
            if (!ParseInt(frame, number))
                return reporter.Failure(kExitUsage, "--frame needs a frame number.");
            body["action"] = "retry_frame";
            body["frame"] = number;
        }
    } else if (action == "priority") {
        const std::string value = WideToUtf8(arguments.positional[1]);
        if (value != "high" && value != "normal")
            return reporter.Failure(kExitUsage, "The priority is \"high\" or \"normal\".");
        body["high"] = value == "high";
    } else if (action == "save") {
        body["destination"] = WideToUtf8(fs::absolute(arguments.positional[1]).wstring());
    }
    int exitCode = 0;
    auto reply = Request(node, reporter, "POST", "/v5/local/job-action", body, exitCode,
                         action == "save" ? 86400 : 120);
    if (!reply) return exitCode;
    if (action == "delete") return reporter.Success(*reply, "Job " + id + " deleted.\n");
    const std::string notice = reply->value("notice", "");
    if (notice.empty()) reply->erase("notice");
    if (arguments.flags.contains("--wait"))
        return WaitForJob(arguments, reporter, node, id, output,
                          notice.empty() ? json::object() : json{{"notice", notice}},
                          body.contains("frame") ? std::optional(number) : std::nullopt);
    return reporter.Success(*reply, JobText((*reply)["job"], false) +
                            (notice.empty() ? "" : notice + "\n"));
}

int FrameLog(const Arguments& arguments, Reporter& reporter, LocalNode& node,
             const std::string& id) {
    int frame = 0, tail = 0;
    if (!ParseInt(arguments.Option("--frame"), frame))
        return reporter.Failure(kExitUsage, "The command \"log\" needs --frame <n>.");
    if (const auto lines = arguments.Option("--tail");
        !lines.empty() && (!ParseInt(lines, tail) || tail < 1))
        return reporter.Failure(kExitUsage, "--tail needs a number of lines.");
    int exitCode = 0;
    auto reply = Request(node, reporter, "GET", "/v5/local/frame-log?id=" + id + "&frame=" +
                             std::to_string(frame), {}, exitCode);
    if (!reply) return exitCode;
    std::string text = reply->value("log", "");
    if (tail) {
        size_t start = text.size();
        while (start > 0 && text[start - 1] == '\n') --start;
        for (int line = 0; line < tail && start != std::string::npos && start > 0; ++line)
            start = text.rfind('\n', start - 1);
        text = start == std::string::npos ? text : text.substr(start ? start + 1 : 0);
        (*reply)["log"] = text;
    }
    const std::string error = reply->value("error", "");
    return reporter.Success(
        *reply, "Frame " + std::to_string(frame) + ": " + reply->value("state", "") + "  " +
            reply->value("node", "") + "\n" + (error.empty() ? "" : "Error: " + error + "\n") +
            (text.empty() ? "There is no log for this frame.\n" : "\n" + text + "\n"));
}

int JobOutput(Reporter& reporter, LocalNode& node, const std::string& id) {
    int exitCode = 0;
    auto reply = Request(node, reporter, "GET", "/v5/local/job?id=" + id, {}, exitCode);
    if (!reply) return exitCode;
    const json& job = (*reply)["job"];
    json frames = json::array();
    std::string text = "Folder:     " + job.value("output_directory", "") + "\n";
    for (const auto& frame : job.value("frames", json::array())) {
        if (frame.value("output", "").empty()) continue;
        frames.push_back({{"frame", frame.value("frame", 0)},
                          {"output", frame.value("output", "")},
                          {"artifacts", frame.value("artifacts", json::array())}});
        text += std::to_string(frame.value("frame", 0)) + "  " + frame.value("output", "") + "\n";
        for (const auto& path : frame.value("artifacts", json::array()))
            text += "    " + path.get<std::string>() + "\n";
    }
    if (frames.empty()) text += "There are no complete frames.\n";
    return reporter.Success({{"job_id", id}, {"stage", job.value("stage", "")},
                             {"output_directory", job.value("output_directory", "")},
                             {"frames", std::move(frames)}}, text);
}

std::vector<std::string> SplitList(const std::wstring& text) {
    std::vector<std::string> values;
    std::string current;
    for (const char ch : WideToUtf8(text) + ",") {
        if (ch != ',') {
            current.push_back(ch);
            continue;
        }
        while (!current.empty() && current.front() == ' ') current.erase(0, 1);
        while (!current.empty() && current.back() == ' ') current.pop_back();
        if (!current.empty()) values.push_back(current);
        current.clear();
    }
    return values;
}

int Workers(const Arguments& arguments, Reporter& reporter, LocalNode& node,
            const std::string& id) {
    int exitCode = 0;
    auto reply = Request(node, reporter, "GET", "/v5/local/job-workers?id=" + id, {}, exitCode);
    if (!reply) return exitCode;
    const json known = (*reply)["workers"];
    std::string problem;
    auto resolve = [&](const char* option) {
        std::vector<std::string> ids;
        for (const auto& value : SplitList(arguments.Option(option))) {
            std::vector<std::string> matches;
            for (const auto& row : known)
                if (row.value("node_id", "") == value || row.value("name", "") == value)
                    matches.push_back(row.value("node_id", ""));
            if (matches.size() == 1) ids.push_back(matches.front());
            else if (problem.empty())
                problem = matches.empty()
                    ? "There is no computer \"" + value + "\"."
                    : "More than one computer has the name \"" + value + "\". Use the node ID.";
        }
        return ids;
    };
    const auto added = resolve("--add"), removed = resolve("--remove"),
               retried = resolve("--retry");
    if (!problem.empty()) return reporter.Failure(kExitUsage, problem, *reply);
    if (!added.empty() || !removed.empty() || !retried.empty()) {
        json body = {{"id", id}, {"retry", retried}};
        if (!added.empty() || !removed.empty()) {
            std::set<std::string> selected(added.begin(), added.end());
            for (const auto& row : known)
                if (row.value("selected", false)) selected.insert(row.value("node_id", ""));
            for (const auto& value : removed) selected.erase(value);
            body["workers"] = selected;
        }
        reply = Request(node, reporter, "POST", "/v5/local/job-workers", body, exitCode);
        if (!reply) return exitCode;
    }
    std::string text;
    for (const auto& row : (*reply)["workers"])
        text += std::string(row.value("selected", false) ? "* " : "  ") + row.value("name", "") +
            "  " + row.value("node_id", "") + "  " + row.value("state", "") +
            (row.value("detail", "").empty() ? "" : "  " + row.value("detail", "")) +
            (row.value("dispatch_detail", "").empty() ? ""
                 : "  " + row.value("dispatch", "") + ": " + row.value("dispatch_detail", "")) +
            "\n";
    if (text.empty()) text = "No other computers found. This computer renders the job.\n";
    else text += "* renders this job\n";
    return reporter.Success(*reply, text);
}

bool ParseSwitch(const std::wstring& text, bool& value) {
    value = text == L"on";
    return value || text == L"off";
}

std::string SettingsText(const json& settings) {
    auto onOff = [&](const char* key) {
        return std::string(settings.value(key, false) ? "on" : "off");
    };
    return "Name:         " + settings.value("name", "") + "\n" +
        "Sharing:      " + onOff("share") + "\n" +
        "Idle time:    " + std::to_string(settings.value("idle_after_seconds", 0)) + " s\n" +
        "Matching ID:  " + (settings.contains("matching_id")
            ? settings.value("matching_id", "")
            : std::string("set (use --show-matching-id to see it)")) +
            (settings.value("pairing_pending", false) ? ", waiting for pairing" : "") + "\n" +
        "Blender:      " + (settings.value("blender_path", "").empty()
            ? std::string("not found") : settings.value("blender_path", "")) + "\n" +
        "Auto-start:   " + onOff("auto_start") +
            (settings.value("silent_auto_start", false) ? ", silent" : "") + "\n" +
        "Storage:      " + (settings.value("storage_mode", "") == "nas"
            ? "NAS library; temporary files and logs in " : "local, ") +
            settings.value("project_storage", "") + "\n" +
        "Ports:        TCP " + std::to_string(settings.value("http_port", 0)) + ", UDP " +
            std::to_string(settings.value("discovery_port", 0)) + "\n";
}

int Settings(const Arguments& arguments, Reporter& reporter, LocalNode& node) {
    const auto& words = arguments.positional;
    if (words.size() > 1 || (words.size() == 1 && words[0] != L"set"))
        return reporter.Failure(kExitUsage, "Use \"settings\" or \"settings set <options>\".");
    int exitCode = 0;
    if (words.empty()) {
        auto reply = Request(node, reporter, "GET",
                             arguments.flags.contains("--show-matching-id")
                                 ? "/v5/local/settings?matching_id=1" : "/v5/local/settings",
                             {}, exitCode);
        if (!reply) return exitCode;
        return reporter.Success({{"settings", (*reply)["settings"]}},
                                SettingsText((*reply)["settings"]));
    }
    json body = json::object();
    for (const auto& [option, key] : {std::pair{"--name", "name"},
                                      std::pair{"--matching-id", "matching_id"}})
        if (const auto value = arguments.Option(option); !value.empty())
            body[key] = WideToUtf8(value);
    if (const auto value = arguments.Option("--blender"); !value.empty())
        body["blender_path"] = WideToUtf8(fs::absolute(value).wstring());
    for (const auto& [option, key] : {std::pair{"--share", "share"},
                                      std::pair{"--auto-start", "auto_start"},
                                      std::pair{"--silent-start", "silent_auto_start"}}) {
        const auto text = arguments.Option(option);
        bool value = false;
        if (text.empty()) continue;
        if (!ParseSwitch(text, value))
            return reporter.Failure(kExitUsage, std::string(option) + " needs \"on\" or \"off\".");
        body[key] = value;
    }
    if (const auto value = arguments.Option("--idle"); !value.empty()) {
        int seconds = 0;
        if (!ParseInt(value, seconds))
            return reporter.Failure(kExitUsage, "--idle needs a number of seconds.");
        body["idle_after_seconds"] = seconds;
    }
    if (body.empty())
        return reporter.Failure(kExitUsage, "\"settings set\" needs one option or more. Run "
                                "\"RenderMesh.exe help settings\".");
    auto reply = Request(node, reporter, "POST", "/v5/local/settings", body, exitCode);
    if (!reply) return exitCode;
    return reporter.Success(*reply, SettingsText((*reply)["settings"]));
}

int Profiles(const Arguments& arguments, Reporter& reporter, LocalNode& node) {
    const auto& words = arguments.positional;
    const std::string action = words.empty() ? "" : WideToUtf8(words[0]);
    const bool needsId = action == "edit" || action == "use" || action == "delete";
    const std::wstring name = arguments.Option("--name"), path = arguments.Option("--path");
    if ((!words.empty() && !needsId && action != "add") ||
        words.size() != (words.empty() ? 0u : needsId ? 2u : 1u) ||
        (action == "add" && (name.empty() || path.empty())) ||
        (action == "edit" && name.empty() && path.empty()))
        return reporter.Failure(kExitUsage, "The arguments are not correct. Run "
                                "\"RenderMesh.exe help profiles\".");
    int exitCode = 0;
    json body = {{"action", action}, {"id", needsId ? WideToUtf8(words[1]) : std::string{}}};
    if (!name.empty()) body["name"] = WideToUtf8(name);
    if (!path.empty()) body["path"] = WideToUtf8(fs::absolute(path).wstring());
    auto reply = words.empty()
        ? Request(node, reporter, "GET", "/v5/local/settings", {}, exitCode)
        : Request(node, reporter, "POST", "/v5/local/profiles", body, exitCode);
    if (!reply) return exitCode;
    json result = {{"profiles", (*reply)["profiles"]}};
    if (reply->contains("id")) result["id"] = (*reply)["id"];
    std::string text;
    for (const auto& row : result["profiles"])
        text += std::string(row.value("active", false) ? "* " : "  ") + row.value("id", "") +
            "  " + row.value("name", "") + "  " + row.value("path", "") + "\n";
    return reporter.Success(result, text + "* active profile\n");
}

int Peers(const Arguments& arguments, Reporter& reporter, LocalNode& node) {
    const auto& words = arguments.positional;
    int exitCode = 0;
    if (!words.empty()) {
        if (words[0] != L"connect" || words.size() != 2)
            return reporter.Failure(kExitUsage, "Use \"peers\" or \"peers connect "
                                    "<address>:<port>\".");
        auto reply = Request(node, reporter, "POST", "/v5/local/peers",
                             {{"endpoint", WideToUtf8(words[1])}}, exitCode);
        if (!reply) return exitCode;
        return reporter.Success(*reply, reply->value("message", "") + "\n");
    }
    auto reply = Request(node, reporter, "GET", "/v5/local/status", {}, exitCode);
    if (!reply) return exitCode;
    std::string text;
    for (const auto& peer : (*reply)["peers"]) text += PeerLine(peer);
    if (text.empty()) text = "No other computers found.\n";
    return reporter.Success({{"peers", (*reply)["peers"]}}, text);
}

int Update(const Arguments& arguments, Reporter& reporter, LocalNode& node, Output& output) {
    const auto& words = arguments.positional;
    if (words.size() > 1 || (words.size() == 1 && words[0] != L"install"))
        return reporter.Failure(kExitUsage, "Use \"update\" or \"update install\".");
    const bool install = !words.empty();
    if (install && !arguments.json) output.Out("Downloading and verifying the update...\n");
    int exitCode = 0;
    auto reply = Request(node, reporter, "POST", "/v5/local/update", {{"install", install}},
                         exitCode, 900);
    if (!reply) return exitCode;
    const std::string current = reply->value("current_version", "");
    if (!reply->value("available", false)) {
        const std::string text = "Version " + current + ". No new version found.\n";
        return install ? reporter.Failure(kExitFailed, "No new version found.", *reply)
                       : reporter.Success(*reply, text);
    }
    const std::string version = reply->value("version", "");
    if (!install)
        return reporter.Success(*reply, "Version " + current + ". Version " + version +
                                " is available from " + reply->value("from", "") + ".\n");
    // The program replaces itself and starts again with the same options.
    for (int attempt = 0; attempt < 90; ++attempt) {
        SleepMilliseconds(1000);
        json status;
        std::string error;
        int code = 0;
        if (!node.Call("GET", "/v5/local/status", {}, status, error, code) ||
            !status.contains("node") || status["node"].value("version", "") != version)
            continue;
        (*reply)["current_version"] = version;
        (*reply)["installed"] = true;
        return reporter.Success(*reply, "Version " + version + " is installed.\n");
    }
    return reporter.Failure(kExitFailed, "The new version did not answer. Read the log in the "
                            "data folder.", *reply);
}

int Contributions(const Arguments& arguments, Reporter& reporter, LocalNode& node) {
    const auto& words = arguments.positional;
    int exitCode = 0;
    std::optional<json> reply;
    if (words.empty()) {
        reply = Request(node, reporter, "GET", "/v5/local/contributions", {}, exitCode);
    } else {
        if (words[0] != L"clear" || words.size() != 2)
            return reporter.Failure(kExitUsage, "Use \"contributions\" or \"contributions clear "
                                    "<package-id>|all\".");
        const std::string id = WideToUtf8(words[1]);
        const json body = id == "all" ? json{{"all", true}}
                                      : json{{"package_ids", json::array({id})}};
        reply = Request(node, reporter, "POST", "/v5/local/contributions", body, exitCode);
    }
    if (!reply) return exitCode;
    std::string text;
    for (const auto& row : (*reply)["contributions"])
        text += row.value("package_id", "") + "  " + row.value("state", "") + "  " +
            std::to_string(row.value("completed_frames", json::array()).size()) + "/" +
            std::to_string(row.value("frames", json::array()).size()) + " frames  " +
            row.value("job_name", "") + "  from " + row.value("origin", "") + "  " +
            FormatTime(row.value("ended_at", int64_t{0})) + "\n";
    if (text.empty()) text = "There are no contributions.\n";
    return reporter.Success(*reply, text);
}

int StorageCheck(const Arguments& arguments, Reporter& reporter, LocalNode& node) {
    const auto& words = arguments.positional;
    int exitCode = 0;
    auto reply = Request(node, reporter, "POST", "/v5/local/storage-check",
                         {{"folder", words.size() < 2 ? std::string{}
                               : WideToUtf8(AbsolutePath(words[1]).wstring())}}, exitCode, 300);
    if (!reply) return exitCode;
    std::string text = "Folder:     " + reply->value("path", "") + "\n" +
        "Library:    " + (reply->value("library_id", "").empty()
            ? std::string("none yet") : reply->value("library_id", "")) + "\n" +
        "Free space: " + std::to_string(reply->value("free_bytes", uint64_t{0}) >> 30) +
            " GiB\nThis computer can read and write the folder.\n";
    for (const auto& row : reply->value("computers", json::array()))
        text += "Computer:   " + row.value("name", "") + "  " + row.value("version", "") +
            "  " + FormatTime(row.value("seen_at", int64_t{0})) + "\n";
    return reporter.Success(*reply, text);
}

// The node stops while its files move. It writes the progress to a file.
int StorageMove(const Arguments& arguments, Reporter& reporter, LocalNode& node,
                Output& output) {
    const std::string folder =
        WideToUtf8(fs::absolute(arguments.positional[1]).wstring());
    int exitCode = 0;
    if (!Request(node, reporter, "POST", "/v5/local/storage-move", {{"folder", folder}},
                 exitCode))
        return exitCode;
    int shown = -1;
    bool waiting = false;
    for (;;) {
        SleepMilliseconds(500);
        const json state = json::parse(
            ReadFileText(node.DataDir() / L"storage-move.json"), nullptr, false);
        if (!state.is_object()) continue;
        const std::string name = state.value("state", "");
        const std::string message = state.value("message", "");
        if (name == "done")
            return reporter.Success({{"project_storage", folder}, {"message", message}},
                                    message + "\n");
        if (name == "failed") return reporter.Failure(kExitFailed, message);
        if (!ProcessIsRunning(state.value("process", uint32_t{0})))
            return reporter.Failure(kExitFailed, "RenderMesh stopped while the files moved. The "
                                    "old folder is still in use.");
        if (!message.empty()) {
            if (!arguments.json && !waiting)
                output.Out("Waiting until this computer completes its current work.\n");
            waiting = true;
            continue;
        }
        const int percent = state.value("percent", 0);
        if (!arguments.json && percent != shown) output.Out(std::to_string(percent) + " %\n");
        shown = percent;
    }
}

}  // namespace

bool IsHelpOption(const std::wstring& argument) {
    return argument == L"-help" || argument == L"--help" || argument == L"-h" ||
        argument == L"/help" || argument == L"/?";
}

bool IsCommandLineCommand(const std::wstring& argument) {
    // Every first argument that is not an option of the desktop application
    // is a command; unknown commands fail with exit code 2 instead of
    // silently opening a window.
    return IsHelpOption(argument) || argument == L"--version" || (!argument.empty() && argument[0] != L'-' &&
                                     argument != L"serve");
}

int RunCommandLine(int count, wchar_t** values) {
    Output output;
    Arguments arguments = Parse(count, values);
    Reporter reporter(output, arguments.json);
    const std::string& command = arguments.command;
    const bool wholeManual = IsHelpOption(values[1]);
    if (wholeManual || arguments.flags.contains("-help")) {
        // "-help submit" and "submit -help" are the same.
        const std::string topic = !wholeManual ? command
            : arguments.positional.empty() ? std::string{}
                                           : WideToUtf8(arguments.positional.front());
        const std::string text = PlatformText(ManualText(topic));
        if (text.empty())
            return reporter.Failure(kExitUsage, "There is no command \"" + topic + "\".");
        if (arguments.json) return reporter.Success({{"help", text}}, text);
        output.Manual(text);
        return kExitOk;
    }
    if (!arguments.error.empty())
        return reporter.Failure(kExitUsage, WideToUtf8(arguments.error));
    if (command == "help") {
        if (!arguments.positional.empty()) {
            const std::string topic = WideToUtf8(arguments.positional.front());
            for (const auto& entry : kCommandHelp)
                if (topic == entry.name) {
                    const std::string text = PlatformText(entry.text);
                    return reporter.Success({{"help", text}}, text);
                }
            return reporter.Failure(kExitUsage, "There is no command \"" + topic + "\".");
        }
        const std::string text = GeneralHelp();
        return reporter.Success({{"help", text}}, text);
    }
    if (command == "version" || command == "--version")
        return reporter.Success({{"version", kRenderMeshAppVersion}},
                                std::string("RenderMesh ") + kRenderMeshAppVersion + "\n");
    // Number of arguments; -1 for commands that have their own subcommands.
    static const std::map<std::string, int> known = {
        {"status", 0}, {"jobs", 0}, {"job", 1}, {"inspect", 1}, {"submit", 1}, {"test", 1},
        {"start", 1}, {"stop", 1}, {"resume", 1}, {"retry", 1}, {"delete", 1}, {"wait", 1},
        {"log", 1}, {"output", 1}, {"workers", 1}, {"priority", 2}, {"save", 2},
        {"storage", -1}, {"settings", -1}, {"profiles", -1}, {"peers", -1}, {"update", -1},
        {"contributions", -1}, {"pause", 0}, {"unpause", 0}};
    const auto expected = known.find(command);
    if (expected == known.end())
        return reporter.Failure(kExitUsage, "There is no command \"" + command +
                                "\". Run \"RenderMesh.exe help\".");
    if (expected->second == 0 && !arguments.positional.empty())
        return reporter.Failure(kExitUsage, "The command \"" + command +
                                "\" does not use arguments.");
    if (expected->second > 0 &&
        arguments.positional.size() != static_cast<size_t>(expected->second))
        return reporter.Failure(kExitUsage, "The command \"" + command + "\" needs " +
                                (expected->second == 1 ? "one argument" : "two arguments") +
                                ". Run \"RenderMesh.exe help " + command + "\".");
    int port = 0;
    if (const auto text = arguments.Option("--port");
        !text.empty() && (!ParseInt(text, port) || port < 1024 || port > 65535))
        return reporter.Failure(kExitUsage, "--port needs a number from 1024 to 65535.");
    InitializeLogging(arguments.dataDir);
    if (command == "inspect")
        return Inspect(arguments, reporter, fs::absolute(arguments.positional.front()));

    LocalNode node(arguments.dataDir, port);
    if (!node.Configured())
        return reporter.Failure(kExitNotRunning, "RenderMesh has no data in " +
                                WideToUtf8(arguments.dataDir.wstring()) +
                                ". Start RenderMesh one time on this computer.");
    if (command == "storage") return Storage(arguments, reporter, node, output);
    if (command == "settings") return Settings(arguments, reporter, node);
    if (command == "profiles") return Profiles(arguments, reporter, node);
    if (command == "peers") return Peers(arguments, reporter, node);
    if (command == "update") return Update(arguments, reporter, node, output);
    if (command == "contributions") return Contributions(arguments, reporter, node);
    if (command == "submit")
        return Submit(arguments, reporter, node, fs::absolute(arguments.positional.front()),
                      output);
    json reply;
    std::string error;
    int code = 0;
    if (command == "status") {
        if (!node.Call("GET", "/v5/local/status", {}, reply, error, code))
            return reporter.Failure(kExitNotRunning, error);
        reply.erase("ok");
        const json& self = reply["node"];
        std::string text =
            "Computer:   " + self.value("name", "") + " (" + self.value("id", "") + ")\n" +
            "Version:    " + self.value("version", "") + "\n" +
            "Matching ID set" +
                (self.value("pairing_pending", false) ? " (waiting for pairing)" : "") + "\n" +
            "Sharing:    " + (self.value("share", false) ? "on"
                : self.value("paused", false) ? "off, rendering is paused" : "off") + ", idle " +
                std::to_string(self.value("idle_seconds", 0)) + " s of " +
                std::to_string(self.value("idle_after_seconds", 0)) + " s\n" +
            "Renderer:   " + (self.value("renderer_ready", false)
                ? self.value("renderer_path", "") : std::string("not found")) + "\n" +
            (self.value("storage_mode", "local") == "nas"
                ? std::string{} : "Storage:    " + self.value("project_storage", "") + "\n") +
            StorageText(self);
        for (const auto& peer : reply["peers"])
            text += PeerLine(peer);
        if (reply["peers"].empty()) text += "Peer:       none found\n";
        return reporter.Success(reply, text);
    }
    if (command == "pause" || command == "unpause") {
        int exitCode = 0;
        auto result = Request(node, reporter, "POST", "/v5/local/rendering",
                              {{"paused", command == "pause"}}, exitCode);
        if (!result) return exitCode;
        if (command == "unpause")
            return reporter.Success(*result, "This computer can render again.\n");
        if (result->value("rendering", false))
            return reporter.Failure(kExitFailed, "This computer takes no new frames, but the "
                                    "current work did not end in 10 seconds.");
        return reporter.Success(*result, "This computer stopped rendering. Its frames went back "
                                "to their jobs.\n");
    }
    if (command == "jobs") {
        if (!node.Call("GET", "/v5/local/jobs", {}, reply, error, code))
            return reporter.Failure(kExitNotRunning, error);
        reply.erase("ok");
        std::string text;
        for (const auto& job : reply["jobs"]) text += JobLine(job);
        if (text.empty()) text = "There are no jobs.\n";
        return reporter.Success(reply, text);
    }
    const std::string id = WideToUtf8(arguments.positional.front());
    if (command == "job") {
        if (!node.Call("GET", "/v5/local/job?id=" + id, {}, reply, error, code))
            return reporter.Failure(kExitNotRunning, error);
        if (!reply.value("ok", false))
            return reporter.Failure(kExitFailed, reply.value("error", "The job is not found."));
        reply.erase("ok");
        return reporter.Success(reply, JobText(reply["job"], true));
    }
    if (command == "wait") return WaitForJob(arguments, reporter, node, id, output);
    if (command == "log") return FrameLog(arguments, reporter, node, id);
    if (command == "output") return JobOutput(reporter, node, id);
    if (command == "workers") return Workers(arguments, reporter, node, id);
    if (command == "stop" && id == "all") {
        int exitCode = 0;
        auto jobs = Request(node, reporter, "GET", "/v5/local/jobs", {}, exitCode);
        if (!jobs) return exitCode;
        json stopped = json::array();
        std::string text;
        for (const auto& job : (*jobs)["jobs"]) {
            const std::string stage = job.value("stage", "");
            if (stage != "testing" && stage != "rendering") continue;
            if (!Request(node, reporter, "POST", "/v5/local/job-action",
                         {{"action", "stop"}, {"id", job.value("id", "")},
                          {"now", arguments.flags.contains("--now")}}, exitCode, 120))
                return exitCode;
            stopped.push_back(job.value("id", ""));
            text += "Stopped:    " + job.value("id", "") + "  " + job.value("name", "") + "\n";
        }
        return reporter.Success({{"stopped", stopped}},
                                text.empty() ? "No job renders.\n" : text);
    }
    return JobAction(arguments, reporter, node, command, id, output);
}

}  // namespace rm
