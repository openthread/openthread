# OpenThread Wireshark Extcap Sniffer (`ot-extcap`)

## Overview

`ot-extcap` is a C++ Wireshark and `tshark` extcap plugin for OpenThread that captures IEEE 802.15.4 / Thread frames from an OpenThread Radio Co-Processor (RCP).

Key features:

- **Radio URL transports**: Captures from OpenThread Radio URLs (such as `spinel+hdlc+uart://`, `spinel+hdlc+forkpty://`, or `spinel+hdlc+unix://`).
- **Multiple interfaces**: Lists USB serial devices and user-configured interfaces, so Wireshark and `tshark` can capture from several RCPs (e.g. on different channels) at the same time.
- **PCAPNG `IEEE802_15_4_TAP` output**: Writes captured frames with channel, 16-bit FCS, microsecond timestamps, and optional RSSI/LQI metadata (`LINKTYPE_IEEE802_15_4_TAP`).
- **Syslog diagnostics**: Logs warnings and errors to syslog by default, with optional debug logging (`--debug` / `OT_LOG_LEVEL_DEBG`).

---

## Building

`ot-extcap` is structured as a standalone root CMake project that includes OpenThread as a subproject, minimizing unnecessary dependencies and compile times.

### Using the Build Script (Recommended)

You can compile `ot-extcap` directly using the OpenThread build script:

```bash
./script/cmake-build extcap
```

The compiled executable is at `build/extcap/ot-extcap`.

### Using CMake Directly

Alternatively, configure and build using CMake and Ninja manually:

```bash
cmake -S tools/extcap -B build/extcap -G Ninja
cmake --build build/extcap
```

---

## Installation

Wireshark discovers extcap plugins by looking for executables or symbolic links located inside its system or personal extcap directory.

To install manually, symlink or copy the compiled binary into Wireshark's personal extcap directory:

1. Locate your Wireshark extcap directory (e.g., `~/.local/lib/wireshark/extcap` with Wireshark 4.x; older Wireshark 3.x releases only list a global extcap path):
   ```bash
   tshark -G folders | grep -i "extcap path"
   ```
2. Create a symbolic link to `ot-extcap` in the personal extcap directory (or global extcap directory with `sudo` on Wireshark 3.x):

   ```bash
   EXTCAP_DIR="$(tshark -G folders | sed -n 's/^Personal Extcap path:[[:space:]]*//p')"
   mkdir -p "${EXTCAP_DIR:?Personal Extcap path not found; check 'tshark -G folders'}"
   ln -sf "$(pwd)/build/extcap/ot-extcap" "${EXTCAP_DIR}/ot-extcap"
   ```

---

## Wireshark Usage

Once installed, launch Wireshark (or restart it if it was already open).

### 1. Selecting an Interface

On the Wireshark welcome screen under the **Capture** section, you will see:

- **OpenThread Sniffer (/dev/ttyACM0 - nRF52840 OpenThread Device)** (`spinel_uart_ttyACM0`): One interface per USB serial device (`/dev/ttyACM*` and `/dev/ttyUSB*` on Linux, `/dev/cu.usbmodem*` and `/dev/cu.usbserial*` on macOS). On Linux, the USB product name is shown when available. Devices are only listed, they are not opened until a capture starts.
- **OpenThread Sniffer (sim_rcp_1)** (`sim_rcp_1`): One interface per entry of the [interfaces config file](#4-interfaces-config-file).
- **OpenThread Sniffer over Radio URL...** (`spinel_radio_url`): Select this to connect to a custom Radio URL (such as a serial dongle or simulated RCP process).

Select several interfaces to capture from several RCPs at the same time. Wireshark runs one `ot-extcap` process per interface and merges the captures. `ot-extcap` records the interface name in the capture, so Wireshark shows which interface captured each frame.

### 2. Configuring Capture Options

Click the **gear icon** ⚙️ next to the OpenThread interface to open the configuration dialog:

- **Channel**: Select the IEEE 802.15.4 wireless channel to sniff (range: `11` to `26`, default: `11`).
- **Radio URL** (`spinel_radio_url` only): Enter the connection string (e.g., `spinel+hdlc+forkpty:///path/to/ot-rcp?forkpty-arg=1` or `spinel+hdlc+uart:///dev/ttyUSB0?uart-baudrate=460800`).
- **Baudrate** and **Hardware Flow Control** (USB serial devices only): The UART baudrate (default: `460800`) and whether to use RTS/CTS flow control.
- **Verbose Debugging**: Check this box to enable OpenThread debug-level logging (`OT_LOG_LEVEL_DEBG`) and driver diagnostics to syslog (viewable via `journalctl -t ot-extcap` or `/var/log/syslog` on Linux, or `log stream --debug --predicate 'process == "ot-extcap"'` on macOS).
- **RCP Time Sync**: Check this box to synchronize the RCP timestamps to the host clock, to align captures from several RCPs (see [Capture Timestamps](#capture-timestamps)).

### 3. Starting Capture

Click **Start** or double-click the interface name in Wireshark. `ot-extcap` will initialize the RCP in promiscuous mode, set the specified channel, and begin streaming enriched IEEE 802.15.4 frames directly into your Wireshark live capture window.

### 4. Interfaces Config File

The interfaces config file defines named interfaces, each with its own Radio URL. Use it for RCPs that are not USB serial devices (such as simulated RCPs, `spinel+hdlc+unix://` or `spinel+spi://`), or to give a USB device a stable name (e.g. with a `/dev/serial/by-id/` path).

`ot-extcap` reads the first of the following that is set:

1. `$OT_EXTCAP_CONFIG`
2. `$XDG_CONFIG_HOME/ot-extcap/interfaces.conf`
3. `$HOME/.config/ot-extcap/interfaces.conf`

Each line is `<name> <radio-url>`, separated by whitespace. The name may only contain letters, digits, `_` and `-`. Empty lines and lines starting with `#` are ignored. Malformed lines and names that are already used are skipped, with a warning in syslog. Wireshark preference names ignore case and treat `-` as `_`, so names that only differ in these are considered the same.

```text
# <name> <radio-url>
nrf52840_a spinel+hdlc+uart:///dev/serial/by-id/usb-Nordic_Semiconductor_nRF52840_A-if00?uart-baudrate=460800
sim_rcp_1 spinel+hdlc+forkpty:///path/to/ot-rcp?forkpty-arg=1
```

---

## tshark Usage

Wireshark preferences of the form `extcap.<interface>.<option>` configure each interface, where `<interface>` is the interface name in lowercase with `-` replaced by `_` (e.g. `extcap.spinel_uart_ttyacm0.channel` for `spinel_uart_ttyACM0`), and `<option>` is the option without `--` and `-` (e.g. `radiourl` for `--radio-url`). For example, to capture from two RCPs on channels 11 and 15 into a single file:

```bash
tshark -i sim_rcp_1 -o extcap.sim_rcp_1.channel:11 \
    -i sim_rcp_2 -o extcap.sim_rcp_2.channel:15 \
    -w capture.pcapng
```

Each frame records the interface it was captured on (`frame.interface_name`) and its channel (`wpan-tap.ch_num`).

---

## Capture Timestamps

Frames are timestamped by the RCP. By default, `ot-extcap` maps them to the host clock with a constant offset, set when the first frame is received. This preserves the time between frames measured by the RCP, but different RCPs have different offsets (the delivery latency of their first frame) and drift apart.

With `--time-sync` (**RCP Time Sync** in Wireshark), each `ot-extcap` process synchronizes the RCP clock to the host clock, so frames captured by different RCPs on the same host can be compared directly (e.g. the same frame captured on two interfaces):

- At startup and every 30 seconds, `ot-extcap` reads the RCP time (`SPINEL_PROP_RCP_TIMESTAMP`) a few times and keeps the reading with the shortest round trip, which is the least affected by bus latency.
- These readings drive a linear clock model that tracks the drift of the RCP clock. The model is adjusted gradually (by at most 200 ppm), so the time between frames measured by the RCP is preserved. Timestamps only step when the model is re-anchored, e.g. after an RCP reset.

The offset between RCPs is bounded by the asymmetry of the bus delays between the host and each RCP. RCPs that do not support `SPINEL_PROP_RCP_TIMESTAMP` fall back to the constant offset. As with any Spinel request, `ot-extcap` exits if the RCP does not respond to a time request.

```bash
# tshark: two USB RCPs on the same channel, with time sync
tshark -i spinel_uart_ttyACM0 -o extcap.spinel_uart_ttyacm0.channel:15 -o extcap.spinel_uart_ttyacm0.timesync:true \
    -i spinel_uart_ttyACM1 -o extcap.spinel_uart_ttyacm1.channel:15 -o extcap.spinel_uart_ttyacm1.timesync:true \
    -w capture.pcapng

# Standalone
./build/extcap/ot-extcap --radio-url 'spinel+hdlc+uart:///dev/ttyUSB0?uart-baudrate=460800' --channel 15 --time-sync --fifo capture.pcapng
```

---

## Standalone Capture

`ot-extcap` can also capture without Wireshark or `tshark`. `--fifo` implies `--capture`, and the interface defaults to `spinel_radio_url`, so only the Radio URL, the channel, and the output are needed:

```bash
# Capture to a PCAPNG file until interrupted (Ctrl-C)
./build/extcap/ot-extcap --radio-url 'spinel+hdlc+uart:///dev/ttyUSB0?uart-baudrate=460800' --channel 15 --fifo capture.pcapng

# Capture to stdout (`--fifo -`) and decode live with tshark
./build/extcap/ot-extcap --radio-url 'spinel+hdlc+uart:///dev/ttyUSB0?uart-baudrate=460800' --channel 15 --fifo - | tshark -i -
```

`ot-extcap` refuses to write the binary capture to a terminal, so redirect stdout to a file or a pipe when using `--fifo -`.

---

## Command-Line Verification

You can verify that Wireshark correctly recognizes the plugin using `tshark`:

```bash
# List all Wireshark interfaces and verify Spinel/OpenThread interfaces appear
tshark -D | grep -i spinel
```

You can also test the extcap tool directly from the terminal:

```bash
# View command-line help and usage
./build/extcap/ot-extcap --help

# List interfaces
./build/extcap/ot-extcap --extcap-interfaces

# View configuration arguments for the custom Radio URL interface
./build/extcap/ot-extcap --extcap-config --extcap-interface spinel_radio_url

# Capture from a USB serial device without Wireshark
./build/extcap/ot-extcap --extcap-interface spinel_uart_ttyACM0 --baudrate 115200 --channel 15 --fifo capture.pcapng
```

---

## Security Considerations

### Radio URL and Arbitrary Code Execution

`ot-extcap` supports custom Radio URLs, including the `spinel+hdlc+forkpty://` scheme, which forks and executes a specified binary.

> [!WARNING]
>
> **Do NOT run `ot-extcap` with elevated privileges (such as `setuid` root).** If `ot-extcap` is run with elevated privileges, a local user could exploit the `forkpty://` transport to execute arbitrary code with those privileges.
>
> To capture from serial devices without root privileges:
>
> - On Linux, add your user to the `dialout` (or `uucp`) group: `sudo usermod -aG dialout $USER` (requires logout/login to take effect).
> - Do not attempt to run Wireshark as root or set `setuid` on the `ot-extcap` binary.
>
> Radio URLs in the [interfaces config file](#4-interfaces-config-file) are trusted in the same way, so keep the file writable only by you.
