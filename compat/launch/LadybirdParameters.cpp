/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CuBitPort::own_parameters(): reads this program's typed Ladybird_Parameters
 * value from the launch block. Compiled into LibCore so both C++ helpers and
 * pure-Rust helpers (RequestServer) can verify confinement in SandboxCuBit
 * without linking C++ LibIPC.
 */
#include <AK/ByteString.h>
#include <AK/Optional.h>
#include <AK/StringView.h>
#include <compat/launch/LadybirdLaunch.h>

// compat/cubit/icu-data-parameter.cpp: this program's own value.
extern "C" long cubit_ladybird_parameters_value(char* value, size_t maximum);

namespace CuBitPort {

static constexpr size_t MAXIMUM_PARAMETER_BYTES = 1024;

// A string field of the canonical value: name => "text".
static Optional<ByteString> field(StringView value, StringView name)
{
    auto key = ByteString::formatted("{} => \"", name);
    auto start = value.find(key);
    if (!start.has_value())
        return {};
    auto rest = value.substring_view(*start + key.length());
    auto end = rest.find('"');
    if (!end.has_value())
        return {};
    return ByteString { rest.substring_view(0, *end) };
}

ErrorOr<LadybirdParameters> own_parameters()
{
    char value[MAXIMUM_PARAMETER_BYTES];
    long length = cubit_ladybird_parameters_value(value, sizeof value);
    if (length <= 0)
        return Error::from_string_literal("own_parameters: this program was given no Ladybird_Parameters value");
    StringView text { value, static_cast<size_t>(length) };
    LadybirdParameters parameters;
    struct Field {
        StringView name;
        ByteString* into;
    };
    Field const fields[] = {
        { "icu_data"sv, &parameters.icu_data },
        { "certificate"sv, &parameters.certificate },
        { "install_root"sv, &parameters.install_root },
        { "profile"sv, &parameters.profile },
        { "time_zone"sv, &parameters.time_zone },
    };
    for (auto const& wanted : fields) {
        auto parsed = field(text, wanted.name);
        if (!parsed.has_value())
            return Error::from_string_literal("own_parameters: a malformed Ladybird_Parameters value");
        *wanted.into = parsed.release_value();
    }
    return parameters;
}

}
