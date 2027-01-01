/*
 * Copyright (c) 2024, Andrew Kaster <akaster@serenityos.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * CuBit Ladybird port: Ladybird's Libraries/LibWebView/Process.cpp with its
 * Unix spawn branch replaced (compat/overlay/replacements.txt). Upstream
 * makes a socket pair, passes one end to the helper through SOCKET_TAKEOVER
 * and posix_spawn file actions, and wraps the other in a transport. On CuBit
 * a helper is a manifest launch through procmgr with this program's own
 * Ladybird_Parameters and a fresh launch channel (CuBitPort::launch_program,
 * compat/launch/LadybirdLaunch.h); nothing is inherited, there is no
 * environment, and the helper's executable path is its manifest name,
 * ladybird-<process>.app. Everything else is upstream's, under its license.
 */

#include <AK/AnyOf.h>
#include <AK/Array.h>
#include <AK/ScopeGuard.h>
#include <LibCore/Environment.h>
#include <LibCore/File.h>
#include <LibCore/Process.h>
#include <LibCore/Socket.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/StatsLog.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibWebView/Application.h>
#include <LibWebView/Process.h>
#include <LibWebView/ProcessManager.h>

#include <fcntl.h>

#if defined(AK_OS_MACOS)
#    include <LibIPC/TransportBootstrapMach.h>
#    include <LibWebView/ProcessReaper.h>
#    include <LibWebView/Utilities.h>
#endif

#if defined(AK_OS_WINDOWS)
#    include <AK/Windows.h>
#    include <LibIPC/HandleBrokerServer.h>
#endif

#include <compat/launch/CoreLaunch.h>
#include <compat/launch/LadybirdLaunch.h>
#include <cubit/channels.h>

// compat/cubit/icu-data-parameter.cpp: "@system/x" as the libc's "/x".
extern "C" char const* cubit_ladybird_unix_spelling(char const* path);

namespace WebView {

Process::Process(ProcessType type, RefPtr<IPC::ConnectionBase> connection, Core::Process process)
    : m_pid(process.pid())
    , m_process(move(process))
    , m_type(type)
    , m_connection(move(connection))
{
}

Process::Process(ProcessType type, pid_t pid)
    : m_pid(pid)
    , m_type(type)
{
}

Process Process::for_browser()
{
    return Process { ProcessType::Browser, Core::System::getpid() };
}

void Process::did_register(Badge<ProcessManager>, u64 child_id)
{
    m_child_id = child_id;
}

void Process::save_crash_report(Optional<int> exit_status)
{
    auto keeps_reports = Application::settings().crash_report_sending() != CrashReportSending::NeverSend;
    if (m_crash_report && exit_status.has_value() && keeps_reports) {
        if (auto result = m_crash_report->save(*exit_status); result.is_error())
            warnln("Could not save {} crash report: {}", process_name_from_type(m_type), result.error());
        else
            m_saved_crash_report_name = m_crash_report->saved_name();
    }
    m_crash_report = nullptr;
}

ErrorOr<void> Process::terminate(Core::Process::TerminationMode mode) const
{
    if (!m_process.has_value())
        return Error::from_errno(ESRCH);
    return m_process->terminate(mode);
}

Process::~Process()
{
    // NB: A helper that never made it into the ProcessManager would run on untracked, so it is ended instead.
    if (m_process.has_value() && m_child_id == 0) {
        (void)Core::Process::terminate_process(m_pid, Core::Process::TerminationMode::Forceful);
#if defined(AK_OS_MACOS)
        Application::transport_bootstrap_server().unregister_child_transport(m_pid);
#endif
    }

    // shutdown() can release the connection's last owner while dispatching die().
    if (auto connection = m_connection.strong_ref())
        connection->shutdown();
}

Vector<ByteString> Process::helper_process_environment(ProcessType type)
{
    static constexpr Array allowed_names {
        "HOME"sv,
        "LANG"sv,
        "LANGUAGE"sv,
        "LLVM_PROFILE_FILE"sv,
        "LOGNAME"sv,
        "PATH"sv,
        "TMPDIR"sv,
        "TZ"sv,
        "USER"sv,
        "XDG_CACHE_HOME"sv,
        "XDG_CONFIG_DIRS"sv,
        "XDG_CONFIG_HOME"sv,
        "XDG_DATA_DIRS"sv,
        "XDG_DATA_HOME"sv,
        "XDG_RUNTIME_DIR"sv,
        "FONTCONFIG_FILE"sv,
        "FONTCONFIG_PATH"sv,
        "__CF_USER_TEXT_ENCODING"sv,
    };
    static constexpr Array allowed_prefixes {
        "ASAN_"sv,
        "LADYBIRD_"sv,
        "LC_"sv,
        "LIBGC_"sv,
        "LIBJS_"sv,
        "LIBWASM_"sv,
        "LIBWEB_"sv,
        "LSAN_"sv,
        "RUST_"sv,
        "TSAN_"sv,
        "UBSAN_"sv,
    };
    // OpenSSL reads these to find the system's certificates. OPENSSL_CONF is not here on purpose: a configuration file
    // can load providers and engines into the process.
    static constexpr Array certificate_names {
        "SSL_CERT_DIR"sv,
        "SSL_CERT_FILE"sv,
    };
    // libpulse reads these to find the audio server, and the Browser uses them to decide which server the audio
    // clients may connect to.
    static constexpr Array audio_names {
        "PULSE_RUNTIME_PATH"sv,
        "PULSE_SERVER"sv,
    };
    // Mesa and the Vulkan loader read these to select and configure the GPU driver.
    static constexpr Array gpu_prefixes {
        "DRI_PRIME"sv,
        "MESA_"sv,
        "VK_"sv,
        "__EGL_"sv,
        "__GLX_"sv,
        "__GL_"sv,
    };

    Vector<ByteString> environment;
    for (auto** variable = Core::Environment::raw_environ(); *variable; ++variable) {
        auto entry = Core::Environment::Entry::from_chars(*variable);
        auto is_allowed = allowed_names.contains_slow(entry.name) || any_of(allowed_prefixes, [&](auto prefix) { return entry.name.starts_with(prefix); });
        if (type == ProcessType::RequestServer) {
            is_allowed |= certificate_names.contains_slow(entry.name);
        }
        if (type == ProcessType::AudioServer)
            is_allowed |= audio_names.contains_slow(entry.name);
        if (first_is_one_of(type, ProcessType::WebContent, ProcessType::Compositor))
            is_allowed |= entry.name == "XDG_CURRENT_DESKTOP"sv;
        if (type == ProcessType::Compositor || type == ProcessType::VideoDecoderServer)
            is_allowed |= any_of(gpu_prefixes, [&](auto prefix) { return entry.name.starts_with(prefix); });
        if (is_allowed)
            environment.append(entry.full_entry);
    }
    return environment;
}

#if defined(AK_OS_MACOS)
// The kernel does not kill our helpers when we exit or die on macOS, so the ProcessReaper helper does it for us.
static void watch_with_process_reaper(pid_t pid)
{
    // Never destroyed: the pipe to the reaper has to stay open until this process is gone.
    static ProcessReaper* s_process_reaper = nullptr;
    static bool s_tried_to_start_process_reaper = false;

    if (!s_tried_to_start_process_reaper) {
        s_tried_to_start_process_reaper = true;
        auto candidate_paths = get_paths_for_helper_process("ProcessReaper"sv);
        if (!candidate_paths.is_error()) {
            for (auto const& path : candidate_paths.value()) {
                if (!FileSystem::exists(path))
                    continue;
                if (auto process_reaper = ProcessReaper::start(path); !process_reaper.is_error()) {
                    s_process_reaper = process_reaper.release_value().leak_ptr();
                    break;
                }
            }
        }
        if (!s_process_reaper)
            warnln("Could not start the ProcessReaper, so helper processes may outlive this process");
    }

    if (s_process_reaper) {
        if (auto result = s_process_reaper->watch(pid); result.is_error())
            warnln("Could not ask the ProcessReaper to watch process {}: {}", pid, result.error());
    }
}
#endif

ErrorOr<Process> Process::spawn_with_startup_channel(ProcessType type, Core::ProcessSpawnOptions const& options, bool capture_output, IPC::TransportHandle const& helper_end)
{
    auto [core_process, output_capture] = TRY(spawn_process(type, options, capture_output, helper_end));

    Process process { type, nullptr, move(core_process) };
    process.m_output_capture = move(output_capture);
    return process;
}

// The lifetime, environment and input that every helper is spawned with, whether or not it is connected to over IPC.
static void apply_helper_spawn_options([[maybe_unused]] ProcessType type, Core::ProcessSpawnOptions& spawn_options)
{
    spawn_options.die_with_parent = true;
    // Ctrl+C in the terminal that the Browser was started from must reach only the Browser, which ends its helpers once
    // it has quit. A helper that died of it first would look like a crash to a Browser that is still running.
    spawn_options.new_process_group = true;
#if defined(AK_OS_MACOS) || defined(AK_OS_LINUX)
    spawn_options.environment = Process::helper_process_environment(type);
#endif

#if !defined(AK_OS_WINDOWS)
    // Helpers must not read the terminal or pipe that the Browser was started from.
    spawn_options.file_actions.append(Core::FileAction::OpenFile { .path = "/dev/null", .mode = Core::File::OpenMode::Read, .fd = STDIN_FILENO });
#endif
}

ErrorOr<Core::Process> Process::spawn_without_transport(ProcessType type, Core::ProcessSpawnOptions const& options)
{
    auto spawn_options = options;
    apply_helper_spawn_options(type, spawn_options);
    auto process = TRY(Core::Process::spawn(spawn_options));
#if defined(AK_OS_MACOS)
    watch_with_process_reaper(process.pid());
#endif
    return process;
}

ErrorOr<Process::ProcessAndOutputCapture> Process::spawn_process(ProcessType type, Core::ProcessSpawnOptions const& options, bool, IPC::TransportHandle const& helper_end)
{
    // CuBit: a helper's outlets are its manifest's; there are no pipes to
    // capture its output through.
    ProcessOutputCapture output_capture;

    auto spawn_options = options;
    apply_helper_spawn_options(type, spawn_options);
    Vector<ByteString> arguments_with_stats;
    if (auto* stats_log = Core::StatsLog::the()) {
        arguments_with_stats = Vector<ByteString> { options.arguments };
        arguments_with_stats.append(ByteString::formatted("--stats-log-dir={}", stats_log->directory()));
        spawn_options.arguments = arguments_with_stats;
    }

    // NB: A helper that we fail to connect to is ended rather than left running untracked.
    Optional<Core::Process> process;
    ArmedScopeGuard terminate_process_on_failure { [&] {
        if (!process.has_value())
            return;
        (void)Core::Process::terminate_process(process->pid(), Core::Process::TerminationMode::Forceful);
#if defined(AK_OS_MACOS)
        Application::transport_bootstrap_server().unregister_child_transport(process->pid());
#endif
    } };

#if defined(AK_OS_MACOS)
    auto port_a_recv = TRY(Core::MachPort::create_with_right(Core::MachPort::PortRight::Receive));
    auto port_a_send = TRY(port_a_recv.insert_right(Core::MachPort::MessageRight::MakeSend));
    auto port_b_recv = TRY(Core::MachPort::create_with_right(Core::MachPort::PortRight::Receive));
    auto port_b_send = TRY(port_b_recv.insert_right(Core::MachPort::MessageRight::MakeSend));

    // The child may receive startup messages before it has constructed its transport.
    IPC::TransportMachPort::raise_receive_queue_limit(port_b_recv);

    MutexLocker child_registration_locker(Application::transport_bootstrap_server().child_registration_lock());
    process = TRY(Core::Process::spawn(spawn_options));
    watch_with_process_reaper(process->pid());

    Application::transport_bootstrap_server().register_child_transport(process->pid(), IPC::TransportBootstrapMachPorts { move(port_b_recv), move(port_a_send) });

    auto transport = make<IPC::Transport>(move(port_a_recv), move(port_b_send));
#elif defined(AK_OS_WINDOWS)
    // A Windows pipe cannot carry a handle, so the helper also gets a line to the Browser's handle broker.
    auto channel = TRY(Core::System::duplex_pipe());
    ArmedScopeGuard guard_channel_0 { [&] { MUST(Core::System::close(channel[0])); } };
    ArmedScopeGuard guard_channel_1 { [&] { MUST(Core::System::close(channel[1])); } };
    auto broker_channel = TRY(Core::System::duplex_pipe());
    ArmedScopeGuard guard_broker_channel_0 { [&] { MUST(Core::System::close(broker_channel[0])); } };
    ArmedScopeGuard guard_broker_channel_1 { [&] { MUST(Core::System::close(broker_channel[1])); } };

    // Only the helper's ends reach the helper, and only this helper.
    spawn_options.file_actions.append(Core::FileAction::DupFd { .write_fd = channel[1], .fd = channel[1] });
    spawn_options.file_actions.append(Core::FileAction::DupFd { .write_fd = broker_channel[1], .fd = broker_channel[1] });
    TRY(Core::Environment::set("SOCKET_TAKEOVER"sv, ByteString::formatted("ipc:{};handle-broker:{}", channel[1], broker_channel[1]), Core::Environment::Overwrite::Yes));

    process = TRY(Core::Process::spawn(spawn_options));

    auto transport = TRY(IPC::Transport::adopt_fd(channel[0]));
    guard_channel_0.disarm();

    guard_broker_channel_0.disarm();
    Application::handle_broker_server().add_child(process->pid(), broker_channel[0]);
#else
    // The helper's CuBit manifest name (upstream 2026.49+ renamed
    // process_name_from_type to ladybird-net / ladybird-render / etc., while
    // CuBit's staged manifests keep ladybird-<process>.app).
    auto manifest_name_for = [](ProcessType process_type) -> ByteString {
        switch (process_type) {
        case ProcessType::Hub:
            return "ladybird-hub.app"sv;
        case ProcessType::WebContent:
            return "ladybird-webcontent.app"sv;
        case ProcessType::RequestServer:
            return "ladybird-requestserver.app"sv;
        case ProcessType::ImageDecoder:
            return "ladybird-imagedecoder.app"sv;
        case ProcessType::Compositor:
            return "ladybird-compositor.app"sv;
        case ProcessType::MediaServer:
            return "ladybird-mediaserver.app"sv;
        case ProcessType::AudioServer:
            return "ladybird-audioserver.app"sv;
        case ProcessType::VideoDecoderServer:
            return "ladybird-videodecoderserver.app"sv;
        default:
            return ByteString::formatted("ladybird-{}.app", ByteString { process_name_from_type(process_type) }.to_lowercase());
        }
    };
    auto program = manifest_name_for(type);
    auto parameters = TRY(CuBitPort::own_parameters());
    // Least-privilege per-helper filesystem delegation (manifests hold no
    // places of their own):
    // - ImageDecoder, MediaServer, AudioServer: ICU data directory read-only only.
    // - WebContent, Compositor: read-only bundle (needed for realpath on fonts; no profile).
    // - RequestServer: data/, certs/ read-only + <profile>/cache read-write.
    // - Other helpers: bundle read-only + profile read-write.
    Vector<CuBitPort::DelegatedPlace> places;
    auto place_of = [](ByteString const& file) -> Optional<ByteString> {
        auto slash = file.find_last('/');
        if (!slash.has_value() || *slash == 0)
            return {};
        return file.substring(0, *slash);
    };
    auto add_unique_read = [&](ByteString const& path) {
        if (path.is_empty())
            return;
        for (auto const& existing : places) {
            if (existing.path == path)
                return;
        }
        places.append({ path, CuBitPort::DelegatedPlace::Access::Read });
    };
    bool const icu_only = type == ProcessType::ImageDecoder
        || type == ProcessType::MediaServer || type == ProcessType::AudioServer
        || type == ProcessType::VideoDecoderServer;
    bool const page_process = type == ProcessType::WebContent || type == ProcessType::Compositor || icu_only;
    if (auto data = place_of(parameters.icu_data); data.has_value())
        add_unique_read(*data);
    if (type == ProcessType::WebContent || type == ProcessType::Compositor) {
        if (!parameters.install_root.is_empty())
            add_unique_read(parameters.install_root);
    } else if (type == ProcessType::RequestServer) {
        if (auto certificates = place_of(parameters.certificate); certificates.has_value())
            add_unique_read(*certificates);
        if (!parameters.profile.is_empty())
            places.append({ ByteString::formatted("{}/cache", parameters.profile), CuBitPort::DelegatedPlace::Access::ReadWrite });
    } else if (!icu_only) {
        if (!parameters.install_root.is_empty())
            add_unique_read(parameters.install_root);
        if (!parameters.profile.is_empty())
            places.append({ parameters.profile, CuBitPort::DelegatedPlace::Access::ReadWrite });
    }
    if (page_process)
        parameters.profile = {};
    // RequestServer verifies TLS against the root bundle its launcher names
    // (upstream: --certificate, from the Browser's own --certificate). On
    // CuBit that bundle is the certificate parameter every Ladybird program
    // gets, in the place delegated above, so the Hub tells RequestServer
    // to use it unless upstream already named one. Without it curl looks for
    // a system bundle that CuBit has not got, and every HTTPS fetch fails
    // verification; verification itself is never turned off.
    Vector<ByteString> arguments_with_certificate;
    if (type == ProcessType::RequestServer && !parameters.certificate.is_empty()) {
        auto names_certificate = any_of(spawn_options.arguments, [](auto const& argument) {
            return StringView { argument }.starts_with("--certificate"sv);
        });
        if (!names_certificate) {
            arguments_with_certificate = Vector<ByteString> { spawn_options.arguments };
            arguments_with_certificate.append(ByteString::formatted("--certificate={}", cubit_ladybird_unix_spelling(parameters.certificate.characters())));
            spawn_options.arguments = arguments_with_certificate;
        }
    }
    // Core::Process::spawn is a manifest launch on CuBit (compat/core/Process.cpp);
    // armed, it leaves the child's launch channel here.
    CuBitPort::PendingLaunch pending;
    TRY(CuBitPort::prepare_launch(pending, parameters, places.span()));
    spawn_options.executable = program;
    spawn_options.file_actions.clear();
    spawn_options.environment = {};
    CuBitPort::arm_core_launch(&pending);
    process = TRY(Core::Process::spawn(spawn_options));
    auto ticket = helper_end.take_startup_ticket(pending.channel);
    if (ticket.is_error()) {
        cubit_channel_close(pending.channel);
        return ticket.release_error();
    }
    auto sent = CuBitPort::send_startup_ticket(pending.channel, ticket.value().words);
    cubit_channel_close(pending.channel);
    if (sent.is_error())
        return sent.release_error();
#endif

    terminate_process_on_failure.disarm();
    return ProcessAndOutputCapture { process.release_value(), move(output_capture) };
}

ErrorOr<Optional<pid_t>> Process::get_process_pid(StringView process_name, StringView pid_path)
{
    if (!FileSystem::exists(pid_path))
        return OptionalNone {};

    Optional<pid_t> pid;
    {
        auto pid_file = Core::File::open(pid_path, Core::File::OpenMode::Read);
        if (pid_file.is_error()) {
            warnln("Could not open {} PID file '{}': {}", process_name, pid_path, pid_file.error());
            return pid_file.release_error();
        }

        auto contents = pid_file.value()->read_until_eof();
        if (contents.is_error()) {
            warnln("Could not read {} PID file '{}': {}", process_name, pid_path, contents.error());
            return contents.release_error();
        }

        pid = StringView { contents.value() }.to_number<pid_t>();
    }

    if (!pid.has_value()) {
        warnln("{} PID file '{}' exists, but with an invalid PID", process_name, pid_path);
        TRY(FileSystem::remove(pid_path, FileSystem::RecursionMode::Disallowed));
        return OptionalNone {};
    }

    bool const process_not_found = [&pid]() {
#if defined(AK_OS_WINDOWS)
        HANDLE process_handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, *pid);
        if (process_handle == nullptr)
            return true;

        // FIXME: We should create an RAII wrapper around HANDLE objects.
        ScopeGuard handle_guard = [&process_handle] { CloseHandle(process_handle); };
        DWORD exit_code = 0;

        if (GetExitCodeProcess(process_handle, &exit_code) == 0)
            return true;

        return exit_code != STILL_ACTIVE;
#else
        return kill(*pid, 0) < 0;
#endif
    }();

    if (process_not_found) {
        warnln("{} PID file '{}' exists with PID {}, but process cannot be found", process_name, pid_path, *pid);
        TRY(FileSystem::remove(pid_path, FileSystem::RecursionMode::Disallowed));
        return OptionalNone {};
    }

    return pid;
}

// This is heavily based on how SystemServer's Service creates its socket.
ErrorOr<Core::SocketHandle> Process::create_ipc_socket(ByteString const& socket_path)
{
    auto socket_address_un = Core::SocketAddress::local(socket_path).to_sockaddr_un();
    if (!socket_address_un.has_value())
        return Error::from_string_literal("IPC socket path does not fit in sockaddr_un; the runtime directory path is too long");

    if (FileSystem::exists(socket_path))
        TRY(FileSystem::remove(socket_path, FileSystem::RecursionMode::Disallowed));

#if defined(AK_OS_WINDOWS)
    auto socket = TRY(Core::System::socket(AF_LOCAL, SOCK_STREAM, 0));
    TRY(Core::System::set_socket_blocking(socket.native(), false));
    TRY(Core::System::set_close_on_exec(socket, true));
#else
#    ifdef SOCK_NONBLOCK
    auto socket = TRY(Core::System::socket(AF_LOCAL, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
#    else
    auto socket = TRY(Core::System::socket(AF_LOCAL, SOCK_STREAM, 0));

    int option = 1;
    TRY(Core::System::ioctl(socket.fd(), FIONBIO, &option));
    TRY(Core::System::fcntl(socket.fd(), F_SETFD, FD_CLOEXEC));
#    endif

#    if !defined(AK_OS_BSD_GENERIC) && !defined(AK_OS_GNU_HURD)
    TRY(Core::System::fchmod(socket.fd(), 0600));
#    endif
#endif

    TRY(Core::System::bind(socket.native(), reinterpret_cast<sockaddr*>(&*socket_address_un), sizeof(*socket_address_un)));
    TRY(Core::System::listen(socket.native(), 16));

    return socket;
}

ErrorOr<Process::ProcessPaths> Process::paths_for_process(StringView process_name, StringView runtime_directory)
{
    auto socket_path = ByteString::formatted("{}/{}.socket", runtime_directory, process_name);
    auto pid_path = ByteString::formatted("{}/{}.pid", runtime_directory, process_name);

    return ProcessPaths { move(socket_path), move(pid_path) };
}

}
