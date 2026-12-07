#pragma once
// ravenn 2.6 : panneau APPEARANCE (remplace le menu deroulant)
//  - presets : vignettes (looks d usine + looks enregistres), un clic = applique, clic droit = supprimer
//  - trois choix independants : couleur, style, fond (aucun, cover, images importees + historique)
//  - taille de la fenetre
// Inclus depuis PluginEditor.h (apres le namespace ui).
#include <functional>
#include <map>

class AppearancePanel : public juce::Component
{
public:
    std::function<void()> onApply;          // appliquer l apparence (couleurs, fond)
    std::function<void (float)> onScale;    // nouvelle taille de fenetre
    std::function<void()> onClose;

    AppearancePanel() { setWantsKeyboardFocus (false); }

    void refresh() { rebuild(); repaint(); }

    void paint (juce::Graphics& g) override
    {
        using namespace juce;
        const float s = (float) getWidth() / 1000.f;
        g.fillAll (Colours::black.withAlpha (0.82f));
        auto card = cardArea();
        g.setColour (Colour (0xff0b0b0e));
        g.fillRoundedRectangle (card, 14.f * s);
        g.setColour (ui::violet.withAlpha (0.45f));
        g.drawRoundedRectangle (card.reduced (0.5f), 14.f * s, 1.f);
        g.setColour (ui::text);
        g.setFont (ui::font (20.f * s, true));
        g.drawText ("appearance", card.reduced (22.f * s, 14.f * s).removeFromTop (28.f * s), Justification::centredLeft);
        g.setFont (ui::font (12.f * s, true));
        for (auto& [title, y] : headers)
        {
            g.setColour (ui::dim);
            g.drawText (title, Rectangle<float> (card.getX() + 22.f * s, y, 300.f * s, 16.f * s), Justification::centredLeft);
        }
        g.setColour (ui::dim.withAlpha (0.6f));
        g.setFont (ui::font (10.5f * s));
        g.drawText ("right-click a saved look or an image to remove it", card.reduced (22.f * s, 12.f * s).removeFromBottom (14.f * s), Justification::centredLeft);
    }

    void resized() override { rebuild(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.eventComponent == this && ! cardArea().contains (e.position)) close();
    }

private:
    // ---- une vignette cliquable, dessinee par une fonction
    struct Tile : juce::Component
    {
        std::function<void (juce::Graphics&, juce::Rectangle<float>, bool hover)> draw;
        std::function<void()> click, rightClick;
        bool selected = false;
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (1.f);
            if (draw) draw (g, r, isMouseOver());
            if (selected) { g.setColour (ui::violet); g.drawRoundedRectangle (r.reduced (0.5f), 8.f, 2.f); }
            else if (isMouseOver()) { g.setColour (ui::text.withAlpha (0.35f)); g.drawRoundedRectangle (r.reduced (0.5f), 8.f, 1.f); }
        }
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! getLocalBounds().contains (e.getPosition())) return;
            if (e.mods.isPopupMenu()) { if (rightClick) rightClick(); }
            else if (click) click();
        }
    };

    juce::OwnedArray<Tile> tiles;
    std::vector<std::pair<juce::String, float>> headers;
    std::map<juce::String, juce::Image> thumbs;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<float> cardArea() const
    {
        auto r = getLocalBounds().toFloat();
        const float s = r.getWidth() / 1000.f;
        return r.withSizeKeepingCentre (juce::jmin (r.getWidth() - 40.f, r.getWidth() * 0.86f), juce::jmin (r.getHeight() - 30.f, 600.f * s));   // 2.8 : une rangee de looks en plus
    }

    void close() { if (onClose) onClose(); }

    static juce::String styleName (int st) { return st == 2 ? "neon" : "venom"; }   // 2.8 : ascension et titanium retires

    static juce::Colour accentNow()
    {
        auto& a = ui::appearance;
        return a.accent.isTransparent() ? (a.theme >= 7 ? ui::venomAccent (a.theme - 7) : ui::violet) : a.accent;
    }

    // applique un style + une couleur (le theme de base suit le style)
    static void setLook (int style, juce::Colour accent)
    {
        auto& a = ui::appearance;
        a.knobStyle = style;
        if (style == 4) { if (a.theme < 7) a.theme = 7; } else a.theme = 0;
        a.accent = accent;
    }

    void commit (bool resize = false)
    {
        ui::saveAppearance();
        if (onApply) onApply();
        if (resize && onScale) onScale (ui::appearance.scale);
        rebuild(); repaint();
    }

    juce::Image thumbFor (const juce::String& path)
    {
        auto it = thumbs.find (path);
        if (it != thumbs.end()) return it->second;
        auto img = juce::ImageFileFormat::loadFrom (juce::File (path));
        if (img.isValid()) img = img.rescaled (160, juce::jmax (1, 160 * img.getHeight() / juce::jmax (1, img.getWidth())), juce::Graphics::mediumResamplingQuality);
        thumbs[path] = img;
        return img;
    }

    Tile* addTile (juce::Rectangle<float> r)
    {
        auto* t = tiles.add (new Tile());
        addAndMakeVisible (t);
        t->setBounds (r.toNearestInt());
        return t;
    }

    // dessin d une vignette de look : fond (noir / marbre / image), un potard dans la couleur, le nom
    void drawLook (juce::Graphics& g, juce::Rectangle<float> r, int style, juce::Colour acc, const juce::String& bg, bool cover, const juce::String& name)
    {
        using namespace juce;
        const float s = (float) getWidth() / 1000.f;
        auto box = r.withTrimmedBottom (16.f * s);
        g.setColour (style == 3 ? Colour (0xff17161a) : Colour (0xff050507));
        g.fillRoundedRectangle (box, 8.f);
        if (bg.isNotEmpty())
            if (auto img = thumbFor (bg); img.isValid())
            {
                Graphics::ScopedSaveState ss (g);
                Path clip; clip.addRoundedRectangle (box, 8.f); g.reduceClipRegion (clip);
                g.setOpacity (0.55f);
                g.drawImage (img, box, RectanglePlacement::fillDestination);
                g.setOpacity (1.f);
            }
        if (cover) { g.setColour (acc.withAlpha (0.12f)); g.fillRoundedRectangle (box, 8.f); }
        const float d = juce::jmin (box.getWidth(), box.getHeight()) * 0.5f;
        auto k = box.withSizeKeepingCentre (d, d);
        g.setColour (Colour (0xff1a1a20)); g.fillEllipse (k);
        Path arc; arc.addCentredArc (k.getCentreX(), k.getCentreY(), d * 0.5f, d * 0.5f, 0.f, -2.4f, 1.0f, true);
        g.setColour (acc); g.strokePath (arc, PathStrokeType (2.5f * s, PathStrokeType::curved, PathStrokeType::rounded));
        g.setColour (ui::text.withAlpha (0.9f));
        g.setFont (ui::font (11.f * s));
        g.drawText (name, r.removeFromBottom (15.f * s), Justification::centred);
    }

    void rebuild()
    {
        using namespace juce;
        tiles.clear(); headers.clear();
        if (getWidth() <= 0) return;
        auto& a = ui::appearance;
        const float s = (float) getWidth() / 1000.f;
        auto card = cardArea().reduced (22.f * s, 0.f);
        float y = card.getY() + 52.f * s;
        const float gap = 8.f * s;

        // ---------- PRESETS (vignettes)
        headers.push_back ({ "presets", y });
        y += 20.f * s;
        struct L { String name; int style; Colour acc; bool cover; String bg; bool user; int index; int theme = -1; };
        std::vector<L> looks;
        static const char* vn[] = { "raven", "silver", "blood", "venom", "abyss", "ember", "gold", "ice", "toxic", "carnage", "nebula", "petrol" };
        for (int i = 0; i < ui::numVenomThemes; ++i) looks.push_back ({ vn[i], 4, ui::venomAccent (i), false, {}, false, -1, 7 + i });
        looks.push_back ({ "neon", 2, Colour (0xffff4fa3), true, {}, false, -1, 0 });
        for (int i = 0; i < a.looks.size(); ++i)
            looks.push_back ({ a.looks[i].name, a.looks[i].style, a.looks[i].accent, a.looks[i].cover, a.looks[i].bgImage, true, i });
        const int perRow = 12;
        const float tw = (card.getWidth() - gap * (perRow - 1)) / perRow, th = tw * 0.78f + 16.f * s;
        int col = 0;
        auto nextCell = [&] () { if (col == perRow) { col = 0; y += th + gap; } auto r = Rectangle<float> (card.getX() + (float) col * (tw + gap), y, tw, th); ++col; return r; };
        for (auto& l : looks)
        {
            auto* t = addTile (nextCell());
            t->selected = a.knobStyle == l.style && accentNow() == l.acc && a.cover == l.cover && a.bgImage == l.bg;
            t->draw = [this, l] (Graphics& g, Rectangle<float> r, bool) { drawLook (g, r, l.style, l.acc, l.bg, l.cover, l.name); };
            t->click = [this, l]
            {
                // 2.8 : un look d usine pose aussi son theme (fond teinte des nouveaux looks venom), sans accent force
                if (l.theme >= 7) { ui::appearance.knobStyle = 4; ui::appearance.theme = l.theme; ui::appearance.accent = juce::Colour(); }
                else setLook (l.style, l.acc);
                ui::appearance.cover = l.cover; ui::appearance.bgImage = l.bg; commit();
            };
            if (l.user)
                t->rightClick = [this, idx = l.index] { ui::appearance.looks.remove (idx); commit(); };
        }
        {   // + enregistrer le look actuel
            auto* t = addTile (nextCell());
            t->draw = [this] (Graphics& g, Rectangle<float> r, bool hov)
            {
                const float s2 = (float) getWidth() / 1000.f;
                auto box = r.withTrimmedBottom (16.f * s2);
                g.setColour (ui::text.withAlpha (hov ? 0.5f : 0.25f));
                g.drawRoundedRectangle (box.reduced (1.f), 8.f, 1.f);
                g.setFont (ui::font (22.f * s2)); g.drawText ("+", box, Justification::centred);
                g.setColour (ui::text.withAlpha (0.9f)); g.setFont (ui::font (11.f * s2));
                g.drawText ("save look", r.removeFromBottom (15.f * s2), Justification::centred);
            };
            t->click = [this] { saveLook(); };
        }
        y += th + 18.f * s;

        // ---------- COULEUR
        headers.push_back ({ "color", y });
        y += 20.f * s;
        std::vector<Colour> colours;
        for (int i = 0; i < ui::numVenomThemes; ++i) colours.push_back (ui::venomAccent (i));
        colours.push_back (Colour (0xffff4fa3)); colours.push_back (Colour (0xfff2f2f2));
        const float sw = 30.f * s;
        for (size_t i = 0; i < colours.size(); ++i)
        {
            auto* t = addTile (Rectangle<float> (card.getX() + (float) i * (sw + gap), y, sw, sw));
            const auto c = colours[i];
            t->selected = accentNow() == c;
            t->draw = [c] (Graphics& g, Rectangle<float> r, bool) { g.setColour (c); g.fillEllipse (r.reduced (4.f)); };
            t->click = [this, c] { setLook (ui::appearance.knobStyle, c); commit(); };
        }
        y += sw + 18.f * s;

        // ---------- STYLE
        headers.push_back ({ "style", y });
        y += 20.f * s;
        const int styles[] = { 4, 2 };   // 2.8 : venom, neon
        const float bw = 110.f * s, bh = 28.f * s;
        for (int i = 0; i < 2; ++i)
        {
            const int st = styles[i];
            auto* t = addTile (Rectangle<float> (card.getX() + (float) i * (bw + gap), y, bw, bh));
            t->selected = a.knobStyle == st;
            t->draw = [st] (Graphics& g, Rectangle<float> r, bool hov)
            {
                g.setColour (Colour (hov ? 0xff1c1c22 : 0xff141418)); g.fillRoundedRectangle (r, 8.f);
                g.setColour (ui::text); g.setFont (ui::font (r.getHeight() * 0.46f, true));
                g.drawText (styleName (st), r, Justification::centred);
            };
            t->click = [this, st] { setLook (st, accentNow()); commit(); };
        }
        y += bh + 18.f * s;

        // ---------- FOND
        headers.push_back ({ "background", y });
        y += 20.f * s;
        const float iw = 96.f * s, ih = 56.f * s;
        float x = card.getX();
        auto bgTile = [&] (const String& label, std::function<void (Graphics&, Rectangle<float>)> d, bool sel, std::function<void()> click, std::function<void()> rc = {})
        {
            auto* t = addTile (Rectangle<float> (x, y, iw, ih + 16.f * s));
            x += iw + gap;
            t->selected = sel;
            t->draw = [this, label, d] (Graphics& g, Rectangle<float> r, bool)
            {
                const float s2 = (float) getWidth() / 1000.f;
                auto box = r.withTrimmedBottom (16.f * s2);
                Graphics::ScopedSaveState ss (g);
                Path clip; clip.addRoundedRectangle (box, 8.f);
                { Graphics::ScopedSaveState s3 (g); g.reduceClipRegion (clip); d (g, box); }
                g.setColour (ui::text.withAlpha (0.9f)); g.setFont (ui::font (11.f * s2));
                g.drawText (label, r.removeFromBottom (15.f * s2), Justification::centred);
            };
            t->click = std::move (click);
            t->rightClick = std::move (rc);
        };
        bgTile ("none", [] (Graphics& g, Rectangle<float> r) { g.setColour (Colour (0xff050507)); g.fillRect (r); },
                a.bgImage.isEmpty() && ! a.cover, [this] { ui::appearance.bgImage = {}; ui::appearance.cover = false; commit(); });
        bgTile ("tint", [] (Graphics& g, Rectangle<float> r) { g.setGradientFill (ColourGradient (accentNow().withAlpha (0.45f), r.getCentreX(), r.getY(), Colour (0xff050507), r.getCentreX(), r.getBottom(), false)); g.fillRect (r); },
                a.bgImage.isEmpty() && a.cover, [this] { ui::appearance.bgImage = {}; ui::appearance.cover = true; commit(); });
        for (int i = 0; i < a.bgHistory.size() && i < 6; ++i)
        {
            const String path = a.bgHistory[i];
            auto img = thumbFor (path);
            bgTile (File (path).getFileNameWithoutExtension().substring (0, 12).toLowerCase(),
                    [img] (Graphics& g, Rectangle<float> r) { g.setColour (Colour (0xff111114)); g.fillRect (r); if (img.isValid()) g.drawImage (img, r, RectanglePlacement::fillDestination); },
                    a.bgImage == path, [this, path] { ui::appearance.bgImage = path; ui::appearance.cover = false; commit(); },
                    [this, path] { auto& ap = ui::appearance; ap.bgHistory.removeString (path); if (ap.bgImage == path) ap.bgImage = {}; commit(); });
        }
        bgTile ("import...", [] (Graphics& g, Rectangle<float> r) { g.setColour (ui::text.withAlpha (0.25f)); g.drawRoundedRectangle (r.reduced (1.f), 8.f, 1.f); g.setFont (ui::font (r.getHeight() * 0.4f)); g.drawText ("+", r, Justification::centred); },
                false, [this] { importImage(); });
        y += ih + 16.f * s + 18.f * s;

        // ---------- TAILLE
        headers.push_back ({ "window size", y });
        y += 20.f * s;
        for (int i = 0; i < 4; ++i)
        {
            const float sc = 0.75f + 0.25f * (float) i;
            auto* t = addTile (Rectangle<float> (card.getX() + (float) i * (70.f * s + gap), y, 70.f * s, bh));
            t->selected = std::abs (a.scale - sc) < 0.01f;
            t->draw = [sc] (Graphics& g, Rectangle<float> r, bool hov)
            {
                g.setColour (Colour (hov ? 0xff1c1c22 : 0xff141418)); g.fillRoundedRectangle (r, 8.f);
                g.setColour (ui::text); g.setFont (ui::font (r.getHeight() * 0.46f, true));
                g.drawText (String (roundToInt (sc * 100.f)) + " %", r, Justification::centred);
            };
            t->click = [this, sc] { ui::appearance.scale = sc; commit (true); };
        }
        {   // fermer
            auto* t = addTile (Rectangle<float> (cardArea().getRight() - 22.f * s - 90.f * s, y, 90.f * s, bh));
            t->draw = [] (Graphics& g, Rectangle<float> r, bool hov)
            {
                g.setColour (hov ? ui::violet : ui::violet.withAlpha (0.8f)); g.fillRoundedRectangle (r, 8.f);
                g.setColour (Colours::black); g.setFont (ui::font (r.getHeight() * 0.46f, true));
                g.drawText ("done", r, Justification::centred);
            };
            t->click = [this] { close(); };
        }
    }

    void importImage()
    {
        chooser = std::make_unique<juce::FileChooser> ("background image", juce::File(), "*.jpg;*.jpeg;*.png;*.gif;*.bmp");
        juce::Component::SafePointer<AppearancePanel> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto f = fc.getResult();
            if (! f.existsAsFile() || ! juce::ImageFileFormat::loadFrom (f).isValid()) return;
            auto& ap = ui::appearance;
            ap.bgHistory.removeString (f.getFullPathName());
            ap.bgHistory.insert (0, f.getFullPathName());
            while (ap.bgHistory.size() > 6) ap.bgHistory.remove (ap.bgHistory.size() - 1);
            ap.bgImage = f.getFullPathName(); ap.cover = false;
            safe->commit();
        });
    }

    void saveLook()
    {
        auto* w = new juce::AlertWindow ("save look", "name of this look", juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("n", "my look " + juce::String (ui::appearance.looks.size() + 1));
        w->addButton ("save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<AppearancePanel> safe (this);
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int r)
        {
            if (r != 1 || safe == nullptr) return;
            auto name = w->getTextEditorContents ("n").trim().toLowerCase();
            if (name.isEmpty()) return;
            auto& ap = ui::appearance;
            ap.looks.add ({ name, ap.knobStyle, accentNow(), ap.cover, ap.bgImage });
            safe->commit();
        }), true);
    }
};
