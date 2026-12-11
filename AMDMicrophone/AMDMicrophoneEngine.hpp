//
//  AMDMicrophoneEngine.hpp
//  AMDMicrophone
//
//  Created by Huy Duong on 30/06/2023.
//

#ifndef AMDMicrophoneEngine_hpp
#define AMDMicrophoneEngine_hpp

#include <IOKit/audio/IOAudioEngine.h>

#define NUM_PERIODS 4
#define PERIOD_SIZE 8192
#define BUFFER_SIZE (PERIOD_SIZE * NUM_PERIODS)

#define SAMPLE_RATE  48000
#define NUM_CHANNELS 2
#define SAMPLE_DEPTH 32
#define SAMPLE_WIDTH 32
#define FRAME_SIZE   (NUM_CHANNELS * SAMPLE_WIDTH / 8)
#define PERIOD_FRAMES (PERIOD_SIZE / FRAME_SIZE)
#define NUM_FRAMES   (BUFFER_SIZE / FRAME_SIZE)
#define MAX_VOLUME          100
#define INPUT_SOFTWARE_GAIN 3.0f
#define STARTUP_FADE_FRAMES (SAMPLE_RATE / 20)

class AMDMicrophoneDevice;

class AMDMicrophoneEngine : public IOAudioEngine {
    OSDeclareDefaultStructors(AMDMicrophoneEngine);

    AMDMicrophoneDevice* audioDevice;
    UInt32 volume = MAX_VOLUME;
    UInt32 startupFadeFrame = STARTUP_FADE_FRAMES;
    UInt32 chunkStartupFadeFrame = STARTUP_FADE_FRAMES;
    float dcPrevInput = 0.0f;
    float dcPrevOutput = 0.0f;
    bool dcFilterInitialized = false;
    float dcChunkPrevInput = 0.0f;
    float dcChunkPrevOutput = 0.0f;
    bool dcChunkFilterInitialized = false;
    UInt32 lastConvertStartFrame = UINT32_MAX;
    UInt32 lastConvertEndFrame = UINT32_MAX;

    bool createControls();
    IOAudioStream* createNewAudioStream(
        IOAudioStreamDirection direction, void* sampleBuffer, UInt32 sampleBufferSize
    );
    static IOReturn gainChangeHandler(
        IOService* target, IOAudioControl* gainControl, SInt32 oldValue, SInt32 newValue
    );

public:
    bool init(AMDMicrophoneDevice* device);
    void free() override;

    bool initHardware(IOService* provider) override;
    void stop(IOService* provider) override;

    IOReturn convertInputSamples(
        const void* sampleBuf, void* destBuf, UInt32 firstSampleFrame, UInt32 numSampleFrames,
        const IOAudioStreamFormat* streamFormat, IOAudioStream* audioStream
    );
    UInt32 getCurrentSampleFrame() override;
    IOReturn performAudioEngineStart() override;
    IOReturn performAudioEngineStop() override;
    IOReturn performFormatChange(
        IOAudioStream* audioStream, const IOAudioStreamFormat* newFormat, const IOAudioSampleRate* newSampleRate
    ) override;
};

#endif /* AMDMicrophoneEngine_hpp */
