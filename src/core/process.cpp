// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/process.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>
#include <limits>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mutex>
#include <windows.h>
#else
#include <condition_variable>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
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
using Overrides = Process::Environment;
using Clock = std::chrono::steady_clock;

bool validVariable(const Overrides::value_type& entry) {
    const auto& [key, value] = entry;
    return !key.empty() && key.find_first_of("=\0", 0, 2) == std::string::npos
        && (!value || value->find('\0') == std::string::npos);
}

bool hasNull(const Path& path) {
    return path.native().find(Path::value_type{}) != Path::string_type::npos;
}

bool validate(const Path& executable, const Process::Arguments& arguments, const Overrides& environment,
              std::string* error) {
    if (error) error->clear();
    if (executable.empty() || hasNull(executable)) {
        if (error) *error = "Invalid executable path";
        return false;
    }
    const auto validArgument = [](const std::string& value) { return value.find('\0') == std::string::npos; };
    if (std::ranges::all_of(arguments, validArgument) && std::ranges::all_of(environment, validVariable))
        return true;
    if (error) *error = "Invalid process arguments or environment overrides";
    return false;
}

bool validate(const ProcessSpec& spec, std::string* error) {
    if (!validate(spec.executable, spec.arguments, spec.environment, error)) return false;
    if (!spec.workingDirectory.empty() && hasNull(spec.workingDirectory)) {
        if (error) *error = "Invalid working directory";
        return false;
    }
    return true;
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

std::optional<std::wstring> commandLine(const Path& executable, const Process::Arguments& arguments) {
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

using EnvironmentMap = std::map<std::wstring, std::wstring, KeyOrder>;

struct InheritedEnvironment {
    wchar_t* text = GetEnvironmentStringsW();
    ~InheritedEnvironment() { if (text) FreeEnvironmentStringsW(text); }
};

EnvironmentMap parseEnvironment(const wchar_t* cursor) {
    EnvironmentMap result;
    while (*cursor) {
        const std::wstring_view entry(cursor);
        const auto equals = entry.find(L'=', 1);
        if (equals != std::wstring_view::npos)
            result.emplace(entry.substr(0, equals), entry.substr(equals + 1));
        cursor += entry.size() + 1;
    }
    return result;
}

std::optional<EnvironmentMap> makeEnvironment(const Overrides& overrides, std::string* error) {
    InheritedEnvironment inherited;
    if (!inherited.text) {
        systemError(error);
        return std::nullopt;
    }
    auto result = parseEnvironment(inherited.text);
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

std::wstring environmentBlock(const EnvironmentMap& environment) {
    std::wstring block;
    for (const auto& [key, value] : environment) {
        block += key + L'=' + value;
        block += L'\0';
    }
    if (block.empty()) block += L'\0';
    block += L'\0';
    return block;
}

std::optional<Path> regularAbsolute(const Path& candidate) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(candidate, error)) return std::nullopt;
    auto absolute = std::filesystem::absolute(candidate, error);
    return error ? std::nullopt : std::optional<Path>(std::move(absolute));
}

std::wstring_view pathExtValue(const EnvironmentMap& environment) {
    const auto it = environment.find(L"PATHEXT");
    if (it != environment.end() && !it->second.empty()) return it->second;
    return L".COM;.EXE;.BAT;.CMD";
}

std::optional<Path> executableAt(const Path& executable, const EnvironmentMap& environment) {
    if (auto exact = regularAbsolute(executable)) return exact;
    auto remaining = pathExtValue(environment);
    for (;;) {
        const auto end = remaining.find(L';');
        const auto suffix = remaining.substr(0, end);
        if (suffix.starts_with(L'.')) {
            auto candidate = executable;
            candidate += suffix;
            if (auto match = regularAbsolute(candidate)) return match;
        }
        if (end == std::wstring_view::npos) return std::nullopt;
        remaining.remove_prefix(end + 1);
    }
}

std::wstring_view stripQuotes(std::wstring_view directory) {
    if (directory.size() >= 2 && directory.front() == L'"' && directory.back() == L'"')
        return directory.substr(1, directory.size() - 2);
    return directory;
}

std::optional<Path> resolveExecutable(const Path& executable, const EnvironmentMap& environment) {
    if (auto resolved = executableAt(executable, environment)) return resolved;
    if (executable.has_parent_path() || executable.has_root_path()) return std::nullopt;
    const auto search = environment.find(L"PATH");
    if (search == environment.end()) return std::nullopt;
    std::wstring_view remaining(search->second);
    for (;;) {
        const auto end = remaining.find(L';');
        const auto directory = stripQuotes(remaining.substr(0, end));
        if (auto result = executableAt(Path(directory) / executable, environment)) return result;
        if (end == std::wstring_view::npos) return std::nullopt;
        remaining.remove_prefix(end + 1);
    }
}

class WinHandle {
public:
    explicit WinHandle(HANDLE value = nullptr) : value_(value) {}
    ~WinHandle() { close(); }
    WinHandle(const WinHandle&) = delete;
    WinHandle& operator=(const WinHandle&) = delete;
    WinHandle(WinHandle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    WinHandle& operator=(WinHandle&& other) noexcept {
        if (this != &other) {
            close();
            value_ = std::exchange(other.value_, nullptr);
        }
        return *this;
    }

    void reset(HANDLE value) {
        close();
        value_ = value;
    }

    void close() noexcept {
        if (value_) CloseHandle(value_);
        value_ = nullptr;
    }

    [[nodiscard]] HANDLE get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }

private:
    HANDLE value_;
};

class StartupAttributeList {
public:
    StartupAttributeList() = default;
    StartupAttributeList(const StartupAttributeList&) = delete;
    StartupAttributeList& operator=(const StartupAttributeList&) = delete;
    ~StartupAttributeList() {
        if (list_) DeleteProcThreadAttributeList(list_);
    }

    bool init(HANDLE* handles, std::size_t count, std::string* error) {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (bytes == 0) {
            systemError(error);
            return false;
        }
        storage_.resize(bytes);
        list_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!InitializeProcThreadAttributeList(list_, 1, 0, &bytes)) {
            list_ = nullptr;
            systemError(error);
            return false;
        }
        if (!UpdateProcThreadAttribute(list_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                       count * sizeof(HANDLE), nullptr, nullptr)) {
            systemError(error);
            return false;
        }
        return true;
    }

    [[nodiscard]] LPPROC_THREAD_ATTRIBUTE_LIST get() const noexcept { return list_; }

private:
    std::vector<unsigned char> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST list_ = nullptr;
};

WinHandle createKillOnCloseJob(std::string* error) {
    WinHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                         &info, sizeof(info))) {
        systemError(error);
        return WinHandle{};
    }
    return job;
}

STARTUPINFOW startupFor(HANDLE standardInput, HANDLE standardOutput, HANDLE standardError) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = standardInput;
    startup.hStdOutput = standardOutput;
    startup.hStdError = standardError;
    return startup;
}

DWORD creationFlags(bool detached, bool redirect, bool suspended) {
    DWORD flags = CREATE_UNICODE_ENVIRONMENT;
    if (detached) flags |= DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    else flags |= CREATE_NO_WINDOW;
    if (redirect) flags |= EXTENDED_STARTUPINFO_PRESENT;
    if (suspended) flags |= CREATE_SUSPENDED;
    return flags;
}

bool spawnWindowsProcess(const wchar_t* app, wchar_t* cmd, bool detached, bool redirect,
                         bool suspended, wchar_t* envBlock, const wchar_t* workingDirectory,
                         HANDLE standardInput, HANDLE standardOutput, HANDLE standardError,
                         PROCESS_INFORMATION& child, std::string* error) {
    const DWORD flags = creationFlags(detached, redirect, suspended);
    if (!redirect) {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (CreateProcessW(app, cmd, nullptr, nullptr, FALSE, flags, envBlock, workingDirectory,
                           &startup, &child)) {
            return true;
        }
        systemError(error);
        return false;
    }
    HANDLE inherited[3] = {standardInput, standardOutput, standardError};
    StartupAttributeList attrList;
    if (!attrList.init(inherited, 3, error)) return false;
    STARTUPINFOEXW startupEx{};
    startupEx.StartupInfo = startupFor(standardInput, standardOutput, standardError);
    startupEx.StartupInfo.cb = sizeof(startupEx);
    startupEx.lpAttributeList = attrList.get();
    if (CreateProcessW(app, cmd, nullptr, nullptr, TRUE, flags, envBlock, workingDirectory,
                       &startupEx.StartupInfo, &child)) {
        return true;
    }
    systemError(error);
    return false;
}

HANDLE startWindowsChild(const PROCESS_INFORMATION& child, HANDLE job, std::string* error) {
    WinHandle thread(child.hThread);
    if (!job) return child.hProcess;
    if (AssignProcessToJobObject(job, child.hProcess) && ResumeThread(thread.get()) != DWORD(-1))
        return child.hProcess;

    const auto code = GetLastError();
    WinHandle process(child.hProcess);
    if (TerminateProcess(process.get(), 1)) WaitForSingleObject(process.get(), INFINITE);
    systemError(error, code);
    return nullptr;
}

HANDLE launch(const Path& executable, const Process::Arguments& arguments, const Overrides& overrides,
              bool detached, std::string* error, HANDLE standardInput = nullptr,
              HANDLE standardOutput = nullptr, HANDLE standardError = nullptr,
              const wchar_t* workingDirectory = nullptr, HANDLE job = nullptr) {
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
    const bool redirect = standardInput != nullptr;
    const bool suspended = job != nullptr;
    PROCESS_INFORMATION child{};
    if (!spawnWindowsProcess(application->c_str(), command->data(), detached, redirect, suspended,
                             block.data(), workingDirectory, standardInput, standardOutput,
                             standardError, child, error)) {
        return nullptr;
    }
    return startWindowsChild(child, job, error);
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

bool createPipePair(WinHandle& readEnd, WinHandle& writeEnd, bool inheritRead,
                    std::string* error) {
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE readHandle = nullptr;
    HANDLE writeHandle = nullptr;
    if (!CreatePipe(&readHandle, &writeHandle, &security, 0)) {
        systemError(error);
        return false;
    }
    readEnd.reset(readHandle);
    writeEnd.reset(writeHandle);
    const HANDLE parentEnd = inheritRead ? writeHandle : readHandle;
    if (!SetHandleInformation(parentEnd, HANDLE_FLAG_INHERIT, 0)) {
        systemError(error);
        return false;
    }
    return true;
}

struct WindowsCapture {
    explicit WindowsCapture(std::size_t bytes) : cap(bytes) {}
    const std::size_t cap;
    std::mutex mutex;
    std::size_t captured = 0;
};

void appendWindowsCapture(WindowsCapture& capture, std::string& output,
                          const char* bytes, DWORD count) {
    std::lock_guard lock(capture.mutex);
    const auto used = std::min(capture.captured, capture.cap);
    const auto keep = std::min<std::size_t>(count, capture.cap - used);
    output.append(bytes, keep);
    capture.captured += keep;
}

void readWindowsPipe(HANDLE pipe, std::string& output, WindowsCapture& capture) {
    std::array<char, 8192> bytes{};
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || count == 0)
            return;
        appendWindowsCapture(capture, output, bytes.data(), count);
    }
}

void writeWindowsPipe(WinHandle pipe, std::string_view bytes) {
    constexpr std::size_t maxChunk = 64u << 20;
    while (!bytes.empty()) {
        const auto chunk = static_cast<DWORD>(std::min(bytes.size(), maxChunk));
        DWORD count = 0;
        if (!WriteFile(pipe.get(), bytes.data(), chunk, &count, nullptr) || count == 0)
            return;
        bytes.remove_prefix(count);
    }
}

struct WindowsThreads {
    std::thread stdoutReader;
    std::thread stderrReader;
    std::thread stdinWriter;

    void join() noexcept {
        if (stdoutReader.joinable()) stdoutReader.join();
        if (stderrReader.joinable()) stderrReader.join();
        if (stdinWriter.joinable()) stdinWriter.join();
    }
};

bool startWindowsThreads(WindowsThreads& threads, WinHandle& input, HANDLE output, HANDLE errorPipe,
                         std::string_view inputBytes, ProcessOutput& result,
                         WindowsCapture& capture, std::string* error) {
    try {
        threads.stdoutReader = std::thread(readWindowsPipe, output, std::ref(result.stdoutData),
                                           std::ref(capture));
        threads.stderrReader = std::thread(readWindowsPipe, errorPipe, std::ref(result.stderrData),
                                           std::ref(capture));
        if (inputBytes.empty()) {
            input.close();
        } else {
            threads.stdinWriter = std::thread(writeWindowsPipe, std::move(input), inputBytes);
        }
    } catch (const std::system_error& failure) {
        input.close();
        if (error) *error = failure.what();
        return false;
    }
    return true;
}

bool waitWindowsProcess(HANDLE process, HANDLE job, int timeoutMs, bool& timedOut,
                        std::string* error) {
    const auto wait = WaitForSingleObject(process, timeoutMs < 0 ? INFINITE : DWORD(timeoutMs));
    if (wait == WAIT_OBJECT_0) return true;
    if (wait != WAIT_TIMEOUT) {
        systemError(error);
        return false;
    }
    timedOut = true;
    if (job) TerminateJobObject(job, 1);
    TerminateProcess(process, 1);
    if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0) return true;
    systemError(error);
    return false;
}

void abandonWindowsProcess(HANDLE process, HANDLE job) noexcept {
    if (job) TerminateJobObject(job, 1);
    TerminateProcess(process, 1);
    WaitForSingleObject(process, INFINITE);
}

struct WindowsPipes {
    WinHandle inputRead, inputWrite, outputRead, outputWrite, errorRead, errorWrite;

    bool create(std::string* error) {
        return createPipePair(inputRead, inputWrite, true, error) &&
               createPipePair(outputRead, outputWrite, false, error) &&
               createPipePair(errorRead, errorWrite, false, error);
    }

    WinHandle spawn(const ProcessSpec& spec, HANDLE job, std::string* error) {
        const auto directory = spec.workingDirectory.empty() ? nullptr : spec.workingDirectory.c_str();
        WinHandle process(launch(spec.executable, spec.arguments, spec.environment, false, error,
                                 inputRead.get(), outputWrite.get(), errorWrite.get(), directory, job));
        inputRead.close();
        outputWrite.close();
        errorWrite.close();
        return process;
    }
};

std::optional<ProcessOutput> execWindows(const ProcessSpec& spec, std::string* error) {
    WindowsPipes pipes;
    if (!pipes.create(error)) return std::nullopt;
    auto job = createKillOnCloseJob(error);
    if (!job) return std::nullopt;
    auto process = pipes.spawn(spec, job.get(), error);
    if (!process) return std::nullopt;

    ProcessOutput result;
    WindowsCapture capture(spec.maxOutputBytes);
    WindowsThreads threads;
    if (!startWindowsThreads(threads, pipes.inputWrite, pipes.outputRead.get(), pipes.errorRead.get(),
                             spec.stdinData, result, capture, error)) {
        abandonWindowsProcess(process.get(), job.get());
        job.close();
        threads.join();
        return std::nullopt;
    }
    if (!waitWindowsProcess(process.get(), job.get(), spec.timeoutMs, result.timedOut, error)) {
        abandonWindowsProcess(process.get(), job.get());
        job.close();
        threads.join();
        return std::nullopt;
    }
    job.close();
    threads.join();
    DWORD status = 0;
    if (!GetExitCodeProcess(process.get(), &status)) {
        systemError(error);
        return std::nullopt;
    }
    result.exitCode = static_cast<int>(status);
    return result;
}
#else
void systemError(std::string* error, int code) {
    if (error) *error = std::generic_category().message(code);
}

using EnvironmentMap = std::map<std::string, std::string>;

char** inheritedEnvironment() {
#ifdef __APPLE__
    return *_NSGetEnviron();
#else
    return environ;
#endif
}

EnvironmentMap makeEnvironment(const Overrides& overrides) {
    EnvironmentMap result;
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

std::string_view executableSearchPath(const EnvironmentMap& environment) {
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

struct PosixArguments {
    std::vector<std::string> entries;
    std::vector<std::string> argv;
    std::vector<char*> envp;
    std::vector<char*> args;

    PosixArguments(const Path& executable, const Process::Arguments& arguments,
                   const EnvironmentMap& environment) : argv{executable.native()} {
        entries.reserve(environment.size());
        for (const auto& [key, value] : environment) entries.push_back(key + '=' + value);
        argv.insert(argv.end(), arguments.begin(), arguments.end());
        envp = pointers(entries);
        args = pointers(argv);
    }
};

pid_t launch(const Path& executable, const Process::Arguments& arguments, const Overrides& overrides,
             bool detached, std::string* error) {
    const auto environment = makeEnvironment(overrides);
    const PosixArguments storage(executable, arguments, environment);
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
                           detached ? attributes.get() : nullptr, storage.args.data(), storage.envp.data());
    });
    if (!code) return child;
    systemError(error, code);
    return 0;
}

std::optional<int> decodeStatus(int status, std::string* error) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    if (error) *error = "Unexpected child process status";
    return std::nullopt;
}

std::optional<int> waitChild(pid_t child, std::string* error) {
    int status = 0;
    pid_t result;
    do { result = ::waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
    if (result < 0) {
        systemError(error, errno);
        return std::nullopt;
    }
    return decodeStatus(status, error);
}

class DetachedReaper {
public:
    static DetachedReaper& instance() {
        static DetachedReaper reaper;
        return reaper;
    }

    bool add(pid_t child, std::string* error) {
        std::lock_guard lock(mutex_);
        if (stopping_) {
            if (error) *error = "Detached process reaper is shutting down";
            return false;
        }
        if (worker_.joinable() && !running_) worker_.join();
        children_.push_back(child);
        if (running_) return true;
        try {
            worker_ = std::thread([this] { reap(); });
        } catch (const std::system_error& failure) {
            children_.pop_back();
            if (error) *error = failure.what();
            return false;
        }
        running_ = true;
        return true;
    }

    ~DetachedReaper() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        condition_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

private:
    void scanLocked() {
        for (std::size_t i = 0; i < children_.size();) {
            int status = 0;
            pid_t result;
            do {
                result = ::waitpid(children_[i], &status, WNOHANG);
            } while (result < 0 && errno == EINTR);
            if (result == children_[i] || (result < 0 && errno == ECHILD)) {
                children_.erase(children_.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    void reap() {
        std::unique_lock lock(mutex_);
        for (;;) {
            if (stopping_) break;
            scanLocked();
            if (children_.empty()) break;
            condition_.wait_for(lock, std::chrono::milliseconds(5));
        }
        running_ = false;
        condition_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable condition_;
    std::vector<pid_t> children_;
    std::thread worker_;
    bool running_ = false;
    bool stopping_ = false;
};

bool releaseChild(pid_t child, std::string* error) {
    if (DetachedReaper::instance().add(child, error)) return true;
    ::kill(child, SIGKILL);
    waitChild(child, nullptr);
    return false;
}

class Fd {
public:
    explicit Fd(int value = -1) : value_(value) {}
    ~Fd() { close(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : value_(std::exchange(other.value_, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) {
            close();
            value_ = std::exchange(other.value_, -1);
        }
        return *this;
    }

    void reset(int value) {
        close();
        value_ = value;
    }

    int release() noexcept { return std::exchange(value_, -1); }
    void close() noexcept {
        if (value_ >= 0) ::close(value_);
        value_ = -1;
    }

    [[nodiscard]] int get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ >= 0; }

private:
    int value_;
};

struct PipePair {
    Fd readEnd;
    Fd writeEnd;
};

struct ExecPipes {
    PipePair input;
    PipePair output;
    PipePair error;
    PipePair launch;
};

bool makePipe(PipePair& pipe, std::string* error) {
    int ends[2] = {-1, -1};
#ifdef __linux__
    if (::pipe2(ends, O_CLOEXEC) == -1) {
        systemError(error, errno);
        return false;
    }
    pipe.readEnd.reset(ends[0]);
    pipe.writeEnd.reset(ends[1]);
    return true;
#else
    if (::pipe(ends) == -1) {
        systemError(error, errno);
        return false;
    }
    pipe.readEnd.reset(ends[0]);
    pipe.writeEnd.reset(ends[1]);
    if (::fcntl(ends[0], F_SETFD, FD_CLOEXEC) == -1 ||
        ::fcntl(ends[1], F_SETFD, FD_CLOEXEC) == -1) {
        systemError(error, errno);
        return false;
    }
    return true;
#endif
}

bool makeExecPipes(ExecPipes& pipes, std::string* error) {
    return makePipe(pipes.input, error) && makePipe(pipes.output, error) &&
           makePipe(pipes.error, error) && makePipe(pipes.launch, error);
}

bool makeNonblocking(int fd, std::string* error) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags != -1 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1) return true;
    systemError(error, errno);
    return false;
}

bool disablePipeSigpipe(int fd, std::string* error) {
#ifdef F_SETNOSIGPIPE
    if (::fcntl(fd, F_SETNOSIGPIPE, 1) == -1) {
        systemError(error, errno);
        return false;
    }
#else
    (void)fd;
    (void)error;
#endif
    return true;
}

bool configureExecPipes(ExecPipes& pipes, std::string* error) {
    return makeNonblocking(pipes.input.writeEnd.get(), error) &&
           disablePipeSigpipe(pipes.input.writeEnd.get(), error) &&
           makeNonblocking(pipes.output.readEnd.get(), error) &&
           makeNonblocking(pipes.error.readEnd.get(), error) &&
           makeNonblocking(pipes.launch.readEnd.get(), error);
}

struct ExecutableResolution {
    std::string path;
    int error = 0;
};

bool isExecutableFile(const Path& candidate) {
    struct stat info{};
    return ::stat(candidate.c_str(), &info) == 0 && !S_ISDIR(info.st_mode) &&
           ::access(candidate.c_str(), X_OK) == 0;
}

ExecutableResolution absoluteExecutable(const Path& candidate) {
    std::error_code error;
    auto path = std::filesystem::absolute(candidate, error);
    return {path.native(), error.value()};
}

ExecutableResolution resolveExecutable(const Path& executable, const EnvironmentMap& environment) {
    if (executable.has_parent_path()) return absoluteExecutable(executable);
    const auto searchPath = executableSearchPath(environment);
    int failure = ENOENT;
    std::string_view remaining(searchPath);
    for (;;) {
        const auto end = remaining.find(':');
        const auto directory = remaining.substr(0, end);
        const auto candidate = Path(directory.empty() ? "." : directory) / executable;
        if (isExecutableFile(candidate)) return absoluteExecutable(candidate);
        if (errno == EACCES) failure = EACCES;
        if (end == std::string_view::npos) return {{}, failure};
        remaining.remove_prefix(end + 1);
    }
}

struct ChildLaunch {
    int inputRead;
    int inputWrite;
    int outputRead;
    int outputWrite;
    int errorRead;
    int errorWrite;
    int launchRead;
    int launchWrite;
    const char* directory;
    const char* path;
    char* const* arguments;
    char* const* environment;
};

void writeChildError(int fd, int code) noexcept {
    const auto* bytes = reinterpret_cast<const char*>(&code);
    std::size_t left = sizeof(code);
    while (left != 0) {
        const auto written = ::write(fd, bytes, left);
        if (written > 0) {
            bytes += written;
            left -= static_cast<std::size_t>(written);
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

bool liftAboveStdio(int& fd) noexcept {
    if (fd >= 3) return true;
    int moved = -1;
    do { moved = ::fcntl(fd, F_DUPFD_CLOEXEC, 3); } while (moved < 0 && errno == EINTR);
    if (moved < 0) return false;
    ::close(fd);
    fd = moved;
    return true;
}

bool moveFd(int fd, int target) noexcept {
    if (fd == target) return ::fcntl(fd, F_SETFD, 0) != -1;
    int rc = -1;
    do { rc = ::dup2(fd, target); } while (rc < 0 && errno == EINTR);
    if (rc < 0) return false;
    ::close(fd);
    return true;
}

bool setupChildFds(ChildLaunch& launch) noexcept {
    if (!liftAboveStdio(launch.inputRead) || !liftAboveStdio(launch.outputWrite) ||
        !liftAboveStdio(launch.errorWrite) || !liftAboveStdio(launch.launchWrite)) {
        return false;
    }
    return moveFd(launch.inputRead, STDIN_FILENO) &&
           moveFd(launch.outputWrite, STDOUT_FILENO) &&
           moveFd(launch.errorWrite, STDERR_FILENO);
}

[[noreturn]] void execChild(ChildLaunch launch) noexcept {
    (void)::setpgid(0, 0);
    ::close(launch.inputWrite);
    ::close(launch.outputRead);
    ::close(launch.errorRead);
    ::close(launch.launchRead);
    int failure = 0;
    if (!setupChildFds(launch)) {
        failure = errno;
    } else if (launch.directory && ::chdir(launch.directory) == -1) {
        failure = errno;
    } else {
        ::execve(launch.path, launch.arguments, launch.environment);
        failure = errno;
    }
    writeChildError(launch.launchWrite, failure);
    ::_exit(127);
}

ssize_t pipeWrite(int fd, std::string_view bytes) {
#ifdef F_SETNOSIGPIPE
    return ::write(fd, bytes.data(), bytes.size());
#else
    sigset_t set;
    sigset_t old;
    sigset_t pending;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &set, &old);
    sigpending(&pending);
    const bool alreadyPending = sigismember(&pending, SIGPIPE) == 1;
    const auto written = ::write(fd, bytes.data(), bytes.size());
    const int error = errno;
    if (written < 0 && error == EPIPE && !alreadyPending) {
        const timespec zeroTs{0, 0};
        while (::sigtimedwait(&set, nullptr, &zeroTs) < 0 && errno == EINTR) {}
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    errno = error;
    return written;
#endif
}

struct CaptureState {
    Fd input;
    Fd output;
    Fd error;
    std::string_view inputData;
    std::size_t inputOffset = 0;
    std::size_t captured = 0;
    std::size_t cap = 0;
    pid_t child = 0;
    bool childRunning = true;
    bool timedOut = false;
    int status = 0;
    Clock::time_point deadline = Clock::time_point::max();
};

bool captureHasFd(const CaptureState& state) {
    return static_cast<bool>(state.input) || static_cast<bool>(state.output) ||
           static_cast<bool>(state.error);
}

bool captureActive(const CaptureState& state) {
    return state.childRunning || captureHasFd(state);
}

bool captureExpired(const CaptureState& state) {
    return state.deadline != Clock::time_point::max() && Clock::now() >= state.deadline;
}

int captureTimeout(const CaptureState& state) {
    if (state.deadline == Clock::time_point::max()) return captureHasFd(state) ? -1 : 5;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(state.deadline - Clock::now()).count();
    const auto clamped = std::clamp<decltype(left)>(left, 0, std::numeric_limits<int>::max());
    const auto bounded = static_cast<int>(clamped);
    return captureHasFd(state) ? bounded : std::min(bounded, 5);
}

std::array<pollfd, 3> capturePollFds(const CaptureState& state) {
    return {{{state.input.get(), POLLOUT, 0},
             {state.output.get(), POLLIN, 0},
             {state.error.get(), POLLIN, 0}}};
}

bool waitCaptureChild(CaptureState& state, int options, std::string* error) {
    if (!state.childRunning) return true;
    int status = 0;
    pid_t result;
    do {
        result = ::waitpid(state.child, &status, options);
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
        const int code = errno;
        // ECHILD means we no longer own the PID. Cleanup must not signal it.
        if (code == ECHILD) state.childRunning = false;
        systemError(error, code);
        return false;
    }
    if (result == 0) return true;
    state.status = status;
    state.childRunning = false;
    state.input.close();
    return true;
}

void appendCapture(CaptureState& state, std::string& output, const char* bytes, std::size_t count) {
    const auto used = std::min(state.captured, state.cap);
    const auto keep = std::min(count, state.cap - used);
    output.append(bytes, keep);
    state.captured += keep;
}

enum class PipeReadResult { Data, Retry, Wait, Done };

PipeReadResult classifyPipeRead(ssize_t count) {
    if (count > 0) return PipeReadResult::Data;
    if (count == 0) return PipeReadResult::Done;
    if (errno == EINTR) return PipeReadResult::Retry;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return PipeReadResult::Wait;
    return PipeReadResult::Done;
}

void drainCaptureOutput(CaptureState& state, Fd& fd, std::string& output, short events) {
    if ((events & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) return;
    std::array<char, 8192> bytes{};
    for (;;) {
        const auto count = ::read(fd.get(), bytes.data(), bytes.size());
        const auto result = classifyPipeRead(count);
        if (result == PipeReadResult::Data) {
            appendCapture(state, output, bytes.data(), static_cast<std::size_t>(count));
            continue;
        }
        if (result == PipeReadResult::Retry) continue;
        if (result == PipeReadResult::Done) fd.close();
        break;
    }
}

enum class PipeWriteResult { Wrote, Retry, Wait, Failed };

PipeWriteResult writeInputChunk(CaptureState& state) {
    const auto remaining = state.inputData.substr(state.inputOffset);
    const auto written = pipeWrite(state.input.get(), remaining);
    if (written > 0) {
        state.inputOffset += static_cast<std::size_t>(written);
        return PipeWriteResult::Wrote;
    }
    if (written < 0 && errno == EINTR) return PipeWriteResult::Retry;
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return PipeWriteResult::Wait;
    return PipeWriteResult::Failed;
}

void writeCaptureInput(CaptureState& state, short events) {
    if ((events & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
        state.input.close();
        return;
    }
    if ((events & POLLOUT) == 0) return;
    while (state.inputOffset < state.inputData.size()) {
        const auto result = writeInputChunk(state);
        if (result == PipeWriteResult::Wrote || result == PipeWriteResult::Retry) continue;
        if (result == PipeWriteResult::Failed) state.input.close();
        break;
    }
    if (state.inputOffset == state.inputData.size()) state.input.close();
}

void handleCaptureEvents(CaptureState& state, ProcessOutput& result,
                         const std::array<pollfd, 3>& fds) {
    if (state.input) writeCaptureInput(state, fds[0].revents);
    drainCaptureOutput(state, state.output, result.stdoutData, fds[1].revents);
    drainCaptureOutput(state, state.error, result.stderrData, fds[2].revents);
}

void expireCapture(CaptureState& state) noexcept {
    state.timedOut = true;
    if (state.childRunning) {
        ::kill(-state.child, SIGKILL);
        ::kill(state.child, SIGKILL);
    }
    state.input.close();
    state.output.close();
    state.error.close();
}

bool pollCaptureStep(CaptureState& state, ProcessOutput& result, std::string* error) {
    auto fds = capturePollFds(state);
    const int resultCount = ::poll(fds.data(), fds.size(), captureTimeout(state));
    if (resultCount < 0 && errno != EINTR) {
        systemError(error, errno);
        return false;
    }
    if (resultCount > 0) handleCaptureEvents(state, result, fds);
    return true;
}

bool pumpCapture(CaptureState& state, ProcessOutput& result, std::string* error) {
    for (;;) {
        if (!waitCaptureChild(state, WNOHANG, error)) return false;
        if (!captureActive(state)) return true;
        if (captureExpired(state)) {
            expireCapture(state);
            return waitCaptureChild(state, 0, error);
        }
        if (!captureHasFd(state) && state.deadline == Clock::time_point::max()) {
            return waitCaptureChild(state, 0, error);
        }
        if (!pollCaptureStep(state, result, error)) return false;
    }
}

int readLaunchError(Fd& fd) {
    int code = 0;
    auto* bytes = reinterpret_cast<char*>(&code);
    std::size_t received = 0;
    while (received < sizeof(code)) {
        const auto count = ::read(fd.get(), bytes + received, sizeof(code) - received);
        if (count > 0) received += static_cast<std::size_t>(count);
        else if (count < 0 && errno == EINTR) continue;
        else break;
    }
    return received == sizeof(code) ? code : 0;
}

struct PosixExecInput {
    PosixArguments storage;
    ExecutableResolution resolved;
    std::string directory;
};

PosixExecInput makeExecInput(const ProcessSpec& spec) {
    const auto environment = makeEnvironment(spec.environment);
    return {{spec.executable, spec.arguments, environment},
            resolveExecutable(spec.executable, environment), spec.workingDirectory.native()};
}

pid_t forkExecChild(ExecPipes& pipes, const PosixExecInput& input, std::string* error) {
    const ChildLaunch childLaunch{pipes.input.readEnd.get(), pipes.input.writeEnd.get(),
        pipes.output.readEnd.get(), pipes.output.writeEnd.get(), pipes.error.readEnd.get(),
        pipes.error.writeEnd.get(), pipes.launch.readEnd.get(), pipes.launch.writeEnd.get(),
        input.directory.empty() ? nullptr : input.directory.c_str(), input.resolved.path.c_str(),
        input.storage.args.data(), input.storage.envp.data()};
    const pid_t child = ::fork();
    if (child == 0) execChild(childLaunch);
    if (child < 0) systemError(error, errno);
    else (void)::setpgid(child, child);
    return child;
}

Clock::time_point captureDeadline(int timeoutMs) {
    if (timeoutMs < 0) return Clock::time_point::max();
    return Clock::now() + std::chrono::milliseconds(timeoutMs);
}

void closeChildPipeEnds(ExecPipes& pipes) noexcept {
    pipes.input.readEnd.close();
    pipes.output.writeEnd.close();
    pipes.error.writeEnd.close();
    pipes.launch.writeEnd.close();
}

CaptureState makeCaptureState(ExecPipes& pipes, const ProcessSpec& spec, pid_t child) {
    CaptureState state;
    state.input = std::move(pipes.input.writeEnd);
    state.output = std::move(pipes.output.readEnd);
    state.error = std::move(pipes.error.readEnd);
    state.inputData = spec.stdinData;
    state.cap = spec.maxOutputBytes;
    state.child = child;
    state.deadline = captureDeadline(spec.timeoutMs);
    if (spec.stdinData.empty()) state.input.close();
    return state;
}

void cleanupFailedCapture(CaptureState& state) noexcept {
    if (!state.childRunning) return;
    ::kill(-state.child, SIGKILL);
    ::kill(state.child, SIGKILL);
    waitChild(state.child, nullptr);
    state.childRunning = false;
}

std::optional<ProcessOutput> execPosix(const ProcessSpec& spec, std::string* error) {
    const auto input = makeExecInput(spec);
    if (input.resolved.error != 0) {
        systemError(error, input.resolved.error);
        return std::nullopt;
    }
    ExecPipes pipes;
    if (!makeExecPipes(pipes, error) || !configureExecPipes(pipes, error)) return std::nullopt;
    const pid_t child = forkExecChild(pipes, input, error);
    if (child < 0) return std::nullopt;
    closeChildPipeEnds(pipes);
    ProcessOutput result;
    auto state = makeCaptureState(pipes, spec, child);
    if (!pumpCapture(state, result, error)) {
        cleanupFailedCapture(state);
        return std::nullopt;
    }
    if (const int launchError = readLaunchError(pipes.launch.readEnd)) {
        systemError(error, launchError);
        return std::nullopt;
    }
    const auto exitCode = decodeStatus(state.status, error);
    if (!exitCode) return std::nullopt;
    result.exitCode = *exitCode;
    result.timedOut = state.timedOut;
    return result;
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

std::optional<ProcessOutput> Process::exec(const ProcessSpec& spec, std::string* error) {
    if (!validate(spec, error)) return std::nullopt;
#ifdef _WIN32
    return execWindows(spec, error);
#else
    return execPosix(spec, error);
#endif
}

} // namespace nuski::core
