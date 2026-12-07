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

#include <string>

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openthread/platform/toolchain.h>

#include "interfaces.hpp"
#include "test_util.h"

namespace ot {
namespace Extcap {

static std::string sTempDir;

static void WriteFile(const std::string &aPath, const char *aContent)
{
    FILE *file = fopen(aPath.c_str(), "w");

    VerifyOrQuit(file != nullptr);
    VerifyOrQuit(fputs(aContent, file) >= 0);
    VerifyOrQuit(fclose(file) == 0);
}

static int RemoveEntry(const char *aPath, const struct stat *aStat, int aFlag, struct FTW *aFtw)
{
    OT_UNUSED_VARIABLE(aStat);
    OT_UNUSED_VARIABLE(aFlag);
    OT_UNUSED_VARIABLE(aFtw);

    return remove(aPath);
}

static void SetEnv(const char *aName, const char *aValue)
{
    if (aValue == nullptr)
    {
        VerifyOrQuit(unsetenv(aName) == 0);
    }
    else
    {
        VerifyOrQuit(setenv(aName, aValue, /* overwrite */ 1) == 0);
    }
}

static void VerifyInterface(const Interface   &aInterface,
                            Interface::Type    aType,
                            const std::string &aValue,
                            const std::string &aDisplay,
                            const std::string &aTarget)
{
    bool matches = (aInterface.mType == aType) && (aInterface.mValue == aValue) && (aInterface.mDisplay == aDisplay) &&
                   (aInterface.mTarget == aTarget);

    if (!matches)
    {
        fprintf(stderr, "Unexpected interface: type:%d, value:'%s', display:'%s', target:'%s'\n", aInterface.mType,
                aInterface.mValue.c_str(), aInterface.mDisplay.c_str(), aInterface.mTarget.c_str());
    }

    VerifyOrQuit(matches);
}

void TestInterfaceValue(void)
{
    VerifyOrQuit(IsValidInterfaceValue("sim_rcp-1"));
    VerifyOrQuit(IsValidInterfaceValue("spinel_uart_ttyACM0"));
    VerifyOrQuit(!IsValidInterfaceValue(""));
    VerifyOrQuit(!IsValidInterfaceValue("cu.usbmodem1"));
    VerifyOrQuit(!IsValidInterfaceValue("a/b"));
    VerifyOrQuit(!IsValidInterfaceValue(".."));
    VerifyOrQuit(!IsValidInterfaceValue("a b"));
    VerifyOrQuit(!IsValidInterfaceValue("a{b}"));

    VerifyOrQuit(SanitizeInterfaceValue("ttyACM0") == "ttyACM0");
    VerifyOrQuit(SanitizeInterfaceValue("cu.usbmodem14101") == "cu_usbmodem14101");
    VerifyOrQuit(SanitizeInterfaceValue("../a b{c}") == "___a_b_c_");
    VerifyOrQuit(IsValidInterfaceValue(SanitizeInterfaceValue("../a b{c}")));

    printf("TestInterfaceValue() passed\n");
}

void TestDisplayLabel(void)
{
    VerifyOrQuit(SanitizeDisplayLabel("nRF52840 Dongle\n") == "nRF52840 Dongle");
    VerifyOrQuit(SanitizeDisplayLabel("  {Dongle}\r\n") == "Dongle");
    VerifyOrQuit(SanitizeDisplayLabel("a\tb\x7f") == "ab");
    VerifyOrQuit(SanitizeDisplayLabel("{}\n").empty());
    VerifyOrQuit(SanitizeDisplayLabel("").empty());

    printf("TestDisplayLabel() passed\n");
}

void TestSerialDeviceName(void)
{
#if defined(__APPLE__)
    VerifyOrQuit(IsSerialDeviceName("cu.usbmodem14101"));
    VerifyOrQuit(IsSerialDeviceName("cu.usbserial-0001"));
    VerifyOrQuit(!IsSerialDeviceName("cu.usbmodem"));
    VerifyOrQuit(!IsSerialDeviceName("tty.usbmodem14101"));
    VerifyOrQuit(!IsSerialDeviceName("cu.Bluetooth-Incoming-Port"));
#else
    VerifyOrQuit(IsSerialDeviceName("ttyACM0"));
    VerifyOrQuit(IsSerialDeviceName("ttyUSB12"));
    VerifyOrQuit(!IsSerialDeviceName("ttyACM"));
    VerifyOrQuit(!IsSerialDeviceName("ttyUSB"));
    VerifyOrQuit(!IsSerialDeviceName("ttyS0"));
    VerifyOrQuit(!IsSerialDeviceName("tty"));
    VerifyOrQuit(!IsSerialDeviceName("xttyACM0"));
#endif
    VerifyOrQuit(!IsSerialDeviceName(""));

    printf("TestSerialDeviceName() passed\n");
}

#if !defined(__APPLE__)

static void MakeDir(const std::string &aPath) { VerifyOrQuit(mkdir(aPath.c_str(), 0700) == 0); }

// Creates a fake `/dev` and Linux sysfs layout:
//
// - ttyACM0: CDC ACM device, `device` is the USB interface, `product` is in the parent USB device.
// - ttyACM1: no sysfs entry.
// - ttyUSB0: USB-to-serial converter, `device` is the port under the USB interface.
// - ttyUSB1: empty `product`.
// - ttyACM2: no `product`.
// - ttyS0 and ttyACM: not USB serial devices.
//
// Each USB device has an `idVendor` file. The root hub `usb1` also has a `product`, which must never be used.
static void CreateFakeDevices(const std::string &aDevDir, const std::string &aSysDir)
{
    const std::string classTty = aSysDir + "/class/tty";
    const std::string usb      = aSysDir + "/devices/usb1";

    MakeDir(aDevDir);
    WriteFile(aDevDir + "/ttyUSB1", "");
    WriteFile(aDevDir + "/ttyACM1", "");
    WriteFile(aDevDir + "/ttyACM0", "");
    WriteFile(aDevDir + "/ttyACM2", "");
    WriteFile(aDevDir + "/ttyUSB0", "");
    WriteFile(aDevDir + "/ttyS0", "");
    WriteFile(aDevDir + "/ttyACM", "");

    MakeDir(aSysDir);
    MakeDir(aSysDir + "/class");
    MakeDir(classTty);
    MakeDir(aSysDir + "/devices");
    MakeDir(usb);
    WriteFile(usb + "/idVendor", "1d6b\n");
    WriteFile(usb + "/product", "xHCI Host Controller\n");

    MakeDir(usb + "/1-1");
    MakeDir(usb + "/1-1/1-1:1.0");
    WriteFile(usb + "/1-1/idVendor", "1915\n");
    WriteFile(usb + "/1-1/product", "nRF52840 {OpenThread} RCP\n");
    MakeDir(classTty + "/ttyACM0");
    VerifyOrQuit(symlink((usb + "/1-1/1-1:1.0").c_str(), (classTty + "/ttyACM0/device").c_str()) == 0);

    MakeDir(usb + "/1-2");
    MakeDir(usb + "/1-2/1-2:1.0");
    MakeDir(usb + "/1-2/1-2:1.0/ttyUSB0");
    WriteFile(usb + "/1-2/idVendor", "10c4\n");
    WriteFile(usb + "/1-2/product", "CP2102 USB to UART Bridge Controller\n");
    MakeDir(classTty + "/ttyUSB0");
    VerifyOrQuit(symlink((usb + "/1-2/1-2:1.0/ttyUSB0").c_str(), (classTty + "/ttyUSB0/device").c_str()) == 0);

    MakeDir(usb + "/1-3");
    MakeDir(usb + "/1-3/1-3:1.0");
    WriteFile(usb + "/1-3/idVendor", "1915\n");
    WriteFile(usb + "/1-3/product", "\n");
    MakeDir(classTty + "/ttyUSB1");
    VerifyOrQuit(symlink((usb + "/1-3/1-3:1.0").c_str(), (classTty + "/ttyUSB1/device").c_str()) == 0);

    MakeDir(usb + "/1-4");
    MakeDir(usb + "/1-4/1-4:1.0");
    WriteFile(usb + "/1-4/idVendor", "1915\n");
    MakeDir(classTty + "/ttyACM2");
    VerifyOrQuit(symlink((usb + "/1-4/1-4:1.0").c_str(), (classTty + "/ttyACM2/device").c_str()) == 0);
}

void TestSerialDiscovery(void)
{
    const std::string devDir   = sTempDir + "/dev";
    const std::string sysDir   = sTempDir + "/sys";
    const std::string classTty = sysDir + "/class/tty";
    InterfaceList     interfaces;

    CreateFakeDevices(devDir, sysDir);

    VerifyOrQuit(ReadUsbProductName(classTty.c_str(), "ttyACM0") == "nRF52840 OpenThread RCP");
    VerifyOrQuit(ReadUsbProductName(classTty.c_str(), "ttyUSB0") == "CP2102 USB to UART Bridge Controller");
    VerifyOrQuit(ReadUsbProductName(classTty.c_str(), "ttyUSB1").empty());
    VerifyOrQuit(ReadUsbProductName(classTty.c_str(), "ttyACM1").empty());
    VerifyOrQuit(ReadUsbProductName(classTty.c_str(), "ttyACM2").empty());

    AddSerialInterfaces(devDir.c_str(), classTty.c_str(), interfaces);

    VerifyOrQuit(interfaces.size() == 5);
    VerifyInterface(interfaces[0], Interface::kTypeSerial, "spinel_uart_ttyACM0",
                    "OpenThread Sniffer (" + devDir + "/ttyACM0 - nRF52840 OpenThread RCP)", devDir + "/ttyACM0");
    VerifyInterface(interfaces[1], Interface::kTypeSerial, "spinel_uart_ttyACM1",
                    "OpenThread Sniffer (" + devDir + "/ttyACM1)", devDir + "/ttyACM1");
    VerifyInterface(interfaces[2], Interface::kTypeSerial, "spinel_uart_ttyACM2",
                    "OpenThread Sniffer (" + devDir + "/ttyACM2)", devDir + "/ttyACM2");
    VerifyInterface(interfaces[3], Interface::kTypeSerial, "spinel_uart_ttyUSB0",
                    "OpenThread Sniffer (" + devDir + "/ttyUSB0 - CP2102 USB to UART Bridge Controller)",
                    devDir + "/ttyUSB0");
    VerifyInterface(interfaces[4], Interface::kTypeSerial, "spinel_uart_ttyUSB1",
                    "OpenThread Sniffer (" + devDir + "/ttyUSB1)", devDir + "/ttyUSB1");

    // A missing device directory is not an error.
    interfaces.clear();
    AddSerialInterfaces((sTempDir + "/missing").c_str(), classTty.c_str(), interfaces);
    VerifyOrQuit(interfaces.empty());

    printf("TestSerialDiscovery() passed\n");
}

#endif // !defined(__APPLE__)

void TestConfiguredInterfaces(void)
{
    const std::string path = sTempDir + "/interfaces.conf";
    InterfaceList     interfaces;
    Interface         serial;
    FILE             *file;

    WriteFile(path, "# Simulated RCPs\n"
                    "\n"
                    "  sim_rcp_1   spinel+hdlc+forkpty:///ot-rcp?forkpty-arg=1  \n"
                    "sim_rcp_2 spinel+hdlc+forkpty:///ot-rcp?forkpty-arg=2&forkpty-arg=x\n"
                    "bad.name spinel+hdlc+uart:///dev/ttyACM0\n"
                    "no_url\n"
                    "no_url_with_space \n"
                    "../etc spinel+hdlc+uart:///dev/ttyACM0\n"
                    "extra_field spinel+hdlc+uart:///dev/ttyACM0 extra\n"
                    "sim_rcp_1 spinel+hdlc+uart:///dev/duplicate\n"
                    "spinel_radio_url spinel+hdlc+uart:///dev/reserved\n"
                    "spinel_uart_ttyACM0 spinel+hdlc+uart:///dev/serial-collision\n"
                    "SIM-rcp-1 spinel+hdlc+uart:///dev/preference-collision\n"
                    "Spinel-Radio-URL spinel+hdlc+uart:///dev/reserved-preference\n"
                    "Tab-Separated\tspinel+hdlc+unix:///tmp/rcp.sock\n"
                    "last_line spinel+spi:///dev/spidev0.0");

    serial.mType    = Interface::kTypeSerial;
    serial.mValue   = "spinel_uart_ttyACM0";
    serial.mDisplay = "OpenThread Sniffer (/dev/ttyACM0)";
    serial.mTarget  = "/dev/ttyACM0";
    interfaces.push_back(serial);

    file = fopen(path.c_str(), "r");
    VerifyOrQuit(file != nullptr);
    AddConfiguredInterfaces(file, interfaces);
    fclose(file);

    VerifyOrQuit(interfaces.size() == 5);
    VerifyInterface(interfaces[0], Interface::kTypeSerial, "spinel_uart_ttyACM0", "OpenThread Sniffer (/dev/ttyACM0)",
                    "/dev/ttyACM0");
    VerifyInterface(interfaces[1], Interface::kTypeConfigured, "sim_rcp_1", "OpenThread Sniffer (sim_rcp_1)",
                    "spinel+hdlc+forkpty:///ot-rcp?forkpty-arg=1");
    VerifyInterface(interfaces[2], Interface::kTypeConfigured, "sim_rcp_2", "OpenThread Sniffer (sim_rcp_2)",
                    "spinel+hdlc+forkpty:///ot-rcp?forkpty-arg=2&forkpty-arg=x");
    VerifyInterface(interfaces[3], Interface::kTypeConfigured, "Tab-Separated", "OpenThread Sniffer (Tab-Separated)",
                    "spinel+hdlc+unix:///tmp/rcp.sock");
    VerifyInterface(interfaces[4], Interface::kTypeConfigured, "last_line", "OpenThread Sniffer (last_line)",
                    "spinel+spi:///dev/spidev0.0");

    printf("TestConfiguredInterfaces() passed\n");
}

void TestConfigFilePath(void)
{
    SetEnv("OT_EXTCAP_CONFIG", "/custom/interfaces.conf");
    SetEnv("XDG_CONFIG_HOME", "/xdg");
    SetEnv("HOME", "/home/user");
    VerifyOrQuit(GetConfigFilePath() == "/custom/interfaces.conf");

    SetEnv("OT_EXTCAP_CONFIG", "");
    VerifyOrQuit(GetConfigFilePath() == "/xdg/ot-extcap/interfaces.conf");

    SetEnv("OT_EXTCAP_CONFIG", nullptr);
    VerifyOrQuit(GetConfigFilePath() == "/xdg/ot-extcap/interfaces.conf");

    SetEnv("XDG_CONFIG_HOME", "");
    VerifyOrQuit(GetConfigFilePath() == "/home/user/.config/ot-extcap/interfaces.conf");

    SetEnv("XDG_CONFIG_HOME", nullptr);
    VerifyOrQuit(GetConfigFilePath() == "/home/user/.config/ot-extcap/interfaces.conf");

    SetEnv("HOME", nullptr);
    VerifyOrQuit(GetConfigFilePath().empty());

    printf("TestConfigFilePath() passed\n");
}

void TestDiscoverAndFindInterfaces(void)
{
    const std::string path = sTempDir + "/discover.conf";
    InterfaceList     interfaces;
    const Interface  *interface;

    // A missing config file is not an error.
    SetEnv("OT_EXTCAP_CONFIG", (sTempDir + "/missing.conf").c_str());
    interfaces = DiscoverInterfaces();
    VerifyOrQuit(!interfaces.empty());
    VerifyInterface(interfaces.back(), Interface::kTypeRadioUrl, kRadioUrlInterface,
                    "OpenThread Sniffer over Radio URL...", "");

    WriteFile(path, "sim_rcp_1 spinel+hdlc+forkpty:///ot-rcp?forkpty-arg=1\n");
    SetEnv("OT_EXTCAP_CONFIG", path.c_str());
    interfaces = DiscoverInterfaces();

    // The generic interface is always last, after the serial devices (if any) and the configured interfaces.
    VerifyOrQuit(interfaces.size() >= 2);
    VerifyOrQuit(interfaces[interfaces.size() - 2].mValue == "sim_rcp_1");
    VerifyOrQuit(interfaces.back().mValue == kRadioUrlInterface);

    for (const Interface &entry : interfaces)
    {
        VerifyOrQuit(IsValidInterfaceValue(entry.mValue));
    }

    interface = FindInterface(interfaces, "sim_rcp_1");
    VerifyOrQuit(interface != nullptr && interface->mType == Interface::kTypeConfigured);
    interface = FindInterface(interfaces, kRadioUrlInterface);
    VerifyOrQuit(interface != nullptr && interface->mType == Interface::kTypeRadioUrl);

#if !defined(__APPLE__)
    interfaces.clear();
    AddSerialInterfaces((sTempDir + "/dev").c_str(), (sTempDir + "/sys/class/tty").c_str(), interfaces);
    interface = FindInterface(interfaces, "spinel_uart_ttyACM0");
    VerifyOrQuit(interface != nullptr && interface->mTarget == sTempDir + "/dev/ttyACM0");
#endif

    // Only advertised interfaces are accepted, so an interface value can never select an arbitrary path.
    VerifyOrQuit(FindInterface(interfaces, "spinel_uart_..") == nullptr);
    VerifyOrQuit(FindInterface(interfaces, "spinel_uart_../ttyACM0") == nullptr);
    VerifyOrQuit(FindInterface(interfaces, "spinel_uart_/dev/ttyACM0") == nullptr);
    VerifyOrQuit(FindInterface(interfaces, "spinel_uart_ttyS0") == nullptr);
    VerifyOrQuit(FindInterface(interfaces, "../../etc/passwd") == nullptr);
    VerifyOrQuit(FindInterface(interfaces, "") == nullptr);

    printf("TestDiscoverAndFindInterfaces() passed\n");
}

void TestSerialRadioUrl(void)
{
    VerifyOrQuit(MakeSerialRadioUrl("/dev/ttyACM0", 460800, /* aFlowControl */ false) ==
                 "spinel+hdlc+uart:///dev/ttyACM0?uart-baudrate=460800");
    VerifyOrQuit(MakeSerialRadioUrl("/dev/cu.usbmodem14101", 115200, /* aFlowControl */ true) ==
                 "spinel+hdlc+uart:///dev/cu.usbmodem14101?uart-baudrate=115200&uart-flow-control");

    printf("TestSerialRadioUrl() passed\n");
}

} // namespace Extcap
} // namespace ot

int main(void)
{
    char tempDir[] = "/tmp/ot-extcap-test-XXXXXX";

    VerifyOrQuit(mkdtemp(tempDir) != nullptr);
    ot::Extcap::sTempDir = tempDir;

    ot::Extcap::TestInterfaceValue();
    ot::Extcap::TestDisplayLabel();
    ot::Extcap::TestSerialDeviceName();
#if !defined(__APPLE__)
    ot::Extcap::TestSerialDiscovery();
#endif
    ot::Extcap::TestConfiguredInterfaces();
    ot::Extcap::TestConfigFilePath();
    ot::Extcap::TestDiscoverAndFindInterfaces();
    ot::Extcap::TestSerialRadioUrl();

    VerifyOrQuit(nftw(tempDir, ot::Extcap::RemoveEntry, 16, FTW_DEPTH | FTW_PHYS) == 0);

    printf("All tests passed\n");
    return 0;
}
