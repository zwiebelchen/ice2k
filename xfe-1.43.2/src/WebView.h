#ifndef WEBVIEW_H
#define WEBVIEW_H

// WebView -- die linke Leiste der Ordneransicht von Windows 2000
// ("Webansicht", folder.htt): bunte Quadrate mit großem Symbol, Titel mit
// blauer Linie, Beschreibung bzw. Angaben zum markierten Objekt, bei
// Laufwerken Kapazität mit Tortendiagramm, unten "Siehe auch:".

#include <fx.h>
#include <vector>

class WebView : public FXFrame
{
    FXDECLARE(WebView)

public:
    // Was die Leiste zeigt; FilePanel füllt das bei jeder Aktualisierung.
    struct Info
    {
        FXString path;          // aktuelles Verzeichnis
        FXString title;         // "Arbeitsplatz", "Eigene Dateien", Ordnername
        FXIcon*  icon = NULL;   // großes Symbol (32x32)
        FXString description;   // Text ohne Markierung
        int      selected = 0;  // Anzahl markierter Objekte
        FXString selName;       // bei genau einem markierten Objekt
        FXString selType;
        FXString selDate;
        FXString selSize;       // leer bei Ordnern
        FXString selTotal;      // Gesamtgröße bei mehreren
        bool     isMount = false;
        FXulong  capacity = 0, used = 0, avail = 0;
        bool     isRoot = false, isHome = false;
    };

    enum
    {
        ID_LINK = FXFrame::ID_LAST,
        ID_LAST
    };

protected:
    Info       info;
    FXIcon*    deco = NULL;      // bunte Quadrate (wvleft)
    FXFont*    titleFont = NULL;
    FXFont*    boldFont = NULL;
    FXFont*    linkFont = NULL;
    struct Link { FXString label, path; FXRectangle r; };
    std::vector<Link> links;
    int        hoverLink = -1;

    WebView() {}
    int titleWidth(const FXString& t);
    int drawTitle(FXDCWindow& dc, const FXString& text, int x, int base, int w);
    int drawWrapped(FXDCWindow& dc, FXFont* f, const FXString& text, int x, int y, int w);
    void drawPie(FXDCWindow& dc, int x, int y, int w, int h, double usedFrac);

public:
    WebView(FXComposite* p, FXObject* tgt, FXSelector sel, FXuint opts = LAYOUT_FIX_WIDTH|LAYOUT_FILL_Y, int w = 175);
    virtual ~WebView();
    virtual void create();

    // Neue Angaben; zeichnet nur bei Änderung neu.
    void setInfo(const Info& i);
    const Info& getInfo() const { return info; }

    // Pfad des zuletzt angeklickten Verweises (für ID_LINK beim Ziel)
    FXString clickedPath;

    long onPaint(FXObject*, FXSelector, void*);
    long onMotion(FXObject*, FXSelector, void*);
    long onLeftBtnRelease(FXObject*, FXSelector, void*);
    long onLeave(FXObject*, FXSelector, void*);
};

#endif
