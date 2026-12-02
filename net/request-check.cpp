/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ladybird-request-check: RequestServer's network path without its IPC.
 *
 * Each URL is fetched the way RequestServer fetches it: the name goes
 * through RequestServer's own resolver (Resolver::default_resolver(),
 * Ladybird's default "system DNS" settings, so LibDNS asks getaddrinfo, and
 * on CuBit the libc hands the name to netstack), curl is pinned to what it
 * resolved (build_curl_resolve_list), TLS is OpenSSL under RequestServer's
 * own context policy (configure_ssl_context) with the roots from
 * --certificate, and the transfers run on a Core::EventLoop through curl's
 * multi interface, one Core::Notifier per socket, as ConnectionFromClient
 * drives them. Only the IPC to WebContent is missing.
 *
 *   ladybird-request-check --certificate ROOTS.pem [--expect TEXT] URL...
 *
 * For each URL it writes one line,
 *   request-check: <url> ok status=<code> http=<version> bytes=<n> resolved=<addresses>
 * or "request-check: <url> FAIL <reason>", then "request-check: done <passed>/<total>",
 * and exits 0 only when every URL answered 200 and (with --expect) its body
 * holds TEXT.
 */

#include <AK/ByteBuffer.h>
#include <AK/HashMap.h>
#include <AK/kmalloc.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Vector.h>
#include <LibCore/ArgsParser.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Notifier.h>
#include <LibCore/Timer.h>
#include <LibMain/Main.h>
#include <LibURL/Parser.h>
#include <LibURL/URL.h>
#include <RequestServer/CURL.h>
#include <RequestServer/Resolver.h>
#include <RequestServer/ResourceSubstitutionMap.h>

// RequestServer's main.cpp defines this; the service code it links reads it.
namespace RequestServer {

OwnPtr<ResourceSubstitutionMap> g_resource_substitution_map;

}

namespace {

struct Transfer {
    AK_ALLOC_WITH_KMALLOC;

    ByteString url;
    ByteString host;
    u16 port { 0 };
    ByteString resolved;
    ByteBuffer body;
    CURL* easy { nullptr };
    curl_slist* resolve_list { nullptr };
    bool finished { false };
    bool passed { false };
};

CURLM* s_multi { nullptr };
RefPtr<Core::Timer> s_timer;
HashMap<int, NonnullRefPtr<Core::Notifier>> s_read_notifiers;
HashMap<int, NonnullRefPtr<Core::Notifier>> s_write_notifiers;
Vector<NonnullOwnPtr<Transfer>> s_transfers;
StringView s_expect;
size_t s_unfinished { 0 };

void finish(Transfer& transfer, bool passed, ByteString const& line)
{
    if (transfer.finished)
        return;
    transfer.finished = true;
    transfer.passed = passed;
    outln("request-check: {} {}", transfer.url, line);
    if (--s_unfinished == 0) {
        size_t passed_count = 0;
        for (auto const& t : s_transfers)
            passed_count += t->passed ? 1 : 0;
        outln("request-check: done {}/{}", passed_count, s_transfers.size());
        Core::EventLoop::current().quit(passed_count == s_transfers.size() ? 0 : 1);
    }
}

void check_done()
{
    int queued = 0;
    while (auto* message = curl_multi_info_read(s_multi, &queued)) {
        if (message->msg != CURLMSG_DONE)
            continue;
        Transfer* transfer = nullptr;
        curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, &transfer);
        VERIFY(transfer);
        long status = 0;
        long version = 0;
        curl_easy_getinfo(message->easy_handle, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(message->easy_handle, CURLINFO_HTTP_VERSION, &version);
        curl_multi_remove_handle(s_multi, message->easy_handle);
        if (message->data.result != CURLE_OK) {
            finish(*transfer, false, ByteString::formatted("FAIL curl: {}", curl_easy_strerror(message->data.result)));
            continue;
        }
        auto body = StringView { transfer->body.bytes() };
        auto http = version == CURL_HTTP_VERSION_2_0 ? "2"sv : version == CURL_HTTP_VERSION_1_1 ? "1.1"sv : version == CURL_HTTP_VERSION_1_0 ? "1.0"sv : "other"sv;
        if (status != 200) {
            finish(*transfer, false, ByteString::formatted("FAIL status={} http={}", status, http));
            continue;
        }
        if (!s_expect.is_empty() && !body.contains(s_expect)) {
            finish(*transfer, false, ByteString::formatted("FAIL status=200 but the body ({} bytes) lacks '{}'", body.length(), s_expect));
            continue;
        }
        finish(*transfer, true, ByteString::formatted("ok status={} http={} bytes={} resolved={}", status, http, body.length(), transfer->resolved));
    }
}

int on_socket(CURL*, curl_socket_t socket, int what, void*, void*)
{
    if (what == CURL_POLL_REMOVE) {
        s_read_notifiers.remove(socket);
        s_write_notifiers.remove(socket);
        return 0;
    }
    auto update = [socket, what](auto& notifiers, Core::NotificationType type, int poll_flag, int select_flag) {
        if (!(what & poll_flag)) {
            if (auto notifier = notifiers.get(socket); notifier.has_value())
                notifier.value()->set_enabled(false);
            return;
        }
        auto& notifier = notifiers.ensure(socket, [socket, type, select_flag] {
            auto notifier = Core::Notifier::construct(socket, type);
            notifier->on_activation = [socket, select_flag] {
                int running = 0;
                curl_multi_socket_action(s_multi, socket, select_flag, &running);
                check_done();
            };
            return notifier;
        });
        notifier->set_enabled(true);
    };
    update(s_read_notifiers, Core::NotificationType::Read, CURL_POLL_IN, CURL_CSELECT_IN);
    update(s_write_notifiers, Core::NotificationType::Write, CURL_POLL_OUT, CURL_CSELECT_OUT);
    return 0;
}

int on_timer(CURLM*, long timeout_ms, void*)
{
    if (timeout_ms < 0)
        s_timer->stop();
    else
        s_timer->restart(AK::Duration::from_milliseconds(timeout_ms));
    return 0;
}

size_t on_body(char* data, size_t size, size_t count, void* user_data)
{
    auto& transfer = *static_cast<Transfer*>(user_data);
    if (transfer.body.try_append(data, size * count).is_error())
        return 0;
    return size * count;
}

void start(Transfer& transfer, DNS::LookupResult const& result)
{
    transfer.resolved = RequestServer::build_curl_resolve_list(result, transfer.host, transfer.port);
    transfer.resolve_list = curl_slist_append(nullptr, transfer.resolved.characters());
    auto* easy = curl_easy_init();
    transfer.easy = easy;
    curl_easy_setopt(easy, CURLOPT_PRIVATE, &transfer);
    curl_easy_setopt(easy, CURLOPT_URL, transfer.url.characters());
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_RESOLVE, transfer.resolve_list);
    curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
    curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "Mozilla/5.0 (CuBit) Ladybird request-check");
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &transfer);
    if (auto const& roots = RequestServer::default_certificate_path(); !roots.is_empty())
        curl_easy_setopt(easy, CURLOPT_CAINFO, roots.characters());
    curl_easy_setopt(easy, CURLOPT_SSL_CTX_FUNCTION, RequestServer::configure_ssl_context);
    curl_easy_setopt(easy, CURLOPT_SSL_CTX_DATA, nullptr);
    curl_multi_add_handle(s_multi, easy);
}

}

ErrorOr<int> ladybird_main(Main::Arguments arguments)
{
    StringView certificate;
    Vector<StringView> urls;
    Core::ArgsParser parser;
    parser.add_option(certificate, "The root certificates (PEM) to trust", "certificate", 'C', "path");
    parser.add_option(s_expect, "Text each body must hold", "expect", 0, "text");
    parser.add_positional_argument(urls, "URLs to fetch", "url");
    parser.parse(arguments);

    Core::EventLoop event_loop;
    if (!certificate.is_empty())
        RequestServer::set_default_certificate_path(certificate);
    TRY(RequestServer::initialize_libcurl());
    s_multi = curl_multi_init();
    if (!s_multi) {
        // curl makes its wake-up pair here (a pipe, eventfd or socketpair) and fails without one.
        outln("request-check: FAIL curl_multi_init");
        outln("request-check: done 0/{}", urls.size());
        return 1;
    }
    curl_multi_setopt(s_multi, CURLMOPT_SOCKETFUNCTION, on_socket);
    curl_multi_setopt(s_multi, CURLMOPT_TIMERFUNCTION, on_timer);
    s_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(0), [] {
        int running = 0;
        curl_multi_socket_action(s_multi, CURL_SOCKET_TIMEOUT, 0, &running);
        check_done();
    });

    auto resolver = RequestServer::Resolver::default_resolver();
    for (auto url_text : urls) {
        auto transfer = make<Transfer>();
        transfer->url = url_text;
        s_transfers.append(move(transfer));
    }
    s_unfinished = s_transfers.size();
    for (auto& transfer : s_transfers) {
        auto url = URL::Parser::basic_parse(transfer->url);
        if (!url.has_value() || !url->host().has_value()) {
            finish(*transfer, false, ByteString { "FAIL not a URL with a host"sv });
            continue;
        }
        transfer->host = url->serialized_host().to_byte_string();
        transfer->port = url->port_or_default();
        auto* raw = transfer.ptr();
        resolver->dns.lookup(transfer->host, DNS::Messages::Class::IN, { DNS::Messages::ResourceType::A, DNS::Messages::ResourceType::AAAA })
            ->when_rejected([raw](auto const& error) {
                finish(*raw, false, ByteString::formatted("FAIL resolve: {}", error));
            })
            .when_resolved([raw](auto const& result) {
                if (!result->has_cached_addresses()) {
                    finish(*raw, false, ByteString { "FAIL resolve: no addresses"sv });
                    return;
                }
                start(*raw, *result);
            });
    }
    if (s_transfers.is_empty()) {
        warnln("request-check: no URLs");
        return 2;
    }
    return event_loop.exec();
}
