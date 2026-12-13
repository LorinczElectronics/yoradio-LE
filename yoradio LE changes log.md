# yoradio LE changes log

Firmware development record for the ESP32-WROVER yoRadio LE build. It brings together the running port log, individual implementation notes, and patch records from the recent development work. Original notes retain the validation and limitations reported when they were written. Local workspace paths and device addresses appear as placeholders. Names of local notes and patches are retained for provenance.

## Current firmware and build

- **Firmware identity.** The active `yoradio_LE_v01/yoRadio` source identifies itself as **1.0.0**, based on upstream yoRadio v0.9.720.
- **AAC.** The Espressif AAC integration supports SBR and Parametric Stereo. The decoder follows the output sample rate when SBR becomes active. Earlier AAC+ experiments are part of the development record.
- **FLAC.** Native FLAC streaming and SD playback, and Ogg FLAC streaming, support decoding through **48 kHz**, including 24-bit audio. Earlier work on higher sample rates is historical. The 32 KiB TCP receive window is an SDK build setting.
- **Other streaming.** Ogg Opus handles mono and stereo mapping-family-0 streams. HLS handles supported AAC packaging including ADTS, MPEG-TS, and AAC-LC fragmented MP4. Ogg Vorbis decoding is disabled in the active source despite earlier investigation.
- **Audio and display.** The active graphic EQ has **nine bands**. Earlier six-, seven-, and twelve-band work appears in the patch history. The SSD1322 interface includes segmented stereo VU meters, a 16-band FFT display, and a codec/bitrate badge.
- **Hardware and memory.** The reference build uses an ESP32-WROVER with PSRAM, an external I²S DAC, and a grayscale SSD1322. The two eight-pixel NeoPixel rings share GPIO12 and use the Adafruit NeoPixel library. PSRAM is used by audio buffers and decoder workspaces.
- **Recurring fixes.** The notes cover audio-ring underrun arithmetic, FLAC sync and packet handling, stream recovery, TLS and PSRAM pressure, I²S batching and DMA buffering, WebSocket cleanup, volume responsiveness, encoder/menu routing, and stale display badge redraws.

## Running port log

Original local record. `MAESTRO_LAYOUT_PORT.md`

### Maestro static layout port

The SSD1322 custom layout restores Maestro station/title placement, right-aligned Robo14 clock and date, bitrate/codec badge, grayscale palette and volume text. The upstream clock lifecycle is retained. The LE splash, stereo RMS VU and FFT spectrum are now ported.

Maestro font assets are included under yoRadio/fonts and yoRadio/src/displays/fonts. Shared upstream font definitions are preserved. The local Adafruit GFX library uses yoRadio/fonts/glcdfont.c for yoRadio icons and Cyrillic character mapping, as required by the upstream README. Reinstalling the library may overwrite this table.

No persisted-settings layout, encoder or web-interface changes were made. A 512-byte PCM tap observes successfully written post-EQ audio for the VU, using 50 ms RMS windows, headroom reference compensation, meter-only balance attenuation, a 216-pixel -60..0 dBFS scale and timed peaks. Playback EQ/balance/volume algorithms are retained from upstream; at extreme balance the meter copy may differ from upstream playback attenuation. VU drawing is limited to about 30 FPS. Footer volume/IP text is hidden to avoid overlap. Enable VU Meter in the existing web settings. The LE splash uses the existing grayscale bitmap and animated LorinczElectronics text. Compilation and device testing are performed by the owner. Verify station/title scrolling, accented text/icons, clock/date, bitrate badge, volume/station screens and screensaver. Unsupported Unicode may still need a separate conversion change once example text is available.


#### FFT port

Restored the Maestro 2048-sample / 16-band FFT with the original -48..0 dBFS mapping, frame-based peaks, solid/segmented bars and Core 0 worker. Input is copied through the existing small post-EQ meter tap and mixed to mono; the receiver drops obsolete queued FFT frames instead of blocking audio. Allocations occur during setup, with PSRAM preferred for the larger arrays. If worker creation fails, visualization falls back to VU.

The `le-visualizer` Preferences namespace stores spectrum selection, segmented bars and FFT peaks separately from the upstream EEPROM structure. Main configuration version/layout is unchanged. The existing VU switch is the master visualization enable. FFT defaults on, segmented bars and FFT peaks default on; stereo VU is selected by turning FFT spectrum off. VU peak timing remains independent of the FFT peaks switch.

Build/upload the firmware, then upload yoRadio/data/www/options.html.gz through /webboard and hard-refresh the settings page. Other web assets are unchanged. No settings reset is needed. Compilation and all device testing are left to the owner, including VU/FFT switching, stopped playback, station/rate changes, web interaction, preference persistence and sustained playback. No build or device-test success is claimed.


#### Roman LE font

The web UI uses Roman LE font in regular (400) and bold (700) weights, including inputs and IR controls. Local WOFF files were derived from the original source TTFs using fontTools, retaining supported Latin/Central European/Cyrillic characters and common punctuation, currency and arrows. Originals are unchanged. Heavy is not shipped to save SPIFFS space. Upload the regular and bold font files, style.css.gz and ir.css.gz via /webboard, then hard-refresh. No firmware rebuild is required. All local www assets total approximately 148 KB, before filesystem overhead and user data; actual device free space depends on existing files.


#### Maestro volume dialog

SSD1322 volume mode restores the Maestro speaker artwork, decorative frame, stepped side bars, Robo14 digits and IP footer. Displayed volume is rounded to 0..100; internal 0..254 volume and audio gain are unchanged. Number redraws clear only the center region to preserve decoration. Other number dialogs keep upstream rendering. Encoder routing is unchanged. Firmware rebuild/upload only; no web upload or reset required. Compilation and device testing remain with the owner.


#### Roman-only webfont storage recovery

The web UI now loads only the Roman LE font; headings/buttons use browser-synthesized bold. The reduced Roman WOFF retains Latin/Central European letters (including Romanian and Hungarian) and common punctuation. Unsupported scripts fall back to system fonts. The obsolete legacy bold font file is removed from the local web package. On boot after SPIFFS mounts, firmware removes only the legacy bold font file in /www if present, logging success/failure; playlist, Wi-Fi, settings and other web files are untouched by this cleanup. Firmware rebuild/upload is needed to perform this device-side cleanup. Then upload the reduced regular font file and style.css.gz, plus current options.html.gz/script.js.gz/player.html.gz as needed. Compilation/device testing remain with the owner.


#### Dedicated encoder roles

With both encoders configured, encoder 1 always adjusts 0..254 volume and opens VOL, including from the station list. Encoder 2 opens STATIONS from any menu and moves the highlighted station, wrapping at playlist ends; it does not bypass the list when one-click switching is enabled. Page transition requests use a nonblocking queue helper and a timed state instead of the upstream waiting loop. Station movement follows the Maestro one-item-per-observed-direction behavior. Existing short-click station confirmation is retained. Encoder 1 short click closes VOL without toggling playback; its long press toggles VOL. Encoder 2 long press toggles STATIONS; short click from VOL/NUMBERS returns to playback and toggles playback as in Maestro. Single-encoder builds retain upstream handling. Compilation and device testing remain with the owner.


#### Maestro EQ and balance port

Ported the current Maestro ±6 dB tone setters/coefficient code and six saturating filter output conversions. Fixed input headroom remains half scale (6.02 dB). Balance now attenuates channels before the shared metering tap and master volume; Gain only applies master volume, avoiding duplicate balance. Extreme balance mutes the selected channel at any volume. The existing VU/FFT tap receives the shared processed samples without applying balance again. Web EQ bounds are ±6, saved gains are clamped on save/playback/reporting, balance remains ±16. No stored-structure change or reset. Rebuild/upload firmware and upload player.html.gz. Compilation and device testing remain with the owner.


#### Fast volume control correction

Dedicated encoders now use an atomic relative-motion read/reset with wide non-circular bounds, avoiding the 254-to-0 counter jump. Volume requests clamp to 0..254 and coalesce into an atomic latest target rather than filling the player queue. Encoder deltas accumulate against the requested target. Redundant VOL page requests are avoided. Display volume updates coalesce with a 40 ms draw interval, and web volume notifications retry without queue waits. This removes the prior 200/300 ms display/web queue waits from the volume-change path. Other playback commands retain their existing queues. No firmware compilation or device test is claimed; owner verifies rapid turns, endpoint clamping, playback continuity and web synchronization.


#### Web navigation stability fix

Web queue sends are nonblocking, with capacity 32 and a checked allocation failure instead of an infinite wait. GETINDEX expansion can no longer wait on its own full notification queue. During overload, notifications are best effort; refresh requests state again. File responses own independent handles, replacing the shared path/chunk callback and removing display lock/unlock coupling during Wi-Fi/playlist reads. Frame parsing uses owned 130-byte storage and local 65-byte command/value buffers, rejects embedded NULs and oversize frames, and checks each parsed field length. It no longer writes a terminator into TCP-owned receive memory. Status processing uses local bounded output buffers, and page-load-triggered Serial/Telnet dumps were removed. The audio decoder, DSP, encoder routing and stored-settings structure are unchanged by this patch.

Firmware rebuild/upload only; no web file upload or reset required. Source inspection completed; compilation and hardware testing are left to the owner. Verify repeated Settings/main page switches during playback, rapid volume updates, and overlapping browser tabs. If a restart remains, capture the serial reset reason and panic/backtrace; these changes do not establish which fault caused earlier resets.


#### Remove redundant legacy VU work

The I2S per-sample legacy _computeVUlevel call is excluded for SSD1322. Other display backends retain it. Custom RMS VU/FFT processing still follows visualization enable and selection, without checking the current display page, so it continues behind menus/screensavers as requested. Firmware rebuild/upload only. Compilation and device testing remain with the owner.


#### FFT peaks disabled processing

The FFT Peaks setting now gates peak observation in the worker and peak decay/snapshot/height work in the renderer. Both toggle directions reset the 16 peak states under the shared spectrum lock. FFT frames captured before the transition cannot repopulate the cleared state. Saved preference is applied before the worker starts. FFT magnitudes/bars, RMS VU peaks and processing behind menus are unchanged. Firmware rebuild/upload only; no web update or reset. Compilation and device testing remain with the owner.


#### Saved restart diagnostics

Diagnostics captures esp_reset_reason at startup, records a boot counter/current boot and last abnormal reset in the separate le-restarts NVS namespace, and preserves the previous boot/build record. Recording runs before radio setup/playback; writes occur at boot only. Current uptime/free/minimum heap and free PSRAM are reported on demand. No credentials or station lists are included.

The current ESP32 3.3.12 SDK enables flash ELF core dumps; startup reads the retained dump summary, panic reason when available, crash task, PC, backtrace and crashing ELF SHA. The dump is not erased and may predate the current reset/build; the report explicitly identifies it as retained. Brownouts/power failures may leave no dump, and this is not full serial-log capture.

Read-only /diagnostics (HTML) and /diagnostics.txt (plain text) use the configured HTTP authentication if enabled and no-store caching. The Tools section links to diagnostics after uploading options.html.gz. Firmware rebuild/upload is required; direct /diagnostics works without a web asset update. No settings reset, flash erase or watchdog timeout changes. Owner performs compilation/device testing. After the next suspected restart, save diagnostics.txt and retain the matching ELF build for address decoding.


#### RTC diagnostics

/diagnostics and /diagnostics.txt include configured RTC model/pins, detection at startup, direct 0x68 register read success, raw clock bytes, DS1307 clock-halt / DS3231 oscillator-stop flag, decoded calendar validation and direct RTC time. Radio display time and ESP local system-clock time are shown alongside it. Refreshing shows whether seconds advance. Diagnostics do not change clock time, oscillator state or I2C pin setup. A recursive bus mutex serializes diagnostics with existing RTC get/set/running calls, with bounded 30 ms acquisition waits. An enabled oscillator does not verify backup battery health; power-retention testing remains separate. Firmware rebuild/upload only, no web update/reset. Compilation and device testing remain with the owner.


#### Remaining runtime ports

SSD1322 framebuffer transfers now share the Maestro 40 ms limiter (forced refresh supported), with a 5 ms task yield retained between checks. A Core 0 task samples configured OneButton inputs every 5 ms and queues click/hold events; actions execute one per main-loop pass, with main-loop sampling fallback if allocation/task creation fails. Legacy PR_VUTONUS timer requests are excluded for SSD1322-only builds.

AutoSleep checks stopped playback in the main loop, waits 180 seconds, shows SLEEPING for 500 ms, then enters deep sleep. Playback/update/SD-change states reset the countdown. Wake is active-low ENC2_BTNB (GPIO32 in myoptions), configured only when supported; the button must be released before sleep to avoid immediate wake. This adapts the old timer plugin without doing graphics/deep-sleep work from a timer callback. No new sleep .ino hooks are installed. MP3/AAC/WAV frame sizes, audio buffers, EQ and stored settings are unchanged by this port. Firmware rebuild/upload only; owner compiles and tests button events under streaming load, OLED transitions, 3-minute stopped sleep and GPIO32 wake.


#### Web refresh file-open admission control

The matched 0bade87492d4 crash decodes through AsyncStaticWebHandler::_fileExists -> fopen -> __sfp -> newlib recursive-lock initialization -> abort on mutex allocation failure. Static file admission now occurs in canHandle before _getFile/fopen; checking at response dispatch would be too late. A shared atomic limit of two outstanding web file responses also covers playlist/Wi-Fi downloads. New file responses require at least 20,000 bytes free internal 8-bit heap and an 8,192-byte largest block. Rejected requests receive HTTP 503 with no-store and Retry-After; browsers may require a manual retry for an asset. Each acquired slot is released after request response/file cleanup on destruction, including disconnects and errors; unsuccessful static lookup releases immediately.

Diagnostics adds explicit internal 8-bit free heap, largest internal block, active web file responses and a rejected-request counter. This is admission control, not a guarantee against allocations elsewhere exhausting memory between checks. Audio buffers/decoding, EQ, watchdog timeouts and PSRAM settings are unchanged. Firmware rebuild/upload only; no web file changes. Owner compiles and repeats the 320 kbps MP3 plus Ctrl+F5 trigger, then checks diagnostics/counters; preserve the new ELF/BIN together for any further crash. No runtime validation is claimed.


#### PSRAM web asset cache / guard responsiveness

Device diagnostics after the first guard showed 11,120 bytes free internal 8-bit heap and a 4,084-byte largest block during playback; the 20 KB/8 KB file-open reserve therefore rejected normal requests. Instead of relaxing fopen protection, startup now loads the known web assets (including Roman WOFF) sequentially into PSRAM before stream playback. A handler serves the persistent cache bytes directly without SPIFFS/fopen/newlib FILE locks on refresh. Cached responses retain a smaller 4 KB total / 1 KB largest internal-block bookkeeping reserve; uncached file responses retain the original guard. Cache allocation/handler failures fall back to protected static file serving. Diagnostics reports the number of cached assets (normally 12).

Successful uploads invalidate the affected cached asset without freeing its bytes while a response might reference them. Reboot after web uploads to load new cache contents; uncached serving remains protected until then. No extra web-file upload is required to install this firmware change. Guard slots/file references are now released as soon as the response finishes, with destructor cleanup retained for disconnects. Audio, EQ, FFT, timeouts and filesystem layout are unchanged. Owner compiles/uploads, preserves ELF/BIN and repeats 320 kbps MP3 plus Ctrl+F5; no runtime validation is claimed.


#### FFT band-magnitude optimization

The 2048-point complex transform no longer runs a magnitude pass across all 1025 nonnegative-frequency bins. Each cached band scans squared complex magnitudes, then converts its strongest bin using the same bundled arduinoFFT scalar-magnitude approximation. At most 16 magnitude conversions are performed per frame; empty/zero bands skip conversion. Window, DC removal, frequency bins, -48..0 dBFS normalization, frame timing, peaks, draw rate, Core 0 assignment and audio sample transport are unchanged. Work buffers still hold complex FFT output after the transform; no other consumer reads them as magnitudes. This reduces post-transform work; it does not claim an overall runtime percentage or bit-for-bit equivalence at floating-point ties. The same approximation is retained to minimize numerical differences.

Backup: <local-workspace>/fft-band-magnitude/widgets-before.cpp. Owner compiles and tests the build, including 44.1/48 kHz streams, mode/peak toggles and web refresh during 320 kbps playback. Firmware rebuild/upload only; no web update or reset.


#### Direct FFT input mixing

The PCM receiver now accepts interleaved samples plus channel count. Stereo-to-mono averaging writes directly into the reserved FFT input slot, removing the temporary 128-sample mono stack buffer and subsequent memcpy. Mono input retains a direct memcpy. Counts are converted from scalar samples to complete channel frames; odd stereo tails remain ignored as before. Signed 32-bit averaging and /2 rounding are unchanged. Existing slot ownership, drop policy, 2048-frame assembly, capture timestamps, sample-rate resets, notification path, Core 0 FFT worker, level mapping and peak handling are retained. The stereo metering tap and RMS VU path are unchanged. Source backup is under <local-workspace>/fft-direct-input. Firmware rebuild/upload only; compilation and device tests remain with the owner.

#### FFT allocation lifecycle and WebSocket housekeeping

FFT control-object allocation now happens once during beginSpectrumWorker(), before audio playback. Setup failure deletes the object and frees all FFT arrays. The worker no longer allocates/deletes on its first frame or a sample-rate change. Its _sampleRate still updates per frame and invalidates the existing frequency-band cache normally. Current FFT calls use compute/window/magnitude only, none of which uses ArduinoFFT's stored sampling frequency; frequency mapping remains external. FFT size, window coefficients, normalization, peaks, Core 0 task, all audio/FFT buffer sizes and allocation placement are unchanged.

NetServer::loop checks WebSocket client-limit housekeeping at most every 250 ms using unsigned rollover-safe elapsed time. The bundled cleanupClients() enforces the maximum client count; asynchronous disconnect handling and queued message processing remain unchanged. No delay or throttle was added to controls or messages.

Source diff and FFT lifecycle checks completed; no compilation or device testing, per owner preference. Firmware rebuild/upload required; no web-file upload. Backups: <local-workspace>/allocation-websocket-cleanup. These are bounded overhead/allocation-churn improvements, not measured heap or CPU gains.

#### Weather feature removal

Removed the weather HTTP client/parser, buffer, polling state/scheduler, weather display widget and requests, Nextion weather callbacks, configuration commands/reset/default logic, theme entry, display-layout constants, wind/weather localization, build options, and web weather navigation/form/JavaScript/CSS. Time synchronization and RTC remain. Audio and FFT buffer sizes are unchanged.

The EEPROM config_t keeps exactly the original member types/order/sizes under unused slot names so existing station/audio/network settings remain compatible. These inert slots have no weather feature code. Unrelated third-party Goodweather infrared A/C protocol support and font glyph slots are untouched.

Updated upload assets: yoRadio/data/www/options.html.gz, script.js.gz, style.css.gz. Upload these after rebuilding/uploading firmware, then reboot to refresh the PSRAM asset cache and hard-refresh the browser. No filesystem format or settings reset required.

Source checks: no weather references in first-party C++ feature code, unchanged config member offsets/types/sizes, balanced preprocessor nesting in edited files, valid gzip data, weather-free web assets and balanced settings section tags. No firmware compilation/device tests performed. Source/web backups: <local-workspace>/weather-removal. Weather was already hidden/disabled on SSD1322, so no measured runtime or RAM reduction is claimed.

#### Automatic Romania summer/winter time

All NTP setup paths now use configTzTime with EET-2EEST,M3.5.0/3,M10.5.0/4 (Europe/Bucharest: UTC+2 winter, UTC+3 summer; transitions at 01:00 UTC on the last Sundays of March/October). Display ticks convert the UTC system clock with localtime_r instead of reading local RTC calendar fields or manually incrementing tm. Clock ticks also remain enabled in SDREADY. No new task, audio buffer or recurring allocation is added. Telnet prints the actual date-specific UTC offset.

RTC startup supports the existing local-calendar representation. Once an actual SNTP callback has occurred, the sync task writes the RTC as UTC and records le-rtc/utc in NVS; later startup seeds the UTC system clock from RTC. The SNTP callback only sets atomic flags, never performs I2C/NVS work. Migration is skipped if NVS cannot be written (legacy local representation retained). A private timeTask snapshot prevents display ticks modifying the timestamp during conversion. Diagnostics describes UTC vs legacy RTC storage and provides UTC raw calendar plus converted local time for comparison. Connect to Wi-Fi after the first update and confirm 'RTC storage: UTC' in diagnostics. Legacy RTC time may remain wrong until that first genuine NTP synchronization. The EEPROM settings layout is unchanged.

The web timezone card now states automatic Europe/Bucharest time instead of editable hours/minutes. NTP server and interval controls remain. Legacy tzh/tzm commands and response fields are removed. Upload firmware plus yoRadio/data/www/options.html.gz and script.js.gz, reboot to refresh the PSRAM asset cache, then hard-refresh the browser. No settings reset required. The style.css.gz from weather removal remains required if not yet uploaded.

Validation: inspected installed ESP32 Arduino 3.3.12 configTzTime/SNTP API; evaluated the exact POSIX rule against 160 transition boundaries for 2020-2099 using local dateutil; checked edited preprocessor nesting, migration gating, unified NTP setup and compressed web references. No firmware compilation or device testing performed. Backups: <local-workspace>/automatic-dst. Firmware policy is Romania, not an arbitrary selectable timezone. Existing firmware that assumes a local-calendar RTC must be adjusted before rolling back after UTC migration.

#### Telnet and USB console removal; FFT horizontal offset

Removed the Telnet listener, five client objects, socket handling, commands, web toggle and GETSYSTEM field. Retained the original bool slot under _unusedTelnet to preserve the EEPROM config_t schema. The owner then requested removal of USB commands/logging as well: the temporary serial-only module was deleted, all application console includes/calls and boot-info dump code removed, and Serial.begin/serial input polling eliminated. Application Serial print calls and explicit Arduino/ESP debug logging calls were removed from core/display/audio sources; no logging arguments or format buffers are evaluated at those sites. Some empty statements preserve unbraced control-flow syntax and compile away. AUDIO_INFO/AUDIO_ERROR callbacks remain where needed for title/bitrate/error handling; these are functional events, not serial output. Startup disables UART debug output and normal SDK logging. Boot ROM/panic output is separate; crash dump recording remains enabled.

Web restart/RTC diagnostics and plain-text report are unchanged. This does not add a live web log/command-console replacement. USB upload capability is unaffected. No changes were made to stream, DMA, metering or FFT buffer sizes. Measured RAM savings require the owner's next device report; no exact figure is claimed.

FFT rendering startX changed from 0 to 8. Sixteen 12-pixel bars with 2-pixel gaps now span x=8..229 inclusive; peaks and gap clearing follow the same origin. Resolution, sampling, scale, FFT worker/core and temporal behavior are unchanged.

Rebuild/upload firmware and data/www/options.html.gz (Telnet toggle removal); reboot to reload the PSRAM web cache, then hard-refresh. Previously pending script.js.gz from automatic DST remains required if not yet uploaded. No configuration reset required. Source checks passed for removed console references, source conditional nesting, saved config schema, gzip assets and FFT bounds. Compilation/device testing remain with the owner.

Backups: <local-workspace>/telnet-removal (pre-removal), usb-logging-removal (before final USB/logging removal, also contains FFT source before horizontal shift).

#### Targeted Danubius Hi-Fi Ogg-FLAC support

Inspected a bounded live response from https://danubiusradio.hu/live_HiFi.mp3, which redirects to https://stream.danubiusradio.hu/danubius_HiFi. Server reports audio/ogg, chunked HTTP; Ogg mapping identifies FLAC v1, stereo 16-bit 44100 Hz, 4096-sample blocks, unknown frame sizes/total duration. Observed cached identification/comment pages followed by live pages containing four audio packets, with page bodies around 49-54 KB and a page-sequence jump after cached headers. No sample capture was saved.

Added audio/ogg MIME recognition alongside application/ogg. Replaced the disconnected legacy read_OGG_Header implementation with incremental identification/STREAMINFO/metadata parsing and wired both live sendBytes and file-header dispatch. Ogg is accepted only after validating FLAC mapping and supported parameters. The adapter targets 16-bit stereo at 8-48 kHz, decoder blocks up to 8192 samples, bounded packets. Unsupported codec/profile, malformed headers/continuations, metadata count mismatch and oversized packets report through the existing audio_error/web-title path and stop playback. Multiplexed/chained logical streams are rejected. This is not a full Ogg Vorbis/Opus implementation or a new audio library.

New ogg_flac.h assembles one compressed packet in PSRAM, strips Ogg headers/lacing, accepts split input/continued pages, and tracks several packets per page without allocating a whole page. Capacity is 16384+64 bytes (small framing margin for a 4096-sample stereo verbatim frame); the object also contains a 282-byte Ogg header and counters, around 16.8 KB total PSRAM. It allocates only for Ogg, and is destroyed/freed with FLAC working buffers on stop/reconnect/failure. CRC verification has not been added; the existing decoder remains responsible for FLAC decoding.

Complete FLAC packets are drained through the existing decoder in its usual 2048-frame output chunks. Pending PCM can continue draining even below the network-ring decode threshold. Existing playChunk/playSample preserve EQ, balance, volume, RMS/FFT taps and behavior. FLAC's former function-static output cursor is now explicitly reset with decoder/session state so a stop between chunks cannot leak an offset into the next frame/session. Native FLAC header parsing is untouched. No stream/DMA/PCM/FFT buffer sizes changed. A first-frame compressed bitrate estimate is published once, avoiding continual web status broadcasts.

Source inspection/checks covered MIME/live/header dispatch, allocation lifecycle, decoder cursor reset, preprocessor nesting, unchanged audio buffer constants, and unchanged sample-processing path. Per owner request, no compilation, decoder test harness, or playback testing was performed. Rebuild/upload firmware only; no www files or settings reset required. Try the original URL or the direct redirect target above, with FFT and web refresh in the owner's validation. Backups: <local-workspace>/ogg-flac-danubius.

Ogg-FLAC build correction: bigEndian now accepts const uint8_t*, matching its read-only implementation and the new packet/STREAMINFO pointers. This addresses all seven const-conversion errors in the supplied build log. Existing mutable-pointer callers remain compatible. No compilation or device testing performed; firmware rebuild only.

#### Ogg-FLAC pacing / startup reserve

Owner reports Danubius audio jerks even with visualization disabled. No device timing measurements were available, so decoder throughput vs input starvation remains unproven. Ogg live streams now prefill up to 128 KiB of the existing PSRAM input ring (capped to half usable ring capacity) instead of starting just beyond the 16 KiB decoder window. No ring, DMA, PCM or FFT sizes increased. This adds startup latency, not allocation. MP3/AAC retain their original start thresholds and pacing.

Ogg processing now runs each audio-loop pass instead of the native every-third-pass throttle. Packet assembly consumes any available ring bytes rather than waiting for 16 KiB, and pending decoded output still drains independently of ring fill. Existing FLAC decoding, EQ, volume, I2S and metering behavior remain. These changes address avoidable scheduling/buffering gaps; they do not prove the ESP32 can sustain this stream's decoder CPU load.

Web diagnostics now includes OGG-FLAC PLAYBACK: prefill target, queued/minimum stream bytes, input-empty episode count, completed FLAC frames, maximum per-frame decoder CPU/wall time, and recent decoder work as a percentage of decoded audio duration. Timing includes calls to FLACDecode only, excluding PCM output waits, EQ, Wi-Fi etc. Values are 32-bit atomic snapshots; the web task never dereferences the allocated reader. Snapshots are approximate, cleared for each Ogg session, and show inactive after stop. Frame-local timing uses four extra PSRAM bytes and global metrics use a small fixed internal allocation; no new task or per-frame heap allocation added.

Source checks passed for DMA/PCM processing invariance, diagnostic pointer independence and conditional nesting. No compilation, decoder benchmark or device testing performed. Rebuild/upload firmware only; no web-file update. If interruptions remain, use the new section from /diagnostics.txt during playback to distinguish empty input from expensive decoding. Backups: <local-workspace>/ogg-flac-pacing.

#### Ogg packet completion / reduced redundant checks

Owner reports Unexpected trailing data after several seconds, and requests minimum runtime checks. A bounded inspection of 20 live packets found valid 4096-sample stereo FLAC frames occupying their complete Ogg packets, including changing LPC order. That inspection did not establish why this installed legacy decoder reports a remainder on the device.

Removed the duplicate packet sync-word check (FLACDecode already validates it) and replaced the strict trailing-byte playback stop with atomic diagnostic counters: Frames reporting leftover bytes / last remainder. Successful decoded output advances at the container's existing packet boundary; leftover bytes never carry into the next Ogg packet. Actual decoder errors still stop playback. Corrected existing decodeSubframes() code to propagate decodeSubframe() errors instead of discarding them. Retained minimum packet length, decoder byte-range/progress and Ogg assembly bounds checks. No CRC scan, new task, buffer enlargement or per-frame heap allocation added. Runtime savings from these few removed comparisons are expected to be minor; decoder throughput and input starvation remain the meaningful measurements.

This change removes the strict-stop condition, but does not prove that the underlying remainder reports or audible glitches are resolved. Report new counters/timing during playback if problems remain. Source checks completed; compilation and device testing remain with owner. Firmware upload only, no www files. Backups: <local-workspace>/ogg-flac-packet-completion.

#### FLAC residual hot path and actionable decode errors

Owner now sees generic frame decoding failed and asks for maximum runtime optimization. Root cause of that device failure is still unknown; no error was suppressed. Exact decoder code, packet size, packet offset and bytes-left are now recorded as atomic snapshots and included in both the error title and web diagnostics even after playback stops (until a new Ogg session). Codes -6/-8/-9 indicate subtype/residual/partition issues; new -12 signals input exhausted; -100 is an invalid decoder byte count.

Rice unary decoding now scans unread bits byte-wise with nonzero __builtin_clz rather than calling readUint(1) for every leading zero. Uses 32-bit unsigned residual folding, no lookup buffer/allocation or variable 64-bit shift. Decoder byte fetches now stop at input exhaustion and propagate -12 instead of reading beyond the supplied packet; zero-width signed residuals return zero instead of shifting by 32. Unknown sample-depth code corrected from +11 (mistakenly success-like) to -11. LPC coefficient vector is resized once per subframe and indexed directly instead of repeated push_back. Predictor inner loop caches order/coefficient/sample pointers; arithmetic and shift behavior remain the existing decoder's. No new task, audio buffer or FFT change.

These are source-level optimizations, not measured speedup or a claim of maximum possible performance. Source checks completed; owner compiles/tests. No benchmark or decoder test harness run. If it still stops, copy the new numeric error message or OGG-FLAC section from diagnostics. Firmware rebuild/upload only, no www files. Backups: <local-workspace>/flac-rice-optimization.

#### FLAC prediction overflow protection and right-sized samples

Implemented the owner's two selected changes without replacing the audio library. Predictor coefficient bounds are evaluated once per subframe. The 32-bit path uses unsigned intermediates to avoid signed-overflow assumptions when the sample-depth/coefficient bound fits; otherwise 64-bit multiplication/accumulation is used. Signed LPC shifts are preserved; negative shifts use checked multiplication rather than an invalid negative right shift. The wide path reports -14 if reconstructed values exceed 32-bit storage. Constant-coded side-channel samples now retain 17 bits instead of truncating to int16.

Replaced the fixed two-by-8192 int32 sample array with a small descriptor plus contiguous dynamically sized sample storage, preferentially in PSRAM as before. Ogg allocates from validated STREAMINFO max block size/channel count. Native FLAC allocates on its first frame and grows only if later block/channel requirements exceed capacity; it does not shrink/reallocate per frame. Allocations are zeroed once when created; decoder reset preserves pointers and avoids clearing all sample memory because each valid subframe reconstructs it before use. Growth failure keeps the old allocation valid; decoder initialization failures free partial allocations. Stop/reset lifecycle retains the existing codec release paths. Danubius 4096-frame stereo sample storage is 32768 bytes instead of 65536, saving 32 KiB PSRAM (plus a small descriptor). All stream, DMA, PCM output, FFT and Ogg packet buffer sizes remain unchanged.

Added warm-up/order and partition-size checks before writes so shorter dynamic buffers cannot be overrun by invalid prediction orders. Allocation errors report -13; prediction errors -14. Existing native-FLAC error messages cover these and input underflow. The optimized Rice function was compared against the pre-change source and is exactly unchanged.

Source inspection/checks completed for Rice invariance, allocation/free paths, warm-up bounds and conditional nesting. No compilation, algorithm tests, benchmarks or device playback testing performed per owner instruction. Firmware rebuild/upload only; no web-file changes or reset. This does not claim that the previously reported decoding error or runtime throughput is resolved. Backups: <local-workspace>/flac-prediction-buffers.

#### FLAC -3 / -9 failure-only packet integrity diagnostics

Owner's current ELF f6091dae reports -3 (sync missing at packet start) and -9 (invalid Rice partition layout at offset 8) on separate playback attempts within the same boot. The retained async_tcp invalid-free assertion belongs to older ELF 271c4e432 and cannot be attributed to this current session without its matching ELF. These decoder errors are not evidence of CPU overload or heap exhaustion.

Added the first eight failed-packet bytes and FLAC CRC-16 remainder (poly 0x8005, zero seed, including transmitted frame CRC) to the existing retained-in-RAM error snapshots. CRC is computed only after a decoder failure, before freeing the packet, so healthy playback incurs no checksum pass. A zero remainder supports an intact frame but does not conclusively rule out corruption. This evidence can distinguish packet data from decoder/state problems. No error was disabled.

Also widened processWebStream's socket read return value from int16_t to int32_t. A successful read above 32767 bytes must not wrap negative and bypass ring/chunk accounting. This fixes a concrete accounting risk, but it is not established as the cause of the reported failures. No buffer sizes changed.

Source checks passed for failure-only CRC placement, diagnostic output and live-stream read type. No compilation or playback tests performed. Firmware update only. If playback fails again, provide the new OGG-FLAC section including prefix and CRC. Backups: <local-workspace>/flac-failure-packet-diagnostics.

#### Empty audio-ring arithmetic correction

Repeated -3/-6/-8/-9/-12 failures and a nonzero failed-frame CRC shifted investigation to the input path. A fresh bounded public stream sample with the radio's Icy-MetaData:1 request returned ordinary HTTP chunks and eight intact FLAC packets with zero CRC remainders. This does not prove every source packet is valid, but supports investigating local corruption.

Found a concrete shared AudioBuffer bug: freeSpace()/writeSpace() treated readPtr==writePtr after startup as readPtr-writePtr-1, which wraps to SIZE_MAX. If the empty ring pointers are near the end, a socket read can then extend past the ring boundary instead of splitting at the end; bytesWritten() only wraps an exact-end write, so later pointer accounting can also become invalid. This is a plausible packet/heap corruption mechanism, not a confirmed explanation for the older retained crash.

freeSpace now derives total available space from ring size minus occupied bytes minus the reserved byte. writeSpace uses writePtr<readPtr for the bounded-gap case; equal pointers follow the contiguous-to-end case, with one-byte reservation when the reader is at the beginning. Correctness follows the existing one-empty-slot invariant. Buffer sizes, codecs, FFT and decoder algorithms are unchanged. This fix applies to the shared input ring, including MP3/AAC, because the underlying bug is not format-specific.

Source inspection completed; no compilation or device testing performed. Rebuild/upload firmware only. Owner should retry FLAC and report failures/diagnostics if they remain. Backup: <local-workspace>/audio-ring-empty-fix.

#### Nonblocking HTTP chunks for Ogg-FLAC; playback-title transition

Owner reports hard skipping without decoder errors and a persistent [connecting] title. Read-only live diagnostics showed queued input around 4-12 KB, minimum 0, roughly one input-starvation event per completed FLAC frame, maximum frame decode around 30 ms, recent decoder-only work around 16-17% of audio duration. Two snapshots showed continued decoding without errors. These measurements do not account for EQ/output/network overhead and do not alone establish the entire performance bottleneck.

Found the legacy chunkedDataTransfer() can busy-wait up to two seconds while reading a fragmented chunk-size line. Added a bounded, incremental HTTP chunk reader for Ogg live streams only. It retains partial size/extension/CRLF state in the existing PSRAM reader, handles up to 128 available header bytes per pass, and never waits for missing header bytes. Buffered audio can continue draining while a chunk header is incomplete. Native MP3/AAC and other stream paths retain their existing reader. No task, buffer enlargement or per-chunk allocation added. Existing metadata counters and body delimiters are maintained; zero chunk stops playback. This addresses a concrete blocking path, but device confirmation of the skipping fix is still required.

The first decoded Ogg PCM now emits one functional playback-start notification. audio_info clears the title only if it still equals the locale's connecting placeholder, substituting the station name. Existing received track titles are preserved. No full Vorbis-comment track-title parser was added.

Source checks passed for branch placement, native fallback and preprocessor nesting. No compilation, unit test harness or device changes performed. Firmware rebuild/upload only, no www files. Backups: <local-workspace>/ogg-nonblocking-http.


##### Ogg network replenishment and retained container errors (2026-12-08)

Live radio diagnostics showed queued input reaching zero despite roughly 17% decoder-only work. A bounded public stream capture showed one serial ID, cached header pages followed by live pages. processWebStream now pumps multiple immediately available TLS records/HTTP chunks before PCM output, limited to 32 iterations, 32 KiB and a checked 4 ms budget (individual client calls are not preempted). Non-Ogg streams keep one read pass. Audio buffer sizes, FFT and decoder are unchanged. Retain static container/HTTP errors plus expected/page serial, page sequence and flags in diagnostics after stop; keep the single-stream safety check rather than accepting a new logical stream without reinitialization. Source review only; user compiles and tests. The older retained async_tcp crash has a different ELF SHA than the current boot and is not proof of a crash in this build.


##### Per-core CPU diagnostics and retained Ogg counters (2026-12-08)

Added a two-second periodic callback on the existing ESP timer service to sample installed FreeRTOS per-core idle runtime counters. Reports approximate non-idle percentage separately for CPU0 and CPU1 on both diagnostics endpoints. No new task, idle hook, calibration spin loop or per-sample allocation; counters are published atomically. Busy polling counts as load and interrupt attribution follows FreeRTOS accounting, so this is not a direct measure of decoder utilization or spare playback capacity. Unsupported core configurations report unavailable. Ogg statistics now remain visible after stop; no stream buffer sizes or decode/output behavior changed. The previous network pump did not resolve user-reported skipping. Live diagnostic read timed out this turn; cause remains under investigation pending runtime samples. Source checks only; compilation and device tests remain with user.


##### Shortened diagnostic report (2026-12-08)

Removed RTC/system-clock comparison from both diagnostics endpoints and its unused includes. Reading diagnostics no longer probes RTC registers. Normal RTC/timekeeping code and report buffer reserve remain unchanged. CPU, heap, playback, web response and restart/crash information retained. Source inspection only; user compiles/tests.


##### Sequential Ogg-FLAC chain transitions (2026-12-08)

User captured serial 4f3c -> 74d1 BOS sequence 0 after seven decoded frames, no starvation and 99 KB remaining; prior report did not retain predecessor EOS. Reader now accepts a new unique BOS/sequence-zero stream only after the previous EOS page is fully consumed with no incomplete packet. Revalidates FLAC mapping/metadata and resets decoder state using existing buffer allocations; leaves HTTP framing and unread ring data intact. Avoids I2S sample-rate reconfiguration when unchanged. Rejects multiplex/restart without EOS with a specific error and retains previous EOS status in diagnostics. Adds completed chain-transition count. Public bounded sample during investigation contained only one serial, so the exact failing boundary was not reproduced. Source inspection only, no compilation or runtime test. This fixes normal chained-stream handling but does not establish that earlier starvation/skipping is resolved.


##### Ogg playback stage timing diagnostics (2026-12-09)

Added fixed audio-owned interval accumulators with atomic HTTP snapshots for network/TLS+HTTP pump, FLACDecode, PCM hook/EQ/visualizer/I2S output, and gaps outside processWebStream service. Publish approximately every two seconds after service returns; report per-call interval average, per-session maximum and interval wall-time fraction. Also reports received transport body kbit/s, offered PCM audio duration vs elapsed window, and failed/short I2S sample writes. Elapsed timings include blocking/preemption and are not CPU load; connection/handshake are excluded from pump timing. Retain latest snapshots after stop, reset on new Ogg session, preserve across valid chains. Scoped timing covers early returns; generation guard prevents reconnect from charging new-session timings. No new task, per-sample timer, dynamic allocation in sampling path, buffer resizing or intentional playback scheduling changes. PCM offered ratio counts attempted frames; consult I2S failures for write errors. Source checks/diff review only; user compiles and tests.


##### Batched stereo I2S output (2026-12-09)

16-bit stereo (including current FLAC/MP3/AAC) now prepares packed output in place in the existing int16[2048*2] output buffer, then writes the decoded block to legacy I2S instead of one call per stereo sample. Shared prepareSample keeps the existing 8-bit conversion, EQ headroom/filter order, balance, master gain, channel word packing and internal-DAC offset; meterSample preserves post-EQ/balance, pre-volume samples and selected VU/FFT processing. Stereo metering is fed while the block is prepared, ahead of the block write; no FFT resolution/analysis changes. Mono and 8-bit formats retain scalar output. Short writes resume at their byte offset without reprocessing or re-metering; a hard driver error or zero progress reports an error and stops instead of silently dropping PCM/spinning. Existing driver timeout 100 ticks, DMA settings, PCM/decoder/stream allocations and current library unchanged; no staging audio buffer, new task or persistent batching allocation. Diagnostics label changed to failed/short write calls because each stereo call now handles a block. Source checks confirmed unchanged DMA configuration, buffer declarations and shared DSP sequence. Compilation, tests and playback validation explicitly left to user. Backup/diffs in local batched-i2s directory.


##### Ogg network/TLS polling reduction (2026-12-09)

Installed Arduino 3.3.12 secure-client available() calls mbedtls receive processing. The Ogg HTTP parser previously performed redundant explicit available checks per framing byte and after framing. It now reuses the known plaintext count, decrements on successful one-byte bulk read, and performs one explicit available check per bounded pump pass; internal client checks remain. Full rings bypass polling. During initial prefill, a pass with no body progress yields one tick; during playback, yield only when the ring was empty, no complete packet was ready, and no new body bytes arrived. One tick is about 1 ms in the installed 1 kHz scheduler. Buffered packets and PCM continue immediately. Ogg lost-input reconnection uses 10 seconds since last body progress plus drained ring/no ready packet, so yielding does not change a loop-count-based stall timer; non-Ogg reconnect behavior retained. Existing pump budgets remain 32 passes/32 KiB/4 ms checked between operations. Diagnostics add explicit pump poll rate and yielded input-wait stage. No buffer size changes, extra audio buffers, task creation, I2S/DMA changes or library replacement; prior batching untouched. Source-only scope/config checks and diff review completed. No compilation or runtime tests; user handles both. CPU reduction and audible improvements remain unmeasured pending upload.


##### Wi-Fi/TCP/TLS investigation and upstream web comparison (2026-12-09)

Reference yoradio-main is 0.9.720. Key files were read from current e2002/yoradio GitHub main and match the local reference. Active AsyncTCP.h/.cpp, WebResponses.cpp, WebServer.cpp and AsyncWebSocket.cpp match the local reference; task priority/core/2-tick event delay and display task scheduling defaults are unchanged. Wi-Fi setup still disables modem sleep as in upstream. Installed Arduino 3.3.12 TLS socket setup already enables TCP_NODELAY. SDK receive window 5760 bytes and MSS1436 remain unchanged; window/latency interaction is a hypothesis, not a confirmed cause.

Added concise Wi-Fi association RSSI/channel and actual power-saving state to web diagnostics, plus Ogg transport mode/profile, compiled TCP window/MSS, observed socket NODELAY, average body read size/empty poll fraction/largest plaintext record availability, payload bitrate needed by decoded FLAC, longest gap between body reads, and non-consuming FIONREAD socket observations when plaintext unavailable. Probes run only in audio task at most ten times/second; web reads atomic snapshots. Caveat: FIONREAD cannot see encrypted bytes already held by TLS, so zero raw backlog does not alone identify Wi-Fi vs TLS. No raw recv, forced socket options, reconnect changes, audio buffer or DMA changes this round.

Concrete web regression found: LE player/options fetches forced cache:no-store and custom PSRAM handler supplied no validator, whereas fresh static handler permits long caching and ETags. Added startup-only FNV-1a content fingerprint plus length ETags to cached assets, conditional GET/304 including interesting-header registration, and changed only three fragment fetch options from no-store to no-cache. Revalidation retains update detection rather than year-long caching. Existing upload invalidation/PSRAM asset lifetimes and file safety guards retained. Upload updated data/www/script.js.gz along with firmware and reboot after upload to reload asset cache; other www files unchanged. Expected UI transfer reduction is not measured yet and does not establish a FLAC fix.

Source/API/diff checks completed; no compilation, unit/performance tests or device changes. User handles compilation/testing/upload. Backups and comparison.json in local transport-investigation directory.


##### Negotiated Wi-Fi mode in diagnostics (2026-12-09)

Added installed driver public API esp_wifi_sta_get_negotiated_phymode() to report negotiated b/g/n etc., including 20/40 MHz width encoded by HT20/HT40. Clearly labels exact per-packet TX/RX Mbps as unavailable via the installed public API; does not substitute a theoretical maximum or confuse MHz with measured Mbps. Existing received-stream kbit/s remains the actual application throughput measurement. Read on diagnostics requests only; no promiscuous capture, scan, reconnect, task, buffer or connection-setting changes. SDK header/source checks only; compilation and tests left to user. Firmware-only change; script.js.gz from preceding web-cache change is still pending user upload if not yet installed.


##### TCP receive-window investigation and internal-RAM pressure (2026-12-09)

Installed lwIP fixes ESP_PER_SOC_TCP_WND=0 and TCP_WND_DEFAULT=5760; SO_RCVBUF is not a per-socket TCP window override. Wi-Fi setup uses STA with modem sleep disabled. No arbitrary ACK, channel, power, packet-buffer, audio-buffer or window changes made. Added diagnostic-only IPv4 PCB sampling on existing <=10 Hz empty-plaintext probes. Matches full local/remote socket tuple, reads free receive window, remaining previously advertised right edge, pending delayed ACK and receive sequence progress under correct lwIP core lock, then releases only a lock acquired here. Never keeps PCB pointer or writes fields. Atomic web snapshots show now/min windows, closed-window samples (including closed despite >=MSS free), delayed-ACK samples and approximate TCP accepted-byte rate. Internal lwIP view is isolated and tied to installed SDK headers; non-core-locking/IPv6 paths report unavailable.

Added driver-configured TX power ceiling and country/channel range to diagnostics. During investigation a live read showed internal 8-bit free3412/largest948 bytes with 17 rejected file requests: clear pressure explaining web admission failures at that instant, not proof of a persistent leak. Local font22044 bytes cached in PSRAM; conditional live requests returned font304 in47ms and stylesheet304 in16ms, while script503 busy. Eleven valid assets instead of12 is consistent with an upload invalidation, but invalid asset identity is not proven by count alone. Reboot after web upload reloads asset cache.

Main fixed internal users: I2S DMA16x512x4=32768, application/system task stacks, Wi-Fi/TCP packet storage, and configured internal-only MbedTLS allocations. Header and archive-index inspection confirms runtime mbedtls_platform_set_calloc_free hook exists; moving selected TLS allocations to PSRAM is a possible next change, not implemented here. Connection watchdog currently force-deletes ConnectTask, potentially interrupting TLS cleanup; a source risk, not yet established as the cause of the observed low-memory event.

Source/SDK-header and archive-symbol-index checks completed. nm executable could not run due Windows DLL relocation, so exports were checked by reading the GNU archive index locally. No compilation, unit/performance tests or firmware upload. Audio buffer sizes, batched PCM path and DMA settings unchanged. User compiles/tests; the actual advertised-window hypothesis needs the next live report.


##### TLS PSRAM policy and connection-worker cleanup (2026-12-09)

Added core/tls_memory module. setup installs the global MbedTLS runtime calloc/free hook before plugins/config/network startup. For PSRAM boards, requests >=4096 bytes prefer SPIRAM|8BIT; smaller allocations and allocation failures use INTERNAL|8BIT, preserving this core internal fallback. Count/size multiplication checked for overflow, allocation sizes passed unchanged, heap_caps_free accepts both heap types and earlier default allocations. No per-allocation headers or audio staging buffers; no-PSRAM/unavailable-hook builds retain SDK default. Hook stays installed for firmware lifetime and affects MbedTLS globally. Diagnostics report policy status and cumulative successful PSRAM requested bytes/call counts plus internal calls and PSRAM fallbacks; counters are not live allocated-byte measurements.

I2S Audio connect worker now uses caller-owned parameters/hostname that remain alive until acquire/release completion. Worker invokes the three-argument SDK connect with configured TCP timeout and self-deletes after SDK return. Parent no longer forcibly deletes a task in DNS/TLS/lwIP. Task creation failure handled; failed connection stop runs only after worker no longer accesses client; one scheduler tick gives idle cleanup an opportunity. TLS handshake uses existing SSL timeout rounded up to seconds; DNS follows SDK DNS timing and total failed-connection time can exceed the old forced watchdog cutoff. No worker-host strdup/new parameter leak or volatile result/handle races. Redirect reconnections use the same helper and free URL temporaries on failure. Diagnostics show active connection, attempts/failures/task failures/duration. VS1053 connection path is outside this I2S change.

Current audio library, stream/decoder/PCM/DMA sizes, DMA configuration and batching unchanged. SDK allocator hook availability/export was confirmed in the earlier investigation; local source/API checks and diff review completed here. No compilation, unit/performance/device tests or firmware upload; user handles compilation and testing. Firmware-only update; no additional www changes for this step. Internal RAM recovery and stability remain to be measured on the device. Backups/diffs in local tls-psram-cleanup directory.


##### System web fonts (2026-12-09)

Replaced Roman LE font-family declarations in style.css.gz and ir.css.gz with Arial, Helvetica, sans-serif; removed the downloadable @font-face declaration and Roman LE font asset from PSRAM cache registration. Local web WOFF asset (22044 bytes) backed up and removed; original shared source font folder left untouched. Firmware no longer caches this font even if the old WOFF file remains on device flash. Reclaims about22 KB PSRAM after firmware reboot and avoids future font transfers; does not materially recover internal network RAM or establish a FLAC fix. User must upload firmware plus both CSS gz files, reboot after upload, and may delete the legacy Roman LE font file in /www from radio file manager to reclaim flash. Source/gzip-content checks only; compilation/testing left to user. Current live PSRAM before upload3734548 bytes (about3.56 MiB,89% of4 MiB), internal8-bit free71728 largest55284.

Font-change reversal (2026-12-09): User chose to keep focus on stream delivery because the font uses PSRAM. Restored both CSS assets, the WOFF and its cache entry from the immediately preceding backup. The Roman LE font remains enabled; no font-related firmware/web update is required. Earlier TLS/network/cache fixes remain intact.


##### Dedicated Ogg-FLAC receiver (2026-12-09)

Before edits, copied the entire yoradio_LE_v01 variant to <project-root>\Backup\LE_v01_before_dedicated_receiver_2026-12-09_08-32-59. Verified669 source/config/library/assets files (23583686 bytes) byte-for-byte via SHA256 and wrote backup-manifest.json. Also archived the current matching06d807fe08c7 ELF/BIN/map in compiled_artifacts.

Added a per-session OggReceive task on CPU0, priority2,6144-byte stack plus FreeRTOS task overhead; Wi-Fi/TCP and async web retain their higher priorities. It owns established-stream socket reads, TLS record handling and incremental HTTP chunk decoding and writes directly into the existing input ring. Decoding/Ogg packet assembly/PCM/EQ/VU/FFT remain on the audio task. Pump work is capped at32 passes/32KiB/4ms checked between calls, followed by one-tick yield, including full-ring waits. No audio data staging buffer or size change. Task reports errors/EOF through atomics; audio task handles callbacks, prefill, drain and time-based reconnect.

Input ring read/write pointers now use acquire/release single-producer/single-consumer publication. Removed shared mutable scratch-size fields; wrapped read preparation copies only published data into the existing tail reserve. Ring/DMA/decoder/PCM/reserve sizes and batched output unchanged. An immutable usable-capacity getter avoids summing changing fill/free snapshots during concurrent prefill.

Stop/pause/redirect paths request receiver exit and wait for its release acknowledgement before resetting/freeing the reader, input memory or socket. Worker self-deletes and never calls stopSong or audio callbacks. Pause keeps HTTP framing/ring state for resume. Task-allocation failure produces an explicit error. No task handle is reused after deletion. Short diagnostic counter critical sections protect cross-core interval aggregation; no TLS read, PCM write, allocation or memory copy is held under the timing spinlock. Diagnostic receiver state/core/stack/full-ring waits and separate producer wait timing added; phase percentages can overlap across cores.

Scope: Ogg-FLAC live streams with normal Ogg metadata. Legacy inline ICY metadata streams retain the original audio-task receive path, pinned per connection so legacy metadata flag changes cannot switch framing ownership mid-stream. MP3/AAC/native FLAC/local files/web-file paths unchanged. Both target stations were previously observed as Ogg-FLAC; active mode must be confirmed on-device in the new report. The Roman LE font, web caching, TLS PSRAM policy and connection-worker fixes retained.

Source/SDK API and concurrency/lifecycle review only. No compilation, unit/performance or hardware tests; user handles compilation/testing/upload. New task costs about6KiB internal stack plus task bookkeeping; actual skipping/throughput effect unmeasured pending upload. Firmware-only update; no www changes. Source diffs saved under local dedicated-receiver directory.


#### Web volume percentage

The web player volume readout now rounds the internal 0..254 value to 0..100%, matching the SSD1322 volume dialog. Slider range, transmitted volume commands, saved volume and audio gain are unchanged. Only data/www/script.js.gz changed; upload that web asset and reload the page. No firmware compilation or device testing performed; validation remains with the owner.


#### 32 KiB TCP receive-window experiment prepared

Verified firmware backup LE_v01_before_tcp32k_2026-12-09_09-05-19 and complete stock esp32-libs-3.3.12 ZIP backup with SHA256 manifest. Prepared tcp32k-sdk build kit pinned to installed builder 6671d0b, Arduino e7c1e8cd4, ESP-IDF b774170ff46 (v5.5.5), TinyUSB 88c7f0b81. SDK defaults set CONFIG_LWIP_TCP_WND_DEFAULT=32768, including deprecated alias, retaining all audio buffer sizes and prefill. The installed SDK is untouched: the change is NOT active until owner builds SDK library, stages private SDK, selects platform.local override, clean-compiles and uploads firmware. Full steps and rollback in ../tcp32k-sdk/README.txt relative to project parent YoRadio. No sketch define or diagnostic-only change is represented as an actual rebuilt TCP stack. Python staging script syntax checked; Bash syntax checker could not launch due host MSYS access restrictions. No compilation or device testing performed.


#### TCP receive-window SDK built and selected

On owner request, built exact pinned lwIP/IDF port sources natively with installed Espressif GCC2601 and original SDK configuration/flags. Compiled both 5760 and 32768 variants; all 93 members and exported symbols match stock. Allocated-section comparison identified only tcp.c.obj/tcp_in.c.obj/tcp_out.c.obj as affected by the window; replaced only these in original liblwip.a, preserving other 90 members byte-for-byte. Final definitions/dependencies match stock. Private SDK staged in <project-root>/tcp32k-sdk/sdk; two SDK configuration headers and sdkconfig updated to32768. Original SDK remains backed up and untouched. Installed reversible platform.local.txt override for core3.3.12; Arduino CLI expanded compiler and linker settings resolve private SDK. No yoRadio compilation/upload/device tests performed. Owner restarts IDE, compiles/uploads normally, then checks diagnostics. Audio ring, prefill, PCM, I2S DMA, decoder and FFT buffer sizes unchanged. Rollback script and build records in tcp32k-sdk/README.txt.


#### FFT calculation task moved to CPU1 below audio

Pinned the existing FFT calculation worker to CPU1 at tskIDLE_PRIORITY (0), below the installed Arduino loopTask/audio priority1. Display task remains CPU0/priority2 and dedicated Ogg receiver remains CPU0/priority2. Only FFT task placement/priority changed; its 4096-byte stack, 2048-point transform, 16 bands, 3 input slots, allocations, notification/latest-frame policy, frame delay, draw limiter, peaks and display drawing are unchanged. Updated scheduler comments. Source review only: compilation and device tests remain with owner. No web files or SDK rebuild needed; compile/upload yoRadio normally with the selected 32 KB TCP-window SDK.


#### Four-character codec/bitrate badge and meter spacing

SSD1322 badge widened from22x22 at234,40 to28x22 at228,40, retaining its right edge and height. BitrateConfig gains an optional width (zero retains legacy square geometry). Numeric bitrate and codec text center by actual string length; wide badge displays FLAC instead of FLC and accepts four-digit rates above999 without clamping. Legacy narrow badges retain their three-digit limit/abbreviation. Shared VU level mapping/peaks and both renderer widths use VuMeter::WIDTH=200 instead of216, retaining the -60..0 dBFS scale, 50ms RMS windows and20dB/s peak decay. Ruler and border scale with width. FFT startX moved4->2; 2048-point resolution, 16bands, widths/gaps, refresh settings, buffers and CPU1 low-priority worker unchanged. Firmware rebuild/upload only; no web assets or SDK rebuild. Source/geometry review only; compilation and device tests remain with owner.


#### LE webfont asset naming

Renamed the active Roman LE font asset to le-roman.woff without changing font bytes. style.css.gz and ir.css.gz now use CSS family LE and the LE URL; PSRAM asset cache uses new filename. Startup migrates old SPIFFS Roman filename if new is absent; removes superseded duplicate only when a nonempty new font already exists. Legacy bold cleanup retains its historical filename. Shared original source TTFs are preserved. Rebuild/upload firmware and upload style.css.gz, ir.css.gz and le-roman.woff, then reboot/reload. Compilation and device testing remain with owner.


#### Preserve wide badge on VU/FFT transitions

The visualization clear region retained old width234 and erased X228..233 of the widened badge during mode changes. It now uses fullbitrateConf.widget.left as its exclusive right boundary, clearing X0..227 while preserving the badge at228..255. This covers the full FFT X2..223 and VU frame X11..214 without per-frame badge redraws. No timing/analysis/buffer changes; firmware rebuild/upload only. Compilation and device testing remain with owner.


#### Faster Ogg-FLAC station startup

Reduced initial live Ogg-FLAC prefill target128KiB->32KiB in both dedicated receiver and inline-ICY legacy fallback paths. Capacity/2 cap, complete-packet decoding, receiver scheduling, TCP32KiB window, full PSRAM audio ring allocation, PCM/I2S/FFT buffers and other formats are unchanged. Diagnostics reports32768-byte initial prefill for normal PSRAM operation. Nominal reserve target is about0.22s at1.18Mbit/s versus0.89s before; actual startup also includes connection/headers/server delivery. Firmware rebuild/upload only; compilation and device tests remain with owner.


#### Automatic standby disabled

Removed the Maestro-derived180-second stopped-playback timer, delayed SLEEPING notice and automatic deep-sleep transition. Main loop no longer calls AutoSleep::loop, and the timer state/implementation/declaration are removed. AutoSleep::begin retains encoder2 button ext0 wake configuration so existing manual sleep/wake behavior is preserved. Manual sleep functions, display blanking/screensaver, playback buffers and visualization remain unchanged. Firmware rebuild/upload only; compilation and device tests remain with owner.


#### Suppress periodic RSSI redraws in volume/update dialogs

The earlier mode-change lock only prevented page activation drawing. TextWidget::setText/_draw do not honor _locked, so a later DSPRSSI signal change could draw into an active shared dialog footer. SSD1322 Display::_setRSSI now returns before setting text in VOL or UPDATING, covering both digital and graphical RSSI and queued/periodic updates. Existing widget locks and full page clears handle initial transition. Playback RSSI and web signal diagnostics unchanged. No global widget semantics or timing changes. Firmware rebuild/upload only; compilation and device tests remain with owner.


#### Shared segmented FFT/VU style

Existing persisted fftmode/Segmented bars switch now also selects the SSD1322 VU renderer: ON uses20 full segments per channel across200 pixels, with10-pixel pitch (8-pixel solid segment,2-pixel gap), OFF retains original continuous dithered bars. Each full segment corresponds to3dB on the existing -60..0dBFS scale; incomplete segments are not rounded up. Both row backgrounds are cleared on every scheduled draw, so toggling cannot leave old segments. Existing linear peak markers, RMS calculations/window, scaling, ruler/0dB label, badge boundaries, FFT calculations/core/priority/resolution, buffers and refresh settings unchanged. Uses existing shared option/NVS/web label; no new setting, allocation, timer or task. Firmware rebuild/upload only; no web assets or SDK rebuild. Compilation and device testing remain with owner.


#### Segment-shaped VU peak markers

Segmented VU peaks now render as8x6 blocks aligned to the same10-pixel cells as the20 bar segments. Markers useGRAY_5 versusGRAY_3 for lit segments, and no marker is drawn below the first complete segment. Shared cell constants prevent peak/bar alignment drift; full-scale marker stays within last cell and clear backgrounds remove old held markers. Peak measurement, hold/decay, continuous VU1-pixel markers and FFT peaks are unchanged. Firmware rebuild/upload only; compilation and device tests remain with owner.


#### Equal vertical spacing for segmented VU

Segmented VU uses16-pixel frame height instead of17: borderY47/62, upper8x4 blocksY50..53 and lowerY56..59. Interior gapsY48..49,54..55,60..61 are all2pixels. Regular segments and held peak blocks share row/height constants. Continuous VU retains original17-pixel frame and6-pixel bars. Style changes invalidate/rebuild VU decorations so no obsolete bottom-border pixels remain; visualization clear boundary still preserves codec badge. Processing,20segments,200-pixel horizontal scale, peak timing, FFT and buffers unchanged. Firmware rebuild/upload only; compilation and device tests remain with owner.


#### TinyFont5 VU scale labels

Changed -60/-45/-30/-15/0dB ruler labels fromTinyFont3 toTinyFont5, matchingL/R. Labels center using glyph bounds over actual200-pixel meter scale positionsX14,64,114,164,214; tick positions now share these anchors. BaselineY43 gives5-pixel glyphs room above tick rows44..47, within visualization clear region and left of codec badgeX228. Glyph measurement happens only during existing decoration redraws. VU bars, segments/peaks, frame spacing, FFT, timings and buffers unchanged. Source review only: compilation and device tests explicitly left to owner. Firmware upload only; no web files or SDK rebuild.


#### Seven-band graphic EQ and vertical web controls

Replaced the I2S three-stage tone chain with seven stereo RBJ peaking biquads at63/160/400/1000/2500/6300/16000Hz, Q1, each-6..+6dB. Flat/above-Nyquist bands bypass filtering, including a fast all-flat path. Float state is retained through the cascade with one final PCM16 saturation, avoiding intermediate16-bit truncation. Preserves fixed half-scale input headroom, with additional attenuation when a384-point logarithmic response scan plus band centers predicts overlapping boosts exceeding it (0.25dB design margin). Coefficients/headroom recalculate only for settings/rate changes on the audio thread;512-stereo-frame crossfade blends old/new fixed-size filter banks. No new audio sample buffer or task; stream/TLS/PCM/DMA/FFT buffer sizes, FFTCPU1 priority0 and displayCPU0 are untouched. Real clipping/response/performance remains for owner testing.

New Equalizer module stores seven signed gains as a7-byte NVS blob in le-eq7/gains, defaulting flat. Original EEPROM configuration layout/old tone fields are preserved; no station/Wi-Fi reset or automatic preset mapping. Legacy3-control callers map low/mid/high to corresponding groups of new bands. Atomic targets apply on the main/audio path;100ms notification coalescing and3s deferred persistence avoid per-drag flash writes. Persistence retries are bounded, and explicit full reset clears this namespace with serialization against stale writes. Normal Flat resets only EQ gains, leaving balance untouched.

Web player replaces bass/middle/treble with7 vertical native range inputs, live dB readouts, frequency labels, zero markers, Â±6dB limits and Flat/Accept buttons. Balance remains separate. EQ-only80ms event coalescing and pointer/change flushing reduce WebSocket processing; incoming reports do not overwrite a slider while it is dragged or has an unsent value. Firmware reports eq0..eq6 through the existing equalizer payload; geteq/eqflat commands added. Current LE font, percentage volume, codec label and other web features preserved.

Owner deployment: compile/upload firmware, upload data/www/player.html.gz, style.css.gz, script.js.gz, then reboot and hard-refresh. No SDK rebuild. Settings save3s after editing stops; new EQ starts flat. Source/asset/diff checks only; NO firmware compilation, automated DSP/browser tests or device testing run, per owner instruction. Owner should compare HTTPS FLAC+FFT with flat/all active bands, check Flat/balance independence, low-rate playback, slider motion and reboot persistence. Full verified backup: LE_v01_before_eq7_2026-12-09_10-45-43 under YoRadio/Backup; review diffs in local eq7-review directory.


#### Ogg-FLAC song metadata

Added bounded, allocation-free parsing of FLAC type4 Vorbis comments in the existing complete metadata-packet path. Reads case-insensitive TITLE/ARTIST keys independent of field order, skips vendor/unknown fields with length checks, trims whitespace/BOM, preserves complete UTF8 characters at output truncation, and combines artist/title without duplicating an already formatted "Artist - Song" title. Uses a BUFLEN-sized temporary stack string and one reader metadata flag; packet, stream, decoder, PCM, DMA and FFT buffer capacities are unchanged. Invalid comment contents are ignored rather than failing playback; existing structural Ogg/FLAC validation remains.

The existing audio_showstreamtitle callback updates OLED and web title, including comments at chained-stream transitions. A title-less new chain falls back to station name; inline ICY streams retain their independent title path. No artist callback is used, preserving station names. Startup PCM notification does not overwrite supplied titles. WebSocket TITLE encoding now escapes quotation marks, backslashes/control bytes directly in its existing fixed buffer and truncates on complete UTF8 boundaries; no web asset/protocol ID changes.

Firmware rebuild/upload only; no web files or SDK rebuild needed. Source/diff/buffer-invariant review only: compilation, automated parser/browser tests and device testing remain with owner. Owner verifies initial title, later songs/chains, accented/quoted names, station fallback and HTTPSFLAC+FFT playback. Local backup/diffs under ogg-flac-titles/20261209-110425.

## Individual change notes

### tcp32k-sdk-3.3.13

Source. `README.md`

### yoRadio LE with a 32 KiB TCP window

Install ESP32 Arduino core 3.3.13 in Boards Manager. The build script selects the
matching project-local SDK and keeps the ESP32 Wrover Module, 115200 baud upload
setting, and Minimal SPIFFS partition scheme.

From PowerShell run:

    & '<project-root>/tcp32k-sdk-3.3.13/compile-le.cmd'

The output goes to the firmware directory beside the script. Use the regular
yoRadio firmware updater with yoRadio.ino.bin when upgrading from a working
firmware with the same partition layout. The script does not upload.

Use --show-properties to inspect the selected SDK without compiling. A normal
Arduino IDE build uses the stock SDK. This local build is pinned to 3.3.13.

To share the setup, keep this directory beside yoradio_LE_v01 and include
compile-le.cmd and the complete sdk directory. Adjust the Arduino CLI path
with -ArduinoCli if needed. The script uses the Arduino IDE CLI configuration
in the Windows user profile.

Rebuild provenance is recorded in sdk/yoradio-tcp32k.json, lwip-submodule.json,
native-build-report.json and final-library-report.json. The two build scripts
use the original 3.3.13 SDK and the pinned ESP-IDF and lwIP sources, comparing a
stock-window build against a 32768-byte window build before replacing archive
members. stage-sdk.py creates the separate SDK copy. No changes are made to
the core or SDK installed by Boards Manager.

### embedded-pages-teal

Source. `README.md`

### Remaining embedded pages: teal and LE font

LE base only. Diagnostics HTML now uses local LE WOFF for body/report and teal links, retaining light text, report wrapping, sizes and report generation/escaping/authentication/no-store behavior. Plain text diagnostics and JSON webstatus endpoints unchanged.

Emergency uploader now has a standalone responsive black/teal page, LE font and rounded matching upload controls. Original form action/method/enctype, hidden target, file accept list and submit value preserved verbatim. No dependency on uploaded CSS/JS: Arial fallback works if WOFF is missing. White labels/headings and light file names retained for readability. No update logic changed.

Main embedded shell already uses normal web assets and teal theme-color; added only matching black/light-text/LE fallback before external styles so normal CSS remains authoritative. Previous embedded webboard/Wi-Fi uploader teal/LE change remains in place.

Validation: ESP32 compiler syntax-only check of the actual embedded HTML/CSS literals, including diagnostics string, passed. Recovery form original section and diagnostic report operations verified intact; no old yellow hex remains in the two edited source files. No full firmware build, upload or device/browser testing performed. User compiles/uploads/tests. Existing le-roman.woff supplies font; no new web assets required.

### flac-hires

Source. `README.md`

Historical higher-rate experiment. The active FLAC limit is 48 kHz.

24-bit FLAC at 96 / 192 kHz — LE base

Enabled native and Ogg FLAC profiles from 8 through 192 kHz, including 88.2/96/176.4/192 kHz. The decoder already recognizes the 96/192 kHz frame codes; the Ogg adapter's 48 kHz ceiling has been removed. Source channels, bit depth, frame/packet and block-size checks remain in place. Unsupported rates get a distinct decoder error. Failed I2S clock/PCM configuration now stops FLAC playback rather than publishing an unaccepted rate.

The 24-bit EQ/balance/volume path and batched 32-bit-slot I2S output are unchanged. No resampling, automatic EQ bypass or reduction to 16 bits was introduced. Bitrate refresh remains three seconds.

Memory remains bounded independently of rate:
- 16 KiB wide PCM buffer in PSRAM, only for 24-bit FLAC.
- FLAC sample arrays in PSRAM: 32 KiB for 4096-frame stereo, up to 64 KiB for the existing 8192-frame limit.
- Default internal DMA payload remains 16 KiB (8 x 256 stereo 32-bit frames), with the existing descriptor count.
- Existing 8 KiB internal legacy PCM buffer and EQ banks remain unchanged. The high-rate patch adds one 4-byte diagnostic atomic and small control locals, with no new audio allocation or task stack.
- The existing PSRAM input/packet limits remain: 65535-byte encoded frame/packet, 8192 decoded samples per block. Larger-block high-rate FLAC is not supported by this patch.

For default DMA settings:

| Source rate | Nominal I2S bit clock | DMA queued audio capacity | Raw stereo 24-bit rate before compression |
|---|---:|---:|---:|
| 48 kHz | 3.072 MHz | 42.67 ms | 2.304 Mbit/s |
| 96 kHz | 6.144 MHz | 21.33 ms | 4.608 Mbit/s |
| 192 kHz | 12.288 MHz | 10.67 ms | 9.216 Mbit/s |

These are calculated values, not hardware measurements. FLAC compressed transport rates vary. Higher sample rates increase decoding, EQ, visualization, memory-bus and network work while shortening the time covered by the same DMA allocation. Preserving internal RAM does not establish that the ESP32 can sustain every 192 kHz source with all EQ bands and a responsive web UI.

Diagnostics now report the requested I2S rate, nominal stereo bit clock and DMA audio capacity in milliseconds, alongside existing CPU, heap, PCM real-time ratio, decoding time, starvation and I2S failure counters. Clock values are requested/derived, not measured BCLK or exact hardware clock frequency.

Validation: syntax-only checks of the actual decoder and extracted output/rate methods with platform declaration stubs; compile-time assertions for the accepted/rejected rate boundaries, 96/192 kHz bit clocks, unchanged block/DMA bounds, and the previous 24-bit packing/precision checks. Structural checks confirm unchanged PCM/DMA allocation statements and source line endings. No complete firmware build, upload or radio playback test was performed.

Device test order: compile/upload, then 24-bit 96 kHz with VU and flat EQ; activate all seven EQ bands and exercise the web UI. Repeat at 192 kHz and with the chosen visualization. Check sustained PCM offered/elapsed near 100%, CPU headroom, stable internal free/largest-block memory, no growing starvation count, and zero I2S failures. Include codec/rate switching. If 192 kHz cannot sustain real time, its code-level acceptance is not evidence of usable playback; retain 96 kHz until the measured bottleneck is addressed. No automated fallback was added.

References: [FLAC specification](https://www.rfc-editor.org/rfc/rfc9639.html), [Espressif I2S clock and DMA definitions](https://docs.espressif.com/projects/esp-idf/en/v4.4.8/esp32/api-reference/peripherals/i2s.html).

Original edited files are in `before`; the final patch is `changes.diff`. One-time implementation scripts must not be rerun against the finished tree.

### flac24

Source. `README.md`

24-bit FLAC implementation — active LE base

Target: `<project-root>\yoradio_LE_v01\yoRadio`

Native and Ogg FLAC now accept 24-bit mono/stereo sources. The implementation uses the local ESP32-audioI2S-master FLAC/output implementation as a reference, while keeping LE's incremental Ogg receiver, batched output, 32-bit sample storage in PSRAM, and bounded 32-/64-bit prediction arithmetic. A 24-bit stereo difference channel may require 25 bits; the decoder accepts that without doubling sample storage to int64.

Playback path:
1. Decode to signed, right-aligned 24-bit samples in a 16 KiB PSRAM output buffer (2048 stereo frames maximum).
2. Process all seven EQ bands using the existing floating-point banks. Inputs are scaled to the same units as the existing 16-bit path, retaining fractional low bits. EQ states are reset when I2S width changes.
3. Apply balance and volume at 24-bit precision, then left-align into 32-bit I2S slots for the PCM5102. The original EQ headroom and volume law remain; this is not bit-perfect output with signal processing enabled.
4. Submit a complete processed chunk with batched i2s_write; retry partial progress without processing the samples twice. The meter/FFT gets a separate 16-bit view, never fed back into playback.

Memory:
- New wide PCM: 16384 bytes, strict PSRAM allocation, freed when stopping or switching to a 16-bit codec. No internal fallback.
- FLAC sample arrays remain int32 in PSRAM: 32768 bytes for 4096-frame stereo, 65536 for 8192-frame stereo. Existing small coefficient vector and control state are not expanded.
- DMA: default 8 x 256 stereo 32-bit frames = 16384 bytes, versus 8 x 512 stereo 16-bit frames = 16384 bytes. Width changes reinstall the driver, restoring pins and retaining the configured format. Failure stops playback; the prior driver configuration is restored where possible.
- The existing internal 8 KiB legacy PCM buffer is retained. No additional large internal PCM buffer or worker stack was added.
- The PSRAM input allocation remains 300000 bytes by default. Its wrap mirror now reserves 65535 bytes, reducing usable queued bytes by 49151 while allowing larger native FLAC frames; it does not allocate another 64 KiB. Native 24-bit FLAC requires a PSRAM-backed input ring. Ogg packet assembly can already grow in PSRAM to 65535 bytes.

Diagnostics show the active I2S slot width, DMA payload bytes, wide PCM PSRAM bytes, and source bit depth for Ogg FLAC. Existing FLAC decode/network/recovery counters are retained.

Compatibility: MP3, AAC/AAC+, Vorbis, Opus and 16-bit FLAC keep their existing output path. 24-bit WAV was not enabled. The existing external int16 processing callback cannot represent 24-bit audio; wide streams instead offer the optional weak `audio_process_extern24(int32_t* stereo, uint16_t frames, bool* continueI2S)` hook, with right-aligned source PCM. Without that hook, wide audio goes directly through the normal EQ/I2S path.

Validation: the installed Xtensa compiler ran syntax-only checks on the actual FLAC decoder, EQ header and extracted new Audio methods using platform declaration stubs. Compile-time assertions cover signed slot alignment, low-bit preservation, full-scale values, mute, and the unchanged DMA byte budget. Structural checks verify routing, decoder limits and preserved source line endings. These are not a complete firmware build or hardware playback test; Arduino compilation, upload and device testing remain with the user.

Suggested device test: start with known 24-bit 44.1/48 kHz mono/stereo FLAC, including a mid/side stream. Check flat EQ and all seven bands, balance/volume, VU/FFT, web responsiveness, and repeated switching to/from 16-bit codecs. Diagnostics should show 32-bit slots, 16384 DMA payload bytes, 16384 wide PCM PSRAM bytes, and no new I2S failures. On a 16-bit codec, slots should return to 16 and wide PCM PSRAM bytes to zero. CPU load and actual internal-RAM availability have not been measured. Higher sample rates and frames beyond the existing 8192-sample/65535-byte limits are not newly guaranteed.

Original edited files are in `before`; the final diff is `changes.diff`. Implementation scripts document one-time edits and must not be rerun on the finished tree.

### flac48-stability

Source. `README.md`

FLAC 48 kHz limit and playback reserve — LE base

Active base: `<project-root>\yoradio_LE_v01\yoRadio`

FLAC rate limit

Native and Ogg FLAC now accept sample rates through 48000 Hz. The 48 kHz / 24-bit path through EQ and 32-bit I2S slots is retained. 88.2/96/176.4/192 kHz FLAC is rejected. Other codecs' rate handling is unchanged. Diagnostics and error messages reflect the 48 kHz profile.

Observed diagnostics before this change

Current station was BluesWave Radio FLAC 48 kHz / 24-bit. The dedicated receiver was running. In 27 seconds, refill/starvation counters rose from 10 to 14 while audio packets rose from 808 to 1095. A decoded block contains 4096 frames, so that increase represents approximately 24.49 seconds of decoded audio over 27 seconds of wall time; these snapshots are not a controlled benchmark.

The session maximum frame decode time rose to 61.14 ms, exceeding the old 42.67 ms DMA queued-audio capacity. Successful i2s_write calls do not establish that DMA never ran dry while decoding. The input ring also repeatedly emptied, despite a 96 KiB refill target. There were no reported FLAC sync failures or I2S failed/short writes in the active session. Internal 8-bit free heap in the two snapshots was 85340 and 88896 bytes. The last continuation-mismatch error preceded this session and is not proof of corruption in the currently playing stream.

Changes

- Restore a larger default DMA payload for every I2S codec, as requested: DMA_BUFCOUNT=16 and DMA_BUFLEN=512 for the 16-bit path. Wide slots use DMA_BUFLEN/2=256 frames per descriptor, so both modes use 32768 payload bytes rather than making 24-bit DMA 64 KiB. Custom wide descriptors are bounded to 511 frames to respect the legacy driver's 4092-byte per-descriptor bound.
- At 48 kHz, the default 24-bit DMA capacity is now 85.33 ms. The 16-bit path has 170.67 ms at that same sample rate. This adds 16384 payload bytes of internal RAM relative to the preceding firmware, plus small extra descriptor/driver bookkeeping. Actual web/TLS RAM headroom must be measured after upload.
- Increase the default input allocation from 300000 to 786432 bytes (768 KiB), in PSRAM. After the existing 65535-byte wrap mirror, usable queue capacity is 720896 bytes. This consumes 486432 more PSRAM bytes and does not add a large internal input buffer.
- Give 24-bit Ogg FLAC a 262144-byte (256 KiB) startup/refill target, capped at half the usable ring. Parse only header packets before selecting that target; do not emit PCM while priming. Other Ogg codecs retain their smaller existing targets, avoiding a long Opus/Vorbis startup delay. Already received EOF/header packets are drained rather than discarded during priming.
- Preserve the existing ICY metadata handoff and 24-bit EQ/balance/volume/output path. Complete underruns wait for the applicable refill target. The queued-byte diagnostic updates during priming/refill too.
- Update the web audio-buffer percentage to use the real input capacity instead of the old hard-coded 300000-byte denominator.
- Keep three-second bitrate refresh and the web sample-rate/bit-depth display.

Larger buffers can absorb delivery jitter and a longer decode interval. They cannot compensate indefinitely for a station/network that delivers fewer encoded bytes than playback requires. The 61 ms timing includes preemption and is not pure CPU time; the new DMA duration provides more timing margin, but no hardware proof of uninterrupted playback has been obtained.

Validation

Syntax-only checks of the updated actual decoder, extracted DMA/output and receiver methods, and web buffer-status case using platform declarations. Compile-time assertions verify the 48 kHz boundary/rejection of higher FLAC rates, 32 KiB DMA budgets, descriptor bounds, and PSRAM target capacity. Structural checks verify routing, constants, line endings, metadata ownership and unchanged three-second bitrate cadence. No full firmware build, upload, station change or settings change was performed.

Compile/upload, then test the same station and web UI. Expected diagnostics: FLAC max 48000 Hz, 32768 DMA payload bytes, about 85.33 ms of DMA capacity in 24-bit/48 kHz mode, 262144-byte prefill for wide FLAC, and a larger PSRAM queue. Compare new refill counts over several minutes, maximum frame decode time, internal free/largest-block memory, web responsiveness and codec switching. DMA should remain 32768 bytes when switching to AAC/MP3/Vorbis/Opus.

Original edited files are in before; changes are in changes.diff. This update changes firmware sources only; it does not change web asset files. Older high-rate/DMA notes in sibling task directories are historical and are superseded by this profile. One-time implementation scripts must not be rerun against the finished tree.

### hls-psram

Source. `README.md`

### HLS/M3U8 improvements in the LE base

Active base: <project-root>\yoradio_LE_v01\yoRadio. No Maestro files or device settings changed. User compiles/uploads/tests.

Implemented a bounded HLS engine for unencrypted AAC/ADTS packed segments and AAC/ADTS in MPEG-TS, replacing the legacy HLS parser/network path. Ordinary MP3, AAC, Ogg, FLAC, SD and web assets retain their existing paths. Existing AAC/SBR core placement, EQ, batched I2S and DMA sizing are preserved.

#### Compatibility and recovery

- Handles master/media playlists, quoted attribute commas, BOM/CRLF, signed/query-bearing .m3u8 URLs, relative/root/protocol-relative references, dot path components and redirects (including cross-origin HTTP/HTTPS).
- Prefers default audio renditions, then audio-only AAC LC/SBR variants; among equal-ranked variants selects the lowest advertised bandwidth conservatively. Supply a media-playlist URL directly to choose a particular rendition. Advertised video and HE-AAC v2 variants are not selected.
- Uses 64-bit media sequence numbers; completed segments are not replayed on overlapping playlist reloads. Unsequenced playlists have a bounded 64-entry completed-URL history. Live playback begins near the last three listed segments; VOD starts from the beginning with queue paging.
- Reads HTTP headers/bodies incrementally, handles split chunk-size lines/extensions/trailers, content length and close-delimited bodies. Timeouts use elapsed milliseconds; malformed/truncated responses have at most three retries. Whole-segment staging prevents feeding partial downloads then replaying them on retry. Stale live segments can be skipped with a playlist refresh; frozen playlists fail to the existing bounded player recovery.
- Bounds-checks TS adaptation, split PAT/PMT sections, AAC PID discovery, split PES headers, continuity gaps/duplicates and PES padding. Handles marked discontinuities by draining prior buffered audio and flushing AAC/TS state. Skips leading complete ID3 tags and uses EXTINF titles. ENDLIST drains remaining audio before EOF. Pause/resume retains HLS state; stop/new stream frees it safely.
- No fMP4/EXT-X-MAP, byte-range, encrypted/DRM or LATM support added. Unsupported inputs report a clear error. No DASH, adaptive bitrate switching, low-latency-HLS partial segments, or new codec decoder. IPv6 literals and propagated HTTP Basic credentials on child requests are not implemented. Supported entry points are a .m3u8 URL (query allowed) or a response identified as HLS by the existing content-type path.

#### Memory and threading

All new persistent HLS state, playlist text, URL/title queue, HTTP scratch/header storage and TS assembly state reside in strict PSRAM. State is 112,688 bytes on this ESP32 compiler. One 512 KiB staging buffer is also strict PSRAM: 636,976 bytes total, about 622.0 KiB, allocated only for HLS. No internal-heap fallback. Limits: 64 KiB playlist, 512 KiB complete segment, 2048-byte URLs, 12 queued segments, 16 KiB HTTP headers/4096-byte header lines. Input audio ring remains the existing PSRAM ring. AAC control/core and hardware DMA stay internal. Added per-player pointer and small atomic diagnostic counters only; no new HLS task. The existing guarded connection task pumps buffered audio while DNS/TLS runs. If the watchdog connection-task option is disabled, blocking connects can still cause gaps.

Diagnostics now includes HLS active state, reserved PSRAM bytes, completed segments, playlist loads, retries, stale segment skips and last error. These are retained counters, with PSRAM bytes dropping to zero after stop cleanup.

#### Validation and handoff

- Actual hls_stream.h compile-time tests passed for URI/query resolution, exact codec filtering/audio selection, 64-bit sliding windows, repeated URLs with different sequences, live-edge startup, discontinuities, quoted metadata, bounded VOD queue paging, unsupported/encrypted/fMP4 rejection, body/chunk framing/EOF, PAT/PMT/PES, duplicate counters, malformed TS and PES headers split across packets.
- Actual modified Audio.cpp passed syntax-only checking against installed ESP32 3.3.12 core, project headers and custom TCP32K SDK; no firmware binary was built or uploaded. Source line endings and module identity verified.
- No live HLS playback, HTTP-fault injection on hardware, CPU measurement or RAM-after-decoder measurement performed. User testing is required; PSRAM placement does not guarantee a particular final free internal heap value.

Compile/upload firmware only; no web assets changed. Test a direct AAC stream as regression, then HLS raw AAC and TS (master and media URLs), station changes/stop/restart, metadata, temporary Wi-Fi outages and VOD ENDLIST. Check /diagnostics.txt: HLS segment counter should advance, retries should stay low, PSRAM reservation should match above, and internal heap/largest block should leave the web UI responsive. Supply failing station URLs for provider-specific compatibility work. Protocol reference: https://www.rfc-editor.org/rfc/rfc8216.html .

Backups and changes.diff are local. integrate.py is a one-time implementation script and must not be rerun. checks.cpp and syntax_actual.py are reusable validation; syntax_actual.py runs only -fsyntax-only, not a firmware build.

Arduino build packaging correction: hls_audio.inc renamed to hls_audio.h because Arduino stages supported header extensions, not this .inc file. Audio.cpp include updated. Initial source-tree syntax check did not exercise Arduino staging. Decoder logic unchanged.

Second Arduino staging fix: inline the already checked HLS helper definitions directly into Audio.cpp, removing hls_audio.h/inc include dependency entirely. Source compiled by IDE can no longer fail on the helper file. hls_stream.h remains the sole new included HLS header. Logic unchanged.

### hls-status-badge

Source. `README.md`

### HLS playback status and format badge

Root cause: the new HLS path bypasses content-type format callbacks, so AAC LC never sends the initial format-is-aac event (AAC+ only sends it if SBR toggles). The Connecting placeholder also lacks an HLS start event to clear it. An early numeric bitrate callback can be deduplicated after format discovery, leaving the web codec label unknown.

On the first successful decoded AAC PCM frame in an HLS session, announce actual AAC/AAC+ format, current codec parameters and HLS playback started. A flag in existing PSRAM-backed state prevents per-segment repeat notifications. PCM-external hooks and batched output retain their current behavior. No added buffers or tasks.

The callback handler clears the Connecting title only if it is still the exact placeholder (preserving EXTINF/current metadata) and explicitly queues BITRATE and MODE snapshots plus OLED DBITRATE. Existing three-second bitrate updates and dynamic SBR detection remain unchanged.

Validation: actual Audio.cpp and actual main.cpp (including audiohandlers.h) passed syntax-only checks against installed core/SDK/project headers; existing HLS protocol compile-time checks passed. Original line endings verified. No firmware binary built/uploaded and no device playback changed. User compiles/uploads/tests. Firmware only; no web assets changed.

### http-response-psram

Source. `README.md`

### HTTP response staging in PSRAM

Changed only LE src/AsyncWebServer/WebResponses.cpp: AsyncAbstractResponse::_ack now allocates its temporary body/header staging buffer with MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT when PSRAM is present. ESP32 without PSRAM and non-ESP32 builds retain malloc. On PSRAM exhaustion, the existing null-allocation retry behavior applies without consuming internal heap as fallback. Existing free() calls support capability allocations.

Buffer sizes, chunking, HTTP semantics and send/free paths are unchanged. TCP/Wi-Fi allocations, task stacks, WebSocket messages, PCM/OLED buffers and assets are unchanged. This relieves temporary response memory pressure; the network stack still requires internal RAM.

Validation: exact reverse comparison confirms only the allocation block and guarded heap-capability include changed; ESP32 compiler syntax-only checks of the extracted actual allocation block passed for ESP32 and compatibility branches using minimal API declarations. No full firmware build, upload or live hardware testing performed. User compiles and tests. No web asset upload is required for this change.

### icy-receiver

Source. `README.md`

ICY Ogg receiver fix — LE base

Observed on the radio before this patch:
- BluesWave Radio FLAC 48 kHz / 24-bit, plain HTTP.
- Dedicated receiver reported stopped/not used; 350 input-starvation episodes after 489 audio packets.
- PCM output approximately 93.8% of real time; no I2S failures or FLAC sync errors; about 97 KiB internal 8-bit heap free.
- Both CPU cores had reported headroom. Receive throughput was about 1187 kbit/s versus an estimated 1289 kbit/s payload requirement in that timing window.
- Independent source headers confirmed chunked HTTP and `icy-metaint: 131072`. A short 10-second desktop fetch received 1,442,677 bytes; its startup-inclusive average cannot establish sustained station throughput.

The player deliberately disabled its dedicated receiver whenever inline ICY metadata was present. Those streams used the older single-task path, so network pumping stopped during decoding and blocking batched I2S writes. This is a plausible player-side contributor to underdelivery; it does not establish that the station/network will sustain every source continuously.

Changes in `<project-root>\yoradio_LE_v01\yoRadio`:
- All Ogg webstreams can now use the existing core-0 receiver, including ICY metadata streams.
- HTTP chunk framing is removed first. ICY audio intervals, length bytes and metadata payloads are then tracked across arbitrary TCP/chunk boundaries. Only audio/container bytes enter the Ogg ring.
- A PSRAM-only metadata object retains a display-sized line and a single producer/consumer mailbox. It consumes all protocol metadata payload bytes, up to 4080 bytes, while retaining at most 511 characters for the display. If a previous line remains unread, a newer metadata update may be skipped; audio is not discarded.
- Title conversion and callbacks remain on the audio task. Atomic release/acquire publication prevents the receiver from overwriting a line while it is being copied. Pause/resume retains ICY counters; station stop joins the receiver before freeing metadata memory.
- ICY streams prefill up to 96 KiB in the existing PSRAM ring, bounded to half its usable capacity. A complete underrun waits to refill that reserve instead of immediately playing each small arrival. This adds startup/recovery latency and cannot compensate for permanently insufficient source bandwidth.
- Diagnostics show ICY metadata PSRAM and refill counts; starvation counters include these underruns. Existing three-second bitrate refresh, 24-bit EQ/I2S, and 16 KiB DMA payload are preserved.

Memory: metadata object is about 1 KiB in PSRAM (reported exact requested size at runtime). ICY streams now create the existing receiver task, adding its 6144-byte internal stack plus task bookkeeping compared with the former inline path. The before-patch snapshot had about 97 KiB internal free; actual post-patch free RAM and web responsiveness must be measured. No additional DMA or ring allocation was added.

Validation: syntax-only checks of the actual new metadata header and extracted receiver/process methods using platform declaration stubs, plus structural ownership/routing/line-ending checks. The C++ metadata fixtures cover large intervals, empty/max-length blocks, capture truncation, mailbox backpressure and bounded copy; these fixtures were syntax-checked, not executed. No firmware build, upload or player setting/station changes were made.

Compile/upload and test the same BluesWave station. Diagnostics should show the receiver running, nonzero ICY metadata PSRAM, the larger prefill target, stable titles, and PCM output near 100%. Check refill/starvation counts over time, CPU loads, free/largest internal heap block, web responsiveness, and repeated station/pause/resume changes. This patch is a candidate fix and remains unverified on hardware.

Original edited files are in `before`; changes to existing files are in `changes.diff`. `src/audioI2S/ogg_icy.h` is new. Implementation scripts record one-time edits and must not be rerun on the finished tree.

### menu-timeout

Source. `README.md`

Ten-second volume / playlist inactivity timeout — LE base

Volume (VOL) and playlist browsing (STATIONS) now return to PLAYER after ten seconds without relevant interaction. Entering either menu, adjusting volume, navigating the playlist, or re-requesting the active menu restarts its timer. Volume redraws outside VOL and playback title/clock/IP updates do not extend it. Leaving the menu cancels the timer; expiry returns to PLAYER without selecting the highlighted playlist entry or issuing a playback command.

The timer is owned and checked by the display task, after input handling and before display flush. It switches the page directly, avoiding dependence on the audio task's periodic timer check or insertion of a return event into a full display queue. It uses unsigned elapsed milliseconds to handle wraparound, adds only a small state object, and adds no task, allocation, or blocking delay.

The old 3-second volume and 30-second playlist scheduling calls were replaced. Legacy return timers are canceled on mode transitions/menu activity, and their shared deadline is now atomic with a compare/exchange claim when expiring. Other legacy timed dialogs, including numeric station entry, retain their prior durations.

Validation: compile-time checks cover initial idle state, the exact 10-second boundary, activity reset, cancellation, activity at millis zero, and millis rollover. Syntax-only checks cover the actual new Display helper methods, TimeKeeper constructor and return-timer methods with platform declarations; structural checks verify integration and preserved line endings. No full firmware build or device test was performed.

Compile/upload firmware only. Test both menus idle for ten seconds, continued encoder navigation/volume changes extending the timeout, manually exiting before expiry, and volume/playlist changes while audio is busy. Confirm timeout returns to the player without changing the tuned station. Older volume-concept notes mentioning three seconds are superseded by this change.

Original edited files are in before; source changes are in changes.diff. The new helper is src/core/display_menu_timeout.h. One-time implementation scripts must not be rerun on the finished tree.

### mp3-psram

Source. `README.md`

### MP3 PSRAM working buffers

LE base: src/audioI2S/mp3_decoder/mp3_decoder.cpp.

Five workspaces (MP3DecInfo including compressed-data reservoir, HuffmanInfo, DequantInfo, IMDCTInfo and SubbandInfo) now use PSRAM when present: 23,068 bytes total on ESP32 (about 22.5 KiB), excluding allocator overhead. Four small control structures remain internal: 148 bytes total. Allocation sizes are fixed for both 192 and 320 kbps.

With PSRAM present, a failed PSRAM allocation does not fall back into internal RAM: existing allocation failure cleanup releases all partial allocations and reports failure. Without PSRAM, these buffers use internal RAM for board compatibility. Free/reset paths are unchanged. PCM output and I2S DMA placement, sizes and batching are unchanged.

Validation: ESP32 compiler syntax-only check of the actual modified decoder with Arduino/heap declaration stubs; static assertions verify workspace/control sizes. No firmware build, upload or hardware test performed. CPU overhead from PSRAM accesses must be measured after upload. Potential internal RAM recovery assumes all five buffers were previously internal, as preferred by the classic ESP32 allocator.

The preceding live check confirmed Danubius 320k, MP3 320 kbps, 44.1 kHz/16-bit. Free internal 8-bit heap fluctuated between approximately 17 and 34 KB during read-only diagnostics. Those snapshots are not controlled before/after benchmarks. Last Ogg/FLAC counters in diagnostics were retained and do not describe the active MP3 session.

### neopixel

Source. `README.md`

### NeoPixel lighting in LE base

Implemented in `<project-root>\yoradio_LE_v01\yoRadio`.

`myoptions.h` defines:

```cpp
#define NEOPIXEL_PIN 255
#define NEOPIXEL_COUNT 1
#define NEOPIXEL_INITIAL_COLOR 0x808080UL
```

Color is packed RGB (`0xRRGGBB`), initially 128 per channel. GPIO 255 leaves hardware unconfigured and compiles out the Adafruit driver object and LED allocations. Set an unused output GPIO and strip count to enable hardware; the default strip protocol is GRB/800 kHz. Avoid pins already assigned to other peripherals or the status LED.

Player and System settings have a color picker, hex entry, Apply, Off and Default. All pixels receive one color. Web callbacks only publish the requested color; the main loop performs hardware output when the color changes. There is no animation task or continuous LED refresh.

A valid saved color overrides the define after restart. Default selects the compile-time initial color. EEPROM writes occur after editing settles for 1.5 seconds; successful saves are reported to browsers. A versioned/checksummed 10-byte record uses the existing `_unusedText1` slot, preserving config layout and version. Factory defaults invalidate that record.

The enabled driver checks available internal memory before allocation with a 32 KiB reserve and an estimate for Adafruit's IDF5 RMT symbol buffer. This is an allocation-time check, not a guarantee of later Wi-Fi/audio memory availability. Larger strips require device testing. Hardware output is sent only on initial setup or a color change.

Upload the updated firmware and web assets from `data/www` (script.js.gz, style.css.gz, player.html.gz, options.html.gz). Cache tags have been changed to `le01-neopixel1`.

Validation: Node JavaScript syntax check; Node VM tests of actual new UI functions; ESP32 compiler syntax-only checks of the new module with GPIO 255 and GPIO 12, the latter using the installed Adafruit NeoPixel header; compile-time color parsing, EEPROM record round-trip/corruption and save-delay rollover checks. Module checks use declaration stubs for firmware services. No firmware build, upload or hardware test was performed, as requested.

`integrate.py` is a one-time implementation script and must not be rerun. `prepare_checks.py` can refresh the syntax harness. Backups are in `before` (for files edited more than once, the backup may include an earlier part of this change).

### neopixel-dropdown

Source. `README.md`

### NeoPixel dropdown

LE player now places a native button with a small RGB LED-package SVG immediately right of EQ. Circular buttons use the existing theme, and the row flexes without wrapping in SD/radio layouts. A dropdown overlay shares EQ placement and theme colors, with a color picker, hex field, RGB sliders, swatch, status, Off, Default and Accept. The old details element below the performance row is removed. System settings remain free of NeoPixel controls.

Opening either panel closes the other; closing EQ this way flushes pending EQ edits. RGB/picker input previews locally and sends the existing color command on release/change; hex uses Apply. EEPROM behavior and firmware NeoPixel code are unchanged. No new firmware tasks or buffers. Assets and embedded script/style cache tags use le01-ledmenu1.

Validation: Node syntax check and VM tests of actual functions passed (panel switching, EQ flush, ARIA, channels/hex, validation, color/off/default commands, save status, active edit preservation, disconnect). Unique HTML IDs, icon order, absence of old details/settings control and gzip round trips verified. CSS uses flex shrinking, fixed gaps and aspect ratio to fit the row at small widths. Visual browser preview could not be completed because browser security disallowed the local file URL; no alternate browser route was attempted. preview.html is a local mock only, not a firmware asset.

User compiles/tests and uploads updated player.html.gz, script.js.gz and style.css.gz. Reboot after asset upload to rebuild the PSRAM asset cache and refresh the browser. The embedded cache tag is in src/core/netserver.h. No device settings were changed during this task. implement.py is one-time and must not be rerun.

### neopixel-picker

Source. `README.md`

### Inline NeoPixel color picker

Replaced the three RGB sliders in the LE player dropdown with an inline saturation/brightness color field and rainbow hue selector. Existing native color swatch, hex Apply, Off, Default, Accept, theme and backend EEPROM behavior remain. Palette supports touch/pointer capture and keyboard arrows (Shift for larger steps). Pointer/hue input previews locally and commits on release/change. No external picker library or firmware memory allocations introduced.

Node syntax check and actual-function VM checks passed: 4096 RGB/HSV round trips, pointer corners/drag/commit, hue changes, keyboard, native picker/hex sync, commands, saved status and disconnect. Unique HTML IDs, removal of RGB slider controls and gzip round trips verified. No browser visual or firmware/hardware testing performed. Cache tag updated to le01-ledpicker1.

Upload changed player.html.gz, script.js.gz and style.css.gz, reboot to rebuild PSRAM asset cache and refresh browser. Embedded asset cache tags are in src/core/netserver.h. User compiles/uploads/tests. implement.py is a one-time script.

### neopixel-picker-open

Source. `README.md`

### Always-open NeoPixel color picker and default feedback

LE player uses an inline full-spectrum color field with white above and black below. Removed the separate Hue slider and browser-native popup swatch; the dropdown opens directly onto the color field. Hex Apply, Off, Default and Accept remain. Compiled initial RGB/hex now appears in the panel from the backend initial field. Default/Off force the next state update even if the palette still has focus, correcting browsers where clicking a button does not transfer focus.

Read-only live state confirmed current and compiled initial color #00323D, RGB 0,50,61; myoptions.h agrees. Default restores the compiled NEOPIXEL_INITIAL_COLOR; EEPROM stores the chosen current color for restart. No backend behavior was changed and no LED commands were sent during testing.

Validation: Node syntax and actual-function VM checks passed, including 4096 color round-trips, spectrum pointer selection, keyboard, hex, commands, focused-picker Default refresh, firmware-default text, saved state and disconnect. Unique IDs, no native color popup/Hue control and gzip identity verified. No browser visual or firmware compilation/hardware testing performed.

Upload player.html.gz, script.js.gz, style.css.gz, reboot to rebuild PSRAM asset cache, then hard-refresh browser. Existing firmware already supports this UI; recompilation is required only to change compile-time NeoPixel defines (or adopt the optional embedded asset cache-tag update). Cache tag le01-ledpicker2. One-time implement.py must not be rerun.

### oled-studio-volume

Source. `README.md`

Studio OLED volume popup — selected concept B with IP

Implemented in `<project-root>\yoradio_LE_v01\yoRadio`, for the 256×64 SSD1322 OLED only.

The volume screen now has a compact speaker icon, OUTPUT LEVEL heading, large right-aligned percentage, 32 horizontal segments, 0/100 endpoint labels, and the current unit IP centered in the bottom footer. At zero volume the heading reads MUTED. The footer is present even with HIDE_IP enabled for the normal player page. It uses WiFi.localIP() at draw time and redraws on NEWIP.

The popup uses an isolated empty pager page so existing scrolling titles, number decorations and shared footer widgets cannot overwrite it. It returns to the player after the existing three-second idle interval. Existing coalesced volume updates and display flush limiting remain in place. Playback layout and other dialog/display types are unchanged.

The renderer reuses the existing framebuffer and Robo14 digit font. It allocates no heap memory while drawing, adds no task, and creates no framebuffer or bitmap cache. Only one small empty Page and its pager-list entry are added during display setup. A pre-setup volume request is ignored until that page exists. Drawing occurs on the existing display task.

Validation: actual Robo14 glyph metrics were checked for every numeric percentage 0..100 to ensure the large readout stays above the divider and clear of the heading; the worst-case IPv4 footer, bar and endpoint positions were checked against 256×64 geometry. Syntax-only/template and compile-time percentage/segment-bound checks passed. No full firmware build, upload or OLED hardware test was performed.

Compile/upload firmware only; no web assets changed. Test 0%, 48%, 100%, rapid encoder adjustments, IP visibility, the three-second return, and switching to other dialogs. The concept rendering is an enlarged visual guide rather than a pixel-exact screenshot; actual glyphs and icon strokes follow the firmware's available fonts and pixel grid.

Files: src/core/display.cpp, src/core/display.h, and new src/displays/widgets/studio_volume.h. Original files are in before; source changes are in changes.diff. One-time implementation scripts must not be rerun against the finished tree.

Preview saved as [B-studio-meter-with-IP.png](B-studio-meter-with-IP.png), generated using the built-in image generator with the original B concept as edit target.

Edit prompt:
Edit this OLED volume popup concept. Preserve concept B's grayscale studio-meter design, bezel, speaker icon, OUTPUT LEVEL heading, 48% readout, divider, segmented bar, 0 and 100 endpoint labels, composition and monochrome pixel aesthetic. Add the unit IP address centered along the bottom footer, between the existing 0 and 100 endpoint labels. Exact footer text: 'IP 192.0.2.1'. Use a small crisp gray pixel font, readable on a 256x64 OLED, with clear breathing room and no overlap with the segmented bar or endpoint labels. Change the presentation heading above the device to 'B — STUDIO METER + IP'. Keep the new text inside the illuminated display. No other changes, no color, no extra icons.

### oled-volume-concepts

Source. `README.md`

Design exploration. See the later implementation and fix notes for deployed behavior.

OLED volume popup concepts

Generated with the built-in image-generation tool as enlarged grayscale design previews for the LE base's 256×64 SSD1322 OLED. These are concept renderings, not pixel-exact firmware screenshots. No firmware source was changed. A selected layout would be adapted to the exact pixel grid, available fonts, and redraw timing.

- [A — Minimal slider](A-minimal-slider.png): strongest distance readability, large percentage, thin continuous bar.
- [B — Studio meter](B-studio-meter.png): segmented hi-fi equipment appearance.
- [C — Now-playing overlay](C-now-playing-overlay.png): retains station/track context above a compact volume pill. Recommended direction for a less intrusive volume interaction.

Prompt set used with the built-in generator:

A:
Use case: ui-mockup. Generate one polished OLED radio volume popup concept presentation, labelled 'A — MINIMAL SLIDER' outside the screen. A straight-on, very wide 256 by 64 pixel SSD1322 monochrome grayscale OLED screen, exact 4:1 illuminated display aspect ratio, enlarged cleanly to show its pixel-level design. This is a practical embedded UI design preview, not a futuristic touchscreen. White and medium-gray pixels on perfectly black screen only, no colored pixels, no blue or green tint, no shiny reflections, no perspective. Restrained charcoal bezel on a neutral near-black studio background. Inside the display: a tiny crisp outlined speaker icon at upper left next to compact label 'VOLUME'; a large beautifully spaced but clearly pixel-renderable '48' at right with a smaller '%' next to it. Below, a single long low-profile horizontal slider spanning most of the width, a softly rounded white filled portion exactly 48% of the track, subtle medium gray remainder, a small round white thumb at the fill edge. Generous negative space and excellent typographic hierarchy. Small faint 'BLUESWAVE RADIO' text near top right/center only if it does not conflict with volume number. All glyphs must be realistically legible at 256x64, no tiny decorative illegible text. The illuminated screen should be 1024x256 pixels when presented at 4x scale inside a large balanced landscape canvas. No additional panels, no alternate versions within this image. Precise clean industrial design concept, no rainbow gradients, no giant circular dial.

B:
Use case: ui-mockup. Generate one premium, restrained embedded radio OLED volume popup presentation, labelled 'B — STUDIO METER' in the space above the screen. A straight-on 256x64 SSD1322 grayscale OLED display in an understated dark charcoal bezel; exact 4:1 illuminated screen aspect ratio. Display it enlarged, crisp realistically pixel-renderable graphics, white and medium-gray on pure black ONLY. No colored light, no perspective, no reflections. This concept should look like refined professional hi-fi equipment: small 'OUTPUT LEVEL' label at top left, a compact speaker glyph to its left; large elegant pixel digits '48' with a small '%' at top right. Below, a single long segmented horizontal volume meter with 32 equally spaced narrow rectangular segments, each equally tall, precisely 15 filled white segments and 17 dim gray outlined segments, indicating 48% volume. No rising bar heights: this is a volume control, not a spectrum analyzer or live VU meter. Tiny endpoint labels '0' and '100' only beneath the ends if readable, not decibels. Minimal gray thin divider, generous black negative space. Keep the screen practical at 256x64, typography sharp and legible, no busy decorations or tiny unreadable annotations. A single concept in the image, no extra panels. Compose on a near-black neutral background with generous margins, matching a clean industrial product design mood.

C:
Use case: ui-mockup. Generate one sophisticated compact volume-overlay concept for a real 256x64 SSD1322 grayscale OLED radio display. Label the presentation outside the screen 'C — NOW-PLAYING OVERLAY'. Straight-on front view, exact 4:1 illuminated screen aspect ratio in a slim neutral charcoal bezel, on a dark neutral background. Screen pixels ONLY white, medium gray, and black. No color tint, no shiny reflections, no perspective. Keep the current radio context visible in the top third: a crisp modest 'BLUESWAVE RADIO' at upper left and tiny legible 'FLAC' at upper right. Under that, a faint single-line track title 'Artist — Song title' in gray. The lower two thirds contains a wide subtly outlined rounded volume pill: small speaker icon left, an elegant thin horizontal progress bar in the middle filled to 48%, and clear bold '48%' on the right, all inside the pill. This is a minimal, restrained overlay rather than a full-screen takeover. Crisp practical 1-2 pixel outlines and pixel-compatible sans-serif glyphs, generous spacing, no drop shadows within the screen, no fake blur, no tiny unreadable technical numbers. The pill should use a black interior with a dim-gray outline; the filled progress bar and number should be white. A single clear concept only, no extra screens or alternate variants. Keep all interface details plausible and readable at 256x64. Enlarged cleanly for evaluation as a polished industrial UI concept rendering.

### oled-volume-fix

Source. `README.md`

OLED volume rendering fixes — LE base

Both reported artifacts have identified code causes:

1. Alternating incomplete outline tops/bottoms. SSD1322 stores two grayscale pixels per byte. drawFastHLineInternal used one clear mask based on the line's starting x for every pixel. When a line began on an odd column, later pixels could clear a neighbor that had just been drawn. The volume segments use a seven-pixel pitch, so start-column parity alternates, matching every second outline being damaged. Filled rectangles use the correct vertical-line routine, explaining why those appeared intact.

   Horizontal lines now choose the correct nibble independently for each pixel and preserve the other pixel in its byte. This fixes the driver rather than changing bar spacing or hiding the missing edges.

2. Lower-right black patch. BitrateWidget::_draw called _clear before checking _active. Periodic bitrate/format updates therefore erased the badge rectangle even while its player page was inactive. The visibility/lock guard now runs before any clear or drawing. SliderWidget had the same guard ordering and was corrected too; normal active zero/unknown-value badge clearing remains supported.

No additional framebuffer, task, heap allocation, animation or audio changes were introduced. The 10-second menu timeout and IP footer remain intact.

Validation: compile-time checks cover odd/even horizontal line starts, widths 1..9, all 16 grayscale values, and preservation of both untouched neighboring nibbles. Structural checks verify that inactive/locked widget guards precede clearing. Syntax-only checks cover the actual changed driver/widget methods with platform declarations. No full firmware build, upload or OLED hardware test was performed.

Compile/upload firmware only. Test low volume with many empty segments, 0%/100%, the lower-right bar/footer while bitrate updates occur, and return to the player page to confirm its codec badge redraws normally.

Changed existing files: src/SSD1322/SSD1322.cpp and src/displays/widgets/widgets.cpp. New helper: src/SSD1322/packed_pixel.h. Original files are in before; changes are in changes.diff. One-time implementation scripts must not be rerun against the finished tree.

### opus-streaming

Source. `README.md`

Ogg Opus streaming has been added to the active LE firmware at:
`<project-root>\yoradio_LE_v01\yoRadio`

Implemented:
- Mono/stereo mapping-family-0 Opus, 48 kHz / 16-bit output; CELT, SILK and hybrid kernels imported from the existing local yoRadio source with copyright notices retained.
- Shared incremental Ogg packet reader, including continued packets and sequential chained streams; no duplicate Ogg/page buffers.
- All four Opus packet packing codes, CBR/VBR, padding and a 120 ms duration bound.
- OpusHead pre-skip and output gain, end granule trimming, and OpusTags artist/title metadata (including padded comment packets).
- Four-character OLED `OPUS` badge, web `Opus` format, existing one-second bitrate measurement, and Opus current/peak PSRAM counters in diagnostics.
- `.opus` URLs and Opus MIME aliases route through Ogg detection.
- Decoder state, temporary arrays, packet plan and frame PCM use PSRAM only. No fallback to internal RAM on allocation failure. SILK state is allocated on demand; the frame buffer grows only as required. Existing batched I2S output and halved DMA settings are preserved.
- Decoder state is freed on stop, failed decode and codec changes in chained streams; existing player recovery handles a fatal decoder error.

Validation: syntax-only checks of the three decoder translation units with the installed Xtensa toolchain and small platform declaration stubs; compile-time assertions exercise packet packing, padding, duration bounds, all 32 TOC configurations and malformed/truncated headers. No firmware binary, upload or radio settings were changed. Full Arduino compilation and device tests are left to the user.

Limits to test: multichannel mappings are rejected. The reused kernel port has no CELT packet-loss-concealment entry point; zero/one-byte DTX frames emit timed silence. Redundant transition data is excluded from hybrid entropy decoding, but transition crossfades/redundancy audio are not implemented. Hardware sound quality, mode switching, CPU usage, and RAM/PSRAM usage have not been measured. Test a known Opus station, switching to/from other codecs, metadata, web responsiveness and diagnostics before relying on it.

Original edited files are in `before`; changes to existing files are in `integration.diff`. New decoder files are under the LE base's `src/audioI2S/opus_decoder`.

The import/integration helper scripts record the implementation process; they are not repeatable migration scripts and must not be rerun against the finished tree.

### volume-speaker-fix

Source. `README.md`

### Studio volume speaker correction

The agreed B rendering uses a hollow speaker outline and two white rounded wave contours. The original implementation used a filled rectangle/triangle and angular strokes with a dim outer wave. Replaced only this glyph in the LE studio_volume.h renderer with a hollow silhouette and finer pixel-grid wave contours. Zero volume retains a mute cross. Title, percentage, meter, IP footer and timeout are unchanged. No new buffers, tasks or dynamic allocations.

speaker.png and muted.png are enlarged deterministic previews of the actual drawLine coordinates. Checked hollow interior and clearance from the title; visually inspected both previews. Existing renderer syntax/compile-time percentage-bound checks passed using a declaration-only Canvas. No firmware build, upload or OLED hardware test performed. User compiles and tests; no web assets required.

### web-le-original-resized

Source. `README.md`

### Original resized teal logo

Replaced vector approximation with the actual supplied LE Teal Logo icon.png, resized directly from 512x512 to 128x128 RGBA using Lanczos. Preserves original color grading, texture and transparency through ordinary resampling; no recoloring/tracing/gradient recreation. PNG losslessly embedded in the SVG wrapper for existing frontend compatibility. ViewBox scaled by exactly 1/4 to preserve previous displayed size and positioning. No external image request.

Validated XML, exact embedded PNG bytes, decoded pixel equality with resized original, gzip round trip, viewport equivalence and compressed size below 12 KB. Original PNG unchanged. No firmware/script changes or device upload performed. User uploads only data/www/logo.svg.gz and reboots/hard-refreshes to renew cache.

### web-le-original-small

Source. `README.md`

### Smaller original teal logo

Backed up the previous live-workspace asset byte-for-byte as logo-128-backup.svg.gz (10657 bytes), SHA256 2306a9ce03b527852b1a4adda313ef7178aaa15abbf06b93b7d16a861545eb1b.

Cropped only spare transparent margins from the original supplied PNG and resized its artwork to 63x80 RGBA using Lanczos. Preserved original colors/shading and PNG alpha; no palette quantization. SVG viewport adjusted proportionally so displayed size/position stay the same. New logo.svg.gz: 6722 bytes. Original source PNG unchanged.

Verified backup hash, valid SVG XML, exact embedded PNG and gzip round trips. No firmware changes or device upload performed. User uploads only LE data/www/logo.svg.gz. To restore, copy logo-128-backup.svg.gz over that file, keeping destination name logo.svg.gz.

### web-le-teal-fix

Source. `README.md`

### Teal logo/web loader repair

Replaced the previous 102943-byte compressed embedded-PNG logo with a 662-byte gzipped standalone vector. Silhouette and hole traced from the supplied teal artwork at 0.5-pixel simplification, solid teal fill. Original PNG unchanged. Rendered and visually inspected.

Read-only diagnostics: boot 95 still running; internal 8-bit free 8384 bytes, largest block 1716 bytes; valid cached web assets zero; web requests deferred/rejected 37; logo GET returned 503. These show serving/memory pressure, not proof the logo alone caused all pressure. No settings or playback changed.

All five header logo loaders now check HTTP status/SVG validity, catch failures, always hide spinner and run page continuation. Node syntax and actual-helper tests passed for success, 503, network failure and invalid SVG. XML validity and gzip/source identity passed.

User uploads data/www/logo.svg.gz and script.js.gz, reboots to rebuild the invalidated PSRAM asset cache, then hard-refreshes. No firmware recompilation needed for assets; optional embedded script cache tag updated. If uploads fail under current memory pressure, user can stop playback first. New assets have not been tested on the device.

Recovery completed: user explicitly authorized direct upload. POSTed logo.svg.gz and script.js.gz to /webboard; each returned 302 success. GET verified exact decompressed contents. Sent reboot=1, verified boot 96, 12 valid PSRAM-cached web assets, zero deferred/rejected requests, 69928 bytes free internal 8-bit heap and largest block 65524 at 14 seconds uptime. Root, variables.js, player.html, script.js, style.css and logo.svg returned HTTP 200. Live browser verified LE logo, full 28-station playlist, controls and updating CPU/RAM statistics. Playback remains stopped after upload (firmware uploader stops it); no station or LED settings changed.

### web-le-teal-gradient

Source. `README.md`

### Compact graded teal LE logo

Added a horizontal three-stop teal gradient sampled from the original supplied PNG's opaque pixels (median RGB in left, center and right bands: 11,154,167; 22,183,183; 39,221,202). This approximates the original grading using vector colors, without embedding a raster. Preserved viewBox, logo aspect ratio and existing CSS dimensions. Coordinates quantized from 0.1-pixel precision to integer source coordinates, at most 0.5 source-pixel rounding (<0.1 displayed pixel at current header height), to keep the gradient asset no larger than the prior 662-byte gzipped logo.

Verified valid SVG XML, unchanged viewBox, no embedded images and gzip round trip. No firmware or JS changes. Only data/www/logo.svg.gz changes. Original artwork remains untouched.

### web-le-teal-logo

Source. `README.md`

### Teal LE web header logo

Replaced the LE base data/www/logo.svg.gz with an SVG wrapper embedding the original LE logo/LE Teal Logo icon.png byte-for-byte, preserving its original teal colors and alpha. The SVG viewBox trims spare transparent margins while preserving aspect ratio. Existing header dimensions and fetching remain unchanged. Other pages using the same shared logo also receive the LE artwork.

Verified valid SVG XML, exact embedded PNG round trip and gzip round trip. No image modification, external asset dependencies, firmware compilation/upload or browser verification performed. User uploads logo.svg.gz, reboots to rebuild PSRAM asset cache and hard-refreshes browser. Firmware recompilation is unnecessary.

### web-le-teal-shading

Source. `README.md`

### LE teal grading correction

Original artwork has a brighter upright with a darker overlapping e section, each graded differently. A single whole-logo gradient misses that seam. Replaced with two separately fitted three-stop diagonal gradients, using source opaque RGB samples and least-squares fitting. Shared vector mask clips the e section and preserves the inner hole. Namespaced IDs avoid existing UI SVG ID collisions. Cubic contour representation keeps the compressed asset below the prior 630-byte version; viewBox and displayed dimensions remain unchanged. No raster embedded; original PNG untouched.

Approximation, not a pixel-identical raster reproduction: fitted color RMS error on opaque interior fell from about 12.94 to 5.36 RGB levels against source; simplified curved silhouette overlaps the source mask by about 98.2%. comparison.png shows original and mathematically rendered gradients. PNG noise/texture is intentionally absent from the vector.

Verified XML, unique-prefixed SVG references, gzip round trip and compressed size <=630 bytes. No device upload or firmware changes performed. User uploads only data/www/logo.svg.gz then reboots/refreshes as needed for PSRAM/browser cache.

### web-sample-rate

Source. `README.md`

Web playback format status — LE base

The player status now renders `FLAC:1350kb/48kHz/24bit` without spaces. Fractional rates retain their value, e.g. `44.1kHz`, `88.2kHz`, and `176.4kHz`. Bit depth is effective playback precision: the existing 16-bit path shows 16bit, and the 24-bit path carried in 32-bit I2S slots shows 24bit. It does not label the padded slot width as 32-bit source audio. Unknown/unsupported backend values show `-`.

The BITRATE WebSocket message includes sample rate and depth from atomic playback snapshots. The bitrate callback also recognizes rate/depth changes when kb/s is unchanged. The existing three-second live-bitrate cadence and one-second CPU/memory refresh are retained. The status layout wraps whole items on narrow screens.

Changed firmware sources: Audio.cpp/AudioEx.h, core/netserver.cpp, core/netserver.h, core/audiohandlers.h.
Changed filesystem assets: data/www/player.html.gz, script.js.gz, style.css.gz. Compile/upload the firmware and install the updated web assets using the project's normal web-file upload/filesystem workflow. Then hard-refresh the browser so the updated embedded script/style URL and player fragment load. No device files or settings were changed during implementation.

Validation: the Node test executes the actual frontend WebSocket handler against the updated HTML for 44.1/48/88.2/96/176.4/192 kHz, 16/24 bits, unchanged bitrate, and unknown values; all asserted text is space-free. Asset decompression/equality, preserved source line endings, cache tags and backend publication checks also pass. Full firmware compilation and device testing remain with the user.

Original edited files are in before; source/decompressed-asset changes are in changes.diff. One-time implementation scripts must not be rerun on the finished tree.

### web-teal-theme

Source. `README.md`

### Teal web UI palette

Changed only LE data/www/theme.css: accent color #25d4c3, active/fill #159f9a; old logo palette variables also teal; buffer indicator teal. Existing layout, CSS rules, font, scripts, artwork and behavior unchanged. White highlight text remains #ffffff; normal text remains #cccccc. Black/gray surfaces and black active-control text preserved. Dark text on active teal fill contrast: 6.46:1.

Original yellow/gold theme backed up byte-for-byte as theme-yellow-backup.css. Verified all unmodified CSS variables and original line endings, with only six palette values changed. No firmware compilation, device upload or browser visual verification performed. User uploads only data/www/theme.css, reboots to rebuild PSRAM asset cache and hard-refreshes browser. No recompilation needed.

### web-uploader-teal-font

Source. `README.md`

### Embedded uploader teal palette and LE font

LE src/core/netserver.h emptyfs_html hard-coded yellow accents changed to #25d4c3. Added local LE WOFF font-face and body/control font inheritance, removed explicit Times submit font. Preserve light gray/white content, black background, layout and form actions/fields/scripts. Existing shared theme-color browser metadata also teal. Uploader keeps standalone fallback styling and Arial if web font is unavailable, so initial/recovery uploads remain usable without filesystem assets.

Checks: source contains no old yellow hex or Times override, light text unchanged, uploader form/scripts byte-identical, original CRLF count retained. No firmware compilation/upload performed. This page is compiled PROGMEM markup, so user must compile and upload firmware; theme.css alone cannot change it. Existing /www/le-roman.woff provides the LE font (upload that asset if missing).

### widget-visibility

Source. `README.md`

Shared widget visibility audit — LE base

The original inactive codec-badge clear was shared by all pages, so it could erase its player-screen rectangle while the playlist, dialogs or screensaver were shown too. The preceding badge fix already protects those pages. The horizontal-line nibble fix likewise applies to all SSD1322 drawing, not only volume outlines.

The broader audit found additional paths:
- Text, number and scrolling-text setters checked active state but did not consistently check locked state. In particular, a locked RSSI widget can remain on the shared dialog footer and receive periodic updates during a firmware-update dialog.
- Some fill/clock/progress and playlist entry points did not consistently honor both visibility and lock state.
- Optional framebuffer-backed clock/scroll resets could clear the physical display while their widget was inactive. This optional RGB-display path does not run on the current SSD1322 configuration, but used the same shared widget code.

Changes in the LE base guard those setter/draw/loop entry points, preserve model text/value updates while hidden, and allow hidden optional framebuffer resets to release/rebuild memory without clearing the current foreground page. The alternate VU loop also now requires both active and unlocked state before invoking its drawing method. Explicit clearing used for normal page transitions, moves and locking a visible widget is preserved.

No additional framebuffer, task, persistent widget state or audio changes were introduced. The volume IP footer, 10-second menu timeout and prior pixel/badge fixes remain.

Validation: source checks verify visibility/lock guards across widget types and ordering before badge/slider clears. Focused syntax-only checks cover the actual changed text/number/fill/progress/clock methods, prior badge/slider/driver methods and the optional framebuffer API. Existing compile-time grayscale pixel regression checks remain passing. This is a source audit, not a hardware test of every menu/display family. Full firmware compilation and device tests remain with the user.

Compile/upload firmware only. Exercise playlist, volume, numeric station entry and available dialogs while bitrate, title, RSSI and clock updates continue in the background. Return to playback and confirm values accumulated while hidden appear normally. No web assets changed.

Original edited files are in before; changes are in changes.diff. Updated files: src/displays/widgets/widgets.cpp, widgets.h and src/displays/tools/psframebuffer.h. One-time implementation scripts must not be rerun against the finished tree.

### handoff

Source. `handoff.txt`

Historical Vorbis work. The active firmware rejects Ogg Vorbis.

Vorbis streaming implementation: yoRadio LE
Base: <project-root>\yoradio_LE_v01\yoRadio

Added:
- Packet-level fixed-point Vorbis decoder adapted from the local ESP32-audioI2S decoder.
- Existing incremental Ogg receiver and chained-stream reader reused.
- Mono/stereo Vorbis, 8-48 kHz, decoded to the existing 16-bit PCM buffer.
- Codebooks, overlap, transform work and large residue scratch: PSRAM only.
- No separate Vorbis Ogg/page buffer or separate output PCM buffer.
- Existing 16 KB packet storage reused; exceptional packets grow in PSRAM up to 65535 bytes.
- ARTIST/TITLE comments parsed without heap allocation; existing ICY metadata retained.
- OLED badge VORB; web format Vorbis. Existing AAC+ web format omission also corrected.
- Existing mono/stereo batched I2S output, EQ and visualizer taps retained.
- Vorbis decoder PSRAM counters and generalized Ogg diagnostics.
- Decoder state cleaned up on stop, station change, setup failure and chained stream.

User validation:
Compile and upload the LE sketch. Begin with a known Ogg Vorbis radio stream and VU mode.
Check title/badge, CPU load, internal RAM, Vorbis PSRAM usage, starvation and I2S counters.
Then compare FFT mode, station switching back to AAC/FLAC, and chained title transitions.

Limits:
No Opus decoder or SD .ogg scanner added. Setup/audio packets capped at 65535 bytes;
codebook vector dimensions <=255 and entries <=32767 (imported fixed-point representation).

Validation performed: source review and lexical delimiter checks only.
No compiler, upload, device test or playback/settings changes performed by the assistant.

### before-VU_DB_SCALE

Source. `before-VU_DB_SCALE.md`

### VU meter dB scale

The SSD1322 VU view now uses independent left/right RMS levels over 50 ms windows of decoded 16-bit PCM. The window mean is removed before calculating RMS, so a DC offset does not fill the bars. Mono is shown identically on both bars. This is a fixed digital dBFS meter, with no automatic reference adjustment. It measures the decoded signal before output volume adjustment; it is not an analog calibrated VU meter.

The range is -60 to 0 dBFS across all 216 horizontal pixels (217 widths including empty). Each pixel is 60/216 = 0.277778 dB. Width is rounded to the nearest pixel and clamped. Scale labels at 0/54/108/162/216 pixels are -60/-45/-30/-15/0. RMS reference is 32768, so a full-scale sine reads approximately -3.01 dBFS (205 pixels). Full-scale alternating samples can reach 216 pixels. Signals at or below -60 dBFS and silence give zero width. The last pixel represents the rounded interval near 0 dBFS, not a clipping detector.

The original L/R layout, checkerboard fill, fonts, colors, bar geometry, attack/decay, and falling peak-marker behavior are retained. The peak markers track the maximum measured RMS width with the original decay; they are not instantaneous sample-peak or true-peak indicators. Only the five percent labels changed to dB values. The previous inverted, automatically referenced VU reading and its artificial silence threshold are bypassed for this SSD1322 VU view. Other legacy meter consumers retain their existing code.

The existing PCM callback now also feeds a constant-memory RMS accumulator. It consumes full frames across callback boundaries without mixing stereo channels. Rate/channel changes and input gaps over 250 ms discard partial windows. Missing completed measurements older than 250 ms read as zero; the existing renderer then fades toward silence. The Visualizer switch disables measurement and resets its state. Publication uses a short ESP32 critical section; floating-point RMS/log calculations run only when a measurement window completes, outside the critical section. No stream, decoder, FFT, or DMA buffers were allocated or resized.

myoptions.h, Audio.cpp, AudioEx.h, widgets.h and spectrum_levels.h are byte-identical to their pre-change versions. DSP_HSPI remains false. The enlarged buffers, existing VU/FFT selector, 2048-sample FFT processing, web assets, and persisted settings are unchanged. No web files need uploading for this change.

Validation: the new helper passed an ESP32 compiler syntax-only check with a minimal Arduino timing/critical-section stub. Numerical model checks cover scale anchors, all 217 width states, sine waves at multiple sample rates, DC/silence, mono/stereo level behavior, full-scale input, and callback/window boundaries. Hash/source checks verify protected files and FFT code, and unchanged VU rendering geometry/decay. This is not a full Arduino build or device test. The owner will compile and upload; verify quiet/loud material, stereo separation, silence, and switching between VU and FFT on the radio.

Pre-change snapshots, numerical checks, and results: <local-workspace>\vu-db.

## Local firmware patch index

Folders below include implementation scripts, source snapshots, or patch files. An indexed experiment may have been replaced or rolled back.

- **aac-plus**. Patches `aac_decoder.h.diff`, `Audio.cpp.diff`
- **aac-unified**
- **allocation-websocket-cleanup**
- **audio-init-fix**
- **audio-ring-empty-fix**
- **automatic-dst**
- **automatic-stream-recovery**. Patches `src_audioI2S_Audio.cpp.diff`, `src_core_player.cpp.diff`, `src_core_player.h.diff`, `src_core_restart_diagnostics.cpp.diff`
- **badge-clear-fix**
- **batched-i2s**. Patches `Audio.cpp.diff`, `AudioEx.h.diff`
- **codec-badge-layout**
- **cpu-load-diagnostics**
- **dedicated-receiver**. Patches `Audio.cpp.diff`, `AudioEx.h.diff`
- **disable-auto-standby**
- **dma-half**. Patches `Audio.cpp.diff`
- **embedded-pages-teal**. Patches `change.diff`. `Notes`
- **encoder-buttons-fix**. Scripts `check-inputs.py`
- **encoder-menu-routing**. Scripts `check-routing.py`
- **eq12-post-meter**. Scripts `check-eq-meter.py`, `coefficient-model.py`
- **eq6-rollback**
- **eq7-review**. Patches `Audio.cpp.diff`, `AudioEx.h.diff`, `commandhandler.cpp.diff`, `config.cpp.diff`, `main.cpp.diff`, `netserver.cpp.diff`, `player.cpp.diff`
- **fft-2048**. Patches `changes.diff`
- **fft-band-magnitude**
- **fft-bar-response**
- **fft-core0-worker**. Scripts `check-worker.py`, `syntax-check.py`
- **fft-cpu1**
- **fft-direct-input**
- **fft-peaks**. Scripts `check-peaks.py`
- **fft-range-48**. Scripts `check-range.py`
- **fft-scaling**. Patches `scaling-changes.diff`
- **fft-shared-height**
- **flac-failure-packet-diagnostics**
- **flac-hires**. Patches `changes.diff`. `Notes`
- **flac-prediction-buffers**
- **flac-prefill-32k**
- **flac-rice-optimization**
- **flac-sync-recovery**. Patches `src_audioI2S_Audio.cpp.diff`, `src_audioI2S_ogg_flac.h.diff`
- **flac24**. Patches `changes.diff`. `Notes`
- **flac48-stability**. Patches `changes.diff`. `Notes`
- **flash-reduction**
- **he-aac-v2-probe**
- **hls-psram**. Patches `changes.diff`. `Notes`
- **hls-status-badge**. Patches `changes.diff`. `Notes`
- **http-response-psram**. Patches `change.diff`. `Notes`
- **icy-receiver**. Patches `changes.diff`. `Notes`
- **lazy-fft-allocation**. Patches `src_core_visualizer.cpp.diff`, `src_core_visualizer.h.diff`, `src_displays_widgets_widgets.cpp.diff`, `src_displays_widgets_widgets.h.diff`, `src_main.cpp.diff`
- **le-font-rename**
- **live-bitrate**. Patches `src_audioI2S_Audio.cpp.diff`, `src_audioI2S_AudioEx.h.diff`, `src_core_audiohandlers.h.diff`
- **logo-crisp-gradient**
- **lorincz-splash**. Scripts `build-splash-asset.py`
- **menu-timeout**. Patches `changes.diff`. `Notes`
- **meter-reference-compensation**
- **mp3-psram**. Patches `change.diff`. `Notes`
- **neopixel**. Scripts `integrate.py`, `prepare_checks.py`. `Notes`
- **neopixel-clean-labels**
- **neopixel-dropdown**. Patches `change.diff`. `Notes`
- **neopixel-icon-a**
- **neopixel-icon-a-larger**
- **neopixel-icon-thin**
- **neopixel-minimal-labels**
- **neopixel-picker**. Scripts `implement.py`. `Notes`
- **neopixel-picker-open**. Scripts `implement.py`. `Notes`
- **ogg-chain-support**
- **ogg-flac-danubius**
- **ogg-flac-pacing**
- **ogg-flac-packet-completion**
- **ogg-flac-titles**
- **ogg-network-pump**. Patches `change.diff`
- **ogg-nonblocking-http**
- **ogg-polling-reduction**. Patches `change.diff`
- **ogg-stage-timing**. Patches `change.diff`
- **oled-studio-volume**. Patches `changes.diff`. `Notes`
- **oled-volume-concepts**. `Notes`
- **oled-volume-fix**. Patches `changes.diff`. `Notes`
- **opus-streaming**. Patches `integration.diff`. `Notes`
- **recovery-v06**
- **rollback-web-stream-fix**
- **rssi-menu-guard**
- **segmented-vu**
- **segmented-vu-peaks**
- **settings-cleanup**
- **system-web-fonts**
- **tcp-window-investigation**. Patches `Audio.cpp.diff`, `restart_diagnostics.cpp.diff`
- **telnet-removal**
- **tls-psram-cleanup**. Patches `Audio.cpp.diff`, `AudioEx.h.diff`, `main.cpp.diff`, `restart_diagnostics.cpp.diff`
- **transport-investigation**. Patches `Audio.cpp.diff`, `AudioEx.h.diff`, `restart_diagnostics.cpp.diff`, `web_asset_cache.cpp.diff`
- **usb-logging-removal**
- **visualizer-load-fix**. Scripts `check-load-fix.py`
- **visualizer-redundancy-fix**. Scripts `check-redundancy.py`
- **volume-speaker-fix**. Patches `change.diff`. `Notes`
- **vorbis-streaming**. Patches `src_audioI2S_Audio.cpp.diff`, `src_audioI2S_AudioEx.h.diff`, `src_audioI2S_ogg_flac.h.diff`, `src_core_audiohandlers.h.diff`, `src_core_netserver.cpp.diff`, `src_displays_widgets_widgets.cpp.diff`, `src_displays_widgets_widgetsconfig.h.diff`
- **vu-bar-response**
- **vu-db**. Scripts `check-vu-db.py`
- **vu-equal-spacing**
- **vu-fft-selector**. Patches `selector-changes.diff`
- **vu-timed-peaks**. Scripts `check-peaks.py`
- **vu-tinyfont5-scale**
- **weather-removal**
- **web-diagnostics**
- **web-le-original-resized**. `Notes`
- **web-le-original-small**. `Notes`
- **web-le-teal-fix**. `Notes`
- **web-le-teal-gradient**. `Notes`
- **web-le-teal-logo**. `Notes`
- **web-le-teal-shading**. `Notes`
- **web-performance**. Scripts `implement.py`
- **web-review**
- **web-sample-rate**. Patches `changes.diff`. `Notes`
- **web-stream-fix**. Scripts `check-fixes.py`
- **web-teal-theme**. `Notes`
- **web-upload-diagnosis**
- **web-uploader-teal-font**. `Notes`
- **web-volume-percent**
- **widget-visibility**. Patches `changes.diff`. `Notes`

## Additional implementation records

- `eq7-backup-path.txt`
- `implement-live-bitrate.py`
- `implement_dst.py`
- `implement_flac_buffers.py`
- `implement_ogg_flac.py`
- `receiver-backup-path.txt`
- `remove_telnet.py`
- `remove_usb_logging.py`
- `remove_weather.py`
- `tcp32k-backup-path.txt`
