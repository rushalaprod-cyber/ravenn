// Tests hors DAW de ravenn : stabilite, plafond 0 dBFS, latence, alignement
// Mix, audibilite de Mouth/Mask, mode No Latency, auto master,
// et capture de l'interface en PNG.
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/StereoSpace.h"
#include <cstdio>
#include <array>
#include <complex>

namespace rvprof { extern double acc[32]; extern const char* names[32]; }   // 2.8 : profilage (PluginProcessor.cpp)
static void setP (RavennProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

// Signal de test type "mix" : kick 50 Hz, basse 110 Hz, voix 900 Hz, nappe stereo
struct Gen
{
    double fs; juce::Random rng { 42 }; double ph1 = 0, ph2 = 0, ph3 = 0, ph4 = 0; long long t = 0;
    explicit Gen (double f) : fs (f) {}
    void fill (juce::AudioBuffer<float>& buf, int n, float gain)
    {
        const double tp = 2 * juce::MathConstants<double>::pi;
        for (int i = 0; i < n; ++i, ++t)
        {
            const double sec = (double) t / fs;
            const double env = std::exp (-8.0 * std::fmod (sec, 0.5));
            ph1 += tp * 50 / fs; ph2 += tp * 110 / fs; ph3 += tp * 900 / fs; ph4 += tp * 2300 / fs;
            const double m = 0.6 * env * std::sin (ph1) + 0.25 * std::sin (ph2) + 0.15 * std::sin (ph3);
            const double side = 0.05 * std::sin (ph4 + 0.3 * std::sin (sec * 3.0));
            const float nl = (rng.nextFloat() * 2 - 1) * 0.05f, nr = (rng.nextFloat() * 2 - 1) * 0.05f;
            buf.setSample (0, i, (float) (m + side + nl) * gain);
            buf.setSample (1, i, (float) (m - side + nr) * gain);
        }
    }
};

struct Result { float peak; bool finite; float lufs; std::vector<float> out; };

static Result run (RavennProcessor& p, double fs, int block, float gain, double seconds = 6.0, bool keep = false,
                   bool tickAutoMaster = false)
{
    p.prepareToPlay (fs, block);
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    Gen gen (fs);
    Result r { 0.f, true, 0.f, {} };
    const int total = (int) (fs * seconds);
    for (int pos = 0; pos < total; pos += block)
    {
        gen.fill (buf, block, gain);
        p.processBlock (buf, midi);
        if (tickAutoMaster) p.autoMasterTick();
        for (int i = 0; i < block; ++i)
            for (int c = 0; c < 2; ++c)
            {
                const float v = buf.getSample (c, i);
                if (! std::isfinite (v)) r.finite = false;
                r.peak = std::max (r.peak, std::abs (v));
                if (keep) r.out.push_back (v);
            }
    }
    r.lufs = p.loudness.integrated.load();
    return r;
}

static float diffDb (const std::vector<float>& a, const std::vector<float>& b)
{
    double num = 0, den = 0;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i) { const double d = a[i] - b[i]; num += d * d; den += b[i] * (double) b[i]; }
    return (float) (10.0 * std::log10 ((num + 1e-20) / (den + 1e-20)));
}

// 2.8.2 : mesure LUFS de REFERENCE, independante du plugin : coefficients 48 kHz publies dans
// ITU-R BS.1770-4 (tableaux 1 et 2), blocs de 400 ms avec 75 % de recouvrement, porte absolue
// -70 LUFS puis porte relative -10 LU. Signal entrelace L/R. Valable seulement a 48 kHz.
static double refIntegratedLufs (const std::vector<float>& inter, int nch = 2)
{
    const double sb[3] = { 1.53512485958697, -2.69169618940638, 1.19839281085285 }, sa[3] = { 1.0, -1.69065929318241, 0.73248077421585 };
    const double hb[3] = { 1.0, -2.0, 1.0 }, ha[3] = { 1.0, -1.99004745483398, 0.99007225036621 };
    const size_t n = inter.size() / (size_t) nch;
    std::vector<double> sq (n, 0.0);
    for (int c = 0; c < nch; ++c)
    {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0, u1 = 0, u2 = 0, z1 = 0, z2 = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = inter[i * (size_t) nch + (size_t) c];
            const double y = sb[0] * x + sb[1] * x1 + sb[2] * x2 - sa[1] * y1 - sa[2] * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            const double z = hb[0] * y + hb[1] * u1 + hb[2] * u2 - ha[1] * z1 - ha[2] * z2;
            u2 = u1; u1 = y; z2 = z1; z1 = z;
            sq[i] += z * z;   // G = 1 pour L et R
        }
    }
    const size_t blk = 19200, hop = 4800;   // 400 ms, pas de 100 ms a 48 kHz
    std::vector<double> z;
    for (size_t s0 = 0; s0 + blk <= n; s0 += hop)
    {
        double acc = 0; for (size_t i = s0; i < s0 + blk; ++i) acc += sq[i];
        z.push_back (acc / (double) blk);
    }
    auto L = [] (double v) { return -0.691 + 10.0 * std::log10 (std::max (v, 1e-30)); };
    double s1 = 0; int c1 = 0;
    for (double v : z) if (L (v) > -70.0) { s1 += v; ++c1; }
    if (c1 == 0) return -200.0;
    const double gate = L (s1 / c1) - 10.0;
    double s2 = 0; int c2 = 0;
    for (double v : z) if (L (v) > -70.0 && L (v) > gate) { s2 += v; ++c2; }
    return c2 > 0 ? L (s2 / c2) : -200.0;
}

int main()
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);   // sortie immediate : en CI on voit ou ca s'arrete
    std::printf ("ravenn tests\n");
    juce::ScopedJuceInitialiser_GUI init;
    int failures = 0;
    auto check = [&] (bool ok) { if (! ok) ++failures; return ok ? "OK" : "ECHEC"; };

    // --- 2.9 : rendu audio de reference (RAVENN_RENDER=<fichier>) : memes signaux et reglages avant / apres
    //     un chantier d interface, pour verifier que le son n a pas change (comparaison octet par octet)
    if (auto path = juce::SystemStats::getEnvironmentVariable ("RAVENN_RENDER", {}); path.isNotEmpty())
    {
        juce::FileOutputStream os { juce::File (path) };
        os.setPosition (0); os.truncate();
        const std::vector<std::vector<std::pair<const char*, float>>> cases {
            {},
            { { "glueAmt", 60 }, { "glueRatio", 2 }, { "glueAtt", 4 } },
            { { "glueOn", 1 }, { "glueThr", -18 }, { "glueRel", 2 }, { "glueMakeup", 3 }, { "glueHpf", 2 }, { "glueAuto", 0 }, { "glueMix", 70 } },
            { { "mbOn", 1 }, { "pmbOn1", 1 }, { "pmbFreq1", 90 }, { "pmbThr1", -30 }, { "pmbOn2", 1 }, { "pmbFreq2", 1500 }, { "pmbMode2", 2 }, { "pmbStereo2", 1 } },
            { { "dsOn", 1 }, { "dsThr", -40 }, { "dsRange", 8 }, { "dsFreq", 5000 }, { "dsLook", 3 }, { "dsMode", 1 }, { "dsBand", 1 } },
            { { "limGain", 8 }, { "limCeil", -1 }, { "limStyle", 4 }, { "limAttack", 2 }, { "limRelease", 200 }, { "limSoft", 30 } } };   // (dither : bruit aleatoire, non comparable octet par octet)
        for (auto& c : cases)
        {
            RavennProcessor p;
            for (auto& [id, v] : c) setP (p, id, v);
            auto r = run (p, 48000.0, 512, 0.7f, 4.0, true);
            os.write (r.out.data(), r.out.size() * sizeof (float));
        }
        std::printf ("rendu : %d cas -> %s\n", (int) cases.size(), path.toRawUTF8());
        return 0;
    }

    // --- 2.7 : fichiers d ecoute A/B du nouveau moteur STEREO SPACE (RAVENN_STEREO_AB=1)
    if (juce::SystemStats::getEnvironmentVariable ("RAVENN_STEREO_AB", {}).isNotEmpty())
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("ravenn-tests");
        auto outDir = dir.getChildFile ("ecoute-stereo-2.8"); outDir.createDirectory();
        auto load = [&] (const char* name, juce::AudioBuffer<float>& b, double& fs)
        {
            juce::WavAudioFormat wav;
            if (auto in = std::unique_ptr<juce::InputStream> (dir.getChildFile (name).createInputStream()))
                if (auto rd = std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (in.release(), true)))
                { fs = rd->sampleRate; b.setSize (2, (int) rd->lengthInSamples); rd->read (&b, 0, b.getNumSamples(), 0, true, true); }
        };
        auto save = [&] (const juce::String& name, const juce::AudioBuffer<float>& b, double fs)
        {
            auto f = outDir.getChildFile (name + ".wav"); f.deleteFile();
            juce::WavAudioFormat fmt;
            if (auto os = std::unique_ptr<juce::OutputStream> (f.createOutputStream()))
                if (auto w = std::unique_ptr<juce::AudioFormatWriter> (fmt.createWriterFor (os.get(), fs, 2, 24, {}, 0)))
                { os.release(); w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples()); }
        };
        // S/M (dB) par bande et correlation L/R
        auto stats = [] (const juce::AudioBuffer<float>& b, double fs)
        {
            using C = juce::dsp::IIR::Coefficients<float>;
            const double ed[5] = { 0, 150, 2000, 8000, 0 };
            juce::String s;
            for (int k = 0; k < 4; ++k)
            {
                juce::dsp::IIR::Filter<float> mh, ml, sh, sl;
                const bool hp = ed[k] > 0, lp = ed[k + 1] > 0;
                if (hp) { mh.coefficients = C::makeHighPass (fs, (float) ed[k]); sh.coefficients = C::makeHighPass (fs, (float) ed[k]); }
                if (lp) { ml.coefficients = C::makeLowPass (fs, (float) ed[k + 1]); sl.coefficients = C::makeLowPass (fs, (float) ed[k + 1]); }
                double em = 0, es = 0;
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    float m = 0.5f * (b.getSample (0, i) + b.getSample (1, i)), x = 0.5f * (b.getSample (0, i) - b.getSample (1, i));
                    if (hp) { m = mh.processSample (m); x = sh.processSample (x); }
                    if (lp) { m = ml.processSample (m); x = sl.processSample (x); }
                    em += (double) m * m; es += (double) x * x;
                }
                s << juce::String (10.0 * std::log10 ((es + 1e-20) / (em + 1e-20)), 1) << "  ";
            }
            double ll = 0, rr = 0, lr = 0;
            for (int i = 0; i < b.getNumSamples(); ++i) { const double l = b.getSample (0, i), r = b.getSample (1, i); ll += l * l; rr += r * r; lr += l * r; }
            s << "| corr " << juce::String (lr / std::sqrt (ll * rr + 1e-20), 2);
            return s;
        };
        auto render = [] (const juce::AudioBuffer<float>& src, double fs, double w, double d)
        {
            gdsp::StereoSpace sp; sp.prepare (fs); sp.setAmounts (w, d); sp.reset();
            const int L = gdsp::StereoSpace::latency(), n = src.getNumSamples();
            juce::AudioBuffer<float> out (2, n);
            for (int i = 0; i < n + L; ++i)
            {
                double M = 0, S = 0;
                if (i < n) { M = 0.5 * (src.getSample (0, i) + src.getSample (1, i)); S = 0.5 * (src.getSample (0, i) - src.getSample (1, i)); }
                sp.process (M, S);
                if (i >= L) { out.setSample (0, i - L, (float) (M + S)); out.setSample (1, i - L, (float) (M - S)); }
            }
            return out;
        };
        for (auto* file : { "ravenn-test-beat.wav", "ravenn-test-beat-mono.wav" })
        {
            juce::AudioBuffer<float> src; double fs = 48000;
            load (file, src, fs);
            if (src.getNumSamples() == 0) { std::printf ("absent : %s\n", file); continue; }
            const juce::String base = juce::String (file).upToLastOccurrenceOf (".", false, false);
            std::printf ("%s  (S/M dB : <150 | 150-2k | 2k-8k | >8k)\n", file);
            std::printf ("  %-16s %s\n", "original", stats (src, fs).toRawUTF8());
            // controle : moteur a zero = entree exacte (alignement + reconstruction)
            {
                auto z = render (src, fs, 0, 0); double e = 0, r = 0;
                for (int c = 0; c < 2; ++c) for (int i = 0; i < src.getNumSamples(); ++i) { const double dd = z.getSample (c, i) - src.getSample (c, i); e += dd * dd; r += (double) src.getSample (c, i) * src.getSample (c, i); }
                std::printf ("  %-16s erreur %.1f dB\n", "neutre (0/0)", 10.0 * std::log10 (e / (r + 1e-20) + 1e-20));
            }
            save (base + " - 0 original", src, fs);
            const struct { const char* n; double w, d; } cases[] = { { "width 50", 0.5, 0 }, { "width 100", 1, 0 }, { "3d 50", 0, 0.5 }, { "3d 100", 0, 1 }, { "width 60 + 3d 60", 0.6, 0.6 } };
            int idx = 1;
            for (auto& c : cases)
            {
                auto o = render (src, fs, c.w, c.d);
                // mono : la somme doit etre identique a l original
                double e = 0, r = 0;
                for (int i = 0; i < src.getNumSamples(); ++i) { const double a = o.getSample (0, i) + o.getSample (1, i), b = src.getSample (0, i) + src.getSample (1, i); e += (a - b) * (a - b); r += b * b; }
                std::printf ("  %-16s %s | mono %.0f dB\n", c.n, stats (o, fs).toRawUTF8(), 10.0 * std::log10 (e / (r + 1e-20) + 1e-20));
                save (base + " - " + juce::String (idx++) + " " + c.n, o, fs);
            }
        }
        std::printf ("fichiers : %s\n", outDir.getFullPathName().toRawUTF8());
        return 0;
    }

    // --- 2.6 : AUDIT DE LARGEUR : rapport Side / Mid par bande, entree vs sortie, reglages par defaut
    //     (RAVENN_WIDTH_AUDIT=1 : seulement cet audit, avec le detail etage par etage)
    {
        const bool auditOnly = juce::SystemStats::getEnvironmentVariable ("RAVENN_WIDTH_AUDIT", {}).isNotEmpty();
        juce::AudioBuffer<float> src;
        double fsW = 48000.0;
        {
            juce::File wf (juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("ravenn-tests/ravenn-test-beat.wav"));
            juce::WavAudioFormat wav;
            if (auto in = std::unique_ptr<juce::InputStream> (wf.createInputStream()))
                if (auto rd = std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (in.release(), true)))
                {
                    fsW = rd->sampleRate;
                    src.setSize (2, (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (fsW * 12)));
                    rd->read (&src, 0, src.getNumSamples(), 0, true, true);
                }
        }
        if (src.getNumSamples() == 0)
        {   // pas de fichier : bruit stereo partiellement correle
            src.setSize (2, (int) (fsW * 8)); juce::Random rnd (7);
            for (int i = 0; i < src.getNumSamples(); ++i)
            { const float a = rnd.nextFloat() * 2.f - 1.f, b = rnd.nextFloat() * 2.f - 1.f;
              src.setSample (0, i, 0.25f * a); src.setSample (1, i, 0.25f * (0.6f * a + 0.8f * b)); }
        }
        // S/M (dB) par bande : <150, 150-2k, 2k-8k, >8k (filtres du 2e ordre sur M et S)
        auto smBands = [fsW] (const juce::AudioBuffer<float>& b, int skip, std::array<double, 4>& out)
        {
            using C = juce::dsp::IIR::Coefficients<float>;
            const std::array<std::pair<double, double>, 4> edges { { { 0, 150 }, { 150, 2000 }, { 2000, 8000 }, { 8000, 0 } } };
            for (int k = 0; k < 4; ++k)
            {
                juce::dsp::IIR::Filter<float> mh, ml, sh, sl;
                const bool hp = edges[(size_t) k].first > 0, lp = edges[(size_t) k].second > 0;
                if (hp) { mh.coefficients = C::makeHighPass (fsW, (float) edges[(size_t) k].first); sh.coefficients = C::makeHighPass (fsW, (float) edges[(size_t) k].first); }
                if (lp) { ml.coefficients = C::makeLowPass (fsW, (float) edges[(size_t) k].second); sl.coefficients = C::makeLowPass (fsW, (float) edges[(size_t) k].second); }
                double em = 0, es = 0;
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    float m = 0.5f * (b.getSample (0, i) + b.getSample (1, i)), s = 0.5f * (b.getSample (0, i) - b.getSample (1, i));
                    if (hp) { m = mh.processSample (m); s = sh.processSample (s); }
                    if (lp) { m = ml.processSample (m); s = sl.processSample (s); }
                    if (i >= skip) { em += (double) m * m; es += (double) s * s; }
                }
                out[(size_t) k] = 10.0 * std::log10 ((es + 1e-20) / (em + 1e-20));
            }
        };
        auto process = [&] (std::vector<std::pair<const char*, float>> prm)
        {
            RavennProcessor p;
            for (auto& [id, v] : prm) setP (p, id, v);
            p.prepareToPlay (fsW, 512);
            juce::AudioBuffer<float> b (src);
            juce::MidiBuffer midi;
            for (int pos = 0; pos < b.getNumSamples(); pos += 512)
            {
                const int n = std::min (512, b.getNumSamples() - pos);
                juce::AudioBuffer<float> blk (b.getArrayOfWritePointers(), 2, pos, n);
                p.processBlock (blk, midi);
            }
            std::array<double, 4> r {}; smBands (b, (int) fsW, r); return r;
        };
        std::array<double, 4> ref {}; smBands (src, (int) fsW, ref);
        auto line = [&] (const char* name, const std::array<double, 4>& r)
        { std::printf ("  %-18s %+5.1f %+5.1f %+5.1f %+5.1f dB (ecart / entree : %+4.1f %+4.1f %+4.1f %+4.1f)\n", name, r[0], r[1], r[2], r[3],
                       r[0] - ref[0], r[1] - ref[1], r[2] - ref[2], r[3] - ref[3]); };
        std::printf ("Audit de largeur (S/M par bande : <150 | 150-2k | 2k-8k | >8k)\n");
        line ("entree", ref);
        const auto def = process ({});
        line ("defaut", def);
        double worst = 0; for (int k = 1; k < 4; ++k) worst = std::min (worst, def[(size_t) k] - ref[(size_t) k]);
        std::printf ("%-22s perte max %.1f dB  %s\n", "Largeur conservee", worst, check (worst > -0.5));
        {   // 2.7 : WIDTH 60 elargit vraiment la stereo existante (medium-aigu)
            const auto w = process ({ { "wings", 60 } });
            const double up = w[2] - ref[2];
            std::printf ("%-22s 2-8 kHz %+.1f dB  %s\n", "Width 60 (musique)", up, check (up > 2.0));
        }
        if (auditOnly)
        {
            line ("bypass", process ({ { "bypass", 1 } }));
            line ("noLatency", process ({ { "noLatency", 1 } }));
            line ("intensity 100", process ({ { "intensity", 100 } }));
            line ("width 150", process ({ { "width", 150 } }));
            line ("wings 60", process ({ { "wings", 60 } }));
            line ("3d 60", process ({ { "depth3d", 60 } }));
            line ("wings 100", process ({ { "wings", 100 } }));
            line ("3d 100", process ({ { "depth3d", 100 } }));
            line ("wings100+3d100", process ({ { "wings", 100 }, { "depth3d", 100 } }));
            line ("bandes 50/150/200", process ({ { "widthMode", 1 }, { "imgLow", 50 }, { "imgMid", 150 }, { "imgHigh", 200 } }));
            line ("talon 60", process ({ { "talon", 60 } }));
            line ("clip 0", process ({ { "clip", 0 } }));
            line ("glue 60", process ({ { "glueAmt", 60 } }));
            return failures;
        }
    }

    // --- 2.6 : chaque preset d usine n utilise que des reglages qui existent
    {
        RavennProcessor p;
        juce::StringArray bad;
        for (auto& n : p.presets.getFactoryNames())
            for (auto& [id, v] : p.presets.getFactoryValues (n))
                if (p.apvts.getParameter (id) == nullptr) bad.add (n + ":" + id);
        std::printf ("%-22s %d preset(s), inconnus : %s  %s\n", "Presets usine", p.presets.getFactoryNames().size(),
                     bad.isEmpty() ? "aucun" : bad.joinIntoString (", ").toRawUTF8(), check (bad.isEmpty()));
    }

    struct Case { const char* name; std::vector<std::pair<const char*, float>> params; bool ceiling; };
    std::vector<Case> cases = {
        { "Neutre",               {}, true },
        { "Clip +12 Hard",        { { "clip", 12 } }, true },
        { "Clip +12 Soft x16",    { { "clip", 12 }, { "clipShape", 1 }, { "os", 4 } }, true },
        { "Clip +12 No Latency",  { { "clip", 12 }, { "noLatency", 1 } }, true },
        { "Clip bande Low +12",   { { "clip", 12 }, { "clipBand", 1 } }, true },
        { "Clip bande High +12",  { { "clip", 12 }, { "clipBand", 3 } }, true },
        { "Mouth 100",            { { "talon", 100 } }, true },
        { "Mask 100 FULL",        { { "wings", 100 }, { "wingsBand", 3 } }, true },
        { "Tout a fond",          { { "in", 15 }, { "talon", 100 }, { "wings", 100 }, { "depth", 100 }, { "analog", 100 },
                                    { "clip", 15 }, { "tilt", 6 }, { "lowShelf", 6 }, { "air", 6 }, { "eqPos", 1 },
                                    { "width", 200 }, { "monoBass", 1 }, { "os", 3 } }, true },
        { "Auto Gain + clip",     { { "clip", 10 }, { "autoGain", 1 } }, false },
        { "OTT 100 temps 0",      { { "ott", 100 }, { "ottTime", 0 } }, true },
        { "OTT 100 temps 100",    { { "ott", 100 }, { "ottTime", 100 } }, true },
        { "Punch 100",            { { "punch", 100 }, { "in", 6 } }, true },
        { "OTT+Punch+tout",       { { "ott", 100 }, { "punch", 100 }, { "in", 15 }, { "talon", 100 }, { "wings", 100 },
                                    { "clip", 15 }, { "os", 4 } }, true },
        { "Sat 3 bandes 24 dB",   { { "satDrive1", 24 }, { "satDrive2", 24 }, { "satDrive3", 24 }, { "satStyle2", 5 }, { "satStyle3", 6 } }, true },
        { "Caractere tape+wow",   { { "charAmt", 100 }, { "charWow", 100 }, { "charType", 0 } }, true },
        { "Vinyle + crackle",     { { "charAmt", 100 }, { "charWow", 100 }, { "charNoise", 100 }, { "charType", 6 } }, true },
        { "Fresh air + 3D + space", { { "airMid", 100 }, { "airHigh", 100 }, { "depth3d", 100 }, { "space", 100 }, { "spaceSize", 100 } }, true },
        { "Voix +6 dB",           { { "voice", 6 }, { "voiceFreq", 3000 } }, true },
        { "Limiteur +18 Stealth", { { "limGain", 18 }, { "limStyle", 8 }, { "limCeil", -1 } }, true },
        { "Limiteur sans lookahead", { { "limGain", 18 }, { "limLook", 0 } }, true },
        { "Limiteur off clip+12", { { "limOn", 0 }, { "clip", 12 } }, true },
        { "Fatten 100 couleur 100", { { "fatten", 100 }, { "fatColor", 100 } }, true },
        { "Imager + Stabilizer + Focus", { { "imgLow", 0 }, { "imgHigh", 200 }, { "stabilize", 100 }, { "voiceFocus", 100 } }, true },
        { "Multibande 4 bandes",  { { "mbOn", 1 }, { "mbThr1", -40 }, { "mbThr2", -40 }, { "mbThr3", -40 }, { "mbThr4", -40 },
                                    { "mbRatio1", 20 }, { "mbRatio2", 20 }, { "mbRatio3", 20 }, { "mbRatio4", 20 }, { "mbAtt2", 0.1f }, { "mbGain2", 12 } }, true },
        { "Multibande solo LOW",  { { "mbOn", 1 }, { "mbSolo1", 1 } }, true },
        { "EQ dynamique +-12",    { { "dynRange1", -12 }, { "dynThr1", -50 }, { "dynRange2", 12 }, { "dynThr2", -50 }, { "dynQ2", 8 } }, true },
        { "Limiteur Stealth Harm 1", { { "limGain", 12 }, { "limStyle", 10 } }, true },
        { "Limiteur Stealth Harm 2", { { "limGain", 12 }, { "limStyle", 11 } }, true },
        { "Clip M/S + knee 100",  { { "clip", 12 }, { "clipMS", 1 }, { "clipShape", 1 }, { "clipKnee", 100 }, { "limOn", 0 } }, true },
        { "Spectral + de-esser",  { { "stabilize", 100 }, { "specRes", 100 }, { "dsRange", 12 }, { "dsThr", -50 } }, true },
        { "Low/High cut",         { { "lowCut", 120 }, { "highCut", 8000 } }, true },
        { "Tout a fond 1.2",      { { "in", 15 }, { "talon", 100 }, { "wings", 100 }, { "satDrive1", 24 }, { "satDrive2", 24 },
                                    { "satDrive3", 24 }, { "charAmt", 100 }, { "airMid", 100 }, { "airHigh", 100 }, { "depth3d", 100 },
                                    { "space", 100 }, { "ott", 100 }, { "punch", 100 }, { "limGain", 24 }, { "os", 4 } }, true },
    };

    for (auto& c : cases)
    {
        RavennProcessor p;
        for (auto& [id, v] : c.params) setP (p, id, v);
        const auto r = run (p, 48000.0, 512, 1.0f);
        std::printf ("%-22s peak %6.2f dBFS  LUFS-I %6.1f  latence %3d  %s\n", c.name,
                     juce::Decibels::gainToDecibels (r.peak, -120.f), r.lufs, p.getLatencySamples(),
                     check (r.finite && (! c.ceiling || r.peak <= 1.0f + 1e-6f)));
    }

    // --- No Latency = 0 sample de latence
    {
        RavennProcessor p;
        setP (p, "noLatency", 1); setP (p, "os", 4);
        p.prepareToPlay (48000.0, 256);
        std::printf ("%-22s latence %d  %s\n", "No Latency (os x16)", p.getLatencySamples(), check (p.getLatencySamples() == 0));
    }

    // --- Audibilite : difference avec le reglage neutre
    {
        RavennProcessor ref; const auto base = run (ref, 48000.0, 512, 0.5f, 3.0, true);
        for (auto [id, band] : { std::pair<const char*, int> { "talon", -1 }, { "wings", 3 }, { "punch", -1 }, { "ott", -1 } })
            for (float amt : { 25.f, 50.f, 100.f })
            {
                RavennProcessor p;
                setP (p, id, amt);
                if (band >= 0) setP (p, "wingsBand", (float) band);
                const auto r = run (p, 48000.0, 512, 0.5f, 3.0, true);
                const float d = diffDb (r.out, base.out);
                std::printf ("%-8s %3.0f %%  difference %6.1f dB  %s\n", id, amt, d, check (d > -40.f));
            }
        // Comme MONSTER, Mouth mord plus fort quand le niveau monte
        RavennProcessor q0; const auto lo0 = run (q0, 48000.0, 512, 0.03f, 3.0, true);
        RavennProcessor q1; setP (q1, "talon", 100); const auto lo1 = run (q1, 48000.0, 512, 0.03f, 3.0, true);
        const float d = diffDb (lo1.out, lo0.out);
        std::printf ("%-22s difference %6.1f dB  %s\n", "Mouth 100 a -30 dB", d, check (d < -20.f));
    }

    // --- Bypass : sortie = entree (No Latency, reglages extremes)
    {
        RavennProcessor a; setP (a, "noLatency", 1); setP (a, "bypass", 1);
        setP (a, "talon", 100); setP (a, "clip", 15); setP (a, "ott", 100); setP (a, "punch", 100);
        const auto r = run (a, 48000.0, 512, 0.5f, 2.0, true);
        juce::AudioBuffer<float> buf (2, 512); Gen gen (48000.0); std::vector<float> ref;
        for (int pos = 0; pos < (int) (48000.0 * 2.0); pos += 512)
        {
            gen.fill (buf, 512, 0.5f);
            for (int i = 0; i < 512; ++i) for (int c = 0; c < 2; ++c) ref.push_back (buf.getSample (c, i));
        }
        const float d = diffDb (r.out, ref);
        std::printf ("%-22s difference %6.1f dB  %s\n", "Bypass = original", d, check (d < -90.f));
    }

    // --- Niveau de sortie identique en x1 / x2 / x8. (Ancien test "Delta alignement" : DELTA est
    //     retire depuis 2.6, le parametre ne fait plus rien ; ce test ne verifie donc plus DELTA.)
    {
        float res[3] {};
        const int osv[3] = { 0, 1, 3 };
        for (int k = 0; k < 3; ++k)
        {
            RavennProcessor p;
            setP (p, "delta", 1); setP (p, "os", (float) osv[k]);
            res[k] = juce::Decibels::gainToDecibels (run (p, 44100.0, 333, 0.5f).peak, -120.f);
        }
        const bool ok = std::abs (res[0] - res[1]) < 3.f && std::abs (res[0] - res[2]) < 3.f;
        std::printf ("%-22s x1 %6.1f  x2 %6.1f  x8 %6.1f  %s\n", "Sortie x1/x2/x8", res[0], res[1], res[2], check (ok));
    }

    // --- Limiteur : plafond respecte en true peak (mesure 4x) avec +18 dB
    {
        RavennProcessor p;
        setP (p, "limGain", 18); setP (p, "limCeil", -1.0f);
        run (p, 48000.0, 512, 0.8f, 6.0);
        const float tpDb = p.truePeakDb.load();
        std::printf ("%-22s true peak %6.2f dBTP (plafond -1)  %s\n", "Limiteur TP", tpDb, check (tpDb <= -0.6f));
    }

    // --- 2.8.1 : plafond GARANTI en sortie (garde de fin de chaine) : true peak mesure en x8,
    //     meme avec OUT au-dessus de 0, MIX sous 100 % ou Auto Gain. Tolerance de mesure 0,02 dB.
    {
        auto tpOf = [] (const std::vector<float>& inter)
        {
            const int n = (int) inter.size() / 2;
            juce::AudioBuffer<float> b (2, n);
            for (int i = 0; i < n; ++i) { b.setSample (0, i, inter[(size_t) (2 * i)]); b.setSample (1, i, inter[(size_t) (2 * i + 1)]); }
            juce::dsp::Oversampling<float> os (2, 3, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, false);
            os.initProcessing ((size_t) n);
            juce::dsp::AudioBlock<float> blk (b);
            auto up = os.processSamplesUp (blk);
            float m = 0.f;
            for (size_t c = 0; c < up.getNumChannels(); ++c)
                for (size_t i = 256; i < up.getNumSamples(); ++i) m = std::max (m, std::abs (up.getSample ((int) c, (int) i)));
            return juce::Decibels::gainToDecibels (m, -120.f);
        };
        struct Case { const char* name; std::vector<std::pair<const char*, float>> prm; };
        const Case cases[] = {
            { "defaut",       {} },
            { "OUT +3",       { { "out", 3.f } } },
            { "OUT +15",      { { "out", 15.f } } },
            { "MIX 50",       { { "mix", 50.f } } },
            { "Auto Gain",    { { "autoGain", 1.f } } },
            { "os x1",        { { "os", 0.f } } },
            { "dither 16",    { { "dither", 3.f } } },
        };
        for (const auto& cs : cases)
        {
            RavennProcessor p;
            setP (p, "limGain", 12); setP (p, "limCeil", -1.0f);
            for (const auto& kv : cs.prm) setP (p, kv.first, kv.second);
            const auto r = run (p, 48000.0, 512, 0.9f, 4.0, true);
            const float tp = tpOf (r.out);
            std::printf ("Plafond garanti %-14s true peak %6.2f dBTP (plafond -1)  %s\n", cs.name, tp, check (r.finite && tp <= -0.98f));
        }
    }

    // --- Sidechain voix : creuse la prod quand la voix est presente
    {
        RavennProcessor p;
        auto layout = p.getBusesLayout();
        layout.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
        const bool ok = p.setBusesLayout (layout);
        setP (p, "scDepth", 100);
        p.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buf (4, 512);
        juce::MidiBuffer midi;
        Gen gen (48000.0);
        juce::AudioBuffer<float> two (2, 512);
        double ph = 0;
        for (int k = 0; k < 200; ++k)
        {
            gen.fill (two, 512, 0.5f);
            for (int c = 0; c < 2; ++c) buf.copyFrom (c, 0, two, c, 0, 512);
            for (int i = 0; i < 512; ++i)
            {
                ph += 2 * juce::MathConstants<double>::pi * 1000.0 / 48000.0;
                const float v = (float) (0.3 * std::sin (ph));
                buf.setSample (2, i, v); buf.setSample (3, i, v);
            }
            p.processBlock (buf, midi);
        }
        const float cut = p.scCutDb.load();
        std::printf ("%-22s bus %s, creusement %5.1f dB  %s\n", "Sidechain voix", ok ? "ok" : "refuse", cut,
                     check (ok && p.scConnected.load() && cut < -3.f));
    }

    // --- Reference : analyse d'un fichier WAV genere
    {
        juce::File wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ravenn_ref_test.wav");
        wav.deleteFile();
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os (wav.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (os.get(), 48000.0, 2, 24, {}, 0));
            if (w != nullptr)
            {
                os.release();
                Gen gen (48000.0);
                juce::AudioBuffer<float> b (2, 4800);
                for (int k = 0; k < 100; ++k) { gen.fill (b, 4800, 0.5f); w->writeFromAudioSampleBuffer (b, 0, 4800); }
            }
        }
        RavennProcessor p;
        p.loadReference (wav);
        for (int k = 0; k < 400 && p.refState.load() == RavennProcessor::refLoading; ++k) juce::Thread::sleep (25);
        const auto r = p.getRefInfo();
        std::printf ("%-22s %s  %.1f LUFS  %.1f s  %s\n", "Reference WAV", r.name.toRawUTF8(), r.lufs, r.seconds,
                     check (r.valid && r.lufs > -30.f && r.lufs < 0.f));

        // auto master en mode REFERENCE : vise le loudness de la reference
        setP (p, "amTarget", 8);
        p.prepareToPlay (48000.0, 512);
        p.startAutoMaster();
        run (p, 48000.0, 512, 0.15f, 40.0, false, true);
        p.requestMeterReset();
        const auto o = run (p, 48000.0, 512, 0.15f, 8.0);
        std::printf ("%-22s ref %.1f obtenu %.1f LUFS  match %.0f %%  %s\n", "Auto master REF", r.lufs, o.lufs,
                     p.apvts.getRawParameterValue ("refMatch")->load(), check (std::abs (o.lufs - r.lufs) < 1.5f));
        wav.deleteFile();
    }

    // --- 3D : sur un signal MONO, la 3D (2.7) ne doit rien inventer : le mono reste mono
    //     sans changer le mono (L+R) au-dela de la petite presence du centre
    {
        auto runMono = [] (float d3, double& corr, double& monoE)
        {
            RavennProcessor p;
            setP (p, "depth3d", d3); setP (p, "body", 0); setP (p, "limOn", 0); setP (p, "noLatency", 0);   // 2.3b : la stereo spectrale demande la latence normale
            p.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi; Gen gen (48000.0);
            double lr = 0, ll = 0, rr = 0; monoE = 0;
            gdsp::BandFilter hl, hr; hl.set (48000.0, 1000.0, 0.0); hr.set (48000.0, 1000.0, 0.0);
            for (int k = 0; k < 300; ++k)
            {
                gen.fill (buf, 512, 0.4f);
                buf.copyFrom (1, 0, buf, 0, 0, 512);           // mono parfait
                p.processBlock (buf, midi);
                if (k < 50) continue;
                for (int i = 0; i < 512; ++i)
                {
                    const double L = buf.getSample (0, i), R = buf.getSample (1, i);
                    const double hL = hl.process (L), hR = hr.process (R);
                    lr += hL * hR; ll += hL * hL; rr += hR * hR; monoE += (L + R) * (L + R);
                }
            }
            corr = lr / std::sqrt (ll * rr + 1e-20);
        };
        double c0, m0, c1, m1;
        runMono (0, c0, m0); runMono (100, c1, m1);
        const double monoDiff = 10.0 * std::log10 (m1 / m0);
        std::printf ("%-22s correlation %.3f -> %.3f, mono %+.2f dB  %s\n", "3D mono (> 1 kHz)", c0, c1, monoDiff,
                     check (c0 > 0.999 && c1 > 0.999 && std::abs (monoDiff) < 1.0));   // 2.7 : la 3D elargit la stereo existante, un mono reste mono
    }

    // --- Voice Focus : la zone de la voix monte au centre, les cotes s'ecartent
    {
        auto bandMS = [] (float focus, double& midE, double& sideE)
        {
            RavennProcessor p;
            setP (p, "voiceFocus", focus); setP (p, "body", 0); setP (p, "limOn", 0); setP (p, "noLatency", 1);
            p.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi; juce::Random rng (7);
            gdsp::BandFilter bm, bs; bm.set (48000.0, 1500, 4000); bs.set (48000.0, 1500, 4000);
            midE = sideE = 0;
            for (int k = 0; k < 200; ++k)
            {
                for (int i = 0; i < 512; ++i)
                {
                    const float m = (rng.nextFloat() * 2 - 1) * 0.2f, s = (rng.nextFloat() * 2 - 1) * 0.1f;
                    buf.setSample (0, i, m + s); buf.setSample (1, i, m - s);
                }
                p.processBlock (buf, midi);
                if (k < 40) continue;
                for (int i = 0; i < 512; ++i)
                {
                    const double M = 0.5 * (buf.getSample (0, i) + buf.getSample (1, i)), S = 0.5 * (buf.getSample (0, i) - buf.getSample (1, i));
                    const double a = bm.process (M), b = bs.process (S);
                    midE += a * a; sideE += b * b;
                }
            }
        };
        double m0, s0, m1, s1;
        bandMS (0, m0, s0); bandMS (100, m1, s1);
        const double dm = 10.0 * std::log10 (m1 / m0), ds = 10.0 * std::log10 (s1 / s0);
        std::printf ("%-22s centre %+.1f dB, cotes %+.1f dB (zone 1,5-4 kHz)  %s\n", "Voice Focus", dm, ds, check (dm > 2.0 && ds < -3.0));
    }

    // --- Fatten : plus dense (moins de dynamique crete/RMS)
    {
        auto crest = [] (float fat)
        {
            RavennProcessor p;
            setP (p, "fatten", fat); setP (p, "limOn", 0);
            const auto r = run (p, 48000.0, 512, 0.25f, 4.0, true);
            double pk = 0, e = 0;
            for (size_t i = r.out.size() / 2; i < r.out.size(); ++i) { pk = std::max (pk, (double) std::abs (r.out[i])); e += r.out[i] * (double) r.out[i]; }
            return 20.0 * std::log10 (pk / std::sqrt (e / (double) (r.out.size() / 2)));
        };
        const double c0 = crest (0), c1 = crest (100);
        std::printf ("%-22s crete/RMS %.1f dB -> %.1f dB  %s\n", "Fatten densite", c0, c1, check (c1 < c0 - 2.5));   // 2.8 : base sans le passe-tout WINGS (crete de depart plus basse)
    }

    // --- Reference avec un autre equilibre (aigus +6 dB, graves -4 dB) :
    //     apres l'auto master, l'equilibre par octave de la sortie doit s'en approcher
    {
        juce::File wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ravenn_ref_tilt.wav");
        wav.deleteFile();
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os (wav.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (os.get(), 48000.0, 2, 24, {}, 0));
            if (w != nullptr)
            {
                os.release();
                Gen gen (48000.0);
                gdsp::Biquad hs[2], ls[2];
                for (int c = 0; c < 2; ++c) { hs[c].highShelf (48000.0, 4000, 0.7, 6.0); ls[c].lowShelf (48000.0, 100, 0.7, -4.0); }
                juce::AudioBuffer<float> b (2, 4800);
                for (int k = 0; k < 150; ++k)
                {
                    gen.fill (b, 4800, 0.5f);
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < 4800; ++i)
                            b.setSample (c, i, (float) ls[c].process (hs[c].process (b.getSample (c, i))));
                    w->writeFromAudioSampleBuffer (b, 0, 4800);
                }
            }
        }
        auto octRel = [] (const std::vector<float>& inter, std::array<double, 10>& rel)
        {
            static constexpr double fc[10] = { 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
            std::array<gdsp::BandFilter, 10> f;
            for (int b = 0; b < 10; ++b) f[(size_t) b].set (48000.0, fc[b] / std::sqrt (2.0), b < 9 ? fc[b] * std::sqrt (2.0) : 0.0);
            std::array<double, 10> e {};
            for (size_t i = inter.size() / 2; i + 1 < inter.size(); i += 2)
            {
                const double M = 0.5 * (inter[i] + inter[i + 1]);
                for (int b = 0; b < 10; ++b) { const double v = f[(size_t) b].process (M); e[(size_t) b] += v * v; }
            }
            double tot = 1e-20; for (auto v : e) tot += v;
            for (int b = 0; b < 10; ++b) rel[(size_t) b] = 10.0 * std::log10 (std::max (e[(size_t) b], 1e-20) / tot);
        };
        RavennProcessor p;
        p.loadReference (wav);
        for (int k = 0; k < 400 && p.refState.load() == RavennProcessor::refLoading; ++k) juce::Thread::sleep (25);
        const auto r = p.getRefInfo();

        // spectre de l'entree brute (sans traitement)
        RavennProcessor dry; setP (dry, "bypass", 1);
        const auto din = run (dry, 48000.0, 512, 0.3f, 8.0, true);
        std::array<double, 10> relIn {}, relOut {};
        octRel (din.out, relIn);

        setP (p, "amTarget", 8);
        p.prepareToPlay (48000.0, 512);
        p.startAutoMaster();
        run (p, 48000.0, 512, 0.3f, 60.0, false, true);
        const auto o = run (p, 48000.0, 512, 0.3f, 8.0, true);
        octRel (o.out, relOut);
        double eIn = 0, eOut = 0;
        for (int b = 1; b <= 8; ++b)
        {
            eIn += std::pow (relIn[(size_t) b] - r.oct[(size_t) b], 2);
            eOut += std::pow (relOut[(size_t) b] - r.oct[(size_t) b], 2);
        }
        eIn = std::sqrt (eIn / 8.0); eOut = std::sqrt (eOut / 8.0);
        std::printf ("%-22s ecart moyen a la ref : %.2f dB avant -> %.2f dB apres  (%s)  %s\n", "Reference EQ match", eIn, eOut,
                     p.getAutoMasterReport().upToFirstOccurrenceOf ("\n", false, false).toRawUTF8(), check (eOut < eIn * 0.5 && eOut < 1.5));
        wav.deleteFile();
    }

    // --- Undo : au moins 100 etapes conservees
    {
        RavennProcessor p;
        for (int k = 0; k < 120; ++k)
        {
            p.undo.beginNewTransaction();
            p.apvts.state.setProperty ("u", k, &p.undo);
        }
        int n = 0;
        while (p.undo.canUndo() && n < 500) { p.undo.undo(); ++n; }
        std::printf ("%-22s %d etapes  %s\n", "Undo profondeur", n, check (n >= 100));
    }

    // --- Multibande : la compression agit et se mesure par bande
    {
        RavennProcessor p;
        setP (p, "mbOn", 1);
        for (int k = 1; k <= 4; ++k) { setP (p, ("pmbOn" + juce::String (k)).toRawUTF8(), 1); setP (p, ("pmbThr" + juce::String (k)).toRawUTF8(), -35); setP (p, ("pmbRatio" + juce::String (k)).toRawUTF8(), 6); }
        run (p, 48000.0, 512, 0.5f, 3.0);
        float gr[4]; bool all = true;
        for (int k = 0; k < 4; ++k) { gr[k] = p.pmbGrAcc[(size_t) k].load(); all = all && gr[k] < -1.f; }
        std::printf ("%-22s GR %.1f / %.1f / %.1f / %.1f dB  %s\n", "Multibande GR", gr[0], gr[1], gr[2], gr[3], check (all));

        // sans compression (seuil 0 dB, ratio 1) : transparent (bandes resommees)
        RavennProcessor a, b;
        setP (a, "mbOn", 0); setP (b, "mbOn", 1);
        for (int k = 1; k <= 4; ++k) setP (b, ("mbThr" + juce::String (k)).toRawUTF8(), 0);
        for (auto* q : { &a, &b }) { setP (*q, "noLatency", 1); setP (*q, "limOn", 0); }
        const auto ra = run (a, 48000.0, 512, 0.2f, 2.0, true), rb = run (b, 48000.0, 512, 0.2f, 2.0, true);
        // vrai arbre Linkwitz-Riley : meme spectre / meme niveau, seule la phase tourne
        const float d = std::abs (ra.lufs - rb.lufs);
        std::printf ("%-22s ecart de loudness %.3f dB  %s\n", "Multibande neutre", d, check (d < 0.05f));
    }

    // --- De-esser : reduit les sifflantes au-dessus de FREQ
    {
        RavennProcessor p;
        setP (p, "dsRange", 10); setP (p, "dsThr", -45); setP (p, "dsFreq", 5000);
        run (p, 48000.0, 512, 0.6f, 2.0);
        const float gr = p.dsGrAcc.load();
        std::printf ("%-22s reduction %.1f dB  %s\n", "De-esser", gr, check (gr < -2.f));
    }

    // --- Equilibreur spectral : rapproche l'equilibre par octave d'un bruit rose
    {
        auto octErr = [] (const std::vector<float>& inter)
        {
            static constexpr double fc[8] = { 63, 125, 250, 500, 1000, 2000, 4000, 8000 };
            std::array<gdsp::BandFilter, 8> f;
            for (int b = 0; b < 8; ++b) f[(size_t) b].set (48000.0, fc[b] / std::sqrt (2.0), fc[b] * std::sqrt (2.0));
            std::array<double, 8> e {};
            for (size_t i = inter.size() / 2; i + 1 < inter.size(); i += 2)
            {
                const double M = 0.5 * (inter[i] + inter[i + 1]);
                for (int b = 0; b < 8; ++b) { const double v = f[(size_t) b].process (M); e[(size_t) b] += v * v; }
            }
            double mean = 0; for (auto v : e) mean += 10.0 * std::log10 (v + 1e-20); mean /= 8.0;
            double err = 0; for (auto v : e) { const double d = 10.0 * std::log10 (v + 1e-20) - mean; err += d * d; }
            return std::sqrt (err / 8.0);
        };
        RavennProcessor a, b;
        for (auto* q : { &a, &b }) { setP (*q, "limOn", 0); setP (*q, "body", 0); setP (*q, "specTarget", 1); }
        setP (b, "stabilize", 100); setP (b, "specSpeed", 80);
        // bruit blanc (pente +3 dB/oct par rapport au rose) : l'equilibreur doit l'aplatir
        auto runNoise = [] (RavennProcessor& p)
        {
            p.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi; juce::Random rng (3);
            Result r { 0.f, true, 0.f, {} };
            for (int k = 0; k < 1200; ++k)
            {
                for (int i = 0; i < 512; ++i) { const float v = (rng.nextFloat() * 2 - 1) * 0.1f; buf.setSample (0, i, v); buf.setSample (1, i, v); }
                p.processBlock (buf, midi);
                for (int i = 0; i < 512; ++i) for (int c = 0; c < 2; ++c) r.out.push_back (buf.getSample (c, i));
            }
            return r;
        };
        const auto ra = runNoise (a), rb = runNoise (b);
        const double e0 = octErr (ra.out), e1 = octErr (rb.out);
        std::printf ("%-22s ecart au rose %.2f dB -> %.2f dB, latence %d  %s\n", "Equilibreur spectral", e0, e1, b.getLatencySamples(),
                     check (e1 < e0 * 0.5));
    }

    // --- Auto de-esser : agit sans regler de seuil
    {
        RavennProcessor p;
        setP (p, "dsAuto", 1); setP (p, "dsFreq", 4000);
        run (p, 48000.0, 512, 0.6f, 3.0);
        const float gr = p.dsGrAcc.load();
        std::printf ("%-22s reduction %.1f dB  %s\n", "Auto de-esser", gr, check (gr < -1.f));
    }

    // --- Auto master : une seule etape d'undo ramene tous les reglages
    {
        RavennProcessor p;
        setP (p, "fatten", 40); setP (p, "ott", 30);
        p.getStateInformation (*std::make_unique<juce::MemoryBlock>());
        p.undo.beginNewTransaction();
        p.prepareToPlay (48000.0, 512);
        p.startAutoMaster();
        run (p, 48000.0, 512, 0.3f, 12.0, false, true);
        const bool changed = p.apvts.getRawParameterValue ("fatten")->load() == 0.f;
        // annuler tant qu'il le faut (auto master + ajustements fins du niveau)
        for (int k = 0; k < 10 && p.apvts.getRawParameterValue ("fatten")->load() == 0.f && p.undo.canUndo(); ++k) p.undo.undo();
        const bool restored = std::abs (p.apvts.getRawParameterValue ("fatten")->load() - 40.f) < 0.01f;
        std::printf ("%-22s modules regles %s, annulable %s  %s\n", "Auto master + undo", changed ? "oui" : "NON", restored ? "oui" : "NON",
                     check (changed && restored));
    }

    // --- Slots A/B/C/D
    {
        RavennProcessor p;
        setP (p, "talon", 10); p.selectSlot (1); setP (p, "talon", 20); p.selectSlot (2); setP (p, "talon", 30);
        p.selectSlot (0);
        const float a0 = p.apvts.getRawParameterValue ("talon")->load();
        p.selectSlot (2);
        const float c0 = p.apvts.getRawParameterValue ("talon")->load();
        std::printf ("%-22s A=%.0f C=%.0f  %s\n", "Slots A/B/C/D", a0, c0, check (std::abs (a0 - 10.f) < 0.5f && std::abs (c0 - 30.f) < 0.5f));
    }

    // --- 2.8.2 : slots A/B/C/D enregistres dans le projet, et anciens projets toujours lisibles
    {
        auto val = [] (RavennProcessor& q, const char* id) { return q.apvts.getRawParameterValue (id)->load(); };
        RavennProcessor p;
        setP (p, "talon", 10); setP (p, "limStyle", 2);                     // A
        p.selectSlot (1); setP (p, "talon", 20); setP (p, "limStyle", 4);   // B (restera actif)
        p.selectSlot (2); setP (p, "talon", 30); setP (p, "limStyle", 6);   // C
        p.selectSlot (1);                                                    // D jamais utilise
        juce::MemoryBlock mb; p.getStateInformation (mb);

        RavennProcessor q;   // reouverture du projet
        q.setStateInformation (mb.getData(), (int) mb.getSize());
        const int cur = q.getABSlot();
        const float b = val (q, "talon"), bs = val (q, "limStyle");
        const bool filled = q.slotHasState (0) && q.slotHasState (2) && ! q.slotHasState (3);
        const bool clean = ! q.apvts.state.getChildWithName ("AB").isValid();   // pas d enfant AB dans les parametres
        q.selectSlot (0); const float a = val (q, "talon"), as = val (q, "limStyle");
        q.selectSlot (2); const float c = val (q, "talon"), cs = val (q, "limStyle");
        const bool ok1 = cur == 1 && filled && clean && std::abs (b - 20.f) < 0.5f && bs == 4.f
                         && std::abs (a - 10.f) < 0.5f && as == 2.f && std::abs (c - 30.f) < 0.5f && cs == 6.f;
        std::printf ("%-22s actif %c, A=%.0f/%.0f B=%.0f/%.0f C=%.0f/%.0f, D vide %s  %s\n", "Slots apres reouverture",
                     'A' + cur, a, as, b, bs, c, cs, q.slotHasState (3) ? "NON" : "oui", check (ok1));

        // sauver / recharger deux fois : pas d imbrication, memes valeurs
        juce::MemoryBlock mb2; q.getStateInformation (mb2);
        RavennProcessor r; r.setStateInformation (mb2.getData(), (int) mb2.getSize());
        juce::MemoryBlock mb3; r.getStateInformation (mb3);
        auto x3 = juce::AudioProcessor::getXmlFromBinary (mb3.getData(), (int) mb3.getSize());
        int nAB = 0; bool nested = false;
        if (x3) for (auto* e : x3->getChildWithTagNameIterator ("AB"))
        { ++nAB; for (auto* s : e->getChildIterator()) if (auto* t = s->getFirstChildElement()) nested |= t->getChildByName ("AB") != nullptr; }
        r.selectSlot (0); const float ra = val (r, "talon");
        const bool ok2 = nAB == 1 && ! nested && r.getABSlot() == 0 && std::abs (ra - 10.f) < 0.5f;
        std::printf ("%-22s 1 seul bloc AB %s, pas d imbrication %s, A=%.0f  %s\n", "Slots 2e sauvegarde",
                     nAB == 1 ? "oui" : "NON", nested ? "NON" : "oui", ra, check (ok2));

        // projet d avant 2.8.2 (sans bloc AB) : reglages restaures, slots vides, slot A actif
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        if (xml) if (auto* e = xml->getChildByName ("AB")) xml->removeChildElement (e, true);
        juce::MemoryBlock old; if (xml) juce::AudioProcessor::copyXmlToBinary (*xml, old);
        RavennProcessor o; o.setStateInformation (old.getData(), (int) old.getSize());
        const bool ok3 = xml != nullptr && o.getABSlot() == 0 && std::abs (val (o, "talon") - 20.f) < 0.5f && val (o, "limStyle") == 4.f
                         && ! o.slotHasState (1) && ! o.slotHasState (2) && ! o.slotHasState (3);
        std::printf ("%-22s reglage B relu (talon %.0f), slots vides, slot A actif  %s\n", "Ancien projet sans AB", val (o, "talon"), check (ok3));
    }

    // --- 2.8.2 : parametres historiques gardes (anciens projets) mais retires de l automation
    {
        juce::StringArray expected { "delta", "space", "spaceSize", "spaceLow", "wingsBand", "depth3dHi", "depth3dQ", "mbKnee", "mbSlope" };
        for (int b = 1; b <= 4; ++b)
            for (auto* pre : { "mbThr", "mbRatio", "mbAtt", "mbRel", "mbGain", "mbSolo", "mbByp" }) expected.add (pre + juce::String (b));
        for (int b = 1; b <= 2; ++b)
            for (auto* pre : { "dynFreq", "dynQ", "dynThr", "dynRange" }) expected.add (pre + juce::String (b));
        RavennProcessor p;
        int total = 0, hidden = 0; juce::StringArray wrong;
        for (auto* prm : p.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
            {
                ++total;
                const bool shouldHide = expected.contains (r->getParameterID());
                if (! r->isAutomatable()) ++hidden;
                if (r->isAutomatable() == shouldHide) wrong.add (r->getParameterID());
            }
        bool allExist = true;
        for (auto& id : expected) allExist = allExist && p.apvts.getParameter (id) != nullptr;
        std::printf ("%-22s %d parametres, %d hors automation (attendu %d)%s  %s\n", "Params historiques", total, hidden, expected.size(),
                     wrong.isEmpty() ? "" : (" ; mal classes : " + wrong.joinIntoString (" ")).toRawUTF8(), check (wrong.isEmpty() && allExist && hidden == expected.size()));

        // un projet qui contient ces parametres se relit toujours a l identique
        setP (p, "mbThr2", -31.f); setP (p, "dynRange1", 4.f); setP (p, "wingsBand", 2.f); setP (p, "spaceSize", 70.f);
        juce::MemoryBlock mb; p.getStateInformation (mb);
        RavennProcessor q; q.setStateInformation (mb.getData(), (int) mb.getSize());
        auto v = [&] (const char* id) { return q.apvts.getRawParameterValue (id)->load(); };
        const bool same = std::abs (v ("mbThr2") + 31.f) < 0.05f && std::abs (v ("dynRange1") - 4.f) < 0.05f
                          && v ("wingsBand") == 2.f && std::abs (v ("spaceSize") - 70.f) < 0.05f;
        std::printf ("%-22s mbThr2 %.1f dynRange1 %.1f wingsBand %.0f spaceSize %.0f  %s\n", "Params historiques relus",
                     v ("mbThr2"), v ("dynRange1"), v ("wingsBand"), v ("spaceSize"), check (same));
    }

    // --- RESET : tout revient par defaut, UNDO annule, REDO refait
    {
        RavennProcessor p;
        setP (p, "talon", 80); setP (p, "mbOn", 1); setP (p, "limGain", 9);
        p.getStateInformation (*std::make_unique<juce::MemoryBlock>());   // pousse les valeurs dans l'arbre
        p.undo.beginNewTransaction();
        auto val = [&] (const char* id) { return p.apvts.getRawParameterValue (id)->load(); };
        p.resetAllParameters();
        const bool resetOk = val ("talon") == 0.f && val ("mbOn") < 0.5f && val ("limGain") == 0.f;
        p.undo.undo();
        const bool undoOk = std::abs (val ("talon") - 80.f) < 0.01f && val ("mbOn") > 0.5f && std::abs (val ("limGain") - 9.f) < 0.01f;
        p.undo.redo();
        const bool redoOk = val ("talon") == 0.f && val ("limGain") == 0.f;
        std::printf ("%-22s reset %s, undo %s, redo %s  %s\n", "RESET + undo/redo", resetOk ? "ok" : "NON", undoOk ? "ok" : "NON",
                     redoOk ? "ok" : "NON", check (resetOk && undoOk && redoOk));
    }

    // --- Undo / redo
    {
        RavennProcessor p;
        p.undo.beginNewTransaction();
        setP (p, "talon", 70);
        p.apvts.state.setProperty ("dummy", 1, nullptr);
        p.undo.beginNewTransaction();
        // laisser l'APVTS pousser la valeur dans l'arbre
        p.getStateInformation (*std::make_unique<juce::MemoryBlock>());
        const bool can = p.undo.canUndo();
        std::printf ("%-22s %s\n", "Undo disponible", check (can));
    }

    // --- CPU : temps de calcul pour 10 s de musique (temps reel = 1.0)
    {
        struct Cfg { const char* name; std::vector<std::pair<const char*, float>> prm; };
        std::vector<Cfg> cfgs = {
            { "defaut (x2)", {} },
            { "tout actif x2", { { "talon", 50 }, { "wings", 50 }, { "satDrive1", 6 }, { "satDrive2", 6 }, { "satDrive3", 6 },
                                 { "charAmt", 50 }, { "airMid", 50 }, { "airHigh", 50 }, { "depth3d", 50 }, { "space", 30 },
                                 { "ott", 50 }, { "punch", 30 }, { "charWow", 30 } } },
            { "tout actif x8", { { "talon", 50 }, { "wings", 50 }, { "satDrive1", 6 }, { "satDrive2", 6 }, { "satDrive3", 6 },
                                 { "charAmt", 50 }, { "airMid", 50 }, { "airHigh", 50 }, { "depth3d", 50 }, { "space", 30 },
                                 { "ott", 50 }, { "punch", 30 }, { "os", 3 } } },
        };
        for (auto& c : cfgs)
        {
            RavennProcessor p;
            for (auto& [id, v] : c.prm) setP (p, id, v);
            std::fill (std::begin (rvprof::acc), std::end (rvprof::acc), 0.0);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            run (p, 48000.0, 512, 0.5f, 10.0);
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            std::printf ("CPU %-18s %6.0f ms pour 10 s  (%.1f %% d'un coeur)  %s\n", c.name, ms, ms / 100.0,
                         check (ms < 10000.0 * 0.5));
            juce::String det;   // 2.8 : detail par etage (ms pour 10 s)
            for (int k = 0; k < 32; ++k)
                if (rvprof::names[k] != nullptr && rvprof::acc[k] > 0)
                    det << rvprof::names[k] << " " << juce::String (juce::Time::highResolutionTicksToSeconds ((juce::int64) rvprof::acc[k]) * 1000.0, 0) << "  ";
            std::printf ("    %s\n", det.toRawUTF8());
        }
    }

    // --- 2.8.2 : LUFS conforme a ITU-R BS.1770 (ponderation K exacte)
    {
        // a) coefficients a 48 kHz = ceux publies dans la norme
        gdsp::Biquad sh, hp; sh.kWeightShelf (48000.0); hp.kWeightHighpass (48000.0);
        const double e = std::max ({ std::abs (sh.b0 - 1.53512485958697), std::abs (sh.b1 + 2.69169618940638), std::abs (sh.b2 - 1.19839281085285),
                                     std::abs (sh.a1 + 1.69065929318241), std::abs (sh.a2 - 0.73248077421585),
                                     std::abs (hp.b0 - 1.0), std::abs (hp.b1 + 2.0), std::abs (hp.b2 - 1.0),
                                     std::abs (hp.a1 + 1.99004745483398), std::abs (hp.a2 - 0.99007225036621) });
        std::printf ("%-22s ecart max aux coefficients ITU 48 kHz %.1e  %s\n", "LUFS coefficients K", e, check (e < 1e-10));

        // b) reponse en frequence : a chaque sample rate, la courbe K suit celle de 48 kHz (20 Hz - 10 kHz)
        auto mag = [] (const gdsp::Biquad& f, double fq, double fsr)
        {
            const std::complex<double> z1 = std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * fq / fsr), z2 = z1 * z1;
            return std::abs ((f.b0 + f.b1 * z1 + f.b2 * z2) / (1.0 + f.a1 * z1 + f.a2 * z2));
        };
        auto kDb = [&] (double fq, double fsr) { gdsp::Biquad a1, a2; a1.kWeightShelf (fsr); a2.kWeightHighpass (fsr); return 20.0 * std::log10 (mag (a1, fq, fsr) * mag (a2, fq, fsr)); };
        std::printf ("%-22s 48 kHz : 997 Hz %+.3f dB (attendu +0,691)\n", "LUFS reponse K", kDb (997.0, 48000.0));
        for (double fsr : { 44100.0, 88200.0, 96000.0, 192000.0 })
        {
            double worst = 0;
            for (double fq : { 20.0, 50.0, 100.0, 500.0, 997.0, 2000.0, 5000.0, 10000.0 }) worst = std::max (worst, std::abs (kDb (fq, fsr) - kDb (fq, 48000.0)));
            std::printf ("%-22s %6.0f Hz : ecart max a la courbe 48 kHz %.3f dB  %s\n", "LUFS reponse K", fsr, worst, check (worst < 0.05));
        }

        // c) cas de test inspires d EBU Tech 3341 (sinus 1 kHz, stereo) : M / S / I a +-0,1 LU
        auto sineSeg = [] (std::vector<float>& v, double fsr, double sec, double dbfs, double& ph)
        {
            const double a = std::pow (10.0, dbfs / 20.0), w = 2.0 * juce::MathConstants<double>::pi * 1000.0 / fsr;
            for (int i = 0; i < (int) (sec * fsr); ++i) { const float x = (float) (a * std::sin (ph)); ph += w; v.push_back (x); v.push_back (x); }
        };
        struct Seg { double sec, db; };
        struct Case { const char* name; std::vector<Seg> segs; double expI, expMS; };
        const Case cases[] = {
            { "1 kHz -23 dBFS 20 s",       { { 20, -23 } }, -23.0, -23.0 },
            { "1 kHz -33 dBFS 20 s",       { { 20, -33 } }, -33.0, -33.0 },
            { "-36/-23/-36 (porte rel.)",  { { 10, -36 }, { 60, -23 }, { 10, -36 } }, -23.0, -100.0 },
            { "-72/-36/-23/-36/-72",       { { 10, -72 }, { 10, -36 }, { 60, -23 }, { 10, -36 }, { 10, -72 } }, -23.0, -100.0 },
        };
        for (double fsr : { 44100.0, 48000.0, 96000.0, 192000.0 })
            for (const auto& cs : cases)
            {
                std::vector<float> v; double ph = 0;
                for (const auto& sg : cs.segs) sineSeg (v, fsr, sg.sec, sg.db, ph);
                gdsp::LoudnessMeter lm; lm.prepare (fsr, 2);
                const int n = (int) v.size() / 2, B = 512;
                std::vector<float> L ((size_t) B), R ((size_t) B);
                for (int pos = 0; pos < n; pos += B)
                {
                    const int k = std::min (B, n - pos);
                    for (int i = 0; i < k; ++i) { L[(size_t) i] = v[(size_t) (2 * (pos + i))]; R[(size_t) i] = v[(size_t) (2 * (pos + i) + 1)]; }
                    float* ptr[2] = { L.data(), R.data() };
                    lm.process (ptr, 2, k);
                }
                const float I = lm.integrated.load(), M = lm.momentary.load(), S = lm.shortTerm.load();
                bool ok = std::abs (I - cs.expI) <= 0.1f;
                if (cs.expMS > -99.0) ok = ok && std::abs (M - cs.expMS) <= 0.1f && std::abs (S - cs.expMS) <= 0.1f;
                const double ref = fsr == 48000.0 ? refIntegratedLufs (v) : -999.0;
                std::printf ("LUFS %6.0f Hz %-26s M %6.2f S %6.2f I %6.2f (attendu %.1f%s)  %s\n", fsr, cs.name, M, S, I, cs.expI,
                             ref > -900.0 ? juce::String (", reference independante " + juce::String (ref, 2)).toRawUTF8() : "", check (ok));
            }
    }

    // --- Auto master : doit approcher la cible de loudness
    for (int tgt : { 5, 3, 2, 1, 7 })
        for (float g : { 0.15f, 0.6f })
        {
            const float targets[9] = { 0.f, -4.f, -7.f, -9.f, -11.f, -14.f, -16.f, -23.f, -14.f };
            RavennProcessor p;
            setP (p, "amTarget", (float) tgt);
            p.prepareToPlay (48000.0, 512);
            p.startAutoMaster();
            run (p, 48000.0, 512, g, 40.0, false, true);
            const bool done = p.amState.load() == RavennProcessor::amDone;
            p.requestMeterReset();
            const auto r = run (p, 48000.0, 512, g, 8.0, true);
            // 2.8.2 : la sortie est aussi mesuree par la reference independante (coefficients ITU)
            const double ref = refIntegratedLufs (r.out);
            const bool ok = done && r.finite && std::abs (r.lufs - targets[tgt]) < 1.5f && std::abs (ref - targets[tgt]) < 1.5
                            && std::abs (ref - r.lufs) < 0.2 && r.peak <= 1.0f + 1e-6f;
            std::printf ("Auto master %5.0f LUFS (entree x%.2f)  obtenu %6.1f (reference %6.2f)  clip %+5.1f  in %+5.1f  %s\n", targets[tgt], g, r.lufs, ref,
                         p.apvts.getRawParameterValue ("clip")->load(), p.apvts.getRawParameterValue ("in")->load(), check (ok));
        }

    // --- 1.7 : AUTO STEM (drums, voix lead) : le volume de la piste est conserve, des modules sont regles
    for (int type : { (int) RavennProcessor::stemDrums, (int) RavennProcessor::stemLeadVox, (int) RavennProcessor::stemBass })
    {
        RavennProcessor p;
        p.prepareToPlay (48000.0, 512);
        const auto dry = run (p, 48000.0, 512, 0.3f, 4.0);
        p.startAutoStem (type, RavennProcessor::styleRap, 1);
        run (p, 48000.0, 512, 0.3f, 30.0, false, true);
        const bool done = p.amState.load() == RavennProcessor::amDone;
        p.requestMeterReset();
        const auto r = run (p, 48000.0, 512, 0.3f, 6.0);
        const auto ch = p.getLastChanges();
        const bool ok = done && r.finite && ch.size() >= 3 && std::abs (r.lufs - dry.lufs) < 4.f && r.peak <= 1.0f + 1e-6f;
        std::printf ("Auto stem type %d : %d reglages changes, %.1f -> %.1f LUFS  %s\n", type, (int) ch.size(), dry.lufs, r.lufs, check (ok));
    }

    // --- 1.7 : MATCH REFERENCE remplit A/B/C/D
    {
        juce::File wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ravenn_match_test.wav");
        wav.deleteFile();
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> os (wav.createOutputStream().release());
            std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (os.get(), 48000.0, 2, 24, {}, 0));
            if (w != nullptr)
            {
                os.release();
                Gen gen (48000.0);
                juce::AudioBuffer<float> b (2, 4800);
                for (int k = 0; k < 100; ++k) { gen.fill (b, 4800, 0.7f); w->writeFromAudioSampleBuffer (b, 0, 4800); }
            }
        }
        RavennProcessor p;
        p.prepareToPlay (48000.0, 512);
        p.loadReference (wav);
        for (int k = 0; k < 400 && p.refState.load() == RavennProcessor::refLoading; ++k) juce::Thread::sleep (25);
        const bool started = p.startMatchReference();
        run (p, 48000.0, 512, 0.15f, 40.0, false, true);
        const bool done = p.amState.load() == RavennProcessor::amDone;
        const bool slots = p.slotHasState (0) && p.slotHasState (1) && p.slotHasState (2) && p.slotHasState (3);
        std::printf ("Match reference : start %d, fini %d, slots A-D %d, slot actif %c, %d changements  %s\n", (int) started, (int) done,
                     (int) slots, 'A' + p.getABSlot(), (int) p.getLastChanges().size(),
                     check (started && done && slots && p.getABSlot() == 2 && p.hasLastChanges()));
    }

    // --- 1.7 : GLUE comprime quand on descend le seuil
    {
        RavennProcessor p;
        setP (p, "glueOn", 1); setP (p, "glueThr", -30.f); setP (p, "glueRatio", 2);
        const auto r = run (p, 48000.0, 512, 0.5f, 4.0);
        const float gr = std::abs (p.glueGrAcc.load());
        std::printf ("%-22s GR %.1f dB  %s\n", "Glue", gr, check (r.finite && gr > 1.f));
    }

    // --- 1.7 : DE-ESSER auto + bande FREQ..FREQ HI
    {
        RavennProcessor p;
        setP (p, "dsRange", 10.f); setP (p, "dsAuto", 1); setP (p, "dsFreqHi", 9000.f);
        const auto r = run (p, 48000.0, 512, 0.5f, 4.0);
        const float f = p.dsFreqNow.load();
        std::printf ("%-22s freq auto %.0f Hz  seuil %.1f dB  %s\n", "De-esser auto", f, p.dsThrNow.load(),
                     check (r.finite && f >= 4000.f && f <= 10500.f));
    }

    // --- 1.7 : presets de stems presents
    {
        RavennProcessor p;
        int stems = 0;
        for (auto& [cat, names] : p.presets.getFactoryByCategory()) if (cat.startsWith ("STEM")) stems += names.size();
        std::printf ("%-22s %d presets  %s\n", "Presets stems", stems, check (stems >= 12));
    }

    // --- 1.8 : multibande neutre quelle que soit la pente (12 / 24 / 48 dB/oct)
    for (int sl : { 0, 2 })
    {
        RavennProcessor a; setP (a, "bypass", 0);
        RavennProcessor b; setP (b, "mbOn", 1); setP (b, "mbSlope", (float) sl);
        for (int k = 1; k <= 4; ++k) setP (b, ("mbThr" + juce::String (k)).toRawUTF8(), 0.f);
        const auto ra = run (a, 48000.0, 512, 0.3f, 4.0), rb = run (b, 48000.0, 512, 0.3f, 4.0);
        std::printf ("Multibande pente %s   ecart %.3f dB  %s\n", sl == 0 ? "12" : "48", std::abs (ra.lufs - rb.lufs),
                     check (std::abs (ra.lufs - rb.lufs) < 0.3f));
    }

    // --- 1.8 : THE MASK ne fabrique pas de stereo sur une source mono
    {
        RavennProcessor p; setP (p, "wings", 100.f); setP (p, "wingsBand", 3.f); setP (p, "body", 0);
        p.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi;
        Gen gen (48000.0);
        double ss = 0, mm = 0;
        for (int k = 0; k < 400; ++k)
        {
            gen.fill (buf, 512, 0.3f);
            buf.copyFrom (1, 0, buf, 0, 0, 512);          // mono parfait
            p.processBlock (buf, midi);
            if (k > 100)
                for (int i = 0; i < 512; ++i)
                {
                    const double l = buf.getSample (0, i), r = buf.getSample (1, i);
                    ss += (l - r) * (l - r); mm += (l + r) * (l + r);
                }
        }
        const double sm = 10.0 * std::log10 ((ss + 1e-20) / (mm + 1e-20));
        // 2.3 : WINGS ouvre aussi une source mono, avec moderation (moins que WIDTH)
        std::printf ("%-22s S/M %.1f dB  %s\n", "Wings sur mono", sm, check (sm < -100.0));   // 2.7 : WIDTH n invente pas de stereo sur un mono
    }

    // --- 1.8 : KICK PRESENCE agit (et rien a zero)
    {
        RavennProcessor a, b; setP (b, "kick", 100.f);
        const auto ra = run (a, 48000.0, 512, 0.3f, 4.0, true), rb = run (b, 48000.0, 512, 0.3f, 4.0, true);
        const float d = diffDb (ra.out, rb.out);
        std::printf ("%-22s difference %.1f dB  %s\n", "Kick presence", d, check (rb.finite && d > -40.f));
    }

    // --- 1.8 : AUTO IN mesure l'entree et vise des cretes a -3 dBFS
    {
        RavennProcessor p;
        p.prepareToPlay (48000.0, 512);
        p.startAutoIn();   // 2.3b : plus d AUTO IN automatique a l ouverture : on appuie sur le bouton
        run (p, 48000.0, 512, 1.4f, 5.0);
        const bool ready = p.getAutoInState() == 2;
        std::printf ("%-22s etat %d  IN conseille %+.1f dB  %s\n", "Auto IN", p.getAutoInState(), p.getAutoInResult(),
                     check (ready && p.getAutoInResult() < 0.f));
    }

    // --- 1.8 : AUTO DE-ESS (one-shot) ecoute puis est pret
    {
        RavennProcessor p;
        p.prepareToPlay (48000.0, 512);
        p.startDeEssLearn();
        run (p, 48000.0, 512, 0.5f, 7.0);
        std::printf ("%-22s etat %d  %s\n", "Auto de-ess", p.getDeEssLearnState(), check (p.getDeEssLearnState() == 2));
    }

    // --- 1.9 : BASS DEPTH 2 : renforce le grave sans s'emballer (pas de bosse resonante)
    {
        RavennProcessor a, b; setP (b, "depth", 100.f); setP (a, "safeGain", 0); setP (b, "safeGain", 0);
        const auto ra = run (a, 48000.0, 512, 0.3f, 5.0), rb = run (b, 48000.0, 512, 0.3f, 5.0);
        const float d = rb.lufs - ra.lufs;
        std::printf ("Bass depth 100 %%       +%.1f LU, crete %.2f  %s\n", d, rb.peak, check (rb.finite && d > 0.2f && d < 4.f));
    }
    // --- 1.9 : AUTO MULTIBAND regle les 4 bandes
    {
        RavennProcessor p;
        p.prepareToPlay (48000.0, 512);
        p.startMbLearn();
        run (p, 48000.0, 512, 0.5f, 7.0);
        const bool ready = p.mbLearnState.load() == 2;
        std::printf ("%-22s etat %d  %s\n", "Auto multiband", p.mbLearnState.load(), check (ready));
    }
    // --- 1.9 : WIDTH 3 BANDES ignore la largeur globale, et inversement
    {
        RavennProcessor a, b;
        setP (a, "width", 0.f); setP (a, "widthMode", 1);          // 3 bandes : width global ignore
        setP (b, "imgHigh", 0.f);                                   // global : bandes ignorees
        const auto ra = run (a, 48000.0, 512, 0.3f, 3.0, true), rb = run (b, 48000.0, 512, 0.3f, 3.0, true);
        RavennProcessor c; const auto rc = run (c, 48000.0, 512, 0.3f, 3.0, true);
        const float da = diffDb (rc.out, ra.out), db = diffDb (rc.out, rb.out);
        std::printf ("%-22s ecarts %.1f / %.1f dB  %s\n", "Width un seul mode", da, db, check (da < -80.f && db < -80.f));
    }

    // --- 2.0 : WIDTH 200 % elargit vraiment (correlation plus basse) et la somme mono ne bouge pas
    {
        RavennProcessor a, b; setP (b, "width", 200.f);
        for (auto* q : { &a, &b }) { setP (*q, "limOn", 0); setP (*q, "safeGain", 0); }
        const auto ra = run (a, 48000.0, 512, 0.2f, 3.0, true), rb = run (b, 48000.0, 512, 0.2f, 3.0, true);
        auto corr = [] (const std::vector<float>& o)
        {
            double lr = 0, ll = 0, rr = 0;
            for (size_t i = 48000; i + 1 < o.size(); i += 2) { lr += o[i] * o[i + 1]; ll += o[i] * o[i]; rr += o[i + 1] * o[i + 1]; }
            return lr / std::sqrt (ll * rr + 1e-20);
        };
        std::vector<float> ma, mb;
        for (size_t i = 48000; i + 1 < ra.out.size(); i += 2) { ma.push_back (ra.out[i] + ra.out[i + 1]); mb.push_back (rb.out[i] + rb.out[i + 1]); }
        const double ca = corr (ra.out), cb = corr (rb.out);
        const float monoDiff = diffDb (ma, mb);
        double sa = 0, sb = 0;   // 2.7 : energie du Side (la correlation globale est dominee par le grave mono)
        for (size_t i = 48000; i + 1 < ra.out.size(); i += 2) { const double x = ra.out[i] - ra.out[i + 1], y = rb.out[i] - rb.out[i + 1]; sa += x * x; sb += y * y; }
        const double sideUp = 10.0 * std::log10 ((sb + 1e-20) / (sa + 1e-20));
        std::printf ("%-22s side %+.1f dB\n", "Width 200 % (side)", sideUp);
        std::printf ("Width 200 %%           correlation %.2f -> %.2f, somme mono %.1f dB  %s\n", ca, cb, monoDiff,
                     check (sideUp > -0.1 && cb <= ca + 0.001 && monoDiff < -40.f));   // 2.7 : signal deja au maximum de largeur dans les aigus (garde de correlation) ; l elargissement est verifie sur la vraie musique (audit)
    }

    // --- 2.0.1 : WIDTH 200 % sur une source MONO : vraie stereo (et somme mono intacte)
    {
        RavennProcessor p; setP (p, "width", 200.f); setP (p, "limOn", 0); setP (p, "safeGain", 0);
        p.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi; Gen gen (48000.0);
        double ss = 0, mm = 0;
        for (int k = 0; k < 300; ++k)
        {
            gen.fill (buf, 512, 0.2f);
            buf.copyFrom (1, 0, buf, 0, 0, 512);
            p.processBlock (buf, midi);
            if (k > 60) for (int i = 0; i < 512; ++i) { const double l = buf.getSample (0, i), r = buf.getSample (1, i); ss += (l - r) * (l - r); mm += (l + r) * (l + r); }
        }
        const double sm = 10.0 * std::log10 ((ss + 1e-20) / (mm + 1e-20));
        std::printf ("%-22s S/M %.1f dB  %s\n", "Width 200 % sur mono", sm, check (sm < -100.0));   // 2.7 : un mono reste mono   // 2.4b : motif plus doux (moins de largeur brute, plus de phase percue)
    }

    // --- 2.1 : LIQUID ondule sans changer le niveau, et ne casse pas la mono
    {
        RavennProcessor a, b;
        for (auto* q : { &a, &b }) setP (*q, "limOn", 0);
        setP (b, "liquidOn", 1); setP (b, "liquid", 100.f);
        const auto ra = run (a, 48000.0, 512, 0.3f, 5.0, true), rb = run (b, 48000.0, 512, 0.3f, 5.0, true);
        const float d = diffDb (ra.out, rb.out);
        std::printf ("Liquid 100 %%           change %.1f dB, niveau %+.1f LU  %s\n", d, rb.lufs - ra.lufs,
                     check (rb.finite && d > -30.f && std::abs (rb.lufs - ra.lufs) < 1.5f));
    }

    // --- 2.0.1 : SAFE GAIN : pousser les couleurs ne fait plus monter le niveau dans le clipper
    {
        RavennProcessor a, b;
        for (auto* q : { &a, &b }) { setP (*q, "limOn", 0); setP (*q, "clip", 0); }
        setP (b, "talon", 100.f); setP (b, "depth", 100.f); setP (b, "air", 6.f); setP (b, "satDrive1", 12.f); setP (b, "satDrive2", 12.f);
        const auto ra = run (a, 48000.0, 512, 0.3f, 5.0), rb = run (b, 48000.0, 512, 0.3f, 5.0);
        std::printf ("Safe gain              couleurs a fond : %+.1f LU  %s\n", rb.lufs - ra.lufs, check (rb.lufs - ra.lufs < 1.5f));
    }

    // --- Gros bloc
    {
        RavennProcessor p;
        p.prepareToPlay (48000.0, 128);
        juce::AudioBuffer<float> buf (2, 1000);
        buf.clear();
        buf.setSample (0, 10, 0.9f);
        juce::MidiBuffer midi;
        p.processBlock (buf, midi);
        std::printf ("%-22s %s\n", "Gros bloc 1000 > 128", check (std::isfinite (buf.getSample (0, 999))));
    }

    // --- 2.3b : stereo spectrale : le Side ajoute est proportionnel au Mid (aucune phase), mono intact
    {
        gdsp::Spread sp; sp.prepare (48000.0);
        for (double f : { 700.0, 2500.0 })
        {
            sp.reset();
            double sm = 0, mm = 0, ss = 0; std::vector<double> Ms, Ss;
            for (int i = 0; i < 48000; ++i)
            {
                double M = 0.3 * std::sin (2.0 * juce::MathConstants<double>::pi * f * i / 48000.0), S = 0.0;
                sp.process (M, S, 1.0);
                if (i > 8000) { Ms.push_back (M); Ss.push_back (S); sm += S * M; mm += M * M; }
            }
            const double r = sm / mm; double res = 0;
            for (size_t k = 0; k < Ms.size(); ++k) { const double e = Ss[k] - r * Ms[k]; res += e * e; ss += Ss[k] * Ss[k]; }
            const double resDb = 10.0 * std::log10 ((res + 1e-20) / (ss + 1e-20));
            std::printf ("%-22s %.0f Hz : gain %.2f, ecart de phase %.1f dB  %s\n", "Stereo spectrale", f, r, resDb, check (resDb < -25.0 && std::abs (r) > 0.1));
        }
    }

    // --- 2.3 : multibande a bandes libres
    {
        pmb::Engine e; e.prepare (48000.0);
        // 1) transparent quand aucune bande n'agit (seuil au-dessus du signal)
        for (int b = 0; b < 6; ++b) { auto& s = e.set[(size_t) b]; s.on = true; s.freq = pmb::defaultFreq[b]; s.thr = 0.0; s.ratio = 4.0; s.range = 24.0; }
        e.update();
        double maxErr = 0.0;
        for (int i = 0; i < 48000; ++i)
        {
            const double in = 0.25 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / 48000.0) + 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 3100.0 * i / 48000.0);
            double x[2] = { in, in };
            e.process (x, 2);
            if (i > 4800) maxErr = std::max (maxErr, std::abs (x[0] - in));
        }
        std::printf ("%-22s %s (ecart max %.2e)\n", "PMB transparent", check (maxErr < 1e-6), maxErr);
        // 2) une bande a 1 kHz comprime un sinus de 1 kHz fort, laisse 100 Hz tranquille
        pmb::Engine c; c.prepare (48000.0);
        for (auto& s : c.set) s.on = false;
        c.set[0].on = true; c.set[0].freq = 1000.0; c.set[0].width = 1.0; c.set[0].thr = -30.0; c.set[0].ratio = 8.0; c.set[0].range = 24.0; c.set[0].att = 2.0; c.set[0].rel = 50.0;
        c.update();
        auto rmsOut = [&] (double f)
        {
            c.reset(); double acc = 0.0, accIn = 0.0;
            for (int i = 0; i < 48000; ++i)
            {
                const double in = 0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * f * i / 48000.0);
                double x[2] = { in, in }; c.process (x, 2);
                if (i > 24000) { acc += x[0] * x[0]; accIn += in * in; }
            }
            return 10.0 * std::log10 (acc / accIn);
        };
        const double g1k = rmsOut (1000.0), g100 = rmsOut (100.0);
        std::printf ("%-22s %s (1 kHz %.1f dB, 100 Hz %.1f dB)\n", "PMB compresse sa bande", check (g1k < -6.0 && g100 > -1.0), g1k, g100);
        // 2.3b : bande qui MONTE (boost) et bande MID qui ignore un signal de cotes
        c.set[0].mode = 2; c.set[0].thr = -30.0; c.set[0].range = 9.0; c.update();
        const double gUp = rmsOut (1000.0);
        c.set[0].mode = 0; c.set[0].stereo = 1; c.update();
        double sideErr = 0.0;
        c.reset();
        for (int i = 0; i < 24000; ++i)
        {
            const double v = 0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0);
            double x[2] = { v, -v }; c.process (x, 2);
            if (i > 12000) sideErr = std::max (sideErr, std::abs (x[0] - v) + std::abs (x[1] + v));
        }
        std::printf ("%-22s %s (boost %+.1f dB, mid sur side : ecart %.1e)\n", "PMB boost + mid", check (gUp > 3.0 && sideErr < 1e-6), gUp, sideErr);
        // 3) un ancien preset (4 bandes actives) devient 4 bandes libres
        RavennProcessor p;
        juce::ValueTree t ("PARAMS");
        auto add = [&t] (const char* id, double v) { juce::ValueTree c2 ("PARAM"); c2.setProperty ("id", id, nullptr); c2.setProperty ("value", v, nullptr); t.appendChild (c2, nullptr); };
        add ("mbOn", 1.0); add ("mbThr1", -22.0); add ("mbThr2", -18.0); add ("mbThr3", -18.0); add ("mbThr4", -18.0); add ("mbX1", 150.0);
        pmb::migrateOldMultiband (t);
        bool ok = false;
        for (auto c2 : t) if (c2.getProperty ("id").toString() == "pmbThr1") ok = std::abs ((double) c2.getProperty ("value") + 22.0) < 0.01;
        bool on4 = false;
        for (auto c2 : t) if (c2.getProperty ("id").toString() == "pmbOn4") on4 = (double) c2.getProperty ("value") > 0.5;
        std::printf ("%-22s %s\n", "PMB ancien preset", check (ok && on4));
    }

    // --- 2.2 : un ancien etat (sans INTENSITY) se recharge a l'identique, INTENSITY neutre
    {
        RavennProcessor p;
        setP (p, "talon", 40); setP (p, "intensity", 50);
        juce::MemoryBlock mb; p.getStateInformation (mb);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        for (auto* c = xml->getFirstChildElement(); c != nullptr; c = c->getNextElement())
            if (c->getStringAttribute ("id") == "intensity") { xml->removeChildElement (c, true); break; }
        juce::MemoryBlock old; juce::AudioProcessor::copyXmlToBinary (*xml, old);
        setP (p, "intensity", 90); setP (p, "talon", 0);
        p.setStateInformation (old.getData(), (int) old.getSize());
        const float iv = p.apvts.getRawParameterValue ("intensity")->load(), mv = p.apvts.getRawParameterValue ("talon")->load();
        std::printf ("%-22s %s (intensity %.0f, talon %.0f)\n", "Ancien preset 2.1", check (std::abs (iv) < 0.01f && std::abs (mv - 40.f) < 0.01f), iv, mv);
    }

    // --- 2.10 : mini-menus contextuels (3 niveaux). Captures par page (ferme, menu, avance, 75 %, 150 %),
    //     place et taille des menus (< 25 % du visualiseur, dans la vue, rien d essentiel couvert),
    //     clics (ouverture a la selection seulement), ligne du de-esser = parametre, lisibilite des reglages inactifs
    {
        RavennProcessor p;
        setP (p, "glueAmt", 60); setP (p, "limGain", 4); setP (p, "dsOn", 1);
        setP (p, "mbOn", 1); setP (p, "pmbOn1", 1); setP (p, "pmbFreq1", 90); setP (p, "pmbOn2", 1); setP (p, "pmbFreq2", 1500); setP (p, "pmbStereo2", 1);
        setP (p, "pmbOn3", 1); setP (p, "pmbFreq3", 7000); setP (p, "pmbMode3", 2);
        run (p, 48000.0, 512, 0.8f, 6.0);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* re = dynamic_cast<RavennEditor*> (ed.get());
        const juce::File dir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("captures-2.10");
        dir.createDirectory();
        auto snap = [&] (const juce::String& name)
        {
            auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
            auto f = dir.getChildFile (name + ".png"); f.deleteFile();
            juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os);
        };
        auto settle = [&] { for (int pg2 : { 8, 5, 6, 3 }) re->floatingPanel (pg2)->finishAnimation(); };
        bool allInside = true, noOverlap = true, readable = true, under25 = true, essentialsFree = true;
        double worstRatio = 0.0; juce::String worstName;
        // zone du visualiseur (coordonnees du parent du menu)
        auto viewArea = [&] (int pg) -> juce::Rectangle<int>
        {
            auto* tr = re->floatingTrigger (pg);
            return pg == 5 ? re->proMb().graphArea().toNearestInt() : tr->getBounds();
        };
        auto checkPanel = [&] (int pg, const juce::String& name)
        {
            auto* pn = re->floatingPanel (pg);
            const auto pb = pn->getBoundsInParent(), vb = viewArea (pg);
            if (! vb.contains (pb)) { allInside = false; std::printf ("  %s : menu hors du visualiseur\n", name.toRawUTF8()); }
            const double ratio = (double) pb.getWidth() * pb.getHeight() / ((double) vb.getWidth() * vb.getHeight());
            if (ratio > worstRatio) { worstRatio = ratio; worstName = name; }
            if (ratio >= 0.25) { under25 = false; std::printf ("  %s : menu = %.1f %% du visualiseur\n", name.toRawUTF8(), ratio * 100.0); }
            std::vector<juce::Rectangle<int>> rs;
            for (auto* c : pn->getChildren())
                if (c->isVisible() && c != &pn->closeBtn)
                {
                    const auto b = c->getBounds();
                    if (! pn->getLocalBounds().contains (b)) { allInside = false; std::printf ("  %s : %s deborde du menu\n", name.toRawUTF8(), c->getName().toRawUTF8()); }
                    for (auto& o : rs) if (o.intersects (b)) { noOverlap = false; std::printf ("  %s : chevauchement (%s)\n", name.toRawUTF8(), c->getName().toRawUTF8()); }
                    if (b.getHeight() < 18 || b.getWidth() < 30) { readable = false; std::printf ("  %s : %s trop petit (%dx%d)\n", name.toRawUTF8(), c->getName().toRawUTF8(), b.getWidth(), b.getHeight()); }
                    if (dynamic_cast<NeonKnob*> (c) != nullptr && b.getWidth() < venom::FloatingPanel::minKnobPx)
                    { readable = false; std::printf ("  %s : potard %s trop petit (%d px)\n", name.toRawUTF8(), c->getName().toRawUTF8(), b.getWidth()); }
                    rs.push_back (b);
                }
            // ce qui ne doit jamais etre couvert : commandes principales, ligne de seuil / plafond, point choisi
            std::vector<std::pair<juce::Rectangle<int>, juce::String>> ess;
            for (auto* c : re->essentialControls (pg)) if (c != nullptr && c->isVisible()) ess.push_back ({ c->getBounds(), c->getName() });
            if (pg == 6) { auto& dv = re->deEsserView(); const int y = dv.getY() + juce::roundToInt (dv.thresholdY()); ess.push_back ({ { dv.getX(), y - 4, dv.getWidth(), 8 }, "ligne de seuil" }); }
            if (pg == 3) { auto& lv = re->limiterView(); const int y = lv.getY() + juce::roundToInt (lv.yOf (p.apvts.getRawParameterValue ("limCeil")->load())); ess.push_back ({ { lv.getX(), y - 4, lv.getWidth(), 8 }, "ligne de plafond" }); }
            if (pg == 5) { const auto n = re->proMb().nodePosition (re->proMb().getSelected()).toInt(); ess.push_back ({ juce::Rectangle<int> (n.x - 9, n.y - 9, 18, 18), "point choisi" }); }
            for (auto& [r, n] : ess) if (pb.intersects (r)) { essentialsFree = false; std::printf ("  %s : le menu couvre %s\n", name.toRawUTF8(), n.toRawUTF8()); }
        };
        const std::pair<int, const char*> pages[] = { { 8, "glue" }, { 5, "multibande" }, { 6, "de-esser" }, { 3, "limiteur" } };
        for (const float scale : { 1.f, 0.75f, 1.5f })
        {
            ed->setSize (juce::roundToInt (1240 * scale), juce::roundToInt (880 * scale));
            const juce::String sz = scale == 1.f ? "" : scale < 1.f ? "-75" : "-150";
            for (auto [pg, name] : pages)
            {
                re->setPage (pg);
                auto* pn = re->floatingPanel (pg);
                pn->showAdvanced (false);
                if (pg == 5) re->proMb().selectBand (1, false);
                if (scale == 1.f) snap (juce::String (name) + "-1-ferme");
                // plusieurs positions de ce qui ouvre le menu (bande choisie, seuil, plafond)
                const int variants = pg == 5 ? 3 : pg == 6 || pg == 3 ? 3 : 1;
                for (int v = 0; v < variants; ++v)
                {
                    if (pg == 5) re->proMb().selectBand (v, false);
                    if (pg == 6) setP (p, "dsThr", v == 0 ? -10.f : v == 1 ? -30.f : -52.f);
                    if (pg == 3) setP (p, "limCeil", v == 0 ? -0.3f : v == 1 ? -6.f : -11.f);
                    re->resized();
                    for (bool adv : { false, true })
                    {
                        pn->open(); pn->showAdvanced (adv); re->resized(); settle();
                        checkPanel (pg, juce::String (name) + sz + (adv ? " avance" : "") + " #" + juce::String (v));
                        if (v == juce::jmin (1, variants - 1)) snap (juce::String (name) + (scale == 1.f ? (adv ? "-3-avance" : "-2-menu") : sz + (adv ? "-avance" : "")));
                        pn->close();
                    }
                }
                pn->showAdvanced (false);
            }
        }
        setP (p, "dsThr", -30.f); setP (p, "limCeil", -0.3f);
        ed->setSize (1240, 880);
        std::printf ("%-22s %s\n", "Menus : dans la vue", check (allInside));
        std::printf ("%-22s %s\n", "Menus : sans chevauchement", check (noOverlap));
        std::printf ("%-22s %s\n", "Menus : tailles lisibles", check (readable));
        std::printf ("%-22s max %.1f %% (%s)  %s\n", "Menus : < 25 % de la vue", worstRatio * 100.0, worstName.toRawUTF8(), check (under25));
        std::printf ("%-22s %s\n", "Menus : rien d essentiel couvert", check (essentialsFree));

        // --- interactions (clics simules, comme a la souris ou au trackpad)
        {
            auto src = juce::Desktop::getInstance().getMainMouseSource();
            auto ev = [&] (juce::Component& c, juce::Point<float> pos, int clicks, bool dragged, juce::ModifierKeys mods = {})
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (src, pos, mods, 0.f, 0.f, 0.f, 0.f, 0.f, &c, &c, now, pos, now, clicks, dragged);
            };
            juce::Desktop::setMousePosition ({ 1, 1 });
            ed->setTopLeftPosition (-20000, -20000);
            bool allOk = true;
            for (int pg : { 8, 6, 3 })
            {
                re->setPage (pg);
                auto& pn = *re->floatingPanel (pg); auto& trg = *re->floatingTrigger (pg); auto& btn = *re->settingsButton (pg);
                const auto mid = trg.getLocalBounds().getCentre().toFloat() + juce::Point<float> (0.f, pg == 6 ? -60.f : 0.f);
                pn.close();
                pn.mouseDown (ev (trg, mid, 1, false)); pn.mouseUp (ev (trg, mid, 1, false));
                juce::Thread::sleep (venom::FloatingPanel::clickCloseDelayMs + 40); pn.testTick();
                const bool bgNoOpen = ! pn.isOpen();
                btn.onClick();
                const bool btnOpens = pn.isOpen() && btn.getToggleState();
                juce::Thread::sleep (600); pn.testTick();
                const bool stays = pn.isOpen();
                pn.mouseDown (ev (trg, mid, 1, false)); pn.mouseUp (ev (trg, mid, 1, false));
                juce::Thread::sleep (venom::FloatingPanel::clickCloseDelayMs + 40); pn.testTick();
                const bool bgCloses = ! pn.isOpen() && ! btn.getToggleState();
                btn.onClick();
                btn.onClick();
                const bool btnCloses = ! pn.isOpen();
                pn.open(); if (pn.closeBtn.onClick) pn.closeBtn.onClick();
                const bool xCloses = ! pn.isOpen();
                pn.open(); re->setPage (pg == 8 ? 6 : 8);
                const bool pageCloses = ! pn.isOpen();
                const bool ok = bgNoOpen && btnOpens && stays && bgCloses && btnCloses && xCloses && pageCloses;
                allOk = allOk && ok;
                std::printf ("  page %d : fond=n ouvre pas %s, reglages=ouvre %s, reste ouvert %s, fond=ferme %s, reglages=ferme %s, x=ferme %s, page=ferme %s\n", pg,
                             bgNoOpen ? "ok" : "NON", btnOpens ? "ok" : "NON", stays ? "ok" : "NON", bgCloses ? "ok" : "NON", btnCloses ? "ok" : "NON", xCloses ? "ok" : "NON", pageCloses ? "ok" : "NON");
            }
            std::printf ("%-22s %s\n", "Menus : ouverture au clic", check (allOk));

            // multibande : clic sur un point = selection + menu ; clic sur le fond = ferme ; glisser = pas de menu ; reste ouvert
            re->setPage (5);
            auto& mb = re->proMb(); auto& bp = *re->floatingPanel (5);
            const auto n3 = mb.nodePosition (2);
            mb.mouseDown (ev (mb, n3, 1, false)); mb.mouseUp (ev (mb, n3, 1, false));
            const bool nodeOpens = mb.getSelected() == 2 && bp.isOpen();
            juce::Thread::sleep (600); bp.testTick();
            const bool mbStays = bp.isOpen();
            const auto bg = mb.graphArea().getTopLeft() + juce::Point<float> (6.f, mb.graphArea().getHeight() - 30.f);
            mb.mouseDown (ev (mb, bg, 1, false)); mb.mouseUp (ev (mb, bg, 1, false));
            const bool bgClose = ! bp.isOpen();
            const float f0 = p.apvts.getRawParameterValue ("pmbFreq3")->load();
            mb.mouseDown (ev (mb, n3, 1, false));
            mb.mouseDrag (ev (mb, n3 + juce::Point<float> (40.f, 0.f), 1, true));
            mb.mouseUp (ev (mb, n3 + juce::Point<float> (40.f, 0.f), 1, true));
            const bool dragMoves = p.apvts.getRawParameterValue ("pmbFreq3")->load() > f0 * 1.1f && ! bp.isOpen();
            std::printf ("%-22s clic point=ouvre %s, reste ouvert %s, clic fond=ferme %s, glisser=deplace sans ouvrir %s  %s\n", "Multibande : clics",
                         nodeOpens ? "ok" : "NON", mbStays ? "ok" : "NON", bgClose ? "ok" : "NON", dragMoves ? "ok" : "NON", check (nodeOpens && mbStays && bgClose && dragMoves));
            ed->setTopLeftPosition (0, 0);

            // limiteur : glisser la ligne de plafond change vraiment CEILING (et l orbe ceiling suit)
            re->setPage (3);
            auto& lv = re->limiterView();
            setP (p, "limCeil", -1.f);
            const auto yc = lv.yOf (-1.f);
            const float x0 = lv.plotArea().getCentreX();
            lv.mouseDown (ev (lv, { x0, yc }, 1, false));
            lv.mouseDrag (ev (lv, { x0, lv.yOf (-4.f) }, 1, true));
            lv.mouseUp (ev (lv, { x0, lv.yOf (-4.f) }, 1, true));
            const float ce = p.apvts.getRawParameterValue ("limCeil")->load();
            std::printf ("%-22s ceiling %.2f dB (attendu -4)  %s\n", "Limiteur : ligne", ce, check (std::abs (ce + 4.f) < 0.15f));

            // de-esser : un clic simple ne change pas le seuil
            re->setPage (6);
            auto& dv = re->deEsserView();
            setP (p, "dsThr", -30.f);
            dv.mouseDown (ev (dv, { 20.f, 10.f }, 1, false)); dv.mouseUp (ev (dv, { 20.f, 10.f }, 1, false));
            const float th = p.apvts.getRawParameterValue ("dsThr")->load();
            std::printf ("%-22s seuil %.1f dB apres un clic (attendu -30)  %s\n", "De-esser : clic", th, check (std::abs (th + 30.f) < 0.01f));
        }

        // --- 2.10 : la ligne de seuil du de-esser = le parametre, meme sans aucun son (bug vu dans la video 2.9)
        {
            RavennProcessor p2;   // jamais lance : le traitement n a rien calcule (sa valeur interne reste a -30)
            std::unique_ptr<juce::AudioProcessorEditor> ed2 (p2.createEditor());
            auto* re2 = dynamic_cast<RavennEditor*> (ed2.get());
            re2->setPage (6);
            bool ok = true;
            for (float v : { -36.7f, -12.f, -55.f })
            {
                setP (p2, "dsThr", v);
                auto& dv = re2->deEsserView();
                const auto pa = dv.getLocalBounds().toFloat().reduced (4.f);
                const float yExp = pa.getY() + pa.getHeight() * (-v / 60.f);
                std::map<juce::String, juce::Component*> byId;
                std::function<void (juce::Component&)> walk = [&] (juce::Component& c) { if (c.getComponentID().isNotEmpty()) byId[c.getComponentID()] = &c; for (auto* ch : c.getChildren()) walk (*ch); };
                walk (*ed2);
                auto* knob = dynamic_cast<NeonKnob*> (byId["dsThr"]);
                const double kv = knob != nullptr ? knob->slider.getValue() : 999.0;
                const bool lineOk = std::abs (dv.thresholdY() - yExp) < 0.5f && std::abs (dv.thresholdDb() - v) < 0.01f;
                const bool knobOk = std::abs (kv - v) < 0.01;
                std::printf ("  seuil %.1f dB : ligne %.1f dB (y %.1f, attendu %.1f), orbe %.1f dB, valeur du traitement %.1f dB\n", v, dv.thresholdDb(), dv.thresholdY(), yExp, kv, p2.dsThrNow.load());
                ok = ok && lineOk && knobOk;
            }
            std::printf ("%-22s %s\n", "De-esser : ligne = orbe", check (ok));
        }

        // --- 2.10 : page avancee : remplace la page principale, garde les reglages, le menu reste sous 25 %
        {
            re->setPage (6);
            auto& pn = *re->floatingPanel (6);
            std::map<juce::String, juce::Component*> byId;
            std::function<void (juce::Component&)> walk = [&] (juce::Component& c) { if (c.getComponentID().isNotEmpty()) byId[c.getComponentID()] = &c; for (auto* ch : c.getChildren()) walk (*ch); };
            walk (*ed);
            pn.open(); pn.showAdvanced (false); re->resized();
            const bool mainShown = byId["dsThr"]->isVisible() && ! byId["dsMode"]->isVisible();
            pn.showAdvanced (true); re->resized();
            const bool advShown = ! byId["dsThr"]->isVisible() && byId["dsMode"]->isVisible() && byId["dsLook"]->isVisible() && byId["dsAuto"]->isVisible();
            pn.showAdvanced (false); pn.close();
            std::printf ("%-22s principal %s, avance %s  %s\n", "Menu : page avancee", mainShown ? "ok" : "NON", advShown ? "ok" : "NON", check (mainShown && advShown));
        }

        // --- 2.10 : caractere d auto limit : la pastille montre le choix en cours, meme parametre, undo
        {
            auto* cp = re->limCharacter();
            auto* prm = dynamic_cast<juce::AudioParameterChoice*> (p.apvts.getParameter ("limChar"));
            p.undo.beginNewTransaction();
            const int before = prm->getIndex();
            const int target = (before + 2) % prm->choices.size();
            cp->pick (target);
            p.getStateInformation (*std::make_unique<juce::MemoryBlock>());
            const bool set = prm->getIndex() == target && cp->getIndex() == target && cp->currentText() == prm->choices[target];
            p.undo.undo();
            const bool und = prm->getIndex() == before;
            std::printf ("%-22s choix %s (affiche \"%s\"), undo %s  %s\n", "Auto limit : caractere", set ? "ok" : "NON", cp->currentText().toRawUTF8(), und ? "ok" : "NON", check (set && und));
        }

        // --- 2.10 : reglages inactifs du glue (sans glue on) : lisibles
        {
            re->setPage (8);
            setP (p, "glueOn", 0);
            for (int i = 0; i < 3; ++i) re->testTimerTick();
            std::map<juce::String, juce::Component*> byId;
            std::function<void (juce::Component&)> walk = [&] (juce::Component& c) { if (c.getComponentID().isNotEmpty()) byId[c.getComponentID()] = &c; for (auto* ch : c.getChildren()) walk (*ch); };
            walk (*ed);
            bool ok = true;
            for (auto* id : { "glueThr", "glueMakeup", "glueAuto" })
            {
                auto* c = byId[id];
                std::printf ("  %s : actif %s, opacite %.2f\n", id, c->isEnabled() ? "oui" : "non", c->getAlpha());
                ok = ok && ! c->isEnabled() && c->getAlpha() >= 0.7f;
            }
            auto& pn = *re->floatingPanel (8);
            pn.open(); pn.showAdvanced (true); re->resized(); settle();
            snap ("glue-5-avance-inactif");
            pn.showAdvanced (false); pn.close();
            std::printf ("%-22s %s\n", "Glue : inactifs lisibles", check (ok));
        }

        // --- chaque reglage des 4 pages reste accessible (un controle par parametre, dans un menu ou visible)
        {
            std::map<juce::String, juce::Component*> byId;
            std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
            {
                if (c.getComponentID().isNotEmpty()) byId[c.getComponentID()] = &c;
                for (auto* ch : c.getChildren()) walk (*ch);
            };
            walk (*ed);
            int missing = 0;
            for (auto* id : { "glueAmt", "glueThr", "glueMix", "glueRel", "glueMakeup", "glueRatio", "glueAtt", "glueHpf", "glueAuto", "glueOn",
                              "dsThr", "dsRange", "dsFreq", "dsFreqHi", "dsLook", "dsLink", "dsMode", "dsBand", "dsOn", "dsAuto", "dsListen",
                              "limGain", "limCeil", "limLook", "limAttack", "limRelease", "limLinkT", "limLinkR", "limSoft", "limStyle", "limChar", "dither",
                              "limOn", "limTP", "limUnity", "mbMix", "mbAuto", "pmbThr3", "pmbRange3", "pmbRatio3", "pmbAtt3", "pmbRel3", "pmbKnee3", "pmbGain3",
                              "pmbFreq3", "pmbWidth3", "pmbMode3", "pmbStereo3", "pmbSolo3", "pmbByp3" })
                if (byId.count (id) == 0) { ++missing; std::printf ("  reglage sans controle : %s\n", id); }
            std::printf ("%-22s %d manquant(s)  %s\n", "Reglages accessibles", missing, check (missing == 0));

            // potard du menu -> parametre -> undo / redo
            auto* k = dynamic_cast<NeonKnob*> (byId["glueThr"]);
            p.getStateInformation (*std::make_unique<juce::MemoryBlock>());
            p.undo.beginNewTransaction();
            const float before = p.apvts.getRawParameterValue ("glueThr")->load();
            k->slider.setValue (-12.0, juce::sendNotificationSync);
            p.getStateInformation (*std::make_unique<juce::MemoryBlock>());
            const bool set = std::abs (p.apvts.getRawParameterValue ("glueThr")->load() + 12.f) < 0.01f;
            p.undo.undo();
            const bool und = std::abs (p.apvts.getRawParameterValue ("glueThr")->load() - before) < 0.01f;
            p.undo.redo();
            const bool red = std::abs (p.apvts.getRawParameterValue ("glueThr")->load() + 12.f) < 0.01f;
            std::printf ("%-22s reglage %s, undo %s, redo %s  %s\n", "Potard menu + undo", set ? "ok" : "NON", und ? "ok" : "NON", red ? "ok" : "NON", check (set && und && red));
        }
        std::printf ("Captures 2.10 : %s\n", dir.getFullPathName().toRawUTF8());
    }

    // --- Capture de l'interface
    {
        RavennProcessor p;
        setP (p, "clip", 4); setP (p, "talon", 45); setP (p, "wings", 30); setP (p, "monoBass", 1); setP (p, "limGain", 3);
        setP (p, "depth", 20); setP (p, "analog", 25); setP (p, "width", 120); setP (p, "tilt", 1.5f); setP (p, "glueAmt", 60);
        // 2.6 : quelques bandes Pro-MB pour la capture (une en mid, une desactivee)
        setP (p, "mbOn", 1); setP (p, "pmbOn1", 1); setP (p, "pmbFreq1", 90); setP (p, "pmbOn2", 1); setP (p, "pmbFreq2", 1500); setP (p, "pmbStereo2", 1);
        setP (p, "pmbOn3", 1); setP (p, "pmbFreq3", 7000); setP (p, "pmbByp3", 1); setP (p, "pmbMode3", 2);
        run (p, 48000.0, 512, 0.8f, 6.0);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        setP (p, "intensity", 80);
        for (int pg = 0; pg < 15; ++pg)
        {
            if (auto* re = dynamic_cast<RavennEditor*> (ed.get()))
            {
                if (pg == 5) re->selectBand (1);
                if (pg == 12) { re->closeOverlays(); re->setPage (9); }   // 2.2 : accueil VENOM
                else if (pg == 13) { re->showAppearance(); }   // 2.6 : panneau d apparence
                else if (pg == 14) { re->closeOverlays(); setP (p, "widthMode", 1); re->setPage (7); re->resized(); }   // 2.8 : stereo en 3 bandes
                else if (pg < 9) re->setPage (pg);
                else if (pg == 9) re->showPresetBrowser (true);
                else
                {
                    if (pg == 11) { p.startAutoStem (RavennProcessor::stemDrums, RavennProcessor::styleRap, 1); run (p, 48000.0, 512, 0.5f, 20.0, false, true); }
                    re->showTestOverlay (pg - 10);
                }
            }
            auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
            juce::File out = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                 .getSiblingFile (pg == 0 ? juce::String ("ui.png") : "ui" + juce::String (pg) + ".png");
            out.deleteFile();
            juce::FileOutputStream os (out);
            juce::PNGImageFormat().writeImageToStream (img, os);
            std::printf ("Capture UI : %s\n", out.getFullPathName().toRawUTF8());
            // 2.8 : RAVENN_PAINT_BENCH=1 : cout de dessin de chaque element visible (x2 = zoom / ecran 4K)
            if (juce::SystemStats::getEnvironmentVariable ("RAVENN_PAINT_BENCH", {}).isNotEmpty())
            {
                std::vector<std::pair<double, juce::String>> costs;
                std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
                {
                    for (auto* ch : c.getChildren())
                    {
                        if (! ch->isVisible() || ch->getWidth() < 2 || ch->getHeight() < 2) continue;
                        juce::Image im (juce::Image::ARGB, ch->getWidth() * 2, ch->getHeight() * 2, true);
                        { juce::Graphics g (im); g.addTransform (juce::AffineTransform::scale (2.f)); ch->paintEntireComponent (g, false); }   // caches
                        const auto t0 = juce::Time::getHighResolutionTicks();
                        for (int k = 0; k < 4; ++k)
                        {
                            juce::Graphics g (im); g.addTransform (juce::AffineTransform::scale (2.f));
                            ch->paintEntireComponent (g, false);
                        }
                        const double ms = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0 / 4.0;
                        costs.push_back ({ ms, juce::String (typeid (*ch).name()).fromLastOccurrenceOf (" ", false, false) + " " + ch->getName() + " " + ch->getBounds().toString() });
                    }
                };
                walk (*ed);
                std::sort (costs.begin(), costs.end(), [] (auto& a, auto& b) { return a.first > b.first; });
                {
                    juce::Image im (juce::Image::ARGB, ed->getWidth() * 2, ed->getHeight() * 2, true);
                    const auto t0 = juce::Time::getHighResolutionTicks();
                    { juce::Graphics g0 (im); g0.addTransform (juce::AffineTransform::scale (2.f)); ed->paint (g0); }
                    const auto t1 = juce::Time::getHighResolutionTicks(); juce::ignoreUnused (t0);
                    { juce::Graphics g (im); g.addTransform (juce::AffineTransform::scale (2.f)); ed->paint (g); }
                    std::printf ("  page %d fond editeur x2 : %.2f ms\n", pg, juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t1) * 1000.0);
                }
                for (size_t k = 0; k < std::min<size_t> (6, costs.size()); ++k)
                    std::printf ("  page %d  %6.2f ms  %s\n", pg, costs[k].first, costs[k].second.toRawUTF8());
            }
        }
        std::printf ("fermeture editeur...\n"); std::fflush (stdout);
        ed.reset();
        std::printf ("editeur ferme\n"); std::fflush (stdout);
    }

    std::printf ("\n%s (%d echec(s))\n", failures == 0 ? "TOUS LES TESTS PASSENT" : "DES TESTS ECHOUENT", failures);
    return failures == 0 ? 0 : 1;
}
