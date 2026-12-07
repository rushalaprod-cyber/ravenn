// ravenn 2.9 : panneaux de reglages flottants VENOM (systeme commun, reutilisable dans les autres plugins)
//
// Un FloatingPanel se pose au-dessus d un visualiseur (le "declencheur") et contient des controles
// existants (potards, boutons, segments) ranges en groupes titres. Trois etats :
//   ferme  -> survol (le curseur entre dans le visualiseur : fondu + leger glissement vertical, 150 ms)
//          -> verrouille (clic sur le visualiseur ou dans le panneau ; bouton x pour fermer).
// Non verrouille, il disparait 300 ms apres que le curseur a quitte le visualiseur ET le panneau,
// jamais pendant une manipulation. Un clic simple sur le fond du visualiseur ferme un panneau verrouille.
// Aucun zoom, aucun changement de taille au survol. Ouvrir / fermer ne touche a aucun parametre.
//
// Le panneau ne connait ni le DSP ni le hub : la page fournit ses controles, et l editeur declare
// le panneau (conteneur) et chaque controle au hub de l ecosysteme avec des ids stables.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <optional>

namespace venom
{
struct FloatingStyle
{
    juce::Colour background { 0xff000000 }, accent { 0xff8b5cf6 }, text { 0xffecebef }, dim { 0xff8a8a94 };
    std::function<juce::Font (float height, bool bold)> font;   // vide = police par defaut
};

class FloatingPanel : public juce::Component, private juce::Timer
{
public:
    enum class State { closed, hover, locked };
    enum class Where { bottom, top, autoVertical, nearAnchor };

    /** controle du panneau ; taille a l echelle 1. caption = petit titre au-dessus (segments sans nom) */
    struct Item { juce::Component* comp = nullptr; int w = 60, h = 24; juce::String caption; juce::Rectangle<int> captionArea {}; };

    explicit FloatingPanel (const juce::String& panelTitle);
    ~FloatingPanel() override;

    //== contenu
    void addGroup (const juce::String& groupTitle, std::vector<Item> items);
    void clearGroups();
    int getNumGroups() const { return (int) groups.size(); }

    //== declencheur, echelle, placement
    void attachTo (juce::Component& trigger);
    void setScale (float s) { scale = s; }
    void setStyle (FloatingStyle s) { style = std::move (s); repaint(); }
    void setWhere (Where w) { where = w; }
    void setMaxWidth (int unscaled) { maxWidth = unscaled; }
    /** point ou zone a garder visible (coordonnees du parent) : ligne de seuil, point de bande... */
    void setAnchor (std::optional<juce::Rectangle<int>> a) { anchor = a; }
    /** zones a ne pas recouvrir si possible (coordonnees du parent) */
    void setAvoid (std::vector<juce::Rectangle<int>> r) { avoid = std::move (r); }
    /** taille et position dans la zone autorisee (coordonnees du parent). Ne change pas l etat. */
    juce::Rectangle<int> computeBounds (juce::Rectangle<int> area) const;
    /** pose le panneau dans la zone (a appeler dans le resized() du parent, avant skin.applyLayout()) :
        les controles reprennent toujours leur place d origine, le hub applique ensuite ses decalages. */
    void place (juce::Rectangle<int> area);

    //== etats
    State getState() const noexcept { return state; }
    bool isOpen() const noexcept { return state != State::closed; }
    bool isLocked() const noexcept { return state == State::locked; }
    bool isInteracting() const noexcept { return interacting; }
    void open (bool locked);
    void lock() { open (true); }
    void close();
    /** fin immediate du fondu d apparition (rendu hors ecran, tests) */
    void testTick() { timerCallback(); }   // tests : un pas du minuteur (survol, fermeture differee)
    void finishAnimation() { animStart = 0; setAlpha (isOpen() ? 1.f : 0.f); setTransform ({}); }

    /** La page traite elle-meme le clic sur le visualiseur (ex. multibande : point = selection).
        Retourner true = le comportement par defaut (clic = verrouiller / fermer) est saute. */
    std::function<bool (const juce::MouseEvent&)> onTriggerMouseDown;
    std::function<void (State)> onStateChange;
    /** a l ouverture, si la meilleure place a change (seuil deplace, autre bande...) : le parent
        refait sa mise en page (puis skin.applyLayout()). Vide = le panneau se repose seul. */
    std::function<void()> onNeedsRelayout;
    /** vrai = le panneau ne doit pas s afficher (masque depuis le hub de l ecosysteme) */
    std::function<bool()> isSuppressed;
    /** zone de survol qui ouvre le panneau (coordonnees ecran). Vide = tout le declencheur. */
    std::function<juce::Rectangle<int>()> hoverArea;

    //== composant
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool hitTest (int x, int y) override;

    void setTitle (const juce::String& t) { if (t != title) { title = t; repaint(); } }
    const juce::String& getTitle() const noexcept { return title; }
    juce::ShapeButton closeBtn { "fermer", juce::Colours::transparentBlack, juce::Colours::transparentBlack, juce::Colours::transparentBlack };

    static constexpr int hideDelayMs = 300, clickCloseDelayMs = 260, animMs = 150;

private:
    struct Group { juce::String title; std::vector<Item> items; juce::Rectangle<int> titleArea; };

    void timerCallback() override;
    void setState (State s);
    int layout (int innerWidth, bool apply, int& usedWidth);   // renvoie la hauteur du contenu
    int px (float v) const { return juce::roundToInt (v * scale); }
    juce::Font fontFor (float h, bool bold) const { return style.font ? style.font (h, bold) : juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain)); }
    bool fromTrigger (const juce::MouseEvent&) const;
    bool fromSelf (const juce::MouseEvent&) const;

    juce::String title;
    std::vector<Group> groups;
    juce::Component::SafePointer<juce::Component> trigger;
    FloatingStyle style;
    float scale = 1.f;
    Where where = Where::bottom;
    int maxWidth = 520;
    std::optional<juce::Rectangle<int>> anchor;
    std::vector<juce::Rectangle<int>> avoid;
    juce::Rectangle<int> lastArea, lastPlaced;

    State state = State::closed;
    bool interacting = false, dragged = false, wasLockedAtDown = false, defaultClick = false;
    bool suppressHoverUntilLeave = false;
    juce::Point<int> downPos;
    juce::uint32 lastInside = 0, pendingCloseAt = 0, animStart = 0;
    juce::DropShadower shadower { juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 14, { 0, 4 }) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FloatingPanel)
};
} // namespace venom
