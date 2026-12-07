#pragma once
// ravenn 2.8 : couche statique mise en cache (cadre, grille, textes d un visualiseur).
// Rendue a la resolution PHYSIQUE de l ecran (zoom / 4K) : reste nette quel que soit le zoom,
// et n est redessinee que si la taille, l echelle ou la cle changent.
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace ui
{
struct LayerCache
{
    juce::Image img;
    juce::Rectangle<int> area;
    float scale = 0.f;
    juce::int64 key = -1;

    void invalidate() noexcept { key = -1; }

    // dessine la couche (la reconstruit si besoin avec draw, en coordonnees du composant)
    void paint (juce::Graphics& g, juce::Rectangle<int> r, juce::int64 k, const std::function<void (juce::Graphics&)>& draw)
    {
        const float px = juce::jlimit (1.f, 4.f, g.getInternalContext().getPhysicalPixelScaleFactor());
        if (! img.isValid() || r != area || px != scale || k != key)
        {
            area = r; scale = px; key = k;
            img = juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt (r.getWidth() * px)),
                               juce::jmax (1, juce::roundToInt (r.getHeight() * px)), true);
            juce::Graphics ig (img);
            ig.addTransform (juce::AffineTransform::translation ((float) -r.getX(), (float) -r.getY()).scaled (px));
            draw (ig);
        }
        g.setOpacity (1.f);   // drawImage reprend l opacite de la couleur courante
        g.drawImage (img, r.toFloat());
    }
};
}
