<div align="center">
  <img src="assets/banner.png" width="100%" alt="yoRadio LE · Internet radio for ESP32 · SSD1322 OLED and I²S audio">
</div>

# yoRadio LE

**An ESP32 internet radio fork with a grayscale OLED interface, live audio meters, and a teal web player.** Based on [e2002/yoradio](https://github.com/e2002/yoradio).

**Firmware version 1.0.0** · Based on upstream yoRadio v0.9.720.

## What’s inside

| | Feature | What you get |
|:--:|:--|:--|
| ◉ | **Now playing** | A 256 × 64 SSD1322 OLED layout with station and track information, plus live stream details when available. |
| ▥ | **Audio visualization** | Switch between segmented stereo VU meters and an FFT spectrum display. |
| ≋ | **Sound controls** | A new 9 band graphic equalizer for I²S playback. |
| ▶ | **Streaming** | MP3, AAC, AAC+, AAC Stereo. FLAC, Ogg FLAC, Opus and HLS. FLAC streaming requires the [32 KiB TCP receive window](#flac-streaming-setup). |
| ◈ | **Web player** | A teal browser interface for station selection, playback and volume, with stream diagnostics. |
| ✦ | **Physical controls** | Rotary encoders and optional NeoPixel lighting, with the color adjustable from the web interface. |

## Reference hardware

The included [hardware configuration](yoRadio/myoptions.h) targets an **ESP32-WROVER with PSRAM**, an **SSD1322 OLED** and an **external I²S DAC**. Check the pin definitions against your wiring before flashing.

**Recommended board to buy:** Espressif **ESP32-DevKitC-VE**, with an **ESP32-WROVER-E**, **8 MB flash**, and **8 MB physical PSRAM**. Match the complete part number when ordering. If using an expansion carrier, check its socket spacing and pin labels against the development board. [Espressif board specifications](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html) · [DigiKey listing](https://www.digikey.com/en/products/detail/espressif-systems/ESP32-DEVKITC-VE/12091812)

**Buying a third-party USB-C board?** Ask the seller for the full ESP32-WROVER module part number and confirm the flash and PSRAM capacities separately. The [example eBay listing](https://www.ebay.com/itm/376297823050?var=644976163984) identifies the board as ESP32-WROVER but leaves its memory capacities unspecified.

The classic ESP32 maps up to **4 MiB** of PSRAM into its normal address space. The radio's **Free PSRAM** diagnostic reports what is currently free in that mapped heap, so a reading near 4 MiB is expected on an 8 MiB board. If the serial boot log reports **64 Mbit PSRAM**, the module has **8 MiB** installed. [Espressif PSRAM FAQ](https://docs.espressif.com/projects/esp-faq/en/latest/software-framework/storage/psram.html)

[![yoRadio LE wiring diagram showing the ESP32-WROVER and its peripheral connections](assets/yoradio-le-photo-wiring.png)](assets/yoradio-le-photo-wiring.png)

Open [yoRadio/yoRadio.ino](yoRadio/yoRadio.ino) in Arduino IDE. The [upstream flashing guide](https://github.com/e2002/yoradio/wiki/How-to-flash) covers the standard installation workflow.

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
