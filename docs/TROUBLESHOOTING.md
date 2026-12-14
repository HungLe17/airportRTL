# Troubleshooting airportRTL

Start by identifying the failing stage. Station Wi-Fi can work while
Bluetooth discovery or the AWDL data path is unavailable.

## Check the running configuration

```sh
sw_vers -buildVersion
uname -r
kmutil showloaded | grep -E 'airportRTL(WiFi|Bluetooth)|IO80211FamilyLegacy|IOSkywalkFamily|Lilu|BlueToolFixup|AMFIPass'
```

The project entries should be `io.github.HungLe17.airportRTLWiFi` and
`io.github.HungLe17.airportRTLBluetooth`. Check the two networking
family UUIDs against the [installation guide](INSTALL.md#1-prepare-an-efi-and-the-kexts).
The built-in and replacement Skywalk bundles share the same identifier.
Their executable UUIDs distinguish them.

## Wi-Fi is missing

Check the [PCI match table](COMPATIBILITY.md#wi-fi-pci-devices), the
`Kernel → Add` order, the Skywalk block, and the loaded Skywalk and Legacy
IO80211 UUIDs. Confirm the test EFI actually booted by checking the
airportRTL bundle identifiers. Restore the earlier complete EFI if the Mac
stops booting. [Manual OpenCore installation](INSTALL.md)

## Wi-Fi does not auto-join at boot, after toggle, or after wake

On macOS Tahoe, if `enX` attaches after `airportd` starts—or after a Wi-Fi
power toggle or sleep/wake—`airportd` can stay stuck with
`isDriverAvailable == false` and reject automatic joins with
`error 37 ('driver not available')`, even though manually clicking the network
in the Wi-Fi menu still connects without asking for a password.

From v0.1.5, `airportRTLWiFi` posts `APPLE80211_M_DRIVER_AVAILABLE` (`0x37`)
on startup, `CARD_CAPABILITIES` GET, enable, wake, and `POWER ON`, populates
the `0x8e0` `SCAN_RESULT` / `CURRENT_NETWORK` `TIMESTAMP` (`+0x8d0`) with
`mach_continuous_time`, waits synchronously for disconnected live scans so
CoreWiFi `maxCacheAge` filtering does not discard fresh scan results, clears
stale scan state on Wi-Fi off/sleep, and restores PCI D0 / `KEV_DL_LINK_ON`
ordering on S3 wake.

To inspect auto-join state and driver scan/availability telemetry after boot or
toggling Wi-Fi off and on:

```sh
log show --last 2m --info --predicate 'subsystem == "com.apple.wifi" OR process == "airportd" OR process == "wifid"' | grep -iE 'auto.?join|driver.?avail|error 37|scan'
ioreg -r -c AirPort_RTW89 -d 1 | grep -E 'RTW89 (Radio Up|Scanning|Last Scan|Scans|Link State|Link Error|Rejoin|Driver Available Posts)|OwlyNativeScansDeferred'
sudo dmesg | grep -E 'AirPort_RTW89|rtw89' | tail -n 60
```

Look for a non-zero `RTW89 Driver Available Posts` counter in `ioreg` on builds
with the fix, and note that `log show` requires `--info` to display `airportd`
auto-join decisions.

## Bluetooth shows `Address: NULL`, `Chipset: BCM_4350C2`, or `bluetoothd` restarts

On macOS 12 through Tahoe, Apple no longer attaches a kernel
`*BluetoothHostControllerUSBTransport` driver to the USB interfaces;
`bluetoothd` opens the `IOUSBHostDevice` / `IOUSBHostInterface` directly
from userspace. When firmware loads (`FirmwareLoaded = Yes`) but
`system_profiler SPBluetoothDataType` reports `Address: NULL`, `State: Off`,
and `Chipset: BCM_4350C2`, `bluetoothd` is falling back from the external
USB dongle path.

Check the NVRAM state, loader diagnostics, and BroadTek's userspace HCI
counters:

```sh
nvram -p | grep -i bluetooth
ioreg -r -c RTW89BluetoothFirmware -d 1 | grep -E 'FirmwareLoaded|RTW89BT(Status|FailureStage|BDAddr|BDAddrValid|DeviceClass|DeviceClassNormalized|Final|ExtAdvProof|AdvertisingSets)'
ioreg -lw0 | grep -iE '"broadtek-(hooks|commands|cmds-uc|cmds-dev|events|io-calls|endpoints|opcodes-uc|opcodes-cc)"'
```

1. Verify `bluetoothExternalDongleFailed` (`%00`) and
   `bluetoothInternalControllerInfo` (14 zero bytes) are present in NVRAM.
   Because OpenCore `NVRAM → Add` does not overwrite existing keys, add them
   to `NVRAM → Delete` (along with `bluetoothHostControllerSwitchBehavior`)
   or run OpenCore **Reset NVRAM** once if a prior failed boot latched
   `bluetoothExternalDongleFailed = 01`.
2. Verify `RTW89BTBDAddrValid = Yes` and check `RTW89BTDeviceClass`. On
   composite devices with `bDeviceClass = 0`, v0.1.4 normalizes the registry
   property to `0xE0` (disable with `rtw89_bt_keep_class=1`).
3. Check `broadtek-cmds-uc`: `0` means `bluetoothd` never sent HCI commands
   to the USB device (pre-HCI NVRAM, `bDeviceClass`, `board-id`, or a
   `BlueToolFixup` mismatch on newer Tahoe builds—try `-btlfxboardid` if
   NVRAM is already clean); a non-zero count with `broadtek-opcodes-uc` /
   `broadtek-opcodes-cc` shows which HCI opcode stalled. Loader messages use
   `IOLog` (`sudo dmesg | grep RTW89Bluetooth` shortly after boot before the
   kernel ring buffer wraps).
4. **If `bluetoothd` still cannot find the USB controller after clean NVRAM:**
   Stock `BlueToolFixup 2.7.2` is verified working on macOS Tahoe 26.7.3
   (`25G342`) once the two NVRAM keys above are applied cleanly (with
   `NVRAM → Delete` or Reset NVRAM). Only if
   `sudo log stream --level debug --predicate 'process == "bluetoothd"'`
   still shows `[bm3_usb][IOThreadFunc] -- Error -- Still cannot find USB
   Bluetooth Controller after 15 seconds` / `Transport layer initialization
   failed` *after* confirming clean NVRAM, test a Tahoe-updated `BlueToolFixup`
   build (or `-btlfxboardid`).

## The iPhone cannot see the Mac

Check that the internal USB Bluetooth port is mapped and that
`airportRTLBluetooth.kext` loads after Lilu. From v0.1.4, BroadTek targets
Tahoe natively (`-broadtekbeta` is still accepted, `-broadtekoff` disables
it). The old standalone advertising and firmware entries are replaced by the
integrated Bluetooth bundle.

```sh
ioreg -r -c RTW89BluetoothFirmware -d 1 | grep -E 'CFBundleIdentifierKernel|FirmwareLoaded|RTW89BTStatus|RTW89BTAdvertisingSets|RTW89BTExtAdvProof'
ioreg -lw0 | grep -E '"broadtek-(started|btd-pages-patched|adv-injected|adv-inj-replies|adv-inj-failed|adv-inj-timeouts)"'
```

Look for `FirmwareLoaded = Yes` and
`RTW89BTStatus = "firmware-loaded-transport-released"`. On the tested
controller, the loader reported 16 advertising sets, BroadTek reported
startup, and advertising address commands received matching replies.
Try discovery with AirDrop open on both devices and with AirDrop reception
enabled on the receiving device. [Apple's AirDrop guide](https://support.apple.com/en-by/guide/mac-help/mh35868/mac)

## Devices appear but AirDrop stays on Waiting

Open AirDrop, start a test transfer and check the live AWDL and AirLink
state.

```sh
ifconfig awdl0
ioreg -r -c OwlyAirLinkBridge -d 1 | grep -E 'CFBundleIdentifierKernel|OwlyEB1(BootstrapAccepted|FamilyVerified|FrontendVerified|HooksReady|NativeClientBound|ActionEventCalls)'
```

On the working boot, the AirLink service belonged to
`io.github.HungLe17.airportRTLWiFi`, the family and front checks passed,
and `OwlyEB1NativeClientBound` was `Yes`. The action event counter
increased as traffic arrived. Record the outcome for each transfer direction
and whether it reached acceptance or delivery.

If Universal Clipboard is the failing feature, verify Wi-Fi, Bluetooth and
Handoff on both devices and confirm their Apple Accounts match. Try plain
text before testing other content. [Apple's Universal Clipboard guide](https://support.apple.com/en-gb/102430)

## Report a result or recover from a failed boot

Boot the saved working EFI first if the Mac hangs or panics. If a panic
report was saved, extract the panic reason and driver backtrace from that
attempt. For a report, include the airportRTL version, the loaded kext
UUIDs, the macOS build, the PCI and USB IDs, and the feature or direction
that failed. Mention whether it happened on a cold boot, after wake, or
only during transfer. Share selected diagnostics with account details,
serial numbers and network names redacted.
