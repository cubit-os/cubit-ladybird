/*
 * Copyright (c) 2020, Andreas Kling <andreas@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * CuBit Ladybird port: Ladybird's Libraries/LibIPC/Forward.h with one change,
 * Transport is TransportCuBit (compat/overlay/include/LibIPC/TransportCuBit.h).
 * Kept under the upstream file's license.
 */

#pragma once

#include <AK/Concepts.h>
#include <AK/Error.h>
#include <AK/Platform.h>

namespace IPC {

class Attachment;
class Decoder;
class Encoder;
class Message;
class MessageBuffer;
class File;
class HandleBroker;
struct HandleBrokerRequest;
struct HandleBrokerResponse;
class HandleBrokerServer;
class LocalHandleBroker;
class ReplyScope;
class Stub;
class SyncRequestCanceller;
class ThreadSafeMessagePoster;
class TransportHandle;
struct RawAttachment;

// CuBit (compat/overlay/replacements.txt): a CuBit channel, never a socket.
class TransportCuBit;
using Transport = TransportCuBit;

template<typename LocalEndpoint>
class ChannelEnd;

enum class ReplyError : u8;

template<typename... Values>
class Reply;

template<typename T>
class ReplyCallback;

template<typename T>
ErrorOr<void> encode(Encoder&, T const&);

template<typename T>
ErrorOr<T> decode(Decoder&);

// NB: Declared here so that a codec specialized for one enum, wherever it is declared, specializes these and not the
//     templates above.
template<Enum T>
ErrorOr<void> encode(Encoder&, T const&);

template<Enum T>
ErrorOr<T> decode(Decoder&);

using MessageDataType = Vector<u8, 1024>;

}
