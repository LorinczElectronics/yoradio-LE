yoRadio – Enhanced Audio Edition
Adjustable audio gain · 9-band equalizer · Extended audio format support

An independently maintained ESP32 internet radio firmware derived from yoRadio v0.9.720, originally developed by e2002.

This version focuses on enhanced audio processing, greater control over sound reproduction and broader audio format compatibility, while retaining the core functionality of yoRadio.
<!-- Replace the working project title if needed. Add a photo or screenshot here when available:
![yoRadio in operation](images/yoradio.jpg)
-->What's new?
Adjustable audio gain
Adjust the audio signal level to better match the connected audio equipment and compensate for differences in source levels. Use gain conservatively, particularly when boosting equalizer bands, to avoid digital clipping.
<!-- Maintainer: specify the gain range in dB, where the setting is accessed, and whether it is global or station-specific. -->9-band equalizer
Fine-tune the sound using nine individually adjustable frequency bands, providing more control over bass, midrange and treble than a conventional tone control.
<!-- Maintainer: add the nine center frequencies, adjustment range in dB, and a screenshot of the equalizer. Specify where it is accessed and any hardware restrictions. -->Extended audio format support
Additional audio format support extends playback compatibility beyond the original firmware, allowing users to access a wider selection of audio sources.
<!-- Maintainer: list the exact newly supported codecs, containers or streaming formats; distinguish these from formats already supported by upstream yoRadio. Include known limitations if applicable. --><!-- Additional improvements: add the 16-band spectrum analyzer, display/UI changes and hardware enhancements here if included in this release. -->Getting started
This firmware is based on yoRadio v0.9.720. The original documentation remains the reference for standard hardware connections, configuration, controls and operation. This README focuses on the differences specific to this version.
1. Download the firmware
Download the source code using Code → Download ZIP, or use a published release from this repository if available. Extract the archive and open yoRadio.ino in Arduino IDE.
2. Prepare the development environment
Install the ESP32 board package and the libraries required by your hardware configuration. Refer to the original yoRadio dependencies for the standard requirements.

Use the ESP32 core version, board settings and library versions tested with this firmware. Do not assume that all versions recommended for the original yoRadio are compatible with this modified build.
<!-- Maintainer: insert tested ESP32 core version, Arduino IDE version, required additional libraries, supported ESP32 variants, flash size, partition scheme and PSRAM requirements. If using PlatformIO, add its build instructions. -->3. Configure your hardware
Configure myoptions.h next to yoRadio.ino to match your display, audio output, GPIO assignments and controls. Start with the configuration supplied in this repository, if available.

The original configuration generator is useful for standard hardware settings. Custom options introduced by this firmware may not be included in the generator.
4. Compile and upload
1. Select the correct ESP32 board and serial port.
2. Back up your existing playlist and configuration if upgrading an existing radio.
3. Upload the matching filesystem data, where required by this firmware.
4. Compile and upload the firmware to the ESP32.
5. Restart the radio.
For the standard flashing procedure, see the original yoRadio flashing guide.
Use the firmware and filesystem data from the same release. Do not mix the original yoRadio web interface with the modified firmware.

<!-- Maintainer: verify the exact filesystem type, uploader and upload order. Add any build-specific steps here. -->5. Connect and configure
For standard Wi-Fi provisioning, station setup and radio controls, follow the original yoRadio documentation.

Start with a moderate audio gain and a flat equalizer setting. Adjust the gain and individual frequency bands to suit your audio system. If audible distortion occurs, reduce gain or equalizer boost.
<!-- Maintainer: add the exact menu or web interface location for the gain and 9-band equalizer controls. -->Updating
Back up your playlist, Wi-Fi settings and hardware configuration before installing a new version. Use the source code and filesystem data provided with this firmware, and review release notes for changes to settings or dependencies.
Support and documentation
For problems specific to this modified firmware, open an issue in this repository. Include your firmware version, ESP32 model, hardware configuration, ESP32 core version and relevant error messages. Remove private credentials before sharing configuration files.

For standard yoRadio features, refer to:
- Original yoRadio project and documentation
- Official yoRadio Wiki
- Hardware configuration generator
- Firmware flashing guide
- Standard controls
Credits and license
This project is derived from yoRadio v0.9.720 and is independently maintained. Many thanks to e2002 and all contributors to the original yoRadio project.

The modified firmware is distributed under the GNU General Public License v3.0 (GPL-3.0), in accordance with the original project. See the LICENSE file for the applicable terms. Original copyright notices and third-party licenses must be retained.
