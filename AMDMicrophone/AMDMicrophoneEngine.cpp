
//
//  AMDMicrophoneEngine.cpp
//  AMDMicrophone
//
//  Created by Huy Duong on 30/06/2023.
//

#include "AMDMicrophoneEngine.hpp"

#include "AMDMicrophoneCommon.hpp"
#include "AMDMicrophoneDevice.hpp"

#include <IOKit/audio/IOAudioDefines.h>
#include <IOKit/audio/IOAudioDevice.h>
#include <IOKit/audio/IOAudioLevelControl.h>
#include <IOKit/audio/IOAudioToggleControl.h>
#include <kern/clock.h>

#define super IOAudioEngine

OSDefineMetaClassAndStructors(AMDMicrophoneEngine, IOAudioEngine);

bool AMDMicrophoneEngine::createControls()
{
    bool result = false;
    IOAudioControl* control;

    control = IOAudioLevelControl::createVolumeControl(
        volume,
        0,
        MAX_VOLUME,
        (-22 << 16) + (32768),
        0,
        kIOAudioControlChannelIDAll,
        kIOAudioControlChannelNameAll,
        0,
        kIOAudioControlUsageInput
    );
    if (!control)
        goto Done;

    control->setValueChangeHandler(
        (IOAudioControl::IntValueChangeHandler)gainChangeHandler, this
    );
    addDefaultAudioControl(control);
    control->release();

    result = true;

Done:
    return result;
}

IOAudioStream* AMDMicrophoneEngine::createNewAudioStream(
    IOAudioStreamDirection direction, void* sampleBuffer, UInt32 sampleBufferSize
)
{
    IOAudioStream* audioStream;

    audioStream = new IOAudioStream;
    if (audioStream) {
        if (!audioStream->initWithAudioEngine(this, direction, 1))
            audioStream->release();
        else {
            IOAudioSampleRate rate;
            IOAudioStreamFormat format = {
                NUM_CHANNELS,
                kIOAudioStreamSampleFormatLinearPCM,
                kIOAudioStreamNumericRepresentationSignedInt,
                SAMPLE_DEPTH,
                SAMPLE_WIDTH,
                kIOAudioStreamAlignmentLowByte,
                kIOAudioStreamByteOrderLittleEndian,
                true,
                0
            };

            audioStream->setSampleBuffer(sampleBuffer, sampleBufferSize);
            rate.fraction = 0;
            rate.whole = SAMPLE_RATE;
            audioStream->addAvailableFormat(&format, &rate, &rate);
            audioStream->setFormat(&format);
        }
    }

    return audioStream;
}

IOReturn AMDMicrophoneEngine::gainChangeHandler(
    IOService* target, IOAudioControl* gainControl, SInt32 oldValue, SInt32 newValue
)
{
    AMDMicrophoneEngine* that = (AMDMicrophoneEngine*)target;

    if (!that)
        return kIOReturnBadArgument;

    that->volume = newValue;

    return kIOReturnSuccess;
}

bool AMDMicrophoneEngine::init(AMDMicrophoneDevice* device)
{
    if (!super::init(NULL))
        return false;

    audioDevice = device;

    return true;
}

void AMDMicrophoneEngine::free()
{
    super::free();
}

bool AMDMicrophoneEngine::initHardware(IOService* provider)
{
    bool result = false;
    IOAudioSampleRate initialSampleRate;
    IOAudioStream* audioStream;

    if (!super::initHardware(provider))
        goto Done;

    setDescription("AMD Digital Microphone");

    initialSampleRate.whole = SAMPLE_RATE;
    initialSampleRate.fraction = 0;
    setSampleRate(&initialSampleRate);
    setNumSampleFramesPerBuffer(NUM_FRAMES);
    setInputSampleOffset(PERIOD_FRAMES);
    setClockIsStable(false);

    if (!createControls())
        goto Done;

    audioStream = createNewAudioStream(
        kIOAudioStreamDirectionInput,
        audioDevice->dmaDescriptor->getBytesNoCopy(),
        BUFFER_SIZE
    );
    if (!audioStream)
        goto Done;

    addAudioStream(audioStream);
    audioStream->release();

    result = true;

Done:
    return result;
}

void AMDMicrophoneEngine::stop(IOService* provider)
{
    super::stop(provider);
}

IOReturn AMDMicrophoneEngine::convertInputSamples(
    const void* sampleBuf, void* destBuf, UInt32 firstSampleFrame,
    UInt32 numSampleFrames, const IOAudioStreamFormat* streamFormat,
    IOAudioStream* audioStream
)
{
    float* floatDestBuf = (float*)destBuf;
    const SInt32* inputBuf32 = &(((const SInt32*)sampleBuf)[firstSampleFrame * streamFormat->fNumChannels]);

    /*
     * DC blocker: y[n] = x[n] - x[n-1] + R * y[n-1]
     * R = 0.9993 gives a ~5 Hz high-pass cutoff at 48 kHz, removing
     * DC offset on Renoir/Barcelo-R PDM mics while preserving speech.
     */
    const float dcBlockerR = 0.9993f;
    const float int32Scale = 1.0f / 2147483648.0f;
    const float gain = ((float)volume / MAX_VOLUME) * INPUT_SOFTWARE_GAIN;

    const bool isDuplicateRead = (lastConvertStartFrame != UINT32_MAX)
        && (firstSampleFrame == lastConvertStartFrame);
    const bool isContiguous = (lastConvertEndFrame == UINT32_MAX)
        || (firstSampleFrame == lastConvertEndFrame);

    float prevInput;
    float prevOutput;
    bool initialized;
    UInt32 fadeFrame;

    if (isDuplicateRead) {
        prevInput = dcChunkPrevInput;
        prevOutput = dcChunkPrevOutput;
        initialized = dcChunkFilterInitialized;
        fadeFrame = chunkStartupFadeFrame;
    } else if (isContiguous) {
        prevInput = dcPrevInput;
        prevOutput = dcPrevOutput;
        initialized = dcFilterInitialized;
        fadeFrame = startupFadeFrame;

        dcChunkPrevInput = prevInput;
        dcChunkPrevOutput = prevOutput;
        dcChunkFilterInitialized = initialized;
        chunkStartupFadeFrame = fadeFrame;
    } else {
        prevInput = 0.0f;
        prevOutput = 0.0f;
        initialized = false;
        fadeFrame = startupFadeFrame;

        dcChunkPrevInput = 0.0f;
        dcChunkPrevOutput = 0.0f;
        dcChunkFilterInitialized = false;
        chunkStartupFadeFrame = fadeFrame;
    }

    UInt32 framesRemaining = numSampleFrames;
    while (framesRemaining-- > 0) {
        float sample;

        if (streamFormat->fNumChannels == 2) {
            float left = (float)inputBuf32[0] * int32Scale;
            float right = (float)inputBuf32[1] * int32Scale;

            sample = (left + right) * 0.5f;
            inputBuf32 += 2;
        } else {
            sample = (float)*inputBuf32++ * int32Scale;
        }

        if (!initialized) {
            prevInput = sample;
            prevOutput = 0.0f;
            initialized = true;
            sample = 0.0f;
        } else {
            float filteredSample = sample - prevInput + dcBlockerR * prevOutput;
            prevInput = sample;
            prevOutput = filteredSample;
            sample = filteredSample;
        }

        sample *= gain;

        if (fadeFrame < STARTUP_FADE_FRAMES) {
            sample *= (float)fadeFrame / STARTUP_FADE_FRAMES;
            fadeFrame++;
        }

        if (sample > 1.0f)
            sample = 1.0f;
        else if (sample < -1.0f)
            sample = -1.0f;

        for (UInt32 channel = 0; channel < streamFormat->fNumChannels; channel++) {
            *floatDestBuf++ = sample;
        }
    }

    if (!isDuplicateRead) {
        dcPrevInput = prevInput;
        dcPrevOutput = prevOutput;
        dcFilterInitialized = initialized;
        startupFadeFrame = fadeFrame;
        lastConvertStartFrame = firstSampleFrame;
        lastConvertEndFrame = (firstSampleFrame + numSampleFrames) % NUM_FRAMES;
    }

    return kIOReturnSuccess;
}

UInt32 AMDMicrophoneEngine::getCurrentSampleFrame()
{
    return (UInt32)(audioDevice->getRelativeByteCount() % BUFFER_SIZE)
        / FRAME_SIZE;
}

IOReturn AMDMicrophoneEngine::performAudioEngineStart()
{
    startupFadeFrame = 0;
    chunkStartupFadeFrame = 0;
    dcPrevInput = 0.0f;
    dcPrevOutput = 0.0f;
    dcFilterInitialized = false;
    dcChunkPrevInput = 0.0f;
    dcChunkPrevOutput = 0.0f;
    dcChunkFilterInitialized = false;
    lastConvertStartFrame = UINT32_MAX;
    lastConvertEndFrame = UINT32_MAX;

    audioDevice->clearDMABuffer();
    audioDevice->initRingBuffer(ACP_MEM_WINDOW_START, BUFFER_SIZE, PERIOD_SIZE);
    audioDevice->writel(0x0, ACP_WOV_PDM_NO_OF_CHANNELS);
    audioDevice->writel(
        ACP_PDM_DECIMATION_FACTOR, ACP_WOV_PDM_DECIMATION_FACTOR
    );

    IOReturn ret = audioDevice->startDMA();
    if (ret != kIOReturnSuccess)
        return ret;

    IODelay(100);

    AbsoluteTime now = 0;
    clock_get_uptime(&now);
    UInt64 startBytes = audioDevice->getRelativeByteCount();
    UInt64 startFrames = startBytes / FRAME_SIZE;
    UInt64 startNs = (startFrames * 1000000000ULL) / SAMPLE_RATE;
    AbsoluteTime startOffsetAbs = 0;
    nanoseconds_to_absolutetime(startNs, &startOffsetAbs);
    AbsoluteTime startTime = (now > startOffsetAbs) ? (now - startOffsetAbs) : now;

    takeTimeStamp(false, &startTime);
    audioDevice->enableInterrupt();

    return kIOReturnSuccess;
}

IOReturn AMDMicrophoneEngine::performAudioEngineStop()
{
    audioDevice->disableInterrupt();
    audioDevice->stopDMA();

    return kIOReturnSuccess;
}

IOReturn AMDMicrophoneEngine::performFormatChange(
    IOAudioStream* audioStream,
    const IOAudioStreamFormat* newFormat,
    const IOAudioSampleRate* newSampleRate
)
{
    IOReturn result = kIOReturnSuccess;

    if (newSampleRate) {
        switch (newSampleRate->whole) {
        case SAMPLE_RATE:
            result = kIOReturnSuccess;
            break;
        default:
            result = kIOReturnUnsupported;
            break;
        }
    }

    return result;
}
