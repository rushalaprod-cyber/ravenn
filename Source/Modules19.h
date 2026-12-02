#pragma once
#include "Modules.h"

// ravenn 1.9 : nouveaux modules
namespace gdsp
{
//==============================================================================
// BASS DEPTH 2 (sans resonance). D'apres la litterature "virtual bass" :
//  - les harmoniques sont generees sur une bande grave isolee (30-120 Hz)
//  - CONTROLE DE NIVEAU AUTOMATIQUE : le signal est normalise par son enveloppe
//    avant la non-linearite -> le taux d'harmoniques ne depend plus du volume
//  - non-linearite douce de type Tchebychev (T2 + T3) : une sinusoide ne donne
//    QUE les harmoniques 2 et 3, beaucoup moins d'intermodulation que |x|
//  - passe-bas apres generation (on ne garde pas les harmoniques hautes)
//  - le renfort de sub est LARGE (shelf, pas une cloche etroite) et DYNAMIQUE :
//    il recule quand une note s'accumule (le "one-note bass" qui resonne).
struct BassDepth
{
    Biquad hp1, lp1a, lp1b, post1, post2, shelf;
    DCBlock dc;
    double fs = 0, env = 0, eA = 0, eR = 0, fast = 0, slow = 0, cF = 0, cS = 0;
    double gNow = 0, lastAmt = -1;
    int count = 0;
    double lastDuck = 0;

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        hp1.highpass (fs, 28.0, 0.7);
        lp1a.lowpass (fs, 120.0, 0.7071); lp1b.lowpass (fs, 120.0, 0.7071);
        post1.lowpass (fs, 280.0, 0.7071); post2.lowpass (fs, 280.0, 0.7071);
        dc.set (fs, 20.0);
        eA = 1.0 - std::exp (-1.0 / (0.008 * fs));
        eR = 1.0 - std::exp (-1.0 / (0.120 * fs));
        cF = 1.0 - std::exp (-1.0 / (0.060 * fs));
        cS = 1.0 - std::exp (-1.0 / (1.500 * fs));
        shelf.lowShelf (fs, 70.0, 0.55, 0.0);
        gNow = 0; lastAmt = -1; count = 0;
        reset();
    }
    void reset() noexcept
    {
        for (auto* b : { &hp1, &lp1a, &lp1b, &post1, &post2, &shelf }) b->reset();
        dc.reset(); env = fast = slow = 0;
    }

    inline double process (double m, double amount) noexcept
    {
        if (amount <= 0.0 && std::abs (gNow) < 0.01) return m;
        const double b = lp1b.process (lp1a.process (hp1.process (m)));
        // enveloppe + controle de niveau automatique
        const double a = std::abs (b);
        env += (a > env ? eA : eR) * (a - env);
        const double norm = 1.0 / (env * 1.4142 + 1e-6);
        const double u = std::clamp (b * norm, -1.0, 1.0);
        // Tchebychev : T2 = 2u^2 - 1 (2e harmonique), T3 = 4u^3 - 3u (3e harmonique)
        const double h = 0.55 * (2.0 * u * u - 1.0) + 0.30 * (4.0 * u * u * u - 3.0 * u);
        double harm = dc.process (h * env * 1.4142);
        harm = post2.process (post1.process (harm));
        // renfort de sub dynamique : recule si le grave court depasse sa moyenne longue
        const double e2 = b * b;
        fast += cF * (e2 - fast);
        slow += cS * (e2 - slow);
        if (++count >= 32)
        {
            count = 0;
            const double over = 10.0 * std::log10 ((fast + 1e-12) / (slow + 1e-12));   // dB au-dessus de la moyenne
            const double duck = std::clamp ((over - 1.5) / 4.5, 0.0, 1.0);
            lastDuck = duck;
            const double target = amount * 4.5 * (1.0 - duck);
            gNow += 0.25 * (target - gNow);
            shelf.lowShelf (fs, 70.0, 0.55, gNow);
        }
        return shelf.process (m + amount * 0.9 * harm);
    }
};

//==============================================================================
// MULTIBAND LEARN : mesure le niveau (RMS + crete) de 4 bandes pendant l'ecoute
struct BandMeter4
{
    std::array<BandFilter, 4> f;
    std::array<double, 4> sum {}, peak {};
    double n = 0;
    void set (double fs, double x1, double x2, double x3)
    {
        f[0].set (fs, 0, x1); f[1].set (fs, x1, x2); f[2].set (fs, x2, x3); f[3].set (fs, x3, 0);
        for (auto& b : f) b.reset();
        sum.fill (0); peak.fill (0); n = 0;
    }
    inline void process (double m) noexcept
    {
        for (int k = 0; k < 4; ++k)
        {
            const double v = f[(size_t) k].process (m);
            sum[(size_t) k] += v * v;
            peak[(size_t) k] = std::max (peak[(size_t) k], std::abs (v));
        }
        n += 1;
    }
    double rmsDb (int k) const { return 10.0 * std::log10 (sum[(size_t) k] / std::max (1.0, n) + 1e-20); }
    double peakDb (int k) const { return 20.0 * std::log10 (peak[(size_t) k] + 1e-12); }
};

} // namespace gdsp

namespace gdsp
{
//==============================================================================
// DECORRELATEUR (dispersion de phase) : cascade de passe-tout du 2e ordre a des
// frequences differentes. Ajoute au Side, une copie decorrelee du Mid elargit
// vraiment l'image (la correlation inter-canaux baisse) et s'ANNULE en mono :
// L = M + S + k*D, R = M - S - k*D  ->  L + R = 2M.
struct Decorrelator
{
    // 2.0.1 : ETALEMENT SPECTRAL (panoramique dependant de la frequence, d'apres Gerzon).
    // Au lieu de dephaser (ce qui donnait de la "phasiness" et une image qui reste au centre),
    // on repartit l'energie : une bande sur deux part un peu a gauche, la suivante un peu a
    // droite. Filtres passe-bande alternes de signe -> gain qui ondule avec la frequence, sans
    // ecart de phase notable entre L et R. Ajoute au Side : L = M(1 + kH), R = M(1 - kH),
    // donc la somme mono L + R = 2M reste exacte.
    static constexpr int nb = 10;
    std::array<Biquad, nb> bp;
    std::array<double, nb> sign {};
    double fs = 0;
    void prepare (double sampleRate, double fromHz)
    {
        fs = sampleRate;
        const double f0 = std::max (300.0, fromHz);
        for (int i = 0; i < nb; ++i)
        {
            const double f = f0 * std::pow (1.55, (double) i);
            if (f < fs * 0.45) bp[(size_t) i].bandpass (fs, f, 1.25); else bp[(size_t) i].set (0, 0, 0, 1, 0, 0);
            sign[(size_t) i] = (i & 1) ? -1.0 : 1.0;
        }
        reset();
    }
    void reset() noexcept { for (auto& b : bp) b.reset(); }
    inline double process (double m) noexcept
    {
        double y = 0;
        for (int i = 0; i < nb; ++i) y += sign[(size_t) i] * bp[(size_t) i].process (m);
        return 1.6 * y;
    }
};
//==============================================================================
// WIDTH 2 : largeur percue, pas seulement un gain de Side.
//  > 100 % : gain de Side modere + copie decorrelee du Mid (au-dessus de ~350 Hz)
//            + "shuffling" de Gerzon (le Side grave 150-700 Hz legerement remonte)
//  < 100 % : on resserre simplement le Side.
// Mono : la part decorrelee s'annule, la somme L+R est intacte.
struct WidthPro
{
    Decorrelator dec;
    Biquad shuffle;
    double fs = 0, lastW = -1;
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        dec.prepare (fs, 350.0);
        shuffle.peak (fs, 380.0, 0.5, 0.0);
        lastW = -1;
    }
    void reset() noexcept { dec.reset(); shuffle.reset(); }
    // w : largeur (1 = neutre, 2 = 200 %) ; protect : 0..1, reduit la part decorrelee si le Side est deja fort
    inline void process (double& M, double& S, double w) noexcept
    {
        if (w != lastW)
        {
            lastW = w;
            shuffle.peak (fs, 380.0, 0.5, w > 1.0 ? (w - 1.0) * 4.0 : 0.0);   // 2.3 : jusqu a +4 dB a 200 %
        }
        if (w <= 1.0) { S *= w; return; }
        const double e = w - 1.0;                          // 0..1
        const double d = dec.process (M);
        S = shuffle.process (S) * (1.0 + 0.85 * e);   // 2.3b : la part "inventee" passe par la stereo spectrale (pas de phase)
        juce::ignoreUnused (d);
    }
};
} // namespace gdsp

namespace gdsp
{
//==============================================================================
// LIQUID : "bande qui fond". Deux voix de delai module par un LFO lent et aleatoire
// (L et R en opposition), phaser doux a 4 passe-tout, filtre qui respire dans les aigus.
// Melange a puissance constante : le niveau ne saute pas quand on monte LIQUID.
struct LiquidFx
{
    static constexpr int maxDelay = 4096;
    std::array<std::array<float, maxDelay>, 2> buf {};
    int w = 0;
    double fs = 48000, ph1 = 0, ph2 = 0.37, ph3 = 0.71, rnd = 0, rndT = 0, rndC = 0, rndAcc = 0;
    std::array<std::array<double, 4>, 2> apz {};
    std::array<Biquad, 2> breathe;
    int coefCount = 0;
    uint32_t seed = 12345u;
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        for (auto& b : buf) b.fill (0.f);
        for (auto& a : apz) a.fill (0.0);
        for (auto& b : breathe) { b.lowpass (fs, 14000.0, 0.6); b.reset(); }
        w = 0; rndC = 1.0 - std::exp (-1.0 / (0.25 * fs));
    }
    inline double frac (double v) { return v - std::floor (v); }
    inline float readAt (int c, double d) const
    {
        double rp = (double) w - d;
        while (rp < 0) rp += maxDelay;
        const int i0 = (int) rp, i1 = (i0 + 1) % maxDelay;
        const double f = rp - (double) i0;
        return (float) (buf[(size_t) c][(size_t) (i0 % maxDelay)] * (1.0 - f) + buf[(size_t) c][(size_t) i1] * f);
    }
    inline void process (double* x, int nch, double amt) noexcept
    {
        if (amt <= 0.0) return;
        // LFO : deux sinus lents + une derive aleatoire lissee (mouvement organique, jamais periodique)
        ph1 = frac (ph1 + 0.21 / fs); ph2 = frac (ph2 + 0.53 / fs); ph3 = frac (ph3 + 0.09 / fs);
        if (--coefCount <= 0)
        {
            coefCount = 64;
            seed = seed * 1664525u + 1013904223u;
            rndT = ((double) (seed >> 8) / 16777216.0) * 2.0 - 1.0;
        }
        rnd += rndC * (rndT - rnd);
        const double l1 = std::sin (2.0 * pi * ph1), l2 = std::sin (2.0 * pi * ph2), l3 = std::sin (2.0 * pi * ph3);
        const double mod = 0.55 * l1 + 0.25 * l2 + 0.35 * rnd;
        const double baseMs = 7.0, depthMs = 1.0 + 3.5 * amt;
        // phaser : frequence des passe-tout balayee lentement (300 Hz - 3 kHz)
        const double pf = 300.0 * std::pow (10.0, 1.0 + l3);
        const double t = std::tan (pi * std::min (pf, fs * 0.45) / fs), apc = (t - 1.0) / (t + 1.0);
        if (coefCount == 64)
            for (auto& b : breathe) b.lowpass (fs, 9000.0 + 6000.0 * (0.5 + 0.5 * l2) * (1.0 - 0.6 * amt), 0.6);
        const double wet = 0.5 * amt, dryG = std::cos (wet * pi * 0.5), wetG = std::sin (wet * pi * 0.5) * 1.15;
        for (int c = 0; c < nch; ++c)
        {
            buf[(size_t) c][(size_t) w] = (float) x[c];
            const double m = c == 0 ? mod : -mod;
            const double d = (baseMs + depthMs * m) * 0.001 * fs;
            double y = readAt (c, std::clamp (d, 2.0, (double) maxDelay - 4.0));
            for (int k = 0; k < 4; ++k)
            {
                auto& z = apz[(size_t) c][(size_t) k];
                const double o = apc * y + z;
                z = y - apc * o;
                y = o;
            }
            y = breathe[(size_t) c].process (y);
            x[c] = dryG * x[c] + wetG * y;
        }
        w = (w + 1) % maxDelay;
    }
};
} // namespace gdsp
