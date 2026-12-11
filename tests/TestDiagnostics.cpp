#include "TestDiagnostics.h"
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace testDiagnostics {
namespace {
std::atomic<const char *> active{"test startup"};
static_assert(decltype(active)::is_always_lock_free);

void emit(const char *text) noexcept {
    auto length = std::strlen(text);
#ifdef _WIN32
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, static_cast<DWORD>(length), &written, nullptr);
#else
    (void) ::write(STDERR_FILENO, text, length);
#endif
}
void fatal(const char *reason, unsigned number) noexcept {
    char code[] = "0x00000000";
    for (int i = 9; i >= 2; --i, number >>= 4)
        code[i] = "0123456789abcdef"[number & 15];
    emit("FATAL in ");
    emit(current());
    emit(": ");
    emit(reason);
    emit(" ");
    emit(code);
    emit("\n");
}
void signalHandler(int sig) {
    fatal("signal", static_cast<unsigned>(sig));
    std::_Exit(128 + sig);
}
#ifdef _WIN32
LONG WINAPI exceptionHandler(EXCEPTION_POINTERS *info) {
    fatal("Windows exception", info->ExceptionRecord->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif
}

void install() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    std::set_terminate([] {
        emit("FATAL in ");
        emit(current());
        emit(": std::terminate\n");
        std::_Exit(EXIT_FAILURE);
    });
#ifdef _WIN32
    ULONG reserve = 64 * 1024;
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(exceptionHandler);
    std::signal(SIGABRT, signalHandler);
#else
    alignas(16) static char stack[64 * 1024];
    stack_t alt{};
    alt.ss_sp = stack;
    alt.ss_size = sizeof(stack);
    sigaltstack(&alt, nullptr);
    struct sigaction handler{};
    handler.sa_handler = signalHandler;
    sigemptyset(&handler.sa_mask);
    handler.sa_flags = SA_ONSTACK | SA_RESETHAND;
    for (int sig : {SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGSEGV})
        sigaction(sig, &handler, nullptr);
#endif
}
void begin(const char *name) {
    active.store(name);
    std::fprintf(stderr, "[ RUN ] %s\n", name);
}
const char *current() { return active.load(); }
}
