#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "ProMb.h"

// 2.2 : un etat ou un preset enregistre avant INTENSITY la recoit a 50 (neutre)
inline void withNeutralIntensity (juce::ValueTree& t)
{
    pmb::migrateOldMultiband (t);   // 2.3 : ancien multibande -> bandes libres
    // 2.3b : renommage en profondeur mouth -> talon, mask -> wings, maskBand -> wingsBand
    for (auto c : t)
    {
        const auto id = c.getProperty ("id").toString();
        if (id == "mouth") c.setProperty ("id", "talon", nullptr);
        else if (id == "mask") c.setProperty ("id", "wings", nullptr);
        else if (id == "maskBand") c.setProperty ("id", "wingsBand", nullptr);
    }
    // 2.3b : INTENSITY devient une couche bonus (0 = neutre). Etats 2.2 / 2.3 : 50 etait neutre.
    if (! t.hasProperty ("iv2"))
    {
        t.setProperty ("iv2", 1, nullptr);
        for (auto c : t)
            if (c.getProperty ("id").toString() == "intensity")
            {
                const double v = (double) c.getProperty ("value", 50.0);
                c.setProperty ("value", juce::jmax (0.0, (v - 50.0) * 2.0), nullptr);
                return;
            }
    }
    for (auto c : t) if (c.getProperty ("id").toString() == "intensity") return;
    juce::ValueTree p ("PARAM");
    p.setProperty ("id", "intensity", nullptr);
    p.setProperty ("value", 0.0, nullptr);
    t.appendChild (p, nullptr);
}

// Presets d'usine (dans le code) + presets utilisateur (fichiers .preset
// dans Documents/ravenn/Presets).
class PresetManager
{
public:
    explicit PresetManager (juce::AudioProcessorValueTreeState& s);

    juce::StringArray getFactoryNames() const;
    std::vector<std::pair<juce::String, float>> getFactoryValues (const juce::String& name) const
    { for (auto& f : factory) if (f.name == name) return f.values; return {}; }
    // presets d'usine ranges par categorie (dans l'ordre d'affichage)
    std::vector<std::pair<juce::String, juce::StringArray>> getFactoryByCategory() const;
    juce::StringArray getUserNames() const;
    juce::StringArray getAllNames() const;
    bool isFactory (const juce::String& name) const;

    void load (const juce::String& name);
    bool save (const juce::String& name);
    bool remove (const juce::String& name);
    int importFiles (const juce::Array<juce::File>& files);   // copie des .preset dans le dossier
    void openFolder() const;
    void next();
    void previous();

    juce::String getCurrent() const { return current; }
    void setCurrentName (const juce::String& n) { current = n; }

    static juce::File getDirectory();

private:
    struct Factory
    {
        juce::String name;
        std::vector<std::pair<juce::String, float>> values;
        juce::String category;
    };

    void resetAll();
    void setParam (const juce::String& id, float value);

    juce::AudioProcessorValueTreeState& state;
    std::vector<Factory> factory;
    juce::String current;
};
