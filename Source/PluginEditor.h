#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include <eco_skin/eco_skin.h>

#ifdef JucePlugin_VersionString
 #define RAVENN_SKIN_VERSION JucePlugin_VersionString
#else
 #define RAVENN_SKIN_VERSION "dev"
#endif

namespace ui
{
    // Langues : EN, FR, DE, JA, ZH, PT, ES, NL (textes source en francais, Lang.cpp)
    juce::String tr (const char* s);
    int language();
    void setLanguage (int lang);
    juce::String languageCode();
    juce::StringArray languageNames();
    // Ecosysteme hub : police et taille du texte
    inline juce::String fontFamily;   // vide = police systeme
    inline float fontScale = 1.f;
    inline juce::Font font (float h, bool bold = false, float kerning = 0.f)
    {
        const auto size = juce::jmax (6.f, h * fontScale);
        const int style = bold ? juce::Font::bold : juce::Font::plain;
        auto opts = fontFamily.isEmpty() ? juce::FontOptions (size, style) : juce::FontOptions (fontFamily, size, style);
        return juce::Font (opts.withKerningFactor (kerning));
    }

    // Palette sombre : noir, blanc, nuances de bleu (acier / glace / nuit)
    inline juce::Colour bg      { 0xff030406 };
    inline juce::Colour panel   { 0xff07090d };
    inline juce::Colour edge    { 0xff1d2733 };
    inline juce::Colour track   { 0xff121821 };
    inline juce::Colour text    { 0xffe9eef3 };
    inline juce::Colour dim     { 0xff738191 };
    inline juce::Colour violet  { 0xff3d7bff };   // bleu electrique
    inline juce::Colour cyan    { 0xff9ccfff };   // glace
    inline juce::Colour pink    { 0xff6f93c4 };   // acier bleute
    inline juce::Colour red     { 0xfff4f7fb };   // blanc os
    inline juce::Colour amber   { 0xffc9d6e3 };   // argent
    inline juce::Colour green   { 0xff5fb4ff };   // bleu clair
    inline juce::Colour blue    { 0xff2f5fd0 };   // bleu nuit

    // Image floutee (pour ne garder que les teintes de la cover)
    juce::Image blurred (const juce::Image& src, int w, int h, int smallSize = 40);

    // ---- Apparence (1.9) : theme, accent, fond, style des potards, onglets masques, taille
    struct Appearance
    {
        int theme = 0;
        juce::Colour accent;          // transparent = couleur du theme
        bool cover = true;
        int knobStyle = 0;            // 0 = neon, 1 = minimal
        juce::BigInteger hiddenTabs;  // bit = page masquee
        float scale = 1.f;
    };
    inline Appearance appearance;
    juce::StringArray themeNames();
    void applyTheme();                // applique appearance.theme / accent aux couleurs ui::
    inline std::function<void()> afterTheme; // Ecosysteme : couleurs du hub, appliquees par-dessus le theme
    void loadAppearance();
    void saveAppearance();

    // ---- 2.0 : matieres titane / obsidienne
    void drawMetalPanel (juce::Graphics&, juce::Rectangle<float>, juce::Colour accent, float s);
    void drawChassis (juce::Graphics&, juce::Rectangle<float>);
    void drawTitaniumKnob (juce::Graphics&, juce::Rectangle<float> bounds, float pos, float zeroPos, float startAngle, float endAngle,
                           juce::Colour fill, const juce::String& valueText);
}
class RavennLookAndFeel;
namespace ui
{
    void setActiveLnf (RavennLookAndFeel*);
    juce::Image cachedTexture (const juce::String& key, std::function<juce::Image()> make);
}

//==============================================================================
class RavennLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RavennLookAndFeel();
    ~RavennLookAndFeel() override { textureCache.clear(); ui::setActiveLnf (nullptr); }
    std::map<juce::String, juce::Image> textureCache;   // textures metal (vit avec l'editeur)
    void applyColours();
    void drawCornerResizer (juce::Graphics&, int w, int h, bool isMouseOver, bool isMouseDragging) override;
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool hover, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool hover, bool down) override;
    void drawComboBox (juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont (juce::Label&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
};

//==============================================================================
// Potard precis : Ctrl ou Shift + glisser = reglage fin, clic droit = taper une valeur
class FineSlider : public juce::Slider
{
public:
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override
    {
        setMouseDragSensitivity (e.mods.isShiftDown() || e.mods.isCtrlDown() || e.mods.isCommandDown() ? 1600 : 220);
        juce::Slider::mouseDrag (e);
    }
};

class NeonKnob : public juce::Component
{
public:
    NeonKnob (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& title,
              juce::Colour c, const juce::String& tip);
    void resized() override;
    void paint (juce::Graphics&) override;
    FineSlider slider;
    void setAccent (juce::Colour c) { colour = c; slider.setColour (juce::Slider::rotarySliderFillColourId, c); repaint(); }
    juce::Colour getAccent() const { return colour; }

private:
    juce::String title;
    juce::Colour colour;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
};

class Segmented : public juce::Component
{
public:
    Segmented (juce::AudioProcessorValueTreeState& s, const juce::String& id, juce::Colour c,
               const juce::String& tip, juce::StringArray labels = {});
    void resized() override;
    void setColumns (int c) { columns = c; resized(); }

private:
    juce::OwnedArray<juce::TextButton> buttons;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    int columns = 0;
};

class Pill : public juce::Component
{
public:
    Pill (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& text,
          juce::Colour c, const juce::String& tip);
    void resized() override { button.setBounds (getLocalBounds()); }
    juce::TextButton button;

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> att;
};

// Liste deroulante liee a un parametre "choice"
class ChoiceBox : public juce::Component
{
public:
    ChoiceBox (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& tip);
    void resized() override { box.setBounds (getLocalBounds()); }
    juce::ComboBox box;

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> att;
};

//==============================================================================
class Scope : public juce::Component, private juce::Timer
{
public:
    explicit Scope (RavennProcessor& p) : proc (p) { startTimerHz (40); }
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override { repaint(); }
    RavennProcessor& proc;
};

// Analyseur de spectre : entree (trait), sortie (rempli), reference (pointilles),
// echelle en dB a droite qui suit le niveau du morceau
class Spectrum : public juce::Component, private juce::Timer
{
public:
    explicit Spectrum (RavennProcessor& p);
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    void analyse (const std::array<float, RavennProcessor::specSize>& src, int w0, std::vector<float>& out);
    float binDb (const std::vector<float>& d, float f, double fs) const;
    RavennProcessor& proc;
    static constexpr int order = 12, fftSize = 1 << order;
    juce::dsp::FFT fft { order };
    std::vector<float> work, window, dbIn, dbOut;
    float viewTop = 0.f;
    bool inSilent = true, outSilent = true;
    juce::Image backdrop, coverSrc;   // pas d'Image statique : detruite apres Direct2D = crash a la fermeture
    int dragKind = 0, dragIdx = -1;
    float xOfF (float f) const;
    float fOfX (float x) const;
    float thrY (float t) const;
    float rangeY (float r) const;
    juce::Point<float> bandNode (int b) const;
    juce::Point<float> dynNode (int f) const;
    int hitTest (juce::Point<float> p, int& idx) const;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    juce::Rectangle<float> plotArea;
public:
    bool showBands = false;   // onglet MULTIBAND : edition directe sur le spectre
    const std::array<float, 4>* mbGr = nullptr;   // reduction lissee, fournie par la page MULTIBAND
    int selectedBand = -1;
};

// Vectorscope : image stereo (Lissajous M/S) + correlation
class StereoView : public juce::Component, private juce::Timer
{
public:
    explicit StereoView (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    void paint2D (juce::Graphics&, juce::Rectangle<float>, float s);
    void paintCloud (juce::Graphics&, juce::Rectangle<float>, float s);
    void paintWaterfall (juce::Graphics&, juce::Rectangle<float>, float s);
    RavennProcessor& proc;
    float corrDisp = 1.f, widthDisp = 0.f;
    int mode = 0;                       // 0 = 2D, 1 = nuage 3D, 2 = cascade 3D
    float yaw = 0.6f, pitch = 0.35f, autoSpin = 0.f;
    juce::OwnedArray<juce::TextButton> modeBtns;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<std::array<float, 48>> history;      // cascade : niveau par bande
    std::vector<std::array<float, 48>> widthHist;    // cascade : largeur par bande
};

// Vue du limiteur : crete avant limitation, reduction de gain, plafond
class LimiterView : public juce::Component, private juce::Timer
{
public:
    explicit LimiterView (RavennProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override { repaint(); }
    RavennProcessor& proc;
};

class MeterColumn : public juce::Component, private juce::Timer
{
public:
    explicit MeterColumn (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    RavennProcessor& proc;
    juce::TextButton resetBtn;
    float grDisp = 0.f, limDisp = 0.f, inDisp = -100.f, outDisp = -100.f, inHold = -100.f, outHold = -100.f;
    int inHoldT = 0, outHoldT = 0;
    float lufsM = -100.f, lufsS = -100.f, lufsI = -100.f, lufsL = -100.f, tp = -100.f, agc = 0.f, clipEff = 0.f, plrDisp = 0.f;
};

class AutoMasterPanel : public juce::Component, private juce::Timer
{
public:
    AutoMasterPanel (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    RavennProcessor& proc;
    juce::TextButton goBtn, stemBtn, changesBtn;
    ChoiceBox target;
public:
    std::function<void()> onStem, onChanges;
private:
    juce::String status;
    float progress = 0.f, pulse = 0.f;
};

//==============================================================================
// Onglet MULTIBAND : compresseur 4 bandes + EQ dynamique 2 bandes
class MultibandPage : public juce::Component, private juce::Timer
{
public:
    explicit MultibandPage (RavennProcessor& p);
    Segmented slope;   // pente des crossovers
    juce::Rectangle<int> autoSlot;   // place du bouton AUTO (pose par l'editeur)
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    NeonKnob* knob (const juce::String& id, const juce::String& title, juce::Colour c, const juce::String& tip);
    RavennProcessor& proc;
    juce::OwnedArray<NeonKnob> knobs;
    juce::OwnedArray<Pill> pills;
    std::array<NeonKnob*, 4> thr {}, ratio {}, att {}, rel {}, gain {};
    std::array<Pill*, 4> solo {}, byp {};
    std::array<NeonKnob*, 3> xo {};
    NeonKnob *knee = nullptr, *mix = nullptr;
    std::array<NeonKnob*, 2> dFreq {}, dQ {}, dThr {}, dRange {};
    Pill* onPill = nullptr;
    Pill* autoPill = nullptr;
    std::array<juce::Rectangle<int>, 4> meterArea;
    std::array<juce::Rectangle<int>, 2> dynArea;
    juce::Rectangle<int> mbPanel, dynPanel;
public:
    std::array<float, 4> grDisp {};
    const int* selBand = nullptr;
    int lastSel = -2;
};

//==============================================================================
// Petite vue de frequences : une cloche (voix) ou une plage (3D) sur 20 Hz - 20 kHz
class FreqRangeView : public juce::Component, private juce::Timer
{
public:
    // mode cloche : centre / Q / gain ; mode plage : bas / haut / Q
    FreqRangeView (juce::AudioProcessorValueTreeState& s, bool bellMode, juce::String idA, juce::String idB, juce::String idQ, juce::String idGain = {})
        : st (s), bell (bellMode), a (idA), b (idB), q (idQ), gainId (idGain) { startTimerHz (15); }
    void paint (juce::Graphics&) override;
    RavennProcessor* specProc = nullptr;     // 1.9 : spectre du centre (Mid) en fond
    void drawLiveSpectrum (juce::Graphics& g, juce::Rectangle<float> p);
    std::vector<float> specSmooth;
private:
    void timerCallback() override { repaint(); }
    juce::AudioProcessorValueTreeState& st;
    bool bell;
    juce::String a, b, q, gainId;
};

// Vue du de-esser (a la maniere de Pro-DS) : niveau des sifflantes, seuil, reduction
class DeEsserView : public juce::Component, private juce::Timer
{
public:
    explicit DeEsserView (RavennProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override { repaint(); }
    RavennProcessor& proc;
};

// Jauge du clipper : aiguille de reduction, maintien de crete, activite
class ClipGauge : public juce::Component, private juce::Timer
{
public:
    explicit ClipGauge (RavennProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override;
    RavennProcessor& proc;
    float needle = 0.f, hold = 0.f; int holdT = 0;
};

// Volume de sortie (OUT) : barre horizontale toujours visible
class OutFader : public juce::Component
{
public:
    OutFader (juce::AudioProcessorValueTreeState& s);
    void paint (juce::Graphics&) override;
    void resized() override { slider.setBounds (getLocalBounds()); }
    FineSlider slider;
private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
};

// Waveform du clipper : avant (acier), apres (glace), crete coupee (blanc), plafond 0 dBFS
class ClipWave : public juce::Component, private juce::Timer
{
public:
    explicit ClipWave (RavennProcessor& p) : proc (p) { startTimerHz (40); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override { repaint(); }
    RavennProcessor& proc;
};

// THE MASK : ouverture du Side en cours + garde mono
class MaskMeter : public juce::Component, private juce::Timer
{
public:
    explicit MaskMeter (RavennProcessor& p) : proc (p) { startTimerHz (20); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override { lift += 0.3f * (proc.maskLiftDb.load() - lift); repaint(); }
    RavennProcessor& proc;
    float lift = 0.f;
};

// VU a aiguille du GLUE
class GlueMeter : public juce::Component, private juce::Timer
{
public:
    explicit GlueMeter (RavennProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override;
    RavennProcessor& proc;
    float needle = 0.f;
};

// Ecran VHS : informations sur le reglage survole
class VhsInfo : public juce::Component, private juce::Timer
{
public:
    VhsInfo() { startTimerHz (12); }
    void paint (juce::Graphics&) override;
    void resized() override { langBtn.setBounds (getLocalBounds().removeFromRight (juce::jmax (90, getWidth() / 11)).reduced (6, 10)); }
    void show (const juce::String& title, const juce::String& value, const juce::String& text);
    juce::TextButton langBtn;
private:
    void timerCallback() override { ++frame; repaint(); }
    juce::String title, value, text;
    int frame = 0;
};

// Fenetre AUTO STEM : on demande avant d'agir
class StemDialog : public juce::Component
{
public:
    explicit StemDialog (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    std::function<void()> onClose;
private:
    RavennProcessor& proc;
    juce::OwnedArray<juce::TextButton> typeBtns, styleBtns, intBtns;
    juce::TextButton goBtn, cancelBtn;
    int type = 0, style = 0, intensity = 1;
    juce::Rectangle<int> panel;
    void select (juce::OwnedArray<juce::TextButton>& arr, int idx);
};

// Liste de ce que l'auto a change (avant -> apres)
class ChangesOverlay : public juce::Component
{
public:
    explicit ChangesOverlay (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();
    std::function<void()> onClose, onSave;
private:
    RavennProcessor& proc;
    juce::TextButton closeBtn, saveBtn;
    juce::Viewport view;
    struct List : juce::Component { std::vector<RavennProcessor::Change> items; void paint (juce::Graphics&) override; } list;
    juce::Rectangle<int> panel;
};

//==============================================================================
// Page des presets (s'ouvre / se ferme) : categories, recherche, tuiles
class PresetBrowser : public juce::Component
{
public:
    explicit PresetBrowser (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();
    std::function<void()> onClose, onSave, onImport, onExport;
    void syncSelection();

private:
    void rebuildTiles();
    RavennProcessor& proc;
    juce::TextEditor search;
    juce::TextButton closeBtn, saveBtn { "SAVE" }, importBtn { "IMPORT" }, folderBtn, exportBtn { "EXPORT" };
    juce::OwnedArray<juce::TextButton> catBtns, tiles;
    juce::String category { "TOUS" };
    juce::Rectangle<int> panel, tileArea;
};

//==============================================================================
class RavennEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit RavennEditor (RavennProcessor&);
    ~RavennEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void setPage (int page);
    void mouseMove (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent& e) override { mouseMove (e); }
    void showOverlay (juce::Component& c);
    void showPresetBrowser (bool show) { browser.refresh(); browser.setVisible (show); browser.toFront (false); }
    void selectBand (int b) { spectrum.selectedBand = b; }
    void showTestOverlay (int which)  // 0 = stem dialog, 1 = changements (captures de test)
    {
        browser.setVisible (false);
        if (which == 0) showOverlay (stemDialog); else { changes.refresh(); showOverlay (changes); }
    }

    // glisser-deposer d'un morceau de reference
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dropHover = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    void timerCallback() override;
    void refreshPresets();
    void savePreset();
    void importPresets();
    void importReference();
    void buildBackground (float pxScale);
    void place (juce::Component& c, int page);

    struct Panel
    {
        juce::String title;
        juce::Colour colour;
        int page = 0;
        juce::Rectangle<int> area;
        juce::String help;   // texte d'aide dessine en bas du panneau
    };

    RavennProcessor& proc;
    RavennLookAndFeel lnf;

    NeonKnob mouth, mask, depth, analog, in, clip, out, tilt, lowShelf, air, width, monoFreq, mix,
             ott, ottTime, punch, ottXLo, ottXHi, ottLow, ottMid, ottHigh,
             limGain, limCeil, limLook, limAttack, limRelease, limLinkT, limLinkR, limSoft,
             satXLo, satXHi, satMix, satDrive1, satDrive2, satDrive3,
             charAmt, charWow, charNoise, airMid, airHigh, voice, voiceFreq,
             depth3d, space, spaceSize, scDepth, refMatch,
             fatten, fatColor, imgLow, imgMid, imgHigh, stabilize, voiceFocus,
             lowCut, highCut, clipKnee, spaceLow, depth3dFreq, dsFreq, dsThr, dsRange, specRes, specSpeed,
             clipXLo, clipXHi, dsFreqHi, voiceQ, depth3dHi, depth3dQ, glueThr, glueMakeup, glueMix;
    Segmented maskBand, clipShape, clipBand, eqPos, os, dither;
    Pill link, monoBass, delta, autoGain, noLatency, bypass, body, limOn, limTP, limUnity, clipMS, dsListen, specCut, dsAuto, glueOn;
    Segmented glueRatio, glueAtt, glueRel, glueHpf;
    juce::ComboBox voicePresetBox, d3PresetBox;
    ChoiceBox limStyle, satStyle1, satStyle2, satStyle3, charType, specTarget;
    juce::OwnedArray<juce::TextButton> slotBtns;

    juce::ComboBox presetBox;
    juce::TextButton prevBtn { "<" }, nextBtn { ">" }, saveBtn, folderBtn, importBtn, abBtn, copyBtn,
                     undoBtn, redoBtn, resetBtn, refImportBtn, refClearBtn;
    juce::OwnedArray<juce::TextButton> tabs;
    std::unique_ptr<juce::FileChooser> chooser;

    Spectrum spectrum;
    StereoView stereoView;
    LimiterView limView;
    Scope scope;
    MeterColumn meters;
    AutoMasterPanel autoMaster;
    MultibandPage mbPage;
    PresetBrowser browser;
    FreqRangeView voiceView, d3View;
    DeEsserView dsView;
    ClipGauge clipGauge;
    GlueMeter glueMeter;
    VhsInfo vhs;
    StemDialog stemDialog;
    ChangesOverlay changes;
    juce::TextButton matchRefBtn, changesRefBtn;
    juce::TextButton presetNameBtn;

    // ---- 1.8
    NeonKnob imgX1, imgX2, kick;
    Segmented satSlope, clipSlope, imgSlope;
    Pill glueAuto, dsOn;
    juce::TextButton autoInBtn, dsLearnBtn, voiceResetBtn, voiceSaveBtn;
    ClipWave clipWave;
    MaskMeter maskMeter;
    struct UserVoice { juce::String name; float f, q, g, focus; };
    std::vector<UserVoice> userVoices;
    void loadUserVoices();
    void saveUserVoices();
    void rebuildVoiceBox();
    int lastAiState = -1, lastDsLearn = -1;

    // ---- 1.9
    NeonKnob clipMSAmt, postClip;
    Segmented widthMode, punchMode;
    OutFader outFader;
    juce::TextButton appearanceBtn, mbAutoBtn, mbResetBtn;
    juce::OwnedArray<juce::TextButton> sectionResets;
    void resetSection (const juce::String& panelTitle);
    void showAppearanceMenu();
    void applyAppearance();
    void setupSkin();
    eco::Skin skin { "ravenn", "ravenn", RAVENN_SKIN_VERSION }; // Ecosysteme hub : look + disposition
    int lastWidthMode = -1, lastMbLearn = -1;

    // ---- 2.0 : rack analogique 3 slots
    ChoiceBox charType2b, charType3b;
    NeonKnob charAmt2k, charAmt3k;

    std::vector<Panel> panels;
    std::vector<std::pair<juce::Component*, int>> pageOf;
    juce::Rectangle<int> header, logoArea, tabArea, refInfoArea, scInfoArea, dsInfoArea;
    juce::Image background, ravenImg, ravenCrisp, coverImg;
    juce::String shownPreset, refText, scText;
    int shownAB = -1, page = 0, bgPage = -1;
    float bgScale = 0.f;
    bool shownBypass = false;
    float dsGrDisp = 0.f;
    bool dropHover = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RavennEditor)
};
