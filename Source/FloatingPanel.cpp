// ravenn 2.9 : panneaux de reglages flottants VENOM (voir FloatingPanel.h)
#include "FloatingPanel.h"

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
        closeBtn.setOutline (juce::Colours::white.withAlpha (0.7f), 1.6f);
        closeBtn.setBorderSize (juce::BorderSize<int> (4));
    }
    closeBtn.setTooltip ("ferme le panneau (un clic sur le visualiseur le rouvre et le garde ouvert)");
    closeBtn.getProperties().set ("title", "fermer");
    closeBtn.onClick = [this] { close(); suppressHoverUntilLeave = true; };
    addAndMakeVisible (closeBtn);
    addMouseListener (this, true);   // les controles du panneau : un clic verrouille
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

void FloatingPanel::addGroup (const juce::String& groupTitle, std::vector<Item> items)
{
    for (auto& it : items)
        if (it.comp != nullptr) addAndMakeVisible (it.comp);
    groups.push_back ({ groupTitle, std::move (items), {} });
}

void FloatingPanel::clearGroups()
{
    for (auto& g : groups)
        for (auto& it : g.items)
            if (it.comp != nullptr && it.comp->getParentComponent() == this) removeChildComponent (it.comp);
    groups.clear();
}

//==============================================================================
// Mise en page : groupes cote a cote, a la ligne quand la largeur manque ; un groupe trop large
// pour la ligne range ses controles sur plusieurs lignes. Rien ne change de taille au survol.
int FloatingPanel::layout (int innerWidth, bool apply, int& usedWidth)
{
    const int gapItem = px (6), gapGroup = px (16), gapRow = px (10), titleH = juce::jmax (12, px (14)), capH = juce::jmax (11, px (12));
    int x = 0, y = 0, rowH = 0;
    usedWidth = 0;
    for (auto& g : groups)
    {
        // largeur naturelle du groupe (une seule ligne de controles)
        int natural = 0;
        for (size_t i = 0; i < g.items.size(); ++i) natural += px ((float) g.items[i].w) + (i > 0 ? gapItem : 0);
        const int gw = juce::jmin (natural, innerWidth);
        if (x > 0 && x + gw > innerWidth) { x = 0; y += rowH + gapRow; rowH = 0; }
        // controles du groupe
        int ix = 0, iy = titleH, lineH = 0, maxIx = 0;
        for (auto& it : g.items)
        {
            const int w = juce::jmin (px ((float) it.w), gw), ch = it.caption.isNotEmpty() ? capH : 0, h = px ((float) it.h) + ch;
            if (ix > 0 && ix + w > gw) { ix = 0; iy += lineH + gapItem; lineH = 0; }
            if (apply)
            {
                it.captionArea = ch > 0 ? juce::Rectangle<int> (x + ix, y + iy, w, ch) : juce::Rectangle<int>();
                if (it.comp != nullptr) it.comp->setBounds (x + ix, y + iy + ch, w, h - ch);
            }
            ix += w + gapItem; lineH = juce::jmax (lineH, h); maxIx = juce::jmax (maxIx, ix - gapItem);
        }
        const int gh = iy + lineH;
        if (apply) g.titleArea = { x, y, juce::jmax (maxIx, px (40)), titleH };
        usedWidth = juce::jmax (usedWidth, x + maxIx);
        x += juce::jmax (maxIx, px (40)) + gapGroup;
        rowH = juce::jmax (rowH, gh);
    }
    return y + rowH;
}

juce::Rectangle<int> FloatingPanel::computeBounds (juce::Rectangle<int> area) const
{
    auto* self = const_cast<FloatingPanel*> (this);
    const int pad = px (12), headH = px (22), margin = px (8);
    const int cap = juce::jmax (px (120), juce::jmin (px ((float) maxWidth), area.getWidth() - 2 * margin)) - 2 * pad;
    int used = 0;
    const int contentH = self->layout (cap, false, used);
    const int w = juce::jmax (used, px (160)) + 2 * pad;
    const int h = juce::jmin (headH + contentH + pad + px (4), area.getHeight() - 2 * margin);

    auto place = [&] (bool bottom)
    {
        const int cx = anchor ? anchor->getCentreX() : area.getCentreX();
        const int x = juce::jlimit (area.getX() + margin, juce::jmax (area.getX() + margin, area.getRight() - margin - w), cx - w / 2);
        int y;
        if (where == Where::nearAnchor && anchor)
            y = bottom ? anchor->getBottom() + px (14) : anchor->getY() - px (14) - h;
        else
            y = bottom ? area.getBottom() - margin - h : area.getY() + margin;
        y = juce::jlimit (area.getY() + margin, juce::jmax (area.getY() + margin, area.getBottom() - margin - h), y);
        return juce::Rectangle<int> (x, y, w, h);
    };
    auto cost = [&] (juce::Rectangle<int> r)
    {
        int c = 0;
        if (anchor && r.intersects (*anchor)) c += 4;
        for (auto& a : avoid) if (r.intersects (a)) c += 1;
        return c;
    };
    switch (where)
    {
        case Where::bottom: { auto r = place (true);  return cost (r) > cost (place (false)) + 2 ? place (false) : r; }
        case Where::top:    { auto r = place (false); return cost (r) > cost (place (true)) + 2 ? place (true) : r; }
        case Where::autoVertical:
        case Where::nearAnchor:
        {
            auto below = place (true), above = place (false);
            if (where == Where::nearAnchor && anchor)
            {   // on prefere le cote ou il y a le plus de place
                const int spaceBelow = area.getBottom() - anchor->getBottom(), spaceAbove = anchor->getY() - area.getY();
                auto first = spaceBelow >= spaceAbove ? below : above, second = spaceBelow >= spaceAbove ? above : below;
                return cost (first) <= cost (second) ? first : second;
            }
            if (anchor && cost (below) == cost (above))   // les deux recouvrent : du cote le plus loin de la ligne
                return anchor->getCentreY() > area.getCentreY() ? above : below;
            return cost (below) <= cost (above) ? below : above;
        }
    }
    return place (true);
}

void FloatingPanel::place (juce::Rectangle<int> area)
{
    lastArea = area;
    lastPlaced = computeBounds (area);
    setBounds (lastPlaced);
    resized();   // toujours : les controles reprennent leur place d origine (meme si la taille ne change pas)
}

void FloatingPanel::resized()
{
    const int pad = px (12), headH = px (22);
    auto r = getLocalBounds();
    closeBtn.setBounds (r.getRight() - juce::jmax (22, px (26)), r.getY() + px (3), juce::jmax (18, px (20)), juce::jmax (18, px (18)));
    int used = 0;
    const int inner = getWidth() - 2 * pad;
    layout (inner, true, used);
    // decalage de tout le contenu sous l en-tete
    for (auto& g : groups)
    {
        g.titleArea.translate (pad, headH);
        for (auto& it : g.items)
        {
            it.captionArea.translate (pad, headH);
            if (it.comp != nullptr) it.comp->setTopLeftPosition (it.comp->getX() + pad, it.comp->getY() + headH);
        }
    }
}

void FloatingPanel::paint (juce::Graphics& g)
{
    const float s = scale;
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const float rad = 7.f * s;
    // fond noir legerement transparent (le visualiseur reste devine, sans effet de verre)
    g.setColour (style.background.withAlpha (0.88f));
    g.fillRoundedRectangle (r, rad);
    // bordure violette discrete ; pleine quand le panneau est verrouille
    g.setColour (style.accent.withAlpha (state == State::locked ? 0.85f : 0.38f));
    g.drawRoundedRectangle (r, rad, state == State::locked ? 1.4f * s : 1.f * s);
    // en-tete : titre, etat
    auto head = getLocalBounds().removeFromTop (juce::roundToInt (22.f * s)).reduced (juce::roundToInt (12.f * s), 0).toFloat();
    head.removeFromRight (24.f * s);
    g.setColour (style.text.withAlpha (0.92f));
    g.setFont (fontFor (juce::jmax (11.f, 12.f * s), true));   // jamais illisible a 75 %
    g.drawText (title.toLowerCase(), head, juce::Justification::centredLeft);
    if (state == State::locked)
    {
        // pastille + texte : on comprend que le panneau restera ouvert
        const float d = 6.f * s;
        auto st = head.removeFromRight (90.f * s);
        g.setColour (style.accent);
        g.fillEllipse (st.getRight() - d, st.getCentreY() - d * 0.5f, d, d);
        g.setColour (style.accent.withAlpha (0.9f));
        g.setFont (fontFor (juce::jmax (9.5f, 10.f * s), false));
        g.drawText (juce::String::fromUTF8 ("verrouillé"), st.withTrimmedRight (d + 5.f * s), juce::Justification::centredRight);
    }
    // titres des groupes
    g.setFont (fontFor (juce::jmax (9.f, 9.5f * s), false));
    for (auto& gr : groups)
    {
        if (gr.title.isEmpty()) continue;
        g.setColour (style.dim);
        g.drawText (gr.title.toLowerCase(), gr.titleArea.toFloat().withHeight (juce::jmax (11.f, 11.f * s)), juce::Justification::centredLeft);
    }
    g.setFont (fontFor (juce::jmax (8.5f, 9.f * s), false));
    for (auto& gr : groups)
        for (auto& it : gr.items)
            if (it.caption.isNotEmpty() && ! it.captionArea.isEmpty())
            {
                g.setColour (style.text.withAlpha (0.6f));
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
    else
    {
        if (wasClosed && ! lastArea.isEmpty() && computeBounds (lastArea) != lastPlaced)
        {   // la meilleure place a change depuis la derniere mise en page
            if (onNeedsRelayout) onNeedsRelayout(); else place (lastArea);
        }
        if (wasClosed)
        {   // apparition : fondu + leger glissement vertical (pas de zoom, pas de changement de taille)
            animStart = Time::getMillisecondCounter();
            setAlpha (0.f);
            setTransform (juce::AffineTransform::translation (0.f, 6.f * scale));
            setVisible (true);
            toFront (false);
        }
        lastInside = Time::getMillisecondCounter();
    }
    pendingCloseAt = 0;
    repaint();
    if (onStateChange) onStateChange (s);
}

void FloatingPanel::open (bool locked)
{
    if (isSuppressed && isSuppressed()) return;
    suppressHoverUntilLeave = false;
    setState (locked ? State::locked : (state == State::locked ? State::locked : State::hover));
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
    if (fromSelf (e))
    {   // un clic dans le panneau le garde ouvert (sauf le bouton fermer, qui ferme)
        interacting = true;
        if (e.eventComponent != &closeBtn && state == State::hover) setState (State::locked);
        return;
    }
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
    suppressHoverUntilLeave = false;
    if (e.getNumberOfClicks() >= 2) { if (state != State::locked) setState (State::locked); return; }   // double-clic : reste ouvert
    if (! wasLockedAtDown) setState (State::locked);                                                        // clic : verrouille
    else pendingCloseAt = Time::getMillisecondCounter() + (juce::uint32) clickCloseDelayMs;                 // clic sur le fond : ferme
}

void FloatingPanel::timerCallback()
{
    const auto now = Time::getMillisecondCounter();
    // animation d apparition
    if (isVisible() && animStart != 0)
    {
        const float t = juce::jlimit (0.f, 1.f, (float) (now - animStart) / (float) animMs);
        const float e = 1.f - (1.f - t) * (1.f - t);
        setAlpha (e);
        setTransform (juce::AffineTransform::translation (0.f, 6.f * scale * (1.f - e)));
        if (t >= 1.f) { animStart = 0; setTransform ({}); }
    }
    if (pendingCloseAt != 0 && now >= pendingCloseAt && ! interacting) { pendingCloseAt = 0; close(); return; }

    auto triggerVisible = [this]
    {   // visible dans la fenetre (sans exiger qu elle soit a l ecran : rendu hors ecran, tests)
        for (auto* p = trigger.getComponent(); p != nullptr && p->getParentComponent() != nullptr; p = p->getParentComponent())
            if (! p->isVisible()) return false;   // (la fenetre elle-meme, c est l hote qui l affiche)
        return trigger != nullptr;
    };
    if (! triggerVisible())
    {
        if (isOpen()) close();
        return;
    }
    // le hub a masque le panneau, ou quelqu un d autre a change sa visibilite : on se recale
    if (isSuppressed && isSuppressed()) { if (isOpen()) { state = State::closed; interacting = false; if (onStateChange) onStateChange (state); } return; }
    if (state == State::closed && isVisible()) setVisible (false);
    if (state != State::closed && ! isVisible()) { state = State::closed; interacting = false; if (onStateChange) onStateChange (state); }

    // ce qui est vraiment sous la souris (une fenetre par-dessus, comme APPEARANCE, n ouvre rien)
    const auto mouse = juce::Desktop::getMousePosition();
    auto* top = trigger->getTopLevelComponent();
    auto* under = top != nullptr && top->getScreenBounds().contains (mouse) ? top->getComponentAt (top->getLocalPoint (nullptr, mouse)) : nullptr;
    const bool overPanel = isVisible() && under != nullptr && (under == this || isParentOf (under));
    const bool inZone = hoverArea ? hoverArea().contains (mouse) : true;
    const bool overTrigger = ! overPanel && under != nullptr && inZone && (under == trigger.getComponent() || trigger->isParentOf (under));
    if (! overTrigger && ! overPanel) suppressHoverUntilLeave = false;

    switch (state)
    {
        case State::closed:
            if (overTrigger && ! suppressHoverUntilLeave && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
                setState (State::hover);
            break;
        case State::hover:
            if (overTrigger || overPanel || interacting) lastInside = now;
            else if (now - lastInside > (juce::uint32) hideDelayMs) close();
            break;
        case State::locked:
            break;
    }
}
} // namespace venom
