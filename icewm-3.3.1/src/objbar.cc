/*
 * IceWM
 *
 * Copyright (C) 1999-2002 Marko Macek
 */
#include "config.h"
#include "objmenu.h"
#include "objbar.h"
#include "objbutton.h"
#include "wmtaskbar.h"
#include "wpixmaps.h"
#include "yprefs.h"

ObjectBar::ObjectBar(YWindow *parent): YWindow(parent) {
    setParentRelative();
}

ObjectBar::~ObjectBar() {
    ObjectButton::freeFont();
}

void ObjectBar::addButton(mstring name, ref<YIcon> icon, ObjectButton *button) {
    if (icon != null) {
        button->setIcon(icon, YIcon::smallSize());
        button->setSize(button->width() + 4,
                        max(button->width() + 4, height()));
    } else {
        button->setText(name);
        if (button->height() < height())
            button->setSize(button->width(), height());
    }

    IterType iter(objects.reverseIterator());
    while (++iter && !*iter);
    objects.append(button);

    unsigned w = 0;
    for (ObjectButton* obj : objects) {
        w += obj ? obj->width() : 4;
    }
    setSize(w, height());

    button->show();
}

void ObjectBar::paint(Graphics &g, const YRect& r) {
    if (taskbackPixmap == null && getGradient() == null) {
        g.setColor(taskBarBg);
        g.fillRect(r.x(), r.y(), r.width(), r.height());
    }
}

void ObjectBar::addObject(DObject *object) {
    ObjectButton *button = new ObjectButton(this, object);
    button->setTitle(object->getName().c_str());
    addButton(object->getName(), object->getIcon(), button);
}

void ObjectBar::addSeparator() {
    setSize(int(width()) <= 1 ? 4 : width() + 4, height());
    objects.append(nullptr);
}

void ObjectBar::addContainer(mstring name, ref<YIcon> icon, ObjectMenu *container) {
    if (container) {
        ObjectButton *button = new ObjectButton(this, container);
        button->setTitle(name.c_str());
        addButton(name, icon, button);
    }
}

void ObjectBar::configure(const YRect2& r) {
    if (r.resized() && 1 < r.height()) {
        int left = 0;
        for (ObjectButton* obj : objects) {
            if (obj) {
                int x = rightToLeft ? r.width() - 1 - obj->width() - left : left;
                if (x != obj->x() || obj->y()) {
                    obj->setPosition(x, 0);
                }
                if (obj->height() < r.height()) {
                    obj->setSize(obj->width(), r.height());
                }
                left += obj->width();
            } else
                left += 4;
        }
    }
}

void ObjectBar::handleExpose(const XExposeEvent& e) {
    if (taskbackPixmap != null || getGradient() != null) {
        clearArea(e.x, e.y, e.width, e.height);
    }
}

void ObjectBar::handleButton(const XButtonEvent& up) {
    parent()->handleButton(up);
}

void ObjectBar::refresh() {
    for (ObjectButton* obj : objects) {
        if (obj) {
            obj->repaint();
        }
    }
}

// vim: set sw=4 ts=4 et:

// ---------------------------------------------------------------------------
// ice2k: Schnellstartleiste wie unter Windows 2000 (siehe objbar.h)

#include "wmapp.h"
#include "ymenu.h"
#include "ymenuitem.h"
#include "yicon.h"
#include "obj.h"
#include "prefs.h"
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <algorithm>
#include <string>

namespace {

bool qlGerman() {
    const char* v = getenv("LC_ALL");
    if (!v || !*v) v = getenv("LC_MESSAGES");
    if (!v || !*v) v = getenv("LANG");
    return v && strncmp(v, "de", 2) == 0;
}
const char* QT(const char* en, const char* de) {
    static int g = -1;
    if (g < 0) g = qlGerman();
    return g ? de : en;
}

std::string homeDir() {
    const char* h = getenv("HOME");
    return h ? h : "/";
}

std::string cfgFile() {
    return homeDir() + "/.icewm/cfg/quicklaunch-width";
}

std::string shellQuote(const std::string& s) {
    std::string r = "'";
    for (char c : s) {
        if (c == '\'') r += "'\\''";
        else r += c;
    }
    return r + "'";
}

std::string trimStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Exec-Zeile einer .desktop-Datei ohne Feldcodes (%f, %U ...)
std::string stripFieldCodes(const std::string& e) {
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

bool readDesktop(const std::string& path, QuickLaunch::Item& it) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    char buf[4096];
    bool inEntry = false, terminal = false;
    std::string name, nameLoc, exec, icon, type, url;
    bool de = qlGerman();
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

const int GRIP_W = 7;      // Schieber: 3 Pixel Leiste mit Rand
const int CHEVRON_W = 13;  // "»"

int buttonWidth() {
    return int(YIcon::smallSize()) + 7;   // 23 bei 16-Pixel-Symbolen
}

YColor baseColor() {
    YColor bg(clrNormalButton);
    if (!bg) bg = YColor("#d4d0c8");
    return bg;
}

// Hintergrund der Taskleiste (wie ObjectButton::paint): gepuffertes
// Zeichnen verliert ParentRelative, darum das Taskleistenbild selbst
// mit der Lage in der Taskleiste kacheln
void paintTaskbarBack(YWindow* w, Graphics& g, const YRect& r) {
    if (taskbackPixmap != null) {
        int ox = 0, oy = 0;
        for (YWindow* p = w; p && p != taskBar; p = p->parent()) {
            ox += p->x();
            oy += p->y();
        }
        g.fillPixmap(taskbackPixmap, r.x(), r.y(), r.width(), r.height(), r.x() + ox, r.y() + oy);
    } else {
        g.setColor(taskBarBg);
        g.fillRect(r.x(), r.y(), r.width(), r.height());
    }
}

} // namespace

// Ein Symbol der Leiste
class QLItemObject: public DObject {
public:
    QLItemObject(IApp* app, QuickLaunch* ql, int index, const mstring& name, ref<YIcon> icon) :
        DObject(app, name, icon), fQL(ql), fIndex(index) {}
    virtual void open() { fQL->openItem(fIndex); }
private:
    QuickLaunch* fQL;
    int fIndex;
};

class QLButton: public ObjectButton {
public:
    QLButton(QuickLaunch* ql, int index, DObject* obj) :
        ObjectButton(ql, obj), fQL(ql), fIndex(index) {}
    // wie die Schnellstartleiste von Windows 2000: flach, beim Überfahren
    // ein dünner erhabener Rahmen, gedrückt vertieft mit versetztem Symbol
    virtual void paint(Graphics& g, const YRect& r) {
        paintTaskbarBack(this, g, YRect(0, 0, width(), height()));
        int w = int(width()), h = int(height());
        bool down = (isPressed() || isArmed()) && isOver();
        int o = down ? 1 : 0;
        ref<YIcon> icon = getIcon();
        int size = int(YIcon::smallSize());
        if (icon != null)
            icon->draw(g, (w - size) / 2 + o, (h - size) / 2 + o, size);
        if (isOver() || down) {
            YColor bg = baseColor();
            int const t = (h - size) / 2 - 3, b = t + size + 5;
            g.setColor(down ? bg.darker() : bg.brighter());
            g.drawLine(0, t, w - 2, t);
            g.drawLine(0, t, 0, b - 1);
            g.setColor(down ? bg.brighter() : bg.darker());
            g.drawLine(0, b, w - 1, b);
            g.drawLine(w - 1, t, w - 1, b);
        }
    }
    virtual void handleButton(const XButtonEvent& up) {
        if (up.button == Button3) {
            if (up.type == ButtonRelease)
                fQL->itemMenu(fIndex, up.x_root, up.y_root);
            return;
        }
        ObjectButton::handleButton(up);
    }
private:
    QuickLaunch* fQL;
    int fIndex;
};

// --- Schieber ---------------------------------------------------------------

QLGrip::QLGrip(QuickLaunch* ql, bool left) :
    YWindow(ql), fQL(ql), fLeft(left), fStartWidth(0)
{
    setParentRelative();
    setPointer(YWMApp::sizeRightPointer);
    setTitle("QuickLaunchGrip");
}

void QLGrip::paint(Graphics& g, const YRect& r) {
    paintTaskbarBack(this, g, r);
    // erhabene Leiste wie der Griff einer Symbolleiste unter Windows 2000
    YColor bg = baseColor();
    int const x = 2, t = 2, b = int(height()) - 3;
    g.setColor(bg.brighter());
    g.drawLine(x, t, x + 2, t);
    g.drawLine(x, t, x, b);
    g.setColor(bg.darker());
    g.drawLine(x + 2, t + 1, x + 2, b);
    g.drawLine(x, b, x + 2, b);
}

void QLGrip::handleExpose(const XExposeEvent& e) {
    clearArea(e.x, e.y, e.width, e.height);
    GraphicsBuffer(this).paint();
}

void QLGrip::repaint() {
    GraphicsBuffer(this).paint();
}

bool QLGrip::handleBeginDrag(const XButtonEvent& down, const XMotionEvent& motion) {
    fStartWidth = fQL->contentWidth();
    return down.button == Button1;
}

void QLGrip::handleDrag(const XButtonEvent& down, const XMotionEvent& motion) {
    int dx = motion.x_root - down.x_root;
    fQL->setContentWidth(fLeft ? fStartWidth - dx : fStartWidth + dx, false);
}

void QLGrip::handleEndDrag(const XButtonEvent& down, const XButtonEvent& up) {
    int dx = up.x_root - down.x_root;
    fQL->setContentWidth(fLeft ? fStartWidth - dx : fStartWidth + dx, true);
}

void QLGrip::handleClick(const XButtonEvent& up, int count) {
    if (up.button == Button3 && count == 1)
        fQL->barMenu(up.x_root, up.y_root);
}

// --- "»" --------------------------------------------------------------------

QLChevron::QLChevron(QuickLaunch* ql) :
    YButton(ql, actionNull), fQL(ql), fChevronMenu(new YMenu())
{
    setPopup(fChevronMenu);
    setParentRelative();
    setTitle("QuickLaunchChevron");
    setActionListener(ql);
}

void QLChevron::updatePopup() {
    fQL->fillChevronMenu(fChevronMenu);
}

void QLChevron::paint(Graphics& g, const YRect& r) {
    paintTaskbarBack(this, g, r);
    YColor bg = baseColor();
    int w = int(width()), h = int(height());
    bool down = isArmed() || isPressed();
    if (down) {
        g.setColor(bg.darker());
        g.drawLine(0, 1, w - 1, 1);
        g.drawLine(0, 1, 0, h - 2);
        g.setColor(bg.brighter());
        g.drawLine(0, h - 2, w - 1, h - 2);
        g.drawLine(w - 1, 1, w - 1, h - 2);
    }
    // zwei "›" nebeneinander wie das Original
    int o = down ? 1 : 0;
    int cx = 3 + o, cy = h / 2 - 3 + o;
    g.setColor(YColor::black);
    for (int k = 0; k < 2; k++) {
        int x0 = cx + k * 4;
        for (int i = 0; i < 4; i++) {
            g.drawLine(x0 + i, cy + i, x0 + i + 1, cy + i);
            g.drawLine(x0 + i, cy + 6 - i, x0 + i + 1, cy + 6 - i);
        }
    }
}

void QLChevron::handleExpose(const XExposeEvent& e) {
    clearArea(e.x, e.y, e.width, e.height);
    GraphicsBuffer(this).paint();
}

void QLChevron::repaint() {
    GraphicsBuffer(this).paint();
}

// --- Leiste -----------------------------------------------------------------

upath QuickLaunch::folder() {
    return upath((homeDir() + "/.icewm/quicklaunch").c_str());
}

bool QuickLaunch::available() {
    struct stat st;
    return stat(folder().string(), &st) == 0 && S_ISDIR(st.st_mode);
}

QuickLaunch::QuickLaunch(IApp* app, YWindow* parent, YActionListener* taskbarListener) :
    YWindow(parent),
    fApp(app),
    fTaskbarListener(taskbarListener),
    fGripLeft(new QLGrip(this, true)),
    fGripRight(new QLGrip(this, false)),
    fChevron(new QLChevron(this)),
    fMenu(nullptr),
    fSignature(0),
    fContent(-1),
    fHidden(0),
    fMenuItem(-1),
    fDropSource(None)
{
    setParentRelative();
    setTitle("QuickLaunch");
    setSize(1, 1);

    FILE* f = fopen(cfgFile().c_str(), "r");
    if (f) {
        int w;
        if (fscanf(f, "%d", &w) == 1) fContent = w;
        fclose(f);
    }
    reload();
    fGripLeft->show();
    fGripRight->show();
    fTimer->setTimer(2000, this, true);
}

QuickLaunch::~QuickLaunch() {
    for (YWindow* b : fButtons) delete b;
    fButtons.clear();
    delete fGripLeft;
    delete fGripRight;
    delete fChevron;
    delete fMenu;
}

// Inhalt des Ordners: Name, Änderungszeit und Anzahl -- ändert sich etwas,
// wird neu eingelesen
long QuickLaunch::signature() {
    long sig = 0;
    std::string dir = folder().string();
    struct stat st;
    if (stat(dir.c_str(), &st) == 0) sig = long(st.st_mtime) * 31;
    DIR* d = opendir(dir.c_str());
    if (d) {
        struct dirent* de;
        while ((de = readdir(d)) != nullptr) {
            if (de->d_name[0] == '.') continue;
            std::string p = dir + "/" + de->d_name;
            if (stat(p.c_str(), &st) == 0) sig += long(st.st_mtime) + 7 * long(st.st_size) + 1;
        }
        closedir(d);
    }
    return sig;
}

bool QuickLaunch::handleTimer(YTimer* timer) {
    if (signature() != fSignature) {
        reload();
        if (taskBar) taskBar->relayout();
    }
    return true;
}

void QuickLaunch::reload() {
    fSignature = signature();
    for (YWindow* b : fButtons) delete b;
    fButtons.clear();
    fItems.clear();

    std::string dir = folder().string();
    DIR* d = opendir(dir.c_str());
    std::vector<Item> items;
    if (d) {
        struct dirent* de;
        while ((de = readdir(d)) != nullptr) {
            if (de->d_name[0] == '.') continue;
            std::string fn = de->d_name;
            std::string p = dir + "/" + fn;
            Item it;
            it.path = p;
            size_t dot = fn.rfind('.');
            if (dot != std::string::npos && fn.substr(dot) == ".desktop") {
                if (!readDesktop(p, it)) continue;
                if (it.name.empty()) it.name = fn.substr(0, dot);
            } else {
                // andere Dateien und Verknüpfungen: öffnen wie im Explorer
                struct stat st;
                bool isDir = stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
                bool isExec = !isDir && access(p.c_str(), X_OK) == 0;
                it.name = fn;
                it.exec = (isDir ? "xfe " + shellQuote(p)
                           : isExec ? shellQuote(p)
                           : "xdg-open " + shellQuote(p));
                it.icon = isDir ? "folder" : isExec ? "app" : "document";
            }
            items.push_back(it);
        }
        closedir(d);
    }
    // wie Windows: nach Namen sortiert (Groß-/Kleinschreibung egal)
    // (Einfügesortierung: IceWMs eigenes swap() verträgt sich nicht mit
    // std::sort)
    fItems.clear();
    for (const Item& it : items) {
        auto pos = fItems.begin();
        while (pos != fItems.end() && strcasecmp(pos->name.c_str(), it.name.c_str()) <= 0)
            ++pos;
        fItems.insert(pos, it);
    }

    for (int i = 0; i < int(fItems.size()); i++) {
        ref<YIcon> icon;
        if (!fItems[i].icon.empty())
            icon = YIcon::getIcon(fItems[i].icon.c_str());
        if (icon == null || icon->small() == null)
            icon = YIcon::getIcon("app");
        QLItemObject* obj = new QLItemObject(fApp, this, i, mstring(fItems[i].name.c_str()), icon);
        QLButton* b = new QLButton(this, i, obj);
        b->setTitle(fItems[i].name.c_str());
        b->setToolTip(mstring(fItems[i].name.c_str()));
        if (icon != null)
            b->setIcon(icon, YIcon::smallSize());
        fButtons.push_back(b);
    }
    if (fContent < 0) fContent = naturalWidth();
    setContentWidth(fContent, false);
    // neue Symbole immer anordnen und einblenden (auch bei gleicher Breite)
    layoutItems();
}

int QuickLaunch::naturalWidth() const {
    return int(fItems.size()) * buttonWidth();
}

void QuickLaunch::setContentWidth(int w, bool save) {
    // höchstens etwas Luft hinter dem letzten Symbol, mindestens "»"
    int maxW = naturalWidth() + buttonWidth();
    if (w > maxW) w = maxW;
    if (w < CHEVRON_W) w = CHEVRON_W;
    bool changed = w != fContent || int(width()) != w + 2 * GRIP_W;
    fContent = w;
    if (changed) {
        setSize(unsigned(fContent + 2 * GRIP_W), max(1U, height()));
        layoutItems();
        if (taskBar) {
            taskBar->relayout();
            taskBar->relayoutNow();
        }
    }
    if (save) {
        std::string dir = homeDir() + "/.icewm/cfg";
        mkdir(dir.c_str(), 0755);
        FILE* f = fopen(cfgFile().c_str(), "w");
        if (f) {
            fprintf(f, "%d\n", fContent);
            fclose(f);
        }
    }
}

void QuickLaunch::configure(const YRect2& r) {
    if (r.resized())
        layoutItems();
}

void QuickLaunch::layoutItems() {
    int h = int(height());
    if (h < 2) return;
    int bw = buttonWidth();
    int n = int(fButtons.size());
    int fit = fContent / bw;
    bool overflow = fit < n;
    if (overflow) fit = max(0, (fContent - CHEVRON_W) / bw);
    fHidden = overflow ? fit : n;

    fGripLeft->setGeometry(YRect(0, 0, GRIP_W, h));
    fGripRight->setGeometry(YRect(GRIP_W + fContent, 0, GRIP_W, h));
    for (int i = 0; i < n; i++) {
        YWindow* b = fButtons[i];
        if (i < fHidden) {
            b->setGeometry(YRect(GRIP_W + i * bw, 0, bw, h));
            b->show();
        } else {
            b->hide();
        }
    }
    if (overflow) {
        fChevron->setGeometry(YRect(GRIP_W + fContent - CHEVRON_W, 0, CHEVRON_W, h));
        fChevron->show();
    } else {
        fChevron->hide();
    }
}

void QuickLaunch::paint(Graphics& g, const YRect& r) {
    paintTaskbarBack(this, g, r);
}

void QuickLaunch::handleExpose(const XExposeEvent& e) {
    if (taskbackPixmap != null || getGradient() != null)
        clearArea(e.x, e.y, e.width, e.height);
}

void QuickLaunch::repaint() {
    for (YWindow* b : fButtons)
        ((ObjectButton*) b)->repaint();
}

void QuickLaunch::handleButton(const XButtonEvent& up) {
    if (up.button == Button3)
        return;   // Kontextmenü in handleClick
    parent()->handleButton(up);
}

void QuickLaunch::handleClick(const XButtonEvent& up, int count) {
    if (up.button == Button3 && count == 1)
        barMenu(up.x_root, up.y_root);
}

void QuickLaunch::openItem(int index) {
    if (index < 0 || index >= int(fItems.size())) return;
    if (!fItems[index].exec.empty())
        fApp->runCommand(fItems[index].exec.c_str());
}

void QuickLaunch::runHelper(const char* mode, const std::string& path) {
    std::string cmd = std::string("i2kshortcut ") + mode + " " + shellQuote(path);
    fApp->runCommand(cmd.c_str());
}

// Kontextmenü der Leiste (freie Fläche, Schieber)
void QuickLaunch::barMenu(int x_root, int y_root) {
    delete fMenu;
    fMenu = new YMenu();
    fMenu->setActionListener(this);
    fMenu->addItem(QT("Open _Folder", "_Ordner öffnen"), -2, null, fActFolder);
    fMenu->addSeparator();
    fMenu->addItem(QT("Cascade Windows", "Fenster überlappend"), -2, null, actionCascade);
    fMenu->addItem(QT("Tile Windows Horizontally", "Fenster untereinander"), -2, null, actionTileHorizontal);
    fMenu->addItem(QT("Tile Windows Vertically", "Fenster nebeneinander"), -2, null, actionTileVertical);
    fMenu->addItem(QT("Minimize All Windows", "Alle Fenster minimieren"), -2, null, actionMinimizeAll);
    fMenu->popup(this, nullptr, nullptr, x_root, y_root,
                 YPopupWindow::pfCanFlipVertical | YPopupWindow::pfCanFlipHorizontal);
}

// Kontextmenü eines Symbols
void QuickLaunch::itemMenu(int index, int x_root, int y_root) {
    if (index < 0 || index >= int(fItems.size())) return;
    fMenuItem = index;
    delete fMenu;
    fMenu = new YMenu();
    fMenu->setActionListener(this);
    fMenu->addItem(QT("_Open", "Ö_ffnen"), -2, null, fActOpen);
    fMenu->addSeparator();
    fMenu->addItem(QT("_Delete", "_Löschen"), -2, null, fActDelete);
    fMenu->addItem(QT("Rena_me", "_Umbenennen"), -2, null, fActRename);
    fMenu->addSeparator();
    fMenu->addItem(QT("P_roperties", "Ei_genschaften"), -2, null, fActProps);
    fMenu->popup(this, nullptr, nullptr, x_root, y_root,
                 YPopupWindow::pfCanFlipVertical | YPopupWindow::pfCanFlipHorizontal);
}

// "»": Menü mit den Symbolen, die nicht mehr in die Leiste passen
void QuickLaunch::fillChevronMenu(YMenu* menu) {
    if (!menu) return;
    menu->removeAll();
    fItemActions.clear();
    for (int i = fHidden; i < int(fItems.size()); i++) {
        YAction a;
        fItemActions.push_back(a);
        YMenuItem* mi = menu->addItem(mstring(fItems[i].name.c_str()), -1, null, a);
        if (mi && !fItems[i].icon.empty()) {
            ref<YIcon> icon = YIcon::getIcon(fItems[i].icon.c_str());
            if (icon != null) mi->setIcon(icon);
        }
    }
}

void QuickLaunch::actionPerformed(YAction action, unsigned modifiers) {
    if (action == fActFolder) {
        std::string cmd = "xfe " + shellQuote(folder().string());
        fApp->runCommand(cmd.c_str());
        return;
    }
    if (fMenuItem >= 0 && fMenuItem < int(fItems.size())) {
        const std::string p = fItems[fMenuItem].path;
        if (action == fActOpen) { openItem(fMenuItem); return; }
        if (action == fActDelete) { runHelper("--delete", p); return; }
        if (action == fActRename) { runHelper("--rename", p); return; }
        if (action == fActProps) { runHelper("--properties", p); return; }
    }
    for (int i = 0; i < int(fItemActions.size()); i++) {
        if (action == fItemActions[i]) {
            openItem(fHidden + i);
            return;
        }
    }
    // Fensterbefehle an die Taskleiste
    if (fTaskbarListener)
        fTaskbarListener->actionPerformed(action, modifiers);
}

// --- Ablegen per Drag & Drop --------------------------------------------------

void QuickLaunch::handleDNDDrop(Window source, Time time) {
    fDropSource = source;
    Atom sel = XInternAtom(xapp->display(), "XdndSelection", False);
    Atom uris = XInternAtom(xapp->display(), "text/uri-list", False);
    Atom prop = XInternAtom(xapp->display(), "ICE2K_QL_DROP", False);
    XConvertSelection(xapp->display(), sel, uris, prop, handle(), time);
}

void QuickLaunch::sendFinished(bool accepted) {
    if (!fDropSource) return;
    XClientMessageEvent msg = { ClientMessage, None, False, nullptr, };
    msg.window = fDropSource;
    msg.message_type = XA_XdndFinished;
    msg.format = 32;
    msg.data.l[0] = long(taskBar ? taskBar->handle() : handle());
    msg.data.l[1] = accepted ? 1 : 0;
    msg.data.l[2] = accepted ? long(XInternAtom(xapp->display(), "XdndActionCopy", False)) : 0;
    xapp->send(msg, fDropSource);
    fDropSource = None;
}

namespace {

std::string uriDecode(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            r += char(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            r += s[i];
        }
    }
    return r;
}

std::string uniquePath(const std::string& dir, const std::string& base) {
    std::string clean;
    for (char c : base) clean += (c == '/') ? '_' : c;
    std::string p = dir + "/" + clean + ".desktop";
    for (int n = 2; access(p.c_str(), F_OK) == 0; n++)
        p = dir + "/" + clean + " (" + std::to_string(n) + ").desktop";
    return p;
}

// Verknüpfung für eine abgelegte Datei anlegen (wie Windows: auf die
// Schnellstartleiste ziehen legt eine Verknüpfung an)
void addShortcut(const std::string& dir, const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return;
    std::string fn = path.substr(path.rfind('/') + 1);
    size_t dot = fn.rfind('.');
    std::string tmp;
    if (dot != std::string::npos && fn.substr(dot) == ".desktop") {
        // vorhandene Verknüpfung/Anwendung: kopieren
        FILE* in = fopen(path.c_str(), "r");
        if (!in) return;
        std::string out = uniquePath(dir, fn.substr(0, dot));
        FILE* o = fopen(out.c_str(), "w");
        if (o) {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, o);
            fclose(o);
        }
        fclose(in);
        return;
    }
    bool isDir = S_ISDIR(st.st_mode);
    bool isExec = !isDir && access(path.c_str(), X_OK) == 0;
    std::string name = (dot != std::string::npos && !isDir && dot > 0) ? fn.substr(0, dot) : fn;
    std::string out = uniquePath(dir, name);
    FILE* o = fopen(out.c_str(), "w");
    if (!o) return;
    std::string q = shellQuote(path);
    fprintf(o, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s\nIcon=%s\nPath=%s\n",
            name.c_str(),
            (isDir ? "xfe " + q : isExec ? q : "xdg-open " + q).c_str(),
            isDir ? "folder" : isExec ? "app" : "document",
            isDir ? path.c_str() : path.substr(0, path.rfind('/')).c_str());
    fclose(o);
}

} // namespace

void QuickLaunch::handleSelection(const XSelectionEvent& selection) {
    if (selection.property == None) {
        sendFinished(false);
        return;
    }
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(xapp->display(), handle(), selection.property, 0, 65536, True,
                           AnyPropertyType, &type, &format, &count, &after, &data) != Success || !data) {
        sendFinished(false);
        return;
    }
    std::string list((const char*) data, count);
    XFree(data);
    std::string dir = folder().string();
    size_t a = 0;
    int added = 0;
    while (a < list.size()) {
        size_t b = list.find('\n', a);
        if (b == std::string::npos) b = list.size();
        std::string l = trimStr(list.substr(a, b - a));
        a = b + 1;
        if (l.empty() || l[0] == '#') continue;
        std::string p;
        if (l.compare(0, 7, "file://") == 0) {
            p = l.substr(7);
            size_t slash = p.find('/');          // file://host/pfad
            if (slash != std::string::npos) p = p.substr(slash);
        } else if (l[0] == '/') {
            p = l;
        } else {
            continue;
        }
        addShortcut(dir, uriDecode(p));
        added++;
    }
    sendFinished(added > 0);
    if (added) {
        reload();
        if (taskBar) taskBar->relayout();
    }
}

// vim: set sw=4 ts=4 et:
