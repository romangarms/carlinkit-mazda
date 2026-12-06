# The USB stick

FAT32 (the dongle mounts it at `/mnt/UPAN`). Layout:

| Path | From | Purpose |
|---|---|---|
| `U2W_AUTOKIT_Update.img` | `stick/build_image.sh` or `prebuilt/` | Runs `once.sh` on the dongle |
| `authorized_keys` | you | SSH public keys allowed to log in as root, one per line |
| `ssh/dropbear` | ludwig-v repo, `Custom_Firmware/Scripts/Dropbear/dropbear` | SSH server |
| `tools/hu`, `tools/mitm`, `tools/desk.sh`, `tools/test.h264` | `build/` or `prebuilt/` | Copied to `/tmp` on the dongle |
| `tools/upx` | ludwig-v repo, `Debug_Tools/upx` | Only for the one-time unpack |
| `car_test.txt` | `stick/car_test.txt` | If present, the car test arms itself at power-up |

Written by the dongle:

| Path | Content |
|---|---|
| `ssh.txt` | Result of starting SSH |
| `logs/N/` | One folder per run: `ttyLog_at_insert.txt`, `ttyLog_live.txt` (followed while the stick stays in), `dmesg.txt`, `info.txt` |
| `logs/carN.log` | Injector log of each car test |
| `linkfix.txt` | A line each time the CarPlay launcher had to be restarted |
| `car_attempts` | Car tests started but not finished; the test stops arming at 3. Reset with `0`. |
| `car_skipped.txt` | Notes when a car test was skipped |
| `probe/` | Flash backup (`mtd0-2.bin`, `rootfs.tar.gz`). **Private: contains activation data.** |
| `unpacked/` | Decrypted vendor programs. Not for redistribution. |

## What happens when the stick is plugged in

1. Red LED off while working.
2. Tools are copied to `/tmp`; if `car_test.txt` exists, `desk.sh car` starts.
3. A background loop clears the failed-update marker and keeps the CarPlay launcher alive.
4. The script returns to the updater with a non-zero exit code. Nothing is installed.
5. In the background: SSH server on port 22 (keys only), log capture, LED back on.

## SSH

Join the dongle's Wi-Fi, then:

    ssh root@192.168.50.2

Add your computer's public key to `authorized_keys` on the stick first. Windows editors that add
a BOM, CRLF or UTF-16 are handled. Keys added on the dongle itself
(`echo '<key>' >> /tmp/root/.ssh/authorized_keys`) are gone after a power cycle.

The dongle's Wi-Fi has no internet. A computer whose only internet is a phone hotspot loses it
while that phone is connected to the dongle.
