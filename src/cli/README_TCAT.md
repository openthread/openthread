# OpenThread CLI - TCAT Example

The OpenThread BLE-Secure/TCAT APIs may be invoked via the OpenThread CLI for testing purposes.

> Note: in the present example, only TCAT over BLE is implemented.

## Command List

- [active](#active)
- [advid](#advid)
- [certid](#certid)
- [commcert](#commcert)
- [devid](#devid)
- [help](#help)
- [standby](#standby)
- [start](#start)
- [stop](#stop)

### active

Activates TCAT functions, leaving standby mode in case the TCAT agent was in standby. The first optional parameter specifies delay in milliseconds before activating TCAT functions. The second optional parameter specifies the duration of activation in milliseconds. If `0` or not provided, the duration is indefinite.

```bash
tcat active 5000
Done
tcat active 0 120000
Done
tcat active
Done
```

### advid

Displays currently set TCAT advertised IDs.

```bash
tcat advid
type oui, value: f378aa
Done
```

### advid ianapen \<id\>

Sets TCAT advertised IANA PEN (Private Enterprise Number) ID. See the [IANA PEN registry](https://www.iana.org/assignments/enterprise-numbers/).

```bash
tcat advid ianapen f378aabb
Done
```

### advid oui \<id\>

Sets TCAT advertised IEEE OUI-24, OUI-28 or OUI-36 ID. See the [IEEE OUI registry](https://standards.ieee.org/products-programs/regauth/oui/).

```bash
tcat advid oui f378aa
Done
```

### advid discriminator \<id\>

Sets TCAT advertised device discriminator ID.

```bash
tcat advid discriminator f378aabbdd
Done
```

### advid app \<id\>

Sets TCAT advertised application protocol ID to a uint16 (2-byte network byte order protocol) identifier and optionally up to 3 bytes of application data appended to it.

The example indicates the BACnet protocol (port 47808, 0xbac0) followed by 3 bytes of example application data (0xaa, 0xbb, 0xcc).

```bash
tcat advid app bac0aabbcc
Done
```

### advid clear

Clears all TCAT advertised IDs.

```bash
tcat advid clear
Done
```

### certid

Displays the ID of currently selected TCAT device certificate. A TCAT device supports multiple identities for testing purposes.

```bash
tcat certid
0
Done
```

### certid \<id\>

Selects the ID of the TCAT device certificate. A TCAT device supports multiple identities for testing purposes.

```bash
tcat certid 1
Done
```

### commcert

Displays the stored X.509 certificate of the TCAT Commissioner that last commissioned or decommissioned this device. This is the same certificate a TCAT Commissioner retrieves with the Get Commissioner Certificate TLV (0x25). Returns `NotFound` if no certificate is stored.

Without an argument, the certificate fields are printed in human-readable form, followed by the Thread attributes (OID 1.3.6.1.4.1.44970.x) present in the certificate: Thread version, Thread domain name, network name, extended PAN ID and the decoded TCAT authorization field. For each command class, the TCAT authorization field shows whether the TCAT Commissioner is `allowed` to use it and, if so, which requirements it must meet first: proof-of-possession of the device's PSKd (`pskd`) or of the network's PSKc (`pskc`), or a match of the network name, extended PAN ID or Thread domain name in its certificate with those of the device. All listed requirements must be met. The raw flags byte is shown in hex. A command class without access shows as `not allowed`.

```bash
tcat commcert
cert. version     : 3
serial number     : 0E:1A:84
issuer name       : CN=Thread Certification DeviceCA, O=Thread Group Inc, L=San Ramon, ST=CA, C=US
subject name      : CN=TCAT Example CommCert2, serialNumber=3523-1543-0002
issued  on        : 2026-11-26 15:21:54
expires on        : 2030-11-26 15:21:54
signed using      : ECDSA with SHA256
EC key size       : 256 bits
Thread domain name: DefaultDomain
network name      : OpenThread-c64e
extended PAN ID   : ef1398c2fd504b67
TCAT authorization: version 1
  commissioning   : allowed (requires pskd, network name, extended pan id, thread domain (0x1f))
  extraction      : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
  decommissioning : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
  application     : allowed (requires pskd, network name, extended pan id, thread domain, pskc (0x3f))
Done
```

### commcert -p

Prints the stored TCAT Commissioner certificate in PEM format, e.g. for inspection with `openssl x509 -noout -text`.

```bash
tcat commcert -p
-----BEGIN CERTIFICATE-----
MIIB1TCCAXugAwIBAgIDDhqDMAoGCCqGSM49BAMCMHExJjAkBgNVBAMMHVRocmVh
...
-----END CERTIFICATE-----
Done
```

### commcert -x

Prints the stored TCAT Commissioner certificate as a hex string of the DER encoding.

```bash
tcat commcert -x
308201d53082017ba003020102...
Done
```

### devid

Displays currently set TCAT Device ID. This ID is unique for the TCAT Device and is ecosystem- or vendor-specific.

```bash
tcat devid
abcd
Done
```

### devid \<id\>

Sets TCAT Device ID. The format of \<id\> is a hex string encoding the binary ID.

```bash
tcat devid abcd
Done
```

### devid clear

Clears TCAT Device ID.

```bash
tcat devid clear
Done
```

### help

Print help.

```bash
tcat help
active
advid
certid
commcert
devid
standby
start
stop
Done
```

### standby

Sets TCAT functions to standby, ready to be activated again via the CLI (using [active](#active)), by an application, or by a TMF message. The TCAT agent is not stopped.

### start

Start TCAT agent, activate TCAT functions and start sending TCAT advertisements. After starting, optionally standby mode can be set using [standby](#standby).

```bash
tcat start
Done
```

### stop

Stop TCAT agent, which stops any ongoing connection and stops sending TCAT advertisements. When stopped, it can only be enabled again via [start](#start), so TCAT cannot be activated via a TMF message.

```bash
tcat stop
Done
```
