# esp2ear

Turns an ESP32-S3 into a USB sound card for ASHA hearing aids: the computer sees a stereo output named "Hearing aids",
and the board streams the left channel to the left aid and the right channel to the right aid over Bluetooth LE. No
driver and no Bluetooth on the computer. There is no microphone.

## Hardware

An ESP32-S3 board whose native USB (GPIO19/20) is on the connector, with 16 MB of flash (change
`CONFIG_ESPTOOLPY_FLASHSIZE` in `sdkconfig.defaults` for another size). The BOOT button (GPIO0) is the only control.

## Use

1. Pairing, once: disconnect the aids from any phone, hold BOOT for 3 seconds (or send `pair` on the console), then
   open and close the battery doors with the aids next to the board. The window stays open for 3 minutes or until both
   aids are connected. The first aid defines the set; aids of another set are refused.
2. Choose "Hearing aids" as the sound output. The stream starts with the sound, and stops 3 seconds after the output
   is closed or after 30 seconds of silence, which gives the aids their microphones back.

A short press on BOOT restarts the stream on both aids.

On Linux, choose the analog output of "Hearing aids". Desktop settings also list a digital one (S/PDIF) for the same card:
the sound passes, but its volume slider never reaches the aids, which keep the last volume of the analog output.

The computer's volume drives the aids' streaming volume. Full scale on the computer is `level` on the aids: -32
(-12 dB) by default, one step being 0.375 dB.

## Console

A serial port (`/dev/ttyACM*` on Linux) shows the logs and takes one command per line:

| Command | Effect |
| --- | --- |
| `status` | sound card, volumes, state and signal of each aid |
| `pair` | opens the pairing window |
| `forget` | forgets the aids |
| `level <-127..0>` | aids' volume when the computer is at full scale, kept across power cuts |
| `restart` | restarts the stream |
| `flash` | restarts in the ROM's download mode, for `esptool` |

## Build and flash

ESP-IDF 6.0.3 (`IDF_PATH`, by default `~/softs/esp-idf-v6.0.3`). Everything generated goes to `~/.cache/esp2ear`.

    ./build.sh          # firmware
    make -C test        # tests of the hardware independent code, on the computer

Flash with `esptool --chip esp32s3 write-flash @flash_args` from `~/.cache/esp2ear/build`. A board that does not run
this firmware yet enters download mode with RESET pressed while BOOT is held; afterwards the `flash` command does it.

## How it works

    computer --USB audio 48 kHz--> usb_sound --> downsample (16 kHz) --> G.722 --> asha_link --L2CAP--> aids

- `main/stream.c`: the 20 ms loop. The board's crystal, which also paces the radio, is the clock; the computer follows
  it through USB audio feedback (`core/clock_loop.c`), so nothing is resampled on the fly.
- `main/usb_sound.c`, `main/usb_descriptors.c`: USB Audio 2.0 device and serial console.
- `main/asha_link.c`: search, pairing, connection and streaming. Aids are recognized by the ASHA service or by Apple's
  hearing aid service, the only one some of them announce.
- `main/core/`: code without hardware, covered by `test/`.

When the radio falls behind, frames are skipped before the encoder and never after it: G.722 codes differences, so the
aid's decoder must receive every frame that was encoded.

## Credits

The ASHA sequence and the handling of two aids come from BT_aides by Jose Luu (MIT). The behaviour of Oticon aids comes
from the oticon-connect and Pico-ASHA projects. `components/g722` is the encoder of
[libg722](https://github.com/sippy/libg722), see its LICENSE.

## Licence

MIT: [LICENSE](LICENSE).
