# TabAmp: an MP3/Opus player for the M5Stack Tab5

A Winamp 2 inspired music player for the **M5Stack Tab5** (ESP32-P4), operated entirely by touch. Built with ESP-IDF and LVGL 9. The look is drawn from scratch; no Winamp artwork is used.

![The player on the Tab5](docs/screen.png)

## Music

Put `.mp3`, `.opus` (or Opus in `.ogg`) files in a folder called `Music` on a FAT32 microSD card. Folders inside it are included. With no `Music` folder the whole card is searched.

The folder is read at every start: new files are added to the playlist and deleted ones dropped. A track removed with the list's own menu therefore comes back at the next start while its file is still in `Music`. The list, with titles and times, is kept on the card as `tabamp.m3u8`.

## Using it

| | |
|---|---|
| Time display | tap: elapsed / remaining |
| Visualizer | tap: spectrum / oscilloscope |
| Sun | brightness, nine steps from 1 % (for a dark room) to 100 % |
| Power symbol | switch off (on USB power the board sleeps; its reset button wakes it) |
| REPEAT | all, one, off |
| EQ, DFX | show the equalizer or the enhancer; again hides it, for a longer playlist |
| PRESETS | of the equalizer or the enhancer; picking one also switches it on |
| Playlist | tap plays; hold for a menu (play, remove) |
| CURRENT | scrolls to the playing track |
| FILES, eject | browse the card: tap a file to add and play it, ADD ALL adds the folder; `.m3u` files work too |

The screen goes dark after a minute without a touch and the music goes on; the first touch only wakes it. On Tab5s with the ILI9881C panel (GT911 touch) the display is then switched off altogether and the processor slowed down; on the others only the backlight goes off, as their touch stops without the picture. The board's sound output powers down after three seconds without music, and while the sound goes to USB. On battery, with the screen dark and the music paused or stopped for five minutes, the player switches itself off to save the battery. Plugged into USB power it stays on. Plugging in headphones mutes the speaker. A USB headset, wireless headset dongle or DAC in the USB-A port takes over the sound until it is unplugged, and USB shows next to the bit rate; its volume keys move the volume on the screen and its play/pause key works (pressed twice: next track). USB Audio Class 1.0 devices with 16-bit stereo at 48 or 44.1 kHz work, and simple 2.0 ones such as Apple's USB-C EarPods; 2.0 devices with their own clock (many DACs) do not. Volume, equalizer, DFX, brightness and modes are remembered.

Not supported: Ogg Vorbis, FLAC, AAC, album art. Titles show Latin, Greek and Cyrillic; other scripts appear as boxes.

## DFX

An enhancer in the manner of the DFX plug-in for Winamp (own algorithms, `main/core/dfx.c`), after the equalizer in the chain:

- **Fidelity** adds harmonics in the top octaves, which lossy compression removes.
- **Ambience** adds a small room.
- **3D Surround** widens the stereo image above the bass. Mono recordings are unaffected.
- **Dynamic Boost** raises quiet passages by up to 9 dB and holds the peaks.
- **HyperBass** raises the bass and adds its harmonics, which small speakers can play.

## Installing

Flash the latest build from Chrome or Edge on a computer: <https://edipermadi.github.io/m5tab_player/>

## Building

ESP-IDF 6.x (tested with 6.1):

```sh
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

`sdkconfig.defaults` is for the pre-v3 ESP32-P4 the Tab5 has shipped with. For a v3.x chip (`esptool chip-id` tells) remove `CONFIG_ESP32P4_SELECTS_REV_LESS_V3`, delete `sdkconfig` and rebuild.

## Code

- `main/core/`: file buffer, decoders, equalizer, enhancer and spectrum, sample rate conversion, playlist, player threads. Portable; `platform.h` is what it needs.
- `main/ui/`: the LVGL screen. Portable.
- `main/port/`, `main/bsp/`: the Tab5. The BSP comes from m5tab_tiny386.
- `components/`: libogg, opusfile (BSD) and minimp3 (CC0), unmodified. The Opus codec (`78/esp-opus`) and LVGL come from the component registry.
- Fonts: DejaVu Sans Condensed Bold, converted with `lv_font_conv`.

### Continuous integration

`.github/workflows/build.yml` builds every push to `main`, `v*` tag and pull request, and keeps the binaries as the `tabamp-firmware` artifact. Pushes to `main` also publish the web flasher (`tools/webflasher`) to GitHub Pages; the repository's Pages source must be set to "GitHub Actions".

### On a PC

`tools/sim` runs the same core and UI in a window (SDL2, libopus). Use a shell without the ESP-IDF environment, after `idf.py reconfigure` has fetched LVGL:

```sh
cmake -S tools/sim -B tools/sim/build && make -C tools/sim/build -j8
tools/sim/build/sim ~/some-folder

sh tools/sim/make_test_files.sh /tmp/tf && tools/sim/build/test_core /tmp/tf   # tests
```

### Over USB

The console takes commands for testing: `status`, `tasks`, `draw`, `tap X Y`, `hold X Y`, `drag X Y X2 Y2`, `ls DIR`, and `shot`, which `tools/screenshot.py` turns into a PNG.
