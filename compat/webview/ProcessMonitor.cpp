/*
 * Copyright (c) 2025, ayeteadoe <ayeteadoe@gmail.com>
 * Copyright (C) 2026 Jon Andrew (CuBit waitpid polling fallback)
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * CuBit Ladybird port: replaces Libraries/LibWebView/ProcessMonitor.cpp
 * (compat/overlay/replacements.txt). CuBit's libc does not deliver POSIX
 * SIGCHLD signals, while waitpid(-1, WNOHANG) drains kernel child-exit
 * notices directly. Keep the SIGCHLD handler and also poll waitpid(-1,
 * WNOHANG) on a lightweight repeating timer whenever children are active so
 * clean exits and real crashes are reaped promptly without triggering Hub's
 * 6-second force-kill watchdog or leaking Child_Table / ProcessManager slots.
 */

#include <AK/Format.h>
#include <AK/HashMap.h>
#include <AK/Vector.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Process.h>
#include <LibCore/Timer.h>
#include <LibWebView/ProcessMonitor.h>
#if !defined(AK_OS_WINDOWS)
#    include <LibCore/System.h>
#    include <sys/wait.h>
#endif

namespace WebView {

#if !defined(AK_OS_WINDOWS)
namespace {

constexpr int POLL_INTERVAL_MS = 250;

HashMap<ProcessMonitor*, RefPtr<Core::Timer>>& poll_timers()
{
    static HashMap<ProcessMonitor*, RefPtr<Core::Timer>> timers;
    return timers;
}

void reap_exited(ProcessMonitor* self, HashTable<pid_t>& monitored, Function<void(pid_t, Optional<int>)>& on_exit)
{
    struct Reaped {
        pid_t pid;
        int status;
    };
    Vector<Reaped> reaped;

    auto result = Core::System::waitpid(-1, WNOHANG);
    while (!result.is_error() && result.value().pid > 0) {
        auto& [pid, status] = result.value();
        if (monitored.contains(pid) && (WIFEXITED(status) || WIFSIGNALED(status))) {
            monitored.remove(pid);
            reaped.append({ pid, status });
        }
        result = Core::System::waitpid(-1, WNOHANG);
    }

    if (monitored.is_empty()) {
        if (auto timer = poll_timers().get(self); timer.has_value())
            (*timer)->stop();
    }

    for (auto const& entry : reaped)
        on_exit(entry.pid, entry.status);
}

}
#endif

ProcessMonitor::ProcessMonitor(Function<void(pid_t, Optional<int> exit_status)> exit_handler)
    : m_on_process_exit(move(exit_handler))
{
#if !defined(AK_OS_WINDOWS)
    m_signal_handle = Core::EventLoop::register_signal(SIGCHLD, [this](int) {
        handle_exited_processes();
    });
#endif
}

#if !defined(AK_OS_WINDOWS)
void ProcessMonitor::handle_exited_processes()
{
    reap_exited(this, m_monitored_processes, m_on_process_exit);
}
#endif

ProcessMonitor::~ProcessMonitor()
{
#if defined(AK_OS_WINDOWS)
    for (pid_t pid : m_monitored_processes) {
        Core::EventLoop::unregister_process(pid);
    }
#else
    if (auto timer = poll_timers().take(this); timer.has_value())
        (*timer)->stop();
    Core::EventLoop::unregister_signal(m_signal_handle);
#endif
}

ErrorOr<void> ProcessMonitor::add_process(Core::Process const& process)
{
    auto pid = process.pid();
    if (m_monitored_processes.set(pid, AK::HashSetExistingEntryBehavior::Keep) != AK::HashSetResult::InsertedNewEntry)
        return {};

#if defined(AK_OS_WINDOWS)
    auto result = Core::EventLoop::register_process(process, [this](pid_t pid, Optional<int> exit_code) {
        m_monitored_processes.remove(pid);
        m_on_process_exit(pid, exit_code);
    });
    if (result.is_error()) {
        m_monitored_processes.remove(pid);
        return result.release_error();
    }
#else
    auto& timers = poll_timers();
    auto existing = timers.get(this);
    if (!existing.has_value()) {
        auto timer = Core::Timer::create_repeating(AK::Duration::from_milliseconds(POLL_INTERVAL_MS), [this] {
            handle_exited_processes();
        });
        timer->start();
        timers.set(this, move(timer));
    } else if (!(*existing)->is_active()) {
        (*existing)->start();
    }
#endif
    return {};
}

}
