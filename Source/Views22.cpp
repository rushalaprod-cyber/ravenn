// ravenn 2.2 / 2.3 : design VENOM (orbe de liquide noir, boutons usines, panneaux sobres, fond noir en perspective)
#include "PluginEditor.h"
#include <BinaryData.h>
#include <unordered_map>

namespace
{
    constexpr int NT = 128;   // texture de bruit periodique NT x NT

    std::vector<float> makeNoise()
    {
        // somme d'octaves de bruit de valeur periodique
        std::vector<float> out ((size_t) (NT * NT), 0.f);
        juce::Random rng (2207);
        float amp = 0.5f, total = 0.f;
        for (int cells : { 4, 8, 16, 32 })
        {
            std::vector<float> grid ((size_t) (cells * cells));
            for (auto& v : grid) v = rng.nextFloat();
            for (int y = 0; y < NT; ++y)
                for (int x = 0; x < NT; ++x)
                {
                    const float fx = (float) x * cells / NT, fy = (float) y * cells / NT;
                    const int x0 = (int) fx, y0 = (int) fy, x1 = (x0 + 1) % cells, y1 = (y0 + 1) % cells;
                    float tx = fx - (float) x0, ty = fy - (float) y0;
                    tx = tx * tx * (3.f - 2.f * tx); ty = ty * ty * (3.f - 2.f * ty);
                    const float a = grid[(size_t) (y0 * cells + x0)], b = grid[(size_t) (y0 * cells + x1)];
                    const float c = grid[(size_t) (y1 * cells + x0)], d = grid[(size_t) (y1 * cells + x1)];
                    const float top = a + (b - a) * tx, bot = c + (d - c) * tx;
                    out[(size_t) (y * NT + x)] += amp * (top + (bot - top) * ty);
                }
            total += amp; amp *= 0.5f;
        }
        for (auto& v : out) v /= total;
        return out;
    }

    inline float tex (const std::vector<float>& n, float u, float v)   // u, v en "tours" de texture (periodique)
    {
        u -= std::floor (u); v -= std::floor (v);
        const float fx = u * NT, fy = v * NT;
        const int x0 = (int) fx % NT, y0 = (int) fy % NT, x1 = (x0 + 1) % NT, y1 = (y0 + 1) % NT;
        const float tx = fx - std::floor (fx), ty = fy - std::floor (fy);
        const float a = n[(size_t) (y0 * NT + x0)], b = n[(size_t) (y0 * NT + x1)];
        const float c = n[(size_t) (y1 * NT + x0)], d = n[(size_t) (y1 * NT + x1)];
        const float top = a + (b - a) * tx, bot = c + (d - c) * tx;
        return top + (bot - top) * ty;
    }

    inline float smin (float a, float b, float k)
    {
        const float h = juce::jlimit (0.f, 1.f, 0.5f + 0.5f * (b - a) / k);
        return b + (a - b) * h - k * h * (1.f - h);
    }

    inline float capsule (float px, float py, float ax, float ay, float bx, float by, float r)
    {
        const float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
        const float h = juce::jlimit (0.f, 1.f, (pax * bax + pay * bay) / (bax * bax + bay * bay + 1e-9f));
        return std::hypot (pax - bax * h, pay - bay * h) - r;
    }

    constexpr float RO = 0.80f;    // rayon de l'orbe dans l'espace du rendu
    constexpr float X0 = -1.05f, X1 = 1.05f, Y0 = -1.05f, Y1 = 2.30f;   // 2.3b : les gouttes tombent plus bas   // etendue de l'image (unites de rayon)
    constexpr int ND = 6;          // gouttes
}

//==============================================================================
OrbView::OrbView (RavennProcessor& p)
    : proc (p),
      att (*p.apvts.getParameter ("intensity"), [this] (float v) { val = v / 100.f; repaint(); if (onValue) onValue (v); }, nullptr)
{
    static const std::vector<float> shared = makeNoise();
    noise = shared;
    att.sendInitialUpdate();
    setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
    setRepaintsOnMouseActivity (false);
    setTooltip (ui::tr ("INTENSITY ajoute une couche bonus par-dessus tes réglages : impact (kick), grave riche, profondeur, glue et mordant. 0 = rien (tes réglages tels quels), 100 = le maximum. Double-clic = 0."));
    getProperties().set ("title", "intensity");
    startTimerHz (30);
}

float OrbView::value() const { return val; }

juce::Rectangle<float> OrbView::orbArea() const
{
    // rayon de l'orbe : laisse de la place a l'anneau, aux gouttes et a la valeur en dessous
    const float w = (float) getWidth(), h = (float) getHeight();
    const float r = juce::jmin (w / 2.6f, h / 3.45f);
    return { w * 0.5f - r, r * 1.26f - r, 2.f * r, 2.f * r };
}

void OrbView::timerCallback()
{
    if (proc.uiIdle()) { if (std::abs (value() - idleVal) < 1.0e-4f && flash <= 0.f && level < 0.002f) return; idleVal = value(); }   // 2.8 : en silence, seulement si la valeur bouge
    if (proc.apvts.getRawParameterValue ("bypass")->load() > 0.5f) return;   // 2.6 : visualiseurs en pause quand ravenn est bypasse
    if (! isShowing()) return;
    const float pk = proc.orbPeakAcc.exchange (0.f);
    level += 0.35f * (juce::jlimit (0.f, 1.f, pk) - level);
    t += 1.f / 30.f;
    flash = juce::jmax (0.f, flash - 1.f / 30.f / 0.9f);
    render();
    repaint();
}

void OrbView::render()
{
    using namespace juce;
    const auto oa = orbArea();
    const float R = oa.getWidth() * 0.5f;
    if (R < 8.f) return;

    // 1) calcul a basse resolution : distance a la surface + couleur (le plus cher)
    const int W = jlimit (60, 160, roundToInt ((X1 - X0) * R)), H = roundToInt ((float) W * (Y1 - Y0) / (X1 - X0));
    // 2) image finale a la resolution physique de l'ecran (bords et gouttes nets, jusqu'en 4K)
    const int HW = jlimit (W, 600, roundToInt ((X1 - X0) * R * pxScale)), HH = roundToInt ((float) HW * (Y1 - Y0) / (X1 - X0));
    if (img.getWidth() != HW || img.getHeight() != HH) img = Image (Image::ARGB, HW, HH, true);
    sdfLo.assign ((size_t) (W * H), 1.f);
    colLo.assign ((size_t) (W * H * 3), 0.f);

    const float K = val, L = level, T = t;
    const float K2 = K * K;
    const auto acc = ui::violet;
    const float sA[3] = { acc.getFloatRed() * 0.45f, acc.getFloatGreen() * 0.45f, acc.getFloatBlue() * 0.55f };
    const float sB[3] = { jmin (1.f, acc.getFloatRed() * 1.1f), jmin (1.f, acc.getFloatGreen() * 1.1f), jmin (1.f, acc.getFloatBlue() * 1.1f) };
    const float on = jlimit (0.f, 1.f, (K - 0.02f) / 0.13f);
    const float fall = jlimit (0.f, 1.f, (K - 0.55f) / 0.25f);
    const float sag = 1.f + 0.20f * K2;               // le bas s'affaisse sous son poids
    const float goo = 0.08f + 0.08f * K;              // fusion plus visqueuse quand on monte

    struct Drip { float x, y0, len, r, dx, dy, dr, str; bool used; };
    Drip dr[ND];
    for (int i = 0; i < ND; ++i)
    {
        const float fi = (float) i;
        const bool used = i < 4 || K > 0.45f + 0.12f * (float) (i - 4);   // plus de gouttes vers 100
        const float x = -0.52f + 0.208f * fi + 0.025f * std::sin (T * 0.25f + fi * 1.7f);
        const float len = std::pow (K, 1.3f) * (0.09f + 0.22f * (0.5f + 0.5f * std::sin (T * (0.22f + 0.04f * fi) + fi * 2.1f)))
                          + 0.05f * L * K * (float) (i % 2);
        const float y0 = -std::sqrt (jmax (0.f, RO * RO - x * x)) * sag + 0.05f;
        float ph = T * (0.16f + 0.05f * fi) + fi * 0.37f; ph -= std::floor (ph);
        const float rr = (0.022f + 0.012f * K) * (1.f - jlimit (0.f, 1.f, (ph - 0.75f) / 0.25f));
        const float tip = y0 - len - 0.03f;
        const float dy = tip - 0.02f - ph * ph * 0.95f;   // 2.3b : chute plus longue, jusqu en bas de la vue
        const float str = ph < 0.45f ? 0.007f * (1.f - ph / 0.45f) : -1.f;   // filament gluant juste apres le detachement
        dr[i] = { x, y0, len, 0.018f + 0.016f * K + 0.008f * (float) ((i + 1) % 2), x, dy, rr, str, used };
    }
    auto sdf = [&] (float px, float py)
    {
        float d = std::hypot (px, py < 0.f ? py / sag : py) - RO;
        if (on <= 0.f) return d;
        const float push = (1.f - on) * 2.f;
        for (auto& q : dr)
        {
            if (! q.used) continue;
            d = smin (d, capsule (px, py, q.x, q.y0, q.x, q.y0 - q.len, q.r) + push, goo);
            d = smin (d, std::hypot (px - q.x, py - (q.y0 - q.len - 0.03f)) - (0.028f + 0.012f * K) + push, 0.05f);
            if (fall > 0.f)
            {
                const float fp = (1.f - fall) * 2.f;
                d = smin (d, std::hypot (px - q.dx, py - q.dy) - q.dr + fp, 0.012f);
                if (q.str > 0.f) d = smin (d, capsule (px, py, q.x, q.y0 - q.len - 0.03f, q.dx, q.dy, q.str) + fp, 0.01f);
            }
        }
        return d;
    };
    auto height = [&] (float px, float py) { const float d = sdf (px, py); return std::sqrt (jmax (0.f, -d * (2.f * RO + d))) / RO; };
    const float tt = T * 0.02f * (1.f - 0.5f * K);   // plus visqueux = plus lent
    auto field = [&] (float px, float py)
    {
        const float q1 = tex (noise, px * 0.32f + tt, py * 0.32f + tt * 0.7f);
        const float q2 = tex (noise, px * 0.32f + 0.37f - tt * 0.8f, py * 0.32f + 0.21f);
        const float w = 0.18f + 0.30f * K;
        return tex (noise, px * 0.45f + q1 * w + tt * 0.5f, py * 0.45f + q2 * w);
    };

    const float pix = (X1 - X0) * RO / (float) W;
    const float amp = 0.25f + 1.4f * std::pow (K, 1.5f) + 0.35f * L;
    auto toPx = [&] (int x) { return (X0 + (X1 - X0) * ((float) x + 0.5f) / (float) W) * RO; };
    auto toPy = [&] (int y) { return (Y0 + (Y1 - Y0) * ((float) y + 0.5f) / (float) H) * -RO; };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
        {
            const float px = toPx (x), py = toPy (y);
            const float d = sdf (px, py);
            sdfLo[(size_t) (y * W + x)] = d;
            if (d > 2.f * pix) continue;
            const float e = pix;
            const float hz = height (px, py);
            float nx = -(height (px + e, py) - hz) / e * 0.55f, ny = -(height (px, py + e) - hz) / e * 0.55f, nz = 1.f;
            const float f0 = field (px, py);
            const float sm = jlimit (0.f, 1.f, hz / 0.4f);
            nx += -(field (px + 0.01f, py) - f0) / 0.01f * 0.035f * amp * sm;
            ny += -(field (px, py + 0.01f) - f0) / 0.01f * 0.035f * amp * sm;
            const float nl = std::sqrt (nx * nx + ny * ny + nz * nz); nx /= nl; ny /= nl; nz /= nl;
            const float rx = 2.f * nz * nx, ry = 2.f * nz * ny, rz = 2.f * nz * nz - 1.f;
            // reflet de la boite a lumiere : bords doux
            const float bx = 1.f - jlimit (0.f, 1.f, (std::abs (rx + 0.08f) - 0.26f) / 0.16f);
            const float by = jlimit (0.f, 1.f, (ry - 0.46f) / 0.14f) * (1.f - jlimit (0.f, 1.f, (ry - 0.74f) / 0.14f));
            const float top = bx * by * jlimit (0.f, 1.f, (rz + 0.2f) / 0.5f);
            auto lobe = [&] (float lx, float ly, float lz, float pw)
            {
                const float ll = std::sqrt (lx * lx + ly * ly + lz * lz);
                return std::pow (jmax (0.f, (rx * lx + ry * ly + rz * lz) / ll), pw);
            };
            const float rim = lobe (-0.9f, 0.15f, 0.4f, 40.f), drip = lobe (0.6f, 0.5f, 0.6f, 70.f - 30.f * K);
            const float fres = std::pow (1.f - jmax (0.f, nz), 3.f);
            const float mixv = 0.5f + 0.5f * std::sin (f0 * 9.f + T * 0.2f);
            const float glint = std::pow (std::abs (std::sin (f0 * 9.f + T * 0.35f)), 90.f) * jlimit (0.f, 1.f, (hz - 0.15f) / 0.55f);
            const float sheenW = fres * (0.35f + 0.5f * K) + glint * (0.12f + 0.25f * K) + 0.012f + 0.25f * flash * fres;
            for (int k = 0; k < 3; ++k)
            {
                const float sh = sA[k] + (sB[k] - sA[k]) * mixv;
                colLo[(size_t) ((y * W + x) * 3 + k)] = 0.011f + sh * sheenW + 0.92f * top * top * 0.42f + 0.85f * (rim * 0.6f + drip * (0.5f + 0.3f * K))
                                                         + (k == 2 ? 0.05f * top * 0.42f : 0.f);
            }
        }

    // 2) image finale : distance interpolee (et recalculee exactement pres des bords), couleur interpolee
    const float sx = (float) W / (float) HW, sy = (float) H / (float) HH;
    const float pixHi = pix * sx;
    auto lerpAt = [&] (const std::vector<float>& a, int stride, int k, float fx, float fy)
    {
        fx = jlimit (0.f, (float) W - 1.001f, fx); fy = jlimit (0.f, (float) H - 1.001f, fy);
        const int x0 = (int) fx, y0 = (int) fy; const float tx = fx - (float) x0, ty = fy - (float) y0;
        auto at = [&] (int xx, int yy) { return a[(size_t) ((yy * W + xx) * stride + k)]; };
        const float top = at (x0, y0) + (at (x0 + 1, y0) - at (x0, y0)) * tx, bot = at (x0, y0 + 1) + (at (x0 + 1, y0 + 1) - at (x0, y0 + 1)) * tx;
        return top + (bot - top) * ty;
    };
    Image::BitmapData bd (img, Image::BitmapData::writeOnly);
    for (int y = 0; y < HH; ++y)
        for (int x = 0; x < HW; ++x)
        {
            const float fx = ((float) x + 0.5f) * sx - 0.5f, fy = ((float) y + 0.5f) * sy - 0.5f;
            float d = lerpAt (sdfLo, 1, 0, fx, fy);
            if (d > 3.f * pix) { bd.setPixelColour (x, y, Colours::transparentBlack); continue; }
            if (std::abs (d) < 3.f * pix)
                d = sdf ((X0 + (X1 - X0) * ((float) x + 0.5f) / (float) HW) * RO, (Y0 + (Y1 - Y0) * ((float) y + 0.5f) / (float) HH) * -RO);
            const float a = jlimit (0.f, 1.f, 0.5f - d / pixHi);
            if (a <= 0.f) { bd.setPixelColour (x, y, Colours::transparentBlack); continue; }
            const float r = lerpAt (colLo, 3, 0, fx, fy), gg = lerpAt (colLo, 3, 1, fx, fy), b = lerpAt (colLo, 3, 2, fx, fy);
            bd.setPixelColour (x, y, Colour::fromFloatRGBA (jlimit (0.f, 1.f, r), jlimit (0.f, 1.f, gg), jlimit (0.f, 1.f, b), a));
        }
}

void OrbView::paint (juce::Graphics& g)
{
    using namespace juce;
    const auto oa = orbArea();
    const float R = oa.getWidth() * 0.5f, cx = oa.getCentreX(), cy = oa.getCentreY();
    const float s = R / 130.f;
    const float ps = jlimit (1.f, 4.f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (std::abs (ps - pxScale) > 0.01f) { pxScale = ps; img = {}; }
    if (! img.isValid()) render();   // premier affichage (et captures) avant le premier tic
    constexpr float A0 = -2.356f, A1 = 2.356f;   // -135 / +135 degres

    // anneau : graduations fines, piste, arc d'accent, point blanc
    const float rr = R * 1.13f;
    for (int i = 0; i <= 40; ++i)
    {
        const float a = A0 + (A1 - A0) * (float) i / 40.f;
        const bool major = i % 10 == 0;
        const auto p0 = Point<float> (cx, cy).getPointOnCircumference (R * 1.24f, a);
        const auto p1 = Point<float> (cx, cy).getPointOnCircumference (major ? R * 1.19f : R * 1.215f, a);
        g.setColour (Colour (major ? 0xff77778a : 0xff3a3a42));
        g.drawLine ({ p0, p1 }, 0.9f * s);
    }
    Path track; track.addCentredArc (cx, cy, rr, rr, 0.f, A0, A1, true);
    g.setColour (Colour (0xff1f1f25));
    g.strokePath (track, PathStrokeType (2.f * s, PathStrokeType::curved, PathStrokeType::rounded));
    const float av = A0 + (A1 - A0) * val;
    if (val > 0.002f)
    {
        Path arc; arc.addCentredArc (cx, cy, rr, rr, 0.f, A0, av, true);
        if (dragging || flash > 0.f)   // pendant le reglage : halo doux autour de l'arc
        {
            g.setColour (ui::violet.withAlpha (0.18f + 0.25f * flash));
            g.strokePath (arc, PathStrokeType (6.f * s, PathStrokeType::curved, PathStrokeType::rounded));
        }
        g.setColour (ui::violet);
        g.strokePath (arc, PathStrokeType (2.f * s, PathStrokeType::curved, PathStrokeType::rounded));
    }
    const auto dot = Point<float> (cx, cy).getPointOnCircumference (rr, av);
    g.setColour (Colours::white);
    g.fillEllipse (Rectangle<float> ((dragging ? 7.f : 5.5f) * s, (dragging ? 7.f : 5.5f) * s).withCentre (dot));

    // moment fort (auto master fini, preset, A/B) : une onde de lumiere qui s'eloigne
    if (flash > 0.f)
    {
        const float k = 1.f - flash;
        g.setColour (ui::violet.withAlpha (0.35f * flash));
        g.drawEllipse (oa.expanded (R * (0.05f + 0.35f * k)), 1.5f * s);
    }

    // ombre portee douce sous l'orbe (ronde : aucun bord carre) puis l'orbe
    g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.7f), cx, cy + R * 0.08f, Colours::transparentBlack, cx + R * 1.1f, cy + R * 0.08f, true));
    g.fillEllipse (oa.translated (0, R * 0.08f).expanded (R * 0.1f));
    if (img.isValid())
    {
        Rectangle<float> dst (cx + X0 * R, cy + Y0 * R, (X1 - X0) * R, (Y1 - Y0) * R);
        Graphics::ScopedSaveState ss (g);
        g.setImageResamplingQuality (Graphics::highResamplingQuality);
        g.drawImage (img, dst);
    }

    // valeur + ce que fait INTENSITY
    auto tr = Rectangle<float> (cx - R * 1.3f, cy + R * 1.74f, R * 2.6f, R * 0.7f);
    g.setColour (ui::text);
    g.setFont (ui::font ((dragging ? 0.3f : 0.26f) * R));
    g.drawText (String (roundToInt (val * 100.f)), tr.removeFromTop (R * 0.32f), Justification::centred);
    g.setColour (ui::dim);
    g.setFont (ui::font (R * 0.1f, false, 0.06f));
    g.drawText ("intensity", tr.removeFromTop (R * 0.14f), Justification::centredTop);
    g.setColour (ui::dim.withAlpha (0.8f));
    g.setFont (ui::font (R * 0.082f, false, 0.06f));
    // 2.3b : couche bonus (0 = rien) : ce qu elle ajoute
    g.drawText (val < 0.005f ? String ("bonus layer off") : String ("+ impact  bass  depth  glue  bite"), tr.removeFromTop (R * 0.14f), Justification::centredTop);
}

void OrbView::mouseDown (const juce::MouseEvent&)  { dragStart = val; dragging = true; att.beginGesture(); }
void OrbView::mouseUp (const juce::MouseEvent&)    { dragging = false; att.endGesture(); repaint(); }
void OrbView::mouseDrag (const juce::MouseEvent& e)
{
    const float sens = e.mods.isShiftDown() ? 900.f : 240.f;
    const float v = juce::jlimit (0.f, 1.f, dragStart - (float) e.getDistanceFromDragStartY() / sens);
    att.setValueAsPartOfGesture (v * 100.f);
}
void OrbView::mouseDoubleClick (const juce::MouseEvent&) { att.setValueAsCompleteGesture (0.f); }
void OrbView::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    att.setValueAsCompleteGesture (juce::jlimit (0.f, 100.f, val * 100.f + (w.deltaY > 0 ? 1.f : -1.f)));
}

//==============================================================================
namespace ui
{
    void drawVenomKnob (juce::Graphics& g, juce::Rectangle<float> b, float pos, float zero, float a0, float a1, juce::Colour accent, float glow, float zoom)
    {
        using namespace juce;
        const float r = b.getWidth() * 0.5f;
        const auto c = b.getCentre();
        const float lw = jmax (1.6f, r * 0.05f);
        const float tr = r * 0.92f;
        Path track; track.addCentredArc (c.x, c.y, tr, tr, 0.f, a0, a1, true);
        g.setColour (Colour (0xff1f1f25));
        g.strokePath (track, PathStrokeType (lw, PathStrokeType::curved, PathStrokeType::rounded));
        const float az = a0 + zero * (a1 - a0), ap = a0 + pos * (a1 - a0);
        if (std::abs (ap - az) > 0.002f)
        {
            Path v; v.addCentredArc (c.x, c.y, tr, tr, 0.f, jmin (az, ap), jmax (az, ap), true);
            if (glow > 0.f)   // pendant le reglage : halo doux de l'arc
            {
                g.setColour (accent.withAlpha (0.16f * glow));
                g.strokePath (v, PathStrokeType (lw * 3.2f, PathStrokeType::curved, PathStrokeType::rounded));
            }
            g.setColour (accent);
            g.strokePath (v, PathStrokeType (lw, PathStrokeType::curved, PathStrokeType::rounded));
        }
        // corps : ombre, degrade, stries, chapeau, reflet
        const float kr = r * 0.72f * zoom;   // 2.4b : seul le bouton grossit au survol
        g.setColour (Colours::black.withAlpha (0.6f));
        g.fillEllipse (Rectangle<float> (kr * 2.f, kr * 2.f).withCentre (c.translated (0, kr * 0.08f)));
        g.setGradientFill (ColourGradient (Colour (0xff3a3a42).brighter (0.12f * glow), c.x - kr * 0.2f, c.y - kr * 0.44f, Colour (0xff0c0c0e), c.x + kr * 0.5f, c.y + kr, true));
        g.fillEllipse (Rectangle<float> (kr * 2.f, kr * 2.f).withCentre (c));
        g.setColour (Colour (0xff2c2c33));
        g.drawEllipse (Rectangle<float> (kr * 2.f, kr * 2.f).withCentre (c), 1.f);
        g.setColour (Colours::black.withAlpha (0.45f));
        for (int i = 0; i < 48; ++i)
        {
            const float a = (float) i * MathConstants<float>::twoPi / 48.f;
            g.drawLine ({ c.getPointOnCircumference (kr * 0.97f, a), c.getPointOnCircumference (kr * 0.86f, a) }, jmax (0.6f, r * 0.016f));
        }
        const float cr = kr * 0.75f;
        g.setColour (Colour (0xff16161a));
        g.fillEllipse (Rectangle<float> (cr * 2.f, cr * 2.f).withCentre (c));
        g.setColour (Colour (0xff26262c));
        g.drawEllipse (Rectangle<float> (cr * 2.f, cr * 2.f).withCentre (c), 1.f);
        const auto dp = c.getPointOnCircumference (cr * 0.78f, ap);
        g.setColour (accent);
        g.fillEllipse (Rectangle<float> (r * 0.09f, r * 0.09f).withCentre (dp));
    }

    void drawVenomPanel (juce::Graphics& g, juce::Rectangle<float> a, float s)
    {
        using namespace juce;
        const float rad = 10.f * s;
        g.setColour (Colour (0xff070708).withAlpha (0.96f));
        g.fillRoundedRectangle (a, rad);
        g.setColour (Colour (0xff1c1c21));
        g.drawRoundedRectangle (a.reduced (0.5f), rad, 1.f);
    }

    void drawVenomBackground (juce::Graphics& g, juce::Rectangle<float> a, juce::Point<float> vp, float s)
    {
        using namespace juce;
        // noir pur comme la maquette ; profondeur a peine suggeree
        g.setColour (Colours::black);
        g.fillRect (a);
        g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.022f), vp.x, vp.y, Colours::transparentWhite, vp.x + a.getWidth() * 0.4f, vp.y, true));
        g.fillRect (a);
        const float floorY = vp.y + a.getHeight() * 0.17f, ceilY = vp.y - a.getHeight() * 0.17f;
        for (int i = -12; i <= 12; ++i)
        {
            const float bx = vp.x + (float) i * a.getWidth() * 0.094f;
            g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.0f), 0, floorY, Colours::white.withAlpha (0.04f), 0, a.getBottom(), false));
            g.drawLine (vp.x + (float) i * 14.f * s, floorY, bx, a.getBottom(), 1.f);
            g.setGradientFill (ColourGradient (Colours::white.withAlpha (0.0f), 0, ceilY, Colours::white.withAlpha (0.018f), 0, a.getY(), false));
            g.drawLine (vp.x + (float) i * 14.f * s, ceilY, bx, a.getY(), 1.f);
        }
        for (int j = 1; j <= 9; ++j)
        {
            const float z = std::pow ((float) j / 9.f, 2.2f);
            g.setColour (Colours::white.withAlpha (0.006f + 0.018f * z));
            g.drawHorizontalLine (roundToInt (floorY + (a.getBottom() - floorY) * z), a.getX(), a.getRight());
            g.setColour (Colours::white.withAlpha (0.004f + 0.01f * z));
            g.drawHorizontalLine (roundToInt (ceilY - (ceilY - a.getY()) * z), a.getX(), a.getRight());
        }
    }
}

//==============================================================================
// 2.4b : LOGOS VECTORIELS (nets a toutes les tailles, 4K comprise)
namespace ui
{
    // Corbeau : contours de l'image du tatouage tracés une fois (marching squares), puis dessinés en vectoriel
    const juce::Path& ravenVector()
    {
        static juce::Path path;
        static bool done = false;
        if (done) return path;
        done = true;
        auto src = juce::ImageCache::getFromMemory (BinaryData::raven_png, BinaryData::raven_pngSize);
        if (! src.isValid()) return path;
        const int H = 520, W = juce::jmax (8, juce::roundToInt (H * (float) src.getWidth() / (float) src.getHeight()));
        auto img = src.rescaled (W, H, juce::Graphics::highResamplingQuality).convertedToFormat (juce::Image::ARGB);
        std::vector<float> a ((size_t) ((W + 2) * (H + 2)), 0.f);   // bord vide : contours toujours fermes
        {
            juce::Image::BitmapData bd (img, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    a[(size_t) ((y + 1) * (W + 2) + x + 1)] = bd.getPixelColour (x, y).getFloatAlpha();
        }
        const int GW = W + 2, GH = H + 2;
        auto A = [&] (int x, int y) { return a[(size_t) (y * GW + x)]; };
        constexpr float T = 0.45f;
        // identifiant d'arete : horizontale (x,y)-(x+1,y) = 2*(y*GW+x) ; verticale (x,y)-(x,y+1) = 2*(y*GW+x)+1
        std::unordered_map<int, juce::Point<float>> pos;
        std::unordered_map<int, std::vector<int>> adj;
        auto edgePt = [&] (int id)
        {
            auto it = pos.find (id);
            if (it != pos.end()) return it->second;
            const int base = id / 2, x = base % GW, y = base / GW;
            juce::Point<float> p;
            if (id % 2 == 0) { const float v0 = A (x, y), v1 = A (x + 1, y); const float t = (T - v0) / (v1 - v0 + 1e-9f); p = { (float) x + t, (float) y }; }
            else             { const float v0 = A (x, y), v1 = A (x, y + 1); const float t = (T - v0) / (v1 - v0 + 1e-9f); p = { (float) x, (float) y + t }; }
            pos[id] = p;
            return p;
        };
        auto link = [&] (int e0, int e1) { edgePt (e0); edgePt (e1); adj[e0].push_back (e1); adj[e1].push_back (e0); };
        for (int y = 0; y < GH - 1; ++y)
            for (int x = 0; x < GW - 1; ++x)
            {
                const int c = (A (x, y) > T ? 8 : 0) | (A (x + 1, y) > T ? 4 : 0) | (A (x + 1, y + 1) > T ? 2 : 0) | (A (x, y + 1) > T ? 1 : 0);
                if (c == 0 || c == 15) continue;
                const int top = 2 * (y * GW + x), bot = 2 * ((y + 1) * GW + x), left = 2 * (y * GW + x) + 1, right = 2 * (y * GW + x + 1) + 1;
                switch (c)
                {
                    case 1: case 14: link (left, bot); break;
                    case 2: case 13: link (bot, right); break;
                    case 3: case 12: link (left, right); break;
                    case 4: case 11: link (top, right); break;
                    case 6: case 9:  link (top, bot); break;
                    case 7: case 8:  link (left, top); break;
                    case 5:  link (left, top); link (bot, right); break;
                    case 10: link (top, right); link (left, bot); break;
                    default: break;
                }
            }
        // on relie les segments en contours fermes
        std::unordered_map<int, bool> used;
        for (auto& [start, _] : adj)
        {
            if (used[start]) continue;
            std::vector<juce::Point<float>> pts;
            int prev = -1, cur = start;
            while (cur != -1 && ! used[cur])
            {
                used[cur] = true;
                pts.push_back (pos[cur]);
                int next = -1;
                for (int n : adj[cur]) if (n != prev && ! used[n]) { next = n; break; }
                prev = cur; cur = next;
            }
            if (pts.size() < 3) continue;
            path.startNewSubPath (pts[0]);
            for (size_t i = 1; i < pts.size(); ++i) path.lineTo (pts[i]);
            path.closeSubPath();
        }
        path.setUsingNonZeroWinding (false);   // pair-impair : les trous restent des trous
        return path;
    }

    // Logo "(r)" de l'utilisateur : anneau + r minuscule (geometrie de son fichier, 1932 px de cote)
    juce::Path rMark()
    {
        juce::Path p;
        p.addEllipse (242.f, 242.f, 1448.f, 1448.f);            // anneau exterieur
        p.addEllipse (476.f, 476.f, 980.f, 980.f);              // trou interieur
        p.startNewSubPath (734.f, 619.f);                       // le r
        p.lineTo (942.f, 619.f);
        p.lineTo (946.f, 757.f);
        p.cubicTo (995.f, 640.f, 1090.f, 590.f, 1197.f, 609.f);
        p.lineTo (1197.f, 818.f);
        p.cubicTo (1050.f, 805.f, 952.f, 840.f, 952.f, 1000.f);
        p.lineTo (952.f, 1326.f);
        p.lineTo (734.f, 1326.f);
        p.closeSubPath();
        p.setUsingNonZeroWinding (false);
        return p;
    }
}
