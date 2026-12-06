# Device notes

## Hardware and firmware

| | |
|---|---|
| Model | Carlinkit 3.0 (wireless CarPlay adapter for cars with wired CarPlay) |
| Hardware version | `UW3082200` |
| Firmware | `2024.07.20.0937` (initial `20230513`) |
| Product type (`/etc/box_product_type`) | `U2W_AUTOKIT` |
| SoC / flash | i.MX6UL (Cortex-A7), 16 MB SPI NOR |
| Radio | RTL8822BS, Wi-Fi + Bluetooth |
| Flash layout | mtd0 256 K (boot), mtd1 3.25 M (kernel), mtd2 12.5 M (root, jffs2) |
| Config page | `http://192.168.50.2` on the dongle's Wi-Fi |

How it presents to the Mazda (from the dongle's own `HUDinfo.plist`): the car is a Panasonic head
unit, USB ID `04DA:3210`, firmware revision `20.40.81`, screen 1280x480, 209x78 mm, 30 fps. The
dongle loads USB gadget modules that make it enumerate as an iPhone and speaks wired CarPlay
(iAP2 + NCM) to the car.

## Update images

- A tar.gz, encrypted with AES-128-CBC, no padding, key = IV. Bytes after the last full 16-byte
  block are left as they are. **Not signed.**
- Keys (ASCII): U2W `CarPlay5KBP6ClJv`, U2AC `CarPlayiHXF1o74i`, U2AW `CarPlayBbnF6ecFP`,
  HWFS `8e15c895KBP6ClJv`, A15W `AutoPlay9uPT4n17`.
- The file name on the stick must be `<product type>_Update.img`, here `U2W_AUTOKIT_Update.img`.
  (`U2W_Update.img` is ignored on this unit.)

## The code-execution hook

`/script/update_box.sh` runs when a FAT32 stick is inserted (via mdev) and about six seconds after
power-up if a stick is already present. It decrypts the image to `/tmp/update` and, **before
copying anything**, runs `/tmp/update/tmp/once.sh` as root. If that script exits non-zero the
updater stops (`updateErrThenExit`) and nothing is installed.

So an image containing only `tmp/once.sh` that ends with `exit 1` is a root script runner that
never touches flash. That is all `stick/` builds.

Stock firmware has no `U2W.sh` hook on the stick; that exists only in ludwig-v's custom firmware.

### Side effect to know about

The aborted "update" leaves `/tmp/update_status` (value 1 while running, 3 after the abort). While
that file exists and is not 4, `/script/phone_link_deamon.sh` (the loop that launches the CarPlay
link program) prints `Exit phone link daemon when update!!!` and quits, leaving its lock file
behind so it is never started again. With the stick in at power-up this happens every time and
the phone cannot link. `once.sh` therefore returns to the updater immediately, removes the marker
as soon as it reads 3, and restarts the launcher if it has quit (section C of the script).

## Processes

| Program | Role |
|---|---|
| `ARMadb-driver` | The hub. Several processes; one supervises `fakeiOSDevice`. Serves `/var/run/adb-driver` to the link programs and connects to `/var/run/phonemirror`. |
| `fakeiOSDevice` | The car-facing fake iPhone (gadget modules `g_iphone`, `f_ptp`). Listens on `/var/run/phonemirror`. Also contains the dongle's own UI and an x264 encoder for it. |
| `ARMiPhoneIAP2`, `AppleCarPlay` | Phone-facing link programs, started by `/script/phone_link_deamon.sh CarPlay start`. |
| `bluetoothDaemon`, `boxNetworkService`, `mdnsd`, `boa` | Bluetooth pairing, Wi-Fi AP, Bonjour, web page. |

The hub retries its connection to `/var/run/phonemirror` every two seconds. Each time the head
unit side reconnects, the hub adds another launcher loop and another `ARMiPhoneIAP2`; duplicates
make phone connections flaky (`desk.sh tidy` trims them).

**Killing `fakeiOSDevice` while a car is attached reboots the dongle.** At the desk its supervisor
just respawns it in about a second.

## Protected programs

The vendor programs in `/usr/sbin` are packed with a modified UPX (magic `U"U"`) and encrypted
through `/dev/hwaes`, so they can only be unpacked on the dongle itself, with the patched `upx -d`
from ludwig-v's repo. `once.sh` does this once and writes the results to `unpacked/` on the stick.

## Logs

`/tmp/ttyLog` is the dongle's running console log. The clock starts at 2020-01-02 and jumps to
real time once the phone connects.
