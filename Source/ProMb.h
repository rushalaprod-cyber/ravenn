#pragma once
// ravenn 2.3 : multibande a bandes libres (facon Pro-MB, "dynamic phase").
// Chaque bande isole sa zone avec un passe-bande SVF (TPT, normalise a 1 au centre) et
// applique son gain par y = x + (g - 1) * bp(x) : a g = 1 la bande est parfaitement
// transparente (aucune coloration de phase). Detection stereo liee, enveloppe en dB,
// genou doux, compression ou expansion vers le bas, plage maximale (range).
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>

namespace pmb
{
    constexpr int maxBands = 8;
    inline const float defaultFreq[maxBands] = { 60.f, 160.f, 400.f, 1000.f, 2500.f, 5000.f, 9000.f, 14000.f };

    // Q d'un passe-bande pour une largeur donnee en octaves
    inline double qFromOctaves (double oct)
    {
        const double p = std::pow (2.0, oct);
        return std::sqrt (p) / (p - 1.0);
    }

    struct Settings
    {
        bool on = false, solo = false, byp = false;
        int mode = 0;     // 0 compress (baisse au-dessus), 1 expand (baisse en dessous), 2 boost (monte au-dessus), 3 lift (monte en dessous)
        int stereo = 0;   // 0 stereo, 1 mid, 2 side, 3 left, 4 right
        double freq = 1000.0, width = 1.5, thr = -24.0, ratio = 3.0, range = 12.0, att = 10.0, rel = 150.0, knee = 6.0, gain = 0.0;
    };

    struct Band
    {
        // SVF TPT (Zavalishin) : un etat par canal
        double g = 0.0, k = 1.0, a1 = 0.0, a2 = 0.0, a3 = 0.0;
        double ic1[2] {}, ic2[2] {};
        double env = -120.0, gDb = 0.0, aAtt = 0.0, aRel = 0.0, aSm = 0.0;
        double grMin = 0.0;

        void setCoefs (double fs, double freq, double widthOct)
        {
            const double f = juce::jlimit (15.0, 0.45 * fs, freq);
            const double q = qFromOctaves (juce::jlimit (0.15, 6.0, widthOct));
            g = std::tan (juce::MathConstants<double>::pi * f / fs);
            k = 1.0 / q;
            a1 = 1.0 / (1.0 + g * (g + k)); a2 = g * a1; a3 = g * a2;
        }
        void setTimes (double fs, double attMs, double relMs)
        {
            aAtt = std::exp (-1.0 / (juce::jmax (0.05, attMs) * 0.001 * fs));
            aRel = std::exp (-1.0 / (juce::jmax (5.0, relMs) * 0.001 * fs));
            aSm  = std::exp (-1.0 / (0.002 * fs));   // lissage du gain applique (pas de zip)
        }
        void reset() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0.0; env = -120.0; gDb = 0.0; }

        // passe-bande normalise (gain 1 au centre)
        inline double bp (int c, double x)
        {
            const double v3 = x - ic2[c];
            const double v1 = a1 * ic1[c] + a2 * v3;
            const double v2 = ic2[c] + a2 * ic1[c] + a3 * v3;
            ic1[c] = 2.0 * v1 - ic1[c];
            ic2[c] = 2.0 * v2 - ic2[c];
            return k * v1;
        }

        // gain (dB) a partir du niveau detecte (dB)
        static double computer (const Settings& s, double lvl)
        {
            // 0 compress / 2 boost : agissent au-dessus du seuil ; 1 expand / 3 lift : en dessous
            const bool below = s.mode == 1 || s.mode == 3, up = s.mode >= 2;
            const double slope = s.mode == 1 ? -(s.ratio - 1.0) : (up ? (1.0 - 1.0 / s.ratio) : (1.0 / s.ratio - 1.0));
            const double W = s.knee;
            const double d = below ? s.thr - lvl : lvl - s.thr;   // > 0 = zone ou la bande agit
            double f;
            if (2.0 * d < -W) f = 0.0;
            else if (W > 0.0 && 2.0 * std::abs (d) <= W) f = (d + W * 0.5) * (d + W * 0.5) / (2.0 * W);   // genou doux
            else f = d;
            return up ? juce::jlimit (0.0, s.range, slope * f) : juce::jlimit (-s.range, 0.0, slope * f);
        }
    };

    struct Engine
    {
        std::array<Band, maxBands> bands;
        std::array<Settings, maxBands> set;
        double fs = 48000.0;

        void prepare (double sampleRate) { fs = sampleRate; reset(); }
        void reset() { for (auto& b : bands) b.reset(); }

        void update()   // une fois par bloc
        {
            for (int b = 0; b < maxBands; ++b)
            {
                bands[(size_t) b].setCoefs (fs, set[(size_t) b].freq, set[(size_t) b].width);
                bands[(size_t) b].setTimes (fs, set[(size_t) b].att, set[(size_t) b].rel);
                bands[(size_t) b].grMin = 0.0;
            }
        }

        // traite un echantillon stereo (x[0..nch-1]) en place
        void process (double* x, int nch)
        {
            bool anySolo = false;
            for (auto& s : set) anySolo |= (s.on && s.solo);
            double soloSum[2] = { 0.0, 0.0 };
            for (int b = 0; b < maxBands; ++b)
            {
                const auto& s = set[(size_t) b];
                auto& bd = bands[(size_t) b];
                if (! s.on) continue;
                // 2.3b : la bande peut traiter le stereo, le Mid, le Side, la gauche ou la droite seulement
                const int sm = nch == 2 ? s.stereo : 0;
                double sig[2] = { x[0], nch > 1 ? x[1] : 0.0 };
                int k = nch;
                if (sm == 1) { sig[0] = 0.5 * (x[0] + x[1]); k = 1; }
                else if (sm == 2) { sig[0] = 0.5 * (x[0] - x[1]); k = 1; }
                else if (sm == 3) { sig[0] = x[0]; k = 1; }
                else if (sm == 4) { sig[0] = x[1]; k = 1; }
                double band[2] = { 0.0, 0.0 };
                double pk = 0.0;
                for (int c = 0; c < k; ++c) { band[c] = bd.bp (c, sig[c]); pk = juce::jmax (pk, std::abs (band[c])); }
                const double lvl = 20.0 * std::log10 (pk + 1.0e-9);
                bd.env = lvl > bd.env ? bd.aAtt * bd.env + (1.0 - bd.aAtt) * lvl : bd.aRel * bd.env + (1.0 - bd.aRel) * lvl;
                if (bd.env < -150.0) bd.env = -150.0;   // pas de denormaux dans l'enveloppe
                const double gr = s.byp ? 0.0 : Band::computer (s, bd.env);
                const double target = gr + (s.byp ? 0.0 : s.gain);
                bd.gDb = bd.aSm * bd.gDb + (1.0 - bd.aSm) * target;
                if (std::abs (gr) > std::abs (bd.grMin)) bd.grMin = gr;   // extreme signe (baisse ou montee)
                const double gl = std::pow (10.0, bd.gDb / 20.0);
                // ou rendre la bande : stereo, Mid (L et R), Side (L et -R), gauche, droite
                auto addTo = [&] (double* dst, double v0, double v1)
                {
                    if (sm == 0) { for (int c = 0; c < nch; ++c) dst[c] += c == 0 ? v0 : v1; }
                    else if (sm == 1) { dst[0] += v0; dst[1] += v0; }
                    else if (sm == 2) { dst[0] += v0; dst[1] -= v0; }
                    else if (sm == 3) dst[0] += v0;
                    else dst[1] += v0;
                };
                if (anySolo)
                {
                    if (s.solo) addTo (soloSum, band[0] * gl, band[1] * gl);
                }
                else
                    addTo (x, (gl - 1.0) * band[0], (gl - 1.0) * band[1]);
            }
            if (anySolo) for (int c = 0; c < nch; ++c) x[c] = soloSum[c];
        }
    };

    // ---- etat enregistre : conversion de l'ancien multibande (4 bandes + EQ dynamique) en bandes libres
    inline void migrateOldMultiband (juce::ValueTree& t)
    {
        auto get = [&t] (const juce::String& id, double def) -> double
        {
            for (auto c : t) if (c.getProperty ("id").toString() == id) return (double) c.getProperty ("value", def);
            return def;
        };
        auto has = [&t] (const juce::String& id) { for (auto c : t) if (c.getProperty ("id").toString() == id) return true; return false; };
        auto put = [&t] (const juce::String& id, double v)
        {
            for (auto c : t) if (c.getProperty ("id").toString() == id) { c.setProperty ("value", v, nullptr); return; }
            juce::ValueTree p ("PARAM"); p.setProperty ("id", id, nullptr); p.setProperty ("value", v, nullptr); t.appendChild (p, nullptr);
        };
        if (has ("pmbOn1") || ! has ("mbThr1")) return;   // deja au nouveau format, ou rien a convertir
        const bool wasOn = get ("mbOn", 0.0) > 0.5;
        const double edges[5] = { 20.0, get ("mbX1", 150.0), get ("mbX2", 1000.0), get ("mbX3", 6000.0), 20000.0 };
        for (int k = 0; k < 4; ++k)
        {
            const juce::String n (k + 1), o (k + 1);
            put ("pmbOn" + n, wasOn ? 1.0 : 0.0);
            put ("pmbFreq" + n, std::sqrt (edges[k] * edges[k + 1]));
            put ("pmbWidth" + n, juce::jlimit (0.5, 5.0, std::log2 (edges[k + 1] / edges[k])));
            put ("pmbThr" + n, get ("mbThr" + o, -18.0));
            put ("pmbRatio" + n, get ("mbRatio" + o, 2.5));
            put ("pmbAtt" + n, get ("mbAtt" + o, 10.0));
            put ("pmbRel" + n, get ("mbRel" + o, 120.0));
            put ("pmbGain" + n, get ("mbGain" + o, 0.0));
            put ("pmbKnee" + n, get ("mbKnee", 6.0));
            put ("pmbRange" + n, 24.0);
            put ("pmbSolo" + n, get ("mbSolo" + o, 0.0));
            put ("pmbByp" + n, get ("mbByp" + o, 0.0));
        }
        // EQ dynamique : une bande qui creuse devient une bande libre de compression
        for (int k = 0; k < 2; ++k)
        {
            const juce::String o (k + 1), n (k + 5);
            const double rg = get ("dynRange" + o, 0.0);
            if (rg >= -0.05) continue;
            put ("pmbOn" + n, 1.0);
            put ("pmbFreq" + n, get ("dynFreq" + o, k == 0 ? 250.0 : 3500.0));
            const double q = juce::jmax (0.3, get ("dynQ" + o, 1.2));
            put ("pmbWidth" + n, juce::jlimit (0.2, 5.0, 2.0 * std::asinh (1.0 / (2.0 * q)) / std::log (2.0)));
            put ("pmbThr" + n, get ("dynThr" + o, -30.0));
            put ("pmbRatio" + n, 4.0);
            put ("pmbRange" + n, -rg);
        }
    }
}
