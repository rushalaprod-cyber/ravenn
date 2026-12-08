#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include <eco_skin/eco_skin.h>

#ifdef JucePlugin_VersionString
 #define RAVENN_SKIN_VERSION JucePlugin_VersionString
#else
 #define RAVENN_SKIN_VERSION "dev"
#endif
#include "LayerCache.h"
#include "FloatingPanel.h"

namespace ui
{
    // Langues : EN, FR, DE, JA, ZH, PT, ES, NL (textes source en francais, Lang.cpp)
    juce::String tr (const char* s);
    juce::String trRaw (const char* s);
    juce::String en (const char* s);
    // 2.3 : minuscules partout, accents compris (É -> é, À -> à, Œ -> œ), quel que soit le systeme
    inline juce::String lower (const juce::String& s)
    {
        juce::String out;
        out.preallocateBytes (s.getNumBytesAsUTF8() + 4);
        for (auto p = s.getCharPointer(); ! p.isEmpty();)
        {
            auto c = p.getAndAdvance();
            if (c >= 'A' && c <= 'Z') c += 32;
            else if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
            else if (c == 0x152) c = 0x153;
            else if (c == 0x178) c = 0xFF;
            out += juce::String::charToString (c);
        }
        return out;
    }
    int language();
    void setLanguage (int lang);
    juce::String languageCode();
    juce::StringArray languageNames();
    // Police ALDINE (embarquee dans le plugin) pour tous les textes ; repli systeme si indisponible
    juce::Typeface::Ptr aldineTypeface();
    // 2.3 : lisibilite. Aldine (une seule graisse, epaisse) reste pour les titres et les gros chiffres ;
    // les petits textes (libelles, valeurs, aides) passent dans une police systeme fine et nette.
    inline float uiScale = 1.f;                 // echelle de la fenetre (posee par l'editeur)
    // Ecosysteme hub : police et taille du texte (vide = police de ravenn)
    inline juce::String fontFamily;
    inline float fontScale = 1.f;
    inline juce::Font font (float h, bool bold = false, float kerning = 0.f)
    {
        h *= fontScale;
        if (fontFamily.isNotEmpty())
            return juce::Font (juce::FontOptions (fontFamily, juce::jmax (6.f, h), bold ? juce::Font::bold : juce::Font::plain).withKerningFactor (kerning));
        // 2.4b : Aldine partout (retour demande) ; les petits textes un peu plus petits et un peu espaces
        if (h < 15.5f * uiScale) { h *= 0.93f; kerning = juce::jmax (kerning, 0.04f); }
        if (auto tf = aldineTypeface())
            return juce::Font (juce::FontOptions (tf).withHeight (juce::jmax (6.f, h * 0.98f)).withKerningFactor (kerning * 0.6f));
        return juce::Font (juce::FontOptions (juce::jmax (6.f, h), bold ? juce::Font::bold : juce::Font::plain)
                               .withKerningFactor (kerning));
    }

    // Capitales a empattements, facon inscription gravee (style ASCENSION)
    inline juce::Font serif (float h, bool bold = false, float kerning = 0.12f)
    {
        if (auto tf = aldineTypeface())
            return juce::Font (juce::FontOptions (tf).withHeight (juce::jmax (6.f, h)).withKerningFactor (kerning * 0.55f));
        return juce::Font (juce::FontOptions ("Georgia", juce::jmax (6.f, h), bold ? juce::Font::bold : juce::Font::plain).withKerningFactor (kerning));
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
        int theme = 7;
        juce::Colour accent;          // transparent = couleur du theme
        bool cover = false;
        int knobStyle = 4;            // 0 = titane, 1 = minimal, 2 = neon, 3 = ascension, 4 = venom (defaut 2.2)
        juce::BigInteger hiddenTabs;  // (2.6 : plus utilise, tous les onglets restent visibles)
        float scale = 1.f;
        juce::String bgImage;         // 2.6 : image de fond choisie (chemin), vide = aucune
        juce::StringArray bgHistory;  // 2.6 : images deja utilisees (comme des presets)
        struct Look { juce::String name; int style = 4; juce::Colour accent; bool cover = false; juce::String bgImage; };
        juce::Array<Look> looks;      // 2.6 : combinaisons enregistrees par l utilisateur
        juce::StringArray advPages;   // 2.10 : menus laisses sur leur page "avance" (glue, ds, lim, mb)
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
    // ---- style ASCENSION (marbre, nef en perspective)
    void drawAscensionBackground (juce::Graphics&, juce::Rectangle<float>);
    void drawMarblePanel (juce::Graphics&, juce::Rectangle<float>, juce::Colour accent, float s);
    void drawMarbleKnob (juce::Graphics&, juce::Rectangle<float> bounds, float pos, float zeroPos, float startAngle, float endAngle, const juce::String& valueText);
    void drawHeroHalo (juce::Graphics&, juce::Rectangle<float> knobBounds, float s);   // halo celeste + ailes de marbre
    void drawVenom (juce::Graphics&, juce::Rectangle<float> area, float s);            // matiere noire mouillee
    inline bool asc() { return appearance.knobStyle == 3; }
    // ---- 2.2 VENOM : sobre, noir, un accent ; texte en minuscules
    inline bool venom() { return appearance.knobStyle == 4; }
    // presets VENOM : raven (violet profond, defaut), silver, blood, venom, abyss, ember, gold, ice
    // 2.8 : + toxic, carnage, nebula, petrol (fond legerement teinte par l accent)
    constexpr int numVenomThemes = 12;
    inline juce::Colour venomAccent (int i)
    {
        static const juce::uint32 c[numVenomThemes] = { 0xff8163ea, 0xffdcdce4, 0xffd8333c, 0xff86f25a,
                                                        0xff4a7dff, 0xffff7a3c, 0xffd6b26c, 0xff8fe0ff,
                                                        0xffc8ff2e, 0xffff2d55, 0xffc86bff, 0xff2fe0c0 };
        return juce::Colour (c[juce::jlimit (0, numVenomThemes - 1, i)]);
    }
    inline juce::String vt (const juce::String& s) { return lower (s); }
    // litteraux du code source : UTF-8 (sinon "APRÈS" devient "aprÈs")
    inline juce::String vt (const char* s) { return vt (juce::String::fromUTF8 (s)); }
    void drawVenomKnob (juce::Graphics&, juce::Rectangle<float> bounds, float pos, float zeroPos, float startAngle, float endAngle, juce::Colour accent, float glow = 0.f, float zoom = 1.f);
    void drawVenomPanel (juce::Graphics&, juce::Rectangle<float>, float s);
    void drawVenomBackground (juce::Graphics&, juce::Rectangle<float> area, juce::Point<float> vanishing, float s);
    const juce::Path& ravenVector();   // 2.4b : corbeau vectoriel (trace du tatouage)
    juce::Path rMark();                // 2.4b : logo "(r)"
    void drawTitaniumKnob (juce::Graphics&, juce::Rectangle<float> bounds, float pos, float zeroPos, float startAngle, float endAngle,
                           juce::Colour fill, const juce::String& valueText);
}
class RavennLookAndFeel;
namespace ui
{
    void setActiveLnf (RavennLookAndFeel*);
    void releaseLnf (RavennLookAndFeel*);
    juce::Image cachedTexture (const juce::String& key, std::function<juce::Image()> make);
}

//==============================================================================
class RavennLookAndFeel : public juce::LookAndFeel_V4
{
public:
    RavennLookAndFeel();
    ~RavennLookAndFeel() override { textureCache.clear(); ui::releaseLnf (this); }
    std::map<juce::String, juce::Image> textureCache;   // textures metal (vit avec l'editeur)
    juce::Typeface::Ptr aldine;                          // police Aldine (vit avec l'editeur)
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
    // 2.2 VENOM : textes des listes et menus en minuscules
    void drawLabel (juce::Graphics&, juce::Label&) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive, bool isHighlighted,
                            bool isTicked, bool hasSubMenu, const juce::String& text, const juce::String& shortcutKeyText,
                            const juce::Drawable* icon, const juce::Colour* textColour) override;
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

class NeonKnob : public juce::Component, public eco::Renamable
{
public:
    NeonKnob (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& title,
              juce::Colour c, const juce::String& tip);
    void resized() override;
    void paint (juce::Graphics&) override;
    FineSlider slider;
    void setAccent (juce::Colour c) { colour = c; slider.setColour (juce::Slider::rotarySliderFillColourId, c); repaint(); }
    juce::Colour getAccent() const { return colour; }
    // 2.9 : renommable depuis le hub de l ecosysteme
    juce::String getEcoText() const override { return title; }
    void setEcoText (const juce::String& t) override { title = t; slider.getProperties().set ("title", t); repaint(); }

private:
    juce::String title;
    juce::Colour colour;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    // VENOM : la valeur est ecrite sous le bouton, on la redessine quand elle change
    struct Rep : juce::Slider::Listener { juce::Component* c = nullptr; void sliderValueChanged (juce::Slider*) override { if (c) c->repaint(); } } rep;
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

class Pill : public juce::Component, public eco::Renamable
{
public:
    Pill (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& text,
          juce::Colour c, const juce::String& tip);
    void resized() override { button.setBounds (getLocalBounds()); }
    juce::String getEcoText() const override { return button.getButtonText(); }
    void setEcoText (const juce::String& t) override { button.setButtonText (t); }
    juce::TextButton button;

private:
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> att;
};

// 2.10 : pastille liee a un parametre "choice" : affiche le choix en cours + une fleche ;
// un clic ouvre la liste (le choix en cours est coche). Meme parametre, meme undo qu un Segmented.
class ChoicePill : public juce::Button
{
public:
    ChoicePill (juce::AudioProcessorValueTreeState& s, const juce::String& id, juce::Colour c, const juce::String& tip);
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void clicked() override;
    int getIndex() const noexcept { return index; }
    juce::String currentText() const { return choices[index]; }
    std::function<void (int)> onTestPick;   // tests : remplace le menu (choix direct)
    void pick (int i) { if (attachment) attachment->setValueAsCompleteGesture ((float) i); }
private:
    juce::StringArray choices;
    juce::Colour colour;
    int index = 0;
    std::unique_ptr<juce::ParameterAttachment> attachment;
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
    void timerCallback() override { if (! proc.uiIdle()) repaint(); }   // 2.8 : rien a redessiner en silence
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
    ui::LayerCache gridCache; int quietTicks = 0;   // 2.8 : grille en cache, pas de repaint en silence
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
    // 2.9 : la ligne de plafond se deplace a la souris (vraiment liee a CEILING) ; double-clic dessus = defaut
    void mouseMove (const juce::MouseEvent& e) override { setMouseCursor (nearCeiling (e.position.y) ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragCeil = nearCeiling (e.position.y);
        if (dragCeil) if (auto* pr = ceil()) pr->beginChangeGesture();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragCeil) return;
        if (auto* pr = ceil()) pr->setValueNotifyingHost (pr->convertTo0to1 (juce::jlimit (-12.f, 0.f, dbAt (e.position.y))));
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override { if (dragCeil) if (auto* pr = ceil()) pr->endChangeGesture(); dragCeil = false; }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! nearCeiling (e.position.y)) return;
        if (auto* pr = ceil()) { pr->beginChangeGesture(); pr->setValueNotifyingHost (pr->getDefaultValue()); pr->endChangeGesture(); }
    }
    static constexpr float range = 30.f;  // 0 dB (haut) a -30 dB
    // 2.9 : bande de texte en haut (reduction max, etat), le trace dessous
    juce::Rectangle<float> plotArea() const { auto p = getLocalBounds().toFloat().reduced (4.f); p.removeFromTop (16.f); p.removeFromRight (30.f); return p; }
    float yOf (float db) const { const auto p = plotArea(); return p.getY() + p.getHeight() * juce::jlimit (0.f, 1.f, -db / range); }
    float dbAt (float y) const { const auto p = plotArea(); return -range * (y - p.getY()) / juce::jmax (1.f, p.getHeight()); }

private:
    juce::RangedAudioParameter* ceil() const { return proc.apvts.getParameter ("limCeil"); }
    bool nearCeiling (float y) const { return std::abs (y - yOf (proc.apvts.getRawParameterValue ("limCeil")->load())) < 6.f; }
    bool dragCeil = false;
    void timerCallback() override { if (! proc.uiIdle()) repaint(); }   // 2.8 : rien a redessiner en silence
    void resized() override { gridCache.invalidate(); }
    RavennProcessor& proc;
    ui::LayerCache gridCache;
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
    void timerCallback() override { if (specProc == nullptr || ! specProc->uiIdle()) repaint(); }   // 2.8 : rien a redessiner en silence
    juce::AudioProcessorValueTreeState& st;
    bool bell;
    juce::String a, b, q, gainId;
};

// Vue du de-esser (a la maniere de Pro-DS) : niveau des sifflantes, seuil, reduction
class DeEsserView : public juce::Component, private juce::Timer
{
public:
    explicit DeEsserView (RavennProcessor& p) : proc (p) { startTimerHz (30); setMouseCursor (juce::MouseCursor::UpDownResizeCursor); }
    void paint (juce::Graphics&) override;
    // 2.8 (facon Pro-DS) : on regle le seuil en glissant directement sur l affichage
    // 2.9 : un clic simple ne change plus le seuil (il verrouille le panneau) : le seuil suit le glisser, sans saut
    void mouseDown (const juce::MouseEvent&) override { started = false; if (auto* pr = thr()) startDb = pr->convertFrom0to1 (pr->getValue()); }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        auto* pr = thr(); if (pr == nullptr) return;
        if (! started) { if (e.getDistanceFromDragStart() < 3) return; started = true; pr->beginChangeGesture(); }
        const auto p = getLocalBounds().toFloat().reduced (4.f);
        const float fine = e.mods.isShiftDown() || e.mods.isCtrlDown() ? 0.15f : 1.f;
        const float db = juce::jlimit (-60.f, 0.f, startDb - 60.f * fine * (float) e.getDistanceFromDragStartY() / juce::jmax (1.f, p.getHeight()));
        pr->setValueNotifyingHost (pr->convertTo0to1 (db));
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override { if (started) if (auto* pr = thr()) pr->endChangeGesture(); started = false; }
    void mouseDoubleClick (const juce::MouseEvent&) override
    { if (auto* pr = thr()) { pr->beginChangeGesture(); pr->setValueNotifyingHost (pr->getDefaultValue()); pr->endChangeGesture(); } }
    /** 2.10 : position de la ligne de seuil (coordonnees locales). Elle lit le PARAMETRE threshold,
        jamais une valeur calculee par le traitement : elle et l orbe du menu montrent toujours la meme valeur,
        meme sans signal. (En auto live, le traitement ecrit lui-meme sa valeur dans ce parametre.) */
    float thresholdY() const;
    float thresholdDb() const { return proc.apvts.getRawParameterValue ("dsThr")->load(); }
private:
    // 2.8 : rien a redessiner en silence ; 2.10 : sauf si le seuil (ou auto live) a change
    void timerCallback() override
    {
        const float th = thresholdDb(), au = proc.apvts.getRawParameterValue ("dsAuto")->load();
        const bool changed = th != shownThr || au != shownAuto;
        shownThr = th; shownAuto = au;
        if (changed || ! proc.uiIdle()) repaint();
    }
    juce::RangedAudioParameter* thr() const { return proc.apvts.getParameter ("dsThr"); }
    bool started = false; float startDb = 0.f, shownThr = 1.f, shownAuto = -1.f;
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
    void timerCallback() override { if (proc.apvts.getRawParameterValue ("bypass")->load() < 0.5f && ! proc.uiIdle()) repaint(); }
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

// 2.5b : GLUE ludique : deux gouttes visqueuses que la glue rapproche et fait fusionner ;
// la reduction de gain les ecrase en rythme. Glisser verticalement = quantite de glue.
class GlueMeter : public juce::Component, private juce::Timer
{
public:
    explicit GlueMeter (RavennProcessor& p) : proc (p) { startTimerHz (30); setRepaintsOnMouseActivity (true); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
private:
    void timerCallback() override;
    RavennProcessor& proc;
    void resized() override { gridCache.invalidate(); }
    float needle = 0.f, startVal = 0.f, lastAmt = -1.f;
    // 2.8 : visuel simplifie : historique de la reduction (~6 s), sobre et lisible
    static constexpr int histN = 180;
    std::array<float, histN> hist {};
    int histPos = 0;
    ui::LayerCache gridCache;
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
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {   // 2.6 : la liste defile a la molette quand elle depasse
        scrollY = juce::jlimit (0, maxScroll, scrollY - juce::roundToInt (w.deltaY * 220.f));
        resized(); repaint();
    }
    void refresh();
    std::function<void()> onClose, onSave, onImport, onExport;
    void syncSelection();

private:
    void rebuildTiles();
    RavennProcessor& proc;
    juce::TextEditor search;
    juce::TextButton closeBtn, saveBtn { "SAVE" }, importBtn { "IMPORT" }, folderBtn, exportBtn { "EXPORT" };
    juce::OwnedArray<juce::TextButton> catBtns, tiles;
    juce::String category { "all" };
    juce::Rectangle<int> panel, tileArea;
    int scrollY = 0, maxScroll = 0;
};

//==============================================================================
// 2.3 : multibande a bandes libres (facon Pro-MB) : grand spectre + bandes deplacables,
// un seul panneau de reglages pour la bande selectionnee
// 2.8 : champ de valeur compact (facon Pro-MB) : nom + valeur, glisser haut/bas pour regler
// (Maj = fin), molette, double-clic = valeur par defaut. Remplace les gros potards.
class ValueField : public juce::Component, public juce::SettableTooltipClient
{
public:
    ValueField (juce::AudioProcessorValueTreeState& s, const juce::String& id, const juce::String& name, juce::Colour c, const juce::String& tip)
        : title (name), colour (c)
    {
        getProperties().set ("title", name);   // aide en bas (VHS)
        setComponentID (id);                   // Ecosysteme : identifiant stable pour le hub
        setName (name);
        param = s.getParameter (id);
        setTooltip (tip);
        if (param != nullptr)
            att = std::make_unique<juce::ParameterAttachment> (*param, [this] (float) { repaint(); }, s.undoManager);
        if (att) att->sendInitialUpdate();
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    }
    void paint (juce::Graphics& g) override
    {
        if (param == nullptr) return;
        auto r = getLocalBounds().toFloat().reduced (1.f);
        const float v = param->getValue();
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (r, 3.f);
        g.setColour (colour.withAlpha (0.22f));
        g.fillRoundedRectangle (r.withWidth (juce::jmax (2.f, r.getWidth() * v)), 3.f);
        g.setColour (colour.withAlpha (hover || dragging ? 0.9f : 0.4f));
        g.drawRoundedRectangle (r, 3.f, 1.f);
        auto t = r.reduced (6.f, 0.f);
        g.setFont (juce::Font (juce::FontOptions (juce::jmin (11.f, r.getHeight() * 0.5f), juce::Font::bold)));
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.drawText (title.toUpperCase(), t, juce::Justification::centredLeft);
        g.setColour (juce::Colours::white.withAlpha (0.95f));
        g.drawText (param->getCurrentValueAsText(), t, juce::Justification::centredRight);
    }
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = false; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (att == nullptr) return;
        dragging = true; start = param->getValue(); lastY = e.position.y;
        att->beginGesture();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (att == nullptr) return;
        const float sens = e.mods.isShiftDown() || e.mods.isCtrlDown() ? 0.0008f : 0.005f;
        start = juce::jlimit (0.f, 1.f, start + (lastY - e.position.y) * sens);
        lastY = e.position.y;
        att->setValueAsPartOfGesture (param->convertFrom0to1 (start));
    }
    void mouseUp (const juce::MouseEvent&) override { if (att) att->endGesture(); dragging = false; repaint(); }
    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (att) att->setValueAsCompleteGesture (param->convertFrom0to1 (param->getDefaultValue()));
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (att == nullptr) return;
        const float step = (e.mods.isShiftDown() ? 0.002f : 0.02f) * (w.deltaY > 0 ? 1.f : -1.f);
        att->setValueAsCompleteGesture (param->convertFrom0to1 (juce::jlimit (0.f, 1.f, param->getValue() + step)));
    }
private:
    juce::RangedAudioParameter* param = nullptr;
    std::unique_ptr<juce::ParameterAttachment> att;
    juce::String title;
    juce::Colour colour;
    float start = 0.f, lastY = 0.f;
    bool hover = false, dragging = false;
};

class ProMbView : public juce::Component, private juce::Timer
{
public:
    explicit ProMbView (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    juce::TextButton* learnBtn = nullptr;   // bouton AUTO de l'editeur (pose dans le panneau)
    juce::TextButton* resetBtn = nullptr;
    // 2.9 : panneau flottant de la bande selectionnee (pres de son point) + barre globale compacte
    venom::FloatingPanel bandPanel { "bande" };
    std::function<void()> onControlsRebuilt;   // l editeur redeclare les controles de la bande au hub
    std::function<void()> onRelayout;          // l editeur refait sa mise en page (puis skin.applyLayout())
    void setFloatingStyle (venom::FloatingStyle st) { bandPanel.setStyle (std::move (st)); }
    /** controles a declarer au hub : (composant, id stable, groupe) */
    std::vector<std::pair<juce::Component*, juce::String>> bandControls();
    std::vector<std::pair<juce::Component*, juce::String>> globalControls();
    int getSelected() const noexcept { return selected; }
    juce::Point<float> nodePosition (int b) const { return nodePos (b); }   // tests
    juce::Rectangle<float> graphArea() const { return graph; }
    void selectBand (int b, bool openLocked);   // tests et clavier
private:
    void layoutPanel();
    void requestRelayout();
    juce::String bandTitle() const;
    bool pressHandled = false; int pressNode = -1; bool pressMoved = false; juce::Point<float> pressPos;
    void timerCallback() override;
    void rebuild();                     // controles de la bande selectionnee
    float get (const char* base, int b) const;
    void set (const char* base, int b, float v, bool gesture);
    juce::RangedAudioParameter* prm (const char* base, int b) const;
    float xOf (float f) const; float fOf (float x) const; float yThr (float db) const; float thrOf (float y) const; float yGain (float db) const;
    int nodeAt (juce::Point<float> p) const;
    int bandAt (juce::Point<float> p) const;
    juce::Point<float> nodePos (int b) const;
    juce::Point<float> handlePos (int b) const;
    int handleAt (juce::Point<float> p) const;
    juce::Colour bandColour (int b) const;
    float bandResponseDb (int b, float f) const;

    RavennProcessor& proc;
    juce::Rectangle<float> graph;
    juce::Rectangle<int> panel;
    int selected = 0, dragging = -1, hover = -1;
    std::array<float, 8> grDisp {};
    ui::LayerCache gridCache; int quietTicks = 0; double lastParamHash = 0;   // 2.8
    juce::dsp::FFT fft { 12 };
    std::vector<float> fftBuf, window, specDb;
    juce::OwnedArray<NeonKnob> knobs;     // 2.9 : potards orbe dans le panneau flottant
    juce::Rectangle<int> globalBar;
    std::unique_ptr<Segmented> mode, stereoSeg;
    juce::OwnedArray<Pill> pills;
    bool dragThr = false, dragFreqOnly = false;
    int hoverHandle = -1;
    juce::TextButton removeBtn, bypassBtn;
    Pill onPill, autoPill;
    NeonKnob mixKnob;
};

//==============================================================================
// 2.2 VENOM : orbe de liquide noir laque (INTENSITY). Rendu CPU leger : petite image
// recalculee a 30 i/s (texture de bruit precalculee), agrandie au dessin. Gouttes qui
// coulent avec l'intensite, gouttes qui se detachent quand elle est tres haute.
class OrbView : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit OrbView (RavennProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override { img = {}; }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    // 2.5b : seul le disque et son anneau captent la souris (le bouton LINK a cote reste cliquable)
    bool hitTest (int x, int y) override
    {
        const auto oa = orbArea();
        return juce::Point<float> ((float) x, (float) y).getDistanceFrom (oa.getCentre()) < oa.getWidth() * 0.5f * 1.28f;
    }
    juce::Rectangle<float> orbArea() const;
    void triggerFlash() { flash = 1.f; }   // moment fort : auto master fini, preset, A/B
    std::function<void (float)> onValue;   // 2.4b : mode link (macro)
private:
    void timerCallback() override;
    void render();
    float value() const;
    RavennProcessor& proc;
    juce::ParameterAttachment att;
    float val = 0.5f, dragStart = 0.f, level = 0.f, t = 0.f, flash = 0.f, pxScale = 1.f, idleVal = -1.f;   // 2.8 : idleVal = valeur deja dessinee en silence
    bool dragging = false;
    std::vector<float> sdfLo, colLo;     // calcul basse resolution (distance, couleur)
    std::vector<float> noise;            // 128 x 128, periodique
    juce::Image img;
};

//==============================================================================
#include "AppearancePanel.h"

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
    // 2.9 (tests) : panneau flottant d une page (3 limiteur, 5 multibande, 6 de-esser, 8 glue)
    venom::FloatingPanel* floatingPanel (int pg)
    {
        switch (pg) { case 3: return &limPanel; case 5: return &pmbView.bandPanel; case 6: return &dsPanel; case 8: return &gluePanel; default: return nullptr; }
    }
    ProMbView& proMb() { return pmbView; }
    juce::Component* floatingTrigger (int pg)
    {
        switch (pg) { case 3: return &limView; case 5: return &pmbView; case 6: return &dsView; case 8: return &glueMeter; default: return nullptr; }
    }
    // 2.10 (tests) : pastille "reglages" d une page, caractere d auto limit, vue du de-esser, commandes a ne jamais couvrir
    juce::TextButton* settingsButton (int pg) { switch (pg) { case 3: return &limSetBtn; case 6: return &dsSetBtn; case 8: return &glueSetBtn; default: return nullptr; } }
    ChoicePill* limCharacter() { return limCharPill.get(); }
    void testTimerTick() { timerCallback(); }
    DeEsserView& deEsserView() { return dsView; }
    LimiterView& limiterView() { return limView; }
    std::vector<juce::Component*> essentialControls (int pg)
    {
        switch (pg) { case 3: return { &limGain, &limCeil, &limOn, &limTP, &autoLimitBtn, limCharPill.get(), &limSetBtn };
                      case 6: return { &dsOn, &dsListen, &dsLearnBtn, &dsSetBtn };
                      case 8: return { &glueAmtK, &glueMix, &glueSetBtn };
                      default: return {}; }
    }
    void showAppearance() { appearancePanel.refresh(); appearancePanel.setVisible (true); appearancePanel.toFront (false); }
    void closeOverlays() { appearancePanel.setVisible (false); stemDialog.setVisible (false); changes.setVisible (false); browser.setVisible (false); }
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

    NeonKnob mouth, mask, depth, analog, in, clip, out, tilt, lowShelf, air,
             width, monoFreq, mix, ott, ottTime, punch, ottXLo, ottXHi, ottLow, ottMid,
             ottHigh, satXLo, satXHi, satMix, satDrive1, satDrive2, satDrive3, charAmt, charWow, charNoise,
             airMid, airHigh, voice, voiceFreq, depth3d, space, spaceSize, scDepth, refMatch, fatten,
             fatColor, imgLow, imgMid, imgHigh, stabilize, voiceFocus, lowCut, highCut, clipKnee, spaceLow,
             depth3dFreq, specRes, specSpeed, clipXLo, clipXHi, voiceQ, depth3dHi, depth3dQ, glueThr, glueMakeup;
    // 2.9 : de-esser, limiteur, glue : potards orbe dans des panneaux flottants (avant : champs coulissants)
    NeonKnob dsFreq, dsFreqHi, dsThr, dsRange, limGain, limCeil, limLook, limAttack, limRelease, limLinkT, limLinkR, limSoft, glueMix;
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
    NeonKnob dsLook, dsLink;            // 2.8 : de-esser facon Pro-DS
    ChoiceBox dsMode, dsBand;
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
    AppearancePanel appearancePanel;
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
    Pill liquidOn;
    NeonKnob liquidAmt;
    Pill safeGain;

    // 2.8.1 : plus de zoom au survol (potards et boutons gardent leur taille) ; etiquette "a propos"

    struct AboutBox : juce::Component
    {
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override { setVisible (false); }
    } about;
    void mouseDown (const juce::MouseEvent&) override;
    void moment();                        // flash de l'orbe + leger fondu de la page
    void fadePage (float fromAlpha, int ms);
    int lastAmState = -1;

    // ---- 2.2 VENOM : page d'accueil (page 9) : orbe INTENSITY + essentiels + forme d'onde
    OrbView orb;
    NeonKnob homeTalon, homeWings, homeGlue, homeKick;
    ClipWave homeWave;
    Pill linkPill;                        // 2.4b : INTENSITY en macro
    ProMbView pmbView;
    Segmented limCharSeg;                // 2.3b : caractere de l auto limit
    NeonKnob glueAmtK;                     // 2.4b : quantite de glue (page GLUE)
    // 2.9 : panneaux de reglages flottants (au survol du visualiseur, verrouilles au clic)
    venom::FloatingPanel gluePanel { "glue" }, dsPanel { "de-esser" }, limPanel { "limiteur" };
    void setupFloatingPanels();
    // 2.10 : pastilles "reglages" (seule facon d ouvrir les menus glue, de-esser, limiteur) + caractere d auto limit
    juce::TextButton glueSetBtn, dsSetBtn, limSetBtn;
    std::unique_ptr<ChoicePill> limCharPill;
    void rememberAdvanced (const juce::String& key, bool adv);
    void registerFloatingSkins (const std::function<juce::String (juce::Component&, int)>& idFor,
                                const std::function<int (juce::Component&)>& flagsFor,
                                const std::function<juce::String (int)>& tabName);
    venom::FloatingStyle floatingStyle() const;
    juce::TextButton autoLimitBtn;
    static constexpr int homePage = 9;

    std::vector<Panel> panels;
    std::vector<std::pair<juce::Component*, int>> pageOf;
    juce::Rectangle<int> header, logoArea, tabArea, refInfoArea, scInfoArea, dsInfoArea;
    juce::Image background, ravenImg, ravenCrisp, coverImg, ravenSoft, userBg;
    juce::String userBgPath;
    void drawUserBackground (juce::Graphics&, int w, int h);
    juce::String shownPreset, refText, scText;
    int shownAB = -1, page = 0, bgPage = -1;
    float bgScale = 0.f;
    bool shownBypass = false;
    float dsGrDisp = 0.f;
    bool dropHover = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RavennEditor)
};
