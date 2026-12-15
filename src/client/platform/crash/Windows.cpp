#include "client/platform/crash/CrashHandler.hpp"

#if defined(_WIN32) && !defined(PERLIN_UWP)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <DbgHelp.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>
#include <atomic>
#include <string>

namespace {
    void PrintFrame(HANDLE process, DWORD64 address) {
        char symbolBuffer[sizeof(SYMBOL_INFO) + 256] = {};
        SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolBuffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;
        IMAGEHLP_MODULE64 module = {};
        module.SizeOfStruct = sizeof(module);
        const bool haveModule = SymGetModuleInfo64(process, address, &module) != FALSE;
        const unsigned long long rva = haveModule ? address - module.BaseOfImage : address;
        if (SymFromAddr(process, address, &displacement, symbol)) {
            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisplacement = 0;
            if (SymGetLineFromAddr64(process, address, &lineDisplacement, &line))
                std::printf("[crash]   %s+0x%llx (%s:%lu) [%s+0x%llx]\n", symbol->Name,
                            static_cast<unsigned long long>(displacement), line.FileName, line.LineNumber,
                            haveModule ? module.ModuleName : "?", rva);
            else
                std::printf("[crash]   %s+0x%llx [%s+0x%llx]\n", symbol->Name,
                            static_cast<unsigned long long>(displacement),
                            haveModule ? module.ModuleName : "?", rva);
        } else {
            std::printf("[crash]   %p [%s+0x%llx]\n", reinterpret_cast<void*>(address),
                        haveModule ? module.ModuleName : "?", rva);
        }
    }

    void WalkStack(const CONTEXT& start, HANDLE thread) {
        const HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, nullptr, TRUE);
        CONTEXT context = start;
        STACKFRAME64 frame = {};
#if defined(_M_ARM64) || defined(__aarch64__)
        frame.AddrPC.Offset = context.Pc;
        frame.AddrFrame.Offset = context.Fp;
        frame.AddrStack.Offset = context.Sp;
        constexpr DWORD kMachine = IMAGE_FILE_MACHINE_ARM64;
#else
        frame.AddrPC.Offset = context.Rip;
        frame.AddrFrame.Offset = context.Rbp;
        frame.AddrStack.Offset = context.Rsp;
        constexpr DWORD kMachine = IMAGE_FILE_MACHINE_AMD64;
#endif
        frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
        for (int i = 0; i < 40; i++) {
            PrintFrame(process, frame.AddrPC.Offset);
            if (!StackWalk64(kMachine, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64,
                             SymGetModuleBase64, nullptr) ||
                frame.AddrPC.Offset == 0)
                break;
        }
        std::fflush(stdout);
    }

    void PrintCurrentStack(const char* why) {
        std::printf("[crash] %s (thread %lu)\n", why, GetCurrentThreadId());
        CONTEXT context = {};
        RtlCaptureContext(&context);
        WalkStack(context, GetCurrentThread());
    }

    std::atomic<bool> reported{false};

    std::wstring crashBreadcrumbPath;

    // Persist the raw failure before attempting symbol lookup or stack walking.
    // Those operations can fail when the process has exhausted stack or heap space.
    void WriteCrashBreadcrumb(const char* reason, DWORD code = 0, void* address = nullptr) noexcept {
        if (crashBreadcrumbPath.empty())
            return;
        HANDLE file = CreateFileW(crashBreadcrumbPath.c_str(), FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        SYSTEMTIME now{};
        GetSystemTime(&now);
        char line[256];
        const int length = std::snprintf(line, sizeof(line),
            "%04u-%02u-%02uT%02u:%02u:%02uZ pid=%lu thread=%lu %s code=0x%08lx address=%p\n",
            static_cast<unsigned>(now.wYear), static_cast<unsigned>(now.wMonth),
            static_cast<unsigned>(now.wDay), static_cast<unsigned>(now.wHour),
            static_cast<unsigned>(now.wMinute), static_cast<unsigned>(now.wSecond),
            GetCurrentProcessId(), GetCurrentThreadId(), reason, code, address);
        DWORD written = 0;
        if (length > 0) {
            const size_t size = static_cast<size_t>(length);
            const DWORD count = static_cast<DWORD>(size < sizeof(line) ? size : sizeof(line) - 1);
            WriteFile(file, line, count, &written, nullptr);
            FlushFileBuffers(file);
        }
        CloseHandle(file);
    }

    // Stack overflow and heap corruption never reach the unhandled exception
    // filter (the process is out of stack, or Windows fails fast). A vectored
    // handler sees them first; walk the faulting stack from another thread so
    // the walk itself has room to run.
    LONG WINAPI FatalVectoredHandler(EXCEPTION_POINTERS* info) {
        const DWORD code = info->ExceptionRecord->ExceptionCode;
        if (code != EXCEPTION_STACK_OVERFLOW && code != 0xC0000374u /*STATUS_HEAP_CORRUPTION*/ &&
            code != 0xC0000409u /*STATUS_STACK_BUFFER_OVERRUN*/)
            return EXCEPTION_CONTINUE_SEARCH;
        if (reported.exchange(true))
            return EXCEPTION_CONTINUE_SEARCH;
        WriteCrashBreadcrumb("fatal exception", code, info->ExceptionRecord->ExceptionAddress);
        std::printf("[crash] fatal exception 0x%08lx at %p (thread %lu): %s\n", code,
                    info->ExceptionRecord->ExceptionAddress, GetCurrentThreadId(),
                    code == EXCEPTION_STACK_OVERFLOW ? "stack overflow"
                    : code == 0xC0000374u          ? "heap corruption"
                                                   : "stack buffer overrun / fail-fast");
        const CONTEXT context = *info->ContextRecord;
        HANDLE self = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        std::thread([&] {
            WalkStack(context, self);
        }).join();
        if (self)
            CloseHandle(self);
        std::fflush(stdout);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void OnTerminate() {
        if (!reported.exchange(true)) {
            WriteCrashBreadcrumb("std::terminate");
            const char* what = "no active exception";
            std::string text;
            if (const std::exception_ptr current = std::current_exception()) {
                try {
                    std::rethrow_exception(current);
                } catch (const std::exception& e) {
                    text = e.what();
                    what = text.c_str();
                } catch (...) {
                    what = "unknown exception type";
                }
            }
            std::printf("[crash] std::terminate: %s\n", what);
            PrintCurrentStack("terminate stack");
        }
        std::_Exit(3);
    }

    void OnAbort(int) {
        if (!reported.exchange(true)) {
            WriteCrashBreadcrumb("abort()");
            PrintCurrentStack("abort()");
        }
        std::_Exit(3);
    }

#if defined(_MSC_VER)
    void OnPureCall() {
        if (!reported.exchange(true)) {
            WriteCrashBreadcrumb("pure virtual function call");
            PrintCurrentStack("pure virtual function call");
        }
        std::_Exit(3);
    }

    void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
        if (!reported.exchange(true)) {
            WriteCrashBreadcrumb("invalid CRT parameter");
            PrintCurrentStack("invalid CRT parameter");
        }
        std::_Exit(3);
    }
#endif

    LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info) {
        const EXCEPTION_RECORD* record = info->ExceptionRecord;
        if (!reported.exchange(true))
            WriteCrashBreadcrumb("unhandled exception", record->ExceptionCode, record->ExceptionAddress);
        std::printf("[crash] unhandled exception 0x%08lx at %p (thread %lu)\n", record->ExceptionCode,
                    record->ExceptionAddress, GetCurrentThreadId());
        if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
            std::printf("[crash] access violation: %s address %p\n",
                        record->ExceptionInformation[0] == 0   ? "reading"
                        : record->ExceptionInformation[0] == 1 ? "writing"
                                                               : "executing",
                        reinterpret_cast<void*>(record->ExceptionInformation[1]));
        const HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, nullptr, TRUE);
        CONTEXT context = *info->ContextRecord;
        STACKFRAME64 frame = {};
#if defined(_M_ARM64) || defined(__aarch64__)
        frame.AddrPC.Offset = context.Pc;
        frame.AddrFrame.Offset = context.Fp;
        frame.AddrStack.Offset = context.Sp;
        constexpr DWORD kMachine = IMAGE_FILE_MACHINE_ARM64;
#else
        frame.AddrPC.Offset = context.Rip;
        frame.AddrFrame.Offset = context.Rbp;
        frame.AddrStack.Offset = context.Rsp;
        constexpr DWORD kMachine = IMAGE_FILE_MACHINE_AMD64;
#endif
        frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
        for (int i = 0; i < 40; i++) {
            PrintFrame(process, frame.AddrPC.Offset);
            if (!StackWalk64(kMachine, process, GetCurrentThread(), &frame, &context, nullptr,
                             SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
                frame.AddrPC.Offset == 0)
                break;
        }
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return EXCEPTION_CONTINUE_SEARCH;
    }
}

namespace perlin::platform {
    void InstallCrashHandler(const std::string& dataDir) {
        const std::string path = dataDir + "/windows-crash.log";
        const int count = MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0);
        if (count > 0) {
            crashBreadcrumbPath.resize(static_cast<size_t>(count));
            if (!MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()),
                                     crashBreadcrumbPath.data(), count))
                crashBreadcrumbPath.clear();
        }
        SetUnhandledExceptionFilter(CrashFilter);
        AddVectoredExceptionHandler(0, FatalVectoredHandler);
        ULONG guarantee = 64 * 1024;
        SetThreadStackGuarantee(&guarantee);
        std::set_terminate(OnTerminate);
        std::signal(SIGABRT, OnAbort);
#if defined(_MSC_VER)
        _set_purecall_handler(OnPureCall);
        _set_invalid_parameter_handler(OnInvalidParameter);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    }
}
#endif
