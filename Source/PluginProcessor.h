#pragma once
#include "Engine.h"

class TrueNoteProcessor : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    TrueNoteProcessor();
    ~TrueNoteProcessor() override { cancelPendingUpdate(); }
    void prepareToPlay (double, int) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "TrueNote"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.1; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;
    void resetToDefaults();

    juce::AudioProcessorValueTreeState apvts;
    std::atomic<float> shownInput { -1.f }, shownTarget { -1.f };
    static constexpr int scopeSize = 4096;
    std::array<std::atomic<float>, scopeSize> scope {};   // recent output, for the graph
    std::atomic<int> scopePos { 0 };
    double getScopeRate() const { return sr; }
    std::atomic<int> shownKey { 0 }, shownScale { 0 };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout();
    float get (const juce::String& id) const { return apvts.getRawParameterValue (id)->load(); }
    void handleAsyncUpdate() override { setLatencySamples (latency.load()); }
    void configureRange (int);
    void detect();
    void updateAutoKey (float midi);
    void addMark();
    void addGrain (int voice, double centre);

    static constexpr int size = 1 << 16, wrap = size - 1, voices = 4;
    std::array<float, size> input {}, dry[2] {}, comb {};
    std::array<float, size> out[voices] {};
    double sr = 44100.0, synth[voices] {};
    juce::int64 now = 0, marks[64] {};
    int numMarks = 0, range = -1, maxPeriod = 512, decim = 2, hop = 256, hopCount = 0;
    std::atomic<int> latency { 0 };
    float period = 256.f, detectedMidi = -1.f, smoothMidi = 0.f, correction = 0.f, ratio[voices] { 1,1,1,1 };
    float harmonyGain[3] {}, vibPhase = 0.f, mixSmooth = 1.f;
    int targetNote = -1;
    bool voiced = false;
    std::vector<float> frame, diff;
    float chroma[12] {};
    int autoKey = 0, autoScale = 2;
};
