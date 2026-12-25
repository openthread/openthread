/*
 *  Copyright (c) 2026, The OpenThread Authors.
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are met:
 *  1. Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *  2. Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *  3. Neither the name of the copyright holder nor the
 *     names of its contributors may be used to endorse or promote products
 *     derived from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 *   This file implements the OpenThread clean-slate TCP service C API.
 */

#include "openthread-core-config.h"

#if OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE

#include <openthread/tcp.h>

#include "common/as_core_type.hpp"
#include "common/code_utils.hpp"
#include "instance/instance.hpp"

using namespace ot;

otMessage *otTcpNewMessage(otInstance *aInstance, const otMessageSettings *aSettings)
{
    OwnedPtr<Message> message;

    IgnoreError(AsCoreType(aInstance).Get<Ip6::TcpService>().NewMessage(Message::Settings::From(aSettings), message));

    return message.Release();
}

otError otTcpConnectionConnect(otInstance *aInstance, const otTcpConnectConfig *aConfig, otTcpConnection **aConn)
{
    Error                        error = kErrorNone;
    Ip6::TcpService::Connection *conn  = nullptr;

    if (aConn != nullptr)
    {
        *aConn = nullptr;
    }

    VerifyOrExit((aConfig != nullptr) && (aConn != nullptr), error = kErrorInvalidArgs);

    SuccessOrExit(error = AsCoreType(aInstance).Get<Ip6::TcpService>().Connect(AsCoreType(aConfig), conn));
    *aConn = conn;

exit:
    return error;
}

void otTcpConnectionSetCallback(otTcpConnection *aConn, otTcpCallback aCallback, void *aContext)
{
    VerifyOrExit(aConn != nullptr);
    AsCoreType(aConn).SetCallback(aCallback, aContext);

exit:
    return;
}

otMessage *otTcpConnectionNewMessage(otTcpConnection *aConn)
{
    OwnedPtr<Message> message;

    VerifyOrExit(aConn != nullptr);
    IgnoreError(AsCoreType(aConn).NewMessage(message));

exit:
    return message.Release();
}

otError otTcpConnectionSendMessage(otTcpConnection *aConn, otMessage *aMessage, uint32_t aFlags)
{
    Error error = kErrorNone;

    VerifyOrExit((aConn != nullptr) && (aMessage != nullptr), error = kErrorInvalidArgs);
    error = AsCoreType(aConn).SendMessage(AsCoreType(aMessage), aFlags);

exit:
    return error;
}

otError otTcpConnectionSend(otTcpConnection *aConn,
                            const uint8_t   *aData,
                            uint16_t         aLength,
                            uint32_t         aFlags,
                            uint16_t        *aWritten)
{
    Error error = kErrorNone;

    if (aWritten != nullptr)
    {
        *aWritten = 0;
    }

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).Send(aData, aLength, aFlags, aWritten);

exit:
    return error;
}

const otMessage *otTcpConnectionGetRxMessage(const otTcpConnection *aConn)
{
    const otMessage *message = nullptr;

    VerifyOrExit(aConn != nullptr);
    message = AsCoreType(aConn).GetRxMessage();

exit:
    return message;
}

otError otTcpConnectionConsumeRx(otTcpConnection *aConn, uint16_t aLength)
{
    Error error = kErrorNone;

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).ConsumeRx(aLength);

exit:
    return error;
}

uint16_t otTcpConnectionRead(otTcpConnection *aConn, uint8_t *aBuffer, uint16_t aMaxLength)
{
    uint16_t bytesRead = 0;

    VerifyOrExit(aConn != nullptr);
    bytesRead = AsCoreType(aConn).Read(aBuffer, aMaxLength);

exit:
    return bytesRead;
}

otError otTcpConnectionShutdownSend(otTcpConnection *aConn)
{
    Error error = kErrorNone;

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).ShutdownSend();

exit:
    return error;
}

void otTcpConnectionClose(otTcpConnection *aConn)
{
    VerifyOrExit(aConn != nullptr);
    AsCoreType(aConn).Close();

exit:
    return;
}

void otTcpConnectionAbort(otTcpConnection *aConn)
{
    VerifyOrExit(aConn != nullptr);
    AsCoreType(aConn).Abort();

exit:
    return;
}

otError otTcpConnectionSetNoDelay(otTcpConnection *aConn, bool aEnable)
{
    Error error = kErrorNone;

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).SetNoDelay(aEnable);

exit:
    return error;
}

otError otTcpConnectionSetKeepAlive(otTcpConnection *aConn,
                                    bool             aEnable,
                                    uint32_t         aIdleMs,
                                    uint32_t         aIntervalMs,
                                    uint8_t          aCount)
{
    Error error = kErrorNone;

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).SetKeepAlive(aEnable, aIdleMs, aIntervalMs, aCount);

exit:
    return error;
}

otError otTcpConnectionSetRxWindowMax(otTcpConnection *aConn, uint32_t aMaxWindow)
{
    Error error = kErrorNone;

    VerifyOrExit(aConn != nullptr, error = kErrorInvalidArgs);
    error = AsCoreType(aConn).SetRxWindowMax(aMaxWindow);

exit:
    return error;
}

otError otTcpConnectionGetInfo(const otTcpConnection *aConn, otTcpConnectionInfo *aInfo)
{
    Error error = kErrorNone;

    VerifyOrExit((aConn != nullptr) && (aInfo != nullptr), error = kErrorInvalidArgs);
    error = AsCoreType(aConn).GetInfo(AsCoreType(aInfo));

exit:
    return error;
}

otError otTcpServerListen(otInstance *aInstance, const otTcpServerConfig *aConfig, otTcpServer **aServer)
{
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS == 0
    OT_UNUSED_VARIABLE(aInstance);
#endif
    Error error = kErrorNone;

    if (aServer != nullptr)
    {
        *aServer = nullptr;
    }

    VerifyOrExit((aConfig != nullptr) && (aServer != nullptr), error = kErrorInvalidArgs);

#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    {
        Ip6::TcpService::Server *server = nullptr;

        SuccessOrExit(error = AsCoreType(aInstance).Get<Ip6::TcpService>().Listen(AsCoreType(aConfig), server));
        *aServer = server;
    }
#else
    error = kErrorNotImplemented;
#endif

exit:
    return error;
}

void otTcpServerStop(otTcpServer *aServer)
{
#if OPENTHREAD_CONFIG_TCP_MAX_SERVERS > 0
    VerifyOrExit(aServer != nullptr);
    AsCoreType(aServer).Stop();

exit:
    return;
#else
    OT_UNUSED_VARIABLE(aServer);
#endif
}

#endif // OPENTHREAD_CONFIG_PLATFORM_TCP_ENABLE || OPENTHREAD_CONFIG_TCP_NATIVE_ENABLE
