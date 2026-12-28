// Secciones de la canción (localizadores y escenas que cuenta MASTER LINK) y la cantidad de sidechain de cada una.
// Nunca se usa desde el hilo de audio: de aquí sale la tabla que el audio copia.
#pragma once

#include "../dsp/sync/SectionDepth.h"
#include "../link/MasterLink.h"

#include <juce_core/juce_core.h>
#include <vector>

/** Una sección se reconoce por su nombre (sin distinguir mayúsculas): todos los «Estribillo», sean localizadores o escenas, son la misma.
    Sin nombre, por su sitio en la lista. */
struct SectionId
{
    juce::String name;
    bool scene = false;
    int index = -1;

    bool matches (const SectionId& o) const
    {
        return name.isNotEmpty() || o.name.isNotEmpty() ? name.equalsIgnoreCase (o.name) : scene == o.scene && index == o.index;
    }
    juce::String label() const { return name.isNotEmpty() ? name : (scene ? "Escena " : "Marca ") + juce::String (index + 1); }
};

struct SectionMark
{
    SectionId id;
    double beat = -1.0;         // localizadores, en negras
};

class Sections
{
public:
    using Marks = std::vector<SectionMark>;
    enum class State { noDevice, noSections, ready };

    /** Lo que enseña la ventana: cada sección una vez, en el orden en que aparece. */
    struct Row { SectionId id; float amount = 1.0f; bool playing = false, waiting = false; };

    bool on = false;

    float amountOf (const SectionId& id) const
    {
        for (const auto& e : entries)
            if (e.id.matches (id))
                return e.amount;
        return 1.0f;
    }

    void setAmount (const SectionId& id, float amount)
    {
        amount = juce::jlimit (0.0f, 1.0f, amount);
        entries.erase (std::remove_if (entries.begin(), entries.end(), [&] (const Entry& e) { return e.id.matches (id); }), entries.end());
        if (amount < 1.0f)
            entries.push_back ({ id, amount });
    }

    void resetAmounts() { entries.clear(); }
    bool hasAmounts() const { return ! entries.empty(); }
    State getState() const { return ! connected ? State::noDevice : locators.empty() && scenes.empty() ? State::noSections : State::ready; }

    /** Lo último que dice MASTER LINK. `host`: posición en negras. `canDrop`: sin señal se puede volver a la cantidad normal (la canción
        está parada y no se está exportando: Live calla mientras exporta, y perder la señal a mitad de la canción no debe cambiar cómo suena). */
    void update (const masterlink::Info& info, bool alive, double host, bool playing, bool canDrop, double nowMs)
    {
        if (firstUpdateMs < 0.0)
            firstUpdateMs = nowMs;
        if (! alive)
        {
            // Recién abierto el proyecto se usan los localizadores guardados con él mientras llega la primera señal.
            const bool waitingForFirst = seeded && nowMs - firstUpdateMs < 15000.0;
            if (canDrop && ! waitingForFirst)
            {
                connected = usable = seeded = false;
                current = queued = {};
                hasQueued = false;
            }
            host_ = host;
            return;
        }

        Marks newLocators, newScenes;
        for (const auto& l : info.locators)
            newLocators.push_back ({ { clean (l.name), false, (int) newLocators.size() }, l.beat });
        std::stable_sort (newLocators.begin(), newLocators.end(), [] (const auto& a, const auto& b) { return a.beat < b.beat; });
        for (int i = 0; i < (int) newLocators.size(); ++i)
            newLocators[(size_t) i].id.index = i;
        for (const auto& s : info.scenes)
            newScenes.push_back ({ { clean (s.name), true, (int) newScenes.size() }, -1.0 });
        // El nombre de la que suena llega al momento; la lista puede tardar.
        if (juce::isPositiveAndBelow (info.scene, (int) newScenes.size()))
            newScenes[(size_t) info.scene].id.name = clean (info.sceneName);

        // Al conectar, la lista tarda: vacía no borra la que había hasta pasados 12 s (el dispositivo la repite cada 10).
        if (! heard)
            heardSinceMs = nowMs;
        const bool settled = nowMs - heardSinceMs > 12000.0;
        if (! newLocators.empty() || locatorsLive || settled)
        {
            if (locatorsLive)
                follow (locators, newLocators, false);
            locatorsLive = locatorsLive || ! newLocators.empty();
            locators = std::move (newLocators);
        }
        if (! newScenes.empty())
        {
            follow (scenes, newScenes, true);
            scenes = std::move (newScenes);
        }
        heard = connected = usable = true;
        seeded = false;
        host_ = host;
        trackScene (info, host, playing, nowMs);
    }

    void fill (ape::SectionTable& t) const
    {
        t = {};
        t.on = on && (usable || seeded);
        if (! t.on)
            return;
        for (const auto& l : locators)
            if (t.count < ape::SectionTable::maxMarks)
            {
                t.beats[(size_t) t.count] = l.beat;
                t.amounts[(size_t) t.count++] = amountOf (l.id);
            }
        t.scene = current.index >= 0;
        t.sceneAmount = t.scene ? amountOf (current) : 1.0f;
        t.next = hasQueued;
        t.nextBeat = queuedBeat;
        t.nextAmount = hasQueued ? amountOf (queued) : 1.0f;
    }

    std::vector<Row> rows() const
    {
        std::vector<Row> list;
        const auto find = [&list] (const SectionId& id) { return std::find_if (list.begin(), list.end(), [&] (const Row& r) { return r.id.matches (id); }); };
        const auto add = [&] (const SectionId& id)
        {
            if (find (id) == list.end())
                list.push_back ({ id, amountOf (id) });
        };
        for (const auto& l : locators)
            add (l.id);
        const bool named = ! list.empty() || std::any_of (scenes.begin(), scenes.end(), [] (const auto& s) { return s.id.name.isNotEmpty(); });
        for (const auto& s : scenes)        // las escenas sin nombre estorban: solo si no hay otra cosa, suenan o tienen su cantidad
            if (s.id.name.isNotEmpty() || ! named || s.id.matches (current) || (hasQueued && s.id.matches (queued)) || amountOf (s.id) < 1.0f)
                add (s.id);
        if (list.empty())                   // sin señal ni listas: lo guardado
            for (const auto& e : entries)
                add (e.id);

        SectionId now = current;
        bool any = now.index >= 0;
        if (! any)
            for (const auto& l : locators)
                if (l.beat <= host_ + 1.0e-6)
                {
                    now = l.id;
                    any = true;
                }
        if (any && (usable || seeded))
            if (const auto it = find (now); it != list.end())
                it->playing = true;
        if (hasQueued)
            if (const auto it = find (queued); it != list.end())
                it->waiting = ! it->playing;
        return list;
    }

    /** La cantidad de donde está ahora la canción. */
    float currentAmount() const
    {
        for (const auto& r : rows())
            if (r.playing)
                return r.amount;
        return 1.0f;
    }

    //== Con el proyecto
    juce::String toString() const
    {
        juce::Array<juce::var> amounts, marks;
        for (const auto& e : entries)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("n", e.id.name);
            o->setProperty ("s", e.id.scene);
            o->setProperty ("i", e.id.index);
            o->setProperty ("a", (double) e.amount);
            amounts.add (juce::var (o));
        }
        for (const auto& l : locators)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("n", l.id.name);
            o->setProperty ("b", l.beat);
            marks.add (juce::var (o));
        }
        auto* root = new juce::DynamicObject();
        const juce::var holder (root);
        root->setProperty ("on", on);
        root->setProperty ("amounts", amounts);
        root->setProperty ("locators", marks);
        return juce::JSON::toString (holder, true, 9);
    }

    void fromString (const juce::String& text)
    {
        *this = {};
        const auto root = juce::JSON::parse (text);
        on = (bool) root.getProperty ("on", false);
        if (const auto* amounts = root.getProperty ("amounts", {}).getArray())
            for (const auto& a : *amounts)
                setAmount ({ a.getProperty ("n", {}).toString(), (bool) a.getProperty ("s", false), (int) a.getProperty ("i", -1) },
                           (float) finite ((double) a.getProperty ("a", 1.0), 1.0));
        if (const auto* marks = root.getProperty ("locators", {}).getArray())
            for (const auto& m : *marks)
                locators.push_back ({ { m.getProperty ("n", {}).toString(), false, (int) locators.size() }, finite ((double) m.getProperty ("b", 0.0), 0.0) });
        std::stable_sort (locators.begin(), locators.end(), [] (const auto& a, const auto& b) { return a.beat < b.beat; });
        seeded = ! locators.empty();
    }

private:
    struct Entry { SectionId id; float amount = 1.0f; };

    static juce::String clean (const std::string& s) { return juce::String::fromUTF8 (s.c_str()).trim(); }
    static double finite (double v, double fallback) { return std::isfinite (v) ? v : fallback; }

    /** La cantidad sigue a la sección a la que se le cambia el nombre. Si quedan otras con el nombre de antes, se copia; si el nombre
        nuevo ya era de otra sección, toma la de esa. */
    void follow (const Marks& before, const Marks& after, bool byIndex)
    {
        if (byIndex && before.size() != after.size())
            return;
        const auto contains = [] (const Marks& list, const SectionId& id) { return std::any_of (list.begin(), list.end(), [&] (const auto& m) { return m.id.matches (id); }); };
        for (size_t i = 0; i < after.size(); ++i)
        {
            const auto& now = after[i].id;
            const SectionMark* was = nullptr;
            if (byIndex)
                was = &before[i];
            else
                for (const auto& b : before)
                    if (std::abs (b.beat - after[i].beat) < 1.0e-6)
                        was = &b;
            if (was == nullptr || was->id.matches (now) || contains (before, now))
                continue;
            const auto matching = [this] (const SectionId& id) { return std::find_if (entries.begin(), entries.end(), [&] (const Entry& e) { return e.id.matches (id); }); };
            const auto entry = matching (was->id);
            if (entry == entries.end() || matching (now) != entries.end())
                continue;
            if (contains (after, was->id) || contains (byIndex ? locators : scenes, was->id))
                entries.push_back ({ now, Entry (*entry).amount });
            else
                entry->id = now;
        }
    }

    /** La escena que suena, y la lanzada que espera. Live deja de anunciar la que espera unos milisegundos antes de contar que ya suena, y las
        dos cosas pueden llegar antes de que el audio alcance el compás: cerca de su pulso se la deja entrar, hasta un segundo. */
    void trackScene (const masterlink::Info& info, double host, bool playing, double nowMs)
    {
        const SectionId heardScene = info.scene >= 0 ? SectionId { clean (info.sceneName), true, info.scene } : SectionId {};
        if (info.nextScene >= 0 && playing)
        {
            queued = { clean (info.nextSceneName), true, info.nextScene };
            queuedBeat = info.nextSceneBeat;
            hasQueued = true;
            goneSinceMs = -1.0;
        }
        else if (hasQueued)
        {
            if (goneSinceMs < 0.0)
                goneSinceMs = nowMs;
            const bool confirmed = heardScene.index == queued.index && host >= queuedBeat;
            const bool entering = playing && host > queuedBeat - 0.5 && host < queuedBeat + 8.0 && nowMs - goneSinceMs < 1000.0;
            if (confirmed || ! entering)
                hasQueued = false;
        }
        // Mientras espera, lo que suena sigue siendo lo de antes aunque Live ya cuente la nueva.
        if (! (hasQueued && heardScene.index == queued.index))
            current = heardScene;
    }

    std::vector<Entry> entries;
    Marks locators, scenes;
    SectionId current, queued;
    bool hasQueued = false, connected = false, usable = false, seeded = false, heard = false, locatorsLive = false;
    double queuedBeat = 0.0, goneSinceMs = -1.0, host_ = 0.0, firstUpdateMs = -1.0, heardSinceMs = 0.0;
};
