// ravenn 2.3 : multibande a bandes libres (facon Pro-MB)
#include "PluginEditor.h"

using ui::tr;

namespace
{
    constexpr float specMin = -72.f, gainRange = 18.f;
    const char* knobIds[]   = { "pmbThr", "pmbRange", "pmbRatio", "pmbAtt", "pmbRel", "pmbKnee", "pmbGain", "pmbFreq", "pmbWidth" };
    const char* knobNames[] = { "threshold", "range", "ratio", "attack", "release", "knee", "gain", "freq", "width" };
}

ProMbView::ProMbView (RavennProcessor& p)
    : proc (p),
      onPill (p.apvts, "mbOn", "multiband", ui::violet, tr ("Active le multibande à bandes libres.")),
      autoPill (p.apvts, "mbAuto", "auto gain", ui::violet, tr ("Compense automatiquement le volume perdu ou gagné par le multibande.")),
      mixKnob (p.apvts, "mbMix", "MIX", ui::violet, tr ("Dosage du multibande (parallèle)."))
{
    fftBuf.assign (2 * 4096, 0.f);
    window.resize (4096);
    for (int i = 0; i < 4096; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / 4095.f);
    specDb.assign (300, -120.f);
    removeBtn.setButtonText ("supprimer");
    removeBtn.setTooltip (tr ("Retire la bande sélectionnée (double-clic sur son point fait pareil)."));
    removeBtn.onClick = [this] { set ("pmbOn", selected, 0.f, true); bandPanel.close(); repaint(); };
    // 2.6 : vrai bouton BYPASS du multibande (allume = multibande coupe)
    bypassBtn.setButtonText ("bypass");
    bypassBtn.setClickingTogglesState (false);
    bypassBtn.setColour (juce::TextButton::buttonOnColourId, ui::violet);
    bypassBtn.setTooltip (tr ("Coupe tout le multibande (les bandes restent en place)."));
    bypassBtn.onClick = [this]
    {
        if (auto* p = proc.apvts.getParameter ("mbOn"))
        { p->beginChangeGesture(); p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.f : 1.f); p->endChangeGesture(); }
    };
    for (auto* c : std::initializer_list<juce::Component*> { &bypassBtn, &autoPill, &mixKnob }) addAndMakeVisible (c);
    // 2.9 : panneau flottant de la bande selectionnee. Survol du spectre = apercu ; clic sur un point =
    // selection + panneau verrouille ; clic sur le fond = fermeture. Les gestes du spectre restent.
    addChildComponent (bandPanel);
    bandPanel.attachTo (*this);
    bandPanel.setWhere (venom::FloatingPanel::Where::nearAnchor);
    bandPanel.setMaxWidth (440);
    bandPanel.onTriggerMouseDown = [] (const juce::MouseEvent&) { return true; };   // la vue decide (voir mouseUp)
    bandPanel.onNeedsRelayout = [this] { requestRelayout(); };
    // premiere bande active = selectionnee
    for (int b = 0; b < pmb::maxBands; ++b) if (get ("pmbOn", b) > 0.5f) { selected = b; break; }
    rebuild();
    startTimerHz (30);
}

void ProMbView::selectBand (int b, bool openLocked)
{
    if (! juce::isPositiveAndBelow (b, pmb::maxBands)) return;
    if (b != selected) { selected = b; rebuild(); }
    if (openLocked) { requestRelayout(); bandPanel.open (true); }
    repaint();
}

void ProMbView::requestRelayout()
{
    if (onRelayout) onRelayout(); else layoutPanel();
}

std::vector<std::pair<juce::Component*, juce::String>> ProMbView::bandControls()
{
    std::vector<std::pair<juce::Component*, juce::String>> v;
    for (int i = 0; i < knobs.size(); ++i) v.push_back ({ knobs[i], juce::String ("band.") + knobNames[i] });
    if (mode) v.push_back ({ mode.get(), "band.mode" });
    if (stereoSeg) v.push_back ({ stereoSeg.get(), "band.stereo" });
    if (pills.size() > 0) v.push_back ({ pills[0], "band.solo" });
    if (pills.size() > 1) v.push_back ({ pills[1], "band.bypass" });
    v.push_back ({ &removeBtn, "band.remove" });
    return v;
}

std::vector<std::pair<juce::Component*, juce::String>> ProMbView::globalControls()
{
    std::vector<std::pair<juce::Component*, juce::String>> v { { &bypassBtn, "mb.bypass" }, { &autoPill, "mb.autogain" }, { &mixKnob, "mb.mix" } };
    if (learnBtn) v.push_back ({ learnBtn, "mb.auto" });
    if (resetBtn) v.push_back ({ resetBtn, "mb.reset" });
    return v;
}

juce::RangedAudioParameter* ProMbView::prm (const char* base, int b) const
{
    return proc.apvts.getParameter (juce::String (base) + juce::String (b + 1));
}
float ProMbView::get (const char* base, int b) const
{
    return proc.apvts.getRawParameterValue (juce::String (base) + juce::String (b + 1))->load();
}
void ProMbView::set (const char* base, int b, float v, bool gesture)
{
    if (auto* p = prm (base, b))
    {
        if (gesture) p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 (v));
        if (gesture) p->endChangeGesture();
    }
}

float ProMbView::xOf (float f) const { return graph.getX() + graph.getWidth() * std::log (juce::jmax (20.f, f) / 20.f) / std::log (1000.f); }
float ProMbView::fOf (float x) const { return 20.f * std::pow (1000.f, juce::jlimit (0.f, 1.f, (x - graph.getX()) / graph.getWidth())); }
float ProMbView::yThr (float db) const { return graph.getY() + graph.getHeight() * juce::jlimit (0.f, 1.f, db / specMin); }
float ProMbView::thrOf (float y) const { return juce::jlimit (-60.f, 0.f, specMin * (y - graph.getY()) / graph.getHeight()); }
float ProMbView::yGain (float db) const { return graph.getCentreY() - db / gainRange * graph.getHeight() * 0.45f; }

juce::Colour ProMbView::bandColour (int b) const
{
    return ui::violet.withRotatedHue ((float) b * 0.09f - 0.18f);
}

float ProMbView::bandResponseDb (int b, float f) const
{
    // |1 + (g - 1) H| avec H passe-bande normalise (approximation en module)
    const float f0 = get ("pmbFreq", b), q = (float) pmb::qFromOctaves (get ("pmbWidth", b));
    const float g = juce::Decibels::decibelsToGain (grDisp[(size_t) b] + (get ("pmbByp", b) > 0.5f ? 0.f : get ("pmbGain", b)));
    const float r = f / f0 - f0 / f;
    const float h = 1.f / std::sqrt (1.f + q * q * r * r);
    return juce::Decibels::gainToDecibels (juce::jmax (1e-4f, 1.f + (g - 1.f) * h));
}

// 2.3b (facon Pro-MB) : le point est sur la ligne de gain : vers le bas = la bande baisse,
// vers le haut = elle monte (boost / lift) ; sa hauteur = la plage (range)
static float signedRange (float range, int mode) { return mode >= 2 ? range : -range; }
juce::Point<float> ProMbView::nodePos (int b) const
{
    return { xOf (get ("pmbFreq", b)), yGain (signedRange (get ("pmbRange", b), (int) get ("pmbMode", b))) };
}

int ProMbView::nodeAt (juce::Point<float> p) const
{
    for (int b = pmb::maxBands - 1; b >= 0; --b)
        if (get ("pmbOn", b) > 0.5f && p.getDistanceFrom (nodePos (b)) < 13.f)
            return b;
    return -1;
}

// clic dans la zone d une bande (hors point) : on la selectionne quand meme
int ProMbView::bandAt (juce::Point<float> p) const
{
    int best = -1; float bestD = 1e9f;
    for (int b = 0; b < pmb::maxBands; ++b)
    {
        if (get ("pmbOn", b) < 0.5f) continue;
        const float f0 = get ("pmbFreq", b), w = get ("pmbWidth", b);
        const float xl = xOf (f0 / std::pow (2.f, w * 0.5f)), xr = xOf (f0 * std::pow (2.f, w * 0.5f));
        if (p.x < xl || p.x > xr) continue;
        const float d = std::abs (p.x - xOf (f0));
        if (d < bestD) { bestD = d; best = b; }
    }
    return best;
}

void ProMbView::rebuild()
{
    bandPanel.clearGroups();
    knobs.clear(); pills.clear(); mode.reset(); stereoSeg.reset();
    for (int i = 0; i < 9; ++i)
        knobs.add (new NeonKnob (proc.apvts, juce::String (knobIds[i]) + juce::String (selected + 1), knobNames[i], bandColour (selected),
                                 tr ("Réglage de la bande sélectionnée.")));
    mode = std::make_unique<Segmented> (proc.apvts, "pmbMode" + juce::String (selected + 1), bandColour (selected),
                                        tr ("COMPRESS : baisse la bande au-dessus du seuil. EXPAND : la baisse en dessous (nettoie). BOOST : la monte au-dessus du seuil (plus de punch). LIFT : la remonte en dessous (fait ressortir les détails)."));
    stereoSeg = std::make_unique<Segmented> (proc.apvts, "pmbStereo" + juce::String (selected + 1), bandColour (selected),
                                             tr ("Ce que la bande traite : tout le stéréo, seulement le centre (MID), seulement les côtés (SIDE), la gauche ou la droite."),
                                             juce::StringArray { "st", "mid", "side", "l", "r" });
    pills.add (new Pill (proc.apvts, "pmbSolo" + juce::String (selected + 1), "solo", bandColour (selected), tr ("N'écoute que cette bande.")));
    pills.add (new Pill (proc.apvts, "pmbByp" + juce::String (selected + 1), "bypass", bandColour (selected), tr ("Coupe l'action de cette bande.")));
    // 2.10 (facon Pro-MB) : en-tete = solo, bypass, supprimer + le mode ; menu = threshold, ratio, attack,
    // release, range ; page avancee = stereo, knee, gain, freq, width (freq et width se reglent aussi sur le spectre)
    constexpr int kw = 58, kh = 72;
    using Pg = venom::FloatingPanel::Page;
    auto k = [&] (int i) { return venom::FloatingPanel::Item { knobs[i], kw, kh }; };
    bandPanel.setHeaderBand ({ { mode.get(), 220, 24 }, { pills[0], 46, 24 }, { pills[1], 58, 24 }, { &removeBtn, 74, 24 } });
    bandPanel.addGroup ("dynamique", { k (0), k (2), k (3), k (4), k (1) });
    bandPanel.addGroup (juce::String::fromUTF8 ("stéréo"), { { stereoSeg.get(), 190, 26 } }, Pg::advanced);
    bandPanel.addGroup (juce::String::fromUTF8 ("forme et fréquence"), { k (5), k (6), k (7), k (8) }, Pg::advanced);
    bandPanel.setTitle (bandTitle());
    // les nouveaux controles ne doivent pas prendre le clavier (barre d espace = lecture du DAW)
    std::function<void (juce::Component&)> noFocus = [&] (juce::Component& c)
    {
        c.setWantsKeyboardFocus (false); c.setMouseClickGrabsKeyboardFocus (false);
        for (auto* ch : c.getChildren()) noFocus (*ch);
    };
    noFocus (bandPanel);
    if (onControlsRebuilt) onControlsRebuilt();
    requestRelayout();
}

juce::String ProMbView::bandTitle() const
{
    const float fs0 = get ("pmbFreq", selected);
    return juce::String::fromUTF8 ("bande ") + juce::String (selected + 1) + juce::String::fromUTF8 ("  ·  ")
         + (fs0 >= 1000.f ? juce::String (fs0 / 1000.f, 2) + " khz" : juce::String ((int) fs0) + " hz")
         + (get ("pmbOn", selected) < 0.5f ? "  (off)" : "");
}

void ProMbView::resized()
{
    auto r = getLocalBounds();
    const float s = (float) getWidth() / 976.f;
    auto px = [s] (float v) { return juce::roundToInt (v * s); };
    // 2.9 : le spectre prend presque toute la page ; une barre globale compacte en bas
    globalBar = r.removeFromBottom (px (70));
    graph = r.reduced (px (10), px (8)).toFloat().withTrimmedRight ((float) px (34));
    {
        auto a = globalBar.reduced (px (12), px (6));
        mixKnob.setBounds (a.removeFromRight (px (60)));
        a.removeFromRight (px (12));
        auto row = a.withSizeKeepingCentre (a.getWidth(), px (28));
        bypassBtn.setBounds (row.removeFromLeft (px (96))); row.removeFromLeft (px (8));
        autoPill.setBounds (row.removeFromLeft (px (110))); row.removeFromLeft (px (8));
        if (learnBtn != nullptr) { learnBtn->setBounds (row.removeFromLeft (px (110))); row.removeFromLeft (px (8)); }
        if (resetBtn != nullptr) resetBtn->setBounds (row.removeFromLeft (px (34)));
    }
    layoutPanel();
}

void ProMbView::layoutPanel()
{
    const float s = (float) getWidth() / 976.f;
    bandPanel.setScale (s);
    const auto node = nodePos (selected);
    const int nr = juce::roundToInt (16.f * s);
    // le point choisi et sa poignee : jamais couverts
    bandPanel.setAnchor (juce::Rectangle<int> (juce::roundToInt (node.x) - nr, juce::roundToInt (node.y) - nr, nr * 2, juce::roundToInt (handlePos (selected).y - node.y) + nr * 2));
    using A = venom::FloatingPanel::Avoid;
    std::vector<A> av;
    {   // la zone de la bande choisie, puis la ligne de reference (0 dB) et les autres points
        const float f0 = get ("pmbFreq", selected), w = get ("pmbWidth", selected);
        const int xl = juce::roundToInt (xOf (f0 / std::pow (2.f, w * 0.5f))), xr = juce::roundToInt (xOf (f0 * std::pow (2.f, w * 0.5f)));
        av.push_back ({ juce::Rectangle<int> (xl, juce::roundToInt (graph.getY()), juce::jmax (2, xr - xl), juce::roundToInt (graph.getHeight())), 2 });
        av.push_back ({ juce::Rectangle<int> (juce::roundToInt (graph.getX()), juce::roundToInt (yGain (0.f)) - 2, juce::roundToInt (graph.getWidth()), 4), 3 });
        av.push_back ({ juce::Rectangle<int> (juce::roundToInt (graph.getX()), juce::roundToInt (graph.getY()), juce::roundToInt (graph.getWidth()), juce::roundToInt (22.f * s)), 1 });   // aide en haut
    }
    for (int b = 0; b < pmb::maxBands; ++b)
        if (b != selected && get ("pmbOn", b) > 0.5f)
        {
            const auto p = nodePos (b);
            av.push_back ({ juce::Rectangle<int> (juce::roundToInt (p.x) - nr, juce::roundToInt (p.y) - nr, nr * 2, nr * 2), 4 });
        }
    bandPanel.setAvoid (std::move (av));
    bandPanel.place (graph.toNearestInt());
}

void ProMbView::timerCallback()
{
    if (proc.apvts.getRawParameterValue ("bypass")->load() > 0.5f) return;   // 2.6 : visualiseurs en pause quand ravenn est bypasse
    bypassBtn.setToggleState (proc.apvts.getRawParameterValue ("mbOn")->load() < 0.5f, juce::dontSendNotification);
    if (! isShowing()) return;
    if (bandPanel.isOpen()) bandPanel.setTitle (bandTitle());   // la frequence suit le point
    for (int b = 0; b < pmb::maxBands; ++b)
    {
        const float gr = proc.pmbGrAcc[(size_t) b].exchange (0.f);
        const float decayed = grDisp[(size_t) b] * 0.85f;
        grDisp[(size_t) b] = std::abs (gr) > std::abs (decayed) ? gr : decayed;   // baisse ou montee
        if (get ("pmbOn", b) < 0.5f) grDisp[(size_t) b] = 0.f;
    }
    // spectre de sortie (meme tampon que la vue principale)
    const int w0 = proc.specWrite.load (std::memory_order_acquire);
    constexpr int N = 4096;
    for (int i = 0; i < N; ++i)
        fftBuf[(size_t) i] = proc.specOut[(size_t) ((w0 - N + i + RavennProcessor::specSize) & (RavennProcessor::specSize - 1))] * window[(size_t) i];
    std::fill (fftBuf.begin() + N, fftBuf.end(), 0.f);
    fft.performFrequencyOnlyForwardTransform (fftBuf.data());
    const double fs = proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0;
    const int P = (int) specDb.size();
    for (int i = 0; i < P; ++i)
    {
        const float f = 20.f * std::pow (1000.f, (float) i / (float) (P - 1));
        const int bin = juce::jlimit (1, N / 2 - 1, (int) (f / fs * N));
        const int bin2 = juce::jlimit (bin, N / 2 - 1, (int) (f * 1.03f / fs * N));
        float m = 0.f;
        for (int k = bin; k <= bin2; ++k) m = juce::jmax (m, fftBuf[(size_t) k]);
        // 2.4b : sans pente, pour que le spectre et le seuil parlent la meme langue (dBFS)
        const float db = juce::Decibels::gainToDecibels (m / (float) N * 4.f, -120.f);
        specDb[(size_t) i] += 0.3f * (db - specDb[(size_t) i]);
    }
    // 2.8 : en silence (spectre au plancher, aucune reduction), on ne redessine plus rien
    bool quiet = true;
    for (float v : specDb) if (v > specMin + 1.f) { quiet = false; break; }
    for (float v : grDisp) if (std::abs (v) > 0.05f) { quiet = false; break; }
    {   // un reglage qui bouge (automation, potard) redessine quand meme
        double h = proc.apvts.getRawParameterValue ("mbOn")->load();
        for (int b = 0; b < pmb::maxBands; ++b)
            for (auto* id : { "pmbOn", "pmbFreq", "pmbWidth", "pmbThr", "pmbRange", "pmbByp", "pmbStereo", "pmbMode" })
                h = h * 1.0001 + get (id, b);
        if (h != lastParamHash) { lastParamHash = h; quiet = false; }
    }
    quietTicks = quiet ? quietTicks + 1 : 0;
    if (quietTicks > 3) return;
    repaint (graph.toNearestInt().expanded (4));
}

void ProMbView::paint (juce::Graphics& g)
{
    using namespace juce;
    const float s = (float) getWidth() / 976.f;
    // 2.8 : fond + grille dessines une fois dans une image (a la resolution de l ecran), recopiee a chaque image
    gridCache.paint (g, graph.expanded (40.f * s, 8.f * s).getSmallestIntegerContainer().getIntersection (getLocalBounds()), 0, [&] (Graphics& g)
    {
    // fond du graphe
    g.setColour (Colour (0xff060607));
    g.fillRoundedRectangle (graph.expanded (6.f * s), 8.f * s);
    g.setColour (ui::edge);
    g.drawRoundedRectangle (graph.expanded (6.f * s), 8.f * s, 1.f);

    // grille frequences + dB
    g.setFont (ui::font (10.f * s));
    for (float f : { 50.f, 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f })
    {
        const float x = xOf (f);
        g.setColour (Colour (0xff15151a));
        g.drawVerticalLine (roundToInt (x), graph.getY(), graph.getBottom());
        g.setColour (ui::dim.withAlpha (0.7f));
        g.drawText (f >= 1000.f ? String ((int) (f / 1000.f)) + "k" : String ((int) f), Rectangle<float> (x + 3.f, graph.getBottom() - 14.f * s, 40.f * s, 12.f * s), Justification::left);
    }
    for (float db : { -12.f, -24.f, -36.f, -48.f, -60.f })
    {
        g.setColour (Colour (0xff121216));
        g.drawHorizontalLine (roundToInt (yThr (db)), graph.getX(), graph.getRight());
        g.setColour (ui::dim.withAlpha (0.6f));
        g.drawText (String ((int) db), Rectangle<float> (graph.getRight() + 4.f, yThr (db) - 6.f * s, 30.f * s, 12.f * s), Justification::left);
    }
    g.setColour (Colour (0xff1d1d23));
    g.drawHorizontalLine (roundToInt (yGain (0.f)), graph.getX(), graph.getRight());
    });

    // spectre
    {
        Path sp;
        const int P = (int) specDb.size();
        for (int i = 0; i < P; ++i)
        {
            const float x = graph.getX() + graph.getWidth() * (float) i / (float) (P - 1);
            const float y = yThr (jlimit (specMin, 0.f, specDb[(size_t) i]));
            i == 0 ? sp.startNewSubPath (x, y) : sp.lineTo (x, y);
        }
        Path fill (sp);
        fill.lineTo (graph.getRight(), graph.getBottom()); fill.lineTo (graph.getX(), graph.getBottom()); fill.closeSubPath();
        g.setColour (Colour (0xff1b1b22));
        g.fillPath (fill);
        g.setColour (Colour (0xff4a4a56));
        g.strokePath (sp, PathStrokeType (1.f));
    }

    const bool enabled = proc.apvts.getRawParameterValue ("mbOn")->load() > 0.5f;
    // zones et courbes par bande
    for (int b = 0; b < pmb::maxBands; ++b)
    {
        if (get ("pmbOn", b) < 0.5f) continue;
        // 2.6 : les bandes d un autre mode stereo (st / mid / side / l / r) que la bande choisie sont grisees,
        // une bande desactivee (bypass) aussi
        const bool other = (int) get ("pmbStereo", b) != (int) get ("pmbStereo", selected);
        const bool off = get ("pmbByp", b) > 0.5f;
        const auto col = (other || off ? ui::dim : bandColour (b)).withMultipliedAlpha ((enabled ? 1.f : 0.4f) * (off ? 0.45f : other ? 0.6f : 1.f));
        const float f0 = get ("pmbFreq", b), w = get ("pmbWidth", b);
        const float xl = xOf (f0 / std::pow (2.f, w * 0.5f)), xr = xOf (f0 * std::pow (2.f, w * 0.5f));
        if (b == selected)
        {
            g.setColour (col.withAlpha (0.07f));
            g.fillRect (Rectangle<float> (xl, graph.getY(), xr - xl, graph.getHeight()));
        }
        // seuil (pointilles) et niveau reellement mesure par la bande (trait plein) : on voit si elle depasse
        g.setColour (col.withAlpha (b == selected ? 0.7f : 0.35f));
        const float dl[] = { 4.f, 4.f };
        g.drawDashedLine ({ xl, yThr (get ("pmbThr", b)), xr, yThr (get ("pmbThr", b)) }, dl, 2, 1.f);
        {
            const float lv = proc.pmbLevel[(size_t) b].load();
            if (lv > specMin)
            {
                const float yl = yThr (lv);
                g.setColour (col.withAlpha (b == selected ? 0.95f : 0.55f));
                g.fillRect (Rectangle<float> (xl + (xr - xl) * 0.3f, yl - 1.f, (xr - xl) * 0.4f, 2.f));
            }
        }
        // reponse de la bande (gain dynamique)
        Path pr; Path fl;
        bool started = false;
        // 2.8 : seulement la zone ou la bande agit (+/- 1,5 x sa largeur), pas toute la largeur
        const float cx0 = jmax (graph.getX(), xOf (f0 / std::pow (2.f, w * 1.6f))), cx1 = jmin (graph.getRight(), xOf (f0 * std::pow (2.f, w * 1.6f)));
        for (float x = cx0; x <= cx1; x += 2.f)
        {
            const float y = yGain (bandResponseDb (b, fOf (x)));
            if (! started) { pr.startNewSubPath (x, y); fl.startNewSubPath (x, yGain (0.f)); fl.lineTo (x, y); started = true; }
            else { pr.lineTo (x, y); fl.lineTo (x, y); }
        }
        if (started)
        {
            fl.lineTo (pr.getCurrentPosition().x, yGain (0.f)); fl.closeSubPath();
            g.setColour (col.withAlpha (0.22f));
            g.fillPath (fl);
            g.setColour (col.withAlpha (0.9f));
            g.strokePath (pr, PathStrokeType (1.4f * s));
        }
    }
    // courbe totale
    {
        Path tot;
        for (float x = graph.getX(); x <= graph.getRight(); x += 2.f)
        {
            float db = 0.f;
            for (int b = 0; b < pmb::maxBands; ++b) if (get ("pmbOn", b) > 0.5f) db += bandResponseDb (b, fOf (x));
            const float y = yGain (jlimit (-gainRange, gainRange, db));
            x == graph.getX() ? tot.startNewSubPath (x, y) : tot.lineTo (x, y);
        }
        g.setColour (ui::text.withAlpha (enabled ? 0.85f : 0.3f));
        g.strokePath (tot, PathStrokeType (1.6f * s));
    }
    // points
    for (int b = 0; b < pmb::maxBands; ++b)
    {
        if (get ("pmbOn", b) < 0.5f) continue;
        const Point<float> c = nodePos (b);
        const float r = (b == selected ? 7.f : 5.5f) * s * (b == hover ? 1.2f : 1.f);
        const bool off = get ("pmbByp", b) > 0.5f, other = (int) get ("pmbStereo", b) != (int) get ("pmbStereo", selected);
        const auto nc = off || other ? ui::dim : bandColour (b);
        g.setColour (Colours::black.withAlpha (0.6f));
        g.fillEllipse (Rectangle<float> (r * 2.f + 4.f, r * 2.f + 4.f).withCentre (c));
        if (off) { g.setColour (nc); g.drawEllipse (Rectangle<float> (r * 2.f, r * 2.f).withCentre (c), 1.5f); }   // desactivee : point creux
        else { g.setColour (nc); g.fillEllipse (Rectangle<float> (r * 2.f, r * 2.f).withCentre (c)); }
        {   // 2.6 : poignee double fleche (deplace la bande en frequence seulement)
            const auto h = handlePos (b);
            const float hw = 7.f * s, ah = 3.f * s;
            Path ar;
            ar.startNewSubPath (h.x - hw, h.y); ar.lineTo (h.x + hw, h.y);
            ar.startNewSubPath (h.x - hw + ah, h.y - ah); ar.lineTo (h.x - hw, h.y); ar.lineTo (h.x - hw + ah, h.y + ah);
            ar.startNewSubPath (h.x + hw - ah, h.y - ah); ar.lineTo (h.x + hw, h.y); ar.lineTo (h.x + hw - ah, h.y + ah);
            g.setColour (nc.withAlpha (b == selected || b == hoverHandle ? 0.95f : 0.45f));
            g.strokePath (ar, PathStrokeType (1.3f * s, PathStrokeType::curved, PathStrokeType::rounded));
        }
        {   // mode stereo ecrit a cote du point
            static const char* sm[] = { "", "m", "s", "l", "r" };
            const int st = juce::jlimit (0, 4, (int) get ("pmbStereo", b));
            if (st > 0) { g.setColour (nc); g.setFont (ui::font (10.f * s, true)); g.drawText (sm[st], Rectangle<float> (c.x + r + 2.f, c.y - r - 10.f * s, 12.f * s, 12.f * s), Justification::centredLeft); }
        }
        if (b == selected) { g.setColour (Colours::white); g.drawEllipse (Rectangle<float> (r * 2.f, r * 2.f).withCentre (c), 1.5f); }
    }
    // aide
    g.setColour (ui::dim.withAlpha (0.8f));
    g.setFont (ui::font (10.5f * s));
    g.drawText ("click point: settings  /  double-click: add  /  drag point: freq + range  /  drag arrows: move  /  ctrl+drag: threshold  /  wheel: width  /  right-click point: on/off  /  double-click point: remove",
                graph.withHeight (16.f * s).translated (0, 4.f * s).reduced (8.f * s, 0), Justification::centredLeft);

    // 2.9 : barre globale compacte
    g.setColour (Colour (0xff070708));
    g.fillRoundedRectangle (globalBar.toFloat().reduced (2.f), 8.f * s);
    g.setColour (ui::edge);
    g.drawRoundedRectangle (globalBar.toFloat().reduced (2.f), 8.f * s, 1.f);
}

juce::Point<float> ProMbView::handlePos (int b) const
{
    const auto c = nodePos (b);
    const float s = (float) getWidth() / 976.f;
    return { c.x, juce::jmin (graph.getBottom() - 8.f * s, c.y + 18.f * s) };
}
int ProMbView::handleAt (juce::Point<float> p) const
{
    const float s = (float) getWidth() / 976.f;
    for (int b = 0; b < pmb::maxBands; ++b)
        if (get ("pmbOn", b) > 0.5f && std::abs (p.x - handlePos (b).x) < 11.f * s && std::abs (p.y - handlePos (b).y) < 7.f * s) return b;
    return -1;
}

void ProMbView::mouseMove (const juce::MouseEvent& e)
{
    const int h = nodeAt (e.position), hh = handleAt (e.position);
    if (h != hover || hh != hoverHandle) { hover = h; hoverHandle = hh; repaint(); }
    setMouseCursor (hh >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

static const char* dragIds[] = { "pmbFreq", "pmbRange", "pmbMode", "pmbThr" };

void ProMbView::mouseDown (const juce::MouseEvent& e)
{
    dragFreqOnly = false;
    // 2.9 : on retient ce qui a ete clique ; le panneau se decide au relachement (sans glisser)
    pressPos = e.position; pressMoved = false;
    pressNode = handleAt (e.position) >= 0 ? handleAt (e.position) : nodeAt (e.position);
    pressHandled = e.mods.isPopupMenu() || ! graph.contains (e.position);
    if (const int hb = handleAt (e.position); hb >= 0 && ! e.mods.isPopupMenu())
    {   // 2.6 : la double fleche deplace la bande sans toucher a sa plage
        if (hb != selected) { selected = hb; rebuild(); }
        dragging = hb; dragFreqOnly = true; dragThr = false;
        for (auto* id : dragIds) prm (id, hb)->beginChangeGesture();
        return;
    }
    int b = nodeAt (e.position);
    if (b >= 0 && e.mods.isPopupMenu())
    {   // 2.6 : clic droit = desactiver / reactiver la bande sans la supprimer
        set ("pmbByp", b, get ("pmbByp", b) > 0.5f ? 0.f : 1.f, true);
        if (b != selected) { selected = b; rebuild(); }
        repaint();
        return;
    }
    if (b < 0)
    {
        const int z = bandAt (e.position);   // clic dans la zone d une bande : selection
        if (z >= 0 && z != selected) { selected = z; rebuild(); repaint(); }
        return;
    }
    if (b != selected) { selected = b; rebuild(); }
    dragging = b;
    dragThr = e.mods.isCtrlDown() || e.mods.isCommandDown() || e.mods.isAltDown();
    for (auto* id : dragIds) prm (id, b)->beginChangeGesture();
}

void ProMbView::mouseDrag (const juce::MouseEvent& e)
{
    if (e.position.getDistanceFrom (pressPos) > 3.f) pressMoved = true;
    if (dragging < 0) return;
    if (dragThr)
    {
        // Ctrl + glisser : le seuil (ligne pointillee sur le spectre)
        set ("pmbThr", dragging, thrOf (e.position.y), false);
        repaint();
        return;
    }
    set ("pmbFreq", dragging, juce::jlimit (20.f, 20000.f, fOf (e.position.x)), false);
    if (dragFreqOnly) { repaint(); return; }
    // hauteur du point = plage ; au-dessus de la ligne = la bande monte (boost / lift)
    const float db = (graph.getCentreY() - e.position.y) / (graph.getHeight() * 0.45f) * gainRange;
    set ("pmbRange", dragging, juce::jlimit (0.f, 30.f, std::abs (db)), false);
    const int mode = (int) get ("pmbMode", dragging);
    if (db > 0.3f && mode < 2) set ("pmbMode", dragging, (float) (mode + 2), false);
    if (db < -0.3f && mode >= 2) set ("pmbMode", dragging, (float) (mode - 2), false);
    repaint();
}

void ProMbView::mouseUp (const juce::MouseEvent& e)
{
    if (dragging >= 0) for (auto* id : dragIds) prm (id, dragging)->endChangeGesture();
    const bool wasDragging = dragging >= 0;
    dragging = -1;
    if (pressHandled) return;
    if (pressMoved)
    {   // le point a bouge : le panneau ouvert le suit (une seule fois, au relachement)
        if (wasDragging && bandPanel.isOpen()) requestRelayout();
        return;
    }
    if (pressNode >= 0) { selectBand (pressNode, true); return; }   // clic sur un point : selection + panneau verrouille
    if (bandAt (e.position) >= 0) { if (bandPanel.isOpen()) requestRelayout(); return; }   // zone d une bande : selection (deja faite)
    bandPanel.close();                                                 // clic sur le fond : fermeture
}

void ProMbView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! graph.contains (e.position)) return;
    const int b = nodeAt (e.position);
    if (b >= 0) { set ("pmbOn", b, 0.f, true); bandPanel.close(); repaint(); return; }
    // nouvelle bande : la premiere libre, a l'endroit du clic
    for (int k = 0; k < pmb::maxBands; ++k)
        if (get ("pmbOn", k) < 0.5f)
        {
            set ("pmbFreq", k, juce::jlimit (20.f, 20000.f, fOf (e.position.x)), true);
            {
                // la hauteur du double-clic donne la plage : au-dessus de la ligne = bande qui monte
                const float db = (graph.getCentreY() - e.position.y) / (graph.getHeight() * 0.45f) * gainRange;
                set ("pmbRange", k, juce::jlimit (1.f, 30.f, std::abs (db)), true);
                set ("pmbMode", k, db > 0.f ? 2.f : 0.f, true);
            }
            set ("pmbOn", k, 1.f, true);
            if (proc.apvts.getRawParameterValue ("mbOn")->load() < 0.5f)
                if (auto* p = proc.apvts.getParameter ("mbOn")) { p->beginChangeGesture(); p->setValueNotifyingHost (1.f); p->endChangeGesture(); }
            selected = k; rebuild(); repaint();
            selectBand (k, true);   // 2.9 : la nouvelle bande ouvre son panneau
            return;
        }
}

void ProMbView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const int b = nodeAt (e.position) >= 0 ? nodeAt (e.position) : selected;
    if (get ("pmbOn", b) < 0.5f) return;
    set ("pmbWidth", b, juce::jlimit (0.2f, 5.f, get ("pmbWidth", b) * (w.deltaY > 0 ? 1.08f : 1.f / 1.08f)), true);
    repaint();
}
