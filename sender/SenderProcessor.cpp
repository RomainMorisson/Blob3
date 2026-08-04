#include "SenderProcessor.h"
#include "SenderEditor.h"

//==============================================================================
SenderProcessor::SenderProcessor()
    : AudioProcessor (BusesProperties()
          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    fifoBuffer.resize ((size_t) fifo.getTotalSize(), 0.0f);
    ring.resize (fftSize, 0.0f);
    fftData.resize ((size_t) fftSize * 2, 0.0f);

    state.setProperty ("name",   "Track", nullptr);
    state.setProperty ("colour", juce::Colour::fromHSV (juce::Random::getSystemRandom().nextFloat(),
                                                        0.75f, 0.95f, 1.0f).toString(), nullptr);

    writer.attach();          // réclame un slot dans la mémoire partagée
    startTimerHz (30);        // publication IPC à 30 Hz
}

SenderProcessor::~SenderProcessor()
{
    stopTimer();
    writer.release();
}

//==============================================================================
bool SenderProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in  = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    return in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void SenderProcessor::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate;
    rebuildBandMap();
}

/** Répartition logarithmique des bins FFT en kNumBands bandes (30 Hz .. 18 kHz). */
void SenderProcessor::rebuildBandMap()
{
    const double fMin = 30.0, fMax = juce::jmin (18000.0, currentSampleRate * 0.45);
    const double binHz = currentSampleRate / (double) fftSize;

    for (int b = 0; b <= gibson::kNumBands; ++b)
    {
        const double f = fMin * std::pow (fMax / fMin, (double) b / gibson::kNumBands);
        bandEdges[(size_t) b] = juce::jlimit (1, fftSize / 2 - 1, (int) std::round (f / binHz));
    }
}

//==============================================================================
void SenderProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    // >>> PASS-THROUGH TOTAL : on ne touche jamais au buffer. <<<

    const int numCh = buffer.getNumChannels();
    const int n     = buffer.getNumSamples();
    if (numCh == 0 || n == 0) return;

    const float* L = buffer.getReadPointer (0);
    const float* R = numCh > 1 ? buffer.getReadPointer (1) : L;

    // --- Mesures bon marché (quelques MAC par échantillon) -------------------
    double l2 = 0, r2 = 0, lr = 0;
    float  pk = 0;
    for (int i = 0; i < n; ++i)
    {
        l2 += (double) L[i] * L[i];
        r2 += (double) R[i] * R[i];
        lr += (double) L[i] * R[i];
        pk  = juce::jmax (pk, std::abs (L[i]), std::abs (R[i]));
    }

    const float rmsL = std::sqrt ((float) (l2 / n));
    const float rmsR = std::sqrt ((float) (r2 / n));
    const float rms  = std::sqrt ((float) ((l2 + r2) / (2.0 * n)));
    const float pan  = (rmsL + rmsR > 1.0e-6f) ? (rmsR - rmsL) / (rmsL + rmsR) : 0.0f;
    const float corr = (l2 > 1.0e-12 && r2 > 1.0e-12)
                         ? (float) (lr / std::sqrt (l2 * r2)) : 1.0f;

    // Lissage exponentiel (attaque rapide, relâchement lent)
    auto smooth = [] (std::atomic<float>& a, float v, float up, float down)
    {
        const float old = a.load (std::memory_order_relaxed);
        a.store (v > old ? old + (v - old) * up
                         : old + (v - old) * down, std::memory_order_relaxed);
    };
    smooth (atomicRms,  rms,  0.6f, 0.15f);
    smooth (atomicPeak, pk,   0.9f, 0.20f);
    smooth (atomicPan,  pan,  0.3f, 0.30f);
    smooth (atomicCorr, corr, 0.3f, 0.30f);

    // --- Push mono (L+R)/2 dans le FIFO pour la FFT hors thread audio --------
    int start1, size1, start2, size2;
    fifo.prepareToWrite (n, start1, size1, start2, size2);
    for (int i = 0; i < size1; ++i)
        fifoBuffer[(size_t) (start1 + i)] = 0.5f * (L[i] + R[i]);
    for (int i = 0; i < size2; ++i)
        fifoBuffer[(size_t) (start2 + i)] = 0.5f * (L[size1 + i] + R[size1 + i]);
    fifo.finishedWrite (size1 + size2);
}

//==============================================================================
/** Thread message, 30 Hz : draine le FIFO, FFT, bandes log, publication IPC. */
void SenderProcessor::timerCallback()
{
    // Reconnexion automatique si l'IPC n'a pas pu s'établir (env. toutes les 2 s)
    if (! writer.isAttached())
    {
        if (--retryCountdown <= 0)
        {
            writer.attach();
            retryCountdown = 60;
        }
        if (! writer.isAttached())
            return;
    }

    // 1) Drainer le FIFO dans le ring buffer
    int start1, size1, start2, size2;
    fifo.prepareToRead (fifo.getNumReady(), start1, size1, start2, size2);
    auto pushToRing = [this] (int start, int size)
    {
        for (int i = 0; i < size; ++i)
        {
            ring[(size_t) ringPos] = fifoBuffer[(size_t) (start + i)];
            if (++ringPos >= fftSize) { ringPos = 0; ringFilled = true; }
        }
    };
    pushToRing (start1, size1);
    pushToRing (start2, size2);
    fifo.finishedRead (size1 + size2);

    // 2) FFT sur les fftSize derniers échantillons
    if (ringFilled)
    {
        for (int i = 0; i < fftSize; ++i)
            fftData[(size_t) i] = ring[(size_t) ((ringPos + i) % fftSize)];
        std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);

        window.multiplyWithWindowingTable (fftData.data(), fftSize);
        fft.performFrequencyOnlyForwardTransform (fftData.data());

        // 3) Bins -> bandes log, en dB normalisés [0..1], avec lissage
        for (int b = 0; b < gibson::kNumBands; ++b)
        {
            float mag = 0.0f;
            for (int bin = bandEdges[(size_t) b]; bin <= bandEdges[(size_t) b + 1]; ++bin)
                mag = juce::jmax (mag, fftData[(size_t) bin]);

            const float db   = juce::Decibels::gainToDecibels (mag / (float) fftSize * 4.0f, -80.0f);
            const float norm = juce::jlimit (0.0f, 1.0f, (db + 70.0f) / 70.0f);

            auto& s = bandSmooth[(size_t) b];
            s = norm > s ? s + (norm - s) * 0.55f      // attaque
                         : s + (norm - s) * 0.20f;     // relâchement
        }
    }

    // 4) Publication IPC (seqlock, non bloquant)
    gibson::TrackData d;
    const auto name = state.getProperty ("name").toString().substring (0, gibson::kNameLen - 1);
    std::memset (d.name, 0, sizeof (d.name));
    std::memcpy (d.name, name.toRawUTF8(),
                 juce::jmin ((size_t) name.getNumBytesAsUTF8(), sizeof (d.name) - 1));

    const auto c = juce::Colour::fromString (state.getProperty ("colour").toString());
    d.colour[0] = c.getFloatRed();
    d.colour[1] = c.getFloatGreen();
    d.colour[2] = c.getFloatBlue();

    d.pan         = atomicPan.load();
    d.rms         = atomicRms.load();
    d.peak        = atomicPeak.load();
    d.correlation = atomicCorr.load();
    for (int b = 0; b < gibson::kNumBands; ++b)
        d.spectrum[b] = bandSmooth[(size_t) b];

    writer.publish (d);
    lastPublishMs.store (juce::Time::currentTimeMillis(), std::memory_order_relaxed);
}

//==============================================================================
void SenderProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void SenderProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        state.copyPropertiesFrom (juce::ValueTree::fromXml (*xml), nullptr);
}

juce::AudioProcessorEditor* SenderProcessor::createEditor()
{
    return new SenderEditor (*this);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SenderProcessor();
}
