#include "../core/options.h"
#if VS1053_CS==255
/*
 * Audio.cpp
 *
 *  Created on: Oct 26.2018
 *
 *  Version 2.0.5k
 *  Updated on: Aug 23.2022
 *      Author: Wolle (schreibfaul1)
 *
 */
#include "AudioEx.h"
#include "ogg_flac.h"
#include "ogg_icy.h"
#pragma GCC push_options
#pragma GCC optimize ("Os")
#include "hls_stream.h"
#pragma GCC pop_options
#include "flac_metadata.h"
#include "opus_decoder/opus_decoder.h"
#include <new>
#include <memory>
#include <atomic>
#include <lwip/opt.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include <lwip/priv/tcp_priv.h>
namespace {
// Diagnostic snapshots never dereference the PSRAM reader from the web task.
std::atomic<bool> oggActive{false};
std::atomic<bool> oggSessionSeen{false};
std::atomic<uint32_t> oggChains{0};
std::atomic<bool> oggEndedBeforeError{false};
std::atomic<uint32_t> oggBufferNow{0}, oggBufferMin{0}, oggPrefill{0};
std::atomic<uint32_t> oggStarvations{0}, oggDecodeMaxUs{0}, oggDecodeDuty{0}, oggFrames{0};
std::atomic<uint32_t> oggRemainderFrames{0}, oggLastRemainder{0};
std::atomic<uint32_t> oggSyncPacketsDropped{0}, oggSyncReconnects{0}; // Boot totals.
std::atomic<int32_t> oggLastDecodeError{0}, oggErrorBytesLeft{0};
std::atomic<uint32_t> oggErrorPacketSize{0}, oggErrorOffset{0};
std::atomic<uint32_t> oggErrorPrefix1{0}, oggErrorPrefix2{0}, oggErrorCrc{0};
std::atomic<const char*> oggStreamError{nullptr}; // Static error messages only.
std::atomic<uint32_t> oggExpectedSerial{0}, oggPageSerial{0}, oggPageSequence{0}, oggPageFlags{0};
std::atomic<uint32_t> oggSampleRate{0}, oggMaxBlockFrames{0};
std::atomic<bool> oggUsingTls{false};
std::atomic<uint8_t> oggBits{16}, i2sSlotBits{16};
std::atomic<uint32_t> oggIcyBytes{0}, oggRebuffers{0};
std::atomic<uint32_t> widePcmBytes{0}, i2sDmaBytes{0}, i2sRateHz{16000};
std::atomic<uint32_t> aacDecodeErrors{0}, aacResets{0}, aacRateChanges{0}, aacShortWrites{0};
std::atomic<uint8_t> oggCodec{0}, oggChannels{2}; // 0=unknown, 1=FLAC, 3=Opus
std::atomic<bool> hlsActive{false};
std::atomic<uint32_t> hlsPsramBytes{0},hlsSegments{0},hlsRetries{0},hlsRefreshes{0},hlsSkipped{0};
std::atomic<const char*> hlsLastError{nullptr};
std::atomic<bool> connectionActive{false};
std::atomic<uint32_t> connectionAttempts{0}, connectionFailures{0}, connectionTaskFailures{0}, connectionLastMs{0};
bool oggStarving = false; // Audio task only.
constexpr uint32_t OGG_RECEIVER_STACK_BYTES=6144;
constexpr UBaseType_t OGG_RECEIVER_PRIORITY=2;
portMUX_TYPE oggTimingMux=portMUX_INITIALIZER_UNLOCKED;
enum OggTimingStage { OGG_NETWORK, OGG_DECODE, OGG_OUTPUT, OGG_SERVICE_GAP, OGG_INPUT_WAIT, OGG_RECEIVER_WAIT, OGG_STAGE_COUNT };
struct OggStageTiming {
    // Audio/receiver counters share short critical sections; sockets, copying,
    // allocation and I2S never run under this lock.
    uint64_t elapsedUs = 0;
    uint32_t calls = 0;
    std::atomic<uint32_t> averageUs{0}, maximumUs{0}, wallPermille{0};
    void reset() {
        elapsedUs = calls = 0;
        averageUs.store(0); maximumUs.store(0); wallPermille.store(0);
    }
    void add(uint32_t us) {
        portENTER_CRITICAL(&oggTimingMux);
        elapsedUs += us; ++calls;
        if (us > maximumUs.load()) maximumUs.store(us);
        portEXIT_CRITICAL(&oggTimingMux);
    }
};
struct OggPlaybackTiming {
    OggStageTiming stages[OGG_STAGE_COUNT];
    uint32_t generation = 0, periodStart = 0, lastServiceExit = 0;
    bool haveServiceExit = false;
    uint64_t networkBytes = 0, pcmAudioUs = 0;
    uint32_t networkPolls = 0;
    uint32_t emptyPolls = 0, bodyReads = 0, lastBodyMs = 0, lastSocketProbeMs = 0;
    bool haveBody = false;
    uint64_t flacPacketBytes = 0, flacPacketAudioUs = 0;
    std::atomic<uint32_t> emptyPollPermille{0}, averageReadBytes{0}, largestPlaintext{0};
    std::atomic<uint32_t> bodyGapMaxMs{0}, requiredFlacKbps{0};
    std::atomic<uint32_t> rawQueued{0}, rawQueuedMax{0}, rawProbes{0}, rawNonempty{0}, rawProbeErrors{0};
    std::atomic<int32_t> tcpNoDelay{-1};
    std::atomic<uint32_t> tcpWindowSamples{0}, tcpWindowMisses{0};
    std::atomic<uint32_t> tcpFreeWindow{0}, tcpAnnouncedRemaining{0};
    std::atomic<uint32_t> tcpMinFreeWindow{UINT32_MAX}, tcpMinAnnouncedRemaining{UINT32_MAX};
    std::atomic<uint32_t> tcpClosedWindow{0}, tcpClosedWithSpace{0}, tcpDelayedAck{0}, tcpAcceptedKbps{0};
    uint64_t tcpAcceptedBytes = 0;
    uint32_t previousTcpSequence = 0;
    bool haveTcpSequence = false;
    std::atomic<uint32_t> networkPollsPerSecond{0};
    std::atomic<uint32_t> receivedKbps{0}, pcmRealtimePermille{0}, windowMs{0};
    std::atomic<uint32_t> i2sFailures{0};
    void reset() {
        ++generation; periodStart = micros(); haveServiceExit = false;
        networkBytes = pcmAudioUs = 0;
        networkPolls = 0; networkPollsPerSecond.store(0);
        emptyPolls = bodyReads = lastBodyMs = lastSocketProbeMs = 0; haveBody = false;
        flacPacketBytes = flacPacketAudioUs = 0;
        emptyPollPermille.store(0); averageReadBytes.store(0); largestPlaintext.store(0);
        bodyGapMaxMs.store(0); requiredFlacKbps.store(0);
        rawQueued.store(0); rawQueuedMax.store(0); rawProbes.store(0);
        rawNonempty.store(0); rawProbeErrors.store(0); tcpNoDelay.store(-1);
        tcpWindowSamples.store(0); tcpWindowMisses.store(0);
        tcpFreeWindow.store(0); tcpAnnouncedRemaining.store(0);
        tcpMinFreeWindow.store(UINT32_MAX); tcpMinAnnouncedRemaining.store(UINT32_MAX);
        tcpClosedWindow.store(0); tcpClosedWithSpace.store(0); tcpDelayedAck.store(0);
        tcpAcceptedKbps.store(0); tcpAcceptedBytes = previousTcpSequence = 0; haveTcpSequence = false;
        for (auto& stage : stages) stage.reset();
        receivedKbps.store(0); pcmRealtimePermille.store(0); windowMs.store(0);
        i2sFailures.store(0);
    }
    void publish(uint32_t now, bool force) {
        const uint32_t elapsed = now - periodStart;
        if (!elapsed || (!force && elapsed < 2000000)) return;
        portENTER_CRITICAL(&oggTimingMux);
        for (auto& stage : stages) {
            stage.averageUs.store(stage.calls ? stage.elapsedUs / stage.calls : 0);
            stage.wallPermille.store(stage.elapsedUs * 1000 / elapsed);
            stage.elapsedUs = stage.calls = 0;
        }
        receivedKbps.store(networkBytes * 8000 / elapsed);
        tcpAcceptedKbps.store(tcpAcceptedBytes * 8000 / elapsed);
        tcpAcceptedBytes = 0;
        networkPollsPerSecond.store(uint64_t(networkPolls) * 1000000 / elapsed);
        emptyPollPermille.store(networkPolls ? uint64_t(emptyPolls) * 1000 / networkPolls : 0);
        averageReadBytes.store(bodyReads ? networkBytes / bodyReads : 0);
        if (flacPacketAudioUs) requiredFlacKbps.store(flacPacketBytes * 8000 / flacPacketAudioUs);
        emptyPolls = bodyReads = 0;
        flacPacketBytes = flacPacketAudioUs = 0;
        networkPolls = 0;
        pcmRealtimePermille.store(pcmAudioUs * 1000 / elapsed);
        windowMs.store(elapsed / 1000);
        networkBytes = pcmAudioUs = 0; periodStart = now;
        portEXIT_CRITICAL(&oggTimingMux);
    }
    void notePoll() {
        portENTER_CRITICAL(&oggTimingMux); ++networkPolls; portEXIT_CRITICAL(&oggTimingMux);
    }
    void noteEmptyPoll() {
        portENTER_CRITICAL(&oggTimingMux); ++emptyPolls; portEXIT_CRITICAL(&oggTimingMux);
    }
    void noteBodyRead(uint32_t bytes) {
        const uint32_t now=millis();
        portENTER_CRITICAL(&oggTimingMux);
        networkBytes+=bytes; ++bodyReads;
        if (haveBody && uint32_t(now-lastBodyMs)>bodyGapMaxMs.load()) bodyGapMaxMs.store(now-lastBodyMs);
        haveBody=true; lastBodyMs=now;
        portEXIT_CRITICAL(&oggTimingMux);
    }
} oggTiming;

// Diagnostic-only view of the installed lwIP connection. Match the complete
// IPv4 socket tuple; never retain a PCB pointer after releasing the core lock.
// These fields are SDK internals, isolated here rather than changing the SDK.
void sampleTcpReceiveWindow(int socket) {
#if LWIP_TCPIP_CORE_LOCKING && LWIP_IPV4
    sockaddr_storage local={}, remote={};
    socklen_t localLength=sizeof(local), remoteLength=sizeof(remote);
    if (lwip_getsockname(socket,reinterpret_cast<sockaddr*>(&local),&localLength) ||
        lwip_getpeername(socket,reinterpret_cast<sockaddr*>(&remote),&remoteLength) ||
        local.ss_family!=AF_INET || remote.ss_family!=AF_INET) {
        oggTiming.tcpWindowMisses.fetch_add(1); return;
    }
    const auto* local4=reinterpret_cast<const sockaddr_in*>(&local);
    const auto* remote4=reinterpret_cast<const sockaddr_in*>(&remote);
    const uint16_t localPort=ntohs(local4->sin_port), remotePort=ntohs(remote4->sin_port);
    bool found=false, delayed=false;
    uint32_t freeWindow=0, announced=0, sequence=0, mss=0;
    {
        // Release only a lock acquired here, even if a future caller already
        // owns the TCP/IP lock. Socket functions above must stay outside it.
        const bool acquire=!sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER);
        if (acquire) LOCK_TCPIP_CORE();
        for (const tcp_pcb* pcb=tcp_active_pcbs; pcb; pcb=pcb->next) {
            if (pcb->local_port!=localPort || pcb->remote_port!=remotePort ||
                !IP_IS_V4(&pcb->local_ip) || !IP_IS_V4(&pcb->remote_ip) ||
                ip4_addr_get_u32(ip_2_ip4(&pcb->local_ip))!=local4->sin_addr.s_addr ||
                ip4_addr_get_u32(ip_2_ip4(&pcb->remote_ip))!=remote4->sin_addr.s_addr) continue;
            found=true;
            freeWindow=pcb->rcv_wnd;
            // Sequence arithmetic handles wrap; this is the remaining space
            // covered by our last advertised right edge, not the peer's window.
            const int32_t remaining=int32_t(pcb->rcv_ann_right_edge-pcb->rcv_nxt);
            announced=remaining>0 ? uint32_t(remaining) : 0;
            sequence=pcb->rcv_nxt; mss=pcb->mss;
            delayed=(pcb->flags & TF_ACK_DELAY)!=0;
            break;
        }
        if (acquire) UNLOCK_TCPIP_CORE();
    }
    if (!found) { oggTiming.tcpWindowMisses.fetch_add(1); return; }
    oggTiming.tcpWindowSamples.fetch_add(1);
    oggTiming.tcpFreeWindow.store(freeWindow); oggTiming.tcpAnnouncedRemaining.store(announced);
    if (freeWindow<oggTiming.tcpMinFreeWindow.load()) oggTiming.tcpMinFreeWindow.store(freeWindow);
    if (announced<oggTiming.tcpMinAnnouncedRemaining.load()) oggTiming.tcpMinAnnouncedRemaining.store(announced);
    if (!announced) {
        oggTiming.tcpClosedWindow.fetch_add(1);
        if (freeWindow>=mss && mss) oggTiming.tcpClosedWithSpace.fetch_add(1);
    }
    if (delayed) oggTiming.tcpDelayedAck.fetch_add(1);
    portENTER_CRITICAL(&oggTimingMux);
    if (oggTiming.haveTcpSequence) oggTiming.tcpAcceptedBytes+=uint32_t(sequence-oggTiming.previousTcpSequence);
    portEXIT_CRITICAL(&oggTimingMux);
    oggTiming.previousTcpSequence=sequence; oggTiming.haveTcpSequence=true;
#else
    (void)socket;
    oggTiming.tcpWindowMisses.fetch_add(1);
#endif
}
// Stack-only scopes retain timings on early returns too. Generation checks
// prevent a reconnect inside processWebStream from charging the new session.
struct OggStageScope {
    bool enabled;
    OggTimingStage stage;
    uint32_t generation, start;
    OggStageScope(bool on, OggTimingStage which) : enabled(on), stage(which),
        generation(oggTiming.generation), start(on ? micros() : 0) {}
    ~OggStageScope() {
        if (enabled && generation == oggTiming.generation)
            oggTiming.stages[stage].add(uint32_t(micros() - start));
    }
};
struct OggServiceScope {
    bool enabled;
    uint32_t generation;
    explicit OggServiceScope(bool on) : enabled(on), generation(oggTiming.generation) {
        if (on && oggTiming.haveServiceExit)
            oggTiming.stages[OGG_SERVICE_GAP].add(uint32_t(micros() - oggTiming.lastServiceExit));
    }
    ~OggServiceScope() {
        if (!enabled || generation != oggTiming.generation) return;
        const uint32_t now = micros();
        oggTiming.lastServiceExit = now; oggTiming.haveServiceExit = true;
        oggTiming.publish(now, !oggActive.load());
    }
};
}
#include "mp3_decoder/mp3_decoder.h"
#include "aac_decoder/aac_decoder.h"
#include "flac_decoder/flac_decoder.h"
#include "../core/config.h"
#include "../core/audio_signal.h"
#if DSP_MODEL==DSP_SSD1322
#include "../core/vu_meter.h"
#include "../core/visualizer.h"
namespace {
AudioSignal::StereoTap vuTap;
void vuSamples(int16_t* samples, size_t count, uint32_t rate, uint8_t channels) {
  Visualizer::process(samples, count, rate, channels);
}
}
#endif


#ifdef SDFATFS_USED
fs::SDFATFS SD_SDFAT;
#endif
#ifndef DMA_BUFCOUNT
  #define DMA_BUFCOUNT  16
#endif
#ifndef DMA_BUFLEN
  #define DMA_BUFLEN  512   //  (512)
#endif
#if defined(ESP_ARDUINO_3)
#include "soc/io_mux_reg.h"
#endif
#ifdef ESP_ARDUINO_3
#define dma_buf_count dma_desc_num
#define dma_buf_len dma_frame_num
#endif
//---------------------------------------------------------------------------------------------------------------------
AudioBuffer::AudioBuffer(size_t maxBlockSize) {
    // if maxBlockSize isn't set use defaultspace (1600 bytes) is enough for aac and mp3 player
    if(maxBlockSize) m_resBuffSizeRAM  = maxBlockSize;
    if(maxBlockSize) m_maxBlockSize = maxBlockSize;
}

AudioBuffer::~AudioBuffer() {
    if(m_buffer)
        free(m_buffer);
    m_buffer = NULL;
}

void AudioBuffer::setBufsize(int ram, int psram) {
    if (ram > -1) // -1 == default / no change
        m_buffSizeRAM = ram;
    if (psram > -1)
        m_buffSizePSRAM = psram;
}

size_t AudioBuffer::init() {
    if(m_buffer) free(m_buffer);
    m_buffer = nullptr;
    m_f_init = false;
    if(psramInit() && m_buffSizePSRAM > m_resBuffSizePSRAM + 1) {
        // PSRAM found, AudioBuffer will be allocated in PSRAM
        m_f_psram = true;
        m_buffSize = m_buffSizePSRAM;
        m_buffer = (uint8_t*) ps_calloc(m_buffSize, sizeof(uint8_t));
        m_buffSize = m_buffSizePSRAM - m_resBuffSizePSRAM;
    }
    if(m_buffer == NULL) {
        // PSRAM not found, not configured or not enough available
        m_f_psram = false;
        const size_t capacity = m_buffSizeRAM * config.store.abuff;
        if(capacity > m_resBuffSizeRAM + 1)
            m_buffer = static_cast<uint8_t*>(calloc(capacity, sizeof(uint8_t)));
        m_buffSize = m_buffer ? capacity - m_resBuffSizeRAM : 0;
    }
    if(!m_buffer)
        return 0;
    m_f_init = true;
    resetBuffer();
    return m_buffSize;
}

void AudioBuffer::changeMaxBlockSize(uint16_t mbs){
    m_maxBlockSize = mbs;
    return;
}

uint16_t AudioBuffer::getMaxBlockSize(){
    return m_maxBlockSize;
}

size_t AudioBuffer::freeSpace() {
    return m_buffSize ? m_buffSize-bufferFilled()-1 : 0;
}

size_t AudioBuffer::writeSpace() {
    const auto write=m_writePtr.load(std::memory_order_relaxed);
    if(!write) return 0;
    const auto read=m_readPtr.load(std::memory_order_acquire);
    if (write<read) return size_t(read-write-1);
    return size_t(m_endPtr-write)-(read==m_buffer ? 1 : 0);
}

size_t AudioBuffer::bufferFilled() {
    const auto read=m_readPtr.load(std::memory_order_acquire);
    if(!read) return 0;
    const auto write=m_writePtr.load(std::memory_order_acquire);
    if (write>=read) return size_t(write-read);
    return size_t(m_endPtr-read)+size_t(write-m_buffer);
}

void AudioBuffer::bytesWritten(size_t bw) {
    auto write=m_writePtr.load(std::memory_order_relaxed)+bw;
    if (write==m_endPtr) write=m_buffer;
    // Publish only after the socket has finished writing the payload.
    m_writePtr.store(write,std::memory_order_release);
    if (bw && m_f_start) m_f_start=false;
}

void AudioBuffer::bytesWasRead(size_t br) {
    auto read=m_readPtr.load(std::memory_order_relaxed)+br;
    if (read>=m_endPtr) read=m_buffer+(read-m_endPtr);
    m_readPtr.store(read,std::memory_order_release);
}

uint8_t* AudioBuffer::getWritePtr() {
    return m_writePtr.load(std::memory_order_relaxed);
}

uint8_t* AudioBuffer::getReadPtr() {
    auto read=m_readPtr.load(std::memory_order_relaxed);
    const auto write=m_writePtr.load(std::memory_order_acquire);
    const size_t tail=m_endPtr-read;
    if (tail<m_maxBlockSize && write<read) {
        // Copy only published wrapped data. Copying an entire decode window
        // could otherwise race with a receiver writing the free ring region.
        const size_t count=min(size_t(m_maxBlockSize)-tail,size_t(write-m_buffer));
        if (count) memcpy(m_endPtr,m_buffer,count);
    }
    return read;
}

void AudioBuffer::resetBuffer() {
    // The receiver must be joined before reset/reallocation/destruction.
    m_endPtr=m_buffer ? m_buffer+m_buffSize : nullptr;
    m_readPtr.store(m_buffer,std::memory_order_relaxed);
    m_writePtr.store(m_buffer,std::memory_order_relaxed);
    m_f_start=true;
}

uint32_t AudioBuffer::getWritePos() {
    return m_writePtr.load(std::memory_order_acquire)-m_buffer;
}

uint32_t AudioBuffer::getReadPos() {
    return m_readPtr.load(std::memory_order_acquire)-m_buffer;
}
//---------------------------------------------------------------------------------------------------------------------
Audio::Audio(bool internalDAC /* = false */, uint8_t channelEnabled /* = I2S_DAC_CHANNEL_BOTH_EN */, uint8_t i2sPort) {

    //    build-in-DAC works only with ESP32 (ESP32-S3 has no build-in-DAC)
    //    build-in-DAC last working Arduino Version: 2.0.0-RC2
    //    possible values for channelEnabled are:
    //    I2S_DAC_CHANNEL_DISABLE  = 0,     Disable I2S built-in DAC signals
    //    I2S_DAC_CHANNEL_RIGHT_EN = 1,     Enable I2S built-in DAC right channel, maps to DAC channel 1 on GPIO25
    //    I2S_DAC_CHANNEL_LEFT_EN  = 2,     Enable I2S built-in DAC left  channel, maps to DAC channel 2 on GPIO26
    //    I2S_DAC_CHANNEL_BOTH_EN  = 0x3,   Enable both of the I2S built-in DAC channels.
    //    I2S_DAC_CHANNEL_MAX      = 0x4,   I2S built-in DAC mode max index
#ifdef AUDIO_LOG
    m_f_Log = true;
#endif
    clientsecure.setInsecure();  // if that can't be resolved update to ESP32 Arduino version 1.0.5-rc05 or higher
    m_f_channelEnabled = channelEnabled;
    m_f_internalDAC = internalDAC;
    //i2s configuration
    m_i2s_num = i2sPort; // i2s port number
    m_i2s_config.sample_rate          = 16000;
    m_i2s_config.bits_per_sample      = I2S_BITS_PER_SAMPLE_16BIT;
    m_i2s_config.channel_format       = I2S_CHANNEL_FMT_RIGHT_LEFT;
    m_i2s_config.intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1; // interrupt priority
    // 16 x 512 stereo 16-bit frames = 32 KiB internal DMA payload.
    // DMA_BUFCOUNT/DMA_BUFLEN remain configurable through the existing defines.
    m_i2s_config.dma_buf_count        = DMA_BUFCOUNT;
    m_i2s_config.dma_buf_len          = DMA_BUFLEN;
    i2sDmaBytes.store(size_t(DMA_BUFCOUNT)*DMA_BUFLEN*4);
    m_i2s_config.use_apll             = APLL_DISABLE; // must be disabled in V2.0.1-RC1
    m_i2s_config.tx_desc_auto_clear   = true;   // new in V1.0.1
    m_i2s_config.fixed_mclk           = I2S_PIN_NO_CHANGE;


    if (internalDAC)  {

        #ifdef CONFIG_IDF_TARGET_ESP32  // ESP32S3 has no DAC

            m_i2s_config.mode             = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_DAC_BUILT_IN );

            #if ESP_ARDUINO_VERSION_MAJOR >= 2
                m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_STAND_MSB); // vers >= 2.0.0
            #else
                m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S_MSB);
            #endif

            i2s_driver_install((i2s_port_t)m_i2s_num, &m_i2s_config, 0, NULL);
            i2s_set_dac_mode((i2s_dac_mode_t)m_f_channelEnabled);
            if(m_f_channelEnabled != I2S_DAC_CHANNEL_BOTH_EN) {
                m_f_forceMono = true;
            }

        #endif

    }
    else {
        m_i2s_config.mode             = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);

        #if ESP_ARDUINO_VERSION_MAJOR >= 2
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_STAND_I2S); // Arduino vers. > 2.0.0
        #else
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB);
        #endif

        i2s_driver_install((i2s_port_t)m_i2s_num, &m_i2s_config, 0, NULL);
        m_f_forceMono = false;
    }

    i2s_zero_dma_buffer((i2s_port_t) m_i2s_num);

}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setBufsize(int rambuf_sz, int psrambuf_sz) {
    if(InBuff.isInitialized()) {
        return;
    }
    InBuff.setBufsize(rambuf_sz, psrambuf_sz);
};

bool Audio::initInBuff() {
    if(!InBuff.isInitialized()) {
        const size_t size = InBuff.init();
        if(!size) {
            AUDIO_ERROR("Audio input buffer allocation failed");
            return false;
        }
        AUDIO_INFO("PSRAM %sfound, inputBufferSize: %u bytes", InBuff.havePSRAM()?"":"not ", size - 1);
    }
    changeMaxBlockSize(1600); // default size mp3 or aac
    return true;
}

//---------------------------------------------------------------------------------------------------------------------
esp_err_t Audio::I2Sstart(uint8_t i2s_num) {
    // It is not necessary to call this function after i2s_driver_install() (it is started automatically),
    // however it is necessary to call it after i2s_stop()
    return i2s_start((i2s_port_t) i2s_num);
}

esp_err_t Audio::I2Sstop(uint8_t i2s_num) {
    return i2s_stop((i2s_port_t) i2s_num);
}
//---------------------------------------------------------------------------------------------------------------------
esp_err_t Audio::i2s_mclk_pin_select(const uint8_t pin) {
    // IDF >= 4.4 use setPinout(BCLK, LRC, DOUT, DIN, MCK) only, i2s_mclk_pin_select() is no longer needed

    if(pin != 0 && pin != 1 && pin != 3) {
        return ESP_ERR_INVALID_ARG;
    }

    #ifdef CONFIG_IDF_TARGET_ESP32
        switch(pin){
            case 0:
                PIN_FUNC_SELECT(PERIPHS_IO_MUX_GPIO0_U, FUNC_GPIO0_CLK_OUT1);
                WRITE_PERI_REG(PIN_CTRL, 0xFFF0);
                break;
            case 1:
                PIN_FUNC_SELECT(PERIPHS_IO_MUX_U0TXD_U, FUNC_U0TXD_CLK_OUT3);
                WRITE_PERI_REG(PIN_CTRL, 0xF0F0);
                break;
            case 3:
                PIN_FUNC_SELECT(PERIPHS_IO_MUX_U0RXD_U, FUNC_U0RXD_CLK_OUT2);
                WRITE_PERI_REG(PIN_CTRL, 0xFF00);
                break;
            default:
                break;
        }
    #endif

    return ESP_OK;
}
//---------------------------------------------------------------------------------------------------------------------
Audio::~Audio() {
    //I2Sstop(m_i2s_num);
    //InBuff.~AudioBuffer(); #215 the AudioBuffer is automatically destroyed by the destructor
    setDefaults();
    if(m_playlistBuff) {free(m_playlistBuff); m_playlistBuff = NULL;}
    i2s_driver_uninstall((i2s_port_t)m_i2s_num); // #215 free I2S buffer
}
String Audio::connectionReport() const {
    return String("Connection in progress: ")+(connectionActive.load() ? "yes" : "no")+
        "; attempts: "+String(connectionAttempts.load())+"; failures: "+String(connectionFailures.load())+
        "; task-creation failures: "+String(connectionTaskFailures.load())+
        "; last completed attempt: "+String(connectionLastMs.load())+" ms\n"+
        "HLS: "+String(hlsActive.load()?"active":"inactive")+
        "; PSRAM buffers: "+String(hlsPsramBytes.load())+" bytes; completed segments: "+String(hlsSegments.load())+
        "; playlist loads: "+String(hlsRefreshes.load())+"; HTTP retries: "+String(hlsRetries.load())+
        "; skipped stale live segments: "+String(hlsSkipped.load())+"\n"+
        (hlsLastError.load()?String("Last HLS error: ")+hlsLastError.load()+"\n":String());
}
String Audio::oggFlacReport() const {
    String text = "\nAAC PLAYBACK\n";
    text += "Decode errors: " + String(aacDecodeErrors.load()) +
        "; decoder resets: " + String(aacResets.load()) +
        "; output rate changes: " + String(aacRateChanges.load()) +
        "; short or failed I2S writes: " + String(aacShortWrites.load()) + "\n";
    text += "\nOGG PLAYBACK\n";
    if (const char* message = oggStreamError.load()) {
        text += "Last stream error: "; text += message; text += "\n";
        text += "Ogg expected serial: " + String(oggExpectedSerial.load(), HEX) +
                "; page serial: " + String(oggPageSerial.load(), HEX) +
                "; sequence: " + String(oggPageSequence.load()) +
                "; flags: " + String(oggPageFlags.load(), HEX) + "\n";
        text += oggEndedBeforeError.load() ? "Previous Ogg stream ended: yes\n" :
                                            "Previous Ogg stream ended: no\n";
    }
    const int32_t error = oggLastDecodeError.load();
    if (error) {
        text += "Last decoder error: " + String(error) + "; packet: " +
                String(oggErrorPacketSize.load()) + "; offset: " + String(oggErrorOffset.load()) +
                "; bytes left: " + String(oggErrorBytesLeft.load()) + "\n";
        char packetDetails[112];
        snprintf(packetDetails, sizeof(packetDetails),
                 "Failed packet first 8 bytes: %08lx %08lx\nFLAC packet CRC-16 remainder: %04lx (0 = matches)\n",
                 (unsigned long)oggErrorPrefix1.load(), (unsigned long)oggErrorPrefix2.load(),
                 (unsigned long)oggErrorCrc.load());
        text += packetDetails;
    }
    text += "I2S slot width: " + String(i2sSlotBits.load()) + " bits; DMA payload: " + String(i2sDmaBytes.load()) + " bytes; 24-bit PCM PSRAM: " + String(widePcmBytes.load()) + " bytes\n";
    const uint32_t rate=i2sRateHz.load(), slotBits=i2sSlotBits.load();
    const uint32_t bytesPerFrame=slotBits/8*2;
    text += "I2S requested rate: " + String(rate) + " Hz; nominal stereo bit clock: " + String(uint32_t(rate*slotBits*2)) + " Hz\n";
    if(rate && bytesPerFrame) text += "DMA queued audio capacity: " + String(double(i2sDmaBytes.load())*1000/(double(rate)*bytesPerFrame),2) + " ms\n";
    text += "FLAC up to 48000 Hz for streaming and SD, including 24-bit PCM\n";
    if (!oggSessionSeen.load()) { text += "No Ogg session started this boot\n"; return text; }
    text += oggActive.load() ? "Session active\n" : "Session inactive; retained counters from last Ogg session\n";
    text += String("Dedicated receiver: ")+(m_oggReceiver.running.load() ? "running" : "stopped/not used")+
        "; core 0; priority "+String(OGG_RECEIVER_PRIORITY)+"; stack "+String(OGG_RECEIVER_STACK_BYTES)+
        " bytes; full-ring waits "+String(m_oggReceiver.fullRingWaits.load())+"\n";
    text += "ICY stream refill waits: " + String(oggRebuffers.load()) + "\n";
    text += "ICY metadata PSRAM: " + String(oggIcyBytes.load()) + " bytes; metadata callbacks run on audio task\n";
    text += "Completed Ogg chain transitions: " + String(oggChains.load()) + "\n";
    text += String(oggUsingTls.load() ? "Transport: TLS/HTTPS" : "Transport: plain HTTP") +
            (oggCodec.load()==3 ? "; Opus " : "; FLAC ") + String(oggSampleRate.load()) +
            " Hz, " + String(oggChannels.load()) + " channels/" + String(oggBits.load()) + "-bit; max block " +
            String(oggMaxBlockFrames.load()) + " frames\n";
    text += "Opus decoder PSRAM: " + String(LEOpus::psramBytes.load()) +
            " bytes; peak " + String(LEOpus::psramPeak.load()) + " bytes; internal-heap fallback: disabled\n";
    text += "Ogg packet assembly: " + String(OggFlacPacketReader::CAPACITY) +
            " bytes in PSRAM; grows to at most 65535 bytes only when required\n";
    text += "Compiled TCP receive window: " + String(TCP_WND) + "; MSS: " + String(TCP_MSS) +
            " bytes; socket TCP_NODELAY: " + String(oggTiming.tcpNoDelay.load()) + " (-1 = unknown)\n";
    text += "Initial prefill target: " + String(oggPrefill.load()) + " bytes\n";
    text += "Queued stream bytes: " + String(oggBufferNow.load()) + "\n";
    text += "Minimum queued bytes after startup: " + String(oggBufferMin.load()) + "\n";
    text += "Input-starvation episodes: " + String(oggStarvations.load()) + "\n";
    text += "Completed audio packets: " + String(oggFrames.load()) + "\n";
    text += "Malformed FLAC sync packets dropped this boot: " + String(oggSyncPacketsDropped.load()) + "\n";
    text += "Repeated FLAC sync-loss recovery requests this boot: " + String(oggSyncReconnects.load()) + "\n";
    text += "Frames reporting leftover bytes: " + String(oggRemainderFrames.load()) +
            "; last remainder: " + String(oggLastRemainder.load()) + " bytes\n";
    text += "Maximum frame decode time: " + String(oggDecodeMaxUs.load() / 1000.0f, 2) + " ms\n";
    text += "Recent decoder work / audio duration: " + String(oggDecodeDuty.load() / 10.0f, 1) + "%\n";
    if (oggTiming.windowMs.load()) {
        text += "Stage timing window: " + String(oggTiming.windowMs.load()) + " ms\n";
        const char* names[] = {"Network/TLS + HTTP pump", "Audio decoder", "PCM processing + I2S", "Outside playback service", "Waiting for input (yielded)", "Receiver yielded wait"};
        for (unsigned i = 0; i < OGG_STAGE_COUNT; ++i) {
            const auto& stage = oggTiming.stages[i];
            text += String(names[i]) + ": avg " + String(stage.averageUs.load() / 1000.0f, 2) +
                " ms/call; max " + String(stage.maximumUs.load() / 1000.0f, 2) +
                " ms/session; window " + String(stage.wallPermille.load() / 10.0f, 1) + "%\n";
        }
        text += "Received audio/container data: " + String(oggTiming.receivedKbps.load()) + " kbit/s\n";
        text += "Network pump availability polls: " + String(oggTiming.networkPollsPerSecond.load()) + "/s\n";
        text += "Empty availability polls: " + String(oggTiming.emptyPollPermille.load() / 10.0f, 1) +
                "%; average body read: " + String(oggTiming.averageReadBytes.load()) +
                " bytes; largest plaintext availability: " + String(oggTiming.largestPlaintext.load()) + " bytes\n";
        text += "Audio payload rate needed: " + String(oggTiming.requiredFlacKbps.load()) +
                " kbit/s (container overhead extra); maximum body delivery gap: " +
                String(oggTiming.bodyGapMaxMs.load()) + " ms\n";
        text += "PCM offered / elapsed time: " + String(oggTiming.pcmRealtimePermille.load() / 10.0f, 1) +
                "% (100% = real-time; check I2S failures)\n";
    } else text += "Stage timings: waiting for first ~2-second window\n";
    text += "I2S failed/short write calls: " + String(oggTiming.i2sFailures.load()) + "\n";
    text += "Socket probes while plaintext unavailable: " + String(oggTiming.rawProbes.load()) +
            "; TCP bytes queued last/max: " + String(oggTiming.rawQueued.load()) + "/" +
            String(oggTiming.rawQueuedMax.load()) + "; nonempty probes: " + String(oggTiming.rawNonempty.load()) +
            "; probe failures: " + String(oggTiming.rawProbeErrors.load()) + "\n";
    text += "Socket probes do not count encrypted bytes already held inside TLS.\n";
    if (oggTiming.tcpWindowSamples.load()) {
        text += "TCP receive window free/advertised remaining: " + String(oggTiming.tcpFreeWindow.load()) + "/" +
                String(oggTiming.tcpAnnouncedRemaining.load()) + " bytes; minima: " +
                String(oggTiming.tcpMinFreeWindow.load()) + "/" + String(oggTiming.tcpMinAnnouncedRemaining.load()) + "\n";
        text += "TCP window samples: " + String(oggTiming.tcpWindowSamples.load()) +
                "; advertised closed: " + String(oggTiming.tcpClosedWindow.load()) +
                "; closed with >=MSS free: " + String(oggTiming.tcpClosedWithSpace.load()) +
                "; delayed ACK pending: " + String(oggTiming.tcpDelayedAck.load()) + "\n";
        text += "TCP accepted-data rate (sampled sequence progress): " + String(oggTiming.tcpAcceptedKbps.load()) +
                " kbit/s (includes HTTP/TLS overhead)\n";
    } else text += "TCP window snapshot unavailable (requires supported core locking and IPv4)\n";
    text += "TCP window snapshot misses: " + String(oggTiming.tcpWindowMisses.load()) + "\n";
    text += "Stage times include waiting/preemption; they are not CPU utilization. Network timing excludes initial connection/handshake.\n";
    text += "Receiver and audio stages can overlap across cores; their percentages need not sum to 100.\n";
    return text;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setDefaults() {
    stopSong();
    releaseHls();
    InBuff.resetBuffer();
    MP3Decoder_FreeBuffers();
    FLACDecoder_FreeBuffers();
    AACDecoder_FreeBuffers();
    if(m_playlistBuff)   {free(m_playlistBuff);     m_playlistBuff = NULL;} // free if stream is not m3u8
    vector_clear_and_shrink(m_playlistURL);
    vector_clear_and_shrink(m_playlistContent);
    m_hashQueue.clear(); m_hashQueue.shrink_to_fit(); // uint32_t vector
    if(config.getMode()!=PM_SDCARD){
      if(_client) _client->stop();
      _client = static_cast<WiFiClient*>(&client); /* default to *something* so that no NULL deref can happen */
    }
    playI2Sremains();
    m_graphicEq.reset();
    ts_parsePacket(0, 0, 0); // reset ts routine

    AUDIO_INFO("buffers freed, free Heap: %lu bytes", ESP.getFreeHeap());

    m_f_chunked = false;                                    // Assume not chunked
    m_f_firstmetabyte = false;
    m_f_playing = false;
    m_f_ssl = false;
    m_f_metadata = false;
    m_f_tts = false;
    m_f_firstCall = true;                                   // InitSequence for processWebstream and processLokalFile
    m_f_running = false;
    m_f_loop = false;                                       // Set if audio file should loop
    m_f_unsync = false;                                     // set within ID3 tag but not used
    m_f_exthdr = false;                                     // ID3 extended header
    m_f_rtsp = false;                                       // RTSP (m3u8)stream
    m_f_m3u8data = false;                                   // set again in processM3U8entries() if necessary
    m_f_continue = false;
    m_f_ts = false;

    m_streamType = ST_NONE;
    m_codec = CODEC_NONE;
    m_aacDecodeErrorStreak = 0;
    m_aacSbrActive = false;
    m_aacPsActive = false;
    m_m4aAacRate = 44100;
    m_m4aAacChannels = 2;
    m_playlistFormat = FORMAT_NONE;
    m_datamode = AUDIO_NONE;
    m_audioCurrentTime = 0;                                 // Reset playtimer
    m_audioFileDuration = 0;
    m_audioDataStart = 0;
    m_audioDataSize = 0;
    m_flacBitsPerSample = 0;
    m_flacNumChannels = 0;
    m_flacSampleRate = 0;
    m_flacMaxFrameSize = 0;
    m_flacMaxBlockSize = 0;
    m_flacTotalSamplesInStream = 0;
    m_avr_bitrate = 0;                                      // the same as m_bitrate if CBR, median if VBR
    m_bitRate = 0;                                          // Bitrate still unknown
    m_bytesNotDecoded = 0;                                  // counts all not decodable bytes
    m_chunkcount = 0;                                       // for chunked streams
    m_contentlength = 0;                                    // If Content-Length is known, count it
    m_curSample = 0;
    m_metaint = 0;                                          // No metaint yet
    m_LFcount = 0;                                          // For end of header detection
    m_controlCounter = 0;                                   // Status within readID3data() and readWaveHeader()
    m_channels = 2;                                         // assume stereo #209
    m_streamTitleHash = 0;
    m_streamUrlHash = 0;
    m_file_size = 0;
    m_ID3Size = 0;
}

//---------------------------------------------------------------------------------------------------------------------
void Audio::setConnectionTimeout(uint16_t timeout_ms, uint16_t timeout_ms_ssl){
    if(timeout_ms)     m_timeout_ms     = timeout_ms;
    if(timeout_ms_ssl) m_timeout_ms_ssl = timeout_ms_ssl;
}

void Audio::connectTask(void* pvParams) {
  ConnectParams* params = static_cast<ConnectParams*>(pvParams);
  params->result = params->connection->connect(params->host,params->port,params->timeoutMs);
  // Last access to the caller-owned parameters. Release/acquire publishes the
  // result only after connect() and the SDK's failure cleanup have returned.
  params->done.store(true,std::memory_order_release);
  vTaskDelete(nullptr);
}

bool Audio::connectClient(const char* host,uint16_t port) {
    if (!_client || !host) return false;
    const uint32_t started=millis();
    const int32_t timeout=m_f_ssl ? m_timeout_ms_ssl : m_timeout_ms;
    if (m_f_ssl) {
        // The SDK treats connect timeout and TLS handshake timeout separately.
        // Its handshake setter takes seconds, rounded up from our existing ms.
        clientsecure.setHandshakeTimeout((uint32_t(timeout)+999u)/1000u);
    }
    connectionActive.store(true);
    connectionAttempts.fetch_add(1);
    bool result=false;
    if (!config.store.watchdog) {
        result=_client->connect(host,port,timeout);
    } else {
        // Parameters and hostname stay valid until completion; no duplicated
        // hostname/heap parameter object can leak on timeout or creation failure.
        ConnectParams params(_client,host,port,timeout);
        if (xTaskCreatePinnedToCore(connectTask,"ConnectTask",WATCHDOG_TASK_SIZE,&params,
                WATCHDOG_TASK_PRIORITY,nullptr,WATCHDOG_TASK_CORE_ID)==pdPASS) {
            // Never kill a task inside DNS/TLS/lwIP: it may own locks or heap
            // state. TCP/handshake use SDK timeouts; DNS follows SDK DNS timing.
            while (!params.done.load(std::memory_order_acquire)) {
                if(m_hls && m_f_running) playHlsAudio();
                vTaskDelay(1);
            }
            result=params.result;
            // The worker self-deletes. Give the idle task an opportunity to
            // reclaim its TCB/stack before subsequent network allocations.
            vTaskDelay(1);
        } else connectionTaskFailures.fetch_add(1);
    }
    if (!result) {
        // Only the calling audio task reaches stop() after the worker no longer
        // accesses the client. Release any remaining socket/TLS resources.
        _client->stop();
        connectionFailures.fetch_add(1);
    }
    connectionLastMs.store(uint32_t(millis()-started));
    connectionActive.store(false);
    return result;
}

//---------------------------------------------------------------------------------------------------------------------
namespace {
Hls::View stationOrigin(Hls::View url) {
    const size_t authority = Hls::begins(url,"https://",true) ? 8 : 7;
    return url.sub(0, min(Hls::find(url,'/',authority),
                          min(Hls::find(url,'?',authority),Hls::find(url,'#',authority))));
}

struct StationUrl {
    std::unique_ptr<char[]> storage;
    const char* url=nullptr;
    const char* hostname=nullptr;
    const char* target=nullptr;
    Hls::View authority;
    uint16_t port=80;
    bool tls=false;

    bool prepare(const char* input, size_t maxUrlSize) {
        auto source=Hls::trim(Hls::view(input));
        source=source.sub(0,Hls::find(source,'#'));
        tls=Hls::begins(source,"https://",true);
        const char* scheme=tls?"https://":"http://";
        const size_t schemeSize=tls?8:7;
        if(tls || Hls::begins(source,"http://",true)) source=source.sub(schemeSize);
        const size_t authoritySize=min(Hls::find(source,'/'),Hls::find(source,'?'));
        const auto hostPort=source.sub(0,authoritySize);
        const size_t hostSize=Hls::find(hostPort,':');
        if(!hostSize || source.n>=maxUrlSize-schemeSize) return false;
        for(size_t i=0;i<authoritySize;++i)
            if(uint8_t(hostPort[i])<=32 || hostPort[i]=='@') return false;
        uint64_t portNumber=tls?443:80;
        if(hostSize<authoritySize &&
           (!Hls::number(hostPort.sub(hostSize+1),portNumber) || !portNumber || portNumber>65535))
            return false;
        port=static_cast<uint16_t>(portNumber);
        const auto resource=source.sub(authoritySize);
        const bool insertSlash=resource[0]!='/';
        size_t targetSize=resource.n+insertSlash;
        for(size_t i=0;i<resource.n;++i) {
            if(uint8_t(resource[i])<32 || resource[i]==127) return false;
            if(resource[i]==' ') targetSize+=2;
        }
        const size_t urlSize=schemeSize+source.n+1;
        storage.reset(new(std::nothrow) char[urlSize+hostSize+1+targetSize+1]);
        if(!storage) return false;
        char* normalized=storage.get();
        memcpy(normalized,scheme,schemeSize);
        Hls::copy(normalized+schemeSize,source.n+1,source);
        url=normalized;
        authority={normalized+schemeSize,authoritySize};
        char* name=normalized+urlSize;
        Hls::copy(name,hostSize+1,hostPort.sub(0,hostSize));
        hostname=name;
        char* path=name+hostSize+1;
        target=path;
        if(insertSlash) *path++='/';
        for(size_t i=0;i<resource.n;++i) {
            if(resource[i]==' ') { memcpy(path,"%20",3); path+=3; }
            else *path++=resource[i];
        }
        *path='\0';
        return true;
    }

    std::unique_ptr<char[]> request(bool icy, const char* authorization="") const {
        const size_t size=strlen(target)+authority.n+strlen(authorization)+200;
        std::unique_ptr<char[]> result(new(std::nothrow) char[size]);
        if(result) snprintf(result.get(),size,
            "GET %s HTTP/1.1\r\nHost: %.*s\r\n%s%s%s%s"
            "Accept-Encoding: identity;q=1,*;q=0\r\nUser-Agent: Mozilla/5.0\r\n"
            "Connection: keep-alive\r\n\r\n",
            target,int(authority.n),authority.p,icy?"Icy-MetaData:1\r\n":"",
            *authorization?"Authorization: Basic ":"",authorization,*authorization?"\r\n":"");
        return result;
    }
};
}

void Audio::setExpectedStationFormat(const char* target) {
    m_expectedCodec=CODEC_NONE;
    m_expectedPlsFmt=FORMAT_NONE;
    const auto uri=Hls::view(target);
    if(Hls::extension(uri,".mp3")) m_expectedCodec=CODEC_MP3;
    if(Hls::extension(uri,".aac")) m_expectedCodec=CODEC_AAC;
    if(Hls::extension(uri,".wav")) m_expectedCodec=CODEC_WAV;
    if(Hls::extension(uri,".m4a")) m_expectedCodec=CODEC_M4A;
    if(Hls::extension(uri,".flac")) m_expectedCodec=CODEC_FLAC;
    if(Hls::extension(uri,".ogg") || Hls::extension(uri,".opus")) m_expectedCodec=CODEC_OGG;
    if(Hls::extension(uri,".asx")) m_expectedPlsFmt=FORMAT_ASX;
    if(Hls::extension(uri,".m3u")) m_expectedPlsFmt=FORMAT_M3U;
    if(Hls::extension(uri,".m3u8")) m_expectedPlsFmt=FORMAT_M3U8;
    if(Hls::extension(uri,".pls")) m_expectedPlsFmt=FORMAT_PLS;
}

bool Audio::connecttohost(const char* host, const char* user, const char* pwd) {
    StationUrl station;
    if(!station.prepare(host,sizeof(m_lastHost))) {
        AUDIO_ERROR("Invalid station URL or insufficient memory");
        return false;
    }
    const size_t authSize=(user?strlen(user):0)+(pwd?strlen(pwd):0);
    if(authSize>511) {
        AUDIO_ERROR("Station credentials are too long");
        return false;
    }
    char authorization[authSize ? base64_encode_expected_len(authSize+1)+1 : 1];
    authorization[0]='\0';
    if(authSize) {
        char credentials[authSize+2];
        snprintf(credentials,sizeof(credentials),"%s:%s",user?user:"",pwd?pwd:"");
        const int length=base64_encode_chars(credentials,authSize+1,authorization);
        authorization[length]='\0';
    }
    auto request=station.request(true,authorization);
    if(!request) {
        AUDIO_ERROR("Insufficient memory for station request");
        return false;
    }

    AUDIO_INFO("Connect to new host: \"%s\"",station.url);
    setDefaults();
    if(!initInBuff()) return false;
    m_f_ssl=station.tls;
    _client=m_f_ssl ? static_cast<WiFiClient*>(&clientsecure) : &client;
    if(ESP_ARDUINO_VERSION_MAJOR == 2 && ESP_ARDUINO_VERSION_MINOR == 0 && ESP_ARDUINO_VERSION_PATCH >= 3 && MAX_AUDIO_SOCKET_TIMEOUT){
        m_timeout_ms_ssl = UINT16_MAX;  // bug in v2.0.3 if station.hostname is a IPaddr not a name
        m_timeout_ms = UINT16_MAX;  // [WiFiClient.cpp:253] connect(): select returned due to timeout 250 ms for fd 48
    }

    const uint32_t started=millis();
    if(!connectClient(station.hostname,station.port)) {
        AUDIO_ERROR("Request %s failed!",station.url);
        if(audio_showstation) audio_showstation("");
        if(audio_showstreamtitle) audio_showstreamtitle("");
        if(audio_icydescription) audio_icydescription("");
        if(audio_icyurl) audio_icyurl("");
        m_lastHost[0]=0;
        return false;
    }
    strcpy(m_lastHost,station.url);
    AUDIO_INFO("%s has been established in %lu ms, free Heap: %lu bytes",
               m_f_ssl?"SSL":"Connection",millis()-started,ESP.getFreeHeap());
    m_f_running=true;
    _client->print(request.get());
    setExpectedStationFormat(station.target);
    setDatamode(HTTP_RESPONSE_HEADER);
    m_streamType=ST_WEBSTREAM;
    return true;
}

bool Audio::httpPrint(const char* host) {
    StationUrl station;
    if(!station.prepare(host,sizeof(m_lastHost))) {
        AUDIO_ERROR("Invalid redirect URL or insufficient memory");
        return false;
    }
    auto request=station.request(true);
    if(!request) {
        AUDIO_ERROR("Insufficient memory for redirect request");
        return false;
    }
    stopOggReceiver();
    // A redirect response can have unread body bytes. Start with a clean socket.
    _client->stop();
    m_f_ssl=station.tls;
    _client=m_f_ssl ? static_cast<WiFiClient*>(&clientsecure) : &client;
    if(!connectClient(station.hostname,station.port)) {
        AUDIO_ERROR("Redirect to %s failed!",station.url);
        stopSong();
        return false;
    }
    strcpy(m_lastHost,station.url);
    _client->print(request.get());
    setExpectedStationFormat(station.target);
    setDatamode(HTTP_RESPONSE_HEADER);
    m_streamType=ST_WEBSTREAM;
    m_contentlength=0;
    m_f_chunked=false;
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setFileLoop(bool input){
    m_f_loop = input;
    return input;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::UTF8toASCII(char* str){

#ifdef SDFATFS_USED
    //UTF8->UTF16 (lowbyte)
    const uint8_t ascii[60] = {
    //129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148  // UTF8(C3)
    //                Ä    Å    Æ    Ç         É                                       Ñ                  // CHAR
      000, 000, 000, 0xC4, 143, 0xC6,0xC7, 000,0xC9,000, 000, 000, 000, 000, 000, 000, 0xD1, 000, 000, 000, // ASCII (Latin1)
    //149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168
    //      Ö                             Ü              ß    à                   ä    å    æ         è
      000, 0xD6,000, 000, 000, 000, 000, 0xDC, 000, 000, 0xDF,0xE0, 000, 000, 000,0xE4,0xE5,0xE6, 000,0xE8,
    //169, 170, 171, 172. 173. 174. 175, 176, 177, 179, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188
    //      ê    ë    ì         î    ï         ñ    ò         ô         ö              ù         û    ü
      000, 0xEA, 0xEB,0xEC, 000,0xEE,0xEB, 000,0xF1,0xF2, 000,0xF4, 000,0xF6, 000, 000,0xF9, 000,0xFB,0xFC};
#else
    const uint8_t ascii[60] = {
    //129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148  // UTF8(C3)
    //                Ä    Å    Æ    Ç         É                                       Ñ                  // CHAR
      000, 000, 000, 142, 143, 146, 128, 000, 144, 000, 000, 000, 000, 000, 000, 000, 165, 000, 000, 000, // ASCII
    //149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168
    //      Ö                             Ü              ß    à                   ä    å    æ         è
      000, 153, 000, 000, 000, 000, 000, 154, 000, 000, 225, 133, 000, 000, 000, 132, 134, 145, 000, 138,
    //169, 170, 171, 172. 173. 174. 175, 176, 177, 179, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188
    //      ê    ë    ì         î    ï         ñ    ò         ô         ö              ù         û    ü
      000, 136, 137, 141, 000, 140, 139, 000, 164, 149, 000, 147, 000, 148, 000, 000, 151, 000, 150, 129};
#endif

    uint16_t i = 0, j=0, s = 0;
    bool f_C3_seen = false;

    while(str[i] != 0) {                                     // convert UTF8 to ASCII
        if(str[i] == 195){                                   // C3
            i++;
            f_C3_seen = true;
            continue;
        }
        str[j] = str[i];
        if(str[j] > 128 && str[j] < 189 && f_C3_seen == true) {
            s = ascii[str[j] - 129];
            if(s != 0) str[j] = s;                         // found a related ASCII sign
            f_C3_seen = false;
        }
        i++; j++;
    }
    str[j] = 0;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::connecttoSD(const char* path, uint32_t resumeFilePos) {
    return connecttoFS(SD, path, resumeFilePos);
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::connecttoFS(fs::FS &fs, const char* path, uint32_t resumeFilePos) {

    if(!path) return false;
    size_t pathLen = strlen(path);
    if(pathLen > 255) return false;

    m_resumeFilePos = resumeFilePos;
    char audioName[257];
    setDefaults();
    if(!initInBuff()) return false;
    memcpy(audioName, path, pathLen + 1);
    if(audioName[0] != '/'){
        memmove(audioName + 1, audioName, pathLen + 1);
        audioName[0] = '/';
    }

    AUDIO_INFO("Reading file: \"%s\"", audioName); vTaskDelay(2);
    if(audio_beginSDread) audio_beginSDread();
    if(fs.exists(audioName)) {
        audiofile = fs.open(audioName); // #86
    }
    else {
        UTF8toASCII(audioName);
        if(fs.exists(audioName)) {
            audiofile = fs.open(audioName);
        }
    }
    if(!audiofile) {
        if(audio_info) {vTaskDelay(2); audio_info("Failed to open file for reading");}
        return false;
    }
    setDatamode(AUDIO_LOCALFILE);
    m_file_size = audiofile.size();//TEST loop
    char* afn = NULL;  // audioFileName
#ifdef SDFATFS_USED
    audiofile.getName(chbuf, sizeof(chbuf));
    afn = strdup(chbuf);
#else
    afn = strdup(audiofile.name());
#endif
    if(!afn) {
        audiofile.close();
        setDatamode(AUDIO_NONE);
        if(audio_info) audio_info("Not enough memory for file name");
        return false;
    }
    char *dot = strrchr(afn, '.');
    char *slash = strrchr(afn, '/');
    const bool hasExtension = dot && (!slash || dot > slash);
    if(hasExtension) for(char *p = dot + 1; *p; ++p) *p = toLowerCase(*p);
    const char *formatLabel = hasExtension ? dot : afn;

    if(endsWith(afn, ".mp3"))  {
      m_codec = CODEC_MP3; // m_codec is by default CODEC_NONE
      if(audio_info) audio_info("format is mp3");
    }
    if(endsWith(afn, ".m4a"))  {
      m_codec = CODEC_M4A;
      if(audio_info) audio_info("format is aac");
    }
    if(endsWith(afn, ".aac"))  {
      m_codec = CODEC_AAC;
      if(audio_info) audio_info("format is aac");
    }
    if(endsWith(afn, ".wav"))  {
      m_codec = CODEC_WAV;
      if(audio_info) audio_info("format is wav");
    }
    if(endsWith(afn, ".flac")) {
      m_codec = CODEC_FLAC;
      if(audio_info) audio_info("format is flac");
    }

    if(m_codec == CODEC_NONE) {
      AUDIO_INFO("The %s format is not supported", formatLabel);
      if(audio_unsupported) audio_unsupported(formatLabel);
      else AUDIO_ERROR("The %s format is not supported", formatLabel);
      free(afn);
      audiofile.close();
      setDatamode(AUDIO_NONE);
      return false;
    }
    free(afn);

    bool ret = initializeDecoder();
    if(ret) m_f_running = true;
    else {
      audiofile.close();
    }
    return ret;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::connecttospeech(const char* speech, const char* lang){

    if(!speech || !lang) return false;
    setDefaults();
    if(!initInBuff()) return false;
    char host[] = "translate.google.com.vn";

    size_t speechLen = strlen(speech);
    if(speechLen > (UINT16_MAX - 1) / 3) return false;
    uint16_t speechBuffLen = speechLen * 3 + 1;
    snprintf(m_lastHost, sizeof(m_lastHost), "%s", speech);
    char* speechBuff = (char*)malloc(speechBuffLen);
    if(!speechBuff) {(void)0; return false;}
    memcpy(speechBuff, speech, speechLen);
    speechBuff[speechLen] = '\0';
    if(!urlencode(speechBuff, speechBuffLen)) { free(speechBuff); return false; }

    const char* requestFmt = "GET /translate_tts?ie=UTF-8&tl=%s&client=tw-ob&q=%s HTTP/1.1\r\nHost: translate.google.com.vn\r\nUser-Agent: Mozilla/5.0 \r\nAccept-Encoding: identity\r\nAccept: text/html\r\nConnection: close\r\n\r\n";
    size_t respSize = strlen(lang) + strlen(speechBuff) + sizeof("GET /translate_tts?ie=UTF-8&tl=%s&client=tw-ob&q=%s HTTP/1.1\r\nHost: translate.google.com.vn\r\nUser-Agent: Mozilla/5.0 \r\nAccept-Encoding: identity\r\nAccept: text/html\r\nConnection: close\r\n\r\n");
    char* resp = (char*)malloc(respSize);
    if(!resp) { free(speechBuff); return false; }
    snprintf(resp, respSize, requestFmt, lang, speechBuff);

    free(speechBuff);
    _client = static_cast<WiFiClient*>(&client);
    if(!_client->connect(host, 80)) {
        free(resp);
        return false;
    }
    _client->print(resp);
    free(resp);

    m_streamType = ST_WEBSTREAM;
    m_f_running = true;
    m_f_ssl = false;
    m_f_tts = true;
    setDatamode(HTTP_RESPONSE_HEADER);

    return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::connecttomarytts(const char* speech, const char* lang, const char* voice){

    //lang:     fr, te, ru, en_US, en_GB, sv, lb, tr, de, it

    //voice:    upmc-pierre-hsmm             fr male hmm
    //          upmc-pierre                  fr male unitselection general
    //          upmc-jessica-hsmm            fr female hmm
    //          upmc-jessica                 fr female unitselection general
    //          marylux                      lb female unitselection general
    //          istc-lucia-hsmm              it female hmm
    //          enst-dennys-hsmm             fr male hmm
    //          enst-camille-hsmm            fr female hmm
    //          enst-camille                 fr female unitselection general
    //          dfki-spike-hsmm              en_GB male hmm
    //          dfki-spike                   en_GB male unitselection general
    //          dfki-prudence-hsmm           en_GB female hmm
    //          dfki-prudence                en_GB female unitselection general
    //          dfki-poppy-hsmm              en_GB female hmm
    //          dfki-poppy                   en_GB female unitselection general
    //          dfki-pavoque-styles          de male unitselection general
    //          dfki-pavoque-neutral-hsmm    de male hmm
    //          dfki-pavoque-neutral         de male unitselection general
    //          dfki-ot-hsmm                 tr male hmm
    //          dfki-ot                      tr male unitselection general
    //          dfki-obadiah-hsmm            en_GB male hmm
    //          dfki-obadiah                 en_GB male unitselection general
    //          cmu-slt-hsmm                 en_US female hmm
    //          cmu-slt                      en_US female unitselection general
    //          cmu-rms-hsmm                 en_US male hmm
    //          cmu-rms                      en_US male unitselection general
    //          cmu-nk-hsmm                  te female hmm
    //          cmu-bdl-hsmm                 en_US male hmm
    //          cmu-bdl                      en_US male unitselection general
    //          bits4                        de female unitselection general
    //          bits3-hsmm                   de male hmm
    //          bits3                        de male unitselection general
    //          bits2                        de male unitselection general
    //          bits1-hsmm                   de female hmm
    //          bits1                        de female unitselection general

    if(!speech || !lang || !voice) return false;
    setDefaults();
    if(!initInBuff()) return false;
    char host[] = "mary.dfki.de";
    int port = 59125;

    size_t speechLen = strlen(speech);
    if(speechLen > (UINT16_MAX - 1) / 3) return false;
    uint16_t speechBuffLen = speechLen * 3 + 1;
    snprintf(m_lastHost, sizeof(m_lastHost), "%s", speech);
    char* speechBuff = (char*)malloc(speechBuffLen);
    if(!speechBuff) {(void)0; return false;}
    memcpy(speechBuff, speech, speechLen);
    speechBuff[speechLen] = '\0';
    if(!urlencode(speechBuff, speechBuffLen)) { free(speechBuff); return false; }

    const char* requestFmt = "GET /process?INPUT_TEXT=%s&INPUT_TYPE=TEXT&OUTPUT_TYPE=AUDIO&AUDIO=WAVE_FILE&LOCALE=%s&VOICE=%s HTTP/1.1\r\nHost: mary.dfki.de\r\nUser-Agent: Mozilla/5.0 \r\nAccept-Encoding: identity\r\nAccept: text/html\r\nConnection: close\r\n\r\n";
    size_t respSize = strlen(speechBuff) + strlen(lang) + strlen(voice) + sizeof("GET /process?INPUT_TEXT=%s&INPUT_TYPE=TEXT&OUTPUT_TYPE=AUDIO&AUDIO=WAVE_FILE&LOCALE=%s&VOICE=%s HTTP/1.1\r\nHost: mary.dfki.de\r\nUser-Agent: Mozilla/5.0 \r\nAccept-Encoding: identity\r\nAccept: text/html\r\nConnection: close\r\n\r\n");
    char* resp = (char*)malloc(respSize);
    if(!resp) { free(speechBuff); return false; }
    snprintf(resp, respSize, requestFmt, speechBuff, lang, voice);

    free(speechBuff);
    _client = static_cast<WiFiClient*>(&client);
    if(!_client->connect(host, port)) {
        free(resp);
        return false;
    }
    _client->print(resp);
    free(resp);

    m_streamType = ST_WEBSTREAM;
    m_f_running = true;
    m_f_ssl = false;
    m_f_tts = true;
    setDatamode(HTTP_RESPONSE_HEADER);

    return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::urlencode(char* buff, uint16_t buffLen, bool spacesOnly) {

    if(!buff || !buffLen) return false;
    size_t len = strlen(buff);
    uint8_t* tmpbuff = (uint8_t*)malloc(buffLen);
    if(!tmpbuff) return false;
    size_t j = 0;
    for(size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)buff[i];
        const size_t need = (isalnum(c) || (spacesOnly && c != ' ')) ? 1 : 3;
        if(j + need >= buffLen) break;
        if(isalnum(c)) tmpbuff[j++] = c;
        else if(spacesOnly && c != ' ') tmpbuff[j++] = c;
        else if(spacesOnly) {
            tmpbuff[j++] = '%'; tmpbuff[j++] = '2'; tmpbuff[j++] = '0';
        } else {
            tmpbuff[j++] = '%';
            tmpbuff[j++] = "0123456789ABCDEF"[c >> 4];
            tmpbuff[j++] = "0123456789ABCDEF"[c & 0x0F];
        }
    }
    memcpy(buff, tmpbuff, j);
    buff[j] = '\0';
    free(tmpbuff);
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::showID3Tag(const char* tag, const char* value){

    chbuf[0] = 0;
    // V2.2
    if(!strcmp(tag, "CNT")) sprintf(chbuf, "Play counter: %s", value);
    // if(!strcmp(tag, "COM")) sprintf(chbuf, "Comments: %s", value);
    if(!strcmp(tag, "CRA")) sprintf(chbuf, "Audio encryption: %s", value);
    if(!strcmp(tag, "CRM")) sprintf(chbuf, "Encrypted meta frame: %s", value);
    if(!strcmp(tag, "ETC")) sprintf(chbuf, "Event timing codes: %s", value);
    if(!strcmp(tag, "EQU")) sprintf(chbuf, "Equalization: %s", value);
    if(!strcmp(tag, "IPL")) sprintf(chbuf, "Involved people list: %s", value);
    if(!strcmp(tag, "PIC")) sprintf(chbuf, "Attached picture: %s", value);
    if(!strcmp(tag, "SLT")) sprintf(chbuf, "Synchronized lyric/text: %s", value);
    // if(!strcmp(tag, "TAL")) sprintf(chbuf, "Album/Movie/Show title: %s", value);
    if(!strcmp(tag, "TBP")) sprintf(chbuf, "BPM (Beats Per Minute): %s", value);
    if(!strcmp(tag, "TCM")) sprintf(chbuf, "Composer: %s", value);
    if(!strcmp(tag, "TCO")) sprintf(chbuf, "Content type: %s", value);
    if(!strcmp(tag, "TCR")) sprintf(chbuf, "Copyright message: %s", value);
    if(!strcmp(tag, "TDA")) sprintf(chbuf, "Date: %s", value);
    if(!strcmp(tag, "TDY")) sprintf(chbuf, "Playlist delay: %s", value);
    if(!strcmp(tag, "TEN")) sprintf(chbuf, "Encoded by: %s", value);
    if(!strcmp(tag, "TFT")) sprintf(chbuf, "File type: %s", value);
    if(!strcmp(tag, "TIM")) sprintf(chbuf, "Time: %s", value);
    if(!strcmp(tag, "TKE")) sprintf(chbuf, "Initial key: %s", value);
    if(!strcmp(tag, "TLA")) sprintf(chbuf, "Language(s): %s", value);
    if(!strcmp(tag, "TLE")) sprintf(chbuf, "Length: %s", value);
    if(!strcmp(tag, "TMT")) sprintf(chbuf, "Media type: %s", value);
    if(!strcmp(tag, "TOA")) sprintf(chbuf, "Original artist(s)/performer(s): %s", value);
    if(!strcmp(tag, "TOF")) sprintf(chbuf, "Original filename: %s", value);
    if(!strcmp(tag, "TOL")) sprintf(chbuf, "Original Lyricist(s)/text writer(s): %s", value);
    if(!strcmp(tag, "TOR")) sprintf(chbuf, "Original release year: %s", value);
    if(!strcmp(tag, "TOT")) sprintf(chbuf, "Original album/Movie/Show title: %s", value);
    if(!strcmp(tag, "TP1")) sprintf(chbuf, "Lead artist(s)/Lead performer(s)/Soloist(s)/Performing group: %s", value);
    if(!strcmp(tag, "TP2")) sprintf(chbuf, "Band/Orchestra/Accompaniment: %s", value);
    if(!strcmp(tag, "TP3")) sprintf(chbuf, "Conductor/Performer refinement: %s", value);
    if(!strcmp(tag, "TP4")) sprintf(chbuf, "Interpreted, remixed, or otherwise modified by: %s", value);
    if(!strcmp(tag, "TPA")) sprintf(chbuf, "Part of a set: %s", value);
    if(!strcmp(tag, "TPB")) sprintf(chbuf, "Publisher: %s", value);
    if(!strcmp(tag, "TRC")) sprintf(chbuf, "ISRC (International Standard Recording Code): %s", value);
    if(!strcmp(tag, "TRD")) sprintf(chbuf, "Recording dates: %s", value);
    if(!strcmp(tag, "TRK")) sprintf(chbuf, "Track number/Position in set: %s", value);
    if(!strcmp(tag, "TSI")) sprintf(chbuf, "Size: %s", value);
    if(!strcmp(tag, "TSS")) sprintf(chbuf, "Software/hardware and settings used for encoding: %s", value);
    if(!strcmp(tag, "TT1")) sprintf(chbuf, "Content group description: %s", value);
    if(!strcmp(tag, "TT2")) sprintf(chbuf, "Title/Songname/Content description: %s", value);
    if(!strcmp(tag, "TT3")) sprintf(chbuf, "Subtitle/Description refinement: %s", value);
    if(!strcmp(tag, "TXT")) sprintf(chbuf, "Lyricist/text writer: %s", value);
    if(!strcmp(tag, "TXX")) sprintf(chbuf, "User defined text information frame: %s", value);
    if(!strcmp(tag, "TYE")) sprintf(chbuf, "Year: %s", value);
    if(!strcmp(tag, "UFI")) sprintf(chbuf, "Unique file identifier: %s", value);
    if(!strcmp(tag, "ULT")) sprintf(chbuf, "Unsychronized lyric/text transcription: %s", value);
    if(!strcmp(tag, "WAF")) sprintf(chbuf, "Official audio file webpage: %s", value);
    if(!strcmp(tag, "WAR")) sprintf(chbuf, "Official artist/performer webpage: %s", value);
    if(!strcmp(tag, "WAS")) sprintf(chbuf, "Official audio source webpage: %s", value);
    if(!strcmp(tag, "WCM")) sprintf(chbuf, "Commercial information: %s", value);
    if(!strcmp(tag, "WCP")) sprintf(chbuf, "Copyright/Legal information: %s", value);
    if(!strcmp(tag, "WPB")) sprintf(chbuf, "Publishers official webpage: %s", value);
    if(!strcmp(tag, "WXX")) sprintf(chbuf, "User defined URL link frame: %s", value);

    // V2.3 V2.4 tags
    // if(!strcmp(tag, "COMM")) sprintf(chbuf, "Comment: %s", value);
    if(!strcmp(tag, "OWNE")) sprintf(chbuf, "Ownership: %s", value);
    // if(!strcmp(tag, "PRIV")) sprintf(chbuf, "Private: %s", value);
    if(!strcmp(tag, "SYLT")) sprintf(chbuf, "SynLyrics: %s", value);
    if(!strcmp(tag, "TALB")) { sprintf(chbuf, "Album: %s", value); if(audio_id3album) audio_id3album(value); }
    if(!strcmp(tag, "TBPM")) sprintf(chbuf, "BeatsPerMinute: %s", value);
    if(!strcmp(tag, "TCMP")) sprintf(chbuf, "Compilation: %s", value);
    if(!strcmp(tag, "TCOM")) sprintf(chbuf, "Composer: %s", value);
    if(!strcmp(tag, "TCON")) sprintf(chbuf, "ContentType: %s", value);
    if(!strcmp(tag, "TCOP")) sprintf(chbuf, "Copyright: %s", value);
    if(!strcmp(tag, "TDAT")) sprintf(chbuf, "Date: %s", value);
    if(!strcmp(tag, "TEXT")) sprintf(chbuf, "Lyricist: %s", value);
    if(!strcmp(tag, "TIME")) sprintf(chbuf, "Time: %s", value);
    if(!strcmp(tag, "TIT1")) sprintf(chbuf, "Grouping: %s", value);
    if(!strcmp(tag, "TIT2")) { sprintf(chbuf, "Title: %s", value); if(audio_id3album) audio_id3album(value); }
    if(!strcmp(tag, "TIT3")) sprintf(chbuf, "Subtitle: %s", value);
    if(!strcmp(tag, "TLAN")) sprintf(chbuf, "Language: %s", value);
    if(!strcmp(tag, "TLEN")) sprintf(chbuf, "Length (ms): %s", value);
    if(!strcmp(tag, "TMED")) sprintf(chbuf, "Media: %s", value);
    if(!strcmp(tag, "TOAL")) sprintf(chbuf, "OriginalAlbum: %s", value);
    if(!strcmp(tag, "TOPE")) sprintf(chbuf, "OriginalArtist: %s", value);
    if(!strcmp(tag, "TORY")) sprintf(chbuf, "OriginalReleaseYear: %s", value);
    if(!strcmp(tag, "TPE1")) { sprintf(chbuf, "Artist: %s", value); if(audio_id3artist) audio_id3artist(value); }
    if(!strcmp(tag, "TPE2")) sprintf(chbuf, "Band: %s", value);
    if(!strcmp(tag, "TPE3")) sprintf(chbuf, "Conductor: %s", value);
    if(!strcmp(tag, "TPE4")) sprintf(chbuf, "InterpretedBy: %s", value);
    if(!strcmp(tag, "TPOS")) sprintf(chbuf, "PartOfSet: %s", value);
    if(!strcmp(tag, "TPUB")) sprintf(chbuf, "Publisher: %s", value);
    if(!strcmp(tag, "TRCK")) sprintf(chbuf, "Track: %s", value);
    if(!strcmp(tag, "TSSE")) sprintf(chbuf, "SettingsForEncoding: %s", value);
    if(!strcmp(tag, "TRDA")) sprintf(chbuf, "RecordingDates: %s", value);
    if(!strcmp(tag, "TXXX")) sprintf(chbuf, "UserDefinedText: %s", value);
    if(!strcmp(tag, "TYER")) sprintf(chbuf, "Year: %s", value);
    if(!strcmp(tag, "USER")) sprintf(chbuf, "TermsOfUse: %s", value);
    if(!strcmp(tag, "USLT")) sprintf(chbuf, "Lyrics: %s", value);
    if(!strcmp(tag, "WOAR")) sprintf(chbuf, "OfficialArtistWebpage: %s", value);
    if(!strcmp(tag, "XDOR")) sprintf(chbuf, "OriginalReleaseTime: %s", value);

    latinToUTF8(chbuf, sizeof(chbuf));
    if(chbuf[0] != 0) if(audio_id3data) audio_id3data(chbuf);
}
//---------------------------------------------------------------------------------------------------------------------
static void decodeId3Text(const uint8_t* src, size_t length, char (&out)[256]) {
    out[0] = 0;
    if(!length) return;
    const uint8_t encoding = *src;
    if(encoding <= 3) { ++src; --length; }
    size_t written = 0;
    const bool wide = encoding == 1 || encoding == 2;
    bool littleEndian = false;
    if(wide && length >= 2 && ((src[0] == 0xFF && src[1] == 0xFE) ||
                              (src[0] == 0xFE && src[1] == 0xFF))) {
        littleEndian = src[0] == 0xFF;
        src += 2;
        length -= 2;
    }

    auto readUnit = [littleEndian](const uint8_t* bytes) {
        return littleEndian ? (bytes[1] << 8) | bytes[0] : (bytes[0] << 8) | bytes[1];
    };
    for(size_t i = 0; i + wide < length;) {
        uint32_t cp = wide ? readUnit(src + i) : src[i];
        i += wide ? 2 : 1;
        if(!cp) break;
        if(cp == '\n') cp = ' ';
        if(cp < 0x20) continue;

        if(wide && cp >= 0xD800 && cp <= 0xDFFF) {
            const uint32_t low = i + 1 < length ? readUnit(src + i) : 0;
            if(cp <= 0xDBFF && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            } else {
                cp = 0xFFFD;
            }
        }

        if(cp < 0x80 || (!wide && encoding != 0)) {
            if(written + 1 >= sizeof(out)) break;
            out[written++] = char(cp);
        } else {
            const unsigned trailing = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
            if(written + trailing + 1 >= sizeof(out)) break;
            const uint8_t lead = trailing == 1 ? 0xC0 : trailing == 2 ? 0xE0 : 0xF0;
            out[written++] = char(lead | (cp >> (6 * trailing)));
            for(unsigned n = trailing; n; --n)
                out[written++] = char(0x80 | ((cp >> (6 * (n - 1))) & 0x3F));
        }
    }
    out[written] = 0;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::latinToUTF8(char* buff, size_t bufflen){
    // most stations send  strings in UTF-8 but a few sends in latin. To standardize this, all latin strings are
    // converted to UTF-8. If UTF-8 is already present, nothing is done and true is returned.
    // A conversion to UTF-8 extends the string. Therefore it is necessary to know the buffer size. If the converted
    // string does not fit into the buffer, false is returned
    // utf8 bytelength: >=0xF0 3 bytes, >=0xE0 2 bytes, >=0xC0 1 byte, e.g. e293ab is ⓫

    uint16_t pos = 0;
    uint8_t  ext_bytes = 0;
    uint16_t len = strlen(buff);
    uint8_t  c;

    while(pos < len){
        c = buff[pos];
        if(c >= 0xC2) {    // is UTF8 char
            pos++;
            if(c >= 0xC0 && buff[pos] < 0x80) {ext_bytes++; pos++;}
            if(c >= 0xE0 && buff[pos] < 0x80) {ext_bytes++; pos++;}
            if(c >= 0xF0 && buff[pos] < 0x80) {ext_bytes++; pos++;}
        }
        else pos++;
    }
    if(!ext_bytes) return true; // is UTF-8, do nothing

    pos = 0;

    while(buff[pos] != 0){
        len = strlen(buff);
        if(buff[pos] >= 0x80 && buff[pos+1] < 0x80){       // is not UTF8, is latin?
            for(int i = len+1; i > pos; i--){
                buff[i+1] = buff[i];
            }
            uint8_t c = buff[pos];
            buff[pos++] = 0xc0 | ((c >> 6) & 0x1f);      // 2+1+5 bits
            buff[pos++] = 0x80 | ((char)c & 0x3f);       // 1+1+6 bits
        }
        pos++;
        if(pos > bufflen -3){
            buff[bufflen -1] = '\0';
            return false; // do not overwrite
        }
    }
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
size_t Audio::readAudioHeader(uint32_t bytes){
    size_t bytesReaded = 0;
    if(m_codec == CODEC_WAV){
        int res = read_WAV_Header(InBuff.getReadPtr(), bytes);
        if(res >= 0) bytesReaded = res;
        else if(isRunning()) {
            AUDIO_ERROR("Invalid or unsupported WAV header");
            stopSong();
        }
    }
    if(m_codec == CODEC_MP3){
        int res = read_ID3_Header(InBuff.getReadPtr(), bytes);
        if(res >= 0) bytesReaded = res;
        else{ // error, skip header
            m_controlCounter = 100;
            eofHeader = true;
        }
    }
    if(m_codec == CODEC_M4A){
        int res = read_M4A_Header(InBuff.getReadPtr(), bytes);
        if(res >= 0) bytesReaded = res;
        else{ // error, skip header
            m_controlCounter = 100;
            eofHeader = true;
        }
    }
    if(m_codec == CODEC_AAC){
        // stream only, no header
        m_audioDataSize = getFileSize();
        m_controlCounter = 100;
        eofHeader = true;
    }
    if(m_codec == CODEC_FLAC){
        int res = read_FLAC_Header(InBuff.getReadPtr(), bytes);
        if(res >= 0) bytesReaded = res;
        else{ // error, skip header
            stopSong();
            m_controlCounter = 100;
            eofHeader = true;
        }
    }
    if(m_codec == CODEC_OGG || m_codec == CODEC_OGG_FLAC || m_codec == CODEC_OGG_OPUS){
        const int res = read_OGG_Header(InBuff.getReadPtr(), bytes);
        if (res >= 0) bytesReaded = res;
    }
    if(!isRunning()){
        return 0;
    }
    return bytesReaded;
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::read_WAV_Header(uint8_t* data, size_t len) {
    static size_t headerSize, remaining;
    static bool haveFormat;
    const auto le32 = [](const uint8_t* p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    };
    switch(m_controlCounter) {
        case 0:
            if(len < 12) return 0;
            if(memcmp(data,"RIFF",4) || memcmp(data+8,"WAVE",4)) return -1;
            if(getDatamode() == AUDIO_LOCALFILE) m_contentlength=getFileSize();
            headerSize=12;
            remaining=0;
            haveFormat=false;
            m_controlCounter=1;
            return 12;
        case 1: {
            if(len < 8) return 0;
            const size_t chunkSize=le32(data+4);
            headerSize+=8;
            if(!memcmp(data,"data",4)) {
                if(!haveFormat) return -1;
                m_audioDataStart=headerSize;
                m_audioDataSize=chunkSize ? chunkSize :
                    (m_contentlength>headerSize ? m_contentlength-headerSize : 0);
                m_controlCounter=100;
                eofHeader=true;
                AUDIO_INFO("Audio-Length: %u",m_audioDataSize);
                if(audio_progress) audio_progress(headerSize,m_audioDataSize);
                return 8;
            }
            if(chunkSize > SIZE_MAX-1) return -1;
            remaining=chunkSize+(chunkSize & 1);
            if(!memcmp(data,"fmt ",4)) {
                if(chunkSize < 16) return -1;
                m_controlCounter=2;
            } else if(remaining) m_controlCounter=3;
            return 8;
        }
        case 2: {
            if(len < 16) return 0;
            const uint16_t format=data[0] | (uint16_t(data[1]) << 8);
            const uint16_t channels=data[2] | (uint16_t(data[3]) << 8);
            const uint32_t rate=le32(data+4);
            const uint16_t bits=data[14] | (uint16_t(data[15]) << 8);
            if(format!=1 || (channels!=1 && channels!=2) ||
               (bits!=8 && bits!=16) || !rate) {
                if(getDatamode()==AUDIO_LOCALFILE && audio_unsupported) {
                    audio_unsupported("Unsupported WAV audio parameters");
                    stopSong();
                }
                return -1;
            }
            if(!setBitsPerSample(bits) || !setChannels(channels) || !setSampleRate(rate)) return -1;
            setBitrate(channels*rate*bits);
            haveFormat=true;
            headerSize+=16;
            remaining-=16;
            m_controlCounter=remaining ? 3 : 1;
            return 16;
        }
        case 3: {
            const size_t skipped=min(len,remaining);
            headerSize+=skipped;
            remaining-=skipped;
            if(!remaining) m_controlCounter=1;
            return skipped;
        }
        default: return -1;
    }
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::read_FLAC_Header(uint8_t *data, size_t len) {
    static size_t headerSize;
    static size_t retvalue;
    static bool   f_lastMetaBlock;

    if(m_controlCounter == FLAC_BEGIN) {  // init
        headerSize = 0;
        retvalue = 0;
        m_audioDataStart = 0;
        f_lastMetaBlock = false;
        m_controlCounter = FLAC_MAGIC;
        if(getDatamode() == AUDIO_LOCALFILE){
            m_contentlength = getFileSize();
            AUDIO_INFO("Content-Length: %lu", m_contentlength);
        }
        return 0;
    }
    if(retvalue) {
        if(retvalue > len) { // if returnvalue > bufferfillsize
            if(len > InBuff.getMaxBlockSize()) len = InBuff.getMaxBlockSize();
            retvalue -= len; // and wait for more bufferdata
            return len;
        }
        size_t tmp = retvalue;
        retvalue = 0;
        return tmp;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_MAGIC) { /* check MAGIC STRING */
        if(specialIndexOf(data, "fLaC", 10) != 0) {
            stopSong();
            return -1;
        }
        m_controlCounter = FLAC_MBH;
        headerSize = 4;
        retvalue = 4;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_MBH) { /* METADATA_BLOCK_HEADER */
        uint8_t blockType = *data;
        if(!f_lastMetaBlock){
            if(blockType & 128) {f_lastMetaBlock = true;}
            blockType &= 127;
            if(blockType == 0) m_controlCounter = FLAC_SINFO;
            if(blockType == 1) m_controlCounter = FLAC_PADDING;
            if(blockType == 2) m_controlCounter = FLAC_APP;
            if(blockType == 3) m_controlCounter = FLAC_SEEK;
            if(blockType == 4) m_controlCounter = FLAC_VORBIS;
            if(blockType == 5) m_controlCounter = FLAC_CUESHEET;
            if(blockType == 6) m_controlCounter = FLAC_PICTURE;
            headerSize += 1;
            retvalue = 1;
            return 0;
        }
        m_controlCounter = FLAC_OKAY;
        eofHeader = true;
        m_audioDataStart = headerSize;
        m_audioDataSize = m_contentlength > m_audioDataStart ? m_contentlength - m_audioDataStart : 0;
        AUDIO_INFO("Audio-Length: %u", m_audioDataSize);
        if(audio_progress) audio_progress(m_audioDataStart, m_audioDataSize);
        retvalue = 0;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_SINFO) { /* Stream info block */
        size_t l = bigEndian(data, 3);
        vTaskDelay(2);
        m_flacMaxBlockSize = bigEndian(data + 5, 2);
        AUDIO_INFO("FLAC maxBlockSize: %u", m_flacMaxBlockSize);
        vTaskDelay(2);
        m_flacMaxFrameSize = bigEndian(data + 10, 3);
        if(m_flacMaxFrameSize){
            AUDIO_INFO("FLAC maxFrameSize: %u", m_flacMaxFrameSize);
        }
        else {
            AUDIO_INFO("FLAC maxFrameSize: N/A");
        }
        if(m_flacMaxFrameSize > 65535) {
            stopSong();
            return -1;
        }
//        InBuff.changeMaxBlockSize(m_flacMaxFrameSize);
        vTaskDelay(2);
        uint32_t nextval = bigEndian(data + 13, 3);
        m_flacSampleRate = nextval >> 4;
        if(!FLACSampleRateSupported(m_flacSampleRate)) {
            const char* message = "FLAC sample rate outside supported 8000..48000 Hz range";
            if(audio_unsupported) audio_unsupported(message);
            else AUDIO_ERROR("%s", message);
            stopSong();return -1;
        }
        AUDIO_INFO("FLAC sampleRate: %lu", m_flacSampleRate);
        vTaskDelay(2);
        m_flacNumChannels = ((nextval & 0x06) >> 1) + 1;
        AUDIO_INFO("FLAC numChannels: %u", m_flacNumChannels);
        vTaskDelay(2);
        uint8_t bps = (nextval & 0x01) << 4;
        bps += (*(data +16) >> 4) + 1;
        m_flacBitsPerSample = bps;
        if(bps==24 || m_flacMaxFrameSize>InBuff.getMaxBlockSize()) {
            if(!InBuff.havePSRAM() || InBuff.usableCapacity()<65535) { stopSong(); return -1; }
            InBuff.changeMaxBlockSize(65535);
        }
        if((bps != 8) && (bps != 16) && (bps != 24)){
            if(audio_unsupported) audio_unsupported("Unsupported FLAC bit depth");
            stopSong();
            return -1;
        }
        AUDIO_INFO("FLAC bitsPerSample: %u", m_flacBitsPerSample);
        m_flacTotalSamplesInStream = bigEndian(data + 17, 4);
        if(m_flacTotalSamplesInStream){
            AUDIO_INFO("total samples in stream: %lu", m_flacTotalSamplesInStream);
        }
        else{
            AUDIO_INFO("total samples in stream: N/A");
        }
        if(bps != 0 && m_flacTotalSamplesInStream) {
            AUDIO_INFO("audio file duration: %lu seconds", m_flacTotalSamplesInStream / m_flacSampleRate);
        }
        m_controlCounter = FLAC_MBH; // METADATA_BLOCK_HEADER
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_PADDING) { /* PADDING */
        size_t l = bigEndian(data, 3);
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_APP) { /* APPLICATION */
        size_t l = bigEndian(data, 3);
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_SEEK) { /* SEEKTABLE */
        size_t l = bigEndian(data, 3);
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_VORBIS) { /* VORBIS COMMENT */                          // field names
        const char fn[7][12] = {"TITLE", "VERSION", "ALBUM", "TRACKNUMBER", "ARTIST", "PERFORMER", "GENRE"};
        size_t l = bigEndian(data, 3);

        // Vorbis comments are length-prefixed; parse only when the whole block is present.
        if(len >= l + 3) {
            const uint8_t *p = data + 3;
            size_t remaining = l;
            bool found[7] = {};
            auto readLE32 = [](const uint8_t *value) -> uint32_t {
                return (uint32_t)value[0] | ((uint32_t)value[1] << 8) |
                       ((uint32_t)value[2] << 16) | ((uint32_t)value[3] << 24);
            };

            if(remaining >= 4) {
                uint32_t vendorLength = readLE32(p);
                p += 4;
                remaining -= 4;
                if(vendorLength <= remaining) {
                    p += vendorLength;
                    remaining -= vendorLength;
                    if(remaining >= 4) {
                        uint32_t commentCount = readLE32(p);
                        p += 4;
                        remaining -= 4;
                        for(uint32_t c = 0; c < commentCount && remaining >= 4; c++) {
                            uint32_t commentLength = readLE32(p);
                            p += 4;
                            remaining -= 4;
                            if(commentLength > remaining) break;
                            const uint8_t *comment = p;
                            for(int i = 0; i < 7; i++) {
                                size_t keyLength = strlen(fn[i]);
                                if(!found[i] && commentLength > keyLength && comment[keyLength] == '=' &&
                                   memcmp(comment, fn[i], keyLength) == 0) {
                                    size_t valueLength = commentLength - keyLength - 1;
                                    int written = snprintf(chbuf, sizeof(chbuf), "%s: %.*s", fn[i],
                                                           (int)valueLength, (const char*)comment + keyLength + 1);
                                    if(written >= 0) {
                                        for(size_t j = 0; chbuf[j]; j++) {
                                            if((uint8_t)chbuf[j] == 255) chbuf[j] = 0;
                                        }
                                        if(audio_id3data) audio_id3data(chbuf);
                                        found[i] = true;
                                    }
                                }
                            }
                            p += commentLength;
                            remaining -= commentLength;
                        }
                    }
                }
            }
        }
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_CUESHEET) { /* CUESHEET */
        size_t l = bigEndian(data, 3);
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == FLAC_PICTURE) { /* PICTURE */
        size_t l = bigEndian(data, 3);
        m_controlCounter = FLAC_MBH;
        retvalue = l + 3;
        headerSize += retvalue;
        return 0;
    }
    return 0;
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::read_ID3_Header(uint8_t *data, size_t len) {

    static size_t id3Size;
    static size_t headerSize;
    static uint8_t ID3version;
    static int ehsz = 0;
    static char tag[5];
    static char frameid[5];
    static size_t framesize = 0;
    static bool compressed = false;
    static bool APIC_seen = false;
    static size_t APIC_size = 0;
    static uint32_t APIC_pos = 0;
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 0){      /* read ID3 tag and ID3 header size */
        if(len < 10) return 0;
        if(getDatamode() == AUDIO_LOCALFILE){
            ID3version = 0;
            m_contentlength = getFileSize();
            AUDIO_INFO("Content-Length: %lu", m_contentlength);
        }
        m_controlCounter ++;
        APIC_seen = false;
        headerSize = 0;
        ehsz = 0;
        if(specialIndexOf(data, "ID3", 4) != 0) { // ID3 not found
            AUDIO_INFO("file has no mp3 tag, skip metadata");
            m_audioDataSize = m_contentlength;
            AUDIO_INFO("Audio-Length: %u", m_audioDataSize);
            //if(audio_progress) audio_progress(295903, m_audioDataSize);
            if(audio_progress) audio_progress(0, m_audioDataSize);
            return -1; // error, no ID3 signature found
        }
        ID3version = *(data + 3);
        switch(ID3version){
            case 2:
                m_f_unsync = (*(data + 5) & 0x80);
                m_f_exthdr = false;
                break;
            case 3:
            case 4:
                m_f_unsync = (*(data + 5) & 0x80); // bit7
                m_f_exthdr = (*(data + 5) & 0x40); // bit6 extended header
                break;
        };
        const uint8_t *sizeBytes = data + 6;
        if((sizeBytes[0] | sizeBytes[1] | sizeBytes[2] | sizeBytes[3]) & 0x80) return -1;
        const size_t tagBodySize = (size_t)(sizeBytes[0] & 0x7F) << 21 |
                                   (size_t)(sizeBytes[1] & 0x7F) << 14 |
                                   (size_t)(sizeBytes[2] & 0x7F) << 7  |
                                   (size_t)(sizeBytes[3] & 0x7F);
        id3Size = tagBodySize + 10;
        if(m_contentlength && (m_audioDataStart > m_contentlength ||
                               id3Size > m_contentlength - m_audioDataStart)) return -1;

        // Every read from now may be unsync'd
        AUDIO_INFO("ID3 framesSize: %i", id3Size);

        AUDIO_INFO("ID3 version: 2.%i", ID3version);

        if(ID3version == 2){
            m_controlCounter = 10;
        }
        headerSize = tagBodySize;
        m_ID3Size = id3Size;

        return 10;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 1){      // compute extended header size if exists
        m_controlCounter ++;
        if(m_f_exthdr) {
            if(len < 4) { m_controlCounter = 1; return 0; }
            AUDIO_INFO("ID3 extended header");
            const size_t extSize = bigEndian(data, 4);
            if(extSize < 4 || extSize > headerSize) { m_controlCounter = 98; return 0; }
            ehsz = extSize;
            headerSize -= 4;
            ehsz -= 4;
            return 4;
        }
        else{
            AUDIO_INFO("ID3 normal frames");
            return 0;
        }
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 2){      // skip extended header if exists
        if(ehsz > headerSize) { m_controlCounter = 98; return 0; }
        if(!ehsz) { m_controlCounter ++; return 0; }
        size_t skip = min((size_t)ehsz, (size_t)256);
        skip = min(skip, len);
        if(!skip) return 0;
        ehsz -= skip;
        headerSize -= skip;
        if(!ehsz) {
            m_controlCounter ++;
        }
        return skip; // Throw it away
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 3){      // read a ID3 frame, get the tag
        if(headerSize == 0){
            m_controlCounter = 99;
            return 0;
        }
        if(headerSize < 4) { m_controlCounter = 98; return 0; }
        if(len < 4) return 0;
        m_controlCounter ++;
        frameid[0] = *(data + 0);
        frameid[1] = *(data + 1);
        frameid[2] = *(data + 2);
        frameid[3] = *(data + 3);
        frameid[4] = 0;
        for(uint8_t i = 0; i < 4; i++) tag[i] = frameid[i]; // tag = frameid

        headerSize -= 4;
        if(frameid[0] == 0 && frameid[1] == 0 && frameid[2] == 0 && frameid[3] == 0) {
            // We're in padding
            m_controlCounter = 98;  // all ID3 metadata processed
        }
        return 4;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 4){  // get the frame size
        if(headerSize < 6) { m_controlCounter = 98; return 0; }
        if(len < 6) return 0;

        if(ID3version == 4){
            framesize = bigEndian(data, 4, 7); // << 7
        }
        else {
            framesize = bigEndian(data, 4);  // << 8
        }
        uint8_t flag = *(data + 4); // skip 1st flag
        (void) flag;
        compressed = (*(data + 5)) & 0x80; // Frame is compressed using [#ZLIB zlib] with 4 bytes for 'decompressed
                                           // size' appended to the frame header.
        const size_t frameHeaderSize = compressed ? 10 : 6;
        if((compressed && (len < 10 || framesize < 4)) ||
           framesize > headerSize - 6 || frameHeaderSize > headerSize) {
            m_controlCounter = 98;
            return 0;
        }
        if(compressed) framesize -= 4; // The 4-byte uncompressed-size field is part of the frame body.
        headerSize -= frameHeaderSize;
        m_controlCounter = framesize ? 6 : 3;
        uint32_t decompsize = 0;
        if(compressed){
            if(m_f_Log) (void)0;
            decompsize = bigEndian(data + 6, 4);
            (void) decompsize;
            if(m_f_Log) (void)0;
            return frameHeaderSize;
        }
        return frameHeaderSize;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 5){      // If the frame is larger than 256 bytes, skip the rest
        if(framesize > headerSize) { m_controlCounter = 98; return 0; }
        size_t skip = min(framesize, (size_t)256);
        skip = min(skip, len);
        if(!skip && framesize) return 0;
        framesize -= skip;
        headerSize -= skip;
        if(!framesize) m_controlCounter = ID3version == 2 ? 10 : 3; // check next frame
        return skip;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 6){      // Read the value
        m_controlCounter = 5;       // only read 256 bytes
        char value[256];
        if(framesize > headerSize) { m_controlCounter = 98; return 0; }
        if(!len) { m_controlCounter = 6; return 0; }
        if(startsWith(tag, "APIC")) { // pass artwork through without text decoding
            if(getDatamode() == AUDIO_LOCALFILE){
                APIC_seen = true;
                APIC_pos = id3Size - headerSize;
                APIC_size = framesize;
            }
            return 0;
        }

        size_t fs = framesize;
        if(fs >255) fs = 255;
        if(fs > len) fs = len;
        framesize -= fs;
        headerSize -= fs;
        decodeId3Text(data, fs, value);
        showID3Tag(tag, value);
        return fs;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

    // -- section V2.2 only , greater Vers above ----
    if(m_controlCounter == 10){ // frames in V2.2, 3bytes identifier, 3bytes size descriptor
        if(headerSize < 6) { m_controlCounter = 98; return 0; }
        if(len < 6) return 0;
        size_t frameSize = bigEndian(data + 3, 3);
        if(frameSize > headerSize - 6) { m_controlCounter = 98; return 0; }
        frameid[0] = *(data + 0);
        frameid[1] = *(data + 1);
        frameid[2] = *(data + 2);
        frameid[3] = 0;
        for(uint8_t i = 0; i < 4; i++) tag[i] = frameid[i]; // tag = frameid
        headerSize -= 6;
        framesize = frameSize;
        m_controlCounter = framesize ? 6 : 10;
        return 6;
    }
    // -- end section V2.2 -----------

    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 98){ // skip all ID3 metadata (mostly spaces)
        if(headerSize) {
            size_t skip = min(headerSize, (size_t)256);
            skip = min(skip, len);
            if(!skip) return 0;
            headerSize -= skip;
            return skip;
        } else {
            m_controlCounter = 99;
            return 0;
        } // Throw it away
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == 99){ //  exist another ID3tag?
        if(len < 3) return 0;
        m_audioDataStart += id3Size;
        vTaskDelay(30);
        if((*(data + 0) == 'I') && (*(data + 1) == 'D') && (*(data + 2) == '3')) {
            m_controlCounter = 0;
            return 0;
        }
        else {
            m_controlCounter = 100; // ok
            eofHeader = true;
            m_audioDataSize = m_contentlength - m_audioDataStart;
            AUDIO_INFO("Audio-Length: %u", m_audioDataSize);
            if(audio_progress) audio_progress(m_audioDataStart, m_audioDataSize);
            if(APIC_seen && audio_id3image){
                size_t pos = audiofile.position();
                audio_id3image(audiofile, APIC_pos, APIC_size);
                audiofile.seek(pos); // the filepointer could have been changed by the user, set it back
            }
            return 0;
        }
    }
    return 0;
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::read_M4A_Header(uint8_t *data, size_t len) {
/*
       ftyp
         | - moov  -> trak -> ... -> mp4a contains raw block parameters
         |    L... -> ilst  contains artist, composer ....
       free (optional)
         |
       mdat contains the audio data                                                      */


    static size_t headerSize = 0;
    static size_t retvalue = 0;
    static size_t atomsize = 0;
    static size_t audioDataPos = 0;
    static size_t trackRemaining = 0;
    static size_t ilstRemaining = 0;
    static uint16_t ilstReported = 0;
    static bool haveAudioConfig = false;

    if(retvalue) {
        if(retvalue > len) { // if returnvalue > bufferfillsize
            if(len > InBuff.getMaxBlockSize()) len = InBuff.getMaxBlockSize();
            retvalue -= len; // and wait for more bufferdata
            return len;
        }
        else {
            size_t tmp = retvalue;
            retvalue = 0;
            return tmp;
        }
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_BEGIN) {  // init
        headerSize = 0;
        retvalue = 0;
        atomsize = 0;
        audioDataPos = 0;
        trackRemaining = 0;
        ilstRemaining = 0;
        ilstReported = 0;
        haveAudioConfig = false;
        if(getDatamode() == AUDIO_LOCALFILE) m_contentlength = getFileSize();
        m_controlCounter = M4A_FTYP;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_FTYP) { /* check_m4a_file */
        if(len < 10) return 0;
        atomsize = bigEndian(data, 4); // length of first atom
        if(atomsize < 12 || (m_contentlength && atomsize > m_contentlength) ||
           specialIndexOf(data, "ftyp", 10) != 4) {
            stopSong();
            return -1;
        }
        const size_t brandLen = min(atomsize, size_t(256));
        if(len < brandLen) return 0;
        bool supportedBrand = !memcmp(data + 8, "M4A ", 4) || !memcmp(data + 8, "isom", 4);
        for(size_t pos = 16; !supportedBrand && pos + 4 <= brandLen; pos += 4) {
            supportedBrand = !memcmp(data + pos, "M4A ", 4) || !memcmp(data + pos, "isom", 4);
        }
        if(!supportedBrand) {
            stopSong();
            return -1;
        }

        m_controlCounter = M4A_CHK;
        retvalue = atomsize;
        headerSize = atomsize;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_CHK) { /* check  Tag */
        if(len < 10) return 0;
        atomsize = bigEndian(data, 4); // length of this atom
        if(specialIndexOf(data, "moov", 10) == 4) {
            if(atomsize < 8 || (m_contentlength &&
               (headerSize > m_contentlength || atomsize > m_contentlength - headerSize))) {
                stopSong();
                return -1;
            }
            m_controlCounter = M4A_MOOV;
            return 0;
        }
        else if(specialIndexOf(data, "free", 10) == 4) {
            if(atomsize < 8 || (m_contentlength &&
               (headerSize > m_contentlength || atomsize > m_contentlength - headerSize))) {
                stopSong();
                return -1;
            }
            retvalue = atomsize;
            headerSize += atomsize;
            return 0;
        }
        else if(specialIndexOf(data, "mdat", 10) == 4) {
            if(atomsize && atomsize < 8) { stopSong(); return -1; }
            m_controlCounter = M4A_MDAT;
            return 0;
        }
        else {
            if(atomsize < 8 || (m_contentlength &&
               (headerSize > m_contentlength || atomsize > m_contentlength - headerSize))) {
                stopSong();
                return -1;
            }
            char atomName[5];
            (void)atomName;
            atomName[0] = *data;
            atomName[1] = *(data + 1);
            atomName[2] = *(data + 2);
            atomName[3] = *(data + 3);
            atomName[4] = 0;

            if(m_f_Log) (void)0;

            retvalue = atomsize;
            headerSize += atomsize;
            return 0;
        }
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_MOOV) {  // moov
        if(len < 10) return 0;
        if(atomsize < 8) { stopSong(); return -1; }
        const size_t searchLen = (len < atomsize) ? len : atomsize;
        if(atomsize <= 10) {
            m_controlCounter = M4A_CHK;
            retvalue = atomsize;
            headerSize += atomsize;
            return 0;
        }
        if(searchLen <= 10) return 0;
        // we are looking for track and ilst
        const int trak = specialIndexOf(data, "trak", searchLen);
        if(trak >= 4) {
            const size_t trakSize = bigEndian(data + trak - 4, 4);
            if(trakSize < 8 || trakSize - 4 > atomsize - size_t(trak)) {
                stopSong();
                return -1;
            }
            retvalue = trak;
            atomsize -= trak;
            headerSize += trak;
            trackRemaining = trakSize - 4; // the data pointer starts at the trak type
            m_controlCounter = M4A_TRAK;
            return 0;
        }
        const int ilst = specialIndexOf(data, "ilst", searchLen);
        if(ilst >= 4) {
            const size_t ilstSize = bigEndian(data + ilst - 4, 4);
            if(ilstSize < 8 || ilstSize - 4 > atomsize - size_t(ilst)) {
                stopSong();
                return -1;
            }
            retvalue = ilst;
            atomsize -= ilst;
            headerSize += ilst;
            ilstRemaining = ilstSize - 4; // the data pointer starts at the ilst type
            ilstReported = 0;
            m_controlCounter = M4A_ILST;
            return 0;
        }
        const size_t advance = searchLen - 10; // retain lookahead for a split atom name
        if(atomsize > advance) {
            atomsize -= advance;
            headerSize += advance;
            retvalue = advance;
        } else {
            m_controlCounter = M4A_CHK;
            retvalue = atomsize;
            headerSize += atomsize;
        }
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_TRAK) {  // trak
        const size_t trackLen = (len < trackRemaining) ? len : trackRemaining;
        const auto skipTrack = [&]() {
            retvalue = trackRemaining;
            headerSize += trackRemaining;
            atomsize -= trackRemaining;
            trackRemaining = 0;
            m_controlCounter = M4A_MOOV;
        };
        const int esds = specialIndexOf(data, "esds", trackLen);
        if(esds >= 0) {
            if(esds < 4) {
                if(trackLen == trackRemaining) { stopSong(); return -1; }
                return 0;
            }
            const size_t esdsOffset = size_t(esds) - 4;
            const size_t esdsSize = bigEndian(data + esdsOffset, 4);
            if(esdsSize < 45 || esdsSize > trackRemaining - esdsOffset) {
                stopSong();
                return -1;
            }
            if(size_t(esds) + 41 > trackLen) {
                const int sampleEntry = specialIndexOf(data, "mp4a", trackLen);
                if(trackLen == trackRemaining) { stopSong(); return -1; }
                const size_t advance = (sampleEntry >= 0 && size_t(sampleEntry) < esdsOffset) ? sampleEntry : esdsOffset;
                headerSize += advance;
                atomsize -= advance;
                trackRemaining -= advance;
                return advance;
            }
            // Packaging/Encapsulation And Setup Data
            uint8_t *pos = data + esds;
            uint8_t len_of_OD  = *(pos + 12); // length of this OD (which includes the next 2 tags)
            (void)len_of_OD;
            uint8_t len_of_ESD = *(pos + 20); // length of this Elementary Stream Descriptor
            (void)len_of_ESD;
            uint8_t audioType  = *(pos + 21);

            if     (audioType == 0x40) {AUDIO_INFO("AudioType: MPEG4 / Audio");} // ObjectTypeIndication
            else if(audioType == 0x66) {AUDIO_INFO("AudioType: MPEG2 / Audio");}
            else if(audioType == 0x69) {AUDIO_INFO("AudioType: MPEG2 / Audio Part 3");} // Backward Compatible Audio
            else if(audioType == 0x6B) {AUDIO_INFO("AudioType: MPEG1 / Audio");}
            else                       {AUDIO_INFO("unknown Audio Type %x", audioType);}

            uint8_t streamType = *(pos + 22);
            streamType = streamType >> 2;  // 6 bits
            if(streamType!= 5) { (void)0; }

            uint32_t maxBr = bigEndian(pos + 26, 4); // max bitrate
            AUDIO_INFO("max bitrate: %lu", maxBr);

            uint32_t avrBr = bigEndian(pos + 30, 4); // avg bitrate
            AUDIO_INFO("avr bitrate: %lu", avrBr);

            uint16_t ASC   = bigEndian(pos + 39, 2);

            uint8_t objectType = ASC >> 11; // first 5 bits

            if     (objectType == 1) {AUDIO_INFO("AudioObjectType: AAC Main");} // Audio Object Types
            else if(objectType == 2) {AUDIO_INFO("AudioObjectType: AAC Low Complexity");}
            else if(objectType == 3) {AUDIO_INFO("AudioObjectType: AAC Scalable Sample Rate");}
            else if(objectType == 4) {AUDIO_INFO("AudioObjectType: AAC Long Term Prediction");}
            else if(objectType == 5) {AUDIO_INFO("AudioObjectType: AAC Spectral Band Replication");}
            else if(objectType == 6) {AUDIO_INFO("AudioObjectType: AAC Scalable");}
            else                     {AUDIO_INFO("unknown Audio Type %x", audioType);}

            const uint32_t samplingFrequencies[13] = {
                    96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350
            };
            const uint8_t sRate = (ASC >> 7) & 15;
            if(sRate < sizeof(samplingFrequencies) / sizeof(*samplingFrequencies)) {
                m_m4aAacRate = samplingFrequencies[sRate];
                AUDIO_INFO("Sampling Frequency: %lu", m_m4aAacRate);
            }

            uint8_t chConfig = (ASC & 0x78) >> 3;  // next 4 bits
            if(chConfig == 0) AUDIO_INFO("Channel Configurations: AOT Specifc Config");
            if(chConfig == 1) AUDIO_INFO("Channel Configurations: front-center");
            if(chConfig == 2) AUDIO_INFO("Channel Configurations: front-left, front-right");
            if(chConfig == 1 || chConfig == 2) m_m4aAacChannels = chConfig;

            uint8_t frameLengthFlag     = (ASC & 0x04);
            uint8_t dependsOnCoreCoder  = (ASC & 0x02);
            (void)dependsOnCoreCoder;
            uint8_t extensionFlag       = (ASC & 0x01);
            (void)extensionFlag;

            if(frameLengthFlag == 0) AUDIO_INFO("AAC FrameLength: 1024 bytes");
            if(frameLengthFlag == 1) AUDIO_INFO("AAC FrameLength: 960 bytes");
        }
        const int mp4a = specialIndexOf(data, "mp4a", trackLen);
        if(mp4a >= 0) {
            if(size_t(mp4a) + 30 > trackLen) {
                if(trackLen == trackRemaining) { stopSong(); return -1; }
                headerSize += mp4a;
                atomsize -= mp4a;
                trackRemaining -= mp4a;
                return mp4a; // keep the partial sample entry for the next buffer fill
            }
            int offset = mp4a;
            int channel = bigEndian(data + offset + 20, 2); // audio parameter must be set before starting
            int bps     = bigEndian(data + offset + 22, 2); // the aac decoder. There are RAW blocks only in m4a
            int srate   = bigEndian(data + offset + 26, 4); //
            setBitsPerSample(bps);
            setChannels(channel);
            setSampleRate(srate);
            setBitrate(bps * channel * srate);
            AUDIO_INFO("ch; %i, bps: %i, sr: %i", channel, bps, srate);
            haveAudioConfig = true;
            if(audioDataPos && getDatamode() == AUDIO_LOCALFILE) {
                m_audioDataStart = audioDataPos;
                m_f_playing = false;
                InBuff.resetBuffer();
                if(!audiofile.seek(audioDataPos)) { stopSong(); return -1; }
                if(audio_progress) audio_progress(m_audioDataStart, m_audioDataSize);
                m_controlCounter = M4A_OKAY;
                eofHeader = true;
                return 0;
            }
            skipTrack();
            return 0;
        }
        if(trackLen == trackRemaining) {
            skipTrack();
            return 0;
        }
        const size_t advance = (trackLen > 10) ? trackLen - 10 : 0;
        if(!advance) return 0;
        headerSize += advance;
        atomsize -= advance;
        trackRemaining -= advance;
        return advance;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_ILST) {  // ilst
        const size_t ilstLen = (len < ilstRemaining) ? len : ilstRemaining;
        const char info[12][6] = { "nam\0", "ART\0", "alb\0", "too\0",  "cmt\0",  "wrt\0",
                                   "tmpo\0", "trkn\0","day\0", "cpil\0", "aART\0", "gen\0"};
        size_t pendingOffset = SIZE_MAX;
        int offset;
        for(int i=0; i < 12; i++){
            if(ilstReported & (1u << i)) continue;
            offset = specialIndexOf(data, info[i], ilstLen, true);  // seek info[] with '\0'
            if(offset >= 0) {
                if(size_t(offset) + 7 > ilstLen) {
                    pendingOffset = min(pendingOffset, size_t(offset));
                    continue;
                }
                const size_t sizeOffset = size_t(offset) + 3;
                const size_t dataAtomSize = bigEndian(data + sizeOffset, 4);
                const size_t valueOffset = size_t(offset) + 19;
                if(dataAtomSize < 16 || dataAtomSize > ilstRemaining - sizeOffset || valueOffset > ilstRemaining) continue;
                const size_t valueLen = dataAtomSize - 16;
                const size_t copyLen = min(valueLen, size_t(254));
                if(valueOffset > ilstLen || copyLen > ilstLen - valueOffset) {
                    pendingOffset = min(pendingOffset, size_t(offset));
                    continue;
                }
                char value[256];
                const uint8_t *end = copyLen ? static_cast<const uint8_t *>(memchr(data + valueOffset, 0, copyLen)) : nullptr;
                size_t tmp = end ? size_t(end - (data + valueOffset)) : copyLen;
                memcpy(value, (data + valueOffset), tmp);
                value[tmp] = 0;
                chbuf[0] = 0;
                if(i == 0)  sprintf(chbuf, "Title: %s", value);
                if(i == 1)  sprintf(chbuf, "Artist: %s", value);
                if(i == 2)  sprintf(chbuf, "Album: %s", value);
                if(i == 3)  sprintf(chbuf, "Encoder: %s", value);
                if(i == 4)  sprintf(chbuf, "Comment: %s", value);
                if(i == 5)  sprintf(chbuf, "Composer: %s", value);
                if(i == 6)  sprintf(chbuf, "BPM: %s", value);
                if(i == 7)  sprintf(chbuf, "Track Number: %s", value);
                if(i == 8)  sprintf(chbuf, "Year: %s", value);
                if(i == 9)  sprintf(chbuf, "Compile: %s", value);
                if(i == 10) sprintf(chbuf, "Album Artist: %s", value);
                if(i == 11) sprintf(chbuf, "Types of: %s", value);
                if(chbuf[0] != 0) {
                    if(audio_id3data) audio_id3data(chbuf);
                }
                ilstReported |= uint16_t(1u << i);
            }
        }
        if(ilstRemaining <= len) {
            const size_t consumed = ilstRemaining;
            headerSize += consumed;
            atomsize -= consumed;
            ilstRemaining = 0;
            ilstReported = 0;
            m_controlCounter = M4A_MOOV;
            return consumed;
        }
        size_t advance = (ilstLen > 10) ? ilstLen - 10 : 0;
        if(pendingOffset < advance) advance = pendingOffset;
        if(!advance) return 0;
        headerSize += advance;
        atomsize -= advance;
        ilstRemaining -= advance;
        return advance;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter == M4A_MDAT) {  // mdat
        const uint32_t mdatSize = bigEndian(data, 4);
        audioDataPos = (getDatamode() == AUDIO_LOCALFILE && !haveAudioConfig) ? headerSize + 8 : 0;
        const size_t payloadStart = headerSize + 8;
        if(mdatSize) {
            m_audioDataSize = mdatSize - 8;
            if(m_contentlength) {
                const size_t remaining = (m_contentlength > payloadStart) ? m_contentlength - payloadStart : 0;
                if(m_audioDataSize > remaining) m_audioDataSize = remaining;
            }
        } else {
            m_audioDataSize = (m_contentlength > payloadStart) ? m_contentlength - payloadStart : 0;
        }
        AUDIO_INFO( "Audio-Length: %u",m_audioDataSize);
        retvalue = 8;
        headerSize += 8;
        m_controlCounter = M4A_AMRDY;  // last step before starting the audio
        return 0;
    }

    if(m_controlCounter == M4A_AMRDY){ // almost ready
        if(getDatamode() == AUDIO_LOCALFILE && !haveAudioConfig) {
            if(!audioDataPos || !m_audioDataSize) { stopSong(); return -1; }
            retvalue = m_audioDataSize;
            headerSize += m_audioDataSize;
            m_controlCounter = M4A_CHK;
            return 0;
        }
        m_audioDataStart = headerSize;
//        m_contentlength = headerSize + m_audioDataSize; // after this mdat atom there may be other atoms
        if(audio_progress) audio_progress(m_audioDataStart, m_audioDataSize);
        if(getDatamode() == AUDIO_LOCALFILE){
            AUDIO_INFO("Content-Length: %lu", m_contentlength);
            if(!audiofile.seek(m_audioDataStart)) { stopSong(); return -1; }
            InBuff.resetBuffer();
        }
        m_controlCounter = M4A_OKAY; // that's all
        eofHeader = true;
        return 0;
    }
    // this section should never be reached
    return 0;
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::read_OGG_Header(uint8_t* data, size_t len) {
    auto fail = [this](const char* message,bool unsupported=false) {
        recordOggError(message);
        if (unsupported && audio_unsupported) audio_unsupported(message);
        else if (audio_error) audio_error(message);
        stopSong();
        return -1;
    };
    if (!m_oggFlac) return fail("Ogg-FLAC reader unavailable");
    const size_t consumed = m_oggFlac->feed(data, len);
    if (m_oggFlac->error) return fail(m_oggFlac->error);
    if (!m_oggFlac->ready) return consumed;
    const uint8_t* packet = m_oggFlac->packet;
    const size_t size = m_oggFlac->packetSize;
    const bool opusIdentification = !m_oggFlac->mappingSeen && size >= 8 &&
        !memcmp(packet, "OpusHead", 8);
    if(opusIdentification || (m_oggFlac->mappingSeen && m_codec == CODEC_OGG_OPUS)) {
        if(opusIdentification) {
            resetLiveBitrate();
            FLACDecoder_FreeBuffers();
            if(LEOpus::packetHeader(packet,size)<0)
                return fail("Invalid OpusHead, unsupported channel mapping, or insufficient PSRAM");
            m_codec=CODEC_OGG_OPUS;
            m_oggFlac->mappingSeen=true;
            m_oggFlac->headersLeft=1;
            m_oggFlac->songTitleSeen=false;
            m_oggFlac->opusOutputFrames=0;
            oggCodec.store(3);oggChannels.store(LEOpus::channels());
            oggSampleRate.store(48000);oggMaxBlockFrames.store(2880);oggBits.store(16);
        } else {
            if(m_oggFlac->headersLeft!=1 || size<16 || memcmp(packet,"OpusTags",8))
                return fail("Invalid OpusTags header");
            // OpusTags allows trailing padding. Bound the comment payload
            // before passing it to the shared Vorbis-comment metadata parser.
            size_t pos=8;
            auto le32=[](const uint8_t* p)->uint32_t {
                return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
            };
            uint32_t vendor=le32(packet+pos);pos+=4;
            if(vendor>size-pos) return fail("Invalid OpusTags vendor length");
            pos+=vendor;
            if(size-pos<4) return fail("Invalid OpusTags comment count");
            uint32_t count=le32(packet+pos);pos+=4;
            if(count>(size-pos)/4) return fail("Invalid OpusTags comment count");
            for(uint32_t i=0;i<count;++i) {
                if(size-pos<4) return fail("Truncated OpusTags comment");
                uint32_t n=le32(packet+pos);pos+=4;
                if(n>size-pos) return fail("Invalid OpusTags comment length");
                pos+=n;
            }
            char title[BUFLEN];
            if(FlacMetadata::songTitle(packet+8,pos-8,title,sizeof(title))) {
                m_oggFlac->songTitleSeen=true;
                if(audio_showstreamtitle) audio_showstreamtitle(title);
            } else if(m_oggFlac->chains && !m_f_metadata && audio_showstreamtitle) audio_showstreamtitle("");
            m_oggFlac->headersLeft=0;m_oggFlac->readingHeaders=false;
            setChannels(LEOpus::channels());setSampleRate(48000);setBitsPerSample(16);
            setBitrate(0);m_controlCounter=100;eofHeader=true;m_f_playing=true;
            m_PlayingStartTime=millis();m_audioCurrentTime=0;
            if(audio_info) audio_info("format is opus");
            showCodecParams();
        }
        oggChains.store(m_oggFlac->chains);
        m_oggFlac->release();
        return consumed;
    }
    const bool vorbisIdentification = !m_oggFlac->mappingSeen && size >= 7 &&
        packet[0] == 1 && !memcmp(packet + 1, "vorbis", 6);
    if(vorbisIdentification)return fail("Ogg Vorbis decoder is disabled",true);
    bool lastMetadata = false;
    if (!m_oggFlac->mappingSeen) {
        // A chained stream may switch between Opus and FLAC.
        resetLiveBitrate();
        LEOpus::resetPacketDecoder();
        m_codec = CODEC_OGG;
        oggCodec.store(1); oggChannels.store(2);
        // Ogg FLAC mapping v1: marker, version, header count, fLaC, STREAMINFO.
        if (size != 51 || packet[0] != 0x7f || memcmp(packet + 1, "FLAC", 4) ||
            packet[5] != 1 || packet[6] != 0 || memcmp(packet + 9, "fLaC", 4) ||
            (packet[13] & 0x7f) != 0 || bigEndian(packet + 14, 3) != 34)
            return fail("Unsupported Ogg codec or FLAC mapping",true);
        const uint8_t* info = packet + 17;
        m_flacMaxBlockSize = bigEndian(info + 2, 2);
        m_flacMaxFrameSize = bigEndian(info + 7, 3);
        const uint32_t format = bigEndian(info + 10, 3);
        m_flacSampleRate = format >> 4;
        m_flacNumChannels = ((format >> 1) & 7) + 1;
        m_flacBitsPerSample = (((format & 1) << 4) | (info[13] >> 4)) + 1;
        // Mono/stereo 16- or 24-bit FLAC. Side subframes may require 25 bits;
        // the decoder reconstructs those in its existing int32 PSRAM storage.
        if (!FLACSampleRateSupported(m_flacSampleRate) || m_flacBitsPerSample > 24)
            return fail("Ogg-FLAC exceeds the supported sample rate or bit depth",true);
        if (!m_flacMaxBlockSize || m_flacMaxBlockSize > 8192 ||
            m_flacMaxFrameSize > 65535 ||
            (m_flacNumChannels != 1 && m_flacNumChannels != 2) ||
            (m_flacBitsPerSample != 16 && m_flacBitsPerSample != 24))
            return fail("Ogg-FLAC parameters exceed decoder limits");
        // A live stream may report zero total samples. Preserve the legacy
        // 32-bit field without truncating a larger 36-bit total.
        m_flacTotalSamplesInStream = (info[13] & 15) ? 0 : bigEndian(info + 14, 4);
        m_oggFlac->headersLeft = bigEndian(packet + 7, 2);
        m_oggFlac->headersCounted = m_oggFlac->headersLeft != 0;
        m_oggFlac->mappingSeen = true;
        m_oggFlac->songTitleSeen = false;
        lastMetadata = (packet[13] & 0x80) != 0;
    } else {
        if (size < 4 || bigEndian(packet + 1, 3) != size - 4 ||
            (packet[0] & 0x7f) == 0 || (packet[0] & 0x7f) == 127)
            return fail("Invalid Ogg-FLAC metadata packet");
        lastMetadata = (packet[0] & 0x80) != 0;
        if (m_oggFlac->headersCounted) {
            if (!m_oggFlac->headersLeft) return fail("Extra Ogg-FLAC metadata packet");
            --m_oggFlac->headersLeft;
        }
    }
    if (lastMetadata && m_oggFlac->headersLeft)
        return fail("Ogg-FLAC metadata count mismatch");
    if (!lastMetadata && m_oggFlac->headersCounted && !m_oggFlac->headersLeft)
        return fail("Ogg-FLAC last metadata flag missing");
    if ((packet[0] & 0x7f) == 4 && audio_showstreamtitle) {
        // Read comments once per logical stream, outside the PCM/FFT hot path.
        char title[BUFLEN];
        if (FlacMetadata::songTitle(packet + 4, size - 4, title, sizeof(title))) {
            m_oggFlac->songTitleSeen = true;
            audio_showstreamtitle(title);
        } // Bad/unsupported comments do not stop otherwise valid audio.
    }
    if (lastMetadata && !m_oggFlac->songTitleSeen && m_oggFlac->chains &&
        !m_f_metadata && audio_showstreamtitle) {
        // Do not retain the previous song when a new chain has no title.
        // Inline ICY streams keep their existing independent title path.
        audio_showstreamtitle("");
    }
    m_oggFlac->release();
    if (!lastMetadata) return consumed;
    if (!FLACDecoder_AllocateBuffers(m_flacMaxBlockSize, m_flacNumChannels))
        return fail("Ogg-FLAC decoder allocation failed");
    FLACSetRawBlockParams(m_flacNumChannels, m_flacSampleRate,
                         m_flacBitsPerSample, m_flacTotalSamplesInStream, 0);
    setChannels(m_flacNumChannels);
    if(getSampleRate()!=m_flacSampleRate && !setSampleRate(m_flacSampleRate))
        return fail("FLAC I2S sample-rate configuration failed");
    if(!setBitsPerSample(m_flacBitsPerSample)) return fail("FLAC PCM allocation or I2S configuration failed");
    oggBits.store(m_flacBitsPerSample);
    m_oggFlac->readingHeaders = false;
    oggSampleRate.store(m_flacSampleRate);
    oggMaxBlockFrames.store(m_flacMaxBlockSize);
    oggChains.store(m_oggFlac->chains);
    FLACDecoderReset();
    m_codec = CODEC_OGG_FLAC;
    m_controlCounter = 100;
    eofHeader = true;
    m_f_playing = true;
    m_PlayingStartTime = millis();
    if (audio_info) audio_info("format is flac");
    return consumed;
}

int Audio::sendOggFlacBytes(uint8_t* data, size_t len) {
    // feed() may enter a new logical stream while the public codec remains
    // OGG_FLAC. Its mapping/metadata packets must never reach FLACDecode.
    if (m_oggFlac && m_oggFlac->readingHeaders) return read_OGG_Header(data, len);
    auto fail = [this](const char* message) {
        // Decoder details use a temporary formatted message; retain only the
        // reader's static container error here, never a stack string.
        if (m_oggFlac && m_oggFlac->error) recordOggError(m_oggFlac->error);
        if (audio_error) audio_error(message);
        stopSong();
        return 0;
    };
    if (!m_oggFlac) return fail("Ogg-FLAC reader unavailable");
    if (!m_oggFlac->ready) {
        const size_t consumed = m_oggFlac->feed(data, len);
        if (m_oggFlac->error) return fail(m_oggFlac->error);
        return consumed; // One packet held in PSRAM, never a whole Ogg page.
    }
    if (!m_oggFlac->packetStarted) {
        // The decoder validates the sync word itself. Retain the minimum size
        // check because its header reader requires at least four input bytes.
        if (m_oggFlac->packetSize < 4) return fail("Truncated Ogg-FLAC packet");
        FLACDecoderReset();
        m_oggFlac->packetStarted = true;
    }
    const size_t remaining = m_oggFlac->packetSize - m_oggFlac->packetOffset;
    int left = remaining;
    const uint32_t decodeStart = micros();
    const int result = decodeFlacPcm(m_oggFlac->packet + m_oggFlac->packetOffset, &left);
    const uint32_t decodeUsThisCall = uint32_t(micros() - decodeStart);
    m_oggFlac->packetDecodeUs += decodeUsThisCall;
    oggTiming.stages[OGG_DECODE].add(decodeUsThisCall);
    if (result < 0 || left < 0 || size_t(left) > remaining) {
        // Retain numeric details after stop frees the packet/decoder buffers.
        const int error = result < 0 ? result : -100;
        oggLastDecodeError.store(error);
        oggErrorBytesLeft.store(left);
        oggErrorPacketSize.store(m_oggFlac->packetSize);
        oggErrorOffset.store(m_oggFlac->packetOffset);
        // Failure-only integrity snapshot: no checksum scan in normal playback.
        uint16_t crc = 0;
        uint32_t prefix1 = 0, prefix2 = 0;
        for (size_t i = 0; i < m_oggFlac->packetSize; ++i) {
            const uint8_t byte = m_oggFlac->packet[i];
            if (i < 4) prefix1 = (prefix1 << 8) | byte;
            else if (i < 8) prefix2 = (prefix2 << 8) | byte;
            crc ^= uint16_t(byte) << 8;
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x8005 : 0));
        }
        oggErrorPrefix1.store(prefix1); oggErrorPrefix2.store(prefix2); oggErrorCrc.store(crc);
        char message[128];
        snprintf(message, sizeof(message), "Ogg-FLAC decode error %d: packet %u, offset %u, left %d",
                 error, unsigned(m_oggFlac->packetSize), unsigned(m_oggFlac->packetOffset), left);
        if(error == ERR_FLAC_SYNC_CODE_NOT_FOUND && !m_oggFlac->packetOffset &&
           left >= 0 && size_t(left) == remaining) {
            // Ogg lacing already gives a complete packet boundary. A packet
            // without a FLAC sync word cannot be decoded; do not make a single
            // malformed/filler packet fatal to the whole live radio session.
            recordOggError("Discarded Ogg-FLAC packet with no frame sync");
            oggSyncPacketsDropped.fetch_add(1);
            const bool reconnect = ++m_oggFlac->consecutiveSyncErrors >= 8;
            m_validSamples=0; m_curSample=0;
            FLACDecoderReset();
            m_oggFlac->release();
            if(reconnect) {
                oggSyncReconnects.fetch_add(1);
                // Let Player apply the shared retry budget and backoff instead
                // of creating an independent, potentially unlimited reconnect loop.
                return fail("Repeated Ogg-FLAC sync loss; reconnect required");
            } else if(audio_info) audio_info("Dropped malformed Ogg-FLAC sync packet; continuing");
            return 0;
        }
        return fail(message);
    }
    m_oggFlac->consecutiveSyncErrors=0;
    const size_t decoded = remaining - left;
    m_oggFlac->packetOffset += decoded;
    m_validSamples = FLACGetOutputSamps() / getChannels();
    m_oggFlac->packetSamples += m_validSamples;
    if (m_validSamples && !m_oggFlac->playbackNotified) {
        m_oggFlac->playbackNotified = true;
        if (audio_info) audio_info("Ogg-FLAC playback started");
    }
    m_audioCurrentTime += float(m_validSamples) / getSampleRate();
    if (!decoded && !m_validSamples) return fail("Ogg-FLAC decoder made no progress");
    if (result != GIVE_NEXT_LOOP && m_validSamples) {
        // Ogg lacing already supplies the packet boundary. Do not stop a live
        // stream solely on the legacy decoder's residual byte count. Preserve
        // that count for diagnosis; never merge it into the next Ogg packet.
        if (left) {
            oggRemainderFrames.fetch_add(1);
            oggLastRemainder.store(left);
        }
        const uint32_t decodeUs = m_oggFlac->packetDecodeUs;
        oggTiming.flacPacketBytes += m_oggFlac->packetSize;
        oggTiming.flacPacketAudioUs += uint64_t(m_oggFlac->packetSamples) * 1000000 / getSampleRate();
        if (decodeUs > oggDecodeMaxUs.load()) oggDecodeMaxUs.store(decodeUs);
        const uint32_t duty = uint64_t(decodeUs) * getSampleRate() /
                              (uint64_t(m_oggFlac->packetSamples) * 1000);
        const uint32_t frames = oggFrames.load();
        oggDecodeDuty.store(frames ? (uint64_t(oggDecodeDuty.load()) * 7 + duty) / 8 : duty);
        oggFrames.store(frames + 1);
        if (!getBitRate() && m_oggFlac->packetSamples) {
            const uint32_t bitrate = uint64_t(m_oggFlac->packetSize) * 8 * getSampleRate() /
                                     m_oggFlac->packetSamples;
            setBitrate(bitrate);
            AUDIO_INFO("BitRate: %lu", bitrate);
        }
        measureLiveBitrate(m_oggFlac->packetSize, m_oggFlac->packetSamples);
        m_oggFlac->release();
    }
    OggStageScope outputTiming(m_validSamples > 0, OGG_OUTPUT);
    if(m_validSamples && !processExternalPcm()) return 0;
    const uint32_t outputSamples = m_validSamples;
    while (m_validSamples) playChunk(); // Existing EQ, balance, volume and visualizer tap.
    oggTiming.pcmAudioUs += uint64_t(outputSamples) * 1000000 / getSampleRate();
    return 0; // Packet data was already consumed from the input ring by feed().
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::sendOggOpusBytes(uint8_t* data, size_t len) {
    if(m_oggFlac && m_oggFlac->readingHeaders) return read_OGG_Header(data, len);
    const auto fail=[this](const char* message) {
        recordOggError(message);
        if(audio_error) audio_error(message);
        stopSong(); return 0;
    };
    if(!m_oggFlac) return fail("Opus packet reader unavailable");
    if(!m_oggFlac->ready) {
        const size_t consumed=m_oggFlac->feed(data,len);
        if(m_oggFlac->error) return fail(m_oggFlac->error);
        return consumed;
    }
    // Decode once; drain at most 2048 frames per call into the existing PCM
    // buffer. Both mono and stereo then use the existing batched I2S writer.
    if(!m_oggFlac->packetStarted) {
        const uint32_t started=micros();
        const int result=LEOpus::beginPacket(m_oggFlac->packet,m_oggFlac->packetSize);
        m_oggFlac->packetDecodeUs=uint32_t(micros()-started);
        oggTiming.stages[OGG_DECODE].add(m_oggFlac->packetDecodeUs);
        if(result<0) return fail("Opus audio packet decode failed");
        m_oggFlac->packetStarted=true;
    }
    const uint32_t started=micros();
    int frames=LEOpus::readPcm(m_outBuff,sizeof(m_outBuff)/sizeof(uint32_t));
    const uint32_t drainUs=uint32_t(micros()-started);
    m_oggFlac->packetDecodeUs+=drainUs;
    oggTiming.stages[OGG_DECODE].add(drainUs);
    if(frames<0) return fail("Opus PCM drain failed");
    // The final page granule position trims encoder padding at a chain's end.
    if((m_oggFlac->header[5]&4) && m_oggFlac->segment==m_oggFlac->segments) {
        uint64_t granule=0;
        for(unsigned i=0;i<8;++i) granule |= uint64_t(m_oggFlac->header[6+i])<<(i*8);
        if(granule!=UINT64_MAX) {
            granule=granule>LEOpus::preSkip()?granule-LEOpus::preSkip():0;
            const uint64_t remaining=granule>m_oggFlac->opusOutputFrames ?
                granule-m_oggFlac->opusOutputFrames : 0;
            if(uint64_t(frames)>remaining) frames=remaining;
        }
    }
    m_oggFlac->opusOutputFrames+=frames;
    m_validSamples=frames;
    m_oggFlac->packetSamples+=frames;
    m_audioCurrentTime+=float(frames)/getSampleRate();
    if(!LEOpus::pcmPending()) {
        const uint32_t samples=m_oggFlac->packetSamples;
        const uint32_t decodeUs=m_oggFlac->packetDecodeUs;
        if(samples) {
            oggTiming.flacPacketBytes+=m_oggFlac->packetSize;
            oggTiming.flacPacketAudioUs+=uint64_t(samples)*1000000/getSampleRate();
            if(decodeUs>oggDecodeMaxUs.load()) oggDecodeMaxUs.store(decodeUs);
            const uint32_t duty=uint64_t(decodeUs)*getSampleRate()/(uint64_t(samples)*1000);
            oggDecodeDuty.store(oggFrames.load() ? (oggDecodeDuty.load()*7+duty)/8 : duty);
            oggFrames.fetch_add(1);
            if(!getBitRate()) {
                setBitrate(uint64_t(m_oggFlac->packetSize)*8*getSampleRate()/samples);
                AUDIO_INFO("BitRate: %lu", getBitRate());
            }
        }
        measureLiveBitrate(m_oggFlac->packetSize, LEOpus::packetFrames());
        m_oggFlac->release();
    }
    OggStageScope outputTiming(frames>0,OGG_OUTPUT);
    if(audio_process_extern && frames) {
        bool continueI2S=false;
        audio_process_extern(m_outBuff,m_validSamples,&continueI2S);
        if(!continueI2S) { m_validSamples=0; return 0; }
    }
    while(m_validSamples) playChunk();
    oggTiming.pcmAudioUs+=uint64_t(frames)*1000000/getSampleRate();
    return 0;
}
//---------------------------------------------------------------------------------------------------------------------
size_t Audio::process_m3u8_ID3_Header(uint8_t* packet){
    uint8_t         ID3version;
    size_t          id3Size;
    bool            m_f_unsync = false, m_f_exthdr = false;
    static uint64_t last_timestamp;  // remember the last timestamp
    static uint32_t lastSampleRate;
    uint64_t        current_timestamp = 0;
    uint32_t        newSampleRate = 0;
    (void)m_f_unsync; (void)last_timestamp; (void)lastSampleRate; (void)current_timestamp; (void)newSampleRate;
    if(specialIndexOf(packet, "ID3", 4) != 0) { // ID3 not found
        if(m_f_Log) (void)0;
        return 0; // error, no ID3 signature found
    }
    ID3version = *(packet + 3);
    switch(ID3version){
            case 2:
                m_f_unsync = (*(packet + 5) & 0x80);
                m_f_exthdr = false;
                break;
            case 3:
            case 4:
                m_f_unsync = (*(packet + 5) & 0x80); // bit7
                m_f_exthdr = (*(packet + 5) & 0x40); // bit6 extended header
                break;
    };
    id3Size = bigEndian(&packet[6], 4, 7); //  ID3v2 size  4 * %0xxxxxxx (shift left seven times!!)
    id3Size += 10;
    if(m_f_Log) (void)0;
    if(m_f_Log) (void)0;

    if(m_f_exthdr) {
        return 0;
    }
    if(m_f_Log) (void)0;

    if(specialIndexOf(&packet[10], "PRIV", 5) != 0) { // tag PRIV not found
        return 0;
    }
    // if tag PRIV exists assume content is "com.apple.streaming.transportStreamTimestamp"
    // a time stamp is expected in the header.

    current_timestamp = (double)bigEndian(&packet[69], 4) / 90000; // seconds

    return id3Size;
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::stopSong() {
    if(m_hls)m_hls->paused=false;
    stopOggReceiver(); // Join before releasing the ring, reader or socket state.
    if(m_oggReceiver.icy) {
        m_oggReceiver.icy->~OggIcyMetadata();heap_caps_free(m_oggReceiver.icy);
        m_oggReceiver.icy=nullptr;oggIcyBytes.store(0);
    }
    LEOpus::resetPacketDecoder();
    resetLiveBitrate();
    if (m_oggFlac) oggBufferNow.store(InBuff.bufferFilled());
    oggActive.store(false);
    if (m_oggFlac) {
        m_oggFlac->~OggFlacPacketReader();
        free(m_oggFlac);
        m_oggFlac = nullptr;
        FLACDecoder_FreeBuffers();
    }
#if DSP_MODEL==DSP_SSD1322
    vuTap.reset();
    Visualizer::reset();
#endif

    m_validSamples=0;m_curSample=0;
    if(!setBitsPerSample(16) && audio_error) audio_error("Failed to restore 16-bit I2S");
    uint32_t pos = 0;
    if(m_f_running) {
        m_f_running = false;
        if(getDatamode() == AUDIO_LOCALFILE){
            m_streamType = ST_NONE;
            pos = getFilePos() - inBufferFilled();
            audiofile.close();
            AUDIO_INFO("Closing audio file");
        }
    }
    if(audiofile){
        // added this before putting 'm_f_localfile = false' in stopSong(); shoulf never occur....
        audiofile.close();
        AUDIO_INFO("Closing audio file");
        (void)0;  // for debug
    }
    memset(m_outBuff, 0, sizeof(m_outBuff));     //Clear OutputBuffer
    i2s_zero_dma_buffer((i2s_port_t) m_i2s_num);
    return pos;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::playI2Sremains() { // returns true if all dma_buffs flushed
    if(!getSampleRate()) setSampleRate(96000);
    if(!getChannels()) setChannels(2);
    if(getBitsPerSample() > 8) memset(m_outBuff,   0, sizeof(m_outBuff));     //Clear OutputBuffer (signed)
    else                       memset(m_outBuff, 128, sizeof(m_outBuff));     //Clear OutputBuffer (unsigned, PCM 8u)

    if(m_i2sWide && m_outBuff24) memset(m_outBuff24,0,2048*2*sizeof(int32_t));
    m_validSamples = m_i2s_config.dma_buf_len;
    while(m_validSamples) {
        playChunk();
    }
    return;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::pauseResume() {
    bool retVal = false;
    if(getDatamode() == AUDIO_LOCALFILE || m_streamType == ST_WEBSTREAM) {
        m_f_running = !m_f_running;
        if(m_hls){m_hls->paused=!m_f_running;if(m_f_running)m_hls->activity=m_hls->requestStarted=m_hls->drainSince=millis();}
        retVal = true;
        if(!m_f_running) {
            stopOggReceiver(); // Keep ring/framing state for resume.
            memset(m_outBuff, 0, sizeof(m_outBuff));               //Clear OutputBuffer
            i2s_zero_dma_buffer((i2s_port_t) m_i2s_num);
        }
    }
    return retVal;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::playChunk() {
    if(m_i2sWide) return playChunk24();
    // If we've got data, try and pump it out..
    int16_t sample[2];
    if(getBitsPerSample() == 8) {
        if(getChannels() == 1) {
            while(m_validSamples) {
                uint8_t x =  m_outBuff[m_curSample] & 0x00FF;
                uint8_t y = (m_outBuff[m_curSample] & 0xFF00) >> 8;
                sample[LEFTCHANNEL]  = x;
                sample[RIGHTCHANNEL] = x;
                while(1) {
                    if(playSample(sample)) break;
                } // Can't send?
                sample[LEFTCHANNEL]  = y;
                sample[RIGHTCHANNEL] = y;
                while(1) {
                    if(playSample(sample)) break;
                } // Can't send?
                m_validSamples--;
                m_curSample++;
            }
        }
        if(getChannels() == 2) {
            while(m_validSamples) {
                uint8_t x =  m_outBuff[m_curSample] & 0x00FF;
                uint8_t y = (m_outBuff[m_curSample] & 0xFF00) >> 8;
                if(!m_f_forceMono) { // stereo mode
                    sample[LEFTCHANNEL]  = x;
                    sample[RIGHTCHANNEL] = y;
                }
                else { // force mono
                    uint8_t xy = (x + y) / 2;
                    sample[LEFTCHANNEL]  = xy;
                    sample[RIGHTCHANNEL] = xy;
                }
                while(1) {
                    if(playSample(sample)) break;
                } // Can't send?
                m_validSamples--;
                m_curSample++;
            }
        }
        m_curSample = 0;
        return true;
    }
    if(getBitsPerSample() == 16) {
        // AAC/SBR mono frames fit after expansion to packed stereo words.
        // Expand backwards so unread mono PCM is never overwritten. Larger
        // mono blocks retain the existing sample path without extra storage.
        const bool batchMono = getChannels() == 1 && m_curSample == 0 &&
            size_t(m_validSamples) * sizeof(uint32_t) <= sizeof(m_outBuff);
        if(batchMono) {
            for(size_t frame = m_validSamples; frame > 0; --frame) {
                const int16_t mono = m_outBuff[frame - 1];
                m_outBuff[(frame - 1) * 2] = mono;
                m_outBuff[(frame - 1) * 2 + 1] = mono;
            }
        }
        if(getChannels() == 1 && !batchMono) {
            while(m_validSamples) {
                sample[LEFTCHANNEL]  = m_outBuff[m_curSample];
                sample[RIGHTCHANNEL] = m_outBuff[m_curSample];
                if(!playSample(sample)) {
                    return false;
                } // Can't send
                m_validSamples--;
                m_curSample++;
            }
        }
        if(getChannels() == 2 || batchMono) {
            m_curSample = 0;
            // Transform stereo PCM in place into exactly the packed words
            // previously passed to i2s_write one sample at a time. Reuse the
            // existing decoder output buffer; never allocate a staging buffer.
            const size_t bytes = size_t(m_validSamples) * sizeof(uint32_t);
            if (bytes > sizeof(m_outBuff)) {
                AUDIO_ERROR("I2S PCM block exceeds output buffer");
                m_validSamples = 0;
                stopSong();
                return false;
            }
            while(m_curSample < m_validSamples) {
                if(!m_f_forceMono) { // stereo mode
                    sample[LEFTCHANNEL]  = m_outBuff[m_curSample * 2];
                    sample[RIGHTCHANNEL] = m_outBuff[m_curSample * 2 + 1];
                }
                else { // mono mode, #100
                    int16_t xy = (m_outBuff[m_curSample * 2] + m_outBuff[m_curSample * 2 + 1]) / 2;
                    sample[LEFTCHANNEL] = xy;
                    sample[RIGHTCHANNEL] = xy;
                }
                const uint32_t packed = prepareSample(sample);
                meterSample(sample); // Post-EQ/balance, before master volume.
                memcpy(reinterpret_cast<uint8_t*>(m_outBuff) + size_t(m_curSample) * sizeof(packed),
                       &packed, sizeof(packed));
                m_curSample++;
            }
            // A short write resumes at its byte offset, without running EQ or
            // metering twice. The surrounding decode loops retain this block
            // until it is fully submitted. Driver timeout/DMA sizes unchanged.
            size_t offset = 0;
            while (offset < bytes) {
                const size_t requested = bytes - offset;
                m_i2s_bytesWritten = 0;
                const esp_err_t err = i2s_write((i2s_port_t)m_i2s_num,
                    reinterpret_cast<const uint8_t*>(m_outBuff) + offset,
                    requested, &m_i2s_bytesWritten, 100);
                if (err != ESP_OK || m_i2s_bytesWritten != requested) {
                    if (m_oggFlac) oggTiming.i2sFailures.fetch_add(1);
                    if (m_codec==CODEC_AAC || m_codec==CODEC_M4A) aacShortWrites.fetch_add(1);
                }
                offset += m_i2s_bytesWritten;
                if ((err != ESP_OK && err != ESP_ERR_TIMEOUT) || !m_i2s_bytesWritten) {
                    // Avoid silently discarding PCM or spinning forever on a
                    // failed driver. Partial progress on timeout is retried.
                    AUDIO_ERROR("I2S batched output failed or made no progress");
                    m_validSamples = 0;
                    m_curSample = 0;
                    stopSong();
                    return false;
                }
            }
            m_validSamples = 0;
        }
        m_curSample = 0;
        return true;
    }
    m_validSamples = 0;
    stopSong();
    return false;
}

/*
 * Shamelessly borrowed from @schreibfaul1 https://github.com/schreibfaul1/ESP32-audioI2S/blob/1296374fc513a6d6bfaa3b1ca08f6ba938b18d99/src/Audio.cpp#L5030
 */
void Audio::_computeVUlevel(int16_t sample[2]) {
  if(!config.store.vumeter) return;
  static uint8_t sampleArray[2][4][8] = {0};
  static uint8_t cnt0 = 0, cnt1 = 0, cnt2 = 0, cnt3 = 0, cnt4 = 0;
  static bool    f_vu = false;

  auto avg = [&](uint8_t* sampArr) { // lambda, inner function, compute the average of 8 samples
    uint16_t av = 0;
    for(int i = 0; i < 8; i++) { av += sampArr[i]; }
    return av >> 3;
  };

  auto largest = [&](uint8_t* sampArr) { // lambda, inner function, compute the largest of 8 samples
    uint16_t maxValue = 0;
    for(int i = 0; i < 8; i++) {
      if(maxValue < sampArr[i]) maxValue = sampArr[i];
    }
    return maxValue;
  };

  if(cnt0 == 64) {
    cnt0 = 0;
    cnt1++;
  }
  if(cnt1 == 8) {
    cnt1 = 0;
    cnt2++;
  }
  if(cnt2 == 8) {
    cnt2 = 0;
    cnt3++;
  }
  if(cnt3 == 8) {
    cnt3 = 0;
    cnt4++;
    f_vu = true;
  }
  if(cnt4 == 8) { cnt4 = 0; }

  if(!cnt0) { // store every 64th sample in the array[0]
    sampleArray[LEFTCHANNEL][0][cnt1] = abs(sample[LEFTCHANNEL] >> 7);
    sampleArray[RIGHTCHANNEL][0][cnt1] = abs(sample[RIGHTCHANNEL] >> 7);
  }
  if(!cnt1) { // store argest from 64 * 8 samples in the array[1]
    sampleArray[LEFTCHANNEL][1][cnt2] = largest(sampleArray[LEFTCHANNEL][0]);
    sampleArray[RIGHTCHANNEL][1][cnt2] = largest(sampleArray[RIGHTCHANNEL][0]);
  }
  if(!cnt2) { // store avg from 64 * 8 * 8 samples in the array[2]
    sampleArray[LEFTCHANNEL][2][cnt3] = largest(sampleArray[LEFTCHANNEL][1]);
    sampleArray[RIGHTCHANNEL][2][cnt3] = largest(sampleArray[RIGHTCHANNEL][1]);
  }
  if(!cnt3) { // store avg from 64 * 8 * 8 * 8 samples in the array[3]
    sampleArray[LEFTCHANNEL][3][cnt4] = avg(sampleArray[LEFTCHANNEL][2]);
    sampleArray[RIGHTCHANNEL][3][cnt4] = avg(sampleArray[RIGHTCHANNEL][2]);
  }
  if(f_vu) {
    f_vu = false;
    vuLeft = avg(sampleArray[LEFTCHANNEL][3]);
    if(vuLeft>config.vuThreshold)  config.vuThreshold = vuLeft;
    vuRight = avg(sampleArray[RIGHTCHANNEL][3]);
    if(vuRight>config.vuThreshold) config.vuThreshold = vuRight;
  }
  cnt1++;
}

uint16_t Audio::get_VUlevel(uint16_t dimension){
  if(!config.store.vumeter || config.vuThreshold==0) return 0;
  uint8_t L = map(vuLeft, config.vuThreshold, 0, 0, dimension);
  uint8_t R = map(vuRight, config.vuThreshold, 0, 0, dimension);
  return (L << 8) | R;
}
//---------------------------------------------------------------------------------------------------------------------

// Included by Audio.cpp; network ownership remains with the audio task.
#pragma GCC push_options
#pragma GCC optimize ("Os")
void Audio::releaseHls() {
    if(!m_hls)return;
    heap_caps_free(m_hls->segment);m_hls->~State();heap_caps_free(m_hls);m_hls=nullptr;
    hlsActive.store(false);hlsPsramBytes.store(0);
}
void Audio::failHls(const char* message,bool unsupported) {
    hlsLastError.store(message);hlsActive.store(false);
    if(unsupported && audio_unsupported)audio_unsupported(message);
    else AUDIO_ERROR("%s",message);
    stopSong();
}
bool Audio::ensureHls() {
    if(m_hls)return true;
    if(!psramFound()){failHls("HLS requires PSRAM");return false;}
    void* memory=heap_caps_malloc(sizeof(Hls::State),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!memory){failHls("HLS PSRAM state allocation failed");return false;}
    m_hls=new(memory) Hls::State;
    m_hls->segment=static_cast<uint8_t*>(heap_caps_malloc(Hls::SEGMENT,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!m_hls->segment){releaseHls();failHls("HLS PSRAM segment allocation failed");return false;}
    auto& h=*m_hls;
    if(!Hls::absolute(Hls::view(m_lastHost))||!Hls::copy(h.url,Hls::URL,Hls::view(m_lastHost))||!Hls::copy(h.media,Hls::URL,Hls::view(m_lastHost))){failHls("Invalid HLS playlist URL");return false;}
    h.activity=h.requestStarted=h.lastSegment=millis();
    // The initial connecttohost() request already owns this peer. Preserve its
    // completed keep-alive connection for same-origin playlist/segment GETs.
    const Hls::View initial=Hls::view(h.url);size_t start=Hls::begins(initial,"https://")?8:7;
    size_t end=Hls::find(initial,'/',start),query=Hls::find(initial,'?',start);if(query<end)end=query;
    Hls::View authority=initial.sub(start,end-start);size_t colon=Hls::find(authority,':');
    uint64_t port=m_f_ssl?443:80;
    if(colon<authority.n&&!Hls::number(authority.sub(colon+1),port))port=0;
    if(port&&port<=65535&&Hls::copy(h.peer,sizeof(h.peer),authority.sub(0,colon))){h.peerPort=uint16_t(port);h.peerTls=m_f_ssl;}
    m_playlistFormat=FORMAT_M3U8;
    if(getDatamode()==AUDIO_PLAYLISTINIT){
        h.phase=Hls::Phase::Playlist;h.body.reset(m_f_chunked,m_contentlength!=0,m_contentlength);
    }
    hlsSegments.store(0);hlsRetries.store(0);hlsRefreshes.store(0);hlsSkipped.store(0);hlsLastError.store(nullptr);
    hlsPsramBytes.store(sizeof(Hls::State)+Hls::SEGMENT);hlsActive.store(true);
    return true;
}
void Audio::playHlsAudio() {
    if(m_codec!=CODEC_AAC||!AACDecoder_IsInit())return;
    const size_t bytes=min(InBuff.bufferFilled(),size_t(InBuff.getMaxBlockSize()));
    if(!bytes)return;
    const int decoded=sendBytes(InBuff.getReadPtr(),bytes);
    if(decoded>0)InBuff.bytesWasRead(min(size_t(decoded),bytes));
    else if(decoded<0){const size_t discard=min(bytes,size_t(200));InBuff.bytesWasRead(discard);m_bytesNotDecoded+=discard;}
}
bool Audio::requestHls(const char* uri,bool playlist) {
    auto& h=*m_hls;
    h.playlistRequest=playlist;
    if(playlist)h.initRequest=false;
    if(!Hls::copy(h.url,Hls::URL,Hls::view(uri)))return false;
    Hls::View url=Hls::view(h.url);h.tls=Hls::begins(url,"https://");
    if(!Hls::absolute(url))return false;
    size_t authority=h.tls?8:7,end=Hls::find(url,'/',authority),query=Hls::find(url,'?',authority);if(query<end)end=query;
    Hls::View auth=url.sub(authority,end-authority);
    if(!auth.n||Hls::find(auth,'@')!=auth.n||auth[0]=='[')return false;
    size_t colon=Hls::find(auth,':');h.port=h.tls?443:80;
    if(colon<auth.n){uint64_t port=0;if(!Hls::number(auth.sub(colon+1),port)||!port||port>65535)return false;h.port=uint16_t(port);}
    if(!Hls::copy(h.host,sizeof(h.host),auth.sub(0,colon)))return false;
    for(size_t i=0;i<url.n;++i)if(uint8_t(url[i])<=32||uint8_t(url[i])>=127)return false;
    const bool reuse=_client&&_client->connected()&&h.peerTls==h.tls&&h.peerPort==h.port&&!strcmp(h.peer,h.host);
    if(!reuse){
        client.stop();clientsecure.stop();m_f_ssl=h.tls;
        _client=h.tls?static_cast<WiFiClient*>(&clientsecure):static_cast<WiFiClient*>(&client);
        if(!connectClient(h.host,h.port)||!m_f_running)return false;
        Hls::copy(h.peer,sizeof(h.peer),Hls::view(h.host));h.peerPort=h.port;h.peerTls=h.tls;
    }
    const Hls::View path=url.sub(end);const char* slash=path.n&&path[0]=='/'?"":"/";
    const int n=snprintf(h.request,sizeof(h.request),
        "GET %s%.*s HTTP/1.1\r\nHost: %.*s\r\nAccept: */*\r\nAccept-Encoding: identity\r\nUser-Agent: yoRadio-LE\r\nConnection: keep-alive\r\n\r\n",
        slash,int(path.n),path.p,int(auth.n),auth.p);
    if(n<0||size_t(n)>=sizeof(h.request))return false;
    h.playlistRequest=playlist;h.phase=Hls::Phase::Header;h.used=h.feed=h.line=h.headerBytes=0;
    h.status=0;h.location[0]=0;h.headerStarted=h.lengthKnown=h.chunked=false;h.contentLength=0;
    h.activity=h.requestStarted=millis();h.feedStarted=false;
    if(_client->write(reinterpret_cast<const uint8_t*>(h.request),size_t(n))!=size_t(n))return false;
    setDatamode(HTTP_RESPONSE_HEADER);return true;
}
bool Audio::requestHlsSegment() {
    auto& h=*m_hls;
    const auto& item=h.plan.items[0];
    h.initRequest=item.map[0] && strcmp(item.map,h.loadedMap);
    return requestHls(h.initRequest ? item.map : item.url,false);
}
void Audio::retryHls(const char* reason) {
    auto& h=*m_hls;
    _client->stop();h.peer[0]=0;
    if(++h.attempts>3){
        if(!h.playlistRequest&&!h.plan.end&&h.plan.count){
            // A stale live segment must not prevent following the sliding window.
            h.plan.complete(h.plan.items[0]);h.plan.count=0;hlsSkipped.fetch_add(1);
            h.attempts=h.redirects=0;h.retryRequest=false;h.forceDiscontinuity=true;
            h.phase=Hls::Phase::Wait;h.waitUntil=millis()+500;return;
        }
        failHls(reason);return;
    }
    hlsRetries.fetch_add(1);h.retryRequest=true;h.phase=Hls::Phase::Wait;
    h.waitUntil=millis()+(500u<<(h.attempts-1));
}
void Audio::readHlsHeader() {
    auto& h=*m_hls;size_t budget=2048;
    while(budget--&&_client->available()){
        int c=_client->read();if(c<0)break;h.activity=millis();
        if(++h.headerBytes>16384){failHls("HLS HTTP headers exceed limit");return;}
        if(c=='\r')continue;
        if(c!='\n'){
            if(c==0||h.line+1>=sizeof(h.header)){failHls("HLS HTTP header line exceeds limit");return;}
            h.header[h.line++]=char(c);continue;
        }
        h.header[h.line]=0;Hls::View line=Hls::view(h.header);
        if(!h.headerStarted){
            if(!Hls::begins(line,"HTTP/")||line.n<12){retryHls("Invalid HLS HTTP response");return;}
            uint64_t code=0;if(!Hls::number(line.sub(9,3),code)){retryHls("Invalid HLS HTTP status");return;}
            h.status=uint16_t(code);h.headerStarted=true;
        }else if(!line.n){
            if(h.status>=300&&h.status<400&&h.location[0]){
                if(++h.redirects>5||!Hls::resolve(Hls::view(h.url),Hls::view(h.location),h.scratch,Hls::URL)){failHls("Invalid or repeated HLS redirect");return;}
                if(h.playlistRequest)Hls::copy(h.media,Hls::URL,Hls::view(h.scratch));
                _client->stop();h.peer[0]=0;
                if(!requestHls(h.scratch,h.playlistRequest))retryHls("HLS redirect connection failed");return;
            }
            if(h.status!=200){retryHls("HLS HTTP request failed after retries");return;}
            const size_t cap=h.playlistRequest?Hls::PLAYLIST:Hls::SEGMENT;
            if(h.lengthKnown&&h.contentLength>cap){failHls("HLS response exceeds PSRAM buffer limit");return;}
            h.body.reset(h.chunked,h.lengthKnown,h.contentLength);h.used=0;
            h.phase=h.playlistRequest?Hls::Phase::Playlist:Hls::Phase::Download;
            setDatamode(h.playlistRequest?AUDIO_PLAYLISTINIT:AUDIO_DATA);return;
        }else{
            size_t colon=Hls::find(line,':');Hls::View key=line.sub(0,colon),value=Hls::trim(line.sub(colon+1));
            if(Hls::equal(key,Hls::view("content-length"),true)){
                uint64_t n=0;if(!Hls::number(value,n)||(h.lengthKnown&&n!=h.contentLength)){failHls("Invalid HLS Content-Length");return;}h.contentLength=n;h.lengthKnown=true;
            }else if(Hls::equal(key,Hls::view("transfer-encoding"),true)){
                if(!Hls::equal(value,Hls::view("chunked"),true)){failHls("Unsupported HLS transfer encoding");return;}h.chunked=true;
            }else if(Hls::equal(key,Hls::view("content-encoding"),true)){
                if(!Hls::equal(value,Hls::view("identity"),true)){failHls("Compressed HLS HTTP response unsupported");return;}
            }else if(Hls::equal(key,Hls::view("location"),true)){
                if(!Hls::copy(h.location,Hls::URL,value)){failHls("HLS redirect URL too long");return;}
            }
        }
        h.line=0;
    }
    if(!_client->connected()&&!_client->available())retryHls("HLS connection closed before HTTP headers");
}
void Audio::readHlsBody() {
    auto& h=*m_hls;size_t budget=4096;
    const size_t cap=h.playlistRequest?Hls::PLAYLIST:Hls::SEGMENT;
    uint8_t* output=h.playlistRequest?reinterpret_cast<uint8_t*>(h.playlist):h.segment;
    while(budget&&!h.body.done&&_client->available()){
        size_t payload=h.body.payloadLimit(min(budget,size_t(_client->available())));
        if(payload){
            if(h.used==cap){failHls("HLS body exceeds PSRAM buffer limit");return;}
            payload=min(payload,cap-h.used);
            const int n=_client->read(output+h.used,payload);if(n<=0)break;
            h.used+=size_t(n);budget-=size_t(n);h.body.advance(size_t(n));h.activity=millis();
        }else{
            const int c=_client->read();if(c<0)break;--budget;h.activity=millis();
            if(h.body.consume(uint8_t(c))<0){retryHls("Malformed HLS chunk framing");return;}
        }
    }
    if(!h.body.done&&!_client->connected()&&!_client->available()){
        if(!h.body.closed()){retryHls("Incomplete HLS response");return;}
    }
    if(!h.body.done)return;
    if(h.playlistRequest){
        h.attempts=h.redirects=0;
        h.playlist[h.used]=0;hlsRefreshes.fetch_add(1);
        if(memchr(h.playlist,0,h.used)){failHls("Invalid binary HLS playlist");return;}
        const auto result=h.plan.parse({h.playlist,h.used},Hls::view(h.url));
        if(result==Hls::Parse::Master){
            if(++h.nesting>6){failHls("HLS master playlist nesting exceeds limit");return;}
            Hls::copy(h.media,Hls::URL,Hls::view(h.plan.selected));
            if(!requestHls(h.plan.selected,true))retryHls("HLS variant connection failed");return;
        }
        h.nesting=0;
        if(result==Hls::Parse::Unsupported){failHls("Unsupported HLS playlist (encryption, byte ranges or codec)",true);return;}
        if(result==Hls::Parse::TooLong){failHls("HLS segment URL exceeds limit");return;}
        if(result!=Hls::Parse::Media){failHls("Invalid HLS media playlist");return;}
        Hls::copy(h.media,Hls::URL,Hls::view(h.url));
        if(h.plan.count){if(!requestHlsSegment())retryHls("HLS segment connection failed");}
        else if(h.plan.end){h.phase=Hls::Phase::Drain;h.drainSince=millis();}
        else{
            if(uint32_t(millis()-h.lastSegment)>min(uint32_t(300000),max(uint32_t(45000),h.plan.targetMs*4))){failHls("HLS live playlist stopped advancing");return;}
            h.phase=Hls::Phase::Wait;h.retryRequest=false;h.waitUntil=millis()+max(uint32_t(500),h.plan.targetMs/2);
        }
        return;
    }
    if(h.initRequest){
        if(!h.mp4Config.init({h.segment,h.used})){
            failHls("Unsupported fMP4 initialization segment; expected AAC-LC mono or stereo",true);return;
        }
        Hls::copy(h.loadedMap,Hls::URL,Hls::view(h.plan.items[0].map));
        h.initRequest=false;h.forceDiscontinuity=true;h.attempts=h.redirects=0;
        if(!requestHlsSegment())retryHls("HLS fMP4 segment connection failed");
        return;
    }
    h.mp4Mode=h.plan.items[0].map[0]!=0;
    if(h.mp4Mode){
        if(!h.fragment.parse({h.segment,h.used},h.mp4Config)){
            retryHls("Invalid or unsupported fMP4 audio fragment");return;
        }
        h.tsMode=false;h.feed=0;h.attempts=h.redirects=0;
        h.feedStarted=false;h.drainSince=millis();h.phase=Hls::Phase::Feed;
        setDatamode(AUDIO_DATA);return;
    }
    // Skip complete leading ID3 tags (including optional footer) before sniffing
    // the audio container. A short/incomplete response is never fed to AAC.
    h.feed=0;
    while(h.used-h.feed>=10&&!memcmp(h.segment+h.feed,"ID3",3)){
        const uint8_t* p=h.segment+h.feed;if((p[6]|p[7]|p[8]|p[9])&128){failHls("Malformed HLS ID3 size");return;}
        size_t skip=10+((size_t(p[6])<<21)|(size_t(p[7])<<14)|(size_t(p[8])<<7)|p[9])+((p[5]&16)?10:0);
        if(skip>h.used-h.feed){retryHls("Incomplete HLS ID3 tag");return;}h.feed+=skip;
    }
    if(h.used-h.feed>=188&&h.segment[h.feed]==0x47){
        if((h.used-h.feed)%188){retryHls("Incomplete HLS transport segment");return;}h.tsMode=true;
    }
    else if(h.used-h.feed>=7&&h.segment[h.feed]==255&&(h.segment[h.feed+1]&0xf6)==0xf0)h.tsMode=false;
    else{failHls("Unsupported HLS segment; expected AAC/ADTS or AAC MPEG-TS",true);return;}
    h.attempts=h.redirects=0;h.feedStarted=false;h.drainSince=millis();h.phase=Hls::Phase::Feed;setDatamode(AUDIO_DATA);
}
void Audio::feedHlsSegment() {
    auto& h=*m_hls;if(!h.plan.count){failHls("HLS segment queue lost");return;}
    if(!h.feedStarted){
        if((h.plan.items[0].discontinuity||h.forceDiscontinuity)&&AACDecoder_IsInit()){
            if(InBuff.bufferFilled()>32){
                const size_t before=InBuff.bufferFilled();playHlsAudio();if(InBuff.bufferFilled()<before)h.drainSince=millis();
                else if(uint32_t(millis()-h.drainSince)>1500)InBuff.resetBuffer();return;
            }
            InBuff.resetBuffer();AACFlushCodec();h.ts.reset();h.forceDiscontinuity=false;
        }
        m_codec=CODEC_AAC;
        if(!AACDecoder_IsInit()&&!initializeDecoder())return;
        InBuff.changeMaxBlockSize(InBuff.havePSRAM() ? 8191 : m_frameSizeAAC);
        if(h.plan.items[0].title[0]&&strcmp(h.title,h.plan.items[0].title)){
            Hls::copy(h.title,sizeof(h.title),Hls::view(h.plan.items[0].title));if(audio_showstreamtitle)audio_showstreamtitle(h.title);
        }
        // Remuxed segments can restart continuity counters. Retain PSI/PES
        // data while avoiding treating their first packet as a duplicate.
        h.ts.lastCC=h.ts.pat.lastCC=h.ts.pmt.lastCC=-1;
        h.feedStarted=true;
    }
    size_t budget=4096;
    if(h.mp4Mode){
        // Feed complete access units through the existing ADTS AAC path.
        auto append=[this](const uint8_t* bytes,size_t count){
            while(count){
                const size_t n=min(count,InBuff.writeSpace());
                memcpy(InBuff.getWritePtr(),bytes,n);
                InBuff.bytesWritten(n);
                bytes+=n;count-=n;
            }
        };
        while(h.fragment.cursor<h.fragment.count && budget){
            const auto& sample=h.fragment.samples[h.fragment.cursor];
            if(InBuff.freeSpace()<sample.size+7)return;
            uint8_t adts[7];
            h.mp4Config.adts(adts,sample.size);
            append(adts,sizeof(adts));append(h.segment+sample.offset,sample.size);
            ++h.fragment.cursor;
            budget-=min(budget,size_t(sample.size+7));
        }
        if(h.fragment.cursor!=h.fragment.count)return;
        h.feed=h.used;
    }
    while(h.feed<h.used&&budget&&InBuff.freeSpace()>=188){
        if(h.tsMode){
            if(h.used-h.feed<188){retryHls("Incomplete HLS transport packet");return;}
            size_t offset=0,count=0;const int result=h.ts.packet(h.segment+h.feed,offset,count);
            if(result<0){failHls("Malformed or encrypted HLS transport packet");return;}
            if(h.ts.unsupported){failHls("HLS transport requires AAC/ADTS; LATM and other codecs are unsupported",true);return;}
            size_t first=min(count,InBuff.writeSpace());if(first){memcpy(InBuff.getWritePtr(),h.segment+h.feed+offset,first);InBuff.bytesWritten(first);}
            if(count>first){memcpy(InBuff.getWritePtr(),h.segment+h.feed+offset+first,count-first);InBuff.bytesWritten(count-first);}
            h.feed+=188;budget=budget>188?budget-188:0;
        }else{
            const size_t n=min(min(h.used-h.feed,InBuff.writeSpace()),budget);if(!n)break;
            memcpy(InBuff.getWritePtr(),h.segment+h.feed,n);InBuff.bytesWritten(n);h.feed+=n;budget-=n;
        }
    }
    if(h.feed!=h.used)return;
    if(h.tsMode&&h.ts.aacPid<0){failHls("No AAC program found in HLS transport segment");return;}
    h.plan.complete(h.plan.items[0]);h.plan.pop();hlsSegments.fetch_add(1);h.lastSegment=millis();
    if(h.plan.count){if(!requestHlsSegment())retryHls("HLS next segment connection failed");}
    else if(h.plan.end&&!h.plan.more){h.phase=Hls::Phase::Drain;h.drainSince=millis();}
    else{h.phase=Hls::Phase::Wait;h.retryRequest=false;h.waitUntil=millis();}
}
void Audio::processHls() {
    if(!ensureHls())return;
    const size_t before=InBuff.bufferFilled();playHlsAudio();if(!m_f_running)return;
    auto& h=*m_hls;const uint32_t now=millis();
    if(InBuff.bufferFilled()<before)h.drainSince=now;
    if(h.phase==Hls::Phase::Header||h.phase==Hls::Phase::Playlist||h.phase==Hls::Phase::Download){
        if(uint32_t(now-h.activity)>12000||uint32_t(now-h.requestStarted)>45000){retryHls("HLS HTTP timeout after retries");return;}
    }
    switch(h.phase){
        case Hls::Phase::Header:readHlsHeader();break;
        case Hls::Phase::Playlist:case Hls::Phase::Download:readHlsBody();break;
        case Hls::Phase::Feed:feedHlsSegment();break;
        case Hls::Phase::Wait:
            if(int32_t(now-h.waitUntil)>=0){
                const bool retry=h.retryRequest;h.retryRequest=false;
                if(!requestHls(retry?h.url:h.media,retry?h.playlistRequest:true))retryHls("HLS request connection failed");
            }break;
        case Hls::Phase::Drain:
            if(!InBuff.bufferFilled()||uint32_t(now-h.drainSince)>2000){stopSong();hlsActive.store(false);if(audio_eof_stream)audio_eof_stream(m_lastHost);}break;
    }
    vTaskDelay(1);
}


#pragma GCC pop_options

void Audio::loop() {
    m_graphicEq.update(m_sampleRate);
    if(!m_f_running) {if(!m_hls || !m_hls->paused)releaseHls();vuLeft=vuRight=0;vTaskDelay(2);return;}
    if(m_hls || m_playlistFormat==FORMAT_M3U8 || m_expectedPlsFmt==FORMAT_M3U8) {processHls();return;}
    switch(getDatamode()) {
        case AUDIO_LOCALFILE:processLocalFile();break;
        case HTTP_RESPONSE_HEADER:parseHttpResponseHeader();break;
        case AUDIO_PLAYLISTINIT:readPlayListData();break;
        case AUDIO_PLAYLISTDATA:
            if(m_playlistFormat==FORMAT_M3U)connecttohost(parsePlaylist_M3U());
            if(m_playlistFormat==FORMAT_PLS)connecttohost(parsePlaylist_PLS());
            if(m_playlistFormat==FORMAT_ASX)connecttohost(parsePlaylist_ASX());
            break;
        case AUDIO_DATA:
            if(m_streamType==ST_WEBSTREAM)processWebStream();
            if(m_streamType==ST_WEBFILE)processWebFile();break;
    }
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::readPlayListData() {

    if(getDatamode() != AUDIO_PLAYLISTINIT) return false;
    if(_client->available() == 0) return false;

    uint32_t chunksize = 0; uint8_t readedBytes = 0;
    if(m_f_chunked) chunksize = chunkedDataTransfer(&readedBytes);

    // reads the content of the playlist and stores it in the vector m_contentlength
    // m_contentlength is a table of pointers to the lines
    char pl[512]; // playlistLine
    uint32_t ctl  = 0;
    int lines = 0;
    // delete all memory in m_playlistContent
    if(!psramFound()){(void)0;}
    vector_clear_and_shrink(m_playlistContent);
    while(true){  // outer while

        uint32_t ctime = millis();
        uint32_t timeout = 2000; // ms

        while(true) { // inner while
            uint16_t pos = 0;
            while(_client->available()){ // super inner while :-))
                pl[pos] = _client->read();
                ctl++;
                if(pl[pos] == '\n') {pl[pos] = '\0'; pos++; break;}
            //    if(pl[pos] == '&' ) {pl[pos] = '\0'; pos++; break;}
                if(pl[pos] == '\r') {pl[pos] = '\0'; pos++; continue;;}
                pos++;
                if(pos == 511){ pos--; continue;}
                if(pos == 510) {pl[pos] = '\0';}
                if(ctl == chunksize) {pl[pos] = '\0'; break;}
                if(ctl == m_contentlength) {pl[pos] = '\0'; break;}
            }
            if(ctl == chunksize) break;
            if(ctl == m_contentlength) break;
            if(pos) {pl[pos] = '\0'; break;}

            if(ctime + timeout < millis()) {
                for(int i = 0; i<m_playlistContent.size(); i++) (void)0;
                goto exit;}
        } // inner while

        if(startsWith(pl, "<!DOCTYPE")) {AUDIO_INFO("url is a webpage!"); goto exit;}
        if(startsWith(pl, "<html"))     {AUDIO_INFO("url is a webpage!"); goto exit;}
        if(pl[0]) {
            char* line = strdup(pl);
            if(!line) {
                AUDIO_ERROR("Not enough memory for playlist line");
                goto exit;
            }
            m_playlistContent.push_back(line);
        }
        if(m_playlistContent.size() == 100){
            if(m_f_Log) (void)0;
            break;
        }
        // termination conditions
        // 1. The http response header returns a value for contentLength -> read chars until contentLength is reached
        // 2. no contentLength, but Transfer-Encoding:chunked -> compute chunksize and read until chunksize is reached
        // 3. no chunksize and no contentlengt, but Connection: close -> read all available chars
        if(ctl == m_contentlength){while(_client->available()) _client->read(); break;} // read '\n\n' if exists
        if(ctl == chunksize)      {while(_client->available()) _client->read(); break;}
        if(!_client->connected() && _client->available() == 0) break;

    } // outer while
    lines = m_playlistContent.size();
    for (int i = 0; i < lines ; i++) { // print all string in first vector of 'arr'
        if(m_f_Log) (void)0;
    }
    setDatamode(AUDIO_PLAYLISTDATA);
    return true;

    exit:
        vector_clear_and_shrink(m_playlistContent);
        m_f_running = false;
        setDatamode(AUDIO_NONE);
    return false;
}
//----------------------------------------------------------------------------------------------------------------------
const char* Audio::parsePlaylist_M3U(){
    uint8_t lines = m_playlistContent.size();
    int pos = 0;
    char* host = nullptr;

    for(int i= 0; i < lines; i++){
        if(indexOf(m_playlistContent[i], "#EXTINF:") >= 0) {            // Info?
            pos = indexOf(m_playlistContent[i], ",");                   // Comma in this line?
            if(pos > 0) {
                // Show artist and title if present in metadata
                AUDIO_INFO(m_playlistContent[i] + pos + 1);
            }
            continue;
        }
        if(startsWith(m_playlistContent[i], "#")) {                     // Commentline?
            continue;
        }

        pos = indexOf(m_playlistContent[i], "http://:@", 0);            // ":@"??  remove that!
        if(pos >= 0) {
            AUDIO_INFO("Entry in playlist found: %s", (m_playlistContent[i] + pos + 9));
            host = m_playlistContent[i] + pos + 9;
            break;
        }
        // AUDIO_INFO("Entry in playlist found: %s", pl);
        pos = indexOf(m_playlistContent[i], "http", 0);                 // Search for "http"
        if(pos >= 0) {                                                  // Does URL contain "http://"?
    //    log_e("%s pos=%i", m_playlistContent[i], pos);
            host = m_playlistContent[i] + pos;                        // Yes, set new host
            break;
        }
    }
    vector_clear_and_shrink(m_playlistContent);
    return host;
}
//----------------------------------------------------------------------------------------------------------------------
const char* Audio::parsePlaylist_PLS(){
    uint8_t lines = m_playlistContent.size();
    int pos = 0;
    char* host = nullptr;

    for(int i= 0; i < lines; i++){
        if(i == 0){
            if(strlen(m_playlistContent[0]) == 0) goto exit;            // empty line
            if(strcmp(m_playlistContent[0] , "[playlist]") != 0){       // first entry in valid pls
                setDatamode(HTTP_RESPONSE_HEADER);                      // pls is not valid
                AUDIO_INFO("pls is not valid, switch to HTTP_RESPONSE_HEADER");
                goto exit;
            }
            continue;
        }
        if(startsWith(m_playlistContent[i], "File1")) {
            if(host) continue;                                          // we have already a url
            pos = indexOf(m_playlistContent[i], "http", 0);             // File1=http://streamplus30.leonex.de:14840/;
            if(pos >= 0) {                                              // yes, URL contains "http"?
                host = m_playlistContent[i] + pos;                      // Now we have an URL for a stream in host.
            }
            continue;
        }
        if(startsWith(m_playlistContent[i], "Title1")) {                // Title1=Antenne Tirol
            const char* plsStationName = (m_playlistContent[i] + 7);
            if(audio_showstation) audio_showstation(plsStationName);
            AUDIO_INFO("StationName: \"%s\"", plsStationName);
            continue;
        }
        if(startsWith(m_playlistContent[i], "Length1")){
            continue;
        }
        if(indexOf(m_playlistContent[i], "Invalid username") >= 0){     // Unable to access account:
            goto exit;                                                  // Invalid username or password
        }
    }
    return host;

exit:
    m_f_running = false;
    stopSong();
    vector_clear_and_shrink(m_playlistContent);
    setDatamode(AUDIO_NONE);
    return nullptr;
}
//----------------------------------------------------------------------------------------------------------------------
const char* Audio::parsePlaylist_ASX(){                             // Advanced Stream Redirector
    uint8_t lines = m_playlistContent.size();
    bool f_entry = false;
    int pos = 0;
    char* host = nullptr;

    for(int i= 0; i < lines; i++){
        int p1 = indexOf(m_playlistContent[i], "<", 0);
        int p2 = indexOf(m_playlistContent[i], ">", 1);
        if(p1 >= 0 && p2 > p1){                                     // #196 set all between "< ...> to lowercase
            for(uint8_t j = p1; j < p2; j++){
                m_playlistContent[i][j] = toLowerCase(m_playlistContent[i][j]);
            }
        }
        if(indexOf(m_playlistContent[i], "<entry>") >= 0) f_entry = true; // found entry tag (returns -1 if not found)
        if(f_entry) {
            if(indexOf(m_playlistContent[i], "ref href") > 0) {     //  <ref href="http://87.98.217.63:24112/stream" />
                pos = indexOf(m_playlistContent[i], "http", 0);
                if(pos > 0) {
                    host = (m_playlistContent[i] + pos);            // http://87.98.217.63:24112/stream" />
                    int pos1 = indexOf(host, "\"", 0);              // http://87.98.217.63:24112/stream
                    if(pos1 > 0) host[pos1] = '\0';                 // Now we have an URL for a stream in host.
                }
            }
        }
        pos = indexOf(m_playlistContent[i], "<title>", 0);
        if(pos >= 0) {
            char* plsStationName = (m_playlistContent[i] + pos + 7);            // remove <Title>
            pos = indexOf(plsStationName, "</", 0);
            if(pos >= 0){
                *(plsStationName +pos) = 0;                                     // remove </Title>
            }
            if(audio_showstation) audio_showstation(plsStationName);
            AUDIO_INFO("StationName: \"%s\"", plsStationName);
        }

        if(indexOf(m_playlistContent[i], "http") == 0 && !f_entry) {            //url only in asx
            host = m_playlistContent[i];
        }
    }
    return host;
}
//----------------------------------------------------------------------------------------------------------------------
//---------------------------------------------------------------------------------------------------------------------
//---------------------------------------------------------------------------------------------------------------------
void Audio::processLocalFile() {

    if(!(audiofile && m_f_running && getDatamode() == AUDIO_LOCALFILE)) return;
    int bytesDecoded = 0;
    uint32_t bytesCanBeWritten = 0;
    uint32_t bytesCanBeRead = 0;
    int32_t bytesAddedToBuffer = 0;
    static bool f_stream;

    if(m_f_firstCall) {  // runs only one time per connection, prepare for start
        m_f_firstCall = false;
        f_stream = false;
        return;
    }

    if(!f_stream && m_controlCounter == 100) {
        f_stream = true;
        AUDIO_INFO("stream ready");
        if(m_resumeFilePos){
            if(m_resumeFilePos < m_audioDataStart) m_resumeFilePos = m_audioDataStart;
            if(m_avr_bitrate) m_audioCurrentTime = 8.0f * (m_resumeFilePos - m_audioDataStart) / m_avr_bitrate;
            audiofile.seek(m_resumeFilePos);
            InBuff.resetBuffer();
            if(m_f_Log) (void)0;
        }
    }

    bytesCanBeWritten = InBuff.writeSpace();
    //----------------------------------------------------------------------------------------------------
    // some files contain further data after the audio block (e.g. pictures).
    // In that case, the end of the audio block is not the end of the file. An 'eof' has to be forced.
    if((m_controlCounter == 100) && (m_contentlength > 0)) { // fileheader was read
           if(bytesCanBeWritten + getFilePos() >= m_contentlength){
               if(m_contentlength > getFilePos()) bytesCanBeWritten = m_contentlength - getFilePos();
               else bytesCanBeWritten = 0;
           }
    }
    if(m_controlCounter == 100 && m_codec == CODEC_M4A && m_audioDataSize) {
        const size_t audioEnd = size_t(m_audioDataStart) + m_audioDataSize;
        const size_t filePos = getFilePos();
        bytesCanBeWritten = (filePos < audioEnd) ? min<size_t>(bytesCanBeWritten, audioEnd - filePos) : 0;
    }
    //----------------------------------------------------------------------------------------------------

    bytesAddedToBuffer = audiofile.read(InBuff.getWritePtr(), bytesCanBeWritten);
    if(bytesAddedToBuffer > 0) {
        InBuff.bytesWritten(bytesAddedToBuffer);
    }

    if(bytesAddedToBuffer == -1) bytesAddedToBuffer = 0; // read error? eof?
    bytesCanBeRead = InBuff.bufferFilled();
    if(bytesCanBeRead > InBuff.getMaxBlockSize()) bytesCanBeRead = InBuff.getMaxBlockSize();
    if(m_codec == CODEC_WAV && m_controlCounter != 100) {
        const size_t consumed = bytesCanBeRead ? readAudioHeader(bytesCanBeRead) : 0;
        if(!isRunning()) return;
        if(consumed) InBuff.bytesWasRead(consumed);
        else if(getFilePos() >= getFileSize() || (!bytesAddedToBuffer && bytesCanBeWritten)) {
            AUDIO_ERROR("Incomplete WAV header");
            stopSong();
        }
        return;
    }
    if(bytesCanBeRead == InBuff.getMaxBlockSize()) { // mp3 or aac frame complete?

        if(m_controlCounter != 100){
            bytesDecoded = readAudioHeader(bytesCanBeRead);
        }
        else {
            bytesDecoded = sendBytes(InBuff.getReadPtr(), bytesCanBeRead);
        }
        if(bytesDecoded > 0) {InBuff.bytesWasRead(bytesDecoded); return;}
        if(bytesDecoded < 0) {  // no syncword found or decode error, try next chunk
            InBuff.bytesWasRead(200); // try next chunk
            m_bytesNotDecoded += 200;
            return;
        }
        return;
    }

    if(!bytesAddedToBuffer) {  // eof
        bytesCanBeRead = InBuff.bufferFilled();
        if(bytesCanBeRead > 200 || (m_codec == CODEC_WAV && bytesCanBeRead)){
            if(bytesCanBeRead > InBuff.getMaxBlockSize()) bytesCanBeRead = InBuff.getMaxBlockSize();
            const bool wasPlaying = m_f_playing;
            bytesDecoded = sendBytes(InBuff.getReadPtr(), bytesCanBeRead); // play last chunk(s)
            if(!wasPlaying && m_f_playing && bytesDecoded == 0) return;
            if(bytesDecoded > 0){
                InBuff.bytesWasRead(bytesDecoded);
                return;
            }
        }
        InBuff.resetBuffer();
        playI2Sremains();

        if(m_f_loop  && f_stream){  //eof
            AUDIO_INFO("loop from: %lu to: %lu", getFilePos(), m_audioDataStart); //TEST loop
            setFilePos(m_audioDataStart);
            if(m_codec == CODEC_FLAC) FLACDecoderReset();
            /*
                The current time of the loop mode is not reset,
                which will cause the total audio duration to be exceeded.
                For example: current time   ====progress bar====>  total audio duration
                                3:43        ====================>        3:33
            */
            m_audioCurrentTime = 0;
            return;
        } //TEST loop
        f_stream = false;
        m_streamType = ST_NONE;
#ifdef SDFATFS_USED
        audiofile.getName(chbuf, sizeof(chbuf));
        char *afn =strdup(chbuf);
#else
        char *afn =strdup(audiofile.name()); // store temporary the name
#endif
        stopSong();
        if(m_codec == CODEC_MP3)   MP3Decoder_FreeBuffers();
        if(m_codec == CODEC_AAC)   AACDecoder_FreeBuffers();
        if(m_codec == CODEC_M4A)   AACDecoder_FreeBuffers();
        if(m_codec == CODEC_FLAC) FLACDecoder_FreeBuffers();
        if(afn) {
            AUDIO_INFO("End of file \"%s\"", afn);
            if(audio_eof_mp3) audio_eof_mp3(afn);
            free(afn);
        } else {
            AUDIO_INFO("End of file (filename unavailable)");
            if(audio_eof_mp3) audio_eof_mp3("");
        }
    }
}
//----------------------------------------------------------------------------------------------------------------------
void Audio::recordOggError(const char* message) {
    if (m_oggFlac && m_oggFlac->headerUsed >= 27) {
        const uint8_t* h = m_oggFlac->header;
        auto little32 = [](const uint8_t* p) {
            return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
                   (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
        };
        oggExpectedSerial.store(m_oggFlac->serial);
        oggEndedBeforeError.store(m_oggFlac->streamEnded);
        oggPageSerial.store(little32(h + 14));
        oggPageSequence.store(little32(h + 18));
        oggPageFlags.store(h[5]);
    }
    oggStreamError.store(message);
}

void Audio::sampleOggTransport(uint32_t plaintextAvailable) {
    // Audio task owns this socket. HTTP only reads snapshots, never a socket
    // or reader that another task may close. No raw recv/peek consumes data.
    if (plaintextAvailable) {
        if (plaintextAvailable > oggTiming.largestPlaintext.load())
            oggTiming.largestPlaintext.store(plaintextAvailable);
        return;
    }
    oggTiming.noteEmptyPoll();
    const uint32_t now = millis();
    if (uint32_t(now - oggTiming.lastSocketProbeMs) < 100) return;
    oggTiming.lastSocketProbeMs = now;
    const int socket = _client->fd();
    int queued = 0;
    if (socket < 0 || lwip_ioctl(socket, FIONREAD, &queued) != 0 || queued < 0) {
        oggTiming.rawProbeErrors.fetch_add(1);
        return;
    }
    oggTiming.rawProbes.fetch_add(1);
    oggTiming.rawQueued.store(queued);
    if (queued > 0) oggTiming.rawNonempty.fetch_add(1);
    if (uint32_t(queued) > oggTiming.rawQueuedMax.load()) oggTiming.rawQueuedMax.store(queued);
    if (oggTiming.tcpNoDelay.load() < 0) {
        int value = 0;
        socklen_t length = sizeof(value);
        if (lwip_getsockopt(socket, IPPROTO_TCP, TCP_NODELAY, &value, &length) == 0)
            oggTiming.tcpNoDelay.store(value);
    }
    sampleTcpReceiveWindow(socket);
}

bool Audio::startOggReceiver() {
    auto& rx=m_oggReceiver;
    if (rx.started.load()) return rx.running.load(std::memory_order_acquire);
    rx.connection=_client;
    rx.stop.store(false);
    rx.lastInputMs.store(millis());
    rx.running.store(true,std::memory_order_release);
    rx.started.store(true);
    if (xTaskCreatePinnedToCore(oggReceiverTask,"OggReceive",OGG_RECEIVER_STACK_BYTES,this,
            OGG_RECEIVER_PRIORITY,nullptr,0)!=pdPASS) {
        rx.error.store("Ogg receiver task allocation failed");
        rx.running.store(false,std::memory_order_release);
        return false;
    }
    return true;
}

void Audio::stopOggReceiver() {
    auto& rx=m_oggReceiver;
    rx.stop.store(true,std::memory_order_release);
    // The producer owns the socket until it acknowledges exit. Never delete a
    // task in TLS/lwIP or close/reset memory underneath an in-flight read.
    while (rx.running.load(std::memory_order_acquire)) vTaskDelay(1);
    rx.started.store(false);
}

void Audio::oggReceiverTask(void* instance) {
    auto* self=static_cast<Audio*>(instance);
    while (!self->m_oggReceiver.stop.load(std::memory_order_acquire)) {
        bool keepReceiving;
        {
            OggStageScope networkTiming(true,OGG_NETWORK);
            keepReceiving=self->pumpOggReceiver();
        }
        if (!keepReceiving) break;
        // Bounded work followed by a yield also protects CPU0 web/display tasks
        // tasks. A full ring applies backpressure; no input bytes are dropped.
        {
            OggStageScope waitTiming(true,OGG_RECEIVER_WAIT);
            vTaskDelay(1);
        }
    }
    // Last access to self. The audio task can now reset/free the stream safely.
    self->m_oggReceiver.running.store(false,std::memory_order_release);
    vTaskDelete(nullptr);
}

bool Audio::pumpOggReceiver() {
    auto& rx=m_oggReceiver;
    const uint32_t started=micros();
    size_t pumped=0;
    for (unsigned attempt=0;attempt<32 && !rx.stop.load(std::memory_order_acquire);++attempt) {
        const size_t space=InBuff.writeSpace();
        if (!space) { rx.fullRingWaits.fetch_add(1); break; }
        oggTiming.notePoll();
        uint32_t available=rx.connection->available();
        sampleOggTransport(available);
        if (!available) break;
        if (rx.chunked) {
            for (unsigned budget=0;!rx.chunkRemaining && available && budget<128;++budget) {
                uint8_t byte;
                if (rx.connection->read(&byte,1)!=1) { available=0; break; }
                --available;
                bool invalid=false;
                if (rx.httpState==2) {
                    invalid=byte!='\r';
                    if (!invalid) rx.httpState=3;
                } else if (rx.httpState==3) {
                    invalid=byte!='\n';
                    if (!invalid) rx.httpState=0;
                } else if (rx.httpState==0) {
                    if (byte=='\n' && rx.cr) {
                        if (rx.digits) {
                            rx.chunkRemaining=rx.chunkValue;
                            rx.httpState=1;
                            if (!rx.chunkRemaining) { rx.eof.store(true); return false; }
                        } // Accept the header parser's initial empty CR/LF.
                        rx.chunkValue=rx.digits=0; rx.extension=rx.cr=false;
                    } else if (rx.cr) invalid=true;
                    else if (byte=='\r') rx.cr=true;
                    else if (byte==';' && rx.digits) rx.extension=true;
                    else if (!rx.extension) {
                        const int digit=byte>='0' && byte<='9' ? byte-'0' :
                            byte>='a' && byte<='f' ? byte-'a'+10 :
                            byte>='A' && byte<='F' ? byte-'A'+10 : -1;
                        if (digit<0 || rx.digits>=8) invalid=true;
                        else { rx.chunkValue=(rx.chunkValue<<4)|digit; ++rx.digits; }
                    }
                } else invalid=true;
                if (invalid) { rx.error.store("Invalid Ogg HTTP chunk framing"); return false; }
            }
            available=min(available,rx.chunkRemaining);
            if (!available) break;
        }
        if(rx.icy && !rx.icy->audioLeft) {
            uint8_t bytes[128];
            // Read only the ICY length byte, or a bounded part of its payload.
            const size_t boundary=rx.icy->remaining?rx.icy->remaining:1;
            const size_t requested=min(min(size_t(available),boundary),sizeof(bytes));
            const int received=rx.connection->read(bytes,requested);
            if(received<0) {rx.error.store("ICY metadata socket read failed");return false;}
            if(!received) break;
            for(int i=0;i<received;++i) rx.icy->metadataByte(bytes[i]);
            rx.lastInputMs.store(millis(),std::memory_order_release);
            pumped+=received;
            if(rx.chunked){rx.chunkRemaining-=received;if(!rx.chunkRemaining)rx.httpState=2;}
            if(pumped>=32768 || uint32_t(micros()-started)>=4000) break;
            continue;
        }
        if(rx.icy) available=min(available,rx.icy->audioLeft);
        const size_t requested=min(min(size_t(available),space),size_t(32768)-pumped);
        const int32_t received=rx.connection->read(InBuff.getWritePtr(),requested);
        if (received<0) { rx.error.store("Ogg receiver socket read failed"); return false; }
        if (!received) break;
        // One producer writes into free storage before publishing the pointer;
        // the decoder reads only published bytes and releases them afterward.
        if(rx.icy) rx.icy->audioRead(received);
        InBuff.bytesWritten(received);
        oggTiming.noteBodyRead(received);
        rx.lastInputMs.store(millis(),std::memory_order_release);
        pumped+=received;
        if (rx.chunked) {
            rx.chunkRemaining-=received;
            if (!rx.chunkRemaining) rx.httpState=2;
        }
        if (pumped>=32768 || uint32_t(micros()-started)>=4000) break;
    }
    return true;
}

void Audio::processOggWebStream() {
    OggServiceScope serviceTiming(true);
    auto& rx=m_oggReceiver;
    if (m_f_firstCall) {
        stopOggReceiver();
        m_f_firstCall=false;
        rx.eof.store(false); rx.error.store(nullptr); rx.fullRingWaits.store(0);
        rx.chunked=m_f_chunked; rx.streamReady=false;
        rx.chunkRemaining=rx.chunkValue=0;
        rx.httpState=rx.digits=0; rx.extension=rx.cr=false;
        if(m_f_metadata && m_metaint) {
            void* storage=heap_caps_malloc(sizeof(OggIcyMetadata),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
            if(storage) {rx.icy=new(storage) OggIcyMetadata(m_metaint);oggIcyBytes.store(sizeof(OggIcyMetadata));}
            else rx.error.store("ICY metadata PSRAM allocation failed");
        }
    }
    const auto fail=[this](const char* error) {
        if (!error) error="Ogg receiver could not start";
        stopOggReceiver();
        recordOggError(error);
        if (audio_error) audio_error(error);
        stopSong();
    };
    if (const char* error=rx.error.load()) { fail(error); return; }
    if (!rx.started.load() && !rx.eof.load()) {
        if (!startOggReceiver()) { fail(rx.error.load()); return; }
    }
    if(rx.icy && rx.icy->take(chbuf,sizeof(chbuf))) {
        latinToUTF8(chbuf,sizeof(chbuf));
        const int pos=indexOf(chbuf,"song_spot",0);if(pos>3)chbuf[pos]=0;
        showstreamtitle(chbuf);
    }
    // Identify the codec before selecting its startup reserve. Consume only
    // headers here; PCM stays held until the stream's prefill target is met.
    if(!rx.streamReady && m_oggFlac->readingHeaders && (m_oggFlac->ready || InBuff.bufferFilled())) {
        playAudioData();
        if(!m_oggFlac) return;
    }
    const bool wideFlac=m_codec==CODEC_OGG_FLAC && m_flacBitsPerSample==24;
    const size_t filled=InBuff.bufferFilled();
    oggBufferNow.store(filled);
    const size_t capacity=InBuff.usableCapacity();
    const size_t target=(wideFlac?512:rx.icy?96:32)*1024u;
    // Wide Ogg FLAC can use more of the existing PSRAM ring for prefill.
    const size_t prefillLimit=wideFlac?capacity/4*3:capacity/2;
    const size_t prefill=min(target,prefillLimit);
    if((rx.icy || wideFlac) && rx.streamReady && !filled && !m_oggFlac->ready && !rx.eof.load()) {
        rx.streamReady=false;oggRebuffers.fetch_add(1);oggBufferMin.store(0);
        if(!oggStarving){oggStarvations.fetch_add(1);oggStarving=true;}
    }
    oggPrefill.store(prefill);
    if (!rx.streamReady && !m_oggFlac->readingHeaders && (filled>prefill || (rx.eof.load() && (filled || m_oggFlac->ready)))) {
        rx.streamReady=true;
        if(!oggRebuffers.load()) oggBufferMin.store(filled);
        AUDIO_INFO("stream ready");
    }
    if (!rx.streamReady) {
        if (rx.eof.load() && !InBuff.bufferFilled() && !m_oggFlac->ready) { stopSong(); return; }
        if (uint32_t(millis()-rx.lastInputMs.load(std::memory_order_acquire))>=10000) {
            connecttohost(m_lastHost); return;
        }
        OggStageScope waitTiming(true,OGG_INPUT_WAIT); vTaskDelay(1); return;
    }
    if (filled<oggBufferMin.load()) oggBufferMin.store(filled);
    const bool waiting=!filled && !m_oggFlac->ready;
    if (waiting && rx.eof.load()) { stopSong(); return; }
    if (waiting && uint32_t(millis()-rx.lastInputMs.load(std::memory_order_acquire))>=10000) {
        connecttohost(m_lastHost); return; // setDefaults joins the receiver first.
    }
    playAudioData();
    if (waiting && m_oggFlac) {
        OggStageScope waitTiming(true,OGG_INPUT_WAIT); vTaskDelay(1);
    }
}

void Audio::processWebStream() {
    // ICY framing is stripped by the producer; title callbacks remain audio-owned.
    if (m_oggFlac && m_f_firstCall) m_oggReceiver.useDedicated=true;
    if (m_oggFlac && m_oggReceiver.useDedicated) { processOggWebStream(); return; }

    const uint16_t  maxFrameSize = InBuff.getMaxBlockSize();    // every mp3/aac frame is not bigger
    static bool     f_tmr_1s;
    static bool     f_stream;                                   // first audio data received
    static uint8_t  cnt_slow;
    static uint32_t chunkSize;                                  // chunkcount read from stream
    static uint32_t tmr_1s;                                     // timer 1 sec
    static uint32_t loopCnt;                                    // count loops if clientbuffer is empty
    static uint32_t lastOggInputMs;                            // time-based stall detection, independent of poll rate

    // first call, set some values to default  - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_f_firstCall) { // runs only ont time per connection, prepare for start
        m_f_firstCall = false;
        f_stream = false;
        cnt_slow = 0;
        chunkSize = 0;
        loopCnt = 0;
        tmr_1s = millis();
        lastOggInputMs = tmr_1s;
        m_metacount = m_metaint;
        readMetadata(0, true); // reset all static vars
    }

    if(getDatamode() != AUDIO_DATA) return;              // guard
    OggServiceScope serviceTiming(m_oggFlac != nullptr);
    bool oggInputProgress = false;
    const auto waitForOggInput = []() {
        // One scheduler tick, not an audio-buffer-sized delay. In the installed
        // 1 kHz FreeRTOS build this is ~1 ms; other ready tasks can run meanwhile.
        OggStageScope waitTiming(true, OGG_INPUT_WAIT);
        vTaskDelay(1);
    };
    uint32_t availableBytes = 0;
    {
        OggStageScope networkTiming(m_oggFlac != nullptr, OGG_NETWORK);
        const uint32_t pumpStart = micros();
        size_t pumped = 0;
        // Secure-client available() may expose only the current TLS record. Read
        // multiple available records/chunks before a PCM output stage blocks on
        // I2S. One read per stage cannot reliably replenish high-bitrate FLAC.
        // Keep work bounded and never wait for the next network bytes.
        for (unsigned attempt = 0; attempt < (m_oggFlac ? 32u : 1u); ++attempt) {
            // A full ring cannot accept more body data. Drain it before asking
            // TLS to inspect/decrypt another record or attempting a zero read.
            if (m_oggFlac && !InBuff.writeSpace()) break;
            if (m_oggFlac) oggTiming.notePoll();
            availableBytes = _client->available();
            if (m_oggFlac) sampleOggTransport(availableBytes);
            // chunked data tramsfer - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
            if(m_f_chunked && availableBytes){
                if (m_oggFlac) {
                    // Never wait for a fragmented chunk-size line or its CR/LF. Keep
                    // state across calls, allowing buffered PCM to drain meanwhile.
                    auto& http = *m_oggFlac;
                    for (unsigned budget = 0; !chunkSize && budget < 128 && availableBytes; ++budget) {
                        uint8_t byte;
                        if (_client->read(&byte, 1) != 1) { availableBytes = 0; break; }
                        --availableBytes; // Reuse the known TLS plaintext count.
                        const int c = byte;
                        bool invalid = false;
                        if (http.httpState == 2) {
                            invalid = c != '\r';
                            if (!invalid) http.httpState = 3;
                        } else if (http.httpState == 3) {
                            invalid = c != '\n';
                            if (!invalid) http.httpState = 0;
                        } else if (http.httpState == 0) {
                            if (c == '\n' && http.httpCR) {
                                if (http.httpDigits) {
                                    chunkSize = http.httpSize;
                                    http.httpState = 1;
                                    if (!chunkSize) { stopSong(); return; }
                                } // Tolerate an initial empty CR/LF from the header parser.
                                http.httpSize = http.httpDigits = 0;
                                http.httpExtension = http.httpCR = false;
                            } else if (http.httpCR) invalid = true;
                            else if (c == '\r') http.httpCR = true;
                            else if (c == ';' && http.httpDigits) http.httpExtension = true;
                            else if (!http.httpExtension) {
                                const int digit = c >= '0' && c <= '9' ? c - '0' :
                                    c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                                    c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                                if (digit < 0 || http.httpDigits >= 8) invalid = true;
                                else { http.httpSize = (http.httpSize << 4) | digit; ++http.httpDigits; }
                            }
                        } else invalid = true;
                        if (invalid) {
                            recordOggError("Invalid Ogg HTTP chunk framing");
                            AUDIO_ERROR("Invalid Ogg HTTP chunk framing");
                            stopSong();
                            return;
                        }
                    }
                } else {
                    uint8_t readedBytes = 0;
                    if(!chunkSize) chunkSize = chunkedDataTransfer(&readedBytes);
                }
                availableBytes = min(availableBytes, chunkSize);
            }
            // we have metadata  - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
            if(m_f_metadata && availableBytes){
                if(m_metacount == 0) {
                    chunkSize -= readMetadata(availableBytes);
                    if (m_oggFlac && m_f_chunked && !chunkSize) m_oggFlac->httpState = 2;
                    return;
                }
                availableBytes = min(availableBytes, m_metacount);
            }
            // timer, triggers every second  - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
            if((tmr_1s + 1000) < millis()) {
                f_tmr_1s = true;                                        // flag will be set every second for one loop only
                tmr_1s = millis();
            }
            // if the buffer is often almost empty issue a warning - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
            if(InBuff.bufferFilled() > maxFrameSize) {f_tmr_1s = false; cnt_slow = 0; loopCnt = 0;}
            if(f_tmr_1s){
                cnt_slow ++;
                if(cnt_slow > 50){cnt_slow = 0; f_tmr_1s = false; AUDIO_INFO("slow stream, dropouts are possible");}
            }
            // if the buffer can't filled for several seconds try a new connection - - - - - - - - - - - - - - - - - - - - - - -
            if(f_stream && !availableBytes){
                if (!m_oggFlac) ++loopCnt;
                const bool stalled = m_oggFlac ?
                    (uint32_t(millis() - lastOggInputMs) >= 10000 && !InBuff.bufferFilled() && !m_oggFlac->ready) :
                    loopCnt > 200000;
                if(stalled) {
                    AUDIO_INFO("Stream lost -> try new connection");
                    connecttohost(m_lastHost);
                    return;
                }
            }
            // buffer fill routine - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
            if(availableBytes) {
                availableBytes = min(availableBytes, (uint32_t)InBuff.writeSpace());
                if (m_oggFlac) availableBytes = min(availableBytes, uint32_t(32768 - pumped));
                int32_t bytesAddedToBuffer = _client->read(InBuff.getWritePtr(), availableBytes);

                if(bytesAddedToBuffer > 0) {
                    pumped += bytesAddedToBuffer;
                    if (m_oggFlac) {
                        oggTiming.noteBodyRead(bytesAddedToBuffer);
                        oggInputProgress = true;
                        lastOggInputMs = millis();
                    }
                    if(m_f_metadata)            m_metacount  -= bytesAddedToBuffer;
                    if(m_f_chunked)             chunkSize    -= bytesAddedToBuffer;
                    if (m_oggFlac && m_f_chunked && !chunkSize) m_oggFlac->httpState = 2;
                    InBuff.bytesWritten(bytesAddedToBuffer);
                }
                if (bytesAddedToBuffer <= 0) break;
            }
            if (!availableBytes || !m_oggFlac || !InBuff.writeSpace() || pumped >= 32768 ||
                uint32_t(micros() - pumpStart) >= 4000) break;
        } // Bounded network pump. Playback below still runs when no bytes arrive.
    } // Network timing ends before any FLAC or PCM work.

    // FLAC arrives in large page bursts. Build an initial reserve using the
    // existing ring, rather than starting with only one decode window.
    size_t prefill = maxFrameSize;
    if (m_oggFlac) {
        const size_t capacity = InBuff.freeSpace() + InBuff.bufferFilled();
        prefill = min(size_t(32 * 1024), capacity / 2);
        oggPrefill.store(prefill);
    }
    if(InBuff.bufferFilled() > prefill && !f_stream) {  // waiting for buffer filled
        f_stream = true;  // ready to play the audio data
        if (m_oggFlac) oggBufferMin.store(InBuff.bufferFilled());
        AUDIO_INFO("stream ready");
    }
    if(!f_stream) {
        if (m_oggFlac && !oggInputProgress) waitForOggInput();
        return;
    }

    // Raw FLAC radio streams can omit Content-Length and bypass processWebFile.
    // Parse STREAMINFO here so each connection gets its own sample parameters.
    if(m_codec == CODEC_FLAC && m_controlCounter != FLAC_OKAY) {
        const size_t buffered = InBuff.bufferFilled();
        if(!buffered) return;
        const int consumed = read_FLAC_Header(InBuff.getReadPtr(), buffered);
        if(!isRunning()) return;
        if(consumed < 0 || size_t(consumed) > buffered) { stopSong(); return; }
        if(consumed) InBuff.bytesWasRead(consumed);
        if(m_controlCounter != FLAC_OKAY) return;
    }

    // play audio data - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(f_stream){
        if (m_oggFlac) {
            // No every-third-loop throttle between Ogg packet/decode stages.
            const uint32_t filled = InBuff.bufferFilled();
            oggBufferNow.store(filled);
            if (filled < oggBufferMin.load()) oggBufferMin.store(filled);
            const bool waitingForInput = !filled && !m_oggFlac->ready;
            playAudioData();
            if (waitingForInput && m_oggFlac && !oggInputProgress) waitForOggInput();
            return;
        }
        static uint8_t cnt = 0;
        cnt++;
        if(cnt == 3){playAudioData(); cnt = 0;}
    }
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::processWebFile() {

    const uint32_t  maxFrameSize = InBuff.getMaxBlockSize();    // every mp3/aac frame is not bigger
    static bool     f_stream;                                   // first audio data received
    static bool     f_webFileDataComplete;                      // all file data received
    static uint32_t byteCounter;                                // count received data
    static uint32_t chunkSize;                                  // chunkcount read from stream
    static size_t   audioDataCount;                             // counts the decoded audiodata only

    // first call, set some values to default - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_f_firstCall) { // runs only ont time per connection, prepare for start
        m_f_firstCall = false;
        f_webFileDataComplete = false;
        f_stream = false;
        byteCounter = 0;
        chunkSize = 0;
        audioDataCount = 0;
    }

    if(!m_contentlength) {(void)0; stopSong(); return;} // guard

    uint32_t availableBytes = _client->available(); // available from stream

    // chunked data tramsfer - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_f_chunked){
        uint8_t readedBytes = 0;
        if(!chunkSize) chunkSize = chunkedDataTransfer(&readedBytes);
        availableBytes = min(availableBytes, chunkSize);
    }

    // if the buffer is often almost empty issue a warning  - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(!f_webFileDataComplete && f_stream){
        slowStreamDetection(InBuff.bufferFilled(), maxFrameSize);
    }

    availableBytes = min((uint32_t)InBuff.writeSpace(), availableBytes);
    availableBytes = min(m_contentlength - byteCounter, availableBytes);
    const bool audioLengthKnown = m_controlCounter == 100 && m_audioDataSize &&
                                  byteCounter >= m_audioDataStart;
    const uint32_t audioBytesRead = audioLengthKnown ? byteCounter - m_audioDataStart : 0;
    if(audioLengthKnown) {
        const uint32_t remaining = audioBytesRead < m_audioDataSize ? m_audioDataSize - audioBytesRead : 0;
        availableBytes = min(remaining, availableBytes);
    }

    const int32_t bytesAddedToBuffer = availableBytes ? _client->read(InBuff.getWritePtr(), availableBytes) : 0;

    if(bytesAddedToBuffer > 0) {
        byteCounter  += bytesAddedToBuffer;  // Pull request #42
        if(m_f_chunked)             m_chunkcount   -= bytesAddedToBuffer;
        if(m_controlCounter == 100) audioDataCount += bytesAddedToBuffer;
        InBuff.bytesWritten(bytesAddedToBuffer);
    }

    f_webFileDataComplete = byteCounter >= m_contentlength ||
        (audioLengthKnown && byteCounter - m_audioDataStart >= m_audioDataSize);
    const size_t buffered = InBuff.bufferFilled();
    if(!f_stream && (buffered >= maxFrameSize || f_webFileDataComplete)) {
        f_stream = true;  // ready to play the audio data
        uint16_t filltime = millis() - m_t0;
        AUDIO_INFO("stream ready\nbuffer filled in %d ms", filltime);
    }

    if(!f_stream) return;

    // we have a webfile, read the file header first - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_controlCounter != 100){
        const auto previous = m_controlCounter;
        const size_t consumed = buffered ? readAudioHeader(min(buffered, size_t(maxFrameSize))) : 0;
        if(!isRunning()) return;
        if(consumed > buffered || (f_webFileDataComplete && !consumed && m_controlCounter == previous)) {
            AUDIO_ERROR("%s",m_codec == CODEC_WAV ? "Incomplete WAV header" : "Incomplete HTTP audio header");
            stopSong();
        } else if(consumed) InBuff.bytesWasRead(consumed);
        return;
    }

    // end of webfile reached? - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(f_webFileDataComplete && buffered <= maxFrameSize){
        if(m_oggFlac && m_oggFlac->ready) {
            playAudioData();
            return;
        }
        if(buffered && !readID3V1Tag()){
            const bool wasPlaying = m_f_playing;
            const int bytesDecoded = sendBytes(InBuff.getReadPtr(), buffered);
            if(!isRunning()) return;
            if(bytesDecoded > 0) { InBuff.bytesWasRead(bytesDecoded); return; }
            if(!wasPlaying && m_f_playing) return; // Sync found at byte zero. Decode on the next pass.
        }
        playI2Sremains();
        stopSong(); // Correct close when play known length sound #74 and before callback #11
        if(m_f_tts){
            AUDIO_INFO("End of speech: \"%s\"", m_lastHost);
            if(audio_eof_speech) audio_eof_speech(m_lastHost);
        }
        else{
            AUDIO_INFO("End of webstream: \"%s\"", m_lastHost);
            if(audio_eof_stream) audio_eof_stream(m_lastHost);
        }
        return;
    }

    // play audio data - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(f_stream){
        static uint8_t cnt = 0;
        uint8_t compression;
        if(m_codec == CODEC_WAV)  compression = 1;
        if(m_codec == CODEC_FLAC) compression = 2;
        else compression = 6;
        cnt++;
        if(cnt == compression){playAudioData(); cnt = 0;}
    }
    return;
}
//---------------------------------------------------------------------------------------------------------------------
//---------------------------------------------------------------------------------------------------------------------
//---------------------------------------------------------------------------------------------------------------------
void Audio::playAudioData(){

    // A fully assembled packet may still have PCM output pending even when
    // the network ring falls below the usual decode-window threshold.
    if ((m_codec == CODEC_OGG_FLAC || m_codec == CODEC_OGG_OPUS) && m_oggFlac && m_oggFlac->ready) {
        oggStarving = false;
        if(m_codec == CODEC_OGG_OPUS) sendOggOpusBytes(nullptr, 0);
        else sendOggFlacBytes(nullptr, 0);
        return;
    }
    if (m_oggFlac) {
        // An incremental reader can use any bytes already received; waiting
        // for a complete 16 KB window can withhold an otherwise complete frame.
        const size_t available = min(InBuff.bufferFilled(), size_t(InBuff.getMaxBlockSize()));
        if (!available) {
            if (!oggStarving && (m_codec == CODEC_OGG_FLAC || m_codec == CODEC_OGG_OPUS))
                oggStarvations.fetch_add(1);
            oggStarving = true;
            return;
        }
        oggStarving = false;
        const int consumed = sendBytes(InBuff.getReadPtr(), available);
        if (consumed > 0) InBuff.bytesWasRead(consumed);
        return;
    }

    const size_t window = InBuff.getMaxBlockSize();
    const size_t available = InBuff.bufferFilled();
    const bool incrementalAac = (m_codec == CODEC_AAC || m_codec == CODEC_M4A);
    if(available < (incrementalAac ? m_frameSizeAAC : window)) return;

    int bytesDecoded = sendBytes(InBuff.getReadPtr(), min(window, available));

    if(bytesDecoded < 0) {  // no syncword found or decode error, try next chunk
        uint8_t next = 200;
        if(InBuff.bufferFilled() < next) next = InBuff.bufferFilled();
        InBuff.bytesWasRead(next); // try next chunk
        m_bytesNotDecoded += next;
    }
    else {
        if(bytesDecoded > 0) {InBuff.bytesWasRead(bytesDecoded); return;}
        if(bytesDecoded == 0) return; // syncword at pos0 found
    }

    return;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::parseHttpResponseHeader() { // this is the response to a GET / request
    static uint32_t notavailablefor = 0;
    if(getDatamode() != HTTP_RESPONSE_HEADER) return false;
    if(_client->available() == 0) {
      if (notavailablefor == 0) notavailablefor = millis();
      if (millis() - notavailablefor > HEADER_TIMEOUT) {
        notavailablefor = 0;
        if(audio_showstation) audio_showstation("");
        if(audio_icydescription) audio_icydescription("");
        if(audio_icyurl) audio_icyurl("");
        AUDIO_ERROR("Host not available");
        m_lastHost[0] = '\0';
        setDatamode(AUDIO_NONE);
        stopSong();
      }
      return false;
    }
    notavailablefor = 0;
    char rhl[512]; // responseHeaderline
    bool ct_seen = false;
    bool redirectResponse = false;
    uint32_t ctime = millis();
    uint32_t timeout = 2500; // ms
    while(true){  // outer while
        uint16_t pos = 0;
        if((millis() - ctime) > timeout) {
            goto exit;
        }
        while(_client->available()){
            uint8_t b = _client->read();
            if(b == '\n') {
                if(!pos){ // empty line received, is the last line of this responseHeader
                    if(ct_seen) goto lastToDo;
                    else goto exit;
                }
                break;
            }
            if(b == '\r') rhl[pos] = 0;
            if(b < 0x20) continue;
            rhl[pos] = b;
            pos++;
            if(pos == 511){pos = 510; continue;}
            if(pos == 510){
                rhl[pos] = '\0';
                if(m_f_Log) (void)0;
            }
        } // inner while

        if(!pos){vTaskDelay(3); continue;}

        if(m_f_Log) {(void)0;}

        int16_t posColon = indexOf(rhl, ":", 0); // lowercase all letters up to the colon
        if(posColon >= 0) {
            for(int i=0; i< posColon; i++) {
                rhl[i] = toLowerCase(rhl[i]);
            }
        }

        if(startsWith(rhl, "HTTP/")){ // HTTP status error code
            char statusCode[5];
            statusCode[0] = rhl[9];
            statusCode[1] = rhl[10];
            statusCode[2] = rhl[11];
            statusCode[3] = '\0';
            int sc = atoi(statusCode);
            redirectResponse = sc >= 300 && sc < 400;
            if(sc > 310){ // e.g. HTTP/1.1 301 Moved Permanently
                if(audio_showstreamtitle) audio_showstreamtitle(rhl);
                goto exit;
            }
        }

        else if(startsWith(rhl, "content-type:")){
            if(redirectResponse) continue; // content-type: text/html; charset=UTF-8
            int idx = indexOf(rhl + 13, ";");
            if(idx >0) rhl[13 + idx] = '\0';
            if(parseContentType(rhl + 13)) ct_seen = true;
            else goto exit;
        }

        else if(startsWith(rhl, "location:")) {
            char redirected[sizeof(m_lastHost)];
            const auto location=Hls::trim(Hls::view(rhl+9));
            const auto base=Hls::view(m_lastHost);
            const bool absolute=Hls::begins(location,"http://",true) || Hls::begins(location,"https://",true);
            if(!(absolute ? Hls::copy(redirected,sizeof(redirected),location)
                          : Hls::resolve(base,location,redirected,sizeof(redirected))) ||
               !strcmp(redirected,m_lastHost)) goto exit;
            if(Hls::equal(stationOrigin(Hls::view(redirected)),stationOrigin(base),true)) {
                if(m_playlistFormat==FORMAT_M3U8) m_f_m3u8data=true;
                if(httpPrint(redirected)) return true;
            } else if(connecttohost(redirected)) return true;
            goto exit;
        }

        else if(startsWith(rhl, "content-encoding:")){
            if(indexOf(rhl, "gzip")){
                AUDIO_INFO("can't extract gzip");
                goto exit;
            }
        }

        else if(startsWith(rhl, "content-disposition:")) {
            int pos1, pos2; // pos3;
            // e.g we have this headerline:  content-disposition: attachment; filename=stream.asx
            // filename is: "stream.asx"
            pos1 = indexOf(rhl, "filename=", 0);
            if(pos1 > 0){
                pos1 += 9;
                if(rhl[pos1] == '\"') pos1++;  // remove '\"' around filename if present
                pos2 = strlen(rhl);
                if(rhl[pos2 - 1] == '\"') rhl[pos2 - 1] = '\0';
            }
            AUDIO_INFO("Filename is %s", rhl + pos1);
        }

        // if(startsWith(rhl, "set-cookie:")         ||
        //         startsWith(rhl, "pragma:")        ||
        //         startsWith(rhl, "expires:")       ||
        //         startsWith(rhl, "cache-control:") ||
        //         startsWith(rhl, "icy-pub:")       ||
        //         startsWith(rhl, "p3p:")           ||
        //         startsWith(rhl, "accept-ranges:") ){
        //     ; // do nothing
        // }

        else if(startsWith(rhl, "connection:")) {
            if(indexOf(rhl, "close", 0) >= 0) {; /* do nothing */}
        }

        else if(startsWith(rhl, "icy-genre:")) {
            ; // do nothing Ambient, Rock, etc
        }

        else if(startsWith(rhl, "icy-br:")) {
            const char* c_bitRate = (rhl + 7);
            int32_t br = atoi(c_bitRate); // Found bitrate tag, read the bitrate in Kbit
            br = br * 1000;
            setBitrate(br);
            sprintf(chbuf, "%lu", getBitRate());
            if(audio_bitrate) audio_bitrate(chbuf);
        }

        else if(startsWith(rhl, "icy-metaint:")) {
            const char* c_metaint = (rhl + 12);
            int32_t i_metaint = atoi(c_metaint);
            m_metaint = i_metaint;
            if(m_metaint) m_f_metadata = true;                            // Multimediastream
        }

        else if(startsWith(rhl, "icy-name:")) {
            char* c_icyname = (rhl + 9); // Get station name
            trim(c_icyname);
            if(strlen(c_icyname) > 0) {
                if(!m_f_Log) AUDIO_INFO("icy-name: %s", c_icyname);
                if(audio_showstation) audio_showstation(c_icyname);
            }
        }

        else if(startsWith(rhl, "content-length:")) {
            const char* c_cl = (rhl + 15);
            int32_t i_cl = atoi(c_cl);
            m_contentlength = i_cl;
            m_streamType = ST_WEBFILE; // Stream comes from a fileserver
            if(m_f_Log) AUDIO_INFO("content-length: %lu", m_contentlength);
        }

        else if(startsWith(rhl, "icy-description:")) {
            const char* c_idesc = (rhl + 16);
            while(c_idesc[0] == ' ') c_idesc++;
            latinToUTF8(rhl, sizeof(rhl)); // if already UTF-0 do nothing, otherwise convert to UTF-8
            if(audio_icydescription) audio_icydescription(c_idesc);
        }

        else if((startsWith(rhl, "transfer-encoding:"))){
            if(endsWith(rhl, "chunked") || endsWith(rhl, "Chunked") ) { // Station provides chunked transfer
                m_f_chunked = true;
                if(!m_f_Log) AUDIO_INFO("chunked data transfer");
                m_chunkcount = 0;                         // Expect chunkcount in DATA
            }
        }

        else if(startsWith(rhl, "icy-url:")) {
            char* icyurl = (rhl + 8);
            trim(icyurl);
            if(audio_icyurl) audio_icyurl(icyurl);
        }

        else if(startsWith(rhl, "www-authenticate:")) {
            AUDIO_INFO("authentification failed, wrong credentials?");
            goto exit;
        }
        else {;}
    } // outer while

    exit:  // termination condition
        if(audio_showstation) audio_showstation("");
        if(audio_icydescription) audio_icydescription("");
        if(audio_icyurl) audio_icyurl("");
        m_lastHost[0] = '\0';
        setDatamode(AUDIO_NONE);
        stopSong();
        return false;

    lastToDo:
        if(m_codec != CODEC_NONE){
            setDatamode(AUDIO_DATA); // Expecting data now
            if(!initializeDecoder()) return false;
            if(m_f_Log) {(void)0;}
            if(m_playlistFormat != FORMAT_M3U8 && audio_lasthost) audio_lasthost(m_lastHost);
            m_controlCounter = 0;
            m_f_firstCall = true;
        }
        else if(m_playlistFormat != FORMAT_NONE){
            setDatamode(AUDIO_PLAYLISTINIT); // playlist expected
            if(m_f_Log) {(void)0;}
        }
        else{
            AUDIO_INFO("unknown content found at: %s", m_lastHost);
            if(audio_unsupported)audio_unsupported("Response did not contain a recognized audio stream or playlist");
            else AUDIO_ERROR("unknown content found at: %s", m_lastHost);
            goto exit;
        }
        return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio:: initializeDecoder(){
    switch(m_codec){
        case CODEC_MP3:
            if(!MP3Decoder_AllocateBuffers()) goto exit;
            AUDIO_INFO("MP3Decoder has been initialized, free Heap: %lu bytes", ESP.getFreeHeap());
            InBuff.changeMaxBlockSize(m_frameSizeMP3);
            break;
        case CODEC_AAC:
            if(!AACDecoder_IsInit()){
                if(!AACDecoder_AllocateBuffers()) goto exit;
                AUDIO_INFO("AACDecoder has been initialized, free Heap: %lu bytes", ESP.getFreeHeap());
                InBuff.changeMaxBlockSize(InBuff.havePSRAM() ? 8191 : m_frameSizeAAC);
            }
            break;
        case CODEC_M4A:
            if(!AACDecoder_IsInit()){
                if(!AACDecoder_AllocateBuffers()) goto exit;
                AUDIO_INFO("AACDecoder has been initialized, free Heap: %lu bytes", ESP.getFreeHeap());
                InBuff.changeMaxBlockSize(InBuff.havePSRAM() ? 8191 : m_frameSizeAAC);
            }
            break;
        case CODEC_FLAC:
            if(!psramFound()){
                AUDIO_INFO("FLAC works only with PSRAM!");
                goto exit;
            }
            if(!FLACDecoder_AllocateBuffers()) goto exit;
            InBuff.changeMaxBlockSize(m_frameSizeFLAC);
            AUDIO_INFO("FLACDecoder has been initialized, free Heap: %lu bytes", ESP.getFreeHeap());
            break;
        case CODEC_WAV:
            InBuff.changeMaxBlockSize(m_frameSizeWav);
            break;
        case CODEC_OGG: {
            if (!psramFound()) { AUDIO_ERROR("Ogg playback requires PSRAM"); goto exit; }
            void* storage = ps_malloc(sizeof(OggFlacPacketReader));
            if (!storage) { AUDIO_ERROR("Ogg packet allocation failed"); goto exit; }
            m_oggFlac = new (storage) OggFlacPacketReader;
            oggBufferNow.store(0); oggBufferMin.store(0); oggPrefill.store(0);
            oggStarvations.store(0); oggRebuffers.store(0); oggDecodeMaxUs.store(0);
            oggDecodeDuty.store(0); oggFrames.store(0); oggStarving = false;
            oggRemainderFrames.store(0); oggLastRemainder.store(0);
            oggLastDecodeError.store(0); oggErrorBytesLeft.store(0);
            oggErrorPacketSize.store(0); oggErrorOffset.store(0);
            oggErrorPrefix1.store(0); oggErrorPrefix2.store(0); oggErrorCrc.store(0);
            oggStreamError.store(nullptr);
            oggChains.store(0); oggEndedBeforeError.store(false);
            oggExpectedSerial.store(0); oggPageSerial.store(0);
            oggPageSequence.store(0); oggPageFlags.store(0);
            oggActive.store(true);
            oggSessionSeen.store(true);
            oggTiming.reset();
            oggUsingTls.store(m_f_ssl);
            oggSampleRate.store(0); oggMaxBlockFrames.store(0); oggCodec.store(0); oggChannels.store(2);
            InBuff.changeMaxBlockSize(m_frameSizeFLAC);
            break;
        }
        default:
            goto exit;
            break;
    }
    return true;

    exit:
        AUDIO_ERROR("Not enough free memory to initialize the decoder: %lu bytes free", ESP.getFreeHeap());
        stopSong();
        return false;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::parseContentType(char* ct) {

    enum : int {CT_NONE, CT_MP3, CT_AAC, CT_M4A, CT_WAV, CT_OGG, CT_FLAC, CT_PLS, CT_M3U, CT_ASX,
                CT_M3U8, CT_TXT, CT_AACP};

    strlwr(ct);
    trim(ct);

    m_codec = CODEC_NONE;
    int ct_val = CT_NONE;

    if(!strcmp(ct, "audio/mpeg"))            ct_val = CT_MP3;
    else if(!strcmp(ct, "audio/mpeg3"))      ct_val = CT_MP3;
    else if(!strcmp(ct, "audio/x-mpeg"))     ct_val = CT_MP3;
    else if(!strcmp(ct, "audio/x-mpeg-3"))   ct_val = CT_MP3;
    else if(!strcmp(ct, "audio/mp3"))        ct_val = CT_MP3;

    else if(!strcmp(ct, "audio/aac"))        ct_val = CT_AAC;
    else if(!strcmp(ct, "audio/x-aac"))      ct_val = CT_AAC;
    else if(!strcmp(ct, "audio/aacp")){      ct_val = CT_AAC; if(m_playlistFormat == FORMAT_M3U8) m_f_ts = true;}
    else if(!strcmp(ct, "video/mp2t")){      ct_val = CT_AAC; m_f_ts = true;} // assume AAC transport stream
    else if(!strcmp(ct, "audio/mp4"))        ct_val = CT_M4A;
    else if(!strcmp(ct, "audio/m4a"))        ct_val = CT_M4A;
    else if(!strcmp(ct, "audio/x-m4a"))      ct_val = CT_M4A;

    else if(!strcmp(ct, "audio/wav"))        ct_val = CT_WAV;
    else if(!strcmp(ct, "audio/x-wav"))      ct_val = CT_WAV;

    else if(!strcmp(ct, "audio/flac"))       ct_val = CT_FLAC;

    else if(!strcmp(ct, "audio/scpls"))      ct_val = CT_PLS;
    else if(!strcmp(ct, "audio/x-scpls"))    ct_val = CT_PLS;
    else if(!strcmp(ct, "application/pls+xml")) ct_val = CT_PLS;
    else if(!strcmp(ct, "audio/mpegurl"))    ct_val = CT_M3U;
    else if(!strcmp(ct, "audio/x-mpegurl"))  ct_val = CT_M3U;
    else if(!strcmp(ct, "audio/ms-asf"))     ct_val = CT_ASX;
    else if(!strcmp(ct, "video/x-ms-asf"))   ct_val = CT_ASX;

    else if(!strcmp(ct, "application/ogg"))  ct_val = CT_OGG;
    else if(!strcmp(ct, "audio/opus") || !strcmp(ct, "audio/opus+ogg") || !strcmp(ct, "audio/x-opus+ogg")) ct_val = CT_OGG;
    else if(!strcmp(ct, "audio/ogg"))        ct_val = CT_OGG;
    else if(!strcmp(ct, "audio/vorbis") || !strcmp(ct, "audio/x-vorbis") ||
            !strcmp(ct, "audio/vorbis+ogg") || !strcmp(ct, "audio/x-vorbis+ogg")) ct_val = CT_OGG;
    else if(!strcmp(ct, "application/vnd.apple.mpegurl")) ct_val = CT_M3U8;
    else if(!strcmp(ct, "application/x-mpegurl")) ct_val =CT_M3U8;

    else if(!strcmp(ct, "application/octet-stream")) ct_val = CT_TXT; // ??? listen.radionomy.com/1oldies before redirection
    else if(!strcmp(ct, "text/html"))        ct_val = CT_TXT;
    else if(!strcmp(ct, "text/plain"))       ct_val = CT_TXT;

    else if(ct_val == CT_NONE){
        AUDIO_INFO("ContentType %s not supported", ct);
        if(audio_unsupported)audio_unsupported(ct);
        else AUDIO_ERROR("ContentType %s not supported", ct);
        return false; // nothing valid had been seen
    }
    else {;}

    switch(ct_val){
        case CT_MP3:
            m_codec = CODEC_MP3;
            if(m_f_Log) { (void)0; } //ok is likely mp3
            if(audio_info) audio_info("format is mp3");
            break;
        case CT_AAC:
            m_codec = CODEC_AAC;
            if(m_f_Log) { (void)0; }
            if(audio_info) audio_info("format is aac");
            break;
        case CT_M4A:
            m_codec = CODEC_M4A;
            if(m_f_Log) { (void)0; }
            if(audio_info) audio_info("format is aac");
            break;
        case CT_FLAC:
            m_codec = CODEC_FLAC;
            if(m_f_Log) { (void)0; }
            if(audio_info) audio_info("format is flac");
            break;
        case CT_WAV:
            m_codec = CODEC_WAV;
            if(m_f_Log) { (void)0; }
            if(audio_info) audio_info("format is wav");
            break;
        case CT_OGG:
            m_codec = CODEC_OGG;
            if(m_f_Log) { (void)0; }
            if(audio_info) audio_info("format is ogg");
            break;

        case CT_PLS:
            m_playlistFormat = FORMAT_PLS;
            break;
        case CT_M3U:
            m_playlistFormat = FORMAT_M3U;
            break;
        case CT_ASX:
            m_playlistFormat = FORMAT_ASX;
            break;
        case CT_M3U8:
            m_playlistFormat = FORMAT_M3U8;
            break;
        case CT_TXT: // overwrite text/plain
            if(m_expectedCodec == CODEC_OGG) m_codec = CODEC_OGG;
            if(m_expectedCodec == CODEC_AAC){ m_codec = CODEC_AAC; if(audio_info) audio_info("format is aac");}
            if(m_expectedCodec == CODEC_MP3){ m_codec = CODEC_MP3; if(audio_info) audio_info("format is mp3");}
            if(m_expectedCodec == CODEC_FLAC){ m_codec = CODEC_FLAC; if(audio_info) audio_info("format is flac");}
            if(m_expectedCodec == CODEC_M4A){ m_codec = CODEC_M4A; if(audio_info) audio_info("format is aac");}
            if(m_expectedCodec == CODEC_WAV){ m_codec = CODEC_WAV; if(audio_info) audio_info("format is wav");}

            if(m_expectedPlsFmt == FORMAT_ASX){ m_playlistFormat = FORMAT_ASX;  if(m_f_Log) (void)0;}
            if(m_expectedPlsFmt == FORMAT_M3U){ m_playlistFormat = FORMAT_M3U;  if(m_f_Log) (void)0;}
            if(m_expectedPlsFmt == FORMAT_M3U8){m_playlistFormat = FORMAT_M3U8; if(m_f_Log) (void)0;}
            if(m_expectedPlsFmt == FORMAT_PLS){ m_playlistFormat = FORMAT_PLS;  if(m_f_Log) (void)0;}
            break;
        default:
            AUDIO_INFO("%s, unsupported audio format", ct);
            return false;
            break;
    }
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::showstreamtitle(const char* ml) {
    // example for ml:
    // StreamTitle='Oliver Frank - Mega Hitmix';StreamUrl='www.radio-welle-woerthersee.at';
    // or adw_ad='true';durationMilliseconds='10135';adId='34254';insertionType='preroll';

    int16_t idx1, idx2;
    uint16_t hash = 0;

    idx1 = indexOf(ml, "StreamTitle=", 0);
    if(idx1 >= 0){                                                              // Streamtitle found
        idx2 = indexOf(ml, ";", idx1);
        char *sTit;
        if(idx2 >= 0) sTit = strndup(ml + idx1, size_t(idx2 - idx1));
        else          sTit =  strdup(ml);

        for(size_t i = 0; sTit[i]; i++) hash += sTit[i] * i + 1;

        if(m_streamTitleHash != hash){
            m_streamTitleHash = hash;
            if(audio_info) audio_info(sTit);
            uint8_t pos = 12;                                                   // remove "StreamTitle="
            if(sTit[pos] == '\'') pos++;                                        // remove leading  \'
            if(sTit[strlen(sTit) - 1] == '\'') sTit[strlen(sTit) -1] = '\0';    // remove trailing \'
            if(sTit[pos]==0xEF && sTit[pos+1] == 0xBB && sTit[pos+2] == 0xBF) pos+=3; // remove ZERO WIDTH NO-BREAK SPACE
            if(audio_showstreamtitle) audio_showstreamtitle(sTit + pos);
        }
        if(sTit) {free(sTit); sTit = NULL;}
    }
    idx1 = indexOf(ml, "StreamUrl=", 0);
    idx2 = indexOf(ml, ";", idx1);
    if(idx1 >= 0 && idx2 > idx1){                                               // StreamURL found
        uint16_t len = idx2 - idx1;
        char *sUrl;
        sUrl = strndup(ml + idx1, len + 1); sUrl[len] = '\0';

        uint16_t urlHash = 0;
        for(size_t i = 0; sUrl[i]; i++) urlHash += sUrl[i] * i + 1;
        if(m_streamUrlHash != urlHash){
            m_streamUrlHash = urlHash;
            if(audio_info) audio_info(sUrl);
        }
        if(sUrl) {free(sUrl); sUrl = NULL;}
    }

    idx1 = indexOf(ml, "adw_ad=", 0);
    if(idx1 >= 0){                                                              // Advertisement found
        idx1 = indexOf(ml, "durationMilliseconds=", 0);
        idx2 = indexOf(ml, ";", idx1);
        if(idx1 >= 0 && idx2 > idx1){
            uint16_t len = idx2 - idx1;
            char *sAdv;
            sAdv = strndup(ml + idx1, len + 1); sAdv[len] = '\0';
            if(audio_info) audio_info(sAdv);
            uint8_t pos = 21;                                                   // remove "StreamTitle="
            if(sAdv[pos] == '\'') pos++;                                        // remove leading  \'
            if(sAdv[strlen(sAdv) - 1] == '\'') sAdv[strlen(sAdv) -1] = '\0';    // remove trailing \'
            if(audio_commercial) audio_commercial(sAdv + pos);
            if(sAdv){free(sAdv); sAdv = NULL;}
        }
    }
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::showCodecParams(){
    // print Codec Parameter (mp3, aac) in audio_info()

    AUDIO_INFO("Channels: %i", getChannels());
    AUDIO_INFO("SampleRate: %lu", getSampleRate());
    AUDIO_INFO("BitsPerSample: %i", getBitsPerSample());
    if(getBitRate()) {AUDIO_INFO("BitRate: %lu", getBitRate());}
    else             {AUDIO_INFO("BitRate: N/A");}

    if(m_codec == CODEC_AAC || m_codec == CODEC_M4A){
        uint8_t answ;
        if((answ = AACGetFormat()) < 4){
            const char hf[4][8] = {"unknown", "ADTS", "ADIF", "RAW"};
            sprintf(chbuf, "AAC HeaderFormat: %s", hf[answ]);
            audio_info(chbuf);
        }
        if(answ == 1){ // ADTS Header
            const char co[2][23] = {"MPEG-4", "MPEG-2"};
            sprintf(chbuf, "AAC Codec: %s", co[AACGetID()]);
            audio_info(chbuf);
            if(AACGetProfile() <5){
                const char pr[4][23] = {"Main", "LowComplexity", "Scalable Sampling Rate", "reserved"};
                sprintf(chbuf, "AAC Profile: %s", pr[answ]);
                audio_info(chbuf);
            }
        }
    }
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::findNextSync(uint8_t* data, size_t len){
    // Mp3 and aac audio data are divided into frames. At the beginning of each frame there is a sync word.
    // The sync word is 0xFFF. This is followed by information about the structure of the frame.
    // Wav files have no frames
    // Return: 0 the synchronous word was found at position 0
    //         > 0 is the offset to the next sync word
    //         -1 the sync word was not found within the block with the length len

    int nextSync;
    static uint32_t swnf = 0;
    if(m_codec == CODEC_WAV)  {
        m_f_playing = true; nextSync = 0;
    }
    if(m_codec == CODEC_MP3) {
        nextSync = MP3FindSyncWord(data, len);
    }
    if(m_codec == CODEC_AAC) {
        nextSync = AACFindSyncWord(data, len);
    }
    if(m_codec == CODEC_M4A) {
        const int status = AACSetRawBlockParams(0, m_m4aAacChannels, m_m4aAacRate, 1);
        if(status != ERR_AAC_NONE) {
            AUDIO_ERROR("Could not configure raw M4A AAC decoder");
            stopSong();
            return 0;
        }
        m_f_playing = true; nextSync = 0;
    }
    if(m_codec == CODEC_FLAC) {
        FLACSetRawBlockParams(m_flacNumChannels,   m_flacSampleRate,
                              m_flacBitsPerSample, m_flacTotalSamplesInStream, m_audioDataSize);
        nextSync = FLACFindSyncWord(data, len);
    }
    if(m_codec == CODEC_OGG_FLAC) {
        FLACSetRawBlockParams(m_flacNumChannels,   m_flacSampleRate,
                              m_flacBitsPerSample, m_flacTotalSamplesInStream, m_audioDataSize);
        nextSync = FLACFindSyncWord(data, len);
    }
    if(nextSync == -1) {
         if(audio_info && swnf == 0) audio_info("syncword not found");
         if(m_codec == CODEC_OGG_FLAC){
             nextSync = len;
         }
         else {
             swnf++; // syncword not found counter, can be multimediadata
         }
     }
     if (nextSync == 0){
         if(audio_info && swnf>0){
             sprintf(chbuf, "syncword not found %lu times", swnf);
             audio_info(chbuf);
             swnf = 0;
         }
         else {
             if(audio_info) audio_info("syncword found at pos 0");
         }
     }
     if(nextSync > 0){
         AUDIO_INFO("syncword found at pos %i", nextSync);
     }
     return nextSync;
}
//---------------------------------------------------------------------------------------------------------------------
int Audio::sendBytes(uint8_t* data, size_t len) {
    // Live streams enter sendBytes directly, unlike local/web-file headers.
    if (m_codec == CODEC_OGG) return read_OGG_Header(data, len);
    if (m_codec == CODEC_OGG_FLAC) return sendOggFlacBytes(data, len);
    if (m_codec == CODEC_OGG_OPUS) return sendOggOpusBytes(data, len);
    int bytesLeft;
    static bool f_setDecodeParamsOnce = true;
    int nextSync = 0;
    if(!m_f_playing) {
        f_setDecodeParamsOnce = true;
        nextSync = findNextSync(data, len);
        if(nextSync == 0 && m_f_running) { m_f_playing = true;}
        return nextSync;
    }
    // m_f_playing is true at this pos
    bytesLeft = len;
    int ret = 0;
    int bytesDecoded = 0;

    switch(m_codec){
        case CODEC_WAV:      memmove(m_outBuff, data , len); //copy len data in outbuff and set validsamples and bytesdecoded=len
                             if(getBitsPerSample() == 16) m_validSamples = len / (2 * getChannels());
                             if(getBitsPerSample() == 8 ) m_validSamples = len / 2;
                             bytesLeft = 0; break;
        case CODEC_MP3:      ret = MP3Decode(data, &bytesLeft, m_outBuff, 0); break;
        case CODEC_AAC:      ret = AACDecode(data, &bytesLeft, m_outBuff);    break;
        case CODEC_M4A:      ret = AACDecode(data, &bytesLeft, m_outBuff);    break;
        case CODEC_FLAC:     ret = decodeFlacPcm(data, &bytesLeft);   break;
        case CODEC_OGG_FLAC: ret = decodeFlacPcm(data, &bytesLeft);   break; // FLAC webstream wrapped in OGG
        default: {(void)0; stopSong();}
    }

    bytesDecoded = len - bytesLeft;
    const bool aac = m_codec == CODEC_AAC || m_codec == CODEC_M4A;
    if(aac && ret==ERR_AAC_OUT_OF_MEMORY){
        AUDIO_ERROR("AAC decoder allocation failed");
        stopSong();
        return 0;
    }
    if(aac) {
        if(ret == ERR_AAC_INDATA_UNDERFLOW && len < InBuff.getMaxBlockSize()) return 0;
        if(ret == ERR_AAC_NONE && !AACGetOutputSamps() && bytesDecoded > 0) return bytesDecoded;
    }
    if(bytesDecoded == 0 && ret == 0){ // unlikely framesize
            if(audio_info) audio_info("framesize is 0, start decoding again");
            m_f_playing = false; // seek for new syncword
        // we're here because there was a wrong sync word
        // so skip two sync bytes and seek for next
        return 1;
    }
    if(m_codec==CODEC_AAC && ret < 0) {
        aacDecodeErrors.fetch_add(1);
        // Keep already queued audio. Reset decoder state after a rejected frame
        // and resync only when no complete ADTS frame was consumed.
        if(++m_aacDecodeErrorStreak >= 8 ||
           (m_aacDecodeErrorStreak == 1 && AACFlushCodec() != ERR_AAC_NONE)) {
            AUDIO_ERROR("AAC decoder could not recover after frame errors");
            stopSong();
            return 0;
        }
        if(m_aacDecodeErrorStreak == 1) {
            aacResets.fetch_add(1);
            printDecodeError(ret);
        }
        if(!bytesDecoded) m_f_playing = false;
        return bytesDecoded ? bytesDecoded : 1;
    }
    if(ret < 0) { // Error, skip the frame...
        if(m_f_Log) if(m_codec == CODEC_M4A){(void)0; return 1;}
        i2s_zero_dma_buffer((i2s_port_t)m_i2s_num);
        if(!getChannels() && (ret == -2)) {
             ; // suppress errorcode MAINDATA_UNDERFLOW
        }
        else {
            printDecodeError(ret);
            m_f_playing = false; // seek for new syncword
        }
        if(!bytesDecoded) bytesDecoded = 2;
        return bytesDecoded;
    }
    else{  // ret>=0
        if(f_setDecodeParamsOnce){
            f_setDecodeParamsOnce = false;
            m_PlayingStartTime = millis();

            if(m_codec == CODEC_MP3){
                setChannels(MP3GetChannels());
                setSampleRate(MP3GetSampRate());
                setBitsPerSample(MP3GetBitsPerSample());
                setBitrate(MP3GetBitrate());
            }
            if(m_codec == CODEC_AAC || m_codec == CODEC_M4A){
                setChannels(AACGetChannels());
                if(!setSampleRate(AACGetSampRate()) || !setBitsPerSample(AACGetBitsPerSample())) {
                    AUDIO_ERROR("AAC I2S clock or PCM configuration failed");
                    stopSong();
                    return bytesDecoded;
                }
                setBitrate(AACGetBitrate());
            }
            if(m_codec == CODEC_FLAC || m_codec == CODEC_OGG_FLAC){
                setChannels(FLACGetChannels());
                if(!setSampleRate(FLACGetSampRate()) || !setBitsPerSample(FLACGetBitsPerSample())) {
                    if(audio_error) audio_error("FLAC I2S clock or PCM configuration failed");
                    stopSong();return bytesDecoded;
                }
                setBitrate(FLACGetBitRate());
            }
            showCodecParams();
        }
        if(m_codec == CODEC_MP3){
            m_validSamples = MP3GetOutputSamps() / getChannels();
        }
        if((m_codec == CODEC_AAC) || (m_codec == CODEC_M4A)){
            m_aacDecodeErrorStreak = 0;
            const bool sbrActive = AACGetSBR();
            const bool psActive = AACGetParametricStereo();
            if(m_aacSbrActive != sbrActive || m_aacPsActive != psActive){
                m_aacSbrActive = sbrActive;
                m_aacPsActive = psActive;
                if(audio_info) audio_info(psActive ? "format is aacs" : sbrActive ? "format is aac+" : "format is aac");
            }
            // SBR may appear after the first frame; follow the decoded PCM rate.
            if(getSampleRate() != (uint32_t)AACGetSampRate()){
                aacRateChanges.fetch_add(1);
                if(!setSampleRate(AACGetSampRate())) {
                    AUDIO_ERROR("AAC I2S clock update failed");
                    stopSong();
                    return bytesDecoded;
                }
            }
            if(getChannels() != AACGetChannels()){
                setChannels(AACGetChannels());
            }
            m_validSamples = AACGetOutputSamps() / getChannels();
        }
        if((m_codec == CODEC_FLAC) || (m_codec == CODEC_OGG_FLAC)){
            m_validSamples = FLACGetOutputSamps() / getChannels();
        }
    }
    compute_audioCurrentTime(bytesDecoded);
    // PCM WAV's 8-bit path packs two samples into each output-buffer word.
    const uint32_t bitrateFrames = m_codec == CODEC_WAV ?
        uint32_t(bytesDecoded) / (getChannels() * (getBitsPerSample() / 8)) : m_validSamples;
    measureLiveBitrate(bytesDecoded, bitrateFrames);

    // HLS bypasses the normal content-type/header callbacks. Announce playback
    // only after decoded PCM exists, once per HLS session (not per segment).
    if(m_hls && !m_hls->playbackStarted && m_codec==CODEC_AAC && bitrateFrames && m_f_running) {
        m_hls->playbackStarted=true;
        if(audio_info) {
            audio_info(m_aacPsActive ? "format is aacs" : m_aacSbrActive ? "format is aac+" : "format is aac");
            showCodecParams();
            audio_info("HLS playback started");
        }
    }

    if(!processExternalPcm()) return bytesDecoded;
    while(m_validSamples) {
        playChunk();
    }
    return bytesDecoded;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::compute_audioCurrentTime(int bd) {
    static uint16_t loop_counter = 0;
    static int old_bitrate = 0;
    static uint64_t sum_bitrate = 0;
    static boolean f_CBR = true; // constant bitrate

    if(m_codec == CODEC_MP3) {setBitrate(MP3GetBitrate()) ;} // if not CBR, bitrate can be changed
    if(m_codec == CODEC_M4A) {setBitrate(AACGetBitrate()) ;} // if not CBR, bitrate can be changed
    if(m_codec == CODEC_AAC) {setBitrate(AACGetBitrate()) ;} // if not CBR, bitrate can be changed
    if(m_codec == CODEC_FLAC){setBitrate(FLACGetBitRate());} // if not CBR, bitrate can be changed
    if(!getBitRate()) return;

    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(m_avr_bitrate == 0) { // first time
        loop_counter = 0;
        old_bitrate = 0;
        sum_bitrate = 0;
        f_CBR = true;
        m_avr_bitrate = getBitRate();
        old_bitrate = getBitRate();
    }
    if(!m_avr_bitrate) return;
    //- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

    if(loop_counter < 1000) loop_counter ++;

    if((old_bitrate != getBitRate()) && f_CBR) {
        if(audio_info) audio_info("VBR recognized, audioFileDuration is estimated");
        f_CBR = false; // variable bitrate
    }
    old_bitrate = getBitRate();

    if(!f_CBR) {
        if(loop_counter > 20 && loop_counter < 200) {
            // if VBR: m_avr_bitrate is average of the first values of m_bitrate
            sum_bitrate += getBitRate();
            m_avr_bitrate = sum_bitrate / (loop_counter - 20);
            if(loop_counter == 199 && m_resumeFilePos){
                const uint64_t start = uint64_t(m_audioDataStart) + inBufferFilled();
                const uint32_t pos = getFilePos();
                m_audioCurrentTime = pos > start ? 8.0f * (pos - start) / m_avr_bitrate : 0;
            }
        }
    }
    else {
        if(loop_counter == 2){
            m_avr_bitrate = getBitRate();
            if(m_resumeFilePos){  // if connecttoFS() is called with resumeFilePos != 0
                const uint64_t start = uint64_t(m_audioDataStart) + inBufferFilled();
                const uint32_t pos = getFilePos();
                m_audioCurrentTime = pos > start ? 8.0f * (pos - start) / m_avr_bitrate : 0;
            }
        }
    }
    m_audioCurrentTime += ((float)bd / m_avr_bitrate) * 8;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::printDecodeError(int r) {
    const char *e;

    if(m_codec == CODEC_MP3){
        switch(r){
            case ERR_MP3_NONE:                              e = "NONE";                             break;
            case ERR_MP3_INDATA_UNDERFLOW:                  e = "INDATA_UNDERFLOW";                 break;
            case ERR_MP3_MAINDATA_UNDERFLOW:                e = "MAINDATA_UNDERFLOW";               break;
            case ERR_MP3_FREE_BITRATE_SYNC:                 e = "FREE_BITRATE_SYNC";                break;
            case ERR_MP3_OUT_OF_MEMORY:                     e = "OUT_OF_MEMORY";                    break;
            case ERR_MP3_NULL_POINTER:                      e = "NULL_POINTER";                     break;
            case ERR_MP3_INVALID_FRAMEHEADER:               e = "INVALID_FRAMEHEADER";              break;
            case ERR_MP3_INVALID_SIDEINFO:                  e = "INVALID_SIDEINFO";                 break;
            case ERR_MP3_INVALID_SCALEFACT:                 e = "INVALID_SCALEFACT";                break;
            case ERR_MP3_INVALID_HUFFCODES:                 e = "INVALID_HUFFCODES";                break;
            case ERR_MP3_INVALID_DEQUANTIZE:                e = "INVALID_DEQUANTIZE";               break;
            case ERR_MP3_INVALID_IMDCT:                     e = "INVALID_IMDCT";                    break;
            case ERR_MP3_INVALID_SUBBAND:                   e = "INVALID_SUBBAND";                  break;
            default: e = "ERR_UNKNOWN";
        }
        AUDIO_INFO("MP3 decode error %d : %s", r, e);
     }
    if(m_codec == CODEC_AAC){
        switch(r){
            case ERR_AAC_NONE:                              e = "NONE";                             break;
            case ERR_AAC_INDATA_UNDERFLOW:                  e = "INDATA_UNDERFLOW";                 break;
            case ERR_AAC_NULL_POINTER:                      e = "NULL_POINTER";                     break;
            case ERR_AAC_INVALID_ADTS_HEADER:               e = "INVALID_ADTS_HEADER";              break;
            case ERR_AAC_INVALID_FRAME:                     e = "INVALID_FRAME";                    break;
            case ERR_AAC_NCHANS_TOO_HIGH:                   e = "NCHANS_TOO_HIGH";                  break;
            case ERR_AAC_RAWBLOCK_PARAMS:                   e = "RAWBLOCK_PARAMS";                  break;
            default: e = "ERR_UNKNOWN";
        }
        AUDIO_INFO("AAC decode error %d : %s", r, e);
    }
    if(m_codec == CODEC_FLAC){
        switch(r){
            case ERR_FLAC_NONE:                             e = "NONE";                             break;
            case ERR_FLAC_BLOCKSIZE_TOO_BIG:                e = "BLOCKSIZE TOO BIG";                break;
            case ERR_FLAC_RESERVED_BLOCKSIZE_UNSUPPORTED:   e = "Reserved Blocksize unsupported";   break;
            case ERR_FLAC_SYNC_CODE_NOT_FOUND:              e = "SYNC CODE NOT FOUND";              break;
            case ERR_FLAC_UNKNOWN_CHANNEL_ASSIGNMENT:       e = "UNKNOWN CHANNEL ASSIGNMENT";       break;
            case ERR_FLAC_RESERVED_CHANNEL_ASSIGNMENT:      e = "RESERVED CHANNEL ASSIGNMENT";      break;
            case ERR_FLAC_RESERVED_SUB_TYPE:                e = "RESERVED SUB TYPE";                break;
            case ERR_FLAC_PREORDER_TOO_BIG:                 e = "PREORDER TOO BIG";                 break;
            case ERR_FLAC_RESERVED_RESIDUAL_CODING:         e = "RESERVED RESIDUAL CODING";         break;
            case ERR_FLAC_WRONG_RICE_PARTITION_NR:          e = "WRONG RICE PARTITION NR";          break;
            case ERR_FLAC_BITS_PER_SAMPLE_TOO_BIG:          e = "BITS PER SAMPLE > 24 OR WRONG PCM PATH";             break;
            case ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN:          e = "BITS PER SAMPLE UNKNOWN";          break;
            case ERR_FLAC_INPUT_UNDERFLOW:                  e = "FLAC INPUT UNDERFLOW";             break;
            case ERR_FLAC_ALLOCATION_FAILED:                e = "FLAC SAMPLE ALLOCATION FAILED";    break;
            case ERR_FLAC_SAMPLE_RATE_UNSUPPORTED:          e = "FLAC SAMPLE RATE UNSUPPORTED OR INCONSISTENT"; break;
            case ERR_FLAC_PREDICTION_OVERFLOW:              e = "FLAC PREDICTION OVERFLOW";          break;
            default: e = "ERR_UNKNOWN";
        }
        AUDIO_INFO("FLAC decode error %d : %s", r, e);
    }
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setPinout(uint8_t BCLK, uint8_t LRC, uint8_t DOUT, int8_t DIN, int8_t MCK) {
    m_pin_config.bck_io_num   = BCLK;
    m_pin_config.ws_io_num    = LRC; //  wclk
    m_pin_config.data_out_num = DOUT;
    m_pin_config.data_in_num  = DIN;
#if(ESP_IDF_VERSION_MAJOR >= 4 && ESP_IDF_VERSION_MINOR >= 4) || defined(ESP_ARDUINO_3)
    m_pin_config.mck_io_num   = MCK;
#endif
    const esp_err_t result = i2s_set_pin((i2s_port_t) m_i2s_num, &m_pin_config);
    return (result == ESP_OK);
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getFileSize() {
    if(!audiofile) return 0;
    uint32_t s = audiofile.size();
    return s;
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getFilePos() {
    if(!audiofile) return 0;
    uint32_t p = audiofile.position();
    return p;
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getAudioDataStartPos() {
    if(!audiofile) return 0;
    return m_audioDataStart;
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getAudioFileDuration() {
    if(getDatamode() == AUDIO_LOCALFILE) {if(!audiofile) return 0;}
    if(m_streamType == ST_WEBFILE)   {if(!m_contentlength) return 0;}

    if (m_avr_bitrate && (m_codec == CODEC_MP3 || m_codec == CODEC_WAV ||
                          m_codec == CODEC_M4A || m_codec == CODEC_AAC))
        m_audioFileDuration = (uint64_t(m_audioDataSize) * 8u) / m_avr_bitrate;
    else if(                 m_codec == CODEC_FLAC)  m_audioFileDuration = FLACGetAudioFileDuration();
    else return 0;
    return m_audioFileDuration;
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getAudioCurrentTime() {  // return current time in seconds
    return (uint32_t) m_audioCurrentTime;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setAudioPlayPosition(uint16_t sec){
    // Jump to an absolute position in time within an audio file
    // e.g. setAudioPlayPosition(300) sets the pointer at pos 5 min
    // works only with format mp3 or wav
    if(m_codec == CODEC_M4A)  return false;
    if(sec > getAudioFileDuration()) sec = getAudioFileDuration();
    uint32_t filepos = m_audioDataStart + (m_avr_bitrate * sec / 8);

    return setFilePos(filepos);
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::getTotalPlayingTime() {
    // Is set to zero by a connectToXXX() and starts as soon as the first audio data is available,
    // the time counting is not interrupted by a 'pause / resume' and is not reset by a fileloop
    return millis() - m_PlayingStartTime;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setTimeOffset(int sec){
    // fast forward or rewind the current position in seconds
    // audiosource must be a mp3, aac or wav file

    if(!audiofile || !m_avr_bitrate) return false;

    uint32_t oneSec  = m_avr_bitrate / 8;                   // bytes decoded in one sec
    int32_t  offset  = oneSec * sec;                        // bytes to be wind/rewind
    uint32_t startAB = m_audioDataStart;                    // audioblock begin
    uint32_t endAB   = m_audioDataStart + m_audioDataSize;  // audioblock end

    if(m_codec == CODEC_MP3 || m_codec == CODEC_AAC || m_codec == CODEC_WAV || m_codec == CODEC_FLAC){
        int32_t pos = getFilePos();
        pos += offset;
        if(pos <  (int32_t)startAB) pos = startAB;
        if(pos >= (int32_t)endAB)   pos = endAB;
        setFilePos(pos);
        return true;
    }
    return false;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setFilePos(uint32_t pos) {
    if(!audiofile) return false;
//    if(!m_avr_bitrate) return false;
    if(m_codec == CODEC_M4A) return false;
    if(pos < m_audioDataStart) pos = m_audioDataStart;
    if(m_codec == CODEC_WAV) {while((pos % 4) != 0) pos++;}
    if(!audiofile.seek(pos)) return false;
    m_f_playing = false;
    m_validSamples = m_curSample = 0;
    i2s_zero_dma_buffer((i2s_port_t)m_i2s_num);
    if(m_codec == CODEC_MP3) MP3Decoder_ClearBuffer();
    if(m_codec == CODEC_FLAC) FLACDecoderReset();
    InBuff.resetBuffer();
    if (m_codec == CODEC_FLAC && m_audioDataSize)
        m_audioCurrentTime = float(pos - m_audioDataStart) / m_audioDataSize * getAudioFileDuration();
    else if (m_avr_bitrate)
        m_audioCurrentTime = 8.0f * (pos - m_audioDataStart) / m_avr_bitrate;
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::audioFileSeek(const float speed) {
    // 0.5 is half speed
    // 1.0 is normal speed
    // 1.5 is one and half speed
    if((speed > 1.5f) || (speed < 0.25f)) return false;

    uint32_t srate = getSampleRate() * speed;
    i2s_set_sample_rates((i2s_port_t)m_i2s_num, srate);
    return true;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setSampleRate(uint32_t sampRate) {
    if(!sampRate) sampRate = 16000; // fuse, if there is no value -> set default #209
    if(i2s_set_sample_rates((i2s_port_t)m_i2s_num,sampRate)!=ESP_OK) return false;
    m_sampleRate = sampRate;
    i2sRateHz.store(sampRate);
    m_i2s_config.sample_rate=sampRate;
    m_graphicEq.update(sampRate);
    return true;
}
// Atomic snapshots for the web task; 32-bit slots carry the 24-bit path.
uint32_t Audio::getPlaybackSampleRate() const {return i2sRateHz.load();}
uint8_t Audio::getPlaybackBitDepth() const {return i2sSlotBits.load()==32?24:16;}
uint32_t Audio::getSampleRate(){
    return m_sampleRate;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setBitsPerSample(int bits) {
    if(bits!=8 && bits!=16 && bits!=24) return false;
    if(bits==24 && !m_outBuff24) {
        m_outBuff24=static_cast<int32_t*>(heap_caps_malloc(2048*2*sizeof(int32_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        if(!m_outBuff24) return false;
        widePcmBytes.store(2048*2*sizeof(int32_t));
    }
    if(!configureI2SWidth(bits==24)) {
        if(!m_i2sWide && m_outBuff24){heap_caps_free(m_outBuff24);m_outBuff24=nullptr;widePcmBytes.store(0);}
        m_f_running=false;m_validSamples=0;
        if(audio_error) audio_error("I2S slot-width configuration failed");
        return false;
    }
    if(bits!=24 && m_outBuff24){heap_caps_free(m_outBuff24);m_outBuff24=nullptr;widePcmBytes.store(0);}
    m_bitsPerSample=bits;return true;
}

uint8_t Audio::getBitsPerSample(){
    return m_bitsPerSample;
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setChannels(int ch) {
    if((ch < 1) || (ch > 2)) return false;
    m_channels = ch;
    return true;
}
uint8_t Audio::getChannels(){
    if (m_channels == 0) {    // this should not happen! #209
        m_channels = 2;
    }
    return m_channels;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::resetLiveBitrate() {
    m_liveBitrateBytes=0; m_liveBitrateFrames=0;
    m_liveBitrateRate=0; m_liveBitrateLastMs=0;
    m_liveBitrateLastKbps=UINT32_MAX;
}
void Audio::measureLiveBitrate(size_t bytes, uint32_t frames) {
    const uint32_t rate=getSampleRate();
    if(!rate) return;
    const uint32_t now=millis();
    if(m_liveBitrateRate!=rate) {
        resetLiveBitrate();
        m_liveBitrateRate=rate;
        m_liveBitrateLastMs=now;
    }
    m_liveBitrateBytes+=bytes;
    m_liveBitrateFrames+=frames;
    if(uint32_t(now-m_liveBitrateLastMs)<3000 || !m_liveBitrateFrames) return;
    // Compressed audio bytes / decoded duration: network bursts, ICY metadata,
    // Ogg headers and HTTP/TLS overhead never inflate the displayed bitrate.
    const uint32_t measured=uint32_t((m_liveBitrateBytes*8*rate + m_liveBitrateFrames/2)/m_liveBitrateFrames);
    const uint32_t kbps=measured/1000;
    m_liveBitrateBytes=0; m_liveBitrateFrames=0;
    m_liveBitrateLastMs=now;
    if(kbps==m_liveBitrateLastKbps) return;
    m_liveBitrateLastKbps=kbps;
    if(audio_bitrate) {
        char value[16];
        snprintf(value,sizeof(value),"%lu",static_cast<unsigned long>(measured));
        audio_bitrate(value);
    }
}
//---------------------------------------------------------------------------------------------------------------------
bool Audio::setBitrate(int br){
    m_bitRate = br;
    if(br)return true;
    return false;
}
uint32_t Audio::getBitRate(bool avg){
    if (avg)
        return m_avr_bitrate;
    return m_bitRate;
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setI2SCommFMT_LSB(bool commFMT) {
    // false: I2S communication format is by default I2S_COMM_FORMAT_I2S_MSB, right->left (AC101, PCM5102A)
    // true:  changed to I2S_COMM_FORMAT_I2S_LSB for some DACs (PT8211)
    //        Japanese or called LSBJ (Least Significant Bit Justified) format

    if (commFMT) {
        if(m_f_Log) (void)0;

        #if ESP_ARDUINO_VERSION_MAJOR >= 2
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_STAND_MSB); // v >= 2.0.0
        #else
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_LSB);
        #endif

    }
    else {
        if(m_f_Log) (void)0;

        #if ESP_ARDUINO_VERSION_MAJOR >= 2
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_STAND_I2S); // vers >= 2.0.0
        #else
            m_i2s_config.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB);
        #endif

    }
    AUDIO_INFO("commFMT = %i", m_i2s_config.communication_format);
    i2s_driver_uninstall((i2s_port_t)m_i2s_num);
    i2s_driver_install  ((i2s_port_t)m_i2s_num, &m_i2s_config, 0, NULL);
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::prepareSample(int16_t sample[2]) {
    if (getBitsPerSample() == 8) { // Upsample from unsigned 8 bits to signed 16 bits
        sample[LEFTCHANNEL]  = ((sample[LEFTCHANNEL]  & 0xff) -128) << 8;
        sample[RIGHTCHANNEL] = ((sample[RIGHTCHANNEL] & 0xff) -128) << 8;
    }

    m_graphicEq.process(sample);
    // Shared post-EQ balance for playback and metering, before master volume.
    sample[LEFTCHANNEL] = AudioSignal::balance(sample[LEFTCHANNEL], m_balance, true);
    sample[RIGHTCHANNEL] = AudioSignal::balance(sample[RIGHTCHANNEL], m_balance, false);
    //-------------------------------------------
#if DSP_MODEL!=DSP_SSD1322
    _computeVUlevel(sample);
#endif // SSD1322 uses only the selected RMS VU / FFT analysis.
    uint32_t s32 = Gain(sample); // vosample2lume;

    if(m_f_internalDAC) {
        s32 += 0x80008000;
    }
    return s32;
}

bool Audio::playSample(int16_t sample[2]) {
    const uint32_t s32 = prepareSample(sample);
    m_i2s_bytesWritten = 0;
    esp_err_t err = i2s_write((i2s_port_t) m_i2s_num, (const char*) &s32, sizeof(uint32_t), &m_i2s_bytesWritten, 100);
    if(err != ESP_OK) {
        if (m_oggFlac) oggTiming.i2sFailures.fetch_add(1);
        return false;
    }
    if(m_i2s_bytesWritten < 4) {
        if (m_oggFlac) oggTiming.i2sFailures.fetch_add(1);
        (void)0; // increase waitingtime or outputbuffer
        return false;
    }
    meterSample(sample);
    return true;
}

void Audio::meterSample(const int16_t sample[2]) {
    #if DSP_MODEL==DSP_SSD1322
    if (config.store.vumeter) {
        // Observe the same post-EQ/balance samples sent to master volume.
        vuTap.push(sample[LEFTCHANNEL], sample[RIGHTCHANNEL],
                   getSampleRate(), vuSamples);
    } else {
        vuTap.reset();
    }
    #else
    (void)sample;
    #endif
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setGraphicEq(uint64_t settings) {
    m_graphicEq.request(settings); // Atomic target only; DSP changes on the audio thread.
}
void Audio::setTone(int8_t low, int8_t middle, int8_t high) {
    // Compatibility for callers of the old three-control API.
    const int8_t gains[GraphicEq::BANDS] = {low, low, low, middle, middle, middle, high, high, high};
    m_graphicEq.requestBands(gains);
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::forceMono(bool m) { // #100 mono option
    m_f_forceMono = m; // false stereo, true mono
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setBalance(int8_t bal){ // bal -16...16
    if(bal < -16) bal = -16;
    if(bal >  16) bal =  16;
    m_balance = constrain(bal, -16, 16);
}
//---------------------------------------------------------------------------------------------------------------------
void Audio::setVolume(uint8_t vol) {
    if (vol > 254) vol = 254;
    if (vol == m_vol) return;
    m_volumeGain = AudioSignal::masterGain(vol);
    m_vol = vol;
}
//---------------------------------------------------------------------------------------------------------------------
uint8_t Audio::getVolume() {
    return m_vol;
}
//---------------------------------------------------------------------------------------------------------------------
uint8_t Audio::getI2sPort() {
    return m_i2s_num;
}
//---------------------------------------------------------------------------------------------------------------------
int32_t Audio::Gain(int16_t s[2]) {
    // Balance has already been applied before the metering tap.
    return static_cast<int32_t>(AudioSignal::volume(s[LEFTCHANNEL], s[RIGHTCHANNEL], m_volumeGain));
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::inBufferFilled() {
    // current audio input buffer fillsize in bytes
    return InBuff.bufferFilled();
}
//---------------------------------------------------------------------------------------------------------------------
uint32_t Audio::inBufferFree() {
    // current audio input buffer free space in bytes
    return InBuff.freeSpace();
}
//---------------------------------------------------------------------------------------------------------------------
//            ***     D i g i t a l   b i q u a d r a t i c     f i l t e r     ***
//---------------------------------------------------------------------------------------------------------------------
//    AAC - T R A N S P O R T S T R E A M
//----------------------------------------------------------------------------------------------------------------------
bool Audio::ts_parsePacket(uint8_t* packet, uint8_t* packetStart, uint8_t* packetLength) {

    const uint8_t TS_PACKET_SIZE = 188;
    const uint8_t PAYLOAD_SIZE = 184;
    const uint8_t PID_ARRAY_LEN = 4;
    (void)PAYLOAD_SIZE;
    typedef struct{
        int number= 0;
        int pids[PID_ARRAY_LEN];
    } pid_array;

    static pid_array pidsOfPMT;
    static int PES_DataLength = 0;
    static int pidOfAAC = 0;

    if(packet == NULL){
        if(m_f_Log) (void)0;
        for(int i = 0; i < PID_ARRAY_LEN; i++) pidsOfPMT.pids[i] = 0;
        PES_DataLength = 0;
        pidOfAAC = 0;
        return true;
    }

    // --------------------------------------------------------------------------------------------------------
    // 0. Byte SyncByte  | 0 | 1 | 0 | 0 | 0 | 1 | 1 | 1 | always bit pattern of 0x47
    //---------------------------------------------------------------------------------------------------------
    // 1. Byte           |PUSI|TP|   |PID|PID|PID|PID|PID|
    //---------------------------------------------------------------------------------------------------------
    // 2. Byte           |PID|PID|PID|PID|PID|PID|PID|PID|
    //---------------------------------------------------------------------------------------------------------
    // 3. Byte           |TSC|TSC|AFC|ADC|CC |CC |CC |CC |
    //---------------------------------------------------------------------------------------------------------
    // 4.-187. Byte      |Payload data if AFC==01 or 11  |
    //---------------------------------------------------------------------------------------------------------

    // PUSI Payload unit start indicator, set when this packet contains the first byte of a new payload unit.
    //      The first byte of the payload will indicate where this new payload unit starts.
    // TP   Transport priority, set when the current packet has a higher priority than other packets with the same PID.
    // PID  Packet Identifier, describing the payload data.
    // TSC  Transport scrambling control, '00' = Not scrambled.
    // AFC  Adaptation field control, 01 – no adaptation field, payload only, 10 – adaptation field only, no payload,
    //                                11 – adaptation field followed by payload, 00 – RESERVED for future use
    // CC   Continuity counter, Sequence number of payload packets (0x00 to 0x0F) within each stream (except PID 8191)

    if(packet[0] != 0x47) {
        stopSong();
        return false;
    }
    int PID = (packet[1] & 0x1F) << 8 | (packet[2] & 0xFF);
    if(m_f_Log) (void)0;
    int PUSI = (packet[1] & 0x40) >> 6;
    if(m_f_Log) (void)0;
    int AFC = (packet[3] & 0x30) >> 4;
    if(m_f_Log) (void)0;

    int AFL = -1;
    if((AFC & 0b10) == 0b10) {  // AFC '11' Adaptation Field followed
        AFL = packet[4] & 0xFF; // Adaptation Field Length
        if(m_f_Log) (void)0;
    }
    int PLS = PUSI ? 5 : 4;     // PayLoadStart, Payload Unit Start Indicator

    if(PID == 0) {
        // Program Association Table (PAT) - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        if(m_f_Log)  (void)0;
        pidsOfPMT.number = 0;
        pidOfAAC = 0;
        int startOfProgramNums = 8;
        int lengthOfPATValue = 4;
        int sectionLength = ((packet[PLS + 1] & 0x0F) << 8) | (packet[PLS + 2] & 0xFF);
        if(m_f_Log) (void)0;
        int program_number, program_map_PID;
        (void)program_number;
        int indexOfPids = 0;
        for(int i = startOfProgramNums; i <= sectionLength; i += lengthOfPATValue) {
            program_number = ((packet[PLS + i] & 0xFF) << 8) | (packet[PLS + i + 1] & 0xFF);
            program_map_PID = ((packet[PLS + i + 2] & 0x1F) << 8) | (packet[PLS + i + 3] & 0xFF);
            if(m_f_Log) (void)0;
            pidsOfPMT.pids[indexOfPids++] = program_map_PID;
        }
        pidsOfPMT.number = indexOfPids;
        *packetStart = 0;
        *packetLength = 0;
        return true;

    }
    else if(PID == pidOfAAC) {
        if(m_f_Log) (void)0;
        uint8_t posOfPacketStart = 4;
        if(AFL >= 0) {posOfPacketStart = 5 + AFL;
        if(m_f_Log) (void)0;}
        // Packetized Elementary Stream (PES) - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        if (PES_DataLength > 0) {
            *packetStart    = posOfPacketStart;
            *packetLength   = TS_PACKET_SIZE - posOfPacketStart;
            PES_DataLength -= TS_PACKET_SIZE - posOfPacketStart;
            return true;
        }
        else{
            int firstByte  = packet[posOfPacketStart] & 0xFF;
            int secondByte = packet[posOfPacketStart + 1] & 0xFF;
            int thirdByte  = packet[posOfPacketStart + 2] & 0xFF;
            if(m_f_Log) (void)0;
            if(firstByte == 0x00 && secondByte == 0x00 && thirdByte == 0x01) { // Packet start code prefix
                // PES
                uint8_t StreamID = packet[posOfPacketStart + 3] & 0xFF;
                if(StreamID >= 0xC0 && StreamID <= 0xDF) {;} // okay ist audio stream
                if(StreamID >= 0xE0 && StreamID <= 0xEF) {(void)0; return false;}
                const uint8_t posOfPacketLengthLatterHalf = 5;
                int PES_PacketLength =
                    ((packet[posOfPacketStart + 4] & 0xFF) << 8) + (packet[posOfPacketStart + 5] & 0xFF);
                if(m_f_Log) (void)0;
                PES_DataLength = PES_PacketLength;
                int posOfHeaderLength = 8;
                int PESRemainingHeaderLength = packet[posOfPacketStart + posOfHeaderLength] & 0xFF;
                if(m_f_Log) (void)0;
                int startOfData = posOfHeaderLength + PESRemainingHeaderLength + 1;
                if(m_f_Log) (void)0;
                *packetStart = posOfPacketStart + startOfData;
                *packetLength = TS_PACKET_SIZE - posOfPacketStart - startOfData;
                PES_DataLength -= (TS_PACKET_SIZE - posOfPacketStart) - (posOfPacketLengthLatterHalf + 1);
                return true;
            }
        }
        *packetStart = 0;
        *packetLength = 0;
        if(m_f_Log) (void)0;
        return false;
    }
    else if(pidsOfPMT.number) {
        //  Program Map Table (PMT) - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
        for(int i = 0; i < pidsOfPMT.number; i++) {
            if(PID == pidsOfPMT.pids[i]) {
                if(m_f_Log) (void)0;
                int staticLengthOfPMT = 12;
                int sectionLength = ((packet[PLS + 1] & 0x0F) << 8) | (packet[PLS + 2] & 0xFF);
                if(m_f_Log) (void)0;
                int programInfoLength = ((packet[PLS + 10] & 0x0F) << 8) | (packet[PLS + 11] & 0xFF);
                if(m_f_Log) (void)0;
                int cursor = staticLengthOfPMT + programInfoLength;
                while(cursor < sectionLength - 1) {
                    int streamType = packet[PLS + cursor] & 0xFF;
                    int elementaryPID = ((packet[PLS + cursor + 1] & 0x1F) << 8) | (packet[PLS + cursor + 2] & 0xFF);
                    if(m_f_Log) (void)0;

                    if(streamType == 0x0F || streamType == 0x11) {
                        if(m_f_Log) (void)0;
                        pidOfAAC= elementaryPID;
                    }
                    int esInfoLength = ((packet[PLS + cursor + 3] & 0x0F) << 8) | (packet[PLS + cursor + 4] & 0xFF);
                    if(m_f_Log) (void)0;
                    cursor += 5 + esInfoLength;
                }
            }
        }
        *packetStart = 0;
        *packetLength = 0;
        return true;
    }
    // PES received before PAT and PMT seen
    *packetStart = 0;
    *packetLength = 0;
    return false;
}
//----------------------------------------------------------------------------------------------------------------------
//    W E B S T R E A M  -  H E L P   F U N C T I O N S
//----------------------------------------------------------------------------------------------------------------------
uint16_t Audio::readMetadata(uint16_t maxBytes, bool first) {

    static uint16_t pos_ml = 0;                          // determines the current position in metaline
    static uint16_t metalen = 0;
    static bool discardMetadata = false;
    uint16_t res = 0;
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(first){
        pos_ml = 0;
        metalen = 0;
        discardMetadata = false;
        return 0;
    }
    // - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
    if(!maxBytes) return 0;  // guard

    if(!metalen) {
        int b = _client->read();   // First byte of metadata?
        if(b < 0) return 0;
        metalen = static_cast<uint16_t>(b) * 16;         // Metadata length in 16-byte units
        discardMetadata = metalen > 512;
        if(discardMetadata) AUDIO_INFO("Metadata block too long; discarding %u bytes.", (unsigned)metalen);
        pos_ml = 0;
        if(!discardMetadata) chbuf[pos_ml] = 0;          // Prepare for new line
        res = 1;
    }
    if(!metalen) {m_metacount = m_metaint; return res;} // Empty metadata block
    uint16_t bytesToRead = maxBytes > res ? maxBytes - res : 0;
    bytesToRead = min(bytesToRead, static_cast<uint16_t>(metalen - pos_ml));
    char *destination = discardMetadata ? chbuf : &chbuf[pos_ml];
    if(discardMetadata) bytesToRead = min(bytesToRead, static_cast<uint16_t>(sizeof(chbuf)));
    uint16_t a = _client->readBytes(destination, bytesToRead);
    res += a;
    pos_ml += a;
    if(pos_ml == metalen) {
        if(!discardMetadata) {
          chbuf[pos_ml] = '\0';
        }
        if(!discardMetadata && strlen(chbuf)) {          // Any info present?
            // metaline contains artist and song name.  For example:
            // "StreamTitle='Don McLean - American Pie';StreamUrl='';"
            // Sometimes it is just other info like:
            // "StreamTitle='60s 03 05 Magic60s';StreamUrl='';"
            // Isolate the StreamTitle, remove leading and trailing quotes if present.
            if(m_f_Log) (void)0;
            latinToUTF8(chbuf, sizeof(chbuf)); // convert to UTF-8 if necessary
            int pos = indexOf(chbuf, "song_spot", 0);    // remove some irrelevant infos
            if(pos > 3) {                                // e.g. song_spot="T" MediaBaseId="0" itunesTrackId="0"
                chbuf[pos] = 0;
            }
            showstreamtitle(chbuf);   // Show artist and title if present in metadata
        }
        m_metacount = m_metaint;
        metalen = 0;
        pos_ml = 0;
        discardMetadata = false;
    }
    return res;
}
//----------------------------------------------------------------------------------------------------------------------
size_t Audio::chunkedDataTransfer(uint8_t* bytes){
    size_t chunksize = 0;
    int b = 0;
    uint32_t ctime = millis();
    uint32_t timeout = 2000; // ms
    while(true){
        if(ctime + timeout < millis()) {
            stopSong();
            return 0;
        }
        b = _client->read();
        *bytes++;
        if(b < 0) continue;  // -1 no data available
        if(b == '\n') break;
        if(b < '0') continue;
        // We have received a hexadecimal character.  Decode it and add to the result.
        b = toupper(b) - '0';                       // Be sure we have uppercase
        if(b > 9) b = b - 7;                        // Translate A..F to 10..15
        chunksize = (chunksize << 4) + b;
    }
    if(m_f_Log) (void)0;
    return chunksize;
}
//----------------------------------------------------------------------------------------------------------------------
bool Audio::readID3V1Tag(){
    // this is an V1.x id3tag after an audio block, ID3 v1 tags are ASCII
    // Version 1.x is a fixed size at the end of the file (128 bytes) after a <TAG> keyword.
    if(m_codec != CODEC_MP3) return false;
    if(InBuff.bufferFilled() == 128 && startsWith((const char*)InBuff.getReadPtr(), "TAG")){ // maybe a V1.x TAG
        char title[31];
        memcpy(title,   InBuff.getReadPtr() + 3 +  0,  30);  title[30]  = '\0'; latinToUTF8(title, sizeof(title));
        char artist[31];
        memcpy(artist,  InBuff.getReadPtr() + 3 + 30,  30); artist[30]  = '\0'; latinToUTF8(artist, sizeof(artist));
        char album[31];
        memcpy(album,   InBuff.getReadPtr() + 3 + 60,  30);  album[30]  = '\0'; latinToUTF8(album, sizeof(album));
        char year[5];
        memcpy(year,    InBuff.getReadPtr() + 3 + 90,   4);  year[4]    = '\0'; latinToUTF8(year, sizeof(year));
        char comment[31];
        memcpy(comment, InBuff.getReadPtr() + 3 + 94,  30); comment[30] = '\0'; latinToUTF8(comment, sizeof(comment));
        uint8_t zeroByte = *(InBuff.getReadPtr() + 125);
        uint8_t track    = *(InBuff.getReadPtr() + 126);
        uint8_t genre    = *(InBuff.getReadPtr() + 127);
        if(zeroByte) {AUDIO_INFO("ID3 version: 1");} //[2]
        else         {AUDIO_INFO("ID3 Version 1.1");}
        if(strlen(title))  {sprintf(chbuf, "Title: %s",        title);   if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(artist)) {sprintf(chbuf, "Artist: %s",       artist);  if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(album))  {sprintf(chbuf, "Album: %s",        album);   if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(year))   {sprintf(chbuf, "Year: %s",         year);    if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(comment)){sprintf(chbuf, "Comment: %s",      comment); if(audio_id3data) audio_id3data(chbuf);}
        if(zeroByte == 0)  {sprintf(chbuf, "Track Number: %d", track);   if(audio_id3data) audio_id3data(chbuf);}
        if(genre < 192)    {sprintf(chbuf, "Genre: %d",        genre);   if(audio_id3data) audio_id3data(chbuf);} //[1]
        return true;
    }
    if(InBuff.bufferFilled() == 227 && startsWith((const char*)InBuff.getReadPtr(), "TAG+")){ // ID3V1EnhancedTAG
        AUDIO_INFO("ID3 version: 1 - Enhanced TAG");
        char title[61];
        memcpy(title,   InBuff.getReadPtr() + 4 +   0,  60);  title[60] = '\0'; latinToUTF8(title, sizeof(title));
        char artist[61];
        memcpy(artist,  InBuff.getReadPtr() + 4 +  60,  60); artist[60] = '\0'; latinToUTF8(artist, sizeof(artist));
        char album[61];
        memcpy(album,   InBuff.getReadPtr() + 4 + 120,  60);  album[60] = '\0'; latinToUTF8(album, sizeof(album));
        // one byte "speed" 0=unset, 1=slow, 2= medium, 3=fast, 4=hardcore
        char genre[31];
        memcpy(genre,   InBuff.getReadPtr() + 5 + 180,  30);  genre[30] = '\0'; latinToUTF8(genre, sizeof(genre));
        // six bytes "start-time", the start of the music as mmm:ss
        // six bytes "end-time",   the end of the music as mmm:ss
        if(strlen(title))  {sprintf(chbuf, "Title: %s",  title);  if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(artist)) {sprintf(chbuf, "Artist: %s", artist); if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(album))  {sprintf(chbuf, "Album: %s",  album);  if(audio_id3data) audio_id3data(chbuf);}
        if(strlen(genre))  {sprintf(chbuf, "Genre: %s",  genre);  if(audio_id3data) audio_id3data(chbuf);}
        return true;
    }
    return false;
    // [1] https://en.wikipedia.org/wiki/List_of_ID3v1_Genres
    // [2] https://en.wikipedia.org/wiki/ID3#ID3v1_and_ID3v1.1[5]
}
//----------------------------------------------------------------------------------------------------------------------
void Audio::slowStreamDetection(uint32_t inBuffFilled, uint32_t maxFrameSize){
    static uint32_t tmr_1s   = millis(); // timer 1 sec
    static bool     f_tmr_1s = false;
    static uint8_t  cnt_slow = 0;
    if(tmr_1s + 1000 < millis()) {f_tmr_1s = true; tmr_1s = millis();}
    if(m_codec == CODEC_WAV)  maxFrameSize /= 4;
    if(m_codec == CODEC_FLAC) maxFrameSize /= 2;
    if(inBuffFilled < maxFrameSize){
        cnt_slow ++;
        if(f_tmr_1s) {
            if(cnt_slow > 50) AUDIO_INFO("slow stream, dropouts are possible");
            f_tmr_1s = false;
            cnt_slow = 0;
        }
    }
    else cnt_slow = 0;
}
// Switch slot width only at codec boundaries, on the audio owner task.
bool Audio::configureI2SWidth(bool wide) {
    if(wide==m_i2sWide) return true;
    if(wide && m_f_internalDAC) return false;
    const auto previous=m_i2s_config;
    auto next=previous;
    next.bits_per_sample=wide?I2S_BITS_PER_SAMPLE_32BIT:I2S_BITS_PER_SAMPLE_16BIT;
    // Restore the larger DMA budget for every codec: 32 KiB by default.
    // Wide slots use half as many frames per descriptor to retain that budget:
    // 16*256*8 = 16*512*4 = 32768 bytes (85.33 ms at 48 kHz/24-bit).
    next.dma_buf_len=wide?DMA_BUFLEN/2:DMA_BUFLEN;
    if(wide && next.dma_buf_len>511) next.dma_buf_len=511;
    if(next.dma_buf_len<8) return false;
    next.sample_rate=getSampleRate()?getSampleRate():16000;
    i2s_zero_dma_buffer((i2s_port_t)m_i2s_num);
    if(i2s_driver_uninstall((i2s_port_t)m_i2s_num)!=ESP_OK) return false;
    esp_err_t result=i2s_driver_install((i2s_port_t)m_i2s_num,&next,0,nullptr);
    if(result==ESP_OK) {
        result=i2s_set_pin((i2s_port_t)m_i2s_num,&m_pin_config);
        if(result!=ESP_OK) i2s_driver_uninstall((i2s_port_t)m_i2s_num);
    }
    if(result!=ESP_OK) {
        // Restore the old driver where possible; caller stops failed playback.
        i2s_driver_install((i2s_port_t)m_i2s_num,&previous,0,nullptr);
        i2s_set_pin((i2s_port_t)m_i2s_num,&m_pin_config);
        return false;
    }
    m_i2s_config=next;m_i2sWide=wide;
    i2sSlotBits.store(wide?32:16);
    i2sDmaBytes.store(size_t(next.dma_buf_count)*next.dma_buf_len*(wide?8:4));
    m_curSample=0;m_graphicEq.reset();m_graphicEq.update(getSampleRate());
    return true;
}
bool Audio::prepareFlacOutput() {
    const unsigned depth=m_flacBitsPerSample?m_flacBitsPerSample:FLACGetBitsPerSample();
    if(depth!=8 && depth!=16 && depth!=24) return false;
    if(depth==24 && (!InBuff.havePSRAM() || InBuff.usableCapacity()<65535)) return false;
    return setBitsPerSample(depth);
}
int Audio::decodeFlacPcm(uint8_t* data,int* bytesLeft) {
    const uint32_t rate=m_flacSampleRate?m_flacSampleRate:FLACGetSampRate();
    if(!FLACSampleRateSupported(rate)) return ERR_FLAC_SAMPLE_RATE_UNSUPPORTED;
    if(!prepareFlacOutput()) return ERR_FLAC_ALLOCATION_FAILED;
    return m_i2sWide?FLACDecode24(data,bytesLeft,m_outBuff24):FLACDecode(data,bytesLeft,m_outBuff);
}
bool Audio::processExternalPcm() {
    bool continueI2S=true;
    if(m_i2sWide) {
        if(audio_process_extern24){continueI2S=false;audio_process_extern24(m_outBuff24,m_validSamples,&continueI2S);}
    } else if(audio_process_extern){continueI2S=false;audio_process_extern(m_outBuff,m_validSamples,&continueI2S);}
    if(!continueI2S) m_validSamples=0;
    return continueI2S;
}
bool Audio::playChunk24() {
    if(!m_outBuff24 || !m_i2sWide || getBitsPerSample()!=24 || m_validSamples>2048) {
        if(audio_error) audio_error("Invalid 24-bit PCM output state");
        m_validSamples=0;stopSong();return false;
    }
    // A compact mono block expands backwards in the same PSRAM allocation.
    if(getChannels()==1) for(size_t i=m_validSamples;i;--i){
        const int32_t mono=m_outBuff24[i-1];m_outBuff24[2*i-2]=mono;m_outBuff24[2*i-1]=mono;
    }
    for(size_t i=0;i<m_validSamples;++i){
        int32_t sample[2]={m_outBuff24[2*i],m_outBuff24[2*i+1]};
        if(m_f_forceMono) sample[0]=sample[1]=(sample[0]+sample[1])/2;
        m_graphicEq.process24(sample);
        sample[0]=AudioSignal::balance24(sample[0],m_balance,true);
        sample[1]=AudioSignal::balance24(sample[1],m_balance,false);
        // Only visualization is reduced to 16 bits; playback retains 24 bits.
        int16_t meter[2]={int16_t(sample[0]>>8),int16_t(sample[1]>>8)};
#if DSP_MODEL!=DSP_SSD1322
        _computeVUlevel(meter);
#endif
        meterSample(meter);
        // 32-bit stereo DMA uses one word per slot, in left/right order.
        const uint32_t left=AudioSignal::slot24(sample[0],m_volumeGain);
        const uint32_t right=AudioSignal::slot24(sample[1],m_volumeGain);
        memcpy(m_outBuff24+2*i,&left,sizeof(left));
        memcpy(m_outBuff24+2*i+1,&right,sizeof(right));
    }
    const size_t bytes=size_t(m_validSamples)*8;
    size_t offset=0;
    while(offset<bytes){
        size_t written=0;
        const esp_err_t result=i2s_write((i2s_port_t)m_i2s_num,
            reinterpret_cast<const uint8_t*>(m_outBuff24)+offset,bytes-offset,&written,100);
        if(result!=ESP_OK || written!=bytes-offset) {if(m_oggFlac) oggTiming.i2sFailures.fetch_add(1);}
        if(written>bytes-offset || (result!=ESP_OK && result!=ESP_ERR_TIMEOUT) || !written){
            if(audio_error) audio_error("24-bit batched I2S output failed");
            m_validSamples=0;stopSong();return false;
        }
        offset+=written;
    }
    m_validSamples=0;m_curSample=0;return true;
}

#endif  //  if VS1053_CS==255
