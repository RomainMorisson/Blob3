/*
  SenderProcessor.h  (v3) — Plugin SENDER (analyse pure, pass-through audio).

  processBlock : uniquement des sommes + push FIFO lock-free (aucune FFT).
  La FFT et la publication IPC tournent sur le thread message à 30 Hz.

  v3 : reconnexion IPC automatique (~toutes les 2 s si échec) + télémétrie
  exposée à la GUI (slot, RMS, âge de la dernière publication, erreur).
*/

#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include "../common/GibsonShared.h"

class SenderProcessor : public juce::AudioProcessor,
                        private juce::Timer
{
public:
    SenderProcessor();
    ~SenderProcessor() override;

    //== AudioProcessor =========================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                  { return true; }

    const juce::String getName() const override      { return "Gibson Sender"; }
    bool acceptsMidi() const override                { return false; }
    bool producesMidi() const override               { return false; }
    double getTailLengthSeconds() const override     { return 0.0; }

    int getNumPrograms() override                    { return 1; }
    int getCurrentProgram() override                 { return 0; }
    void setCurrentProgram (int) override            {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //== État édité par la GUI (nom + couleur) =================================
    juce::ValueTree state { "GibsonSender" };   // props: "name", "colour" (hex)

    //== Télémétrie pour la GUI (lecture seule, thread message) ================
    int          getSlotIndex()     const noexcept { return writer.getSlotIndex(); }
    juce::String getIpcError()      const          { return writer.getError(); }
    float        getRms()           const noexcept { return atomicRms.load(); }
    juce::int64  getLastPublishMs() const noexcept { return lastPublishMs.load(); }

private:
    void timerCallback() override;               // FFT + publication IPC (30 Hz)
    void rebuildBandMap();

    static constexpr int fftOrder = 11;                  // 2048 points
    static constexpr int fftSize  = 1 << fftOrder;

    //-- Chemin temps réel -> thread message (lock-free)
    juce::AbstractFifo fifo { fftSize * 4 };
    std::vector<float> fifoBuffer;

    std::atomic<float> atomicPan  { 0.0f }, atomicRms  { 0.0f },
                       atomicPeak { 0.0f }, atomicCorr { 1.0f };
    std::atomic<juce::int64> lastPublishMs { 0 };

    //-- Analyse (thread message uniquement)
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { fftSize,
        juce::dsp::WindowingFunction<float>::hann };
    std::vector<float> ring;                     // derniers fftSize échantillons mono
    int  ringPos = 0;
    bool ringFilled = false;
    std::vector<float> fftData;                  // 2 * fftSize
    std::array<int, gibson::kNumBands + 1> bandEdges {};
    std::array<float, gibson::kNumBands> bandSmooth {};

    double currentSampleRate = 44100.0;
    gibson::TrackWriter writer;
    int retryCountdown = 0;                      // reconnexion IPC (~2 s)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SenderProcessor)
};
