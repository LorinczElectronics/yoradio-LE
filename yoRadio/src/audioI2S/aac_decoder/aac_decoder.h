#pragma once
#include <stdint.h>

enum {
    AAC_FF_ADTS = 1,
    AAC_FF_RAW = 3
};

enum {
    ERR_AAC_NONE = 0,
    ERR_AAC_INDATA_UNDERFLOW = -1,
    ERR_AAC_NULL_POINTER = -2,
    ERR_AAC_INVALID_ADTS_HEADER = -3,
    ERR_AAC_INVALID_FRAME = -5,
    ERR_AAC_NCHANS_TOO_HIGH = -15,
    ERR_AAC_RAWBLOCK_PARAMS = -22,
    ERR_AAC_OUT_OF_MEMORY = -100
};

bool AACDecoder_AllocateBuffers();
void AACDecoder_FreeBuffers();
bool AACDecoder_IsInit();
int AACFlushCodec();
int AACFindSyncWord(uint8_t* input, int length);
int AACSetRawBlockParams(int copyLast, int channels, int rate, int profile);
int AACDecode(uint8_t* input, int* bytesLeft, short* output);
bool AACGetSBR();
bool AACGetParametricStereo();
int AACGetSampRate();
int AACGetChannels();
int AACGetID();
uint8_t AACGetProfile();
uint8_t AACGetFormat();
int AACGetBitsPerSample();
int AACGetBitrate();
int AACGetOutputSamps();
