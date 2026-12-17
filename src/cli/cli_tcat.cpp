/*
 *  Copyright (c) 2023, The OpenThread Authors.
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

#include "openthread-core-config.h"

#include "cli/cli_tcat.hpp"
#include "cli/cli_utils.hpp"
#include "common/code_utils.hpp"
#include "common/debug.hpp"
#include "common/string.hpp"

#if OPENTHREAD_CONFIG_BLE_TCAT_ENABLE && OPENTHREAD_CONFIG_CLI_BLE_SECURE_ENABLE
#include <mbedtls/base64.h>
#include <mbedtls/x509_crt.h>
#endif

#include <openthread/ble_secure.h>
#include <openthread/error.h>
#include <openthread/netdiag.h>
#include <openthread/tcat.h>
#include <openthread/platform/ble.h>

#if OPENTHREAD_CONFIG_BLE_TCAT_ENABLE && OPENTHREAD_CONFIG_CLI_BLE_SECURE_ENABLE

#define CERT_SET_COUNT 2
#define CERT_MAX_SIZE 1024
#define KEY_MAX_SIZE 512

// DeviceCert1 default identity for TCAT certification testing.
// DeviceCert2 extra example.
// WARNING: storage of private keys in code or program memory MUST NOT be used in production.
// The below code is for testing purposes only. For production, secure key storage must be
// used to store private keys.
static const char *const OT_CLI_TCAT_X509_CERT[CERT_SET_COUNT] = {R"(
-----BEGIN CERTIFICATE-----
MIIB6TCCAZCgAwIBAgICNekwCgYIKoZIzj0EAwIwcTEmMCQGA1UEAwwdVGhyZWFk
IENlcnRpZmljYXRpb24gRGV2aWNlQ0ExGTAXBgNVBAoMEFRocmVhZCBHcm91cCBJ
bmMxEjAQBgNVBAcMCVNhbiBSYW1vbjELMAkGA1UECAwCQ0ExCzAJBgNVBAYTAlVT
MCAXDTI0MDUwNzA5Mzk0NVoYDzI5OTkxMjMxMDkzOTQ1WjA8MSEwHwYDVQQDDBhU
Q0FUIEV4YW1wbGUgRGV2aWNlQ2VydDExFzAVBgNVBAUTDjQ3MjMtOTgzMy0wMDAx
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE11h/4vKZXVXv+1GDZo066spItloT
dpCi0bux0jvpQSHLdQBIc+40zVCxMDRUvbX//vJKGsSJKOVUlCojQ2wIdqNLMEkw
HwYDVR0jBBgwFoAUX6sbKWiIodS0MaiGYefnZlnt+BkwEAYJKwYBBAGC3yoCBAMC
AQUwFAYJKwYBBAGC3yoDBAcEBSABAQEBMAoGCCqGSM49BAMCA0cAMEQCIHWu+Rd1
VRlzrD8KbuyJcJFTXh2sQ9UIrFIA7+4e/GVcAiAVBdGqTxbt3TGkBBllpafAUB2/
s0GJj7E33oblqy5eHQ==
-----END CERTIFICATE-----
)",
                                                                  R"(
-----BEGIN CERTIFICATE-----
MIIB6TCCAZCgAwIBAgICNeowCgYIKoZIzj0EAwIwcTEmMCQGA1UEAwwdVGhyZWFk
IENlcnRpZmljYXRpb24gRGV2aWNlQ0ExGTAXBgNVBAoMEFRocmVhZCBHcm91cCBJ
bmMxEjAQBgNVBAcMCVNhbiBSYW1vbjELMAkGA1UECAwCQ0ExCzAJBgNVBAYTAlVT
MCAXDTI0MDUwNzA5Mzk0NVoYDzI5OTkxMjMxMDkzOTQ1WjA8MSEwHwYDVQQDDBhU
Q0FUIEV4YW1wbGUgRGV2aWNlQ2VydDIxFzAVBgNVBAUTDjQ3MjMtOTgzMy0wMDAy
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE30GMkqSBj3049NtK6G/MRTqcDxpm
i1LxTpSxFIB7P9HVoVM7Cd9X6bBUp5FrSZI+KHtX2HKtXzmzsdJ3gxAmi6NLMEkw
HwYDVR0jBBgwFoAUX6sbKWiIodS0MaiGYefnZlnt+BkwEAYJKwYBBAGC3yoCBAMC
AQUwFAYJKwYBBAGC3yoDBAcEBSABAQEBMAoGCCqGSM49BAMCA0cAMEQCIAbZzVbC
toNYgSWSgxRGzLRo1YJANqRC7yRtJNKTdQ1ZAiAlgGxEW2lkxCAGPUK1m9Wbb4kl
7AhBhYlK6vZz/omTsQ==
-----END CERTIFICATE-----
)"};

static const char *const OT_CLI_TCAT_PRIV_KEY[CERT_SET_COUNT] = {R"(
-----BEGIN EC PRIVATE KEY-----
MHcCAQEEIIqKM1QTlNaquV74W6Viz/ggXoLqlPOP6LagSyaFO3oUoAoGCCqGSM49
AwEHoUQDQgAE11h/4vKZXVXv+1GDZo066spItloTdpCi0bux0jvpQSHLdQBIc+40
zVCxMDRUvbX//vJKGsSJKOVUlCojQ2wIdg==
-----END EC PRIVATE KEY----- 
)",
                                                                 R"(
-----BEGIN EC PRIVATE KEY-----
MHcCAQEEIP7Al8tJA3QgwD3yIuOSEmJkT3GlWmcHQ59JfhZOjSdUoAoGCCqGSM49
AwEHoUQDQgAE30GMkqSBj3049NtK6G/MRTqcDxpmi1LxTpSxFIB7P9HVoVM7Cd9X
6bBUp5FrSZI+KHtX2HKtXzmzsdJ3gxAmiw==
-----END EC PRIVATE KEY----- 
)"};

#define OT_CLI_TCAT_TRUSTED_ROOT_CERTIFICATE                             \
    "-----BEGIN CERTIFICATE-----\n"                                      \
    "MIICOzCCAeGgAwIBAgIJAKOc2hehOGoBMAoGCCqGSM49BAMCMHExJjAkBgNVBAMM\n" \
    "HVRocmVhZCBDZXJ0aWZpY2F0aW9uIERldmljZUNBMRkwFwYDVQQKDBBUaHJlYWQg\n" \
    "R3JvdXAgSW5jMRIwEAYDVQQHDAlTYW4gUmFtb24xCzAJBgNVBAgMAkNBMQswCQYD\n" \
    "VQQGEwJVUzAeFw0yNDA1MDMyMDAyMThaFw00NDA0MjgyMDAyMThaMHExJjAkBgNV\n" \
    "BAMMHVRocmVhZCBDZXJ0aWZpY2F0aW9uIERldmljZUNBMRkwFwYDVQQKDBBUaHJl\n" \
    "YWQgR3JvdXAgSW5jMRIwEAYDVQQHDAlTYW4gUmFtb24xCzAJBgNVBAgMAkNBMQsw\n" \
    "CQYDVQQGEwJVUzBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABGy850VBIPTkN3oL\n" \
    "x++zIUsZk2k26w4fuieFz9oNvjdb5W14+Yf3mvGWsl4NHyLxqhmamVAR4h7zWRlZ\n" \
    "0XyMVpKjYjBgMB4GA1UdEQQXMBWBE3RvbUB0aHJlYWRncm91cC5vcmcwDgYDVR0P\n" \
    "AQH/BAQDAgGGMA8GA1UdEwEB/wQFMAMBAf8wHQYDVR0OBBYEFF+rGyloiKHUtDGo\n" \
    "hmHn52ZZ7fgZMAoGCCqGSM49BAMCA0gAMEUCIQCTq1qjPZs9fAJB6ppTXs588Pnu\n" \
    "eVFOwC8bd//D99KiHAIgU84kwFHIyDvFqu6y+u1hFqBGsiuTmKwZ2PHhVe/xK1k=\n" \
    "-----END CERTIFICATE-----\n"

namespace ot {
namespace Cli {

otTcatAdvertisedDeviceId sAdvertisedDeviceIds[OT_TCAT_DEVICE_ID_MAX];
otTcatGeneralDeviceId    sGeneralDeviceId;

#if !defined(MBEDTLS_X509_REMOVE_INFO)
// Scratch buffer for rendering a certificate as human-readable text.
static char sTextBuffer[2048];
#endif

const char kPskdVendor[]              = "JJJJJJ";
const char kInstallVendor[]           = "InstallCode";
const char kApplicationServiceName1[] = "echo";
const char kApplicationServiceName2[] = "discard";

static bool IsDeviceIdSet(void)
{
    bool ret = false;
    for (const otTcatAdvertisedDeviceId &vendorDeviceId : sAdvertisedDeviceIds)
    {
        if (vendorDeviceId.mDeviceIdType != OT_TCAT_DEVICE_ID_EMPTY)
        {
            ExitNow(ret = true);
        }
    }
exit:
    return ret;
}

static void HandleBleSecureReceive(otInstance               *aInstance,
                                   const otMessage          *aMessage,
                                   int32_t                   aOffset,
                                   otTcatApplicationProtocol aTcatApplicationProtocol,
                                   void                     *aContext)
{
    OT_UNUSED_VARIABLE(aContext);

    static constexpr int kTextMaxLen = 100;

    if (aTcatApplicationProtocol == OT_TCAT_APPLICATION_PROTOCOL_1 ||
        aTcatApplicationProtocol == OT_TCAT_APPLICATION_PROTOCOL_VENDOR)
    {
        uint8_t  buf[kTextMaxLen];
        uint16_t nLen = otMessageRead(aMessage, static_cast<uint16_t>(aOffset), buf, sizeof(buf));
        IgnoreReturnValue(otBleSecureSendApplicationTlv(aInstance, OT_TCAT_APPLICATION_PROTOCOL_RESPONSE, buf, nLen));
    }
    else if (aTcatApplicationProtocol == OT_TCAT_APPLICATION_PROTOCOL_2)
    {
        uint8_t status = OT_TCAT_STATUS_SUCCESS;
        IgnoreReturnValue(otBleSecureSendApplicationTlv(aInstance, OT_TCAT_APPLICATION_PROTOCOL_STATUS, &status, 1));
    }
}

/**
 * @cli tcat advid
 * @code
 * tcat advid ianapen f378aabb
 * Done
 * @endcode
 * @cparam tcat advid [@ca{id_type}] [@ca{value}]
 * * The `id_type` has five possible values:
 *   * `clear` - removes all previously set advertised IDs.
 *   * `oui` - sets OUI ID type.
 *   * `discriminator` - sets discriminator ID type.
 *   * `ianapen` - sets IANA PEN ID type.
 *   * `app` - sets application protocol ID type.
 * * The `value` hexstring value of the ID.
 * @par
 * Sets/clears advertised ID type and value.
 */
template <> otError Tcat::Process<Cmd("advid")>(Arg aArgs[])
{
    otError                  error            = OT_ERROR_NONE;
    otTcatAdvertisedDeviceId devId            = {};
    static const char *const kVendorIdTypes[] = {"clear", "oui", "discriminator", "ianapen", "app"};

    mVendorInfo.mAdvertisedDeviceIds = sAdvertisedDeviceIds;

    if (aArgs[0].IsEmpty())
    {
        if (mVendorInfo.mAdvertisedDeviceIds[0].mDeviceIdType != OT_TCAT_DEVICE_ID_EMPTY)
        {
            OutputLine("Set advertisedIds:");
            for (size_t i = 0; mVendorInfo.mAdvertisedDeviceIds[i].mDeviceIdType != OT_TCAT_DEVICE_ID_EMPTY; i++)
            {
                OutputFormat("type %s, value: ", kVendorIdTypes[mVendorInfo.mAdvertisedDeviceIds[i].mDeviceIdType]);
                OutputBytesLine(const_cast<uint8_t *>(mVendorInfo.mAdvertisedDeviceIds[i].mDeviceId),
                                mVendorInfo.mAdvertisedDeviceIds[i].mDeviceIdLen);
            }
        }
        ExitNow();
    }

    if (aArgs[0] == kVendorIdTypes[OT_TCAT_DEVICE_ID_OUI])
    {
        devId.mDeviceIdType = OT_TCAT_DEVICE_ID_OUI;
    }
    else if (aArgs[0] == kVendorIdTypes[OT_TCAT_DEVICE_ID_DISCRIMINATOR])
    {
        devId.mDeviceIdType = OT_TCAT_DEVICE_ID_DISCRIMINATOR;
    }
    else if (aArgs[0] == kVendorIdTypes[OT_TCAT_DEVICE_ID_IANAPEN])
    {
        devId.mDeviceIdType = OT_TCAT_DEVICE_ID_IANAPEN;
    }
    else if (aArgs[0] == kVendorIdTypes[OT_TCAT_DEVICE_ID_APPLICATION_PROTOCOL])
    {
        devId.mDeviceIdType = OT_TCAT_DEVICE_ID_APPLICATION_PROTOCOL;
    }
    else if (aArgs[0] == kVendorIdTypes[OT_TCAT_DEVICE_ID_EMPTY])
    {
        for (otTcatAdvertisedDeviceId &vendorDeviceId : sAdvertisedDeviceIds)
        {
            vendorDeviceId.mDeviceIdType = OT_TCAT_DEVICE_ID_EMPTY;
            vendorDeviceId.mDeviceIdLen  = 0;
        }

        // Update the vendor info to remove advertised device IDs if the TCAT agent is already started
        if (otBleSecureIsTcatAgentStarted(GetInstancePtr()))
        {
            SuccessOrExit(error = otBleSecureSetTcatVendorInfo(GetInstancePtr(), &mVendorInfo));
        }

        ExitNow();
    }
    else
    {
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    if (!aArgs[1].IsEmpty() && aArgs[1].GetLength() < (OT_TCAT_MAX_ADVERTISED_DEVICEID_SIZE * 2 + 1))
    {
        otTcatAdvertisedDeviceId  advDeviceIdBackup;
        otTcatAdvertisedDeviceId *advDeviceIdChanged = nullptr;

        devId.mDeviceIdLen = OT_TCAT_MAX_ADVERTISED_DEVICEID_SIZE;
        SuccessOrExit(error = aArgs[1].ParseAsHexString(devId.mDeviceIdLen, devId.mDeviceId));
        for (otTcatAdvertisedDeviceId &vendorDeviceId : sAdvertisedDeviceIds)
        {
            if (vendorDeviceId.mDeviceIdType == devId.mDeviceIdType ||
                vendorDeviceId.mDeviceIdType == OT_TCAT_DEVICE_ID_EMPTY)
            {
                advDeviceIdBackup  = vendorDeviceId;
                vendorDeviceId     = devId;
                advDeviceIdChanged = &vendorDeviceId;
                break;
            }
        }

        // Update the vendor info with the new advertised device IDs if the TCAT agent is already started
        if (otBleSecureIsTcatAgentStarted(GetInstancePtr()))
        {
            error = otBleSecureSetTcatVendorInfo(GetInstancePtr(), &mVendorInfo);
            if (error != kErrorNone && advDeviceIdChanged != nullptr)
            {
                *advDeviceIdChanged = advDeviceIdBackup;
            }

            SuccessOrExit(error);
        }
    }
    else
    {
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }
exit:
    return error;
}

/**
 * @cli tcat certid
 * @code
 * tcat certid 0
 * Done
 * @endcode
 * @cparam tcat certid [@ca{value}]
 * * The `value` int value of the ID.
 * @par
 * Selects a predefined certificate.
 */
template <> otError Tcat::Process<Cmd("certid")>(Arg aArgs[])
{
    otError error         = OT_ERROR_NONE;
    uint8_t certCandidate = 0;

    if (aArgs[0].IsEmpty())
    {
        OutputLine("%d", mSelectedCert);
        ExitNow();
    }

    SuccessOrExit(error = aArgs[0].ParseAsUint8(certCandidate));

    VerifyOrExit(certCandidate < CERT_SET_COUNT, error = OT_ERROR_INVALID_ARGS);

    mSelectedCert = certCandidate;

exit:
    return error;
}

/**
 * @cli tcat commcert
 * @code
 * tcat commcert
 * cert. version     : 3
 * serial number     : 0E:1A:84
 * issuer name       : CN=Thread Certification DeviceCA, O=Thread Group Inc, L=San Ramon, ST=CA, C=US
 * subject name      : CN=TCAT Example CommCert2, serialNumber=3523-1543-0002
 * issued  on        : 2026-11-26 15:21:54
 * expires on        : 2030-11-26 15:21:54
 * signed using      : ECDSA with SHA256
 * EC key size       : 256 bits
 * Thread domain name: DefaultDomain
 * network name      : OpenThread-c64e
 * extended PAN ID   : ef1398c2fd504b67
 * TCAT authorization: version 1
 *   commissioning   : allowed (requires pskd, network name, extended pan id, thread domain (0x1f))
 *   extraction      : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
 *   decommissioning : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
 *   application     : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
 * Done
 * @endcode
 * @code
 * tcat commcert -p
 * -----BEGIN CERTIFICATE-----
 * MIIB1TCCAXugAwIBAgIDDhqDMAoGCCqGSM49BAMCMHExJjAkBgNVBAMMHVRocmVh
 * ...
 * -----END CERTIFICATE-----
 * Done
 * @endcode
 * @code
 * tcat commcert -x
 * 308201d53082017ba003020102...
 * Done
 * @endcode
 * @cparam tcat commcert [-p|-x]
 * * No argument: prints the certificate fields in human-readable form, followed by the Thread attributes
 *   (OID 1.3.6.1.4.1.44970.x) present in the certificate, including the decoded TCAT authorization field.
 * * `-p`: prints the certificate in PEM format.
 * * `-x`: prints the DER-encoded certificate as a hex string.
 * @par
 * Prints the stored X.509 certificate of the TCAT Commissioner. This is the certificate a TCAT Commissioner
 * retrieves with the Get Commissioner Certificate TLV (0x25).
 * @sa otBleSecureGetTcatCommissionerCertificate
 * @sa otBleSecureGetThreadAttributeFromTcatCommissionerCertificate
 * @sa otBleSecureGetTcatCommissionerAuthorizationField
 */
template <> otError Tcat::Process<Cmd("commcert")>(Arg aArgs[])
{
    enum Format : uint8_t
    {
        kFormatInfo,
        kFormatPem,
        kFormatHex,
    };

    otError  error = OT_ERROR_NONE;
    Format   format;
    uint8_t  cert[kCommissionerCertMaxLength];
    uint16_t certLength = sizeof(cert);

    if (aArgs[0].IsEmpty())
    {
        format = kFormatInfo;
    }
    else if (aArgs[0] == "-p")
    {
        format = kFormatPem;
    }
    else if (aArgs[0] == "-x")
    {
        format = kFormatHex;
    }
    else
    {
        ExitNow(error = OT_ERROR_INVALID_ARGS);
    }

    VerifyOrExit(aArgs[1].IsEmpty(), error = OT_ERROR_INVALID_ARGS);

    SuccessOrExit(error = otBleSecureGetTcatCommissionerCertificate(GetInstancePtr(), cert, &certLength));

    switch (format)
    {
    case kFormatInfo:
        SuccessOrExit(error = OutputCertificateInfo(cert, certLength));
        error = OutputCertificateThreadAttributes();
        break;
    case kFormatPem:
        error = OutputCertificatePem(cert, certLength);
        break;
    case kFormatHex:
        OutputBytesLine(cert, certLength);
        break;
    }

exit:
    return error;
}

otError Tcat::OutputCertificateInfo(const uint8_t *aCert, uint16_t aCertLength)
{
#if defined(MBEDTLS_X509_REMOVE_INFO)
    // The generic certificate fields cannot be decoded, only the Thread attributes are output.
    OT_UNUSED_VARIABLE(aCert);
    OT_UNUSED_VARIABLE(aCertLength);

    return OT_ERROR_NONE;
#else
    otError          error = OT_ERROR_NONE;
    mbedtls_x509_crt crt;
    char            *line;

    mbedtls_x509_crt_init(&crt);

    VerifyOrExit(mbedtls_x509_crt_parse_der_nocopy(&crt, aCert, aCertLength) == 0, error = OT_ERROR_PARSE);
    VerifyOrExit(mbedtls_x509_crt_info(sTextBuffer, sizeof(sTextBuffer), "", &crt) >= 0, error = OT_ERROR_NO_BUFS);

    line = sTextBuffer;

    while (*line != '\0')
    {
        char *end = strchr(line, '\n');

        if (end != nullptr)
        {
            *end = '\0';
        }

        OutputLine("%s", line);

        if (end == nullptr)
        {
            break;
        }

        line = end + 1;
    }

exit:
    mbedtls_x509_crt_free(&crt);
    return error;
#endif
}

otError Tcat::OutputCertificateThreadAttributes(void)
{
    static constexpr uint8_t kMaxAttributeLength = 64;

    struct StringAttribute
    {
        otTcatCertificateAttribute mAttribute;
        const char                *mLabel;
    };

    static const StringAttribute kStringAttributes[] = {
        {OT_TCAT_CERTIFICATE_ATTRIBUTE_DOMAIN_NAME, "Thread domain name"},
        {OT_TCAT_CERTIFICATE_ATTRIBUTE_NETWORK_NAME, "network name"},
    };

    otError                  error;
    uint8_t                  attribute[kMaxAttributeLength];
    size_t                   length;
    otTcatAuthorizationField authField;

    length = sizeof(attribute);
    error  = otBleSecureGetThreadAttributeFromTcatCommissionerCertificate(
        GetInstancePtr(), OT_TCAT_CERTIFICATE_ATTRIBUTE_THREAD_VERSION, attribute, &length);

    if (error == OT_ERROR_NONE)
    {
        uint32_t version = 0;

        // DER INTEGER content: big-endian, at most four bytes for a Thread version.
        VerifyOrExit((length > 0) && (length <= sizeof(version)), error = OT_ERROR_PARSE);

        for (size_t i = 0; i < length; i++)
        {
            version = (version << 8) | attribute[i];
        }

        OutputLine("%-18s: %lu", "Thread version", ToUlong(version));
    }
    else
    {
        VerifyOrExit(error == OT_ERROR_NOT_FOUND);
    }

    for (const StringAttribute &stringAttribute : kStringAttributes)
    {
        length = sizeof(attribute);
        error  = otBleSecureGetThreadAttributeFromTcatCommissionerCertificate(
            GetInstancePtr(), stringAttribute.mAttribute, attribute, &length);

        if (error == OT_ERROR_NONE)
        {
            OutputLine("%-18s: %.*s", stringAttribute.mLabel, static_cast<int>(length),
                       reinterpret_cast<const char *>(attribute));
        }
        else
        {
            VerifyOrExit(error == OT_ERROR_NOT_FOUND);
        }
    }

    length = sizeof(attribute);
    error  = otBleSecureGetThreadAttributeFromTcatCommissionerCertificate(
        GetInstancePtr(), OT_TCAT_CERTIFICATE_ATTRIBUTE_EXTENDED_PAN_ID, attribute, &length);

    if (error == OT_ERROR_NONE)
    {
        OutputFormat("%-18s: ", "extended PAN ID");
        OutputBytesLine(attribute, static_cast<uint16_t>(length));
    }
    else
    {
        VerifyOrExit(error == OT_ERROR_NOT_FOUND);
    }

    SuccessOrExit(error = otBleSecureGetTcatCommissionerAuthorizationField(GetInstancePtr(), &authField));

    OutputLine("%-18s: version %u", "TCAT authorization", authField.mVersion);
    OutputAuthorizationFlags("  commissioning", authField.mCommissioningFlags);
    OutputAuthorizationFlags("  extraction", authField.mExtractionFlags);
    OutputAuthorizationFlags("  decommissioning", authField.mDecommissioningFlags);
    OutputAuthorizationFlags("  application", authField.mApplicationFlags);

exit:
    return error;
}

void Tcat::OutputAuthorizationFlags(const char *aLabel, uint8_t aFlags)
{
    // In a TCAT Commissioner certificate, the access flag allows the command class, and every other set flag is a
    // requirement that must be met before access is granted.

    struct FlagName
    {
        uint8_t     mFlag;
        const char *mName;
    };

    static constexpr uint8_t kKnownFlags = OT_TCAT_AUTHORIZATION_FLAG_ACCESS | OT_TCAT_AUTHORIZATION_FLAG_PSKD |
                                           OT_TCAT_AUTHORIZATION_FLAG_NETWORK_NAME |
                                           OT_TCAT_AUTHORIZATION_FLAG_EXTENDED_PAN_ID |
                                           OT_TCAT_AUTHORIZATION_FLAG_THREAD_DOMAIN | OT_TCAT_AUTHORIZATION_FLAG_PSKC;

    static const FlagName kRequirementNames[] = {
        {OT_TCAT_AUTHORIZATION_FLAG_PSKD, "pskd"},
        {OT_TCAT_AUTHORIZATION_FLAG_NETWORK_NAME, "network name"},
        {OT_TCAT_AUTHORIZATION_FLAG_EXTENDED_PAN_ID, "extended pan id"},
        {OT_TCAT_AUTHORIZATION_FLAG_THREAD_DOMAIN, "thread domain"},
        {OT_TCAT_AUTHORIZATION_FLAG_PSKC, "pskc"},
    };

    OutputFormat("%-18s: ", aLabel);

    if (!(aFlags & OT_TCAT_AUTHORIZATION_FLAG_ACCESS))
    {
        OutputLine("not allowed (0x%02x)", aFlags);
    }
    else if ((aFlags & ~OT_TCAT_AUTHORIZATION_FLAG_ACCESS) == 0)
    {
        OutputLine("allowed (0x%02x)", aFlags);
    }
    else
    {
        const char *separator = "";

        OutputFormat("allowed (requires ");

        for (const FlagName &requirement : kRequirementNames)
        {
            if (aFlags & requirement.mFlag)
            {
                OutputFormat("%s%s", separator, requirement.mName);
                separator = ", ";
            }
        }

        if (aFlags & ~kKnownFlags)
        {
            // Unknown requirements can never be met by this device.
            OutputFormat("%sunknown 0x%02x", separator, aFlags & ~kKnownFlags);
        }

        OutputLine(" (0x%02x))", aFlags);
    }
}

otError Tcat::OutputCertificatePem(const uint8_t *aCert, uint16_t aCertLength)
{
#if defined(MBEDTLS_BASE64_C)
    static constexpr size_t kPemLineLength   = 64;
    static constexpr size_t kBytesPerPemLine = (kPemLineLength / 4) * 3;

    otError error = OT_ERROR_NONE;

    OutputLine("-----BEGIN CERTIFICATE-----");

    for (size_t offset = 0; offset < aCertLength; offset += kBytesPerPemLine)
    {
        char   line[kPemLineLength + 1];
        size_t encodedLength;
        size_t chunkLength = Min<size_t>(kBytesPerPemLine, aCertLength - offset);

        VerifyOrExit(mbedtls_base64_encode(reinterpret_cast<unsigned char *>(line), sizeof(line), &encodedLength,
                                           &aCert[offset], chunkLength) == 0,
                     error = OT_ERROR_NO_BUFS);
        OutputLine("%s", line);
    }

    OutputLine("-----END CERTIFICATE-----");

exit:
    return error;
#else
    OT_UNUSED_VARIABLE(aCert);
    OT_UNUSED_VARIABLE(aCertLength);

    return OT_ERROR_NOT_IMPLEMENTED;
#endif
}

/**
 * @cli tcat devid
 * @code
 * tcat devid f378aabb
 * Done
 * @endcode
 * @code
 * tcat devid
 * f378aabb
 * Done
 * @endcode
 * @cparam tcat devid [@ca{value}|clear]
 * * The `value` hexstring value of the ID. `clear` is a special value to remove the previously set ID.
 * @par
 * Sets/clears vendor specific device ID.
 */
template <> otError Tcat::Process<Cmd("devid")>(Arg aArgs[])
{
    otError error = OT_ERROR_NONE;

    if (aArgs[0].IsEmpty())
    {
        if (sGeneralDeviceId.mDeviceIdLen != 0)
        {
            OutputBytesLine(sGeneralDeviceId.mDeviceId, sGeneralDeviceId.mDeviceIdLen);
        }
        ExitNow();
    }

    if (aArgs[0] == "clear")
    {
        ClearAllBytes(sGeneralDeviceId);
        mVendorInfo.mGeneralDeviceId = nullptr;
    }
    else
    {
        VerifyOrExit(aArgs[0].GetLength() < (OT_TCAT_MAX_DEVICEID_SIZE * 2 + 1), error = OT_ERROR_INVALID_ARGS);
        sGeneralDeviceId.mDeviceIdLen = OT_TCAT_MAX_DEVICEID_SIZE;
        SuccessOrExit(error = aArgs[0].ParseAsHexString(sGeneralDeviceId.mDeviceIdLen, sGeneralDeviceId.mDeviceId));
        mVendorInfo.mGeneralDeviceId = &sGeneralDeviceId;
    }

exit:
    return error;
}

/**
 * @cli tcat start
 * @code
 * tcat start
 * Done
 * @endcode
 * @par
 * Starts TCAT agent and enables TCAT operation.
 * @sa otBleSecureSetCertificate
 * @sa otBleSecureSetCaCertificateChain
 * @sa otBleSecureSetSslAuthMode
 * @sa otBleSecureSetTcatVendorInfo
 * @sa otBleSecureStart
 * @sa otBleSecureTcatStart
 */
template <> otError Tcat::Process<Cmd("start")>(Arg aArgs[])
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(aArgs[0].IsEmpty(), error = OT_ERROR_INVALID_ARGS);

    ClearAllBytes(mVendorInfo);
    mVendorInfo.mPskdString                 = kPskdVendor;
    mVendorInfo.mProvisioningUrl            = otThreadGetVendorAppUrl(GetInstancePtr());
    mVendorInfo.mInstallCode                = kInstallVendor;
    mVendorInfo.mApplicationServiceName[0]  = kApplicationServiceName1;
    mVendorInfo.mApplicationServiceName[1]  = kApplicationServiceName2;
    mVendorInfo.mApplicationServiceIsTcp[1] = true;

    if (IsDeviceIdSet())
    {
        mVendorInfo.mAdvertisedDeviceIds = sAdvertisedDeviceIds;
    }

    if (sGeneralDeviceId.mDeviceIdLen != 0)
    {
        mVendorInfo.mGeneralDeviceId = &sGeneralDeviceId;
    }

    otBleSecureSetCertificate(GetInstancePtr(), reinterpret_cast<const uint8_t *>(OT_CLI_TCAT_X509_CERT[mSelectedCert]),
                              StringLength(OT_CLI_TCAT_X509_CERT[mSelectedCert], CERT_MAX_SIZE) + 1,
                              reinterpret_cast<const uint8_t *>(OT_CLI_TCAT_PRIV_KEY[mSelectedCert]),
                              StringLength(OT_CLI_TCAT_PRIV_KEY[mSelectedCert], KEY_MAX_SIZE) + 1);

    otBleSecureSetCaCertificateChain(GetInstancePtr(),
                                     reinterpret_cast<const uint8_t *>(OT_CLI_TCAT_TRUSTED_ROOT_CERTIFICATE),
                                     sizeof(OT_CLI_TCAT_TRUSTED_ROOT_CERTIFICATE));

    otBleSecureSetSslAuthMode(GetInstancePtr(), true);

    SuccessOrExit(error = otBleSecureSetTcatVendorInfo(GetInstancePtr(), &mVendorInfo));
    SuccessOrExit(error = otBleSecureStart(GetInstancePtr(), nullptr, HandleBleSecureReceive, true, nullptr));
    SuccessOrExit(error = otBleSecureTcatStart(GetInstancePtr(), nullptr));

exit:
    return error;
}

/**
 * @cli tcat stop
 * @code
 * tcat stop
 * Done
 * @endcode
 * @par
 * Stops TCAT agent and stops TCAT operation.
 * @sa otBleSecureStop
 */
template <> otError Tcat::Process<Cmd("stop")>(Arg aArgs[])
{
    otError error = OT_ERROR_NONE;

    VerifyOrExit(aArgs[0].IsEmpty(), error = OT_ERROR_INVALID_ARGS);
    otBleSecureStop(GetInstancePtr());

exit:
    return error;
}

/**
 * @cli tcat standby
 * @code
 * tcat standby
 * Done
 * @endcode
 * @par
 * Sets TCAT operation to standby, keeping the agent enabled.
 * @sa otBleSecureSetTcatAgentState
 */
template <> otError Tcat::Process<Cmd("standby")>(Arg aArgs[])
{
    otError error;

    VerifyOrExit(aArgs[0].IsEmpty(), error = OT_ERROR_INVALID_ARGS);
    error = otBleSecureSetTcatAgentState(GetInstancePtr(), false, 0, 0);

exit:
    return error;
}

/**
 * @cli tcat active
 * @code
 * tcat active
 * Done
 * @endcode
 * @code
 * tcat active 5000
 * Done
 * @endcode
 * @code
 * tcat active 5000 10000
 * Done
 * @endcode
 * @cparam tcat active [@ca{delay}] [@ca{duration}]
 * *   The optional `delay` argument specifies the delay in milliseconds before activation.
 * *   The optional `duration` argument specifies the duration in milliseconds to remain active.
 *     A duration of 0 (default) means the TCAT agent remains active indefinitely.
 * @par
 * Sets TCAT operation to active.
 * @sa otBleSecureSetTcatAgentState
 */
template <> otError Tcat::Process<Cmd("active")>(Arg aArgs[])
{
    otError  error;
    uint32_t delay    = 0;
    uint32_t duration = 0;

    if (!aArgs[0].IsEmpty())
    {
        SuccessOrExit(error = aArgs[0].ParseAsUint32(delay));
        if (!aArgs[1].IsEmpty())
        {
            SuccessOrExit(error = aArgs[1].ParseAsUint32(duration));
            VerifyOrExit(aArgs[2].IsEmpty(), error = OT_ERROR_INVALID_ARGS);
        }
    }

    error = otBleSecureSetTcatAgentState(GetInstancePtr(), true, delay, duration);

exit:
    return error;
}

otError Tcat::Process(Arg aArgs[])
{
#define CmdEntry(aCommandString) {aCommandString, &Tcat::Process<Cmd(aCommandString)>}

    static constexpr Command kCommands[] = {CmdEntry("active"),   CmdEntry("advid"), CmdEntry("certid"),
                                            CmdEntry("commcert"), CmdEntry("devid"), CmdEntry("standby"),
                                            CmdEntry("start"),    CmdEntry("stop")};

    static_assert(BinarySearch::IsSorted(kCommands), "kCommands is not sorted");

#undef CmdEntry

    otError        error = OT_ERROR_INVALID_COMMAND;
    const Command *command;

    if (aArgs[0].IsEmpty() || (aArgs[0] == "help"))
    {
        OutputCommandTable(kCommands);
        ExitNow(error = OT_ERROR_NONE);
    }

    command = BinarySearch::Find(aArgs[0].GetCString(), kCommands);
    VerifyOrExit(command != nullptr);

    error = (this->*command->mHandler)(aArgs + 1);

exit:
    return error;
}

} // namespace Cli
} // namespace ot
#endif // OPENTHREAD_CONFIG_BLE_TCAT_ENABLE && OPENTHREAD_CONFIG_CLI_BLE_SECURE_ENABLE
