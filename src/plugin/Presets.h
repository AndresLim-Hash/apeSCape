// Presets en disco, compartidos por todos los proyectos y formatos:
//   Documentos/BlackPanda/apeSCape/Presets/*.apepreset   (todo el plugin, en XML)
//   Documentos/BlackPanda/apeSCape/Formas/*.apeforma     (una curva: "x,y,curva;x,y,curva;…")
// Los favoritos se guardan en un archivo de texto por carpeta. Todo esto ocurre en el hilo de mensajes.
#pragma once

#include <juce_core/juce_core.h>

class PresetFolder
{
public:
    PresetFolder (const juce::String& subfolder, const juce::String& fileExtension)
        : folder (juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("BlackPanda/apeSCape").getChildFile (subfolder)),
          extension (fileExtension)
    {
    }

    const juce::File& getFolder() const noexcept { return folder; }
    const juce::String& getExtension() const noexcept { return extension; }

    /** Nombres ordenados: primero los favoritos, después el resto, por orden alfabético. */
    juce::StringArray list() const
    {
        juce::StringArray favourites, others;
        for (const auto& file : folder.findChildFiles (juce::File::findFiles, false, "*" + extension))
            (isFavourite (file.getFileNameWithoutExtension()) ? favourites : others).add (file.getFileNameWithoutExtension());
        favourites.sortNatural();
        others.sortNatural();
        favourites.addArray (others);
        return favourites;
    }

    juce::File fileFor (const juce::String& name) const { return folder.getChildFile (juce::File::createLegalFileName (name.trim()) + extension); }
    bool exists (const juce::String& name) const { return fileFor (name).existsAsFile(); }

    bool save (const juce::String& name, const juce::String& content) const
    {
        return name.trim().isNotEmpty() && folder.createDirectory().wasOk() && fileFor (name).replaceWithText (content);
    }

    juce::String load (const juce::String& name) const { return fileFor (name).loadFileAsString(); }

    bool remove (const juce::String& name) const
    {
        setFavourite (name, false);
        return fileFor (name).moveToTrash();
    }

    bool rename (const juce::String& from, const juce::String& to) const
    {
        if (to.trim().isEmpty() || exists (to) || ! fileFor (from).moveFileTo (fileFor (to)))
            return false;
        if (isFavourite (from))
        {
            setFavourite (from, false);
            setFavourite (to, true);
        }
        return true;
    }

    bool isFavourite (const juce::String& name) const { return favourites().contains (name); }

    void setFavourite (const juce::String& name, bool on) const
    {
        auto names = favourites();
        names.removeString (name);
        if (on)
            names.add (name);
        folder.createDirectory();
        favouritesFile().replaceWithText (names.joinIntoString ("\n"));
    }

private:
    juce::File favouritesFile() const { return folder.getChildFile ("favoritos.txt"); }

    juce::StringArray favourites() const
    {
        juce::StringArray names;
        names.addLines (favouritesFile().loadFileAsString());
        names.removeEmptyStrings();
        return names;
    }

    juce::File folder;
    juce::String extension;
};
