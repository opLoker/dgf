#pragma once
// Ядро автотюна без зависимостей от JUCE (чистый C++), чтобы его можно было тестировать отдельно.
//
// Как работает:
//  1) Определение высоты голоса: алгоритм YIN на прореженном сигнале (раз в ~6 мс).
//  2) Ближайшая нота выбранной тональности/лада -> нужная поправка в полутонах.
//  3) "Amount" (мастер) масштабирует поправку, "Speed" задаёт, как быстро поправка применяется.
//  4) Сдвиг высоты: две линии задержки с перекрёстным затуханием, длина окна = кратна периоду
//     голоса, поэтому копии сигнала совпадают по фазе и нет "гребёнки"/фейзинга.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

class PitchCorrector
{
public:
    struct Settings
    {
        float amount = 1.0f;        // 0..1  мастер-сила автотюна
        float speedMs = 20.0f;      // 0 = мгновенно (жёсткий "робот"), больше = мягче
        int key = 0;                // 0..11  (C = 0)
        unsigned scaleMask = 0xFFF; // бит i = разрешена ступень i полутонов выше тоники
        int range = 1;              // 0 = низкий голос, 1 = обычный, 2 = высокий
        bool lowLatency = false;    // короткое окно: меньше задержка, чуть грубее звук
        float mix = 1.0f;           // сухой/обработанный
    };

    void prepare (double sampleRate, int numChannels)
    {
        sr = sampleRate;
        nCh = std::max (1, std::min (numChannels, 2));

        D = std::max (1, (int) std::lround (sr / 22050.0));
        decSr = sr / (double) D;

        ring.assign (kRing, 0.f);
        frame.assign (kW + kMaxTau + 8, 0.f);
        cmnd.assign (kMaxTau + 4, 0.f);

        int need = 1;
        while (need < (int) (0.12 * sr) + 16) need <<= 1;
        bufMask = need - 1;
        buf.assign ((size_t) nCh, std::vector<float> ((size_t) need, 0.f));

        reset();
    }

    void reset()
    {
        std::fill (ring.begin(), ring.end(), 0.f);
        for (auto& b : buf) std::fill (b.begin(), b.end(), 0.f);
        ringPos = 0; ringFill = 0; decCnt = 0; hopCnt = 0; decAcc = 0.f;
        writePos = 0; phase = 0.f;
        estMidi = -1.f; pendingJumps = 0; targetNote = -1; prevEst = -1.f; velocity = 0.f;
        corrTarget = 0.f; corr = 0.f; unvoicedHops = 1000;
        T0s = (float) (sr / 150.0);
        T0target = T0s;
        detMidi = -1.f; tgtMidi = -1.f;
    }

    void setSettings (const Settings& s) { st = s; }

    // Типичная задержка (для отчёта хосту). Реальная зависит от высоты голоса.
    int typicalLatencySamples (bool lowLat) const
    {
        const double mult = lowLat ? 2.0 : 4.0;
        return (int) std::lround (0.5 * mult * sr / 150.0 + 2.0);
    }

    float getDetectedMidi() const { return detMidi; }     // -1, если голос не найден
    float getTargetMidi() const   { return tgtMidi; }     // -1, если нет цели
    float getCorrectionSemitones() const { return corr; }

    void process (float* const* ch, int numCh, int n)
    {
        const int c = std::min (numCh, nCh);
        if (c <= 0) return;

        const float mult = st.lowLatency ? 2.0f : 4.0f;
        const float speedSec = std::max (0.002f, st.speedMs * 0.001f);
        const float aCorr = 1.f - std::exp (-1.f / (speedSec * (float) sr));
        const float aT0   = 1.f - std::exp (-1.f / (0.020f * (float) sr));
        const float maxL  = (float) (bufMask - 8);
        const float minL  = 16.f;

        for (int i = 0; i < n; ++i)
        {
            // --- слушаем: моно -> прореживание -> анализ каждые kHop отсчётов ---
            float mono = 0.f;
            for (int k = 0; k < c; ++k) mono += ch[k][i];
            mono /= (float) c;

            decAcc += mono;
            if (++decCnt >= D)
            {
                ring[(size_t) (ringPos & (kRing - 1))] = decAcc / (float) D;
                ++ringPos;
                if (ringFill < kRing) ++ringFill;
                decAcc = 0.f; decCnt = 0;
                if (++hopCnt >= kHop) { hopCnt = 0; analyze(); }
            }

            // --- сглаживание поправки и периода ---
            corr += aCorr * (corrTarget - corr);
            T0s  += aT0   * (T0target - T0s);

            const float ratio = std::exp2 (corr * (1.f / 12.f));
            const float L = std::min (maxL, std::max (minL, mult * T0s));

            phase += (1.f - ratio) / L;
            if (phase < 0.f) phase += 1.f;
            if (phase >= 1.f) phase -= 1.f;

            float p2 = phase + 0.5f;
            if (p2 >= 1.f) p2 -= 1.f;

            const float s1 = std::sin (3.14159265f * phase);
            const float s2 = std::sin (3.14159265f * p2);
            const float w1 = s1 * s1, w2 = s2 * s2;       // w1 + w2 = 1
            const float d1 = 2.f + phase * L;
            const float d2 = 2.f + p2 * L;
            const float dd = 2.f + 0.5f * L;               // "сухой" сигнал с той же средней задержкой

            for (int k = 0; k < c; ++k)
            {
                auto& b = buf[(size_t) k];
                b[(size_t) writePos] = ch[k][i];

                const float wet = w1 * readInterp (b, d1) + w2 * readInterp (b, d2);
                const float dry = readInterp (b, dd);
                ch[k][i] = dry + st.mix * (wet - dry);
            }
            writePos = (writePos + 1) & bufMask;
        }
    }

private:
    static constexpr int kRing = 4096;      // кольцо прореженного сигнала
    static constexpr int kW = 384;          // окно анализа (прореженные отсчёты)
    static constexpr int kMaxTau = 360;     // макс. период (для ~60 Гц при 22 кГц)
    static constexpr int kHop = 128;        // шаг анализа (прореженные отсчёты)

    float readInterp (const std::vector<float>& b, float delay) const
    {
        const float pos = (float) writePos - delay;
        const float fl = std::floor (pos);
        const float fr = pos - fl;
        const int i0 = ((int) fl) & bufMask;
        const int i1 = (i0 + 1) & bufMask;
        return b[(size_t) i0] + fr * (b[(size_t) i1] - b[(size_t) i0]);
    }

    // ------------------------------------------------------------------
    void analyze()
    {
        static const float kFmin[3] = { 65.f, 80.f, 150.f };
        static const float kFmax[3] = { 500.f, 800.f, 1100.f };
        const int rg = std::max (0, std::min (2, st.range));

        const int tauMin = std::max (2, (int) std::floor (decSr / kFmax[rg]));
        const int tauMax = std::min (kMaxTau, (int) std::ceil (decSr / kFmin[rg]));
        const int N = kW + tauMax;
        if (ringFill < N + 2 || tauMax <= tauMin + 2) return;

        for (int i = 0; i < N; ++i)
            frame[(size_t) i] = ring[(size_t) ((ringPos - N + i) & (kRing - 1))];

        // громкость окна
        double e = 0.0;
        for (int j = tauMax; j < N; ++j) e += (double) frame[(size_t) j] * frame[(size_t) j];
        const float rms = (float) std::sqrt (e / (double) kW);

        bool voiced = false;
        float f0 = 0.f;

        if (rms > 0.0035f)   // примерно -49 дБ
        {
            // разностная функция YIN + нормировка (CMND)
            double running = 0.0;
            cmnd[0] = 1.f;
            for (int tau = 1; tau <= tauMax; ++tau)
            {
                double d = 0.0;
                for (int j = tauMax; j < N; ++j)
                {
                    const float df = frame[(size_t) j] - frame[(size_t) (j - tau)];
                    d += (double) df * df;
                }
                running += d;
                cmnd[(size_t) tau] = running > 1e-12 ? (float) (d * tau / running) : 1.f;
            }

            int best = -1;
            for (int tau = tauMin; tau < tauMax; ++tau)
            {
                if (cmnd[(size_t) tau] < 0.15f)
                {
                    while (tau + 1 < tauMax && cmnd[(size_t) (tau + 1)] < cmnd[(size_t) tau]) ++tau;
                    best = tau;
                    break;
                }
            }
            if (best < 0)
            {
                float mn = 1e9f;
                for (int tau = tauMin; tau < tauMax; ++tau)
                    if (cmnd[(size_t) tau] < mn) { mn = cmnd[(size_t) tau]; best = tau; }
                if (mn > 0.25f) best = -1;
            }

            if (best > 1 && best < tauMax)
            {
                const float a = cmnd[(size_t) (best - 1)], b = cmnd[(size_t) best], c = cmnd[(size_t) (best + 1)];
                const float den = a - 2.f * b + c;
                float tauF = (float) best;
                if (std::fabs (den) > 1e-9f) tauF += 0.5f * (a - c) / den;
                if (tauF > 1.f)
                {
                    f0 = (float) (decSr / (double) tauF);
                    voiced = f0 > 40.f && f0 < 1500.f;
                }
            }
        }

        if (voiced)
        {
            const float m = 69.f + 12.f * std::log2 (f0 / 440.f);

            const float hopSec = (float) (kHop * D) / (float) sr;
            const float before = estMidi;
            bool jumped = false;

            if (estMidi < 0.f || unvoicedHops > 40)
            {
                estMidi = m; pendingJumps = 0; jumped = true;
            }
            else if (std::fabs (m - estMidi) > 6.f)
            {
                // возможная ошибка на октаву: принимаем скачок только если он повторился
                if (++pendingJumps >= 2) { estMidi = m; pendingJumps = 0; jumped = true; }
            }
            else
            {
                estMidi += 0.6f * (m - estMidi);
                pendingJumps = 0;
            }

            if (jumped || before < 0.f)
                velocity = 0.f;
            else
                velocity += 0.5f * (((estMidi - before) / hopSec) - velocity);

            unvoicedHops = 0;
            detMidi = estMidi;

            const float estF = 440.f * std::exp2 ((estMidi - 69.f) / 12.f);
            T0target = (float) sr / estF;

            // ближайшая разрешённая нота (с небольшим "залипанием", чтобы не дёргалась на границе)
            int tgt = nearestAllowed (estMidi);
            if (targetNote >= 0 && isAllowed (targetNote) && std::fabs (estMidi - (float) targetNote) < 0.65f)
                tgt = targetNote;
            targetNote = tgt;
            tgtMidi = (float) tgt;

            // Оценка высоты запаздывает (окно анализа ~15 мс), а звук идёт с собственной задержкой.
            // Разницу компенсируем небольшим экстраполированием, иначе вибрато убирается лишь частично.
            const float mult = st.lowLatency ? 2.0f : 4.0f;
            const float audioDelaySec = (0.5f * mult * T0target + 2.f) / (float) sr;
            const float leadSec = std::min (0.02f, std::max (0.f, 0.017f - audioDelaySec));
            const float lead = std::max (-0.6f, std::min (0.6f, velocity * leadSec));

            corrTarget = st.amount * ((float) tgt - (estMidi + lead));
        }
        else
        {
            ++unvoicedHops;
            detMidi = -1.f;
            if (unvoicedHops > 20)      // ~120 мс тишины/шипящих: плавно отпускаем поправку
            {
                corrTarget = 0.f;
                tgtMidi = -1.f;
                targetNote = -1;
            }
        }
    }

    bool isAllowed (int note) const
    {
        const int rel = ((note - st.key) % 12 + 12) % 12;
        return ((st.scaleMask >> rel) & 1u) != 0u;
    }

    int nearestAllowed (float midi) const
    {
        const int r = (int) std::lround (midi);
        int best = r;
        float bestDist = 1e9f;
        for (int n = r - 7; n <= r + 7; ++n)
        {
            if (! isAllowed (n)) continue;
            const float dist = std::fabs ((float) n - midi);
            if (dist < bestDist) { bestDist = dist; best = n; }
        }
        return best;
    }

    // ------------------------------------------------------------------
    Settings st;
    double sr = 44100.0, decSr = 22050.0;
    int nCh = 1, D = 2;

    std::vector<float> ring, frame, cmnd;
    int ringPos = 0, ringFill = 0, decCnt = 0, hopCnt = 0;
    float decAcc = 0.f;

    std::vector<std::vector<float>> buf;
    int bufMask = 0, writePos = 0;
    float phase = 0.f;

    float estMidi = -1.f, detMidi = -1.f, tgtMidi = -1.f;
    int pendingJumps = 0, targetNote = -1, unvoicedHops = 1000;
    float prevEst = -1.f, velocity = 0.f;   // скорость изменения высоты, полутонов/сек
    float corrTarget = 0.f, corr = 0.f;
    float T0s = 300.f, T0target = 300.f;
};
