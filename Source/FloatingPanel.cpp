// ravenn 2.10 : mini-menus contextuels VENOM (voir FloatingPanel.h)
#include "FloatingPanel.h"
#include <algorithm>

namespace venom
{
using juce::Time;

FloatingPanel::FloatingPanel (const juce::String& panelTitle) : title (panelTitle)
{
    setName (panelTitle);
    setInterceptsMouseClicks (true, true);
    {   // croix dessinee (ne depend pas des glyphes de la police)
        juce::Path x; x.startNewSubPath (0.f, 0.f); x.lineTo (10.f, 10.f); x.startNewSubPath (10.f, 0.f); x.lineTo (0.f, 10.f);
        closeBtn.setShape (x, false, true, false);
        closeBtn.setOutline (juce::Colours::white.withAlpha (0.75f), 1.6f);
        closeBtn.setBorderSize (juce::BorderSize<int> (4));
    }
    closeBtn.setTooltip ("ferme le menu");
    closeBtn.getProperties().set ("title", "fermer");
    closeBtn.onClick = [this] { close(); };
    addAndMakeVisible (closeBtn);
    advBtn.setButtonText (juce::String::fromUTF8 ("avancé  ›"));
    advBtn.setTooltip (juce::String::fromUTF8 ("affiche les réglages avancés à la place des réglages principaux (même taille de menu)"));
    advBtn.getProperties().set ("link", true);
    advBtn.onClick = [this] { showAdvanced (! showingAdvanced(), true); };
    addChildComponent (advBtn);
    addMouseListener (this, true);
    setVisible (false);
    shadower.setOwner (this);
    startTimerHz (30);
}

FloatingPanel::~FloatingPanel()
{
    if (trigger != nullptr) trigger->removeMouseListener (this);
    removeMouseListener (this);
}

void FloatingPanel::attachTo (juce::Component& t)
{
    if (trigger != nullptr) trigger->removeMouseListener (this);
    trigger = &t;
    t.addMouseListener (this, true);
}

void FloatingPanel::addGroup (const juce::String& groupTitle, std::vector<Item> items, Page pg, bool stacked)
{
    for (auto& it : items)
        if (it.comp != nullptr) addChildComponent (it.comp);
    groups.push_back ({ groupTitle, {}, std::move (items), pg, stacked, {}, {} });
    advBtn.setVisible (hasAdvanced());
    applyPageVisibility();
}

void FloatingPanel::setGroupNote (const juce::String& groupTitle, const juce::String& note)
{
    for (auto& g : groups)
        if (g.title == groupTitle && g.note != note) { g.note = note; repaint(); }
}

bool FloatingPanel::hasAdvanced() const
{
    for (auto& g : groups) if (g.page == Page::advanced) return true;
    return false;
}

void FloatingPanel::setHeaderItems (std::vector<Item> items)
{
    for (auto& it : headerItems) if (it.comp != nullptr && it.comp->getParentComponent() == this) removeChildComponent (it.comp);
    headerItems = std::move (items);
    for (auto& it : headerItems) if (it.comp != nullptr) addAndMakeVisible (it.comp);
}

void FloatingPanel::setHeaderBand (std::vector<Item> items)
{
    for (auto& it : headerBand) if (it.comp != nullptr && it.comp->getParentComponent() == this) removeChildComponent (it.comp);
    headerBand = std::move (items);
    for (auto& it : headerBand) if (it.comp != nullptr) addAndMakeVisible (it.comp);
}

void FloatingPanel::clearGroups()
{
    for (auto& g : groups)
        for (auto& it : g.items)
            if (it.comp != nullptr && it.comp->getParentComponent() == this) removeChildComponent (it.comp);
    groups.clear();
    setHeaderItems ({});
    setHeaderBand ({});
    advBtn.setVisible (false);
}

void FloatingPanel::applyPageVisibility()
{
    for (auto& g : groups)
        for (auto& it : g.items)
            if (it.comp != nullptr) it.comp->setVisible (g.page == page);
    for (auto& it : headerItems) if (it.comp != nullptr) it.comp->setVisible (true);
    for (auto& it : headerBand) if (it.comp != nullptr) it.comp->setVisible (true);
    advBtn.setVisible (hasAdvanced());
    advBtn.setButtonText (page == Page::advanced ? juce::String::fromUTF8 ("‹  principal") : juce::String::fromUTF8 ("avancé  ›"));
}

void FloatingPanel::showAdvanced (bool adv, bool notify)
{
    const auto p = adv ? Page::advanced : Page::main;
    if (p == page) return;
    page = p;
    applyPageVisibility();
    if (! lastArea.isEmpty())
    {   // la hauteur change avec la page : on se repose (le parent refait sa mise en page puis celle du hub)
        if (isOpen() && onNeedsRelayout) onNeedsRelayout(); else place (lastArea);
    }
    resized();
    repaint();
    if (notify && onAdvancedChanged) onAdvancedChanged (adv);
}

//==============================================================================
int FloatingPanel::headerHeight() const
{
    int h = px (26);
    int bh = 0;
    for (auto& it : headerBand) bh = juce::jmax (bh, juce::jmax (18, px ((float) it.h)));
    if (bh > 0) h += bh + px (6);
    return h;
}

int FloatingPanel::footerHeight() const
{
    return 0;   // 2.10 : le bouton "avance" est dans l en-tete
}

int FloatingPanel::headerItemsWidth() const
{
    int w = hasAdvanced() ? juce::jmax (78, px (84)) + px (6) : 0;
    for (auto& it : headerItems) w += knobPx (it.w) + px (4);
    return w;
}

// Mise en page : groupes cote a cote, a la ligne quand la largeur manque ; un groupe trop large
// pour la ligne range ses controles sur plusieurs lignes. Seule la page demandee est posee.
int FloatingPanel::layout (Page pg, int innerWidth, bool apply, int& usedWidth)
{
    const int gapItem = px (6), gapGroup = px (14), gapRow = px (8), titleH = juce::jmax (12, px (13)), capH = juce::jmax (11, px (12));
    int x = 0, y = 0, rowH = 0;
    usedWidth = 0;
    for (auto& g : groups)
    {
        if (g.page != pg) continue;
        int natural = 0;
        for (size_t i = 0; i < g.items.size(); ++i)
            natural = g.stacked ? juce::jmax (natural, knobPx (g.items[i].w)) : natural + knobPx (g.items[i].w) + (i > 0 ? gapItem : 0);
        const int gw = juce::jmin (natural, innerWidth);
        if (x > 0 && x + gw > innerWidth) { x = 0; y += rowH + gapRow; rowH = 0; }
        const int tH = g.title.isNotEmpty() ? titleH : 0;
        int ix = 0, iy = tH, lineH = 0, maxIx = 0;
        for (auto& it : g.items)
        {
            const int w = juce::jmin (knobPx (it.w), gw), ch = it.caption.isNotEmpty() ? capH : 0, h = knobPx (it.h) + ch;
            if (ix > 0 && (g.stacked || ix + w > gw)) { ix = 0; iy += lineH + gapItem; lineH = 0; }
            if (apply)
            {
                it.captionArea = ch > 0 ? juce::Rectangle<int> (x + ix, y + iy, w, ch) : juce::Rectangle<int>();
                if (it.comp != nullptr) it.comp->setBounds (x + ix, y + iy + ch, w, h - ch);
            }
            ix += w + gapItem; lineH = juce::jmax (lineH, h); maxIx = juce::jmax (maxIx, ix - gapItem);
        }
        const int gh = iy + lineH;
        const int gwUsed = juce::jmax (maxIx, px (40));
        if (apply) { g.titleArea = { x, y, gwUsed, titleH }; g.noteArea = g.titleArea; }   // la note suit le titre, sur la meme ligne
        usedWidth = juce::jmax (usedWidth, x + gwUsed);
        x += gwUsed + gapGroup;
        rowH = juce::jmax (rowH, gh);
    }
    return y + rowH;
}

juce::Rectangle<int> FloatingPanel::computeBounds (juce::Rectangle<int> area) const
{
    auto* self = const_cast<FloatingPanel*> (this);
    const int pad = px (10), margin = px (6), gap = px (8);
    const int cap = juce::jmax (px (120), juce::jmin (px ((float) maxWidth), area.getWidth() - 2 * margin)) - 2 * pad;
    int usedMain = 0, usedAdv = 0;
    const int hMain = self->layout (Page::main, cap, false, usedMain);
    const int hAdv = hasAdvanced() ? self->layout (Page::advanced, cap, false, usedAdv) : 0;
    const int headW = px (90) + headerItemsWidth() + juce::jmax (22, px (24));
    int bandW = 0;
    for (auto& it : headerBand) bandW += knobPx (it.w) + px (6);
    const int w = juce::jmin (area.getWidth() - 2 * margin, std::max ({ usedMain, usedAdv, headW - 2 * pad, bandW, px (160) }) + 2 * pad);
    // 2.10 : la hauteur suit la page affichee (le menu principal reste compact) ; la largeur ne change pas
    const int h = juce::jmin (area.getHeight() - 2 * margin, headerHeight() + (page == Page::advanced ? hAdv : hMain) + footerHeight() + pad);

    // candidats autour de ce qui a ouvert le menu ; on garde celui qui ne couvre rien d important,
    // puis le plus proche. Sans ancre : en bas, puis en haut.
    const auto a = anchor.value_or (juce::Rectangle<int> (area.getCentreX(), area.getBottom(), 0, 0));
    std::vector<int> xs { a.getRight() - w, a.getRight() + gap, a.getX() - gap - w, a.getX(), a.getCentreX() - w / 2, area.getX() + margin, area.getRight() - margin - w };
    std::vector<int> ys { a.getBottom() + gap, a.getY() - gap - h, a.getCentreY() - h / 2, area.getY() + margin, area.getBottom() - margin - h };
    for (auto& v : avoid)   // juste a cote de chaque zone a eviter (ex. de part et d autre de la bande choisie)
    {
        xs.push_back (v.r.getX() - gap - w); xs.push_back (v.r.getRight() + gap);
        ys.push_back (v.r.getY() - gap - h); ys.push_back (v.r.getBottom() + gap);
    }
    auto clampR = [&] (int x, int y)
    {
        x = juce::jlimit (area.getX() + margin, juce::jmax (area.getX() + margin, area.getRight() - margin - w), x);
        y = juce::jlimit (area.getY() + margin, juce::jmax (area.getY() + margin, area.getBottom() - margin - h), y);
        return juce::Rectangle<int> (x, y, w, h);
    };
    auto cost = [&] (juce::Rectangle<int> r)
    {
        double c = 0;
        if (anchor && r.intersects (*anchor)) c += 1000.0;
        for (auto& v : avoid) if (r.intersects (v.r)) c += 10.0 * v.weight;
        // a egalite : le plus pres de l ancre
        const auto ac = a.getCentre();
        const auto nearest = juce::Point<int> (juce::jlimit (r.getX(), r.getRight(), ac.x), juce::jlimit (r.getY(), r.getBottom(), ac.y));
        c += 0.001 * nearest.getDistanceFrom (ac);
        return c;
    };
    juce::Rectangle<int> best; double bestC = 1e18;
    for (int y : ys)
        for (int x : xs)
        {
            const auto r = clampR (x, y);
            const double c = cost (r);
            if (c < bestC) { bestC = c; best = r; }
        }
    return best;
}

void FloatingPanel::place (juce::Rectangle<int> area)
{
    lastArea = area;
    lastPlaced = computeBounds (area);
    setBounds (lastPlaced);
    applyPageVisibility();
    resized();   // toujours : les controles reprennent leur place d origine (meme si la taille ne change pas)
}

void FloatingPanel::resized()
{
    const int pad = px (10);
    auto r = getLocalBounds();
    const int cb = juce::jmax (20, px (22));
    closeBtn.setBounds (r.getRight() - cb - px (4), r.getY() + px (2), cb, cb);
    // en-tete : titre a gauche ; a droite (avant la croix) : "avance", puis les commandes ; dessous, la ligne de l en-tete
    {
        const int rowH = px (26);
        int x = closeBtn.getX() - px (6);
        if (hasAdvanced())
        {
            const int aw = juce::jmax (78, px (84)), ah = juce::jmax (18, px (20));
            x -= aw;
            advBtn.setBounds (x, (rowH - ah) / 2 + px (1), aw, ah);
            x -= px (6);
        }
        for (auto it = headerItems.rbegin(); it != headerItems.rend(); ++it)
        {
            const int w = knobPx (it->w), h = juce::jmax (18, px ((float) it->h));
            x -= w;
            if (it->comp != nullptr) it->comp->setBounds (x, (rowH - h) / 2 + px (1), w, h);
            x -= px (4);
        }
        int bx = pad;
        for (auto& it : headerBand)
        {
            const int w = juce::jmin (knobPx (it.w), getWidth() - pad - bx), h = juce::jmax (18, px ((float) it.h));
            if (it.comp != nullptr) it.comp->setBounds (bx, rowH + px (2), w, h);
            bx += w + px (6);
        }
    }
    int used = 0;
    const int inner = getWidth() - 2 * pad, top = headerHeight();
    layout (page, inner, true, used);
    for (auto& g : groups)
    {
        if (g.page != page) continue;
        g.titleArea.translate (pad, top);
        g.noteArea.translate (pad, top);
        for (auto& it : g.items)
        {
            it.captionArea.translate (pad, top);
            if (it.comp != nullptr) it.comp->setTopLeftPosition (it.comp->getX() + pad, it.comp->getY() + top);
        }
    }
}

void FloatingPanel::paint (juce::Graphics& g)
{
    const float s = scale;
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const float rad = 7.f * s;
    // fond noir presque opaque (le visualiseur reste devine, sans effet de verre)
    g.setColour (style.background.withAlpha (0.9f));
    g.fillRoundedRectangle (r, rad);
    g.setColour (style.accent.withAlpha (0.8f));
    g.drawRoundedRectangle (r, rad, 1.3f * s);
    // titre
    {
        auto head = getLocalBounds().removeFromTop (px (26) + px (2)).withTrimmedLeft (px (10)).toFloat();
        float right = closeBtn.getX() - 6.f * s;
        if (advBtn.isVisible()) right = juce::jmin (right, (float) advBtn.getX() - 6.f * s);
        for (auto& it : headerItems) if (it.comp != nullptr) right = juce::jmin (right, (float) it.comp->getX() - 6.f * s);
        head.setRight (right);
        g.setColour (style.text.withAlpha (0.95f));
        g.setFont (fontFor (juce::jmax (11.f, 12.f * s), true));   // jamais illisible a 75 %
        // sur la page avancee, le titre le dit : on sait toujours ou l on est
        g.drawFittedText (title.toLowerCase() + (page == Page::advanced ? juce::String::fromUTF8 ("  ·  avancé") : juce::String()), head.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
    }
    // titres des groupes de la page affichee
    const auto groupFont = fontFor (juce::jmax (9.5f, 9.5f * s), false);
    g.setFont (groupFont);
    for (auto& gr : groups)
    {
        if (gr.page != page || gr.title.isEmpty()) continue;
        g.setColour (style.dim.brighter (0.25f));
        g.drawText (gr.title.toLowerCase(), gr.titleArea.toFloat(), juce::Justification::centredLeft);
        if (gr.note.isNotEmpty())
        {   // note (ex. pourquoi des reglages sont inactifs), juste apres le titre, en couleur d accent
            juce::GlyphArrangement ga; ga.addLineOfText (groupFont, gr.title.toLowerCase() + "  ", 0.f, 0.f);
            auto na = gr.noteArea.toFloat().withTrimmedLeft (ga.getBoundingBox (0, -1, true).getWidth());
            g.setColour (style.accent.brighter (0.35f));
            g.drawFittedText (gr.note, na.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        }
    }
    g.setFont (fontFor (juce::jmax (9.f, 9.f * s), false));
    for (auto& gr : groups)
        if (gr.page == page)
            for (auto& it : gr.items)
                if (it.caption.isNotEmpty() && ! it.captionArea.isEmpty())
                {
                    g.setColour (style.text.withAlpha (0.65f));
                    g.drawText (it.caption.toLowerCase(), it.captionArea.toFloat(), juce::Justification::centredLeft);
                }
}

bool FloatingPanel::hitTest (int x, int y)
{
    return isOpen() && getLocalBounds().contains (x, y);
}

//==============================================================================
void FloatingPanel::setState (State s)
{
    if (s == state) return;
    const bool wasClosed = state == State::closed;
    state = s;
    if (s == State::closed)
    {
        setVisible (false);
        setTransform ({});
    }
    else if (wasClosed)
    {
        if (! lastArea.isEmpty() && computeBounds (lastArea) != lastPlaced)
        {   // la meilleure place a change depuis la derniere mise en page
            if (onNeedsRelayout) onNeedsRelayout(); else place (lastArea);
        }
        applyPageVisibility();
        // apparition : fondu + leger glissement vertical (pas de zoom, pas de changement de taille)
        animStart = Time::getMillisecondCounter();
        setAlpha (0.f);
        setTransform (juce::AffineTransform::translation (0.f, 6.f * scale));
        setVisible (true);
        toFront (false);
    }
    pendingCloseAt = 0;
    repaint();
    if (onStateChange) onStateChange (s);
}

void FloatingPanel::open (bool)
{
    if (isSuppressed && isSuppressed()) return;
    setState (State::locked);   // 2.10 : un menu ouvert reste ouvert
}

void FloatingPanel::close()
{
    interacting = false;
    setState (State::closed);
}

bool FloatingPanel::fromSelf (const juce::MouseEvent& e) const
{
    return e.eventComponent == this || isParentOf (e.eventComponent);
}

bool FloatingPanel::fromTrigger (const juce::MouseEvent& e) const
{
    return trigger != nullptr && ! fromSelf (e) && (e.eventComponent == trigger.getComponent() || trigger->isParentOf (e.eventComponent));
}

void FloatingPanel::mouseDown (const juce::MouseEvent& e)
{
    if (fromSelf (e)) { interacting = true; return; }
    if (! fromTrigger (e)) return;
    interacting = true;
    dragged = false;
    downPos = e.getScreenPosition();
    pendingCloseAt = 0;
    wasLockedAtDown = state == State::locked;
    defaultClick = ! (onTriggerMouseDown && onTriggerMouseDown (e));
}

void FloatingPanel::mouseDrag (const juce::MouseEvent& e)
{
    if (fromTrigger (e) && e.getScreenPosition().getDistanceFrom (downPos) > 3) dragged = true;
}

void FloatingPanel::mouseUp (const juce::MouseEvent& e)
{
    const bool trig = fromTrigger (e);
    interacting = false;
    if (! trig || ! defaultClick || dragged) return;
    // 2.10 : un clic sur le fond du visualiseur n ouvre jamais rien ; il ferme un menu ouvert
    // (apres un court delai : un double-clic sur le visualiseur garde son propre sens)
    if (e.getNumberOfClicks() >= 2) { pendingCloseAt = 0; return; }
    if (wasLockedAtDown) pendingCloseAt = Time::getMillisecondCounter() + (juce::uint32) clickCloseDelayMs;
}

void FloatingPanel::timerCallback()
{
    const auto now = Time::getMillisecondCounter();
    if (isVisible() && animStart != 0)
    {
        const float t = juce::jlimit (0.f, 1.f, (float) (now - animStart) / (float) animMs);
        const float ease = 1.f - (1.f - t) * (1.f - t);
        setAlpha (ease);
        setTransform (juce::AffineTransform::translation (0.f, 6.f * scale * (1.f - ease)));
        if (t >= 1.f) { animStart = 0; setTransform ({}); }
    }
    if (pendingCloseAt != 0 && now >= pendingCloseAt && ! interacting) { pendingCloseAt = 0; close(); return; }

    auto triggerVisible = [this]
    {   // visible dans la fenetre (sans exiger qu elle soit a l ecran : rendu hors ecran, tests)
        for (auto* p = trigger.getComponent(); p != nullptr && p->getParentComponent() != nullptr; p = p->getParentComponent())
            if (! p->isVisible()) return false;
        return trigger != nullptr;
    };
    if (! triggerVisible()) { if (isOpen()) close(); return; }
    // le hub a masque le menu, ou quelqu un d autre a change sa visibilite : on se recale
    if (isSuppressed && isSuppressed()) { if (isOpen()) { state = State::closed; interacting = false; if (onStateChange) onStateChange (state); } return; }
    if (state == State::closed && isVisible()) setVisible (false);
    if (state != State::closed && ! isVisible()) { state = State::closed; interacting = false; if (onStateChange) onStateChange (state); }
}
} // namespace venom
