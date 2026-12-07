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

#ifndef OT_EXTCAP_INTERFACES_HPP_
#define OT_EXTCAP_INTERFACES_HPP_

#include <stdint.h>
#include <stdio.h>

#include <string>
#include <vector>

namespace ot {
namespace Extcap {

/**
 * The value of the generic interface, which captures from the Radio URL given by `--radio-url`.
 *
 * It is always advertised, and it is the default interface when `--extcap-interface` is not given.
 */
extern const char kRadioUrlInterface[];

/**
 * Represents an interface advertised to Wireshark by `--extcap-interfaces`.
 *
 * Wireshark (`dumpcap`) runs one `ot-extcap` process per selected interface, so selecting several interfaces
 * captures from several RCPs (e.g. on different channels) into a single capture.
 */
struct Interface
{
    enum Type : uint8_t
    {
        kTypeRadioUrl,   ///< The generic interface, using the Radio URL given by `--radio-url`.
        kTypeSerial,     ///< A discovered serial device. `mTarget` is the device path.
        kTypeConfigured, ///< An interface from the interfaces config file. `mTarget` is its Radio URL.
    };

    Type        mType;
    std::string mValue;   ///< The interface value. Only contains `[A-Za-z0-9_-]`.
    std::string mDisplay; ///< The name shown by Wireshark.
    std::string mTarget;  ///< The device path or Radio URL, depending on `mType`.
};

typedef std::vector<Interface> InterfaceList;

/**
 * Indicates whether a string is a valid interface value, i.e. non-empty and only contains `[A-Za-z0-9_-]`.
 *
 * Restricting the characters keeps Wireshark preferences (`-o extcap.<value>.<option>`) working and prevents an
 * interface value from being used as a file path.
 *
 * @param[in] aValue  The string to check.
 *
 * @returns TRUE if @p aValue is a valid interface value, FALSE otherwise.
 */
bool IsValidInterfaceValue(const std::string &aValue);

/**
 * Converts a string into a valid interface value by replacing each character other than `[A-Za-z0-9_-]` with `_`.
 *
 * @param[in] aString  The string to convert. MUST NOT be empty.
 *
 * @returns The interface value.
 */
std::string SanitizeInterfaceValue(const std::string &aString);

/**
 * Removes characters that are not allowed in extcap display strings (`{`, `}` and control characters such as
 * CR and LF) and trims leading and trailing spaces.
 *
 * @param[in] aLabel  The label to sanitize.
 *
 * @returns The sanitized label.
 */
std::string SanitizeDisplayLabel(const std::string &aLabel);

/**
 * Indicates whether a device file name is a USB serial device that may be an RCP.
 *
 * Matches `ttyACM*` and `ttyUSB*` on Linux, and `cu.usbmodem*` and `cu.usbserial*` on macOS.
 *
 * @param[in] aName  The file name in the device directory (e.g. `ttyACM0`).
 *
 * @returns TRUE if @p aName is a USB serial device, FALSE otherwise.
 */
bool IsSerialDeviceName(const char *aName);

/**
 * Reads the USB product name of a serial device from sysfs (Linux only).
 *
 * The file is read without opening the device itself.
 *
 * @param[in] aSysClassTtyDir  The sysfs tty class directory (`/sys/class/tty`).
 * @param[in] aDeviceName      The device file name (e.g. `ttyACM0`).
 *
 * @returns The sanitized product name, or an empty string if it is not available.
 */
std::string ReadUsbProductName(const char *aSysClassTtyDir, const char *aDeviceName);

/**
 * Appends the USB serial devices found in a device directory, sorted by device name.
 *
 * The devices are only listed, they are never opened.
 *
 * @param[in]     aDevDir          The device directory (`/dev`).
 * @param[in]     aSysClassTtyDir  The sysfs tty class directory (`/sys/class/tty`), for USB product names.
 * @param[in,out] aInterfaces      The interface list to append to.
 */
void AddSerialInterfaces(const char *aDevDir, const char *aSysClassTtyDir, InterfaceList &aInterfaces);

/**
 * Appends the interfaces read from an interfaces config file.
 *
 * Each line is `<name> <radio-url>`. Empty lines and lines starting with `#` are ignored. Malformed lines and
 * names that are already used (including `spinel_radio_url`) are skipped with a warning. Since Wireshark
 * preference names are case-insensitive and treat `-` as `_`, names that only differ in these are also skipped.
 *
 * @param[in]     aFile        The config file to read.
 * @param[in,out] aInterfaces  The interface list to append to.
 */
void AddConfiguredInterfaces(FILE *aFile, InterfaceList &aInterfaces);

/**
 * Returns the path of the interfaces config file.
 *
 * This is `$OT_EXTCAP_CONFIG` if set, otherwise `$XDG_CONFIG_HOME/ot-extcap/interfaces.conf` if `XDG_CONFIG_HOME`
 * is set, otherwise `$HOME/.config/ot-extcap/interfaces.conf`.
 *
 * @returns The config file path, or an empty string if none of the environment variables is set.
 */
std::string GetConfigFilePath(void);

/**
 * Discovers all interfaces: the USB serial devices, then the interfaces from the config file, then the generic
 * `spinel_radio_url` interface.
 *
 * @returns The interface list.
 */
InterfaceList DiscoverInterfaces(void);

/**
 * Finds an interface by its value.
 *
 * @param[in] aInterfaces  The interface list.
 * @param[in] aValue       The interface value.
 *
 * @returns A pointer to the matching interface, or `nullptr` if not found.
 */
const Interface *FindInterface(const InterfaceList &aInterfaces, const char *aValue);

/**
 * Builds the Radio URL of a serial device.
 *
 * @param[in] aDevicePath   The device path (e.g. `/dev/ttyACM0`).
 * @param[in] aBaudrate     The UART baudrate.
 * @param[in] aFlowControl  Whether to enable hardware flow control.
 *
 * @returns The Radio URL.
 */
std::string MakeSerialRadioUrl(const std::string &aDevicePath, uint32_t aBaudrate, bool aFlowControl);

} // namespace Extcap
} // namespace ot

#endif // OT_EXTCAP_INTERFACES_HPP_
