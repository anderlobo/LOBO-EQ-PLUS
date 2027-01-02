#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

class LoboEQ4AudioProcessor : public juce::AudioProcessor
{
public:
    LoboEQ4AudioProcessor();
    ~LoboEQ4AudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override { startAgain.store(true); } // el DAW corto el audio: al volver no debe sonar lo de antes
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    // el DAW usa el mismo bypass que el boton: asi, apagado, el sonido conserva la latencia anunciada
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    const juce::String getName() const override { return "LOBO EQ+"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    static constexpr int numBands = 24;
    static constexpr int maxStagesPerBand = 8;
    static constexpr int fftOrder = 12;
    static constexpr int fftSize  = 1 << fftOrder;
    static constexpr int lowFftOrder = 14;
    static constexpr int lowFftSize  = 1 << lowFftOrder;
    static constexpr int linFftOrder = 14;
    static constexpr int linFftSize  = 1 << linFftOrder;
    static constexpr int linHopSize  = 1024; // latencia de 5120 muestras (106.67 ms a 48 kHz) con un FIR de 8193
    static constexpr int linHalfFir  = 4096;
    static constexpr int linFirLen   = linHalfFir * 2 + 1;
    static constexpr int specFftOrder = 12;
    static constexpr int specFftSize  = 1 << specFftOrder;
    static constexpr int specHopSize  = specFftSize / 16;
    static constexpr int specShortOrder = 10;
    static constexpr int specShortSize  = 1 << specShortOrder;
    static constexpr int specPerOct = 12;       // un resonador cada 1/12 de octava desde 10 Hz
    static constexpr int numSpecPoints = 11 * specPerOct + 1;
    static constexpr int numSpecSlices = 192;
    static constexpr int specBins = specFftSize / 2 + 1;

    static int slopeIndexToStages(int idx);
    struct AnalogStage { double n2, n1, n0, d2, d1, d0; };
    static AnalogStage analogStage(int type, int slopeIdx, int stage, float q, float gainDb);
    struct SoloShape { int type, slope; float q; }; // dos etapas en cascada
    static SoloShape soloShape(int type, float q);
    static float dynamicFreq(int type, float freq, float dynDb);
    static double analogPower(const AnalogStage&, double x); // x = f / frecuencia de la banda
    static std::array<float, 6> makeStage(int type, int slopeIdx, int stage, double sr, float freq, float q, float gainDb);

    struct SharedSpectrumHub
    {
        static constexpr int maxInstances = 64;
        static constexpr int numBins = 64;
        struct Slot
        {
            std::atomic<void*> owner { nullptr };
            std::atomic<double> lastSeenMs { 0.0 };
            std::array<std::atomic<float>, numBins> bins {};
        };
        std::array<Slot, maxInstances> slots {};
    };
    juce::SharedResourcePointer<SharedSpectrumHub> sharedSpectrum;
    int hubSlot = -1;
    int hubWait = 0;
    std::array<float, 4096> hubRing {}; // suma de los dos lados, siempre: no depende de lo que muestre la ventana
    int hubPos = 0;
    std::array<float, SharedSpectrumHub::numBins> hubLevel {};
    void publishSpectrum(const float* l, const float* r, int num);

    static bool dynamicType(int type) { return type <= 4 || type == 7; }
    // A/B: la otra version vive aqui para no perderse al cerrar la ventana, y viaja con el proyecto
    juce::CriticalSection abLock;
    juce::ValueTree abOther;
    bool abIsB = false, abUsed = false;

    static float hzFromText(const juce::String&); // entiende 2k, 1.5 kHz, 1,5k y 1,500
    float bandGain(int b) const;  // con Gain Scale aplicado
    float bandRange(int b) const;

    juce::UndoManager undoManager;
    juce::AudioProcessorValueTreeState apvts;

    // Buffer circular para el analizador: el editor lee la ventana mas reciente en cada cuadro
    struct AnalyzerRing
    {
        static constexpr int size = 1 << 16;
        std::array<std::atomic<float>, size> data {};
        std::atomic<juce::uint32> written { 0 };
        void push(float x) noexcept
        {
            const auto w = written.load(std::memory_order_relaxed);
            data[w & (size - 1)].store(x, std::memory_order_relaxed);
            written.store(w + 1, std::memory_order_release);
        }
        void copyUpTo(juce::uint32 end, float* dst, int n) const noexcept
        {
            const auto start = end - juce::uint32(n);
            for (int i = 0; i < n; ++i)
                dst[i] = data[(start + juce::uint32(i)) & (size - 1)].load(std::memory_order_relaxed);
        }
        void copyLatest(float* dst, int n) const noexcept { copyUpTo(written.load(std::memory_order_acquire), dst, n); }
    };
    std::array<float, numBands> smF {}, smG {}, smQ {};
    std::array<float, numBands> dynFade {}; // 0 = la banda la mueve Spectral/Duck, 1 = dinamica normal
    std::array<float, numBands> dynSm {};
    std::array<int, numBands> holdLeft {};
    std::array<juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
        juce::dsp::IIR::Coefficients<float>>, 2> soloFilters;
    void processBands(juce::dsp::AudioBlock<float>&);
    void processSolo(juce::dsp::ProcessContextReplacing<float>& ctx);
    static constexpr int ringSize = 1 << 15; // > latencia maxima
    std::array<std::array<float, ringSize>, 2> dryRing {};
    std::array<float, ringSize> duckRing {};
    int ringPos = 0;
    float soloMix = 0.0f, duckSmDb = 0.0f;
    bool duckHeard = false;
    int lastSoloBand = 0, soloPlace = 0, soloFreqBand = -1;
    float soloFreq = 1000.0f;
    static constexpr int scDelaySize = 8192;
    std::array<std::array<float, scDelaySize>, 2> scDelay {};
    juce::AudioBuffer<float> scLate;
    int scDelayPos = 0;
    std::array<float, numBands> duckEnv {};
    std::array<int, numBands> duckHold {};
    juce::AudioBuffer<float> soloBuffer;
    AnalyzerRing preRing, postRing, scRing;

    std::atomic<float> outPeakL { 0.0f }, outPeakR { 0.0f };
    std::atomic<float> scPeak { 0.0f };
    std::array<std::atomic<float>, numBands> currentDynOffsetDb {};
    std::array<std::array<std::atomic<float>, numSpecSlices>, numBands> currentSpecSliceDb {};
    std::atomic<int> soloBand { -1 };
    int activeSolo() const noexcept // una banda que ya no existe (Undo, preset...) no puede quedarse en Solo
    {
        const int b = soloBand.load();
        return b >= 0 && b < numBands && bp[size_t(b)].created->load() > 0.5f ? b : -1;
    }
    std::atomic<int> viewPlace { 0 }; // que muestra el analizador: 0 suma, 1 Mid, 2 Side, 3 Left, 4 Right
    static float channelView(int place, float l, float r) noexcept
    {
        return place == 2 ? (l - r) * 0.5f : place == 3 ? l : place == 4 ? r : (l + r) * 0.5f;
    }

    double getCurrentSampleRate() const { return currentSampleRate; }

private:
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void updateFilters(const juce::AudioBuffer<float>& mainBus, int scOffset, bool linear);

    double currentSampleRate = 44100.0;
    double activeFilterSampleRate = 44100.0;
    juce::dsp::Oversampling<float> oversampler { 2, 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR };

    std::array<std::array<juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
        juce::dsp::IIR::Coefficients<float>>, maxStagesPerBand>, numBands> filters;
    // Lo que oye la dinamica de cada banda: una campana, su zona; un shelf o un corte, todo el lado que toca
    struct Detector
    {
        std::array<float, 3> key { -1.0f, -1.0f, -1.0f };
        int stages = 1;
        std::array<std::array<float, 6>, 2> coef {};
        std::array<std::array<std::array<float, 2>, 2>, 2> state {}; // etapa, canal
        void process(double sr, int type, float freq, float q, float* const* data, int channels, int num);
    };
    std::array<Detector, numBands> detectors {};
    std::array<float, numBands> envState {};
    juce::AudioBuffer<float> detectorBuffer;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> outGainSmoothed { 1.0f };
    float autoGainEnv = 1.0f, bypassMix = 0.0f;

    // Vuelta despues de que el DAW apague el plugin desde su propio boton (deja de llamarlo un rato)
    std::atomic<bool> startAgain { false };
    double lastBlockMs = 0.0;
    juce::int64 nextPosition = -1;
    float recentInput = 0.0f; // nivel de los ultimos 50 ms: dice si el corte fue con sonido
    int comeBack = -1;        // muestras desde la vuelta; -1 = nada que hacer
    bool hostPaused(int numSamples);
    void startOver();
    void blendComeBack(juce::AudioBuffer<float>& main, int ringStart, int latency);
    // Auto Gain: compara la entrada, con la misma latencia, y la salida
    struct Loudness
    {
        std::array<std::array<float, 6>, 2> coef {};
        std::array<std::array<std::array<float, 2>, 2>, 2> state {}; // etapa, canal
        void prepare(double sr);
        std::array<double, 2> sum {}, mean {}; // energia normal y percibida
        float peak = 0.0f, held = 0.0f;
        void add(float l, float r) noexcept;
    };
    Loudness autoIn, autoOut;
    double autoAge = 0.0, autoSetup = 0.0;
    int autoHold = 0;
    void updateAutoGain(const juce::AudioBuffer<float>& out, int ringStart, int latency, bool frozen);
    int lastPhaseMode = -1;


    // El FIR se dibuja con una FFT grande y se aplica en trozos de un bloque: cada camino cuesta
    // una FFT de 2048 por bloque en vez de una de 16384, con el mismo resultado
    static constexpr int linPartOrder = 11, linPartFft = 1 << linPartOrder, linPartBins = linPartFft / 2 + 1;
    static constexpr int linParts = linHalfFir * 2 / linHopSize, linKernelSize = linParts * linPartBins;
    static_assert(linPartFft == 2 * linHopSize && linParts * linHopSize == linHalfFir * 2);
    juce::dsp::FFT linFFT { linFftOrder }, linPartFFT { linPartOrder };
    static constexpr int linBins = linFftSize / 2 + 1, linLatency = linHopSize + linHalfFir;
    static constexpr int maxLinPaths = 17, linWeightSize = 8192; // potencia de 2, mayor que linLatency + bloque interno
    struct LinPath { int n = 0; std::array<int, 4> bands {}; };
    std::array<LinPath, maxLinPaths> linPaths {};
    int linPathCount = 1;
    std::array<LinPath, maxLinPaths> linOldPaths {};
    std::array<std::array<float, linFftSize / 2 + 1>, 2> linJob {};
    int linOldCount = 1, linHopsWaited = 0;
    bool linPlain = true, linOldPlain = true, linSamePaths = true, linFirst = true;
    juce::uint32 linClock = 0;
    std::vector<juce::dsp::Complex<float>> linKernel, linKernelOld; // camino x (LL, LR, RL, RR)
    static_assert(linLatency < linWeightSize);
    std::vector<juce::dsp::Complex<float>> linAcc; // por camino, lo que queda por sonar en los proximos bloques
    int linSlot = 0;
    std::vector<float> linOut, linTail, linRest, linFull, linWeight;
    std::array<float, numBands> linWeightNow {};
    std::array<float, linFirLen> linWindow = []
    {
        std::array<float, linFirLen> w {};
        for (int n = 0; n < linFirLen; ++n)
        {
            // plana en el centro y suave en los bordes: conserva mucho mejor los graves
            const float edge = float(juce::jmin(n, linFirLen - 1 - n)) / float(linFirLen / 4);
            w[size_t(n)] = edge >= 1.0f ? 1.0f : 0.5f - 0.5f * std::cos(juce::MathConstants<float>::pi * edge);
        }
        return w;
    }();
    std::array<std::array<float, linHopSize>, 2> linInBuf {};
    std::array<juce::dsp::Complex<float>, linFftSize> linWorkIn {}, linWorkOut {};
    std::array<juce::dsp::Complex<float>, linPartFft> linPartIn {}, linPartOut {}, linSpec {}, linSpecOld {};
    int latencyFor(int phaseMode) const;
    float linPathWeight(int path, juce::uint32 clock) const noexcept;
    float pathWeight(const LinPath&, juce::uint32 clock) const noexcept;
    void allocateLinear();
    void addLinear(int path, const std::array<juce::dsp::Complex<float>, linPartFft>& in, const juce::dsp::Complex<float>* K, bool plain, float gain);

    // lo que cada banda esta haciendo ahora; los cambios de forma entran con fundido
    struct ActiveBand
    {
        bool on = false;
        int type = 0, slope = 0, place = 0;
        bool operator== (const ActiveBand& o) const { return on == o.on && type == o.type && slope == o.slope && place == o.place; }
    };
    std::array<ActiveBand, numBands> active {};
    std::array<float, numBands> bandMix {}, mixFrom {};
    bool activeReady = false;
    void writeLinWeight(int band, float target, int num);
    void processLinear(float* l, float* r, int num);

    struct ScFilter
    {
        float lo = -1.0f, hi = -1.0f;
        std::array<std::array<float, 6>, 4> coef {};
        std::array<std::array<std::array<float, 2>, 2>, 4> state {};
        static bool lowOn(float f) { return f > 10.5f; }
        static bool highOn(float f) { return f < 29500.0f; }
        static float weight(float low, float high, float f)
        {
            const float a = lowOn(low) ? std::pow(low / f, 8.0f) : 0.0f, b = highOn(high) ? std::pow(f / high, 8.0f) : 0.0f;
            return 1.0f / std::sqrt((1.0f + a) * (1.0f + b));
        }
        void process(double sr, float low, float high, float* const* data, int channels, int num);
    };
    std::array<ScFilter, numBands> scFilters {};
    juce::AudioBuffer<float> scBand; // sidechain ya filtrado, L y R de cada banda
    std::array<float, numBands> autoLevel {};
    std::array<std::array<float, 6>, numBands> filterKey {};
    std::array<std::array<float, linFftSize / 2 + 1>, 5> linMag {}; // estereo, mid, side, left, right
    int linBufPos = 0;
    bool linKernelDirty = true;
    struct BandParamPtrs
    {
        std::atomic<float>* created = nullptr;
        std::atomic<float>* bypassed = nullptr;
        std::atomic<float>* sc = nullptr;
        std::atomic<float>* freq = nullptr;
        std::atomic<float>* gain = nullptr;
        std::atomic<float>* q = nullptr;
        std::atomic<float>* dyn = nullptr;
        std::atomic<float>* atk = nullptr;
        std::atomic<float>* rel = nullptr;
        std::atomic<float>* density = nullptr;
        std::atomic<float>* type = nullptr;
        std::atomic<float>* slope = nullptr;
        std::atomic<float>* placement = nullptr;
        std::atomic<float>* spec = nullptr;
        std::atomic<float>* duck = nullptr;
        std::atomic<float>* thr = nullptr;
        std::atomic<float>* thrAuto = nullptr;
        std::atomic<float>* scLo = nullptr;
        std::atomic<float>* scHi = nullptr;
    };
    std::array<BandParamPtrs, numBands> bp {};
    juce::AudioProcessorParameter* bypassParam = nullptr;
    bool mono = false;
    int bandPlace(int b) const noexcept // en una pista mono no hay lados: todo es el mismo canal
    {
        const int place = int(bp[size_t(b)].placement->load());
        return mono && place != 2 ? 0 : place;
    }
    bool bandPlays(int b) const noexcept // ... y una banda Side no tiene nada que tocar
    {
        const auto& B = bp[size_t(b)];
        return B.created->load() > 0.5f && B.bypassed->load() < 0.5f && !(mono && int(B.placement->load()) == 2);
    }
    std::atomic<float>* pGlobalBypass = nullptr;
    std::atomic<float>* pAutoGain = nullptr;
    std::atomic<float>* pOutGain = nullptr;
    std::atomic<float>* pPhaseMode = nullptr;
    std::atomic<float>* pGainScale = nullptr;
    struct BandSnap { float f=0, g=0, q=0, d=0; int t=0, s=0, pl=0; bool cr=false, by=false; };
    std::array<BandSnap, numBands> prevLinSnap {};
    // Redibujar los filtros de Linear puede costar 25 ms: se hace por trozos, sin dejar sin tiempo al DAW
    struct LinBuild
    {
        bool busy = false, ready = false, chosen = false, plain = true, midSide = false, leftRight = false;
        int band = 0, path = 0, lane = 0, count = 1, jobs = 0;
        std::array<bool, numBands> redo {};
        std::array<int, 2> dest {};
        std::array<LinPath, maxLinPaths> paths {};
    } linBuild;
    static constexpr int linBuildGap = 128; // muestras entre trozos
    bool beginLinearBuild(bool& quick);
    bool linearBuildStep();
    void chooseLinearPaths();
    void drawLinearPair();
    void commitLinearBuild();

    juce::dsp::FFT specFFT { specFftOrder }, specShortFFT { specShortOrder };
    std::array<std::array<juce::dsp::Complex<float>, specShortSize>, 4> specShort {};
    bool specLongTurn = false;
    struct SpecZone { int bin = 0, count = 0, offset = 0; float frac = 0.0f; };
    struct SpecZones { std::array<SpecZone, numSpecPoints> at {}; std::vector<float> weight; };
    SpecZones specZones, specZonesShort;
    std::array<float, specFftSize / 2 + 2> specPower {};
    std::array<float, specShortSize / 2 + 2> specPowerShort {};
    std::array<float, specFftSize> specHann {};
    std::array<std::array<float, specFftSize>, 4> specInRing {}; // L, R, sidechain L, sidechain R
    using SpecPoints = std::array<float, numSpecPoints>;
    std::array<SpecPoints, numBands> specEnv {}, specShape {}, specGain {};
    std::array<std::array<float, 6>, numBands> specShapeKey {};
    std::array<std::array<juce::dsp::Complex<float>, specFftSize>, 4> specData {};
    std::array<juce::dsp::Complex<float>, specFftSize> hubOut {};
    std::array<juce::dsp::Complex<float>, specFftSize> specWorkIn {};
    // banco de resonadores fijos sin latencia: 5 colocaciones (estereo, mid, side, left, right)
    static constexpr int specBlock = 32;
    static constexpr float specQ = 9.0f;
    struct SpecCell { float cur = 0, mid = 0, step = 0; std::array<float, 2> ic1 {}, ic2 {}; bool on = false; };
    struct SpecCoef { float a1 = 0, a2 = 0, a3 = 0; };
    std::array<std::array<SpecCell, numSpecPoints>, 5> specCells {};
    std::array<SpecCoef, numSpecPoints> specCoef {};
    std::array<SpecPoints, numSpecPoints> specInverse {};
    std::array<SpecPoints, 5> specTarget {};
    std::array<bool, 5> specPlaceOn {};
    int specCount = 0, specBlockPos = 0;
    bool specBusy = false;
    static float specPointFreq(int i) { return 10.0f * std::pow(2.0f, float(i) / float(specPerOct)); }
    void prepareSpectral();
    void updateSpecCells();
    void runSpectral(float* l, float* r, const float* sl, const float* sr, int num, bool active);
    void processSpectralFrame(bool haveSC);
    int specWritePos = 0, specHopCounter = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LoboEQ4AudioProcessor)
};
