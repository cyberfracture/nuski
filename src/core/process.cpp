#include "nuski/core/process.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
extern char** environ;
#endif
#endif

namespace nuski::core {
namespace {

using Path = std::filesystem::path;
using Arguments = Process::Arguments;
using Overrides = Process::Environment;

bool validVariable(const Overrides::value_type& entry) {
    const auto& [key, value] = entry;
    return !key.empty() && key.find_first_of("=\0", 0, 2) == std::string::npos
        && (!value || value->find('\0') == std::string::npos);
}

bool validate(const Path& executable, const Arguments& arguments, const Overrides& environment,
              std::string* error) {
    if (error) error->clear();
    if (executable.empty() || executable.native().find(Path::value_type{}) != Path::string_type::npos) {
        if (error) *error = "Invalid executable path";
        return false;
    }
    const auto validArgument = [](const std::string& value) { return value.find('\0') == std::string::npos; };
    if (std::ranges::all_of(arguments, validArgument) && std::ranges::all_of(environment, validVariable))
        return true;
    if (error) *error = "Invalid process arguments or environment overrides";
    return false;
}

#ifdef _WIN32
void systemError(std::string* error, DWORD code = GetLastError()) {
    if (error) *error = std::system_category().message(static_cast<int>(code));
}

std::optional<std::wstring> wide(std::string_view utf8) {
    if (utf8.empty()) return std::wstring{};
    if (utf8.size() > INT_MAX) return std::nullopt;
    const auto bytes = static_cast<int>(utf8.size());
    const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, nullptr, 0);
    if (!size) return std::nullopt;
    std::wstring result(size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, result.data(), size))
        return std::nullopt;
    return result;
}

void appendArgument(std::wstring& command, std::wstring_view arg) {
    command += L'"';
    std::size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        command.append(c == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        backslashes = 0;
        command += c;
    }
    command.append(2 * backslashes, L'\\');
    command += L'"';
}

std::optional<std::wstring> commandLine(const Path& executable, const Arguments& arguments) {
    std::wstring command;
    // The CRT parses argv[0] separately and strips its enclosing quotes.
    command += L'"' + executable.native() + L'"';
    for (const auto& arg : arguments) {
        auto text = wide(arg);
        if (!text) return std::nullopt;
        command += L' ';
        appendArgument(command, *text);
    }
    return command;
}

struct KeyOrder {
    bool operator()(const std::wstring& lhs, const std::wstring& rhs) const {
        return CompareStringOrdinal(lhs.c_str(), -1, rhs.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

using Environment = std::map<std::wstring, std::wstring, KeyOrder>;

struct InheritedEnvironment {
    wchar_t* text = GetEnvironmentStringsW();
    ~InheritedEnvironment() { if (text) FreeEnvironmentStringsW(text); }
};

std::optional<Environment> makeEnvironment(const Overrides& overrides, std::string* error) {
    InheritedEnvironment inherited;
    if (!inherited.text) {
        systemError(error);
        return std::nullopt;
    }
    Environment result;
    for (const wchar_t* cursor = inherited.text; *cursor;) {
        const std::wstring_view entry(cursor);
        const auto equals = entry.find(L'=', 1);
        if (equals != std::wstring_view::npos)
            result.emplace(entry.substr(0, equals), entry.substr(equals + 1));
        cursor += entry.size() + 1;
    }
    for (const auto& [name, value] : overrides) {
        const auto key = wide(name);
        const auto text = wide(value.value_or(""));
        if (!key || !text) {
            if (error) *error = "Environment overrides must contain valid UTF-8";
            return std::nullopt;
        }
        if (value) result.insert_or_assign(*key, *text);
        else result.erase(*key);
    }
    return result;
}

std::wstring environmentBlock(const Environment& environment) {
    std::wstring block;
    for (const auto& [key, value] : environment) {
        block += key + L'=' + value;
        block += L'\0';
    }
    if (block.empty()) block += L'\0';
    block += L'\0';
    return block;
}

std::optional<Path> executableAt(Path executable) {
    if (!executable.has_extension()) executable += L".exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(executable, error)) return std::nullopt;
    auto absolute = std::filesystem::absolute(executable, error);
    if (error) return std::nullopt;
    return absolute;
}

std::wstring_view stripQuotes(std::wstring_view directory) {
    if (directory.size() >= 2 && directory.front() == L'"' && directory.back() == L'"')
        return directory.substr(1, directory.size() - 2);
    return directory;
}

std::optional<Path> resolveExecutable(const Path& executable, const Environment& environment) {
    if (auto resolved = executableAt(executable)) return resolved;
    if (executable.has_parent_path() || executable.has_root_path()) return std::nullopt;
    const auto search = environment.find(L"PATH");
    if (search == environment.end()) return std::nullopt;
    std::wstring_view remaining(search->second);
    for (;;) {
        const auto end = remaining.find(L';');
        const auto directory = stripQuotes(remaining.substr(0, end));
        if (auto result = executableAt(Path(directory) / executable)) return result;
        if (end == std::wstring_view::npos) return std::nullopt;
        remaining.remove_prefix(end + 1);
    }
}

HANDLE launch(const Path& executable, const Arguments& arguments, const Overrides& overrides,
              bool detached, std::string* error) {
    auto environment = makeEnvironment(overrides, error);
    if (!environment) return nullptr;
    const auto application = resolveExecutable(executable, *environment);
    if (!application) {
        systemError(error, ERROR_FILE_NOT_FOUND);
        return nullptr;
    }
    auto command = commandLine(*application, arguments);
    if (!command) {
        if (error) *error = "Process arguments must contain valid UTF-8";
        return nullptr;
    }
    auto block = environmentBlock(*environment);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    DWORD flags = CREATE_UNICODE_ENVIRONMENT;
    if (detached) flags |= DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    if (!CreateProcessW(application->c_str(), command->data(), nullptr, nullptr, FALSE, flags,
                        block.data(), nullptr, &startup, &child)) {
        systemError(error);
        return nullptr;
    }
    CloseHandle(child.hThread);
    return child.hProcess;
}

std::optional<int> waitChild(HANDLE process, std::string* error) {
    DWORD status = 0;
    const bool exited = WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0
        && GetExitCodeProcess(process, &status);
    const auto code = GetLastError();
    CloseHandle(process);
    if (exited) return static_cast<int>(status);
    systemError(error, code);
    return std::nullopt;
}

bool releaseChild(HANDLE process, std::string*) {
    CloseHandle(process);
    return true;
}
#else
void systemError(std::string* error, int code) {
    if (error) *error = std::generic_category().message(code);
}

using Environment = std::map<std::string, std::string>;

char** inheritedEnvironment() {
#ifdef __APPLE__
    return *_NSGetEnviron();
#else
    return environ;
#endif
}

Environment makeEnvironment(const Overrides& overrides) {
    Environment result;
    for (char** entry = inheritedEnvironment(); entry && *entry; ++entry) {
        const std::string_view variable(*entry);
        const auto equals = variable.find('=');
        if (equals != std::string_view::npos)
            result.emplace(variable.substr(0, equals), variable.substr(equals + 1));
    }
    for (const auto& [key, value] : overrides) {
        if (value) result.insert_or_assign(key, *value);
        else result.erase(key);
    }
    return result;
}

std::vector<char*> pointers(std::vector<std::string>& strings) {
    std::vector<char*> result;
    result.reserve(strings.size() + 1);
    for (auto& value : strings) result.push_back(value.data());
    result.push_back(nullptr);
    return result;
}

class SpawnActions {
    posix_spawn_file_actions_t actions_{};

public:
    SpawnActions() : status(posix_spawn_file_actions_init(&actions_)) {}
    ~SpawnActions() { if (!status) posix_spawn_file_actions_destroy(&actions_); }

    int redirect() {
        for (int fd = 0; fd <= 2; ++fd) {
            const auto flags = fd == 0 ? O_RDONLY : O_WRONLY;
            const auto code = posix_spawn_file_actions_addopen(&actions_, fd, "/dev/null", flags, 0);
            if (code) return code;
        }
        return 0;
    }

    const posix_spawn_file_actions_t* get() const { return &actions_; }
    const int status;
};

class SpawnAttributes {
    posix_spawnattr_t attributes_{};

public:
    SpawnAttributes() : status(posix_spawnattr_init(&attributes_)) {}
    ~SpawnAttributes() { if (!status) posix_spawnattr_destroy(&attributes_); }

    int detach() {
#ifdef POSIX_SPAWN_SETSID
        return posix_spawnattr_setflags(&attributes_, POSIX_SPAWN_SETSID);
#else
        const auto code = posix_spawnattr_setpgroup(&attributes_, 0);
        if (code) return code;
        return posix_spawnattr_setflags(&attributes_, POSIX_SPAWN_SETPGROUP);
#endif
    }

    const posix_spawnattr_t* get() const { return &attributes_; }
    const int status;
};

std::string_view executableSearchPath(const Environment& environment) {
    const auto path = environment.find("PATH");
    return path == environment.end() ? std::string_view("/bin:/usr/bin") : path->second;
}

template<class Spawn>
int spawnWithPath(const Path& executable, std::string_view remaining, Spawn spawn) {
    if (executable.has_parent_path()) return spawn(executable.c_str());
    int error = ENOENT;
    for (;;) {
        const auto end = remaining.find(':');
        const auto candidate = Path(remaining.substr(0, end)) / executable;
        const auto code = spawn(candidate.c_str());
        if (code == EACCES) error = code;
        else if (code != ENOENT && code != ENOTDIR) return code;
        if (end == std::string_view::npos) return error;
        remaining.remove_prefix(end + 1);
    }
}

int configureDetached(SpawnActions& actions, SpawnAttributes& attributes) {
    if (actions.status) return actions.status;
    if (attributes.status) return attributes.status;
    if (const auto code = actions.redirect()) return code;
    return attributes.detach();
}

pid_t launch(const Path& executable, const Arguments& arguments, const Overrides& overrides,
             bool detached, std::string* error) {
    const auto environment = makeEnvironment(overrides);
    std::vector<std::string> entries;
    entries.reserve(environment.size());
    for (const auto& [key, value] : environment) entries.push_back(key + '=' + value);
    auto envp = pointers(entries);
    std::vector<std::string> argv{executable.native()};
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    auto args = pointers(argv);
    SpawnActions actions;
    SpawnAttributes attributes;
    if (detached) {
        if (const auto code = configureDetached(actions, attributes)) {
            systemError(error, code);
            return 0;
        }
    }
    pid_t child = 0;
    const auto code = spawnWithPath(executable, executableSearchPath(environment), [&](const char* path) {
        return posix_spawn(&child, path, detached ? actions.get() : nullptr,
                           detached ? attributes.get() : nullptr, args.data(), envp.data());
    });
    if (!code) return child;
    systemError(error, code);
    return 0;
}

std::optional<int> waitChild(pid_t child, std::string* error) {
    int status = 0;
    pid_t result;
    do { result = ::waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
    if (result < 0) {
        systemError(error, errno);
        return std::nullopt;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    if (error) *error = "Unexpected child process status";
    return std::nullopt;
}

bool releaseChild(pid_t child, std::string* error) {
    try {
        std::thread([child] { waitChild(child, nullptr); }).detach();
    } catch (const std::system_error& failure) {
        ::kill(child, SIGKILL);
        waitChild(child, nullptr);
        if (error) *error = failure.what();
        return false;
    }
    return true;
}
#endif

} // namespace

bool Process::spawnDetached(const Path& executable, const Arguments& arguments,
                            const Environment& environment, std::string* error) {
    if (!validate(executable, arguments, environment, error)) return false;
    const auto child = launch(executable, arguments, environment, true, error);
    return child && releaseChild(child, error);
}

std::optional<int> Process::run(const Path& executable, const Arguments& arguments,
                                const Environment& environment, std::string* error) {
    if (!validate(executable, arguments, environment, error)) return std::nullopt;
    const auto child = launch(executable, arguments, environment, false, error);
    if (!child) return std::nullopt;
    return waitChild(child, error);
}

} // namespace nuski::core
