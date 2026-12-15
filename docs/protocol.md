# Hub <-> head-unit protocol

Spoken over the Unix stream socket `/var/run/phonemirror` between the hub (`ARMadb-driver`,
client) and `fakeiOSDevice` (server). It is the same framing the wired Carlinkit "Autobox" dongles
use over USB, as documented by pycarplay and node-CarPlay.

## Framing

16-byte little-endian header, then the payload:

| Offset | Field |
|---|---|
| 0 | magic `0x55AA55AA` (`0x55BB55BB` also seen) |
| 4 | payload length |
| 8 | type |
| 12 | `~type` |

## Message types

| Type | Name | Direction | Payload |
|---|---|---|---|
| 0x01 | Open | HU -> hub | `{width, height, fps, format=5, packetMax=49152, iBoxVersion=2, phoneWorkMode=2}` (7 x uint32) |
| 0x02 | PlugIn | hub -> HU | `{3, 1}`: phone session started |
| 0x03 | Phase | hub -> HU | uint32 phase |
| 0x04 | PlugOut | hub -> HU | phone session ended |
| 0x05 | Command / touch | HU -> hub | |
| 0x06 | VideoFrame | hub -> HU | `{width, height, flags, length, 1}` then Annex-B H.264, inline |
| 0x07 | AudioFrame | both | not decoded yet; `mitm` logs each stream's first 32 bytes (2026-12-08) |
| 0x08 | CarPlayControl | both | one uint32, see below |
| 0x10 | Mode state | hub -> HU | 24 bytes `{screen, mainAudio, ?, ?, -1, turns}`; 1 = phone owns it, 2 = car owns it |
| 0x10 | AirPlayModeChanges | HU -> hub | 44 bytes, see below |
| 0x19 | JSON info | both | |
| 0x28 | iAP2 plist | | |
| 0x99 | SendFile | HU -> hub | |
| 0xAA | Heartbeat | HU -> hub | none; every 2 s |
| 0xCC | Version | hub -> HU | |
| 0xF1 | Link-type hello | hub -> HU | the hub announces itself as link type 31 |

### CarPlayControl values (type 0x08)

| Value | Meaning |
|---|---|
| 12 | request a key frame from the phone |
| 16 / 17 | night mode on / off |
| 28 / 29 | borrow / unborrow the screen |
| 500 | requestUI only (does **not** hand over the screen) |
| 3 | RequestHostUI (car wants its own screen back) |
| 5 / 6 | Siri button down / up |
| 7 | UseCarMic |
| 100 / 101 | commander rotate left / right |
| 104 / 105 | commander press / release |
| 106 | Back |
| 111, 112, 113, 114 | commander tilt left, right, up, down (all seen in the car, 2026-12-08). Each tilt is followed by a 105 (release) |
| 200 | Home |
| 301 | steering-wheel hang-up / decline, sent on press only |
| 1000-1012 | status codes, e.g. 1001 SupportAutoConnect, 1007 BluetoothConnected, 1009 WifiConnected, 1010 WifiNotConnected |

### AirPlayModeChanges (type 0x10, HU -> hub, 44 bytes)

Eleven uint32:

    screen    { type, priority, takeConstraint, borrowConstraint }
    mainAudio { type, priority, takeConstraint, borrowConstraint }
    speech, phone, turns

`type`: 1 take, 2 untake, 3 borrow, 4 unborrow. Constraint 1000 = never, 500 = user-initiated.

Reverse gear: the car borrows the screen for the camera, `{3, 500, 0, 1000, ...}`, and gives it back with `{4, ...}`
when reverse is left. If our frames are still being sent meanwhile the dongle reboots (2026-12-08); `mitm` now stops
injecting when it sees screen type 1 or 3 from the car.

Home button held (2026-12-09, logs/car54): the car takes the screen, `{1, 500, 500, 100, ...}`, and the hub answers
with mode state screen 2. Going back to CarPlay brings no untake: the car sends CarPlayControl 3, the hub sends mode
state screen 1 and the phone sends a key frame. So the hub's mode state, not an untake, says the screen is back.

The "navigation quits" bug is one of these. About 3 seconds after the phone becomes the turn-by-turn
controller, the car side sends `00 x8, ffffffff, ffffffff, 01000000`: nothing asked for screen or audio, and
the last field (turn-by-turn) set to 1 = the accessory takes it. The phone gives way and its guidance ends.
Seen only with the car stopped. `mitm -N` drops exactly that message (screen and audio fields empty, last
field 1) and passes every other mode change.

### Inputs while our screen is showing

`mitm` forwards head-unit messages to the hub one whole message at a time, so it can hold some back. While
the injected screen is up, CarPlayControl values 100-200 (knob, press, Back, tilt, Home) and the NAV/MEDIA
keys (value 3 with a `maps:` or `nowplaying:` URL) are not sent to the hub and go to the gauge program
instead (NAV and MEDIA as 0x10001 and 0x10002). Everything else passes: 301 hang-up, 5/6 talk button, and
any code not listed here, which is where call answer and track skip fall.

## Getting video without a car

With no real head unit, each phone session starts with the screen and audio "borrowed" by the
accessory, and the phone sends no video. Sending **one** unborrow per phone session,

    { 4, 500, 0, 0,   4, 500, 0, 0,   0, 0, 0 }

makes the phone take the screen within two to three seconds. Sending it repeatedly, or alternating
it with untake, hands the screen back ("CarPlay Video Pause"). `hu -F` does this.

## The phone's video

H.264 High profile, level 3.1, 1280x480, CABAC. A key frame arrives as SPS + PPS + IDR; the rest
are P slices with variable timing (the phone only sends frames when the picture changes).

Not decoded yet: the protocol between the link programs and the hub on `/var/run/adb-driver`
(different command IDs, e.g. 0x64 / 0x65). Running without a phone would need it.

The nav and media hard keys arrive as type 0x08 with a 68-byte payload: uint32 3, then a URL (`maps:`, `nowplaying:`).

Button releases are not sent on this socket. `fakeiOSDevice` logs both edges to `/tmp/ttyLog`
(`[HIDManager] onButton: 0b, 26, 01` / `00` for hang-up), which is how `mitm -T` times a hold.

### Now playing and route guidance (type 0x28)

The phone's now playing comes as iAP2 NowPlayingInfo (message 0x5001) inside hub -> HU type 0x28 messages: uint16
message id, uint16, uint32 length, then a binary plist. The plist is `{friendlyName, id, type, value}` dicts, nested
through `value` arrays: `NowPlayingInfo` > `mediaItem` (mediaItemTitle, mediaItemArtist, mediaItemAlbumTitle,
duration, artwork id) and `playback` (status, elapsed ms). A new song brings title and artist; the other updates
(artwork, duration, several play positions a second) carry neither. `mitm` sends title and artist to `gauge` as `'T'`.

Route guidance (iAP2 0x5200-0x5204: maneuver text, distance, road names, lanes) never appears. The phone sends it
only to an accessory that lists those messages when it identifies itself, and the Mazda's list (in
`fakeiOSDevice`'s `/tmp/ttyLog`, car90) is call state, now playing, location, power, Wi-Fi and device info only.
So the dongle logs `Disable iAP2 iAP2RouteGuidanceEngine Capability`. The firmware has that engine; the
identification happens inside the vendor programs, not on this socket (`GOALS.md`, Later).

The car sends its GPS as iAP2 LocationInformation inside type 0x28 messages about once a second: NMEA `GPGGA`,
`GPRMC` and `PASCD` (vehicle speed samples, with what looks like the gear position).
