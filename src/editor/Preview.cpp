#include "Preview.hpp"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace editor {
namespace {
struct CloseHandleOnExit {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;

std::string windowsError(DWORD error) {
    return std::system_category().message(static_cast<int>(error));
}

[[noreturn]] void launchError(const char* operation) {
    const auto error = GetLastError();
    throw std::runtime_error(std::string(operation) + ": " + windowsError(error));
}

struct Pipe {
    Handle read, write;

    explicit Pipe(bool childReads) {
        HANDLE input = nullptr, output = nullptr;
        if (!CreatePipe(&input, &output, nullptr, 0))
            launchError("Cannot create preview pipe");
        read.reset(input);
        write.reset(output);
        if (!SetHandleInformation(childReads ? input : output, HANDLE_FLAG_INHERIT,
                                  HANDLE_FLAG_INHERIT))
            launchError("Cannot configure preview pipe");
    }
};

struct ProcessAttributes {
    std::vector<std::byte> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;

    ProcessAttributes() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage.resize(size);
        auto candidate = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(candidate, 1, 0, &size))
            launchError("Cannot initialize preview process attributes");
        list = candidate;
    }

    ~ProcessAttributes() { DeleteProcThreadAttributeList(list); }
};

// Double trailing backslashes before the terminating quote in a Windows argument.
std::wstring quote(const ge::Path& path) {
    auto argument = path.native();
    const auto last = argument.find_last_not_of(L'\\');
    const auto trailing = last == std::wstring::npos ? argument.size() : argument.size() - last - 1;
    argument.append(trailing, L'\\');
    return L'"' + argument + L'"';
}
}

struct Preview::Process {
    Handle handle;
    Handle output;
    DWORD writeError = ERROR_SUCCESS;
    std::thread writer;

    ~Process() {
        if (handle && WaitForSingleObject(handle.get(), 0) == WAIT_TIMEOUT) {
            if (TerminateProcess(handle.get(), 1))
                WaitForSingleObject(handle.get(), INFINITE);
        }
        if (writer.joinable()) writer.join();
    }
};

Preview::Preview() = default;
Preview::~Preview() = default;

bool Preview::running() const {
    return static_cast<bool>(process);
}

void Preview::start(const ge::Path& exe, const ge::Path& game, const std::string& json) {
    if (running()) throw std::logic_error("A playtest is already active");

    const auto player = std::filesystem::absolute(exe).make_preferred();
    const auto project = std::filesystem::absolute(game).make_preferred();
    auto command = quote(player) + L" --game " + quote(project) + L" --preview-stdin";
    Pipe input(true), output(false);
    ProcessAttributes attributes;
    HANDLE inherited[] = {input.read.get(), output.write.get()};
    if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr))
        launchError("Cannot configure preview process handles");

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.read.get();
    startup.StartupInfo.hStdOutput = output.write.get();
    startup.StartupInfo.hStdError = output.write.get();
    startup.lpAttributeList = attributes.list;
    PROCESS_INFORMATION information{};
    auto child = std::make_unique<Process>();
    if (!CreateProcessW(player.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr,
                        project.c_str(), &startup.StartupInfo, &information))
        launchError("Cannot launch GameEngine");

    child->handle.reset(information.hProcess);
    CloseHandle(information.hThread);
    input.read.reset();
    output.write.reset();
    child->output = std::move(output.read);
    child->writer = std::thread([state = child.get(), pipe = std::move(input.write),
                                 scene = json]() mutable {
        size_t offset = 0;
        while (offset < scene.size()) {
            const auto length = static_cast<DWORD>(std::min<size_t>(scene.size() - offset, 65536));
            DWORD written = 0;
            if (!WriteFile(pipe.get(), scene.data() + offset, length, &written, nullptr)) {
                state->writeError = GetLastError();
                break;
            }
            if (!written) {
                state->writeError = ERROR_WRITE_FAULT;
                break;
            }
            offset += written;
        }
        pipe.reset();
    });
    process = std::move(child);
}

std::string Preview::poll() {
    if (!process) return {};
    std::string log;
    auto state = WaitForSingleObject(process->handle.get(), 0);
    if (state == WAIT_FAILED) {
        auto error = windowsError(GetLastError());
        process.reset();
        return "Cannot check preview process: " + error + "\n";
    }

    // Bound the amount drained in one editor update, even if Lua keeps printing.
    while (process->output && log.size() < 65536) {
        DWORD available = 0;
        if (!PeekNamedPipe(process->output.get(), nullptr, 0, nullptr, &available, nullptr)) {
            const auto error = GetLastError();
            if (error != ERROR_BROKEN_PIPE)
                log += "Cannot read preview output: " + windowsError(error) + "\n";
            process->output.reset();
            break;
        }
        if (!available) break;

        char buffer[4096];
        DWORD read = 0;
        if (!ReadFile(process->output.get(), buffer,
                      std::min(static_cast<DWORD>(sizeof(buffer)), available), &read, nullptr)) {
            const auto error = GetLastError();
            if (error != ERROR_BROKEN_PIPE)
                log += "Cannot read preview output: " + windowsError(error) + "\n";
            process->output.reset();
            break;
        }
        if (!read) break;
        log.append(buffer, read);
    }

    if (state == WAIT_OBJECT_0 && log.size() < 65536) {
        DWORD exitCode = 0;
        if (!GetExitCodeProcess(process->handle.get(), &exitCode))
            log += "Cannot get preview exit status: " + windowsError(GetLastError()) + "\n";
        else if (exitCode)
            log += "Preview exited with code " + std::to_string(exitCode) + "\n";
        process->writer.join();
        if (process->writeError != ERROR_SUCCESS && process->writeError != ERROR_BROKEN_PIPE &&
            process->writeError != ERROR_NO_DATA)
            log += "Cannot send preview scene: " + windowsError(process->writeError) + "\n";
        process.reset();
    }
    return log;
}
}
