# pure_sink — HiFi DRM pure playback firmware

A minimal Bluetooth Classic A2DP speaker for the original ESP32 (4 MB flash, no
PSRAM, PCM5102A DAC) built on the in-house `native_bt` host stack. It only
plays audio: there is no DSP, BLE, sound effects, diagnostics or JSON output.

## Architecture

```
phone ──BR/EDR──> ESP32 controller (VHCI, core 1)
                     │ HCI
                     ▼
          host owner task (app_main, core 1, prio 20)  ── single event loop
          ├─ native_bt runtime: HCI, ACL, L2CAP, HCI flow control
          ├─ GAP: "HiFi DRM", CoD 0x240414, discoverable/connectable
          ├─ Classic security: SSP just works, link keys in NVS ("native_bonds")
          ├─ SDP server: A2DP Sink + AVRCP CT/TG records
          ├─ AVRCP: passthrough keys, absolute volume (target), metadata/play status
          └─ A2DP/AVDTP acceptor ── encoded media queue (codec worker)
                                          │
          decoder task (core 0, prio 19)  ▼  dbt_codec_worker_step()
          SBC (bitpool <= 250) / AAC / aptX / aptX HD / aptX LL / LDAC / LHDC V5 / Opus / Opus05 / SSC
                                          │ PCM (S16/S24/S32, mono/stereo), copied
                                          ▼
                PCM ring buffer (64 KB: S16 as is, 32-bit output as packed S24)
                                          │
          I2S writer task (core 1, prio 21)  ▼  convert to 32-bit stereo slots
                              × volume (one multiply, skipped at 100 %)
                              ± 1-frame drift slip
                                          ▼
                 I2S1 std Philips, master, APLL → PCM5102A
                 BCLK GPIO25, DATA GPIO26, LRCK GPIO27 (no MCLK)
```

* **Back-pressure**: the worker runs in deferred-PCM mode. The PCM hook copies
  one ≤256-frame chunk into the ring or returns `DBT_BUSY`; the writer wakes the
  decoder when it frees space. HCI receive credits are limited to free encoded
  queue slots while streaming, so a full ring
  throttles the phone instead of dropping packets.
* **Stream control**: the worker's stream hook (START/SUSPEND/CLOSE, decoder
  task) only publishes a request; the writer applies it (flush, re-create the
  I2S channel when the sample rate changes, 44.1/48/88.2/96 kHz) and
  acknowledges, and the producer gets `BUSY` until then.
* **Jitter buffer (150 ms)**: the buffer is the PCM ring plus the encoded
  packets still queued for the decoder. Encoded audio is 5-10x smaller than PCM,
  so most of the reserve stays compressed: the queue has 16 packet slots for
  AAC, LDAC and SSC and 8 for the lighter codecs. Playback (re)starts once
  150 ms are buffered in total and at least 40 ms are decoded. The ring holds
  371 ms of 44.1 kHz S16, 227 ms of 48 kHz S24 or 113 ms of 96 kHz S24. An
  empty ring is an underrun: the DMA plays zeros (`auto_clear`) and the writer
  re-buffers. The 150 ms is also the AVDTP delay report, sent right after the
  codec is configured, so video stays in sync.
* **Clock drift**: no resampler. The writer keeps a slow moving average of the
  total buffered audio (~2.5 s time constant, so Bluetooth bursts are ignored).
  Only when the average is more than 20 ms off its set-point does it drop or repeat one
  stereo frame, at most once per 4 I2S chunks (≈50 frames/s capacity, ~1000 ppm,
  versus <100 ppm real drift). Typical result: one inaudible single-sample slip
  every few seconds to minutes, no oscillation, no audible pitch change.
* **Volume**: AVRCP absolute volume 0..127 maps to mute / −50 dB … 0 dB
  (dB-linear), applied as one integer multiply per sample.
* **Pairing**: discoverable whenever no phone holds an encrypted link; always
  connectable so bonded phones reconnect. New pairing is accepted while no
  other phone is connected. Up to 8 bonds; the 9th replaces the oldest slot.
* **BOOT (GPIO0) and GPIO14** (a push button to GND, internal pull-up), identical: 1 click = AVRCP play/pause,
  2 clicks = next track, 3 clicks = previous track; hold 3 s = pairing mode for 120 s (disconnects the current phone
  and stays discoverable); keep holding to 10 s = forget every paired phone (the LCD shows "Paired devices erased").
  The phone keeps its own side of the bond: forget the speaker there too before pairing again.
* **GPIO16** (to GND) = play/pause. **GPIO17** (to GND) = next track, 2 clicks = previous track. Keys go to the
  phone as AVRCP pass-through, no phone-side setup. A player may restart the current song instead of going to the
  previous one if it has played for a few seconds.

## Files

| File | Purpose |
| --- | --- |
| `CMakeLists.txt` | Project; pulls the shared components from `../esp32_probe/components` via `EXTRA_COMPONENT_DIRS`, sets `DBT_PROBE_SSC_BUILD=ON` |
| `sdkconfig.defaults` | Controller-only BTDM, core layout, 4 MB flash, UART0 921600, `I2S_ISR_IRAM_SAFE` |
| `partitions.csv` | nvs 0x9000/0x6000 (unchanged → bonds survive), phy_init 0xf000, factory app 0x10000 (3.9 MB) |
| `main/main.c` | Controller + VHCI transport, runtime/GAP setup, host owner loop, visibility policy, button, logging |
| `main/bt_security.c` | Classic SSP policy and NVS bond store (`native_bonds` namespace) |
| `main/bt_sdp.c` | SDP records (A2DP Sink, AVRCP CT/TG) |
| `main/a2dp_sink.c` | Endpoints, validators and codec ops, codec worker, decoder task, codec logging, credit policy, delay reports |
| `main/sink_avrcp.c` | AVRCP controller/target: keys, absolute volume, metadata |
| `main/audio_out.c` | PCM ring, I2S writer, volume, drift handling |
| `main/button.c` | BOOT click / double click / long press, GPIO14/16/17 buttons, click counting, 3 s / 10 s hold |
| `main/lcd_splash.c` | boot splash bitmap (skull, 48x41, 1 bpp) |


## Build and flash

From the repository root (Windows PowerShell):

```powershell
firmware\esp-idf\install.ps1 esp32        # once
tools\build_pure_sink.ps1                  # builds and checks the image fits the factory partition
tools\flash_pure_sink.ps1 -Port COM7       # keeps NVS, so pairings survive
```

Linux / macOS:

```bash
./firmware/esp-idf/install.sh esp32        # once
. ./firmware/esp-idf/export.sh
idf.py -C firmware/native_bt/pure_sink build
idf.py -C firmware/native_bt/pure_sink -p /dev/ttyUSB0 flash monitor
```

The shared `native_bt` component points the SDK's size check at an `ota_1` slot this layout does not have. That
prints a harmless warning; the build script checks the image against the factory partition instead.

Do **not** use `erase_flash` if you want to keep pairings: NVS is at 0x9000–0xEFFF. There is no `otadata`
partition, so the bootloader always starts the factory app at 0x10000. Console: 921600 baud
(`idf.py monitor -b 921600`, or `python tools/serial_log.py COM7 60 log.txt`).

## Log lines

* boot / BT ready / codec open / codec close: `heap[...]: free, min, largest`
* connect, disconnect, pairing, bond stored, discoverability changes
* `configured:` / `codec changed:` / `reconfigured:` / `stream start:` with codec,
  rate, S16/S24/S32, channels, decoded fields and the raw CIE in hex
* in-band: SBC bitpool, LDAC frame size → kbps/quality, SSC bitrate index → kbps
  (logged on change, at most once per second)
* AVDTP state changes, I2S start/stop, underruns (rate limited)
* every AVDTP signal in both directions with its body in hex (`AVDTP <- SET_CONFIGURATION ...`,
  `AVDTP -> GET_ALL_CAPABILITIES accept ...`), rejects as warnings
* HCI link events: disconnect reason (`0x13` = the peer ended it, `0x16` = we did), failed connections
* AVRCP connect, absolute volume, play status, now playing
* every 10 s while streaming (60 s idle): heap, decoder/I2S/host stack free,
  codec working set, ring level/target, volume, underruns, drift slips, encoded
  audio queued (ms), media packets dropped/rejected, decoder core load

Using the speaker with a Windows PC (codec switching, AAC, troubleshooting): see
[docs/windows-pc.md](../../docs/windows-pc.md).

## LCD display (ideaspark board)

The ideaspark ESP32 1.9" TFT board has an ST7789 panel (170x320, used landscape as 320x170) wired to fixed pins. The
screen shows:

* **center**: song title (large), artist and album. Every line is centered; a line that is too wide scrolls instead.
* **corners**: codec (top left), volume (top right), sample rate / bit depth (bottom left), play state (bottom right).
* **volume popup**: when the phone changes the volume, only "Volume  25%" and a bar (white, red from
  80 %) are shown for 1.5 s, then the metadata and corners come back.
* **background**: a vertical gradient, near black at the top and Spotify green (#1DB954) at the bottom.
* **power-up**: the skull (`main/lcd_splash.c`, from `skull.txt`, drawn at 3x) on plain black without the gradient for 2.5 s.
* no phone: the device name "HiFi DRM" centered on the screen; after 3 s a smaller, darker, animated "Pairing..." appears
  below it. After the paired devices were erased, "Paired devices erased" shows there for 3 s. The backlight is switched off after 5 minutes without a phone
  and on again when one connects.

![now playing](../../docs/img/lcd-now-playing.png)
![scrolling](../../docs/img/lcd-scrolling.png)
![volume](../../docs/img/lcd-volume.png)
![high volume](../../docs/img/lcd-volume-high.png)
![pairing](../../docs/img/lcd-pairing.png)

![wiring](../../docs/img/pinout.svg)

| Signal | GPIO | | Signal | GPIO |
|---|---|---|---|---|
| LCD MOSI | 23 | | I2S BCK (PCM5102A) | 25 |
| LCD SCLK | 18 | | I2S DIN | 26 |
| LCD CS | 15 | | I2S LRCK / WS | 27 |
| LCD DC | 2 | | status LED (optional) | 22 |
| LCD RST | 4 | | BOOT button | 0 |
| LCD backlight (PWM) | 32 | | brightness button (to GND) | 13 |
| play / pause button (to GND) | 16 | | next / previous button (to GND) | 17 |
| second BOOT button (to GND) | 14 | | console UART0 | 1 / 3 |

Options (`-D` in `main/CMakeLists.txt`):

| Option | Default | |
|---|---|---|
| `LCD_FLIP` | 0 | 1 rotates the picture by 180° |
| `LCD_INVERT` | 1 | 0 if the colors look negative |
| `LCD_BGR` | 0 | 1 if red and blue are swapped |
| `LCD_Y_OFFSET` | 35 | position of the 170-pixel side in the controller's RAM |
| `LCD_SPI_HZ` | 40000000 | lower it if the picture shows noise |
| `LCD_BRIGHTNESS_PCT_1/2/3` | 100 / 45 / 12 | backlight levels the GPIO13 button steps through |
| `LCD_IDLE_OFF_MS` | 300000 | backlight off without a phone (0 = never) |
| `LCD_VOLUME_HIGH_PCT` | 80 | the volume popup bar turns from white to red from this level |

The display runs in its own priority-1 task on core 0 and only receives a copy of the state from the host loop, so it
never calls into the Bluetooth stack. There is no frame buffer (it would take 108 KB): the screen is a few
rectangles, and only the ones that changed are rendered in 8-row strips (5 KB) and sent.

The SPI is driven through ESP-IDF's SPI HAL with the CPU filling the 64-byte FIFO instead of the `spi_master` driver
and DMA: that driver puts about 2 KB of ISR code into IRAM, and this firmware's IRAM is already full to within a few
bytes. The HAL runs from flash; sending a 5 KB strip costs about 1.5 ms of CPU in the priority-1 display task, which
sleeps between frames so the idle task always runs.

**Brightness button.** A push button between GPIO13 and GND steps the backlight (100 % → 45 % → 12 % → 100 %, PWM); the default is the middle level, 45 %. The level is stored in NVS (namespace `lcd`, key `bright`) two seconds after the last press and restored at boot. The BOOT button is described under Pairing above.

**Text.** The font is ProFont, the one of the u8g2 sketch (`u8g2_font_profont*`): 29 px for the title, 22 px for the artist, 17 px for the album and the corners; the volume popup is the 22 px face at 2x; the "HiFi DRM" name is the 22 px face at 2x (centered on the screen) and the "Pairing..." line the 17 px face. The glyph tables in `main/lcd_font.c` are generated from the BDF files in `tools/` with `tools/gen_lcd_font.py` (licence note in `tools/PROFONT_LICENSE.txt`). The format corner (bottom left) shows the sample rate and what the codec really carries: `44.1kHz/16bit` for SBC, AAC, aptX and LHDC at 16 bit, `96kHz/24bit` for LHDC at 24 bit. LDAC and aptX HD always carry 24-bit data, whatever the source file was (a 16-bit AAC file over LDAC is still 24 bit on the link), so they show the bitrate instead: `44.1kHz 909kbps` for LDAC (the real rate of the stream: the three quality steps are 303 / 606 / 909 kbps at 44.1 and 88.2 kHz and 330 / 660 / 990 kbps at 48 and 96 kHz, and ABR moves between them), `48kHz 576kbps` for aptX HD. Samsung SSC shows `/16bit` for its 16-bit modes and its bitrate for the 24-bit ones.

**Scrolling engine.** Ported from the `OLED_ESP32S3_PICOW_SSD1306` sketch and kept in `main/lcd_scroll.c`
(`lcd_scroll_step()`): artist, title and album take turns (in that order). A line that fits is skipped at once; a
long one waits 3 s, moves left 1 px every 15 ms until its end is flush with the right edge, waits 1.5 s, snaps back
and passes the turn on. New text restarts the cycle. The timings are `LCD_SCROLL_START_PAUSE_MS`,
`LCD_SCROLL_END_PAUSE_MS`, `LCD_SCROLL_STEP_MS` and `LCD_SCROLL_STEP_PX`; replace `lcd_scroll_step()` to change how
text moves. The renderer (`main/lcd_render.c`) has no ESP-IDF dependency; `host_test/lcd_render_test.c`
builds on a PC (see its header for the command) and can dump every screen as an image.

## Intentionally left out

BLE (advertising, GATT, LE SMP, BLE control/OTA), RFCOMM/SPP, HFP/SCO,
EQ/limiter/FIR/dither/volume ramps, DSP assist, startup sounds, LEDs, SPIFFS,
OTA and rollback, signal analysis, profilers, ingress/dispatch traces, JSON
diagnostics, speaker-initiated reconnection to the last phone (the phone
reconnects to the bonded speaker; tap it in the phone's Bluetooth list or let
the phone auto-connect), multi-point, and a resampler (drift is handled by
single-frame slips).

The controller still runs in dual mode (`BTDM`) because the host's controller
bring-up requires it (`DBT_FAULT_NOT_DUAL_MODE`) and the GAP setup writes LE
advertising data/parameters; advertising is never enabled.
