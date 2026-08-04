/*
  ReceiverProcessor.h — Plugin RECEIVER.
  Aucun traitement audio : pass-through absolu. Toute la logique (lecture IPC
  + rendu OpenGL) vit dans l'éditeur, hors du thread audio.
*/
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "../common/GibsonShared.h"

class ReceiverProcessor : public juce::AudioProcessor
{
public:
    ReceiverProcessor()
        : AudioProcessor (BusesProperties()
              .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)) {}

    void prepareToPlay (double, int) override {}
    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        return l.getMainInputChannelSet() == l.getMainOutputChannelSet();
    }

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override
    {
        // PASS-THROUGH : on ne touche à rien.
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                  { return true; }

    const juce::String getName() const override      { return "Gibson Receiver"; }
    bool acceptsMidi() const override                { return false; }
    bool producesMidi() const override               { return false; }
    double getTailLengthSeconds() const override     { return 0.0; }

    int getNumPrograms() override                    { return 1; }
    int getCurrentProgram() override                 { return 0; }
    void setCurrentProgram (int) override            {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}

    /** Pistes masquées par l'utilisateur (index de slot), partagé avec la GUI. */
    std::array<std::atomic<bool>, gibson::kMaxTracks> hidden {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReceiverProcessor)
};
