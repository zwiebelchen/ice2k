// WebView.cpp -- linke Leiste der Ordneransicht wie in Windows 2000
// (siehe WebView.h). Maße und Farben aus Bildschirmfotos des Originals.

#include "config.h"
#include "i18n.h"

#include <math.h>
#include <fx.h>

#include "xfedefs.h"
#include "xfeutils.h"
#include "WebView.h"

// Farben des Originals
static const FXColor WV_LINE  = FXRGB(102, 153, 204);   // Linie unter dem Titel
static const FXColor WV_LINK  = FXRGB(0, 0, 255);
static const FXColor WV_USED  = FXRGB(0, 0, 255);       // belegt: Blau wie Windows 2000
static const FXColor WV_FREE  = FXRGB(255, 0, 255);     // frei: Magenta
static const FXColor WV_USED_SIDE = FXRGB(0, 0, 128);
static const FXColor WV_FREE_SIDE = FXRGB(128, 0, 128);

// Lage im Original (Pixel ab der linken oberen Ecke der Leiste)
static const int WV_ICON_X  = 11, WV_ICON_Y = 10;
static const int WV_TEXT_X  = 11;                       // linker Textrand
static const int WV_TITLE_BASE = 66;                     // Grundlinie des Titels
static const int WV_LINE_Y  = 72;                        // blaue Linie, 2 Pixel hoch
static const int WV_BODY_Y  = 91;                        // Oberkante des Textes darunter


FXDEFMAP(WebView) WebViewMap[] =
{
    FXMAPFUNC(SEL_PAINT, 0, WebView::onPaint),
    FXMAPFUNC(SEL_MOTION, 0, WebView::onMotion),
    FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, WebView::onLeftBtnRelease),
    FXMAPFUNC(SEL_LEAVE, 0, WebView::onLeave),
};

FXIMPLEMENT(WebView, FXFrame, WebViewMap, ARRAYNUMBER(WebViewMap))


WebView::WebView(FXComposite* p, FXObject* tgt, FXSelector sel, FXuint opts, int w) :
    FXFrame(p, opts|FRAME_NONE, 0, 0, w, 0, 0, 0, 0, 0)
{
    setTarget(tgt);
    setSelector(sel);
    flags |= FLAG_ENABLED;
    backColor = FXRGB(255, 255, 255);

    FXString iconpath = getApp()->reg().readStringEntry("SETTINGS", "iconpath", DEFAULTICONPATH);
    deco = loadiconfile(getApp(), iconpath, "webviewbg.png", backColor);

    FXFontDesc fd;
    getApp()->getNormalFont()->getFontDesc(fd);
    FXFontDesc td = fd;
    // Titel wie im Original: Tahoma fett, 13 Pixel Versalhöhe. Die fetten
    // Bitmaps von Wines Tahoma sind kaum fetter als die normalen, darum
    // wird der Titel zusätzlich doppelt (1 Pixel versetzt) gezeichnet.
    strncpy(td.face, "Tahoma", sizeof(td.face) - 1);
    td.weight = FXFont::Bold;
    td.size = 125;
    titleFont = new FXFont(getApp(), td);
    FXFontDesc bd = fd;
    bd.weight = FXFont::Bold;
    boldFont = new FXFont(getApp(), bd);
    linkFont = new FXFont(getApp(), fd);
}


WebView::~WebView()
{
    delete titleFont;
    delete boldFont;
    delete linkFont;
}


void WebView::create()
{
    FXFrame::create();
    if (deco)
    {
        deco->create();
    }
    titleFont->create();
    boldFont->create();
    linkFont->create();
}


void WebView::setInfo(const Info& i)
{
    const bool same = info.path == i.path && info.title == i.title && info.icon == i.icon &&
                      info.description == i.description && info.selected == i.selected &&
                      info.selName == i.selName && info.selType == i.selType &&
                      info.selDate == i.selDate && info.selSize == i.selSize &&
                      info.selTotal == i.selTotal && info.isMount == i.isMount &&
                      info.capacity == i.capacity && info.used == i.used;
    if (same)
    {
        return;
    }
    info = i;
    update();
}


// Text mit Zeilenumbruch an Wortgrenzen; gibt die y-Position unter dem
// Text zurück. Zeilenumbrüche im Text bleiben erhalten.
int WebView::drawWrapped(FXDCWindow& dc, FXFont* f, const FXString& text, int x, int y, int w)
{
    dc.setFont(f);
    const int lh = f->getFontHeight() + 1;   // Zeilenabstand wie Windows (13 px)
    FXint nparas = text.contains('\n') + 1;
    for (FXint p = 0; p < nparas; p++)
    {
        FXString para = text.section('\n', p);
        FXString line;
        FXint nwords = para.contains(' ') + 1;
        for (FXint k = 0; k < nwords; k++)
        {
            FXString word = para.section(' ', k);
            FXString test = line.empty() ? word : line + " " + word;
            if (!line.empty() && f->getTextWidth(test) > w)
            {
                dc.drawText(x, y + f->getFontAscent(), line);
                y += lh;
                line = word;
            }
            else
            {
                line = test;
            }
        }
        // Einzelnes überlanges Wort hart umbrechen
        while (f->getTextWidth(line) > w && line.length() > 1)
        {
            FXint n = line.length();
            while (n > 1 && f->getTextWidth(line.left(n)) > w)
            {
                n--;
            }
            dc.drawText(x, y + f->getFontAscent(), line.left(n));
            y += lh;
            line = line.mid(n, line.length() - n);
        }
        dc.drawText(x, y + f->getFontAscent(), line);
        y += lh;
    }
    return y;
}


// Tortendiagramm wie im Original: flache Scheibe mit Rand, belegt grau,
// frei weiß, schwarze Umrisse.
void WebView::drawPie(FXDCWindow& dc, int x, int y, int w, int h, double usedFrac)
{
    const int depth = 10;
    if (usedFrac < 0)
    {
        usedFrac = 0;
    }
    if (usedFrac > 1)
    {
        usedFrac = 1;
    }
    // Winkel in 1/64 Grad; Start bei 0 Grad (rechts), gegen den Uhrzeigersinn
    const int full = 360 * 64;
    const int usedAng = (int)(usedFrac * full + 0.5);

    // Seitenfläche: die Torte in dunklen Farben mehrfach nach unten versetzt
    for (int d = depth; d > 0; d--)
    {
        dc.setForeground(WV_FREE_SIDE);
        dc.fillArc(x, y + d, w, h, 0, full);
        if (usedAng > 0)
        {
            dc.setForeground(WV_USED_SIDE);
            dc.fillArc(x, y + d, w, h, 0, usedAng);
        }
    }
    dc.setForeground(FXRGB(0, 0, 0));
    dc.drawArc(x, y + depth, w - 1, h - 1, 180 * 64, 180 * 64);
    dc.drawLine(x, y + h / 2, x, y + h / 2 + depth);
    dc.drawLine(x + w - 1, y + h / 2, x + w - 1, y + h / 2 + depth);

    // Oberseite: frei Magenta, belegt Blau
    dc.setForeground(WV_FREE);
    dc.fillArc(x, y, w, h, 0, full);
    if (usedAng > 0)
    {
        dc.setForeground(WV_USED);
        dc.fillArc(x, y, w, h, 0, usedAng);
    }
    dc.setForeground(FXRGB(0, 0, 0));
    dc.drawArc(x, y, w - 1, h - 1, 0, full);
    if (usedAng > 0 && usedAng < full)
    {
        const int cx = x + w / 2, cy = y + h / 2;
        dc.drawLine(cx, cy, x + w - 1, cy);
        double a = usedFrac * 2 * M_PI;
        dc.drawLine(cx, cy, cx + (int)(cos(a) * (w / 2 - 1)), cy - (int)(sin(a) * (h / 2 - 1)));
    }
}


// Breite eines Titeltextes: Zeichen für Zeichen, jedes doppelt gezeichnet
int WebView::titleWidth(const FXString& t)
{
    int w = 0;
    for (FXint i = 0; i < t.length(); i = t.inc(i))
    {
        w += titleFont->getTextWidth(t.text() + i, t.inc(i) - i);
    }
    return t.empty() ? 0 : w + 1;
}


// Titel fett (doppelt gezeichnet) ab Grundlinie base; bricht an Leerzeichen
// um, zu lange Wörter zeichenweise. Liefert die Zahl der Zeilen.
int WebView::drawTitle(FXDCWindow& dc, const FXString& text, int x, int base, int w)
{
    dc.setFont(titleFont);
    const int lh = titleFont->getFontHeight();
    int       lines = 0;
    FXString  rest = text;
    while (!rest.empty())
    {
        // längsten passenden Anfang suchen
        FXint cut = rest.length(), lastSpace = -1, fit = 0;
        for (FXint i = 0; i < rest.length(); i = rest.inc(i))
        {
            FXint next = rest.inc(i);
            if (rest[i] == ' ')
            {
                lastSpace = i;
            }
            if (titleWidth(rest.left(next)) > w && fit > 0)
            {
                cut = lastSpace > 0 ? lastSpace : fit;
                break;
            }
            fit = next;
        }
        FXString line = rest.left(cut);
        rest = rest.mid(cut, rest.length() - cut);
        if (!rest.empty() && rest[0] == ' ')
        {
            rest.erase(0, 1);
        }
        int cx = x, cy = base + lines * lh;
        for (FXint i = 0; i < line.length(); i = line.inc(i))
        {
            FXint n = line.inc(i) - i;
            dc.drawText(cx, cy, line.text() + i, n);
            dc.drawText(cx + 1, cy, line.text() + i, n);
            cx += titleFont->getTextWidth(line.text() + i, n);
        }
        lines++;
    }
    return lines > 0 ? lines : 1;
}


long WebView::onPaint(FXObject*, FXSelector, void* ptr)
{
    FXEvent*   ev = (FXEvent*)ptr;
    FXDCWindow dc(this, ev);

    dc.setForeground(backColor);
    dc.fillRectangle(0, 0, width, height);

    // Bunte Quadrate und großes Symbol
    if (deco)
    {
        dc.drawIcon(deco, 0, 0);
    }
    if (info.icon)
    {
        dc.drawIcon(info.icon, WV_ICON_X, WV_ICON_Y);
    }

    const int tw = width - WV_TEXT_X - 20;   // rechter Rand wie die Linie

    // Titel (fett, ggf. mehrzeilig nach oben) und blaue Linie
    dc.setForeground(FXRGB(0, 0, 0));
    int lines = drawTitle(dc, info.title, WV_TEXT_X, WV_TITLE_BASE, width - WV_TEXT_X - 10);
    int y = WV_LINE_Y + (lines - 1) * titleFont->getFontHeight();
    dc.setForeground(WV_LINE);
    dc.fillRectangle(0, y, width - 20, 2);
    y = WV_BODY_Y + (lines - 1) * titleFont->getFontHeight();

    dc.setForeground(FXRGB(0, 0, 0));
    if (info.selected == 1)
    {
        dc.setForeground(FXRGB(0, 0, 0));
        y = drawWrapped(dc, boldFont, info.selName, WV_TEXT_X, y, tw);
        y = drawWrapped(dc, getApp()->getNormalFont(), info.selType, WV_TEXT_X, y, tw);
        y += 10;
        if (!info.selDate.empty())
        {
            y = drawWrapped(dc, getApp()->getNormalFont(), FXString(_("Modified:")) + " " + info.selDate, WV_TEXT_X, y, tw);
        }
        if (!info.selSize.empty())
        {
            y = drawWrapped(dc, getApp()->getNormalFont(), FXString(_("Size:")) + " " + info.selSize, WV_TEXT_X, y, tw);
        }
    }
    else if (info.selected > 1)
    {
        FXString s;
        s.format(_("%d items selected."), info.selected);
        y = drawWrapped(dc, getApp()->getNormalFont(), s, WV_TEXT_X, y, tw);
        if (!info.selTotal.empty())
        {
            y += 10;
            y = drawWrapped(dc, getApp()->getNormalFont(), FXString(_("Total size:")) + " " + info.selTotal, WV_TEXT_X, y, tw);
        }
    }
    else
    {
        y = drawWrapped(dc, getApp()->getNormalFont(), _("Select an item to view its description."), WV_TEXT_X, y, tw);
        if (!info.description.empty())
        {
            y += 10;
            // Beschreibung im gelblichen Kasten wie beim Original-Arbeitsplatz
            FXFont* f = getApp()->getNormalFont();
            int     top = y;
            FXDCWindow* d = &dc;
            // erst messen
            int lines = 0;
            {
                FXString text = info.description, line;
                FXint nwords = text.contains(' ') + 1;
                for (FXint k = 0; k < nwords; k++)
                {
                    FXString word = text.section(' ', k);
                    FXString test = line.empty() ? word : line + " " + word;
                    if (!line.empty() && f->getTextWidth(test) > tw - 6)
                    {
                        lines++;
                        line = word;
                    }
                    else
                    {
                        line = test;
                    }
                }
                lines++;
            }
            int boxh = lines * (f->getFontHeight() + 1) + 2;
            d->setForeground(FXRGB(255, 255, 225));
            d->fillRectangle(WV_TEXT_X - 1, top, tw + 2, boxh);
            d->setForeground(FXRGB(212, 208, 200));
            d->drawRectangle(WV_TEXT_X - 1, top, tw + 1, boxh - 1);
            d->setForeground(FXRGB(0, 0, 0));
            y = drawWrapped(dc, f, info.description, WV_TEXT_X + 2, top + 1, tw - 6) + 1;
        }

    }

    // Laufwerk: Kapazität, Belegt, Frei, Tortendiagramm
    if (info.isMount && info.capacity > 0)
    {
        char buf[64];
        FXString cap, used, avail;
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)info.capacity);
        cap = hSize(buf);
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)info.used);
        used = hSize(buf);
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)info.avail);
        avail = hSize(buf);

        FXFont* f = getApp()->getNormalFont();
        y += 24;
        dc.setForeground(FXRGB(0, 0, 0));
        y = drawWrapped(dc, f, FXString(_("Capacity:")) + " " + cap, WV_TEXT_X, y, tw);
        y += 8;
        const int bx = WV_TEXT_X + 4, bs = 9;
        dc.setForeground(WV_USED);
        dc.fillRectangle(bx, y + 1, bs, bs);
        dc.setForeground(FXRGB(0, 0, 0));
        dc.drawRectangle(bx, y + 1, bs, bs);
        drawWrapped(dc, f, FXString(_("Used:")) + " " + used, bx + bs + 7, y, tw - bs - 11);
        y += f->getFontHeight() + 8;
        dc.setForeground(WV_FREE);
        dc.fillRectangle(bx, y + 1, bs, bs);
        dc.setForeground(FXRGB(0, 0, 0));
        dc.drawRectangle(bx, y + 1, bs, bs);
        drawWrapped(dc, f, FXString(_("Free:")) + " " + avail, bx + bs + 7, y, tw - bs - 11);
        y += f->getFontHeight() + 36;
        double frac = info.capacity ? (double)info.used / (double)info.capacity : 0;
        drawPie(dc, WV_TEXT_X, y, 120, 40, frac);
        y += 40 + 10 + 20;
    }

    // Siehe auch
    y += 15;
    links.clear();
    Link l;
    if (!info.isHome)
    {
        l.label = _("My Documents");
        l.path = FXSystem::getHomeDirectory();
        links.push_back(l);
    }
    FXString net = getApp()->reg().readStringEntry("SETTINGS", "networkplaces", "");
    if (!net.empty())
    {
        l.label = _("Network Places");
        l.path = net;
        links.push_back(l);
    }
    if (!info.isRoot)
    {
        l.label = _("My Computer");
        l.path = ROOTDIR;
        links.push_back(l);
    }
    if ((int)links.size() > 0)
    {
        FXFont* f = getApp()->getNormalFont();
        dc.setForeground(FXRGB(0, 0, 0));
        y = drawWrapped(dc, f, _("See also:"), WV_TEXT_X, y, tw) + 3;
        dc.setFont(linkFont);
        for (int i = 0; i < (int)links.size(); i++)
        {
            int lw = linkFont->getTextWidth(links[i].label);
            links[i].r = FXRectangle(WV_TEXT_X, y, lw, linkFont->getFontHeight());
            dc.setForeground(i == hoverLink ? FXRGB(255, 0, 0) : WV_LINK);
            dc.drawText(WV_TEXT_X, y + linkFont->getFontAscent(), links[i].label);
            // unterstrichen wie ein Verweis
            dc.drawLine(WV_TEXT_X, y + linkFont->getFontAscent() + 1, WV_TEXT_X + lw - 1, y + linkFont->getFontAscent() + 1);
            y += linkFont->getFontHeight() + 4;
        }
    }
    return 1;
}


long WebView::onMotion(FXObject*, FXSelector, void* ptr)
{
    FXEvent* ev = (FXEvent*)ptr;
    int      hit = -1;
    for (int i = 0; i < (int)links.size(); i++)
    {
        if (links[i].r.contains(ev->win_x, ev->win_y))
        {
            hit = i;
        }
    }
    if (hit != hoverLink)
    {
        hoverLink = hit;
        update();
    }
    return 1;
}


long WebView::onLeave(FXObject* s, FXSelector sel, void* ptr)
{
    FXFrame::onLeave(s, sel, ptr);
    if (hoverLink != -1)
    {
        hoverLink = -1;
        update();
    }
    return 1;
}


long WebView::onLeftBtnRelease(FXObject*, FXSelector, void* ptr)
{
    FXEvent* ev = (FXEvent*)ptr;
    for (int i = 0; i < (int)links.size(); i++)
    {
        if (links[i].r.contains(ev->win_x, ev->win_y))
        {
            clickedPath = links[i].path;
            if (target)
            {
                target->handle(this, FXSEL(SEL_COMMAND, message), (void*)&clickedPath);
            }
            return 1;
        }
    }
    return 1;
}
