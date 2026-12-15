# Arduino IDE setup guide for yoRadio LE v1.0.3

Use this guide to compile and install **yoRadio LE v1.0.3** on the reference ESP32-WROVER build. After verifying the sketch, upload the compiled firmware and install the web interface files.

## 1. Install Arduino IDE and the ESP32 board package

### 1.1 Install Arduino IDE

Install **Arduino IDE 2.3.11** for your operating system. This is the IDE version used for the menu names in this guide. [Arduino IDE 2.3.11 download](https://github.com/arduino/arduino-ide/releases/tag/2.3.11)

### 1.2 Add the Espressif Boards Manager URL

Open **Preferences** from **File** on Windows and Linux or from the **Arduino IDE** menu on macOS, where it may appear as **Settings**. Add this URL to **Additional boards manager URLs** and save.

```text
https://espressif.github.io/arduino-esp32/package_esp32_index.json
```

<a href="assets/arduino-setup-guide/step-1-2-board-manager-url.png"><img src="assets/arduino-setup-guide/step-1-2-board-manager-url.png" width="640" alt="Arduino IDE Preferences showing the Espressif URL in Additional boards manager URLs"></a>

### 1.3 Install ESP32 core 3.3.13

Open **Boards Manager** from the left sidebar, search for **esp32**, and select **esp32 by Espressif Systems**. Use the version selector to install **3.3.13**. The IDE version and the ESP32 board package version are separate. [Espressif Arduino IDE installation instructions](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)

<a href="assets/arduino-setup-guide/step-1-3-esp32-core-installed.png"><img src="assets/arduino-setup-guide/step-1-3-esp32-core-installed.png" width="315" alt="Boards Manager showing esp32 by Espressif Systems version 3.3.13 installed"></a>

## 2. Download v1.0.3 and install its libraries

### 2.1 Download the v1.0.3 source

Download **Source code (zip)** from the [yoRadio LE v1.0.3 release](https://github.com/LorinczElectronics/yoradio-LE/releases/tag/le-v1.0.3) and extract it. Keep the inner `yoRadio` directory intact, with `yoRadio.ino`, `myoptions.h`, `src`, and `libraries` inside it.

### 2.2 Find your Arduino sketchbook

In Arduino IDE, open **Preferences** and note the **Sketchbook location**. Open that location in your file manager and create a `libraries` folder there if needed.

<a href="assets/arduino-setup-guide/step-2-2-sketchbook-location.png"><img src="assets/arduino-setup-guide/step-2-2-sketchbook-location.png" width="640" alt="Arduino IDE Preferences with the Sketchbook location field selected"></a>

### 2.3 Install the bundled libraries

Copy the following six individual folders from the extracted `yoRadio/libraries` into the sketchbook's `libraries` folder. This uses the versions shipped with v1.0.3. If you already have another copy of one of these libraries in the sketchbook, move it outside the sketchbook's `libraries` folder before copying the release version.

| Library | Version in v1.0.3 | Folder to copy |
| --- | --- | --- |
| Adafruit BusIO | 1.17.4 | `Adafruit_BusIO` |
| Adafruit GFX Library | 2.0.0 | `Adafruit_GFX_Library` |
| Adafruit NeoPixel | 1.15.6 | `Adafruit_NeoPixel` |
| LEEspressifAac | 2.7.0 | `LEEspressifAac` |
| RTClib | 2.1.4 | `RTClib` |
| arduinoFFT | 2.0.4 | `arduinoFFT` |

The ESP32 board package supplies the Wi-Fi and filesystem libraries. The Library Manager screenshot below show the expected versions of the libraries available there. Arduino IDE 2 Library Manager lists libraries from its catalog, even with the **Installed** filter selected. LEEspressifAac is distributed with the release source ZIP, so its absence from that list is expected.

The project’s `yoRadio/libraries` folder contains the six bundled libraries shown below.

<a href="assets/arduino-setup-guide/step-2-3-project-library-folders.png"><img src="assets/arduino-setup-guide/step-2-3-project-library-folders.png" width="580" alt="The project libraries folder showing Adafruit BusIO, Adafruit GFX, Adafruit NeoPixel, arduinoFFT, LEEspressifAac, and RTClib"></a>

#### 2.3.1 LEEspressifAac 2.7.0

LEEspressifAac is the AAC decoder library shipped with yoRadio LE v1.0.3. It is derived from Espressif's `esp_audio_codec` 2.7.0 and lets the firmware decode **AAC-LC, HE-AAC and HE-AAC v2** radio streams on the original ESP32. The release includes the decoder as a precompiled `.a` archive. Arduino compiles the sketch with the supplied headers and links the archive into the firmware. [Library notes for v1.0.3](https://github.com/LorinczElectronics/yoradio-LE/tree/le-v1.0.3/yoRadio/libraries/LEEspressifAac)

1. In the extracted v1.0.3 source, open `yoRadio/libraries` and copy the entire `LEEspressifAac` folder.
2. Paste it into the `libraries` folder under the **Sketchbook location** from step 2.2. Check that the copied files include the following paths.

   ```text
   <sketchbook>/libraries/LEEspressifAac/
   ├── library.properties
   └── src/
       ├── esp_aac_dec.h
       └── esp32/
           └── libLEEspressifAac.a
   ```

3. If Arduino IDE was open when you copied the folder, close and reopen it. Use **ESP32 Wrover Module** for this build. The archive is built for the original ESP32 used by the WROVER module.

During **Verify**, `Library LEEspressifAac has been declared precompiled` and `Using precompiled library .../LEEspressifAac/src/esp32` are normal status messages. The path shows which copy Arduino selected. If you see `esp_aac_dec.h: No such file or directory`, check the sketchbook path and confirm that `library.properties` is directly inside `LEEspressifAac`. If the linker reports missing AAC symbols, check that `libLEEspressifAac.a` is in `src/esp32`, that **ESP32 Wrover Module** is selected, and that Arduino chose the copy from v1.0.3.

#### 2.3.2 Installed libraries in Library Manager

<a href="assets/arduino-setup-guide/step-2-3-installed-libraries.png"><img src="assets/arduino-setup-guide/step-2-3-installed-libraries.png" width="520" alt="Arduino Library Manager with the Installed filter showing Adafruit BusIO, Adafruit GFX Library, Adafruit NeoPixel, RTClib, and arduinoFFT"></a>

## 3. Set up the 32 KiB TCP receive window

The reference build uses a **32 KiB (32,768-byte) lwIP TCP receive window** for reliable FLAC and Ogg FLAC streaming. lwIP is part of the ESP32 SDK. A stock 3.3.13 installation can be used to check compilation while you prepare the custom SDK. To build with the larger window, complete the steps below before pressing **Verify**.

### 3.1 Get the prebuilt 32 KiB SDK

The prebuilt SDK contains the ESP32 libraries and matching headers for **Arduino-ESP32 3.3.13** on the original ESP32. Its lwIP library was compiled with a **32,768-byte TCP receive window**. Once you have the matching archive, extract it and point Arduino IDE to it in steps 3.2–3.4.

Download the separate **48.5 MB SDK ZIP** from the v1.0.3 release. It contains the same SDK used for the Windows reference compile. [Download the prebuilt 32 KiB TCP SDK](https://github.com/LorinczElectronics/yoradio-LE/releases/download/le-v1.0.3/yoRadio-LE-v1.0.3-esp32-3.3.13-tcp32k-sdk.zip)

### 3.2 Locate the extracted SDK

Extract the ZIP to a folder you can keep. Use the extracted `sdk` directory, which directly contains `flags/`, `include/`, `lib/`, `bin/`, and `sdkconfig`. Check that it contains the rebuilt `lib/liblwip.a`.

### 3.3 Find the ESP32 board package folder

Close Arduino IDE. Locate the installed **3.3.13** board package folder containing `platform.txt`.

| OS | Default board package folder |
| --- | --- |
| Windows | `%LOCALAPPDATA%/Arduino15/packages/esp32/hardware/esp32/3.3.13` |
| macOS | `~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.13` |
| Linux | `~/.arduino15/packages/esp32/hardware/esp32/3.3.13` |

### 3.4 Point Arduino IDE at the SDK

1. In the folder from step 3.3, open or create `platform.local.txt` next to `platform.txt`.
2. Paste the line below. It works as written on Windows if you extracted the ZIP into `C:\yoRadio-LE`. If you extracted it elsewhere, replace the path with the full path to the extracted `sdk` folder. If the file already has a `compiler.sdk.path` line, update that line.

   ```properties
   compiler.sdk.path=C:\yoRadio-LE\sdk
   ```

   On macOS or Linux, use the same setting with your full path, for example `compiler.sdk.path=/Users/yourname/yoRadio-LE/sdk`.
3. Save the file and reopen Arduino IDE. This setting applies to the installed ESP32 3.3.13 board package. To return to the stock SDK later, remove the override line and restart the IDE. [Arduino platform overrides](https://docs.arduino.cc/arduino-cli/platform-specification/#platformlocaltxt)

## 4. Open yoRadio and set the ESP32 memory configuration

### 4.1 Open the sketch

In Arduino IDE, open the extracted **`yoRadio/yoRadio.ino`**. The supplied `myoptions.h` is configured for the reference **SSD1322 OLED**, **external I²S DAC**, and **NeoPixel encoder rings**. If your build omits the rings, set `NEOPIXEL_PIN` to `255` in `myoptions.h`. Check the pin definitions against your hardware before any later upload.

<a href="assets/arduino-setup-guide/step-4-1-board-and-port.png"><img src="assets/arduino-setup-guide/step-4-1-board-and-port.png" width="600" alt="Arduino IDE board and port dialog with ESP32 Wrover Module selected and no ports discovered"></a>

<a href="assets/arduino-setup-guide/step-4-1-board-toolbar.png"><img src="assets/arduino-setup-guide/step-4-1-board-toolbar.png" width="450" alt="Arduino IDE toolbar with ESP32 Wrover Module selected and the Verify checkmark on the left"></a>

The dialog shows which board to select in step 4.2. The toolbar shows the selection after you confirm it. You can run **Verify** with just the board selected.

### 4.2 Select ESP32 Wrover Module

Select **Tools → Board → esp32 → ESP32 Wrover Module**.

### 4.3 Set the flash and partition options

Apply the following settings in **Tools**. Leave the other menu settings at their defaults for this board.

| Setting | Reference example |
| --- | --- |
| Board | **ESP32 Wrover Module** |
| Flash | **4 MB** layout supplied by the board definition |
| PSRAM | Enabled by the **ESP32 Wrover Module** board definition. The reference hardware calls for at least **4 MB physical PSRAM**. |
| Partition Scheme | **Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)** |
| Upload Speed | **115200** for a later upload |

The reference hardware example is an **ESP32-DevKitC-VE** with **4 MB flash** and **8 MB physical PSRAM**. The selected scheme reserves **two 1,966,080-byte application slots** for firmware and OTA updates, plus **128 KiB for SPIFFS**. The flash partition scheme determines how much room the compiled firmware has. PSRAM is separate working memory used by yoRadio during playback.

>
<a href="assets/arduino-setup-guide/step-4-3-esp32-tools-settings.png"><img src="assets/arduino-setup-guide/step-4-3-esp32-tools-settings.png" width="625" alt="Arduino IDE Tools menu with ESP32 Wrover Module, 80 MHz flash frequency, QIO flash mode, Minimal SPIFFS, and upload speed 115200 selected"></a>

## 5. Press Verify

### 5.1 Enable verbose compilation output

To see which SDK is used, open **Preferences** and enable **verbose output during compilation**.
<a href="assets/arduino-setup-guide/step-5-2-verbose-compile-highlight.png"><img src="assets/arduino-setup-guide/step-5-2-verbose-compile-highlight.png" width="640" alt="Arduino IDE Preferences with Show verbose output during compile outlined in orange"></a>

### 5.2 Run Verify

Click the **Verify** checkmark at the top left, or choose **Sketch → Verify/Compile**. No USB connection or serial port selection is needed to compile.
The orange outline shows the **compile** checkbox to enable in step 5.1.

### 5.3 Check the compilation result

Wait for **Done compiling** and the flash and RAM usage summary. With the partition scheme above, the sketch-size summary should show a maximum of **1,966,080 bytes**. If you configured the custom SDK, check that the verbose compiler or linker output contains the custom path from step 3.4.
A reference Windows build of the v1.0.3 tag with the 32 KiB SDK used **1,895,347 bytes of flash (96%)** and **76,808 bytes of global-variable RAM (23%)**. Your totals can vary with hardware options.

## 6. Upload the firmware and web interface

### 6.1 Upload the firmware

Choose the method that fits your unit. Both methods install the compiled firmware built from `yoRadio.ino`.

- **USB for a first installation or an upgrade.** Connect the ESP32-WROVER to your computer with a USB data cable. With `yoRadio.ino` open, select its serial port under **Tools → Port**. Keep the board and partition settings from section 4, then click **Upload**. Arduino IDE compiles and flashes the firmware.
- **Web update for a working installation.** Use this method when the existing web interface is reachable, offers firmware updates, and already uses the matching OTA partition layout from step 4.3. In Arduino IDE, choose **Sketch → Export Compiled Binary** and locate `yoRadio.ino.bin` in the export output. Open the radio’s firmware update page, select **Firmware**, click **Choose File** to pick `yoRadio.ino.bin`, and click **Update**. Wait for the radio to reboot. Use USB when you need to change the partition layout.

<a href="assets/arduino-setup-guide/step-6-1-web-firmware-update.png"><img src="assets/arduino-setup-guide/step-6-1-web-firmware-update.png" width="490" alt="yoRadio LE web updater with Firmware selected, yoRadio.ino.bin chosen, and the Update button visible"></a>

### 6.2 Upload the v1.0.3 web interface files

1. Open the radio’s **WEB Board Uploader** in your browser. On a fresh installation, join **yoRadioAP** with the default password `12345987` and open **http://192.168.4.1/**. If the radio is already on your Wi-Fi, open its current IP address and use **WEB Board Uploader** from the web interface.
2. In the **www** field, select **all the individual files** inside the v1.0.3 source folder `yoRadio/data/www/`. Keep their original names and extensions, including `.gz`. Click **Upload Files**.

   <a href="assets/arduino-setup-guide/step-6-2-web-board-uploader.png"><img src="assets/arduino-setup-guide/step-6-2-web-board-uploader.png" width="460" alt="yoRadio WEB Board Uploader showing the www Choose Files field and the Upload Files button"></a>

3. After the upload, let the radio finish restarting or restart it if the uploader asks you to. For a fresh setup, reconnect to **yoRadioAP** if needed, reopen **http://192.168.4.1/**, and save your home Wi-Fi details. Once the radio is on your network, open the IP address shown on its display and check that the web player loads.
