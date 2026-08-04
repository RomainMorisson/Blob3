/*
  ReceiverEditor.h  (v3) — Visualiseur 3D "The Art of Mixing".

  Mapping (David Gibson) :
    X = panoramique, Y = fréquence (log, graves en bas), Z = amplitude
    (fort = proche). Un blob par piste, reconstruit à 60 fps.

  v3 :
   - contexte OpenGL 3.2 core + VAO (obligatoire sur macOS moderne pour que
     glVertexAttribPointer fonctionne — sinon écran noir silencieux)
   - statut du shader/GL exposé à la GUI (erreur de link visible)
   - bouton "piste TEST" : injecte une piste synthétique directement dans la
     mémoire partagée -> teste TOUT le pipeline Receiver sans aucun Sender
   - bandeau de diagnostic dans une bande réservée (jamais recouvert par le GL)
   - reconnexion IPC automatique
*/
#pragma once
#include <juce_opengl/juce_opengl.h>
#include "ReceiverProcessor.h"

//==============================================================================
class Visualizer3D : public juce::Component,
                     private juce::OpenGLRenderer
{
public:
    explicit Visualizer3D (ReceiverProcessor&);
    ~Visualizer3D() override;

    //-- OpenGLRenderer
    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;

    //-- Caméra orbitale
    void mouseDown  (const juce::MouseEvent&) override;
    void mouseDrag  (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** "OK" si le pipeline GL est opérationnel, sinon l'erreur de compilation/link. */
    juce::String getGLStatus() const;

    /** Lecture IPC (attach/retry sur le thread message, readAll multi-thread). */
    gibson::MixReader reader;

private:
    struct BlobGpu               // ressources GPU par slot
    {
        unsigned int vbo = 0, ibo = 0;   // GLuint
        int indexCount = 0;
    };

    void buildAndDrawBlob (const gibson::TrackData&, int slot);

    ReceiverProcessor& proc;
    juce::OpenGLContext context;

    std::unique_ptr<juce::OpenGLShaderProgram> shader;
    unsigned int vao = 0;                // GLuint
    std::array<BlobGpu, gibson::kMaxTracks> blobs;
    unsigned int gridVbo = 0;            // GLuint
    int    gridVerts = 0;

    std::array<gibson::MixReader::Snapshot, gibson::kMaxTracks> snaps;

    // Caméra
    float camYaw = 0.35f, camPitch = 0.25f, camDist = 16.0f;
    juce::Point<float> lastMouse;

    // Buffers CPU réutilisés (zéro alloc par frame)
    std::vector<float>    vertexScratch;
    std::vector<uint32_t> indexScratch;

    // Statut GL partagé thread GL -> thread message
    mutable juce::CriticalSection statusLock;
    juce::String glStatus { "initialisation..." };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Visualizer3D)
};

//==============================================================================
/** Éditeur principal : zone 3D + panneau latéral + bandeau diag + piste TEST. */
class ReceiverEditor : public juce::AudioProcessorEditor,
                       private juce::Timer
{
public:
    explicit ReceiverEditor (ReceiverProcessor&);
    ~ReceiverEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;   // panneau + retry IPC + piste TEST (15 Hz)
    void publishTestTrack();

    ReceiverProcessor& proc;
    Visualizer3D visualizer;

    struct TrackRow
    {
        int slot = -1;
        std::unique_ptr<juce::ToggleButton> toggle;
        juce::Colour colour;
    };
    std::vector<TrackRow> rows;
    juce::Component trackPanel;

    // Piste de test synthétique (valide le pipeline sans aucun Sender)
    juce::TextButton testButton { "Injecter une piste TEST" };
    gibson::TrackWriter testWriter;
    bool   testActive = false;
    double testPhase  = 0.0;

    juce::Rectangle<int> footerBounds;   // bande réservée au diagnostic
    juce::String cachedPath;
    int ipcRetryCountdown = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReceiverEditor)
};
