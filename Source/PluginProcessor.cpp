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

std::array<float, 6> LoboEQ4AudioProcessor::makeStage(int type, int slopeIdx, int stage, double sr, float freq, float q, float gainDb)
{
    using AC = juce::dsp::IIR::ArrayCoefficients<float>;
    const int n = (type == 7) ? 2 : slopeIndexToStages(slopeIdx);
    auto lin = [](float db) { return juce::Decibels::decibelsToGain(db); };
    auto butter = [](int s, int count) { return 0.5f / std::cos(float(2 * s + 1) * juce::MathConstants<float>::pi / float(4 * count)); };
    freq = juce::jlimit(10.0f, float(sr) * 0.45f, freq);

    if (type == 3 || type == 4)
    {
        if (slopeIdx == 0)
        {
            const auto c = type == 3 ? AC::makeFirstOrderHighPass(sr, freq) : AC::makeFirstOrderLowPass(sr, freq);
            return { c[0], c[1], 0.0f, c[2], c[3], 0.0f };
        }
        float sq = butter(stage, n);
        if (stage == 0) sq *= q;
        return type == 3 ? AC::makeHighPass(sr, freq, sq) : AC::makeLowPass(sr, freq, sq);
    }
    if (type == 1 || type == 2) // shelf de orden alto real
    {
        float sq = n > 1 ? butter(stage, n) : q * 0.707f;
        if (n > 1 && stage == 0) sq *= q;
        return type == 1 ? AC::makeLowShelf(sr, freq, sq, lin(gainDb / float(n)))
                         : AC::makeHighShelf(sr, freq, sq, lin(gainDb / float(n)));
    }
    if (type == 5) return AC::makeNotch(sr, freq, q);
    if (type == 6) return AC::makeBandPass(sr, freq, q);
    if (type == 7)
    {
        const float tq = juce::jlimit(0.25f, 1.5f, q * 0.65f);
        return stage == 0 ? AC::makeLowShelf(sr, freq, tq, lin(-gainDb * 0.5f))
                          : AC::makeHighShelf(sr, freq, tq, lin(gainDb * 0.5f));
    }
    if (type == 8) return AC::makeAllPass(sr, freq, q);
    if (n < 2) return AC::makePeakFilter(sr, freq, q, lin(gainDb));

    // campana de orden alto: shelf Butterworth llevado a pasabanda (una biquad por etapa)
    using Cx = std::complex<double>;
    const double pi = juce::MathConstants<double>::pi;
    const double octaves = 2.0 * std::asinh(0.5 / double(q)) / std::log(2.0);
    const double width = juce::jlimit(1.0e-4, 0.9 * pi,
        2.0 * pi * double(freq) * (std::pow(2.0, octaves * 0.5) - std::pow(2.0, -octaves * 0.5)) / sr);
    const double W = std::tan(width * 0.5), cw = std::cos(2.0 * pi * double(freq) / sr);
    const double g = std::sqrt(std::pow(10.0, double(gainDb) / (20.0 * n)));

    if (stage >= 2 * (n / 2)) // polo real cuando el numero de etapas es impar
        return { float(1.0 + g * W), float(-2.0 * cw), float(1.0 - g * W),
                 float(1.0 + W / g), float(-2.0 * cw), float(1.0 - W / g) };

    const Cx proto = std::polar(1.0, pi * 0.5 + pi * double(2 * (stage / 2) + 1) / double(2 * n));
    auto root = [&](Cx r)
    {
        const Cx d = std::sqrt(Cx(cw * cw - 1.0) + r * r * W * W);
        const Cx u = (cw + d) / (1.0 - r * W), v = (cw - d) / (1.0 - r * W);
        const bool uFirst = std::abs(std::arg(u)) < std::abs(std::arg(v));
        return (uFirst == (stage % 2 == 0)) ? u : v;
    };
    const Cx zero = root(proto * g), pole = root(proto / g);
    const double k = std::abs((1.0 - proto * g * W) / (1.0 - proto / g * W));
    return { float(k), float(-2.0 * k * zero.real()), float(k * std::norm(zero)),
             1.0f, float(-2.0 * pole.real()), float(std::norm(pole)) };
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
            juce::NormalisableRange<float>(10.0f, 20000.0f, 0.1f, 0.25f), 1000.0f));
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
        float safeFreq = juce::jmin(freq, float(activeFilterSampleRate) * 0.45f);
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
                    currentSampleRate, safeFreq, detQ);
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
    for (auto& t : specTarget) t.fill(0.0f);
    for (auto& k : specShapeKey) k.fill(-1.0f);
    specCells = {};
    specLiveCount.fill(0);
    specWritePos = specHopCounter = specControlCounter = 0;
    specBusy = false;

    const double sr = currentSampleRate;
    for (int i = 0; i < numSpecPoints; ++i)
    {
        specG[size_t(i)] = float(std::tan(juce::MathConstants<double>::pi * juce::jmin(double(specPointFreq(i)), sr * 0.45) / sr));
    }
    // cuanto suma cada campana vecina (para que varias juntas no se acumulen de mas)
    for (int i = 0; i < numSpecPoints; ++i)
        for (int o = -8; o <= 8; ++o)
        {
            const int j = i + o;
            float v = 0.0f;
            if (j >= 0 && j < numSpecPoints)
            {
                const auto co = juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter(sr,
                    juce::jmin(specPointFreq(j), float(sr * 0.45)), 7.0f, juce::Decibels::decibelsToGain(-12.0f));
                const double w = juce::MathConstants<double>::twoPi * juce::jmin(double(specPointFreq(i)), sr * 0.45) / sr;
                const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
                const double mag = std::abs(double(co[0]) + double(co[1]) * z1 + double(co[2]) * z2)
                                 / std::abs(double(co[3]) + double(co[4]) * z1 + double(co[5]) * z2);
                v = float(20.0 * std::log10(mag) / -12.0);
            }
            specOverlap[size_t(i)][size_t(o + 8)] = v;
        }
}

void LoboEQ4AudioProcessor::updateSpecCells()
{
    const float a = 1.0f - std::exp(-16.0f / float(currentSampleRate * 0.02));
    specBusy = false;
    for (size_t p = 0; p < 5; ++p)
    {
        int count = 0;
        for (size_t i = 0; i < numSpecPoints; ++i)
        {
            auto& cell = specCells[p][i];
            const float target = specTarget[p][i];
            if (!cell.on && std::abs(target) < 0.05f) continue;
            cell.cur += a * (target - cell.cur);
            if (std::abs(target) < 0.05f && std::abs(cell.cur) < 0.01f) { cell = {}; continue; }
            cell.on = true;
            const float A = std::pow(10.0f, cell.cur / 40.0f), k = 1.0f / (7.0f * A), g = specG[i];
            cell.a1 = 1.0f / (1.0f + g * (g + k));
            cell.a2 = g * cell.a1;
            cell.a3 = g * cell.a2;
            cell.m1 = k * (A * A - 1.0f);
            specLive[p][size_t(count++)] = int(i);
        }
        specLiveCount[p] = count;
        specBusy = specBusy || count > 0;
    }
}

void LoboEQ4AudioProcessor::runSpectral(float* l, float* r, const float* sl, const float* sr, int num, bool active)
{
    if (!active)
        for (auto& t : specTarget) t.fill(0.0f);

    for (int i = 0; i < num; ++i)
    {
        const size_t at = size_t(specWritePos);
        specInRing[0][at] = l[i];
        specInRing[1][at] = r != nullptr ? r[i] : l[i];
        specInRing[2][at] = sl != nullptr ? sl[i] : 0.0f;
        specInRing[3][at] = sr != nullptr ? sr[i] : 0.0f;
        specWritePos = (specWritePos + 1) & (specFftSize - 1);
        if (++specHopCounter >= specHopSize)
        {
            specHopCounter = 0;
            if (active) processSpectralFrame(r != nullptr, sl != nullptr);
            else for (auto& band : currentSpecSliceDb) for (auto& v : band) v.store(0.0f, std::memory_order_relaxed);
        }
        if (++specControlCounter >= 16)
        {
            specControlCounter = 0;
            if (active || specBusy) updateSpecCells();
        }
        if (!specBusy) continue;

        auto run = [this](size_t p, float x, int ch)
        {
            for (int n = 0; n < specLiveCount[p]; ++n)
            {
                auto& c = specCells[p][size_t(specLive[p][size_t(n)])];
                float& s1 = c.ic1[size_t(ch)];
                float& s2 = c.ic2[size_t(ch)];
                const float v3 = x - s2;
                const float v1 = c.a1 * s1 + c.a2 * v3;
                const float v2 = s2 + c.a2 * s1 + c.a3 * v3;
                s1 = 2.0f * v1 - s1;
                s2 = 2.0f * v2 - s2;
                x += c.m1 * v1;
            }
            return x;
        };
        float left = run(0, l[i], 0);
        if (r == nullptr)
        {
            l[i] = run(3, left, 0);
            continue;
        }
        float right = run(0, r[i], 1);
        if (specLiveCount[1] + specLiveCount[2] > 0)
        {
            const float m = run(1, 0.5f * (left + right), 0), s = run(2, 0.5f * (left - right), 0);
            left = m + s;
            right = m - s;
        }
        l[i] = run(3, left, 0);
        r[i] = run(4, right, 1);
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
            const std::array<float, 4> key { B.freq->load(), B.q->load(), float(type), B.slope->load() };
            auto& shape = specShape[size_t(b)];
            if (key != specShapeKey[size_t(b)])
            {
                specShapeKey[size_t(b)] = key;
                std::array<double, numSpecPoints> mag;
                mag.fill(1.0);
                for (int st = 0; st < slopeIndexToStages(int(key[3])); ++st)
                {
                    const auto co = makeStage(type, int(key[3]), st, currentSampleRate, key[0], key[1], 12.0f);
                    for (int i = 0; i < numSpecPoints; ++i)
                    {
                        const double w = juce::MathConstants<double>::twoPi * juce::jmin(double(specPointFreq(i)), currentSampleRate * 0.45) / currentSampleRate;
                        const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
                        mag[size_t(i)] *= std::abs(double(co[0]) + double(co[1]) * z1 + double(co[2]) * z2)
                                        / std::abs(double(co[3]) + double(co[4]) * z1 + double(co[5]) * z2);
                    }
                }
                for (int i = 0; i < numSpecPoints; ++i)
                    shape[size_t(i)] = juce::jlimit(0.0f, 1.0f, float(20.0 * std::log10(mag[size_t(i)]) / 12.0));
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
                const float f = specPointFreq(i);
                const float lo = f * 0.9576f / binHz, hi = f * 1.0443f / binHz;
                float m = 0.0f;
                for (int k = juce::jmax(1, int(std::ceil(lo))); k <= juce::jmin(specBins - 2, int(hi)); ++k)
                    m = juce::jmax(m, magAt(k));
                if (int(std::ceil(lo)) > int(hi)) // en graves hay menos de un bin por punto
                {
                    const float pos = juce::jlimit(1.0f, float(specBins - 3), f / binHz);
                    const int k = int(pos);
                    m = magAt(k) + (magAt(k + 1) - magAt(k)) * (pos - float(k));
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
                if (shape[size_t(i)] < 0.02f || level[size_t(i)] < -78.0f) continue;
                const float f = specPointFreq(i);
                // el entorno abarca como minimo 6 bins a cada lado (graves)
                const int down = int(std::floor(8.0f * std::log2(juce::jmax(10.0f, f - 6.0f * binHz) / 10.0f)));
                const int up = int(std::ceil(8.0f * std::log2((f + 6.0f * binHz) / 10.0f)));
                const int lo = juce::jmax(0, juce::jmin(i - 6, down)), hi = juce::jmin(numSpecPoints - 1, juce::jmax(i + 6, up));
                float around = 0.0f;
                for (int n = lo; n <= hi; ++n) around += juce::jmax(-80.0f, level[size_t(n)]);
                around /= float(hi - lo + 1);
                const float over = juce::jlimit(0.0f, 1.0f, (level[size_t(i)] - around - margin + 3.0f) / span);
                raw[size_t(i)] = over * over * (3.0f - 2.0f * over);
            }
            const float reach = 0.3f + 2.7f * d;
            for (int i = 0; i < numSpecPoints; ++i)
            {
                float m = 0.0f;
                for (int o = -3; o <= 3; ++o)
                {
                    const int j = i + o;
                    if (j >= 0 && j < numSpecPoints)
                        m = juce::jmax(m, raw[size_t(j)] * juce::jlimit(0.0f, 1.0f, 1.0f - float(std::abs(o)) / (reach + 0.5f)));
                }
                g[size_t(i)] = range * shape[size_t(i)] * m;
                sum[size_t(place)][size_t(i)] += g[size_t(i)];
            }
        }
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
        for (int i = 0; i < numSpecPoints; ++i)
        {
            const float want = juce::jlimit(-30.0f, 30.0f, sum[p][size_t(i)]);
            float total = 0.0f;
            for (int o = -8; o <= 8; ++o)
                if (i + o >= 0 && i + o < numSpecPoints)
                    total += specOverlap[size_t(i)][size_t(o + 8)] * std::abs(juce::jlimit(-30.0f, 30.0f, sum[p][size_t(i + o)]));
            specTarget[p][size_t(i)] = total > 0.01f ? want * juce::jmin(1.0f, std::abs(want) / total) : 0.0f;
        }
}
