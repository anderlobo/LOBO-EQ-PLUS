#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>
#include <map>
#include <optional>
#include "PluginProcessor.h"
#include "LoboLook.h"

// Lista de presets que tambien avisa al elegir el que ya esta puesto
class PresetBox : public juce::ComboBox
{
public:
    std::function<void()> onSamePick;
    void showPopup() override;
    void pick(int id);
};

// Mueve despacio y cada pixel es el paso minimo (0.01 dB); mueve rapido y recorre todo el rango. Con Shift, siempre fino.
struct FineDrag
{
    double lastMs = 0.0, speed = 0.0; // pixeles por segundo
    juce::Point<float> last;
    void start(juce::Point<float> at);
    double move(juce::Point<float> at, bool horizontal, bool fine); // pixeles ya multiplicados
};

// Igual con la rueda: un paso suelto es minimo; girando seguido, crece. Devuelve 1..50
struct WheelPace
{
    double lastMs = 0.0;
    double next(bool fine);
};

class FineSlider : public juce::Slider, private juce::Timer
{
public:
    void setFine(double step, bool relative) { fineStep = step; fineRelative = relative; }
    void finish(); // cierra el gesto abierto (al cambiar de banda o cerrar la ventana)
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    enum class Part { value, low, high };
    void timerCallback() override { finish(); }
    double read() const;
    double trackLength() const;
    void write(double v);
    double smallest(double v) const { return fineRelative ? juce::jmax(std::abs(v) * fineStep, getInterval() * 0.5) : fineStep; }
    double fineStep = 0.01, running = 0.0;
    bool fineRelative = false, dragging = false;
    Part part = Part::value;
    FineDrag pace;
    WheelPace wheel;
    juce::Time lastWheel;
    std::optional<ScopedDragNotification> gesture;
};

// Ventana "Sobre mi": cubre el plugin y se cierra con un clic
class AboutBox : public juce::Component
{
public:
    std::function<void(juce::Graphics&, juce::Rectangle<int>)> onPaint;
    void paint(juce::Graphics& g) override { if (onPaint) onPaint(g, getLocalBounds()); }
    void mouseDown(const juce::MouseEvent&) override { setVisible(false); }
};

class LoboEQ4AudioProcessorEditor : public juce::AudioProcessorEditor,
                                   private juce::Timer
{
public:
    explicit LoboEQ4AudioProcessorEditor(LoboEQ4AudioProcessor&);
    ~LoboEQ4AudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void setScaleFactor(float newScale) override; // la del DAW; se multiplica por la que elige el usuario

private:
    float hostScale = 1.0f;
    void applyScale() { juce::AudioProcessorEditor::setScaleFactor(hostScale * uiScale); }
    void timerCallback() override;
    void selectBand(int band);
    static juce::PropertiesFile::Options hintPrefs(); // preferencia comun a todas las instancias
    juce::String hintAt(juce::Point<int> pos);
    bool showHints = true;
    juce::String hintText;
    void setBandPanelVisible(bool visible);
    void loadPreset(int index);
    void saveView();
    void deleteFrom(int band);
    void deleteBands(std::vector<int> bands);
    void refreshSoloButton();
    void newStep(const juce::String& name); // cada accion es un paso propio de Undo
    void stepHistory(bool back);
    void dropMissingBands();
    int nodeAt(juce::Point<float> at) const;
    double wheelMs = 0.0;
    int wheelBand = -1;
    float wheelQ = 1.0f; // sin redondear, para que los pasos muy pequenos tambien sumen
    void paintAbout(juce::Graphics&, juce::Rectangle<int> bounds);
    AboutBox about;
    bool guidePage = false; // la misma ventana sirve para la guia rapida
    void paintGuide(juce::Graphics&, juce::Rectangle<int> bounds);
    juce::SharedResourcePointer<look::Faces> faces; // mantiene la letra cargada mientras la ventana exista
    bool deleteWasDown = false, soloGrab = false, soloMoved = false;
    int soloBefore = -1;
    juce::Point<float> soloStart, dragOffset;
    static constexpr int userId = 100, saveId = 100000, folderId = 100001;
    int currentPreset = 1;
    juce::String shownPreset { "?" };
    void rememberPreset(const juce::String& name, bool undoable = true); // los del usuario llevan un * delante
    void syncPresetName();
    juce::Array<juce::File> userPresets;
    std::unique_ptr<juce::FileChooser> chooser;
    static juce::File presetFolder();
    void refreshPresets();
    void stepPreset(int direction);
    void savePreset();
    bool writePreset(const juce::File&);
    void loadUserPreset(const juce::File&);
    void extrasToDefault(int band);

    std::vector<juce::RangedAudioParameter*> heldParams; // parametros que se estan arrastrando
    void holdParam(const juce::String& id);
    void holdBand(int band);
    void releaseParams();

    int panelHeight() const { return showDynSection ? 150 : 118; }
    void syncDynRow();
    void syncTypeControls();
    bool canSplit() const;
    bool valueShown(juce::Slider&) const;
    FineDrag outDrag;
    WheelPace wheelPace;
    double outRunning = 0.0;
    juce::Point<float> dragMouse, dragLast;
    void finishKnobs();
    void nudgeOutput(float notches, bool fine);
    void showOutputKnob(bool show);
    juce::Rectangle<float> analyzerPopup() const { return { analyzerBtnRect.getRight() - 222.0f, float(getHeight() - 250), 232.0f, 208.0f }; }
    juce::Rectangle<float> outPopup() const { return { float(getWidth() - 100), float(getHeight() - 156), 92.0f, 114.0f }; }
    float unscaled(float shownDb, float fallback) const
    {
        const float k = audioProcessor.apvts.getRawParameterValue("gain_scale")->load() * 0.01f;
        return k < 0.05f ? fallback : juce::jlimit(-30.0f, 30.0f, shownDb / k);
    }

    float freqToX(float freq, juce::Rectangle<float> area) const;
    float xToFreq(float x, juce::Rectangle<float> area) const;
    float dbToY(float db, juce::Rectangle<float> area) const;
    float yToDb(float y, juce::Rectangle<float> area) const;

    void drawGrid(juce::Graphics& g, juce::Rectangle<float> area);
    void drawSpectrum(juce::Graphics& g, juce::Rectangle<float> area);
    void drawEQCurves(juce::Graphics& g, juce::Rectangle<float> area);
    void drawNodeMiniPill(juce::Graphics& g, juce::Rectangle<float> area);
    void drawSoloZone(juce::Graphics& g, juce::Rectangle<float> area, int band);
    void drawMeters(juce::Graphics& g, juce::Rectangle<float> area);

    LoboEQ4AudioProcessor& audioProcessor;
    LoboLookAndFeel lnf;

    static constexpr float maxFreq = 34000.0f; // deja sitio al nodo de 30 kHz
    static constexpr int numPoints = 680;
    float analyzerFloor() const { const int id = specRangeBox.getSelectedId(); return id == 1 ? -60.0f : (id == 2 ? -90.0f : -120.0f); }
    static float traceFloor(float floorDb) { return 1.0f - 200.0f / -floorDb; } // la curva baja hasta -200 dB
    using Trace = std::array<float, numPoints>;
    juce::TextButton scaleButton { "100%" }, fullButton { "Full" };
    float uiScale = 1.0f;
    bool isFull = false;
    juce::Point<int> normalSize { 1080, 620 };
    float holdL = 0.0f, holdR = 0.0f, peakMax = 0.0f;
    int holdTimerL = 0, holdTimerR = 0;
    juce::uint32 scSeenMs = 0;
    Trace scopeData {}, preScopeData {}, scScopeData {}, grabScopeData {};
    static float pointFreq(int i) { return 10.0f * std::pow(maxFreq / 10.0f, float(i) / float(numPoints - 1)); }
    static int pointIndex(float f) { return juce::jlimit(0, numPoints - 1, juce::roundToInt(std::log(f / 10.0f) / std::log(maxFreq / 10.0f) * float(numPoints - 1))); }
    std::unique_ptr<juce::dsp::FFT> anFft;
    std::vector<float> anWindow, anTime, anMagA, anMagB;
    int analyzerWindow() const // muestras que mira cada analisis; a frecuencias de muestreo altas, el doble
    {
        return (384 << juce::jlimit(1, 4, specResBox.getSelectedId())) * (audioProcessor.getCurrentSampleRate() > 60000.0 ? 2 : 1);
    }
    int analyzerFft() const { return juce::nextPowerOfTwo(analyzerWindow() * 2); } // con ceros detras: la curva sale redonda
    std::vector<juce::dsp::Complex<float>> anIn, anOut;
    struct Feed { juce::uint32 lastA = 0, lastB = 0; double heardMs = 0.0; float dt = 0.0f; };
    Feed mainFeed, scFeed;
    bool spectrumPair(const LoboEQ4AudioProcessor::AnalyzerRing& a, const LoboEQ4AudioProcessor::AnalyzerRing& b, Feed&);

    // ritmo de dibujo: la interfaz nunca debe dejar sin tiempo al DAW
    void runFrame();
    bool countedVisible = false;
    double nextFrameMs = 0.0, lastTickMs = 0.0, lateness = 16.0, paintMs = 0.0;
    int skippedFrames = 0;
    double viewReadyMs = 0.0;
    bool dragPending = false;
    juce::Point<float> dragPos;
    struct DragStart { int band; float freq, gain; };
    std::vector<DragStart> dragStarts; // como estaba cada banda al empezar a arrastrar
    void beginDrag(int band, juce::Point<float> mouse);
    double lastDragMs = 0.0;
    void moveDraggedBand(juce::Point<float> position);
    std::pair<float, float> lastFoot { -1000.0f, -1.0f };
    juce::Image backdrop;
    std::array<float, 4> backdropKey {};
    void drawBackdrop(juce::Graphics&);
    struct CurveCache { std::array<float, 9> key {}; std::vector<float> db; };
    std::array<CurveCache, LoboEQ4AudioProcessor::numBands> restCurves, moveCurves, rangeCurves;
    float refinePeak(float approx);
    void updateTrace(const std::vector<float>& magnitudes, Trace&, float dt, float floorDb);


    bool hasSignal = false;
    float meterL = 0.0f, meterR = 0.0f;
    float displayMeterDb = -99.0f;
    int meterTextCounter = 0;
    double lastTimerMs = 0.0;

    int hoverBand = -1, pillBand = -1;
    juce::Rectangle<float> pillRect, pillTypeRect, pillSlopeRect;
    // el cuadrito del nodo se va solo a los 4 segundos; sus valores se arrastran, giran con la rueda o se escriben
    std::array<juce::Rectangle<float>, 3> pillValueRect {};
    static constexpr const char* pillKeys[3] = { "freq", "gain", "q" };
    int pillFor = -1, pillDrag = -1, pillEditing = -1, pillEditBand = -1;
    bool pillMoved = false;
    double pillSeenMs = 0.0, pillRunning = 0.0;
    FineDrag pillPace;
    struct ValueEditor : juce::TextEditor { void mouseDoubleClick(const juce::MouseEvent&) override { selectAll(); } };
    ValueEditor pillEdit;
    void wakePill(int band) { pillFor = band; pillSeenMs = juce::Time::getMillisecondCounterHiRes(); }
    int pillValueAt(juce::Point<float> p) const;
    void nudgePill(int which, double steps);
    void openPillEdit(int which);
    void closePillEdit(bool keep);
    juce::Point<int> lastPanelOrigin;
    juce::Point<float> nodePos(int band) const;
    juce::Point<int> panelOrigin() const;
    void showPillMenu(const char* suffix, juce::Rectangle<float> at);
    int selectedBand = 0;
    int draggingBand = -1;
    bool showBandPanel = false;
    bool showDynSection = false;
    float viewRangeDb = 12.0f;

    bool frozen = false; // Freeze: la curva no cae y guarda los maximos
    bool specPre = true, specPost = true, specSC = false, specCollision = true;
    bool showAnalyzerPopup = false;

    std::array<juce::Colour, LoboEQ4AudioProcessor::numBands> bandColours;

    juce::TextButton undoButton { "Undo" }, redoButton { "Redo" };
    juce::TextButton abButton { "A/B" }, copyButton { "Copy" };
    juce::TextButton prevPresetBtn { "<" }, nextPresetBtn { ">" }, sketchButton { "Sketch" }, helpButton { "Help" };
    PresetBox presetBox;
    juce::ComboBox phaseBox;

    juce::ToggleButton autoGainBtn { "Auto" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> autoGainAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> phaseAtt;

    juce::ComboBox specResBox, specSpeedBox, specRangeBox, specTiltBox;
    juce::ToggleButton specPreBtn { "Pre" }, specPostBtn { "Post" }, specSCBtn { "SC" }, specColBtn { "Collisions" }, freezeBtn { "Freeze" };
    static constexpr float tilts[5] = { 0.0f, 1.5f, 3.0f, 4.5f, 6.0f }; // dB por octava
    float tiltDb() const { return tilts[juce::jlimit(0, 4, specTiltBox.getSelectedId() - 1)]; }
    void showAnalyzerPanel(bool show);

    FineSlider freqSlider, gainSlider, qSlider, dynSlider, atkSlider, relSlider, densitySlider, thrSlider, scSlider, gainScaleSlider, outKnob;
    juce::ComboBox typeBox, slopeBox, placementBox;
    juce::ToggleButton bypassButton { "BYP" }, scBandButton { "SC" }, autoThrButton { "Auto" };
    juce::TextButton soloBandBtn { "S" }, deleteBandBtn { "X" };
    juce::TextButton dynToggleBtn { "Dyn" };
    juce::TextButton splitBandBtn { "Split" };
    juce::TextButton prevBandBtn { "<" }, nextBandBtn { ">" }, specBandBtn { "Spectral" }, duckBtn { "Duck" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> specAtt, duckAtt;
    bool sizeReady = false;
    void stepBand(int direction);
    float scaleY(float db, float floorDb) const { return juce::jmap(db, floorDb, 0.0f, float(getHeight() - 38), 70.0f); }

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> freqAtt, gainAtt, qAtt, dynAtt, atkAtt, relAtt, densityAtt, thrAtt, gainScaleAtt, outAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> typeAtt, slopeAtt, placementAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAtt, scBandAtt, autoThrAtt;

    juce::Rectangle<float> analyzerBtnRect, outGainRect, helpBtnRect, powerBtnRect, rangeBadgeRect;
    juce::Rectangle<float> miniSoloRect, miniBypRect, miniDelRect, bandPanelPillRect;

    bool isMarqueeSelecting = false;
    bool draggingOutGain = false;
    bool sketchMode = false, isSketching = false;
    std::vector<juce::Point<float>> sketchPoints;
    std::array<float, LoboEQ4AudioProcessor::SharedSpectrumHub::numBins> collisionBins {};
    juce::Point<float> marqueeStart;
    juce::Rectangle<float> marqueeRect;
    std::vector<int> multiSelectedBands;

    bool grabActive = false;
    float grabFreq = 0.0f, grabDb = -90.0f;
    juce::Point<float> lastMousePos { -1.0f, -1.0f };
    double hoverStartMs = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LoboEQ4AudioProcessorEditor)
};
