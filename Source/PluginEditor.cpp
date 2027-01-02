#include "PluginEditor.h"
#include <algorithm>

#ifndef JucePlugin_VersionString
 #define JucePlugin_VersionString "dev"
#endif

#if JUCE_WINDOWS
extern "C" __declspec(dllimport) unsigned long __stdcall GetQueueStatus(unsigned int);
#endif

// En Windows los mensajes de dibujo pasan por delante del mouse y el teclado. Si hay clics
// esperando (en el plugin o en el DAW), se salta el cuadro para que se atiendan primero.
static bool inputIsWaiting()
{
   #if JUCE_WINDOWS
    return (GetQueueStatus(0x0005) >> 16) != 0; // QS_KEY | QS_MOUSEBUTTON (mover el mouse no cuenta)
   #else
    return false;
   #endif
}

static int visibleEditors = 0; // solo se usan en el hilo de la interfaz
static const void* activeEditor = nullptr; // ventana donde se esta arrastrando algo

void FineDrag::start(juce::Point<float> at)
{
    last = at;
    speed = 0.0;
    lastMs = juce::Time::getMillisecondCounterHiRes();
}

double FineDrag::move(juce::Point<float> at, bool horizontal, bool fine)
{
    const double now = juce::Time::getMillisecondCounterHiRes(), dt = juce::jmax(1.0, now - lastMs);
    const double px = horizontal ? double(at.x - last.x) : double(last.y - at.y);
    speed += (1.0 - std::exp(-dt / 40.0)) * (std::abs(px) * 1000.0 / dt - speed);
    last = at;
    lastMs = now;
    return px * (fine ? 0.2 : juce::jlimit(1.0, 25.0, std::pow(speed / 60.0, 1.2)));
}

double WheelPace::next(bool fine)
{
    const double now = juce::Time::getMillisecondCounterHiRes(), dt = juce::jmax(1.0, now - lastMs);
    lastMs = now;
    return fine ? 1.0 : juce::jlimit(1.0, 50.0, 62500.0 / (dt * dt)); // mas de un cuarto de segundo entre pasos: el minimo
}

double FineSlider::read() const { return part == Part::low ? getMinValue() : part == Part::high ? getMaxValue() : getValue(); }

void FineSlider::write(double v)
{
    running = juce::jlimit(getMinimum(), getMaximum(), v);
    if (part == Part::low)       setMinValue(juce::jmin(running, getMaxValue()), juce::sendNotificationSync);
    else if (part == Part::high) setMaxValue(juce::jmax(running, getMinValue()), juce::sendNotificationSync);
    else                         setValue(running, juce::sendNotificationSync);
}

void FineSlider::finish()
{
    stopTimer();
    dragging = false;
    gesture.reset();
}

void FineSlider::mouseDown(const juce::MouseEvent& e)
{
    finish();
    if (!isEnabled()) return;
    for (auto* c : getChildren())
        if (auto* label = dynamic_cast<juce::Label*>(c)) label->hideEditor(false);
    if (e.mods.isAltDown()) { mouseDoubleClick(e); return; }

    const auto at = e.getEventRelativeTo(this).position;
    part = Part::value;
    if (getSliderStyle() == TwoValueHorizontal)
    {
        const float lo = float(getPositionOfValue(getMinValue())), hi = float(getPositionOfValue(getMaxValue()));
        part = std::abs(at.x - lo) < std::abs(at.x - hi) || (lo == hi && at.x < lo) ? Part::low : Part::high;
    }
    gesture.emplace(*this);
    dragging = true;
    running = read();
    pace.start(at);
    if (getSliderStyle() == LinearHorizontal && std::abs(at.x - float(getPositionOfValue(running))) > 12.0f)
        write(proportionOfLengthToValue(juce::jlimit(0.0, 1.0, valueToProportionOfLength(running)
                                                     + double(at.x - float(getPositionOfValue(running))) / trackLength()))); // clic lejos del tirador: salta alli
}

double FineSlider::trackLength() const
{
    return juce::jmax(20.0, std::abs(double(getPositionOfValue(getMaximum()) - getPositionOfValue(getMinimum()))));
}

void FineSlider::mouseDrag(const juce::MouseEvent& e)
{
    if (!dragging) return;
    const auto at = e.getEventRelativeTo(this).position;
    const bool fine = e.mods.isShiftDown() || e.mods.isCtrlDown();
    if (isRotary())
    {
        write(running + pace.move(at, false, fine) * smallest(running));
        return;
    }
    // barras: a velocidad normal el tirador sigue al mouse; despacio, va de a pasos minimos
    const double px = double(at.x - pace.last.x);
    pace.move(at, true, fine);
    const double here = valueToProportionOfLength(running);
    const double target = proportionOfLengthToValue(juce::jlimit(0.0, 1.0, here + px / trackLength())), whole = target - running;
    const double least = juce::jmin(1.0, smallest(running) * std::abs(px) / juce::jmax(1.0e-9, std::abs(whole)));
    write(running + whole * (fine ? juce::jmax(least * 0.2, 0.05) : juce::jlimit(least, 1.0, std::pow(pace.speed / 200.0, 1.2))));
}

void FineSlider::mouseUp(const juce::MouseEvent&) { finish(); }

void FineSlider::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (!isEnabled() || !isScrollWheelEnabled() || getSliderStyle() == TwoValueHorizontal)
    {
        juce::Component::mouseWheelMove(e, w);
        return;
    }
    if (dragging || e.mods.isAnyMouseButtonDown() || e.eventTime == lastWheel) return; // a veces el mismo giro llega dos veces
    lastWheel = e.eventTime;
    part = Part::value;
    if (!gesture) gesture.emplace(*this);
    if (!isTimerRunning() || std::abs(running - getValue()) > getInterval()) running = getValue();
    startTimer(500); // un giro seguido es un solo gesto y un solo paso de Undo

    const double notches = double((std::abs(w.deltaX) > std::abs(w.deltaY) ? -w.deltaX : w.deltaY) * (w.isReversed ? -1.0f : 1.0f)) / 0.234;
    const double least = fineRelative ? juce::jmax(smallest(running), getInterval()) : juce::jmax(fineStep, getInterval());
    const double most = juce::jmax(least, fineRelative ? std::abs(running) * 0.06 : (getMaximum() - getMinimum()) * 0.008);
    write(running + notches * juce::jmin(most, least * wheel.next(e.mods.isShiftDown() || e.mods.isCtrlDown())));
}

// Trazo con los puntos justos: los tramos rectos no llevan un punto por pixel
template <typename GetY>
static juce::Path lightPath(int count, float x0, GetY&& getY)
{
    juce::Path p;
    // una recta vale mientras pase a menos de 'slack' px de TODOS los puntos que se salta
    constexpr float slack = 0.05f;
    float lastX = 0.0f, lastY = getY(0), prevY = lastY, low = -1.0e9f, high = 1.0e9f;
    p.startNewSubPath(x0, lastY);
    for (int i = 1; i < count; ++i)
    {
        const float y = getY(i);
        float run = float(i) - lastX, tilt = (y - lastY) / run;
        if (tilt < low || tilt > high)
        {
            p.lineTo(x0 + float(i - 1), prevY);
            lastX = float(i - 1);
            lastY = prevY;
            low = -1.0e9f; high = 1.0e9f;
            run = 1.0f; tilt = y - lastY;
        }
        low  = juce::jmax(low,  tilt - slack / run);
        high = juce::jmin(high, tilt + slack / run);
        prevY = y;
    }
    p.lineTo(x0 + float(count - 1), prevY);
    return p;
}

// ----- EQ Sketch: busca las bandas que mejor siguen el trazo
struct SketchBand { int type = 0; double f = 1000.0, g = 0.0, q = 1.0; };

static double sketchDb(const SketchBand& b, double f)
{
    using P = LoboEQ4AudioProcessor;
    return 10.0 * std::log10(juce::jmax(1.0e-20, P::analogPower(P::analogStage(b.type, 1, 0, float(b.q), float(b.g)), f / b.f)));
}

static std::vector<SketchBand> fitSketch(const std::vector<double>& freqs, const std::vector<double>& target, int maxBands)
{
    const size_t n = freqs.size();
    auto curve = [&](const std::vector<SketchBand>& bands)
    {
        std::vector<double> y(n, 0.0);
        for (const auto& b : bands)
            for (size_t i = 0; i < n; ++i) y[i] += sketchDb(b, freqs[i]);
        return y;
    };
    auto cost = [&](const std::vector<SketchBand>& bands)
    {
        const auto y = curve(bands);
        double c = 0.0;
        for (size_t i = 0; i < n; ++i) c += (y[i] - target[i]) * (y[i] - target[i]);
        for (const auto& b : bands) c += 0.002 * b.g * b.g; // evita bandas enormes que se cancelan
        return c / double(n);
    };
    auto moved = [](SketchBand b, int k, double d)
    {
        if (k == 0) b.f = juce::jlimit(12.0, 28000.0, b.f * std::exp(d));
        if (k == 1) b.g = juce::jlimit(-24.0, 24.0, b.g + d);
        if (k == 2) b.q = juce::jlimit(0.2, b.type == 0 ? 8.0 : 1.4, b.q * std::exp(d));
        return b;
    };
    // Levenberg-Marquardt sobre frecuencia, ganancia y Q de todas las bandas a la vez
    auto refine = [&](std::vector<SketchBand>& bands, int rounds)
    {
        const size_t m = bands.size() * 3;
        double lambda = 0.05, now = cost(bands);
        for (int r = 0; r < rounds; ++r)
        {
            const auto y = curve(bands);
            std::vector<double> J(n * m), A(m * m, 0.0), v(m, 0.0);
            for (size_t p = 0; p < m; ++p)
            {
                const auto& b = bands[p / 3];
                const double h = p % 3 == 1 ? 0.02 : 0.005;
                const auto up = moved(b, int(p % 3), h);
                for (size_t i = 0; i < n; ++i) J[i * m + p] = (sketchDb(up, freqs[i]) - sketchDb(b, freqs[i])) / h;
            }
            for (size_t i = 0; i < n; ++i)
                for (size_t p = 0; p < m; ++p)
                {
                    v[p] += J[i * m + p] * (target[i] - y[i]);
                    for (size_t q = 0; q < m; ++q) A[p * m + q] += J[i * m + p] * J[i * m + q];
                }
            for (size_t p = 1; p < m; p += 3) { A[p * m + p] += 0.002; v[p] -= 0.002 * bands[p / 3].g; }
            for (size_t p = 0; p < m; ++p) A[p * m + p] += lambda * (A[p * m + p] + 1.0e-3 * double(n));
            for (size_t p = 0; p < m; ++p) // Gauss
            {
                const double pivot = A[p * m + p];
                if (std::abs(pivot) < 1.0e-12) return;
                for (size_t q = p + 1; q < m; ++q)
                {
                    const double k = A[q * m + p] / pivot;
                    for (size_t c = p; c < m; ++c) A[q * m + c] -= k * A[p * m + c];
                    v[q] -= k * v[p];
                }
            }
            for (size_t p = m; p-- > 0;)
            {
                for (size_t c = p + 1; c < m; ++c) v[p] -= A[p * m + c] * v[c];
                v[p] /= A[p * m + p];
            }
            auto next = bands;
            for (size_t p = 0; p < m; ++p)
                next[p / 3] = moved(next[p / 3], int(p % 3), p % 3 == 1 ? juce::jlimit(-6.0, 6.0, v[p]) : juce::jlimit(-0.7, 0.7, v[p]));
            const double after = cost(next);
            if (after < now)
            {
                const bool settled = now - after < 1.0e-5;
                bands = next;
                now = after;
                lambda = juce::jmax(1.0e-4, lambda * 0.4);
                if (settled) break;
            }
            else if ((lambda *= 4.0) > 1.0e4) break;
        }
        return;
    };

    std::vector<SketchBand> best;
    double bestCost = cost(best);
    while (int(best.size()) < maxBands)
    {
        const auto y = curve(best);
        double worst = 0.0;
        for (size_t i = 0; i < n; ++i) worst = juce::jmax(worst, std::abs(target[i] - y[i]));
        if (worst < 0.35) break;
        std::vector<SketchBand> winner;
        double winnerCost = bestCost;
        for (int type = 0; type < 3; ++type)
            for (int at = 0; at < 8; ++at) // prueba en varios sitios: campana, shelf de graves y de agudos
            {
                const size_t i = size_t((double(at) + 0.5) / 8.0 * double(n));
                double g = target[i] - y[i];
                if (type == 1) g = target.front() - y.front();
                if (type == 2) g = target.back() - y.back();
                if (std::abs(g) < 0.2) continue;
                auto trial = best;
                trial.push_back({ type, freqs[i], g, type == 0 ? 1.2 : 1.0 });
                refine(trial, 12);
                if (const double c = cost(trial); c < winnerCost) { winnerCost = c; winner = trial; }
            }
        if (winner.empty() || winnerCost > bestCost * 0.9) break; // otra banda ya no aporta
        refine(winner, 40);
        best = winner;
        bestCost = cost(best);
    }
    best.erase(std::remove_if(best.begin(), best.end(), [](const SketchBand& b) { return std::abs(b.g) < 0.25; }), best.end());
    return best;
}

// Cambio de un solo paso, con aviso de inicio y fin para grabar bien la automatizacion
// 6 dB/oct solo existe en shelves y cortes; en los demas el minimo es 12
static bool hasSixDb(int type) { return type >= 1 && type <= 4; }

// cortes, Notch, Band Pass y All Pass no tienen ganancia: su nodo va siempre sobre la linea de 0 dB
static bool onZeroLine(int type) { return type >= 3 && type != 7; }

static void touch(juce::RangedAudioParameter* p, float value)
{
    p->beginChangeGesture();
    p->setValueNotifyingHost(value);
    p->endChangeGesture();
}

static const juce::StringArray factoryPresets { "Default Setting", "Vocal Clarity", "Warm Master", "De-Harsh", "Sub Tight" };
static const juce::StringArray extraKeys { "dyn", "atk", "rel", "density", "spec", "duck", "sc", "thrauto", "thr", "sclo", "schi" };

LoboEQ4AudioProcessorEditor::LoboEQ4AudioProcessorEditor(LoboEQ4AudioProcessor& p)
    : AudioProcessorEditor(&p), audioProcessor(p)
{
    setLookAndFeel(&lnf);
    const auto& saved = audioProcessor.apvts.state;
    const int savedW = juce::jlimit(820, 3840, int(saved.getProperty("uiW", 1080)));
    const int savedH = juce::jlimit(480, 2160, int(saved.getProperty("uiH", 620)));
    isFull = bool(saved.getProperty("uiFull", false));
    normalSize = { int(saved.getProperty("uiNormalW", 1080)), int(saved.getProperty("uiNormalH", 620)) };
    setResizable(true, true);
    setResizeLimits(820, 480, 3840, 2160);

    addAndMakeVisible(scaleButton);
    addAndMakeVisible(fullButton);
    for (auto* b : { &undoButton, &redoButton, &abButton, &copyButton, &sketchButton, &helpButton, &scaleButton, &fullButton })
        b->getProperties().set("flat", true);
    for (auto& it : { std::pair<juce::TextButton*, const char*> { &undoButton, "undo" }, { &redoButton, "redo" }, { &prevPresetBtn, "prev" }, { &nextPresetBtn, "next" }, { &sketchButton, "pencil" }, { &fullButton, "full" } })
        it.first->getProperties().set("icon", it.second);
    fullButton.getProperties().set("state", isFull ? "in" : "out");
    abButton.getProperties().set("ab", audioProcessor.abIsB ? "B" : "A");
    presetBox.getProperties().set("look", "title");
    phaseBox.getProperties().set("look", "foot");
    uiScale = float(audioProcessor.apvts.state.getProperty("uiScale", 1.0));
    scaleButton.setButtonText(juce::String(juce::roundToInt(uiScale * 100.0f)) + "%");
    applyScale();
    scaleButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel(&lnf);
        for (int pct : { 75, 100, 125, 150 })
            menu.addItem(pct, juce::String(pct) + "%", true, pct == juce::roundToInt(uiScale * 100.0f));
        juce::Component::SafePointer<LoboEQ4AudioProcessorEditor> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(scaleButton),
                           [safe](int pct) mutable
        {
            if (safe == nullptr || pct == 0) return;
            safe->uiScale = float(pct) / 100.0f;
            safe->audioProcessor.apvts.state.setProperty("uiScale", safe->uiScale, nullptr);
            safe->scaleButton.setButtonText(juce::String(pct) + "%");
            safe->applyScale();
        });
    };
    fullButton.onClick = [this]
    {
        if (isFull)
            setSize(normalSize.x, normalSize.y);
        else if (auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds()))
        {
            normalSize = { getWidth(), getHeight() };
            const auto screen = display->userArea;
            setSize(juce::roundToInt(float(screen.getWidth() - 24) / uiScale),
                    juce::roundToInt(float(screen.getHeight() - 90) / uiScale)); // margen para el marco del DAW
        }
        else
            return;
        isFull = !isFull;
        fullButton.getProperties().set("state", isFull ? "in" : "out");
        fullButton.repaint();
        audioProcessor.apvts.state.setProperty("uiFull", isFull, nullptr);
        audioProcessor.apvts.state.setProperty("uiNormalW", normalSize.x, nullptr);
        audioProcessor.apvts.state.setProperty("uiNormalH", normalSize.y, nullptr);
    };

    for (int i = 0; i < LoboEQ4AudioProcessor::numBands; ++i)
    {
        float hue = std::fmod(float(i) * 0.137f + 0.08f, 1.0f);
        bandColours[size_t(i)] = juce::Colour::fromHSV(hue, 0.85f, 0.95f, 1.0f);
    }

    if (!audioProcessor.abUsed) audioProcessor.abOther = audioProcessor.apvts.copyState(); // sin usar A/B, la otra es como estaba al abrir

    auto styleBtn = [](juce::TextButton& b)
    {
        b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff232630));
        b.setColour(juce::TextButton::textColourOffId, juce::Colours::white.withAlpha(0.88f));
    };

    styleBtn(undoButton);
    undoButton.onClick = [this] { stepHistory(true); };
    addAndMakeVisible(undoButton);

    styleBtn(redoButton);
    redoButton.onClick = [this] { stepHistory(false); };
    addAndMakeVisible(redoButton);

    styleBtn(abButton);
    abButton.onClick = [this]
    {
        auto& P = audioProcessor;
        const auto now = P.apvts.copyState();
        const auto next = P.abOther.isValid() ? P.abOther.createCopy() : now.createCopy();
        {
            const juce::ScopedLock lock(P.abLock);
            P.abOther = now;
            P.abIsB = !P.abIsB;
            P.abUsed = true;
        }
        P.apvts.replaceState(next);
        abButton.getProperties().set("ab", P.abIsB ? "B" : "A");
        abButton.repaint();
        saveView(); // A/B cambia el sonido, no la vista
        multiSelectedBands.clear();
        dropMissingBands();
        selectBand(selectedBand);
        repaint();
    };
    addAndMakeVisible(abButton);

    styleBtn(copyButton);
    copyButton.onClick = [this]
    {
        const auto now = audioProcessor.apvts.copyState();
        const juce::ScopedLock lock(audioProcessor.abLock);
        audioProcessor.abOther = now;
        audioProcessor.abUsed = true;
    };
    addAndMakeVisible(copyButton);

    refreshPresets();
    syncPresetName();
    presetBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0x00000000));
    presetBox.setColour(juce::ComboBox::outlineColourId, juce::Colour(0x00000000));
    presetBox.setColour(juce::ComboBox::textColourId, juce::Colours::white.withAlpha(0.88f));
    presetBox.onSamePick = [this] { presetBox.onChange(); }; // elegir el que ya esta puesto lo vuelve a cargar
    presetBox.onChange = [this]
    {
        const int id = presetBox.getSelectedId();
        if (id == saveId || id == folderId)
        {
            presetBox.setSelectedId(currentPreset, juce::dontSendNotification);
            if (id == saveId) savePreset();
            else { presetFolder().createDirectory(); presetFolder().startAsProcess(); }
            return;
        }
        if (id <= 0) return;
        currentPreset = id;
        shownPreset = "?"; // si el archivo no se puede leer, vuelve el nombre anterior
        if (id >= userId) loadUserPreset(userPresets[id - userId]);
        else loadPreset(id);
    };
    addAndMakeVisible(presetBox);

    styleBtn(prevPresetBtn);
    prevPresetBtn.onClick = [this]
    {
        stepPreset(-1);
    };
    addAndMakeVisible(prevPresetBtn);

    styleBtn(nextPresetBtn);
    nextPresetBtn.onClick = [this]
    {
        stepPreset(1);
    };
    addAndMakeVisible(nextPresetBtn);

    styleBtn(sketchButton);
    sketchButton.onClick = [this]
    {
        sketchMode = !sketchMode;
        sketchButton.setToggleState(sketchMode, juce::dontSendNotification);
        repaint();
    };
    addAndMakeVisible(sketchButton);

    styleBtn(helpButton);
    helpButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.setLookAndFeel(&lnf);
        menu.addItem(1, juce::String::fromUTF8("Mostrar ayuda al pasar el mouse"), true, showHints);
        menu.addSeparator();
        menu.addItem(2, juce::String::fromUTF8("Guía rápida..."));
        menu.addItem(3, juce::String::fromUTF8("Sobre mí..."));
        juce::Component::SafePointer<LoboEQ4AudioProcessorEditor> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(helpButton), [safe](int r) mutable
        {
            if (safe == nullptr) return;
            if (r == 1)
            {
                safe->showHints = ! safe->showHints;
                juce::PropertiesFile prefs(hintPrefs());
                prefs.setValue("showHints", safe->showHints);
                prefs.saveIfNeeded();
                safe->repaint();
            }
            else if (r == 2 || r == 3)
            {
                safe->guidePage = r == 2;
                safe->about.setVisible(true);
                safe->about.toFront(false);
            }
        });
    };
    addAndMakeVisible(helpButton);

    phaseBox.addItemList({ "Zero Latency", "Natural Phase", "Linear Phase" }, 1);
    phaseBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff1e2028));
    phaseBox.setColour(juce::ComboBox::outlineColourId, juce::Colours::white.withAlpha(0.08f));
    addAndMakeVisible(phaseBox);
    phaseAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        audioProcessor.apvts, "phase_mode", phaseBox);

    addAndMakeVisible(autoGainBtn);
    autoGainAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        audioProcessor.apvts, "auto_gain", autoGainBtn);

    auto setupKnob = [this](juce::Slider& s, juce::Colour col, juce::String suffix)
    {
        s.setSliderStyle(juce::Slider::RotaryVerticalDrag);
        s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 58, 16);
        s.setTextBoxIsEditable(true);
        s.setColour(juce::Slider::rotarySliderFillColourId, col);
        s.setColour(juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha(0.9f));
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0x00000000));
        s.setTextValueSuffix(suffix);
        addAndMakeVisible(s);
    };

    setupKnob(freqSlider,    look::gold, " Hz");
    setupKnob(gainSlider,    juce::Colour(0xffef4444), " dB");
    setupKnob(qSlider,       look::soft, "");
    setupKnob(dynSlider,     look::blue, " dB");
    setupKnob(atkSlider,     look::blue, " ms");
    setupKnob(relSlider,     look::blue, " ms");
    setupKnob(densitySlider, look::violet, "%");

    typeBox.addItemList({ "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass", "Tilt Shelf", "All Pass" }, 1);
    typeBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff232630));
    typeBox.setColour(juce::ComboBox::outlineColourId, juce::Colours::white.withAlpha(0.1f));
    addAndMakeVisible(typeBox);

    slopeBox.addItemList({ "6 dB/oct", "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct", "72 dB/oct", "96 dB/oct" }, 1);
    slopeBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff232630));
    slopeBox.setColour(juce::ComboBox::outlineColourId, juce::Colours::white.withAlpha(0.1f));
    addAndMakeVisible(slopeBox);

    placementBox.addItemList({ "Stereo", "Mid", "Side", "Left", "Right" }, 1);
    placementBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff232630));
    placementBox.setColour(juce::ComboBox::outlineColourId, juce::Colours::white.withAlpha(0.1f));
    addAndMakeVisible(placementBox);

    addAndMakeVisible(bypassButton);
    addAndMakeVisible(scBandButton);

    styleBtn(soloBandBtn);
    soloBandBtn.onClick = [this]
    {
        int cur = audioProcessor.soloBand.load();
        audioProcessor.soloBand.store(cur == selectedBand ? -1 : selectedBand);
        soloBandBtn.setColour(juce::TextButton::buttonColourId,
                              audioProcessor.soloBand.load() == selectedBand ? juce::Colour(0xff38bdf8) : juce::Colour(0xff232630));
    };
    addAndMakeVisible(soloBandBtn);

    styleBtn(deleteBandBtn);
    deleteBandBtn.onClick = [this] { deleteFrom(selectedBand); };
    addAndMakeVisible(deleteBandBtn);

    styleBtn(dynToggleBtn);
    dynToggleBtn.onClick = [this]
    {
        showDynSection = !showDynSection;
        dynToggleBtn.setToggleState(showDynSection, juce::dontSendNotification);
        setBandPanelVisible(showBandPanel);
        resized();
        repaint();
    };
    addAndMakeVisible(dynToggleBtn);

    styleBtn(splitBandBtn);
    splitBandBtn.onClick = [this]
    {
        auto srcP = "band" + juce::String(selectedBand) + "_";
        if (!canSplit()) return;
        newStep("Split Band M/S");
        if (auto* p = audioProcessor.apvts.getParameter(srcP + "placement")) touch(p, p->convertTo0to1(1.0f));
        const bool duck = audioProcessor.apvts.getRawParameterValue(srcP + "duck")->load() > 0.5f;
        for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
        {
            auto dstP = "band" + juce::String(b) + "_";
            if (audioProcessor.apvts.getRawParameterValue(dstP + "created")->load() < 0.5f)
            {
                for (auto* key : { "freq", "gain", "q", "type", "slope", "dyn", "atk", "rel", "density", "spec", "sc", "duck", "thrauto", "thr", "sclo", "schi", "bypassed" })
                    if (auto* dp = audioProcessor.apvts.getParameter(dstP + key))
                        touch(dp, audioProcessor.apvts.getParameter(srcP + key)->getValue());
                if (auto* dp = audioProcessor.apvts.getParameter(dstP + "placement")) touch(dp, dp->convertTo0to1(2.0f));
                if (duck) // Duck baja todo el volumen: con una de las dos basta
                    for (auto* key : { "duck", "sc", "dyn" })
                        if (auto* dp = audioProcessor.apvts.getParameter(dstP + key)) touch(dp, dp->getDefaultValue());
                if (auto* dp = audioProcessor.apvts.getParameter(dstP + "created"))   touch(dp, 1.0f);
                break;
            }
        }
        repaint();
    };
    addAndMakeVisible(splitBandBtn);

    viewRangeDb = float(double(saved.getProperty("curveRange", 12.0)));
    if (viewRangeDb != 6.0f && viewRangeDb != 30.0f) viewRangeDb = 12.0f;
    specResBox.addItemList({ "Low", "Medium", "High", "Maximum" }, 1);
    specResBox.setSelectedId(juce::jlimit(1, 4, int(saved.getProperty("anDetail", 4))), juce::dontSendNotification);
    specResBox.onChange = [this] { saveView(); };
    addChildComponent(specResBox);

    specSpeedBox.addItemList({ "Very Slow", "Slow", "Medium", "Fast", "Very Fast" }, 1);
    specSpeedBox.setSelectedId(juce::jlimit(1, 5, int(saved.getProperty("anFall", 3))), juce::dontSendNotification);
    specSpeedBox.onChange = [this] { saveView(); };
    addChildComponent(specSpeedBox);

    specRangeBox.addItemList({ "60 dB", "90 dB", "120 dB" }, 1);
    specRangeBox.setSelectedId(juce::jlimit(1, 3, int(saved.getProperty("anRange", 2))), juce::dontSendNotification);
    specRangeBox.onChange = [this] { saveView(); };
    addChildComponent(specRangeBox);

    specTiltBox.addItemList({ "0 dB/oct", "1.5 dB/oct", "3 dB/oct", "4.5 dB/oct", "6 dB/oct" }, 1);
    specTiltBox.setSelectedId(juce::jlimit(1, 5, juce::roundToInt(double(saved.getProperty("anTilt", 4.5)) / 1.5) + 1), juce::dontSendNotification);
    specTiltBox.onChange = [this] { saveView(); };
    addChildComponent(specTiltBox);
    for (auto* box : { &specResBox, &specSpeedBox, &specRangeBox, &specTiltBox }) box->getProperties().set("look", "row");
    for (auto* chip : { &specPreBtn, &specPostBtn, &specSCBtn, &specColBtn, &freezeBtn }) chip->getProperties().set("chip", true);
    specSCBtn.getProperties().set("tint", juce::int64(look::red.getARGB()));
    specColBtn.getProperties().set("tint", juce::int64(look::red.getARGB()));
    freezeBtn.getProperties().set("tint", juce::int64(look::blue.getARGB()));
    freezeBtn.onClick = [this] { frozen = freezeBtn.getToggleState(); repaint(); };
    addChildComponent(freezeBtn);

    specPre = bool(saved.getProperty("anPre", true));
    specPreBtn.setToggleState(specPre, juce::dontSendNotification);
    specPreBtn.onClick = [this] { specPre = specPreBtn.getToggleState(); saveView(); repaint(); };
    addChildComponent(specPreBtn);

    specPost = bool(saved.getProperty("anPost", true));
    specPostBtn.setToggleState(specPost, juce::dontSendNotification);
    specPostBtn.onClick = [this] { specPost = specPostBtn.getToggleState(); saveView(); repaint(); };
    addChildComponent(specPostBtn);

    specSC = bool(saved.getProperty("anSC", false));
    specSCBtn.setToggleState(specSC, juce::dontSendNotification);
    specSCBtn.onClick = [this] { specSC = specSCBtn.getToggleState(); saveView(); repaint(); };
    addChildComponent(specSCBtn);

    specCollision = bool(saved.getProperty("anCol", true));
    specColBtn.setToggleState(specCollision, juce::dontSendNotification);
    specColBtn.onClick = [this] { specCollision = specColBtn.getToggleState(); saveView(); repaint(); };
    addChildComponent(specColBtn);

    styleBtn(prevBandBtn);
    prevBandBtn.onClick = [this] { stepBand(-1); };
    addChildComponent(prevBandBtn);
    styleBtn(nextBandBtn);
    nextBandBtn.onClick = [this] { stepBand(1); };
    addChildComponent(nextBandBtn);
    styleBtn(specBandBtn);
    specBandBtn.setClickingTogglesState(true);
    specBandBtn.getProperties().set("tint", juce::int64(look::violet.getARGB()));
    addChildComponent(specBandBtn);

    styleBtn(duckBtn);
    duckBtn.setClickingTogglesState(true);
    duckBtn.setTooltip("Con SC: baja todo el volumen para que no pase el primer golpe");
    auto giveRange = [this](float db)
    {
        const auto id = "band" + juce::String(selectedBand) + "_dyn";
        if (auto* p = audioProcessor.apvts.getParameter(id))
            if (std::abs(audioProcessor.apvts.getRawParameterValue(id)->load()) < 0.05f)
                touch(p, p->convertTo0to1(db));
    };
    specBandBtn.onClick = [this, giveRange] { if (specBandBtn.getToggleState()) giveRange(-12.0f); };
    duckBtn.onClick = [this, giveRange]
    {
        if (duckBtn.getToggleState()) giveRange(-18.0f);
        if (duckBtn.getToggleState() && !scBandButton.getToggleState())
            if (auto* p = audioProcessor.apvts.getParameter("band" + juce::String(selectedBand) + "_sc")) touch(p, 1.0f); // mismo paso de Undo
    };
    addChildComponent(duckBtn);

    for (auto* sl : { &thrSlider, &scSlider, &gainScaleSlider })
    {
        sl->setColour(juce::Slider::trackColourId, juce::Colour(0xff38bdf8).withAlpha(0.55f));
        sl->setColour(juce::Slider::backgroundColourId, juce::Colour(0xff1a1c23));
        sl->setColour(juce::Slider::thumbColourId, look::blue);
        sl->setColour(juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha(0.9f));
        sl->setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    }
    thrSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    thrSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 18);
    thrSlider.setTextValueSuffix(" dB");
    thrSlider.onDragStart = [this] { if (autoThrButton.getToggleState()) autoThrButton.setToggleState(false, juce::sendNotificationSync); };
    addChildComponent(thrSlider);
    addChildComponent(autoThrButton);

    scSlider.setSliderStyle(juce::Slider::TwoValueHorizontal);
    scSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    scSlider.setNormalisableRange(juce::NormalisableRange<double>(10.0, 30000.0, 0.1, 0.25));
    scSlider.setMinAndMaxValues(10.0, 30000.0, juce::dontSendNotification);
    scSlider.onDragStart = [this]
    {
        newStep("SC Filter");
        holdParam("band" + juce::String(selectedBand) + "_sclo");
        holdParam("band" + juce::String(selectedBand) + "_schi");
    };
    scSlider.onDragEnd = [this] { releaseParams(); };
    scSlider.onValueChange = [this]
    {
        auto set = [this](const char* key, double v)
        {
            if (auto* p = audioProcessor.apvts.getParameter("band" + juce::String(selectedBand) + key))
                if (const float to = p->convertTo0to1(float(v)); std::abs(to - p->getValue()) > 1.0e-5f)
                    p->setValueNotifyingHost(to);
        };
        set("_sclo", scSlider.getMinValue());
        set("_schi", scSlider.getMaxValue());
    };
    addChildComponent(scSlider);

    gainScaleSlider.setSliderStyle(juce::Slider::LinearBar);
    gainScaleSlider.setColour(juce::Slider::thumbColourId, look::gold);
    addAndMakeVisible(gainScaleSlider);
    gainScaleAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, "gain_scale", gainScaleSlider);
    gainScaleSlider.textFromValueFunction = [](double v) { return "Scale " + juce::String(juce::roundToInt(v)) + "%"; };
    gainScaleSlider.valueFromTextFunction = [](const juce::String& t) { return t.retainCharacters("0123456789").getDoubleValue(); };
    gainScaleSlider.updateText();

    bypassButton.setButtonText({});
    bypassButton.getProperties().set("icon", "power");
    for (auto& it : { std::pair<juce::TextButton*, const char*> { &soloBandBtn, "phones" }, { &deleteBandBtn, "cross" }, { &prevBandBtn, "prev" }, { &nextBandBtn, "next" } })
    {
        it.first->setButtonText({});
        it.first->getProperties().set("icon", it.second);
    }
    typeBox.getProperties().set("look", "type");
    slopeBox.getProperties().set("look", "plain");
    placementBox.getProperties().set("look", "place");
    for (auto* box : { &typeBox, &slopeBox, &placementBox }) box->resized(); // recoloca el texto junto al icono

    setupKnob(outKnob, look::gold, " dB");
    outKnob.setVisible(false);
    outKnob.setScrollWheelEnabled(false); // la rueda la atiende la ventana, con pasos finos
    outAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, "output_gain", outKnob);
    outKnob.textFromValueFunction = [](double v) { return v <= -95.0 ? juce::String("-inf") : (v > 0.0 ? "+" : "") + juce::String(v, 2); };
    outKnob.updateText();

    outKnob.setFine(0.01, false);
    gainSlider.setFine(0.01, false);
    dynSlider.setFine(0.01, false);
    thrSlider.setFine(0.01, false);
    densitySlider.setFine(0.1, false);
    gainScaleSlider.setFine(0.1, false);
    freqSlider.setFine(0.001, true);
    scSlider.setFine(0.001, true);
    qSlider.setFine(0.002, true);
    atkSlider.setFine(0.003, true);
    relSlider.setFine(0.003, true);

    showHints = juce::PropertiesFile(hintPrefs()).getBoolValue("showHints", true);

    pillEdit.setFont(look::font(11.0f));
    pillEdit.setJustification(juce::Justification::centredRight);
    pillEdit.setBorder({});
    pillEdit.setIndents(3, 0);
    pillEdit.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff121014));
    pillEdit.setColour(juce::TextEditor::textColourId, juce::Colours::white);
    pillEdit.setColour(juce::TextEditor::outlineColourId, look::gold.withAlpha(0.5f));
    pillEdit.setColour(juce::TextEditor::focusedOutlineColourId, look::gold.withAlpha(0.8f));
    pillEdit.onReturnKey = [this] { closePillEdit(true); };
    pillEdit.onEscapeKey = [this] { closePillEdit(false); };
    pillEdit.onFocusLost = [this] { closePillEdit(true); };
    addChildComponent(pillEdit);

    sendLookAndFeelChange(); // los textos de las perillas se crearon antes de tener el aspecto puesto
    selectBand(0);
    setBandPanelVisible(false);
    setSize(savedW, savedH);
    sizeReady = true;
    setOpaque(true);
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false); // el teclado solo se pide al seleccionar varias bandas
    about.onPaint = [this](juce::Graphics& g, juce::Rectangle<int> r) { if (guidePage) paintGuide(g, r); else paintAbout(g, r); };
    addChildComponent(about);
    startTimerHz(60);
}

LoboEQ4AudioProcessorEditor::~LoboEQ4AudioProcessorEditor()
{
    pillEdit.onFocusLost = nullptr;
    pillEdit.setVisible(false);
    stopTimer();
    if (countedVisible) --visibleEditors;
    if (activeEditor == this) activeEditor = nullptr;
    audioProcessor.viewPlace.store(0);
    finishKnobs();
    releaseParams();
    audioProcessor.soloBand.store(-1); // un solo olvidado no debe seguir sonando con la ventana cerrada
    setLookAndFeel(nullptr);
}

juce::PropertiesFile::Options LoboEQ4AudioProcessorEditor::hintPrefs()
{
    juce::PropertiesFile::Options o;
    o.applicationName = "LOBO EQ+";
    o.folderName = "LoboAudio";
    o.filenameSuffix = ".settings";
    o.osxLibrarySubFolder = "Application Support";
    return o;
}

juce::String LoboEQ4AudioProcessorEditor::hintAt(juce::Point<int> pos)
{
    auto u = [](const char* t) { return juce::String::fromUTF8(t); };
    const std::pair<juce::Component*, const char*> items[] = {
        { &undoButton,     "Undo: deshace el último cambio" },
        { &redoButton,     "Redo: rehace el cambio deshecho" },
        { &abButton,       "A/B: alterna entre dos versiones de tus ajustes" },
        { &copyButton,     "Copy: copia los ajustes actuales a la otra versión A/B" },
        { &prevPresetBtn,  "Preset anterior" },
        { &nextPresetBtn,  "Preset siguiente" },
        { &presetBox,      "Presets: carga (reemplaza tus bandas) o guarda los tuyos" },
        { &sketchButton,   "Sketch: dibuja una curva y crea las bandas por ti" },
        { &helpButton,     "Help: guía rápida y activar o quitar esta ayuda" },
        { &phaseBox,       "Modo de fase: Zero no añade latencia, Natural cuida los agudos, Linear no altera la fase" },
        { &scaleButton,    "Tamaño de la interfaz" },
        { &fullButton,     "Full: pantalla completa" },
        { &autoGainBtn,    "Auto: compensa el volumen que cambia el EQ" },
        { &specResBox,     "Resolution: más alto separa mejor los graves; más bajo responde más rápido" },
        { &specSpeedBox,   "Speed: rapidez con la que cae el analizador" },
        { &specRangeBox,   "Range: escala en dB del analizador y el medidor" },
        { &specTiltBox,    "Tilt: inclinación del analizador por octava" },
        { &freezeBtn,      "Freeze: la curva deja de caer y guarda los máximos" },
        { &specPreBtn,     "Pre: muestra el sonido antes del EQ" },
        { &specPostBtn,    "Post: muestra el sonido después del EQ" },
        { &specSCBtn,      "SC: muestra la señal del sidechain" },
        { &specColBtn,     "Collisions: marca en rojo choques con otras pistas que usen LOBO EQ+" },
        { &gainScaleSlider, "Scale: intensidad de todo el EQ (100% normal, 0% plano, 200% doble)" },
        { &thrSlider,      "Threshold: nivel desde el que la banda empieza a actuar" },
        { &autoThrButton,  "Auto: el umbral se ajusta solo al nivel de la señal" },
        { &scSlider,       "SC Filter: qué parte del sidechain escucha la banda" },
        { &outKnob,        "Output: volumen de salida (también con la rueda; doble clic para 0)" },
        { &freqSlider,     "Freq: frecuencia de la banda" },
        { &gainSlider,     "Gain: cuánto sube o baja la banda" },
        { &qSlider,        "Q: ancho de la banda (más alto, más estrecha)" },
        { &dynSlider,      "Dyn: cuánto se mueve la banda según el volumen" },
        { &atkSlider,      "Atk: rapidez con la que empieza a actuar" },
        { &relSlider,      "Rel: rapidez con la que deja de actuar" },
        { &densitySlider,  "Density: alto hace cortes estrechos, solo en lo que sobresale; bajo, zonas más anchas" },
        { &typeBox,        "Tipo de filtro" },
        { &slopeBox,       "Slope: pendiente del filtro (también Ctrl + clic en el nodo)" },
        { &placementBox,   "Dónde actúa: Stereo, Mid, Side, Left o Right" },
        { &bypassButton,   "Bypass: apaga la banda (también Alt + clic en el nodo)" },
        { &scBandButton,   "SC: la banda reacciona al sidechain" },
        { &soloBandBtn,    "Solo: escucha solo la zona de esta banda" },
        { &deleteBandBtn,  "Borra la banda" },
        { &dynToggleBtn,   "Dyn: muestra u oculta los controles dinámicos" },
        { &splitBandBtn,   "Split: separa una banda Stereo en Mid y Side" },
        { &prevBandBtn,    "Banda anterior" },
        { &nextBandBtn,    "Banda siguiente" },
        { &specBandBtn,    "Spectral: actúa solo en las resonancias que sobresalen" },
        { &duckBtn,        "Duck: el sidechain baja todo el volumen" },
    };
    if (dynSlider.isVisible() && !dynSlider.isEnabled() && dynSlider.getBounds().contains(pos))
        return u("Dyn no actúa en Notch, Band Pass ni All Pass (solo con Duck)");
    for (auto* c = getComponentAt(pos); c != nullptr && c != this; c = c->getParentComponent())
        for (const auto& item : items)
            if (item.first == c) return u(item.second);

    const auto p = pos.toFloat();
    if (pillBand >= 0 && pillRect.contains(p))
    {
        if (pillTypeRect.contains(p))  return u("Tipo de filtro");
        if (pillSlopeRect.contains(p)) return u("Slope: pendiente del filtro (también Ctrl + clic en el nodo)");
        if (miniSoloRect.contains(p))  return u("Solo: clic para escuchar la zona; arrastra para moverla escuchándola");
        if (miniBypRect.contains(p))   return u("Bypass: apaga la banda");
        if (miniDelRect.contains(p))   return u(multiSelectedBands.size() > 1 ? "Borra las bandas seleccionadas" : "Borra la banda");
        return u("Arrastra un valor arriba o abajo, usa la rueda, o haz clic para escribirlo");
    }
    if (powerBtnRect.contains(p))    return u("Bypass general: apaga todo el plugin");
    if (outGainRect.contains(p))     return u("Volumen de salida: clic para la perilla, rueda para ajustar, doble clic para 0");
    if (analyzerBtnRect.contains(p)) return u("Analyzer: opciones del analizador");
    if (rangeBadgeRect.contains(p))  return u("Rango de la curva: ±6, ±12 o ±30 dB");
    if (showBandPanel && bandPanelPillRect.contains(p)) return {};
    if (pos.x > getWidth() - 40 && pos.y > 54 && pos.y < getHeight() - 34) return u("Medidor de salida: clic para reiniciar el pico");
    if (nodeAt(p) >= 0)
            return u("Arrastra: mover (Shift: más fino) · Rueda: Q · Ctrl + clic: slope · Alt + clic: bypass");
    if (grabActive && std::abs(p.x - freqToX(grabFreq, { 8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88) })) < 22.0f)
        return u("Arrastra el pico para crear una banda ahí");
    if (pos.y > 54 && pos.y < getHeight() - 34 && pos.x > 8 && pos.x < getWidth() - 40)
        return u(multiSelectedBands.empty() ? "Doble clic: crear banda · Arrastrar: seleccionar varias" : "Supr: borrar las bandas seleccionadas");
    return {};
}

// Borra una banda; si esta dentro de una seleccion de varias, las borra todas. Un solo Undo las recupera.
void LoboEQ4AudioProcessorEditor::deleteFrom(int band)
{
    const bool several = multiSelectedBands.size() > 1
                      && std::find(multiSelectedBands.begin(), multiSelectedBands.end(), band) != multiSelectedBands.end();
    deleteBands(several ? multiSelectedBands : std::vector<int> { band });
}

void LoboEQ4AudioProcessorEditor::deleteBands(std::vector<int> bands)
{
    if (bands.empty()) return;
    newStep(bands.size() > 1 ? "Delete Bands" : "Delete Band");
    for (int b : bands)
    {
        const auto prefix = "band" + juce::String(b) + "_";
        for (const char* key : { "created", "bypassed", "gain", "q", "type", "slope", "placement" })
            if (auto* p = audioProcessor.apvts.getParameter(prefix + key)) touch(p, p->getDefaultValue());
        extrasToDefault(b);
        if (audioProcessor.soloBand.load() == b) audioProcessor.soloBand.store(-1);
    }
    multiSelectedBands.clear();
    hoverBand = -1;
    setBandPanelVisible(false);
    repaint();
}

bool LoboEQ4AudioProcessorEditor::keyPressed(const juce::KeyPress& key)
{
    if ((key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) && !multiSelectedBands.empty())
    {
        deleteBands(multiSelectedBands);
        giveAwayKeyboardFocus();
        return true;
    }
    return false; // lo demas (barra espaciadora, etc.) sigue siendo del DAW
}

void LoboEQ4AudioProcessorEditor::paintAbout(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.fillAll(juce::Colours::black.withAlpha(0.62f));
    const auto card = bounds.toFloat().withSizeKeepingCentre(320.0f, 214.0f);
    look::panel(g, card, 12.0f);
    juce::Path wolf = icons::wolf();
    wolf.applyTransform(wolf.getTransformToScaleToFit(card.withSizeKeepingCentre(38.0f, 44.0f).withY(card.getY() + 26.0f), true));
    g.setColour(juce::Colours::white.withAlpha(0.92f));
    g.strokePath(wolf, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    auto line = [&](const juce::String& t, float y, float size, look::Weight w, juce::Colour c)
    {
        g.setColour(c);
        g.setFont(look::font(size, w));
        g.drawText(t, card.withY(card.getY() + y).withHeight(size + 8.0f), juce::Justification::centred, false);
    };
    line("LOBO EQ+", 82.0f, 18.0f, look::semibold, look::text);
    line(juce::String::fromUTF8("Versión ") + JucePlugin_VersionString, 108.0f, 11.5f, look::regular, look::gold);
    line("Creado por", 140.0f, 10.5f, look::regular, look::faint);
    line("Anderson El Lobo Alvarez", 155.0f, 13.0f, look::medium, look::text);
    line("clic para cerrar", 188.0f, 9.5f, look::regular, look::faint);
}

void LoboEQ4AudioProcessorEditor::paintGuide(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    static const std::pair<const char*, const char*> rows[] = {
        { "Doble clic",            "crear una banda (hasta 24)" },
        { "Arrastrar un nodo",     "frecuencia y ganancia; con Shift, más fino" },
        { "Rueda",                 "Q de la banda" },
        { "Ctrl + clic",           "cambiar la pendiente" },
        { "Alt + clic",            "apagar o encender la banda" },
        { "Arrastrar en vacío",    "seleccionar varias; Supr las borra" },
        { "Audífonos",             "escuchar la banda; arrástralos para moverla" },
        { "Perillas",              "despacio, pasos de 0.01; Shift, aún más fino" },
        { "Clic en un valor",      "escribirlo (1.12, 2k); en el nodo, también se arrastra" },
        { "Clic en 12 dB",         "rango de la curva: 6, 12 o 30 dB" } };
    const int count = int(std::size(rows));
    g.fillAll(juce::Colours::black.withAlpha(0.62f));
    const auto card = bounds.toFloat().withSizeKeepingCentre(470.0f, 92.0f + 24.0f * float(count));
    look::panel(g, card, 12.0f);
    g.setColour(look::text);
    g.setFont(look::font(15.0f, look::semibold));
    g.drawText(juce::String::fromUTF8("Guía rápida"), card.withTrimmedLeft(26.0f).withY(card.getY() + 20.0f).withHeight(22.0f), juce::Justification::centredLeft, false);
    for (int i = 0; i < count; ++i)
    {
        const auto r = card.withTrimmedLeft(26.0f).withTrimmedRight(20.0f).withY(card.getY() + 54.0f + 24.0f * float(i)).withHeight(24.0f);
        g.setFont(look::font(11.5f, look::medium));
        g.setColour(look::gold.withAlpha(0.92f));
        g.drawText(juce::String::fromUTF8(rows[i].first), r.withWidth(140.0f), juce::Justification::centredLeft, false);
        g.setFont(look::font(11.5f));
        g.setColour(look::text.withAlpha(0.78f));
        g.drawText(juce::String::fromUTF8(rows[i].second), r.withTrimmedLeft(146.0f), juce::Justification::centredLeft, false);
    }
    g.setFont(look::font(9.5f));
    g.setColour(look::faint);
    g.drawText("clic para cerrar", card.withY(card.getBottom() - 26.0f).withHeight(14.0f), juce::Justification::centred, false);
}

void LoboEQ4AudioProcessorEditor::saveView()
{
    auto& state = audioProcessor.apvts.state;
    state.setProperty("anDetail", specResBox.getSelectedId(), nullptr);
    state.setProperty("anFall", specSpeedBox.getSelectedId(), nullptr);
    state.setProperty("anRange", specRangeBox.getSelectedId(), nullptr);
    state.setProperty("anTilt", double(tiltDb()), nullptr);
    state.setProperty("anPre", specPre, nullptr);
    state.setProperty("anPost", specPost, nullptr);
    state.setProperty("anSC", specSC, nullptr);
    state.setProperty("anCol", specCollision, nullptr);
    state.setProperty("curveRange", double(viewRangeDb), nullptr);
    state.setProperty("uiW", getWidth(), nullptr);
    state.setProperty("uiH", getHeight(), nullptr);
    state.setProperty("uiScale", uiScale, nullptr);
    state.setProperty("uiFull", isFull, nullptr);
    state.setProperty("uiNormalW", normalSize.x, nullptr);
    state.setProperty("uiNormalH", normalSize.y, nullptr);
}

void LoboEQ4AudioProcessorEditor::setScaleFactor(float newScale)
{
    hostScale = newScale;
    applyScale();
}

void PresetBox::showPopup()
{
    juce::PopupMenu menu = *getRootMenu();
    menu.setLookAndFeel(&getLookAndFeel());
    for (juce::PopupMenu::MenuItemIterator it(menu, true); it.next();)
        if (auto& item = it.getItem(); item.itemID != 0) item.isTicked = item.itemID == getSelectedId();
    juce::Component::SafePointer<PresetBox> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withItemThatMustBeVisible(getSelectedId())
                           .withInitiallySelectedItem(getSelectedId()).withMinimumWidth(getWidth()).withStandardItemHeight(24),
                       [safe](int id)
    {
        if (safe == nullptr) return;
        safe->hidePopup();
        safe->pick(id);
    });
}

void PresetBox::pick(int id)
{
    if (id == 0) return;
    if (id == getSelectedId()) { if (onSamePick) onSamePick(); }
    else setSelectedId(id);
}

void LoboEQ4AudioProcessorEditor::setBandPanelVisible(bool visible)
{
    showBandPanel = visible;
    freqSlider.setVisible(visible);
    gainSlider.setVisible(visible);
    qSlider.setVisible(visible);
    dynSlider.setVisible(visible && showDynSection);
    atkSlider.setVisible(visible && showDynSection);
    relSlider.setVisible(visible && showDynSection);
    densitySlider.setVisible(visible && showDynSection);
    typeBox.setVisible(visible);
    slopeBox.setVisible(visible);
    placementBox.setVisible(visible);
    bypassButton.setVisible(visible);
    scBandButton.setVisible(visible);
    soloBandBtn.setVisible(visible);
    deleteBandBtn.setVisible(visible);
    dynToggleBtn.setVisible(visible);
    splitBandBtn.setVisible(visible);
    prevBandBtn.setVisible(visible);
    nextBandBtn.setVisible(visible);
    specBandBtn.setVisible(visible && showDynSection);
    duckBtn.setVisible(visible && showDynSection);
    scBandButton.setVisible(visible && showDynSection);
    thrSlider.setVisible(visible && showDynSection);
    autoThrButton.setVisible(visible && showDynSection);
    scSlider.setVisible(visible && showDynSection);
}

void LoboEQ4AudioProcessorEditor::stepBand(int direction)
{
    constexpr int n = LoboEQ4AudioProcessor::numBands;
    for (int i = 1; i <= n; ++i)
    {
        const int b = (selectedBand + direction * i + n * 2) % n;
        if (audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_created")->load() > 0.5f)
        {
            selectBand(b);
            setBandPanelVisible(true);
            resized();
            return;
        }
    }
}

// solo quedan activos los controles que de verdad hacen algo en este tipo de filtro
void LoboEQ4AudioProcessorEditor::syncTypeControls()
{
    auto v = [this](const char* key) { return audioProcessor.apvts.getRawParameterValue("band" + juce::String(selectedBand) + key)->load(); };
    const int type = int(v("_type"));
    const bool moves = LoboEQ4AudioProcessor::dynamicType(type) || v("_duck") > 0.5f;
    for (auto* sl : { &dynSlider, &atkSlider, &relSlider, &thrSlider })
        if (sl->isEnabled() != moves) sl->setEnabled(moves);
    autoThrButton.setEnabled(moves);
    splitBandBtn.setEnabled(canSplit());
    specBandBtn.setEnabled(type <= 2);
    slopeBox.setEnabled(type != 7);
    slopeBox.setAlpha(type != 7 ? 1.0f : 0.35f);
    if (slopeBox.isItemEnabled(1) != hasSixDb(type)) slopeBox.setItemEnabled(1, hasSixDb(type));
}

// Split solo tiene sentido en una banda Stereo y si queda sitio para la segunda
bool LoboEQ4AudioProcessorEditor::canSplit() const
{
    if (audioProcessor.apvts.getRawParameterValue("band" + juce::String(selectedBand) + "_placement")->load() > 0.5f) return false;
    for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
        if (audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_created")->load() < 0.5f) return true;
    return false;
}

void LoboEQ4AudioProcessorEditor::syncDynRow()
{
    auto v = [this](const char* key) { return audioProcessor.apvts.getRawParameterValue("band" + juce::String(selectedBand) + key)->load(); };
    if (!scSlider.isMouseButtonDown())
        scSlider.setMinAndMaxValues(juce::jmin(v("_sclo"), v("_schi")), v("_schi"), juce::dontSendNotification);
    const bool sc = scBandButton.getToggleState();
    scSlider.setEnabled(sc);
    scSlider.setAlpha(sc ? 1.0f : 0.35f);
    thrSlider.setAlpha(autoThrButton.getToggleState() ? 0.45f : 1.0f);
}

void LoboEQ4AudioProcessorEditor::newStep(const juce::String& name)
{
    audioProcessor.apvts.copyState(); // lo ultimo puede tardar medio segundo en guardarse: que quede en su propio paso
    audioProcessor.undoManager.beginNewTransaction(name);
    wheelMs = 0.0;
}

void LoboEQ4AudioProcessorEditor::stepHistory(bool back)
{
    audioProcessor.apvts.copyState(); // sin esto, un Undo rapido se saltaba el ultimo cambio
    if (back) audioProcessor.undoManager.undo(); else audioProcessor.undoManager.redo();
    wheelMs = 0.0;
    dropMissingBands();
    repaint();
}

// Undo, A/B o un proyecto pueden quitar bandas: nada debe seguir apuntando a ellas
void LoboEQ4AudioProcessorEditor::dropMissingBands()
{
    auto gone = [this](int b) { return audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_created")->load() < 0.5f; };
    multiSelectedBands.erase(std::remove_if(multiSelectedBands.begin(), multiSelectedBands.end(), gone), multiSelectedBands.end());
    if (const int solo = audioProcessor.soloBand.load(); solo >= 0 && gone(solo))
    {
        audioProcessor.soloBand.store(-1);
        refreshSoloButton();
    }
    if (showBandPanel && draggingBand < 0 && gone(selectedBand))
    {
        setBandPanelVisible(false);
        repaint();
    }
}

void LoboEQ4AudioProcessorEditor::refreshSoloButton()
{
    soloBandBtn.setColour(juce::TextButton::buttonColourId,
                          audioProcessor.soloBand.load() == selectedBand ? juce::Colour(0xff38bdf8) : juce::Colour(0xff232630));
}

void LoboEQ4AudioProcessorEditor::finishKnobs()
{
    for (auto* s : { &freqSlider, &gainSlider, &qSlider, &dynSlider, &atkSlider, &relSlider, &densitySlider, &thrSlider, &scSlider, &gainScaleSlider, &outKnob })
        s->finish();
}

void LoboEQ4AudioProcessorEditor::selectBand(int band)
{
    selectedBand = juce::jlimit(0, LoboEQ4AudioProcessor::numBands - 1, band);
    auto prefix = "band" + juce::String(selectedBand) + "_";

    finishKnobs();
    freqAtt.reset(); gainAtt.reset(); qAtt.reset();
    dynAtt.reset(); atkAtt.reset(); relAtt.reset(); densityAtt.reset();
    typeAtt.reset(); slopeAtt.reset(); placementAtt.reset();
    bypassAtt.reset(); scBandAtt.reset(); specAtt.reset(); duckAtt.reset(); thrAtt.reset(); autoThrAtt.reset();

    freqAtt      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "freq", freqSlider);
    gainAtt      = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "gain", gainSlider);
    qAtt         = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "q", qSlider);
    dynAtt       = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "dyn", dynSlider);
    atkAtt       = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "atk", atkSlider);
    relAtt       = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "rel", relSlider);
    densityAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "density", densitySlider);
    typeAtt      = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(audioProcessor.apvts, prefix + "type", typeBox);
    slopeAtt     = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(audioProcessor.apvts, prefix + "slope", slopeBox);
    placementAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(audioProcessor.apvts, prefix + "placement", placementBox);
    bypassAtt    = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(audioProcessor.apvts, prefix + "bypassed", bypassButton);
    scBandAtt    = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(audioProcessor.apvts, prefix + "sc", scBandButton);

    specAtt      = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(audioProcessor.apvts, prefix + "spec", specBandBtn);
    duckAtt      = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(audioProcessor.apvts, prefix + "duck", duckBtn);
    thrAtt       = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(audioProcessor.apvts, prefix + "thr", thrSlider);
    autoThrAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(audioProcessor.apvts, prefix + "thrauto", autoThrButton);
    freqSlider.textFromValueFunction = [](double v) { return v < 1000.0 ? juce::String(v, 1) : juce::String(juce::roundToInt(v)); };
    gainSlider.textFromValueFunction = [](double v) { return (v > 0.0 ? "+" : "") + juce::String(v, 2); };
    freqSlider.updateText();
    gainSlider.updateText();
    for (auto* box : { &typeBox, &slopeBox, &placementBox })
        box->getProperties().set("tint", juce::int64(bandColours[size_t(selectedBand)].getARGB()));
    syncDynRow();
    for (auto* s : { &freqSlider, &gainSlider, &qSlider })
        s->setColour(juce::Slider::rotarySliderFillColourId, bandColours[size_t(selectedBand)]);

    soloBandBtn.setColour(juce::TextButton::buttonColourId,
                          audioProcessor.soloBand.load() == selectedBand ? juce::Colour(0xff38bdf8) : juce::Colour(0xff232630));
    repaint();
}

void LoboEQ4AudioProcessorEditor::holdParam(const juce::String& id)
{
    if (auto* p = audioProcessor.apvts.getParameter(id))
    {
        p->beginChangeGesture();
        heldParams.push_back(p);
    }
}

void LoboEQ4AudioProcessorEditor::holdBand(int band)
{
    holdParam("band" + juce::String(band) + "_freq");
    holdParam("band" + juce::String(band) + "_gain");
}

void LoboEQ4AudioProcessorEditor::releaseParams()
{
    for (auto* p : heldParams) p->endChangeGesture();
    heldParams.clear();
    dragStarts.clear();
}

void LoboEQ4AudioProcessorEditor::extrasToDefault(int band)
{
    for (const auto& key : extraKeys)
        if (auto* p = audioProcessor.apvts.getParameter("band" + juce::String(band) + "_" + key))
            if (p->getValue() != p->getDefaultValue())
                touch(p, p->getDefaultValue());
}

juce::File LoboEQ4AudioProcessorEditor::presetFolder()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("LOBO EQ+ Presets");
}

void LoboEQ4AudioProcessorEditor::refreshPresets()
{
    presetBox.clear(juce::dontSendNotification);
    presetBox.addItemList(factoryPresets, 1);
    userPresets = presetFolder().findChildFiles(juce::File::findFiles, false, "*.loboeq");
    userPresets.sort();
    if (!userPresets.isEmpty())
    {
        presetBox.addSectionHeading("Mis presets");
        for (int i = 0; i < userPresets.size(); ++i)
            presetBox.addItem(userPresets[i].getFileNameWithoutExtension(), userId + i);
    }
    presetBox.addSeparator();
    presetBox.addItem("Guardar preset...", saveId);
    presetBox.addItem("Abrir carpeta de presets", folderId);
}

void LoboEQ4AudioProcessorEditor::rememberPreset(const juce::String& name, bool undoable)
{
    audioProcessor.apvts.state.setProperty("preset", name, undoable ? &audioProcessor.undoManager : nullptr);
}

// El nombre se guarda con el proyecto: al reabrir, al deshacer o con A/B se muestra el que toca
void LoboEQ4AudioProcessorEditor::syncPresetName()
{
    const auto want = audioProcessor.apvts.state.getProperty("preset").toString();
    if (want == shownPreset) return;
    shownPreset = want;
    int id = want.isEmpty() ? 1 : factoryPresets.indexOf(want) + 1;
    if (want.startsWithChar('*'))
        for (int i = 0; i < userPresets.size(); ++i)
            if (userPresets[i].getFileNameWithoutExtension() == want.substring(1)) id = userId + i;
    currentPreset = juce::jmax(1, id);
    if (id > 0) presetBox.setSelectedId(id, juce::dontSendNotification);
    else        presetBox.setText(want.substring(1), juce::dontSendNotification); // su archivo ya no esta: solo el nombre
}

void LoboEQ4AudioProcessorEditor::stepPreset(int direction)
{
    juce::Array<int> ids { 1, 2, 3, 4, 5 };
    for (int i = 0; i < userPresets.size(); ++i) ids.add(userId + i);
    const int at = juce::jmax(0, ids.indexOf(currentPreset));
    presetBox.setSelectedId(ids[(at + direction + ids.size()) % ids.size()]);
}

bool LoboEQ4AudioProcessorEditor::writePreset(const juce::File& file)
{
    juce::XmlElement xml("LOBO_EQ_PRESET");
    for (auto* base : audioProcessor.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*>(base); p != nullptr && p->paramID != "global_bypass")
        {
            auto* e = xml.createNewChildElement("P");
            e->setAttribute("id", p->paramID);
            e->setAttribute("v", double(p->convertFrom0to1(p->getValue())));
        }
    return xml.writeTo(file);
}

void LoboEQ4AudioProcessorEditor::savePreset()
{
    presetFolder().createDirectory();
    chooser = std::make_unique<juce::FileChooser>("Guardar preset", presetFolder().getChildFile("Mi preset.loboeq"), "*.loboeq");
    juce::Component::SafePointer<LoboEQ4AudioProcessorEditor> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                         [safe](const juce::FileChooser& fc) mutable
    {
        if (safe == nullptr || fc.getResult() == juce::File()) return;
        const auto file = fc.getResult().withFileExtension("loboeq");
        if (!safe->writePreset(file))
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "LOBO EQ+", "No se pudo guardar el preset en esa carpeta.");
            return;
        }
        safe->refreshPresets();
        safe->rememberPreset("*" + file.getFileNameWithoutExtension(), false);
        safe->shownPreset = "?";
        safe->syncPresetName();
    });
}

void LoboEQ4AudioProcessorEditor::loadUserPreset(const juce::File& file)
{
    const auto xml = juce::parseXML(file);
    if (xml == nullptr || !xml->hasTagName("LOBO_EQ_PRESET"))
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "LOBO EQ+", "Ese preset no se pudo leer.");
        return;
    }
    newStep("Load Preset");
    rememberPreset("*" + file.getFileNameWithoutExtension());
    multiSelectedBands.clear();
    audioProcessor.soloBand.store(-1);
    std::map<juce::String, double> values;
    for (auto* e : xml->getChildWithTagNameIterator("P")) values[e->getStringAttribute("id")] = e->getDoubleAttribute("v");
    for (auto* base : audioProcessor.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*>(base); p != nullptr && p->paramID != "global_bypass")
        {
            const auto it = values.find(p->paramID);
            const float want = it != values.end() ? p->convertTo0to1(float(it->second)) : p->getDefaultValue();
            if (std::abs(p->getValue() - want) > 1.0e-6f) touch(p, want);
        }
    selectBand(selectedBand);
    setBandPanelVisible(false);
    repaint();
}

void LoboEQ4AudioProcessorEditor::loadPreset(int index)
{
    newStep("Load Preset");
    rememberPreset(factoryPresets[index - 1]);
    multiSelectedBands.clear();
    audioProcessor.soloBand.store(-1);
    for (int i = 0; i < LoboEQ4AudioProcessor::numBands; ++i)
    {
        auto prefix = "band" + juce::String(i) + "_";
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "created"))   touch(p, 0.0f);
        extrasToDefault(i);
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "bypassed"))  touch(p, 0.0f);
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "sc"))        touch(p, 0.0f);
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "dyn"))       touch(p, p->convertTo0to1(0.0f));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "density"))   touch(p, p->convertTo0to1(50.0f));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "placement")) touch(p, 0.0f);
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "slope"))     touch(p, p->convertTo0to1(1.0f));
    }

    if (auto* p = audioProcessor.apvts.getParameter("gain_scale")) touch(p, p->getDefaultValue());

    auto setBand = [&](int b, float freq, float gain, float q, int type, float dyn = 0.0f, float density = 50.0f, bool spectral = false)
    {
        auto prefix = "band" + juce::String(b) + "_";
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "freq"))    touch(p, p->convertTo0to1(freq));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "gain"))    touch(p, p->convertTo0to1(gain));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "q"))       touch(p, p->convertTo0to1(q));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "type"))    touch(p, p->convertTo0to1(float(type)));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "dyn"))     touch(p, p->convertTo0to1(dyn));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "density")) touch(p, p->convertTo0to1(density));
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "spec"))    touch(p, spectral ? 1.0f : 0.0f);
        if (auto* p = audioProcessor.apvts.getParameter(prefix + "created")) touch(p, 1.0f);
    };

    if (index == 2)      { setBand(0, 95.0f, 0.0f, 1.0f, 3); setBand(1, 240.0f, -2.5f, 1.4f, 0, -2.0f, 30.0f); setBand(2, 3400.0f, 2.8f, 1.0f, 0); setBand(3, 11000.0f, 2.0f, 1.0f, 2); }
    else if (index == 3) { setBand(0, 32.0f, 0.0f, 1.0f, 3); setBand(1, 80.0f, 1.4f, 1.0f, 1); setBand(2, 2200.0f, -1.2f, 1.1f, 0, -1.5f); setBand(3, 12000.0f, 1.6f, 1.0f, 2); }
    else if (index == 4) { setBand(0, 2800.0f, -2.0f, 2.5f, 0, -4.5f, 30.0f, true); setBand(1, 6500.0f, -2.2f, 3.2f, 0, -5.0f, 25.0f, true); }
    else if (index == 5) { setBand(0, 38.0f, 0.0f, 0.75f, 3); setBand(1, 65.0f, 2.2f, 1.2f, 0); setBand(2, 190.0f, -2.0f, 1.8f, 0); }

    refreshSoloButton();
    setBandPanelVisible(false);
    repaint();
}

// Devuelve false si todavia no llego audio nuevo: el dibujo espera en vez de caer
bool LoboEQ4AudioProcessorEditor::spectrumPair(const LoboEQ4AudioProcessor::AnalyzerRing& a, const LoboEQ4AudioProcessor::AnalyzerRing& b, Feed& feed)
{
    const int win = analyzerWindow(), n = analyzerFft();
    if (anFft == nullptr || int(anWindow.size()) != win)
    {
        anFft = std::make_unique<juce::dsp::FFT>(juce::roundToInt(std::log2(double(n))));
        anWindow.resize(size_t(win));
        for (int i = 0; i < win; ++i)
        {
            // Blackman-Harris: sin colas que ensucien los graves
            const double w = juce::MathConstants<double>::twoPi * double(i) / double(win);
            anWindow[size_t(i)] = float((0.35875 - 0.48829 * std::cos(w) + 0.14128 * std::cos(2.0 * w) - 0.01168 * std::cos(3.0 * w)) / 0.71750); // mismo area que Hann
        }
        anTime.resize(size_t(win) * 2);
        anIn.resize(size_t(n));
        anOut.resize(size_t(n));
        anMagA.resize(size_t(n / 2 + 1));
        anMagB.resize(size_t(n / 2 + 1));
    }
    const auto nowA = a.written.load(), nowB = b.written.load();
    const int freshA = int(nowA - feed.lastA), freshB = int(nowB - feed.lastB), fresh = juce::jmax(freshA, freshB);
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (fresh <= 0 && nowMs - feed.heardMs < 250.0) return false;
    feed.lastA = nowA;
    feed.lastB = nowB;
    std::fill(anMagA.begin(), anMagA.end(), 0.0f);
    std::fill(anMagB.begin(), anMagB.end(), 0.0f);
    if (fresh <= 0) return true; // el audio se detuvo: silencio, la curva cae
    feed.heardMs = nowMs;

    // ventanas a un cuarto de distancia entre si desde el cuadro anterior: ningun golpe se queda sin medir
    const int turns = juce::jlimit(1, 8, (fresh + win / 4 - 1) / (win / 4)), apart = juce::jmax(win / 4, fresh / turns);
    for (int t = 0; t < turns; ++t)
    {
        const auto back = juce::uint32(t * apart);
        std::fill(anTime.begin(), anTime.end(), 0.0f);
        if (freshA > 0) a.copyUpTo(nowA - back, anTime.data(), win);
        if (freshB > 0) b.copyUpTo(nowB - back, anTime.data() + win, win);
        std::fill(anIn.begin(), anIn.end(), juce::dsp::Complex<float>());
        for (int i = 0; i < win; ++i)
            anIn[size_t(i)] = { anTime[size_t(i)] * anWindow[size_t(i)], anTime[size_t(win + i)] * anWindow[size_t(i)] };
        anFft->perform(anIn.data(), anOut.data(), false);
        for (int k = 0; k <= n / 2; ++k)
        {
            const auto x = anOut[size_t(k)], y = anOut[size_t((n - k) & (n - 1))];
            const float ar = x.real() + y.real(), ai = x.imag() - y.imag(), br = x.imag() + y.imag(), bi = x.real() - y.real();
            anMagA[size_t(k)] = juce::jmax(anMagA[size_t(k)], 0.5f * std::sqrt(ar * ar + ai * ai));
            anMagB[size_t(k)] = juce::jmax(anMagB[size_t(k)], 0.5f * std::sqrt(br * br + bi * bi));
        }
    }
    return true;
}

void LoboEQ4AudioProcessorEditor::updateTrace(const std::vector<float>& mags, Trace& trace, float dt, float floorDb)
{
    const double sr = audioProcessor.getCurrentSampleRate();
    const int win = analyzerWindow(), n = analyzerFft();
    const double scale = 4.0 / double(win);
    // cae mas rapido cuanto mas lejos esta de lo que suena ahora, y se posa suave al llegar
    static constexpr float speeds[5] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
    const float pace = speeds[juce::jlimit(0, 4, specSpeedBox.getSelectedId() - 1)] * dt;
    const float rise = 1.0f - std::exp(-dt / 0.032f); // un golpe muy corto no llega a marcar como una nota sostenida
    const float tilt = tiltDb();

    // 1) el pico de cada punto, sin promediar: un tono marca su nivel real en cualquier frecuencia
    Trace peak {};
    const double half = 0.5 * std::log(double(maxFreq) / 10.0) / double(numPoints - 1); // media separacion entre puntos
    for (int i = 0; i < numPoints; ++i)
    {
        const double pos = double(pointFreq(i)) * n / sr;
        if (pos > n * 0.5) break; // por encima de Nyquist no hay audio
        // cubica (Catmull-Rom): curva redonda en graves, donde hay pocos bins
        const double x = juce::jlimit(1.0, double(n / 2) - 3.0, pos);
        const int k0 = int(x);
        const double t = x - k0;
        const double p0 = mags[size_t(k0 - 1)], p1 = mags[size_t(k0)], p2 = mags[size_t(k0 + 1)], p3 = mags[size_t(k0 + 2)];
        double top = juce::jmax(0.0, 0.5 * (2.0 * p1 + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t * t
                                            + (3.0 * p1 - p0 - 3.0 * p2 + p3) * t * t * t));
        const int from = int(std::ceil(pos * (1.0 - half))), to = juce::jmin(n / 2, int(pos * (1.0 + half)));
        for (int k = from; k <= to; ++k) top = juce::jmax(top, double(mags[size_t(k)]));
        peak[size_t(i)] = float(top);
    }

    // 2) cada pico redondea a sus vecinos hacia abajo sin perder altura. En graves la ventana ya lo hace;
    //    desde 250 Hz crece hasta 6 dB a un 2 %, para que los agudos no sean un enredo de lineas
    static const std::array<std::array<float, 5>, numPoints> reach = []
    {
        std::array<std::array<float, 5>, numPoints> w {};
        const double step = std::log(double(maxFreq) / 10.0) / double(numPoints - 1);
        for (int i = 0; i < numPoints; ++i)
        {
            auto ramp = [f = double(pointFreq(i))](double a, double b)
            {
                const double x = juce::jlimit(0.0, 1.0, std::log(f / a) / std::log(b / a));
                return x * x * (3.0 - 2.0 * x);
            };
            const double width = 0.0215 * ramp(250.0, 1000.0) - 0.0055 * ramp(2000.0, 9000.0);
            for (size_t j = 1; j < 5; ++j)
                w[size_t(i)][j] = width < 1.0e-4 ? 0.0f : float(std::pow(10.0, -0.3 * std::pow(double(j) * step / width, 2.0)));
        }
        return w;
    }();
    Trace level {};
    for (int i = 0; i < numPoints; ++i)
    {
        float top = peak[size_t(i)];
        for (int j = 1; j < 5; ++j)
            top = juce::jmax(top, reach[size_t(i)][size_t(j)] * juce::jmax(peak[size_t(juce::jmax(0, i - j))], peak[size_t(juce::jmin(numPoints - 1, i + j))]));
        const float db = float(20.0 * std::log10(double(top) * scale + 1.0e-12)) + tilt * std::log2(pointFreq(i) / 1000.0f);
        level[size_t(i)] = juce::jlimit(traceFloor(floorDb), 1.0f, (db - floorDb) / -floorDb);
    }
    for (int i = 0; i < numPoints; ++i)
    {
        // linea suave entre puntos; las cimas se quedan donde estan
        const float l = level[size_t(juce::jmax(0, i - 1))], c = level[size_t(i)], r = level[size_t(juce::jmin(numPoints - 1, i + 1))];
        const float t = c >= l && c >= r ? c : 0.25f * l + 0.5f * c + 0.25f * r;
        float& v = trace[size_t(i)];
        if (t > v) v += (t - v) * rise;
        else if (!frozen) v = juce::jmax(t, v - (9.0f / -floorDb + 0.45f * (v - t)) * pace);
    }
}

float LoboEQ4AudioProcessorEditor::refinePeak(float approx)
{
    const double sr = audioProcessor.getCurrentSampleRate();
    constexpr int order = 15, n = 1 << order, win = n / 2;
    juce::dsp::FFT fft(order);
    std::vector<float> d(size_t(n) * 2, 0.0f);
    audioProcessor.postRing.copyLatest(d.data(), win);
    for (int i = 0; i < win; ++i)
        d[size_t(i)] *= 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * float(i) / float(win));
    fft.performFrequencyOnlyForwardTransform(d.data());
    const int a = juce::jlimit(1, n / 2 - 2, int(approx * 0.97f * n / sr));
    const int z = juce::jlimit(a, n / 2 - 2, int(approx * 1.03f * n / sr) + 1);
    int k = a;
    for (int i = a + 1; i <= z; ++i)
        if (d[size_t(i)] > d[size_t(k)]) k = i;
    const float l = std::log(d[size_t(k - 1)] + 1.0e-12f), c = std::log(d[size_t(k)] + 1.0e-12f), r = std::log(d[size_t(k + 1)] + 1.0e-12f);
    if (c < l || c < r || l - 2.0f * c + r >= -1.0e-9f)
        return approx;
    return float((k + 0.5f * (l - r) / (l - 2.0f * c + r)) * sr / n);
}

void LoboEQ4AudioProcessorEditor::timerCallback()
{
    const bool visible = getPeer() == nullptr || isShowing();
    if (visible != countedVisible)
    {
        countedVisible = visible;
        visibleEditors += visible ? 1 : -1;
    }
    const bool active = visible && (draggingBand >= 0 || draggingOutGain || isSketching || isMarqueeSelecting || isMouseButtonDown(true));
    if (active) activeEditor = this;
    else if (activeEditor == this) activeEditor = nullptr;
    if (!visible) return; // ventana cerrada u oculta: sin trabajo

    // Entre todas las ventanas abiertas se usa como mucho la mitad del tiempo de la interfaz
    const double startMs = juce::Time::getMillisecondCounterHiRes();
    const double gap = startMs - lastTickMs;
    lastTickMs = startMs;
    if (gap < 500.0) lateness += 0.1 * (gap - lateness); // el DAW va cargado: se baja el ritmo
    if (!active && startMs < nextFrameMs) return;
    if (inputIsWaiting() && ++skippedFrames <= 6) return;
    skippedFrames = 0;

    runFrame();

    const double cost = (juce::Time::getMillisecondCounterHiRes() - startMs) + paintMs;
    if (active) // mientras arrastras algo, esta ventana va a toda velocidad
    {
        nextFrameMs = startMs;
        return;
    }
    const double congestion = juce::jlimit(1.0, 4.0, lateness / 22.0);
    const double least = activeEditor != nullptr ? 100.0 : 15.0; // las demas ceden mientras tanto
    nextFrameMs = startMs + juce::jlimit(least, 250.0, juce::jmax(cost * 2.0 * juce::jmax(1, visibleEditors), congestion > 1.0 ? 16.0 * congestion * 1.5 : 0.0));
}

void LoboEQ4AudioProcessorEditor::runFrame()
{
    if (dragPending) moveDraggedBand(dragPos);
    if (pillEdit.isVisible() && pillEditing >= 0 && !pillValueRect[size_t(pillEditing)].isEmpty())
        pillEdit.setBounds(pillValueRect[size_t(pillEditing)].toNearestInt());
    dropMissingBands();
    syncPresetName();
    undoButton.setEnabled(audioProcessor.undoManager.canUndo());
    redoButton.setEnabled(audioProcessor.undoManager.canRedo());
    if (hoverBand >= 0 || (showBandPanel && bandPanelPillRect.contains(getMouseXYRelative().toFloat())))
    {
        grabActive = false; // sin Spectrum Grab sobre un nodo o el panel
        hoverStartMs = 0.0;
    }

    // el panel sigue a la banda, salvo mientras el raton esta sobre el
    if (showBandPanel && panelOrigin() != lastPanelOrigin
        && (draggingBand >= 0 || !bandPanelPillRect.contains(getMouseXYRelative().toFloat())))
        resized();
    for (auto* sl : { &freqSlider, &gainSlider, &qSlider })
        for (auto* c : sl->getChildren())
            if (dynamic_cast<juce::Label*>(c) != nullptr) c->setAlpha(valueShown(*sl) ? 1.0f : 0.0f);
    {
        // respaldo por si el DAW se queda con la tecla: Supr con el mouse sobre la ventana
        const bool typing = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr;
        const bool down = !multiSelectedBands.empty() && !typing && isMouseOver(true) && juce::Process::isForegroundProcess()
                       && juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::deleteKey);
        if (down && !deleteWasDown) deleteBands(multiSelectedBands);
        deleteWasDown = down;
    }
    if (showBandPanel) syncTypeControls();
    if (showBandPanel && showDynSection)
    {
        densitySlider.setEnabled(specBandBtn.getToggleState() && specBandBtn.isEnabled());
        syncDynRow();
    }

    if (const auto hint = showHints && isMouseOver(true) ? hintAt(getMouseXYRelative()) : juce::String(); hint != hintText)
    {
        hintText = hint;
        repaint(0, 0, getWidth(), 44);
    }

    double nowMs = juce::Time::getMillisecondCounterHiRes();
    float dt = (lastTimerMs > 0.0) ? juce::jlimit(0.001f, 0.1f, float((nowMs - lastTimerMs) * 0.001)) : (1.0f / 60.0f);
    lastTimerMs = nowMs;

    float rawL = juce::jlimit(0.0f, 4.0f, audioProcessor.outPeakL.exchange(0.0f));
    float rawR = juce::jlimit(0.0f, 4.0f, audioProcessor.outPeakR.exchange(0.0f));
    const bool off = audioProcessor.apvts.getRawParameterValue("global_bypass")->load() > 0.5f;
    if (off) rawL = rawR = peakMax = holdL = holdR = 0.0f; // apagado, el medidor se vacia
    peakMax = juce::jmax(peakMax, rawL, rawR);
    float meterRel = std::exp(-dt / (off ? 0.04f : 0.35f));
    meterL = (rawL > meterL) ? rawL : meterL * meterRel;
    meterR = (rawR > meterR) ? rawR : meterR * meterRel;
    for (float* m : { &meterL, &meterR })
        if (*m < 1.0e-6f) *m = 0.0f;

    if (++meterTextCounter >= 6)
    {
        meterTextCounter = 0;
        displayMeterDb = juce::Decibels::gainToDecibels(juce::jmax(meterL, meterR), -99.0f);
    }

    {
        // con una banda Mid, Side, Left o Right abierta (o en Solo), el analizador muestra ese canal
        const int solo = audioProcessor.soloBand.load(), b = solo >= 0 ? solo : (showBandPanel ? selectedBand : -1);
        const auto id = "band" + juce::String(b) + "_";
        const int place = b >= 0 && audioProcessor.apvts.getRawParameterValue(id + "created")->load() > 0.5f
                          && audioProcessor.getMainBusNumInputChannels() > 1
                              ? int(audioProcessor.apvts.getRawParameterValue(id + "placement")->load()) : 0;
        if (audioProcessor.viewPlace.exchange(place) != place)
        {
            // canal nuevo: se borra el dibujo del anterior y se espera a tener solo audio del nuevo
            for (auto* t : { &preScopeData, &scopeData }) t->fill(traceFloor(analyzerFloor()));
            viewReadyMs = nowMs + 200.0;
        }
    }
    const float floorDb = analyzerFloor();
    mainFeed.dt += dt;
    if (spectrumPair(audioProcessor.preRing, audioProcessor.postRing, mainFeed))
    {
        if (nowMs >= viewReadyMs)
        {
            updateTrace(anMagA, preScopeData, mainFeed.dt, floorDb);
            updateTrace(anMagB, scopeData,    mainFeed.dt, floorDb);
        }
        mainFeed.dt = 0.0f;
    }
    if (specSC) // solo se calcula cuando se ve
    {
        scFeed.dt += dt;
        if (spectrumPair(audioProcessor.scRing, audioProcessor.scRing, scFeed))
        {
            updateTrace(anMagA, scScopeData, scFeed.dt, floorDb);
            scFeed.dt = 0.0f;
        }
    }
    else
        scScopeData.fill(traceFloor(floorDb));
    hasSignal = false;
    for (auto* t : { &preScopeData, &scopeData, &scScopeData })
        for (float v : *t)
            hasSignal = hasSignal || v > traceFloor(floorDb) + 0.01f;

    {
        auto* hub = audioProcessor.sharedSpectrum.operator->();
        int mySlot = -1; // lo publica el procesador, tambien con la ventana cerrada
        for (int s = 0; s < LoboEQ4AudioProcessor::SharedSpectrumHub::maxInstances; ++s)
            if (hub->slots[size_t(s)].owner.load() == &audioProcessor) { mySlot = s; break; }
        collisionBins.fill(0.0f);
        if (specCollision && mySlot >= 0)
        {
            for (int s = 0; s < LoboEQ4AudioProcessor::SharedSpectrumHub::maxInstances; ++s)
            {
                if (s == mySlot || hub->slots[size_t(s)].owner.load() == nullptr) continue;
                if ((nowMs - hub->slots[size_t(s)].lastSeenMs.load()) > 1000.0) continue;
                for (int k = 0; k < LoboEQ4AudioProcessor::SharedSpectrumHub::numBins; ++k)
                {
                    float otherV = hub->slots[size_t(s)].bins[size_t(k)].load();
                    float myV = (mySlot >= 0) ? hub->slots[size_t(mySlot)].bins[size_t(k)].load() : 0.0f;
                    if (otherV > 0.35f && myV > 0.35f)
                        collisionBins[size_t(k)] = juce::jmax(collisionBins[size_t(k)], juce::jmin(otherV, myV));
                }
            }
        }
    }

    if (!grabActive && hasSignal && hoverStartMs > 0.0 && (nowMs - hoverStartMs) > 450.0 && draggingBand < 0 && !isMarqueeSelecting)
    {
        juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
        if (area.contains(lastMousePos))
        {
            grabScopeData = scopeData;
            float fCenter = xToFreq(lastMousePos.x, area);
            float bestVal = 0.0f, bestF = fCenter;
            for (int i = pointIndex(juce::jmax(15.0f, fCenter * 0.72f)); i <= pointIndex(juce::jmin(30000.0f, fCenter * 1.38f)); ++i)
                if (grabScopeData[size_t(i)] > bestVal)
                {
                    bestVal = grabScopeData[size_t(i)];
                    bestF = pointFreq(i);
                }
            if (bestVal > 0.08f)
            {
                grabActive = true;
                grabFreq = refinePeak(bestF);
                grabDb = juce::jmap(bestVal, 0.0f, 1.0f, floorDb, 0.0f);
            }
        }
    }
    // solo se redibuja lo que se mueve; botones, titulo y pie quedan quietos
    repaint(0, 44, getWidth(), getHeight() - 78);
    const std::pair<float, float> foot { audioProcessor.apvts.getRawParameterValue("output_gain")->load(),
                                         audioProcessor.apvts.getRawParameterValue("global_bypass")->load() };
    if (foot != lastFoot)
    {
        lastFoot = foot;
        repaint(0, getHeight() - 34, getWidth(), 34);
    }
}

float LoboEQ4AudioProcessorEditor::freqToX(float freq, juce::Rectangle<float> area) const
{
    float minLog = std::log10(10.0f), maxLog = std::log10(maxFreq);
    return area.getX() + ((std::log10(juce::jlimit(10.0f, maxFreq, freq)) - minLog) / (maxLog - minLog)) * area.getWidth();
}

float LoboEQ4AudioProcessorEditor::xToFreq(float x, juce::Rectangle<float> area) const
{
    float minLog = std::log10(10.0f), maxLog = std::log10(maxFreq);
    float norm = juce::jlimit(0.0f, 1.0f, (x - area.getX()) / area.getWidth());
    return std::pow(10.0f, minLog + norm * (maxLog - minLog));
}

float LoboEQ4AudioProcessorEditor::dbToY(float db, juce::Rectangle<float> area) const
{
    return juce::jmap(juce::jlimit(-viewRangeDb, viewRangeDb, db), -1.3f * viewRangeDb, viewRangeDb, area.getBottom() - 28.0f, area.getY() + 24.0f);
}

float LoboEQ4AudioProcessorEditor::yToDb(float y, juce::Rectangle<float> area) const
{
    return juce::jlimit(-viewRangeDb, viewRangeDb, juce::jmap(y, area.getBottom() - 28.0f, area.getY() + 24.0f, -1.3f * viewRangeDb, viewRangeDb));
}

void LoboEQ4AudioProcessorEditor::drawGrid(juce::Graphics& g, juce::Rectangle<float> area)
{
    const std::array<float, 12> freqs { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 30000 };
    const char* labels[12] = { "10", "20", "50", "100", "200", "500", "1k", "2k", "5k", "10k", "20k", "30k" };
    const float foot = area.getBottom() - 22.0f;
    auto vertical = [&](float f, float alpha)
    {
        const float x = freqToX(f, area);
        g.setGradientFill(juce::ColourGradient(juce::Colours::white.withAlpha(alpha * 0.35f), x, area.getY(), juce::Colours::white.withAlpha(alpha), x, area.getY() + area.getHeight() * 0.45f, false));
        g.fillRect(x, area.getY(), 1.0f, foot - area.getY());
    };
    for (float decade : { 10.0f, 100.0f, 1000.0f, 10000.0f })
        for (int m = 2; m <= 9; ++m)
            if (const float f = decade * float(m); f < 30000.0f) vertical(f, 0.030f);
    for (float f : { 100.0f, 1000.0f, 10000.0f }) vertical(f, 0.115f); // las decadas guian la vista

    g.setFont(look::font(10.0f));
    g.setColour(look::soft.withAlpha(0.72f));
    for (size_t i = 0; i < freqs.size(); ++i)
    {
        const float x = freqToX(freqs[i], area);
        const auto box = juce::Rectangle<float>(juce::jmax(x - 16.0f, area.getX() - 6.0f), area.getBottom() - 17.0f, 32.0f, 13.0f);
        g.drawText(labels[i], box, i == 0 ? juce::Justification(juce::Justification::centredLeft) : juce::Justification(juce::Justification::centred), false);
    }

    const int step = (viewRangeDb <= 6.5f) ? 2 : (viewRangeDb <= 13.0f ? 3 : 6);
    for (int db = -int(viewRangeDb); db <= int(viewRangeDb); db += step)
    {
        const float y = dbToY(float(db), area);
        if (db == 0)
        {
            g.setColour(look::gold.withAlpha(0.10f));
            g.fillRect(area.getX(), y - 2.5f, area.getWidth(), 5.0f);
            g.setColour(look::gold.withAlpha(0.92f));
            g.fillRect(area.getX(), y - 0.75f, area.getWidth(), 1.5f);
        }
        else
        {
            g.setColour(juce::Colours::white.withAlpha(0.042f));
            g.fillRect(area.getX(), y, area.getWidth(), 1.0f);
        }
        const juce::Rectangle<float> tag(area.getRight() - 62.0f, y - 7.0f, 30.0f, 14.0f);
        if (db == 0) // el cero se lee sobre la linea
        {
            g.setColour(juce::Colour(0xff17151b));
            g.fillRect(tag.withTrimmedLeft(17.0f).expanded(2.0f, -2.0f));
        }
        g.setColour(look::gold.withAlpha(db == 0 ? 1.0f : 0.80f));
        g.setFont(look::font(10.0f));
        g.drawText((db > 0 ? "+" : "") + juce::String(db), tag, juce::Justification::centredRight, false);
    }

    rangeBadgeRect = { area.getRight() - 66.0f, area.getY() + 1.0f, 44.0f, 17.0f };
    g.setColour(juce::Colour(0xff26242c));
    g.fillRoundedRectangle(rangeBadgeRect, 4.0f);
    g.setColour(juce::Colours::white.withAlpha(0.06f));
    g.drawRoundedRectangle(rangeBadgeRect.reduced(0.5f), 4.0f, 1.0f);
    g.setColour(look::gold);
    g.setFont(look::font(10.0f, look::medium));
    g.drawText(juce::String(int(viewRangeDb)) + " dB", rangeBadgeRect, juce::Justification::centred, false);
}

void LoboEQ4AudioProcessorEditor::drawSpectrum(juce::Graphics& g, juce::Rectangle<float> area)
{
    bool globalByp = audioProcessor.apvts.getRawParameterValue("global_bypass")->load() > 0.5f;
    if (!hasSignal || globalByp || (!specPre && !specPost && !specSC)) return;

    auto buildAndDraw = [&](const Trace& data, juce::Colour fillCol, juce::Colour strokeCol)
    {
        // curva redondeada que pasa por todos los puntos sin inventar picos
        juce::Path strokePath;
        const float nyquist = float(audioProcessor.getCurrentSampleRate() * 0.5);
        static const float logSpan = std::log(maxFreq / 10.0f);
        const int count = juce::jlimit(2, numPoints, 1 + int(std::log(nyquist / 10.0f) / logSpan * float(numPoints - 1)));
        const float dx = area.getWidth() / float(numPoints - 1), lastX = area.getX() + dx * float(count - 1);
        auto yOf = [&](int i) { return juce::jmin(area.getBottom() + 4.0f, juce::jmap(data[size_t(i)], 0.0f, 1.0f, float(getHeight() - 38), 70.0f)); }; // 0 = suelo del rango, 1 = 0 dBFS
        auto slope = [](float before, float after) { return before * after <= 0.0f ? 0.0f : 2.0f * before * after / (before + after); };
        float y0 = yOf(0), y1 = yOf(1), m0 = y1 - y0;
        strokePath.preallocateSpace(count * 7 + 20);
        const int cuts = juce::jlimit(1, 4, juce::roundToInt(dx * 0.8f));
        strokePath.startNewSubPath(area.getX(), y0);
        for (int i = 1; i < count; ++i)
        {
            const float x = area.getX() + dx * float(i), y2 = i + 1 < count ? yOf(i + 1) : y1;
            const float m1 = slope(y1 - y0, y2 - y1);
            const float d = y1 - y0;
            if (std::abs(m0 - d) + std::abs(m1 - d) > 0.9f) // donde casi es recta no hacen falta mas puntos
                for (int k = 1; k < cuts; ++k)
                {
                    const float t = float(k) / float(cuts), u = t * t * (3.0f - 2.0f * t), v = 1.0f - t;
                    strokePath.lineTo(x - dx * v, y0 + d * u + m0 * t * v * v - m1 * t * t * v);
                }
            strokePath.lineTo(x, y1);
            y0 = y1; y1 = y2; m0 = m1;
        }
        juce::Graphics::ScopedSaveState clipState(g);
        g.reduceClipRegion(area.getSmallestIntegerContainer());
        juce::Path fillPath(strokePath);
        fillPath.lineTo(lastX, area.getBottom());
        fillPath.lineTo(area.getX(), area.getBottom());
        fillPath.closeSubPath();

        juce::ColourGradient shade(fillCol, 0, area.getY(), fillCol.withMultipliedAlpha(0.18f), 0, area.getBottom(), false);
        shade.addColour(0.55, fillCol.withMultipliedAlpha(0.82f));
        g.setGradientFill(shade);
        g.fillPath(fillPath);
        g.setColour(strokeCol);
        g.strokePath(strokePath, juce::PathStrokeType(1.1f, juce::PathStrokeType::beveled));
    };

    if (specSC)   buildAndDraw(scScopeData, look::red.withAlpha(0.12f), look::red.withAlpha(0.45f));
    if (specCollision)
    {
        for (int k = 0; k + 1 < LoboEQ4AudioProcessor::SharedSpectrumHub::numBins; ++k)
        {
            float colV = collisionBins[size_t(k)];
            if (colV > 0.35f)
            {
                float f0 = 20.0f * std::pow(1000.0f, float(k) / float(LoboEQ4AudioProcessor::SharedSpectrumHub::numBins - 1));
                float f1 = 20.0f * std::pow(1000.0f, float(k + 1) / float(LoboEQ4AudioProcessor::SharedSpectrumHub::numBins - 1));
                float x0 = freqToX(f0, area), x1 = freqToX(f1, area);
                float alpha = juce::jlimit(0.08f, 0.38f, (colV - 0.35f) * 0.7f);
                g.setColour(juce::Colour(0xffef4444).withAlpha(alpha));
                g.fillRect(x0, area.getY() + 24.0f, juce::jmax(2.0f, x1 - x0), area.getHeight() - 52.0f);
            }
        }
    }
    if (specPre)  buildAndDraw(preScopeData, juce::Colour(0xffc9bfdc).withAlpha(0.045f), juce::Colours::white.withAlpha(0.13f));
    if (specPost) buildAndDraw(scopeData, juce::Colour(0xffc9bfdc).withAlpha(0.155f), juce::Colour(0xffdcd6e6).withAlpha(0.46f));
    if (grabActive)
    {
        buildAndDraw(grabScopeData, look::gold.withAlpha(0.11f), look::gold.withAlpha(0.80f));
        float gx = freqToX(grabFreq, area);
        const float flDb = analyzerFloor();
        float normY = juce::jlimit(0.0f, 1.0f, juce::jmap(grabDb, flDb, 0.0f, 0.0f, 1.0f));
        float gy = juce::jmap(normY, 0.0f, 1.0f, float(getHeight() - 38), 70.0f);
        g.setColour(look::gold);
        g.fillEllipse(gx - 5.0f, gy - 5.0f, 10.0f, 10.0f);
        juce::String gLbl = (grabFreq >= 1000.0f ? juce::String(grabFreq / 1000.0f, 2) + "k" : juce::String(grabFreq, 1)) + " Hz (" + juce::String(grabDb - tiltDb() * std::log2(grabFreq / 1000.0f), 1) + " dB)";
        float lx = juce::jlimit(area.getX() + 6.0f, area.getRight() - 126.0f, gx - 60.0f);
        float ly = juce::jmax(area.getY() + 6.0f, gy - 26.0f);
        g.setColour(juce::Colour(0xe614161c));
        g.fillRoundedRectangle(lx, ly, 120.0f, 18.0f, 4.0f);
        g.setColour(look::gold);
        g.setFont(look::font(8.5f, look::medium));
        g.drawText(gLbl, int(lx), int(ly), 120, 18, juce::Justification::centred);
    }
}

void LoboEQ4AudioProcessorEditor::drawEQCurves(juce::Graphics& g, juce::Rectangle<float> area)
{
    juce::Graphics::ScopedSaveState clipState(g);
    g.reduceClipRegion(area.getSmallestIntegerContainer());
    // las curvas salen de la pantalla en lugar de quedarse pegadas abajo
    auto curveY = [&](float db) { return juce::jmap(db, -1.3f * viewRangeDb, viewRangeDb, area.getBottom() - 28.0f, area.getY() + 24.0f); };
    double sr = audioProcessor.getCurrentSampleRate();
    const int phase = int(audioProcessor.apvts.getRawParameterValue("phase_mode")->load());
    int numPts = int(area.getWidth()) + 2;
    std::array<std::vector<float>, 5> sums; // estereo, mid, side, left, right
    std::array<bool, 5> used {};
    sums[0].assign(size_t(numPts), 0.0f);
    float zeroY = dbToY(0.0f, area);
    bool anyActive = false;
    struct Dot { int b, place; float bx, by; bool bypassed, isMulti; juce::Colour col; };
    std::vector<Dot> nodes;

    const bool globalByp = audioProcessor.apvts.getRawParameterValue("global_bypass")->load() > 0.5f;
    int soloIdx = audioProcessor.soloBand.load();
    for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
    {
        auto prefix = "band" + juce::String(b) + "_";
        if (audioProcessor.apvts.getRawParameterValue(prefix + "created")->load() < 0.5f) continue;

        anyActive = true;
        bool bypassed  = audioProcessor.apvts.getRawParameterValue(prefix + "bypassed")->load() > 0.5f;
        bool dimmedBySolo = (soloIdx >= 0 && soloIdx != b);
        float freq     = audioProcessor.apvts.getRawParameterValue(prefix + "freq")->load();
        float gain     = audioProcessor.bandGain(b);
        float q        = audioProcessor.apvts.getRawParameterValue(prefix + "q")->load();
        float dynRange = audioProcessor.apvts.getRawParameterValue(prefix + "dyn")->load();
        int type       = static_cast<int>(audioProcessor.apvts.getRawParameterValue(prefix + "type")->load());
        int slopeIdx   = static_cast<int>(audioProcessor.apvts.getRawParameterValue(prefix + "slope")->load());
        int place      = static_cast<int>(audioProcessor.apvts.getRawParameterValue(prefix + "placement")->load());
        int numStages  = (type == 7) ? 2 : LoboEQ4AudioProcessor::slopeIndexToStages(slopeIdx);

        float dynOffset = bypassed || globalByp ? 0.0f : audioProcessor.currentDynOffsetDb[b].load();
        const bool isDuck = audioProcessor.apvts.getRawParameterValue(prefix + "duck")->load() > 0.5f;
        float totalBandGain = juce::jlimit(-30.0f, 30.0f, gain + (isDuck ? 0.0f : dynOffset)); // Duck es volumen: no mueve la curva

        struct CurveStages
        {
            std::array<std::array<float, 6>, LoboEQ4AudioProcessor::maxStagesPerBand> digital {};
            std::array<LoboEQ4AudioProcessor::AnalogStage, LoboEQ4AudioProcessor::maxStagesPerBand> analog {};
            float freq = 1000.0f;
        };
        auto build = [&](float gDb, float f0)
        {
            CurveStages st {};
            st.freq = f0;
            for (int s = 0; s < numStages; ++s)
            {
                st.digital[size_t(s)] = LoboEQ4AudioProcessor::makeStage(type, slopeIdx, s, sr, f0, q, gDb);
                st.analog[size_t(s)] = LoboEQ4AudioProcessor::analogStage(type, slopeIdx, s, q, gDb);
            }
            return st;
        };
        auto magnitude = [&](const CurveStages& st, float f)
        {
            // La respuesta digital se refleja a partir de Nyquist: antes de llegar se pasa, sin quiebre, a la analogica.
            // Natural (2x) y Linear ya siguen la analogica.
            const double blend = phase != 0 ? 1.0 : juce::jlimit(0.0, 1.0, (double(f) / sr - 0.25) / 0.22);
            double analogDb = 0.0;
            if (blend > 0.0)
            {
                double power = 1.0;
                for (int n = 0; n < numStages; ++n)
                    power *= LoboEQ4AudioProcessor::analogPower(st.analog[size_t(n)], double(f) / double(st.freq));
                analogDb = 10.0 * std::log10(juce::jmax(1.0e-20, power));
                if (blend >= 1.0) return float(analogDb);
            }
            const double w = juce::MathConstants<double>::twoPi * f / sr;
            const double c1 = std::cos(w), s1 = std::sin(w), c2 = 2.0 * c1 * c1 - 1.0, s2 = 2.0 * s1 * c1;
            double num = 1.0, den = 1.0;
            for (int n = 0; n < numStages; ++n)
            {
                const auto& k = st.digital[size_t(n)];
                const double nr = k[0] + k[1] * c1 + k[2] * c2, ni = k[1] * s1 + k[2] * s2;
                const double dr = k[3] + k[4] * c1 + k[5] * c2, di = k[4] * s1 + k[5] * s2;
                num *= nr * nr + ni * ni;
                den *= dr * dr + di * di;
            }
            const double digitalDb = 10.0 * std::log10(juce::jmax(1.0e-20, num / den));
            const double t = blend * blend * (3.0 - 2.0 * blend);
            return float(digitalDb + (analogDb - digitalDb) * t);
        };
        auto cached = [&](CurveCache& c, float gDb, float f0) -> const std::vector<float>&
        {
            const std::array<float, 9> key { gDb, f0, q, float(type), float(slopeIdx), float(sr), float(phase), area.getWidth(), area.getX() };
            if (c.key != key || int(c.db.size()) != numPts)
            {
                c.key = key;
                c.db.resize(size_t(numPts));
                const auto st = build(gDb, f0);
                for (int idx = 0; idx < numPts; ++idx)
                    c.db[size_t(idx)] = magnitude(st, xToFreq(area.getX() + float(idx), area));
            }
            return c.db;
        };
        const float dynF = isDuck ? freq : LoboEQ4AudioProcessor::dynamicFreq(type, freq, dynOffset);
        const auto& restDb = cached(restCurves[size_t(b)], gain, freq);
        const bool still = totalBandGain == gain && dynF == freq;
        const auto& moveDb = still ? restDb : cached(moveCurves[size_t(b)], totalBandGain, dynF);

        juce::Colour placeCol = (place == 1) ? juce::Colour(0xffeab308) : (place == 2) ? juce::Colour(0xff38bdf8)
                              : (place == 3) ? juce::Colour(0xff22c55e) : (place == 4) ? juce::Colour(0xfff43f5e) : bandColours[size_t(b)];
        auto col = bypassed ? look::faint : placeCol;

        if (!bypassed)
        {
            auto& sum = sums[size_t(juce::jlimit(0, 4, place))];
            if (sum.empty()) sum.assign(size_t(numPts), 0.0f);
            used[size_t(juce::jlimit(0, 4, place))] = true;
            for (int idx = 0; idx < numPts; ++idx) sum[size_t(idx)] += moveDb[size_t(idx)];
        }

        // Spectral: lo que baja o sube en cada frecuencia, tambien en la curva total
        const bool spectral = !isDuck && type <= 2 && std::abs(dynRange) > 0.05f && audioProcessor.apvts.getRawParameterValue(prefix + "spec")->load() > 0.5f;
        std::vector<float> specDb;
        if (spectral && !bypassed && !globalByp)
        {
            constexpr int n = LoboEQ4AudioProcessor::numSpecSlices;
            std::array<float, n> slice;
            float most = 0.0f;
            for (int s = 0; s < n; ++s)
            {
                slice[size_t(s)] = audioProcessor.currentSpecSliceDb[size_t(b)][size_t(s)].load();
                most = juce::jmax(most, std::abs(slice[size_t(s)]));
            }
            if (most > 0.03f)
            {
                specDb.resize(size_t(numPts));
                static const float span = std::log(2000.0f);
                for (int idx = 0; idx < numPts; ++idx)
                {
                    const float at = std::log(xToFreq(area.getX() + float(idx), area) / 10.0f) / span * float(n - 1);
                    const int mid = juce::roundToInt(at);
                    float acc = 0.0f, weight = 0.0f;
                    for (int s = mid - 2; s <= mid + 2; ++s)
                    {
                        const float d = float(s) - at, w = std::exp(-d * d);
                        acc += w * slice[size_t(juce::jlimit(0, n - 1, s))];
                        weight += w;
                    }
                    specDb[size_t(idx)] = acc / weight;
                    sums[size_t(juce::jlimit(0, 4, place))][size_t(idx)] += specDb[size_t(idx)];
                }
            }
        }
        const juce::Path curve = lightPath(numPts, area.getX(), [&](int i) { return curveY(restDb[size_t(i)]); });
        juce::Path fillPath(curve);

        fillPath.lineTo(area.getRight(), zeroY);
        fillPath.lineTo(area.getX(), zeroY);
        fillPath.closeSubPath();
        {
            const float a = (bypassed || dimmedBySolo) ? 0.03f : soloIdx == b ? 0.38f : (b == hoverBand ? 0.40f : (b == selectedBand && showBandPanel ? 0.28f : 0.17f));
            const float peakY = curveY(gain);
            const float farY = std::abs(peakY - zeroY) < 30.0f ? area.getBottom() : peakY;
            g.setGradientFill(juce::ColourGradient(col.withAlpha(a * 0.25f), 0, zeroY, col.withAlpha(a), 0, farY, false));
            g.fillPath(fillPath);
            if (!bypassed && !dimmedBySolo && soloIdx != b && !(b == selectedBand && showBandPanel))
            {
                g.setColour(col.withAlpha(b == hoverBand ? 0.9f : 0.38f));
                g.strokePath(curve, juce::PathStrokeType(1.1f));
            }
        }

        if (!bypassed && !globalByp && !isDuck && !dimmedBySolo && std::abs(dynRange) > 0.05f && (type <= 4 || type == 7))
        {
            // hasta donde puede llegar la dinamica, muy tenue; y encima, lo que se mueve ahora
            const float limitGain = juce::jlimit(-30.0f, 30.0f, gain + audioProcessor.bandRange(b));
            const auto& limitDb = cached(rangeCurves[size_t(b)], limitGain, LoboEQ4AudioProcessor::dynamicFreq(type, freq, limitGain - gain));
            auto between = [&](const std::vector<float>& from, auto&& to)
            {
                juce::Path zone = lightPath(numPts, area.getX(), [&](int i) { return curveY(from[size_t(i)]); });
                const juce::Path back = lightPath(numPts, 0.0f, [&](int i) { return curveY(to(numPts - 1 - i)); });
                juce::Path::Iterator it(back);
                const float right = area.getX() + float(numPts - 1);
                while (it.next()) zone.lineTo(right - it.x1, it.y1);
                zone.closeSubPath();
                return zone;
            };
            const auto tone = spectral ? look::violet : col;
            g.setColour(tone.withAlpha(b == selectedBand && showBandPanel ? 0.13f : 0.08f));
            g.fillPath(between(restDb, [&](int i) { return limitDb[size_t(i)]; }));
            if (!specDb.empty())
            {
                g.setColour(tone.withAlpha(0.42f));
                g.fillPath(between(restDb, [&](int i) { return restDb[size_t(i)] + specDb[size_t(i)]; }));
            }
            else if (!still)
            {
                g.setColour(tone.withAlpha(0.20f));
                g.fillPath(between(restDb, [&](int i) { return moveDb[size_t(i)]; }));
            }
        }

        if ((b == selectedBand && showBandPanel && !dimmedBySolo) || soloIdx == b)
        {
            g.setColour(col.withAlpha(bypassed ? 0.4f : 0.85f));
            g.strokePath(curve, juce::PathStrokeType(1.6f));
        }

        bool isZeroNode = (type == 3 || type == 4 || type == 5 || type == 6 || type == 8);
        float bx = freqToX(freq, area);
        float by = isZeroNode ? zeroY : dbToY(gain, area);
        bool isMulti = std::find(multiSelectedBands.begin(), multiSelectedBands.end(), b) != multiSelectedBands.end();
        nodes.push_back({ b, place, bx, by, bypassed, isMulti, col });
    }

    if (anyActive)
    {
        const juce::PathStrokeType::JointStyle j = juce::PathStrokeType::curved;
        auto channelPath = [&](int place)
        {
            const auto& own = sums[size_t(place)];
            return lightPath(numPts, area.getX(), [&](int i)
            { return curveY(sums[0][size_t(i)] + (place > 0 && !own.empty() ? own[size_t(i)] : 0.0f)); });
        };
        // Mid y Side (o Left y Right) son caminos distintos: no se suman, cada uno lleva su curva
        const bool ms = used[1] || used[2], lr = used[3] || used[4];
        const int main = ms ? 1 : (lr ? 3 : 0);
        const auto grey = look::faint;
        auto thin = [&](int place, juce::Colour c)
        {
            g.setColour((globalByp ? grey : c).withAlpha(soloIdx >= 0 ? 0.22f : 0.85f));
            g.strokePath(channelPath(place), juce::PathStrokeType(1.5f, j));
        };
        if (ms) thin(2, juce::Colour(0xff38bdf8));
        if (lr && ms) thin(3, juce::Colour(0xff22c55e));
        if (lr) thin(4, juce::Colour(0xfff43f5e));

        const juce::Path masterCurve = channelPath(main);
        const auto line = globalByp ? grey : look::gold; // gris con el plugin apagado
        if (soloIdx < 0)
        {
            g.setColour(line.withAlpha(0.09f));
            g.strokePath(masterCurve, juce::PathStrokeType(9.0f, j));
            g.setColour(line.withAlpha(0.22f));
            g.strokePath(masterCurve, juce::PathStrokeType(4.5f, j));
        }
        g.setColour(line.withAlpha(soloIdx >= 0 ? 0.25f : 1.0f)); // en Solo no se oye la curva: queda de fondo
        g.strokePath(masterCurve, juce::PathStrokeType(soloIdx >= 0 ? 1.4f : 2.0f, j));
    }

    // los puntos van encima de todas las curvas
    for (const auto& [b, place, bx, by, bypassed, isMulti, col] : nodes)
    {
        {
            const bool active = (b == selectedBand && showBandPanel) || isMulti;
            const float r = active || b == hoverBand ? 10.0f : 8.5f;
            const auto node = col.withMultipliedSaturation(0.9f).withMultipliedAlpha(bypassed ? 0.45f : soloIdx >= 0 && soloIdx != b ? 0.35f : 1.0f);
            g.setColour(node.withMultipliedAlpha(active || b == hoverBand ? 0.30f : 0.14f));
            g.fillEllipse(bx - r - 5.0f, by - r - 5.0f, (r + 5.0f) * 2.0f, (r + 5.0f) * 2.0f);
            g.setColour(juce::Colours::black.withAlpha(0.45f));
            g.fillEllipse(bx - r, by - r + 1.5f, r * 2.0f, r * 2.0f);
            g.setGradientFill(juce::ColourGradient(node.brighter(0.45f), bx, by - r, node.darker(0.25f), bx, by + r, false));
            g.fillEllipse(bx - r, by - r, r * 2.0f, r * 2.0f);
            g.setColour(active ? juce::Colours::white : juce::Colour(0xff121014));
            g.drawEllipse(bx - r, by - r, r * 2.0f, r * 2.0f, active ? 2.0f : 1.0f);
            g.setColour(juce::Colour(0xff121014));
            g.setFont(look::font(8.5f, look::medium));
            g.drawText(juce::String(b + 1), int(bx - r), int(by - r), int(r * 2.0f), int(r * 2.0f), juce::Justification::centred);
        }
        if (place > 0)
        {
            const char* badges[5] = { "", "M", "S", "L", "R" };
            g.setColour(juce::Colour(0xff141218).withAlpha(0.85f));
            g.fillRoundedRectangle(bx - 7.0f, by - 22.0f, 14.0f, 12.0f, 3.0f);
            g.setColour(col);
            g.setFont(look::font(8.5f, look::medium));
            g.drawText(badges[place], int(bx - 7), int(by - 22), 14, 12, juce::Justification::centred);
        }
    }

    if (const int view = audioProcessor.viewPlace.load(); view > 0 && !globalByp)
    {
        // que canal se esta viendo, y si de verdad tiene sonido
        const char* names[5] = { "", "Mid", "Side", "Left", "Right" };
        const float top = *std::max_element(preScopeData.begin(), preScopeData.end());
        const bool silent = top <= 0.0f && juce::Time::getMillisecondCounterHiRes() > viewReadyMs + 300.0 && juce::jmax(meterL, meterR) > 1.0e-4f && audioProcessor.soloBand.load() < 0;
        g.setColour(look::soft);
        g.setFont(look::font(10.0f, look::medium));
        g.drawText(juce::String::fromUTF8("Analizador: ") + names[view] + (silent ? juce::String::fromUTF8("  (sin señal)") : juce::String()),
                   int(area.getX()) + 10, int(area.getY()) + 6, 240, 16, juce::Justification::left);
    }

    drawNodeMiniPill(g, area);

    // estado de Duck: cuanto baja, o por que no puede actuar
    {
        if (audioProcessor.scPeak.exchange(0.0f) > 1.0e-3f) scSeenMs = juce::Time::getMillisecondCounter();
        bool any = false, noSC = false;
        float down = 0.0f;
        for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
        {
            const auto prefix = "band" + juce::String(b) + "_";
            auto v = [&](const char* k) { return audioProcessor.apvts.getRawParameterValue(prefix + k)->load(); };
            if (v("created") < 0.5f || v("bypassed") > 0.5f || v("duck") < 0.5f) continue;
            if (v("sc") < 0.5f) { any = noSC = true; continue; }
            any = true;
            down += audioProcessor.currentDynOffsetDb[size_t(b)].load();
        }
        if (any && !globalByp)
        {
            const bool heard = scSeenMs != 0 && juce::Time::getMillisecondCounter() - scSeenMs < 3000;
            const juce::Rectangle<float> tag(area.getCentreX() - 130.0f, area.getY() + 6.0f, 260.0f, 22.0f);
            g.setColour(juce::Colour(0xee1c1f28));
            g.fillRoundedRectangle(tag, 6.0f);
            g.setColour(heard ? juce::Colour(0xff38bdf8) : juce::Colour(0xfff59e0b));
            g.drawRoundedRectangle(tag, 6.0f, 1.0f);
            g.setFont(look::font(10.5f, look::medium));
            g.drawText(heard ? "DUCK  " + juce::String(std::abs(down) < 0.05f ? 0.0f : down, 1) + " dB" : juce::String(noSC ? "DUCK: activa SC" : "DUCK: no llega audio al sidechain"),
                       tag.toNearestInt(), juce::Justification::centred);
        }
    }
}

juce::Point<float> LoboEQ4AudioProcessorEditor::nodePos(int band) const
{
    const juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    const auto prefix = "band" + juce::String(band) + "_";
    auto v = [&](const char* n) { return audioProcessor.apvts.getRawParameterValue(prefix + n)->load(); };
    const int type = int(v("type"));
    const bool zero = type == 3 || type == 4 || type == 5 || type == 6 || type == 8;
    return { freqToX(v("freq"), area), dbToY(zero ? 0.0f : audioProcessor.bandGain(band), area) };
}

// El nodo mas cercano al mouse. Si hay dos encima, manda el de la banda abierta.
int LoboEQ4AudioProcessorEditor::nodeAt(juce::Point<float> at) const
{
    int found = -1;
    float best = 15.0f;
    for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
        if (audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_created")->load() > 0.5f)
            if (const float dist = nodePos(b).getDistanceFrom(at) - (showBandPanel && b == selectedBand ? 0.5f : 0.0f); dist < best)
            {
                best = dist;
                found = b;
            }
    return found;
}

juce::Point<int> LoboEQ4AudioProcessorEditor::panelOrigin() const
{
    // siempre abajo; solo acompana a la banda en horizontal
    const int pw = showDynSection ? 700 : 460;
    const int left = juce::jlimit(8, juce::jmax(8, getWidth() - pw - (outKnob.isVisible() ? 108 : 44)), int(nodePos(selectedBand).x) - pw / 2);
    return { left, getHeight() - 38 - panelHeight() };
}

// Solo: una ventana de luz sobre la zona que se oye (-6 dB); lo demas queda en penumbra
void LoboEQ4AudioProcessorEditor::drawSoloZone(juce::Graphics& g, juce::Rectangle<float> area, int band)
{
    const auto id = "band" + juce::String(band) + "_";
    auto v = [&](const char* key) { return audioProcessor.apvts.getRawParameterValue(id + key)->load(); };
    const auto shape = LoboEQ4AudioProcessor::soloShape(int(v("type")), v("q"));
    const double freq = v("freq");
    auto heard = [&](float x)
    {
        double power = 1.0;
        for (int s = 0; s < 2; ++s)
            power *= LoboEQ4AudioProcessor::analogPower(LoboEQ4AudioProcessor::analogStage(shape.type, shape.slope, shape.type == 6 ? 0 : s, shape.q, 0.0f),
                                                        double(xToFreq(x, area)) / freq);
        return power > 0.251;
    };
    float left = area.getRight(), right = area.getX();
    for (float x = area.getX(); x <= area.getRight(); x += 1.0f)
        if (heard(x)) { left = juce::jmin(left, x); right = juce::jmax(right, x); }
    if (right <= left) return;

    const auto shade = juce::Colour(0xff0a090d);
    const float top = 45.0f, bottom = float(getHeight() - 34);
    constexpr float soft = 34.0f; // la penumbra entra poco a poco
    auto side = [&](float edge, float end)
    {
        const float dir = end < edge ? -1.0f : 1.0f;
        g.setGradientFill(juce::ColourGradient(shade.withAlpha(0.20f), edge, 0, shade.withAlpha(0.60f), edge + dir * soft, 0, false));
        g.fillRect(juce::Rectangle<float>::leftTopRightBottom(juce::jmin(edge, end), top, juce::jmax(edge, end), bottom));
    };
    if (left > area.getX() + 1.5f)      side(left, 0.0f);
    if (right < area.getRight() - 1.5f) side(right, float(getWidth()));

    const int place = int(v("placement"));
    const auto col = place == 1 ? juce::Colour(0xffeab308) : place == 2 ? juce::Colour(0xff38bdf8) : place == 3 ? juce::Colour(0xff22c55e)
                   : place == 4 ? juce::Colour(0xfff43f5e) : bandColours[size_t(band)];
    juce::ColourGradient glow(col.withAlpha(0.0f), left, 0, col.withAlpha(0.0f), right, 0, false);
    glow.addColour(juce::jlimit(0.05, 0.95, double((freqToX(float(freq), area) - left) / (right - left))), col.withAlpha(0.10f));
    g.setGradientFill(glow);
    g.fillRect(juce::Rectangle<float>::leftTopRightBottom(left, top, right, bottom));

    for (float x : { left, right })
    {
        if (x <= area.getX() + 1.5f || x >= area.getRight() - 1.5f) continue;
        juce::ColourGradient line(col.withAlpha(0.0f), 0, top, col.withAlpha(0.0f), 0, bottom, false);
        line.addColour(0.18, col.withAlpha(0.55f));
        line.addColour(0.75, col.withAlpha(0.55f));
        g.setGradientFill(line);
        g.fillRect(x - 0.5f, top, 1.0f, bottom - top);
    }
}

int LoboEQ4AudioProcessorEditor::pillValueAt(juce::Point<float> p) const
{
    for (int i = 0; i < 3; ++i)
        if (pillValueRect[size_t(i)].contains(p)) return i;
    return -1;
}

// Un paso es lo minimo que cambia cada valor: 0.1 % en Hz, 0.01 dB, 0.2 % en Q (igual que las perillas)
void LoboEQ4AudioProcessorEditor::nudgePill(int which, double steps)
{
    auto* p = audioProcessor.apvts.getParameter("band" + juce::String(selectedBand) + "_" + pillKeys[which]);
    if (p == nullptr) return;
    const double now = double(p->convertFrom0to1(p->getValue()));
    if (std::abs(pillRunning - now) > juce::jmax(0.011, std::abs(now) * 0.002)) pillRunning = now;
    if (which == 1) pillRunning += 0.01 * steps;
    else            pillRunning *= std::exp((which == 0 ? 0.001 : 0.002) * steps);
    const auto range = p->getNormalisableRange();
    pillRunning = juce::jlimit(double(range.start), double(range.end), pillRunning);
    p->setValueNotifyingHost(p->convertTo0to1(float(pillRunning)));
    wakePill(selectedBand);
}

void LoboEQ4AudioProcessorEditor::openPillEdit(int which)
{
    if (pillBand < 0) return;
    pillEditing = which;
    pillEditBand = pillBand;
    const auto key = "band" + juce::String(pillBand) + "_" + pillKeys[which];
    const float now = audioProcessor.apvts.getRawParameterValue(key)->load();
    pillEdit.setText(which == 0 ? (now < 1000.0f ? juce::String(now, 1) : juce::String(juce::roundToInt(now))) : juce::String(now, 2), false);
    pillEdit.setBounds(pillValueRect[size_t(which)].toNearestInt());
    pillEdit.setVisible(true);
    pillEdit.toFront(true);
    pillEdit.grabKeyboardFocus();
    pillEdit.selectAll();
    wakePill(pillBand);
}

void LoboEQ4AudioProcessorEditor::closePillEdit(bool keep)
{
    if (!pillEdit.isVisible()) return;
    const auto text = pillEdit.getText().trim();
    pillEdit.setVisible(false); // suelta el teclado: el DAW vuelve a recibir sus teclas
    const auto id = "band" + juce::String(pillEditBand) + "_";
    if (keep && text.containsAnyOf("0123456789") && audioProcessor.apvts.getRawParameterValue(id + "created")->load() > 0.5f)
        if (auto* p = audioProcessor.apvts.getParameter(id + pillKeys[pillEditing]))
            if (const float v = p->getValueForText(text); std::abs(v - p->getValue()) > 1.0e-6f)
            {
                newStep("Edit Value");
                touch(p, v);
            }
    wakePill(pillEditBand);
    repaint();
}

void LoboEQ4AudioProcessorEditor::drawNodeMiniPill(juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto mouse = getMouseXYRelative().toFloat();
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (pillEdit.isVisible() || pillDrag >= 0 || soloGrab || (pillBand >= 0 && pillRect.contains(mouse) && isMouseOver(true)))
        pillSeenMs = nowMs; // en uso: no se va
    const bool open = showBandPanel && pillFor == selectedBand;
    const float shown = juce::jlimit(0.0f, 1.0f, 1.0f - float(nowMs - pillSeenMs - (open || pillFor == hoverBand ? 4000.0 : 400.0)) / 250.0f);

    miniSoloRect = {}; miniBypRect = {}; miniDelRect = {}; pillRect = {}; pillTypeRect = {}; pillSlopeRect = {};
    pillValueRect.fill({});
    pillBand = shown > 0.0f ? pillFor : -1;
    if (pillBand < 0) return;
    const auto prefix = "band" + juce::String(pillBand) + "_";
    auto v = [&](const char* n) { return audioProcessor.apvts.getRawParameterValue(prefix + n)->load(); };
    if (v("created") < 0.5f) { pillBand = -1; return; }
    if (shown < 1.0f) g.beginTransparencyLayer(shown);
    auto choice = [&](const char* n)
    {
        auto* c = dynamic_cast<juce::AudioParameterChoice*>(audioProcessor.apvts.getParameter(prefix + n));
        return c != nullptr ? c->getCurrentChoiceName() : juce::String();
    };

    const auto n = nodePos(pillBand);
    const float pw = 158.0f, ph = 60.0f;
    const float px = juce::jlimit(area.getX() + 4.0f, area.getRight() - pw - 4.0f, n.x - pw * 0.5f);
    float py = n.y - ph - 12.0f > area.getY() ? n.y - ph - 12.0f : n.y + 14.0f;
    if (showBandPanel && py + ph > float(lastPanelOrigin.y))
        py = float(lastPanelOrigin.y) - ph - 4.0f;
    pillRect = { px, py, pw, ph };
    const auto col = bandColours[size_t(pillBand) % bandColours.size()];

    g.setColour(col);
    g.drawEllipse(n.x - 10.0f, n.y - 10.0f, 20.0f, 20.0f, 1.6f);
    look::panel(g, pillRect, 8.0f);
    g.setColour(col.withAlpha(0.9f));
    g.fillRoundedRectangle(px + 16.0f, py + ph - 1.5f, pw - 32.0f, 1.5f, 0.75f);

    const int kind = int(v("type"));
    const bool hasGain = kind <= 2 || kind == 7, hasSlope = kind != 7;
    const float f = v("freq"), gain = v("gain");
    miniBypRect   = { px + 5.0f,   py + 6.0f,  24.0f, 22.0f };
    pillTypeRect  = { px + 5.0f,   py + 32.0f, 24.0f, 22.0f };
    miniSoloRect  = { px + 106.0f, py + 6.0f,  24.0f, 22.0f };
    miniDelRect   = { px + 130.0f, py + 6.0f,  24.0f, 22.0f };
    pillSlopeRect = hasSlope ? juce::Rectangle<float>(px + 104.0f, py + 32.0f, 50.0f, 22.0f) : juce::Rectangle<float>();

    const int rows = hasGain ? 3 : 2;
    const float lineH = 16.0f, y0 = py + (ph - lineH * float(rows)) * 0.5f;
    for (int i = 0; i < rows; ++i)
        pillValueRect[size_t(i == 0 ? 0 : (hasGain ? i : 2))] = { px + 31.0f, y0 + lineH * float(i), 74.0f, lineH };
    for (const auto& r : { miniBypRect, pillTypeRect, miniSoloRect, miniDelRect, pillSlopeRect, pillValueRect[0], pillValueRect[1], pillValueRect[2] })
        if (r.contains(mouse))
        {
            g.setColour(juce::Colours::white.withAlpha(0.10f));
            g.fillRoundedRectangle(r, 5.0f);
        }

    juce::StringArray lines { (f < 1000.0f ? juce::String(f, 1) : juce::String(juce::roundToInt(f))) + " Hz" };
    if (hasGain) lines.add((gain > 0.0f ? "+" : "") + juce::String(gain, 2) + " dB");
    lines.add("Q: " + juce::String(v("q"), 2));
    for (int i = 0; i < lines.size(); ++i)
    {
        if (pillEdit.isVisible() && pillEditing == (i == 0 ? 0 : (hasGain ? i : 2))) continue; // ahi esta el cuadro de texto
        g.setColour(juce::Colours::white.withAlpha(i == 0 ? 0.95f : 0.78f));
        g.setFont(look::font(11.0f));
        g.drawText(lines[i], int(px) + 30, int(y0 + lineH * float(i)), 72, int(lineH), juce::Justification::centredRight);
    }

    const bool solo = audioProcessor.soloBand.load() == pillBand, byp = v("bypassed") > 0.5f;
    const auto ink = juce::Colours::white.withAlpha(0.8f);
    icons::power(g, miniBypRect.withSizeKeepingCentre(11.0f, 11.0f), byp ? look::faint : look::gold);
    icons::shape(g, kind, pillTypeRect.withSizeKeepingCentre(16.0f, 8.0f), ink);
    icons::phones(g, miniSoloRect.withSizeKeepingCentre(14.0f, 12.0f), solo ? juce::Colour(0xff38bdf8) : ink);
    icons::cross(g, miniDelRect.withSizeKeepingCentre(8.0f, 8.0f), miniDelRect.contains(mouse) ? look::red : ink);
    if (hasSlope)
    {
        g.setColour(ink);
        g.setFont(look::font(10.0f));
        g.drawText((v("slope") < 0.5f && !hasSixDb(kind) ? juce::String("12 dB/oct") : choice("slope")).upToFirstOccurrenceOf("/", false, false), pillSlopeRect.withTrimmedRight(15.0f).toNearestInt(), juce::Justification::centredRight);
        icons::arrow(g, { pillSlopeRect.getRight() - 7.0f, pillSlopeRect.getCentreY() + 0.5f }, 0, ink);
    }
    if (shown < 1.0f) g.endTransparencyLayer();
}

bool LoboEQ4AudioProcessorEditor::valueShown(juce::Slider& s) const
{
    if (s.isMouseOverOrDragging(true)) return true;
    for (auto* c : s.getChildren())
        if (auto* l = dynamic_cast<juce::Label*>(c); l != nullptr && l->isBeingEdited()) return true;
    return false;
}

// Volumen de salida con la rueda: de 0.01 en 0.01, y mas rapido al girar seguido
void LoboEQ4AudioProcessorEditor::nudgeOutput(float notches, bool fine)
{
    auto* p = audioProcessor.apvts.getParameter("output_gain");
    if (p == nullptr) return;
    const double now = double(audioProcessor.apvts.getRawParameterValue("output_gain")->load());
    if (wheelBand != -2 || std::abs(outRunning - now) > 0.011) outRunning = now;
    outRunning = juce::jlimit(-96.0, 24.0, outRunning + double(notches) * juce::jmin(0.5, 0.01 * wheelPace.next(fine)));
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (wheelBand != -2 || nowMs - wheelMs > 700.0) newStep("Output"); // un giro seguido de la rueda es un solo paso
    wheelBand = -2;
    wheelMs = nowMs;
    touch(p, p->convertTo0to1(float(outRunning)));
}

void LoboEQ4AudioProcessorEditor::showOutputKnob(bool show)
{
    outKnob.setVisible(show);
    if (show) outKnob.toFront(false);
    if (showBandPanel) resized(); // el panel de banda le deja sitio
    repaint();
}

void LoboEQ4AudioProcessorEditor::showPillMenu(const char* suffix, juce::Rectangle<float> at)
{
    const auto id = "band" + juce::String(selectedBand) + "_" + suffix;
    auto* param = dynamic_cast<juce::AudioParameterChoice*>(audioProcessor.apvts.getParameter(id));
    if (param == nullptr) return;
    juce::PopupMenu menu;
    menu.setLookAndFeel(&lnf);
    const int type = int(audioProcessor.apvts.getRawParameterValue("band" + juce::String(selectedBand) + "_type")->load());
    const bool noSix = juce::String(suffix) == "slope" && !hasSixDb(type);
    for (int i = 0; i < param->choices.size(); ++i)
        menu.addItem(i + 1, param->choices[i], !(noSix && i == 0), i == param->getIndex());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(at.toNearestInt())),
                       [param, safe = juce::Component::SafePointer<LoboEQ4AudioProcessorEditor>(this)](int r) mutable
    {
        if (r <= 0 || safe == nullptr) return;
        safe->newStep("Band Shape");
        touch(param, param->convertTo0to1(float(r - 1)));
    });
}

void LoboEQ4AudioProcessorEditor::drawMeters(juce::Graphics& g, juce::Rectangle<float> area)
{
    const float top = 70.0f, bottom = float(getHeight() - 38);
    const float floorDb = analyzerFloor();
    auto dbY = [&](float db) { return scaleY(juce::jlimit(floorDb, 0.0f, db), floorDb); };

    g.setFont(look::font(9.5f));
    g.setColour(look::faint);
    for (int t = 0; t > int(floorDb); t -= 10)
        g.drawText(juce::String(t), juce::Rectangle<float>(area.getX() - 28.0f, dbY(float(t)) - 6.0f, 24.0f, 12.0f), juce::Justification::centredRight, false);

    auto drawBar = [&](float level, float& hold, int& timer, float x)
    {
        if (level >= hold) { hold = level; timer = 90; }
        else if (timer > 0) --timer;
        else hold *= 0.97f;

        const float w = 6.0f;
        g.setColour(juce::Colours::black.withAlpha(0.38f));
        g.fillRect(x, top, w, bottom - top);
        juce::ColourGradient grad(juce::Colour(0xffffcf57), x, top, juce::Colour(0xff2c6e35), x, bottom, false);
        grad.addColour(0.22, juce::Colour(0xffd6c64a));
        grad.addColour(0.55, juce::Colour(0xff7fa83c));
        const float y = dbY(juce::Decibels::gainToDecibels(level, floorDb));
        if (y < bottom - 0.5f)
        {
            g.setGradientFill(grad);
            g.fillRect(x, y, w, bottom - y);
        }
        if (level > 1.0f) // por encima de 0 dB
        {
            g.setColour(look::red);
            g.fillRect(x, top, w, 3.0f);
        }
        if (hold > 0.001f)
        {
            g.setColour(hold > 1.0f ? look::red : juce::Colour(0xffffdf8c));
            g.fillRect(x, dbY(juce::Decibels::gainToDecibels(hold, floorDb)), w, 1.5f);
        }
    };
    drawBar(meterL, holdL, holdTimerL, area.getX() + 2.0f);
    drawBar(meterR, holdR, holdTimerR, area.getX() + 11.0f);

    const float maxDb = juce::Decibels::gainToDecibels(peakMax, -96.0f);
    g.setColour(maxDb > 0.0f ? look::red : look::soft);
    g.setFont(look::font(9.5f, look::medium));
    g.drawText(maxDb <= -90.0f ? juce::String("-inf") : (maxDb > 0.0f ? "+" : "") + juce::String(maxDb, 1),
               juce::Rectangle<float>(area.getX() - 10.0f, top - 15.0f, area.getWidth() + 18.0f, 12.0f), juce::Justification::centred, false);
}

void LoboEQ4AudioProcessorEditor::drawBackdrop(juce::Graphics& g)
{
    const float w = float(getWidth()), h = float(getHeight());
    juce::ColourGradient bg(juce::Colour(0xff1b191f), 0, 44.0f, juce::Colour(0xff121116), 0, h, false);
    bg.addColour(0.45, juce::Colour(0xff1d1a24));
    g.setGradientFill(bg);
    g.fillAll();

    g.setGradientFill(juce::ColourGradient(look::barTop, 0, 0, look::barLow, 0, 44.0f, false));
    g.fillRect(0.0f, 0.0f, w, 44.0f);
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRect(0.0f, 43.0f, w, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.035f));
    g.fillRect(0.0f, 44.0f, w, 1.0f);

    g.setColour(juce::Colours::white.withAlpha(0.92f));
    g.strokePath(icons::wolf(), juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    auto title = look::font(15.0f, look::semibold).withExtraKerningFactor(0.06f);
    g.setFont(title);
    g.drawText("LOBO", juce::Rectangle<float>(45.0f, 10.0f, 60.0f, 24.0f), juce::Justification::centredLeft, false);
    g.setColour(look::gold);
    g.setFont(look::font(15.0f));
    g.drawText("EQ+", juce::Rectangle<float>(97.0f, 10.0f, 40.0f, 24.0f), juce::Justification::centredLeft, false);

    drawGrid(g, { 8.0f, 54.0f, w - 48.0f, h - 88.0f });
}

void LoboEQ4AudioProcessorEditor::paint(juce::Graphics& g)
{
    const double paintStart = juce::Time::getMillisecondCounterHiRes();
    {
        // fondo, titulo y rejilla no cambian: se guardan en una imagen
        const float scale = juce::jlimit(0.5f, 4.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
        const std::array<float, 4> key { float(getWidth()), float(getHeight()), scale, viewRangeDb };
        if (key != backdropKey || !backdrop.isValid())
        {
            backdropKey = key;
            backdrop = juce::Image(juce::Image::RGB, juce::jmax(1, juce::roundToInt(float(getWidth()) * scale)),
                                   juce::jmax(1, juce::roundToInt(float(getHeight()) * scale)), true);
            juce::Graphics bg(backdrop);
            bg.addTransform(juce::AffineTransform::scale(float(backdrop.getWidth()) / float(getWidth()), float(backdrop.getHeight()) / float(getHeight())));
            drawBackdrop(bg);
        }
        g.fillAll(juce::Colour(0xff151217));
        g.drawImageTransformed(backdrop, juce::AffineTransform::scale(float(getWidth()) / float(backdrop.getWidth()),
                                                                      float(getHeight()) / float(backdrop.getHeight())));
    }

    if (hintText.isNotEmpty())
    {
        g.setColour(look::soft);
        g.setFont(look::font(10.5f));
        g.drawFittedText(hintText, helpButton.getRight() + 14, 5, getWidth() - helpButton.getRight() - 28, 34,
                         juce::Justification::centredRight, 3, 0.9f);
    }

    juce::Rectangle<float> graphArea(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    drawSpectrum(g, graphArea);
    if (const int solo = audioProcessor.soloBand.load(); solo >= 0 && audioProcessor.apvts.getRawParameterValue("band" + juce::String(solo) + "_created")->load() > 0.5f)
        drawSoloZone(g, graphArea, solo); // debajo de las curvas: apaga lo que no se oye
    drawEQCurves(g, graphArea);

    if (isMarqueeSelecting)
    {
        g.setColour(juce::Colour(0x3338bdf8));
        g.fillRect(marqueeRect);
        g.setColour(juce::Colour(0xaa38bdf8));
        g.drawRect(marqueeRect, 1.0f);
    }

    if (isSketching && sketchPoints.size() > 1)
    {
        juce::Path sk;
        sk.startNewSubPath(sketchPoints[0]);
        for (size_t i = 1; i < sketchPoints.size(); ++i) sk.lineTo(sketchPoints[i]);
        g.setColour(juce::Colour(0xfff59e0b));
        g.strokePath(sk, juce::PathStrokeType(2.2f));
    }

    drawMeters(g, { float(getWidth() - 32), 54.0f, 18.0f, float(getHeight() - 94) });

    // barra inferior: tapa lo que baje de las curvas; etiqueta tenue, valor claro
    const float footY = float(getHeight() - 34);
    g.setColour(look::barLow);
    g.fillRect(0.0f, footY, float(getWidth()), 34.0f);
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRect(0.0f, footY - 1.0f, float(getWidth()), 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.05f));
    g.fillRect(0.0f, footY, float(getWidth()), 1.0f);

    g.setColour(look::faint.withAlpha(0.85f));
    g.setFont(look::font(10.5f).withExtraKerningFactor(0.04f));
    if (getWidth() > 900)
        g.drawText("Ander El Lobo", juce::Rectangle<float>(0.0f, footY + 6.0f, float(getWidth()), 22.0f), juce::Justification::centred, false);

    juce::StringArray shown;
    if (specPre)  shown.add("Pre");
    if (specPost) shown.add("Post");
    if (specSC)   shown.add("SC");
    if (showAnalyzerPopup)
    {
        g.setColour(juce::Colours::white.withAlpha(0.065f));
        g.fillRoundedRectangle(analyzerBtnRect, 5.0f);
    }
    g.setFont(look::font(11.5f));
    g.setColour(look::faint.brighter(0.25f));
    g.drawText("Analyzer:", analyzerBtnRect.withTrimmedLeft(8.0f), juce::Justification::centredLeft, false);
    g.setColour(frozen ? look::blue : look::text.withAlpha(0.80f));
    g.drawText(shown.isEmpty() ? juce::String("Off") : shown.joinIntoString("+"), analyzerBtnRect.withTrimmedRight(8.0f), juce::Justification::centredRight, false);

    const bool byp = audioProcessor.apvts.getRawParameterValue("global_bypass")->load() > 0.5f;
    icons::power(g, powerBtnRect.withSizeKeepingCentre(12.0f, 12.0f), byp ? look::faint : look::gold);

    const float outDb = audioProcessor.apvts.getRawParameterValue("output_gain")->load();
    if (outKnob.isVisible())
    {
        g.setColour(juce::Colours::white.withAlpha(0.065f));
        g.fillRoundedRectangle(outGainRect, 5.0f);
    }
    g.setColour(look::text.withAlpha(0.88f));
    g.setFont(look::font(11.5f));
    g.drawText((outDb <= -95.0f ? juce::String("-inf") : (outDb > 0.0f ? "+" : "") + juce::String(outDb, 2)) + " dB", outGainRect, juce::Justification::centred, false);

    if (showBandPanel)
    {
        const float pw = showDynSection ? 700.0f : 460.0f;
        const float px = float(lastPanelOrigin.x), py = float(lastPanelOrigin.y);
        bandPanelPillRect = { px, py, pw, float(panelHeight()) };
        const auto col = bandColours[size_t(selectedBand)];
        const auto& R = bandPanelPillRect;
        look::panel(g, R, 13.0f);
        {
            // resplandor del color de la banda desde arriba, centrado en la ganancia
            juce::Graphics::ScopedSaveState save(g);
            juce::Path clip;
            clip.addRoundedRectangle(R, 13.0f);
            g.reduceClipRegion(clip);
            const float gx = px + 250.0f;
            g.setGradientFill(juce::ColourGradient(col.withAlpha(0.17f), gx, py - 6.0f, col.withAlpha(0.0f), gx + 210.0f, py - 6.0f, true));
            g.fillRect(px, py, pw, 118.0f);
            juce::ColourGradient edge(col.withAlpha(0.0f), px + 60.0f, 0, col.withAlpha(0.0f), px + 440.0f, 0, false);
            edge.addColour(0.5, col.withAlpha(0.80f));
            g.setGradientFill(edge);
            g.fillRect(px + 60.0f, py, 380.0f, 1.2f);
        }

        g.setColour(juce::Colours::white.withAlpha(0.92f));
        g.setFont(look::font(10.5f, look::medium));
        g.drawText(juce::String(selectedBand + 1), int(px + pw) - 78, int(py) + 7, 22, 20, juce::Justification::centred);

        // nombre bajo la perilla; al pasar el mouse lo reemplaza el valor
        auto name = [&](juce::Slider& sl, const char* t)
        {
            if (valueShown(sl)) return;
            const auto b = sl.getBounds();
            g.setColour(juce::Colours::white.withAlpha(0.80f));
            g.setFont(look::font(9.0f, look::medium));
            g.drawText(t, b.getX(), b.getBottom() - 16, b.getWidth(), 14, juce::Justification::centred);
        };
        name(freqSlider, "FREQ");
        name(gainSlider, "GAIN");
        name(qSlider, "Q");

        g.setColour(look::soft);
        g.setFont(look::font(8.5f));
        auto label = [&](const char* t, int x, int w) { g.drawText(t, int(px) + x, int(py) + 103, w, 12, juce::Justification::centred); };
        if (showDynSection)
        {
            label("DYN", 372, 62);
            label("ATK", 434, 56);
            label("REL", 490, 56);
            label("DENSITY", 546, 58);

            g.setColour(juce::Colours::white.withAlpha(0.07f));
            g.fillRect(px + 12.0f, py + 119.0f, pw - 24.0f, 1.0f);
            g.setColour(look::soft);
            g.setFont(look::font(8.5f));
            g.drawText("THRESHOLD", int(px) + 12, int(py) + 124, 62, 20, juce::Justification::centredLeft);
            g.drawText("SC FILTER", int(px) + 344, int(py) + 124, 54, 20, juce::Justification::centredLeft);
            auto hz = [](double f) { return f < 1000.0 ? juce::String(juce::roundToInt(f)) : juce::String(f / 1000.0, 1) + "k"; };
            const bool sc = scBandButton.getToggleState(), open = scSlider.getMinValue() <= 10.5 && scSlider.getMaxValue() >= 29500.0;
            g.setColour(juce::Colours::white.withAlpha(sc ? 0.85f : 0.35f));
            g.setFont(look::font(9.0f));
            g.drawText(!sc ? juce::String("activa SC") : open ? juce::String("todo") : hz(scSlider.getMinValue()) + " - " + hz(scSlider.getMaxValue()) + " Hz",
                       int(px) + 588, int(py) + 124, 100, 20, juce::Justification::centredRight);
        }
    }
    else
    {
        bandPanelPillRect = {};
    }

    if (outKnob.isVisible())
    {
        const auto pop = outPopup();
        look::panel(g, pop, 9.0f);
        g.setColour(look::soft);
        g.setFont(look::font(9.0f, look::medium));
        g.drawText("OUTPUT", pop.withHeight(20.0f).toNearestInt(), juce::Justification::centred);
    }

    if (showAnalyzerPopup)
    {
        const auto pop = analyzerPopup();
        look::panel(g, pop, 10.0f);
        g.setColour(juce::Colours::white.withAlpha(0.06f));
        g.fillRect(pop.getX() + 12.0f, pop.getY() + 45.0f, pop.getWidth() - 24.0f, 1.0f);
        g.fillRect(pop.getX() + 12.0f, pop.getY() + 161.0f, pop.getWidth() - 24.0f, 1.0f);
        g.setColour(look::soft);
        g.setFont(look::font(11.0f));
        int row = 0;
        for (const char* name : { "Range", "Resolution", "Speed", "Tilt" })
            g.drawText(name, juce::Rectangle<float>(pop.getX() + 16.0f, pop.getY() + 52.0f + 26.0f * float(row++), 90.0f, 24.0f), juce::Justification::centredLeft, false);
    }
    paintMs += 0.3 * (juce::Time::getMillisecondCounterHiRes() - paintStart - paintMs);
}

void LoboEQ4AudioProcessorEditor::resized()
{
    const int W = getWidth(), foot = getHeight() - 28;
    undoButton.setBounds(148, 10, 26, 24);
    redoButton.setBounds(176, 10, 26, 24);
    abButton.setBounds(208, 10, 38, 24);
    copyButton.setBounds(248, 10, 42, 24);
    const int half = juce::jlimit(90, 140, W / 2 - 296); // el preset va al centro
    prevPresetBtn.setBounds(W / 2 - half, 10, 24, 24);
    presetBox.setBounds(W / 2 - half + 26, 10, half * 2 - 52, 24);
    nextPresetBtn.setBounds(W / 2 + half - 24, 10, 24, 24);
    sketchButton.setBounds(W / 2 + half + 10, 10, 68, 24);
    helpButton.setBounds(W / 2 + half + 80, 10, 40, 24);
    helpBtnRect = helpButton.getBounds().toFloat();

    phaseBox.setBounds(10, foot, 112, 22);
    gainScaleSlider.setBounds(130, foot, 82, 22);
    scaleButton.setBounds(220, foot, 44, 22);
    fullButton.setBounds(266, foot, 26, 22);
    analyzerBtnRect = { float(W - 318), float(foot), 126.0f, 22.0f };
    powerBtnRect    = { float(W - 186), float(foot), 22.0f, 22.0f };
    autoGainBtn.setBounds(W - 158, foot, 54, 22);
    outGainRect     = { float(W - 98), float(foot), 78.0f, 22.0f };

    about.setBounds(getLocalBounds());
    const int pw = showDynSection ? 700 : 460;
    const auto o = panelOrigin();
    lastPanelOrigin = o;
    auto place = [o](juce::Component& c, int x, int y, int w, int ht) { c.setBounds(o.x + x, o.y + y, w, ht); };

    place(bypassButton, 8, 7, 22, 20);
    place(soloBandBtn, 32, 7, 24, 20);
    place(prevBandBtn, pw - 98, 7, 20, 20);
    place(nextBandBtn, pw - 56, 7, 20, 20);
    place(deleteBandBtn, pw - 30, 7, 22, 20);
    place(typeBox, 10, 40, 108, 28);
    place(slopeBox, 18, 74, 92, 20);
    place(freqSlider, 126, 30, 76, 82);
    place(gainSlider, 202, 8, 96, 104);
    place(qSlider, 298, 30, 72, 82);
    if (showDynSection)
    {
        place(dynSlider, 372, 32, 62, 70);
        place(atkSlider, 434, 32, 56, 70);
        place(relSlider, 490, 32, 56, 70);
        place(densitySlider, 546, 32, 58, 70);
        place(placementBox, 610, 34, 80, 22);
        place(specBandBtn, 610, 60, 80, 17);
        place(scBandButton, 608, 80, 44, 17);
        place(duckBtn, 652, 80, 38, 17);
        place(dynToggleBtn, 610, 100, 38, 16);
        place(splitBandBtn, 652, 100, 38, 16);
        place(thrSlider, 72, 124, 206, 20);
        place(autoThrButton, 280, 124, 58, 20);
        place(scSlider, 396, 124, 190, 20);
        densitySlider.setEnabled(specBandBtn.getToggleState() && specBandBtn.isEnabled());
    }
    else
    {
        place(placementBox, 372, 40, 80, 28);
        place(dynToggleBtn, 374, 76, 36, 20);
        place(splitBandBtn, 414, 76, 36, 20);
    }
    outKnob.setBounds(getWidth() - 88, getHeight() - 134, 76, 84);
    if (sizeReady)
    {
        audioProcessor.apvts.state.setProperty("uiW", getWidth(), nullptr);
        audioProcessor.apvts.state.setProperty("uiH", getHeight(), nullptr);
    }

    const int popX = int(analyzerPopup().getX()), popY = int(analyzerPopup().getY());
    specPreBtn.setBounds(popX + 12, popY + 12, 66, 24);
    specPostBtn.setBounds(popX + 83, popY + 12, 66, 24);
    specSCBtn.setBounds(popX + 154, popY + 12, 66, 24);
    specRangeBox.setBounds(popX + 112, popY + 52, 108, 24);
    specResBox.setBounds(popX + 112, popY + 78, 108, 24);
    specSpeedBox.setBounds(popX + 112, popY + 104, 108, 24);
    specTiltBox.setBounds(popX + 112, popY + 130, 108, 24);
    specColBtn.setBounds(popX + 12, popY + 172, 108, 24);
    freezeBtn.setBounds(popX + 125, popY + 172, 95, 24);
}

void LoboEQ4AudioProcessorEditor::showAnalyzerPanel(bool show)
{
    showAnalyzerPopup = show;
    for (juce::Component* c : std::initializer_list<juce::Component*> { &specResBox, &specSpeedBox, &specRangeBox, &specTiltBox, &specPreBtn, &specPostBtn, &specSCBtn, &specColBtn, &freezeBtn })
        c->setVisible(show);
    repaint();
}

void LoboEQ4AudioProcessorEditor::mouseDown(const juce::MouseEvent& e)
{
    if (outKnob.isVisible() && !outGainRect.contains(e.position))
    {
        if (outPopup().contains(e.position)) return;
        showOutputKnob(false); // clic fuera: se cierra
    }
    if (pillBand >= 0 && pillRect.contains(e.position))
    {
        if (pillBand != selectedBand || !showBandPanel)
            selectBand(pillBand);
        if (const int which = pillValueAt(e.position); which >= 0) // arrastrar cambia el valor; un clic lo deja escribir
        {
            pillDrag = which;
            pillMoved = false;
            pillPace.start(e.position);
            pillRunning = double(audioProcessor.apvts.getRawParameterValue("band" + juce::String(selectedBand) + "_" + pillKeys[which])->load());
            return;
        }
        if (pillTypeRect.contains(e.position))  { showPillMenu("type", pillTypeRect);   return; }
        if (pillSlopeRect.contains(e.position)) { showPillMenu("slope", pillSlopeRect); return; }
        if (miniSoloRect.contains(e.position))
        {
            // clic: enciende o apaga el Solo. Arrastrar: mueve la banda escuchandola y al soltar vuelve a como estaba
            const int b = pillBand;
            soloBefore = audioProcessor.soloBand.load();
            soloGrab = true;
            soloMoved = false;
            soloStart = e.position;
            newStep("Move Band");
            beginDrag(b, e.position);
            audioProcessor.soloBand.store(b);
            refreshSoloButton();
        }
        else if (miniBypRect.contains(e.position))
        {
            newStep("Bypass Band");
            if (auto* p = audioProcessor.apvts.getParameter("band" + juce::String(pillBand) + "_bypassed"))
                touch(p, p->getValue() > 0.5f ? 0.0f : 1.0f);
        }
        else if (miniDelRect.contains(e.position))
        {
            deleteBandBtn.onClick();
            hoverBand = -1;
        }
        repaint();
        return;
    }

    if (e.position.x > float(getWidth() - 40) && e.position.y > 38.0f && e.position.y < float(getHeight() - 34))
    {
        peakMax = 0.0f; // clic en el medidor reinicia el pico maximo
        repaint();
        return;
    }

    if (powerBtnRect.contains(e.position))
    {
        newStep("Bypass");
        if (auto* p = audioProcessor.apvts.getParameter("global_bypass"))
            touch(p, p->getValue() > 0.5f ? 0.0f : 1.0f);
        repaint();
        return;
    }

    if (rangeBadgeRect.contains(e.position))
    {
        viewRangeDb = (viewRangeDb <= 6.5f) ? 12.0f : (viewRangeDb <= 13.0f ? 30.0f : 6.0f);
        saveView();
        repaint();
        return;
    }

    if (outGainRect.contains(e.position))
    {
        draggingOutGain = true;
        newStep("Output");
        holdParam("output_gain");
        outDrag.start(e.position);
        outRunning = double(audioProcessor.apvts.getRawParameterValue("output_gain")->load());
        return;
    }

    if (analyzerBtnRect.contains(e.position))
    {
        showAnalyzerPanel(!showAnalyzerPopup);
        return;
    }

    if (showAnalyzerPopup)
    {
        if (!analyzerPopup().contains(e.position)) showAnalyzerPanel(false);
        return;
    }

    if (showBandPanel && bandPanelPillRect.contains(e.position))
        return;

    juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    if (!area.contains(e.position)) return;

    draggingBand = -1;
    if (const int b = nodeAt(e.position); b >= 0)
    {
        const auto prefix = "band" + juce::String(b) + "_";
        const int type = static_cast<int>(audioProcessor.apvts.getRawParameterValue(prefix + "type")->load());
        grabActive = false;
        if (e.mods.isAltDown() || e.mods.isCtrlDown())
        {
            selectBand(b);
            if (e.mods.isAltDown()) // Alt + clic: bypass de la banda
            {
                newStep("Bypass Band");
                if (auto* p = audioProcessor.apvts.getParameter(prefix + "bypassed"))
                    touch(p, p->getValue() > 0.5f ? 0.0f : 1.0f);
            }
            else if (type != 7) // Ctrl + clic: siguiente pendiente (Tilt no la usa)
            {
                newStep("Change Slope");
                if (auto* p = dynamic_cast<juce::AudioParameterChoice*>(audioProcessor.apvts.getParameter(prefix + "slope")))
                    touch(p, p->convertTo0to1(float(p->getIndex() + 1 < p->choices.size() ? p->getIndex() + 1 : (hasSixDb(type) ? 0 : 1))));
            }
            repaint();
            return;
        }
        newStep("Move Band");
        beginDrag(b, e.position);
        wakePill(b);
        selectBand(b);
        setBandPanelVisible(true);
        resized();
        return;
    }

    if (grabActive)
    {
        float gx = freqToX(grabFreq, area);
        const float flDb = analyzerFloor();
        float normY = juce::jlimit(0.0f, 1.0f, juce::jmap(grabDb, flDb, 0.0f, 0.0f, 1.0f));
        float gy = juce::jmap(normY, 0.0f, 1.0f, float(getHeight() - 38), 70.0f);
        if (e.position.getDistanceFrom({ gx, gy }) < 22.0f)
        {
            newStep("Spectrum Grab");
            for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
            {
                auto prefix = "band" + juce::String(b) + "_";
                if (audioProcessor.apvts.getRawParameterValue(prefix + "created")->load() < 0.5f)
                {
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "freq"))      touch(p, p->convertTo0to1(juce::jlimit(10.0f, 30000.0f, grabFreq)));
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "gain"))      touch(p, p->convertTo0to1(0.0f));
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "q"))         touch(p, p->convertTo0to1(4.0f));
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "type"))      touch(p, 0.0f);
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "slope"))     touch(p, p->convertTo0to1(1.0f));
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "placement")) touch(p, 0.0f);
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "dyn"))       touch(p, p->convertTo0to1(0.0f));
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "bypassed"))  touch(p, 0.0f);
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "sc"))        touch(p, 0.0f);
                    if (auto* p = audioProcessor.apvts.getParameter(prefix + "created"))   touch(p, 1.0f);
                    beginDrag(b, e.position); // empieza en 0 dB y se mueve lo que se mueva el mouse
                    grabActive = false;
                    selectBand(b);
                    setBandPanelVisible(true);
                    resized();
                    return;
                }
            }
        }
        grabActive = false;
    }

    if (sketchMode)
    {
        isSketching = true;
        sketchPoints.clear();
        sketchPoints.push_back(e.position);
        repaint();
        return;
    }

    setBandPanelVisible(false);
    isMarqueeSelecting = true;
    marqueeStart = e.position;
    marqueeRect = { e.position.x, e.position.y, 0.0f, 0.0f };
    multiSelectedBands.clear();
    repaint();
}

void LoboEQ4AudioProcessorEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (pillDrag >= 0)
    {
        if (!pillMoved && std::abs(e.getDistanceFromDragStartY()) < 2) return;
        if (!pillMoved)
        {
            pillMoved = true;
            newStep("Edit Value");
            holdParam("band" + juce::String(selectedBand) + "_" + pillKeys[pillDrag]);
        }
        nudgePill(pillDrag, pillPace.move(e.position, false, e.mods.isShiftDown()));
        repaint();
        return;
    }

    if (draggingOutGain)
    {
        outRunning = juce::jlimit(-96.0, 24.0, outRunning + 0.01 * outDrag.move(e.position, false, e.mods.isShiftDown() || e.mods.isCtrlDown()));
        if (auto* p = audioProcessor.apvts.getParameter("output_gain"))
            p->setValueNotifyingHost(p->convertTo0to1(float(outRunning)));
        repaint();
        return;
    }

    if (isSketching)
    {
        juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
        if (area.contains(e.position) && (sketchPoints.empty() || e.position.getDistanceFrom(sketchPoints.back()) > 8.0f))
            sketchPoints.push_back(e.position);
        repaint();
        return;
    }

    if (isMarqueeSelecting)
    {
        marqueeRect = juce::Rectangle<float>(marqueeStart, e.position);
        multiSelectedBands.clear();
        juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
        for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
        {
            auto prefix = "band" + juce::String(b) + "_";
            if (audioProcessor.apvts.getRawParameterValue(prefix + "created")->load() > 0.5f)
            {
                float f = audioProcessor.apvts.getRawParameterValue(prefix + "freq")->load();
                float g = audioProcessor.bandGain(b);
                int t = static_cast<int>(audioProcessor.apvts.getRawParameterValue(prefix + "type")->load());
                bool isZeroNode = (t == 3 || t == 4 || t == 5 || t == 6 || t == 8);
                float bx = freqToX(f, area);
                float by = isZeroNode ? dbToY(0.0f, area) : dbToY(g, area);
                if (marqueeRect.contains(bx, by))
                    multiSelectedBands.push_back(b);
            }
        }
        repaint();
        return;
    }

    if (draggingBand < 0) return;
    // un mouse rapido manda cientos de posiciones por segundo: se aplica la ultima, sin saturar al DAW
    if (soloGrab && !soloMoved)
    {
        if (e.position.getDistanceFrom(soloStart) < 3.0f) return; // un clic con pulso no mueve nada
        soloMoved = true;
    }
    dragMouse += (e.position - dragLast) * (e.mods.isShiftDown() ? 0.1f : 1.0f); // con Shift, diez veces mas fino
    dragLast = e.position;
    dragPos = dragMouse + dragOffset;
    dragPending = true;
    if (juce::Time::getMillisecondCounterHiRes() - lastDragMs >= juce::jmax(7.0, paintMs * 1.5))
        moveDraggedBand(dragPos);
}

// Empieza a mover una banda (o todas las seleccionadas) desde donde estan, se agarre el nodo por donde se agarre
void LoboEQ4AudioProcessorEditor::beginDrag(int band, juce::Point<float> mouse)
{
    draggingBand = band;
    dragPending = false;
    dragMouse = dragLast = mouse;
    dragStarts.clear();
    auto v = [this](int b, const char* key) { return audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + key)->load(); };
    const bool group = multiSelectedBands.size() > 1 && std::find(multiSelectedBands.begin(), multiSelectedBands.end(), band) != multiSelectedBands.end();
    for (int b : group ? multiSelectedBands : std::vector<int> { band })
    {
        holdBand(b);
        dragStarts.push_back({ b, v(b, "_freq"), v(b, "_gain") });
    }
    const juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    const float shown = onZeroLine(int(v(band, "_type"))) ? 0.0f : audioProcessor.bandGain(band);
    dragOffset = juce::Point<float>(freqToX(v(band, "_freq"), area),
                                    juce::jmap(shown, -1.3f * viewRangeDb, viewRangeDb, area.getBottom() - 28.0f, area.getY() + 24.0f)) - mouse;
}

// Todo se calcula desde el inicio del arrastre: las bandas de un grupo conservan la distancia entre ellas
void LoboEQ4AudioProcessorEditor::moveDraggedBand(juce::Point<float> position)
{
    dragPending = false;
    lastDragMs = juce::Time::getMillisecondCounterHiRes();
    const auto lead = std::find_if(dragStarts.begin(), dragStarts.end(), [this](const DragStart& s) { return s.band == draggingBand; });
    if (draggingBand < 0 || lead == dragStarts.end()) return;
    const juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    auto typeOf = [this](int b) { return int(audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_type")->load()); };
    const float ratio = juce::jlimit(10.0f, 30000.0f, xToFreq(position.x, area)) / juce::jmax(1.0f, lead->freq);

    const float scale = audioProcessor.apvts.getRawParameterValue("gain_scale")->load() * 0.01f; // el nodo se dibuja con Gain Scale
    const float mouseDb = juce::jmap(position.y, area.getBottom() - 28.0f, area.getY() + 24.0f, -1.3f * viewRangeDb, viewRangeDb);
    float change = 0.0f;
    if (onZeroLine(typeOf(draggingBand)))
        change = scale < 0.05f ? 0.0f : mouseDb / scale;
    else
    {
        const float shown = juce::jlimit(-30.0f, 30.0f, lead->gain * scale);
        const float limit = juce::jmax(viewRangeDb, std::abs(shown)); // una banda fuera del rango visible no se recorta al tocarla
        const float want = juce::jlimit(-limit, limit, mouseDb);
        if (std::abs(want - shown) > 0.002f) change = unscaled(want, lead->gain) - lead->gain;
    }

    for (const auto& s : dragStarts)
    {
        const auto pfx = "band" + juce::String(s.band) + "_";
        if (auto* p = audioProcessor.apvts.getParameter(pfx + "freq")) p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(10.0f, 30000.0f, s.freq * ratio)));
        if (onZeroLine(typeOf(s.band))) continue;
        if (auto* p = audioProcessor.apvts.getParameter(pfx + "gain")) p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(-30.0f, 30.0f, s.gain + change)));
    }
    wakePill(draggingBand);
    if (panelOrigin() != lastPanelOrigin) resized();
    repaint(0, 44, getWidth(), getHeight() - 78); // el nodo sigue al mouse sin esperar al siguiente cuadro
}

void LoboEQ4AudioProcessorEditor::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (outGainRect.contains(e.position))
    {
        newStep("Output");
        if (auto* p = audioProcessor.apvts.getParameter("output_gain"))
            touch(p, p->convertTo0to1(0.0f));
        repaint();
        return;
    }

    juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
    if (!area.contains(e.position) || e.mods.isAltDown() || e.mods.isCtrlDown()) return;
    if ((pillBand >= 0 && pillRect.contains(e.position)) || (showBandPanel && bandPanelPillRect.contains(e.position))) return;
    if ((showAnalyzerPopup && analyzerPopup().contains(e.position)) || (outKnob.isVisible() && outPopup().contains(e.position))) return;
    if (nodeAt(e.position) >= 0) return; // clics rapidos sobre un nodo no crean otra banda

    newStep("Create Band");
    for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
    {
        auto prefix = "band" + juce::String(b) + "_";
        if (audioProcessor.apvts.getRawParameterValue(prefix + "created")->load() < 0.5f)
        {
            float freq = xToFreq(e.position.x, area);
            float gain = unscaled(yToDb(e.position.y, area), 0.0f);
            int type = (freq < 45.0f) ? 3 : (freq > 16000.0f ? 4 : 0);

            if (auto* p = audioProcessor.apvts.getParameter(prefix + "freq"))      touch(p, p->convertTo0to1(freq));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "gain"))      touch(p, p->convertTo0to1(type == 0 ? gain : 0.0f));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "q"))         touch(p, p->convertTo0to1(1.0f));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "type"))      touch(p, p->convertTo0to1(float(type)));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "slope"))     touch(p, p->convertTo0to1(1.0f));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "placement")) touch(p, 0.0f);
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "dyn"))       touch(p, p->convertTo0to1(0.0f));
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "bypassed"))  touch(p, 0.0f);
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "sc"))        touch(p, 0.0f);
            if (auto* p = audioProcessor.apvts.getParameter(prefix + "created"))   touch(p, 1.0f);

            wakePill(b);
            selectBand(b);
            setBandPanelVisible(true);
            resized();
            break;
        }
    }
}

void LoboEQ4AudioProcessorEditor::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto at = e.getEventRelativeTo(this).position;
    if (outGainRect.contains(at) || (outKnob.isVisible() && outPopup().contains(at)))
    {
        nudgeOutput((wheel.isReversed ? -wheel.deltaY : wheel.deltaY) / 0.234f, e.mods.isShiftDown() || e.mods.isCtrlDown());
        return;
    }
    if (showAnalyzerPopup && analyzerPopup().contains(at)) return;
    if (const int which = pillBand >= 0 ? pillValueAt(at) : -1; which == 0 || which == 1) // sobre un valor del cuadrito, la rueda lo cambia
    {
        if (pillBand != selectedBand || !showBandPanel) selectBand(pillBand);
        const int key = -10 - pillBand * 3 - which;
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (wheelBand != key || now - wheelMs > 700.0) newStep("Edit Value");
        wheelBand = key;
        wheelMs = now;
        if (auto* p = audioProcessor.apvts.getParameter("band" + juce::String(pillBand) + "_" + pillKeys[which]))
        {
            p->beginChangeGesture();
            nudgePill(which, double(wheel.isReversed ? -wheel.deltaY : wheel.deltaY) / 0.234 * wheelPace.next(e.mods.isShiftDown()));
            p->endChangeGesture();
        }
        repaint();
        return;
    }
    // la rueda ajusta el nodo que esta debajo del mouse; si no hay ninguno, la banda abierta
    int band = nodeAt(at);
    if (band < 0) band = pillBand >= 0 && pillRect.contains(at) ? pillBand : (showBandPanel ? selectedBand : -1);
    if (band < 0) return;
    wakePill(band);
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (band != wheelBand || nowMs - wheelMs > 700.0) newStep("Q"); // un giro seguido de la rueda es un solo paso
    const float nowQ = audioProcessor.apvts.getRawParameterValue("band" + juce::String(band) + "_q")->load();
    if (band != wheelBand || std::abs(nowQ - wheelQ) > 0.006f) wheelQ = nowQ;
    wheelBand = band;
    wheelMs = nowMs;
    auto prefix = "band" + juce::String(band) + "_";
    if (auto* qParam = audioProcessor.apvts.getParameter(prefix + "q"))
    {
        // un paso suelto cambia el minimo; girando seguido, hasta un 20 % por paso
        const double least = juce::jmax(0.01, double(wheelQ) * 0.01);
        const double step = juce::jmin(double(wheelQ) * 0.2, least * wheelPace.next(e.mods.isShiftDown()));
        wheelQ = juce::jlimit(0.1f, 18.0f, wheelQ + float(double(wheel.deltaY) / 0.234 * juce::jmax(least, step)));
        touch(qParam, qParam->convertTo0to1(wheelQ));
    }
}

void LoboEQ4AudioProcessorEditor::mouseMove(const juce::MouseEvent& e)
{
    if (!pillRect.contains(e.position)) // se marca el mismo nodo que agarraria un clic
        if (const int found = nodeAt(e.position); found >= 0 || !pillRect.expanded(16.0f).contains(e.position))
            hoverBand = found;
    if (hoverBand >= 0 && nodeAt(e.position) == hoverBand) wakePill(hoverBand);
    const bool value = pillBand >= 0 && pillValueAt(e.position) >= 0;
    setMouseCursor(value ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);

    if (e.position.getDistanceFrom(lastMousePos) > 6.0f)
    {
        lastMousePos = e.position;
        hoverStartMs = juce::Time::getMillisecondCounterHiRes();
        if (grabActive)
        {
            juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
            float gx = freqToX(grabFreq, area);
            if (std::abs(e.position.x - gx) > 48.0f || !area.contains(e.position))
                grabActive = false;
        }
    }
}

void LoboEQ4AudioProcessorEditor::mouseExit(const juce::MouseEvent&)
{
    hoverStartMs = 0.0;
    hoverBand = -1;
    grabActive = false;
    repaint();
}

void LoboEQ4AudioProcessorEditor::mouseUp(const juce::MouseEvent& e)
{
    if (pillDrag >= 0)
    {
        const int which = std::exchange(pillDrag, -1);
        releaseParams();
        if (pillMoved) audioProcessor.apvts.copyState();
        else           openPillEdit(which);
        return;
    }
    if (dragPending) moveDraggedBand(dragPos);
    if (soloGrab)
    {
        soloGrab = false;
        if (soloMoved) audioProcessor.soloBand.store(soloBefore);
        else           audioProcessor.soloBand.store(soloBefore == draggingBand ? -1 : draggingBand);
        refreshSoloButton();
    }
    dragOffset = {};
    releaseParams();
    if (draggingOutGain && !e.mouseWasDraggedSinceMouseDown() && e.getNumberOfClicks() < 2)
        showOutputKnob(!outKnob.isVisible());
    draggingOutGain = false;
    draggingBand = -1;
    audioProcessor.apvts.copyState(); // el cambio queda guardado en su paso de Undo
    if (isSketching)
    {
        isSketching = false;
        if (sketchPoints.size() >= 3)
        {
            juce::Rectangle<float> area(8.0f, 54.0f, float(getWidth() - 48), float(getHeight() - 88));
            newStep("EQ Sketch");
            std::vector<juce::Point<float>> sorted = sketchPoints;
            std::stable_sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.x < b.x; });
            // el trazo, en 80 puntos parejos y con el pulso de la mano suavizado
            std::vector<double> freqs, target;
            const float x0 = sorted.front().x, x1 = juce::jmax(x0 + 1.0f, sorted.back().x);
            const float wide = juce::jmax(6.0f, (x1 - x0) / 60.0f);
            for (int i = 0; i < 80; ++i)
            {
                const float x = x0 + (x1 - x0) * float(i) / 79.0f;
                size_t k = 1;
                while (k + 1 < sorted.size() && sorted[k].x < x) ++k;
                const auto a = sorted[k - 1], b = sorted[k];
                const float line = b.x - a.x > 0.5f ? a.y + (b.y - a.y) * juce::jlimit(0.0f, 1.0f, (x - a.x) / (b.x - a.x)) : 0.5f * (a.y + b.y);
                double sum = 2.0 * double(line), weight = 2.0;
                for (const auto& p : sorted)
                    if (const double w = 1.0 - double(std::abs(p.x - x) / wide); w > 0.0)
                    {
                        const double slope = b.x - a.x > 0.5f ? double((b.y - a.y) / (b.x - a.x)) : 0.0;
                        sum += w * (double(p.y) - slope * double(p.x - x));
                        weight += w;
                    }
                freqs.push_back(double(xToFreq(x, area)));
                target.push_back(double(unscaled(yToDb(float(sum / weight), area), 0.0f)));
            }
            int freeBands = 0;
            for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
                freeBands += audioProcessor.apvts.getRawParameterValue("band" + juce::String(b) + "_created")->load() < 0.5f ? 1 : 0;
            for (const auto& made : fitSketch(freqs, target, juce::jmin(6, freeBands)))
            {
                for (int b = 0; b < LoboEQ4AudioProcessor::numBands; ++b)
                {
                    auto pfx = "band" + juce::String(b) + "_";
                    if (audioProcessor.apvts.getRawParameterValue(pfx + "created")->load() < 0.5f)
                    {
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "freq")) touch(p, p->convertTo0to1(float(made.f)));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "gain")) touch(p, p->convertTo0to1(float(made.g)));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "q")) touch(p, p->convertTo0to1(float(made.q)));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "type")) touch(p, p->convertTo0to1(float(made.type)));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "slope")) touch(p, p->convertTo0to1(1.0f));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "placement")) touch(p, 0.0f);
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "dyn")) touch(p, p->convertTo0to1(0.0f));
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "bypassed")) touch(p, 0.0f);
                        if (auto* p = audioProcessor.apvts.getParameter(pfx + "created")) touch(p, 1.0f);
                        selectBand(b);
                        break;
                    }
                }
            }
        }
        sketchPoints.clear();
        sketchMode = false;
        sketchButton.setToggleState(false, juce::dontSendNotification);
        repaint();
    }
    if (isMarqueeSelecting)
    {
        isMarqueeSelecting = false;
        if (!multiSelectedBands.empty()) grabKeyboardFocus(); // para que Supr llegue aqui y no al DAW
        repaint();
    }
}
