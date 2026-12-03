// ravenn : style ASCENSION. Nef de marbre en perspective, sol miroir, rayons de lumiere, brume,
// panneaux en marbre noir a filet d'or, potards en marbre blanc a anneau d'or.
// Textures CC0 : ambientCG Marble016 / Marble021, Poly Haven concrete_wall_008.
#include "PluginEditor.h"
#include <BinaryData.h>

namespace ui
{
    static juce::Image tex (const char* key)
    {
        using namespace juce;
        return cachedTexture (String ("src_") + key, [key]
        {
            const String k (key);
            if (k == "black")    return ImageCache::getFromMemory (BinaryData::marble_black_jpg, BinaryData::marble_black_jpgSize).convertedToFormat (Image::ARGB);
            if (k == "white")    return ImageCache::getFromMemory (BinaryData::marble_white_jpg, BinaryData::marble_white_jpgSize).convertedToFormat (Image::ARGB);
            return ImageCache::getFromMemory (BinaryData::concrete_jpg, BinaryData::concrete_jpgSize).convertedToFormat (Image::ARGB);
        });
    }

    static juce::Colour sampleWrap (const juce::Image::BitmapData& d, int w, int h, double u, double v)
    {
        int x = (int) std::floor (u) % w; if (x < 0) x += w;
        int y = (int) std::floor (v) % h; if (y < 0) y += h;
        return d.getPixelColour (x, y);
    }

    // Sol en marbre noir vu en perspective (calcule pixel par pixel, une seule fois)
    static juce::Image makeFloor (int w, int h, float horizon)
    {
        using namespace juce;
        Image src = tex ("black");
        Image out (Image::ARGB, w, h, true, SoftwareImageType());
        Image::BitmapData sd (src, Image::BitmapData::readOnly);
        Image::BitmapData od (out, Image::BitmapData::writeOnly);
        const int tw = src.getWidth(), th = src.getHeight();
        const float cx = (float) w * 0.5f;
        for (int y = 0; y < h; ++y)
        {
            const float dy = (float) y - horizon;
            if (dy < 1.f) continue;
            const double z = (double) h * 0.55 / dy;                 // profondeur
            const float fade = jlimit (0.f, 1.f, dy / ((float) h - horizon));
            for (int x = 0; x < w; ++x)
            {
                const double u = ((double) x - cx) * z * 0.9, v = z * 240.0;
                auto c = sampleWrap (sd, tw, th, u, v);
                // plus sombre au loin + reflet lumineux au centre (le "chemin" de lumiere sur le sol mouille)
                const float lane = std::exp (-std::pow (((float) x - cx) / ((float) w * 0.16f), 2.f));
                const float bright = 0.30f + 0.55f * fade + 0.55f * lane * (1.f - fade * 0.6f);
                od.setPixelColour (x, y, c.withMultipliedBrightness (bright));
            }
        }
        return out;
    }

    void drawAscensionBackground (juce::Graphics& g, juce::Rectangle<float> a)
    {
        using namespace juce;
        const float px = jmax (1.f, g.getInternalContext().getPhysicalPixelScaleFactor());
        const float W = a.getWidth(), H = a.getHeight(), horizon = H * 0.46f, cx = W * 0.5f;
        // ciel / brume
        g.setGradientFill (ColourGradient (Colour (0xff3c3a36), cx, horizon * 0.4f, Colour (0xff060606), cx, 0, true));
        g.fillRect (a);
        g.setGradientFill (ColourGradient (Colour (0xffe9e4d8).withAlpha (0.55f), cx, horizon, Colours::transparentWhite, cx, horizon - H * 0.35f, true));
        g.fillRect (a);
        // sol en perspective
        {
            const int fw = roundToInt (W * px * 0.5f), fh = roundToInt (H * px * 0.5f);   // demi-resolution, puis lisse
            auto fl = cachedTexture ("asc_floor" + String (fw) + "x" + String (fh), [&] { return makeFloor (fw, fh, (float) fh * 0.46f); });
            g.drawImage (fl, a, RectanglePlacement::stretchToFit);
        }
        // colonnes : marbre blanc et monolithes de beton, de loin vers pres, avec leur reflet dans le sol
        auto white = tex ("white"), conc = tex ("concrete");
        struct C { float z; float side; bool mono; };
        std::vector<C> cols;
        if (false) for (int i = 11; i >= 0; --i) for (float s : { -1.f, 1.f }) cols.push_back   // 2.6 : piliers retires (juges laids)
             ({ 1.f + (float) i * 0.9f, s, i % 3 == 2 });
        const float f = W * 0.42f;
        for (auto& c : cols)
        {
            const float xw = (c.mono ? 0.26f : 0.2f), X = 0.95f + (c.mono ? 0.1f : 0.f);
            const float sx = cx + c.side * X * f / c.z, cw = xw * f / c.z;
            const float top = horizon - 2.6f * f / c.z, bottom = horizon + 0.55f * f / c.z;
            auto r = Rectangle<float> (sx - cw * 0.5f, top, cw, bottom - top);
            const float shade = jlimit (0.15f, 1.f, 1.15f - c.z * 0.085f);
            {
                Graphics::ScopedSaveState ss (g);
                g.reduceClipRegion (r.toNearestInt());
                g.drawImage (c.mono ? conc : white, r.withWidth (jmax (r.getWidth(), r.getHeight() * 0.3f)), RectanglePlacement::fillDestination);
                g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.55f), r.getX(), 0, Colours::white.withAlpha (0.12f), r.getCentreX(), 0, false));
                g.fillRect (r.withWidth (r.getWidth() * 0.55f));
                g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.10f), r.getCentreX(), 0, Colours::black.withAlpha (0.6f), r.getRight(), 0, false));
                g.fillRect (r.withLeft (r.getCentreX()));
                g.setColour (Colours::black.withAlpha (1.f - shade));
                g.fillRect (r);
                if (c.mono) { g.setColour (Colours::black.withAlpha (0.35f)); g.fillRect (r); }
            }
            // reflet
            auto rr = Rectangle<float> (r.getX(), bottom, r.getWidth(), (bottom - top) * 0.45f);
            g.setGradientFill (ColourGradient ((c.mono ? Colour (0xff2a2a2a) : Colour (0xffd8d4cb)).withAlpha (0.22f * shade), 0, bottom,
                                               Colours::transparentBlack, 0, rr.getBottom(), false));
            g.fillRect (rr);
        }
        // rayons divins
        for (int i = 0; i < 5; ++i)
        {
            const float ang = -0.32f + 0.16f * (float) i, spread = 0.035f + 0.01f * (float) (i % 2);
            Path p;
            p.startNewSubPath (cx, -H * 0.05f);
            p.lineTo (cx + std::tan (ang - spread) * H * 1.2f, H * 1.1f);
            p.lineTo (cx + std::tan (ang + spread) * H * 1.2f, H * 1.1f);
            p.closeSubPath();
            g.setGradientFill (ColourGradient (Colour (0xfffff6e2).withAlpha (0.11f), cx, 0, Colours::transparentWhite, cx, H * 0.85f, false));
            g.fillPath (p);
        }
        // brume a l'horizon + vignette
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.20f), cx, horizon, Colours::transparentWhite, cx, horizon - H * 0.12f, false));
        g.fillRect (Rectangle<float> (0, horizon - H * 0.12f, W, H * 0.12f));
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.14f), cx, horizon, Colours::transparentWhite, cx, horizon + H * 0.10f, false));
        g.fillRect (Rectangle<float> (0, horizon, W, H * 0.10f));
        g.setGradientFill (ColourGradient (Colours::transparentBlack, cx, H * 0.45f, Colours::black.withAlpha (0.75f), 0, H, true));
        g.fillRect (a);
    }

    // Panneau : dalle de marbre noir, filet d'or, arete de lumiere, ombre portee
    void drawMarblePanel (juce::Graphics& g, juce::Rectangle<float> a, juce::Colour accent, float s)
    {
        using namespace juce;
        juce::ignoreUnused (accent);
        const float rad = 8.f * s;
        for (int i = 6; i >= 1; --i)
        {
            g.setColour (Colours::black.withAlpha (0.10f));
            g.fillRoundedRectangle (a.expanded ((float) i * 1.8f * s).translated (0, (float) i * 2.f * s), rad + (float) i * 1.8f * s);
        }
        {
            Graphics::ScopedSaveState ss (g);
            Path p; p.addRoundedRectangle (a, rad);
            g.reduceClipRegion (p);
            auto bl = tex ("black");
            // marbre a l'echelle (pas etire) : on remplit en tuiles
            // marbre poli semi-translucide : la nef transparait derriere (profondeur)
            const float t = 420.f * s;
            g.setColour (Colours::black.withAlpha (0.30f));
            g.fillRect (a);
            g.setOpacity (0.62f);
            for (float y = a.getY(); y < a.getBottom(); y += t)
                for (float x = a.getX(); x < a.getRight(); x += t)
                    g.drawImage (bl, Rectangle<float> (x, y, t, t), RectanglePlacement::stretchToFit);
            g.setOpacity (1.f);
            g.setColour (Colours::black.withAlpha (0.18f));
            g.fillRect (a);
            g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.10f), a.getX(), a.getY(), Colours::transparentWhite, a.getX(), a.getY() + a.getHeight() * 0.25f, false));
            g.fillRect (a);
            g.setGradientFill (ColourGradient (Colours::transparentBlack, a.getX(), a.getY() + a.getHeight() * 0.5f, Colours::black.withAlpha (0.45f), a.getX(), a.getBottom(), false));
            g.fillRect (a);
        }
        g.setColour (Colours::white.withAlpha (0.18f));
        g.drawRoundedRectangle (a.reduced (0.5f), rad, 1.f);
        // filet d'or
        const Colour gold (0xffd8c08a);
        g.setGradientFill (ColourGradient (gold.withAlpha (0.f), a.getX() + 20.f * s, 0, gold.withAlpha (0.95f), a.getCentreX(), 0, true));
        g.fillRect (Rectangle<float> (a.getX() + 20.f * s, a.getY() + 4.f * s, a.getWidth() - 40.f * s, 1.2f * s));
    }

    // Potard : disque de marbre blanc, anneau d'or (valeur), graduations, aiguille sombre
    void drawMarbleKnob (juce::Graphics& g, juce::Rectangle<float> b, float pos, float zeroPos, float startAngle, float endAngle,
                         const juce::String& valueText)
    {
        using namespace juce;
        const float radius = b.getWidth() * 0.5f;
        const auto c = b.getCentre();
        const float px = jmax (1.f, g.getInternalContext().getPhysicalPixelScaleFactor());
        const Colour gold (0xffd8c08a);
        const float a1 = startAngle + pos * (endAngle - startAngle), a0 = startAngle + zeroPos * (endAngle - startAngle);
        // graduations
        for (int i = 0; i <= 20; ++i)
        {
            const float t = startAngle + (float) i / 20.f * (endAngle - startAngle);
            const auto p0 = c.getPointOnCircumference (radius * 0.97f, t), p1 = c.getPointOnCircumference (radius * (i % 5 == 0 ? 0.86f : 0.91f), t);
            g.setColour (Colours::white.withAlpha (i % 5 == 0 ? 0.6f : 0.28f));
            g.drawLine ({ p0, p1 }, i % 5 == 0 ? 1.4f : 0.9f);
        }
        // anneau d'or
        const float rr = radius * 0.80f, lw = jmax (2.f, radius * 0.06f);
        Path track; track.addCentredArc (c.x, c.y, rr, rr, 0.f, startAngle, endAngle, true);
        g.setColour (Colours::white.withAlpha (0.10f));
        g.strokePath (track, PathStrokeType (lw, PathStrokeType::curved, PathStrokeType::rounded));
        if (std::abs (a1 - a0) > 0.002f)
        {
            Path v; v.addCentredArc (c.x, c.y, rr, rr, 0.f, jmin (a0, a1), jmax (a0, a1), true);
            for (int i = 3; i >= 1; --i)
            {
                g.setColour (gold.withAlpha (0.10f));
                g.strokePath (v, PathStrokeType (lw * (1.f + (float) i), PathStrokeType::curved, PathStrokeType::rounded));
            }
            g.setColour (gold.brighter (0.2f));
            g.strokePath (v, PathStrokeType (lw, PathStrokeType::curved, PathStrokeType::rounded));
        }
        // disque de marbre blanc (image ronde en cache, a la resolution de l'ecran)
        const float rd = radius * 0.66f;
        g.setColour (Colours::black.withAlpha (0.55f));
        g.fillEllipse (c.x - rd, c.y - rd + rd * 0.16f, rd * 2.f, rd * 2.f);
        const int d = roundToInt (rd * 2.f * px);
        auto disc = cachedTexture ("asc_knob" + String (d), [&]
        {
            Image src = tex ("white");
            Image img (Image::ARGB, jmax (2, d), jmax (2, d), true, SoftwareImageType());
            Graphics gg (img);
            Path cp; cp.addEllipse (0, 0, (float) d, (float) d);
            gg.reduceClipRegion (cp);
            gg.drawImage (src, Rectangle<float> (0, 0, (float) d * 1.6f, (float) d * 1.6f).translated ((float) -d * 0.3f, (float) -d * 0.3f), RectanglePlacement::stretchToFit);
            gg.setColour (Colours::white.withAlpha (0.28f));
            gg.fillEllipse (0, 0, (float) d, (float) d);
            gg.setGradientFill (ColourGradient (Colours::white.withAlpha (0.55f), (float) d * 0.35f, (float) d * 0.2f, Colours::black.withAlpha (0.22f), (float) d * 0.7f, (float) d, true));
            gg.fillEllipse (0, 0, (float) d, (float) d);
            return img;
        });
        g.drawImage (disc, Rectangle<float> (rd * 2.f, rd * 2.f).withCentre (c), RectanglePlacement::stretchToFit);
        g.setColour (Colours::white.withAlpha (0.55f));
        g.drawEllipse (c.x - rd + 0.5f, c.y - rd + 0.5f, rd * 2.f - 1.f, rd * 2.f - 1.f, 0.8f);
        // aiguille gravee
        const auto q0 = c.getPointOnCircumference (rd * 0.35f, a1), q1 = c.getPointOnCircumference (rd * 0.90f, a1);
        g.setColour (Colour (0xff1a1714));
        g.drawLine ({ q0, q1 }, jmax (1.6f, rd * 0.07f));
        // valeur
        g.setColour (Colour (0xff23201b));
        g.setFont (font (jmax (7.5f, rd * 0.30f), true));
        g.drawFittedText (valueText, Rectangle<float> (rd * 1.4f, rd * 0.5f).withCentre (c.translated (0, rd * 0.30f)).toNearestInt(), Justification::centred, 1, 0.7f);
    }
}

namespace ui
{
    // Halo celeste + ailes de marbre derriere le reglage heros
    void drawHeroHalo (juce::Graphics& g, juce::Rectangle<float> kb, float s)
    {
        using namespace juce;
        const auto c = kb.getCentre();
        const float r = jmin (kb.getWidth(), kb.getHeight()) * 0.5f;
        const Colour gold (0xffd8c08a);
        // anneaux celestes
        for (int i = 0; i < 3; ++i)
        {
            const float rr = r * (1.08f + 0.1f * (float) i);
            g.setColour (Colours::white.withAlpha (0.10f - 0.025f * (float) i));
            g.drawEllipse (c.x - rr, c.y - rr, rr * 2.f, rr * 2.f, 1.f);
        }
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.16f), c.x, c.y, Colours::transparentWhite, c.x + r * 1.4f, c.y, true));
        g.fillEllipse (c.x - r * 1.4f, c.y - r * 1.4f, r * 2.8f, r * 2.8f);
    }

    // Matiere venom : vrilles noires brillantes et mouillees qui montent du bas
    void drawVenom (juce::Graphics& g, juce::Rectangle<float> a, float s)
    {
        using namespace juce;
        Random rng (7);
        const Colour ink (0xff030304);
        for (int i = 0; i < 9; ++i)
        {
            const float bx = a.getX() + a.getWidth() * (0.04f + 0.115f * (float) i + rng.nextFloat() * 0.03f);
            const float by = a.getBottom() + 10.f * s;
            const float height = a.getHeight() * (0.45f + rng.nextFloat() * 0.5f);
            const float w0 = (16.f + rng.nextFloat() * 18.f) * s;
            Path t;
            t.startNewSubPath (bx, by);
            const float sw = (rng.nextFloat() - 0.5f) * 80.f * s;
            t.cubicTo (bx + sw, by - height * 0.35f, bx - sw * 0.8f, by - height * 0.7f, bx + sw * 0.4f, by - height);
            // tige qui s'affine : plusieurs traits de plus en plus fins
            for (int k = 0; k < 6; ++k)
            {
                const float wk = w0 * (1.f - (float) k * 0.15f);
                g.setColour (ink.withAlpha (0.92f));
                g.strokePath (t, PathStrokeType (wk, PathStrokeType::curved, PathStrokeType::rounded),
                              AffineTransform::scale (1.f, 1.f - (float) k * 0.12f, bx, by));
            }
            // reflet mouille le long du bord eclaire
            g.setColour (Colours::white.withAlpha (0.22f));
            g.strokePath (t, PathStrokeType (jmax (1.f, w0 * 0.12f), PathStrokeType::curved, PathStrokeType::rounded),
                          AffineTransform::translation (-w0 * 0.22f, -w0 * 0.06f).scaled (1.f, 0.9f, bx, by));
            // flaque a la base + gouttes brillantes
            g.setColour (ink);
            g.fillEllipse (bx - w0 * 3.f, by - w0 * 0.9f, w0 * 6.f, w0 * 2.f);
            g.setColour (Colours::white.withAlpha (0.18f));
            g.drawEllipse (bx - w0 * 2.4f, by - w0 * 0.75f, w0 * 3.f, w0 * 0.5f, 1.f);
            for (int d = 0; d < 3; ++d)
            {
                const float py = by - height * (0.25f + 0.25f * (float) d), pxx = bx + (rng.nextFloat() - 0.5f) * 20.f * s;
                g.setColour (Colours::white.withAlpha (0.35f));
                g.fillEllipse (pxx, py, 2.f * s, 1.4f * s);
            }
        }
    }
}
