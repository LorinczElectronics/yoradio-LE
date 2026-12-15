<div align="center">
  <img src="assets/yoradio-le-enclosure-wordmark.png" width="100%" alt="yoRadioLE wordmark above the radio enclosure with a teal OLED and illuminated rotary knobs">
</div>

# yoRadio LE

**yoRadio LE is a heavily reworked fork of yoRadio v0.9.720 for ESP32-WROVER.** It reworks audio decoding, stream buffering, and the user interface. Larger audio buffers and decoder workspaces use **PSRAM**, while playback, networking, and visualization tasks are redistributed across the ESP32’s two cores to support more demanding streams. Supported formats include **HE-AAC v1/v2, 24-bit native and Ogg FLAC, Ogg Opus, and AAC over HLS**. LE also adds a **16-band FFT display**, a **nine-band graphic EQ**, a redesigned **volume control**, and web-controlled **NeoPixel lighting** for both rotary encoders.

**Firmware version on main: 1.0.3.** Based on upstream yoRadio v0.9.720.

[Watch the yoRadio LE presentation on YouTube](https://youtu.be/2noZidII9KM)

**Bug fixes and runtime improvements.** The yoRadio LE firmware was extensively reworked and extended with development support from OpenAI Codex. This release fixes issues in stream recovery, audio buffering, encoder controls, and display updates. It also reduces redundant FFT processing and batches I²S writes to lower playback overhead. See the [yoRadio LE changes log](yoradio%20LE%20changes%20log.md) for the full details.

**Build the case yourself.** The [open-source enclosure design](#open-source-enclosure-design) includes the editable Fusion 360 project and STL files for 3D printing.

> [!IMPORTANT]
> **PSRAM is required for the yoRadio LE reference build.** The firmware uses it for the audio input buffer and decoder workspaces. The recommended board is the [**ESPressif ESP32-DevKitC-VE Wrover**](https://www.espressif.com/en/products/devkits/esp32-devkitc), with minimum **4 MB flash and 4 MB physical PSRAM**. For reliable FLAC and Ogg FLAC streaming, also build with the [32 KiB TCP receive window](#flac-streaming-setup).

[Arduino setup guide for yoRadio LE v1.0.3](arduino-setup-v1.0.3.md) covers the board package, libraries, 32 KiB TCP SDK, compilation, and firmware and web interface uploads.

## yoRadio Android app

The **yoRadio Android app** is a container for the radio’s built-in web interface. It makes yoRadio easier to launch, control, and configure from an Android phone. The interface uses a black background with teal accents and shows the current station and track, playback controls, volume, and the station list.

- **Address** saves the radio’s IP address or local URL so you can open it again straight from the app.
- **Reload** refreshes the web interface or retries the connection.
- **Wi-Fi Setup** joins the radio’s temporary `yoRadioAP` hotspot and opens its setup page so you can connect the radio to your home Wi-Fi.

[Android app source and installation files](Android%20APP)

<img src="Android%20APP/App%20screenshot.jpg" width="360" alt="yoRadio Android app showing the three top buttons, playback controls, volume slider, and station list">

## What's new in yoRadio LE

### Updated audio decoding

The updated decoder supports **AAC-LC, HE-AAC v1, and HE-AAC v2**. On HE-AAC stations, **Spectral Band Replication (SBR)** reconstructs the high-frequency portion of the audio that the previous decoder did not reproduce. This is especially useful on low-bitrate stations that use HE-AAC to preserve a wider audible frequency range. **HE-AAC v2** can also use **Parametric Stereo (PS)** to reconstruct stereo from a mono core when the stream carries that information.

### Audio formats and streaming

| Format | Playback support |
| --- | --- |
| **MP3** | MP3 internet radio and SD-card playback. |
| **AAC** | AAC-LC, AAC+ and HE-AAC radio streams, including SBR and Parametric Stereo where present. |
| **FLAC** | FLAC internet radio and `.flac` files from SD, including **16-bit and 24-bit** audio up to **48 kHz**. |
| **Ogg FLAC** | FLAC carried in an Ogg stream, with **16-bit or 24-bit** audio up to **48 kHz**. |
| **Ogg Opus** | Mono and stereo Opus radio streams with **48 kHz, 16-bit PCM** output. Artist and title tags appear when the station provides them. |
| **HLS** | Compatible `.m3u8` radio streams carrying AAC over **ADTS**, **MPEG-TS**, or **fragmented MP4 with AAC-LC**. |

FLAC playback tops out at **48 kHz**. The Ogg decoder handles **FLAC** and **Opus**. Ogg Vorbis decoding is disabled in this build.

### Audio controls and display

- **Nine-band graphic equalizer** for I²S playback, with gain and stereo balance controls in the web player.
- **16-band FFT spectrum** or **stereo VU meters** on the SSD1322 OLED. The web settings let you toggle visualization, switch between VU and FFT, and adjust segmented bars and peak markers.
- **Live stream information** with codec and bitrate on the OLED and sample rate and bit depth in the web interface when available.

[![Six photos of the yoRadio LE OLED showing the FFT spectrum, stereo VU meters, nine-band EQ, volume control, display and lighting settings, and standby clock](assets/yoradio-le-display-features-light.jpg)](assets/yoradio-le-display-features-light.jpg)

| Graphic equalizer | Visualization settings |
| :---: | :---: |
| <a href="assets/equalizer.png"><img src="assets/equalizer.png" width="350" alt="Web equalizer with gain, balance, and nine frequency bands"></a> | <a href="assets/visualization-settings.png"><img src="assets/visualization-settings.png" width="350" alt="System settings showing Visualization, VU/FFT, Segmented bars, and Peaks toggles"></a> |

### NeoPixel lighting for the rotary encoders

The reference build uses **two addressable RGB rings with eight LEDs each**. Connect **GPIO12 → Ring 1 DI**, then **Ring 1 DO → Ring 2 DI**. The rings animate during startup and show movement as you turn the volume and station encoders. Use the web player's color picker or enter a hex color directly.

<a href="assets/neopixel-settings.png"><img src="assets/neopixel-settings.png" width="350" alt="NeoPixel lighting panel with a color picker and hex color field"></a>

**Arduino dependency.** For a NeoPixel-enabled build, install **Adafruit NeoPixel by Adafruit** in the Arduino IDE's **Library Manager**. The reference build uses **1.15.6**. The documented Arduino CLI build uses the bundled copy in `yoRadio/libraries/Adafruit_NeoPixel`. To build without the rings, set `NEOPIXEL_PIN` to `255` in `yoRadio/myoptions.h`.

## Reference hardware

The included [hardware configuration](yoRadio/myoptions.h) targets an **ESP32-WROVER with PSRAM**, an **SSD1322 OLED** and an **external I²S DAC**. Check the pin definitions against your wiring before flashing.

**Recommended board to buy:** Espressif **ESP32-DevKitC-VE**, with an **ESP32-WROVER-E** and **8 MB physical PSRAM**. Match the complete part number when ordering. If using an expansion carrier, check its socket spacing and pin labels against the development board. [Espressif board specifications](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html) · [DigiKey listing](https://www.digikey.com/en/products/detail/espressif-systems/ESP32-DEVKITC-VE/12091812)

[![yoRadio LE wiring diagram showing the ESP32-WROVER and its peripheral connections](assets/yoradio-le-photo-wiring.png)](assets/yoradio-le-photo-wiring.png)

Open [yoRadio/yoRadio.ino](yoRadio/yoRadio.ino) in Arduino IDE. The [upstream flashing guide](https://github.com/e2002/yoradio/wiki/How-to-flash) covers the standard installation workflow.

## Open-source enclosure design

The yoRadio LE case design is available for builders to adapt and 3D print. The files are in the [LE Case folder](LE%20Case).

| File format | Use |
| --- | --- |
| [Fusion 360 project (`.f3z`)](LE%20Case/STL/YoRadio_LE.f3z) | Open and edit the enclosure assembly in Autodesk Fusion. |
| [Printable parts (`.stl`)](LE%20Case/STL) | Import the case, feet, IR holder, and RGB LED diffuser into your slicer. |
| [Illustrated bill of materials (`.xlsx`)](LE%20Case/STL/YoRadio_LE_BOM.xlsx) | See part images and quantities for one radio, including the enclosure, electronics, and mounting hardware. |

## FLAC streaming setup

> [!IMPORTANT]
> For reliable FLAC and Ogg FLAC playback, build and flash yoRadio LE with a **32 KiB (32768-byte) lwIP TCP receive window**. This gives higher-bitrate streams more room to absorb uneven delivery over Wi-Fi.

1. Install **esp32 by Espressif Systems 3.3.13** in Arduino Boards Manager. This is the version used by the ESP32-WROVER reference build.
2. Prepare a separate ESP32 SDK for that core version. In the [Espressif Arduino library builder](https://documentation.espressif.com/projects/arduino-esp32/en/latest/lib_builder.html), set the following in the ESP32 build configuration and rebuild the static libraries. Use the resulting SDK directory containing the `esp32/` subdirectory, including its rebuilt lwIP library and matching configuration headers. Editing only `sdkconfig.h` or `myoptions.h` leaves the precompiled lwIP library at its original setting.

   ```ini
   CONFIG_LWIP_TCP_WND_DEFAULT=32768
   ```

3. From the repository root, point Arduino CLI at the custom SDK. Replace `C:\path\to\custom-sdk` with its actual path. Run this with the Arduino CLI configuration that sees your installed ESP32 core.

   ```powershell
   arduino-cli compile --clean --fqbn "esp32:esp32:esp32wrover:UploadSpeed=115200,PartitionScheme=min_spiffs" --build-property "compiler.sdk.path=C:\path\to\custom-sdk" --libraries "./yoRadio/libraries" --output-dir "./build" "./yoRadio"
   ```

4. Flash the resulting firmware. Start a FLAC station and open `http://<radio-ip>/diagnostics.txt`. Check for **Compiled TCP receive window: 32768** and verify that the station plays without repeated buffering. The diagnostic reports the build setting, so use the matching rebuilt lwIP library from step 2.

## Credits and license

Based on [yoRadio by e2002 and its contributors](https://github.com/e2002/yoradio). The upstream project is distributed under the [GNU General Public License v3.0](LICENSE).

Thanks to the contributors to the [yoRadio Maestro variant](https://github.com/RSZ-Nld/YoRadio), whose work also contributed to yoRadio LE.
