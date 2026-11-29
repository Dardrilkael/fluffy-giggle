#include "interrupt.hpp"

#include <csignal>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

volatile std::sig_atomic_t requested = 0;

#ifndef _WIN32
using Handler = void (*)(int);
Handler previous_handler = SIG_DFL;

void signal_handler(int) {
    requested = 1;
    std::signal(SIGINT, SIG_DFL);
}
#else
// GenerateConsoleCtrlEvent delivers console controls through this callback,
// not reliably through the C runtime's std::signal emulation on Windows.
BOOL CALLBACK console_handler(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT &&
        type != CTRL_CLOSE_EVENT) {
        return FALSE;
    }
    if (requested != 0) return FALSE;  // A second request uses default termination.
    requested = 1;
    return TRUE;
}
#endif

}  // namespace

bool install_interrupt_handler() {
    requested = 0;
#ifdef _WIN32
    return SetConsoleCtrlHandler(console_handler, TRUE) != 0;
#else
    previous_handler = std::signal(SIGINT, signal_handler);
    return previous_handler != SIG_ERR;
#endif
}

bool interrupt_requested() noexcept {
    return requested != 0;
}

void restore_interrupt_handler() noexcept {
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, FALSE);
#else
    std::signal(SIGINT, previous_handler);
#endif
}
