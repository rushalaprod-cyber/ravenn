#include "PluginProcessor.h"
// 2.8 : profilage par etage (seulement dans ravennTest : RAVENN_PROFILE)
#if RAVENN_PROFILE
namespace rvprof { double acc[32] {}; int last = -1; juce::int64 t0 = 0; const char* names[32] {}; }
 #define RV_PROF(k, nm) { const auto now_ = juce::Time::getHighResolutionTicks(); if (rvprof::last >= 0 && k != 1) rvprof::acc[rvprof::last] += (double) (now_ - rvprof::t0); rvprof::last = k; rvprof::names[k] = nm; rvprof::t0 = now_; }
 #define RV_PROF_END() { const auto now_ = juce::Time::getHighResolutionTicks(); if (rvprof::last >= 0) rvprof::acc[rvprof::last] += (double) (now_ - rvprof::t0); rvprof::last = -1; }
#else
 #define RV_PROF(k, nm)
 #define RV_PROF_END()
#endif
#include "PluginEditor.h"

namespace
{
    juce::String dbText (float v, int)  { return (v > 0.f ? "+" : "") + juce::String (v, 1) + " dB"; }
    juce::String pctText (float v, int) { return juce::String (juce::roundToInt (v)) + " %"; }
    juce::String hzText (float v, int)
    {
        return v >= 1000.f ? juce::String (v / 1000.f, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
    }
    juce::String msText (float v, int)  { return juce::String (v, v < 10.f ? 2 : 0) + " ms"; }

    inline void updateMax (std::atomic<float>& a, float v) { if (v > a.load()) a.store (v); }
    inline void updateMin (std::atomic<float>& a, float v) { if (v < a.load()) a.store (v); }

    inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
    inline double toLufs (double ms)   { return ms > 1e-12 ? -0.691 + 10.0 * std::log10 (ms) : -100.0; }

    // Cibles : 0 LUFS (max), -4 tres fort, -7 loud, -9 club, -11 Spotify loud,
    // -14 streaming, -16 Apple Music, -23 EBU R128 (TV), reference importee
    constexpr float amTargets[RavennProcessor::numTargets] = { 0.f, -4.f, -7.f, -9.f, -11.f, -14.f, -16.f, -23.f, -14.f };
    constexpr int refTargetIdx = 8;

    // Courbes cibles de l'equilibreur spectral (energie par octave, 31 Hz - 16 kHz)
    constexpr float defaultTilt[RavennProcessor::nOct] = { -6.f, -2.f, -1.f, -2.5f, -4.5f, -6.5f, -8.5f, -10.5f, -13.f, -18.f };
    constexpr float targetCurves[10][RavennProcessor::nOct] = {
        { -6.f, -2.f, -1.f, -2.5f, -4.5f, -6.5f, -8.5f, -10.5f, -13.f, -18.f },   // MODERN
        {  0.f,  0.f,  0.f,  0.f,   0.f,   0.f,   0.f,   0.f,    0.f,   0.f  },   // PINK (non utilise)
        {  0.f,  0.f,  0.f,  0.f,   0.f,   0.f,   0.f,   0.f,    0.f,   0.f  },   // REFERENCE (non utilise)
        { -4.f, -0.5f, 0.f, -2.f,  -4.5f, -7.f,  -9.5f, -12.f, -15.5f, -21.f },   // WARM
        { -7.f, -3.f, -2.f, -3.f,  -4.5f, -6.f,  -7.5f,  -9.f,  -11.f, -15.5f },  // BRIGHT
        { -2.f,  0.f, -1.f, -4.f,  -6.5f, -8.f,  -9.f,  -10.5f, -13.f, -18.f },   // HIP-HOP / TRAP
        { -3.f,  0.f, -1.5f, -4.f, -6.f,  -7.f,  -8.f,  -9.f,   -11.f, -16.f },   // EDM / CLUB
        { -9.f, -4.f, -2.f, -2.f,  -3.5f, -5.f,  -6.5f, -9.f,   -12.f, -17.f },   // ROCK
        { -12.f, -6.f, -3.f, -3.f, -4.f,  -5.5f, -7.5f, -10.f,  -13.f, -18.f },   // ACOUSTIC
        { -9.f, -4.f, -2.5f, -3.f, -4.f,  -5.f,  -6.f,  -8.5f,  -12.f, -17.f } }; // VOCAL

    // Constantes calees par mesure de MONSTER (banc Tools/Probe.cpp), ajustement
    // numerique sur 4 niveaux : -30 / -24 / -18 / -12 dBFS
    constexpr double mouthC2 = 1.24, mouthK = 4.0, mouthLim = 0.45;
    constexpr double maskA = 5.16, maskG = 2.44;   // a = 5,79 / 1,122 (le Body ouvre le Side avant)

    constexpr double octC[RavennProcessor::nOct] = { 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    void setOctaveFilter (gdsp::BandFilter& f, double fs, int b)
    {
        const double lo = octC[b] / std::sqrt (2.0), hi = octC[b] * std::sqrt (2.0);
        f.set (fs, lo, hi < fs * 0.45 ? hi : 0.0);
    }

    struct RefLoader : juce::Thread
    {
        std::function<void (RefLoader&)> fn;
        RefLoader() : juce::Thread ("ravenn reference") {}
        void run() override { fn (*this); }
    };
}

float RavennProcessor::targetLufs (int idx) { return amTargets[juce::jlimit (0, numTargets - 1, idx)]; }

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout RavennProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> v;

    // 2.8.2 : parametres historiques sans effet sur le son. Ils restent declares (memes id) pour
    // relire les anciens projets et presets, mais ne sont plus proposes a l automation du DAW.
    auto automatable = [] (const String& id)
    {
        static const StringArray legacy { "delta", "space", "spaceSize", "spaceLow", "wingsBand",
                                          "depth3dHi", "depth3dQ", "mbKnee", "mbSlope" };
        static const StringArray legacyPrefix { "mbThr", "mbRatio", "mbAtt", "mbRel", "mbGain", "mbSolo", "mbByp",
                                                "dynFreq", "dynQ", "dynThr", "dynRange" };
        if (legacy.contains (id)) return false;
        for (auto& pre : legacyPrefix)
            if (id.startsWith (pre) && id.substring (pre.length()).containsOnly ("0123456789") && id.length() > pre.length())
                return false;
        return true;
    };
    auto fAttr = [&] (const String& id) { return AudioParameterFloatAttributes().withAutomatable (automatable (id)); };

    auto dB = [&] (const char* id, const char* name, float lo, float hi, float def)
    {
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name,
                         NormalisableRange<float> (lo, hi, 0.1f), def,
                         fAttr (id).withStringFromValueFunction (dbText).withLabel ("dB")));
    };
    auto pct = [&] (const char* id, const char* name, float hi, float def)
    {
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name,
                         NormalisableRange<float> (0.f, hi, 0.1f), def,
                         fAttr (id).withStringFromValueFunction (pctText).withLabel ("%")));
    };
    // 2.8 : potards de l accueil progressifs : le milieu de la course = "centre" % (plus fin au debut)
    auto pctSkew = [&] (const char* id, const char* name, float centre, float def)
    {
        NormalisableRange<float> r (0.f, 100.f, 0.1f);
        r.setSkewForCentre (centre);
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                         fAttr (id).withStringFromValueFunction (pctText).withLabel ("%")));
    };
    auto hz = [&] (const char* id, const char* name, float lo, float hi, float centre, float def)
    {
        NormalisableRange<float> r (lo, hi, 1.f);
        r.setSkewForCentre (centre);
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                         fAttr (id).withStringFromValueFunction (hzText).withLabel ("Hz")));
    };
    auto ms = [&] (const char* id, const char* name, float lo, float hi, float centre, float def)
    {
        NormalisableRange<float> r (lo, hi, 0.01f);
        r.setSkewForCentre (centre);
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                         fAttr (id).withStringFromValueFunction (msText).withLabel ("ms")));
    };
    auto choice = [&] (const char* id, const char* name, StringArray items, int def)
    {
        v.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id, 1 }, name, items, def,
                         AudioParameterChoiceAttributes().withAutomatable (automatable (id))));
    };
    auto toggle = [&] (const char* id, const char* name, bool def)
    {
        v.push_back (std::make_unique<AudioParameterBool> (ParameterID { id, 1 }, name, def,
                         AudioParameterBoolAttributes().withAutomatable (automatable (id))));
    };

    // vitesses : on affiche SLOW / FAST plutot qu'un pourcentage trompeur
    auto speedParam = [&] (const char* id, const char* name, float def, bool fastFirst)
    {
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, NormalisableRange<float> (0.f, 100.f, 0.1f), def,
            fAttr (id).withStringFromValueFunction ([fastFirst] (float x, int)
            {
                const float s = fastFirst ? 100.f - x : x;        // s : 0 = lent, 100 = rapide
                const char* w = s < 15.f ? "VERY SLOW" : s < 40.f ? "SLOW" : s < 60.f ? "MEDIUM" : s < 85.f ? "FAST" : "VERY FAST";
                return String (w);
            })));
    };
    dB  ("in",       "In",           -15.f, 15.f, 0.f);
    pctSkew ("talon", "Talon", 30.f, 0.f);
    pctSkew ("wings", "Width", 35.f, 0.f);   // 2.7 : WIDTH (stereo space), id inchange pour les automations
    choice ("wingsBand", "Wings Band", { "MID", "HI MID", "HIGH", "FULL" }, 0);
    dB  ("clip",     "Clipper",      -15.f, 15.f, 0.f);
    toggle ("link",  "Link",         false);
    dB  ("out",      "Out",          -15.f, 15.f, 0.f);

    pct ("depth",    "Bass Depth",   100.f, 0.f);
    pct ("analog",   "Analog",       100.f, 0.f);
    choice ("clipShape", "Clip Shape", { "HARD", "SOFT", "ANALOG" }, 0);
    choice ("clipBand",  "Clip Band",  { "FULL", "LOW", "MID", "HIGH" }, 0);
    dB  ("tilt",     "Tilt",         -6.f, 6.f, 0.f);
    dB  ("lowShelf", "Low",          -6.f, 6.f, 0.f);
    dB  ("air",      "Air",           0.f, 6.f, 0.f);
    choice ("eqPos", "EQ Position",  { "PRE", "POST" }, 0);
    pct ("width",    "Width Trim",   200.f, 100.f);
    toggle ("monoBass", "Mono Bass", false);
    hz  ("monoFreq", "Mono Freq",    20.f, 300.f, 100.f, 120.f);
    pct ("mix",      "Mix",          100.f, 100.f);
    toggle ("delta", "Delta",        false);
    toggle ("autoGain", "Auto Gain", false);
    choice ("os",    "Oversampling", { "x1", "x2", "x4", "x8", "x16" }, 2);
    toggle ("noLatency", "No Latency", false);
    choice ("amTarget", "Auto Master Target",
            { "0 LUFS (MAX)", "-4 EXTREME", "-7 LOUD", "-9 CLUB", "-11 SPOTIFY LOUD", "-14 STREAMING",
              "-16 APPLE MUSIC", "-23 EBU R128 (TV)", "REFERENCE" }, 3);
    toggle ("bypass", "Bypass",      false);
    pct ("punch",    "Punch",        100.f, 0.f);
    pct ("ott",      "OTT Depth",    100.f, 0.f);
    speedParam ("ottTime",  "OTT Time",     50.f, true);
    toggle ("body",  "Body",         false);

    // 1.2 : dynamics 3 bandes
    hz  ("ottXLo",   "OTT Low/Mid",   40.f, 400.f, 120.f, 88.f);
    hz  ("ottXHi",   "OTT Mid/High",  800.f, 8000.f, 2500.f, 2500.f);
    pct ("ottLow",   "OTT Low",       100.f, 100.f);
    pct ("ottMid",   "OTT Mid",       100.f, 100.f);
    pct ("ottHigh",  "OTT High",      100.f, 100.f);

    // Limiteur
    toggle ("limOn", "Limiter",       true);
    dB  ("limGain",  "Limiter Gain",   0.f, 24.f, 0.f);
    dB  ("limCeil",  "Ceiling",       -12.f, 0.f, -0.3f);
    choice ("limStyle", "Limiter Style",
            { "TRANSPARENT", "PUNCHY", "DYNAMIC", "ALLROUND", "AGGRESSIVE", "MODERN", "BUS", "SAFE",
              "STEALTH TIGHT", "STEALTH BALANCED", "STEALTH HARMONICS 1", "STEALTH HARMONICS 2" }, 0);
    ms  ("limLook",   "Lookahead",    0.f, 5.f, 1.5f, 2.f);
    ms  ("limAttack", "Attack",       0.f, 5.f, 1.f, 1.f);
    ms  ("limRelease","Release",      1.f, 1000.f, 80.f, 80.f);
    pct ("limLinkT",  "Link Transients", 100.f, 75.f);
    pct ("limLinkR",  "Link Release", 100.f, 50.f);
    toggle ("limTP",  "True Peak",    true);
    toggle ("limUnity","Unity Gain",  false);
    pct ("limSoft",   "Soft Clip",    100.f, 0.f);
    choice ("dither", "Dither",       { "OFF", "24 BIT", "20 BIT", "16 BIT" }, 0);

    // Saturation multibande
    hz  ("satXLo",   "Sat Low/Mid",   50.f, 800.f, 200.f, 200.f);
    hz  ("satXHi",   "Sat Mid/High",  1000.f, 10000.f, 3000.f, 3000.f);
    pct ("satMix",   "Sat Mix",       100.f, 100.f);
    const StringArray satStyles { "CLEAN TUBE", "WARM TUBE", "TAPE", "TRANSISTOR", "AMP", "RECTIFY", "FOLDBACK" };
    dB  ("satDrive1", "Sat Low Drive",  0.f, 24.f, 0.f);
    dB  ("satDrive2", "Sat Mid Drive",  0.f, 24.f, 0.f);
    dB  ("satDrive3", "Sat High Drive", 0.f, 24.f, 0.f);
    choice ("satStyle1", "Sat Low Style",  satStyles, 1);
    choice ("satStyle2", "Sat Mid Style",  satStyles, 0);
    choice ("satStyle3", "Sat High Style", satStyles, 2);

    // Caractere analogique / vinyle
    choice ("charType", "Character",
            { "TAPE 15 IPS", "TAPE 30 IPS", "CASSETTE", "TUBE CONSOLE", "CLASS-A CONSOLE", "TRANSFORMER", "VINYL", "ANALOG" }, 0);
    pct ("charAmt",   "Character Amount", 100.f, 0.f);
    pct ("charWow",   "Wow & Flutter",    100.f, 0.f);
    pct ("charNoise", "Vinyl Crackle",    100.f, 0.f);

    // Fresh air, voix, espace
    pct ("airMid",   "Mid Air",       100.f, 0.f);
    pct ("airHigh",  "High Air",      100.f, 0.f);
    dB  ("voice",    "Voice Presence", -6.f, 6.f, 0.f);
    hz  ("voiceFreq","Voice Freq",    800.f, 6000.f, 2500.f, 2500.f);
    pct ("depth3d",  "3D",            100.f, 0.f);
    pct ("space",    "Space",         100.f, 0.f);
    pct ("spaceSize","Space Size",    100.f, 40.f);
    pct ("scDepth",  "Voice Sidechain", 100.f, 0.f);
    pct ("refMatch", "Reference Match", 100.f, 0.f);

    // 1.3
    pct ("fatten",    "Fatten",        100.f, 0.f);
    pct ("fatColor",  "Fatten Color",  100.f, 50.f);
    pct ("imgLow",    "Imager Low",    200.f, 100.f);
    pct ("imgMid",    "Imager Mid",    200.f, 100.f);
    pct ("imgHigh",   "Imager High",   200.f, 100.f);
    pct ("stabilize", "Stabilizer",    100.f, 0.f);
    pct ("voiceFocus","Voice Focus",   100.f, 0.f);

    // 1.5
    hz  ("lowCut",  "Low Cut",   10.f, 300.f, 40.f, 10.f);
    hz  ("highCut", "High Cut",  4000.f, 22000.f, 12000.f, 22000.f);
    pct ("clipKnee", "Clip Knee", 100.f, 44.f);
    toggle ("clipMS", "Clip M/S", false);
    hz  ("spaceLow", "Space Low Cut", 40.f, 1000.f, 220.f, 220.f);
    hz  ("depth3dFreq", "3D Low Cut", 200.f, 5000.f, 1000.f, 800.f);
    hz  ("dsFreq",  "De-esser Freq", 2500.f, 12000.f, 6000.f, 6500.f);
    dB  ("dsThr",   "De-esser Threshold", -60.f, 0.f, -30.f);
    dB  ("dsRange", "De-esser Range", 0.f, 12.f, 0.f);
    toggle ("dsListen", "De-esser Listen", false);
    pct ("specRes",   "Resonance Tame", 100.f, 0.f);
    speedParam ("specSpeed", "Spectral Speed", 50.f, false);
    choice ("specTarget", "Spectral Target", { "MODERN", "PINK", "REFERENCE", "WARM", "BRIGHT", "HIP-HOP / TRAP",
                                               "EDM / CLUB", "ROCK", "ACOUSTIC", "VOCAL" }, 0);
    toggle ("dsAuto", "Auto De-esser", false);

    // 1.7
    hz  ("clipXLo",  "Clip Low/Mid",    60.f, 1000.f, 250.f, 200.f);
    hz  ("clipXHi",  "Clip Mid/High",   1000.f, 12000.f, 4000.f, 4000.f);
    hz  ("dsFreqHi", "De-esser Freq High", 4000.f, 20000.f, 12000.f, 20000.f);
    // 2.8 : de-esser facon Pro-DS
    choice ("dsMode", "De-esser Mode", { "ALLROUND", "SINGLE VOCAL" }, 0);
    choice ("dsBand", "De-esser Band", { "SPLIT", "WIDE" }, 0);
    ms  ("dsLook",  "De-esser Lookahead", 0.f, 15.f, 3.f, 0.f);
    pct ("dsLink",  "De-esser Stereo Link", 100.f, 100.f);
    v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "voiceQ", 1 }, "Voice Q", NormalisableRange<float> (0.3f, 4.f, 0.01f, 0.5f), 0.9f));
    hz  ("depth3dHi", "3D High Cut", 2000.f, 20000.f, 8000.f, 20000.f);
    v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "depth3dQ", 1 }, "3D Q", NormalisableRange<float> (0.3f, 2.f, 0.01f), 0.6f, fAttr ("depth3dQ")));
    toggle ("glueOn", "Glue", false);
    dB  ("glueThr", "Glue Threshold", -40.f, 0.f, 0.f);
    choice ("glueRatio", "Glue Ratio", { "1.5:1", "2:1", "4:1", "10:1" }, 1);
    choice ("glueAtt", "Glue Attack", { "0.1 ms", "0.3 ms", "1 ms", "3 ms", "10 ms", "30 ms" }, 3);
    choice ("glueRel", "Glue Release", { "0.1 s", "0.3 s", "0.6 s", "1.2 s", "AUTO" }, 4);
    dB  ("glueMakeup", "Glue Makeup", 0.f, 15.f, 0.f);
    pct ("glueMix", "Glue Mix", 100.f, 100.f);
    choice ("glueHpf", "Glue Sidechain HPF", { "OFF", "60 Hz", "90 Hz", "150 Hz" }, 0);
    toggle ("specCut", "Spectral Cut Only", false);
    toggle ("mbAuto", "MB Auto Gain", false);

    // 1.8
    toggle ("glueAuto", "Glue Auto Gain", true);
    pctSkew ("kick", "Kick Presence", 30.f, 0.f);
    // 1.9
    pct ("clipMSAmt", "Clip Mid-Side", 100.f, 0.f);
    dB  ("postClip", "Post Clip", -12.f, 12.f, 0.f);
    choice ("widthMode", "Width Mode", { "GLOBAL", "3 BANDS" }, 0);
    choice ("punchMode", "Punch Mode", { "ALL", "KICK" }, 0);
    toggle ("safeGain", "Safe Gain", true);
    toggle ("liquidOn", "Liquid", false);
    pct ("liquid", "Liquid Amount", 100.f, 50.f);
    // 2.2 : INTENSITY, macro de l'ecran d'accueil. 50 = neutre (anciens presets inchanges).
    pctSkew ("intensity", "Intensity", 30.f, 0.f);    // 2.3b : couche bonus, 0 = neutre
    pctSkew ("glueAmt", "Glue Amount", 30.f, 0.f);    // 2.3b : glue de l accueil (0 = rien)
    choice ("limChar", "Limiter Character", { "clean", "punchy", "warm", "clip", "loud" }, 0);   // 2.3b : auto limit
    toggle ("intensityLink", "Intensity Link", false);   // 2.4b : INTENSITY bouge les reglages (macro)
    // 2.0 : rack analogique, 2 slots de plus en serie apres CHARACTER
    for (int s = 2; s <= 3; ++s)
    {
        choice (s == 2 ? "charType2" : "charType3", s == 2 ? "Character 2" : "Character 3",
                { "OFF", "TAPE 15 IPS", "TAPE 30 IPS", "CASSETTE", "TUBE CONSOLE", "CLASS-A CONSOLE", "TRANSFORMER", "VINYL", "ANALOG" }, 0);
        pct (s == 2 ? "charAmt2" : "charAmt3", s == 2 ? "Character 2 Amount" : "Character 3 Amount", 100.f, 30.f);
    }
    toggle ("dsOn", "De-esser", true);
    hz  ("imgX1", "Width Low/Mid",  60.f, 1000.f, 250.f, 250.f);
    hz  ("imgX2", "Width Mid/High", 1000.f, 12000.f, 4000.f, 4000.f);
    const StringArray slopes { "12 dB/oct", "24 dB/oct", "48 dB/oct" };
    choice ("mbSlope",   "MB Crossover Slope",    slopes, 1);
    choice ("satSlope",  "Sat Crossover Slope",   slopes, 1);
    choice ("clipSlope", "Clip Crossover Slope",  slopes, 1);
    choice ("imgSlope",  "Width Crossover Slope", slopes, 1);

    // 1.4 : compresseur multibande 4 bandes + EQ dynamique 2 bandes
    toggle ("mbOn", "Multiband", false);
    hz  ("mbX1", "MB Low/LowMid",   30.f, 600.f, 150.f, 120.f);
    hz  ("mbX2", "MB LowMid/HiMid", 200.f, 5000.f, 1000.f, 1000.f);
    hz  ("mbX3", "MB HiMid/High",   1500.f, 16000.f, 6000.f, 6000.f);
    dB  ("mbKnee", "MB Knee", 0.f, 24.f, 6.f);
    pct ("mbMix",  "MB Mix",  100.f, 100.f);
    for (int b = 1; b <= 4; ++b)
    {
        const String n (b);
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mbThr" + n, 1 }, "MB" + n + " Threshold",
                         NormalisableRange<float> (-60.f, 0.f, 0.1f), -18.f,
                         fAttr ("mbThr" + n).withStringFromValueFunction (dbText).withLabel ("dB")));
        {
            NormalisableRange<float> r (1.f, 20.f, 0.01f);
            r.setSkewForCentre (4.f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mbRatio" + n, 1 }, "MB" + n + " Ratio", r, 2.5f,
                             fAttr ("mbRatio" + n).withStringFromValueFunction ([] (float x, int) { return String (x, x < 10.f ? 1 : 0) + ":1"; })));
        }
        {
            NormalisableRange<float> r (0.1f, 200.f, 0.01f);
            r.setSkewForCentre (15.f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mbAtt" + n, 1 }, "MB" + n + " Attack", r, b == 1 ? 25.f : 10.f,
                             fAttr ("mbAtt" + n).withStringFromValueFunction (msText).withLabel ("ms")));
        }
        {
            NormalisableRange<float> r (10.f, 2000.f, 0.1f);
            r.setSkewForCentre (150.f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mbRel" + n, 1 }, "MB" + n + " Release", r, b == 1 ? 200.f : 120.f,
                             fAttr ("mbRel" + n).withStringFromValueFunction (msText).withLabel ("ms")));
        }
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "mbGain" + n, 1 }, "MB" + n + " Gain",
                         NormalisableRange<float> (-12.f, 12.f, 0.1f), 0.f,
                         fAttr ("mbGain" + n).withStringFromValueFunction (dbText).withLabel ("dB")));
        v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "mbSolo" + n, 1 }, "MB" + n + " Solo", false, AudioParameterBoolAttributes().withAutomatable (false)));
        v.push_back (std::make_unique<AudioParameterBool> (ParameterID { "mbByp" + n, 1 }, "MB" + n + " Bypass", false, AudioParameterBoolAttributes().withAutomatable (false)));
    }
    for (int b = 1; b <= 2; ++b)
    {
        const String n (b);
        {
            NormalisableRange<float> r (30.f, 16000.f, 1.f);
            r.setSkewForCentre (1000.f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "dynFreq" + n, 1 }, "Dyn" + n + " Freq", r, b == 1 ? 250.f : 3500.f,
                             fAttr ("dynFreq" + n).withStringFromValueFunction (hzText).withLabel ("Hz")));
        }
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "dynQ" + n, 1 }, "Dyn" + n + " Q",
                         NormalisableRange<float> (0.3f, 8.f, 0.01f, 0.5f), 1.2f, fAttr ("dynQ" + n)));
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "dynThr" + n, 1 }, "Dyn" + n + " Threshold",
                         NormalisableRange<float> (-60.f, 0.f, 0.1f), -30.f,
                         fAttr ("dynThr" + n).withStringFromValueFunction (dbText).withLabel ("dB")));
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "dynRange" + n, 1 }, "Dyn" + n + " Range",
                         NormalisableRange<float> (-12.f, 12.f, 0.1f), 0.f,
                         fAttr ("dynRange" + n).withStringFromValueFunction (dbText).withLabel ("dB")));
    }

    // 2.3 : multibande a bandes libres (8 bandes, facon Pro-MB). Remplace l'ancien 4 bandes + EQ dynamique
    // (leurs parametres restent pour relire les anciens presets, convertis au chargement).
    for (int b = 1; b <= pmb::maxBands; ++b)
    {
        const String n (b), N = "PMB" + n + " ";
        auto I = [&] (const char* base) { return String (base) + n; };
        auto M = [&] (const char* what) { return N + what; };
        toggle (I ("pmbOn").toRawUTF8(),    M ("On").toRawUTF8(), false);
        hz     (I ("pmbFreq").toRawUTF8(),  M ("Freq").toRawUTF8(), 20.f, 20000.f, 1000.f, pmb::defaultFreq[b - 1]);
        {
            NormalisableRange<float> r (0.2f, 5.f, 0.01f);
            r.setSkewForCentre (1.5f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { I ("pmbWidth"), 1 }, M ("Width"), r, 1.5f,
                             fAttr (I ("pmbWidth")).withStringFromValueFunction ([] (float x, int) { return String (x, 2) + " oct"; })));
        }
        v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { I ("pmbThr"), 1 }, M ("Threshold"),
                         NormalisableRange<float> (-60.f, 0.f, 0.1f), -24.f,
                         fAttr (I ("pmbThr")).withStringFromValueFunction (dbText).withLabel ("dB")));
        {
            NormalisableRange<float> r (1.f, 20.f, 0.01f);
            r.setSkewForCentre (4.f);
            v.push_back (std::make_unique<AudioParameterFloat> (ParameterID { I ("pmbRatio"), 1 }, M ("Ratio"), r, 3.f,
                             fAttr (I ("pmbRatio")).withStringFromValueFunction ([] (float x, int) { return String (x, x < 10.f ? 1 : 0) + ":1"; })));
        }
        dB     (I ("pmbRange").toRawUTF8(), M ("Range").toRawUTF8(), 0.f, 30.f, 12.f);
        choice (I ("pmbMode").toRawUTF8(),  M ("Mode").toRawUTF8(), { "compress", "expand", "boost", "lift" }, 0);
        choice (I ("pmbStereo").toRawUTF8(), M ("Stereo").toRawUTF8(), { "stereo", "mid", "side", "left", "right" }, 0);
        ms     (I ("pmbAtt").toRawUTF8(),   M ("Attack").toRawUTF8(), 0.1f, 300.f, 15.f, 10.f);
        ms     (I ("pmbRel").toRawUTF8(),   M ("Release").toRawUTF8(), 10.f, 2000.f, 150.f, 150.f);
        dB     (I ("pmbKnee").toRawUTF8(),  M ("Knee").toRawUTF8(), 0.f, 24.f, 6.f);
        dB     (I ("pmbGain").toRawUTF8(),  M ("Gain").toRawUTF8(), -12.f, 12.f, 0.f);
        toggle (I ("pmbSolo").toRawUTF8(),  M ("Solo").toRawUTF8(), false);
        toggle (I ("pmbByp").toRawUTF8(),   M ("Bypass").toRawUTF8(), false);
    }

    return { v.begin(), v.end() };
}

//==============================================================================
RavennProcessor::RavennProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput  ("Voice Sidechain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, &undo, "RAVENN", createLayout()),
      presets (apvts)
{
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id); };
    p.in = get ("in");             p.mouth = get ("talon");         p.mask = get ("wings");
    p.maskBand = get ("wingsBand"); p.depth = get ("depth");         p.analog = get ("analog");
    p.clip = get ("clip");         p.clipShape = get ("clipShape"); p.clipBand = get ("clipBand");
    p.link = get ("link");         p.out = get ("out");
    p.tilt = get ("tilt");         p.lowShelf = get ("lowShelf");   p.air = get ("air");  p.eqPos = get ("eqPos");
    p.width = get ("width");       p.monoBass = get ("monoBass");   p.monoFreq = get ("monoFreq");
    p.mix = get ("mix");           p.delta = get ("delta");         p.autoGain = get ("autoGain");
    p.os = get ("os");             p.noLatency = get ("noLatency"); p.amTarget = get ("amTarget");
    p.bypass = get ("bypass");     p.punch = get ("punch");         p.ott = get ("ott");
    p.ottTime = get ("ottTime");   p.body = get ("body");
    p.ottXLo = get ("ottXLo");     p.ottXHi = get ("ottXHi");
    p.ottLow = get ("ottLow");     p.ottMid = get ("ottMid");       p.ottHigh = get ("ottHigh");
    p.limOn = get ("limOn");       p.limGain = get ("limGain");     p.limCeil = get ("limCeil");
    p.limStyle = get ("limStyle"); p.limLook = get ("limLook");     p.limAttack = get ("limAttack");
    p.limRelease = get ("limRelease"); p.limLinkT = get ("limLinkT"); p.limLinkR = get ("limLinkR");
    p.limTP = get ("limTP");       p.limUnity = get ("limUnity");   p.limSoft = get ("limSoft");
    p.dither = get ("dither");
    p.satXLo = get ("satXLo");     p.satXHi = get ("satXHi");       p.satMix = get ("satMix");
    p.satDrive[0] = get ("satDrive1"); p.satDrive[1] = get ("satDrive2"); p.satDrive[2] = get ("satDrive3");
    p.satStyle[0] = get ("satStyle1"); p.satStyle[1] = get ("satStyle2"); p.satStyle[2] = get ("satStyle3");
    p.charType = get ("charType"); p.charAmt = get ("charAmt");     p.charWow = get ("charWow");
    p.charNoise = get ("charNoise");
    p.airMid = get ("airMid");     p.airHigh = get ("airHigh");
    p.voice = get ("voice");       p.voiceFreq = get ("voiceFreq");
    p.depth3d = get ("depth3d");   p.space = get ("space");         p.spaceSize = get ("spaceSize");
    p.scDepth = get ("scDepth");   p.refMatch = get ("refMatch");
    p.fatten = get ("fatten");     p.fatColor = get ("fatColor");
    p.imgLow = get ("imgLow");     p.imgMid = get ("imgMid");       p.imgHigh = get ("imgHigh");
    p.stabilize = get ("stabilize"); p.voiceFocus = get ("voiceFocus");
    p.mbOn = get ("mbOn"); p.mbKnee = get ("mbKnee"); p.mbMix = get ("mbMix");
    for (int k = 0; k < 3; ++k) p.mbX[k] = get (("mbX" + juce::String (k + 1)).toRawUTF8());
    for (int k = 0; k < 4; ++k)
    {
        const juce::String n (k + 1);
        p.mbThr[k] = apvts.getRawParameterValue ("mbThr" + n);   p.mbRatio[k] = apvts.getRawParameterValue ("mbRatio" + n);
        p.mbAtt[k] = apvts.getRawParameterValue ("mbAtt" + n);   p.mbRel[k] = apvts.getRawParameterValue ("mbRel" + n);
        p.mbGain[k] = apvts.getRawParameterValue ("mbGain" + n); p.mbSolo[k] = apvts.getRawParameterValue ("mbSolo" + n);
        p.mbByp[k] = apvts.getRawParameterValue ("mbByp" + n);
        mbGrAcc[(size_t) k].store (0.f);
    }
    p.lowCut = get ("lowCut"); p.highCut = get ("highCut"); p.clipKnee = get ("clipKnee"); p.clipMS = get ("clipMS");
    p.spaceLow = get ("spaceLow"); p.depth3dFreq = get ("depth3dFreq");
    p.dsFreq = get ("dsFreq"); p.dsThr = get ("dsThr"); p.dsRange = get ("dsRange"); p.dsListen = get ("dsListen");
    p.specRes = get ("specRes"); p.specSpeed = get ("specSpeed"); p.specTarget = get ("specTarget"); p.specCut = get ("specCut");
    p.mbAuto = get ("mbAuto"); p.dsAuto = get ("dsAuto");
    p.clipXLo = get ("clipXLo"); p.clipXHi = get ("clipXHi"); p.dsFreqHi = get ("dsFreqHi"); p.voiceQ = get ("voiceQ");
    p.depth3dHi = get ("depth3dHi"); p.depth3dQ = get ("depth3dQ");
    p.glueOn = get ("glueOn"); p.glueThr = get ("glueThr"); p.glueRatio = get ("glueRatio"); p.glueAtt = get ("glueAtt");
    p.glueRel = get ("glueRel"); p.glueMakeup = get ("glueMakeup"); p.glueMix = get ("glueMix"); p.glueHpf = get ("glueHpf");
    p.kick = get ("kick"); p.liquidOn = get ("liquidOn"); p.liquid = get ("liquid"); p.safeGain = get ("safeGain"); p.charType2 = get ("charType2"); p.charAmt2 = get ("charAmt2"); p.charType3 = get ("charType3"); p.charAmt3 = get ("charAmt3"); p.clipMSAmt = get ("clipMSAmt"); p.postClip = get ("postClip"); p.widthMode = get ("widthMode"); p.punchMode = get ("punchMode"); p.glueAuto = get ("glueAuto"); p.dsOn = get ("dsOn"); p.dsMode = get ("dsMode"); p.dsBand = get ("dsBand"); p.dsLook = get ("dsLook"); p.dsLink = get ("dsLink"); p.imgX1 = get ("imgX1"); p.imgX2 = get ("imgX2");
    p.intensity = get ("intensity"); p.glueAmt = get ("glueAmt"); p.intensityLink = get ("intensityLink");
    for (int b = 0; b < pmb::maxBands; ++b)
    {
        const juce::String n (b + 1);
        auto g2 = [&] (const char* base) { return apvts.getRawParameterValue (juce::String (base) + n); };
        pp.on[(size_t) b] = g2 ("pmbOn"); pp.freq[(size_t) b] = g2 ("pmbFreq"); pp.width[(size_t) b] = g2 ("pmbWidth");
        pp.thr[(size_t) b] = g2 ("pmbThr"); pp.ratio[(size_t) b] = g2 ("pmbRatio"); pp.range[(size_t) b] = g2 ("pmbRange");
        pp.mode[(size_t) b] = g2 ("pmbMode"); pp.stereo[(size_t) b] = g2 ("pmbStereo"); pp.att[(size_t) b] = g2 ("pmbAtt"); pp.rel[(size_t) b] = g2 ("pmbRel");
        pp.knee[(size_t) b] = g2 ("pmbKnee"); pp.gain[(size_t) b] = g2 ("pmbGain"); pp.solo[(size_t) b] = g2 ("pmbSolo"); pp.byp[(size_t) b] = g2 ("pmbByp");
    }
    p.mbSlope = get ("mbSlope"); p.satSlope = get ("satSlope"); p.clipSlope = get ("clipSlope"); p.imgSlope = get ("imgSlope");
    for (int i = 0; i < clipWavSize; ++i)
    {
        clipWavPreHi[(size_t) i].store (0.f); clipWavPreLo[(size_t) i].store (0.f);
        clipWavPostHi[(size_t) i].store (0.f); clipWavPostLo[(size_t) i].store (0.f);
    }
    for (int i = 0; i < 512; ++i) { dsViewIn[(size_t) i].store (-100.f); dsViewGr[(size_t) i].store (0.f); }
    for (int i = 0; i < 512; ++i) { limViewIn[(size_t) i].store (0.f); limViewGr[(size_t) i].store (0.f); }
    for (int k = 0; k < 2; ++k)
    {
        const juce::String n (k + 1);
        p.dynFreq[k] = apvts.getRawParameterValue ("dynFreq" + n); p.dynQ[k] = apvts.getRawParameterValue ("dynQ" + n);
        p.dynThr[k] = apvts.getRawParameterValue ("dynThr" + n);   p.dynRange[k] = apvts.getRawParameterValue ("dynRange" + n);
        dynGain[(size_t) k].store (0.f);
    }

    for (int i = 0; i < scopeSize; ++i) { scopePeak[(size_t) i].store (0.f); scopeGr[(size_t) i].store (0.f); }
    for (auto& g : matchGains) g.store (0.f);

    startTimerHz (20);
}

RavennProcessor::~RavennProcessor()
{
    stopTimer();
    if (refThread != nullptr) refThread->stopThread (8000);
}

bool RavennProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    if (layouts.getMainInputChannelSet() != out)
        return false;
    if (layouts.inputBuses.size() > 1)
    {
        const auto sc = layouts.inputBuses[1];
        if (! sc.isDisabled() && sc != juce::AudioChannelSet::mono() && sc != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void RavennProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    baseRate = sampleRate;
    maxBlock = juce::jmax (1, samplesPerBlock);

    for (size_t k = 0; k < oversamplers.size(); ++k)
    {
        oversamplers[k] = std::make_unique<juce::dsp::Oversampling<float>> (
            2, k, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        oversamplers[k]->initProcessing ((size_t) maxBlock);
    }

    tpOversampler = std::make_unique<juce::dsp::Oversampling<float>> (
        2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, false);
    tpOversampler->initProcessing ((size_t) maxBlock);

    dryBuffer.setSize (2, maxBlock);
    tpBuffer.setSize (2, maxBlock);
    dryDelay.prepare ({ sampleRate, (juce::uint32) maxBlock, 2 });

    loudness.prepare (sampleRate, 2);
    // AUTO IN a l'insertion : uniquement sur une instance neuve, potard IN encore a 0
    if (autoInPending)
    {
        autoInPending = false;
        if (std::abs (p.in->load()) < 1e-3f) startAutoIn();
    }
    tpMax = 0.f;
    wetMs = dryMs = 0.0;
    agcGain = dlMatch = 1.0;

    for (int c = 0; c < 2; ++c)
    {
        for (auto* f : { &amShelf[(size_t) c], &amOutShelf[(size_t) c] })
            f->kWeightShelf (sampleRate);
        for (auto* f : { &amHp[(size_t) c], &amOutHp[(size_t) c] })
            f->kWeightHighpass (sampleRate);
    }
    static constexpr double bLo[5] = { 30.0, 120.0, 500.0, 4000.0, 12000.0 };
    static constexpr double bHi[5] = { 120.0, 500.0, 4000.0, 12000.0, 0.0 };
    for (int b = 0; b < 5; ++b) amBands[(size_t) b].set (sampleRate, bLo[b], bHi[b]);
    for (int b = 0; b < nOct; ++b) setOctaveFilter (amOct[(size_t) b], sampleRate, b);
    amLowS.setLowpass (sampleRate, 150.0);
    amSib.set (sampleRate, 4500.0, 10000.0);
    amLowM.setLowpass (sampleRate, 150.0);

    scopeSlice = juce::jmax (1, (int) std::lround (sampleRate * 0.01));
    scopeCount = 0;
    scopeAcc = 0.f;

    for (auto* r : { &rIn, &rWidth, &rMix, &rOut, &rMouth, &rMask, &rDepth, &rAnalog, &rClip,
                     &rBody, &rPunch, &rOtt, &rBypass, &r3d, &rSpace, &rAirM, &rAirH, &rChar, &rSatMix,
                     &rFat, &rFocus, &rStab })
        r->snap();
    stabilizer.prepare (sampleRate);
    mbComp.prepare (sampleRate);
    pmbEngine.prepare (sampleRate);
    spread.prepare (sampleRate); stereoSpace.prepare (sampleRate);
    widthKeeper.prepare (sampleRate); wingsLift.prepare (300.0, sampleRate); d3Lift.prepare (2500.0, sampleRate);
    glue.prepare (sampleRate);
    for (auto* w : { &mbWIn, &mbWOut })
    {
        (*w)[0].highpass (sampleRate, 120.0, 0.6);
        (*w)[1].highShelf (sampleRate, 2000.0, 0.7, 4.0);
        for (auto& f : *w) f.reset();
    }
    deEsser.prepare (sampleRate);
    dsLearner.prepare (sampleRate);
    kickFx.prepare (sampleRate);
    liquidFx.prepare (sampleRate); liquidCur = 0;
    spectral.prepare (sampleRate);
    lastLowCut = lastHighCut = -1.f;
    mbInMs = mbOutMs = 0; mbAg = 1.0;
    for (int c = 0; c < 2; ++c)
    {
        ltShelf[(size_t) c].kWeightShelf (sampleRate);
        ltHp[(size_t) c].kWeightHighpass (sampleRate);
    }
    ltBlock = juce::jmax (1, (int) (0.1 * sampleRate));
    ltBlocks.assign (300, 0.0);
    ltAcc = 0; ltCount = 0; ltPos = 0;
    currentSpec = false;
    dynEq.prepare (sampleRate);
    voiceFocus.prepare (sampleRate);
    for (int b = 0; b < nOct; ++b) setOctaveFilter (amOutOct[(size_t) b], sampleRate, b);
    for (auto& r : rSat) r.snap();

    punchFx.prepare (sampleRate);
    lastOttTime = p.ottTime->load();
    ottFx.prepare (sampleRate, lastOttTime * 0.01);
    limiter.prepare (sampleRate);
    ceilGuard.prepare (sampleRate);
    wow.prepare (sampleRate);
    crackle.prepare (sampleRate);
    depth3d.prepare (sampleRate);
    space.prepare (sampleRate);
    voiceDuck.prepare (sampleRate);
    lastVoiceF = -1.f;
    std::fill (specIn.begin(), specIn.end(), 0.f);
    std::fill (specOut.begin(), specOut.end(), 0.f);

    currentOs = currentLook = -1;
    lastEqPos = lastClipBand = -1;
    resetFilters();

    // latence annoncee des la preparation
    const bool noLat = p.noLatency->load() > 0.5f;
    const int osIdx = noLat ? 0 : juce::jlimit (0, 4, (int) p.os->load());
    const int look = (p.limOn->load() > 0.5f && ! noLat ? gdsp::Limiter::latencyFor (sampleRate, p.limLook->load()) : 0)
                   + (p.dsOn->load() > 0.5f && ! noLat ? (int) std::lround (p.dsLook->load() * 0.001 * sampleRate) : 0);   // 2.8 : lookahead du de-esser
    currentNoLat = noLat;   // 2.3b : la latence de la stereo spectrale suit le mode des l ouverture
    currentGuard = p.limOn->load() > 0.5f && ! noLat ? gdsp::Limiter::guardLatency (sampleRate) : 0;   // 2.8.1
    updateLatency (osIdx, look, ! noLat && p.charWow->load() > 0.f,
                   ! noLat && (p.stabilize->load() > 0.f || p.specRes->load() > 0.f), currentGuard);
    setLatencySamples (pendingLatency.load());   // prepareToPlay : l'hote attend la latence ici
}

void RavennProcessor::updateLatency (int osIdx, int lookSamples, bool wowOn, bool specOn, int guardSamples)
{
    if (osIdx != currentOs)
    {
        currentOs = osIdx;
        oversamplers[(size_t) osIdx]->reset();
        resetFilters();
    }
    currentLook = lookSamples;
    currentWow = wowOn;
    if (specOn != currentSpec) spectral.reset();
    currentSpec = specOn;

    const int lat = (int) std::lround (oversamplers[(size_t) osIdx]->getLatencyInSamples())
                  + lookSamples + (wowOn ? gdsp::Wow::baseSamples (baseRate) : 0)
                  + (specOn ? gdsp::SpectralEngine::latencyFor (baseRate) : 0)
                  + (currentNoLat ? 0 : gdsp::StereoSpace::latency());   // 2.3b : stereo spectrale
    dryDelay.reset();
    dryDelay.setDelay ((float) lat);   // le sec est melange AVANT la garde de plafond : sans son retard
    ceilGuard.reset();
    const int total = lat + guardSamples;   // 2.8.1 : la garde de plafond retarde tout (sec compris)
    // la latence est annoncee a l'hote depuis le thread de l'interface (linkTick) ou prepareToPlay :
    // jamais depuis le thread audio (certains hotes, dont FL Studio, n'aiment pas ca)
    pendingLatency.store (total);
}

void RavennProcessor::resetFilters()
{
    for (auto& f : eq) f.reset();
    sideHP.reset();
    for (auto& f : bodyPeak) f.reset();
    voicePeak.reset();
    punchFx.reset();
    ottFx.reset();
    maskF.reset();
    depthLP.reset(); depthHarmLP.reset(); depthPeak.reset(); depthDC.reset();
    for (auto& f : analogBump) f.reset();
    for (auto& f : analogShelf) f.reset();
    for (auto& f : clipF) f.reset();
    for (auto& f : dc1) f.reset();
    for (auto& f : dc2) f.reset();
    limiter.reset();
    ceilGuard.reset();
    msat.reset();
    character.reset();
    wow.reset();
    freshAir.reset();
    depth3d.reset();
    space.reset();
    voiceDuck.reset();
    matchEq.reset();
    fattener.reset();
    imager.reset();
    stabilizer.reset();
    mbComp.reset();
    pmbEngine.reset();
    spread.reset(); stereoSpace.reset();
    widthKeeper.reset();
    glue.reset();
    deEsser.reset();
    maskOpen.reset();
    kickFx.reset();
    for (auto& f : lowCutF) f.reset();
    for (auto& f : highCutF) f.reset();
    bassDepth.reset(); wingsDec.reset(); bandDec.reset(); widthPro.reset();
    character2.reset(); character3.reset(); dsLearner.reset();
    dynEq.reset();
    voiceFocus.reset();
}

//==============================================================================
double RavennProcessor::clipFn (double x, int shape) const noexcept
{
    switch (shape)
    {
        case 1:
        {
            // genou reglable (seuil du soft clip, a la maniere d'un soft clipper de DAW)
            const double a = std::abs (x);
            if (a <= softK) return x;
            const double s = softK + (1.0 - softK) * std::tanh ((a - softK) / (1.0 - softK));
            return x < 0 ? -s : s;
        }
        case 2:  return gdsp::shape::analog (x);
        default: return gdsp::shape::hard (x);
    }
}

double RavennProcessor::applyDepth (double m, double amount) noexcept
{
    return bassDepth.process (m, amount);
}

//==============================================================================
void RavennProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    // 2.4b : charge CPU = temps de calcul du bloc / duree du bloc (lissee), lue par l interface
    struct CpuScope
    {
        std::atomic<float>& load; juce::int64 t0; int n; double fs;
        ~CpuScope()
        {
            if (n <= 0 || fs <= 0.0) return;
            const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
            const float l = (float) (used / ((double) n / fs));
            load.store (load.load() + 0.05f * (l - load.load()));
        }
    } cpuScope { cpuLoad, juce::Time::getHighResolutionTicks(), buffer.getNumSamples(), getSampleRate() };

    const int mainIn = getMainBusNumInputChannels(), mainOut = getMainBusNumOutputChannels();
    for (int c = mainIn; c < mainOut; ++c)
        buffer.clear (c, 0, buffer.getNumSamples());

    const int nch = juce::jmin (2, mainIn, buffer.getNumChannels());
    if (nch <= 0 || buffer.getNumSamples() == 0) return;

    // Sidechain voix (2e bus d'entree, s'il est actif)
    int nsc = 0, scFirst = 0;
    if (getBusCount (true) > 1)
        if (auto* bus = getBus (true, 1); bus != nullptr && bus->isEnabled())
        {
            scFirst = bus->getChannelIndexInProcessBlockBuffer (0);
            nsc = juce::jmin (bus->getNumberOfChannels(), buffer.getNumChannels() - scFirst, 2);
            nsc = juce::jmax (0, nsc);
        }
    scConnected.store (nsc > 0);

    if (resetMetersFlag.exchange (false))
    {
        loudness.reset();
        tpMax = 0.f;
        truePeakDb.store (-100.f);
    }

    const int total = buffer.getNumSamples();
    for (int pos = 0; pos < total;)
    {
        const int n = juce::jmin (maxBlock, total - pos);
        float* ch[2] = { buffer.getWritePointer (0, pos), nch > 1 ? buffer.getWritePointer (1, pos) : nullptr };
        const float* sc[2] = { nsc > 0 ? buffer.getReadPointer (scFirst, pos) : nullptr,
                               nsc > 1 ? buffer.getReadPointer (scFirst + 1, pos) : nullptr };
        processChunk (ch, sc, nsc, nch, n);
        pos += n;
    }
}

void RavennProcessor::processChunk (float* const* ch, const float* const* sc, int nsc, int nch, int n)
{
    RV_PROF (1, "param");
    // ---------- Parametres
    const float inDb = p.in->load(), clipDb = p.clip->load(), outDb = p.out->load();
    const bool link = p.link->load() > 0.5f;
    const bool noLatency = p.noLatency->load() > 0.5f;
    const int osIdx = noLatency ? 0 : juce::jlimit (0, 4, (int) p.os->load());
    const bool limOn = p.limOn->load() > 0.5f;
    const double lookMs = noLatency ? 0.0 : (double) p.limLook->load();
    const int dsLookS = p.dsOn->load() > 0.5f && ! noLatency ? (int) std::lround (p.dsLook->load() * 0.001 * baseRate) : 0;
    const int lookS = (limOn ? gdsp::Limiter::latencyFor (baseRate, lookMs) : 0) + dsLookS;
    const double wowAmt = p.charWow->load() * 0.01;
    const bool wowOn = ! noLatency && wowAmt > 0.0;
    const bool specOn = ! noLatency && (p.stabilize->load() > 0.f || p.specRes->load() > 0.f);
    const int guardS = limOn && ! noLatency ? gdsp::Limiter::guardLatency (baseRate) : 0;   // 2.8.1
    if (osIdx != currentOs || lookS != currentLook || wowOn != currentWow || specOn != currentSpec || noLatency != currentNoLat
        || guardS != currentGuard)
    {
        currentNoLat = noLatency;
        currentGuard = guardS;
        updateLatency (osIdx, lookS, wowOn, specOn, guardS);
    }
    softK = 1.0 - 0.9 * p.clipKnee->load() * 0.01;
    const double osRate = baseRate * (double) (1 << currentOs);

    const int maskBand  = juce::jlimit (0, 3, (int) p.maskBand->load());
    const int clipShape = juce::jlimit (0, 2, (int) p.clipShape->load());
    const int clipBand  = juce::jlimit (0, 3, (int) p.clipBand->load());
    const bool clipMS = p.clipMS->load() > 0.5f;
    const int eqPos     = juce::jlimit (0, 1, (int) p.eqPos->load());
    // INTENSITY : 0..100, 50 = neutre ; multiplie couleur + dynamique (x0 a x2, plafonne a 100 %)
    // 2.3b : INTENSITY = couche bonus pure (0 = aucun effet, tes reglages restent tels quels).
    // Lissee (~80 ms) : plus de petits clics quand on la monte vite.
    {
        const double target = juce::jlimit (0.0, 1.0, p.intensity->load() / 100.0);
        const double a = 1.0 - std::exp (-(double) n / (0.08 * baseRate));
        intenSm += a * (target - intenSm);
    }
    auto inten = [] (double v) { return juce::jlimit (0.0, 1.0, v); };
    // 2.3 : au-dessus de 50, une couche "4D" propre a INTENSITY (meme si les reglages sont a 0) :
    // impact (kick), grave riche (bass depth), profondeur (3D), mordant (talon)
    const double i4 = p.intensityLink->load() > 0.5f ? 0.0 : intenSm;   // en mode link, INTENSITY bouge les reglages : pas de couche en double
    intenEff = i4;
    const double mouth = juce::jmin (1.0, inten (p.mouth->load() * 0.01) + 0.28 * i4), mask = inten (p.mask->load() * 0.01);
    // 1.9 : ANALOG est devenu un modele de CHARACTER (l'ancien potard reste compatible)
    const bool charIsAnalog = (int) p.charType->load() == 7;
    const double depth = juce::jmin (1.0, inten (p.depth->load() * 0.01) + 0.45 * i4);
    const int ct2 = juce::jlimit (0, 8, (int) p.charType2->load()), ct3 = juce::jlimit (0, 8, (int) p.charType3->load());
    const double analog = std::max ({ (double) p.analog->load(), charIsAnalog ? (double) p.charAmt->load() : 0.0,
                                      ct2 == 8 ? (double) p.charAmt2->load() : 0.0, ct3 == 8 ? (double) p.charAmt3->load() : 0.0 }) * 0.01;
    // WIDTH : soit global, soit 3 bandes (un seul systeme a la fois)
    const bool widthBands = p.widthMode->load() > 0.5f;
    const double width = widthBands ? 1.0 : p.width->load() * 0.01, mix = p.mix->load() * 0.01;
    const bool monoBass = p.monoBass->load() > 0.5f, delta = false;   // 2.6 : DELTA retire
    const bool autoGain = p.autoGain->load() > 0.5f;
    const bool bypass = p.bypass->load() > 0.5f;
    const double body = p.body->load() > 0.5f ? 1.0 : 0.0;
    // PUNCH : ALL = attaques de tout, KICK = seulement le kick (Kick Presence)
    const bool punchKick = p.punchMode->load() > 0.5f;
    const double punch = punchKick ? 0.0 : inten (p.punch->load() * 0.01), ott = inten (p.ott->load() * 0.01);
    const double ottBand[3] = { p.ottLow->load() * 0.01, p.ottMid->load() * 0.01, p.ottHigh->load() * 0.01 };
    const double d3 = juce::jmin (1.0, p.depth3d->load() * 0.01 + 0.45 * i4), spaceAmt = p.space->load() * 0.01;
    // AIR : le shelf de l'EQ et l'excitation HIGH AIR ne font plus qu'un
    const double airM = p.airMid->load() * 0.01, airH = juce::jmax ((double) p.airHigh->load(), p.air->load() / 6.0 * 60.0) * 0.01;
    const int charType = juce::jlimit (0, 6, (int) p.charType->load());
    const double charAmt = charIsAnalog ? 0.0 : p.charAmt->load() * 0.01, charNoise = p.charNoise->load() * 0.01;
    const double scDepth = p.scDepth->load() * 0.01, refMatch = p.refMatch->load() * 0.01;
    const double satMix = p.satMix->load() * 0.01;
    const double fatAmt = inten (p.fatten->load() * 0.01), stabAmt = p.stabilize->load() * 0.01;
    // VOICE : la presence positive pilote aussi le demasquage (ancien VOICE FOCUS)
    const double focusAmt = juce::jlimit (0.0, 1.0, p.voiceFocus->load() * 0.01 + juce::jmax (0.f, p.voice->load()) / 6.0 * 0.7);
    const double imgW[3] = { p.imgLow->load() * 0.01, p.imgMid->load() * 0.01, p.imgHigh->load() * 0.01 };
    const bool imgOn = widthBands && std::abs (imgW[0] - 1.0) + std::abs (imgW[1] - 1.0) + std::abs (imgW[2] - 1.0) > 1e-4;
    double satDrive[3]; int satStyle[3];
    bool satOn = false;
    for (int b = 0; b < 3; ++b)
    {
        satDrive[b] = p.satDrive[b]->load();
        satStyle[b] = juce::jlimit (0, 6, (int) p.satStyle[b]->load());
        satOn = satOn || satDrive[b] > 0.05;
    }

    // LINK : les potards bougent eux-memes (voir linkTick), le DSP utilise donc le clipper tel quel
    juce::ignoreUnused (link);
    const float clipEffDb = juce::jlimit (-30.f, 30.f, clipDb);
    effectiveClipDb.store (clipEffDb);

    RV_PROF (2, "coef");
    // ---------- Coefficients
    if (eqPos != lastEqPos) { for (auto& f : eq) f.reset(); lastEqPos = eqPos; }
    if (clipBand != lastClipBand) { for (auto& f : clipF) f.reset(); lastClipBand = clipBand; }

    for (auto& f : eq) f.set (baseRate, p.tilt->load(), p.lowShelf->load(), p.air->load() * 0.5f);
    sideHP.setHighpass (baseRate, p.monoFreq->load());
    {
        const float vg = p.voice->load(), vf = p.voiceFreq->load();
        const float vq = p.voiceQ->load();
        if (vg != lastVoice || vf != lastVoiceF || vq != lastVoiceQ) { voicePeak.peak (baseRate, vf, vq, vg > 0.f ? vg * 0.5f : vg); lastVoice = vg; lastVoiceF = vf; lastVoiceQ = vq; }
        voiceFocus.q = vq;
    }
    {
        float g[nOct];
        for (int b = 0; b < nOct; ++b) g[b] = matchGains[(size_t) b].load();
        matchEq.set (baseRate, g, refMatch);
    }

    // Bandes du Mask mesurees sur MONSTER (FULL laisse le sub tranquille)
    static constexpr double maskLo[4] = { 70.0, 600.0, 1500.0, 130.0 };
    static constexpr double maskHi[4] = { 1100.0, 2600.0, 0.0, 0.0 };
    const double cxl = p.clipXLo->load(), cxh = juce::jmax ((double) p.clipXHi->load(), cxl * 1.5);
    const double clipLo[4] = { 0.0, 0.0, cxl, cxh };
    const double clipHi[4] = { 0.0, cxl, cxh, 0.0 };

    maskF.set (osRate, maskLo[maskBand], maskHi[maskBand]);
    maskOpen.set (osRate, maskLo[maskBand], maskHi[maskBand]);
    for (auto& f : bodyPeak) f.peak (osRate, 60.0, 0.6, 3.6);
    if (p.ottTime->load() != lastOttTime)
    {
        lastOttTime = p.ottTime->load();
        ottFx.setTime (baseRate, lastOttTime * 0.01);
    }
    ottFx.setXover (baseRate, p.ottXLo->load(), p.ottXHi->load());
    space.setSize (p.spaceSize->load() * 0.01);
    space.setLowCut (p.spaceLow->load());
    depth3d.setRange (p.depth3dFreq->load(), juce::jmax (p.depth3dHi->load(), p.depth3dFreq->load() * 1.5f), p.depth3dQ->load());
    deEsser.setFreq (p.dsAuto->load() > 0.5f ? deEsser.autoFreq : (double) p.dsFreq->load());
    deEsser.setHi (juce::jmax (p.dsFreqHi->load(), p.dsFreq->load() * 1.3f));
    {
        const float lc = p.lowCut->load(), hc = p.highCut->load();
        if (lc != lastLowCut)  { for (auto& f : lowCutF)  f.setHighpass (baseRate, lc); lastLowCut = lc; }
        if (hc != lastHighCut) { for (auto& f : highCutF) f.setLowpass (baseRate, juce::jmin ((double) hc, baseRate * 0.45)); lastHighCut = hc; }
    }
    msat.setXover (osRate, p.satXLo->load(), p.satXHi->load(), juce::jlimit (0, 2, (int) p.satSlope->load()));
    if (osRate != freshAir.fs) freshAir.prepare (osRate);
    if (osRate != fattener.fs) fattener.prepare (osRate);
    if (osRate != bassDepth.fs) bassDepth.prepare (osRate);
    if (osRate != wingsDec.fs) wingsDec.prepare (osRate, 60.0);
    if (baseRate != widthPro.fs) { widthPro.prepare (baseRate); bandDec.prepare (baseRate, 350.0); }
    fattener.set (fatAmt, p.fatColor->load() * 0.01);
    imager.set (baseRate, p.imgX1->load(), juce::jmax (p.imgX2->load(), p.imgX1->load() * 1.5f), juce::jlimit (0, 2, (int) p.imgSlope->load()));
    character.set (osRate, charType, charAmt);
    // slots 2 et 3 : chaque machine colore la suivante, a dose reduite (stacking leger)
    const bool rack2 = ct2 >= 1 && ct2 <= 7 && p.charAmt2->load() > 0.f, rack3 = ct3 >= 1 && ct3 <= 7 && p.charAmt3->load() > 0.f;
    if (rack2) character2.set (osRate, ct2 - 1, p.charAmt2->load() * 0.01 * 0.8);
    if (rack3) character3.set (osRate, ct3 - 1, p.charAmt3->load() * 0.01 * 0.7);
    if (rack2 && ! rack2WasOn) character2.reset();
    if (rack3 && ! rack3WasOn) character3.reset();
    rack2WasOn = rack2; rack3WasOn = rack3;

    depthLP.setLowpass (osRate, 110.0);
    depthHarmLP.lowpass (osRate, 320.0, 0.707);
    depthDC.set (osRate, 35.0);
    depthPeak.peak (osRate, 55.0, 0.9, depth * 6.0);
    for (int c = 0; c < 2; ++c)
    {
        analogBump[(size_t) c].peak (osRate, 35.0, 0.7, analog * 1.2);
        analogShelf[(size_t) c].highShelf (osRate, 14000.0, 0.7, -analog * 1.5);
        clipF[(size_t) c].set (osRate, clipLo[clipBand], clipHi[clipBand], juce::jlimit (0, 2, (int) p.clipSlope->load()));
        dc1[(size_t) c].set (osRate, 8.0);
        dc2[(size_t) c].set (osRate, 8.0);
    }

    {
        gdsp::Limiter::Settings ls;
        ls.gainDb = p.limGain->load() + 3.0 * intenEff;   // 2.6 : INTENSITY pousse aussi le volume
        ls.ceilDb = p.limCeil->load();
        ls.lookMs = lookMs;
        ls.attackMs = p.limAttack->load();
        ls.releaseMs = p.limRelease->load();
        ls.linkT = p.limLinkT->load() * 0.01;
        ls.linkR = p.limLinkR->load() * 0.01;
        ls.soft = p.limSoft->load() * 0.01;
        ls.style = (int) p.limStyle->load();
        ls.truePeak = p.limTP->load() > 0.5f;
        limiter.configure (ls);

        // 2.8.1 : garde de plafond (transparente, liee, 1 ms) : OUT, MIX et Auto Gain ne depassent plus le plafond
        gdsp::Limiter::Settings gs;
        {   // le dither (ajoute apres) ne doit pas faire depasser : marge de 2 pas de quantification
            const int dt = juce::jlimit (0, 3, (int) p.dither->load());
            const double q = dt == 0 ? 0.0 : std::pow (2.0, -(dt == 1 ? 23 : (dt == 2 ? 19 : 15)));
            const double cl = std::pow (10.0, p.limCeil->load() / 20.0);
            gs.ceilDb = 20.0 * std::log10 (std::max (1e-6, cl - 2.0 * q));
        }
        gs.lookMs = gdsp::Limiter::guardLookMs; gs.attackMs = gdsp::Limiter::guardLookMs; gs.releaseMs = 40.0;
        gs.linkT = gs.linkR = 1.0;
        gs.style = gdsp::Limiter::Transparent;
        gs.truePeak = ls.truePeak;
        ceilGuard.configure (gs);
    }

    RV_PROF (3, "automaster");
    // ---------- Auto master : analyse de l'entree brute
    const int am = amState.load (std::memory_order_acquire);
    if (am == amListening || am == amRefining)
        analyzeInput (ch, nch, n);

    RV_PROF (4, "dry");
    // ---------- Signal sec retarde (Mix / Delta / Auto Gain / Bypass)
    for (int c = 0; c < nch; ++c)
    {
        auto* d = dryBuffer.getWritePointer (c);
        float pk = 0.f;
        for (int i = 0; i < n; ++i)
        {
            pk = std::max (pk, std::abs (ch[c][i]));
            dryDelay.pushSample (c, ch[c][i]);
            d[i] = dryDelay.popSample (c);
        }
        updateMax (inPeakAcc, pk);
        if (aiState.load (std::memory_order_relaxed) == 1) aiWinPeak = std::max (aiWinPeak, (double) pk);
    }
    // AUTO IN : crete par fenetre de 0,4 s sur 3 s de musique ; IN vise des cretes a -3 dBFS
    if (aiState.load (std::memory_order_relaxed) == 1)
    {
        aiWinCount += n;
        if (aiWinCount >= (int) (0.4 * baseRate))
        {
            const double db = 20.0 * std::log10 (aiWinPeak + 1e-9);
            if (db > -50.0) { aiPeakSum += db; ++aiWins; }
            aiWinPeak = 0; aiWinCount = 0;
            if (aiWins >= 8)
            {
                aiResultDb.store ((float) (-3.0 - aiPeakSum / aiWins));
                aiState.store (2);
            }
        }
    }

    RV_PROF (5, "in");
    // ---------- 1. IN
    rIn.set (dbToGain (inDb), n);
    for (int i = 0; i < n; ++i)
    {
        const float g = (float) rIn.next();
        for (int c = 0; c < nch; ++c) ch[c][i] *= g;
    }
    rIn.finish();
    // SAFE GAIN : niveau juste apres IN (reference)
    {
        double e = 0;
        // on mesure le centre (L+R) : la largeur ne doit pas etre "compensee"
        for (int i = 0; i < n; ++i) { const double m = nch > 1 ? 0.5 * ((double) ch[0][i] + ch[1][i]) : (double) ch[0][i]; e += m * m; }
        sgBlockIn = e / (double) juce::jmax (1, n);
    }

    RV_PROF (6, "eq");
    // ---------- 2. EQ Pre + EQ de reference
    for (int c = 0; c < nch; ++c)
        for (int i = 0; i < n; ++i)
        {
            double v = ch[c][i];
            if (lastLowCut > 10.5f)    v = lowCutF[(size_t) c].process (v);
            if (lastHighCut < 21900.f) v = highCutF[(size_t) c].process (v);
            if (eqPos == 0) v = eq[(size_t) c].process (v);
            if (refMatch > 0.0) v = matchEq.process (c, v);
            ch[c][i] = (float) v;
        }

    RV_PROF (7, "stabil");
    // ---------- 2b. STABILIZER : equilibre par octave ramene vers la cible
    // (moteur spectral STFT : BALANCE = "stabilize", RESONANCE = "specRes")
    if (currentSpec)
    {
        const int tsel = juce::jlimit (0, 9, (int) p.specTarget->load());
        float oct[nOct];
        const bool useRef = tsel == 2 && refValid.load();
        const int curve = (tsel == 1 || tsel == 2) ? 0 : tsel;
        for (int b = 0; b < nOct; ++b) oct[b] = useRef ? refOct[(size_t) b].load() : targetCurves[curve][b];
        // densite par Hz (dB) en fonction de log2(f) : energie d'octave - 10 log10(f)
        auto target = [&] (double lf) -> double
        {
            if (tsel == 1) return -3.0103 * lf;                     // rose : -3 dB/oct en densite
            const double pos = juce::jlimit (0.0, 9.0, lf - std::log2 (31.5));
            const int i0 = (int) pos, i1 = juce::jmin (9, i0 + 1);
            const double e = oct[i0] + (oct[i1] - oct[i0]) * (pos - i0);
            return e - 3.0103 * lf;
        };
        spectral.cutOnly = p.specCut->load() > 0.5f;
        const double bal = stabAmt, res = p.specRes->load() * 0.01, spd = p.specSpeed->load() * 0.01;
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            spectral.process (x, nch, bal, res, spd, target);
            for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
        }
    }

    RV_PROF (8, "voicesc");
    // ---------- 3. Sidechain voix (la voix creuse la prod la ou elle chante)
    if (nsc > 0 && scDepth > 0.0)
    {
        for (int i = 0; i < n; ++i)
        {
            const double s = nsc > 1 ? 0.5 * (sc[0][i] + sc[1][i]) : sc[0][i];
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            voiceDuck.process (s, x, nch, scDepth);
            for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
        }
        scCutDb.store ((float) voiceDuck.maxCut());
    }
    else scCutDb.store (0.f);

    RV_PROF (9, "stereo");
    // ---------- 4. Stereo, presence voix (Mid), 3D
    rWidth.set (width, n); r3d.set (d3, n); rFocus.set (focusAmt, n);
    const bool voiceOn = std::abs (p.voice->load()) > 0.01f;
    const double vFreq = p.voiceFreq->load();
    // 2.3b : dose de stereo spectrale : WINGS (moyenne du bloc precedent), WIDTH, 3D ; lissee ~60 ms
    // 2.7 : STEREO SPACE. Deux commandes : WIDTH (parametre "wings", + ancien width > 100 %) et 3D.
    // Elargit la stereo existante (Side seul, gains reels par bande), le Mid n est jamais touche.
    const double ssWidth = juce::jlimit (0.0, 1.0, mask + 0.4 * i4 + (widthBands ? 0.0 : juce::jmax (0.0, p.width->load() * 0.01 - 1.0)));
    stereoSpace.setAmounts (ssWidth, d3);
    // 2.8 : la largeur par bandes passe dans STEREO SPACE (par bande de frequence, sans filtres de phase) ;
    // l imager temporel ne sert plus qu en mode sans latence
    const bool bandsInSpace = widthBands && ! currentNoLat;
    if (bandsInSpace) stereoSpace.setBands (imgW[0], imgW[1], imgW[2], p.imgX1->load(), juce::jmax (p.imgX2->load(), p.imgX1->load() * 1.5f));
    else stereoSpace.setBands (1.0, 1.0, 1.0, 200.0, 4000.0);
    const double wingsK = 1.2 * ssWidth;   // repli sans latence : plateau du Side
    d3Lift.lp.set (juce::jlimit (200.0, 8000.0, (double) p.depth3dFreq->load()), baseRate);   // 2.6 : la plage 3D choisie (defaut "large" = 800 Hz)   // 2.6 : WINGS = plateau du Side au-dessus de 300 Hz (+ INTENSITY)
    for (int i = 0; i < n; ++i)
    {
        const double wd = rWidth.next(), dd = r3d.next(), fo = rFocus.next();
        if (nch == 2)
        {
            double M = (ch[0][i] + ch[1][i]) * 0.5;
            double S = (ch[0][i] - ch[1][i]) * 0.5;
            if (widthBands)
            {
                if (imgOn && ! bandsInSpace) S = imager.process (S, imgW);
            }
            else if (wd < 1.0) S *= wd;   // 2.7 : l ancien WIDTH ne sert plus qu a resserrer (au-dessus : STEREO SPACE)
            const double hp = sideHP.process (S);
            if (monoBass) S = hp;
            if (voiceOn) M = voicePeak.process (M);
            if (fo > 0.0) voiceFocus.process (M, S, fo, vFreq);
            if (! currentNoLat) stereoSpace.process (M, S);
            else
            {   // repli sans latence : plateau du Side (WIDTH au-dessus de 300 Hz, 3D au-dessus de la plage 3D)
                S = wingsLift.process (S, wingsK);
                S = d3Lift.process (S, 1.6 * dd);
            }
            widthKeeper.measure (0, M, S);
            ch[0][i] = (float) (M + S);
            ch[1][i] = (float) (M - S);
        }
        else
        {
            if (voiceOn) ch[0][i] = (float) voicePeak.process (ch[0][i]);
            if (! currentNoLat) { double m0 = ch[0][i], s0 = 0.0; stereoSpace.process (m0, s0); ch[0][i] = (float) m0; }
        }
    }
    rWidth.finish(); r3d.finish(); rFocus.finish();

    RV_PROF (10, "ott");
    // ---------- 5. OTT, PUNCH, SPACE (avant la saturation : le clipper rattrape tout)
    rOtt.set (ott, n); rPunch.set (punch, n); rSpace.set (spaceAmt, n);
    const double kickAmt = juce::jmin (1.0, juce::jmax ((double) p.kick->load(), punchKick ? (double) p.punch->load() : 0.0) * 0.01 + 0.5 * i4);
    // 2.8 : OTT et PUNCH a 0 sont transparents : on ne les calcule pas (economie CPU)
    const bool ottActive = ott > 0.0 || rOtt.cur > 0.0, punchActive = punch > 0.0 || rPunch.cur > 0.0;
    if (ottActive || punchActive || kickAmt > 0.0)
    for (int i = 0; i < n; ++i)
    {
        double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
        const double oa = rOtt.next(), pa = rPunch.next();
        if (ottActive) ottFx.process (x, nch, oa, ottBand);
        if (punchActive) punchFx.process (x, nch, pa);
        if (kickAmt > 0.0) kickFx.process (x, nch, kickAmt);
        const double sp = rSpace.next();
        if (false && sp > 0.0)   // 2.4b : SPACE (reverb courte = phase) fusionne dans la 3D (stereo spectrale)
        {
            double tl = 0, tr = 0;
            space.process (x[0], nch > 1 ? x[1] : x[0], tl, tr);
            x[0] += 0.3 * sp * tl;
            if (nch > 1) x[1] += 0.3 * sp * tr;
        }
        for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
    }
    rOtt.finish(); rPunch.finish(); rSpace.finish();

    RV_PROF (11, "liquid");
    // ---------- 5'. LIQUID : bande qui fond (fondu sans clic a l'activation)
    {
        const double lt = p.liquidOn->load() > 0.5f ? p.liquid->load() * 0.01 : 0.0;
        if (lt > 0.0 || liquidCur > 1e-4)
        {
            const double k = 1.0 - std::exp (-1.0 / (0.08 * baseRate));
            for (int i = 0; i < n; ++i)
            {
                liquidCur += k * (lt - liquidCur);
                double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
                liquidFx.process (x, nch, liquidCur);
                for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
            }
        }
    }

    RV_PROF (12, "deess");
    // ---------- 5a. DE-ESSER
    const bool dsAuto = p.dsAuto->load() > 0.5f;
    // AUTO DE-ESS one-shot : un second de-esser en mode auto ecoute une copie du signal
    if (dsLearnState.load() == 1)
    {
        dsLearner.setFreq (dsLearner.autoFreq);
        dsLearner.setHi (juce::jmax (p.dsFreqHi->load(), 9000.f));
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            if (std::abs (x[0]) + std::abs (x[1]) > 1e-4) dsLearnSec += 1.0 / baseRate;
            dsLearner.process (x, nch, -30.0, 6.0, false, true);
        }
        if (dsLearnSec >= 5.0) dsLearnState.store (2);
    }
    if (p.dsOn->load() > 0.5f && (p.dsRange->load() > 0.f || dsAuto || dsLookS > 0))
    {
        const double thr = p.dsThr->load(), rng = p.dsRange->load() > 0.f ? (double) p.dsRange->load() : (dsAuto ? 6.0 : 0.0);
        deEsser.setStyle (dsLookS, p.dsMode->load() > 0.5f, p.dsBand->load() > 0.5f, p.dsLink->load() * 0.01);
        const bool listen = p.dsListen->load() > 0.5f;
        double grm = 0;
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            deEsser.process (x, nch, thr, rng, listen, dsAuto);
            grm = juce::jmin (grm, deEsser.lastGrDb);
            dsViewPk = std::max (dsViewPk, (float) deEsser.detDb);
            dsViewGrMin = std::min (dsViewGrMin, (float) deEsser.lastGrDb);
            if (++dsViewCount >= scopeSlice)
            {
                const int w = dsViewWrite.load (std::memory_order_relaxed);
                dsViewIn[(size_t) w].store (dsViewPk, std::memory_order_relaxed);
                dsViewGr[(size_t) w].store (dsViewGrMin, std::memory_order_relaxed);
                dsViewWrite.store ((w + 1) % 512, std::memory_order_release);
                dsViewPk = -100.f; dsViewGrMin = 0.f; dsViewCount = 0;
            }
            for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
        }
        updateMin (dsGrAcc, (float) grm);
        dsThrNow.store (dsAuto ? (float) deEsser.autoThr : (float) thr);
        dsFreqNow.store ((float) (dsAuto ? deEsser.autoFreq : p.dsFreq->load()));
    }

    RV_PROF (13, "automb");
    // ---------- AUTO MULTIBAND : mesure des 4 bandes (copie du signal, rien n'est modifie)
    if (mbLearnState.load() == 1)
    {
        for (int i = 0; i < n; ++i)
        {
            const double m = nch > 1 ? 0.5 * (ch[0][i] + ch[1][i]) : (double) ch[0][i];
            if (std::abs (m) > 1e-4) { mbLearner.process (m); mbLearnSec += 1.0 / baseRate; }
        }
        if (mbLearnSec >= 5.0) mbLearnState.store (2);
    }

    widthKeeper.measureBlock (1, ch, nch, n);   // 2.6 : fin du segment A (avant le multibande)
    // ---------- 5b. MULTIBANDE 4 bandes + EQ DYNAMIQUE
    RV_PROF (14, "promb");
    // ---------- 5b. MULTIBANDE A BANDES LIBRES (2.3, facon Pro-MB)
    if (p.mbOn->load() > 0.5f)
    {
        for (int b = 0; b < pmb::maxBands; ++b)
        {
            auto& s = pmbEngine.set[(size_t) b];
            const size_t i = (size_t) b;
            s.on = pp.on[i]->load() > 0.5f; s.solo = pp.solo[i]->load() > 0.5f; s.byp = pp.byp[i]->load() > 0.5f;
            s.mode = juce::jlimit (0, 3, (int) pp.mode[i]->load()); s.stereo = juce::jlimit (0, 4, (int) pp.stereo[i]->load());
            s.freq = pp.freq[i]->load(); s.width = pp.width[i]->load(); s.thr = pp.thr[i]->load(); s.ratio = pp.ratio[i]->load();
            s.range = pp.range[i]->load(); s.att = pp.att[i]->load(); s.rel = pp.rel[i]->load(); s.knee = pp.knee[i]->load(); s.gain = pp.gain[i]->load();
        }
        pmbEngine.update();
        const double mbMixAmt = p.mbMix->load() * 0.01;
        const bool mbAuto = p.mbAuto->load() > 0.5f;
        const double sA = 1.0 - std::exp (-1.0 / (0.8 * baseRate)), gA = 1.0 - std::exp (-1.0 / (0.3 * baseRate));
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            const double dry[2] = { x[0], x[1] };
            // AUTO GAIN : niveau pondere comme l'oreille, avant / apres
            const double mIn = 0.5 * (x[0] + (nch > 1 ? x[1] : x[0]));
            const double wIn = mbWIn[1].process (mbWIn[0].process (mIn));
            pmbEngine.process (x, nch);
            for (int c = 0; c < nch; ++c) x[c] = dry[c] + mbMixAmt * (x[c] - dry[c]);
            const double mOut = 0.5 * (x[0] + (nch > 1 ? x[1] : x[0]));
            const double wOut = mbWOut[1].process (mbWOut[0].process (mOut));
            mbInMs += sA * (wIn * wIn - mbInMs); mbOutMs += sA * (wOut * wOut - mbOutMs);
            const double tg = (mbAuto && mbInMs > 1e-9 && mbOutMs > 1e-9)
                                ? juce::jlimit (0.75, 1.33, std::pow (mbInMs / mbOutMs, 0.25)) : 1.0;   // 2.6 : plus discret (ne "compense" plus les autres bandes)
            mbAg += gA * (tg - mbAg);
            for (int c = 0; c < nch; ++c) ch[c][i] = (float) (x[c] * mbAg);
        }
        mbAutoDb.store ((float) (20.0 * std::log10 (mbAg)));
        for (int b = 0; b < pmb::maxBands; ++b)
        {
            const float g = (float) pmbEngine.bands[(size_t) b].grMin, cur = pmbGrAcc[(size_t) b].load();
            if (std::abs (g) > std::abs (cur)) pmbGrAcc[(size_t) b].store (g);   // extreme signe (baisse ou montee)
            pmbLevel[(size_t) b].store ((float) pmbEngine.bands[(size_t) b].env);
        }
    }
    if (false)   // 2.3 : EQ dynamique remplace par les bandes libres (converties au chargement)
    {
        double fq[2], q[2], th[2], rg[2];
        bool any = false;
        for (int k = 0; k < 2; ++k)
        {
            fq[k] = p.dynFreq[k]->load(); q[k] = p.dynQ[k]->load(); th[k] = p.dynThr[k]->load(); rg[k] = p.dynRange[k]->load();
            any = any || rg[k] != 0.0 || std::abs (dynEq.b[(size_t) k].g) > 0.01;
        }
        if (any)
            for (int i = 0; i < n; ++i)
            {
                double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
                dynEq.process (x, nch, fq, q, th, rg);
                for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
            }
        for (int k = 0; k < 2; ++k) dynGain[(size_t) k].store ((float) dynEq.b[(size_t) k].g);
    }

    widthKeeper.measureBlock (2, ch, nch, n);   // 2.6 : debut du segment B (apres le multibande)
    RV_PROF (15, "glue");
    // ---------- 5c. GLUE (compresseur de bus)
    // 2.3b : le GLUE de l accueil (quantite 0..100 %) et la couche INTENSITY l activent aussi
    const bool glueOnP = p.glueOn->load() > 0.5f;
    const double glueAmt = p.glueAmt->load() * 0.01;
    {
        float pk = 0.f;
        for (int c = 0; c < nch; ++c) for (int i = 0; i < n; ++i) pk = std::max (pk, std::abs (ch[c][i]));
        if (pk > glueLvlAcc.load (std::memory_order_relaxed)) glueLvlAcc.store (pk, std::memory_order_relaxed);
    }
    if (glueOnP || glueAmt > 0.001 || intenEff > 0.02)
    {
        static constexpr double ratios[4] = { 1.5, 2.0, 4.0, 10.0 };
        const int rel = juce::jlimit (0, 4, (int) p.glueRel->load());
        glue.configure (juce::jlimit (0, 3, (int) p.glueHpf->load()), juce::jlimit (0, 5, (int) p.glueAtt->load()), rel);
        // 2.4b : glue simplifiee : seuil = quantite (jusqu a -20 dB) ; ratio, attaque et mix restent reglables ;
        // volume entierement compense (auto gain), makeup et filtre automatiques
        const double thr = (glueOnP ? (double) p.glueThr->load() : 0.0) - 26.0 * glueAmt - 12.0 * intenEff;   // 2.6 : glue plus presente
        const double ratio = ratios[juce::jlimit (0, 3, (int) p.glueRatio->load())];
        const double mk = glueOnP ? (double) p.glueMakeup->load() : 0.0, gm = p.glueMix->load() * 0.01;
        const bool glueAutoOn = glueOnP ? p.glueAuto->load() > 0.5f : true;
        double grm = 0;
        for (int i = 0; i < n; ++i)
        {
            double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
            glue.process (x, nch, thr, ratio, mk, gm, rel == 4, glueAutoOn);
            grm = juce::jmin (grm, glue.lastGr);
            for (int c = 0; c < nch; ++c) ch[c][i] = (float) x[c];
        }
        updateMin (glueGrAcc, (float) grm);
        glueAutoDb.store ((float) glue.autoMk);
    }

    RV_PROF (16, "nonlin");
    // ---------- 6. Etages non lineaires (sur-echantillonnes, sauf No Latency)
    juce::dsp::AudioBlock<float> block (ch, (size_t) nch, (size_t) n);
    auto& os = *oversamplers[(size_t) currentOs];
    auto up = os.processSamplesUp (block);
    const int on = (int) up.getNumSamples();
    float* u[2] = { up.getChannelPointer (0), nch > 1 ? up.getChannelPointer (1) : nullptr };

    rMouth.set (mouth, on); rMask.set (mask, on); rDepth.set (depth, on); rBody.set (body, on);
    rAnalog.set (analog, on); rClip.set (dbToGain (clipEffDb), on);
    rAirM.set (airM, on); rAirH.set (airH, on); rChar.set (charAmt, on); rSatMix.set (satMix, on);
    for (int b = 0; b < 3; ++b) rSat[(size_t) b].set (dbToGain (satDrive[b]), on);
    rFat.set (fatAmt, on);
    const bool fatOn = fatAmt > 0.0 || rFat.cur > 0.0;
    if (fatOn && ! fatWasOn) fattener.reset();
    fatWasOn = fatOn;

    const bool charOn = charAmt > 0.0 || rChar.cur > 0.0;
    const bool airOn  = airM > 0.0 || airH > 0.0 || rAirM.cur > 0.0 || rAirH.cur > 0.0;
    if (satOn && ! satWasOn) msat.reset();
    if (charOn && ! charWasOn) character.reset();
    if (airOn && ! airWasOn) freshAir.reset();
    satWasOn = satOn; charWasOn = charOn; airWasOn = airOn;

    double grPre = 0, grPost = 0;
    const double msAmt = juce::jlimit (0.0, 1.0, p.clipMSAmt->load() > 0.f ? p.clipMSAmt->load() * 0.01 : (clipMS ? 1.0 : 0.0));
    const double postG = std::pow (10.0, p.postClip->load() / 20.0);
    // SAFE GAIN : les etages de couleur ne doivent pas pousser le clipper (attenuation seulement)
    const bool safeOn = p.safeGain->load() > 0.5f;
    const double sgTarget = (safeOn && sgOut > 1e-10 && sgIn > 1e-10) ? juce::jlimit (0.25, 1.0, std::sqrt (sgIn / sgOut)) : 1.0;
    const double sgStep = (sgTarget - sgGain) / (double) juce::jmax (1, on);
    double sgAcc = 0;
    // waveform du clipper : tranches de ~2,7 ms au taux sur-echantillonne
    const int wavSlice = juce::jmax (1, (int) (0.0027 * osRate));
    auto wav = [this] (double pre, double post) noexcept
    {
        clipWavPreMax = std::max (clipWavPreMax, (float) pre);  clipWavPreMin = std::min (clipWavPreMin, (float) pre);
        clipWavPostMax = std::max (clipWavPostMax, (float) post); clipWavPostMin = std::min (clipWavPostMin, (float) post);
    };

    // 2.8 : etages a zero = transparents, on ne les calcule pas (economie CPU)
    const bool bodyOn = body > 0.0 || rBody.cur > 0.0;
    const bool analogOn = analog > 0.0 || rAnalog.cur > 0.0;
    for (int i = 0; i < on; ++i)
    {
        if (++clipWavCount >= wavSlice)
        {
            const int w = clipWavWrite.load (std::memory_order_relaxed);
            clipWavPreHi[(size_t) w].store (clipWavPreMax, std::memory_order_relaxed);
            clipWavPreLo[(size_t) w].store (clipWavPreMin, std::memory_order_relaxed);
            clipWavPostHi[(size_t) w].store (clipWavPostMax, std::memory_order_relaxed);
            clipWavPostLo[(size_t) w].store (clipWavPostMin, std::memory_order_relaxed);
            clipWavWrite.store ((w + 1) % clipWavSize, std::memory_order_release);
            clipWavPreMax = clipWavPreMin = clipWavPostMax = clipWavPostMin = 0.f;
            clipWavCount = 0;
        }
        const double mo = rMouth.next(), ma = rMask.next(), de = rDepth.next();
        const double an = rAnalog.next(), cg = rClip.next(), bo = rBody.next();
        const double am1 = rAirM.next(), ah = rAirH.next(), chA = rChar.next(), sm = rSatMix.next();
        const double sd[3] = { rSat[0].next(), rSat[1].next(), rSat[2].next() };

        double x[2] = { u[0][i], nch > 1 ? (double) u[1][i] : 0.0 };

        // THE MOUTH (cale sur MONSTER), puis BODY (couleur de base de MONSTER)
        for (int c = 0; c < nch; ++c)
        {
            const double v = gdsp::shape::mouth (x[c], mo, mouthC2, mouthK, mouthLim);
            x[c] = bodyOn ? v + bo * (bodyPeak[(size_t) c].process (v) - v) : v;
        }

        if (nch == 2)
        {
            double M = (x[0] + x[1]) * 0.5, S = (x[0] - x[1]) * 0.5 * (1.0 + 0.122 * bo);
            // THE MASK (cale sur MONSTER) : Side seul, saturation impaire + gain
            juce::ignoreUnused (ma);   // 2.8 : ancien filtre WINGS retire (simple passe-tout identique sur M et S)
            M = applyDepth (M, de);
            x[0] = M + S;
            x[1] = M - S;
        }
        else
        {
            x[0] = applyDepth (x[0], de);
        }

        // FATTEN : compression ecrasante + saturation
        {
            const double fa = rFat.next();
            if (fatOn && fa > 0.0) fattener.process (x, nch, fa);
        }

        // SATURATION MULTIBANDE
        if (satOn)
            for (int c = 0; c < nch; ++c)
                x[c] = msat.process (c, x[c], sd, satStyle, sm);

        // CARACTERE (bande, console, transfo, vinyle)
        if (charOn)
        {
            character.amt = chA;
            for (int c = 0; c < nch; ++c) x[c] = character.process (c, x[c]);
        }
        if (rack2) for (int c = 0; c < nch; ++c) x[c] = character2.process (c, x[c]);
        if (rack3) for (int c = 0; c < nch; ++c) x[c] = character3.process (c, x[c]);

        // ANALOG : transfo, aigus adoucis, saturation douce, crosstalk. Sans bruit.
        if (analogOn)
        for (int c = 0; c < nch; ++c)
        {
            const double y = analogShelf[(size_t) c].process (analogBump[(size_t) c].process (x[c]));
            const double s = gdsp::shape::asym (y, 1.0 + 0.8 * an, 0.15);
            x[c] = y + 0.6 * an * (s - y);
        }
        if (nch == 2 && an > 0.0)
        {
            const double xt = 0.012 * an;
            const double l = x[0] + xt * x[1], r = x[1] + xt * x[0];
            x[0] = l / (1.0 + xt);
            x[1] = r / (1.0 + xt);
        }

        // FRESH AIR
        if (airOn) freshAir.process (x, nch, am1, ah);

        // SAFE GAIN : mesure (avant correction) puis correction
        sgGain += sgStep;
        { const double m = nch > 1 ? 0.5 * (x[0] + x[1]) : x[0]; sgAcc += m * m; }
        for (int c = 0; c < nch; ++c) x[c] *= sgGain;

        // CLIPPER facon ASH : MID-SIDE en % (0 = stereo L/R, 100 = centre et cotes clippes
        // separement), KNEE, puis POST-CLIP
        if (msAmt > 0.0 && nch == 2 && clipBand == 0)
        {
            const double l = dc1[0].process (x[0]) * cg, r = dc1[1].process (x[1]) * cg;
            double M = 0.5 * (l + r), S = 0.5 * (l - r);
            grPre = std::max (grPre, std::max (std::abs (l), std::abs (r)));
            if (std::abs (l) > softK || std::abs (r) > softK) ++clipHits;
            clipTotal += 2;
            M = clipFn (M, clipShape);
            S = clipFn (S, clipShape);
            const double ms[2] = { M + S, M - S }, lr[2] = { clipFn (l, clipShape), clipFn (r, clipShape) };
            double o[2] = { lr[0] + msAmt * (ms[0] - lr[0]), lr[1] + msAmt * (ms[1] - lr[1]) };
            wav (l, o[0]); wav (r, o[1]);
            for (int c = 0; c < 2; ++c)
            {
                if (clipShape == 2) o[c] = dc2[(size_t) c].process (o[c]);
                grPost = std::max (grPost, std::abs (o[c]));
                u[c][i] = (float) (o[c] * postG);
            }
            continue;
        }
        for (int c = 0; c < nch; ++c)
        {
            double v = dc1[(size_t) c].process (x[c]);
            if (clipBand == 0)
            {
                v *= cg;
                if (std::abs (v) > softK) ++clipHits;
                ++clipTotal;
                grPre = std::max (grPre, std::abs (v));
                const double pre = v;
                v = clipFn (v, clipShape);
                grPost = std::max (grPost, std::abs (v));
                wav (pre, v);
            }
            else
            {
                const double b = clipF[(size_t) c].process (v);
                const double bd = b * cg;
                const double cb = clipFn (bd, clipShape);
                grPre = std::max (grPre, std::abs (bd));
                grPost = std::max (grPost, std::abs (cb));
                wav (bd, cb);
                v += cb / cg - b;
            }
            if (clipShape == 2) v = dc2[(size_t) c].process (v);
            u[c][i] = (float) (v * postG);
        }
    }
    rMouth.finish(); rMask.finish(); rDepth.finish(); rAnalog.finish(); rClip.finish(); rBody.finish();
    maskLiftDb.store (mask > 0.0 ? (float) maskOpen.lastLiftDb : 0.f);
    {
        // moyennes lissees (~300 ms) de l'energie avant / apres les etages de couleur
        const double outE = sgAcc / (double) juce::jmax (1, on);
        const double al = 1.0 - std::exp (-(double) n / (0.3 * baseRate));
        sgIn += al * (sgBlockIn - sgIn);
        sgOut += al * (outE - sgOut);
        sgGain = sgTarget;
        safeGainDb.store ((float) (20.0 * std::log10 (sgGain)));
    }
    maskGuard.store (mask > 0.0 && maskOpen.lastGuard > 0.5);
    rAirM.finish(); rAirH.finish(); rChar.finish(); rSatMix.finish(); rFat.finish();
    for (auto& r : rSat) r.finish();

    os.processSamplesDown (block);

    // activite du clipper (part des echantillons qui touchent le genou), lissee
    if (clipTotal > 0)
    {
        const float r = (float) clipHits / (float) clipTotal;
        clipActivity.store (clipActivity.load() + 0.15f * (r - clipActivity.load()));
        clipHits = clipTotal = 0;
    }
    float chunkGr = 0.f;
    if (grPre > 1e-9)
    {
        chunkGr = (float) juce::jmin (0.0, 20.0 * std::log10 (std::max (grPost, 1e-9) / grPre));
        updateMin (grAcc, chunkGr);
    }

    RV_PROF (17, "eqlim");
    // ---------- 7. EQ Post, pleurage, craquements, LIMITEUR
    const double ceilLin = dbToGain (p.limCeil->load());
    const bool vinyl = charType == gdsp::Character::Vinyl;
    double limGrMin = 1.0;
    for (int i = 0; i < n; ++i)
    {
        double x[2] = { ch[0][i], nch > 1 ? (double) ch[1][i] : 0.0 };
        if (nch == 2)
        {   // 2.6 : la largeur voulue a l etage stereo est conservee jusqu au limiteur
            double M = 0.5 * (x[0] + x[1]), S = 0.5 * (x[0] - x[1]);
            widthKeeper.apply (M, S, 1.0);
            x[0] = M + S; x[1] = M - S;
        }
        if (eqPos == 1)
            for (int c = 0; c < nch; ++c) x[c] = eq[(size_t) c].process (x[c]);
        if (currentWow) wow.process (x, nch, wowAmt, vinyl);
        if (charNoise > 0.0) crackle.process (x, nch, charNoise, baseRate);

        if (limOn)
        {
            double pin = 0;
            for (int c = 0; c < nch; ++c) pin = std::max (pin, std::abs (x[c]));
            limViewPk = std::max (limViewPk, (float) (pin * limiter.gainLin));
            limiter.process (x, nch);
            limGrMin = std::min (limGrMin, limiter.lastGr);
            limViewGrMin = std::min (limViewGrMin, (float) limiter.lastGr);
            if (++limViewCount >= scopeSlice)
            {
                const int w = limViewWrite.load (std::memory_order_relaxed);
                limViewIn[(size_t) w].store (limViewPk, std::memory_order_relaxed);
                limViewGr[(size_t) w].store (20.f * std::log10 (std::max (limViewGrMin, 1e-6f)), std::memory_order_relaxed);
                limViewWrite.store ((w + 1) % scopeSize, std::memory_order_release);
                limViewPk = 0.f; limViewGrMin = 1.f; limViewCount = 0;
            }
        }
        // plafond de securite (jamais au-dessus de 0 dBFS, ni du plafond du limiteur)
        const double lim = limOn ? ceilLin : 1.0;
        for (int c = 0; c < nch; ++c) ch[c][i] = (float) std::clamp (x[c], -lim, lim);
    }
    if (limOn) updateMin (limGrAcc, (float) (20.0 * std::log10 (std::max (limGrMin, 1e-6))));
    const double unity = (limOn && p.limUnity->load() > 0.5f) ? 1.0 / dbToGain (p.limGain->load()) : 1.0;

    RV_PROF (18, "out");
    // ---------- 8. Auto Gain, Mix / Delta, Out, Bypass, Dither
    const double msA = 1.0 - std::exp (-1.0 / (1.5 * baseRate));
    const double agA = 1.0 - std::exp (-1.0 / (0.4 * baseRate));
    rMix.set (mix, n);
    rOut.set (dbToGain (outDb) * unity, n);
    rBypass.set (bypass ? 1.0 : 0.0, n);
    int sw = specWrite.load (std::memory_order_relaxed);
    const int dith = juce::jlimit (0, 3, (int) p.dither->load());
    const double lsb = dith == 0 ? 0.0 : std::pow (2.0, -(dith == 1 ? 23 : (dith == 2 ? 19 : 15)));
    const bool guardOn = currentGuard > 0;

    for (int i = 0; i < n; ++i)
    {
        double wm = 0, dm = 0;
        for (int c = 0; c < nch; ++c)
        {
            const double w = ch[c][i], d = dryBuffer.getSample (c, i);
            wm += w * w; dm += d * d;
        }
        wetMs += msA * (wm - wetMs);
        dryMs += msA * (dm - dryMs);

        double target = 1.0;
        if (autoGain)
            target = (wetMs > 1e-9 && dryMs > 1e-9) ? juce::jlimit (0.0625, 16.0, std::sqrt (dryMs / wetMs)) : agcGain;
        agcGain += agA * (target - agcGain);

        // DELTA a volume egal : on retire le sec ramene au niveau du traite,
        // il ne reste que ce que ravenn ajoute ou enleve (couleur, pas volume)
        const double mt = (wetMs > 1e-9 && dryMs > 1e-9) ? juce::jlimit (0.0625, 16.0, std::sqrt (wetMs * agcGain * agcGain / dryMs)) : dlMatch;
        dlMatch += agA * (mt - dlMatch);

        const double mx = rMix.next(), og = rOut.next(), bp = rBypass.next();
        float peak = 0.f;
        double monoIn = 0, monoOut = 0;
        double o[2] { 0.0, 0.0 };
        for (int c = 0; c < nch; ++c)
        {
            const double d = dryBuffer.getSample (c, i);
            const double w = ch[c][i] * agcGain;
            o[c] = (delta ? (w - d * dlMatch) : d + mx * (w - d)) * og;
            o[c] = o[c] + bp * (d - o[c]);     // BYPASS : fondu vers le signal d'origine
            monoIn += d;
        }
        // 2.8.1 : garde de plafond APRES OUT / MIX / Auto Gain (sans effet en bypass et en delta)
        if (guardOn) ceilGuard.process (o, nch, delta ? 0.0 : 1.0 - bp);
        for (int c = 0; c < nch; ++c)
        {
            if (lsb > 0.0 && bp < 0.5)
                o[c] += lsb * (ditherRng.nextDouble() - ditherRng.nextDouble());   // TPDF
            ch[c][i] = (float) o[c];
            peak = std::max (peak, std::abs (ch[c][i]));
            monoOut += ch[c][i];
        }
        stereoL[(size_t) sw] = ch[0][i];
        stereoR[(size_t) sw] = nch > 1 ? ch[1][i] : ch[0][i];
        specIn[(size_t) sw] = (float) (monoIn / nch);
        specOut[(size_t) sw] = (float) (monoOut / nch);
        sw = (sw + 1) & (specSize - 1);

        scopeAcc = std::max (scopeAcc, peak);
        if (++scopeCount >= scopeSlice)
        {
            const int w = scopeWrite.load (std::memory_order_relaxed);
            scopePeak[(size_t) w].store (scopeAcc, std::memory_order_relaxed);
            scopeGr[(size_t) w].store (chunkGr, std::memory_order_relaxed);
            scopeWrite.store ((w + 1) % scopeSize, std::memory_order_release);
            scopeAcc = 0.f;
            scopeCount = 0;
        }
    }
    rMix.finish(); rOut.finish(); rBypass.finish();
    specWrite.store (sw, std::memory_order_release);
    autoGainDb.store ((float) (20.0 * std::log10 (agcGain)));

    RV_PROF (19, "mesures");
    // ---------- 9. Mesures de sortie
    float blockPk = 0.f;
    for (int c = 0; c < nch; ++c)
    {
        float pk = 0.f;
        for (int i = 0; i < n; ++i) pk = std::max (pk, std::abs (ch[c][i]));
        updateMax (outPeakAcc, pk);
        updateMax (orbPeakAcc, pk);   // 2.2 : l'orbe de l'accueil a son propre compteur
        blockPk = std::max (blockPk, pk);
    }
    quietMs.store (blockPk < 1.0e-5f ? juce::jmin (1.0e6f, quietMs.load (std::memory_order_relaxed) + (float) (1000.0 * n / juce::jmax (1.0, getSampleRate()))) : 0.f,
                   std::memory_order_relaxed);

    loudness.process (ch, nch, n);

    // LUFS long terme : moyenne glissante sur 30 s (blocs de 100 ms, porte absolue -70 LUFS)
    for (int i = 0; i < n; ++i)
    {
        double k = 0;
        for (int c = 0; c < nch; ++c) { const double v = ltHp[(size_t) c].process (ltShelf[(size_t) c].process (ch[c][i])); k += v * v; }
        if (nch == 1) k *= 2.0;
        ltAcc += k;
        if (++ltCount >= ltBlock)
        {
            const double blk = ltAcc / ltCount;
            ltAcc = 0; ltCount = 0;
            ltBlocks[(size_t) ltPos] = blk;
            ltPos = (ltPos + 1) % (int) ltBlocks.size();
            double sum = 0; int cnt = 0;
            for (auto b : ltBlocks) if (b > 1.0e-7 * 1.17) { sum += b; ++cnt; }   // ~ -70 LUFS
            longTermLufs.store (cnt > 0 ? (float) toLufs (sum / cnt) : -100.f);
        }
    }

    if (am == amRefining)
        analyzeOutput (ch, nch, n);

    for (int c = 0; c < nch; ++c)
        tpBuffer.copyFrom (c, 0, ch[c], n);
    juce::dsp::AudioBlock<float> tb (tpBuffer.getArrayOfWritePointers(), (size_t) nch, (size_t) n);
    auto tup = tpOversampler->processSamplesUp (tb);
    float m = 0.f;
    for (size_t c = 0; c < tup.getNumChannels(); ++c)
    {
        const auto* d = tup.getChannelPointer (c);
        for (size_t i = 0; i < tup.getNumSamples(); ++i)
            m = std::max (m, std::abs (d[i]));
    }
    if (m > tpMax) tpMax = m;
    truePeakDb.store (tpMax > 1e-6f ? juce::Decibels::gainToDecibels (tpMax) : -100.f);
    RV_PROF_END();
}

//==============================================================================
// REFERENCE : analyse d'un morceau importe (thread separe)
RavennProcessor::RefInfo RavennProcessor::analyseFile (const juce::File& f)
{
    RefInfo r;
    r.path = f.getFullPathName();
    r.name = f.getFileNameWithoutExtension();

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
    if (reader == nullptr || reader->sampleRate <= 0) return r;

    const double sr = reader->sampleRate;
    const juce::int64 len = juce::jmin (reader->lengthInSamples, (juce::int64) (sr * 900.0));
    constexpr int B = 8192;
    juce::AudioBuffer<float> buf (2, B);

    gdsp::LoudnessMeter lm;
    lm.prepare (sr, 2);
    std::array<gdsp::BandFilter, nOct> oct;
    for (int b = 0; b < nOct; ++b) setOctaveFilter (oct[(size_t) b], sr, b);
    std::array<double, nOct> e {};
    double sideE = 0, midE = 0, peak = 0;

    for (juce::int64 pos = 0; pos < len; pos += B)
    {
        const int n = (int) juce::jmin ((juce::int64) B, len - pos);
        buf.clear();
        reader->read (&buf, 0, n, pos, true, true);
        if (reader->numChannels == 1) buf.copyFrom (1, 0, buf, 0, 0, n);
        float* chs[2] = { buf.getWritePointer (0), buf.getWritePointer (1) };
        lm.process (chs, 2, n);
        for (int i = 0; i < n; ++i)
        {
            const double L = chs[0][i], R = chs[1][i];
            const double M = 0.5 * (L + R), S = 0.5 * (L - R);
            midE += M * M; sideE += S * S;
            peak = std::max (peak, std::max (std::abs (L), std::abs (R)));
            for (int b = 0; b < nOct; ++b) { const double v = oct[(size_t) b].process (M); e[(size_t) b] += v * v; }
        }
        if (auto* t = juce::Thread::getCurrentThread()) if (t->threadShouldExit()) return r;
    }

    double tot = 1e-20;
    for (auto v : e) tot += v;
    for (int b = 0; b < nOct; ++b) r.oct[(size_t) b] = (float) (10.0 * std::log10 (std::max (e[(size_t) b], 1e-20) / tot));
    r.lufs = lm.integrated.load();
    r.peakDb = (float) (20.0 * std::log10 (std::max (peak, 1e-9)));
    r.sideRatio = (float) (sideE / std::max (midE, 1e-20));
    r.seconds = (float) ((double) len / sr);
    r.valid = r.lufs > -70.f;
    return r;
}

void RavennProcessor::loadReference (const juce::File& f)
{
    if (refThread != nullptr) refThread->stopThread (8000);
    refState.store (refLoading);
    auto t = std::make_unique<RefLoader>();
    t->fn = [this, f] (RefLoader&)
    {
        auto r = analyseFile (f);
        {
            const juce::SpinLock::ScopedLockType l (refLock);
            ref = r;
        }
        for (int b = 0; b < nOct; ++b) refOct[(size_t) b].store (r.oct[(size_t) b]);
        refValid.store (r.valid);
        refState.store (r.valid ? refReady : refError);
    };
    refThread = std::move (t);
    refThread->startThread();
}

void RavennProcessor::clearReference()
{
    if (refThread != nullptr) refThread->stopThread (8000);
    {
        const juce::SpinLock::ScopedLockType l (refLock);
        ref = {};
    }
    refValid.store (false);
    refState.store (refNone);
    for (auto& g : matchGains) g.store (0.f);
    setParamValue ("refMatch", 0.f);
}

//==============================================================================
// AUTO MASTER
// 1. Ecoute (6 s de signal actif) : loudness, crete, equilibre spectral,
//    correlation stereo, Side dans le grave, spectre par octave.
// 2. Reglages : EQ correctif (ou EQ de correspondance avec une reference),
//    couleur moderee, limiteur, gain pour la cible.
// 3. Ajustement fin du niveau jusqu'a la cible (4 passes max).
//==============================================================================
void RavennProcessor::startAutoMaster()
{
    const int idx = juce::jlimit (0, numTargets - 1, (int) p.amTarget->load());
    amTargetLufs = amTargets[idx];
    if (idx == refTargetIdx)
    {
        const auto r = getRefInfo();
        if (r.valid) amTargetLufs = juce::jlimit (-30.f, -3.f, r.lufs);
    }
    amReport = {};
    amIter = 0;
    amProgress.store (0.f);
    amResetStats.store (true);
    amState.store (amListening, std::memory_order_release);
}

void RavennProcessor::cancelAutoMaster()
{
    amState.store (amIdle, std::memory_order_release);
    amProgress.store (0.f);
    amReport = {};
}

void RavennProcessor::analyzeInput (float* const* ch, int nch, int n)
{
    const bool listening = amState.load (std::memory_order_relaxed) == amListening;

    if (amResetStats.exchange (false))
    {
        amStats = {};
        for (auto& f : amShelf) f.reset();
        for (auto& f : amHp) f.reset();
        for (auto& f : amBands) f.reset();
        for (auto& f : amOct) f.reset();
        amLowS.reset(); amLowM.reset(); amSib.reset();
    }
    if (amResetWindow.exchange (false))
    {
        amWinInK = amWinOutK = amWinSec = 0;
        for (auto& f : amOutShelf) f.reset();
        for (auto& f : amOutHp) f.reset();
        amWinOutOct.fill (0);
    }

    double blockMs = 0;
    for (int i = 0; i < n; ++i)
    {
        const double m = nch > 1 ? 0.5 * (ch[0][i] + ch[1][i]) : ch[0][i];
        blockMs += m * m;
    }
    blockMs /= juce::jmax (1, n);
    amBlockActive = blockMs > 1.0e-5;

    for (int i = 0; i < n; ++i)
    {
        const double L = ch[0][i], R = nch > 1 ? (double) ch[1][i] : L;
        const double kl = amHp[0].process (amShelf[0].process (L));
        double k = kl * kl;
        if (nch > 1)
        {
            const double kr = amHp[1].process (amShelf[1].process (R));
            k += kr * kr;
        }

        const double M = 0.5 * (L + R), S = 0.5 * (L - R);
        double bandE[5], octE[nOct];
        for (int b = 0; b < 5; ++b)
        {
            const double v = amBands[(size_t) b].process (M);
            bandE[b] = v * v;
        }
        if (listening)
            for (int b = 0; b < nOct; ++b)
            {
                const double v = amOct[(size_t) b].process (M);
                octE[b] = v * v;
            }
        const double ls = amLowS.process (S), lm = amLowM.process (M);
        const double sb = amSib.process (M);

        if (! amBlockActive) continue;

        if (listening)
        {
            auto& st = amStats;
            st.kSum += k;
            ++st.n;
            st.peak = std::max (st.peak, std::max (std::abs (L), std::abs (R)));
            for (int b = 0; b < 5; ++b) st.band[(size_t) b] += bandE[b];
            for (int b = 0; b < nOct; ++b) st.oct[(size_t) b] += octE[b];
            st.sideE += S * S;  st.midE += M * M;
            st.lowSideE += ls * ls;  st.lowMidE += lm * lm;
            st.lowPeak = std::max (st.lowPeak, std::abs (lm));
            st.sibE += sb * sb; st.sibMax = std::max (st.sibMax, std::abs (sb));
            st.lr += L * R;  st.ll += L * L;  st.rr += R * R;
        }
        else
        {
            amWinInK += k;
        }
    }

    if (listening && amBlockActive)
    {
        amStats.activeSec += n / baseRate;
        amProgress.store ((float) juce::jmin (1.0, amStats.activeSec / amListenSeconds) * 0.6f);
        if (amStats.activeSec >= amListenSeconds)
            amState.store (amAnalyzed, std::memory_order_release);
    }
}

void RavennProcessor::analyzeOutput (float* const* ch, int nch, int n)
{
    for (int i = 0; i < n; ++i)
    {
        const double kl = amOutHp[0].process (amOutShelf[0].process (ch[0][i]));
        double k = kl * kl;
        if (nch > 1)
        {
            const double kr = amOutHp[1].process (amOutShelf[1].process (ch[1][i]));
            k += kr * kr;
        }
        // spectre par octave de la sortie (pour l'EQ match en boucle fermee)
        const double M = nch > 1 ? 0.5 * (ch[0][i] + ch[1][i]) : ch[0][i];
        for (int b = 0; b < nOct; ++b)
        {
            const double v = amOutOct[(size_t) b].process (M);
            if (amBlockActive) amWinOutOct[(size_t) b] += v * v;
        }
        if (amBlockActive) amWinOutK += k;
    }

    if (amBlockActive)
    {
        amWinSec += n / baseRate;
        const float base = 0.6f + 0.4f * (float) amIter / 6.f;
        amProgress.store (base + 0.1f * (float) juce::jmin (1.0, amWinSec / amRefineSeconds));
        if (amWinSec >= amRefineSeconds)
            amState.store (amRefined, std::memory_order_release);
    }
}

void RavennProcessor::setParamValue (const juce::String& id, float value)
{
    if (auto* rp = apvts.getParameter (id))
    {
        rp->beginChangeGesture();
        rp->setValueNotifyingHost (rp->convertTo0to1 (value));
        rp->endChangeGesture();
    }
}

void RavennProcessor::autoMasterTick()
{
    const int st = amState.load (std::memory_order_acquire);
    if (st == amAnalyzed && stemMode)
    {
        applyAutoStem();
        stemMode = false;
        amProgress.store (1.f);
        amState.store (amDone, std::memory_order_release);
        return;
    }
    if (st == amAnalyzed)
    {
        applyAutoMaster();
        amIter = 0;
        amResetWindow.store (true);
        amState.store (amRefining, std::memory_order_release);
    }
    else if (st == amRefined)
    {
        refineAutoMaster();
    }
}

void RavennProcessor::applyAutoMaster()
{
    const auto& st = amStats;
    const double nS = (double) std::max<long long> (1, st.n);
    const int idx = juce::jlimit (0, numTargets - 1, (int) p.amTarget->load());
    const auto r = getRefInfo();
    const bool useRef = idx == refTargetIdx && r.valid;

    // ===== 1. Mesures
    amInLufs = (float) toLufs (st.kSum / nS);
    const double peakDb = 20.0 * std::log10 (std::max (st.peak, 1e-9));
    const double plr = peakDb - amInLufs;

    static constexpr double refDb[5] = { 0.0, -3.0, -5.0, -14.0, -24.0 };
    double sumE = 1e-20, sumR = 0;
    for (int b = 0; b < 5; ++b) { sumE += st.band[(size_t) b]; sumR += std::pow (10.0, refDb[b] / 10.0); }
    double dev[5], devRms = 0;
    for (int b = 0; b < 5; ++b)
    {
        dev[b] = 10.0 * std::log10 (std::max (st.band[(size_t) b], 1e-20) / sumE)
               - 10.0 * std::log10 (std::pow (10.0, refDb[b] / 10.0) / sumR);
        devRms += dev[b] * dev[b];
    }
    devRms = std::sqrt (devRms / 5.0);

    double octTot = 1e-20;
    for (auto v : st.oct) octTot += v;
    auto octRel = [&] (int b) { return 10.0 * std::log10 (std::max (st.oct[(size_t) b], 1e-20) / octTot); };
    double tgtTot = 0;
    for (auto v : defaultTilt) tgtTot += std::pow (10.0, v / 10.0);
    auto tgtRel = [&] (int b) { return (double) defaultTilt[b] - 10.0 * std::log10 (tgtTot); };

    const double corr = st.lr / std::sqrt (std::max (st.ll * st.rr, 1e-20));
    const double lowSideRatio = st.lowSideE / std::max (st.lowMidE, 1e-20);
    const double inSideRatio = st.sideE / std::max (st.midE, 1e-20);
    const double lowRms = std::sqrt (st.lowMidE / nS);
    const double lowCrest = 20.0 * std::log10 (std::max (st.lowPeak, 1e-9) / std::max (lowRms, 1e-9));
    const double sibRms = std::sqrt (st.sibE / nS);
    const double sibCrest = 20.0 * std::log10 (std::max (st.sibMax, 1e-9) / std::max (sibRms, 1e-9));
    const double sibShare = 10.0 * std::log10 ((st.oct[7] + st.oct[8] + 1e-20) / octTot)
                          - 10.0 * std::log10 ((std::pow (10.0, tgtRel (7) / 10.0) + std::pow (10.0, tgtRel (8) / 10.0)));
    const double subExcess = octRel (0) - tgtRel (0);
    const bool loud = amTargetLufs >= -9.f, streaming = amTargetLufs <= -13.f;

    // ===== 2. Decisions (chaque module est regle explicitement)
    std::vector<std::pair<juce::String, float>> v;
    juce::StringArray notes;
    auto set = [&] (const char* id, float value) { v.push_back ({ id, value }); };

    // couleur
    float lowShelf = (float) juce::jlimit (-3.0, 3.0, -0.5 * dev[0]);
    float air      = (float) juce::jlimit (0.0, 4.0, -0.5 * dev[4]);
    float tilt     = (float) juce::jlimit (-3.0, 3.0, -0.3 * (dev[3] - dev[1]));
    const float depth = dev[0] < -2.0 ? (float) juce::jlimit (0.0, 40.0, (-dev[0] - 2.0) * 8.0) : 0.f;
    const float mouth = (float) juce::jlimit (5.0, 30.0, 10.0 + (plr - 10.0) * 2.0);
    float mask = 5.f;  int maskBand = 2;
    if (corr > 0.85)      { mask = 30.f; maskBand = 1; }
    else if (corr > 0.5)  { mask = 15.f; maskBand = 1; }

    // stereo
    float width = 100.f;
    if (corr > 0.9)       width = 115.f;
    else if (corr < 0.0)  width = 80.f;
    else if (corr < 0.3)  width = 90.f;
    const bool monoBass = lowSideRatio > 0.05;
    const float d3 = corr > 0.95 ? 20.f : 0.f;
    if (d3 > 0) notes.add ("3D");
    if (monoBass) notes.add ("mono bass");

    // reference : EQ match par octave + largeur
    if (useRef)
    {
        double diff[nOct];
        for (int b = 0; b < nOct; ++b)
            diff[b] = (double) r.oct[(size_t) b] - octRel (b);
        for (int b = 0; b < nOct; ++b)
        {
            const double sm = 0.25 * diff[juce::jmax (0, b - 1)] + 0.5 * diff[b] + 0.25 * diff[juce::jmin (nOct - 1, b + 1)];
            const double lim = (b == 0 || b == nOct - 1) ? 4.0 : 6.0;
            matchGains[(size_t) b].store ((float) juce::jlimit (-lim, lim, 0.8 * sm));
        }
        lowShelf = air = tilt = 0.f;
        width = (float) juce::jlimit (70.0, 140.0, 100.0 * std::sqrt (std::max (r.sideRatio, 1e-6f) / std::max (inSideRatio, 1e-6)));
        notes.add (juce::String::fromUTF8 ("EQ matched to ") + r.name);
    }

    // equilibre spectral, resonances, sub, air
    // courbe cible : celle des courbes de genre la plus proche du morceau (a la maniere d'Ozone,
    // qui melange des profils de genre plutot que d'imposer une seule cible)
    int bestCurve = 0; double bestDist = 1e9;
    for (int ci : { 0, 3, 4, 5, 6, 7, 8, 9 })
    {
        double tot = 0; for (int b = 0; b < nOct; ++b) tot += std::pow (10.0, targetCurves[ci][b] / 10.0);
        double d2 = 0, mean = 0;
        double dd[nOct];
        for (int b = 1; b < nOct - 1; ++b) { dd[b] = octRel (b) - (targetCurves[ci][b] - 10.0 * std::log10 (tot)); mean += dd[b]; }
        mean /= (nOct - 2);
        for (int b = 1; b < nOct - 1; ++b) d2 += (dd[b] - mean) * (dd[b] - mean);
        const double dist = std::sqrt (d2 / (nOct - 2));
        if (dist < bestDist) { bestDist = dist; bestCurve = ci; }
    }
    const float balance = useRef ? 0.f : (float) juce::jlimit (0.0, 45.0, (juce::jmin (devRms, bestDist) - 1.5) * 10.0);
    if (balance > 0) notes.add ("balance " + juce::String ((int) balance) + " %");
    const float resonance = loud ? 12.f : 0.f;
    const float lowCutHz = subExcess > 4.0 ? 28.f : 10.f;
    if (lowCutHz > 10.5f) notes.add ("low cut 28 Hz");
    const float highAir = dev[4] < -4.0 ? (float) juce::jlimit (0.0, 35.0, (-dev[4] - 4.0) * 8.0) : 0.f;
    if (highAir > 0) notes.add ("air");

    // sifflantes : de-esser automatique si les aigus sont a la fois forts et pointus
    const bool deEss = sibCrest > 17.0 && sibShare > 1.0;
    if (deEss) notes.add ("auto de-esser");

    // dynamique : multibande si le grave est tres irregulier, ou pour coller a une reference plus compacte
    bool mbOn = false;
    float mbThr[4] = { 0.f, 0.f, 0.f, 0.f }, mbRatio[4] = { 1.5f, 1.5f, 1.5f, 1.5f };
    if (lowCrest > 15.0)
    {
        mbOn = true;
        mbThr[0] = (float) juce::jlimit (-40.0, -6.0, 20.0 * std::log10 (std::max (lowRms, 1e-6)) + 6.0);
        mbRatio[0] = 2.5f;
        notes.add ("multiband (low end)");
    }
    if (useRef && (r.peakDb - r.lufs) < plr - 3.0)
    {
        mbOn = true;
        for (int b = 0; b < 4; ++b) { mbThr[b] = std::min (mbThr[b], -24.f); mbRatio[b] = std::max (mbRatio[b], 2.f); }
        notes.add (juce::String::fromUTF8 ("dynamics matched to ref"));
    }
    const float punch = plr < 8.0 ? 25.f : (plr < 11.0 ? 12.f : 0.f);

    // limiteur : style et plafond selon la cible
    int limStyle = 0;
    if (amTargetLufs >= -4.f)       limStyle = 4;      // AGGRESSIVE
    else if (amTargetLufs >= -9.f)  limStyle = 5;      // MODERN
    if (useRef && (r.peakDb - r.lufs) < 8.f) limStyle = 5;

    // gain : le plus propre possible, jusqu'au plafond (0 dB en pratique : -0,1 dBTP)
    //  1) gain propre sur IN tant que les cretes ne touchent pas le plafond
    //  2) puis un peu de clipper (transparent jusqu'a ~2,5 dB)
    //  3) puis un peu de limiteur (~3,5 dB)
    //  4) au-dela, on partage entre les deux : aucun etage ne travaille seul tres fort
    // plafond : -1 dBTP pour le streaming (les codecs ajoutent jusqu'a ~3 dB de cretes),
    // -0,1 dB pour les cibles fortes (club, loud) ou le maximum compte
    const double ceilDb = amTargetLufs <= -13.f ? -1.0 : -0.1;
    const double G = amTargetLufs - amInLufs + 0.5;
    const double head = std::max (0.0, ceilDb - 0.3 - peakDb);
    const double inG = G < 0.0 ? G : std::min (G, head);
    double R = std::max (0.0, G - inG);
    double clipG = std::min (R, 2.5); R -= clipG;
    double limG = std::min (R, 3.5);  R -= limG;
    // au-dela : 60 % clipper (transparent sur les pics courts), 40 % limiteur, limiteur plafonne
    // a ~5 dB de reduction (au-dela il ternit les attaques), le reste au clipper
    clipG += 0.6 * R; limG += 0.4 * R;
    if (limG > 5.0) { clipG += limG - 5.0; limG = 5.0; }
    float in = (float) juce::jlimit (-15.0, 15.0, inG);
    float clip = (float) juce::jlimit (-15.0, 15.0, clipG);
    float limGainV = (float) juce::jlimit (0.0, 24.0, limG + std::max (0.0, clipG - 15.0));

    // ===== 3. Application : tous les parametres, en UNE etape d'undo
    // (on repart des valeurs par defaut, sauf les choix de travail de l'utilisateur)
    static const juce::StringArray keep { "amTarget", "noLatency", "os", "dither", "bypass" };
    changesBefore = matchMode && preMatch.isValid() ? preMatch.createCopy() : apvts.copyState();
    undo.beginNewTransaction ("Auto master");
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
            if (! keep.contains (rp->getParameterID()))
                set (rp->getParameterID().toRawUTF8(), rp->convertFrom0to1 (rp->getDefaultValue()));

    set ("body", 0.f); set ("punch", punch);
    set ("lowShelf", lowShelf); set ("air", air); set ("tilt", tilt);
    set ("depth", depth); set ("talon", mouth); set ("wings", mask); set ("wingsBand", (float) maskBand); set ("charType", 7.f); set ("charAmt", 15.f);
    set ("width", width); set ("monoBass", monoBass ? 1.f : 0.f); set ("monoFreq", 120.f);
    set ("depth3d", d3); set ("depth3dFreq", 1500.f);
    set ("refMatch", useRef ? 100.f : 0.f);
    set ("stabilize", balance); set ("specTarget", (float) bestCurve); set ("specRes", resonance);
    set ("lowCut", lowCutHz); set ("airHigh", highAir);
    set ("dsAuto", deEss ? 1.f : 0.f); set ("dsRange", deEss ? 5.f : 0.f); set ("dsFreq", 6500.f);
    set ("mbOn", mbOn ? 1.f : 0.f); set ("mbAuto", 0.f);
    for (int b = 0; b < 4; ++b)
    {
        const juce::String n (b + 1);
        static constexpr float fq[4] = { 55.f, 390.f, 2450.f, 11000.f }, wd[4] = { 2.9f, 2.7f, 2.6f, 1.7f };
        static constexpr float at[4] = { 30.f, 15.f, 8.f, 5.f }, rl[4] = { 200.f, 120.f, 90.f, 70.f };
        v.push_back ({ "pmbOn" + n, mbOn ? 1.f : 0.f }); v.push_back ({ "pmbFreq" + n, fq[b] }); v.push_back ({ "pmbWidth" + n, wd[b] });
        v.push_back ({ "pmbThr" + n, mbThr[b] }); v.push_back ({ "pmbRatio" + n, mbRatio[b] }); v.push_back ({ "pmbRange" + n, 12.f });
        v.push_back ({ "pmbAtt" + n, at[b] }); v.push_back ({ "pmbRel" + n, rl[b] }); v.push_back ({ "pmbMode" + n, 0.f });
    }
    set ("clipShape", 1.f); set ("clipKnee", loud ? 30.f : 45.f);
    if (p.noLatency->load() < 0.5f) set ("os", 2.f);
    set ("limOn", 1.f); set ("limStyle", (float) limStyle); set ("limTP", 1.f);
    juce::ignoreUnused (streaming);
    // 2.3b : caractere du limiteur choisi selon la cible et la dynamique (memes reglages que AUTO LIMIT)
    {
        struct LC { int style; float att, rel, look, linkT, linkR, soft; };
        static constexpr LC lc[5] = { { 0, 1.0f, 110.f, 2.0f, 85.f, 60.f, 0.f }, { 1, 2.5f, 60.f, 1.0f, 50.f, 50.f, 10.f },
                                      { 10, 1.5f, 160.f, 1.5f, 75.f, 65.f, 20.f }, { 4, 0.3f, 30.f, 0.5f, 60.f, 40.f, 60.f },
                                      { 5, 0.8f, 45.f, 1.5f, 60.f, 50.f, 35.f } };
        const int ch = loud ? (plr < 8.0 ? 4 : 1) : (amTargetLufs <= -13.f ? 0 : 1);
        const auto& t = lc[ch];
        const float relScale = (float) juce::jlimit (0.7, 1.6, 1.0 + (plr - 9.0) / 10.0);
        set ("limChar", (float) ch); set ("limStyle", (float) t.style); set ("limAttack", t.att);
        set ("limRelease", juce::jlimit (1.f, 1000.f, t.rel * relScale)); set ("limLook", t.look);
        set ("limLinkT", t.linkT); set ("limLinkR", t.linkR); set ("limSoft", t.soft);
        // cohesion : un peu de glue ; trap / hip-hop : un peu de presence de kick
        set ("glueAmt", loud ? 20.f : 12.f);
        if (bestCurve == 5) set ("kick", 25.f);
        notes.add ("limiter " + juce::String (ch == 0 ? "clean" : ch == 1 ? "punchy" : ch == 4 ? "loud" : "warm"));
    }
    set ("limCeil", (float) ceilDb); set ("limGain", limGainV);
    set ("in", in); set ("clip", clip);

    for (auto& [id, val] : v) setTreeValue (id, val, &undo);
    undo.beginNewTransaction();

    amReport = juce::String::fromUTF8 ("input ") + juce::String (amInLufs, 1) + " LUFS"
             + juce::String::fromUTF8 (" · PLR ") + juce::String (plr, 1) + " dB"
             + (notes.isEmpty() ? juce::String() : juce::String::fromUTF8 (" · ") + notes.joinIntoString (juce::String::fromUTF8 (" · ")));
}
void RavennProcessor::refineAutoMaster()
{
    const double nS = juce::jmax (1.0, amWinSec * baseRate);
    const double lin = toLufs (amWinInK / nS), lout = toLufs (amWinOutK / nS);
    const double predicted = amInLufs + (lout - lin);
    const double diff = amTargetLufs - predicted;

    // correction partagee entre clipper et limiteur (le plus propre des deux d'abord quand on baisse)
    float clip = p.clip->load(), in = p.in->load(), lg = p.limGain->load();
    const double step = juce::jlimit (-6.0, 6.0, diff * 1.1);
    double dClip = 0.5 * step, dLim = 0.5 * step;
    if (step < 0.0)
    {
        // on enleve d'abord ce qui ecrase le plus
        dLim = std::max (step, -(double) lg);
        dClip = step - dLim;
    }
    double newClip = clip + dClip, newLim = lg + dLim;
    bool maxed = false;
    if (newLim > 6.0) { newClip += newLim - 6.0; newLim = 6.0; }   // le limiteur ne travaille jamais tres fort
    if (newClip > 15.0)
    {
        const float newIn = (float) juce::jlimit (-15.0, 15.0, in + (newClip - 15.0));
        maxed = newIn >= 15.f && in >= 15.f;
        in = newIn; newClip = 15.0;
    }
    if (newClip < -15.0) { in = (float) juce::jlimit (-15.0, 15.0, in + (newClip + 15.0)); newClip = -15.0; }
    setParamValue ("clip", (float) newClip);
    setParamValue ("limGain", (float) juce::jlimit (0.0, 24.0, newLim));
    setParamValue ("in", in);

    // Reference : on mesure l'equilibre par octave de la SORTIE et on corrige
    // l'EQ match (boucle fermee : tout le reste de la chaine est pris en compte)
    double worst = 0;
    const int idx = juce::jlimit (0, numTargets - 1, (int) p.amTarget->load());
    if (idx == refTargetIdx && refValid.load())
    {
        double tot = 1e-20;
        for (auto v : amWinOutOct) tot += v;
        double d[nOct];
        for (int b = 0; b < nOct; ++b)
            d[b] = (double) refOct[(size_t) b].load() - 10.0 * std::log10 (std::max (amWinOutOct[(size_t) b], 1e-20) / tot);
        for (int b = 0; b < nOct; ++b)
        {
            const double sm = 0.2 * d[juce::jmax (0, b - 1)] + 0.6 * d[b] + 0.2 * d[juce::jmin (nOct - 1, b + 1)];
            const double lim = (b == 0 || b == nOct - 1) ? 6.0 : 9.0;
            const float ng = (float) juce::jlimit (-lim, lim, (double) matchGains[(size_t) b].load() + juce::jlimit (-3.0, 3.0, 0.75 * sm));
            matchGains[(size_t) b].store (ng);
            if (b >= 1 && b <= 8) worst = std::max (worst, std::abs (d[b]));
        }
    }

    if ((std::abs (diff) > 0.5 || worst > 1.0) && ! maxed && ++amIter < 6)
    {
        amResetWindow.store (true);
        amState.store (amRefining, std::memory_order_release);
    }
    else
    {
        amProgress.store (1.f);
        amReport = juce::String::fromUTF8 ("target ") + juce::String ((int) std::lround (amTargetLufs)) + " LUFS"
                 + juce::String::fromUTF8 (" · reached ≈ ") + juce::String (maxed ? predicted : predicted + step * 0.85, 1)
                 + (maxed ? juce::String::fromUTF8 (" (physical max reached)") : juce::String())
                 + (worst > 0.0 ? juce::String::fromUTF8 (" · deviation from ref ") + juce::String (worst, 1) + " dB max" : juce::String())
                 + juce::String::fromUTF8 ("\n") + amReport;
        changesAfter = apvts.copyState();
        if (matchMode) buildMatchSlots();
        amState.store (amDone, std::memory_order_release);
    }
}

//==============================================================================
// AUTO STEM / MATCH REFERENCE / CHANGEMENTS
void RavennProcessor::startAutoStem (int type, int style, int intensity)
{
    stemType = juce::jlimit (0, numStemTypes - 1, type);
    stemStyle = juce::jlimit (0, numStyles - 1, style);
    stemIntensity = juce::jlimit (0, 2, intensity);
    matchMode = false;
    startAutoMaster();                 // ecoute 6 s, puis decisions
    stemMode = stemType != stemMix;    // mix complet = auto master normal
}

bool RavennProcessor::startMatchReference()
{
    if (! refValid.load()) return false;
    preMatch = apvts.copyState();
    matchMode = true;
    stemMode = false;
    setTreeValue ("amTarget", (float) refTargetIdx, nullptr);
    startAutoMaster();
    return true;
}

void RavennProcessor::buildMatchSlots()
{
    matchMode = false;
    if (! preMatch.isValid()) return;
    const auto full = apvts.copyState();
    auto mixState = [&] (double k)
    {
        auto st = full.createCopy();
        for (auto* prm : getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
            {
                const auto id = rp->getParameterID();
                auto ca = preMatch.getChildWithProperty ("id", id), cc = full.getChildWithProperty ("id", id);
                auto cs = st.getChildWithProperty ("id", id);
                if (! ca.isValid() || ! cc.isValid() || ! cs.isValid()) continue;
                const float a = (float) ca.getProperty ("value"), c = (float) cc.getProperty ("value");
                float v;
                if (rp->getNumSteps() <= 16) v = k < 0.6 ? a : c;          // choix / boutons
                else v = rp->convertFrom0to1 (juce::jlimit (0.f, 1.f, rp->convertTo0to1 (a + (float) k * (c - a))));
                cs.setProperty ("value", v, nullptr);
            }
        return st;
    };
    const juce::ScopedLock sl (abLock);
    abState[0] = preMatch.createCopy();   // A : ton reglage d'avant
    abState[1] = mixState (0.5);          // B : leger
    abState[3] = mixState (1.4);          // D : pousse
    abSlot = 2;                           // C : fidele a la reference (reglage actuel)
    abState[2] = full;
}

std::vector<RavennProcessor::Change> RavennProcessor::getLastChanges() const
{
    std::vector<Change> out;
    if (! hasLastChanges()) return out;
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
        {
            auto a = changesBefore.getChildWithProperty ("id", rp->getParameterID());
            auto b = changesAfter.getChildWithProperty ("id", rp->getParameterID());
            if (! a.isValid() || ! b.isValid()) continue;
            const float va = (float) a.getProperty ("value"), vb = (float) b.getProperty ("value");
            if (std::abs (rp->convertTo0to1 (va) - rp->convertTo0to1 (vb)) < 0.002f) continue;
            auto txt = [&] (float v) { auto s = rp->getText (rp->convertTo0to1 (v), 32); auto l = rp->getLabel(); return l.isNotEmpty() && ! s.endsWith (l) ? s + " " + l : s; };
            out.push_back ({ rp->getName (40), txt (va), txt (vb) });
        }
    return out;
}

void RavennProcessor::applyAutoStem()
{
    const auto& st = amStats;
    const double nS = (double) std::max<long long> (1, st.n);
    amInLufs = (float) toLufs (st.kSum / nS);
    const double peakDb = 20.0 * std::log10 (std::max (st.peak, 1e-9));
    const double plr = peakDb - amInLufs;
    double octTot = 1e-20;
    for (auto v : st.oct) octTot += v;
    auto octRel = [&] (int b) { return 10.0 * std::log10 (std::max (st.oct[(size_t) b], 1e-20) / octTot); };
    const double sibRms = std::sqrt (st.sibE / nS);
    const double sibCrest = 20.0 * std::log10 (std::max (st.sibMax, 1e-9) / std::max (sibRms, 1e-9));
    const double airRel = octRel (9) + octRel (8) * 0.5;

    const double k = stemIntensity == 0 ? 0.6 : (stemIntensity == 2 ? 1.5 : 1.0);
    const bool rap = stemStyle == styleRap, pop = stemStyle == stylePop, electro = stemStyle == styleElectro,
               rock = stemStyle == styleRock, afro = stemStyle == styleAfro;

    changesBefore = apvts.copyState();
    undo.beginNewTransaction ("Auto stem");
    static const juce::StringArray keep { "amTarget", "noLatency", "os", "dither", "bypass" };
    std::vector<std::pair<juce::String, float>> v;
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
            if (! keep.contains (rp->getParameterID()))
                v.push_back ({ rp->getParameterID(), rp->convertFrom0to1 (rp->getDefaultValue()) });
    auto set = [&] (const char* id, double value) { v.push_back ({ id, (float) value }); };
    auto cl = [] (double x, double lo, double hi) { return juce::jlimit (lo, hi, x); };

    // base commune : une piste n'est pas maximisee, son volume est conserve
    set ("body", 0); set ("autoGain", 1); set ("limOn", 1); set ("limCeil", -1); set ("limTP", 1);
    set ("clipShape", 1); set ("clipKnee", 45);
    if (p.noLatency->load() < 0.5f) set ("os", 2);
    juce::String what;

    switch (stemType)
    {
        case stemDrums:
            what = "drums";
            set ("punch", cl ((25 + (rap || afro ? 10 : 0)) * k, 0, 70));
            set ("glueOn", 1); set ("glueThr", -14); set ("glueRatio", 2); set ("glueAtt", 4); set ("glueRel", 4);
            set ("glueHpf", 2); set ("glueMix", cl (60 * k, 20, 100));
            set ("clip", cl (3 * k, 0, 8));
            set ("satDrive1", cl (4 * k, 0, 12)); set ("satStyle1", 1);
            set ("ott", electro ? 30 * k : 12 * k);
            set ("talon", cl (15 * k, 0, 40)); set ("lowCut", 30); set ("monoBass", 1); set ("monoFreq", 120);
            set ("airHigh", airRel < -14 ? cl (25 * k, 0, 50) : 10); set ("imgHigh", 110);
            break;
        case stemBass:
            what = "basse / 808";
            set ("monoBass", 1); set ("monoFreq", 200); set ("imgMid", 70);
            set ("depth", cl ((rap ? 35 : 20) * k, 0, 70));
            set ("satDrive1", cl (5 * k, 0, 14)); set ("satStyle1", 1);
            set ("satDrive2", cl (4 * k, 0, 12)); set ("satStyle2", 2);   // harmoniques audibles sur petites enceintes
            set ("mbOn", 1); set ("mbAuto", 0); set ("pmbOn1", 1); set ("pmbFreq1", 60); set ("pmbWidth1", 2.5f); set ("pmbThr1", -20); set ("pmbRatio1", cl (3 * k, 1.5, 6));
            set ("clip", cl (2 * k, 0, 6)); set ("lowCut", 25); set ("analog", 20);
            break;
        case stemLeadVox:
            what = "voix lead";
            set ("lowCut", rock ? 100 : (rap ? 80 : 90));
            set ("dsAuto", 1); set ("dsRange", cl (6 * k, 3, 10)); set ("dsFreq", 6000);
            set ("voice", cl (2.5 * k, 0, 5)); set ("voiceFreq", pop ? 3200 : (rap ? 2800 : 3000)); set ("voiceQ", 0.9);
            set ("dynFreq1", 260); set ("dynQ1", 1.2); set ("dynThr1", -32); set ("dynRange1", -4);
            set ("airHigh", cl ((pop ? 40 : 28) * k, 0, 60));
            set ("glueOn", 1); set ("glueThr", -16); set ("glueRatio", 1); set ("glueAtt", 3); set ("glueRel", 4); set ("glueMix", cl (70 * k, 30, 100));
            set ("satDrive2", cl (3 * k, 0, 9)); set ("satStyle2", rock ? 1 : 2);
            set ("stabilize", cl (15 * k, 0, 40)); set ("specTarget", 9);
            set ("space", cl (8 * k, 0, 25));
            if (sibCrest > 17) set ("dsRange", cl (8 * k, 4, 12));
            break;
        case stemBackVox:
            what = "voix backs";
            set ("lowCut", 150); set ("dsAuto", 1); set ("dsRange", cl (7 * k, 3, 12));
            set ("width", cl (100 + 40 * k, 100, 180)); set ("depth3d", cl (30 * k, 0, 60)); set ("depth3dFreq", 1200);
            set ("space", cl (22 * k, 0, 50)); set ("airHigh", cl (30 * k, 0, 55));
            set ("glueOn", 1); set ("glueThr", -18); set ("glueRatio", 2); set ("glueRel", 4); set ("glueMix", 80);
            set ("voice", -1); set ("voiceFreq", 2500); set ("highCut", 16000);
            break;
        case stemSynths:
            what = "synthes / instrus";
            set ("lowCut", electro ? 60 : 100);
            set ("width", cl (100 + 20 * k, 100, 160)); set ("depth3d", cl (25 * k, 0, 55)); set ("imgHigh", cl (100 + 30 * k, 100, 170));
            set ("airMid", cl (15 * k, 0, 40)); set ("satDrive2", cl (4 * k, 0, 10));
            set ("stabilize", cl (15 * k, 0, 35)); set ("ott", electro ? 25 * k : 10 * k);
            break;
        case stemGuitars:
            what = "guitares";
            set ("lowCut", 80); set ("highCut", 14000);
            set ("dynFreq2", 2800); set ("dynQ2", 1.5); set ("dynThr2", -28); set ("dynRange2", -4);
            set ("satDrive2", cl ((rock ? 6 : 4) * k, 0, 12)); set ("satStyle2", 1);
            set ("width", cl (100 + 15 * k, 100, 150));
            set ("glueOn", 1); set ("glueThr", -16); set ("glueRatio", 1); set ("glueMix", 60);
            break;
        case stemPiano:
            what = "piano / claviers";
            set ("lowCut", 40);
            set ("glueOn", 1); set ("glueThr", -18); set ("glueRatio", 0); set ("glueMix", 50);
            set ("airHigh", cl (20 * k, 0, 45)); set ("space", cl (15 * k, 0, 35));
            set ("charType", 1); set ("charAmt", cl (25 * k, 0, 60)); set ("width", cl (100 + 10 * k, 100, 140));
            break;
        default: break;
    }
    // petites dynamiques deja ecrasees : on ne pousse pas plus
    if (plr < 8.0) set ("punch", 0);

    for (auto& [id, val] : v) setTreeValue (id, val, &undo);
    undo.beginNewTransaction();
    changesAfter = apvts.copyState();

    static const char* styles[] = { "rap / trap", "pop", "electro", "rock", "afro", "other" };
    static const char* inten[] = { "light", "normal", "strong" };
    amReport = juce::String::fromUTF8 ("Stem ") + what + " · " + styles[stemStyle] + " · " + inten[stemIntensity]
             + juce::String::fromUTF8 (" · input ") + juce::String (amInLufs, 1) + " LUFS (level kept)";
}

//==============================================================================
// LINK : In et Clipper bougent ensemble en sens inverse (thread message, 20 Hz).
// On tourne l'un, l'autre suit : le niveau reste le meme, seule la densite change.
void RavennProcessor::setTreeValue (const juce::String& id, float value, juce::UndoManager* um)
{
    if (auto* rp = apvts.getParameter (id))
    {
        auto child = apvts.state.getChildWithProperty ("id", id);
        const float vv = rp->convertFrom0to1 (rp->convertTo0to1 (value));
        if (child.isValid()) child.setProperty ("value", vv, um);
        else rp->setValueNotifyingHost (rp->convertTo0to1 (value));
    }
}

void RavennProcessor::startAutoIn()
{
    aiState.store (0);
    aiPeakSum = 0; aiWinPeak = 0; aiActive = 0; aiWinCount = 0; aiWins = 0;
    aiState.store (1);
}

void RavennProcessor::startMbLearn()
{
    mbLearnState.store (0);
    mbLearner.set (baseRate, p.mbX[0]->load(), p.mbX[1]->load(), p.mbX[2]->load());
    mbLearnSec = 0;
    mbLearnState.store (1);
}

void RavennProcessor::startDeEssLearn()
{
    dsLearnState.store (0);
    dsLearner.reset();
    dsLearnSec = 0;
    dsLearnState.store (1);
}

void RavennProcessor::linkTick()
{
    if (const int lat = pendingLatency.load(); lat >= 0 && lat != getLatencySamples()) setLatencySamples (lat);
    // AUTO IN : resultat de la mesure -> potard IN (hors historique d'undo, le LINK ne reagit pas)
    if (aiState.load() == 2)
    {
        aiState.store (0);
        const float v = juce::jlimit (-15.f, 3.f, std::round (aiResultDb.load() * 2.f) / 2.f);
        setTreeValue ("in", v, nullptr);
        linkIn = v;
    }
    // AUTO MULTIBAND : seuil juste au-dessus du niveau moyen de chaque bande -> seules les
    // pointes sont tenues (2 a 4 dB), temps adaptes a chaque registre, auto gain
    if (mbLearnState.load() == 2)
    {
        mbLearnState.store (0);
        changesBefore = apvts.copyState();
        undo.beginNewTransaction ("Auto multiband");
        static constexpr float ratio[4] = { 3.f, 2.5f, 2.5f, 2.f }, att[4] = { 30.f, 15.f, 8.f, 5.f }, rel[4] = { 200.f, 120.f, 90.f, 70.f };
        for (int k = 0; k < 4; ++k)
        {
            const juce::String n (k + 1);
            const double rms = mbLearner.rmsDb (k), pk = mbLearner.peakDb (k);
            const double crest = juce::jlimit (3.0, 18.0, pk - rms);
            const float thr = (float) juce::jlimit (-60.0, 0.0, rms + juce::jmin (6.0, crest * 0.35) + 1.0);
            const double e[5] = { 20.0, p.mbX[0]->load(), p.mbX[1]->load(), p.mbX[2]->load(), 20000.0 };
            setTreeValue ("pmbOn" + n, 1.f, &undo);
            setTreeValue ("pmbFreq" + n, (float) std::sqrt (e[k] * e[k + 1]), &undo);
            setTreeValue ("pmbWidth" + n, (float) juce::jlimit (0.5, 5.0, std::log2 (e[k + 1] / e[k])), &undo);
            setTreeValue ("pmbThr" + n, thr, &undo);
            setTreeValue ("pmbRatio" + n, ratio[k], &undo);
            setTreeValue ("pmbAtt" + n, att[k], &undo);
            setTreeValue ("pmbRel" + n, rel[k], &undo);
            setTreeValue ("pmbGain" + n, 0.f, &undo);
            setTreeValue ("pmbMode" + n, 0.f, &undo);
        }
        setTreeValue ("mbOn", 1.f, &undo);
        setTreeValue ("mbAuto", 1.f, &undo);
        undo.beginNewTransaction();
        changesAfter = apvts.copyState();
    }
    // AUTO DE-ESS (one-shot) : fin de l'ecoute -> FREQ, THRESHOLD, RANGE, ON, en une etape d'undo
    if (dsLearnState.load() == 2)
    {
        dsLearnState.store (0);
        changesBefore = apvts.copyState();
        undo.beginNewTransaction ("Auto De-ess");
        setTreeValue ("dsOn", 1.f, &undo);
        setTreeValue ("dsAuto", 0.f, &undo);
        setTreeValue ("dsFreq", juce::jlimit (2500.f, 12000.f, (float) dsLearner.autoFreq), &undo);
        setTreeValue ("dsFreqHi", juce::jlimit (4000.f, 20000.f, (float) dsLearner.autoFreq * 2.2f), &undo);
        setTreeValue ("dsThr", juce::jlimit (-60.f, 0.f, (float) dsLearner.autoThr), &undo);
        if (p.dsRange->load() < 3.f) setTreeValue ("dsRange", 6.f, &undo);
        undo.beginNewTransaction();
        changesAfter = apvts.copyState();
    }
    // AUTO DE-ESSER : les potards THRESHOLD et FREQ suivent ce que l'auto a trouve
    if (p.dsAuto->load() > 0.5f)
    {
        const float th = juce::jlimit (-60.f, 0.f, dsThrNow.load()), fr = juce::jlimit (2500.f, 12000.f, dsFreqNow.load());
        if (std::abs (th - p.dsThr->load()) > 0.5f) setTreeValue ("dsThr", th, nullptr);
        if (std::abs (fr - p.dsFreq->load()) > p.dsFreq->load() * 0.03f) setTreeValue ("dsFreq", fr, nullptr);
    }
    const bool on = p.link->load() > 0.5f;
    const float in = p.in->load(), clip = p.clip->load();
    if (on && linkWasOn)
    {
        const float dIn = in - linkIn, dClip = clip - linkClip;
        const bool inMoved = std::abs (dIn) > 1e-4f, clipMoved = std::abs (dClip) > 1e-4f;
        if (inMoved && ! clipMoved)
            setParamValue ("clip", juce::jlimit (-15.f, 15.f, clip - dIn));
        else if (clipMoved && ! inMoved)
            setParamValue ("in", juce::jlimit (-15.f, 15.f, in - dClip));
    }
    linkWasOn = on;
    linkIn = p.in->load();
    linkClip = p.clip->load();
}

//==============================================================================
// RESET : tous les parametres a leur valeur par defaut, en UNE etape d'undo.
// On passe par l'arbre de l'APVTS avec l'UndoManager : UNDO revient en arriere,
// REDO refait le reset.
void RavennProcessor::resetAllParameters()
{
    undo.beginNewTransaction ("Reset");
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
        {
            auto child = apvts.state.getChildWithProperty ("id", rp->getParameterID());
            const float def = rp->convertFrom0to1 (rp->getDefaultValue());
            if (child.isValid()) child.setProperty ("value", def, &undo);
            else rp->setValueNotifyingHost (rp->getDefaultValue());
        }
    undo.beginNewTransaction();
    presets.setCurrentName (juce::String::fromUTF8 ("Défaut"));
}

//==============================================================================
void RavennProcessor::switchAB() { selectSlot ((abSlot + 1) % 4); }

void RavennProcessor::copySlotTo (int dest)
{
    const juce::ScopedLock sl (abLock);
    if (dest < 0 || dest > 3 || dest == abSlot) return;
    abState[(size_t) dest] = apvts.copyState();
}

bool RavennProcessor::slotHasState (int slot) const
{
    const juce::ScopedLock sl (abLock);
    return slot == abSlot || (slot >= 0 && slot < 4 && abState[(size_t) slot].isValid());
}

void RavennProcessor::selectSlot (int slot)
{
    slot = juce::jlimit (0, 3, slot);
    const juce::ScopedLock sl (abLock);
    if (slot == abSlot) return;
    abState[(size_t) abSlot] = apvts.copyState();
    abSlot = slot;
    if (abState[(size_t) abSlot].isValid())
        apvts.replaceState (abState[(size_t) abSlot].createCopy());
}

void RavennProcessor::copyToOtherSlot()
{
    const juce::ScopedLock sl (abLock);
    abState[(size_t) ((abSlot + 1) % 4)] = apvts.copyState();
}

void RavennProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("preset", presets.getCurrent(), nullptr);
    state.setProperty ("iv2", 1, nullptr);   // 2.3b : INTENSITY au nouveau format (couche bonus)
    juce::StringArray g;
    for (auto& v : matchGains) g.add (juce::String (v.load(), 2));
    state.setProperty ("matchEq", g.joinIntoString (","), nullptr);
    state.setProperty ("refPath", getRefInfo().path, nullptr);
    // 2.8.2 : slots A/B/C/D enregistres dans le projet. Le slot actif est l etat lui-meme ;
    // les autres sont ranges dans un enfant "AB" (ignore par les versions precedentes).
    juce::ValueTree ab ("AB");
    const juce::ScopedLock sl (abLock);
    ab.setProperty ("cur", abSlot, nullptr);
    for (int k = 0; k < 4; ++k)
        if (k != abSlot && abState[(size_t) k].isValid())
        {
            auto s = abState[(size_t) k].createCopy();
            s.setProperty ("iv2", 1, nullptr);   // deja au format actuel : pas de conversion au chargement
            juce::ValueTree slot ("slot");
            slot.setProperty ("i", k, nullptr);
            slot.appendChild (s, nullptr);
            ab.appendChild (slot, nullptr);
        }
    state.appendChild (ab, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void RavennProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (xml->hasTagName (apvts.state.getType()))
        {
            // un etat sauvegarde = le plugin a deja ete regle : pas d'AUTO IN
            autoInPending = false;
            if (aiState.load() == 1) aiState.store (0);
            auto tree = juce::ValueTree::fromXml (*xml);
            // 2.8.2 : slots A/B/C/D. Un projet d avant 2.8.2 n a pas d enfant "AB" :
            // les slots restent comme avant (comportement inchange).
            const auto ab = tree.getChildWithName ("AB");
            if (ab.isValid())
            {
                tree.removeChild (ab, nullptr);   // ne doit pas entrer dans l etat des parametres
                const juce::ScopedLock sl (abLock);
                for (auto& s : abState) s = {};
                abSlot = juce::jlimit (0, 3, (int) ab.getProperty ("cur", 0));
                for (auto slot : ab)
                {
                    const int k = (int) slot.getProperty ("i", -1);
                    if (k < 0 || k > 3 || k == abSlot || slot.getNumChildren() == 0) continue;
                    auto s = slot.getChild (0).createCopy();
                    withNeutralIntensity (s);
                    abState[(size_t) k] = s;
                }
            }
            withNeutralIntensity (tree);   // etat d avant 2.2 : INTENSITY neutre (50)
            apvts.replaceState (tree);
            const auto name = apvts.state.getProperty ("preset").toString();
            if (name.isNotEmpty()) presets.setCurrentName (name);

            auto g = juce::StringArray::fromTokens (apvts.state.getProperty ("matchEq").toString(), ",", "");
            for (int b = 0; b < nOct; ++b)
                matchGains[(size_t) b].store (b < g.size() ? g[b].getFloatValue() : 0.f);

            const auto rp = apvts.state.getProperty ("refPath").toString();
            if (juce::File::isAbsolutePath (rp) && juce::File (rp).existsAsFile()) loadReference (juce::File (rp));
            undo.clearUndoHistory();
        }
    }
}

juce::AudioProcessorEditor* RavennProcessor::createEditor()
{
    return new RavennEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new RavennProcessor();
}

//==============================================================================
// 2.3b : AUTO LIMIT. Choisit style, attaque, release, lookahead, liens et soft clip selon le
// caractere voulu (clean, punchy, warm, clip, loud) ; la release suit la dynamique mesuree (PLR).
// Une seule etape d'undo. Ne touche ni au gain ni au plafond (c'est le role de l'auto master).
void RavennProcessor::autoLimit()
{
    struct L { int style; float att, rel, look, linkT, linkR, soft; };
    static constexpr L table[5] = {
        { 0,  1.0f, 110.f, 2.0f, 85.f, 60.f,  0.f },   // clean : transparent, transitoires preservees
        { 1,  2.5f,  60.f, 1.0f, 50.f, 50.f, 10.f },   // punchy : attaque lente, le kick passe
        { 10, 1.5f, 160.f, 1.5f, 75.f, 65.f, 20.f },   // warm : harmoniques douces, release longue
        { 4,  0.3f,  30.f, 0.5f, 60.f, 40.f, 60.f },   // clip : agressif, soft clip marque
        { 5,  0.8f,  45.f, 1.5f, 60.f, 50.f, 35.f } }; // loud : moderne, dense
    const int c = juce::jlimit (0, 4, (int) apvts.getRawParameterValue ("limChar")->load());
    const auto& t = table[c];
    // PLR (crete vraie - loudness court terme) : musique tres dynamique -> release plus longue
    const float tp = truePeakDb.load(), st = loudness.shortTerm.load();
    const float plr = (tp > -99.f && st > -99.f) ? tp - st : 9.f;
    const float relScale = juce::jlimit (0.7f, 1.6f, 1.f + (plr - 9.f) / 10.f);
    changesBefore = apvts.copyState();
    undo.beginNewTransaction ("Auto limit");
    setTreeValue ("limOn", 1.f, &undo);
    setTreeValue ("limStyle", (float) t.style, &undo);
    setTreeValue ("limAttack", t.att, &undo);
    setTreeValue ("limRelease", juce::jlimit (1.f, 1000.f, t.rel * relScale), &undo);
    setTreeValue ("limLook", t.look, &undo);
    setTreeValue ("limLinkT", t.linkT, &undo);
    setTreeValue ("limLinkR", t.linkR, &undo);
    setTreeValue ("limSoft", t.soft, &undo);
    setTreeValue ("limTP", 1.f, &undo);
    undo.beginNewTransaction();
    changesAfter = apvts.copyState();
}
