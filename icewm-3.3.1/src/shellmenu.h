#ifndef SHELLMENU_H
#define SHELLMENU_H

// ice2k: Verknüpfungen in Schnellstartleiste und Startmenü wie unter
// Windows 2000 -- Ordner einlesen, Kontextmenü der Einträge und die
// persönlichen Änderungen am Startmenü (~/.icewm/startmenu).

#include "ymenu.h"
#include "yaction.h"
#include <string>
#include <vector>

class IApp;
class ObjectMenu;

// Kontextmenü einer Verknüpfung: Öffnen, Senden an, Ausschneiden, Kopieren,
// Einfügen, Verknüpfung erstellen, Löschen, Umbenennen, (Nach Namen
// sortieren,) Eigenschaften
class ShellItemMenu: public YMenu {
public:
    enum Command {
        Open, SendDesktop, SendDocuments, SendMail, Cut, Copy, Paste,
        Link, Delete, Rename, Sort, Properties, NoCommand
    };
    ShellItemMenu(bool sortable);
    Command command(YAction action) const;
private:
    YAction fActions[NoCommand];
};

namespace shellmenu {

struct Entry {
    std::string path, name, exec, icon;
    std::string replaces;       // Eintrag der Menüdatei, den diese Datei ersetzt
};

const char* text(const char* en, const char* de);
std::string homeDir();
std::string trimStr(const std::string& s);
std::string shellQuote(const std::string& s);
std::string quoteArg(const std::string& s);     // nur wenn nötig

bool readDesktop(const std::string& path, Entry& entry);
// Einträge eines Ordners nach Namen sortiert; mit subdirs landen die
// Unterordner dort statt als Einträge
std::vector<Entry> readFolder(const std::string& dir,
                              std::vector<std::string>* subdirs = nullptr);

// Aufruf von i2kshortcut für einen Befehl des Kontextmenüs. dir: Ordner
// für Einfügen/Verknüpfung erstellen, names: dort schon vergebene Namen
std::string helperCommand(ShellItemMenu::Command cmd, const std::string& file,
                          const std::string& dir,
                          const std::vector<std::string>& names);

// Änderungen des Benutzers auf "Programme" anwenden und dessen Einträgen
// Kontextmenüs geben
void applyStartFolder(IApp* app, ObjectMenu* startMenu);

}

#endif

// vim: set sw=4 ts=4 et:
