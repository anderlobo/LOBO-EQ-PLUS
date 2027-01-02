#include "PluginProcessor.h"
#include <complex>
#include "PluginEditor.h"

LoboEQ4AudioProcessor::LoboEQ4AudioProcessor()
    : AudioProcessor(BusesProperties()
                     .withInput("Input", juce::AudioChannelSet::stereo(), true)
                     .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                     .withInput("Sidechain", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, &undoManager, "Parameters", createParameterLayout())
{
    pGlobalBypass = apvts.getRawParameterValue("global_bypass");
    bypassParam   = apvts.getParameter("global_bypass");
    pAutoGain     = apvts.getRawParameterValue("auto_gain");
    pOutGain      = apvts.getRawParameterValue("output_gain");
    pGainScale    = apvts.getRawParameterValue("gain_scale");
    pPhaseMode    = apvts.getRawParameterValue("phase_mode");
    for (int i = 0; i < numBands; ++i)
    {
        auto p = "band" + juce::String(i) + "_";
        bp[size_t(i)].created   = apvts.getRawParameterValue(p + "created");
        bp[size_t(i)].bypassed  = apvts.getRawParameterValue(p + "bypassed");
        bp[size_t(i)].sc        = apvts.getRawParameterValue(p + "sc");
        bp[size_t(i)].freq      = apvts.getRawParameterValue(p + "freq");
        bp[size_t(i)].gain      = apvts.getRawParameterValue(p + "gain");
        bp[size_t(i)].q         = apvts.getRawParameterValue(p + "q");
        bp[size_t(i)].dyn       = apvts.getRawParameterValue(p + "dyn");
        bp[size_t(i)].atk       = apvts.getRawParameterValue(p + "atk");
        bp[size_t(i)].rel       = apvts.getRawParameterValue(p + "rel");
        bp[size_t(i)].density   = apvts.getRawParameterValue(p + "density");
        bp[size_t(i)].type      = apvts.getRawParameterValue(p + "type");
        bp[size_t(i)].slope     = apvts.getRawParameterValue(p + "slope");
        bp[size_t(i)].placement = apvts.getRawParameterValue(p + "placement");
        bp[size_t(i)].spec      = apvts.getRawParameterValue(p + "spec");
        bp[size_t(i)].duck      = apvts.getRawParameterValue(p + "duck");
        bp[size_t(i)].thr       = apvts.getRawParameterValue(p + "thr");
        bp[size_t(i)].thrAuto   = apvts.getRawParameterValue(p + "thrauto");
        bp[size_t(i)].scLo      = apvts.getRawParameterValue(p + "sclo");
        bp[size_t(i)].scHi      = apvts.getRawParameterValue(p + "schi");
    }
}

LoboEQ4AudioProcessor::~LoboEQ4AudioProcessor()
{
    if (hubSlot >= 0)
    {
        void* mine = this;
        sharedSpectrum->slots[size_t(hubSlot)].owner.compare_exchange_strong(mine, nullptr);
    }
}

// Cada pista publica su espectro 10 veces por segundo, tenga o no la ventana abierta,
// para que las demas puedan marcar los choques.
void LoboEQ4AudioProcessor::publishSpectrum(const float* l, const float* r, int num)
{
    for (int i = 0; i < num; ++i)
    {
        hubRing[size_t(hubPos)] = 0.5f * (l[i] + r[i]);
        hubPos = (hubPos + 1) & (specFftSize - 1);
    }
    hubWait -= num;
    if (hubWait > 0) return;
    hubWait = int(currentSampleRate * 0.1);

    const double now = juce::Time::getMillisecondCounterHiRes();
    auto& slots = sharedSpectrum->slots;
    if (hubSlot < 0 || slots[size_t(hubSlot)].owner.load() != this)
    {
        hubSlot = -1;
        for (int s = 0; s < SharedSpectrumHub::maxInstances && hubSlot < 0; ++s)
        {
            void* expected = slots[size_t(s)].owner.load();
            if ((expected == nullptr || now - slots[size_t(s)].lastSeenMs.load() > 5000.0)
                && slots[size_t(s)].owner.compare_exchange_strong(expected, this))
                hubSlot = s;
        }
        if (hubSlot < 0) return;
    }

    for (int n = 0; n < specFftSize; ++n)
        specWorkIn[size_t(n)] = { hubRing[size_t((hubPos + n) & (specFftSize - 1))] * specHann[size_t(n)], 0.0f };
    specFFT.perform(specWorkIn.data(), hubOut.data(), false);
    auto& slot = slots[size_t(hubSlot)];
    for (int b = 0; b < SharedSpectrumHub::numBins; ++b)
    {
        const float f = 20.0f * std::pow(1000.0f, float(b) / float(SharedSpectrumHub::numBins - 1));
        const float pos = f * float(specFftSize) / float(currentSampleRate);
        const int from = juce::jlimit(1, specBins - 1, juce::roundToInt(pos * 0.947f)), to = juce::jlimit(from, specBins - 1, juce::roundToInt(pos * 1.056f));
        float peak = 0.0f;
        for (int k = from; k <= to; ++k) peak = juce::jmax(peak, std::norm(hubOut[size_t(k)]));
        const float db = 10.0f * std::log10(peak * 16.0f / (float(specFftSize) * float(specFftSize)) + 1.0e-12f) + 4.5f * std::log2(f / 1000.0f);
        float& v = hubLevel[size_t(b)];
        v = juce::jmax(juce::jlimit(0.0f, 1.0f, 1.0f + db / 90.0f), v - 3.0f / 90.0f); // cae 30 dB por segundo
        slot.bins[size_t(b)].store(v);
    }
    slot.lastSeenMs.store(now);
}

int LoboEQ4AudioProcessor::slopeIndexToStages(int idx)
{
    static constexpr int stages[7] = { 1, 1, 2, 3, 4, 6, 8 };
    return stages[juce::jlimit(0, 6, idx)];
}

// Filtro analogico de cada etapa, con s = j * f / frecuencia de la banda
LoboEQ4AudioProcessor::AnalogStage LoboEQ4AudioProcessor::analogStage(int type, int slopeIdx, int stage, float qIn, float gainIn)
{
    const int n = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);
    const double pi = juce::MathConstants<double>::pi, q = double(qIn), gainDb = double(gainIn);
    auto butter = [pi](int s, int count) { return 0.5 / std::cos(double(2 * s + 1) * pi / double(4 * count)); };
    auto shelf = [](bool low, double sq, double db) -> AnalogStage
    {
        const double A = std::pow(10.0, db / 40.0), r = std::sqrt(A) / sq;
        return low ? AnalogStage { A, A * r, A * A, A, r, 1.0 }
                   : AnalogStage { A * A, A * r, A, 1.0, r, A };
    };

    if (type == 3 || type == 4)
    {
        if (slopeIdx == 0)
            return type == 3 ? AnalogStage { 0.0, 1.0, 0.0, 0.0, 1.0, 1.0 } : AnalogStage { 0.0, 0.0, 1.0, 0.0, 1.0, 1.0 };
        const double sq = butter(stage, n) * (stage == 0 ? q : 1.0);
        return type == 3 ? AnalogStage { 1.0, 0.0, 0.0, 1.0, 1.0 / sq, 1.0 } : AnalogStage { 0.0, 0.0, 1.0, 1.0, 1.0 / sq, 1.0 };
    }
    if (type == 1 || type == 2) // shelf de orden alto real
    {
        if (slopeIdx == 0) // 6 dB/oct: primer orden, mitad de la ganancia en la frecuencia de la banda
        {
            const double r = std::pow(10.0, gainDb / 40.0);
            return type == 1 ? AnalogStage { 0.0, 1.0, r, 0.0, 1.0, 1.0 / r } : AnalogStage { 0.0, r, 1.0, 0.0, 1.0 / r, 1.0 };
        }
        const double sq = n > 1 ? butter(stage, n) * (stage == 0 ? q : 1.0) : q * 0.707;
        return shelf(type == 1, sq, gainDb / double(n));
    }
    if (type == 5) return { 1.0, 0.0, 1.0, 1.0, 1.0 / q, 1.0 };
    if (type == 6) return { 0.0, 1.0 / q, 0.0, 1.0, 1.0 / q, 1.0 };
    if (type == 7)
    {
        const double tq = juce::jlimit(0.25, 1.5, q * 0.65);
        return stage == 0 ? shelf(true, tq, -gainDb * 0.5) : shelf(false, tq, gainDb * 0.5);
    }
    if (type == 8) return { 1.0, -1.0 / q, 1.0, 1.0, 1.0 / q, 1.0 };

    // campana: shelf Butterworth llevado a pasabanda (una biquad por etapa)
    const double g = std::pow(10.0, gainDb / (40.0 * n)), B = 1.0 / q;
    if (stage >= 2 * (n / 2)) // polo real cuando el numero de etapas es impar
        return { 1.0, B * g, 1.0, 1.0, B / g, 1.0 };

    using Cx = std::complex<double>;
    const Cx proto = std::polar(1.0, pi * 0.5 + pi * double(2 * (stage / 2) + 1) / double(2 * n));
    auto root = [&](Cx r)
    {
        const Cx d = std::sqrt(r * r * B * B - 4.0);
        const Cx u = 0.5 * (r * B + d), v = 0.5 * (r * B - d);
        return ((std::abs(u) >= std::abs(v)) == (stage % 2 == 0)) ? u : v;
    };
    const Cx zero = root(proto * g), pole = root(proto / g);
    return { 1.0, -2.0 * zero.real(), std::norm(zero), 1.0, -2.0 * pole.real(), std::norm(pole) };
}

double LoboEQ4AudioProcessor::analogPower(const AnalogStage& h, double x)
{
    const double x2 = x * x;
    const double nr = h.n0 - h.n2 * x2, ni = h.n1 * x, dr = h.d0 - h.d2 * x2, di = h.d1 * x;
    return (nr * nr + ni * ni) / juce::jmax(1.0e-300, dr * dr + di * di);
}

// Pasa la etapa a digital copiando la curva analogica tambien cerca de Nyquist y por encima
// (la transformada bilineal aplastaba los agudos y no podia llegar a 30 kHz).
std::array<float, 6> LoboEQ4AudioProcessor::makeStage(int type, int slopeIdx, int stage, double sr, float freq, float q, float gainDb)
{
    const double pi = juce::MathConstants<double>::pi;
    auto h = analogStage(type, slopeIdx, stage, q, gainDb);
    // campanas y shelves: se disena el lado mas resonante y, si es el numerador, se invierte al final
    const bool flip = (type <= 2 || type == 7) && h.n1 / h.n2 < h.d1 / h.d2;
    if (flip) { std::swap(h.n2, h.d2); std::swap(h.n1, h.d1); std::swap(h.n0, h.d0); }
    const double w0 = 2.0 * pi * juce::jlimit(5.0, 60000.0, double(freq)) / sr;

    double a1 = 0.0, a2 = 0.0;
    if (h.d2 == 0.0)
        a1 = -std::exp(-w0 * h.d0 / h.d1);
    else
    {
        const double m = -0.5 * h.d1 / h.d2, disc = m * m - h.d0 / h.d2;
        if (disc < 0.0)
        {
            a1 = -2.0 * std::exp(m * w0) * std::cos(juce::jmin(pi, std::sqrt(-disc) * w0));
            a2 = std::exp(2.0 * m * w0);
        }
        else
        {
            const double z1 = std::exp((m + std::sqrt(disc)) * w0), z2 = std::exp((m - std::sqrt(disc)) * w0);
            a1 = -(z1 + z2);
            a2 = z1 * z2;
        }
    }
    auto out = [&](double b0, double b1, double b2) -> std::array<float, 6>
    {
        std::array<double, 6> k { b0, b1, b2, 1.0, a1, a2 };
        if (flip) k = { 1.0 / b0, a1 / b0, a2 / b0, 1.0, b1 / b0, b2 / b0 };
        std::array<float, 6> f {};
        for (size_t i = 0; i < 6; ++i) f[i] = float(k[i]);
        while (h.d2 != 0.0 && f[4] <= -(1.0f + f[5])) f[4] = std::nextafter(f[4], 0.0f); // redondeo en graves extremos
        return f;
    };

    if (type == 8) return out(a2, a1, 1.0);

    const double A0 = (1.0 + a1 + a2) * (1.0 + a1 + a2), A1 = (1.0 - a1 + a2) * (1.0 - a1 + a2), A2 = -4.0 * a2;
    // punto de ajuste: la resonancia de la etapa; en shelves muy resonantes, el valle opuesto
    const bool sharpShelf = (type == 1 || type == 2) && h.n1 * h.n1 < h.n0 * h.n2 && w0 * std::sqrt(h.n0 / h.n2) < 0.55 * pi;
    // limite del ajuste en agudos: alto en bandas estrechas (para no perder el pico), menor en las anchas
    const double narrow = h.d2 == 0.0 ? 0.0 : 1.0 - juce::jlimit(0.0, 1.0, h.d1 / std::sqrt(h.d0 * h.d2) / 0.7);
    const double above = juce::jlimit(0.0, 1.0, (w0 / pi - 0.95) * 4.0);
    const double cap = type == 3 ? 0.8 : type == 6 ? 0.45 + 0.5 * narrow * (1.0 - above)
                     : 0.67 + 0.28 * (type == 5 ? 1.0 : narrow) * (1.0 - above);
    const double wm = juce::jmin(h.d2 == 0.0 ? w0 : w0 * std::sqrt(sharpShelf ? h.n0 / h.n2 : h.d0 / h.d2), cap * pi);
    const double p1 = std::pow(std::sin(wm * 0.5), 2.0), p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double mid = analogPower(h, wm / w0) * (A0 * p0 + A1 * p1 + A2 * p2);

    if (type == 3) // corte de graves: ceros exactos en 0 Hz
    {
        if (h.d2 == 0.0)
        {
            const double k = std::sqrt(mid / (4.0 * p1));
            return out(k, -k, 0.0);
        }
        const double k = std::sqrt(mid) / (4.0 * p1);
        return out(k, -2.0 * k, k);
    }

    const double B0 = analogPower(h, 0.0) * A0, B1 = analogPower(h, pi / w0) * A1;
    if (h.d2 == 0.0)
        return out(0.5 * (std::sqrt(B0) + std::sqrt(B1)), 0.5 * (std::sqrt(B0) - std::sqrt(B1)), 0.0);
    const double W = 0.5 * (std::sqrt(B0) + std::sqrt(B1));
    // al invertir, estos ceros pasan a ser polos: nunca con menos amortiguacion que la mitad de la analogica
    const double damp = flip ? 0.5 * std::tanh(0.5 * w0 * h.n1 / h.n2) : 0.0;
    const double B2 = juce::jmax(-W * W * (1.0 - damp * damp), (mid - B0 * p0 - B1 * p1) / p2);
    const double b0 = 0.5 * (W + std::sqrt(W * W + B2));
    return out(b0, 0.5 * (std::sqrt(B0) - std::sqrt(B1)), b0 > 1.0e-30 ? -B2 / (4.0 * b0) : 0.0);
}

float LoboEQ4AudioProcessor::hzFromText(const juce::String& text)
{
    auto t = text.trim().toLowerCase();
    const bool kilo = t.containsChar('k');
    if (t.containsChar(','))
    {
        // "1,500" son mil quinientos; "1,5k" es uno y medio
        const bool thousands = !kilo && t.fromLastOccurrenceOf(",", false, false).initialSectionContainingOnly("0123456789").length() == 3;
        t = thousands ? t.removeCharacters(",") : t.replaceCharacter(',', '.');
    }
    const float v = t.getFloatValue();
    return kilo || (v > 0.0f && v < 10.0f) ? v * 1000.0f : v; // por debajo de 10 Hz no hay nada: un "2" es 2k
}

juce::AudioProcessorValueTreeState::ParameterLayout LoboEQ4AudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    const auto number = juce::AudioParameterFloatAttributes().withValueFromStringFunction(
        [](const juce::String& t) { return t.replaceCharacter(',', '.').getFloatValue(); }); // tambien 1,12

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        "output_gain", "Output Gain",
        juce::NormalisableRange<float>(-96.0f, 24.0f, 0.01f, 2.5f), 0.0f, number));

    layout.add(std::make_unique<juce::AudioParameterBool>(
        "global_bypass", "Global Bypass", false));

    layout.add(std::make_unique<juce::AudioParameterBool>(
        "auto_gain", "Auto Gain", false));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        "phase_mode", "Phase Mode",
        juce::StringArray{ "Zero Latency", "Natural Phase", "Linear Phase" }, 0));

    for (int i = 0; i < numBands; ++i)
    {
        auto p = "band" + juce::String(i) + "_";
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "created",  "B" + juce::String(i + 1) + " Created", false));
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "bypassed", "B" + juce::String(i + 1) + " Bypass", false));
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "sc",       "B" + juce::String(i + 1) + " SC", false));

        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "freq", "B" + juce::String(i + 1) + " Freq",
            juce::NormalisableRange<float>(10.0f, 30000.0f, 0.1f, 0.25f), 1000.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float v, int) { return (v < 1000.0f ? juce::String(v, 1) : juce::String(juce::roundToInt(v))); })
                .withValueFromStringFunction(hzFromText)));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "gain", "B" + juce::String(i + 1) + " Gain",
            juce::NormalisableRange<float>(-30.0f, 30.0f, 0.01f), 0.0f, number));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "q", "B" + juce::String(i + 1) + " Q",
            juce::NormalisableRange<float>(0.1f, 18.0f, 0.01f, 0.4f), 1.0f, number));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn", "B" + juce::String(i + 1) + " Dyn",
            juce::NormalisableRange<float>(-30.0f, 30.0f, 0.01f), 0.0f, number));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "atk", "B" + juce::String(i + 1) + " Atk",
            juce::NormalisableRange<float>(0.0f, 200.0f, 0.01f, 0.4f), 5.0f, number));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "rel", "B" + juce::String(i + 1) + " Rel",
            juce::NormalisableRange<float>(5.0f, 1000.0f, 0.1f, 0.4f), 80.0f, number));
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "duck", "B" + juce::String(i + 1) + " Duck", false));
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "spec", "B" + juce::String(i + 1) + " Spectral", false));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "density", "B" + juce::String(i + 1) + " Density",
            juce::NormalisableRange<float>(0.0f, 100.0f, 1.0f), 50.0f));

        layout.add(std::make_unique<juce::AudioParameterChoice>(
            p + "type", "B" + juce::String(i + 1) + " Type",
            juce::StringArray{ "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass", "Tilt Shelf", "All Pass" }, 0));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            p + "slope", "B" + juce::String(i + 1) + " Slope",
            juce::StringArray{ "6 dB/oct", "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct", "72 dB/oct", "96 dB/oct" }, 1));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            p + "placement", "B" + juce::String(i + 1) + " Placement",
            juce::StringArray{ "Stereo", "Mid", "Side", "Left", "Right" }, 0));
    }

    // Los parametros nuevos van al final: asi no se desordenan los de proyectos guardados
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        "gain_scale", "Gain Scale", juce::NormalisableRange<float>(0.0f, 200.0f, 1.0f), 100.0f));
    auto hz = [](float v, int) { return (v < 1000.0f ? juce::String(v, 1) : juce::String(juce::roundToInt(v))); };
    for (int i = 0; i < numBands; ++i)
    {
        const auto p = "band" + juce::String(i) + "_", n = "B" + juce::String(i + 1);
        layout.add(std::make_unique<juce::AudioParameterBool>(p + "thrauto", n + " Auto Threshold", true));
        layout.add(std::make_unique<juce::AudioParameterFloat>(p + "thr", n + " Threshold",
            juce::NormalisableRange<float>(-60.0f, 0.0f, 0.01f), -34.0f, number));
        layout.add(std::make_unique<juce::AudioParameterFloat>(p + "sclo", n + " SC Low",
            juce::NormalisableRange<float>(10.0f, 30000.0f, 0.1f, 0.25f), 10.0f, juce::AudioParameterFloatAttributes().withStringFromValueFunction(hz).withValueFromStringFunction(hzFromText)));
        layout.add(std::make_unique<juce::AudioParameterFloat>(p + "schi", n + " SC High",
            juce::NormalisableRange<float>(10.0f, 30000.0f, 0.1f, 0.25f), 30000.0f, juce::AudioParameterFloatAttributes().withStringFromValueFunction(hz).withValueFromStringFunction(hzFromText)));
    }

    return layout;
}

bool LoboEQ4AudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

void LoboEQ4AudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    activeFilterSampleRate = currentSampleRate;

    juce::dsp::ProcessSpec spec { currentSampleRate * 2.0, juce::uint32(juce::jmax(64, samplesPerBlock) * 2), 2 };
    for (int i = 0; i < numBands; ++i)
    {
        for (int s = 0; s < int(filters[i].size()); ++s)
            filters[i][size_t(s)].prepare(spec);
        detectors[size_t(i)] = {};
        envState[i] = 0.0f;
        currentDynOffsetDb[i].store(0.0f);
    }

    oversampler.initProcessing(size_t(juce::jmax(64, samplesPerBlock)));
    oversampler.reset();
    detectorBuffer.setSize(2, juce::jmax(64, samplesPerBlock));
    outGainSmoothed.reset(currentSampleRate, 0.02);
    startAgain.store(true); // si ya estaba sonando, la vuelta entra con fundido
    lastBlockMs = 0.0;
    nextPosition = -1;
    autoGainEnv = 1.0f;
    autoAge = 0.0;
    autoIn = {};
    autoOut = {};
    autoHold = 0;
    autoIn.prepare(currentSampleRate);
    autoOut.prepare(currentSampleRate);
    bypassMix = pGlobalBypass->load() > 0.5f ? 1.0f : 0.0f;
    lastPhaseMode = -1;
    activeReady = false;
    linBufPos = 0;
    for (auto& r : specInRing) r.fill(0.0f);
    for (auto& r : dryRing) r.fill(0.0f);
    duckRing.fill(0.0f);
    ringPos = 0;
    soloMix = duckSmDb = 0.0f;
    duckEnv.fill(0.0f);
    duckHold.fill(0);
    soloBuffer.setSize(2, 512);
    for (auto& f : soloFilters) f.prepare(spec);
    dynSm.fill(0.0f);
    holdLeft.fill(0);
    for (auto& k : specShapeKey) k.fill(-1.0f);
    for (int c = 0; c < 2; ++c)
    {
        linInBuf[size_t(c)].fill(0.0f);
    }
    specWritePos = 0;
    linWeightNow.fill(0.0f);
    linPathCount = 1;
    linPaths[0] = {};
    linClock = 0;
    scBand.setSize(numBands * 2, juce::jmax(64, samplesPerBlock));
    scLate.setSize(2, juce::jmax(64, samplesPerBlock));
    for (auto& d : scDelay) d.fill(0.0f);
    for (auto& f : scFilters) f = {};
    autoLevel.fill(-25.0f);
    for (auto& k : filterKey) k.fill(-1.0f);
    smF.fill(0.0f);
    specHopCounter = 0;
    dynFade.fill(1.0f);
    prepareSpectral();
    linKernelDirty = true;
    setLatencySamples(latencyFor(int(pPhaseMode->load()))); // el DAW la conoce antes de empezar a sonar
    mono = getMainBusNumInputChannels() == 1;
    if (int(pPhaseMode->load()) == 2) // memoria y primeros filtros, listos antes de que suene nada
    {
        allocateLinear();
        bool quick = false;
        if (beginLinearBuild(quick))
            while (linearBuildStep()) {}
        commitLinearBuild();
        linFirst = false;
        lastPhaseMode = 2;
    }
}

// La memoria de Linear solo se pide si se usa ese modo
void LoboEQ4AudioProcessor::allocateLinear()
{
    linKernel.assign(size_t(maxLinPaths * 4 * linKernelSize), {});
    linKernelOld.assign(linKernel.size(), {});
    linOut.assign(size_t(maxLinPaths * 2 * linHopSize), 0.0f);
    linTail.assign(size_t(maxLinPaths * 2 * linHopSize), 0.0f);
    linAcc.assign(size_t(maxLinPaths * linParts * linPartFft), {});
    linSlot = 0;
    linRest.assign(size_t(numBands * linBins), 1.0f);
    linFull.assign(linRest.size(), 1.0f);
    linWeight.assign(size_t(numBands * linWeightSize), 0.0f);
    linPathCount = 1;
    linPaths[0] = {};
    linClock = 0;
    linBufPos = 0;
    linHopsWaited = 0;
    linFirst = true;
    linBuild = {};
    linKernelDirty = true;
}

int LoboEQ4AudioProcessor::latencyFor(int phaseMode) const
{
    return phaseMode == 2 ? linLatency : (phaseMode == 1 ? int(oversampler.getLatencyInSamples()) : 0);
}

float LoboEQ4AudioProcessor::bandGain(int b) const { return juce::jlimit(-30.0f, 30.0f, bp[size_t(b)].gain->load() * pGainScale->load() * 0.01f); }
float LoboEQ4AudioProcessor::bandRange(int b) const { return bp[size_t(b)].dyn->load() * pGainScale->load() * 0.01f; }

// Linear Phase: un FIR base y, por cada banda dinamica, otro con lo que cambia al actuar por completo.
// Mezclarlos muestra a muestra da la respuesta intermedia, sin esperar al siguiente bloque de FFT
// y sin perder la fase lineal. Si dos bandas se solapan se suma tambien su producto.
bool LoboEQ4AudioProcessor::beginLinearBuild(bool& quick)
{
    const bool all = linKernelDirty;
    bool changed = all;
    std::array<bool, numBands> redo {};
    int dynamicBands = 0, work = 0;
    for (int b = 0; b < numBands; ++b)
    {
        const auto& B = bp[size_t(b)];
        const int type = int(B.type->load());
        BandSnap now { B.freq->load(), bandGain(b), B.q->load(), 0.0f, type, int(B.slope->load()), bandPlace(b),
                       B.created->load() > 0.5f, !bandPlays(b) };
        const bool moves = now.cr && !now.by && std::abs(bandRange(b)) > 0.05f && dynamicType(type)
                        && !(B.spec->load() > 0.5f && type <= 2)
                        && B.duck->load() < 0.5f;
        if (moves)
        {
            if (++dynamicBands < maxLinPaths) now.d = bandRange(b);
            else now.g += currentDynOffsetDb[size_t(b)].load(); // sin camino libre: se actualiza por bloques
        }
        auto& S = prevLinSnap[size_t(b)];
        if (S.cr != now.cr || S.by != now.by || S.t != now.t || S.s != now.s || S.pl != now.pl
            || std::abs(S.f - now.f) > 0.05f || std::abs(S.g - now.g) > 0.004f || std::abs(S.q - now.q) > 0.005f
            || std::abs(S.d - now.d) > 0.004f)
        {
            changed = redo[size_t(b)] = true;
            S = now;
        }
        redo[size_t(b)] = (redo[size_t(b)] || all) && S.cr && !S.by;
        work += redo[size_t(b)] ? 1 : 0;
    }
    if (!changed) return false;
    linKernelDirty = false;
    quick = dynamicBands <= 1 && work <= 2;
    linBuild = {};
    linBuild.busy = true;
    linBuild.redo = redo;
    for (const auto& S : prevLinSnap)
        if (S.cr && !S.by)
        {
            linBuild.plain = linBuild.plain && S.pl == 0; // todo en estereo: basta un FIR por camino
            linBuild.midSide = linBuild.midSide || S.pl == 1 || S.pl == 2;
            linBuild.leftRight = linBuild.leftRight || S.pl == 3 || S.pl == 4;
        }
    return true;
}

// que caminos hacen falta
void LoboEQ4AudioProcessor::chooseLinearPaths()
{
    std::array<LinPath, maxLinPaths> next {};
    int count = 1;
    for (int p = 0; p < count; ++p)
        for (int b = next[size_t(p)].n > 0 ? next[size_t(p)].bands[size_t(next[size_t(p)].n - 1)] + 1 : 0; b < numBands; ++b)
        {
            const auto& S = prevLinSnap[size_t(b)];
            if (!S.cr || S.by || S.d == 0.0f || count >= maxLinPaths || next[size_t(p)].n >= 4) continue;
            LinPath add = next[size_t(p)];
            add.bands[size_t(add.n++)] = b;
            bool useful = add.n == 1;
            if (!useful)
            {
                bool apart = false; // mid con side, o left con right, nunca se cruzan
                for (int x = 0; x < add.n - 1; ++x)
                {
                    const int a = prevLinSnap[size_t(add.bands[size_t(x)])].pl;
                    apart = apart || (a > 0 && S.pl > 0 && a != S.pl && (a + 1) / 2 == (S.pl + 1) / 2);
                }
                for (int k = 0; k < linBins && !apart && !useful; ++k)
                {
                    float prod = 1.0f;
                    for (int x = 0; x < add.n; ++x)
                    {
                        const auto at = size_t(add.bands[size_t(x)] * linBins + k);
                        prod *= linRest[at] > 1.0e-9f ? linFull[at] / linRest[at] - 1.0f : 0.0f;
                    }
                    useful = std::abs(prod) > 0.03f;
                }
            }
            if (useful) next[size_t(count++)] = add;
        }
    linBuild.paths = next;
    linBuild.count = count;
}

// De dos en dos: un filtro en la parte real y otro en la imaginaria, mitad de FFT
void LoboEQ4AudioProcessor::drawLinearPair()
{
    auto& B = linBuild;
    if (B.jobs == 0) return;
    if (B.jobs == 1) linJob[1].fill(0.0f);
    for (int k = 0; k < linFftSize; ++k)
    {
        const size_t at = size_t(k <= linFftSize / 2 ? k : linFftSize - k);
        linWorkIn[size_t(k)] = { linJob[0][at], linJob[1][at] };
    }
    linFFT.perform(linWorkIn.data(), linWorkOut.data(), true);
    for (int part = 0; part < linParts; ++part) // la ultima muestra del FIR vale cero: no hace falta otro trozo
    {
        linPartIn.fill({ 0.0f, 0.0f });
        for (int i = 0; i < linHopSize; ++i)
        {
            const int n = part * linHopSize + i;
            const auto v = linWorkOut[size_t((n - linHalfFir + linFftSize) & (linFftSize - 1))];
            linPartIn[size_t(i)] = { v.real() * linWindow[size_t(n)], v.imag() * linWindow[size_t(n)] };
        }
        linPartFFT.perform(linPartIn.data(), linPartOut.data(), false);
        for (int k = 0; k < linPartBins; ++k)
        {
            const auto x = linPartOut[size_t(k)], y = linPartOut[size_t((linPartFft - k) & (linPartFft - 1))];
            const int at = part * linPartBins + k;
            linKernelOld[size_t(B.dest[0] + at)] = { 0.5f * (x.real() + y.real()), 0.5f * (x.imag() - y.imag()) };
            if (B.jobs == 2)
                linKernelOld[size_t(B.dest[1] + at)] = { 0.5f * (x.imag() + y.imag()), 0.5f * (y.real() - x.real()) };
        }
    }
    B.jobs = 0;
}

// Un trozo del trabajo; devuelve false al terminar. Escribe en linKernelOld, que solo se usa durante un cambio.
bool LoboEQ4AudioProcessor::linearBuildStep()
{
    auto& B = linBuild;
    if (!B.busy) return false;
    auto response = [&](const BandSnap& S, float gain, float freq, float* out)
    {
        std::fill(out, out + linBins, 1.0f);
        const int stages = (S.t == 7) ? 2 : slopeIndexToStages(S.s);
        for (int s = 0; s < stages; ++s)
        {
            const auto h = analogStage(S.t, S.s, s, S.q, juce::jlimit(-30.0f, 30.0f, gain));
            for (int k = 0; k < linBins; ++k)
                out[k] *= float(std::sqrt(analogPower(h, double(k) * currentSampleRate / linFftSize / double(freq))));
        }
    };
    while (B.band < numBands) // primero, la curva de cada banda que cambio
    {
        const int b = B.band++;
        if (!B.redo[size_t(b)]) continue;
        const auto& S = prevLinSnap[size_t(b)];
        response(S, S.g, S.f, linRest.data() + b * linBins);
        if (S.d != 0.0f)
            response(S, S.g + S.d, dynamicFreq(S.t, S.f, S.d), linFull.data() + b * linBins);
        return true;
    }
    if (!B.chosen)
    {
        chooseLinearPaths();
        B.chosen = true;
    }

    while (B.path < B.count) // despues, los filtros de cada camino: LL, LR, RL, RR
    {
        const int p = B.path, m = B.lane;
        if (m == 0)
        {
            const auto& path = B.paths[size_t(p)];
            for (auto& mag : linMag) mag.fill(1.0f);
            for (int b = 0; b < numBands; ++b)
            {
                const auto& S = prevLinSnap[size_t(b)];
                if (!S.cr || S.by) continue;
                const bool delta = std::find(path.bands.begin(), path.bands.begin() + path.n, b) != path.bands.begin() + path.n;
                const float* rest = linRest.data() + b * linBins;
                const float* full = linFull.data() + b * linBins;
                const int pl = juce::jlimit(0, 4, S.pl);
                auto& mag = linMag[size_t(pl)];
                for (size_t k = 0; k < size_t(linBins); ++k) mag[k] *= delta ? full[k] - rest[k] : rest[k];
                if (delta && pl > 0) linMag[size_t(pl == 1 ? 2 : pl == 2 ? 1 : pl == 3 ? 4 : 3)].fill(0.0f);
            }
        }
        if (++B.lane >= (B.plain ? 1 : 4)) { B.lane = 0; ++B.path; }

        const int dest = (p * 4 + m) * linKernelSize;
        const bool left = m < 2, same = (m == 0 || m == 3);
        if (!same && !B.midSide) // sin bandas Mid/Side no hay cruce entre lados
        {
            std::fill_n(linKernelOld.begin() + dest, linKernelSize, juce::dsp::Complex<float>());
            continue;
        }
        if (m >= 2 && !B.leftRight) continue; // los dos lados son iguales: se copia al final
        auto& slot = linJob[size_t(B.jobs)];
        for (size_t k = 0; k < size_t(linBins); ++k)
            slot[k] = 0.5f * (linMag[1][k] + (same ? linMag[2][k] : -linMag[2][k])) * linMag[0][k] * linMag[left ? 3 : 4][k];
        B.dest[size_t(B.jobs)] = dest;
        if (++B.jobs == 2)
        {
            drawLinearPair();
            return true;
        }
    }
    drawLinearPair();
    if (!B.plain && !B.leftRight)
        for (int p = 0; p < B.count; ++p)
        {
            const auto base = linKernelOld.begin() + p * 4 * linKernelSize;
            std::copy_n(base, linKernelSize, base + 3 * linKernelSize);
            std::copy_n(base + linKernelSize, linKernelSize, base + 2 * linKernelSize);
        }
    B.busy = false;
    B.ready = true;
    return false;
}

// Los filtros nuevos entran al empezar un bloque
void LoboEQ4AudioProcessor::commitLinearBuild()
{
    linBuild.ready = false;
    const auto& next = linBuild.paths;
    const int count = linBuild.count;
    linOldPaths = linPaths;
    linOldCount = linPathCount;
    linOldPlain = linPlain;
    std::swap(linKernel, linKernelOld);

    bool samePaths = count == linPathCount;
    for (int p = 0; p < count && samePaths; ++p)
        samePaths = next[size_t(p)].n == linPaths[size_t(p)].n && next[size_t(p)].bands == linPaths[size_t(p)].bands;
    if (!samePaths) // las colas de los caminos viejos se pasan al base con su nivel actual
    {
        for (int p = 1; p < linPathCount; ++p)
        {
            const float w = linPathWeight(p, linClock);
            auto merge = [w, p](auto& ring, int size)
            {
                auto* base = ring.data();
                auto* own = base + p * size;
                for (int n = 0; n < size; ++n) base[n] += w * own[n];
            };
            merge(linTail, 2 * linHopSize);
            merge(linAcc, linParts * linPartFft);
        }
        const int others = juce::jmax(linPathCount, count) - 1;
        std::fill_n(linTail.begin() + 2 * linHopSize, others * 2 * linHopSize, 0.0f);
        std::fill_n(linAcc.begin() + linParts * linPartFft, others * linParts * linPartFft, juce::dsp::Complex<float>());
    }
    linSamePaths = samePaths;
    linPaths = next;
    linPathCount = count;
    linPlain = linBuild.plain;
}

// Reparte en los proximos bloques la senal (L en la parte real, R en la imaginaria) filtrada por un camino
void LoboEQ4AudioProcessor::addLinear(int path, const std::array<juce::dsp::Complex<float>, linPartFft>& in,
                                      const juce::dsp::Complex<float>* kernel, bool plain, float gain)
{
    // las dos mitades del espectro se resuelven a la vez (el FIR es real: simetrico)
    using Cx = juce::dsp::Complex<float>;
    constexpr int half = linPartFft / 2;
    for (int part = 0; part < linParts; ++part)
    {
        Cx* mix = linAcc.data() + (path * linParts + (linSlot + part) % linParts) * linPartFft;
        const Cx* K = kernel + part * linPartBins;
        for (int k = 0; k <= half; ++k)
        {
            const int back = (linPartFft - k) & (linPartFft - 1);
            const float ar = in[size_t(k)].real(), ai = in[size_t(k)].imag(), br = in[size_t(back)].real(), bi = in[size_t(back)].imag();
            if (plain)
            {
                const float kr = gain * K[k].real(), ki = gain * K[k].imag();
                mix[k] += Cx(ar * kr - ai * ki, ar * ki + ai * kr);
                if (back != k) mix[back] += Cx(br * kr + bi * ki, bi * kr - br * ki);
                continue;
            }
            const float Lr = 0.5f * (ar + br), Li = 0.5f * (ai - bi), Rr = 0.5f * (ai + bi), Ri = 0.5f * (br - ar);
            const Cx k0 = K[k], k1 = K[linKernelSize + k], k2 = K[2 * linKernelSize + k], k3 = K[3 * linKernelSize + k];
            const float yLr = gain * (Lr * k0.real() - Li * k0.imag() + Rr * k1.real() - Ri * k1.imag());
            const float yLi = gain * (Lr * k0.imag() + Li * k0.real() + Rr * k1.imag() + Ri * k1.real());
            const float yRr = gain * (Lr * k2.real() - Li * k2.imag() + Rr * k3.real() - Ri * k3.imag());
            const float yRi = gain * (Lr * k2.imag() + Li * k2.real() + Rr * k3.imag() + Ri * k3.real());
            mix[k] += Cx(yLr - yRi, yLi + yRr);
            if (back != k) mix[back] += Cx(yLr + yRi, yRr - yLi);
        }
    }
}

float LoboEQ4AudioProcessor::linPathWeight(int path, juce::uint32 clock) const noexcept { return pathWeight(linPaths[size_t(path)], clock); }

float LoboEQ4AudioProcessor::pathWeight(const LinPath& P, juce::uint32 clock) const noexcept
{
    float w = 1.0f;
    const size_t at = (clock - juce::uint32(linLatency)) & juce::uint32(linWeightSize - 1);
    for (int x = 0; x < P.n; ++x) w *= linWeight[size_t(P.bands[size_t(x)] * linWeightSize) + at];
    return w;
}

void LoboEQ4AudioProcessor::processLinear(float* l, float* r, int num)
{
    for (int i = 0; i < num; ++i, ++linClock)
    {
        if (linBuild.busy && linBufPos % linBuildGap == 0) linearBuildStep();
        const size_t at = size_t(linBufPos);
        linInBuf[0][at] = l[i];
        linInBuf[1][at] = r != nullptr ? r[i] : l[i];
        float outL = linOut[at], outR = linOut[size_t(linHopSize) + at];
        for (int p = 1; p < linPathCount; ++p)
        {
            const float w = linPathWeight(p, linClock);
            outL += w * linOut[size_t(p * 2 * linHopSize) + at];
            outR += w * linOut[size_t((p * 2 + 1) * linHopSize) + at];
        }
        l[i] = outL;
        if (r != nullptr) r[i] = outR;
        if (++linBufPos < linHopSize) continue;

        linBufPos = 0;
        ++linHopsWaited;
        if (bool quick = false; !linBuild.busy && !linBuild.ready && (linFirst || linHopsWaited >= 3) && beginLinearBuild(quick)) // cada 64 ms como mucho
        {
            linHopsWaited = 0;
            if (quick || linFirst)
                while (linearBuildStep()) {}
        }
        const bool changed = linBuild.ready;
        if (changed) commitLinearBuild();
        const bool blend = changed && !linFirst;
        linFirst = false;

        // izquierda y derecha viajan juntas en una sola FFT (parte real e imaginaria).
        // Si el filtro cambio, el audio pasa del viejo al nuevo a lo largo del bloque: sin clic.
        auto forward = [&](std::array<juce::dsp::Complex<float>, linPartFft>& dest, int mode)
        {
            linPartIn.fill({ 0.0f, 0.0f });
            for (int n = 0; n < linHopSize; ++n)
            {
                const float in = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * (float(n) + 0.5f) / float(linHopSize));
                const float g = mode == 0 ? 1.0f : (mode == 1 ? in : 1.0f - in);
                linPartIn[size_t(n)] = { g * linInBuf[0][size_t(n)], g * linInBuf[1][size_t(n)] };
            }
            linPartFFT.perform(linPartIn.data(), dest.data(), false);
        };
        forward(linSpec, blend ? 1 : 0);
        if (blend) forward(linSpecOld, 2);
        for (int p = 0; p < linPathCount; ++p)
        {
            addLinear(p, linSpec, linKernel.data() + p * 4 * linKernelSize, linPlain, 1.0f);
            if (blend && linSamePaths)
                addLinear(p, linSpecOld, linKernelOld.data() + p * 4 * linKernelSize, linOldPlain, 1.0f);
            else if (blend && p == 0) // cambiaron los caminos: lo viejo se junta en el base con su nivel actual
                for (int o = 0; o < linOldCount; ++o)
                    addLinear(0, linSpecOld, linKernelOld.data() + o * 4 * linKernelSize, linOldPlain, pathWeight(linOldPaths[size_t(o)], linClock));

            auto* ready = linAcc.data() + (p * linParts + linSlot) * linPartFft;
            linPartFFT.perform(ready, linPartOut.data(), true);
            std::fill_n(ready, linPartFft, juce::dsp::Complex<float>());
            float* out = linOut.data() + p * 2 * linHopSize;
            float* tail = linTail.data() + p * 2 * linHopSize;
            for (int n = 0; n < linHopSize; ++n)
            {
                const auto now = linPartOut[size_t(n)], later = linPartOut[size_t(linHopSize + n)];
                out[n] = now.real() + tail[n];
                out[linHopSize + n] = now.imag() + tail[linHopSize + n];
                tail[n] = later.real();
                tail[linHopSize + n] = later.imag();
            }
        }
        linSlot = (linSlot + 1) % linParts;
    }
}

void LoboEQ4AudioProcessor::releaseResources() {}

// Algunos DAW, al apagar un efecto, solo dejan de llamarlo. Se nota en el reloj y en que la cancion siguio sin nosotros;
// si la cancion sigue justo donde quedo (un proyecto pesado, una exportacion lenta) no hubo pausa
bool LoboEQ4AudioProcessor::hostPaused(int numSamples)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    const double away = lastBlockMs > 0.0 ? now - lastBlockMs : 0.0;
    lastBlockMs = now;
    bool followsOn = isNonRealtime();
    juce::int64 position = -1;
    if (auto* head = getPlayHead())
        if (const auto info = head->getPosition(); info.hasValue() && info->getIsPlaying() && info->getTimeInSamples().hasValue())
        {
            position = *info->getTimeInSamples();
            followsOn = followsOn || (nextPosition >= 0 && std::abs(position - nextPosition) <= 2);
        }
    nextPosition = position >= 0 ? position + numSamples : -1;
    return startAgain.exchange(false) || (away > 250.0 && !followsOn);
}

// Borra todo el audio guardado (filtros, retrasos y lineas de Linear); los ajustes y los filtros calculados se quedan
void LoboEQ4AudioProcessor::startOver()
{
    comeBack = recentInput > 1.0e-3f && !isNonRealtime() ? 0 : -1; // si no sonaba nada no hay corte que suavizar
    recentInput = 0.0f;
    for (auto& band : filters) for (auto& f : band) f.reset();
    for (auto& f : soloFilters) f.reset();
    for (auto& d : detectors) d = {};
    oversampler.reset();
    for (auto& r : dryRing) r.fill(0.0f);
    for (auto& r : specInRing) r.fill(0.0f);
    for (auto& d : scDelay) d.fill(0.0f);
    duckRing.fill(0.0f);
    duckEnv.fill(0.0f);
    duckHold.fill(0);
    duckSmDb = 0.0f;
    for (auto& f : scFilters) f = {};
    envState.fill(0.0f);
    dynSm.fill(0.0f);
    holdLeft.fill(0);
    for (auto& e : specEnv) e.fill(0.0f);
    for (auto& e : specGain) e.fill(0.0f);
    for (auto& t : specTarget) t.fill(0.0f);
    specCells = {};
    specBusy = false;
    for (auto& b : linInBuf) b.fill(0.0f);
    std::fill(linOut.begin(), linOut.end(), 0.0f);
    std::fill(linTail.begin(), linTail.end(), 0.0f);
    std::fill(linAcc.begin(), linAcc.end(), juce::dsp::Complex<float>());
    autoHold = latencyFor(int(pPhaseMode->load())) + int(currentSampleRate * 0.05);
}

// Con el efecto apagado el DAW pasaba el sonido directo: se sale de el con un fundido y el nuestro entra con otro
// justo cuando ya tiene audio, sin clic. En Linear queda en medio el hueco de su latencia, que nadie puede llenar
void LoboEQ4AudioProcessor::blendComeBack(juce::AudioBuffer<float>& main, int ringStart, int latency)
{
    if (comeBack < 0) return;
    const float in = float(currentSampleRate * 0.010), out = latency > int(in) ? float(currentSampleRate * 0.025) : in;
    auto ease = [](float x) { x = juce::jlimit(0.0f, 1.0f, x); return x * x * (3.0f - 2.0f * x); };
    for (int i = 0; i < main.getNumSamples(); ++i, ++comeBack)
    {
        const float wet = ease(float(comeBack - latency) / in);
        const float live = latency > int(in) ? 1.0f - ease(float(comeBack) / out) : 1.0f - wet;
        for (int c = 0; c < juce::jmin(2, main.getNumChannels()); ++c)
            main.getWritePointer(c)[i] = wet * main.getReadPointer(c)[i] + live * dryRing[size_t(c)][size_t((ringStart + i) & (ringSize - 1))];
    }
    if (float(comeBack - latency) >= in) comeBack = -1;
}

static void runBiquad(const std::array<float, 6>& k, std::array<float, 2>& z, float* data, int num)
{
    for (int i = 0; i < num; ++i)
    {
        const float x = data[i], y = k[0] * x + z[0];
        z[0] = k[1] * x - k[4] * y + z[1];
        z[1] = k[2] * x - k[5] * y;
        data[i] = y;
    }
}

void LoboEQ4AudioProcessor::Detector::process(double sr, int type, float freq, float q, float* const* data, int channels, int num)
{
    const bool low = type == 1 || type == 3, high = type == 2 || type == 4;
    const std::array<float, 3> now { low ? 1.0f : (high ? 2.0f : 0.0f), freq, low || high ? 0.0f : q };
    if (now != key)
    {
        if (now[0] != key[0]) state = {};
        key = now;
        stages = low || high ? 2 : 1;
        if (low || high) // 24 dB/oct, un tercio de octava mas abierto: la propia esquina tambien cuenta
            for (int s = 0; s < 2; ++s)
                coef[size_t(s)] = low ? makeStage(4, 2, s, sr, freq * 1.26f, 1.0f, 0.0f)
                                      : makeStage(3, 2, s, sr, juce::jmin(freq / 1.26f, float(sr) * 0.4f), 1.0f, 0.0f);
        else
        {
            coef[0] = juce::dsp::IIR::ArrayCoefficients<float>::makeBandPass(sr, juce::jmin(freq, float(sr) * 0.45f), juce::jlimit(0.5f, 16.0f, q * 1.5f));
            const float a0 = 1.0f / coef[0][3];
            for (auto& c : coef[0]) c *= a0;
        }
    }
    for (int s = 0; s < stages; ++s)
        for (int c = 0; c < channels; ++c)
            runBiquad(coef[size_t(s)], state[size_t(s)][size_t(c)], data[c], num);
}

// Filtro del sidechain: 24 dB/oct por lado; en los extremos queda fuera por completo
void LoboEQ4AudioProcessor::ScFilter::process(double sr, float low, float high, float* const* data, int channels, int num)
{
    if (low != lo || high != hi)
    {
        lo = low; hi = high;
        for (int s = 0; s < 2; ++s)
        {
            coef[size_t(s)] = makeStage(3, 2, s, sr, low, 1.0f, 0.0f);
            coef[size_t(s + 2)] = makeStage(4, 2, s, sr, high, 1.0f, 0.0f);
        }
    }
    for (int s = 0; s < 4; ++s)
    {
        if (s < 2 ? !lowOn(low) : !highOn(high)) { state[size_t(s)] = {}; continue; }
        const auto& k = coef[size_t(s)];
        for (int c = 0; c < channels; ++c)
            runBiquad(k, state[size_t(s)][size_t(c)], data[c], num);
    }
}

// En los cortes, la dinamica mueve la frecuencia
float LoboEQ4AudioProcessor::dynamicFreq(int type, float freq, float dynDb)
{
    if (type != 3 && type != 4) return freq;
    return juce::jlimit(5.0f, 40000.0f, freq * std::pow(2.0f, (type == 3 ? -dynDb : dynDb) / 6.0f));
}

// scOffset: posicion dentro de scBand, o -1 si no hay sidechain
void LoboEQ4AudioProcessor::updateFilters(const juce::AudioBuffer<float>& mainBus, int scOffset, bool linear)
{
    int numSamples = mainBus.getNumSamples();
    const bool scValid = scOffset >= 0;

    for (int i = 0; i < numBands; ++i)
    {
        const auto& B = bp[size_t(i)];
        ActiveBand want { bandPlays(i), int(B.type->load()), int(B.slope->load()), bandPlace(i) };
        auto& A = active[size_t(i)];
        float& mix = bandMix[size_t(i)];
        mixFrom[size_t(i)] = mix;
        if (linear || !activeReady) // Linear funde sus propios filtros
        {
            A = want;
            mix = mixFrom[size_t(i)] = A.on ? 1.0f : 0.0f;
        }
        else
        {
            // encender, apagar o cambiar de forma: la banda sale en 8 ms, cambia en silencio y vuelve a entrar
            const float step = float(numSamples) / float(currentSampleRate * 0.008);
            const bool same = want.on ? A == want : !A.on;
            if (same) mix = A.on ? juce::jmin(1.0f, mix + step) : 0.0f;
            else if (mix > 0.0f) mix = juce::jmax(0.0f, mix - step);
            else
            {
                A = want;
                smF[size_t(i)] = 0.0f;
            }
        }

        if (!A.on)
        {
            currentDynOffsetDb[i].store(0.0f);
            smF[size_t(i)] = 0.0f;
            if (linear) writeLinWeight(i, 0.0f, numSamples);
            continue;
        }

        float freq     = B.freq->load();
        float safeFreq = freq; // makeStage admite frecuencias por encima de Nyquist
        float gainDb   = bandGain(i);
        float q        = B.q->load();
        float dynRange = bandRange(i);
        float atkMs    = B.atk->load();
        float relMs    = B.rel->load();
        bool useSC     = B.sc->load() > 0.5f;
        const int type = A.type, slopeIdx = A.slope;
        const int numStages = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);
        if (!dynamicType(type)) dynRange = 0.0f; // Notch, Band Pass y All Pass no tienen ganancia que mover

        {
            const size_t k = size_t(i);
            const bool fresh = smF[k] <= 0.0f;
            if (fresh)
            {
                for (auto& f : filters[k]) f.reset();
                autoLevel[k] = -25.0f;
            }
            const float a = smF[k] > 0.0f ? 1.0f - std::exp(-float(numSamples) / float(currentSampleRate * 0.015)) : 1.0f;
            smF[k] = a >= 1.0f ? safeFreq : smF[k] * std::pow(safeFreq / smF[k], a);
            if (fresh) smG[k] = activeReady ? gainDb : 0.0f; else smG[k] += a * (gainDb - smG[k]);
            smQ[k] += a * (q - smQ[k]);
            if (std::abs(smF[k] - safeFreq) < safeFreq * 1.0e-4f) smF[k] = safeFreq; // al llegar, se detiene
            if (std::abs(smG[k] - gainDb) < 1.0e-3f) smG[k] = gainDb;
            if (std::abs(smQ[k] - q) < 1.0e-4f) smQ[k] = q;
            safeFreq = smF[k]; gainDb = smG[k]; q = smQ[k];
        }

        float atkC = std::exp(-1.0f / float(currentSampleRate * (atkMs * 0.001f)));
        float relC = std::exp(-1.0f / float(currentSampleRate * (relMs * 0.001f)));
        bool usingExternalSC = (useSC && scValid);

        float dynOffset = 0.0f;
        const bool ducking = usingExternalSC && B.duck->load() > 0.5f;
        // Duck sin sidechain se queda quieto: nunca reacciona al propio sonido
        bool isSpectralMode = B.duck->load() > 0.5f || (B.spec->load() > 0.5f && type <= 2);
        if (std::abs(dynRange) > 0.05f && (!isSpectralMode || dynFade[size_t(i)] > 0.001f))
        {
            const bool two = usingExternalSC || mainBus.getNumChannels() > 1;
            const float* dL = usingExternalSC ? scBand.getReadPointer(i * 2, scOffset) : mainBus.getReadPointer(0);
            const float* dR = usingExternalSC ? scBand.getReadPointer(i * 2 + 1, scOffset) : (two ? mainBus.getReadPointer(1) : dL);
            // cada banda se escucha a si misma: una banda Side solo reacciona al Side.
            // El sidechain externo se oye entero, porque un kick mono no tiene Side.
            // En Stereo manda el lado que mas suena: sumarlos dejaba fuera lo que esta solo en el Side.
            const int place = usingExternalSC || !two ? 0 : A.place;
            const int ears = two && place == 0 ? 2 : 1;
            float* det[2] = { detectorBuffer.getWritePointer(0), detectorBuffer.getWritePointer(1) };
            if (ears == 2)
            {
                std::copy_n(dL, numSamples, det[0]);
                std::copy_n(dR, numSamples, det[1]);
            }
            else
                for (int s = 0; s < numSamples; ++s)
                    det[0][s] = channelView(place, dL[s], dR[s]);

            if (!usingExternalSC)
                detectors[size_t(i)].process(currentSampleRate, type, safeFreq, q, det, ears, numSamples);

            float env = envState[size_t(i)], peakEnv = 0.0f;
            const int holdTime = usingExternalSC ? int(currentSampleRate * 0.010) : 0;
            for (int s = 0; s < numSamples; ++s)
            {
                const float rect = ears == 2 ? juce::jmax(std::abs(det[0][s]), std::abs(det[1][s])) : std::abs(det[0][s]);
                if (rect > env)
                    env = env * atkC + rect * (1.0f - atkC);
                if (rect >= env * 0.7f && rect > 1.0e-4f)
                    holdLeft[size_t(i)] = holdTime; // aguanta entre los ciclos de un grave
                else if (holdLeft[size_t(i)] > 0)
                    --holdLeft[size_t(i)];
                else if (rect < env)
                    env = env * relC + rect * (1.0f - relC);
                peakEnv = juce::jmax(peakEnv, env);
            }
            envState[size_t(i)] = env;

            const float envDb = juce::Decibels::gainToDecibels(peakEnv, -60.0f);
            // Auto: con sidechain, umbral bajo fijo; sin el, 9 dB bajo el nivel medio de la propia banda
            float threshDb = B.thr->load();
            if (envDb > -59.0f)
                autoLevel[size_t(i)] += (1.0f - std::exp(-float(numSamples) / float(currentSampleRate * 2.0))) * (envDb - autoLevel[size_t(i)]);
            if (B.thrAuto->load() > 0.5f)
                threshDb = usingExternalSC ? -48.0f : juce::jlimit(-56.0f, -10.0f, autoLevel[size_t(i)] - 9.0f);
            const float spanDb = usingExternalSC ? 14.0f : 18.0f;
            dynOffset = dynRange * juce::jlimit(0.0f, 1.0f, (envDb - threshDb) / spanDb);
            if (usingExternalSC) // rampa de 1.5 ms: sin clic
            {
                const float a = 1.0f - std::exp(-float(numSamples) / float(currentSampleRate * 0.0015));
                dynSm[size_t(i)] += a * (dynOffset - dynSm[size_t(i)]);
                dynOffset = dynSm[size_t(i)];
            }
        }
        else
        {
            envState[size_t(i)] = 0.0f;
            dynSm[size_t(i)] = 0.0f;
        }

        {
            float& fd = dynFade[size_t(i)];
            fd += (1.0f - std::exp(-float(numSamples) / float(currentSampleRate * 0.03))) * ((isSpectralMode ? 0.0f : 1.0f) - fd);
            dynOffset *= fd;
        }
        if (!ducking) currentDynOffsetDb[i].store(dynOffset);

        float totalGainDb = juce::jlimit(-30.0f, 30.0f, gainDb + dynOffset);
        const float modFreq = dynamicFreq(type, safeFreq, dynOffset);

        if (linear) // cuanto del camino dinamico se mezcla ahora
        {
            float w = 0.0f;
            const bool cut = type == 3 || type == 4;
            const float range = cut ? dynRange : juce::jlimit(-30.0f, 30.0f, bandGain(i) + dynRange) - bandGain(i);
            if (std::abs(range) > 0.05f)
            {
                const float part = juce::jlimit(0.0f, 1.0f, dynOffset / range), div = type == 7 ? 40.0f : 20.0f;
                w = cut ? part : (std::pow(10.0f, part * range / div) - 1.0f) / (std::pow(10.0f, range / div) - 1.0f);
            }
            writeLinWeight(i, w, numSamples);
            continue;
        }

        const std::array<float, 6> key { modFreq, q, totalGainDb, float(type), float(slopeIdx), float(activeFilterSampleRate) };
        if (key == filterKey[size_t(i)]) continue; // nada cambio: sin recalcular
        filterKey[size_t(i)] = key;
        for (int s = 0; s < numStages; ++s)
            *filters[i][size_t(s)].state = makeStage(type, slopeIdx, s, activeFilterSampleRate, modFreq, q, totalGainDb);
    }
    activeReady = true;
}

void LoboEQ4AudioProcessor::writeLinWeight(int band, float target, int num)
{
    float& now = linWeightNow[size_t(band)];
    const float step = (target - now) / float(num);
    float* ring = linWeight.data() + band * linWeightSize;
    for (int i = 0; i < num; ++i)
        ring[(linClock + juce::uint32(i)) & juce::uint32(linWeightSize - 1)] = now + step * float(i + 1);
    now = target;
}

// Solo: se oye justo la zona que la banda toca (en cortes, lo que se esta quitando)
LoboEQ4AudioProcessor::SoloShape LoboEQ4AudioProcessor::soloShape(int type, float q)
{
    if (type == 1 || type == 3) return { 4, 2, 1.0f }; // pasa graves de 24 dB/oct
    if (type == 2 || type == 4) return { 3, 2, 1.0f }; // pasa agudos de 24 dB/oct
    return { 6, 1, juce::jmax(0.7f, q) };
}

void LoboEQ4AudioProcessor::processSolo(juce::dsp::ProcessContextReplacing<float>& ctx)
{
    int b = activeSolo();
    if (b >= 0) lastSoloBand = b; else b = lastSoloBand; // sigue sonando durante el fundido
    if (b < 0 || b >= numBands) return;
    const auto& B = bp[size_t(b)];
    const auto shape = soloShape(int(B.type->load()), B.q->load());
    const float target = B.freq->load();
    if (soloMix == 0.0f || soloFreqBand != b) soloFreq = target;
    soloFreqBand = b;
    auto& block = ctx.getOutputBlock();
    const size_t total = block.getNumSamples();
    for (size_t at = 0; at < total; at += 16) // al arrastrar en Solo, el filtro se desliza sin escalones
    {
        const size_t n = juce::jmin<size_t>(16, total - at);
        soloFreq *= std::pow(target / soloFreq, 1.0f - std::exp(-float(n) / float(currentSampleRate * 0.012)));
        if (std::abs(soloFreq - target) < target * 1.0e-4f) soloFreq = target;
        auto part = block.getSubBlock(at, n);
        juce::dsp::ProcessContextReplacing<float> sub(part);
        for (int s = 0; s < 2; ++s)
        {
            if (at == 0 || soloFreq != target)
                *soloFilters[size_t(s)].state = makeStage(shape.type, shape.slope, shape.type == 6 ? 0 : s, currentSampleRate, soloFreq, shape.q, 0.0f);
            soloFilters[size_t(s)].process(sub);
        }
    }
    if (soloFreq == target)
        for (int s = 0; s < 2; ++s)
            *soloFilters[size_t(s)].state = makeStage(shape.type, shape.slope, shape.type == 6 ? 0 : s, currentSampleRate, soloFreq, shape.q, 0.0f);
}

void LoboEQ4AudioProcessor::processBands(juce::dsp::AudioBlock<float>& block)
{
    const int n = int(block.getNumSamples());
    for (int i = 0; i < numBands; ++i)
    {
        const auto& A = active[size_t(i)];
        if (!A.on) continue;
        const int place = A.place, stages = (A.type == 7) ? 2 : slopeIndexToStages(A.slope);
        const float from = mixFrom[size_t(i)], to = bandMix[size_t(i)];
        const bool fading = from < 1.0f || to < 1.0f;
        std::array<std::array<float, 64>, 2> dry;
        const int channels = juce::jmin(2, int(block.getNumChannels()));
        if (fading)
            for (int c = 0; c < channels; ++c) std::copy_n(block.getChannelPointer(size_t(c)), juce::jmin(n, 64), dry[size_t(c)].begin());
        auto run = [&](juce::dsp::AudioBlock<float> target)
        {
            juce::dsp::ProcessContextReplacing<float> ctx(target);
            for (int s = 0; s < stages; ++s) filters[size_t(i)][size_t(s)].process(ctx);
        };
        if (place == 0 || block.getNumChannels() < 2)
            run(block);
        else if (place > 2)
            run(block.getSingleChannelBlock(size_t(place - 3)));
        else
        {
            auto* l = block.getChannelPointer(0);
            auto* r = block.getChannelPointer(1);
            for (int k = 0; k < n; ++k) { const float m = (l[k] + r[k]) * 0.5f, d = (l[k] - r[k]) * 0.5f; l[k] = m; r[k] = d; }
            run(block.getSingleChannelBlock(size_t(place - 1)));
            for (int k = 0; k < n; ++k) { const float m = l[k], d = r[k]; l[k] = m + d; r[k] = m - d; }
        }
        if (fading)
            for (int c = 0; c < channels; ++c)
            {
                auto* d = block.getChannelPointer(size_t(c));
                for (int k = 0; k < juce::jmin(n, 64); ++k)
                {
                    const float m = from + (to - from) * float(k + 1) / float(n), wet = m * m * (3.0f - 2.0f * m);
                    d[k] = dry[size_t(c)][size_t(k)] + wet * (d[k] - dry[size_t(c)][size_t(k)]);
                }
            }
    }
}

void LoboEQ4AudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    auto mainBus = getBusBuffer(buffer, true, 0);
    if (mainBus.getNumChannels() == 0 || mainBus.getNumSamples() == 0)
        return;

    int totalSamples = mainBus.getNumSamples();
    bool isStereo = mainBus.getNumChannels() > 1;
    mono = !isStereo;
    if (hostPaused(totalSamples)) startOver();
    recentInput = juce::jmax(mainBus.getMagnitude(0, totalSamples), recentInput * std::exp(-float(totalSamples) / float(currentSampleRate * 0.05)));

    const int ringStart = ringPos;
    for (int i = 0; i < totalSamples; ++i)
    {
        const size_t at = size_t((ringStart + i) & (ringSize - 1));
        dryRing[0][at] = mainBus.getSample(0, i);
        dryRing[1][at] = mainBus.getSample(isStereo ? 1 : 0, i);
    }
    ringPos = (ringStart + totalSamples) & (ringSize - 1);

    juce::AudioBuffer<float> scBus;
    const juce::AudioBuffer<float>* scPtr = nullptr;
    if (getBusCount(true) > 1 && getBus(true, 1)->isEnabled() && getTotalNumInputChannels() > 2)
    {
        scBus = getBusBuffer(buffer, true, 1);
        if (scBus.getNumChannels() > 0 && scBus.getNumSamples() > 0)
        {
            scPtr = &scBus;
            scPeak.store(juce::jmax(scPeak.load(), scBus.getMagnitude(0, scBus.getNumSamples())));
        }
    }

    if (scPtr != nullptr) // cada banda oye su propia parte del sidechain
    {
        if (scBand.getNumSamples() < totalSamples) scBand.setSize(numBands * 2, totalSamples, false, false, true);
        for (int b = 0; b < numBands; ++b)
        {
            const auto& B = bp[size_t(b)];
            if (B.created->load() < 0.5f || B.bypassed->load() > 0.5f || B.sc->load() < 0.5f) continue;
            float* ch[2] = { scBand.getWritePointer(b * 2), scBand.getWritePointer(b * 2 + 1) };
            for (int c = 0; c < 2; ++c)
                std::copy_n(scBus.getReadPointer(juce::jmin(c, scBus.getNumChannels() - 1)), totalSamples, ch[c]);
            scFilters[size_t(b)].process(currentSampleRate, B.scLo->load(), B.scHi->load(), ch, 2, totalSamples);
        }
    }

    bool anySpectralActive = false;
    for (const auto& B : bp)
        anySpectralActive = anySpectralActive || (B.created->load() > 0.5f && B.bypassed->load() < 0.5f && B.spec->load() > 0.5f
                                                  && B.duck->load() < 0.5f
                                                  && int(B.type->load()) <= 2 && std::abs(B.dyn->load()) > 0.05f);

    if (pGlobalBypass->load() > 0.5f && bypassMix >= 1.0f)
        anySpectralActive = false; // apagado de verdad: ni analiza ni filtra

    int phaseMode = static_cast<int>(pPhaseMode->load());
    const int baseLat = latencyFor(phaseMode);
    if (phaseMode != lastPhaseMode) // sin restos de audio del modo anterior
    {
        lastPhaseMode = phaseMode;
        for (auto& band : filters) for (auto& f : band) f.reset();
        oversampler.reset();
        for (auto& b : linInBuf) b.fill(0.0f);
        if (phaseMode == 2) allocateLinear();
        linWeightNow.fill(0.0f);
        for (auto& k : filterKey) k.fill(-1.0f);
        linBufPos = 0;
        linKernelDirty = true;
        autoHold = baseLat + int(currentSampleRate * 0.05); // hasta que salga sonido del modo nuevo no se compara
    }
    if (getLatencySamples() != baseLat)
        setLatencySamples(baseLat); // solo depende del modo de fase: ni Spectral ni el sidechain la cambian

    {
        const bool natural = phaseMode == 1, linear = phaseMode == 2;
        activeFilterSampleRate = currentSampleRate * (natural ? 2.0 : 1.0);
        constexpr int subSize = 16; // ajustes suaves en los tres modos
        for (int offset = 0; offset < totalSamples; offset += subSize)
        {
            const int chunk = juce::jmin(subSize, totalSamples - offset);
            juce::AudioBuffer<float> mainSub(mainBus.getArrayOfWritePointers(), mainBus.getNumChannels(), offset, chunk);
            updateFilters(mainSub, scPtr != nullptr ? offset : -1, linear);
            if (linear)
            {
                processLinear(mainSub.getWritePointer(0), isStereo ? mainSub.getWritePointer(1) : nullptr, chunk);
                continue;
            }

            juce::dsp::AudioBlock<float> block(mainSub);
            if (natural)
            {
                // el oversampler siempre entrega dos canales: en mono, el segundo es memoria vieja
                auto up = oversampler.processSamplesUp(block).getSubsetChannelBlock(0, block.getNumChannels());
                processBands(up);
                oversampler.processSamplesDown(block);
            }
            else
                processBands(block);
        }
    }

    const float* specSide[2] = { nullptr, nullptr };
    if (scPtr != nullptr)
        for (int c = 0; c < 2; ++c)
        {
            specSide[c] = scBus.getReadPointer(juce::jmin(c, scBus.getNumChannels() - 1));
            if (baseLat == 0) continue;
            // el audio ya sale con la latencia del modo de fase: el sidechain debe llegar igual de tarde
            if (scLate.getNumSamples() < totalSamples) scLate.setSize(2, totalSamples, false, false, true);
            auto* late = scLate.getWritePointer(c);
            for (int i = 0; i < totalSamples; ++i)
            {
                scDelay[size_t(c)][size_t((scDelayPos + i) & (scDelaySize - 1))] = specSide[c][i];
                late[i] = scDelay[size_t(c)][size_t((scDelayPos + i + scDelaySize - baseLat) & (scDelaySize - 1))];
            }
            specSide[c] = late;
        }
    scDelayPos = (scDelayPos + totalSamples) & (scDelaySize - 1);
    runSpectral(mainBus.getWritePointer(0), isStereo ? mainBus.getWritePointer(1) : nullptr,
                specSide[0], specSide[1], totalSamples, anySpectralActive);

    // ----- Duck: baja todo el volumen, sin latencia; llega abajo en 1-2 ms
    const int extraLat = baseLat;
    {
        struct Duck { int band; float range, aC, rC, start; const float* l; const float* r; };
        std::array<Duck, numBands> list {};
        int count = 0;
        for (int b = 0; b < numBands; ++b)
        {
            const auto& B = bp[size_t(b)];
            if (scPtr != nullptr && B.created->load() > 0.5f && B.bypassed->load() < 0.5f && B.duck->load() > 0.5f
                && B.sc->load() > 0.5f && std::abs(B.dyn->load()) > 0.05f)
                list[size_t(count++)] = { b, B.dyn->load(),
                    std::exp(-1.0f / float(currentSampleRate * juce::jmax(0.00001f, B.atk->load() * 0.001f))),
                    std::exp(-1.0f / float(currentSampleRate * B.rel->load() * 0.001f)),
                    B.thrAuto->load() > 0.5f ? -48.0f : B.thr->load(), scBand.getReadPointer(b * 2), scBand.getReadPointer(b * 2 + 1) };
            else
                duckEnv[size_t(b)] = 0.0f;
        }
        const float smooth = 1.0f - std::exp(-1.0f / float(currentSampleRate * 0.0006));
        const int holdTime = int(currentSampleRate * 0.010);
        std::array<float, numBands> shown {};
        duckHeard = false;
        for (int i = 0; i < totalSamples; ++i)
        {
            float targetDb = 0.0f;
            for (int n = 0; n < count; ++n)
            {
                const auto& D = list[size_t(n)];
                const float rect = juce::jmax(std::abs(D.l[i]), std::abs(D.r[i]));
                float& env = duckEnv[size_t(D.band)];
                int& hold = duckHold[size_t(D.band)];
                if (rect > env) env = env * D.aC + rect * (1.0f - D.aC);
                if (rect >= env * 0.7f && rect > 1.0e-4f) hold = holdTime;
                else if (hold > 0) --hold;
                else if (rect < env) env = env * D.rC + rect * (1.0f - D.rC);
                const float amount = juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(env, -80.0f) - D.start) / 14.0f);
                targetDb += D.range * amount;
                shown[size_t(D.band)] = D.range * amount;
            }
            duckSmDb += smooth * (targetDb - duckSmDb);

            const size_t at = size_t((ringStart + i) & (ringSize - 1));
            duckRing[at] = duckSmDb;
            const float nowDb = duckRing[size_t((ringStart + i + ringSize - extraLat) & (ringSize - 1))];
            duckHeard = duckHeard || std::abs(nowDb) > 0.05f;
            if (std::abs(nowDb) > 0.001f)
            {
                const float g = juce::Decibels::decibelsToGain(juce::jlimit(-60.0f, 30.0f, nowDb), -100.0f);
                for (int c = 0; c < (isStereo ? 2 : 1); ++c)
                    mainBus.getWritePointer(c)[i] *= g;
            }
        }
        for (int n = 0; n < count; ++n)
            currentDynOffsetDb[size_t(list[size_t(n)].band)].store(shown[size_t(list[size_t(n)].band)]);
    }

    // ----- Solo: fundido de 15 ms entre la salida normal y la zona escuchada
    {
        const float target = activeSolo() >= 0 ? 1.0f : 0.0f;
        const float step = 1.0f / float(currentSampleRate * 0.015);
        const int latency = extraLat;
        activeFilterSampleRate = currentSampleRate;
        for (int off = 0; off < totalSamples; off += soloBuffer.getNumSamples())
        {
            const int n = juce::jmin(soloBuffer.getNumSamples(), totalSamples - off);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i)
                    soloBuffer.setSample(c, i, dryRing[size_t(c)][size_t((ringStart + off + i + ringSize - latency) & (ringSize - 1))]);
            if (target == 0.0f && soloMix == 0.0f) continue;
            juce::dsp::AudioBlock<float> soloBlock(soloBuffer.getArrayOfWritePointers(), 2, size_t(n));
            juce::dsp::ProcessContextReplacing<float> soloCtx(soloBlock);
            processSolo(soloCtx);
            soloPlace = isStereo ? int(bp[size_t(juce::jlimit(0, numBands - 1, lastSoloBand))].placement->load()) : 0;
            if (soloPlace > 0) // solo se oye el canal que la banda toca
            {
                auto* l = soloBuffer.getWritePointer(0);
                auto* r = soloBuffer.getWritePointer(1);
                for (int i = 0; i < n; ++i)
                {
                    const float x = channelView(soloPlace, l[i], r[i]);
                    l[i] = soloPlace == 4 ? 0.0f : x;
                    r[i] = soloPlace == 3 ? 0.0f : x;
                }
            }
            float mix = soloMix;
            for (int i = 0; i < n; ++i)
            {
                mix = target > mix ? juce::jmin(target, mix + step) : juce::jmax(target, mix - step);
                for (int c = 0; c < (isStereo ? 2 : 1); ++c)
                {
                    float& out = mainBus.getWritePointer(c)[off + i];
                    out += mix * (soloBuffer.getSample(c, i) - out);
                }
            }
            soloMix = mix;
        }
    }

    // Auto Gain: se congela en Solo y no pelea con Duck
    const bool autoGainOn = pAutoGain->load() > 0.5f;
    updateAutoGain(mainBus, ringStart, baseLat, soloMix != 0.0f || duckHeard);

    float outDb = pOutGain->load();
    float targetOutGain = ((outDb <= -95.0f) ? 0.0f : juce::Decibels::decibelsToGain(outDb)) * (autoGainOn ? autoGainEnv : 1.0f);
    outGainSmoothed.setTargetValue(targetOutGain);
    outGainSmoothed.applyGain(mainBus, totalSamples);

    // ----- Bypass general: fundido de 10 ms hacia el original, con el mismo retraso
    {
        const float target = pGlobalBypass->load() > 0.5f ? 1.0f : 0.0f;
        const float step = 1.0f / float(currentSampleRate * 0.010);
        if (target != 0.0f || bypassMix != 0.0f)
            for (int i = 0; i < totalSamples; ++i)
            {
                bypassMix = target > bypassMix ? juce::jmin(target, bypassMix + step) : juce::jmax(target, bypassMix - step);
                const size_t at = size_t((ringStart + i + ringSize - baseLat) & (ringSize - 1));
                for (int c = 0; c < (isStereo ? 2 : 1); ++c)
                {
                    float& out = mainBus.getWritePointer(c)[i];
                    out += bypassMix * (dryRing[size_t(c)][at] - out);
                }
            }
    }

    blendComeBack(mainBus, ringStart, baseLat);

    outPeakL.store(juce::jmax(outPeakL.load(), mainBus.getMagnitude(0, 0, totalSamples)));
    outPeakR.store(juce::jmax(outPeakR.load(), mainBus.getMagnitude(isStereo ? 1 : 0, 0, totalSamples)));

    const auto* chL = mainBus.getReadPointer(0);
    const auto* chR = isStereo ? mainBus.getReadPointer(1) : chL;
    // en Solo, el Side ya sale por los dos lados para poder oirlo
    const int view = viewPlace.load(std::memory_order_relaxed), postView = view == 2 && soloMix > 0.5f && soloPlace == 2 ? 0 : view;
    for (int i = 0; i < totalSamples; ++i)
    {
        // Pre y sidechain, con la misma latencia que la salida: los tres dibujos son el mismo instante de la cancion
        const size_t at = size_t((ringStart + i + ringSize - baseLat) & (ringSize - 1));
        preRing.push(channelView(view, dryRing[0][at], dryRing[1][at]));
        postRing.push(channelView(postView, chL[i], chR[i]));
        if (scPtr != nullptr) scRing.push(0.5f * (specSide[0][i] + specSide[1][i]));
    }
    publishSpectrum(chL, chR, totalSamples);
}

// Filtro K (ITU-R BS.1770): el oido casi no cuenta los subgraves, y el volumen automatico tampoco debe
void LoboEQ4AudioProcessor::Loudness::prepare(double sr)
{
    auto make = [sr](double f, double q, double vh, double vb, bool shelf) -> std::array<float, 6>
    {
        const double k = std::tan(juce::MathConstants<double>::pi * f / sr), a0 = 1.0 + k / q + k * k;
        const double b0 = shelf ? (vh + vb * k / q + k * k) / a0 : 1.0, b1 = shelf ? 2.0 * (k * k - vh) / a0 : -2.0,
                     b2 = shelf ? (vh - vb * k / q + k * k) / a0 : 1.0;
        return { float(b0), float(b1), float(b2), 1.0f, float(2.0 * (k * k - 1.0) / a0), float((1.0 - k / q + k * k) / a0) };
    };
    const double vh = std::pow(10.0, 3.999843853973347 / 20.0);
    coef[0] = make(1681.974450955533, 0.7071752369554196, vh, std::pow(vh, 0.4996667741545416), true);
    coef[1] = make(38.13547087602444, 0.5003270373238773, 1.0, 1.0, false);
}

void LoboEQ4AudioProcessor::Loudness::add(float l, float r) noexcept
{
    peak = juce::jmax(peak, std::abs(l), std::abs(r));
    sum[0] += double(0.5f * (l * l + r * r));
    float v[2] = { l, r };
    for (size_t s = 0; s < 2; ++s)
        for (size_t c = 0; c < 2; ++c)
        {
            const auto& k = coef[s];
            auto& z = state[s][c];
            const float x = v[c], y = k[0] * x + z[0];
            z[0] = k[1] * x - k[4] * y + z[1];
            z[1] = k[2] * x - k[5] * y;
            v[c] = y;
        }
    sum[1] += double(0.5f * (v[0] * v[0] + v[1] * v[1]));
}

void LoboEQ4AudioProcessor::updateAutoGain(const juce::AudioBuffer<float>& out, int ringStart, int latency, bool frozen)
{
    const int num = out.getNumSamples();
    const auto* l = out.getReadPointer(0);
    const auto* r = out.getReadPointer(out.getNumChannels() > 1 ? 1 : 0);
    autoIn.sum = autoOut.sum = {};
    autoIn.peak = autoOut.peak = 0.0f;
    for (int i = 0; i < num; ++i)
    {
        // la entrada se toma con el mismo retraso que la salida: antes, en Linear, cada arranque subia 12 dB
        const size_t at = size_t((ringStart + i + ringSize - latency) & (ringSize - 1));
        autoIn.add(dryRing[0][at], dryRing[1][at]);
        autoOut.add(l[i], r[i]);
    }
    autoHold = juce::jmax(0, autoHold - num);

    // al tocar el EQ se adapta rapido; despues promedia hasta 3 s para no bombear con la musica
    double setup = double(pGainScale->load());
    for (int b = 0; b < numBands; ++b)
        if (bandPlays(b))
        {
            const auto& B = bp[size_t(b)];
            const double key = double(b + 1);
            setup += key * (1.0 + double(B.freq->load()) * 0.013 + double(B.gain->load()) * 3.7 + double(B.q->load()) * 7.1 + double(B.dyn->load()) * 1.9
                            + double(B.type->load()) * 11.3 + double(B.slope->load()) * 17.9 + double(B.placement->load()) * 23.1 + double(B.spec->load()) * 31.7);
        }
    if (std::abs(setup - autoSetup) > 1.0e-6)
    {
        autoSetup = setup;
        autoAge = juce::jmin(autoAge, 0.3);
    }

    if (frozen || autoHold > 0 || autoIn.sum[0] / double(num) < 1.0e-6) return; // en silencio se queda como estaba
    const double time = double(num) / currentSampleRate;
    autoAge = juce::jmin(3.0, autoAge + time);
    const double a = 1.0 - std::exp(-time / juce::jmax(0.05, autoAge));
    double gain = 4.0;
    for (size_t k = 0; k < 2; ++k)
    {
        autoIn.mean[k]  += a * (autoIn.sum[k] / double(num) - autoIn.mean[k]);
        autoOut.mean[k] += a * (autoOut.sum[k] / double(num) - autoOut.mean[k]);
        gain = juce::jmin(gain, std::sqrt(autoIn.mean[k] / juce::jmax(1.0e-10, autoOut.mean[k]))); // manda la mas baja: nunca queda mas fuerte
    }
    for (auto* side : { &autoIn, &autoOut })
        side->held = juce::jmax(side->peak, side->held * float(std::exp(-time / 4.0)));
    if (gain > 1.0) // subir, solo mientras los picos no pasen de los originales
        gain = juce::jlimit(1.0, gain, double(autoIn.held / juce::jmax(1.0e-5f, autoOut.held)));
    autoGainEnv = float(juce::jmax(0.25, gain));
}

void LoboEQ4AudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    {
        const juce::ScopedLock lock(abLock);
        if (abUsed && abOther.isValid())
        {
            auto* ab = xml->createNewChildElement("LOBO_AB");
            ab->setAttribute("isB", abIsB);
            ab->addChildElement(abOther.createXml().release());
        }
    }
    copyXmlToBinary(*xml, destData);
}

void LoboEQ4AudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr || !xmlState->hasTagName(apvts.state.getType())) return;
    juce::ValueTree other;
    bool isB = false;
    if (auto* ab = xmlState->getChildByName("LOBO_AB"))
    {
        isB = ab->getBoolAttribute("isB");
        if (auto* tree = ab->getFirstChildElement()) other = juce::ValueTree::fromXml(*tree);
        xmlState->removeChildElement(ab, true);
    }
    apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
    const juce::ScopedLock lock(abLock);
    abOther = other;
    abUsed = other.isValid();
    abIsB = isB;
}

juce::AudioProcessorEditor* LoboEQ4AudioProcessor::createEditor()
{
    return new LoboEQ4AudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new LoboEQ4AudioProcessor();
}

// ---------------------------------------------------------------------------
// Dinamica espectral sin latencia. La FFT solo analiza; el audio pasa por campanas
// cada 1/8 de octava, por eso activarla o quitarla no produce chasquidos.
void LoboEQ4AudioProcessor::prepareSpectral()
{
    for (int n = 0; n < specFftSize; ++n)
        specHann[size_t(n)] = 0.5f * (1.0f - std::cos(2.0f * juce::MathConstants<float>::pi * float(n) / float(specFftSize)));
    for (auto& e : specEnv) e.fill(0.0f);
    for (auto& e : specGain) e.fill(0.0f);
    for (auto& t : specTarget) t.fill(0.0f);
    for (auto& k : specShapeKey) k.fill(-1.0f);
    specCells = {};
    specBlockPos = specWritePos = specHopCounter = 0;
    specBusy = false;

    auto makeZones = [this](SpecZones& zones, int size)
    {
        zones.weight.clear();
        for (int i = 0; i < numSpecPoints; ++i)
        {
            auto& z = zones.at[size_t(i)];
            z = {};
            const float pos = specPointFreq(i) * float(size) / float(currentSampleRate), half = pos * 0.0595f;
            if (pos + half >= float(size / 2 - 1)) { z.bin = -1; continue; }
            if (half > 1.5f)
            {
                z.bin = juce::jmax(1, int(std::ceil(pos - half)));
                z.offset = int(zones.weight.size());
                z.count = int(pos + half) - z.bin + 1;
                for (int k = 0; k < z.count; ++k)
                    zones.weight.push_back(0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (float(z.bin + k) - pos) / half));
                continue;
            }
            const float at = juce::jmax(1.0f, pos);
            z.bin = int(at);
            z.frac = at - float(z.bin);
        }
    };
    makeZones(specZones, specFftSize);
    makeZones(specZonesShort, specShortSize);
    for (auto& d : specData) d.fill({ 0.0f, 0.0f });
    for (auto& d : specShort) d.fill({ 0.0f, 0.0f });
    specLongTurn = false;

    const double sr = currentSampleRate, pi = juce::MathConstants<double>::pi;
    specCount = 0;
    while (specCount < numSpecPoints && double(specPointFreq(specCount)) < sr * 0.45) ++specCount;
    for (int i = 0; i < specCount; ++i)
    {
        const float g = float(std::tan(pi * double(specPointFreq(i)) / sr)), k = 1.0f / specQ;
        auto& c = specCoef[size_t(i)];
        c.a1 = 1.0f / (1.0f + g * (g + k));
        c.a2 = g * c.a1;
        c.a3 = g * c.a2;
    }

    // Lo que cada resonador aporta en cada punto; su inversa da los pesos exactos para una curva deseada
    const int n = specCount;
    std::vector<double> m(size_t(n * n * 2), 0.0);
    auto at = [&](int r, int c) -> double& { return m[size_t(r * n * 2 + c)]; };
    for (int r = 0; r < n; ++r)
    {
        for (int c = 0; c < n; ++c)
        {
            const double x = double(specQ) * (std::tan(pi * double(specPointFreq(r)) / sr) / std::tan(pi * double(specPointFreq(c)) / sr)
                                            - std::tan(pi * double(specPointFreq(c)) / sr) / std::tan(pi * double(specPointFreq(r)) / sr));
            at(r, c) = 1.0 / (1.0 + x * x) + (r == c ? 0.02 : 0.0);
        }
        at(r, n + r) = 1.0;
    }
    for (int p = 0; p < n; ++p) // Gauss-Jordan (matriz definida positiva)
    {
        const double inv = 1.0 / at(p, p);
        for (int c = 0; c < n * 2; ++c) at(p, c) *= inv;
        for (int r = 0; r < n; ++r)
            if (const double f = at(r, p); r != p && f != 0.0)
                for (int c = 0; c < n * 2; ++c) at(r, c) -= f * at(p, c);
    }
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c)
            specInverse[size_t(r)][size_t(c)] = float(at(r, n + c));
}

// Los resonadores son fijos y solo cambia, en rampa, cuanto se suma de cada uno al audio original.
// Asi mover la ganancia no los hace sonar por si mismos.
void LoboEQ4AudioProcessor::updateSpecCells()
{
    const float a = 1.0f - std::exp(-float(specBlock) / float(currentSampleRate * 0.006));
    specBusy = false;
    for (size_t p = 0; p < 5; ++p)
    {
        specPlaceOn[p] = false;
        for (int i = 0; i < specCount; ++i)
        {
            auto& cell = specCells[p][size_t(i)];
            const float target = specTarget[p][size_t(i)];
            if (!cell.on && std::abs(target) < 1.0e-4f) continue;
            if (std::abs(target) < 1.0e-4f && std::abs(cell.cur) < 1.0e-5f && std::abs(cell.mid) < 1.0e-5f) { cell = {}; continue; }
            cell.on = true;
            cell.mid += a * (target - cell.mid);
            const float next = cell.cur + a * (cell.mid - cell.cur);
            cell.step = (next - cell.cur) / float(specBlock);
            specPlaceOn[p] = true;
        }
        specBusy = specBusy || specPlaceOn[p];
    }
}

void LoboEQ4AudioProcessor::runSpectral(float* l, float* r, const float* sl, const float* sr, int num, bool active)
{
    if (!active)
        for (auto& t : specTarget) t.fill(0.0f);

    for (int done = 0; done < num;)
    {
        if (specBlockPos == 0 && (active || specBusy)) updateSpecCells();
        const int n = juce::jmin(num - done, specBlock - specBlockPos);
        float* x[2] = { l + done, r != nullptr ? r + done : nullptr };

        for (int i = 0; i < n; ++i)
        {
            const size_t at = size_t(specWritePos);
            specInRing[0][at] = x[0][i];
            specInRing[1][at] = x[1] != nullptr ? x[1][i] : x[0][i];
            specInRing[2][at] = sl != nullptr ? sl[done + i] : 0.0f;
            specInRing[3][at] = sr != nullptr ? sr[done + i] : 0.0f;
            specWritePos = (specWritePos + 1) & (specFftSize - 1);
        }

        if (specBusy)
        {
            const float k = 1.0f / specQ;
            auto run = [&](size_t p, float* data, int ch, bool last)
            {
                if (data == nullptr || !specPlaceOn[p]) return;
                std::array<float, specBlock> in, add {};
                std::copy(data, data + n, in.begin());
                // varios resonadores a la vez: mismo calculo, menos consumo
                using Vec = juce::dsp::SIMDRegister<float>;
                constexpr int lanes = int(Vec::SIMDNumElements);
                std::array<int, numSpecPoints> live {};
                int count = 0;
                for (int i = 0; i < specCount; ++i)
                    if (specCells[p][size_t(i)].on) live[size_t(count++)] = i;
                for (int first = 0; first < count; first += lanes)
                {
                    const int used = juce::jmin(lanes, count - first);
                    alignas(64) float a1[lanes] {}, a2[lanes] {}, a3[lanes] {}, z1[lanes] {}, z2[lanes] {}, w0[lanes] {}, dw0[lanes] {};
                    for (int q = 0; q < used; ++q)
                    {
                        const int i = live[size_t(first + q)];
                        const auto& c = specCells[p][size_t(i)];
                        const auto& co = specCoef[size_t(i)];
                        a1[q] = co.a1; a2[q] = co.a2; a3[q] = co.a3;
                        z1[q] = c.ic1[size_t(ch)]; z2[q] = c.ic2[size_t(ch)];
                        w0[q] = c.cur * k; dw0[q] = c.step * k;
                    }
                    const auto A1 = Vec::fromRawArray(a1), A2 = Vec::fromRawArray(a2), A3 = Vec::fromRawArray(a3), dw = Vec::fromRawArray(dw0);
                    auto s1 = Vec::fromRawArray(z1), s2 = Vec::fromRawArray(z2), w = Vec::fromRawArray(w0);
                    for (int t = 0; t < n; ++t)
                    {
                        const auto v3 = Vec::expand(in[size_t(t)]) - s2;
                        const auto v1 = A1 * s1 + A2 * v3;
                        const auto v2 = s2 + A2 * s1 + A3 * v3;
                        s1 = v1 + v1 - s1;
                        s2 = v2 + v2 - s2;
                        add[size_t(t)] += (w * v1).sum();
                        w += dw;
                    }
                    s1.copyToRawArray(z1);
                    s2.copyToRawArray(z2);
                    for (int q = 0; q < used; ++q)
                    {
                        auto& c = specCells[p][size_t(live[size_t(first + q)])];
                        c.ic1[size_t(ch)] = z1[q];
                        c.ic2[size_t(ch)] = z2[q];
                        if (last) c.cur += c.step * float(n);
                    }
                }
                for (int t = 0; t < n; ++t) data[t] += add[size_t(t)];
            };
            const bool stereo = x[1] != nullptr;
            run(0, x[0], 0, !stereo);
            run(0, x[1], 1, true);
            if (stereo && (specPlaceOn[1] || specPlaceOn[2]))
            {
                for (int t = 0; t < n; ++t)
                {
                    const float m = 0.5f * (x[0][t] + x[1][t]), d = 0.5f * (x[0][t] - x[1][t]);
                    x[0][t] = m; x[1][t] = d;
                }
                run(1, x[0], 0, true);
                run(2, x[1], 0, true);
                for (int t = 0; t < n; ++t)
                {
                    const float m = x[0][t], d = x[1][t];
                    x[0][t] = m + d; x[1][t] = m - d;
                }
            }
            run(3, x[0], 0, true);
            run(4, x[1], 0, true);
        }

        done += n;
        specBlockPos = (specBlockPos + n) % specBlock;
        specHopCounter += n;
        if (specHopCounter >= specHopSize) // specHopSize es multiplo de specBlock
        {
            specHopCounter = 0;
            if (active) processSpectralFrame(sl != nullptr);
            else
            {
                for (auto& e : specGain) e.fill(0.0f);
                specLongTurn = false; // al volver, empieza con un analisis completo
                for (auto& band : currentSpecSliceDb) for (auto& v : band) v.store(0.0f, std::memory_order_relaxed);
            }
        }
    }
}

// Cada zona de la banda se compara con su entorno y solo se toca lo que sobresale.
// Density alta = hoyos estrechos, solo lo que sobresale mucho; baja = zonas mas anchas.
void LoboEQ4AudioProcessor::processSpectralFrame(bool haveSC)
{
    bool scNeeded = false;
    for (const auto& B : bp) scNeeded = scNeeded || (B.sc->load() > 0.5f && B.spec->load() > 0.5f);
    // dos analisis: el largo distingue notas juntas; el corto detecta a tiempo los golpes y las eses
    specLongTurn = !specLongTurn;
    for (int c = 0; c < (haveSC && scNeeded ? 4 : 2); ++c)
    {
        const auto& ring = specInRing[size_t(c)];
        if (specLongTurn)
        {
            for (int n = 0; n < specFftSize; ++n)
                specWorkIn[size_t(n)] = { ring[size_t((specWritePos + n) & (specFftSize - 1))] * specHann[size_t(n)], 0.0f };
            specFFT.perform(specWorkIn.data(), specData[size_t(c)].data(), false);
        }
        for (int n = 0; n < specShortSize; ++n)
            specWorkIn[size_t(n)] = { ring[size_t((specWritePos + specFftSize - specShortSize + n) & (specFftSize - 1))]
                                      * specHann[size_t(n * (specFftSize / specShortSize))], 0.0f };
        specShortFFT.perform(specWorkIn.data(), specShort[size_t(c)].data(), false);
    }

    const float hopRate = float(currentSampleRate) / float(specHopSize);
    const float binHz = float(currentSampleRate) / float(specFftSize);
    std::array<SpecPoints, 5> sum {};

    for (int b = 0; b < numBands; ++b)
    {
        const auto& B = bp[size_t(b)];
        const int type = int(B.type->load()), place = juce::jlimit(0, 4, bandPlace(b));
        const float range = bandRange(b);
        SpecPoints g {};
        if (! (!bandPlays(b) || B.spec->load() < 0.5f
               || B.duck->load() > 0.5f
               || type > 2 || std::abs(range) <= 0.05f))
        {
            const std::array<float, 6> key { B.freq->load(), B.q->load(), float(type), B.slope->load(), bandGain(b), range };
            auto& shape = specShape[size_t(b)];
            if (key != specShapeKey[size_t(b)])
            {
                specShapeKey[size_t(b)] = key;
                std::array<double, numSpecPoints> ratio;
                ratio.fill(1.0);
                for (int st = 0; st < slopeIndexToStages(int(key[3])); ++st)
                {
                    const auto rest = analogStage(type, int(key[3]), st, key[1], key[4]);
                    const auto full = analogStage(type, int(key[3]), st, key[1], key[4] + range);
                    for (int i = 0; i < numSpecPoints; ++i)
                    {
                        const double x = double(specPointFreq(i)) / double(key[0]);
                        ratio[size_t(i)] *= analogPower(full, x) / analogPower(rest, x);
                    }
                }
                for (int i = 0; i < numSpecPoints; ++i) // sin las colas: actua solo dentro de la banda
                {
                    const float full = juce::jlimit(0.0f, 1.0f, float(10.0 * std::log10(ratio[size_t(i)])) / range);
                    const float t = juce::jmax(0.0f, (full - 0.12f) / 0.88f);
                    shape[size_t(i)] = t * t * (3.0f - 2.0f * t);
                }
            }

            const bool useSC = B.sc->load() > 0.5f && haveSC;
            const size_t src = useSC ? 2 : 0;
            // energia por bin, una sola vez y solo donde la banda escucha
            int first = numSpecPoints, final = -1;
            for (int i = 0; i < numSpecPoints; ++i)
                if (shape[size_t(i)] > 0.0f) { first = juce::jmin(first, i); final = i; }
            first = juce::jmax(0, first - 14);
            final = juce::jmin(numSpecPoints - 1, final + 14);
            auto energy = [&](const juce::dsp::Complex<float>* L, const juce::dsp::Complex<float>* R, int size, float* out)
            {
                const float scale = 16.0f / (float(size) * float(size)), binsPerHz = float(size) / float(currentSampleRate);
                const int from = juce::jmax(0, int(specPointFreq(juce::jmax(0, first)) * binsPerHz * 0.93f) - 1);
                const int to = juce::jmin(size / 2, int(specPointFreq(juce::jmax(0, final)) * binsPerHz * 1.07f) + 2);
                for (int k = from; k <= to; ++k)
                {
                    const float lr = L[k].real(), li = L[k].imag(), rr = R[k].real(), ri = R[k].imag();
                    float e = 0.0f;
                    if (place == 1)      e = 0.25f * ((lr + rr) * (lr + rr) + (li + ri) * (li + ri));
                    else if (place == 2) e = 0.25f * ((lr - rr) * (lr - rr) + (li - ri) * (li - ri));
                    else
                    {
                        const float a = lr * lr + li * li, c = rr * rr + ri * ri;
                        e = place == 3 ? a : place == 4 ? c : juce::jmax(a, c);
                    }
                    out[k] = e * scale;
                }
            };
            energy(specData[src].data(), specData[src + 1].data(), specFftSize, specPower.data());
            energy(specShort[src].data(), specShort[src + 1].data(), specShortSize, specPowerShort.data());
            // nivel de una zona de +-1/12 de octava, en dBFS de pico
            auto zone = [&](const SpecZones& zones, const float* power, int i)
            {
                const auto& z = zones.at[size_t(i)];
                if (z.count > 0) // energia media: con el bin mas alto, el aire y las eses hacian saltar los filtros
                {
                    float acc = 0.0f;
                    for (int k = 0; k < z.count; ++k) acc += power[z.bin + k] * zones.weight[size_t(z.offset + k)];
                    return std::sqrt(acc / 1.5f);
                }
                if (z.bin < 0) return 0.0f;
                const float a = std::sqrt(power[z.bin]), c = std::sqrt(power[z.bin + 1]); // en graves hay menos de un bin por punto
                return a + (c - a) * z.frac;
            };
            const float aC = std::exp(-1.0f / juce::jmax(0.01f, hopRate * B.atk->load() * 0.001f));
            const float rC = std::exp(-1.0f / juce::jmax(0.01f, hopRate * B.rel->load() * 0.001f));
            SpecPoints level {};
            for (int i = 0; i < numSpecPoints; ++i)
            {
                const float f = specPointFreq(i);
                if (i < first || i > final)
                {
                    level[size_t(i)] = -100.0f; // lejos de la banda no hace falta medir
                    specEnv[size_t(b)][size_t(i)] = 0.0f;
                    continue;
                }
                float m = zone(specZones, specPower.data(), i);
                if (f > 1400.0f) // el corto solo manda cuando algo entra de golpe
                    m = juce::jmax(m, zone(specZonesShort, specPowerShort.data(), i)
                                      * 0.75f * juce::jlimit(0.0f, 1.0f, std::log2(f / 1400.0f)));
                if (useSC) m *= ScFilter::weight(B.scLo->load(), B.scHi->load(), specPointFreq(i));
                float& e = specEnv[size_t(b)][size_t(i)];
                e = m > e ? e * aC + m * (1.0f - aC) : e * rC + m * (1.0f - rC);
                level[size_t(i)] = juce::Decibels::gainToDecibels(e, -100.0f);
            }

            const float d = B.density->load() * 0.01f;
            // cuanto debe sobresalir para empezar y cuanto mas para actuar por completo
            const float margin = 6.0f + 3.0f * d, span = 11.0f;
            const bool manual = B.thrAuto->load() < 0.5f;
            const float thr = B.thr->load();
            constexpr float perOct = float(specPerOct);
            SpecPoints raw {};
            for (int i = 0; i < numSpecPoints; ++i)
            {
                float awake = juce::jlimit(0.0f, 1.0f, (level[size_t(i)] + 84.0f) / 12.0f);
                if (manual) awake *= juce::jlimit(0.0f, 1.0f, (level[size_t(i)] - thr) / 6.0f + 0.5f);
                if (awake <= 0.0f) continue;
                const float f = specPointFreq(i);
                // el entorno abarca como minimo 6 bins a cada lado (graves)
                const int down = int(std::floor(perOct * std::log2(juce::jmax(10.0f, f - 6.0f * binHz) / 10.0f)));
                const int up = int(std::ceil(perOct * std::log2((f + 6.0f * binHz) / 10.0f)));
                const int lo = juce::jmax(0, juce::jmin(i - 9, down)), hi = juce::jmin(numSpecPoints - 1, juce::jmax(i + 9, up));
                float around = 0.0f;
                int used = 0;
                for (int n = lo; n <= hi; ++n)
                    if (std::abs(n - i) > 2) // el propio pico no cuenta como entorno
                    {
                        around += juce::jmax(-80.0f, level[size_t(n)]);
                        ++used;
                    }
                around /= float(juce::jmax(1, used));
                const float over = juce::jlimit(0.0f, 1.0f, (level[size_t(i)] - around - margin) / span);
                raw[size_t(i)] = awake * over * over * (3.0f - 2.0f * over);
            }
            const float reach = 0.25f + 3.2f * (1.0f - d) * (1.0f - d) * (1.0f - d);
            SpecPoints wide {};
            for (int i = 0; i < numSpecPoints; ++i)
                for (int o = -4; o <= 4; ++o)
                    if (const int j = i + o; j >= 0 && j < numSpecPoints)
                        wide[size_t(i)] = juce::jmax(wide[size_t(i)], raw[size_t(j)] * juce::jlimit(0.0f, 1.0f, 1.0f - float(std::abs(o)) / (reach + 0.5f)));
            const float up = 1.0f - std::exp(-1.0f / (hopRate * 0.006f)), down = 1.0f - std::exp(-1.0f / (hopRate * 0.050f));
            for (int i = 0; i < numSpecPoints; ++i)
            {
                // curva continua entre zonas vecinas (un hoyo solo mide 1/6 de octava): sin picos aislados que suenen como silbidos
                auto w = [&](int o) { return wide[size_t(juce::jlimit(0, numSpecPoints - 1, i + o))]; };
                const float soft = juce::jmin(1.0f, 0.7f * w(0) + 0.35f * (w(-1) + w(1)) + 0.08f * (w(-2) + w(2)));
                const float want = range * shape[size_t(i)] * soft;
                float& now = specGain[size_t(b)][size_t(i)];
                now += (std::abs(want) > std::abs(now) ? up : down) * (want - now);
                g[size_t(i)] = now;
                sum[size_t(place)][size_t(i)] += now;
            }
        }
        else
            specGain[size_t(b)].fill(0.0f);
        for (int sl = 0; sl < numSpecSlices; ++sl)
        {
            const float f = 10.0f * std::pow(2000.0f, float(sl) / float(numSpecSlices - 1));
            const float pos = juce::jlimit(0.0f, float(numSpecPoints - 1) - 0.001f, float(specPerOct) * std::log2(f / 10.0f));
            const int i = int(pos);
            currentSpecSliceDb[size_t(b)][size_t(sl)].store(g[size_t(i)] + (g[size_t(i) + 1] - g[size_t(i)]) * (pos - float(i)),
                                                            std::memory_order_relaxed);
        }
    }

    for (size_t p = 0; p < 5; ++p)
    {
        SpecPoints lin {};
        bool any = false;
        for (int i = 0; i < specCount; ++i)
        {
            const float db = juce::jlimit(-30.0f, 30.0f, sum[p][size_t(i)]);
            lin[size_t(i)] = juce::Decibels::decibelsToGain(db) - 1.0f;
            any = any || std::abs(db) > 0.01f;
        }
        for (int i = 0; i < specCount; ++i)
        {
            float acc = 0.0f;
            if (any)
                for (int j = 0; j < specCount; ++j) acc += specInverse[size_t(i)][size_t(j)] * lin[size_t(j)];
            specTarget[p][size_t(i)] = std::abs(acc) < 0.0008f ? 0.0f : acc; // aportes inaudibles: apagados
        }
    }
}
