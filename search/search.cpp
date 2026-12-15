// i2ksearch -- "Suchen" aus dem Startmenü von Windows 2000 für ice2k
//
// Fenster "Suchergebnisse" wie im Explorer von Windows 2000: links die
// Leiste "Suchen" (Nach Dateien und Ordnern / Computern / Druckern /
// Personen suchen), rechts die Ergebnisliste mit den Spalten Dateiname,
// Im Ordner, Relevanz, Größe, Typ und Geändert.
//
// Aufruf:
//   i2ksearch [ORDNER]       Nach Dateien oder Ordnern suchen (in ORDNER)
//   i2ksearch --computers    Nach Computern suchen
//   i2ksearch --printers     Nach Druckern suchen
//   i2ksearch --people       Nach Personen suchen
//   i2ksearch --internet     Im Internet suchen (startet den Browser)
//
// Die Dateisuche läuft ohne Hilfsprozesse in Häppchen (FXApp-Chores), damit
// das Fenster bedienbar bleibt und "Suche abbrechen" sofort greift.

#include <fx.h>
#include <FXPNGIcon.h>
#include <fxkeys.h>

#include <ice2k/branding.h>

#include <X11/Xlib.h>
#include <X11/cursorfont.h>

#include <dirent.h>
#include <fnmatch.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

// Sprache nach LC_ALL / LC_MESSAGES / LANG (de* = Deutsch, sonst Englisch)
static int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
static const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

#include <ice2k/comctl32.h>

#include "res/foxres.h"

// ---------------------------------------------------------------------------
// Hilfsfunktionen

static std::string homeDir() {
	const char* h = getenv("HOME");
	if (h && *h) return h;
	struct passwd* pw = getpwuid(getuid());
	return pw ? pw->pw_dir : "/";
}

static std::string shellQuote(const std::string& s) {
	std::string r = "'";
	for (char c : s) {
		if (c == '\'') r += "'\\''";
		else r += c;
	}
	return r + "'";
}

static void runDetached(const std::string& cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		pid_t p2 = fork();
		if (p2 == 0) {
			execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

static std::string toLower(std::string s) {
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static bool icontains(const std::string& hay, const std::string& needle) {
	if (needle.empty()) return true;
	return toLower(hay).find(toLower(needle)) != std::string::npos;
}

static std::string parentDir(const std::string& p) {
	size_t i = p.rfind('/');
	if (i == std::string::npos) return ".";
	if (i == 0) return "/";
	return p.substr(0, i);
}

static std::string extOf(const std::string& name) {
	size_t i = name.rfind('.');
	if (i == std::string::npos || i == 0 || i + 1 >= name.size()) return "";
	return toLower(name.substr(i + 1));
}

// 1653 KB -- wie im Explorer immer auf ganze KB aufgerundet, mit
// Tausenderpunkt (deutsch) bzw. -komma (englisch)
static std::string fmtKB(long long bytes) {
	long long kb = (bytes + 1023) / 1024;
	std::string n = std::to_string(kb), r;
	int cnt = 0;
	for (int i = (int)n.size() - 1; i >= 0; i--) {
		r.insert(r.begin(), n[i]);
		if (++cnt % 3 == 0 && i > 0) r.insert(r.begin(), german ? '.' : ',');
	}
	return r + " KB";
}

static std::string fmtTime(time_t t) {
	char buf[64];
	struct tm tmv;
	localtime_r(&t, &tmv);
	strftime(buf, sizeof buf, german ? "%d.%m.%Y %H:%M" : "%m/%d/%Y %I:%M %p", &tmv);
	return buf;
}

// Dateityp wie im Explorer von Windows 2000
static std::string typeName(const std::string& name, bool isDir, bool isExec, bool isLink) {
	if (isDir) return TR("File Folder", "Dateiordner");
	std::string e = extOf(name);
	static const struct { const char* ext; const char* en; const char* de; } tab[] = {
		{"txt", "Text Document", "Textdokument"},
		{"log", "Text Document", "Textdokument"},
		{"ini", "Configuration Settings", "Konfigurationseinstellungen"},
		{"conf", "Configuration Settings", "Konfigurationseinstellungen"},
		{"cfg", "Configuration Settings", "Konfigurationseinstellungen"},
		{"htm", "HTML Document", "HTML-Dokument"},
		{"html", "HTML Document", "HTML-Dokument"},
		{"bmp", "Bitmap Image", "Bitmap"},
		{"jpg", "JPEG Image", "JPEG-Bild"},
		{"jpeg", "JPEG Image", "JPEG-Bild"},
		{"gif", "GIF Image", "GIF-Bild"},
		{"png", "PNG Image", "PNG-Bild"},
		{"ico", "Icon", "Symbol"},
		{"pdf", "Adobe Acrobat Document", "Adobe Acrobat-Dokument"},
		{"doc", "Microsoft Word Document", "Microsoft Word-Dokument"},
		{"docx", "Microsoft Word Document", "Microsoft Word-Dokument"},
		{"rtf", "Rich Text Format", "Rich Text-Format"},
		{"xls", "Microsoft Excel Worksheet", "Microsoft Excel-Arbeitsblatt"},
		{"xlsx", "Microsoft Excel Worksheet", "Microsoft Excel-Arbeitsblatt"},
		{"wav", "Wave Sound", "Wave-Sound"},
		{"mp3", "MP3 Audio File", "MP3-Audiodatei"},
		{"mid", "MIDI Sequence", "MIDI-Sequenz"},
		{"avi", "Video Clip", "Videoclip"},
		{"zip", "ZIP Archive", "ZIP-Archiv"},
		{"exe", "Application", "Anwendung"},
		{"com", "MS-DOS Application", "MS-DOS-Anwendung"},
		{"bat", "MS-DOS Batch File", "MS-DOS-Stapelverarbeitungsdatei"},
		{"dll", "Application Extension", "Anwendungserweiterung"},
		{"so", "Application Extension", "Anwendungserweiterung"},
		{"sys", "System file", "Systemdatei"},
		{"ttf", "TrueType Font file", "TrueType-Schriftartdatei"},
		{"sh", "Shell Script", "Shellskript"},
		{"desktop", "Shortcut", "Verknüpfung"},
		{"lnk", "Shortcut", "Verknüpfung"},
	};
	for (auto& t : tab)
		if (e == t.ext) return german ? t.de : t.en;
	if (isLink) return TR("Shortcut", "Verknüpfung");
	if (isExec && e.empty()) return TR("Application", "Anwendung");
	if (e.empty()) return TR("File", "Datei");
	std::string up = e;
	for (auto& c : up) c = (char)toupper((unsigned char)c);
	return german ? up + "-Datei" : up + " File";
}

// ---------------------------------------------------------------------------
// Symbole

static FXApp* app;
static FXIcon* loadRes(const unsigned char* data, bool blend = false) {
	FXIcon* i = new FXPNGIcon(app, data);
	if (blend) i->blend(app->getBaseColor());
	return i;
}

static FXIcon *icoSearch16, *icoSearch32, *icoFolder16, *icoDoc16, *icoExec16,
	*icoFolder32, *icoDoc32, *icoExec32, *icoBack, *icoForward, *icoUp, *icoMove,
	*icoCopy, *icoDelete, *icoViews, *icoFind, *icoHardDisk, *icoComputer,
	*icoPrinter, *icoPeople, *icoWeb, *icoMyDocs, *icoDesktop, *icoCdrom,
	*icoHistory, *icoUndo, *icoUser, *icoClose;

static const char* XFE_ICONS = "/usr/local/share/xfe/icons/windows-theme/";

static FXIcon* loadPngFile(const std::string& path) {
	if (access(path.c_str(), R_OK) != 0) return NULL;
	FXFileStream st;
	if (!st.open(path.c_str(), FXStreamLoad)) return NULL;
	FXPNGIcon* ic = new FXPNGIcon(app);
	if (!ic->loadPixels(st)) { delete ic; return NULL; }
	st.close();
	ic->create();
	return ic;
}

// Symbole je Endung aus dem Xfe-Theme (wie im Explorer), sonst Standard
struct IconPair { FXIcon* mini; FXIcon* big; };
static IconPair iconFor(const std::string& name, bool isDir, bool isExec) {
	if (isDir) return {icoFolder16, icoFolder32};
	static std::map<std::string, IconPair> cache;
	std::string e = extOf(name);
	IconPair def = (isExec && e.empty()) ? IconPair{icoExec16, icoExec32} : IconPair{icoDoc16, icoDoc32};
	if (e.empty()) return def;
	auto it = cache.find(e);
	if (it != cache.end()) return it->second.mini ? it->second : def;
	IconPair p;
	p.mini = loadPngFile(XFE_ICONS + e + "_16x16.png");
	p.big = loadPngFile(XFE_ICONS + e + "_32x32.png");
	if (p.mini && !p.big) p.big = def.big;
	cache[e] = p;
	return p.mini ? p : def;
}

// ---------------------------------------------------------------------------
// Link -- blauer, unterstrichener Text wie in der Leiste "Suchen"

class Link : public FXLabel {
	FXDECLARE(Link)
protected:
	Link() {}
public:
	Link(FXComposite* p, const FXString& text, FXObject* tgt, FXSelector sel, FXuint opts = 0)
		: FXLabel(p, text, NULL, opts | JUSTIFY_LEFT | LAYOUT_LEFT, 0, 0, 0, 0, 0, 0, 1, 1) {
		setTarget(tgt);
		setSelector(sel);
		setTextColor(FXRGB(0, 0, 255));
		flags |= FLAG_ENABLED;
	}
	virtual void create() {
		FXLabel::create();
		Display* d = (Display*)getApp()->getDisplay();
		XDefineCursor(d, (Window)id(), XCreateFontCursor(d, XC_hand2));
	}
	long onPaint(FXObject* o, FXSelector s, void* p) {
		FXLabel::onPaint(o, s, p);
		FXDCWindow dc(this);
		FXint tw = font->getTextWidth(label);
		FXint ty = padtop + border + (height - padtop - padbottom - (border << 1) - font->getFontHeight()) / 2;
		dc.setForeground(isEnabled() ? textColor : FXRGB(128, 128, 128));
		dc.fillRectangle(padleft + border, ty + font->getFontAscent() + 1, tw, 1);
		return 1;
	}
	long onLeftBtnRelease(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		if (isEnabled() && target && ev->win_x >= 0 && ev->win_y >= 0 && ev->win_x < width && ev->win_y < height)
			target->tryHandle(this, FXSEL(SEL_COMMAND, message), NULL);
		return 1;
	}
	long onLeftBtnPress(FXObject*, FXSelector, void*) { return 1; }
};
FXDEFMAP(Link) LinkMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, Link::onPaint),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, Link::onLeftBtnPress),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, Link::onLeftBtnRelease),
};
FXIMPLEMENT(Link, FXLabel, LinkMap, ARRAYNUMBER(LinkMap))

// Inhalt der Leiste "Suchen": nimmt immer die sichtbare Breite an (die
// Leiste scrollt nur senkrecht, wie unter Windows 2000)
class PaneBody : public FXVerticalFrame {
	FXDECLARE(PaneBody)
protected:
	PaneBody() {}
public:
	PaneBody(FXComposite* p, FXuint opts, FXint pl, FXint pr, FXint pt, FXint pb, FXint hs, FXint vs)
		: FXVerticalFrame(p, opts, 0, 0, 0, 0, pl, pr, pt, pb, hs, vs) {}
	virtual FXint getDefaultWidth() { return 120; }
};
FXIMPLEMENT(PaneBody, FXVerticalFrame, NULL, 0)

// ---------------------------------------------------------------------------
// Banner oben in der Ergebnisansicht wie die Webansicht von Windows 2000
// (gleiche Maße und Farben wie xfe-1.43.2/src/WebView.cpp): bunte Quadrate
// (webviewbg.png aus dem Xfe-Theme), großes Symbol, fetter Titel
// "Suchergebnisse" mit blauer Linie darunter und rechts daneben die
// Beschreibung des markierten Objekts

static FXIcon* icoWebViewBg;

static const FXColor WV_LINE = FXRGB(102, 153, 204);   // Linie unter dem Titel
static const int WV_ICON_X = 11, WV_ICON_Y = 10;
static const int WV_TEXT_X = 11;
static const int WV_TITLE_BASE = 66;                    // Grundlinie des Titels
static const int WV_LINE_Y = 72;                        // blaue Linie, 2 Pixel hoch
static const int WV_DESC_X = 160;                       // Beschreibung rechts daneben
static const int WV_DESC_Y = 12;

class Banner : public FXFrame {
	FXDECLARE(Banner)
protected:
	Banner() {}
	FXFont* titleFont = NULL;
	FXString title;
	std::vector<FXString> desc;
public:
	Banner(FXComposite* p) : FXFrame(p, FRAME_NONE | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0, 0, 0, 104) {
		backColor = FXRGB(255, 255, 255);
		// Titel wie im Original: Tahoma fett 12,5 pt. Die fetten Bitmaps
		// von Wines Tahoma sind kaum fetter als die normalen, darum wird
		// der Titel zusätzlich doppelt (1 Pixel versetzt) gezeichnet.
		FXFontDesc td;
		getApp()->getNormalFont()->getFontDesc(td);
		strncpy(td.face, "Tahoma", sizeof(td.face) - 1);
		td.weight = FXFont::Bold;
		td.size = 125;
		titleFont = new FXFont(getApp(), td);
	}
	virtual ~Banner() { delete titleFont; }
	virtual void create() {
		FXFrame::create();
		titleFont->create();
	}
	void setTitle(const FXString& t) { title = t; update(); }
	void setDescription(const std::vector<FXString>& d) {
		desc = d;
		FXFont* nf = getApp()->getNormalFont();
		FXint need = WV_DESC_Y + (FXint)desc.size() * (nf->getFontHeight() + 1) + 8;
		FXint h = FXMAX(104, need);
		if (h != height) { setHeight(h); recalc(); }
		update();
	}
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		FXDCWindow dc(this, ev);
		dc.setForeground(backColor);
		dc.fillRectangle(0, 0, width, height);
		if (icoWebViewBg) dc.drawIcon(icoWebViewBg, 0, 0);
		dc.drawIcon(icoSearch32, WV_ICON_X, WV_ICON_Y);

		// Titel doppelt gezeichnet (fett), Zeichen für Zeichen
		dc.setForeground(FXRGB(0, 0, 0));
		dc.setFont(titleFont);
		FXint cx = WV_TEXT_X;
		for (FXint i = 0; i < title.length(); i = title.inc(i)) {
			FXint n = title.inc(i) - i;
			dc.drawText(cx, WV_TITLE_BASE, title.text() + i, n);
			dc.drawText(cx + 1, WV_TITLE_BASE, title.text() + i, n);
			cx += titleFont->getTextWidth(title.text() + i, n);
		}
		// blaue Linie unter dem Titel
		dc.setForeground(WV_LINE);
		dc.fillRectangle(0, WV_LINE_Y, FXMAX(cx + 12, 140), 2);

		dc.setForeground(FXRGB(0, 0, 0));
		FXFont* nf = getApp()->getNormalFont();
		dc.setFont(nf);
		FXint y = WV_DESC_Y + nf->getFontAscent();
		FXint dx = FXMAX(WV_DESC_X, cx + 24);
		for (auto& l : desc) {
			dc.drawText(dx, y, l.text(), l.length());
			y += nf->getFontHeight() + 1;
		}
		return 1;
	}
};
FXDEFMAP(Banner) BannerMap[] = { FXMAPFUNC(SEL_PAINT, 0, Banner::onPaint) };
FXIMPLEMENT(Banner, FXFrame, BannerMap, ARRAYNUMBER(BannerMap))

// ---------------------------------------------------------------------------
// Ergebnisse und Ergebnisliste

struct Result {
	std::vector<std::string> cols;   // Spaltentexte
	std::string path;                // Datei/Ordner (Dateisuche)
	std::string open;                // Befehl zum Öffnen (andere Suchen)
	bool isDir = false;
	long long size = -1;
	time_t mtime = 0;
	std::vector<FXString> desc;      // Beschreibung im Banner
};

static int sortCol = -1;
static bool sortAsc = true;
static bool sortNumeric3 = false;    // Spalte 3 = Größe (Dateisuche)

static FXint compareItems(const FXIconItem* a, const FXIconItem* b);

class ResultItem : public FXIconItem {
	FXDECLARE(ResultItem)
	friend class ResultList;
protected:
	ResultItem() {}
public:
	ResultItem(const FXString& text, FXIcon* big, FXIcon* mini, void* ptr) : FXIconItem(text, big, mini, ptr) {}
	virtual void drawDetails(const FXIconList* list, FXDC& dc, FXint x, FXint y, FXint w, FXint h) const;
};
FXIMPLEMENT(ResultItem, FXIconItem, NULL, 0)

class ResultList : public FXIconList {
	FXDECLARE(ResultList)
protected:
	ResultList() {}
public:
	FXString emptyText;
	std::set<int> rightCols;
	ResultList(FXComposite* p, FXObject* tgt, FXSelector sel, FXuint opts)
		: FXIconList(p, tgt, sel, opts) {}
	long onPaint(FXObject* o, FXSelector s, void* p) {
		FXIconList::onPaint(o, s, p);
		if (getNumItems() == 0 && !emptyText.empty()) {
			FXDCWindow dc(this);
			dc.setFont(getFont());
			dc.setForeground(getTextColor());
			FXint y = (getListStyle() & (ICONLIST_MINI_ICONS | ICONLIST_BIG_ICONS)) ? 4 : header->getDefaultHeight() + 4;
			dc.drawText(4, y + getFont()->getFontAscent(), emptyText.text(), emptyText.length());
		}
		return 1;
	}
	long onHeaderClick(FXObject*, FXSelector, void* ptr) {
		int c = (int)(FXival)ptr;
		if (c == sortCol) sortAsc = !sortAsc;
		else { sortCol = c; sortAsc = true; }
		setSortFunc(compareItems);
		sortItems();
		return 1;
	}
};
FXDEFMAP(ResultList) ResultListMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, ResultList::onPaint),
	FXMAPFUNC(SEL_COMMAND, FXIconList::ID_HEADER_CHANGE, ResultList::onHeaderClick),
};
FXIMPLEMENT(ResultList, FXIconList, ResultListMap, ARRAYNUMBER(ResultListMap))

static FXint compareItems(const FXIconItem* a, const FXIconItem* b) {
	const Result* ra = (const Result*)a->getData();
	const Result* rb = (const Result*)b->getData();
	if (!ra || !rb || sortCol < 0) return 0;
	int r;
	if (sortCol == 3 && sortNumeric3) {
		r = (ra->size < rb->size) ? -1 : (ra->size > rb->size ? 1 : 0);
	} else if (sortCol == 5 && sortNumeric3) {
		r = (ra->mtime < rb->mtime) ? -1 : (ra->mtime > rb->mtime ? 1 : 0);
	} else {
		const std::string& sa = sortCol < (int)ra->cols.size() ? ra->cols[sortCol] : std::string();
		const std::string& sb = sortCol < (int)rb->cols.size() ? rb->cols[sortCol] : std::string();
		r = strcasecmp(sa.c_str(), sb.c_str());
	}
	return sortAsc ? r : -r;
}

// Details-Zeile wie unter Windows 2000: nur der Name ist markiert,
// Spalten mit rechtsbündigem Inhalt (Größe) rechtsbündig
void ResultItem::drawDetails(const FXIconList* l, FXDC& dc, FXint x, FXint y, FXint w, FXint h) const {
	const ResultList* list = (const ResultList*)l;
	FXHeader* header = list->getHeader();
	FXFont* font = list->getFont();
	if (header->getNumItems() == 0) return;
	FXint xx = x + 2, iw = 0;
	if (miniIcon) {
		iw = miniIcon->getWidth();
		dc.setClipRectangle(x, y, header->getItemSize(0), h);
		dc.drawIcon(miniIcon, xx, y + (h - miniIcon->getHeight()) / 2);
		dc.clearClipRectangle();
		xx += iw + 2;
	}
	FXint th = font->getFontHeight();
	FXint yt = y + (h - th) / 2 + font->getFontAscent();
	FXint used = xx - x;
	FXint beg = 0, end;
	for (FXint hi = 0; hi < header->getNumItems() && beg <= label.length(); hi++, beg = end + 1) {
		FXint space = header->getItemSize(hi) - used;
		for (end = beg; end < label.length() && label[end] != '\t'; end++) {}
		FXint drw = end - beg;
		if (drw > 0 && space > 4) {
			FXString s = label.mid(beg, drw);
			FXint tw = font->getTextWidth(s);
			if (tw > space - 6) {
				FXint dw = font->getTextWidth("...", 3);
				while (s.length() > 1 && font->getTextWidth(s) + dw > space - 6) s.trunc(s.dec(s.length()));
				s += "...";
				tw = font->getTextWidth(s);
			}
			FXint tx = list->rightCols.count(hi) ? xx + space - tw - 6 : xx + 2;
			if (hi == 0 && isSelected()) {
				dc.setForeground(list->getSelBackColor());
				dc.fillRectangle(tx - 1, y + 1, tw + 3, h - 2);
				dc.setForeground(list->getSelTextColor());
			} else {
				dc.setForeground(list->getTextColor());
			}
			dc.setClipRectangle(xx, y, space, h);
			dc.drawText(tx, yt, s.text(), s.length());
			dc.clearClipRectangle();
			if (hi == 0 && hasFocus()) dc.drawFocusRectangle(tx - 1, y + 1, tw + 3, h - 2);
		}
		xx += space;
		used = 0;
	}
}

// ---------------------------------------------------------------------------
// Hauptfenster

enum Mode { MODE_FILES, MODE_COMPUTERS, MODE_PRINTERS, MODE_PEOPLE };

struct WhereEntry { std::string path; bool localDisks; };

class SearchWin : public FXMainWindow {
	FXDECLARE(SearchWin)
protected:
	SearchWin() {}
public:
	enum {
		ID_START = FXMainWindow::ID_LAST, ID_STOP, ID_NEW, ID_WORK, ID_PROC,
		ID_LIST, ID_OPEN, ID_OPENFOLDER, ID_SELECTALL, ID_INVERT,
		ID_TOGGLEPANE, ID_TOGGLESTATUS, ID_VIEW_BIG, ID_VIEW_SMALL, ID_VIEW_LIST,
		ID_VIEW_DETAILS, ID_FOLDERS, ID_WHERE, ID_OPTIONS, ID_OPTION_TOGGLE,
		ID_MODE_FILES, ID_MODE_COMPUTERS, ID_MODE_PRINTERS, ID_MODE_PEOPLE,
		ID_INTERNET, ID_GOTO, ID_ABOUT, ID_ENTER, ID_LAST
	};

	SearchWin(FXApp* a, Mode m, const std::string& startDir);
	virtual ~SearchWin();
	virtual void create();

	long onCmdStart(FXObject*, FXSelector, void*);
	long onUpdStart(FXObject*, FXSelector, void*);
	long onCmdStop(FXObject*, FXSelector, void*);
	long onUpdStop(FXObject*, FXSelector, void*);
	long onCmdNew(FXObject*, FXSelector, void*);
	long onWork(FXObject*, FXSelector, void*);
	long onProcRead(FXObject*, FXSelector, void*);
	long onListDblClick(FXObject*, FXSelector, void*);
	long onListRightClick(FXObject*, FXSelector, void*);
	long onListSelChanged(FXObject*, FXSelector, void*);
	long onCmdOpen(FXObject*, FXSelector, void*);
	long onCmdOpenFolder(FXObject*, FXSelector, void*);
	long onUpdHaveSel(FXObject*, FXSelector, void*);
	long onUpdOpenFolder(FXObject*, FXSelector, void*);
	long onCmdSelectAll(FXObject*, FXSelector, void*);
	long onCmdInvert(FXObject*, FXSelector, void*);
	long onCmdTogglePane(FXObject*, FXSelector, void*);
	long onUpdTogglePane(FXObject*, FXSelector, void*);
	long onCmdToggleStatus(FXObject*, FXSelector, void*);
	long onUpdToggleStatus(FXObject*, FXSelector, void*);
	long onCmdView(FXObject*, FXSelector, void*);
	long onUpdView(FXObject*, FXSelector, void*);
	long onCmdFolders(FXObject*, FXSelector, void*);
	long onCmdWhere(FXObject*, FXSelector, void*);
	long onCmdOptions(FXObject*, FXSelector, void*);
	long onCmdMode(FXObject*, FXSelector, void*);
	long onUpdMode(FXObject*, FXSelector, void*);
	long onCmdInternet(FXObject*, FXSelector, void*);
	long onCmdGoto(FXObject*, FXSelector, void*);
	long onCmdAbout(FXObject*, FXSelector, void*);
	long onKeyPress(FXObject*, FXSelector, void*);

private:
	Mode mode;
	FXSplitter* splitter;
	FXVerticalFrame* pane;
	FXScrollWindow* paneScroll;
	FXVerticalFrame* body;
	FXStatusBar* statusbar;
	FXComboBox* address;
	Banner* banner;
	ResultList* list;
	FXToggleButton* searchToggle;

	// Leiste "Suchen"
	FXLabel* paneIcon;
	FXLabel* paneTitle;
	FXVerticalFrame* filesBox;
	FXVerticalFrame* otherBox;
	FXLabel* otherLabel1;
	FXLabel* otherLabel2;
	FXTextField* nameField;
	FXTextField* textField;
	FXTextField* other1;
	FXTextField* other2;
	FXListBox* whereBox;
	std::vector<WhereEntry> whereEntries;
	FXButton* startBtn;
	FXButton* stopBtn;
	Link* optionsLink;
	FXVerticalFrame* optionsBox;
	FXCheckButton *optDate, *optSize, *optType, *optAdvanced;
	FXVerticalFrame *dateBox, *sizeBox, *typeBox, *advBox;
	FXListBox *dateKind, *sizeKind, *typeKind;
	FXSpinner *dateDays, *sizeKB;
	FXCheckButton *optSubdirs, *optCase, *optHidden;
	Link *linkFiles, *linkComputers, *linkPrinters, *linkPeople;

	// Suche
	bool running = false;
	std::vector<Result*> results;
	std::vector<std::string> dirStack;
	DIR* curDir = NULL;
	std::string curPath;
	std::set<std::string> excluded;
	std::vector<std::string> patterns;
	std::string needle;
	bool caseSens = false, hidden = false, subdirs = true;
	bool useDate = false, useAtime = false; time_t dateLimit = 0;
	bool useSize = false, sizeMin = true; long long sizeLimit = 0;
	int typeFilter = 0;   // 0 = alle, 1 = Ordner, 2 = Dateien, 3 = Anwendungen
	unsigned long scanned = 0;
	int procFd = -1;
	pid_t procPid = -1;
	std::string procOut;

	void buildMenus();
	void buildToolbars();
	void buildPane(FXComposite* p);
	void whitenTree(FXWindow* w);
	void fillWhere(const std::string& startDir);
	void setMode(Mode m);
	void setupColumns();
	void clearResults();
	void addResult(Result* r, FXIcon* big, FXIcon* mini);
	void finish(bool aborted);
	void updateStatus();
	bool nameMatches(const std::string& name) const;
	bool contentMatches(const std::string& path) const;
	void startFiles();
	void startCommand(const std::string& cmd);
	void stopCommand();
	void parseCommandOutput();
	Result* selectedResult();
	std::vector<Result*> selectedResults();
};

FXDEFMAP(SearchWin) SearchWinMap[] = {
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_START, SearchWin::onCmdStart),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_START, SearchWin::onUpdStart),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_ENTER, SearchWin::onCmdStart),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_STOP, SearchWin::onCmdStop),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_STOP, SearchWin::onUpdStop),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_NEW, SearchWin::onCmdNew),
	FXMAPFUNC(SEL_CHORE, SearchWin::ID_WORK, SearchWin::onWork),
	FXMAPFUNC(SEL_IO_READ, SearchWin::ID_PROC, SearchWin::onProcRead),
	FXMAPFUNC(SEL_DOUBLECLICKED, SearchWin::ID_LIST, SearchWin::onListDblClick),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, SearchWin::ID_LIST, SearchWin::onListRightClick),
	FXMAPFUNC(SEL_SELECTED, SearchWin::ID_LIST, SearchWin::onListSelChanged),
	FXMAPFUNC(SEL_DESELECTED, SearchWin::ID_LIST, SearchWin::onListSelChanged),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_OPEN, SearchWin::onCmdOpen),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_OPEN, SearchWin::onUpdHaveSel),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_OPENFOLDER, SearchWin::onCmdOpenFolder),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_OPENFOLDER, SearchWin::onUpdOpenFolder),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_SELECTALL, SearchWin::onCmdSelectAll),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_INVERT, SearchWin::onCmdInvert),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_TOGGLEPANE, SearchWin::onCmdTogglePane),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_TOGGLEPANE, SearchWin::onUpdTogglePane),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_TOGGLESTATUS, SearchWin::onCmdToggleStatus),
	FXMAPFUNC(SEL_UPDATE, SearchWin::ID_TOGGLESTATUS, SearchWin::onUpdToggleStatus),
	FXMAPFUNCS(SEL_COMMAND, SearchWin::ID_VIEW_BIG, SearchWin::ID_VIEW_DETAILS, SearchWin::onCmdView),
	FXMAPFUNCS(SEL_UPDATE, SearchWin::ID_VIEW_BIG, SearchWin::ID_VIEW_DETAILS, SearchWin::onUpdView),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_FOLDERS, SearchWin::onCmdFolders),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_WHERE, SearchWin::onCmdWhere),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_OPTIONS, SearchWin::onCmdOptions),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_OPTION_TOGGLE, SearchWin::onCmdOptions),
	FXMAPFUNCS(SEL_COMMAND, SearchWin::ID_MODE_FILES, SearchWin::ID_MODE_PEOPLE, SearchWin::onCmdMode),
	FXMAPFUNCS(SEL_UPDATE, SearchWin::ID_MODE_FILES, SearchWin::ID_MODE_PEOPLE, SearchWin::onUpdMode),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_INTERNET, SearchWin::onCmdInternet),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_GOTO, SearchWin::onCmdGoto),
	FXMAPFUNC(SEL_COMMAND, SearchWin::ID_ABOUT, SearchWin::onCmdAbout),
	FXMAPFUNC(SEL_KEYPRESS, 0, SearchWin::onKeyPress),
};
FXIMPLEMENT(SearchWin, FXMainWindow, SearchWinMap, ARRAYNUMBER(SearchWinMap))

static const char* resultsTitle() { return TR("Search Results", "Suchergebnisse"); }

SearchWin::SearchWin(FXApp* a, Mode m, const std::string& startDir)
	: FXMainWindow(a, resultsTitle(), icoSearch16, icoSearch32, DECOR_ALL, 0, 0, 780, 570, 0, 0, 0, 0, 0, 0), mode(m) {
	buildMenus();
	buildToolbars();

	statusbar = new FXStatusBar(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | STATUSBAR_WITH_DRAGCORNER | FRAME_RAISED);

	splitter = new FXSplitter(this, SPLITTER_HORIZONTAL | SPLITTER_TRACKING | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	buildPane(splitter);

	FXVerticalFrame* right = new FXVerticalFrame(splitter, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	right->setBackColor(FXRGB(255, 255, 255));
	banner = new Banner(right);
	banner->setTitle(resultsTitle());
	list = new ResultList(right, this, ID_LIST, ICONLIST_DETAILED | ICONLIST_EXTENDEDSELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	list->emptyText = TR("Enter your search criteria to begin.", "Geben Sie ein Suchkriterium ein, um die Suche zu starten.");
	splitter->setSplit(0, 265);

	fillWhere(startDir);
	body->setBackColor(FXRGB(255, 255, 255));
	whitenTree(body);
	setMode(m);
}

SearchWin::~SearchWin() {
	getApp()->removeChore(this, ID_WORK);
	stopCommand();
	if (curDir) closedir(curDir);
	for (auto r : results) delete r;
}

void SearchWin::buildMenus() {
	FXMenuBar* mb = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);

	FXMenuPane* file = new FXMenuPane(this);
	new FXMenuCommand(file, TR("&Open", "Ö&ffnen"), NULL, this, ID_OPEN);
	new FXMenuCommand(file, TR("Open Containing &Folder", "&Enthaltenden Ordner öffnen"), NULL, this, ID_OPENFOLDER);
	new FXMenuSeparator(file);
	new FXMenuCommand(file, TR("&Close", "S&chließen"), NULL, getApp(), FXApp::ID_QUIT);
	new FXMenuTitle(mb, TR("&File", "&Datei"), NULL, file);

	FXMenuPane* edit = new FXMenuPane(this);
	new FXMenuCommand(edit, TR("Select &All\tCtrl+A", "&Alles markieren\tStrg+A"), NULL, this, ID_SELECTALL);
	new FXMenuCommand(edit, TR("&Invert Selection", "Markierung &umkehren"), NULL, this, ID_INVERT);
	new FXMenuTitle(mb, TR("&Edit", "&Bearbeiten"), NULL, edit);

	FXMenuPane* view = new FXMenuPane(this);
	FXMenuPane* bars = new FXMenuPane(this);
	new FXMenuCheck(bars, TR("&Search", "&Suchen"), this, ID_TOGGLEPANE);
	new FXMenuCascade(view, TR("&Explorer Bar", "&Explorer-Leiste"), NULL, bars);
	new FXMenuCheck(view, TR("Status &Bar", "Status&leiste"), this, ID_TOGGLESTATUS);
	new FXMenuSeparator(view);
	new FXMenuRadio(view, TR("Lar&ge Icons", "&Große Symbole"), this, ID_VIEW_BIG);
	new FXMenuRadio(view, TR("S&mall Icons", "&Kleine Symbole"), this, ID_VIEW_SMALL);
	new FXMenuRadio(view, TR("&List", "&Liste"), this, ID_VIEW_LIST);
	new FXMenuRadio(view, TR("&Details", "&Details"), this, ID_VIEW_DETAILS);
	new FXMenuSeparator(view);
	new FXMenuCommand(view, TR("&Refresh\tF5", "A&ktualisieren\tF5"), NULL, this, ID_START);
	new FXMenuTitle(mb, TR("&View", "&Ansicht"), NULL, view);

	FXMenuPane* fav = new FXMenuPane(this);
	FXMenuCommand* c = new FXMenuCommand(fav, TR("&Add to Favorites...", "Zu &Favoriten hinzufügen..."));
	c->disable();
	c = new FXMenuCommand(fav, TR("&Organize Favorites...", "Favoriten &verwalten..."));
	c->disable();
	new FXMenuTitle(mb, TR("F&avorites", "F&avoriten"), NULL, fav);

	FXMenuPane* tools = new FXMenuPane(this);
	c = new FXMenuCommand(tools, TR("Folder &Options...", "&Ordneroptionen..."));
	c->disable();
	new FXMenuTitle(mb, TR("&Tools", "E&xtras"), NULL, tools);

	FXMenuPane* help = new FXMenuPane(this);
	new FXMenuCommand(help, TR("&About Windows", "&Info"), NULL, this, ID_ABOUT);
	new FXMenuTitle(mb, TR("&Help", "&?"), NULL, help);
}

void SearchWin::buildToolbars() {
	// Symbolleiste wie im Explorer
	FXHorizontalFrame* tb = new FXHorizontalFrame(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0, 0, 0, 0, 2, 2, 1, 1, 0, 0);
	const FXuint bopts = BUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_CENTER_Y;
	FXButton* b;
	b = new FXButton(tb, TR("Back", "Zurück"), icoBack, NULL, 0, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
	b->disable();
	b = new FXButton(tb, "", icoForward, NULL, 0, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
	b->disable();
	b = new FXButton(tb, TR("\tUp", "\tAufwärts"), icoUp, NULL, 0, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
	b->disable();
	new FXVerticalSeparator(tb, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0, 0, 0, 0, 3, 3, 2, 2);
	searchToggle = new FXToggleButton(tb, TR("Search", "Suchen"), TR("Search", "Suchen"), icoFind, icoFind, this, ID_TOGGLEPANE,
		TOGGLEBUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_CENTER_Y, 0, 0, 0, 0, 3, 3, 2, 2);
	new FXButton(tb, TR("Folders\tOpen Windows Explorer", "Ordner\tWindows-Explorer öffnen"), icoFolder16, this, ID_FOLDERS, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
	b = new FXButton(tb, TR("History", "Verlauf"), icoHistory, NULL, 0, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
	b->disable();
	new FXVerticalSeparator(tb, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0, 0, 0, 0, 3, 3, 2, 2);
	FXIcon* ics[] = { icoMove, icoCopy, icoDelete, icoUndo };
	const char* tips[] = { TR("\tMove To", "\tVerschieben nach"), TR("\tCopy To", "\tKopieren nach"),
		TR("\tDelete", "\tLöschen"), TR("\tUndo", "\tRückgängig") };
	for (int i = 0; i < 4; i++) {
		b = new FXButton(tb, tips[i], ics[i], NULL, 0, bopts, 0, 0, 0, 0, 3, 3, 2, 2);
		b->disable();
	}
	new FXVerticalSeparator(tb, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0, 0, 0, 0, 3, 3, 2, 2);
	FXPopup* vp = new FXPopup(this);
	new FXMenuRadio(vp, TR("Lar&ge Icons", "&Große Symbole"), this, ID_VIEW_BIG);
	new FXMenuRadio(vp, TR("S&mall Icons", "&Kleine Symbole"), this, ID_VIEW_SMALL);
	new FXMenuRadio(vp, TR("&List", "&Liste"), this, ID_VIEW_LIST);
	new FXMenuRadio(vp, TR("&Details", "&Details"), this, ID_VIEW_DETAILS);
	new FXMenuButton(tb, TR("\tViews", "\tAnsicht"), icoViews, vp, MENUBUTTON_DOWN | MENUBUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_CENTER_Y, 0, 0, 0, 0, 3, 3, 2, 2);

	// Adressleiste
	FXHorizontalFrame* ab = new FXHorizontalFrame(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0, 0, 0, 0, 4, 2, 1, 1, 4, 0);
	new FXLabel(ab, TR("Address", "Adresse"), NULL, LAYOUT_CENTER_Y);
	address = new FXComboBox(ab, 30, this, ID_GOTO, COMBOBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	address->setNumVisible(6);
	new FXButton(ab, TR("Go", "Wechseln zu"), icoForward, this, ID_GOTO, BUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_CENTER_Y, 0, 0, 0, 0, 3, 3, 2, 2);
}

void SearchWin::buildPane(FXComposite* p) {
	pane = new FXVerticalFrame(p, LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0, 0, 265, 0, 0, 0, 0, 0, 0, 0);

	// Kopfzeile "Suchen  x"
	FXHorizontalFrame* head = new FXHorizontalFrame(pane, LAYOUT_FILL_X, 0, 0, 0, 0, 4, 2, 2, 2, 0, 0);
	new FXLabel(head, TR("Search", "Suchen"), NULL, LAYOUT_CENTER_Y | LAYOUT_LEFT);
	new FXButton(head, "", icoClose, this, ID_TOGGLEPANE, BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_RIGHT | LAYOUT_CENTER_Y, 0, 0, 0, 0, 3, 3, 2, 2);
	FXHorizontalFrame* tb = new FXHorizontalFrame(pane, LAYOUT_FILL_X | FRAME_RAISED, 0, 0, 0, 0, 2, 2, 1, 1, 0, 0);
	new FXButton(tb, TR("New", "Neu"), icoSearch16, this, ID_NEW, BUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT, 0, 0, 0, 0, 3, 3, 2, 2);

	paneScroll = new FXScrollWindow(pane, HSCROLLING_OFF | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	paneScroll->setBackColor(FXRGB(255, 255, 255));
	body = new PaneBody(paneScroll, LAYOUT_FILL_X | LAYOUT_FILL_Y, 6, 6, 6, 6, 0, 2);

	FXHorizontalFrame* t = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 2, 4, 0);
	paneIcon = new FXLabel(t, "", icoFind, LAYOUT_CENTER_Y);
	paneTitle = new FXLabel(t, "", NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
	new FXHorizontalSeparator(body, SEPARATOR_GROOVE | LAYOUT_FILL_X);

	// Dateien und Ordner
	filesBox = new FXVerticalFrame(body, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 4, 0, 0, 2);
	new FXLabel(filesBox, TR("Search for files or folders named:", "Nach folgenden Dateien oder Ordnern suchen:"), NULL, JUSTIFY_LEFT);
	nameField = new FXTextField(filesBox, 10, this, ID_ENTER, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
	new FXFrame(filesBox, LAYOUT_FIX_HEIGHT, 0, 0, 0, 4);
	new FXLabel(filesBox, TR("Containing text:", "Enthaltener Text:"), NULL, JUSTIFY_LEFT);
	textField = new FXTextField(filesBox, 10, this, ID_ENTER, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
	new FXFrame(filesBox, LAYOUT_FIX_HEIGHT, 0, 0, 0, 4);
	new FXLabel(filesBox, TR("Look in:", "Suchen in:"), NULL, JUSTIFY_LEFT);
	whereBox = new FXListBox(filesBox, this, ID_WHERE, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X);
	whereBox->setNumVisible(10);

	// Computer / Drucker / Personen
	otherBox = new FXVerticalFrame(body, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 4, 0, 0, 2);
	otherLabel1 = new FXLabel(otherBox, "", NULL, JUSTIFY_LEFT);
	other1 = new FXTextField(otherBox, 10, this, ID_ENTER, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
	new FXFrame(otherBox, LAYOUT_FIX_HEIGHT, 0, 0, 0, 4);
	otherLabel2 = new FXLabel(otherBox, "", NULL, JUSTIFY_LEFT);
	other2 = new FXTextField(otherBox, 10, this, ID_ENTER, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

	FXHorizontalFrame* btns = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 10, 6, 6, 0);
	startBtn = new FXButton(btns, TR("Search Now", "Jetzt suchen"), NULL, this, ID_START, BUTTON_NORMAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23, 2, 2, 2, 2);
	stopBtn = new FXButton(btns, TR("Stop Search", "Suche abbrechen"), NULL, this, ID_STOP, BUTTON_NORMAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23, 2, 2, 2, 2);

	optionsLink = new Link(body, TR("Search Options >>", "Suchoptionen >>"), this, ID_OPTIONS);

	// Suchoptionen
	optionsBox = new FXVerticalFrame(body, LAYOUT_FILL_X | FRAME_GROOVE, 0, 0, 0, 0, 4, 4, 4, 4, 0, 2);
	optDate = new FXCheckButton(optionsBox, TR("Date", "Datum"), this, ID_OPTION_TOGGLE);
	dateBox = new FXVerticalFrame(optionsBox, LAYOUT_FILL_X, 0, 0, 0, 0, 16, 0, 0, 2, 0, 2);
	dateKind = new FXListBox(dateBox, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X);
	dateKind->appendItem(TR("Files Modified", "Geänderte Dateien"));
	dateKind->appendItem(TR("Files Last Accessed", "Dateien mit letztem Zugriff"));
	dateKind->setNumVisible(2);
	FXHorizontalFrame* dh = new FXHorizontalFrame(dateBox, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0);
	new FXLabel(dh, TR("in the last", "in den letzten"), NULL, LAYOUT_CENTER_Y);
	dateDays = new FXSpinner(dh, 4, NULL, 0, SPIN_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
	dateDays->setRange(1, 99999);
	dateDays->setValue(1);
	new FXLabel(dh, TR("days", "Tagen"), NULL, LAYOUT_CENTER_Y);

	optType = new FXCheckButton(optionsBox, TR("Type", "Typ"), this, ID_OPTION_TOGGLE);
	typeBox = new FXVerticalFrame(optionsBox, LAYOUT_FILL_X, 0, 0, 0, 0, 16, 0, 0, 2, 0, 2);
	typeKind = new FXListBox(typeBox, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X);
	typeKind->appendItem(TR("File Folder", "Dateiordner"), icoFolder16);
	typeKind->appendItem(TR("All Files (no folders)", "Alle Dateien (keine Ordner)"), icoDoc16);
	typeKind->appendItem(TR("Application", "Anwendung"), icoExec16);
	typeKind->setNumVisible(3);

	optSize = new FXCheckButton(optionsBox, TR("Size", "Größe"), this, ID_OPTION_TOGGLE);
	sizeBox = new FXVerticalFrame(optionsBox, LAYOUT_FILL_X, 0, 0, 0, 0, 16, 0, 0, 2, 0, 2);
	FXHorizontalFrame* sh = new FXHorizontalFrame(sizeBox, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0);
	sizeKind = new FXListBox(sh, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
	sizeKind->appendItem(TR("at least", "mindestens"));
	sizeKind->appendItem(TR("at most", "höchstens"));
	sizeKind->setNumVisible(2);
	sizeKB = new FXSpinner(sh, 5, NULL, 0, SPIN_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
	sizeKB->setRange(0, 999999999);
	new FXLabel(sh, "KB", NULL, LAYOUT_CENTER_Y);

	optAdvanced = new FXCheckButton(optionsBox, TR("Advanced Options", "Erweiterte Optionen"), this, ID_OPTION_TOGGLE);
	advBox = new FXVerticalFrame(optionsBox, LAYOUT_FILL_X, 0, 0, 0, 0, 16, 0, 0, 2, 0, 2);
	optSubdirs = new FXCheckButton(advBox, TR("Search Subfolders", "Unterordner durchsuchen"));
	optSubdirs->setCheck(TRUE);
	optCase = new FXCheckButton(advBox, TR("Case Sensitive", "Groß-/Kleinschreibung beachten"));
	optHidden = new FXCheckButton(advBox, TR("Search Hidden Files and Folders", "Versteckte Dateien und Ordner durchsuchen"));
	optionsBox->hide();
	dateBox->hide();
	typeBox->hide();
	sizeBox->hide();
	advBox->hide();

	new FXFrame(body, LAYOUT_FIX_HEIGHT, 0, 0, 0, 8);
	new FXHorizontalSeparator(body, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	new FXLabel(body, TR("Search for other items:", "Nach anderen Objekten suchen:"), NULL, JUSTIFY_LEFT);
	linkFiles = new Link(body, TR("Files or Folders", "Dateien und Ordnern"), this, ID_MODE_FILES);
	linkComputers = new Link(body, TR("Computers", "Computern"), this, ID_MODE_COMPUTERS);
	linkPrinters = new Link(body, TR("Printers", "Druckern"), this, ID_MODE_PRINTERS);
	linkPeople = new Link(body, TR("People", "Personen"), this, ID_MODE_PEOPLE);
	new FXHorizontalSeparator(body, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	new Link(body, TR("Internet", "Internet"), this, ID_INTERNET);
}

// Die Leiste "Suchen" ist weiß wie unter Windows 2000; Eingabefelder und
// Schaltflächen behalten ihre Farben.
void SearchWin::whitenTree(FXWindow* w) {
	for (FXWindow* c = w->getFirst(); c; c = c->getNext()) {
		if (c->isMemberOf(FXMETACLASS(FXButton)) || c->isMemberOf(FXMETACLASS(FXTextField)) ||
		    c->isMemberOf(FXMETACLASS(FXListBox)) || c->isMemberOf(FXMETACLASS(FXSpinner)) ||
		    c->isMemberOf(FXMETACLASS(FXHorizontalSeparator)))
			continue;
		c->setBackColor(FXRGB(255, 255, 255));
		if (c->isMemberOf(FXMETACLASS(FXCheckButton))) ((FXCheckButton*)c)->setBoxColor(FXRGB(255, 255, 255));
		if (c->isMemberOf(FXMETACLASS(FXComposite))) whitenTree(c);
	}
}

// Liste "Suchen in": Eigene Dateien, Desktop, Arbeitsplatz mit den
// lokalen Laufwerken (Mountpunkte), Durchsuchen...
void SearchWin::fillWhere(const std::string& startDir) {
	whereEntries.clear();
	whereBox->clearItems();
	std::string home = homeDir();
	auto add = [&](const std::string& label, FXIcon* ic, const std::string& path, bool local) {
		whereEntries.push_back({path, local});
		whereBox->appendItem(label.c_str(), ic);
	};
	add(TR("My Documents", "Eigene Dateien"), icoMyDocs, home, false);
	add(TR("Desktop", "Desktop"), icoDesktop, home + "/Desktop", false);
	add(TR("My Computer", "Arbeitsplatz"), icoComputer, "/", true);
	add(std::string("   ") + TR("Local Hard Drives (/)", "Lokale Festplatten (/)"), icoHardDisk, "/", true);

	FILE* f = fopen("/proc/mounts", "r");
	if (f) {
		char dev[512], mp[1024], fs[128];
		std::set<std::string> seen;
		while (fscanf(f, "%511s %1023s %127s %*[^\n]", dev, mp, fs) == 3) {
			std::string d = dev, m = mp, t = fs;
			// \040 usw. in Mountpunkten auflösen
			std::string mm;
			for (size_t i = 0; i < m.size(); i++) {
				if (m[i] == '\\' && i + 3 < m.size()) { mm += (char)strtol(m.substr(i + 1, 3).c_str(), NULL, 8); i += 3; }
				else mm += m[i];
			}
			if (d.compare(0, 5, "/dev/") != 0 || mm == "/boot" || mm == "/boot/efi" || mm.compare(0, 6, "/snap/") == 0) continue;
			if (seen.count(mm)) continue;
			seen.insert(mm);
			bool cd = d.compare(0, 7, "/dev/sr") == 0 || t == "iso9660" || t == "udf";
			std::string label = cd ? std::string(TR("CD (", "CD (")) + mm + ")"
			                       : std::string(TR("Local Disk (", "Lokaler Datenträger (")) + mm + ")";
			add("   " + label, cd ? icoCdrom : icoHardDisk, mm, false);
		}
		fclose(f);
	}
	int sel = 3;
	if (!startDir.empty()) {
		bool found = false;
		for (size_t i = 0; i < whereEntries.size(); i++)
			if (whereEntries[i].path == startDir && i != 2) { sel = (int)i; found = true; break; }
		if (!found) {
			whereEntries.push_back({startDir, false});
			whereBox->appendItem(startDir.c_str(), icoFolder16);
			sel = whereBox->getNumItems() - 1;
		}
	}
	whereEntries.push_back({"", false});
	whereBox->appendItem(TR("Browse...", "Durchsuchen..."));
	whereBox->setCurrentItem(sel);
	whereBox->setNumVisible(FXMIN(whereBox->getNumItems(), 12));
}

long SearchWin::onCmdWhere(FXObject*, FXSelector, void*) {
	int i = whereBox->getCurrentItem();
	if (i == whereBox->getNumItems() - 1) {
		FXDirDialog dlg(this, TR("Browse for Folder", "Ordner suchen"));
		dlg.setDirectory(homeDir().c_str());
		if (dlg.execute(PLACEMENT_OWNER)) {
			std::string d = dlg.getDirectory().text();
			whereEntries.insert(whereEntries.end() - 1, {d, false});
			whereBox->insertItem(whereBox->getNumItems() - 1, d.c_str(), icoFolder16);
			whereBox->setCurrentItem(whereBox->getNumItems() - 2);
		} else {
			whereBox->setCurrentItem(3);
		}
		whereBox->setNumVisible(FXMIN(whereBox->getNumItems(), 12));
	}
	return 1;
}

void SearchWin::setMode(Mode m) {
	if (running) handle(this, FXSEL(SEL_COMMAND, ID_STOP), NULL);
	mode = m;
	clearResults();
	FXString title = resultsTitle();
	if (m == MODE_FILES) {
		paneIcon->setIcon(icoFind);
		paneTitle->setText(TR("Search for Files and Folders", "Nach Dateien und Ordnern suchen"));
		filesBox->show();
		otherBox->hide();
		optionsLink->show();
		if (optionsLink->getText().find("<<") >= 0) optionsBox->show();
	} else {
		filesBox->hide();
		otherBox->show();
		optionsLink->hide();
		optionsBox->hide();
		other1->setText("");
		other2->setText("");
		if (m == MODE_COMPUTERS) {
			paneIcon->setIcon(icoComputer);
			paneTitle->setText(TR("Search for Computers", "Nach Computern suchen"));
			otherLabel1->setText(TR("Computer Name:", "Computername:"));
			otherLabel2->hide();
			other2->hide();
			title = title + TR(" - Computers", " - Computer");
		} else if (m == MODE_PRINTERS) {
			paneIcon->setIcon(icoPrinter);
			paneTitle->setText(TR("Search for Printers", "Nach Druckern suchen"));
			otherLabel1->setText(TR("Name:", "Name:"));
			otherLabel2->setText(TR("Location:", "Standort:"));
			otherLabel2->show();
			other2->show();
			title = title + TR(" - Printers", " - Drucker");
		} else {
			paneIcon->setIcon(icoPeople);
			paneTitle->setText(TR("Search for People", "Nach Personen suchen"));
			otherLabel1->setText(TR("Name:", "Name:"));
			otherLabel2->setText(TR("User name:", "Benutzername:"));
			otherLabel2->show();
			other2->show();
			title = title + TR(" - People", " - Personen");
		}
	}
	setTitle(title);
	banner->setTitle(resultsTitle());
	address->clearItems();
	address->appendItem(title, icoSearch16);
	address->setCurrentItem(0);
	address->setText(title);
	setupColumns();
	body->recalc();
	if (id()) {
		if (m == MODE_FILES) nameField->setFocus();
		else other1->setFocus();
	}
}

void SearchWin::setupColumns() {
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->rightCols.clear();
	sortCol = -1;
	sortNumeric3 = false;
	if (mode == MODE_FILES) {
		list->appendHeader(TR("Name", "Dateiname"), NULL, 140);
		list->appendHeader(TR("In Folder", "Im Ordner"), NULL, 180);
		list->appendHeader(TR("Relevance", "Relevanz"), NULL, 55);
		list->appendHeader(TR("Size", "Größe"), NULL, 70);
		list->appendHeader(TR("Type", "Typ"), NULL, 110);
		list->appendHeader(TR("Modified", "Geändert"), NULL, 110);
		list->rightCols.insert(3);
		sortNumeric3 = true;
	} else if (mode == MODE_COMPUTERS) {
		list->appendHeader(TR("Name", "Name"), NULL, 180);
		list->appendHeader(TR("Address", "Adresse"), NULL, 160);
		list->appendHeader(TR("In Folder", "Im Ordner"), NULL, 160);
	} else if (mode == MODE_PRINTERS) {
		list->appendHeader(TR("Name", "Name"), NULL, 160);
		list->appendHeader(TR("Location", "Standort"), NULL, 140);
		list->appendHeader(TR("Model", "Modell"), NULL, 180);
		list->appendHeader(TR("Status", "Status"), NULL, 110);
	} else {
		list->appendHeader(TR("Name", "Name"), NULL, 180);
		list->appendHeader(TR("User name", "Benutzername"), NULL, 120);
		list->appendHeader(TR("Home folder", "Basisverzeichnis"), NULL, 200);
	}
}

void SearchWin::clearResults() {
	list->clearItems();
	for (auto r : results) delete r;
	results.clear();
	banner->setDescription({ TR("Select an item to view its description.", "Markieren Sie ein Objekt, um seine Beschreibung anzuzeigen.") });
	list->emptyText = TR("Enter your search criteria to begin.", "Geben Sie ein Suchkriterium ein, um die Suche zu starten.");
	updateStatus();
}

void SearchWin::addResult(Result* r, FXIcon* big, FXIcon* mini) {
	results.push_back(r);
	FXString text;
	for (size_t i = 0; i < r->cols.size(); i++) {
		if (i) text += '\t';
		text += r->cols[i].c_str();
	}
	list->appendItem(new ResultItem(text, big, mini, r));
}

void SearchWin::updateStatus() {
	FXString s;
	if (running && mode == MODE_FILES && !curPath.empty())
		s.format(TR("Searching %s ... (%d found)", "Suche in %s ... (%d gefunden)"), curPath.c_str(), (int)results.size());
	else if (running)
		s = TR("Searching...", "Suche läuft...");
	else
		s.format(TR("%d object(s)", "%d Objekt(e)"), list->getNumItems());
	statusbar->getStatusLine()->setNormalText(s);
	statusbar->getStatusLine()->setText(s);
}

void SearchWin::finish(bool aborted) {
	running = false;
	getApp()->removeChore(this, ID_WORK);
	if (curDir) { closedir(curDir); curDir = NULL; }
	dirStack.clear();
	curPath.clear();
	if (results.empty())
		list->emptyText = aborted ? TR("The search was stopped.", "Die Suche wurde abgebrochen.")
		                          : TR("Search is complete. There are no results to display.",
		                               "Die Suche ist abgeschlossen. Es sind keine Ergebnisse vorhanden.");
	list->update();
	updateStatus();
	getApp()->endWaitCursor();
}

// --- Dateisuche ------------------------------------------------------------

bool SearchWin::nameMatches(const std::string& name) const {
	if (patterns.empty()) return true;
	for (auto& p : patterns) {
		if (p.find_first_of("*?[") != std::string::npos) {
			if (fnmatch(p.c_str(), name.c_str(), caseSens ? 0 : FNM_CASEFOLD) == 0) return true;
		} else if (caseSens ? name.find(p) != std::string::npos : icontains(name, p)) {
			return true;
		}
	}
	return false;
}

bool SearchWin::contentMatches(const std::string& path) const {
	if (needle.empty()) return true;
	int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY);
	if (fd < 0) return false;
	const size_t BUF = 65536;
	std::string buf;
	buf.resize(BUF + needle.size());
	size_t keep = 0;
	bool found = false;
	for (;;) {
		ssize_t n = read(fd, &buf[keep], BUF);
		if (n <= 0) break;
		size_t len = keep + (size_t)n;
		if (!caseSens)
			for (size_t i = keep; i < len; i++) buf[i] = (char)tolower((unsigned char)buf[i]);
		if (memmem(buf.data(), len, needle.data(), needle.size())) { found = true; break; }
		keep = FXMIN(len, needle.size() - 1);
		memmove(&buf[0], &buf[len - keep], keep);
	}
	::close(fd);
	return found;
}

void SearchWin::startFiles() {
	patterns.clear();
	std::string names = nameField->getText().text();
	std::string cur;
	for (char c : names) {
		if (c == ';' || c == ',') { if (!trim(cur).empty()) patterns.push_back(trim(cur)); cur.clear(); }
		else cur += c;
	}
	if (!trim(cur).empty()) patterns.push_back(trim(cur));

	caseSens = optAdvanced->getCheck() && optCase->getCheck();
	hidden = optAdvanced->getCheck() && optHidden->getCheck();
	subdirs = !optAdvanced->getCheck() || optSubdirs->getCheck();
	needle = textField->getText().text();
	if (!caseSens) needle = toLower(needle);

	useDate = optDate->getCheck();
	useAtime = dateKind->getCurrentItem() == 1;
	dateLimit = time(NULL) - (time_t)dateDays->getValue() * 86400;
	useSize = optSize->getCheck();
	sizeMin = sizeKind->getCurrentItem() == 0;
	sizeLimit = (long long)sizeKB->getValue() * 1024;
	typeFilter = optType->getCheck() ? typeKind->getCurrentItem() + 1 : 0;

	int w = whereBox->getCurrentItem();
	if (w < 0 || w >= (int)whereEntries.size() || whereEntries[w].path.empty()) w = 3;
	std::string start = whereEntries[w].path;
	bool localOnly = whereEntries[w].localDisks;

	// Virtuelle Dateisysteme (und bei "Lokale Festplatten" auch Netzlaufwerke)
	// nicht durchsuchen
	excluded.clear();
	static const char* virt[] = { "proc", "sysfs", "devtmpfs", "devpts", "cgroup", "cgroup2", "securityfs",
		"debugfs", "tracefs", "pstore", "bpf", "fusectl", "configfs", "mqueue", "hugetlbfs", "autofs",
		"binfmt_misc", "efivarfs", "rpc_pipefs", "nsfs", "ramfs", NULL };
	static const char* net[] = { "nfs", "nfs4", "cifs", "smb3", "smbfs", "fuse.sshfs", "fuse.gvfsd-fuse", "9p", NULL };
	FILE* f = fopen("/proc/mounts", "r");
	if (f) {
		char dev[512], mp[1024], fs[128];
		while (fscanf(f, "%511s %1023s %127s %*[^\n]", dev, mp, fs) == 3) {
			bool ex = false;
			for (int i = 0; virt[i]; i++) if (!strcmp(fs, virt[i])) ex = true;
			if (localOnly) for (int i = 0; net[i]; i++) if (!strcmp(fs, net[i])) ex = true;
			if (ex && start != mp) excluded.insert(mp);
		}
		fclose(f);
	}
	excluded.insert("/proc");
	excluded.insert("/sys");
	excluded.erase(start);

	dirStack.clear();
	dirStack.push_back(start);
	curDir = NULL;
	curPath.clear();
	scanned = 0;
	running = true;
	getApp()->addChore(this, ID_WORK);
}

long SearchWin::onWork(FXObject*, FXSelector, void*) {
	if (!running) return 1;
	FXTime t0 = FXThread::time();
	const FXTime budget = 40000000;   // 40 ms je Häppchen
	int added = 0;
	while (FXThread::time() - t0 < budget) {
		if (!curDir) {
			if (dirStack.empty()) { finish(false); return 1; }
			curPath = dirStack.back();
			dirStack.pop_back();
			curDir = opendir(curPath.c_str());
			if (!curDir) continue;
		}
		struct dirent* de = readdir(curDir);
		if (!de) { closedir(curDir); curDir = NULL; continue; }
		const char* n = de->d_name;
		if (!strcmp(n, ".") || !strcmp(n, "..")) continue;
		if (n[0] == '.' && !hidden) continue;
		std::string full = curPath == "/" ? "/" + std::string(n) : curPath + "/" + n;
		struct stat st;
		if (lstat(full.c_str(), &st) != 0) continue;
		scanned++;
		bool isLink = S_ISLNK(st.st_mode);
		bool isDir = S_ISDIR(st.st_mode);
		if (isLink) {
			struct stat ts;
			if (stat(full.c_str(), &ts) == 0 && S_ISDIR(ts.st_mode)) isDir = true;
		}
		if (isDir && !isLink && subdirs && !excluded.count(full)) dirStack.insert(dirStack.end(), full);

		std::string name = n;
		if (!nameMatches(name)) continue;
		bool isExec = !isDir && S_ISREG(st.st_mode) && (st.st_mode & 0111);
		if (typeFilter == 1 && !isDir) continue;
		if (typeFilter == 2 && isDir) continue;
		if (typeFilter == 3 && !isExec) continue;
		if (useDate && (useAtime ? st.st_atime : st.st_mtime) < dateLimit) continue;
		if (useSize) {
			if (isDir) continue;
			if (sizeMin ? st.st_size < sizeLimit : st.st_size > sizeLimit) continue;
		}
		if (!needle.empty()) {
			if (!S_ISREG(st.st_mode) || !contentMatches(full)) continue;
		}

		Result* r = new Result;
		r->path = full;
		r->isDir = isDir;
		r->size = isDir ? -1 : (long long)st.st_size;
		r->mtime = st.st_mtime;
		std::string type = typeName(name, isDir, isExec, isLink);
		r->cols = { name, curPath, "", isDir ? "" : fmtKB(st.st_size), type, fmtTime(st.st_mtime) };
		r->desc = { name.c_str(), type.c_str(), "",
			FXString(TR("Modified: ", "Geändert: ")) + fmtTime(st.st_mtime).c_str() };
		if (!isDir) r->desc.push_back(FXString(TR("Size: ", "Größe: ")) + fmtKB(st.st_size).c_str());
		IconPair ip = iconFor(name, isDir, isExec);
		addResult(r, ip.big, ip.mini);
		added++;
	}
	updateStatus();
	if (running) getApp()->addChore(this, ID_WORK);
	return 1;
}

// --- Computer, Drucker, Personen (Hilfsprogramm, Ausgabe über die
// Ereignisschleife lesen) ---------------------------------------------------

void SearchWin::startCommand(const std::string& cmd) {
	int fds[2];
	if (pipe(fds) != 0) return;
	procPid = fork();
	if (procPid == 0) {
		dup2(fds[1], 1);
		int nul = ::open("/dev/null", O_RDWR);
		if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
		::close(fds[0]);
		::close(fds[1]);
		setenv("LC_ALL", "C", 1);
		execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
		_exit(127);
	}
	::close(fds[1]);
	if (procPid < 0) { ::close(fds[0]); return; }
	procFd = fds[0];
	procOut.clear();
	running = true;
	getApp()->addInput(procFd, INPUT_READ, this, ID_PROC);
}

void SearchWin::stopCommand() {
	if (procFd >= 0) {
		getApp()->removeInput(procFd, INPUT_READ);
		::close(procFd);
		procFd = -1;
	}
	if (procPid > 0) {
		kill(procPid, SIGTERM);
		waitpid(procPid, NULL, 0);
		procPid = -1;
	}
}

long SearchWin::onProcRead(FXObject*, FXSelector, void*) {
	char buf[4096];
	ssize_t n = read(procFd, buf, sizeof buf);
	if (n > 0) { procOut.append(buf, n); return 1; }
	getApp()->removeInput(procFd, INPUT_READ);
	::close(procFd);
	procFd = -1;
	if (procPid > 0) { waitpid(procPid, NULL, 0); procPid = -1; }
	parseCommandOutput();
	finish(false);
	return 1;
}

static std::vector<std::string> splitLines(const std::string& s) {
	std::vector<std::string> v;
	size_t a = 0;
	while (a < s.size()) {
		size_t b = s.find('\n', a);
		if (b == std::string::npos) b = s.size();
		v.push_back(s.substr(a, b - a));
		a = b + 1;
	}
	return v;
}

static std::vector<std::string> splitWs(const std::string& s) {
	std::vector<std::string> v;
	std::string cur;
	for (char c : s) {
		if (c == ' ' || c == '\t') { if (!cur.empty()) v.push_back(cur); cur.clear(); }
		else cur += c;
	}
	if (!cur.empty()) v.push_back(cur);
	return v;
}

void SearchWin::parseCommandOutput() {
	std::string q1 = trim(other1->getText().text());
	std::string q2 = trim(other2->getText().text());
	auto lines = splitLines(procOut);

	if (mode == MODE_COMPUTERS) {
		// "== quelle" trennt Hosts-Datei und DNS
		std::string src = TR("Hosts file", "Hosts-Datei");
		std::set<std::string> seen;
		for (auto& l : lines) {
			if (l == "== dns") { src = TR("DNS", "DNS"); continue; }
			if (l == "== hosts") continue;
			auto f = splitWs(l);
			if (f.size() < 2) continue;
			for (size_t i = 1; i < f.size(); i++) {
				std::string name = f[i];
				if (name == "localhost" || name.find("ip6-") == 0) continue;
				if (!icontains(name, q1)) continue;
				if (seen.count(toLower(name))) continue;
				seen.insert(toLower(name));
				Result* r = new Result;
				r->cols = { name, f[0], src };
				r->desc = { name.c_str(), FXString(TR("Address: ", "Adresse: ")) + f[0].c_str() };
				addResult(r, icoComputer, icoComputer);
				break;
			}
		}
	} else if (mode == MODE_PRINTERS) {
		// lpstat -l -p: "printer NAME is idle.  enabled since ..." und
		// eingerückt "Description: ...", "Location: ..."
		struct P { std::string name, status, desc, loc; };
		std::vector<P> ps;
		for (auto& l : lines) {
			if (l.compare(0, 8, "printer ") == 0) {
				auto f = splitWs(l);
				P p;
				p.name = f.size() > 1 ? f[1] : "";
				p.status = l.find("disabled") != std::string::npos ? TR("Paused", "Angehalten")
				         : l.find("printing") != std::string::npos ? TR("Printing", "Druckt") : TR("Ready", "Bereit");
				ps.push_back(p);
			} else if (!ps.empty()) {
				std::string t = trim(l);
				if (t.compare(0, 12, "Description:") == 0) ps.back().desc = trim(t.substr(12));
				else if (t.compare(0, 9, "Location:") == 0) ps.back().loc = trim(t.substr(9));
			}
		}
		for (auto& p : ps) {
			if (!icontains(p.name, q1) && !icontains(p.desc, q1)) continue;
			if (!icontains(p.loc, q2)) continue;
			Result* r = new Result;
			r->cols = { p.name, p.loc, p.desc, p.status };
			r->open = "xdg-open " + shellQuote("http://localhost:631/printers/" + p.name);
			r->desc = { p.name.c_str(), p.desc.c_str(), p.status.c_str() };
			addResult(r, icoPrinter, icoPrinter);
		}
	} else if (mode == MODE_PEOPLE) {
		for (auto& l : lines) {
			std::vector<std::string> f;
			size_t a = 0;
			for (;;) {
				size_t b = l.find(':', a);
				f.push_back(l.substr(a, b == std::string::npos ? std::string::npos : b - a));
				if (b == std::string::npos) break;
				a = b + 1;
			}
			if (f.size() < 7) continue;
			long uid = atol(f[2].c_str());
			if (uid < 1000 || uid == 65534) continue;
			std::string full = f[4].substr(0, f[4].find(','));
			if (full.empty()) full = f[0];
			if (!icontains(full, q1) && !icontains(f[0], q1)) continue;
			if (!icontains(f[0], q2)) continue;
			Result* r = new Result;
			r->cols = { full, f[0], f[5] };
			r->desc = { full.c_str(), f[0].c_str(), f[5].c_str() };
			addResult(r, icoUser, icoUser);
		}
	}
}

// --- Befehle ---------------------------------------------------------------

long SearchWin::onCmdStart(FXObject*, FXSelector, void*) {
	if (running) handle(this, FXSEL(SEL_COMMAND, ID_STOP), NULL);
	clearResults();
	list->emptyText = "";
	getApp()->beginWaitCursor();
	if (mode == MODE_FILES) {
		startFiles();
	} else if (mode == MODE_COMPUTERS) {
		std::string q = trim(other1->getText().text());
		std::string cmd = "echo '== hosts'; getent hosts";
		if (!q.empty()) cmd += "; echo '== dns'; getent hosts " + shellQuote(q);
		startCommand(cmd);
	} else if (mode == MODE_PRINTERS) {
		startCommand("lpstat -l -p");
	} else {
		startCommand("getent passwd");
	}
	if (!running) finish(false);
	updateStatus();
	return 1;
}

long SearchWin::onUpdStart(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, running ? ID_DISABLE : ID_ENABLE), NULL);
	return 1;
}

long SearchWin::onCmdStop(FXObject*, FXSelector, void*) {
	if (!running) return 1;
	stopCommand();
	finish(true);
	return 1;
}

long SearchWin::onUpdStop(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, running ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

long SearchWin::onCmdNew(FXObject*, FXSelector, void*) {
	if (running) handle(this, FXSEL(SEL_COMMAND, ID_STOP), NULL);
	nameField->setText("");
	textField->setText("");
	other1->setText("");
	other2->setText("");
	clearResults();
	if (mode == MODE_FILES) nameField->setFocus();
	else other1->setFocus();
	return 1;
}

Result* SearchWin::selectedResult() {
	int c = list->getCurrentItem();
	if (c >= 0 && list->isItemSelected(c)) return (Result*)list->getItemData(c);
	for (int i = 0; i < list->getNumItems(); i++)
		if (list->isItemSelected(i)) return (Result*)list->getItemData(i);
	return NULL;
}

std::vector<Result*> SearchWin::selectedResults() {
	std::vector<Result*> v;
	for (int i = 0; i < list->getNumItems(); i++)
		if (list->isItemSelected(i)) v.push_back((Result*)list->getItemData(i));
	return v;
}

static void openResult(Result* r) {
	if (!r) return;
	if (!r->path.empty()) {
		if (r->isDir) runDetached("xfe " + shellQuote(r->path));
		else if (access(r->path.c_str(), X_OK) == 0 && extOf(r->path).empty()) runDetached(shellQuote(r->path));
		else runDetached("xdg-open " + shellQuote(r->path));
	} else if (!r->open.empty()) {
		runDetached(r->open);
	}
}

long SearchWin::onListDblClick(FXObject*, FXSelector, void* ptr) {
	int i = (int)(FXival)ptr;
	if (i >= 0 && i < list->getNumItems()) openResult((Result*)list->getItemData(i));
	return 1;
}

long SearchWin::onCmdOpen(FXObject*, FXSelector, void*) {
	auto v = selectedResults();
	if (v.size() > 15) v.resize(15);
	for (auto r : v) openResult(r);
	return 1;
}

long SearchWin::onCmdOpenFolder(FXObject*, FXSelector, void*) {
	Result* r = selectedResult();
	if (r && !r->path.empty()) runDetached("xfe " + shellQuote(parentDir(r->path)));
	return 1;
}

long SearchWin::onUpdHaveSel(FXObject* s, FXSelector, void*) {
	Result* r = selectedResult();
	bool ok = r && (!r->path.empty() || !r->open.empty());
	s->handle(this, FXSEL(SEL_COMMAND, ok ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

long SearchWin::onUpdOpenFolder(FXObject* s, FXSelector, void*) {
	Result* r = selectedResult();
	s->handle(this, FXSEL(SEL_COMMAND, (r && !r->path.empty()) ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

long SearchWin::onListRightClick(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	int i = list->getItemAt(ev->win_x, ev->win_y);
	if (i < 0) return 0;
	if (!list->isItemSelected(i)) {
		list->killSelection(TRUE);
		list->selectItem(i, TRUE);
	}
	list->setCurrentItem(i);
	FXMenuPane menu(this);
	FXMenuCommand* open = new FXMenuCommand(&menu, TR("&Open", "Ö&ffnen"), NULL, this, ID_OPEN);
	FXFont* f = NULL;
	{
		FXFontDesc fd;
		getApp()->getNormalFont()->getFontDesc(fd);
		fd.weight = FXFont::Bold;
		f = new FXFont(getApp(), fd);
		open->setFont(f);
	}
	Result* r = (Result*)list->getItemData(i);
	if (r && !r->path.empty())
		new FXMenuCommand(&menu, TR("Open Containing &Folder", "&Enthaltenden Ordner öffnen"), NULL, this, ID_OPENFOLDER);
	menu.create();
	menu.popup(NULL, ev->root_x, ev->root_y);
	getApp()->runModalWhileShown(&menu);
	delete f;
	return 1;
}

long SearchWin::onListSelChanged(FXObject*, FXSelector, void*) {
	auto v = selectedResults();
	if (v.size() == 1) banner->setDescription(v[0]->desc);
	else if (v.size() > 1) {
		FXString s;
		s.format(TR("%d items selected.", "%d Objekte markiert."), (int)v.size());
		banner->setDescription({ s });
	} else {
		banner->setDescription({ TR("Select an item to view its description.", "Markieren Sie ein Objekt, um seine Beschreibung anzuzeigen.") });
	}
	return 1;
}

long SearchWin::onCmdSelectAll(FXObject*, FXSelector, void*) {
	for (int i = 0; i < list->getNumItems(); i++) list->selectItem(i, TRUE);
	return 1;
}

long SearchWin::onCmdInvert(FXObject*, FXSelector, void*) {
	for (int i = 0; i < list->getNumItems(); i++) list->toggleItem(i, TRUE);
	return 1;
}

long SearchWin::onCmdTogglePane(FXObject*, FXSelector, void*) {
	if (pane->shown()) pane->hide();
	else pane->show();
	splitter->recalc();
	return 1;
}

long SearchWin::onUpdTogglePane(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, pane->shown() ? ID_CHECK : ID_UNCHECK), NULL);
	return 1;
}

long SearchWin::onCmdToggleStatus(FXObject*, FXSelector, void*) {
	if (statusbar->shown()) statusbar->hide();
	else statusbar->show();
	recalc();
	return 1;
}

long SearchWin::onUpdToggleStatus(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, statusbar->shown() ? ID_CHECK : ID_UNCHECK), NULL);
	return 1;
}

static FXuint viewStyle(int id) {
	switch (id) {
	case SearchWin::ID_VIEW_BIG: return ICONLIST_BIG_ICONS;
	case SearchWin::ID_VIEW_SMALL: return ICONLIST_MINI_ICONS;
	case SearchWin::ID_VIEW_LIST: return ICONLIST_MINI_ICONS | ICONLIST_COLUMNS;
	default: return ICONLIST_DETAILED;
	}
}

long SearchWin::onCmdView(FXObject*, FXSelector sel, void*) {
	FXuint st = list->getListStyle() & ~(ICONLIST_BIG_ICONS | ICONLIST_MINI_ICONS | ICONLIST_COLUMNS);
	list->setListStyle(st | viewStyle(FXSELID(sel)));
	return 1;
}

long SearchWin::onUpdView(FXObject* s, FXSelector sel, void*) {
	FXuint mask = ICONLIST_BIG_ICONS | ICONLIST_MINI_ICONS | ICONLIST_COLUMNS;
	bool on = (list->getListStyle() & mask) == viewStyle(FXSELID(sel));
	s->handle(this, FXSEL(SEL_COMMAND, on ? ID_CHECK : ID_UNCHECK), NULL);
	return 1;
}

long SearchWin::onCmdFolders(FXObject*, FXSelector, void*) {
	Result* r = selectedResult();
	std::string d = (r && !r->path.empty()) ? parentDir(r->path) : homeDir();
	runDetached("xfe " + shellQuote(d));
	return 1;
}

long SearchWin::onCmdOptions(FXObject* s, FXSelector sel, void*) {
	if (FXSELID(sel) == ID_OPTIONS) {
		bool open = !optionsBox->shown();
		if (open) optionsBox->show();
		else optionsBox->hide();
		optionsLink->setText(open ? TR("Search Options <<", "Suchoptionen <<") : TR("Search Options >>", "Suchoptionen >>"));
	}
	auto setShown = [](FXWindow* w, bool on) { if (on) w->show(); else w->hide(); };
	setShown(dateBox, optDate->getCheck());
	setShown(typeBox, optType->getCheck());
	setShown(sizeBox, optSize->getCheck());
	setShown(advBox, optAdvanced->getCheck());
	optionsBox->recalc();
	body->recalc();
	return 1;
}

long SearchWin::onCmdMode(FXObject*, FXSelector sel, void*) {
	setMode((Mode)(FXSELID(sel) - ID_MODE_FILES));
	return 1;
}

long SearchWin::onUpdMode(FXObject* s, FXSelector sel, void*) {
	bool cur = (int)(FXSELID(sel) - ID_MODE_FILES) == (int)mode;
	s->handle(this, FXSEL(SEL_COMMAND, cur ? ID_DISABLE : ID_ENABLE), NULL);
	return 1;
}

static void openInternetSearch() {
	runDetached("url='https://duckduckgo.com/'; "
	            "x-www-browser \"$url\" 2>/dev/null || firefox-esr \"$url\" 2>/dev/null || "
	            "firefox \"$url\" 2>/dev/null || xdg-open \"$url\"");
}

long SearchWin::onCmdInternet(FXObject*, FXSelector, void*) {
	openInternetSearch();
	return 1;
}

long SearchWin::onCmdGoto(FXObject*, FXSelector, void*) {
	std::string t = trim(address->getText().text());
	if (t.empty() || t == getTitle().text()) return 1;
	if (t[0] == '~') t = homeDir() + t.substr(1);
	struct stat st;
	if (stat(t.c_str(), &st) == 0) {
		if (S_ISDIR(st.st_mode)) runDetached("xfe " + shellQuote(t));
		else runDetached("xdg-open " + shellQuote(t));
	} else if (t.find("://") != std::string::npos || t.compare(0, 4, "www.") == 0) {
		runDetached("xdg-open " + shellQuote(t));
	} else {
		FXMessageBox::error(this, MBOX_OK, getTitle().text(), TR("Cannot find '%s'.", "\"%s\" wurde nicht gefunden."), t.c_str());
	}
	address->setText(getTitle());
	return 1;
}

long SearchWin::onCmdAbout(FXObject*, FXSelector, void*) {
	runDetached("ice2kver");
	return 1;
}

long SearchWin::onKeyPress(FXObject* s, FXSelector sel, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	if (ev->code == KEY_F5) { handle(this, FXSEL(SEL_COMMAND, ID_START), NULL); return 1; }
	if (ev->code == KEY_Escape && running) { handle(this, FXSEL(SEL_COMMAND, ID_STOP), NULL); return 1; }
	if ((ev->state & CONTROLMASK) && (ev->code == KEY_a || ev->code == KEY_A)) {
		if (getFocus() == list) { handle(this, FXSEL(SEL_COMMAND, ID_SELECTALL), NULL); return 1; }
	}
	if (ev->code == KEY_Return && getFocus() == list) { handle(this, FXSEL(SEL_COMMAND, ID_OPEN), NULL); return 1; }
	return FXMainWindow::onKeyPress(s, sel, ptr);
}

void SearchWin::create() {
	FXMainWindow::create();
	searchToggle->setState(TRUE);
	show(PLACEMENT_SCREEN);
	if (mode == MODE_FILES) nameField->setFocus();
	else other1->setFocus();
}

// ---------------------------------------------------------------------------

int main(int argc, char* argv[]) {
	Mode mode = MODE_FILES;
	std::string dir;
	for (int i = 1; i < argc; i++) {
		std::string a = argv[i];
		if (a == "--computers" || a == "-c") mode = MODE_COMPUTERS;
		else if (a == "--printers" || a == "-p") mode = MODE_PRINTERS;
		else if (a == "--people" || a == "-u") mode = MODE_PEOPLE;
		else if (a == "--internet" || a == "-i") { openInternetSearch(); return 0; }
		else if (a == "--help" || a == "-h") {
			printf("%s", TR("Usage: i2ksearch [--computers|--printers|--people|--internet] [FOLDER]\n",
			                "Aufruf: i2ksearch [--computers|--printers|--people|--internet] [ORDNER]\n"));
			return 0;
		} else if (a[0] != '-') {
			char* rp = realpath(a.c_str(), NULL);
			if (rp) { dir = rp; free(rp); }
		}
	}

	FXApp application("Search", "Ice2KProj");
	app = &application;
	application.init(argc, argv);

	icoSearch16 = loadRes(resico_search16);
	icoSearch32 = loadRes(resico_search32);
	icoFolder16 = loadRes(resico_folder16);
	icoDoc16 = loadRes(resico_doc16);
	icoExec16 = loadRes(resico_exec16);
	icoFolder32 = loadRes(resico_folder32);
	icoDoc32 = loadRes(resico_doc32);
	icoExec32 = loadRes(resico_exec32);
	icoBack = loadRes(resico_back16);
	icoForward = loadRes(resico_forward16);
	icoUp = loadRes(resico_up16);
	icoMove = loadRes(resico_move16);
	icoCopy = loadRes(resico_copy16);
	icoDelete = loadRes(resico_delete16);
	icoViews = loadRes(resico_views16);
	icoFind = loadRes(resico_find16);
	icoHardDisk = loadRes(resico_harddisk16);
	icoComputer = loadRes(resico_computer16);
	icoPrinter = loadRes(resico_printer16);
	icoPeople = loadRes(resico_people16);
	icoWeb = loadRes(resico_web16);
	icoMyDocs = loadRes(resico_mydocs16);
	icoDesktop = loadRes(resico_desktop16);
	icoCdrom = loadRes(resico_cdrom16);
	icoHistory = loadRes(resico_history16);
	icoUndo = loadRes(resico_undo16);
	icoUser = loadRes(resico_user16);
	icoClose = loadRes(resico_close8);
	icoWebViewBg = loadRes(resico_webviewbg);
	icoWebViewBg->blend(FXRGB(255, 255, 255));

	new SearchWin(&application, mode, dir);
	application.create();
	// auch die Symbole, die erst später (Moduswechsel, Ergebnisse) gezeigt werden
	FXIcon* all[] = { icoSearch16, icoSearch32, icoFolder16, icoDoc16, icoExec16, icoFolder32, icoDoc32,
		icoExec32, icoBack, icoForward, icoUp, icoMove, icoCopy, icoDelete, icoViews, icoFind, icoHardDisk,
		icoComputer, icoPrinter, icoPeople, icoWeb, icoMyDocs, icoDesktop, icoCdrom, icoHistory, icoUndo,
		icoUser, icoClose, icoWebViewBg };
	for (FXIcon* i : all) i->create();
	return application.run();
}
