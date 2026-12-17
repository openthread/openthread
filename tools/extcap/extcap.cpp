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

// C++ Standard Library headers
#include <algorithm>
#include <atomic>
#include <string>

// C Standard Library headers
#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

// OpenThread Public headers
#include <openthread/instance.h>
#include <openthread/link.h>
#include <openthread/logging.h>
#include <openthread/openthread-system.h>
#include <openthread/tasklet.h>
#include <openthread/platform/logging.h>
#include <openthread/platform/radio.h>
#include <openthread/platform/toolchain.h>

// Local headers
#include "interfaces.hpp"
#include "pcapng.hpp"
#include "time_sync.hpp"
#include "common/code_utils.hpp"
#include "lib/spinel/radio_spinel.hpp"

// Implemented by the OpenThread POSIX platform.
extern ot::Spinel::RadioSpinel &GetRadioSpinel(void);

using namespace ot::Extcap;

namespace {

// Translation-unit-local State (prefixed with s to denote static duration)
std::atomic<bool> sShouldQuit{false};
PcapngWriter      sPcapngWriter;
TimeSyncMapper    sTimeSync;
bool              sDebugEnabled = false;

void Log(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);
void LogAndPrint(const char *aFormat, ...) OT_TOOL_PRINTF_STYLE_FORMAT_ARG_CHECK(1, 2);

void Log(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    vsyslog(LOG_INFO, aFormat, args);
    va_end(args);
}

void LogAndPrint(const char *aFormat, ...)
{
    va_list args;

    va_start(args, aFormat);
    vsyslog(LOG_ERR, aFormat, args);
    va_end(args);

    va_start(args, aFormat);
    vfprintf(stderr, aFormat, args);
    fprintf(stderr, "\n");
    va_end(args);
}

void InitLogging(void)
{
    openlog("ot-extcap", LOG_PID | LOG_CONS, LOG_DAEMON);
    setlogmask(sDebugEnabled ? LOG_UPTO(LOG_DEBUG) : LOG_UPTO(LOG_WARNING));
}

void SignalHandler(int aSignal)
{
    if (aSignal == SIGINT || aSignal == SIGTERM)
    {
        sShouldQuit = true;
    }
}

/**
 * Gets the RCP time with a `SPINEL_PROP_RCP_TIMESTAMP` request, and the host `CLOCK_MONOTONIC` time it corresponds
 * to.
 */
otError ProbeRcpTime(TimeSyncSample &aSample)
{
    otError        error;
    uint64_t       rcpTimeUs = 0;
    uint64_t       sendTimeUs;
    uint64_t       receiveTimeUs;
    uint8_t        buffer[sizeof(rcpTimeUs)];
    spinel_ssize_t packed;

    // Dummy timestamp payload to make the request as long as the response, as `RadioSpinel` does.
    packed = spinel_datatype_pack(buffer, sizeof(buffer), SPINEL_DATATYPE_UINT64_S, rcpTimeUs);
    VerifyOrExit((packed > 0) && (static_cast<size_t>(packed) <= sizeof(buffer)), error = OT_ERROR_NO_BUFS);

    sendTimeUs    = GetMonotonicTimeUs();
    error         = GetRadioSpinel().GetWithParam(SPINEL_PROP_RCP_TIMESTAMP, buffer, static_cast<spinel_size_t>(packed),
                                                  SPINEL_DATATYPE_UINT64_S, &rcpTimeUs);
    receiveTimeUs = GetMonotonicTimeUs();
    SuccessOrExit(error);

    // `otPlatTimeGet()` returns `UINT64_MAX` on RCP platforms that do not implement it.
    VerifyOrExit(rcpTimeUs != UINT64_MAX, error = OT_ERROR_NOT_IMPLEMENTED);

    aSample.mRcpTimeUs  = rcpTimeUs;
    aSample.mHostMonoUs = sendTimeUs + (receiveTimeUs - sendTimeUs) / 2;
    aSample.mRttUs      = receiveTimeUs - sendTimeUs;

exit:
    return error;
}

/**
 * Runs a burst of RCP time probes and updates the time sync with the minimum round-trip time sample.
 *
 * Must not be called from a `RadioSpinel` callback, as it sends Spinel requests and waits for their responses.
 */
void RunTimeSyncBurst(void)
{
    bool     startup     = !sTimeSync.IsSynced();
    uint8_t  maxProbes   = startup ? TimeSyncMapper::kStartupMaxProbes : TimeSyncMapper::kPeriodicMaxProbes;
    uint64_t maxDuration = startup ? TimeSyncMapper::kStartupMaxDurationUs : TimeSyncMapper::kPeriodicMaxDurationUs;
    uint64_t startTimeUs = GetMonotonicTimeUs();
    TimeSyncSample samples[TimeSyncMapper::kStartupMaxProbes];
    size_t         count = 0;

    static_assert(TimeSyncMapper::kPeriodicMaxProbes <= TimeSyncMapper::kStartupMaxProbes, "samples[] is too small");

    for (uint8_t i = 0; i < maxProbes; i++)
    {
        otError error;

        VerifyOrExit(!sShouldQuit);

        if ((i >= TimeSyncMapper::kMinProbes) && (GetMonotonicTimeUs() - startTimeUs >= maxDuration))
        {
            break;
        }

        error = ProbeRcpTime(samples[count]);

        // A missing property is reported as `SPINEL_STATUS_PROP_NOT_FOUND`, which maps to `OT_ERROR_NOT_IMPLEMENTED`.
        if ((error == OT_ERROR_NOT_FOUND) || (error == OT_ERROR_NOT_IMPLEMENTED))
        {
            syslog(
                LOG_WARNING,
                "RCP time is not available (SPINEL_PROP_RCP_TIMESTAMP), using first-frame anchored capture timestamps");
            sTimeSync.SetLegacyFallback();
            ExitNow();
        }

        if (error == OT_ERROR_NONE)
        {
            count++;
        }
    }

    if (count == 0)
    {
        syslog(LOG_WARNING, "Time sync: no valid RCP time sample, retrying later");
    }
    else
    {
        IgnoreReturnValue(sTimeSync.UpdateSync(*SelectMinRttSample(samples, count)));
    }

    sTimeSync.ScheduleNextSync(GetMonotonicTimeUs());

exit:
    return;
}

void HandlePcapCallback(const otRadioFrame *aFrame, bool aIsTx, void *aContext)
{
    otError error;

    OT_UNUSED_VARIABLE(aContext);

    // The sniffer never transmits, so only received frames are captured.
    VerifyOrExit(aFrame != nullptr && !aIsTx && sPcapngWriter.IsOpen());

    error = sPcapngWriter.WriteFrame(*aFrame, sTimeSync.Map(aFrame->mInfo.mRxInfo.mTimestamp, GetMonotonicTimeUs()),
                                     aFrame->mInfo.mRxInfo.mRssi, aFrame->mInfo.mRxInfo.mLqi);

    if (error != OT_ERROR_NONE)
    {
        if (error == OT_ERROR_FAILED)
        {
            // If the write failed due to EPIPE (broken pipe), it means Wireshark
            // has closed the pipe to stop the capture. We should handle this silently.
            if (errno != EPIPE)
            {
                syslog(LOG_ERR, "Failed to write frame to PCAPNG: %s", strerror(errno));
            }
            sShouldQuit = true;
        }
        else
        {
            syslog(LOG_ERR, "Failed to process frame for PCAPNG: %s", otThreadErrorToString(error));
        }
    }

exit:
    return;
}

// The default baudrate of `HdlcInterface`.
constexpr uint32_t kDefaultBaudrate   = 460800;
constexpr uint32_t kSerialBaudrates[] = {115200, 230400, kDefaultBaudrate, 921600, 1000000};

constexpr uint64_t kMaxMainloopTimeoutUs = 10000000;

// Capture options that specify how to reach the RCP. Which ones are used depends on the interface type.
struct RadioOptions
{
    const char *mRadioUrl    = nullptr;
    uint32_t    mBaudrate    = kDefaultBaudrate;
    bool        mFlowControl = false;
};

void ListInterfaces(const InterfaceList &aInterfaces)
{
    printf("extcap {version=1.0.0}{display=OpenThread Sniffer}{help=https://openthread.io}\n");

    for (const Interface &interface : aInterfaces)
    {
        printf("interface {value=%s}{display=%s}\n", interface.mValue.c_str(), interface.mDisplay.c_str());
    }
}

void ListConfig(const Interface &aInterface)
{
    // Argument numbers must be unique, the time sync argument follows the interface type specific ones.
    unsigned timeSyncArg = 2;

    printf("arg {number=0}{call=--channel}{display=Channel}{tooltip=IEEE 802.15.4 "
           "channel}{type=selector}{required=true}{default=11}\n");
    // TODO: Retrieve the supported channel mask from the sniffer.
    for (int i = OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MIN; i <= OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MAX; ++i)
    {
        printf("value {arg=0}{value=%d}{display=%d}{default=%s}\n", i, i,
               (i == OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MIN ? "true" : "false"));
    }

    // Expose a checkbox for verbose debugging in the Wireshark GUI
    printf("arg {number=1}{call=--debug}{display=Verbose Debugging}{tooltip=Enable verbose debug "
           "logging}{type=boolflag}{default=false}\n");

    switch (aInterface.mType)
    {
    case Interface::kTypeRadioUrl:
        printf("arg {number=2}{call=--radio-url}{display=Radio URL}{tooltip=Enter full Radio URL, e.g. "
               "spinel+hdlc+forkpty://[path_to_rcp] or spinel+hdlc+uart://[port]}{type=string}{required=true}\n");
        timeSyncArg = 3;
        break;

    case Interface::kTypeSerial:
        printf("arg {number=2}{call=--baudrate}{display=Baudrate}{tooltip=UART baudrate in bps}{type=selector}"
               "{default=%lu}\n",
               static_cast<unsigned long>(kDefaultBaudrate));
        for (uint32_t baudrate : kSerialBaudrates)
        {
            printf("value {arg=2}{value=%lu}{display=%lu}{default=%s}\n", static_cast<unsigned long>(baudrate),
                   static_cast<unsigned long>(baudrate), (baudrate == kDefaultBaudrate ? "true" : "false"));
        }
        printf("arg {number=3}{call=--flow-control}{display=Hardware Flow Control}{tooltip=Enable RTS/CTS hardware "
               "flow control (uart-flow-control)}{type=boolflag}{default=false}\n");
        timeSyncArg = 4;
        break;

    case Interface::kTypeConfigured:
        // The transport and its parameters are part of the configured Radio URL.
        break;
    }

    printf(
        "arg {number=%u}{call=--time-sync}{display=RCP Time Sync}{tooltip=Synchronize RCP timestamps to the host clock "
        "to align captures from several RCPs (requires SPINEL_PROP_RCP_TIMESTAMP)}{type=boolflag}{default=false}\n",
        timeSyncArg);
}

void ListDlts(void) { printf("dlt {number=283}{name=IEEE802_15_4_TAP}{display=IEEE 802.15.4 TAP}\n"); }

std::string ResolveRadioUrl(const Interface &aInterface, const RadioOptions &aRadioOptions)
{
    std::string radioUrl;

    switch (aInterface.mType)
    {
    case Interface::kTypeRadioUrl:
        VerifyOrExit(aRadioOptions.mRadioUrl != nullptr && aRadioOptions.mRadioUrl[0] != '\0',
                     LogAndPrint("Error: Radio URL must be provided for custom interface"));
        radioUrl = aRadioOptions.mRadioUrl;
        break;

    case Interface::kTypeSerial:
        radioUrl = MakeSerialRadioUrl(aInterface.mTarget, aRadioOptions.mBaudrate, aRadioOptions.mFlowControl);
        break;

    case Interface::kTypeConfigured:
        radioUrl = aInterface.mTarget;
        break;
    }

exit:
    return radioUrl;
}

int RunCapture(const Interface    &aInterface,
               const char         *aFifo,
               uint8_t             aChannel,
               const RadioOptions &aRadioOptions,
               bool                aTimeSync)
{
    int              rval     = EXIT_FAILURE;
    otError          error    = OT_ERROR_NONE;
    const char      *step     = nullptr;
    otInstance      *instance = nullptr;
    otPlatformConfig config;
    std::string      radioUrl;
    struct sigaction sa;

    VerifyOrExit(aFifo != nullptr, LogAndPrint("The fifo must be provided to capture"));
    VerifyOrExit(!PcapngWriter::IsStdout(aFifo) || !isatty(STDOUT_FILENO),
                 LogAndPrint("Refusing to write PCAPNG to a terminal, redirect stdout to a file or a pipe"));

    // Quit the main loop on SIGINT/SIGTERM. Ignore SIGPIPE: write errors (EPIPE) are handled when Wireshark
    // closes the FIFO.
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SignalHandler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);

    // 1. Resolve the interface value to a full Radio URL
    radioUrl = ResolveRadioUrl(aInterface, aRadioOptions);
    VerifyOrExit(!radioUrl.empty());

    // 2. Open PCAPNG Writer (blocks until a reader, e.g. Wireshark, opens the FIFO)
    Log("Opening output: %s", aFifo);
    VerifyOrExit(sPcapngWriter.Open(aFifo, aInterface.mValue.c_str()) == OT_ERROR_NONE,
                 LogAndPrint("Failed to open output for writing: %s: %s", aFifo, strerror(errno)));

    // 3. Initialize OpenThread POSIX Platform
    Log("Initializing OpenThread POSIX platform with URL: %s", radioUrl.c_str());
    memset(&config, 0, sizeof(config));
    config.mCoprocessorUrls.mUrls[0] = radioUrl.c_str();
    config.mCoprocessorUrls.mNum     = 1;
    config.mSpeedUpFactor            = 1;

    config.mCoprocessorType = otSysInitCoprocessor(&config.mCoprocessorUrls);
    VerifyOrExit(config.mCoprocessorType == OT_COPROCESSOR_RCP, LogAndPrint("Coprocessor must be RCP"));

    instance = otSysInit(&config);
    VerifyOrExit(instance != nullptr, LogAndPrint("Failed to initialize OpenThread instance"));

    // OpenThread starts at debug level (see CMakeLists.txt). It can only be changed once the instance exists.
    IgnoreError(otLoggingSetLevel(sDebugEnabled ? OT_LOG_LEVEL_DEBG : OT_LOG_LEVEL_WARN));

    // 4. Capture all received frames on the channel: enable the link layer (the interface stays down), set
    //    the channel and enable promiscuous mode. With time sync, the main loop synchronizes the RCP clock to the
    //    host clock, so that frames captured by different RCPs (in different ot-extcap processes) are aligned.
    sTimeSync.Init(SampleEpochBiasUs());

    if (!aTimeSync)
    {
        // Without time sync, no `SPINEL_PROP_RCP_TIMESTAMP` requests are sent.
        sTimeSync.SetLegacyFallback();
    }

    otLinkSetPcapCallback(instance, HandlePcapCallback, nullptr);

    step = "enable link layer";
    SuccessOrExit(error = otLinkSetEnabled(instance, true));
    step = "set channel";
    SuccessOrExit(error = otLinkSetChannel(instance, aChannel));
    step = "enable promiscuous mode";
    SuccessOrExit(error = otLinkSetPromiscuous(instance, true));

    Log("Capturing on channel %d...", aChannel);
    rval = EXIT_SUCCESS;

    // 5. Main Loop
    while (!sShouldQuit)
    {
        otSysMainloopContext mainloopContext;
        uint64_t             nowUs = GetMonotonicTimeUs();
        uint64_t             timeoutUs;

        if (nowUs >= sTimeSync.GetNextSyncTimeUs())
        {
            RunTimeSyncBurst();

            if (sShouldQuit)
            {
                break;
            }

            nowUs = GetMonotonicTimeUs();
        }

        // Wake up for the next burst.
        timeoutUs = (sTimeSync.GetNextSyncTimeUs() > nowUs)
                        ? std::min(sTimeSync.GetNextSyncTimeUs() - nowUs, kMaxMainloopTimeoutUs)
                        : 0;

        mainloopContext.mMaxFd = -1;
        FD_ZERO(&mainloopContext.mReadFdSet);
        FD_ZERO(&mainloopContext.mWriteFdSet);
        FD_ZERO(&mainloopContext.mErrorFdSet);
        mainloopContext.mTimeout.tv_sec  = static_cast<time_t>(timeoutUs / 1000000);
        mainloopContext.mTimeout.tv_usec = static_cast<suseconds_t>(timeoutUs % 1000000);

        otTaskletsProcess(instance);
        otSysMainloopUpdate(instance, &mainloopContext);

        if (otSysMainloopPoll(&mainloopContext) >= 0)
        {
            otSysMainloopProcess(instance, &mainloopContext);
        }
        else if (errno != EINTR)
        {
            LogAndPrint("select() failed in main loop: %s", strerror(errno));
            rval = EXIT_FAILURE;
            break;
        }
    }

    IgnoreError(otLinkSetPromiscuous(instance, false));
    IgnoreError(otLinkSetEnabled(instance, false));

exit:
    if (error != OT_ERROR_NONE)
    {
        LogAndPrint("Failed to %s: %s", step, otThreadErrorToString(error));
    }

    sPcapngWriter.Close();

    if (instance != nullptr)
    {
        otLinkSetPcapCallback(instance, nullptr, nullptr);
    }

    // Also finalizes the instance, or tears down the Spinel manager if the coprocessor is not an RCP.
    otSysDeinit();

    return rval;
}

void PrintHelp(void)
{
    printf("OpenThread Wireshark Extcap Sniffer (ot-extcap)\n\n");
    printf("Usage:\n");
    printf("  ot-extcap [options]\n\n");
    printf("Examples:\n");
    printf("  ot-extcap --radio-url <url> --channel 15 --fifo capture.pcapng\n");
    printf("  ot-extcap --radio-url <url> --channel 15 --fifo - | tshark -i -\n");
    printf("  ot-extcap --extcap-interface spinel_uart_ttyACM0 --channel 15 --fifo capture.pcapng\n\n");
    printf("Options:\n");
    printf("  --baudrate <bps>                UART baudrate for serial interfaces (default: %lu)\n",
           static_cast<unsigned long>(kDefaultBaudrate));
    printf("  --capture                       Start live packet capture (implied by --fifo)\n");
    printf("  --channel <ch>                  IEEE 802.15.4 channel to capture (range: 11-26, default: 11)\n");
    printf("  --debug                         Enable verbose debug logging to syslog (LOG_DEBUG)\n");
    printf("  --extcap-config                 List configuration options for a selected interface\n");
    printf("  --extcap-dlts                   List DLTs (Data Link Types) for a selected interface\n");
    printf("  --extcap-interface <interface>  Specify the interface for capture or configuration\n");
    printf("                                  (default: %s)\n", kRadioUrlInterface);
    printf("  --extcap-interfaces             List available OpenThread sniffer interfaces\n");
    printf("  --extcap-version <version>      Specify the Wireshark version string\n");
    printf("  --fifo <path>                   Write captured PCAPNG packets to a FIFO or file, or - for stdout\n");
    printf("  --flow-control                  Enable hardware flow control for serial interfaces\n");
    printf("  -h, --help                      Display this help message\n");
    printf("  --radio-url <url>               Specify the Radio URL for generic custom interface\n");
    printf("  --time-sync                     Synchronize RCP timestamps to the host clock to align captures from\n");
    printf("                                  several RCPs (requires SPINEL_PROP_RCP_TIMESTAMP)\n\n");
    printf("Interfaces:\n");
    printf("  %-31s Captures from the Radio URL given by --radio-url\n", kRadioUrlInterface);
    printf("  %-31s Captures from a USB serial device (e.g. /dev/ttyACM0)\n", "spinel_uart_<device>");
    printf("  %-31s Captures from the Radio URL configured for <name> in the interfaces config file\n", "<name>");
    printf("\n");
    printf("The interfaces config file is $OT_EXTCAP_CONFIG, $XDG_CONFIG_HOME/ot-extcap/interfaces.conf or\n");
    printf("~/.config/ot-extcap/interfaces.conf. Each line is '<name> <radio-url>'.\n");
}

} // namespace

void otPlatReset(otInstance *aInstance)
{
    OT_UNUSED_VARIABLE(aInstance);
    syslog(LOG_ERR, "OpenThread instance requested reset, exiting");
    exit(EXIT_FAILURE);
}

int main(int argc, char *argv[])
{
    int rval = EXIT_SUCCESS;

    if (getuid() != geteuid() || getgid() != getegid())
    {
        fprintf(stderr, "Error: Running with elevated privileges (setuid/setgid) is not allowed.\n");
        return EXIT_FAILURE;
    }

    // Wireshark's extcap protocol only uses long options. Long-only options use IDs outside the ASCII range.
    enum Option : int
    {
        kOptHelp = 'h',

        kOptBaudrate = 256,
        kOptCapture,
        kOptChannel,
        kOptDebug,
        kOptExtcapConfig,
        kOptExtcapDlts,
        kOptExtcapInterface,
        kOptExtcapInterfaces,
        kOptExtcapVersion,
        kOptFifo,
        kOptFlowControl,
        kOptRadioUrl,
        kOptTimeSync,
    };

    static const struct option sLongOptions[] = {
        {"baudrate", required_argument, nullptr, kOptBaudrate},
        {"capture", no_argument, nullptr, kOptCapture},
        {"channel", required_argument, nullptr, kOptChannel},
        {"debug", no_argument, nullptr, kOptDebug},
        {"extcap-config", no_argument, nullptr, kOptExtcapConfig},
        {"extcap-dlts", no_argument, nullptr, kOptExtcapDlts},
        {"extcap-interface", required_argument, nullptr, kOptExtcapInterface},
        {"extcap-interfaces", no_argument, nullptr, kOptExtcapInterfaces},
        {"extcap-version", required_argument, nullptr, kOptExtcapVersion},
        {"fifo", required_argument, nullptr, kOptFifo},
        {"flow-control", no_argument, nullptr, kOptFlowControl},
        {"help", no_argument, nullptr, kOptHelp},
        {"radio-url", required_argument, nullptr, kOptRadioUrl},
        {"time-sync", no_argument, nullptr, kOptTimeSync},
        {nullptr, 0, nullptr, 0},
    };

    bool             optInterfaces = false;
    bool             optConfig     = false;
    bool             optDlts       = false;
    bool             optCapture    = false;
    bool             optTimeSync   = false;
    bool             optHelp       = false;
    const char      *optInterface  = kRadioUrlInterface;
    const char      *optFifo       = nullptr;
    uint8_t          optChannel    = OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MIN;
    RadioOptions     radioOptions;
    InterfaceList    interfaces;
    const Interface *interface = nullptr;

    for (int c; (c = getopt_long(argc, argv, "h", sLongOptions, nullptr)) != -1;)
    {
        switch (c)
        {
        case kOptBaudrate:
        {
            char              *endPtr = nullptr;
            unsigned long long val    = strtoull(optarg, &endPtr, 10);

            if (!isdigit(static_cast<unsigned char>(optarg[0])) || *endPtr != '\0' || val == 0 || val > UINT32_MAX)
            {
                fprintf(stderr, "Invalid baudrate %s. Baudrate must be a positive integer.\n", optarg);
                exit(EXIT_FAILURE);
            }
            radioOptions.mBaudrate = static_cast<uint32_t>(val);
            break;
        }
        case kOptCapture:
            optCapture = true;
            break;
        case kOptChannel:
        {
            char *endPtr = nullptr;
            long  val    = strtol(optarg, &endPtr, 10);

            if (endPtr == optarg || *endPtr != '\0' || val < OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MIN ||
                val > OT_RADIO_2P4GHZ_OQPSK_CHANNEL_MAX)
            {
                fprintf(stderr, "Invalid channel %s. Channel must be in the range 11-26.\n", optarg);
                exit(EXIT_FAILURE);
            }
            optChannel = static_cast<uint8_t>(val);
            break;
        }
        case kOptDebug:
            sDebugEnabled = true;
            break;
        case kOptExtcapConfig:
            optConfig = true;
            break;
        case kOptExtcapDlts:
            optDlts = true;
            break;
        case kOptExtcapInterface:
            optInterface = optarg;
            break;
        case kOptExtcapInterfaces:
            optInterfaces = true;
            break;
        case kOptExtcapVersion:
            if (optarg != nullptr)
            {
                int major = 0;
                int minor = 0;

                if (sscanf(optarg, "%d.%d", &major, &minor) >= 1)
                {
                    if (major < 3)
                    {
                        fprintf(stderr, "Unsupported Wireshark version %s. Minimum required version is 3.0.\n", optarg);
                        exit(EXIT_FAILURE);
                    }
                }
            }
            break;
        case kOptFifo:
            optFifo = optarg;
            break;
        case kOptFlowControl:
            radioOptions.mFlowControl = true;
            break;
        case kOptHelp:
            optHelp = true;
            break;
        case kOptRadioUrl:
            radioOptions.mRadioUrl = optarg;
            break;
        case kOptTimeSync:
            optTimeSync = true;
            break;
        default:
            fprintf(stderr, "Invalid option\n");
            exit(EXIT_FAILURE);
        }
    }

    InitLogging();

    Log("Command line options parsed. Interfaces=%d, Config=%d, Dlts=%d, Capture=%d, Interface='%s', "
        "Fifo='%s', Channel=%d, RadioUrl='%s', Baudrate=%lu, FlowControl=%d, TimeSync=%d, Debug=%d",
        optInterfaces, optConfig, optDlts, optCapture, optInterface, optFifo ? optFifo : "", optChannel,
        radioOptions.mRadioUrl ? radioOptions.mRadioUrl : "", static_cast<unsigned long>(radioOptions.mBaudrate),
        radioOptions.mFlowControl, optTimeSync, sDebugEnabled);

    if (optHelp || argc == 1)
    {
        PrintHelp();
    }
    else if (optInterfaces)
    {
        ListInterfaces(DiscoverInterfaces());
    }
    else if (optConfig || optDlts || optCapture || optFifo != nullptr)
    {
        interfaces = DiscoverInterfaces();
        interface  = FindInterface(interfaces, optInterface);

        if (interface == nullptr)
        {
            LogAndPrint("Error: Unknown interface '%s'", optInterface);
            rval = EXIT_FAILURE;
        }
        else if (optConfig)
        {
            ListConfig(*interface);
        }
        else if (optDlts)
        {
            ListDlts();
        }
        else
        {
            rval = RunCapture(*interface, optFifo, optChannel, radioOptions, optTimeSync);
        }
    }
    else
    {
        LogAndPrint("Error: No action specified (see --help)");
        rval = EXIT_FAILURE;
    }

    closelog();
    return rval;
}
