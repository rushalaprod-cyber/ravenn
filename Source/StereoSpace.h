#pragma once
// ravenn 2.7 : STEREO SPACE. Nouveau moteur de largeur : il elargit la stereo qui EXISTE deja,
// il n invente rien a partir du mono (une source mono reste mono).
//
// Principe (STFT, racine de Hann, recouvrement 75 %, gains reels = aucune phase ajoutee) :
//  - par bande de frequence, le Side est separe en deux parts (decomposition primaire / ambiance,
//    facon Avendano-Jot / Faller, par moindres carres) :
//      primaire  = part du Side previsible depuis le Mid (instruments panoraMIques)
//      ambiance  = le reste (reverbe, pads, doublages, tout ce qui est decorrele)
//  - WIDTH : tout le Side plus large (les instruments partent vers l exterieur, l ambiance s ouvre)
//  - 3D    : seulement l ambiance plus grande, surtout en haut-medium / aigu et un peu dans
//            le bas-medium (shuffling de Gerzon) : la piece grandit, les instruments restent a leur place.
//  - Le Mid n est JAMAIS touche (il est seulement retarde) : la somme mono est exactement l entree.
//  - Graves proteges : rien n est elargi sous ~120 Hz.
//  - Garde de correlation : le Side de sortie ne depasse pas ~0,85 x le Mid par bande
//    (jamais d image en opposition de phase), et on ne retrecit jamais.
#include <juce_dsp/juce_dsp.h>
#include <vector>
#include <complex>
#include <cmath>

namespace gdsp
{
struct StereoSpace
{
    static constexpr int order = 10, N = 1 << order, H = N / 4, K = N / 2 + 1;
    static int latency() { return N; }

    juce::dsp::FFT fft { order };
    std::vector<float> win, inM, inS, accS, outQ, fM, fS;
    std::vector<double> dM, dS, curveW, curveA;   // retards Mid / Side ; courbes WIDTH / 3D par bande
    std::vector<double> cP, cA;                   // 2.8 : sommes cumulees (lissage en O(K))
    bool active = false; int warm = 0;            // 2.8 : au repos (WIDTH = 3D = 0) aucune FFT
    // 2.8 : largeur PAR BANDES (3 bandes, 0..2, 1 = neutre ; < 1 resserre, > 1 elargit), facon Vitamin
    std::vector<double> bandMul;
    double bw[3] { 1, 1, 1 }, bx1 = 200, bx2 = 4000, bKey = -1;
    std::vector<double> pm, ps, gP, gA, tmpP, tmpA;
    std::vector<std::complex<double>> cms;
    std::vector<int> lo, hi;                      // lissage en frequence (~1/6 octave)
    int inCount = 0, dPos = 0;
    float norm = 1.f;
    double fs = 0, aStat = 0.9, width = 0, depth = 0, wTarget = 0, dTarget = 0;

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        win.resize ((size_t) N);
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N));
        inM.assign ((size_t) N, 0.f); inS.assign ((size_t) N, 0.f); accS.assign ((size_t) N, 0.f);
        outQ.assign ((size_t) H, 0.f); fM.assign ((size_t) (2 * N), 0.f); fS.assign ((size_t) (2 * N), 0.f);
        dM.assign ((size_t) N, 0.0); dS.assign ((size_t) N, 0.0);
        cP.assign ((size_t) K + 1, 0.0); cA.assign ((size_t) K + 1, 0.0);
        pm.assign ((size_t) K, 0.0); ps.assign ((size_t) K, 0.0); cms.assign ((size_t) K, {});
        gP.assign ((size_t) K, 1.0); gA.assign ((size_t) K, 1.0); tmpP.assign ((size_t) K, 1.0); tmpA.assign ((size_t) K, 1.0);
        curveW.assign ((size_t) K, 0.0); curveA.assign ((size_t) K, 0.0);
        lo.assign ((size_t) K, 0); hi.assign ((size_t) K, 0);
        bandMul.assign ((size_t) K, 1.0); bKey = -1;
        const double sixth = std::pow (2.0, 1.0 / 12.0);
        for (int k = 0; k < K; ++k)
        {
            const double f = juce::jmax (1.0, (double) k * fs / (double) N);
            // bas protege : 0 sous 100 Hz, plein a partir de 220 Hz (rampe log)
            const double bass = juce::jlimit (0.0, 1.0, std::log2 (f / 100.0) / std::log2 (220.0 / 100.0));
            // extreme aigu adouci au-dessus de 14 kHz (sifflantes, souffle)
            const double top = f > 14000.0 ? juce::jlimit (0.4, 1.0, 1.0 - 0.6 * std::log2 (f / 14000.0)) : 1.0;
            curveW[(size_t) k] = bass * top;
            // 3D : bosse bas-medium (Gerzon, 200-700 Hz) + plateau presence / air (> 1,5 kHz)
            const double lf = std::log2 (f / 380.0);
            const double lowMid = 0.55 * std::exp (-lf * lf / (2.0 * 0.8 * 0.8));
            const double air = juce::jlimit (0.0, 1.0, std::log2 (f / 1500.0) / 2.0 + 0.5);
            curveA[(size_t) k] = bass * top * juce::jmin (1.0, lowMid + air);
            lo[(size_t) k] = juce::jlimit (0, K - 1, (int) std::floor (k / sixth));
            hi[(size_t) k] = juce::jlimit (0, K - 1, (int) std::ceil (k * sixth));
        }
        // statistiques lissees ~70 ms
        aStat = std::exp (-1.0 / (0.07 * fs / (double) H));
        {   // normalisation mesuree : gains 1 -> sortie = entree
            std::vector<float> t ((size_t) (2 * N), 0.f);
            for (int i = 0; i < N; ++i) t[(size_t) i] = win[(size_t) i];
            fft.performRealOnlyForwardTransform (t.data());
            fft.performRealOnlyInverseTransform (t.data());
            double s = 0.0, w = 0.0;
            for (int i = 0; i < N; ++i) { s += t[(size_t) i] * win[(size_t) i]; w += win[(size_t) i] * win[(size_t) i]; }
            norm = (float) (1.0 / (2.0 * (s / w)));
        }
        reset();
    }

    void reset()
    {
        std::fill (inM.begin(), inM.end(), 0.f); std::fill (inS.begin(), inS.end(), 0.f);
        std::fill (accS.begin(), accS.end(), 0.f); std::fill (outQ.begin(), outQ.end(), 0.f);
        std::fill (dM.begin(), dM.end(), 0.0); std::fill (dS.begin(), dS.end(), 0.0);
        active = false; warm = 0;
        std::fill (pm.begin(), pm.end(), 0.0); std::fill (ps.begin(), ps.end(), 0.0);
        std::fill (cms.begin(), cms.end(), std::complex<double>());
        std::fill (gP.begin(), gP.end(), 1.0); std::fill (gA.begin(), gA.end(), 1.0);
        inCount = 0; dPos = 0; width = wTarget; depth = dTarget;
    }

    // w, d : 0..1 (lus a chaque trame, lisses)
    void setAmounts (double w, double d) noexcept { wTarget = juce::jlimit (0.0, 1.0, w); dTarget = juce::jlimit (0.0, 1.0, d); }

    // largeur par bandes : w0 / w1 / w2 (0..2), coupures x1 < x2 en Hz
    void setBands (double w0, double w1, double w2, double x1, double x2) noexcept
    {
        bw[0] = juce::jlimit (0.0, 2.0, w0); bw[1] = juce::jlimit (0.0, 2.0, w1); bw[2] = juce::jlimit (0.0, 2.0, w2);
        bx1 = juce::jlimit (40.0, 16000.0, x1); bx2 = juce::jlimit (bx1 * 1.2, 20000.0, x2);
    }
    bool bandsNeutral() const noexcept { return std::abs (bw[0] - 1.0) + std::abs (bw[1] - 1.0) + std::abs (bw[2] - 1.0) < 1e-4; }

    void updateBands()
    {
        const double key = bw[0] + 3.1 * bw[1] + 7.3 * bw[2] + 1e-3 * bx1 + 1e-6 * bx2;
        if (key == bKey) return;
        bKey = key;
        auto st = [] (double t) { t = juce::jlimit (0.0, 1.0, t); return t * t * (3.0 - 2.0 * t); };
        for (int k = 0; k < K; ++k)
        {   // transitions douces (~2/3 d octave) : pas de marche d escalier entre les bandes
            const double f = juce::jmax (1.0, (double) k * fs / (double) N);
            const double t1 = st (std::log2 (f / bx1) * 1.5 + 0.5), t2 = st (std::log2 (f / bx2) * 1.5 + 0.5);
            bandMul[(size_t) k] = bw[0] * (1.0 - t1) + t1 * ((1.0 - t2) * bw[1] + t2 * bw[2]);
        }
    }

    void runFrame()
    {
        for (int i = 0; i < N; ++i) { fM[(size_t) i] = inM[(size_t) i] * win[(size_t) i]; fS[(size_t) i] = inS[(size_t) i] * win[(size_t) i]; }
        std::fill (fM.begin() + N, fM.end(), 0.f); std::fill (fS.begin() + N, fS.end(), 0.f);
        fft.performRealOnlyForwardTransform (fM.data());
        fft.performRealOnlyForwardTransform (fS.data());
        width += 0.35 * (wTarget - width); depth += 0.35 * (dTarget - depth);
        updateBands();
        const double a = aStat, b = 1.0 - aStat;
        // gains bruts par bande
        for (int k = 0; k < K; ++k)
        {
            const std::complex<double> M (fM[(size_t) (2 * k)], fM[(size_t) (2 * k + 1)]), S (fS[(size_t) (2 * k)], fS[(size_t) (2 * k + 1)]);
            // 2.8 : attaques (energie instantanee >> moyenne) : on les garde devant et au centre,
            // ce sont les queues / l ambiance qui s ouvrent et reculent -> profondeur naturelle
            const double eNow = std::norm (M) + std::norm (S), eAvg = pm[(size_t) k] + ps[(size_t) k] + 1e-18;
            const double onset = juce::jlimit (0.0, 1.0, (eNow / eAvg - 1.6) / 3.0);
            pm[(size_t) k] = a * pm[(size_t) k] + b * std::norm (M);
            ps[(size_t) k] = a * ps[(size_t) k] + b * std::norm (S);
            cms[(size_t) k] = a * cms[(size_t) k] + b * (S * std::conj (M));
            const double Pm = pm[(size_t) k] + 1e-18, Ps = ps[(size_t) k] + 1e-18;
            const double Pprim = juce::jmin (Ps, std::norm (cms[(size_t) k]) / Pm);   // part du Side expliquee par le Mid
            const double Pamb = juce::jmax (0.0, Ps - Pprim);
            const double cw = curveW[(size_t) k], ca = curveA[(size_t) k];
            const double bm = bandMul[(size_t) k];
            // 2.8 : plage elargie ; WIDTH ouvre tout le Side, 3D surtout l ambiance (queues, pas les attaques)
            double g1 = (1.0 + width * 2.0 * cw * (1.0 - 0.4 * onset)) * bm;                           // primaire
            double g2 = (1.0 + width * 2.8 * cw * (1.0 - 0.4 * onset) + depth * 4.0 * ca * (1.0 - 0.75 * onset)) * bm; // ambiance
            // garde de correlation : Side de sortie <= 0,92 Mid (L et R jamais en opposition)
            const double floorG = juce::jmin (1.0, bm);
            const double pout = g1 * g1 * Pprim + g2 * g2 * Pamb;
            const double lim = juce::jmax (Ps * floorG * floorG, 0.92 * Pm);
            if (pout > lim)
            {
                const double r = std::sqrt (lim / pout);
                g1 = juce::jmax (floorG, g1 * r); g2 = juce::jmax (floorG, g2 * r);
            }
            tmpP[(size_t) k] = g1; tmpA[(size_t) k] = g2;
        }
        // lissage en frequence (moyenne sur ~1/6 octave) puis dans le temps : pas de "bruit musical"
        for (int k = 0; k < K; ++k) { cP[(size_t) k + 1] = cP[(size_t) k] + tmpP[(size_t) k]; cA[(size_t) k + 1] = cA[(size_t) k] + tmpA[(size_t) k]; }
        for (int k = 0; k < K; ++k)
        {
            const int l = lo[(size_t) k], h = hi[(size_t) k];
            const double sp = cP[(size_t) h + 1] - cP[(size_t) l], sa = cA[(size_t) h + 1] - cA[(size_t) l];
            const double inv = 1.0 / (double) (h - l + 1);
            gP[(size_t) k] += 0.5 * (sp * inv - gP[(size_t) k]);
            gA[(size_t) k] += 0.5 * (sa * inv - gA[(size_t) k]);
        }
        // Side de sortie = gP x primaire + gA x ambiance, primaire = alpha x Mid (alpha = Cms / Pm)
        for (int k = 0; k < K; ++k)
        {
            const std::complex<double> M (fM[(size_t) (2 * k)], fM[(size_t) (2 * k + 1)]), S (fS[(size_t) (2 * k)], fS[(size_t) (2 * k + 1)]);
            std::complex<double> alpha = cms[(size_t) k] / (pm[(size_t) k] + 1e-18);
            // la part primaire ne peut pas depasser le Side lui-meme
            const double am = std::abs (alpha) * std::sqrt (pm[(size_t) k] + 1e-18), sm = std::sqrt (ps[(size_t) k] + 1e-18);
            if (am > sm) alpha *= sm / am;
            const std::complex<double> prim = alpha * M, amb = S - prim;
            const std::complex<double> out = gP[(size_t) k] * prim + gA[(size_t) k] * amb;
            fS[(size_t) (2 * k)] = (float) out.real(); fS[(size_t) (2 * k + 1)] = (float) out.imag();
        }
        fft.performRealOnlyInverseTransform (fS.data());
        for (int i = 0; i < N; ++i) accS[(size_t) i] += fS[(size_t) i] * win[(size_t) i] * norm;
        for (int i = 0; i < H; ++i) outQ[(size_t) i] = accS[(size_t) i];
        std::move (accS.begin() + H, accS.end(), accS.begin());
        std::fill (accS.end() - H, accS.end(), 0.f);
        std::move (inM.begin() + H, inM.end(), inM.begin());
        std::move (inS.begin() + H, inS.end(), inS.begin());
    }

    // M, S en entree ; en sortie : M retarde de N (intact), S elargi (meme retard)
    inline void process (double& M, double& S) noexcept
    {
        inM[(size_t) (N - H + inCount)] = (float) M;
        inS[(size_t) (N - H + inCount)] = (float) S;
        const double m = dM[(size_t) dPos], sd = dS[(size_t) dPos];
        dM[(size_t) dPos] = M; dS[(size_t) dPos] = S;
        if (++dPos >= N) dPos = 0;
        // actif : Side traite ; au repos ou pendant le demarrage : Side seulement retarde (identique)
        const double s = (active && warm == 0) ? (double) outQ[(size_t) inCount] : sd;
        if (++inCount >= H) { inCount = 0; frame(); }
        M = m; S = s;
    }

    void frame()
    {
        const bool want = wTarget > 0.0 || dTarget > 0.0 || width > 1e-4 || depth > 1e-4 || ! bandsNeutral();
        if (want)
        {
            if (! active)
            {   // reprise : on recharge le recouvrement (4 trames) avant de basculer sur le Side traite
                active = true; warm = N / H;
                std::fill (accS.begin(), accS.end(), 0.f);
                std::fill (gP.begin(), gP.end(), 1.0); std::fill (gA.begin(), gA.end(), 1.0);
                if (! bandsNeutral()) { bKey = -1; updateBands(); std::copy (bandMul.begin(), bandMul.end(), gP.begin()); std::copy (bandMul.begin(), bandMul.end(), gA.begin()); }
            }
            runFrame();
            if (warm > 0) --warm;
        }
        else
        {
            active = false; width = depth = 0.0;
            std::move (inM.begin() + H, inM.end(), inM.begin());
            std::move (inS.begin() + H, inS.end(), inS.begin());
        }
    }
};
}
