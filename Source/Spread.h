#pragma once
// ravenn 2.3b : STEREO SPECTRALE. Les zones de frequences du centre (Mid) sont envoyees
// legerement a gauche ou a droite par des gains REELS dans le domaine frequentiel
// (STFT, fenetre racine de Hann, recouvrement 75 %) : uniquement des differences de
// VOLUME, aucune difference de phase entre L et R. La somme mono est intacte
// (le Side ajoute s'annule), et rien de "flou" ni de "creux" comme avec un decorrelateur.
// Latence fixe : N echantillons (le signal sec est retarde d'autant pour rester aligne).
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <cmath>

namespace gdsp
{
struct Spread
{
    static constexpr int order = 10, N = 1 << order, H = N / 4;
    juce::dsp::FFT fft { order };
    std::vector<float> win, inBuf, accum, outQ, frame, gain;
    std::vector<double> dM, dS;           // retard du signal sec (N)
    int inCount = 0, dPos = 0;
    float norm = 1.f;
    double fs = 0;

    static int latency() { return N; }

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        win.resize ((size_t) N);
        for (int i = 0; i < N; ++i)   // racine de Hann periodique (analyse et synthese)
            win[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N));
        inBuf.assign ((size_t) N, 0.f); accum.assign ((size_t) N, 0.f); outQ.assign ((size_t) H, 0.f);
        frame.assign ((size_t) (2 * N), 0.f);
        dM.assign ((size_t) N, 0.0); dS.assign ((size_t) N, 0.0);
        // motif de panoramique : ~1,6 cycle par octave (bandes d'environ 1/3 d'octave alternees),
        // grave mono (rampe 160 -> 320 Hz), extreme aigu adouci
        gain.assign ((size_t) (N / 2 + 1), 0.f);
        for (int k = 1; k <= N / 2; ++k)
        {
            const double f = (double) k * fs / (double) N;
            // 2.4b (recherche) : bandes plus larges (~0,9 cycle par octave) et ecart limite (+/-50 % par canal) :
            // des ondulations trop serrees et trop profondes sonnent "creux / phase" meme sans phase.
            // Grave mono sous ~200 Hz, un peu plus d ouverture dans les aigus.
            if (f < 200.0) continue;
            const double ramp = juce::jlimit (0.0, 1.0, std::log2 (f / 200.0));
            const double top = f > 12000.0 ? juce::jlimit (0.0, 1.0, 1.0 - std::log2 (f / 12000.0)) : 1.0;
            const double tilt = 0.75 + 0.25 * juce::jlimit (0.0, 1.0, std::log2 (f / 1000.0) / 3.0);
            gain[(size_t) k] = (float) (0.5 * std::sin (juce::MathConstants<double>::twoPi * 0.9 * std::log2 (f / 200.0)) * ramp * (0.35 + 0.65 * top) * tilt);
        }
        // normalisation mesuree (independante de la convention de l'IFFT) : gain 1 partout -> sortie = entree
        {
            std::vector<float> t ((size_t) (2 * N), 0.f);
            for (int i = 0; i < N; ++i) t[(size_t) i] = win[(size_t) i];
            fft.performRealOnlyForwardTransform (t.data());
            fft.performRealOnlyInverseTransform (t.data());
            double s = 0.0, w = 0.0;
            for (int i = 0; i < N; ++i) { s += t[(size_t) i] * win[(size_t) i]; w += win[(size_t) i] * win[(size_t) i]; }
            // recouvrement de 4 trames de Hann (racine^2) : somme = 2 ; on corrige aussi l'echelle de l'IFFT
            norm = (float) (1.0 / (2.0 * (s / w)));
        }
        inCount = 0; dPos = 0;
    }
    void reset()
    {
        std::fill (inBuf.begin(), inBuf.end(), 0.f); std::fill (accum.begin(), accum.end(), 0.f);
        std::fill (outQ.begin(), outQ.end(), 0.f); std::fill (dM.begin(), dM.end(), 0.0); std::fill (dS.begin(), dS.end(), 0.0);
        inCount = 0; dPos = 0;
    }

    void runFrame()
    {
        for (int i = 0; i < N; ++i) frame[(size_t) i] = inBuf[(size_t) i] * win[(size_t) i];
        std::fill (frame.begin() + N, frame.end(), 0.f);
        fft.performRealOnlyForwardTransform (frame.data());
        for (int k = 0; k <= N / 2; ++k) { frame[(size_t) (2 * k)] *= gain[(size_t) k]; frame[(size_t) (2 * k + 1)] *= gain[(size_t) k]; }
        fft.performRealOnlyInverseTransform (frame.data());
        for (int i = 0; i < N; ++i) accum[(size_t) i] += frame[(size_t) i] * win[(size_t) i] * norm;
        for (int i = 0; i < H; ++i) outQ[(size_t) i] = accum[(size_t) i];
        std::move (accum.begin() + H, accum.end(), accum.begin());
        std::fill (accum.end() - H, accum.end(), 0.f);
        std::move (inBuf.begin() + H, inBuf.end(), inBuf.begin());
    }

    // M, S en entree ; en sortie : M et S retardes de N, plus amt x (Mid panoramique par bandes) dans S
    inline void process (double& M, double& S, double amt) noexcept
    {
        inBuf[(size_t) (N - H + inCount)] = (float) M;
        const double sp = outQ[(size_t) inCount];
        const double m = dM[(size_t) dPos], s = dS[(size_t) dPos];
        dM[(size_t) dPos] = M; dS[(size_t) dPos] = S;
        if (++dPos >= N) dPos = 0;
        if (++inCount >= H) { inCount = 0; runFrame(); }
        M = m;
        S = s + amt * sp;
    }
};
}
