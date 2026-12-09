Built from this repository; `stick/make_stick.sh` copies them to a stick. All are static ARM programs for the dongle.

- `mitm`, `hu`, `optest`: `tools/build.sh`
- `gauge`, `encbench`: `tools/build_x264_tools.sh` (contain x264, GPL-2.0-or-later)
- `airmirror`: `tools/build_airmirror.sh` (contains UxPlay's library, GPL-3.0)
- `doom`: `tools/build_doom.sh` (contains doomgeneric, GPL-2.0). No game data: `doom1.wad` goes on the stick
- `test.h264`: `clip/make_clip.sh`, a test clip prepared for the SPS/PPS in `clip/phone_ref.h264`
- `U2W_AUTOKIT_Update.img`: `stick/build_image.sh`, which packs `stick/once.sh` for the dongle
