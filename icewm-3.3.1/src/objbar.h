#ifndef OBJBAR_H
#define OBJBAR_H

class ObjectButton;

class ObjectBar: public YWindow, public ObjectContainer {
    typedef YObjectArray<ObjectButton> ArrayType;
    typedef ArrayType::IterType IterType;

public:
    ObjectBar(YWindow *parent);
    virtual ~ObjectBar();

    virtual void configure(const YRect2 &r);
    virtual void handleExpose(const XExposeEvent& expose);
    virtual void repaint() {}
    virtual void handleButton(const XButtonEvent& up);

    virtual void addObject(DObject *object);
    virtual void addSeparator();
    virtual void addContainer(mstring name, ref<YIcon> icon, ObjectMenu *container);

    virtual void paint(Graphics &g, const YRect &r);

    void addButton(mstring name, ref<YIcon> icon, ObjectButton *button);
    void refresh();
    bool nonempty() const { return objects.nonempty(); }

private:
    ArrayType objects;
};

// ice2k: Schnellstartleiste wie unter Windows 2000. Inhalt ist der Ordner
// ~/.icewm/quicklaunch (.desktop-Verknüpfungen und andere Dateien), links
// und rechts je ein Schieber zum Ändern der Breite, "»" für Symbole, die
// nicht mehr hineinpassen, Kontextmenüs und Ablegen per Drag & Drop.

#include "yaction.h"
#include "ybutton.h"
#include "ytimer.h"
#include "upath.h"
#include "shellmenu.h"
#include <vector>
#include <string>

class IApp;
class YMenu;
class QuickLaunch;

class QLGrip: public YWindow {
public:
    QLGrip(QuickLaunch *ql, bool left);
    virtual void paint(Graphics &g, const YRect &r);
    virtual void handleExpose(const XExposeEvent& e);
    virtual void repaint();
    virtual bool handleBeginDrag(const XButtonEvent &down, const XMotionEvent &motion);
    virtual void handleDrag(const XButtonEvent &down, const XMotionEvent &motion);
    virtual void handleEndDrag(const XButtonEvent &down, const XButtonEvent &up);
    virtual void handleClick(const XButtonEvent &up, int count);
private:
    QuickLaunch *fQL;
    bool fLeft;
    int fStartWidth;
};

class QLChevron: public YButton {
public:
    QLChevron(QuickLaunch *ql);
    virtual void paint(Graphics &g, const YRect &r);
    virtual void handleExpose(const XExposeEvent& e);
    virtual void repaint();
    virtual void updatePopup();
private:
    QuickLaunch *fQL;
    YMenu *fChevronMenu;
};

class QuickLaunch: public YWindow, public YActionListener, public YTimerListener {
public:
    QuickLaunch(IApp *app, YWindow *parent, YActionListener *taskbarListener);
    virtual ~QuickLaunch();

    static upath folder();
    static bool available();

    virtual void paint(Graphics &g, const YRect &r);
    virtual void handleExpose(const XExposeEvent& e);
    virtual void configure(const YRect2 &r);
    virtual void repaint();
    virtual void handleButton(const XButtonEvent &button);
    virtual void handleClick(const XButtonEvent &up, int count);
    virtual void actionPerformed(YAction action, unsigned modifiers);
    virtual bool handleTimer(YTimer *timer);
    virtual bool acceptsDrop() { return true; }
    virtual void handleDNDDrop(Window source, Time time);
    virtual void handleSelection(const XSelectionEvent &selection);

    // von den Schiebern, dem "»" und den Symbolen
    int contentWidth() const { return fContent; }
    void setContentWidth(int w, bool save);
    void barMenu(int x_root, int y_root);
    void itemMenu(int index, int x_root, int y_root);
    void fillChevronMenu(YMenu *menu);
    void openItem(int index);

    YMenu* createItemMenu(int index);
    int firstHidden() const { return fHidden; }

    typedef shellmenu::Entry Item;

private:
    void reload();
    void layoutItems();
    long signature();
    int naturalWidth() const;
    void sendFinished(bool accepted);

    IApp *fApp;
    YActionListener *fTaskbarListener;
    std::vector<Item> fItems;
    std::vector<YWindow*> fButtons;
    QLGrip *fGripLeft, *fGripRight;
    QLChevron *fChevron;
    YMenu *fMenu;
    ShellItemMenu *fItemMenu;    // = fMenu, wenn das Menü eines Symbols offen ist
    lazy<YTimer> fTimer;
    long fSignature;
    int fContent;        // Breite zwischen den Schiebern
    int fHidden;         // erstes nicht sichtbares Symbol
    int fMenuItem;       // Symbol des offenen Kontextmenüs
    Window fDropSource;
    YAction fActFolder;
    std::vector<YAction> fItemActions;
};

#endif

// vim: set sw=4 ts=4 et:
