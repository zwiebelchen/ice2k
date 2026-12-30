/*
 * ice2k: Verknüpfungen in Schnellstartleiste und Startmenü (siehe
 * shellmenu.h). Die Dialoge und Dateioperationen macht i2kshortcut.
 *
 * Startmenü: Die Einträge kommen aus ~/.icewm/menu (entspricht "Alle
 * Benutzer"). Persönliche Änderungen liegen als Verknüpfungen in
 * ~/.icewm/startmenu/Programs/<Untermenü>/:
 *   - eigene Einträge (.desktop, andere Dateien, Ordner = Untermenüs)
 *   - geänderte Einträge der Menüdatei: .desktop mit X-Ice2k-Replaces=<Name>
 *     an deren Stelle
 *   - .hidden: "Programs/<Untermenü>/<Name>" je Zeile, ausgeblendete
 *     Einträge der Menüdatei (gelöscht oder ersetzt)
 *   - .sorted: "Programs/<Untermenü>" je Zeile, nach Namen sortierte Menüs
 */
#include "config.h"
#include "shellmenu.h"
#include "objmenu.h"
#include "ymenuitem.h"
#include "yicon.h"
#include "yapp.h"
#include "yxapp.h"
#include <X11/Xatom.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <set>

namespace shellmenu {

static bool german() {
    static int g = -1;
    if (g < 0) {
        const char* v = getenv("LC_ALL");
        if (!v || !*v) v = getenv("LC_MESSAGES");
        if (!v || !*v) v = getenv("LANG");
        g = v && strncmp(v, "de", 2) == 0;
    }
    return g;
}

const char* text(const char* en, const char* de) {
    return german() ? de : en;
}

std::string homeDir() {
    const char* h = getenv("HOME");
    return h ? h : "/";
}

std::string shellQuote(const std::string& s) {
    std::string r = "'";
    for (char c : s) {
        if (c == '\'') r += "'\\''";
        else r += c;
    }
    return r + "'";
}

std::string quoteArg(const std::string& s) {
    bool plain = !s.empty();
    for (unsigned char c : s)
        if (!isalnum(c) && !strchr("/._-+:=,@", c))
            plain = false;
    return plain ? s : shellQuote(s);
}

std::string trimStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Exec-Zeile einer .desktop-Datei ohne Feldcodes (%f, %U ...)
static std::string stripFieldCodes(const std::string& e) {
    std::string r;
    for (size_t i = 0; i < e.size(); i++) {
        if (e[i] == '%' && i + 1 < e.size()) {
            if (e[i + 1] == '%') r += '%';
            i++;
            continue;
        }
        r += e[i];
    }
    return trimStr(r);
}

bool readDesktop(const std::string& path, Entry& it) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    char buf[4096];
    bool inEntry = false, terminal = false;
    std::string name, nameLoc, exec, icon, type, url;
    bool de = german();
    while (fgets(buf, sizeof buf, f)) {
        std::string l = trimStr(buf);
        if (l.empty() || l[0] == '#') continue;
        if (l[0] == '[') { inEntry = (l == "[Desktop Entry]"); continue; }
        if (!inEntry) continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trimStr(l.substr(0, eq)), v = trimStr(l.substr(eq + 1));
        if (k == "Name") name = v;
        else if (de && (k == "Name[de]" || k == "Name[de_DE]")) nameLoc = v;
        else if (k == "Exec") exec = v;
        else if (k == "Icon") icon = v;
        else if (k == "Type") type = v;
        else if (k == "URL") url = v;
        else if (k == "Terminal") terminal = (v == "true" || v == "1");
        else if (k == "X-Ice2k-Replaces") it.replaces = v;
    }
    fclose(f);
    it.name = nameLoc.empty() ? name : nameLoc;
    if (type == "Link" && !url.empty())
        exec = "xdg-open " + shellQuote(url);
    else
        exec = stripFieldCodes(exec);
    if (terminal && !exec.empty())
        exec = "xterm -e " + exec;
    it.exec = exec;
    it.icon = icon;
    return true;
}

std::vector<Entry> readFolder(const std::string& dir, std::vector<std::string>* subdirs) {
    std::vector<Entry> sorted;
    DIR* d = opendir(dir.c_str());
    if (!d) return sorted;
    struct dirent* de;
    while ((de = readdir(d)) != nullptr) {
        if (de->d_name[0] == '.') continue;
        std::string fn = de->d_name;
        std::string p = dir + "/" + fn;
        Entry it;
        it.path = p;
        size_t dot = fn.rfind('.');
        if (dot != std::string::npos && fn.substr(dot) == ".desktop") {
            if (!readDesktop(p, it)) continue;
            if (it.name.empty()) it.name = fn.substr(0, dot);
        } else {
            // andere Dateien und Verknüpfungen: öffnen wie im Explorer
            struct stat st;
            bool isDir = stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            if (isDir && subdirs) {
                subdirs->push_back(fn);
                continue;
            }
            bool isExec = !isDir && access(p.c_str(), X_OK) == 0;
            it.name = fn;
            it.exec = (isDir ? "xfe " + shellQuote(p)
                       : isExec ? shellQuote(p)
                       : "xdg-open " + shellQuote(p));
            it.icon = isDir ? "folder" : isExec ? "app" : "document";
        }
        // wie Windows: nach Namen sortiert (Groß-/Kleinschreibung egal)
        // (Einfügesortierung: IceWMs eigenes swap() verträgt sich nicht mit
        // std::sort)
        auto pos = sorted.begin();
        while (pos != sorted.end() && strcasecmp(pos->name.c_str(), it.name.c_str()) <= 0)
            ++pos;
        sorted.insert(pos, it);
    }
    closedir(d);
    return sorted;
}

std::string helperCommand(ShellItemMenu::Command cmd, const std::string& file,
                          const std::string& dir,
                          const std::vector<std::string>& names)
{
    std::string r = "i2kshortcut ", f = shellQuote(file), used;
    for (const std::string& n : names) used += " " + shellQuote(n);
    switch (cmd) {
    case ShellItemMenu::SendDesktop:   return r + "--send-desktop " + f;
    case ShellItemMenu::SendDocuments: return r + "--send-documents " + f;
    case ShellItemMenu::SendMail:      return r + "--send-mail " + f;
    case ShellItemMenu::Cut:           return r + "--cut " + f;
    case ShellItemMenu::Copy:          return r + "--copy " + f;
    case ShellItemMenu::Paste:         return r + "--paste " + shellQuote(dir) + used;
    case ShellItemMenu::Link:          return r + "--link " + f + " " + shellQuote(dir) + used;
    case ShellItemMenu::Delete:        return r + "--delete " + f;
    case ShellItemMenu::Rename:        return r + "--rename " + f;
    case ShellItemMenu::Properties:    return r + "--properties " + f;
    default:                           return "true";
    }
}

// Liegen Dateien in der Zwischenablage (Explorer, i2kshortcut)? Fragt den
// Besitzer nach den angebotenen Formaten und wartet höchstens 150 ms.
static bool clipboardHasFiles() {
    Display* dpy = xapp->display();
    if (XGetSelectionOwner(dpy, _XA_CLIPBOARD) == None)
        return false;
    Atom files = XInternAtom(dpy, "x-special/gnome-copied-files", False);
    Atom uris = XInternAtom(dpy, "text/uri-list", False);
    Atom prop = XInternAtom(dpy, "ICE2K_CLIP_TARGETS", False);
    Window win = XCreateSimpleWindow(dpy, xapp->root(), -10, -10, 1, 1, 0, 0, 0);
    XConvertSelection(dpy, _XA_CLIPBOARD, _XA_TARGETS, prop, win, CurrentTime);
    bool found = false;
    XEvent ev;
    for (int i = 0; i < 30; i++) {
        if (XCheckTypedWindowEvent(dpy, win, SelectionNotify, &ev)) {
            Atom type = None;
            int format = 0;
            unsigned long count = 0, left = 0;
            unsigned char* data = nullptr;
            if (ev.xselection.property != None &&
                XGetWindowProperty(dpy, win, prop, 0, 1024, True, AnyPropertyType,
                                   &type, &format, &count, &left, &data) == Success &&
                data)
            {
                if (format == 32)
                    for (unsigned long k = 0; k < count; k++) {
                        Atom a = Atom(((long *) data)[k]);
                        found |= a == files || a == uris;
                    }
                XFree(data);
            }
            break;
        }
        usleep(5000);
    }
    XDestroyWindow(dpy, win);
    return found;
}

} // namespace shellmenu

using namespace shellmenu;

// --- Kontextmenü ------------------------------------------------------------

ShellItemMenu::ShellItemMenu(bool sortable) {
    YMenu* send = new YMenu();
    send->addItem(text("Desktop (create shortcut)", "Desktop (Verknüpfung erstellen)"), -1, null, fActions[SendDesktop], "win2k-showdesktop");
    send->addItem(text("My Documents", "Eigene Dateien"), -1, null, fActions[SendDocuments], "win2k-mydocs");
    send->addItem(text("Mail Recipient", "E-Mail-Empfänger"), -1, null, fActions[SendMail], "win2k-mail");
    send->setContextStyle();

    addItem(text("_Open", "Ö_ffnen"), -2, null, fActions[Open])->setBold(true);
    addSeparator();
    addSubmenu(text("Se_nd To", "_Senden an"), -2, send);
    addSeparator();
    addItem(text("Cu_t", "_Ausschneiden"), -2, null, fActions[Cut]);
    addItem(text("_Copy", "_Kopieren"), -2, null, fActions[Copy]);
    addItem(text("_Paste", "E_infügen"), -2, null, fActions[Paste])->setEnabled(clipboardHasFiles());
    addSeparator();
    addItem(text("Create _Shortcut", "_Verknüpfung erstellen"), -2, null, fActions[Link]);
    addItem(text("_Delete", "_Löschen"), -2, null, fActions[Delete]);
    addItem(text("Rena_me", "_Umbenennen"), -2, null, fActions[Rename]);
    addSeparator();
    if (sortable)
        addItem(text("Sort _by Name", "_Nach Namen sortieren"), -2, null, fActions[Sort]);
    addItem(text("P_roperties", "Ei_genschaften"), -2, null, fActions[Properties]);
    setContextStyle();
}

ShellItemMenu::Command ShellItemMenu::command(YAction action) const {
    for (int i = 0; i < NoCommand; i++)
        if (fActions[i] == action)
            return Command(i);
    return NoCommand;
}

// --- Startmenü --------------------------------------------------------------

namespace {

std::string startDir() {
    return homeDir() + "/.icewm/startmenu";
}

std::string fileName(const std::string& name) {
    std::string r;
    for (char c : name) r += c == '/' ? '_' : c;
    if (r.empty() || r[0] == '.') r = "_" + r;
    return r;
}

void makeDirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); i++)
        if (i == dir.size() || dir[i] == '/')
            mkdir(dir.substr(0, i).c_str(), 0755);
}

std::set<std::string> readLines(const std::string& path) {
    std::set<std::string> lines;
    FILE* f = fopen(path.c_str(), "r");
    if (f) {
        char buf[4096];
        while (fgets(buf, sizeof buf, f)) {
            std::string l = buf;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (!l.empty()) lines.insert(l);
        }
        fclose(f);
    }
    return lines;
}

bool addLine(const std::string& path, const std::string& line) {
    if (readLines(path).count(line)) return true;
    FILE* f = fopen(path.c_str(), "a");
    if (!f) return false;
    fprintf(f, "%s\n", line.c_str());
    return fclose(f) == 0;
}

// Eintrag aus dem persönlichen Ordner
class ShellObject: public DObject {
public:
    ShellObject(IApp* app, const Entry& entry, ref<YIcon> icon) :
        DObject(app, mstring(entry.name.c_str()), icon), fExec(entry.exec) {}
    virtual void open() {
        if (!fExec.empty())
            app()->runCommand(fExec.c_str());
    }
private:
    std::string fExec;
};

class StartFolder: public MenuItemContext, public YActionListener {
public:
    StartFolder(IApp* app, ObjectMenu* menu, const std::string& key, const std::string& dir) :
        fApp(app), fMenu(menu), fKey(key), fDir(dir), fItemMenu(nullptr), fCurrent(-1) {}
    virtual ~StartFolder() { delete fItemMenu; }

    void apply(const std::set<std::string>& hidden, const std::set<std::string>& sorted);

    virtual bool hasContext(int item) { return find(item) >= 0; }
    virtual YMenu* contextMenu(int item);
    virtual void actionPerformed(YAction action, unsigned modifiers);

private:
    // path leer: Eintrag der Menüdatei, noch ohne eigene Datei
    struct Item {
        YAction action;
        Entry entry;
    };

    int find(int item) const;
    YMenuItem* createItem(const Entry& entry);
    void sortItems();
    bool write(const std::string& path, const Entry& entry, bool replaces);
    std::string adopt(Item& item);
    std::string temporary(const Item& item);

    IApp* fApp;
    ObjectMenu* fMenu;
    std::string fKey, fDir;
    ShellItemMenu* fItemMenu;
    int fCurrent;
    std::vector<Item> fItems;
};

YMenuItem* StartFolder::createItem(const Entry& entry) {
    ref<YIcon> icon;
    if (!entry.icon.empty())
        icon = YIcon::getIcon(entry.icon.c_str());
    if (icon == null || icon->small() == null)
        icon = YIcon::getIcon("app");
    DObject* object = new ShellObject(fApp, entry, icon);
    // "_" gehört hier zum Namen und markiert keine Zugriffstaste
    bool raw = entry.name.find('_') != std::string::npos;
    YMenuItem* item = fMenu->getObjectItem(object, raw ? -1 : -3);
    item->setIcon(icon);
    fItems.push_back(Item { item->getAction(), entry });
    return item;
}

void StartFolder::apply(const std::set<std::string>& hidden, const std::set<std::string>& sorted) {
    std::vector<std::string> subdirs;
    std::vector<Entry> own = readFolder(fDir, &subdirs);

    for (int i = 0; i < fMenu->itemCount(); i++) {
        YMenuItem* item = fMenu->getItem(i);
        if (!item->haveName()) continue;
        std::string name = item->getName().c_str();
        if (item->getSubmenu()) {
            // Menüs, die erst beim Öffnen geladen werden, sind noch leer
            ObjectMenu* sub = dynamic_cast<ObjectMenu*>(item->getSubmenu());
            if (sub && sub->itemCount()) {
                std::string fn = fileName(name);
                StartFolder* folder = new StartFolder(fApp, sub, fKey + "/" + name, fDir + "/" + fn);
                sub->setItemContext(folder);
                folder->apply(hidden, sorted);
                for (size_t k = 0; k < subdirs.size(); k++)
                    if (subdirs[k] == fn) {
                        subdirs.erase(subdirs.begin() + k);
                        break;
                    }
            }
            continue;
        }
        DObject* object = fMenu->findObject(item->getAction());
        mstring command(object ? object->commandLine() : null);
        if (command == null) continue;
        if (hidden.count(fKey + "/" + name)) {
            YMenuItem* replacement = nullptr;
            for (size_t k = 0; k < own.size(); k++)
                if (own[k].replaces == name) {
                    replacement = createItem(own[k]);
                    own.erase(own.begin() + k);
                    break;
                }
            if (replacement) {
                fMenu->setItem(i, replacement);
                delete item;
            } else {
                fMenu->removeItem(i--);
            }
            continue;
        }
        Entry entry;
        entry.name = name;
        entry.exec = command.c_str();
        if (item->getIcon() != null)
            entry.icon = item->getIcon()->iconName().string();
        fItems.push_back(Item { item->getAction(), entry });
    }

    for (const std::string& fn : subdirs) {
        // Leere Ordner bleiben z.B. übrig, wenn die geänderten Einträge
        // eines Untermenüs gelöscht oder verschoben wurden
        std::vector<std::string> inner;
        if (readFolder(fDir + "/" + fn, &inner).empty() && inner.empty())
            continue;
        ObjectMenu* sub = new ObjectMenu(fMenu->getActionListener());
        StartFolder* folder = new StartFolder(fApp, sub, fKey + "/" + fn, fDir + "/" + fn);
        sub->setItemContext(folder);
        folder->apply(hidden, sorted);
        YMenuItem* item = fMenu->addSubmenu(fn.c_str(), fn.find('_') != std::string::npos ? -1 : -3, sub);
        item->setIcon(YIcon::getIcon("folder"));
    }
    for (const Entry& entry : own)
        fMenu->add(createItem(entry));

    bool const sort = sorted.count(fKey);
    for (int i = fMenu->itemCount() - 1; i >= 0; i--)
        if (fMenu->getItem(i)->isSeparator() &&
            (sort || i == 0 || i == fMenu->itemCount() - 1 ||
             fMenu->getItem(i - 1)->isSeparator()))
            fMenu->removeItem(i);
    if (sort)
        sortItems();

    if (fMenu->itemCount() == 0)
        fMenu->addLabel(text("(Empty)", "(Leer)"))->setEnabled(false);
}

// wie "Nach Namen sortieren" unter Windows: Ordner zuerst
void StartFolder::sortItems() {
    int const count = fMenu->itemCount();
    for (int i = 1; i < count; i++) {
        YMenuItem* item = fMenu->getItem(i);
        int k = i;
        for (; k > 0; k--) {
            YMenuItem* prev = fMenu->getItem(k - 1);
            bool a = item->getSubmenu(), b = prev->getSubmenu();
            if (a != b ? b : item->getName().collate(prev->getName(), true) >= 0)
                break;
            fMenu->setItem(k, prev);
        }
        fMenu->setItem(k, item);
    }
}

int StartFolder::find(int item) const {
    if (item < 0 || item >= fMenu->itemCount()) return -1;
    YAction action = fMenu->getItem(item)->getAction();
    if (action == actionNull) return -1;
    for (size_t i = 0; i < fItems.size(); i++)
        if (fItems[i].action == action)
            return int(i);
    return -1;
}

YMenu* StartFolder::contextMenu(int item) {
    fCurrent = find(item);
    if (fCurrent < 0) return nullptr;
    delete fItemMenu;
    fItemMenu = new ShellItemMenu(true);
    fItemMenu->setActionListener(this);
    return fItemMenu;
}

bool StartFolder::write(const std::string& path, const Entry& entry, bool replaces) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    std::string exec;
    for (char c : entry.exec) exec += c == '%' ? std::string("%%") : std::string(1, c);
    fprintf(f, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s\n",
            entry.name.c_str(), exec.c_str());
    if (!entry.icon.empty()) fprintf(f, "Icon=%s\n", entry.icon.c_str());
    if (replaces) fprintf(f, "X-Ice2k-Replaces=%s\n", entry.name.c_str());
    return fclose(f) == 0;
}

// Eintrag der Menüdatei durch eine eigene, änderbare Verknüpfung ersetzen
std::string StartFolder::adopt(Item& item) {
    makeDirs(fDir);
    std::string base = fDir + "/" + fileName(item.entry.name), path = base + ".desktop";
    for (int n = 2; access(path.c_str(), F_OK) == 0; n++)
        path = base + " (" + std::to_string(n) + ").desktop";
    if (!write(path, item.entry, true)) return "";
    if (!addLine(startDir() + "/.hidden", fKey + "/" + item.entry.name)) {
        unlink(path.c_str());
        return "";
    }
    return path;
}

// Verknüpfung zum Kopieren und Senden; der Eintrag selbst bleibt, wie er ist
std::string StartFolder::temporary(const Item& item) {
    std::string dir = homeDir() + "/.cache/ice2k/shortcuts";
    makeDirs(dir);
    std::string path = dir + "/" + fileName(item.entry.name) + ".desktop";
    return write(path, item.entry, false) ? path : "";
}

void StartFolder::actionPerformed(YAction action, unsigned modifiers) {
    typedef ShellItemMenu Cmd;
    Cmd::Command cmd = fItemMenu ? fItemMenu->command(action) : Cmd::NoCommand;
    if (cmd == Cmd::NoCommand || fCurrent < 0 || fCurrent >= int(fItems.size()))
        return;
    Item& item = fItems[fCurrent];
    if (cmd == Cmd::Open) {
        DObject* object = fMenu->findObject(item.action);
        if (object) object->open();
        return;
    }
    if (cmd == Cmd::Sort) {
        makeDirs(startDir());
        addLine(startDir() + "/.sorted", fKey);
        return;
    }

    std::string file = item.entry.path, prefix;
    if (file.empty() && cmd != Cmd::Paste) {
        if (cmd == Cmd::Cut || cmd == Cmd::Delete || cmd == Cmd::Rename || cmd == Cmd::Properties) {
            file = adopt(item);
            // Bricht der Benutzer den Dialog ab, macht i2kshortcut das
            // Ersetzen rückgängig
            if (cmd != Cmd::Cut)
                prefix = " --adopted " + shellQuote(startDir() + "/.hidden") + " " +
                         shellQuote(fKey + "/" + item.entry.name);
        } else {
            file = temporary(item);
        }
        if (file.empty()) return;
    }
    if (cmd == Cmd::Paste || cmd == Cmd::Link)
        makeDirs(fDir);
    std::vector<std::string> names;
    for (int i = 0; i < fMenu->itemCount(); i++)
        if (fMenu->getItem(i)->haveName())
            names.push_back(fMenu->getItem(i)->getName().c_str());
    std::string line = helperCommand(cmd, file, fDir, names);
    line.insert(strlen("i2kshortcut"), prefix);
    fApp->runCommand(line.c_str());
}

} // namespace

void shellmenu::applyStartFolder(IApp* app, ObjectMenu* startMenu) {
    for (int i = 0; i < startMenu->itemCount(); i++) {
        YMenuItem* item = startMenu->getItem(i);
        ObjectMenu* programs = dynamic_cast<ObjectMenu*>(item->getSubmenu());
        if (programs == nullptr || programs->itemCount() == 0) continue;
        // "Programme" heißt je Sprache anders, das Symbol ist immer gleich
        std::string icon = item->getIcon() != null ? item->getIcon()->iconName().string() : "";
        if (icon != "win2k-programs") continue;
        StartFolder* folder = new StartFolder(app, programs, "Programs", startDir() + "/Programs");
        programs->setItemContext(folder);
        folder->apply(readLines(startDir() + "/.hidden"), readLines(startDir() + "/.sorted"));
        break;
    }
}

// vim: set sw=4 ts=4 et:
