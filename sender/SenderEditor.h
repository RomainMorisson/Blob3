/*
  SenderEditor.h  (v3) — GUI : nom + couleur + bandeau de diagnostic vivant.

  Le bandeau répond d'un coup d'œil aux trois questions du débogage :
    - l'IPC est-il connecté ? (slot vert / erreur rouge)
    - le Sender reçoit-il de l'audio ? (RMS en dB qui bouge)
    - publie-t-il réellement ? (âge de la dernière publication en ms)
*/
#pragma once
#include "SenderProcessor.h"

class SenderEditor : public juce::AudioProcessorEditor,
                     private juce::Timer
{
public:
    explicit SenderEditor (SenderProcessor& p)
        : AudioProcessorEditor (p), proc (p)
    {
        // --- Nom de piste ----------------------------------------------------
        nameBox.setText (proc.state.getProperty ("name").toString(),
                         juce::dontSendNotification);
        nameBox.onTextChange = [this]
        {
            proc.state.setProperty ("name", nameBox.getText(), nullptr);
        };
        addAndMakeVisible (nameBox);

        // --- Palette de couleurs --------------------------------------------
        const juce::Colour palette[] = {
            juce::Colour (0xffe74c3c), juce::Colour (0xffe67e22),
            juce::Colour (0xfff1c40f), juce::Colour (0xff2ecc71),
            juce::Colour (0xff1abc9c), juce::Colour (0xff3498db),
            juce::Colour (0xff9b59b6), juce::Colour (0xffecf0f1) };

        for (auto c : palette)
        {
            auto* b = swatches.add (new juce::TextButton());
            b->setColour (juce::TextButton::buttonColourId, c);
            b->onClick = [this, c]
            {
                proc.state.setProperty ("colour", c.toString(), nullptr);
                repaint();
            };
            addAndMakeVisible (b);
        }

        setSize (340, 160);
        startTimerHz (10);          // rafraîchit le bandeau de diagnostic
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1c1e22));
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.setFont (13.0f);
        g.drawText ("GIBSON SENDER", 12, 8, 200, 18, juce::Justification::left);

        // Aperçu de la couleur active
        const auto c = juce::Colour::fromString (proc.state.getProperty ("colour").toString());
        g.setColour (c);
        g.fillEllipse ((float) getWidth() - 30.0f, 8.0f, 16.0f, 16.0f);

        // --- Bandeau de diagnostic ------------------------------------------
        g.setFont (11.0f);
        const int slot = proc.getSlotIndex();

        if (slot >= 0)
        {
            const auto age = juce::Time::currentTimeMillis() - proc.getLastPublishMs();
            const float db = juce::Decibels::gainToDecibels (proc.getRms(), -60.0f);

            const bool fresh = proc.getLastPublishMs() > 0 && age < 500;
            g.setColour (fresh ? juce::Colours::limegreen : juce::Colours::orange);

            juce::String txt = "IPC OK - slot " + juce::String (slot)
                             + "   RMS " + juce::String (db, 1) + " dB";
            txt << (fresh ? "   pub. il y a " + juce::String (age) + " ms"
                          : "   (aucune publication recente)");
            g.drawText (txt, 12, getHeight() - 22, getWidth() - 24, 14,
                        juce::Justification::left);
        }
        else
        {
            g.setColour (juce::Colours::orangered);
            g.drawText ("IPC : ECHEC - " + proc.getIpcError()
                          + "  (nouvelle tentative auto...)",
                        12, getHeight() - 22, getWidth() - 24, 14,
                        juce::Justification::left);
        }
    }

    void resized() override
    {
        nameBox.setBounds (12, 36, getWidth() - 24, 28);
        const int w = (getWidth() - 24) / swatches.size();
        for (int i = 0; i < swatches.size(); ++i)
            swatches[i]->setBounds (12 + i * w, 78, w - 4, 28);
    }

private:
    void timerCallback() override { repaint (0, getHeight() - 26, getWidth(), 26); }

    SenderProcessor& proc;
    juce::TextEditor nameBox;
    juce::OwnedArray<juce::TextButton> swatches;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SenderEditor)
};
