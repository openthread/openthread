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

#include "interfaces.hpp"

#include <algorithm>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include "common/code_utils.hpp"

namespace ot {
namespace Extcap {

const char kRadioUrlInterface[] = "spinel_radio_url";

namespace {

constexpr char kWhitespace[]          = " \t\r\n";
constexpr char kSerialValuePrefix[]   = "spinel_uart_";
constexpr char kConfigFileRelPath[]   = "ot-extcap/interfaces.conf";
constexpr char kDisplayPrefix[]       = "OpenThread Sniffer (";
constexpr char kRadioUrlDisplayName[] = "OpenThread Sniffer over Radio URL...";

#if defined(__APPLE__)
const char *const kSerialDevicePrefixes[] = {"cu.usbmodem", "cu.usbserial"};
#else
const char *const kSerialDevicePrefixes[] = {"ttyACM", "ttyUSB"};
#endif

bool IsValidInterfaceValueChar(char aChar)
{
    return (aChar >= 'a' && aChar <= 'z') || (aChar >= 'A' && aChar <= 'Z') || (aChar >= '0' && aChar <= '9') ||
           aChar == '_' || aChar == '-';
}

std::string Trim(const std::string &aString)
{
    std::string            trimmed;
    std::string::size_type start = aString.find_first_not_of(kWhitespace);

    VerifyOrExit(start != std::string::npos);
    trimmed = aString.substr(start, aString.find_last_not_of(kWhitespace) - start + 1);

exit:
    return trimmed;
}

// Reads the first line of a file, including its line terminator. Returns an empty string on error.
std::string ReadFirstLine(const std::string &aPath)
{
    std::string line;
    FILE       *file   = fopen(aPath.c_str(), "r");
    char       *buffer = nullptr;
    size_t      size   = 0;

    VerifyOrExit(file != nullptr);

    if (getline(&buffer, &size, file) > 0)
    {
        line = buffer;
    }

    free(buffer);
    fclose(file);

exit:
    return line;
}

// Returns the name Wireshark uses for the preferences of an interface (`extcap.<name>.<option>`): the interface value
// in lowercase, with `-` replaced by `_`.
std::string GetPreferenceName(const std::string &aValue)
{
    std::string name = aValue;

    for (char &c : name)
    {
        c = (c == '-') ? '_' : static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }

    return name;
}

// Indicates whether an interface value has the same Wireshark preference name as `spinel_radio_url` or as an interface
// in `aInterfaces`, in which case the interfaces would share their settings.
bool IsPreferenceNameUsed(const std::string &aValue, const InterfaceList &aInterfaces)
{
    std::string name = GetPreferenceName(aValue);

    return name == kRadioUrlInterface ||
           std::any_of(aInterfaces.begin(), aInterfaces.end(),
                       [&name](const Interface &aInterface) { return GetPreferenceName(aInterface.mValue) == name; });
}

void AddInterface(const Interface &aInterface, InterfaceList &aInterfaces)
{
    VerifyOrExit(!IsPreferenceNameUsed(aInterface.mValue, aInterfaces),
                 syslog(LOG_WARNING, "Skipping interface '%s' (%s): the interface name is already used",
                        aInterface.mValue.c_str(), aInterface.mTarget.c_str()));

    aInterfaces.push_back(aInterface);

exit:
    return;
}

} // namespace

bool IsValidInterfaceValue(const std::string &aValue)
{
    return !aValue.empty() && std::all_of(aValue.begin(), aValue.end(), IsValidInterfaceValueChar);
}

std::string SanitizeInterfaceValue(const std::string &aString)
{
    std::string value = aString;

    std::replace_if(value.begin(), value.end(), [](char aChar) { return !IsValidInterfaceValueChar(aChar); }, '_');

    return value;
}

std::string SanitizeDisplayLabel(const std::string &aLabel)
{
    std::string label;

    for (char c : aLabel)
    {
        unsigned char uc = static_cast<unsigned char>(c);

        // `{` and `}` delimit the extcap fields; control characters (e.g. the trailing LF of a sysfs file) would
        // break the line-based extcap output.
        if (c == '{' || c == '}' || uc < 0x20 || uc == 0x7f)
        {
            continue;
        }

        label.push_back(c);
    }

    return Trim(label);
}

bool IsSerialDeviceName(const char *aName)
{
    bool isSerial = false;

    for (const char *prefix : kSerialDevicePrefixes)
    {
        size_t prefixLength = strlen(prefix);

        if (strncmp(aName, prefix, prefixLength) == 0 && aName[prefixLength] != '\0')
        {
            isSerial = true;
            break;
        }
    }

    return isSerial;
}

std::string ReadUsbProductName(const char *aSysClassTtyDir, const char *aDeviceName)
{
    // `/sys/class/tty/<dev>/device` is the USB interface for CDC ACM devices (`ttyACM*`), and the port under the
    // USB interface for USB-to-serial converters (`ttyUSB*`). `product` belongs to the parent USB device, which is
    // identified by its `idVendor` file. The search stops there even if it has no `product`, so that the product of
    // a USB hub further up is never used.
    static const char *const kUsbDeviceRelPaths[] = {"device/..", "device/../.."};

    std::string product;

    for (const char *relPath : kUsbDeviceRelPaths)
    {
        std::string usbDevice = std::string(aSysClassTtyDir) + "/" + aDeviceName + "/" + relPath;

        if (access((usbDevice + "/idVendor").c_str(), F_OK) == 0)
        {
            product = SanitizeDisplayLabel(ReadFirstLine(usbDevice + "/product"));
            break;
        }
    }

    return product;
}

void AddSerialInterfaces(const char *aDevDir, const char *aSysClassTtyDir, InterfaceList &aInterfaces)
{
    std::vector<std::string> names;
    DIR                     *dir = opendir(aDevDir);
    struct dirent           *entry;

    VerifyOrExit(dir != nullptr);

    while ((entry = readdir(dir)) != nullptr)
    {
        if (IsSerialDeviceName(entry->d_name))
        {
            names.push_back(entry->d_name);
        }
    }

    closedir(dir);

    std::sort(names.begin(), names.end());

    for (const std::string &name : names)
    {
        Interface   interface;
        std::string product = ReadUsbProductName(aSysClassTtyDir, name.c_str());

        interface.mType    = Interface::kTypeSerial;
        interface.mValue   = kSerialValuePrefix + SanitizeInterfaceValue(name);
        interface.mTarget  = std::string(aDevDir) + "/" + name;
        interface.mDisplay = kDisplayPrefix + interface.mTarget + (product.empty() ? "" : " - " + product) + ")";

        AddInterface(interface, aInterfaces);
    }

exit:
    return;
}

void AddConfiguredInterfaces(FILE *aFile, InterfaceList &aInterfaces)
{
    char    *buffer     = nullptr;
    size_t   size       = 0;
    uint32_t lineNumber = 0;

    while (getline(&buffer, &size, aFile) > 0)
    {
        std::string            line = Trim(buffer);
        std::string::size_type separator;
        Interface              interface;

        lineNumber++;

        if (line.empty() || line[0] == '#')
        {
            continue;
        }

        separator = line.find_first_of(kWhitespace);

        if (separator != std::string::npos)
        {
            interface.mValue  = line.substr(0, separator);
            interface.mTarget = Trim(line.substr(separator));
        }

        if (!IsValidInterfaceValue(interface.mValue) || interface.mTarget.empty() ||
            interface.mTarget.find_first_of(kWhitespace) != std::string::npos)
        {
            syslog(LOG_WARNING,
                   "Skipping malformed line %lu in the interfaces config file, expected '<name> <radio-url>'",
                   static_cast<unsigned long>(lineNumber));
            continue;
        }

        interface.mType    = Interface::kTypeConfigured;
        interface.mDisplay = kDisplayPrefix + interface.mValue + ")";

        AddInterface(interface, aInterfaces);
    }

    free(buffer);
}

std::string GetConfigFilePath(void)
{
    std::string path;
    const char *value;

    if ((value = getenv("OT_EXTCAP_CONFIG")) != nullptr && value[0] != '\0')
    {
        path = value;
    }
    else if ((value = getenv("XDG_CONFIG_HOME")) != nullptr && value[0] != '\0')
    {
        path = std::string(value) + "/" + kConfigFileRelPath;
    }
    else if ((value = getenv("HOME")) != nullptr && value[0] != '\0')
    {
        path = std::string(value) + "/.config/" + kConfigFileRelPath;
    }

    return path;
}

InterfaceList DiscoverInterfaces(void)
{
    InterfaceList interfaces;
    std::string   configPath = GetConfigFilePath();
    Interface     radioUrlInterface;

    AddSerialInterfaces("/dev", "/sys/class/tty", interfaces);

    if (!configPath.empty())
    {
        FILE *file = fopen(configPath.c_str(), "r");

        if (file != nullptr)
        {
            AddConfiguredInterfaces(file, interfaces);
            fclose(file);
        }
        else if (errno != ENOENT)
        {
            syslog(LOG_WARNING, "Failed to open the interfaces config file %s: %s", configPath.c_str(),
                   strerror(errno));
        }
    }

    radioUrlInterface.mType    = Interface::kTypeRadioUrl;
    radioUrlInterface.mValue   = kRadioUrlInterface;
    radioUrlInterface.mDisplay = kRadioUrlDisplayName;
    interfaces.push_back(radioUrlInterface);

    return interfaces;
}

const Interface *FindInterface(const InterfaceList &aInterfaces, const char *aValue)
{
    const Interface *match = nullptr;

    for (const Interface &interface : aInterfaces)
    {
        if (interface.mValue == aValue)
        {
            match = &interface;
            break;
        }
    }

    return match;
}

std::string MakeSerialRadioUrl(const std::string &aDevicePath, uint32_t aBaudrate, bool aFlowControl)
{
    return "spinel+hdlc+uart://" + aDevicePath + "?uart-baudrate=" + std::to_string(aBaudrate) +
           (aFlowControl ? "&uart-flow-control" : "");
}

} // namespace Extcap
} // namespace ot
