<div align="center">
  <img src="assets/yoradio-le-banner.png" width="100%" alt="yoRadio LE · Internet radio for ESP32 · SSD1322 OLED and I²S audio">
</div>

# yoRadio LE

**An ESP32 internet radio fork with a grayscale OLED interface, live audio meters, and a teal web player.** Based on [e2002/yoradio](https://github.com/e2002/yoradio).

## What’s inside

| | Feature | What you get |
|:--:|:--|:--|
| ◉ | **Now playing** | A 256 × 64 SSD1322 OLED layout with station and track information, plus live stream details when available. |
| ▥ | **Audio visualization** | Switch between segmented stereo VU meters and an FFT spectrum display. |
| ≋ | **Sound controls** | A graphic equalizer for I²S playback. |
| ▶ | **Streaming** | MP3, AAC and FLAC playback, plus Ogg FLAC and Opus support and HLS handling. |
| ◈ | **Web player** | A teal browser interface for station selection, playback and volume, with stream diagnostics. |
| ✦ | **Physical controls** | Rotary encoders and optional NeoPixel lighting, with the color adjustable from the web interface. |

## Reference hardware

The included [hardware configuration](yoRadio/myoptions.h) targets an **ESP32-WROVER with PSRAM**, an **SSD1322 OLED** and an **external I²S DAC**. Check the pin definitions against your wiring before flashing.

Open [yoRadio/yoRadio.ino](yoRadio/yoRadio.ino) in Arduino IDE. The [upstream flashing guide](https://github.com/e2002/yoradio/wiki/How-to-flash) covers the standard installation workflow.

## Credits and license

Based on [yoRadio by e2002 and its contributors](https://github.com/e2002/yoradio). The upstream project is distributed under the [GNU General Public License v3.0](LICENSE).
