# LE AAC dependency

The original ESP32 archive is derived from Espressif esp_audio_codec 2.7.0, under the included LICENSE. It was partially linked with Xtensa section garbage collection rooted at the four direct AAC decoder entry points (open, decode, reset and close). The AAC-only object's malloc, calloc and realloc symbols were redirected to the LE decoder allocator hooks. The ESP32 heap supports standard free for both internal and external allocations.

The partial link also uses --wrap=ps_applied and retains the original ps_applied function. Its call references are routed through le_aac_observe_ps, which forwards all seven Xtensa arguments to the original function (renamed le_aac_ps_applied). This lets the firmware report actual Parametric Stereo synthesis.
