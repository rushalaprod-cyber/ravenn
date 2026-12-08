// ravenn 2.10 : mini-menus contextuels VENOM (systeme commun, reutilisable dans les autres plugins)
//
// Trois niveaux : l interface principale (le visualiseur et 1 a 3 commandes), le mini-menu (4 ou 5
// reglages) et la page "avance" du meme menu. Le menu s ouvre a la SELECTION (un point, une pastille
// "reglages"), jamais au survol, et reste ouvert jusqu a ce qu on le ferme (croix, pastille, clic sur
// le fond sans glisser, changement de page). Une seule page de contenu est visible a la fois :
// "avance" remplace le contenu principal dans le meme cadre, donc le menu garde toujours la meme
// taille (il reste sous un quart du visualiseur). Ouvrir / fermer ne touche a aucun parametre.
//
// Le menu ne connait ni le DSP ni le hub : la page fournit ses controles, et l editeur declare
// le menu (conteneur) et chaque controle au hub de l ecosysteme avec des ids stables.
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
    enum class State { closed, hover, locked };   // 2.10 : "hover" n est plus utilise (pas d ouverture au survol)
    enum class Where { bottom, top, autoVertical, nearAnchor };   // conserve pour compatibilite : le placement est automatique
    enum class Page { main, advanced };

    /** controle du menu ; taille a l echelle 1. caption = petit titre au-dessus (segments sans nom) */
    struct Item { juce::Component* comp = nullptr; int w = 60, h = 24; juce::String caption; juce::Rectangle<int> captionArea {}; };
    /** zone a ne pas recouvrir (coordonnees du parent) ; weight = importance */
    struct Avoid { juce::Rectangle<int> r; int weight = 1; };

    explicit FloatingPanel (const juce::String& panelTitle);
    ~FloatingPanel() override;

    //== contenu
    /** stacked = controles empiles en colonne (ex. deux rangees de pastilles sous un meme titre) */
    void addGroup (const juce::String& groupTitle, std::vector<Item> items, Page page = Page::main, bool stacked = false);
    void clearGroups();
    int getNumGroups() const { return (int) groups.size(); }
    bool hasAdvanced() const;
    /** commandes de l en-tete, sur la ligne du titre (a droite), visibles sur les deux pages */
    void setHeaderItems (std::vector<Item> items);
    /** ligne sous le titre, visible sur les deux pages (ex. mode, solo, bypass du multibande) */
    void setHeaderBand (std::vector<Item> items);
    /** texte d aide sous un groupe (ex. "actif avec glue on"), vide = aucun */
    void setGroupNote (const juce::String& groupTitle, const juce::String& note);

    //== declencheur, echelle, placement
    void attachTo (juce::Component& trigger);
    void setScale (float s) { scale = s; }
    void setStyle (FloatingStyle s) { style = std::move (s); repaint(); }
    void setWhere (Where w) { where = w; }
    void setMaxWidth (int unscaled) { maxWidth = unscaled; }
    /** ce qui a ouvert le menu (point, pastille), coordonnees du parent : le menu se pose a cote, sans le couvrir */
    void setAnchor (std::optional<juce::Rectangle<int>> a) { anchor = a; }
    /** zones a ne pas recouvrir (coordonnees du parent) */
    void setAvoid (std::vector<juce::Rectangle<int>> r) { avoid.clear(); for (auto& x : r) avoid.push_back ({ x, 1 }); }
    void setAvoid (std::vector<Avoid> r) { avoid = std::move (r); }
    /** taille et position dans la zone autorisee (coordonnees du parent). Ne change pas l etat. */
    juce::Rectangle<int> computeBounds (juce::Rectangle<int> area) const;
    /** pose le menu dans la zone (a appeler dans le resized() du parent, avant skin.applyLayout()) */
    void place (juce::Rectangle<int> area);
    /** taille minimale des controles a petite echelle (1 = aucune) : un potard ne descend pas sous 46 px */
    static constexpr int minKnobPx = 46;

    //== etats
    State getState() const noexcept { return state; }
    bool isOpen() const noexcept { return state != State::closed; }
    bool isLocked() const noexcept { return state == State::locked; }
    bool isInteracting() const noexcept { return interacting; }
    void open (bool locked = true);
    void lock() { open (true); }
    void close();
    void toggle() { if (isOpen()) close(); else open (true); }
    /** page affichee : principale ou avancee (le menu garde la meme taille) */
    bool showingAdvanced() const noexcept { return page == Page::advanced; }
    void showAdvanced (bool adv, bool notify = false);
    std::function<void (bool)> onAdvancedChanged;
    void testTick() { timerCallback(); }   // tests : un pas du minuteur
    void finishAnimation() { animStart = 0; setAlpha (isOpen() ? 1.f : 0.f); setTransform ({}); }

    /** La page traite elle-meme le clic sur le visualiseur (ex. multibande : point = selection).
        Retourner true = le comportement par defaut (clic sur le fond = fermer) est saute. */
    std::function<bool (const juce::MouseEvent&)> onTriggerMouseDown;
    std::function<void (State)> onStateChange;
    /** a l ouverture, si la meilleure place a change : le parent refait sa mise en page (puis skin.applyLayout()) */
    std::function<void()> onNeedsRelayout;
    /** vrai = le menu ne doit pas s afficher (masque depuis le hub de l ecosysteme) */
    std::function<bool()> isSuppressed;
    std::function<juce::Rectangle<int>()> hoverArea;   // (2.9, inutilise en 2.10)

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
    juce::TextButton advBtn;   // "avance" / "principal"

    static constexpr int clickCloseDelayMs = 260, animMs = 150;
    static constexpr int hideDelayMs = 300;   // (2.9, inutilise en 2.10)

private:
    struct Group { juce::String title, note; std::vector<Item> items; Page page = Page::main; bool stacked = false; juce::Rectangle<int> titleArea, noteArea; };

    void timerCallback() override;
    void setState (State s);
    int layout (Page pg, int innerWidth, bool apply, int& usedWidth);   // renvoie la hauteur du contenu
    int headerHeight() const;
    int footerHeight() const;
    int headerItemsWidth() const;
    void applyPageVisibility();
    int px (float v) const { return juce::roundToInt (v * scale); }
    int knobPx (int unscaled) const { return unscaled >= 50 ? juce::jmax (juce::jmin (unscaled, minKnobPx), px ((float) unscaled)) : px ((float) unscaled); }
    juce::Font fontFor (float h, bool bold) const { return style.font ? style.font (h, bold) : juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain)); }
    bool fromTrigger (const juce::MouseEvent&) const;
    bool fromSelf (const juce::MouseEvent&) const;

    juce::String title;
    std::vector<Group> groups;
    std::vector<Item> headerItems;
    std::vector<Item> headerBand;
    juce::Component::SafePointer<juce::Component> trigger;
    FloatingStyle style;
    float scale = 1.f;
    Where where = Where::bottom;
    Page page = Page::main;
    int maxWidth = 360;
    std::optional<juce::Rectangle<int>> anchor;
    std::vector<Avoid> avoid;
    juce::Rectangle<int> lastArea, lastPlaced;

    State state = State::closed;
    bool interacting = false, dragged = false, wasLockedAtDown = false, defaultClick = false;
    juce::Point<int> downPos;
    juce::uint32 pendingCloseAt = 0, animStart = 0;
    juce::DropShadower shadower { juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 14, { 0, 4 }) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FloatingPanel)
};
} // namespace venom
