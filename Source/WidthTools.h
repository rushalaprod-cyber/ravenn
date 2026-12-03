#pragma once
// ravenn 2.6 : outils de largeur "naturels"
//  - WidthKeeper : les etages qui ajoutent du centre (talon, kick, clipper, saturation, intensity)
//    resserrent l'image apres l'etage stereo. On mesure le rapport Side/Mid sur deux segments de la
//    chaine (4 -> avant multibande, apres multibande -> avant limiteur) et on rend au Side ce qu'il a
//    perdu, en 2 bandes, sans jamais retrecir. Le multibande (choix mid/side voulus) est exclu.
//  - SideLift : EQ du Side (plateau doux), la facon la plus naturelle d'elargir (pas de phase,
//    on fa?onne ce qui existe deja).
#include <cmath>
#include <algorithm>

namespace gdsp
{
struct OnePoleLP
{
    double a = 0.0, z = 0.0;
    void set (double fc, double fs) { a = 1.0 - std::exp (-2.0 * 3.141592653589793 * fc / fs); }
    inline double process (double x) noexcept { z += a * (x - z); return z; }
    void reset() { z = 0.0; }
};

struct WidthKeeper
{
    static constexpr double splitHz = 1200.0;
    struct Point { OnePoleLP lm, ls; double m[2] {}, s[2] {}; };
    Point pt[4];                       // 0 = entree A, 1 = sortie A, 2 = entree B, 3 = sortie B
    OnePoleLP applyLP;
    double env = 0.0, gs = 0.0;        // coefficients d'enveloppe (~0,5 s) et de lissage du gain (~0,3 s)
    double g[2] { 1.0, 1.0 };

    void prepare (double fs)
    {
        for (auto& p : pt) { p.lm.set (splitHz, fs); p.ls.set (splitHz, fs); }
        applyLP.set (splitHz, fs);
        env = 1.0 - std::exp (-1.0 / (0.5 * fs));
        gs  = 1.0 - std::exp (-1.0 / (0.3 * fs));
        reset();
    }
    void reset()
    {
        for (auto& p : pt) { p.lm.reset(); p.ls.reset(); p.m[0] = p.m[1] = p.s[0] = p.s[1] = 1e-12; }
        applyLP.reset(); g[0] = g[1] = 1.0;
    }
    inline void measure (int k, double M, double S) noexcept
    {
        auto& p = pt[k];
        const double ml = p.lm.process (M), sl = p.ls.process (S), mh = M - ml, sh = S - sl;
        p.m[0] += env * (ml * ml - p.m[0]); p.s[0] += env * (sl * sl - p.s[0]);
        p.m[1] += env * (mh * mh - p.m[1]); p.s[1] += env * (sh * sh - p.s[1]);
    }
    void measureBlock (int k, float* const* ch, int nch, int n) noexcept
    {
        if (nch < 2) return;
        for (int i = 0; i < n; ++i)
            measure (k, 0.5 * ((double) ch[0][i] + ch[1][i]), 0.5 * ((double) ch[0][i] - ch[1][i]));
    }
    // rapport (S/M entree) / (S/M sortie) d'un segment, en energie
    double loss (int in, int out, int b) const
    {
        const auto& a = pt[in]; const auto& c = pt[out];
        if (a.s[b] < 1e-10 || c.s[b] < 1e-12) return 1.0;          // pas de Side a proteger
        return (a.s[b] / a.m[b]) / (c.s[b] / c.m[b]);
    }
    // a appeler par echantillon, juste avant le limiteur (M, S modifies)
    inline void apply (double& M, double& S, double amount) noexcept
    {
        measure (3, M, S);
        for (int b = 0; b < 2; ++b)
        {
            const double l = loss (0, 1, b) * loss (2, 3, b);
            const double target = 1.0 + amount * (std::clamp (std::sqrt (l), 1.0, 1.8) - 1.0);
            g[b] += gs * (target - g[b]);
        }
        const double sl = applyLP.process (S);
        S = S + (g[0] - 1.0) * sl + (g[1] - 1.0) * (S - sl);
    }
};

// EQ du Side : un plateau doux au-dessus de fc (S += k x passe-haut(S))
struct SideLift
{
    OnePoleLP lp;
    void prepare (double fc, double fs) { lp.set (fc, fs); lp.reset(); }
    inline double process (double S, double k) noexcept { const double l = lp.process (S); return S + k * (S - l); }
};
}
