#include "ReceiverEditor.h"
#include <cmath>

using namespace juce::gl;

//==============================================================================
// Petites maths mat4 (column-major, sans ambiguïté d'ordre de multiplication)
//==============================================================================
namespace m4
{
    using Mat = std::array<float, 16>;

    inline Mat identity()
    {
        return { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    }

    inline Mat mul (const Mat& a, const Mat& b)   // résultat = a * b (b appliquée d'abord)
    {
        Mat r {};
        for (int c = 0; c < 4; ++c)
            for (int l = 0; l < 4; ++l)
                for (int k = 0; k < 4; ++k)
                    r[c*4 + l] += a[k*4 + l] * b[c*4 + k];
        return r;
    }

    inline Mat translate (float x, float y, float z)
    {
        auto r = identity();
        r[12] = x; r[13] = y; r[14] = z;
        return r;
    }

    inline Mat rotX (float a)
    {
        auto r = identity();
        r[5] = std::cos (a);  r[6]  = std::sin (a);
        r[9] = -std::sin (a); r[10] = std::cos (a);
        return r;
    }

    inline Mat rotY (float a)
    {
        auto r = identity();
        r[0] = std::cos (a);  r[2]  = -std::sin (a);
        r[8] = std::sin (a);  r[10] = std::cos (a);
        return r;
    }

    inline Mat perspective (float fovDeg, float aspect, float zNear, float zFar)
    {
        const float f = 1.0f / std::tan (juce::degreesToRadians (fovDeg) * 0.5f);
        Mat r {};
        r[0]  = f / aspect;
        r[5]  = f;
        r[10] = (zFar + zNear) / (zNear - zFar);
        r[11] = -1.0f;
        r[14] = (2.0f * zFar * zNear) / (zNear - zFar);
        return r;
    }
}

//==============================================================================
// Shaders GLSL 1.x — traduits vers GLSL 1.5 par JUCE (contexte 3.2 core)
//==============================================================================
static const char* kVertexShader = R"(
    attribute vec3 position;
    attribute vec3 normal;
    uniform   mat4 projectionMatrix;
    uniform   mat4 viewModelMatrix;
    varying   vec3 vNormal;
    void main()
    {
        vNormal     = (viewModelMatrix * vec4 (normal, 0.0)).xyz;
        gl_Position = projectionMatrix * (viewModelMatrix * vec4 (position, 1.0));
    }
)";

static const char* kFragmentShader = R"(
    uniform vec4 colour;
    varying vec3 vNormal;
    void main()
    {
        vec3  n    = normalize (vNormal);
        float diff = 0.35 + 0.65 * max (dot (n, normalize (vec3 (0.35, 0.7, 0.6))), 0.0);
        gl_FragColor = vec4 (colour.rgb * diff, colour.a);
    }
)";

//==============================================================================
// Constantes de mise en scène (mapping Gibson)
//==============================================================================
namespace stage
{
    constexpr float panWidth   = 6.0f;   // X : -6 .. +6
    constexpr float freqHeight = 8.0f;   // Y : 0 (graves) .. 8 (aigus)
    constexpr float zQuiet     = -9.0f;  // Z : silence = loin
    constexpr float zLoud      = 3.5f;   //     0 dBFS  = proche
    constexpr int   radialSegs = 20;     // segments autour de l'axe Y
}

//==============================================================================
// Visualizer3D
//==============================================================================
Visualizer3D::Visualizer3D (ReceiverProcessor& p) : proc (p)
{
    reader.attach();   // en cas d'échec, l'éditeur retentera périodiquement

    // 3.2 core : indispensable sur macOS moderne. Sans VAO associé, tous les
    // appels glVertexAttribPointer échouent silencieusement -> écran noir.
    context.setOpenGLVersionRequired (juce::OpenGLContext::openGL3_2);
    context.setRenderer (this);
    context.setContinuousRepainting (true);   // ~60 fps, cadencé par le GPU
    context.setComponentPaintingEnabled (false);
    context.attachTo (*this);
}

Visualizer3D::~Visualizer3D()
{
    context.detach();
}

juce::String Visualizer3D::getGLStatus() const
{
    const juce::ScopedLock l (statusLock);
    return glStatus;
}

//------------------------------------------------------------------------------
void Visualizer3D::newOpenGLContextCreated()
{
    // VAO global (requis en core profile pour les attributs de sommets)
    glGenVertexArrays (1, &vao);
    glBindVertexArray (vao);

    shader = std::make_unique<juce::OpenGLShaderProgram> (context);
    const bool ok =
        shader->addVertexShader   (juce::OpenGLHelpers::translateVertexShaderToV3   (kVertexShader))
     && shader->addFragmentShader (juce::OpenGLHelpers::translateFragmentShaderToV3 (kFragmentShader))
     && shader->link();

    {
        const juce::ScopedLock l (statusLock);
        glStatus = ok ? "OK" : "shader: " + shader->getLastError();
    }
    if (! ok)
    {
        shader.reset();
        return;
    }

    // --- Grille de sol (repère spatial), construite une seule fois ----------
    std::vector<float> g;
    auto pushLine = [&g] (float x1, float z1, float x2, float z2)
    {
        g.insert (g.end(), { x1, 0, z1,  0, 1, 0,
                             x2, 0, z2,  0, 1, 0 });
    };
    for (int i = -4; i <= 4; ++i)
    {
        pushLine (i * 2.0f, stage::zQuiet, i * 2.0f, stage::zLoud + 1.0f);
        pushLine (-stage::panWidth - 2.0f, i * 1.5f - 3.0f,
                   stage::panWidth + 2.0f, i * 1.5f - 3.0f);
    }
    gridVerts = (int) g.size() / 6;
    glGenBuffers (1, &gridVbo);
    glBindBuffer (GL_ARRAY_BUFFER, gridVbo);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (g.size() * sizeof (float)),
                  g.data(), GL_STATIC_DRAW);
}

void Visualizer3D::openGLContextClosing()
{
    for (auto& b : blobs)
    {
        if (b.vbo) glDeleteBuffers (1, &b.vbo);
        if (b.ibo) glDeleteBuffers (1, &b.ibo);
        b = {};
    }
    if (gridVbo) { glDeleteBuffers (1, &gridVbo); gridVbo = 0; }
    if (vao)     { glDeleteVertexArrays (1, &vao); vao = 0; }
    shader.reset();
}

//------------------------------------------------------------------------------
void Visualizer3D::renderOpenGL()
{
    jassert (juce::OpenGLHelpers::isContextActive());

    const float scale = (float) context.getRenderingScale();
    glViewport (0, 0, juce::roundToInt (scale * (float) getWidth()),
                      juce::roundToInt (scale * (float) getHeight()));

    juce::OpenGLHelpers::clear (juce::Colour (0xff101318));

    if (shader == nullptr)
        return;

    glBindVertexArray (vao);
    glEnable (GL_DEPTH_TEST);
    glEnable (GL_BLEND);
    glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    shader->use();

    // --- Caméra orbitale ------------------------------------------------------
    const float aspect = (float) getWidth() / juce::jmax (1.0f, (float) getHeight());
    const auto proj    = m4::perspective (50.0f, aspect, 1.0f, 120.0f);
    const auto view    = m4::mul (m4::translate (0.0f, -3.5f, -camDist),
                          m4::mul (m4::rotX (camPitch), m4::rotY (camYaw)));

    juce::OpenGLShaderProgram::Uniform uProj (*shader, "projectionMatrix");
    juce::OpenGLShaderProgram::Uniform uView (*shader, "viewModelMatrix");
    juce::OpenGLShaderProgram::Uniform uCol  (*shader, "colour");

    uProj.setMatrix4 (proj.data(), 1, false);

    const GLint posLoc  = glGetAttribLocation (shader->getProgramID(), "position");
    const GLint normLoc = glGetAttribLocation (shader->getProgramID(), "normal");
    if (posLoc < 0 || normLoc < 0)
        return;
    glEnableVertexAttribArray ((GLuint) posLoc);
    glEnableVertexAttribArray ((GLuint) normLoc);

    // --- Grille ---------------------------------------------------------------
    uView.setMatrix4 (view.data(), 1, false);
    uCol.set (0.35f, 0.40f, 0.48f, 0.35f);
    glBindBuffer (GL_ARRAY_BUFFER, gridVbo);
    glVertexAttribPointer ((GLuint) posLoc,  3, GL_FLOAT, GL_FALSE, 6 * sizeof (float), (void*) 0);
    glVertexAttribPointer ((GLuint) normLoc, 3, GL_FLOAT, GL_FALSE, 6 * sizeof (float),
                           (void*) (3 * sizeof (float)));
    glDrawArrays (GL_LINES, 0, gridVerts);

    // --- Blobs : un mesh par piste active et visible --------------------------
    reader.readAll (snaps);

    for (const auto& s : snaps)
    {
        if (! s.active || proc.hidden[(size_t) s.slot].load())
            continue;

        const float db = juce::Decibels::gainToDecibels (s.data.rms, -60.0f);
        const float x  = s.data.pan * stage::panWidth;
        const float z  = juce::jmap (db, -60.0f, 0.0f, stage::zQuiet, stage::zLoud);
        const auto viewModel = m4::mul (view, m4::translate (x, 0.0f, z));

        uView.setMatrix4 (viewModel.data(), 1, false);
        uCol.set (s.data.colour[0], s.data.colour[1], s.data.colour[2], 0.85f);

        buildAndDrawBlob (s.data, s.slot);
    }

    glDisableVertexAttribArray ((GLuint) posLoc);
    glDisableVertexAttribArray ((GLuint) normLoc);
    glBindBuffer (GL_ARRAY_BUFFER, 0);
    glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
}

//------------------------------------------------------------------------------
/** Surface de révolution : rayon(y) = f(spectre). Reconstruite chaque frame,
    uploadée en STREAM_DRAW (buffers CPU réutilisés : zéro allocation). */
void Visualizer3D::buildAndDrawBlob (const gibson::TrackData& d, int slot)
{
    constexpr int rows = gibson::kNumBands;
    constexpr int segs = stage::radialSegs;

    auto& gpu = blobs[(size_t) slot];
    if (gpu.vbo == 0) glGenBuffers (1, &gpu.vbo);
    if (gpu.ibo == 0) glGenBuffers (1, &gpu.ibo);

    vertexScratch.clear();
    vertexScratch.reserve ((size_t) rows * (segs + 1) * 6);

    auto radiusAt = [&d] (int r)
    {
        const float m = d.spectrum[juce::jlimit (0, rows - 1, r)];
        return 0.06f + m * m * 1.8f;    // réponse quadratique = lecture plus claire
    };

    for (int r = 0; r < rows; ++r)
    {
        const float y   = ((float) r / (rows - 1)) * stage::freqHeight;
        const float rad = radiusAt (r);
        const float dR  = (radiusAt (r + 1) - radiusAt (r - 1)) * 0.5f
                            * (rows - 1) / stage::freqHeight;   // dRayon/dY

        for (int a = 0; a <= segs; ++a)
        {
            const float ang = juce::MathConstants<float>::twoPi * (float) a / segs;
            const float cx = std::cos (ang), sz = std::sin (ang);

            float nx = cx, ny = -dR, nz = sz;
            const float invLen = 1.0f / std::sqrt (nx*nx + ny*ny + nz*nz);

            vertexScratch.insert (vertexScratch.end(),
                { cx * rad, y, sz * rad,
                  nx * invLen, ny * invLen, nz * invLen });
        }
    }

    if (indexScratch.empty())
    {
        indexScratch.reserve ((size_t) (rows - 1) * segs * 6);
        for (int r = 0; r < rows - 1; ++r)
            for (int a = 0; a < segs; ++a)
            {
                const auto i0 = (uint32_t) (r * (segs + 1) + a);
                const auto i1 = i0 + 1;
                const auto i2 = i0 + (uint32_t) (segs + 1);
                const auto i3 = i2 + 1;
                indexScratch.insert (indexScratch.end(), { i0, i2, i1,  i1, i2, i3 });
            }
    }

    glBindBuffer (GL_ARRAY_BUFFER, gpu.vbo);
    glBufferData (GL_ARRAY_BUFFER,
                  (GLsizeiptr) (vertexScratch.size() * sizeof (float)),
                  vertexScratch.data(), GL_STREAM_DRAW);

    if (gpu.indexCount == 0)
    {
        glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, gpu.ibo);
        glBufferData (GL_ELEMENT_ARRAY_BUFFER,
                      (GLsizeiptr) (indexScratch.size() * sizeof (uint32_t)),
                      indexScratch.data(), GL_STATIC_DRAW);
        gpu.indexCount = (int) indexScratch.size();
    }
    else
        glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, gpu.ibo);

    const GLint posLoc  = glGetAttribLocation (shader->getProgramID(), "position");
    const GLint normLoc = glGetAttribLocation (shader->getProgramID(), "normal");
    glVertexAttribPointer ((GLuint) posLoc,  3, GL_FLOAT, GL_FALSE, 6 * sizeof (float), (void*) 0);
    glVertexAttribPointer ((GLuint) normLoc, 3, GL_FLOAT, GL_FALSE, 6 * sizeof (float),
                           (void*) (3 * sizeof (float)));

    glDrawElements (GL_TRIANGLES, gpu.indexCount, GL_UNSIGNED_INT, nullptr);
}

//------------------------------------------------------------------------------
// Caméra orbitale
//------------------------------------------------------------------------------
void Visualizer3D::mouseDown (const juce::MouseEvent& e)
{
    lastMouse = e.position;
}

void Visualizer3D::mouseDrag (const juce::MouseEvent& e)
{
    const auto delta = e.position - lastMouse;
    lastMouse = e.position;
    camYaw   += delta.x * 0.008f;
    camPitch  = juce::jlimit (-0.2f, 1.35f, camPitch + delta.y * 0.008f);
}

void Visualizer3D::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    camDist = juce::jlimit (5.0f, 45.0f, camDist - w.deltaY * 4.0f);
}

//==============================================================================
// ReceiverEditor
//==============================================================================
ReceiverEditor::ReceiverEditor (ReceiverProcessor& p)
    : AudioProcessorEditor (p), proc (p), visualizer (p)
{
    cachedPath = gibson::MixReader::getPath();

    addAndMakeVisible (visualizer);
    addAndMakeVisible (trackPanel);
    addAndMakeVisible (testButton);

    testButton.onClick = [this]
    {
        testActive = ! testActive;
        testButton.setButtonText (testActive ? "Arreter la piste TEST"
                                             : "Injecter une piste TEST");
        if (! testActive)
            testWriter.release();
    };

    setResizable (true, true);
    setResizeLimits (640, 420, 4096, 2160);
    setSize (960, 620);
    startTimerHz (15);
}

ReceiverEditor::~ReceiverEditor()
{
    testWriter.release();
}

void ReceiverEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff181b20));
    g.setColour (juce::Colours::white.withAlpha (0.8f));
    g.setFont (14.0f);
    g.drawText ("PISTES", getWidth() - 180, 8, 160, 20, juce::Justification::left);

    // ---- Bandeau de diagnostic (bande réservée : jamais recouvert par le GL)
    auto f = footerBounds.reduced (10, 1);
    g.setFont (11.0f);

    const bool ipcOk = visualizer.reader.isAttached();
    const auto glSt  = visualizer.getGLStatus();
    const bool glOk  = (glSt == "OK");

    g.setColour (ipcOk ? juce::Colours::limegreen : juce::Colours::orangered);
    g.drawText (ipcOk ? "IPC: connecte"
                      : "IPC: ECHEC - " + visualizer.reader.getError(),
                f.removeFromTop (14), juce::Justification::left);

    g.setColour (glOk ? juce::Colours::limegreen : juce::Colours::orangered);
    g.drawText ("GL: " + glSt, f.removeFromTop (14), juce::Justification::left);

    g.setColour (juce::Colours::white.withAlpha (0.45f));
    g.drawText ("Pistes actives: " + juce::String (rows.size()) + "   |   " + cachedPath,
                f, juce::Justification::left);
}

void ReceiverEditor::resized()
{
    auto area = getLocalBounds();

    auto right = area.removeFromRight (190);
    right.removeFromTop (34);                                    // titre "PISTES"
    testButton.setBounds (right.removeFromBottom (44).reduced (8, 8));
    trackPanel.setBounds (right.reduced (8, 0));

    footerBounds = area.removeFromBottom (46);                   // bande diagnostic
    visualizer.setBounds (area);

    int y = 0;
    for (auto& r : rows)
    {
        if (r.toggle) r.toggle->setBounds (0, y, trackPanel.getWidth(), 26);
        y += 28;
    }
}

//------------------------------------------------------------------------------
/** Piste synthétique : bosse spectrale mobile + pan/volume animés.
    Si elle apparaît à l'écran, TOUT le pipeline Receiver fonctionne
    (mémoire partagée, lecture, panneau, rendu) — le problème serait
    alors côté Sender uniquement. */
void ReceiverEditor::publishTestTrack()
{
    if (! testWriter.isAttached() && ! testWriter.attach())
        return;

    testPhase += 1.0 / 15.0;

    gibson::TrackData d;
    std::memcpy (d.name, "TEST", 5);
    d.colour[0] = 1.0f; d.colour[1] = 0.55f; d.colour[2] = 0.1f;

    d.pan  = 0.6f  * (float) std::sin (testPhase * 0.5);
    d.rms  = 0.28f + 0.20f * (float) std::sin (testPhase * 1.3);
    d.peak = d.rms;
    d.correlation = 1.0f;

    const float centre = 0.5f + 0.4f * (float) std::sin (testPhase * 0.35);
    for (int b = 0; b < gibson::kNumBands; ++b)
    {
        const float xNorm = (float) b / (gibson::kNumBands - 1);
        const float t     = (xNorm - centre) / 0.08f;
        d.spectrum[b]     = 0.85f * std::exp (-t * t);
    }

    testWriter.publish (d);
}

//------------------------------------------------------------------------------
void ReceiverEditor::timerCallback()
{
    // Reconnexion IPC automatique (~toutes les 2 s si échec)
    if (! visualizer.reader.isAttached() && --ipcRetryCountdown <= 0)
    {
        visualizer.reader.attach();
        ipcRetryCountdown = 30;
    }

    if (testActive)
        publishTestTrack();

    // ---- Reconstruction du panneau si la liste des pistes a changé ----------
    std::array<gibson::MixReader::Snapshot, gibson::kMaxTracks> panelSnaps;
    visualizer.reader.readAll (panelSnaps);

    bool changed = (rows.size() != (size_t) std::count_if (panelSnaps.begin(), panelSnaps.end(),
                        [] (const auto& s) { return s.active; }));

    if (! changed)
    {
        size_t i = 0;
        for (const auto& s : panelSnaps)
            if (s.active && (i >= rows.size()
                             || rows[i].slot != s.slot
                             || rows[i].toggle->getButtonText()
                                  != juce::String (juce::CharPointer_UTF8 (s.data.name))))
            { changed = true; break; }
            else if (s.active) ++i;
    }

    if (changed)
    {
        rows.clear();
        for (const auto& s : panelSnaps)
        {
            if (! s.active) continue;

            TrackRow r;
            r.slot   = s.slot;
            r.colour = juce::Colour::fromFloatRGBA (s.data.colour[0], s.data.colour[1],
                                                    s.data.colour[2], 1.0f);
            r.toggle = std::make_unique<juce::ToggleButton> (
                           juce::String (juce::CharPointer_UTF8 (s.data.name)));
            r.toggle->setToggleState (! proc.hidden[(size_t) s.slot].load(),
                                      juce::dontSendNotification);
            r.toggle->setColour (juce::ToggleButton::textColourId, r.colour);
            r.toggle->setColour (juce::ToggleButton::tickColourId, r.colour);

            const int slot = s.slot;
            auto* self = this;
            r.toggle->onClick = [self, slot]
            {
                for (auto& row : self->rows)
                    if (row.slot == slot)
                        self->proc.hidden[(size_t) slot].store (! row.toggle->getToggleState());
            };

            trackPanel.addAndMakeVisible (*r.toggle);
            rows.push_back (std::move (r));
        }
        resized();
    }

    repaint (footerBounds);   // bandeau de diagnostic vivant
}

//==============================================================================
juce::AudioProcessorEditor* ReceiverProcessor::createEditor()
{
    return new ReceiverEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ReceiverProcessor();
}
