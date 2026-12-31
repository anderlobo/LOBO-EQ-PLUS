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
    pAutoGain     = apvts.getRawParameterValue("auto_gain");
    pOutGain      = apvts.getRawParameterValue("output_gain");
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
    }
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

juce::AudioProcessorValueTreeState::ParameterLayout LoboEQ4AudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        "output_gain", "Output Gain",
        juce::NormalisableRange<float>(-96.0f, 24.0f, 0.1f, 2.5f), 0.0f));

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
                [](float v, int) { return juce::String(v, v < 1000.0f ? 1 : 0); })));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "gain", "B" + juce::String(i + 1) + " Gain",
            juce::NormalisableRange<float>(-30.0f, 30.0f, 0.05f), 0.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "q", "B" + juce::String(i + 1) + " Q",
            juce::NormalisableRange<float>(0.1f, 18.0f, 0.01f, 0.4f), 1.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "dyn", "B" + juce::String(i + 1) + " Dyn",
            juce::NormalisableRange<float>(-30.0f, 30.0f, 0.05f), 0.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "atk", "B" + juce::String(i + 1) + " Atk",
            juce::NormalisableRange<float>(0.0f, 200.0f, 0.05f, 0.4f), 5.0f));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            p + "rel", "B" + juce::String(i + 1) + " Rel",
            juce::NormalisableRange<float>(5.0f, 1000.0f, 1.0f, 0.4f), 80.0f));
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
        detectorFilters[i].prepare({ currentSampleRate, juce::uint32(juce::jmax(64, samplesPerBlock)), 1 });
        envState[i] = 0.0f;
        currentDynOffsetDb[i].store(0.0f);
    }

    oversampler.initProcessing(size_t(juce::jmax(64, samplesPerBlock)));
    oversampler.reset();
    detectorBuffer.setSize(1, juce::jmax(64, samplesPerBlock));
    outGainSmoothed.reset(currentSampleRate, 0.02);
    autoGainEnv = 1.0f;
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
        lookBuf[size_t(c)].fill(0.0f);
        linOutBuf[size_t(c)].fill(0.0f);
        linOverlap[size_t(c)].fill(0.0f);
    }
    specWritePos = 0;
    lookPos = 0;
    smF.fill(0.0f);
    specHopCounter = 0;
    dynFade.fill(1.0f);
    prepareSpectral();
    linKernelDirty = true;
    updateLinearPhaseKernels(true);
}

void LoboEQ4AudioProcessor::updateLinearPhaseKernels(bool force)
{
    bool changed = force || linKernelDirty;
    for (int b = 0; b < numBands; ++b)
    {
        const auto& B = bp[size_t(b)];
        const BandSnap now { B.freq->load(), B.gain->load() + currentDynOffsetDb[size_t(b)].load(), B.q->load(), 0.0f,
                             int(B.type->load()), int(B.slope->load()), int(B.placement->load()),
                             B.created->load() > 0.5f, B.bypassed->load() > 0.5f };
        auto& S = prevLinSnap[size_t(b)];
        if (S.cr != now.cr || S.by != now.by || S.t != now.t || S.s != now.s || S.pl != now.pl ||
            std::abs(S.f - now.f) > 0.05f || std::abs(S.g - now.g) > 0.03f || std::abs(S.q - now.q) > 0.005f)
        {
            changed = true;
            S = now;
        }
    }
    if (!changed) return;
    linKernelDirty = false;

    constexpr int half = linFftSize / 2;
    for (auto& m : linMag) m.fill(1.0f);
    for (const auto& S : prevLinSnap)
    {
        if (!S.cr || S.by) continue;
        const int stages = (S.t == 7) ? 2 : slopeIndexToStages(S.s);
        for (int s = 0; s < stages; ++s)
        {
            const auto k6 = makeStage(S.t, S.s, s, currentSampleRate, S.f, S.q, juce::jlimit(-30.0f, 30.0f, S.g));
            for (int k = 0; k <= half; ++k)
            {
                const double w = juce::MathConstants<double>::twoPi * k / linFftSize;
                const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
                const auto num = double(k6[0]) + double(k6[1]) * z1 + double(k6[2]) * z2;
                const auto den = double(k6[3]) + double(k6[4]) * z1 + double(k6[5]) * z2;
                linMag[size_t(juce::jlimit(0, 4, S.pl))][size_t(k)] *= float(std::abs(num) / std::abs(den));
            }
        }
    }

    for (int path = 0; path < 4; ++path)
    {
        const bool left = path < 2, same = (path == 0 || path == 3);
        linWorkIn.fill({ 0.0f, 0.0f });
        for (int k = 0; k <= half; ++k)
        {
            const size_t u = size_t(k);
            const float ms = 0.5f * (linMag[1][u] + (same ? linMag[2][u] : -linMag[2][u]));
            const float v = ms * linMag[0][u] * linMag[left ? 3 : 4][u];
            linWorkIn[u] = { v, 0.0f };
            if (k > 0 && k < half)
                linWorkIn[size_t(linFftSize - k)] = { v, 0.0f };
        }
        linFFT.perform(linWorkIn.data(), linWorkOut.data(), true);
        linWorkIn.fill({ 0.0f, 0.0f });
        for (int n = 0; n < linFirLen; ++n)
        {
            const int src = (n - linHalfFir + linFftSize) & (linFftSize - 1);
            const float win = 0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * float(n) / float(linFirLen - 1));
            linWorkIn[size_t(n)] = { linWorkOut[size_t(src)].real() * win, 0.0f };
        }
        linFFT.perform(linWorkIn.data(), linKernelFreq[size_t(path)].data(), false);
    }
}

void LoboEQ4AudioProcessor::releaseResources() {}

void LoboEQ4AudioProcessor::updateFilters(const juce::AudioBuffer<float>& mainBus, const juce::AudioBuffer<float>* scBus)
{
    int numSamples = mainBus.getNumSamples();
    bool scValid = (scBus != nullptr && scBus->getNumChannels() > 0 && scBus->getNumSamples() >= numSamples);

    for (int i = 0; i < numBands; ++i)
    {
        const auto& B = bp[size_t(i)];
        bool created  = B.created->load() > 0.5f;
        bool bypassed = B.bypassed->load() > 0.5f;

        if (!created || bypassed)
        {
            currentDynOffsetDb[i].store(0.0f);
            smF[size_t(i)] = 0.0f;
            continue;
        }

        float freq     = B.freq->load();
        float safeFreq = freq; // makeStage admite frecuencias por encima de Nyquist
        float gainDb   = B.gain->load();
        float q        = B.q->load();
        float dynRange = B.dyn->load();
        float atkMs    = B.atk->load();
        float relMs    = B.rel->load();
        float density  = B.density->load();
        bool useSC     = B.sc->load() > 0.5f;
        int type       = static_cast<int>(B.type->load());
        int slopeIdx   = static_cast<int>(B.slope->load());
        int numStages  = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);

        {
            const size_t k = size_t(i);
            const float a = smF[k] > 0.0f ? 1.0f - std::exp(-float(numSamples) / float(currentSampleRate * 0.015)) : 1.0f;
            smF[k] = a >= 1.0f ? safeFreq : smF[k] * std::pow(safeFreq / smF[k], a);
            smG[k] += a * (gainDb - smG[k]);
            smQ[k] += a * (q - smQ[k]);
            safeFreq = smF[k]; gainDb = smG[k]; q = smQ[k];
        }

        float atkC = std::exp(-1.0f / float(currentSampleRate * (atkMs * 0.001f)));
        float relC = std::exp(-1.0f / float(currentSampleRate * (relMs * 0.001f)));
        bool usingExternalSC = (useSC && scValid);
        const auto& detSrc = usingExternalSC ? *scBus : mainBus;

        float dynOffset = 0.0f;
        const bool ducking = usingExternalSC && B.duck->load() > 0.5f;
        bool isSpectralMode = ducking || (B.spec->load() > 0.5f && type <= 2);
        juce::ignoreUnused(density);
        if (std::abs(dynRange) > 0.05f && (!isSpectralMode || dynFade[size_t(i)] > 0.001f))
        {
            auto* detW = detectorBuffer.getWritePointer(0);
            const auto* dL = detSrc.getReadPointer(0);
            if (detSrc.getNumChannels() > 1)
            {
                const auto* dR = detSrc.getReadPointer(1);
                for (int s = 0; s < numSamples; ++s)
                    detW[s] = (dL[s] + dR[s]) * 0.5f;
            }
            else
            {
                std::copy(dL, dL + numSamples, detW);
            }

            if (!usingExternalSC)
            {
                float detQ = juce::jlimit(0.5f, 16.0f, q * 1.5f);
                *detectorFilters[i].coefficients = juce::dsp::IIR::ArrayCoefficients<float>::makeBandPass(
                    currentSampleRate, juce::jmin(safeFreq, float(currentSampleRate) * 0.45f), detQ);
                juce::dsp::AudioBlock<float> detBlock(detectorBuffer.getArrayOfWritePointers(), 1, size_t(numSamples));
                juce::dsp::ProcessContextReplacing<float> detCtx(detBlock);
                detectorFilters[i].process(detCtx);
            }

            const float* detData = detectorBuffer.getReadPointer(0);
            float env = envState[size_t(i)], peakEnv = 0.0f;
            const int holdTime = usingExternalSC ? lookLen : 0;
            for (int s = 0; s < numSamples; ++s)
            {
                const float rect = std::abs(detData[s]);
                if (rect > env)
                    env = env * atkC + rect * (1.0f - atkC);
                if (rect >= env * 0.7f && rect > 1.0e-4f)
                    holdLeft[size_t(i)] = holdTime; // aguanta hasta que sale el audio retrasado
                else if (holdLeft[size_t(i)] > 0)
                    --holdLeft[size_t(i)];
                else if (rect < env)
                    env = env * relC + rect * (1.0f - relC);
                peakEnv = juce::jmax(peakEnv, env);
            }
            envState[size_t(i)] = env;

            const float envDb = juce::Decibels::gainToDecibels(peakEnv, -60.0f);
            const float threshDb = usingExternalSC ? -48.0f : -34.0f;
            const float spanDb = usingExternalSC ? 14.0f : 18.0f;
            dynOffset = dynRange * juce::jlimit(0.0f, 1.0f, (envDb - threshDb) / spanDb);
            if (usingExternalSC) // rampa de 1.5 ms: sin clic y lista antes del golpe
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
        float modFreq = safeFreq;
        if (type == 3) modFreq = safeFreq * std::pow(2.0f, -dynOffset / 6.0f);
        if (type == 4) modFreq = safeFreq * std::pow(2.0f,  dynOffset / 6.0f);

        for (int s = 0; s < numStages; ++s)
            *filters[i][size_t(s)].state = makeStage(type, slopeIdx, s, activeFilterSampleRate, modFreq, q, totalGainDb);
    }
}

// Solo: se oye justo la zona que la banda toca (en cortes, lo que se esta quitando)
void LoboEQ4AudioProcessor::processSolo(juce::dsp::ProcessContextReplacing<float>& ctx)
{
    using AC = juce::dsp::IIR::ArrayCoefficients<float>;
    int b = soloBand.load();
    if (b >= 0) lastSoloBand = b; else b = lastSoloBand; // sigue sonando durante el fundido
    if (b < 0 || b >= numBands) return;
    const auto& B = bp[size_t(b)];
    const int type = int(B.type->load());
    const float f = juce::jlimit(10.0f, float(activeFilterSampleRate) * 0.45f, B.freq->load());
    const float q = juce::jmax(0.7f, B.q->load());
    for (int s = 0; s < 2; ++s)
    {
        const float bw = s == 0 ? 0.5412f : 1.3066f;
        if (type == 1 || type == 3)      *soloFilters[size_t(s)].state = AC::makeLowPass(activeFilterSampleRate, f, bw);
        else if (type == 2 || type == 4) *soloFilters[size_t(s)].state = AC::makeHighPass(activeFilterSampleRate, f, bw);
        else                             *soloFilters[size_t(s)].state = AC::makeBandPass(activeFilterSampleRate, f, q);
        soloFilters[size_t(s)].process(ctx);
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

    bool needLook = false;
    for (int b = 0; b < numBands; ++b)
    {
        const auto& B = bp[size_t(b)];
        needLook = needLook || (B.created->load() > 0.5f && B.bypassed->load() < 0.5f
                                && B.sc->load() > 0.5f && getTotalNumInputChannels() > 2 && std::abs(B.dyn->load()) > 0.05f);
    }
    const int wanted = needLook ? juce::jmin(lookSize - 1, int(currentSampleRate * 0.010)) : 0;
    if (wanted != lookLen)
    {
        lookLen = wanted;
        for (auto& l : lookBuf) l.fill(0.0f);
    }
    const auto* preL = mainBus.getReadPointer(0);
    const auto* preR = isStereo ? mainBus.getReadPointer(1) : preL;
    float preRmsSq = 0.0f;
    for (int i = 0; i < totalSamples; ++i)
    {
        float mono = (preL[i] + preR[i]) * 0.5f;
        preRmsSq += mono * mono;
        preRing.push(mono);
    }

    const int ringStart = ringPos;
    for (int i = 0; i < totalSamples; ++i)
    {
        const size_t at = size_t((ringStart + i) & (ringSize - 1));
        dryRing[0][at] = mainBus.getSample(0, i);
        dryRing[1][at] = mainBus.getSample(isStereo ? 1 : 0, i);
    }
    ringPos = (ringStart + totalSamples) & (ringSize - 1);

    if (lookLen > 0) // el detector oye el sidechain antes de que salga el audio
    {
        for (int i = 0; i < totalSamples; ++i)
        {
            for (int c = 0; c < (isStereo ? 2 : 1); ++c)
            {
                auto* w = mainBus.getWritePointer(c);
                lookBuf[size_t(c)][size_t(lookPos)] = w[i];
                w[i] = lookBuf[size_t(c)][size_t((lookPos + lookSize - lookLen) % lookSize)];
            }
            lookPos = (lookPos + 1) % lookSize;
        }
    }
    if (pGlobalBypass->load() > 0.5f)
        return;

    juce::AudioBuffer<float> scBus;
    const juce::AudioBuffer<float>* scPtr = nullptr;
    if (getBusCount(true) > 1 && getBus(true, 1)->isEnabled() && getTotalNumInputChannels() > 2)
    {
        scBus = getBusBuffer(buffer, true, 1);
        if (scBus.getNumChannels() > 0 && scBus.getNumSamples() > 0)
        {
            scPtr = &scBus;
            const auto* scL = scBus.getReadPointer(0);
            const auto* scR = scBus.getNumChannels() > 1 ? scBus.getReadPointer(1) : scL;
            scPeak.store(juce::jmax(scPeak.load(), scBus.getMagnitude(0, scBus.getNumSamples())));
            for (int i = 0; i < scBus.getNumSamples(); ++i)
            {
                scRing.push((scL[i] + scR[i]) * 0.5f);
        }
    }
    }

    bool anySpectralActive = false;
    for (const auto& B : bp)
        anySpectralActive = anySpectralActive || (B.created->load() > 0.5f && B.bypassed->load() < 0.5f && B.spec->load() > 0.5f
                                                  && ! (B.duck->load() > 0.5f && B.sc->load() > 0.5f && scPtr != nullptr)
                                                  && int(B.type->load()) <= 2 && std::abs(B.dyn->load()) > 0.05f);

    int phaseMode = static_cast<int>(pPhaseMode->load());
    int baseLat = (phaseMode == 2 ? (linHopSize + linHalfFir) : (phaseMode == 1 ? int(oversampler.getLatencyInSamples()) : 0));
    setLatencySamples(baseLat + lookLen); // Spectral no anade latencia: activarlo no corta el audio

    if (phaseMode == 2)
    {
        activeFilterSampleRate = currentSampleRate;
        updateFilters(mainBus, scPtr);

        auto* wL = mainBus.getWritePointer(0);
        auto* wR = isStereo ? mainBus.getWritePointer(1) : nullptr;
        for (int i = 0; i < totalSamples; ++i)
        {
            const size_t at = size_t(linBufPos);
            linInBuf[0][at] = wL[i];
            linInBuf[1][at] = wR ? wR[i] : wL[i];
            wL[i] = linOutBuf[0][at];
            if (wR) wR[i] = linOutBuf[1][at];

            if (++linBufPos >= linHopSize)
            {
                linBufPos = 0;
                updateLinearPhaseKernels(false);
                auto forward = [&](int c, std::array<juce::dsp::Complex<float>, linFftSize>& dest)
                {
                    linWorkIn.fill({ 0.0f, 0.0f });
                    for (int n = 0; n < linHopSize; ++n)
                        linWorkIn[size_t(n)] = { linInBuf[size_t(c)][size_t(n)], 0.0f };
                    linFFT.perform(linWorkIn.data(), dest.data(), false);
                };
                forward(0, linSpecL);
                forward(1, linSpecR);
                for (int c = 0; c < 2; ++c)
                {
                    for (int k = 0; k < linFftSize; ++k)
                        linWorkOut[size_t(k)] = linSpecL[size_t(k)] * linKernelFreq[size_t(c * 2)][size_t(k)]
                                              + linSpecR[size_t(k)] * linKernelFreq[size_t(c * 2 + 1)][size_t(k)];
                    linFFT.perform(linWorkOut.data(), linWorkIn.data(), true);
                    for (int n = 0; n < linHopSize; ++n)
                    {
                        linOutBuf[size_t(c)][size_t(n)] = linWorkIn[size_t(n)].real() + linOverlap[size_t(c)][size_t(n)];
                        linOverlap[size_t(c)][size_t(n)] = linWorkIn[size_t(n + linHopSize)].real();
                    }
                }
            }
        }
    }
    else if (phaseMode == 1)
    {
        activeFilterSampleRate = currentSampleRate * 2.0;
        updateFilters(mainBus, scPtr);
        juce::dsp::AudioBlock<float> fullBlock(mainBus);
        auto osBlock = oversampler.processSamplesUp(fullBlock);
        juce::dsp::ProcessContextReplacing<float> osCtx(osBlock);
        
        {
            int osN = int(osBlock.getNumSamples());
            for (int i = 0; i < numBands; ++i)
            {
                const auto& B = bp[size_t(i)];
                if (B.created->load() > 0.5f && B.bypassed->load() < 0.5f)
                {
                    int type = static_cast<int>(B.type->load());
                    int slopeIdx = static_cast<int>(B.slope->load());
                    int numStages = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);
                    int place = static_cast<int>(B.placement->load());
                    if (place == 0 || osBlock.getNumChannels() < 2)
                    {
                        for (int s = 0; s < numStages; ++s)
                            filters[i][size_t(s)].process(osCtx);
                    }
                    else if (place == 1 || place == 2)
                    {
                        auto* l = osBlock.getChannelPointer(0);
                        auto* r = osBlock.getChannelPointer(1);
                        for (int k = 0; k < osN; ++k) { float m = (l[k] + r[k]) * 0.5f, s = (l[k] - r[k]) * 0.5f; l[k] = m; r[k] = s; }
                        auto chBlock = osBlock.getSingleChannelBlock(size_t(place == 1 ? 0 : 1));
                        juce::dsp::ProcessContextReplacing<float> chCtx(chBlock);
                        for (int s = 0; s < numStages; ++s) filters[i][size_t(s)].process(chCtx);
                        for (int k = 0; k < osN; ++k) { float m = l[k], s = r[k]; l[k] = m + s; r[k] = m - s; }
                    }
                    else
                    {
                        auto chBlock = osBlock.getSingleChannelBlock(size_t(place == 3 ? 0 : 1));
                        juce::dsp::ProcessContextReplacing<float> chCtx(chBlock);
                        for (int s = 0; s < numStages; ++s) filters[i][size_t(s)].process(chCtx);
                    }
                }
            }
        }
        oversampler.processSamplesDown(fullBlock);
    }
    else
    {
        activeFilterSampleRate = currentSampleRate;
        constexpr int subSize = 16;
        for (int offset = 0; offset < totalSamples; offset += subSize)
        {
            int chunk = juce::jmin(subSize, totalSamples - offset);
            juce::AudioBuffer<float> mainSub(mainBus.getArrayOfWritePointers(), mainBus.getNumChannels(), offset, chunk);
            juce::AudioBuffer<float> scSub;
            const juce::AudioBuffer<float>* scSubPtr = nullptr;
            if (scPtr != nullptr)
            {
                scSub.setDataToReferTo(scBus.getArrayOfWritePointers(), scBus.getNumChannels(), offset, chunk);
                scSubPtr = &scSub;
            }

            updateFilters(mainSub, scSubPtr);

            juce::dsp::AudioBlock<float> block(mainSub);
            juce::dsp::ProcessContextReplacing<float> context(block);

            
            {
                for (int i = 0; i < numBands; ++i)
                {
                    const auto& B = bp[size_t(i)];
                    if (B.created->load() > 0.5f && B.bypassed->load() < 0.5f)
                    {
                        int type = static_cast<int>(B.type->load());
                        int slopeIdx = static_cast<int>(B.slope->load());
                        int numStages = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);
                        int place = static_cast<int>(B.placement->load());
                        if (place == 0 || mainSub.getNumChannels() < 2)
                        {
                            for (int s = 0; s < numStages; ++s)
                                filters[i][size_t(s)].process(context);
                        }
                        else if (place == 1 || place == 2)
                        {
                            auto* l = mainSub.getWritePointer(0);
                            auto* r = mainSub.getWritePointer(1);
                            for (int k = 0; k < chunk; ++k)
                            {
                                float m = (l[k] + r[k]) * 0.5f;
                                float s = (l[k] - r[k]) * 0.5f;
                                l[k] = m; r[k] = s;
                            }
                            int ch = (place == 1) ? 0 : 1;
                            auto chBlock = block.getSingleChannelBlock(size_t(ch));
                            juce::dsp::ProcessContextReplacing<float> chCtx(chBlock);
                            for (int s = 0; s < numStages; ++s)
                                filters[i][size_t(s)].process(chCtx);
                            for (int k = 0; k < chunk; ++k)
                            {
                                float m = l[k], s = r[k];
                                l[k] = m + s; r[k] = m - s;
                            }
                        }
                        else
                        {
                            int ch = (place == 3) ? 0 : 1;
                            auto chBlock = block.getSingleChannelBlock(size_t(ch));
                            juce::dsp::ProcessContextReplacing<float> chCtx(chBlock);
                            for (int s = 0; s < numStages; ++s)
                                filters[i][size_t(s)].process(chCtx);
                        }
                    }
                }
            }
        }
    }

    runSpectral(mainBus.getWritePointer(0), isStereo ? mainBus.getWritePointer(1) : nullptr,
                scPtr != nullptr ? scBus.getReadPointer(0) : nullptr,
                scPtr != nullptr ? scBus.getReadPointer(scBus.getNumChannels() > 1 ? 1 : 0) : nullptr,
                totalSamples, anySpectralActive);

    // ----- Duck: baja todo el volumen, con 10 ms de anticipacion, asi no escapa el primer golpe
    const int extraLat = baseLat;
    {
        struct Duck { int band; float range, aC, rC; };
        std::array<Duck, numBands> list {};
        int count = 0;
        for (int b = 0; b < numBands; ++b)
        {
            const auto& B = bp[size_t(b)];
            if (scPtr != nullptr && B.created->load() > 0.5f && B.bypassed->load() < 0.5f && B.duck->load() > 0.5f
                && B.sc->load() > 0.5f && std::abs(B.dyn->load()) > 0.05f)
                list[size_t(count++)] = { b, B.dyn->load(),
                    std::exp(-1.0f / float(currentSampleRate * juce::jmax(0.00001f, B.atk->load() * 0.001f))),
                    std::exp(-1.0f / float(currentSampleRate * B.rel->load() * 0.001f)) };
            else
                duckEnv[size_t(b)] = 0.0f;
        }
        const float smooth = 1.0f - std::exp(-1.0f / float(currentSampleRate * 0.0012));
        const float* sL = scPtr != nullptr ? scBus.getReadPointer(0) : nullptr;
        const float* sR = scPtr != nullptr ? scBus.getReadPointer(scBus.getNumChannels() > 1 ? 1 : 0) : nullptr;
        std::array<float, numBands> shown {};
        for (int i = 0; i < totalSamples; ++i)
        {
            float targetDb = 0.0f;
            const float rect = sL != nullptr ? juce::jmax(std::abs(sL[i]), std::abs(sR[i])) : 0.0f;
            for (int n = 0; n < count; ++n)
            {
                const auto& D = list[size_t(n)];
                float& env = duckEnv[size_t(D.band)];
                int& hold = duckHold[size_t(D.band)];
                if (rect > env) env = env * D.aC + rect * (1.0f - D.aC);
                if (rect >= env * 0.7f && rect > 1.0e-4f) hold = lookLen;
                else if (hold > 0) --hold;
                else if (rect < env) env = env * D.rC + rect * (1.0f - D.rC);
                const float amount = juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(env, -80.0f) + 48.0f) / 14.0f);
                targetDb += D.range * amount;
                shown[size_t(D.band)] = D.range * amount;
            }
            duckSmDb += smooth * (targetDb - duckSmDb);

            const size_t at = size_t((ringStart + i) & (ringSize - 1));
            duckRing[at] = duckSmDb;
            const float nowDb = duckRing[size_t((ringStart + i + ringSize - extraLat) & (ringSize - 1))];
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
        const float target = soloBand.load() >= 0 ? 1.0f : 0.0f;
        const float step = 1.0f / float(currentSampleRate * 0.015);
        const int latency = lookLen + extraLat;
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

    bool autoGainOn = pAutoGain->load() > 0.5f;
    if (autoGainOn && preRmsSq > 1e-8f)
    {
        float postRmsSq = 0.0f;
        const auto* postL = mainBus.getReadPointer(0);
        const auto* postR = isStereo ? mainBus.getReadPointer(1) : postL;
        for (int i = 0; i < totalSamples; ++i)
        {
            float m = (postL[i] + postR[i]) * 0.5f;
            postRmsSq += m * m;
        }
        float ratio = (postRmsSq > 1e-8f) ? juce::jlimit(0.25f, 4.0f, std::sqrt(preRmsSq / postRmsSq)) : 1.0f;
        autoGainEnv = autoGainEnv * 0.92f + ratio * 0.08f;
    }
    else
    {
        autoGainEnv = autoGainEnv * 0.92f + 0.08f;
    }

    float outDb = pOutGain->load();
    float targetOutGain = ((outDb <= -95.0f) ? 0.0f : juce::Decibels::decibelsToGain(outDb)) * (autoGainOn ? autoGainEnv : 1.0f);
    outGainSmoothed.setTargetValue(targetOutGain);
    outGainSmoothed.applyGain(mainBus, totalSamples);

    outPeakL.store(juce::jmax(outPeakL.load(), mainBus.getMagnitude(0, 0, totalSamples)));
    outPeakR.store(juce::jmax(outPeakR.load(), mainBus.getMagnitude(isStereo ? 1 : 0, 0, totalSamples)));

    const auto* chL = mainBus.getReadPointer(0);
    const auto* chR = isStereo ? mainBus.getReadPointer(1) : chL;
    for (int i = 0; i < totalSamples; ++i)
    {
        float mono = (chL[i] + chR[i]) * 0.5f;
        postRing.push((chL[i] + chR[i]) * 0.5f);
    }
}

void LoboEQ4AudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void LoboEQ4AudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState && xmlState->hasTagName(apvts.state.getType()))
        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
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
    const float a = 1.0f - std::exp(-float(specBlock) / float(currentSampleRate * 0.012));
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
                for (int i = 0; i < specCount; ++i)
                {
                    auto& c = specCells[p][size_t(i)];
                    if (!c.on) continue;
                    const auto& co = specCoef[size_t(i)];
                    float s1 = c.ic1[size_t(ch)], s2 = c.ic2[size_t(ch)], w = c.cur * k;
                    const float dw = c.step * k;
                    for (int t = 0; t < n; ++t)
                    {
                        const float v3 = in[size_t(t)] - s2;
                        const float v1 = co.a1 * s1 + co.a2 * v3;
                        const float v2 = s2 + co.a2 * s1 + co.a3 * v3;
                        s1 = 2.0f * v1 - s1;
                        s2 = 2.0f * v2 - s2;
                        add[size_t(t)] += w * v1;
                        w += dw;
                    }
                    c.ic1[size_t(ch)] = s1;
                    c.ic2[size_t(ch)] = s2;
                    if (last) c.cur += c.step * float(n);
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
            if (active) processSpectralFrame(r != nullptr, sl != nullptr);
            else
            {
                for (auto& e : specGain) e.fill(0.0f);
                for (auto& band : currentSpecSliceDb) for (auto& v : band) v.store(0.0f, std::memory_order_relaxed);
            }
        }
    }
}

// Cada zona de la banda se compara con su entorno y solo se toca lo que sobresale.
// Density baja = solo resonancias; alta = zonas mas anchas y mas profundas.
void LoboEQ4AudioProcessor::processSpectralFrame(bool stereo, bool haveSC)
{
    juce::ignoreUnused(stereo);
    bool scNeeded = false;
    for (const auto& B : bp) scNeeded = scNeeded || (B.sc->load() > 0.5f && B.spec->load() > 0.5f);
    for (int c = 0; c < (haveSC && scNeeded ? 4 : 2); ++c)
    {
        for (int n = 0; n < specFftSize; ++n)
            specWorkIn[size_t(n)] = { specInRing[size_t(c)][size_t((specWritePos + n) & (specFftSize - 1))] * specHann[size_t(n)], 0.0f };
        specFFT.perform(specWorkIn.data(), specData[size_t(c)].data(), false);
    }

    const float hopRate = float(currentSampleRate) / float(specHopSize);
    const float binHz = float(currentSampleRate) / float(specFftSize);
    std::array<SpecPoints, 5> sum {};

    for (int b = 0; b < numBands; ++b)
    {
        const auto& B = bp[size_t(b)];
        const int type = int(B.type->load()), place = juce::jlimit(0, 4, int(B.placement->load()));
        const float range = B.dyn->load();
        SpecPoints g {};
        if (! (B.created->load() < 0.5f || B.bypassed->load() > 0.5f || B.spec->load() < 0.5f
               || (haveSC && B.sc->load() > 0.5f && B.duck->load() > 0.5f)
               || type > 2 || std::abs(range) <= 0.05f))
        {
            const std::array<float, 6> key { B.freq->load(), B.q->load(), float(type), B.slope->load(), B.gain->load(), range };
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
            const auto& L = specData[useSC ? 2 : 0];
            const auto& R = specData[useSC ? 3 : 1];
            auto magAt = [&](int k)
            {
                const auto a = L[size_t(k)], c = R[size_t(k)];
                const float m = place == 1 ? std::abs(a + c) * 0.5f : place == 2 ? std::abs(a - c) * 0.5f
                              : place == 3 ? std::abs(a) : place == 4 ? std::abs(c) : juce::jmax(std::abs(a), std::abs(c));
                return m * 4.0f / float(specFftSize);
            };
            const float aC = std::exp(-1.0f / juce::jmax(0.01f, hopRate * B.atk->load() * 0.001f));
            const float rC = std::exp(-1.0f / juce::jmax(0.01f, hopRate * B.rel->load() * 0.001f));
            SpecPoints level {};
            for (int i = 0; i < numSpecPoints; ++i)
            {
                // energia media de la zona: con el bin mas alto, el aire y las eses hacian saltar los filtros
                const float pos = specPointFreq(i) / binHz, half = pos * 0.0905f;
                float m = 0.0f;
                if (pos + half < float(specBins - 2))
                {
                    if (half > 1.5f)
                    {
                        float acc = 0.0f;
                        for (int k = juce::jmax(1, int(std::ceil(pos - half))); k <= int(pos + half); ++k)
                        {
                            const float a = magAt(k);
                            acc += a * a * (0.5f + 0.5f * std::cos(juce::MathConstants<float>::pi * (float(k) - pos) / half));
                        }
                        m = std::sqrt(acc / 1.5f);
                    }
                    else // en graves hay menos de un bin por punto
                    {
                        const float at = juce::jmax(1.0f, pos);
                        const int k = int(at);
                        m = magAt(k) + (magAt(k + 1) - magAt(k)) * (at - float(k));
                    }
                }
                float& e = specEnv[size_t(b)][size_t(i)];
                e = m > e ? e * aC + m * (1.0f - aC) : e * rC + m * (1.0f - rC);
                level[size_t(i)] = juce::Decibels::gainToDecibels(e, -100.0f);
            }

            const float d = B.density->load() * 0.01f;
            const float margin = 8.0f - 18.0f * d, span = 15.0f - 6.0f * d; // cuanto debe sobresalir
            SpecPoints raw {};
            for (int i = 0; i < numSpecPoints; ++i)
            {
                const float awake = juce::jlimit(0.0f, 1.0f, (level[size_t(i)] + 84.0f) / 12.0f);
                if (awake <= 0.0f) continue;
                const float f = specPointFreq(i);
                // el entorno abarca como minimo 6 bins a cada lado (graves)
                const int down = int(std::floor(8.0f * std::log2(juce::jmax(10.0f, f - 6.0f * binHz) / 10.0f)));
                const int up = int(std::ceil(8.0f * std::log2((f + 6.0f * binHz) / 10.0f)));
                const int lo = juce::jmax(0, juce::jmin(i - 6, down)), hi = juce::jmin(numSpecPoints - 1, juce::jmax(i + 6, up));
                float around = 0.0f;
                for (int n = lo; n <= hi; ++n) around += juce::jmax(-80.0f, level[size_t(n)]);
                around /= float(hi - lo + 1);
                const float over = juce::jlimit(0.0f, 1.0f, (level[size_t(i)] - around - margin + 3.0f) / span);
                raw[size_t(i)] = awake * over * over * (3.0f - 2.0f * over);
            }
            const float reach = 0.3f + 2.7f * d;
            SpecPoints wide {};
            for (int i = 0; i < numSpecPoints; ++i)
                for (int o = -3; o <= 3; ++o)
                    if (const int j = i + o; j >= 0 && j < numSpecPoints)
                        wide[size_t(i)] = juce::jmax(wide[size_t(i)], raw[size_t(j)] * juce::jlimit(0.0f, 1.0f, 1.0f - float(std::abs(o)) / (reach + 0.5f)));
            const float up = 1.0f - std::exp(-1.0f / (hopRate * 0.012f)), down = 1.0f - std::exp(-1.0f / (hopRate * 0.050f));
            for (int i = 0; i < numSpecPoints; ++i)
            {
                // curva continua entre zonas vecinas: sin picos aislados que suenen como silbidos
                auto w = [&](int o) { return wide[size_t(juce::jlimit(0, numSpecPoints - 1, i + o))]; };
                const float soft = 0.375f * w(0) + 0.25f * (w(-1) + w(1)) + 0.0625f * (w(-2) + w(2));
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
            const float pos = juce::jlimit(0.0f, float(numSpecPoints - 1) - 0.001f, 8.0f * std::log2(f / 10.0f));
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
            specTarget[p][size_t(i)] = acc;
        }
    }
}
