// ---------------------------------------------------------------------
// i2kdesk -- Desktopsymbole und Desktop-Kontextmenü wie bei Windows 2000.
//
// Ersetzt idesk. Liest weiterhin ~/.idesktop/*.lnk (idesk-Format, damit
// sessionlang, gendeskicon und bestehende Installationen weiter passen)
// und zusätzlich den Inhalt des Desktop-Ordners (xdg-user-dir DESKTOP).
//
// - Symbole lassen sich markieren: Klick, Strg+Klick, Rahmen aufziehen;
//   markiert = Symbol in der Markierungsfarbe getönt, Beschriftung mit
//   farbigem Hintergrund, Fokusrahmen. Unmarkiert werden lange
//   Beschriftungen nach zwei Zeilen mit "..." gekürzt.
// - Doppelklick/Eingabe öffnet, Ziehen verschiebt (Position wird wie bei
//   idesk in die .lnk-Datei geschrieben), F2 benennt um, Entf löscht.
// - Rechtsklick auf den Hintergrund: Kontextmenü des Originals (Active
//   Desktop, Symbole anordnen, Am Raster ausrichten, Aktualisieren,
//   Einfügen, Verknüpfung einfügen, Neu, Eigenschaften) statt des
//   IceWM-Startmenüs. Rechtsklick auf ein Symbol: Öffnen, Löschen,
//   Umbenennen, Eigenschaften.
//
// Klicks auf den Hintergrund bekommt i2kdesk von IceWM über das
// Proxy-Fenster _WIN_DESKTOP_BUTTON_PROXY (GNOME-WM-Spezifikation): IceWM
// behandelt nur die Maustasten aus UseRootButtons selbst (ice2k: 2 =
// mittlere Taste, Fensterliste) und reicht die übrigen weiter.
// ---------------------------------------------------------------------
#include <fx.h>
#include <fxkeys.h>
#include <FXPNGImage.h>
#include <FXPNGIcon.h>
#include <FXXPMImage.h>
#include <FXGIFImage.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>

#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>

static int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
static const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

// ---------------------------------------------------------------------
// Maße wie beim Original (96 dpi, Standard-Symbolabstand)
// ---------------------------------------------------------------------
static const int ICON = 32;        // Symbolgröße
static const int GAP = 2;          // Abstand Symbol -> Beschriftung
static const int WRAPW = 96;       // max. Breite einer Beschriftungszeile
static const int GRIDX = 75;       // Rasterabstand waagerecht
static const int GRIDY = 75;       // Rasterabstand senkrecht
static const int ORIGIN_CX = 48;   // Mitte der ersten Spalte (Platz für "Verbindung mit dem")
static const int ORIGIN_Y = 2;     // Oberkante der ersten Zeile

static Display* dpy = NULL;
static Window rootWin = 0;

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static std::string homeDir() {
	const char* h = getenv("HOME");
	return h ? h : "/";
}

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::string shellQuote(const std::string& s) {
	std::string r = "'";
	for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
	return r + "'";
}

static bool fileExists(const std::string& p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0;
}

static bool isDir(const std::string& p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static std::string baseName(const std::string& p) {
	size_t s = p.rfind('/');
	return s == std::string::npos ? p : p.substr(s + 1);
}

static std::string readFile(const std::string& p) {
	std::ifstream in(p.c_str());
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

static bool writeFile(const std::string& p, const std::string& content) {
	std::string tmp = p + ".tmp";
	{
		std::ofstream out(tmp.c_str());
		if (!out) return false;
		out << content;
		if (!out) return false;
	}
	return rename(tmp.c_str(), p.c_str()) == 0;
}

static std::string readCmd(const std::string& cmd) {
	std::string out;
	FILE* f = popen(cmd.c_str(), "r");
	if (!f) return out;
	char buf[512];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
	pclose(f);
	return out;
}

// Startet einen Befehl losgelöst (doppelter fork, keine Zombies).
static void spawn(const std::string& cmd) {
	pid_t p = fork();
	if (p == 0) {
		setsid();
		pid_t q = fork();
		if (q == 0) {
			execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (p > 0) waitpid(p, NULL, 0);
}

// Führt einen Befehl aus und wartet (für Papierkorb, Dateioperationen).
static int runWait(const std::string& cmd) {
	pid_t p = fork();
	if (p == 0) {
		execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
		_exit(127);
	}
	if (p < 0) return -1;
	int st = 0;
	waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static std::string cfgDir() { return homeDir() + "/.icewm/cfg/desk"; }

static std::string readCfg(const std::string& name, const std::string& def) {
	std::string v = trim(readFile(cfgDir() + "/" + name));
	return v.empty() ? def : v;
}

static void writeCfg(const std::string& name, const std::string& v) {
	runWait("mkdir -p " + shellQuote(cfgDir()));
	writeFile(cfgDir() + "/" + name, v + "\n");
}

// Symbolthema (SE98) -- bei ice2k-logon liegen die Themen unter
// /usr/share/icons, ~/.icons enthält nur Verweise.
static std::string themeIcon(const std::string& name, int size) {
	static const char* cats[] = { "places", "mimes", "apps", "devices", "status", "actions", "emblems", "categories" };
	std::string bases[] = { homeDir() + "/.icons/SE98", "/usr/share/icons/SE98" };
	char sz[16];
	snprintf(sz, sizeof(sz), "%d", size);
	for (auto& b : bases)
		for (auto c : cats) {
			std::string p = b + "/" + c + "/" + sz + "/" + name + ".png";
			if (fileExists(p)) return p;
		}
	return "";
}

// Bild laden (PNG, XPM, GIF) und auf size x size bringen. Kaputte
// Verweise (z. B. ~/.icewm/icons/desk/*.png, die auf /home/tf zeigen)
// werden über das Ende des Verweisziels im Symbolthema gesucht.
static FXImage* loadImage(FXApp* app, std::string path, int size) {
	if (path.empty()) return NULL;
	if (!fileExists(path)) {
		char buf[1024];
		ssize_t n = readlink(path.c_str(), buf, sizeof(buf) - 1);
		if (n > 0) {
			buf[n] = 0;
			std::string t = buf;
			// .../<kategorie>/<größe>/<name>.png
			size_t a = t.rfind('/');
			size_t b = a == std::string::npos ? a : t.rfind('/', a - 1);
			size_t c = b == std::string::npos ? b : t.rfind('/', b - 1);
			if (c != std::string::npos) {
				std::string tail = t.substr(c);
				for (std::string base : { homeDir() + "/.icons/SE98", std::string("/usr/share/icons/SE98") })
					if (fileExists(base + tail)) { path = base + tail; break; }
			}
		}
		if (!fileExists(path)) return NULL;
	}
	FXImage* img = NULL;
	std::string ext = path.size() > 4 ? path.substr(path.size() - 4) : "";
	for (auto& ch : ext) ch = tolower(ch);
	if (ext == ".png") img = new FXPNGImage(app, NULL, IMAGE_KEEP);
	else if (ext == ".xpm") img = new FXXPMImage(app, NULL, IMAGE_KEEP);
	else if (ext == ".gif") img = new FXGIFImage(app, NULL, IMAGE_KEEP);
	else return NULL;
	FXFileStream fs;
	if (!fs.open(path.c_str(), FXStreamLoad)) { delete img; return NULL; }
	bool ok = img->loadPixels(fs);
	fs.close();
	if (!ok || img->getWidth() <= 0) { delete img; return NULL; }
	if (img->getWidth() != size || img->getHeight() != size) img->scale(size, size, 1);
	return img;
}

static FXIcon* loadThemeIconSized(FXApp* app, const std::string& name, int size) {
	std::string p = themeIcon(name, size);
	if (p.empty()) return NULL;
	FXFileStream fs;
	if (!fs.open(p.c_str(), FXStreamLoad)) return NULL;
	FXPNGIcon* ic = new FXPNGIcon(app, NULL, 0, IMAGE_KEEP);
	if (!ic->loadPixels(fs)) { delete ic; return NULL; }
	return ic;
}
static FXIcon* loadMenuIcon(FXApp* app, const std::string& name) { return loadThemeIconSized(app, name, 16); }

// FOX 1.6 übergibt den Fenstertitel nicht als UTF-8 -- IceWM zeigte bei
// "Löschen ..." nur "L". _NET_WM_NAME selbst setzen.
static void setUtf8Title(FXTopWindow* w, const std::string& title) {
	Atom netName = XInternAtom(dpy, "_NET_WM_NAME", False);
	Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	XChangeProperty(dpy, w->id(), netName, utf8, 8, PropModeReplace, (const unsigned char*)title.c_str(), title.size());
}

static FXColor parseColor(const std::string& s, FXColor def) {
	if (s.size() == 7 && s[0] == '#') {
		unsigned v = strtoul(s.c_str() + 1, NULL, 16);
		return FXRGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
	}
	return def;
}

static FXColor blend(FXColor a, FXColor b, int pct) {
	return FXRGB((FXREDVAL(a) * (100 - pct) + FXREDVAL(b) * pct) / 100,
	             (FXGREENVAL(a) * (100 - pct) + FXGREENVAL(b) * pct) / 100,
	             (FXBLUEVAL(a) * (100 - pct) + FXBLUEVAL(b) * pct) / 100);
}

// ---------------------------------------------------------------------
// .lnk-Dateien (idesk-Format)
// ---------------------------------------------------------------------
struct Lnk {
	std::vector<std::string> lines;
	std::string get(const std::string& key) const {
		for (auto& l : lines) {
			std::string t = trim(l);
			if (t.compare(0, key.size() + 1, key + ":") == 0) return trim(t.substr(key.size() + 1));
		}
		return "";
	}
	bool has(const std::string& key) const {
		for (auto& l : lines) {
			std::string t = trim(l);
			if (t.compare(0, key.size() + 1, key + ":") == 0) return true;
		}
		return false;
	}
	void set(const std::string& key, const std::string& value) {
		for (auto& l : lines) {
			std::string t = trim(l);
			if (t.compare(0, key.size() + 1, key + ":") == 0) {
				size_t ind = l.find_first_not_of(" \t");
				l = l.substr(0, ind == std::string::npos ? 0 : ind) + key + ": " + value;
				return;
			}
		}
		for (size_t i = 0; i < lines.size(); i++)
			if (trim(lines[i]) == "end") { lines.insert(lines.begin() + i, "  " + key + ": " + value); return; }
		lines.push_back("  " + key + ": " + value);
	}
	bool load(const std::string& p) {
		std::ifstream in(p.c_str());
		if (!in) return false;
		std::string l;
		lines.clear();
		while (std::getline(in, l)) lines.push_back(l);
		return true;
	}
	bool save(const std::string& p) const {
		std::string s;
		for (auto& l : lines) s += l + "\n";
		return writeFile(p, s);
	}
};

static std::string expandHome(std::string s) {
	const std::string ph = "REPLACEWITHHOMEFOLDER";
	size_t pos;
	while ((pos = s.find(ph)) != std::string::npos) s.replace(pos, ph.size(), homeDir());
	if (s.compare(0, 2, "~/") == 0) s = homeDir() + s.substr(1);
	return s;
}

// ---------------------------------------------------------------------
// Datenmodell
// ---------------------------------------------------------------------
class IconWin;

struct Item {
	enum Kind { LNK, FILE } kind = LNK;
	std::string id;          // eindeutig: Pfad der .lnk bzw. der Datei
	std::string lnkPath;     // LNK: ~/.idesktop/X.lnk
	std::string contPath;    // LNK: zweite Zeile alter Art (X-2.lnk)
	std::string filePath;    // FILE
	std::string caption;
	std::string iconPath;
	std::string openCmd;
	std::string propsCmd;
	int sysOrder = -1;       // Eigene Dateien, Arbeitsplatz, ... zuerst
	bool deletable = true;
	bool renamable = true;
	bool isTrash = false;
	bool isDirectory = false;
	std::string type;        // für "Nach Typ"
	long long size = 0;
	time_t mtime = 0;
	int cx = -1, iy = -1;    // Mitte der Symbolspalte, Oberkante Symbol
	bool selected = false;
	FXImage* icon = NULL;
	IconWin* win = NULL;
};

// ---------------------------------------------------------------------
// Ein Symbol = ein geformtes Fenster vom Typ _NET_WM_WINDOW_TYPE_DESKTOP
// (IceWM: ohne Rahmen, unterste Ebene, nicht in der Taskleiste).
// ---------------------------------------------------------------------
class Desk;

class IconWin : public FXTopWindow {
	FXDECLARE(IconWin)
protected:
	IconWin() {}
public:
	Desk* desk = NULL;
	Item* item = NULL;
	FXImage* face = NULL;
	int labelX = 0, labelY = 0, labelW = 0, labelH = 0;   // für Umbenennen

	IconWin(FXApp* a, Desk* d, Item* it);
	virtual ~IconWin();
	virtual void create();
	void render(bool focused);

	long onPaint(FXObject*, FXSelector, void*);
	long onLeftPress(FXObject*, FXSelector, void*);
	long onLeftRelease(FXObject*, FXSelector, void*);
	long onMotion(FXObject*, FXSelector, void*);
	long onRightPress(FXObject*, FXSelector, void*);
	long onRightRelease(FXObject*, FXSelector, void*);
	long onKey(FXObject*, FXSelector, void*);
	long onFocusIn(FXObject*, FXSelector, void*);
	long onFocusOut(FXObject*, FXSelector, void*);
};

// ---------------------------------------------------------------------
// Umbenennen direkt an der Beschriftung (wie im Original)
// ---------------------------------------------------------------------
class RenameWin : public FXTopWindow {
	FXDECLARE(RenameWin)
protected:
	RenameWin() {}
public:
	enum { ID_TEXT = FXTopWindow::ID_LAST };
	Desk* desk = NULL;
	Item* item = NULL;
	FXTextField* field = NULL;
	bool done = false;
	RenameWin(FXApp* a, Desk* d, Item* it, int x, int y, int w);
	virtual void create();
	void finish(bool commit);
	long onCommand(FXObject*, FXSelector, void*);
	long onKey(FXObject*, FXSelector, void*);
	long onFocusOut(FXObject*, FXSelector, void*);
};

// ---------------------------------------------------------------------
// Unsichtbares Hauptfenster: Daten, Menüs, Ablauf
// ---------------------------------------------------------------------
class Desk : public FXMainWindow {
	FXDECLARE(Desk)
protected:
	Desk() {}
public:
	enum {
		ID_TIMER = FXMainWindow::ID_LAST, ID_DESKMENU, ID_ICONMENU, ID_STARTRENAME,
		// Desktop-Menü
		ID_AD_CUSTOMIZE, ID_AD_NEWITEM, ID_AD_WEB,
		ID_SORT_NAME, ID_SORT_TYPE, ID_SORT_SIZE, ID_SORT_DATE, ID_AUTOARRANGE,
		ID_LINEUP, ID_REFRESH, ID_PASTE, ID_PASTELINK,
		ID_NEW_FOLDER, ID_NEW_LINK, ID_NEW_BRIEFCASE, ID_NEW_BMP, ID_NEW_WORDPAD, ID_NEW_RTF, ID_NEW_TXT, ID_NEW_WAV,
		ID_PROPERTIES,
		// Symbol-Menü
		ID_OPEN, ID_EMPTYTRASH, ID_DELETE, ID_RENAME, ID_ITEMPROPS,
		ID_LAST
	};

	std::vector<Item*> items;
	std::string idesktopDir, desktopDir;
	FXFont* boldFont = NULL;
	FXColor fontColor = FXRGB(255, 255, 255), shadowColor = FXRGB(21, 21, 21);
	FXColor selBack = FXRGB(10, 36, 106), selFore = FXRGB(255, 255, 255);
	bool shadow = true;
	bool iconsOn = true;
	bool autoArrange = false;
	std::string sortKey = "name";
	Item* focusItem = NULL;
	bool haveFocus = false;
	time_t stampLnk = 0, stampDesk = 0, stampRc = 0;

	// Ziehen
	bool pressed = false, dragging = false, pressSelectOnly = false;
	int pressX = 0, pressY = 0;
	Item* pressItem = NULL;
	std::map<Item*, std::pair<int, int>> dragOrigin;

	// Rahmen aufziehen
	bool banding = false;
	int bandX0 = 0, bandY0 = 0, bandX1 = 0, bandY1 = 0;
	bool bandDrawn = false;
	std::set<Item*> bandBase;
	GC bandGC = 0;

	// Root-Proxy von IceWM
	Window proxy = 0;
	Atom proxyAtom = 0;

	int menuX = 0, menuY = 0;
	Item* renameTarget = NULL;
	RenameWin* renameWin = NULL;

	Desk(FXApp* a);
	virtual ~Desk();
	virtual void create();

	// Laden/Speichern
	void readConfig();
	void reload();
	void loadLnks(std::vector<Item*>& out);
	void loadDesktopFolder(std::vector<Item*>& out);
	void loadPositions(std::map<std::string, std::pair<int, int>>& pos);
	void savePositions();
	void saveItemPos(Item* it);
	time_t dirStamp(const std::string& d);

	// Anordnung
	void workArea(int& x, int& y, int& w, int& h);
	void gridCell(int col, int row, int& cx, int& iy);
	bool cellTaken(int cx, int iy, Item* except);
	void placeFree(Item* it);
	void arrange(const std::string& key);
	void lineUp();
	void clampItem(Item* it);
	void positionWin(Item* it);

	// Auswahl
	void selectOnly(Item* it);
	void setSelected(Item* it, bool on);
	void deselectAll();
	std::vector<Item*> selection();
	void setFocusItem(Item* it);
	void refresh(Item* it);

	// Aktionen
	void openItem(Item* it);
	void deleteItems(std::vector<Item*> sel);
	void startRename(Item* it);
	void commitRename(Item* it, const std::string& text);
	std::string ensureDesktopDir();
	std::string uniqueName(const std::string& dir, const std::string& stem, const std::string& ext);
	void createNew(int which);
	void newShortcut();
	bool askYesNo(const char* title, const std::string& text);
	bool msgBox(const char* title, const std::string& text, const char* iconName, bool yesNo);

	// Ereignisse aus den Symbolfenstern
	void iconPress(Item* it, FXEvent* ev);
	void iconMotion(Item* it, FXEvent* ev);
	void iconRelease(Item* it, FXEvent* ev);
	void iconRightPress(Item* it, FXEvent* ev);
	void iconRightRelease(Item* it, FXEvent* ev);
	bool iconKey(Item* it, FXEvent* ev);

	// Hintergrund (über den Proxy)
	void findProxy();
	bool handleRaw(XEvent& ev);
	void bandStart(int x, int y, unsigned state);
	void bandMotion(int x, int y);
	void bandEnd();
	void drawBand();

	void popupDeskMenu(int x, int y);
	void popupIconMenu(int x, int y);

	long onTimer(FXObject*, FXSelector, void*);
	long onDeskMenu(FXObject*, FXSelector, void*);
	long onIconMenu(FXObject*, FXSelector, void*);
	long onStartRename(FXObject*, FXSelector, void*);
	long onCmd(FXObject*, FXSelector, void*);
	long onUpdCmd(FXObject*, FXSelector, void*);
};

class DeskApp : public FXApp {
public:
	Desk* desk = NULL;
	DeskApp() : FXApp("i2kdesk", "Ice2KProj") {}
	virtual bool dispatchEvent(FXRawEvent& ev) {
		if (desk && desk->handleRaw(ev)) return true;
		return FXApp::dispatchEvent(ev);
	}
};

// ---------------------------------------------------------------------
// IconWin
// ---------------------------------------------------------------------
FXDEFMAP(IconWin) IconWinMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, IconWin::onPaint),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, IconWin::onLeftPress),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, IconWin::onLeftRelease),
	FXMAPFUNC(SEL_MOTION, 0, IconWin::onMotion),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, 0, IconWin::onRightPress),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, 0, IconWin::onRightRelease),
	FXMAPFUNC(SEL_KEYPRESS, 0, IconWin::onKey),
	FXMAPFUNC(SEL_FOCUSIN, 0, IconWin::onFocusIn),
	FXMAPFUNC(SEL_FOCUSOUT, 0, IconWin::onFocusOut),
};
FXIMPLEMENT(IconWin, FXTopWindow, IconWinMap, ARRAYNUMBER(IconWinMap))

IconWin::IconWin(FXApp* a, Desk* d, Item* it)
	: FXTopWindow(a, it->caption.c_str(), NULL, NULL, DECOR_NONE, 0, 0, ICON, ICON, 0,0,0,0, 0,0),
	  desk(d), item(it) {
	flags |= FLAG_ENABLED;
}

IconWin::~IconWin() {
	delete face;
}

void IconWin::create() {
	FXTopWindow::create();
	// Vor dem Anzeigen: Fenstertyp "Desktop" und aus Taskleiste/Pager.
	Atom type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
	Atom desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
	XChangeProperty(dpy, id(), type, XA_ATOM, 32, PropModeReplace, (unsigned char*)&desktop, 1);
	Atom state = XInternAtom(dpy, "_NET_WM_STATE", False);
	Atom states[3] = { XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False),
	                   XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False),
	                   XInternAtom(dpy, "_NET_WM_STATE_STICKY", False) };
	XChangeProperty(dpy, id(), state, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 3);
	render(false);
}

// Zeichnet Symbol + Beschriftung in "face" und setzt die Fensterform.
void IconWin::render(bool focused) {
	FXApp* a = getApp();
	FXFont* font = a->getNormalFont();
	int fh = font->getFontHeight();
	int asc = font->getFontAscent();

	// Zeilen umbrechen (an Leerzeichen; einzelne lange Wörter bleiben ganz)
	std::vector<std::string> words;
	{
		std::istringstream ss(item->caption);
		std::string w;
		while (ss >> w) words.push_back(w);
	}
	std::vector<std::string> lines;
	std::string cur;
	for (auto& w : words) {
		std::string t = cur.empty() ? w : cur + " " + w;
		if (!cur.empty() && font->getTextWidth(t.c_str(), t.size()) > WRAPW) { lines.push_back(cur); cur = w; }
		else cur = t;
	}
	if (!cur.empty()) lines.push_back(cur);
	// Unmarkiert höchstens zwei Zeilen, Rest mit "..."
	if (!item->selected && lines.size() > 2) {
		std::string rest = lines[1];
		for (size_t i = 2; i < lines.size(); i++) rest += " " + lines[i];
		while (!rest.empty() && font->getTextWidth((rest + "...").c_str(), rest.size() + 3) > WRAPW) rest.erase(rest.size() - 1);
		lines.resize(2);
		lines[1] = rest + "...";
	}
	int textW = 0;
	for (auto& l : lines) textW = std::max(textW, (int)font->getTextWidth(l.c_str(), l.size()));
	int lw = lines.empty() ? 0 : textW + 4;
	int lh = lines.empty() ? 0 : (int)lines.size() * fh + 2;
	int w = std::max(ICON, lw) + 1;                 // +1: Schatten
	int h = ICON + (lines.empty() ? 0 : GAP + lh) + 1;
	labelW = lw; labelH = lh;
	labelX = (w - 1 - lw) / 2;
	labelY = ICON + GAP;

	std::vector<FXColor> buf(w * h, 0);
	std::vector<unsigned char> mask(w * h, 0);

	// Symbol
	int ix = (w - 1 - ICON) / 2;
	if (item->icon) {
		for (int y = 0; y < ICON; y++)
			for (int x = 0; x < ICON; x++) {
				FXColor c = item->icon->getPixel(x, y);
				if (FXALPHAVAL(c) < 128) continue;
				FXColor rgb = FXRGB(FXREDVAL(c), FXGREENVAL(c), FXBLUEVAL(c));
				if (item->selected) rgb = blend(rgb, desk->selBack, 50);
				buf[y * w + ix + x] = rgb;
				mask[y * w + ix + x] = 1;
			}
	}

	// Beschriftung: Textmaske offscreen zeichnen und zurücklesen
	if (!lines.empty()) {
		FXImage tmp(a, NULL, IMAGE_KEEP, lw, lh);
		tmp.create();
		{
			FXDCWindow dc(&tmp);
			dc.setForeground(FXRGB(0, 0, 0));
			dc.fillRectangle(0, 0, lw, lh);
			dc.setForeground(FXRGB(255, 255, 255));
			dc.setFont(font);
			for (size_t i = 0; i < lines.size(); i++) {
				int tw = font->getTextWidth(lines[i].c_str(), lines[i].size());
				dc.drawText((lw - tw) / 2, 1 + (int)i * fh + asc, lines[i].c_str(), lines[i].size());
			}
		}
		tmp.restore();
		auto isText = [&](int x, int y) {
			if (x < 0 || y < 0 || x >= lw || y >= lh) return false;
			FXColor c = tmp.getPixel(x, y);
			return (FXREDVAL(c) + FXGREENVAL(c) + FXBLUEVAL(c)) > 3 * 110;
		};
		for (int y = 0; y <= lh; y++)
			for (int x = 0; x <= lw; x++) {
				int px = labelX + x, py = labelY + y;
				if (px >= w || py >= h) continue;
				int k = py * w + px;
				if (item->selected) {
					if (x == lw || y == lh) continue;
					buf[k] = isText(x, y) ? desk->selFore : desk->selBack;
					mask[k] = 1;
				} else if (isText(x, y)) {
					buf[k] = desk->fontColor;
					mask[k] = 1;
				} else if (desk->shadow && isText(x - 1, y - 1)) {
					buf[k] = desk->shadowColor;
					mask[k] = 1;
				}
			}
		// Fokusrahmen (gepunktet) um die Beschriftung
		if (focused) {
			for (int x = 0; x < lw; x++)
				for (int y : { 0, lh - 1 }) {
					if (((x + y) & 1) == 0) continue;
					int k = (labelY + y) * w + labelX + x;
					buf[k] = item->selected ? (~desk->selBack & 0x00ffffff) | 0xff000000 : desk->fontColor;
					mask[k] = 1;
				}
			for (int y = 0; y < lh; y++)
				for (int x : { 0, lw - 1 }) {
					if (((x + y) & 1) == 0) continue;
					int k = (labelY + y) * w + labelX + x;
					buf[k] = item->selected ? (~desk->selBack & 0x00ffffff) | 0xff000000 : desk->fontColor;
					mask[k] = 1;
				}
		}
	}

	for (auto& c : buf) c = FXRGB(FXREDVAL(c), FXGREENVAL(c), FXBLUEVAL(c));
	FXColor* data;
	FXMALLOC(&data, FXColor, w * h);
	memcpy(data, buf.data(), sizeof(FXColor) * w * h);
	delete face;
	face = new FXImage(a, data, IMAGE_OWNED, w, h);
	face->create();

	if (getWidth() != w || getHeight() != h) resize(w, h);

	// Fensterform aus der Maske (Zeilen-Runs)
	std::vector<XRectangle> rects;
	for (int y = 0; y < h; y++) {
		int x = 0;
		while (x < w) {
			while (x < w && !mask[y * w + x]) x++;
			int s = x;
			while (x < w && mask[y * w + x]) x++;
			if (x > s) { XRectangle r; r.x = s; r.y = y; r.width = x - s; r.height = 1; rects.push_back(r); }
		}
	}
	XShapeCombineRectangles(dpy, id(), ShapeBounding, 0, 0, rects.empty() ? NULL : rects.data(), rects.size(), ShapeSet, YXBanded);
	update();
}

long IconWin::onPaint(FXObject*, FXSelector, void* ptr) {
	FXDCWindow dc(this, (FXEvent*)ptr);
	if (face) dc.drawImage(face, 0, 0);
	return 1;
}

long IconWin::onLeftPress(FXObject*, FXSelector, void* ptr) {
	grab();
	desk->iconPress(item, (FXEvent*)ptr);
	return 1;
}
long IconWin::onLeftRelease(FXObject*, FXSelector, void* ptr) {
	ungrab();
	desk->iconRelease(item, (FXEvent*)ptr);
	return 1;
}
long IconWin::onMotion(FXObject*, FXSelector, void* ptr) {
	desk->iconMotion(item, (FXEvent*)ptr);
	return 1;
}
long IconWin::onRightPress(FXObject*, FXSelector, void* ptr) {
	desk->iconRightPress(item, (FXEvent*)ptr);
	return 1;
}
long IconWin::onRightRelease(FXObject*, FXSelector, void* ptr) {
	desk->iconRightRelease(item, (FXEvent*)ptr);
	return 1;
}
long IconWin::onKey(FXObject* s, FXSelector sel, void* ptr) {
	if (desk->iconKey(item, (FXEvent*)ptr)) return 1;
	return FXTopWindow::onKeyPress(s, sel, ptr);
}
long IconWin::onFocusIn(FXObject* s, FXSelector sel, void* ptr) {
	FXTopWindow::onFocusIn(s, sel, ptr);
	desk->haveFocus = true;
	if (!desk->focusItem) desk->focusItem = item;
	desk->refresh(desk->focusItem);
	return 1;
}
long IconWin::onFocusOut(FXObject* s, FXSelector sel, void* ptr) {
	FXTopWindow::onFocusOut(s, sel, ptr);
	desk->haveFocus = false;
	if (desk->focusItem) desk->refresh(desk->focusItem);
	return 1;
}

// ---------------------------------------------------------------------
// RenameWin
// ---------------------------------------------------------------------
FXDEFMAP(RenameWin) RenameWinMap[] = {
	FXMAPFUNC(SEL_COMMAND, RenameWin::ID_TEXT, RenameWin::onCommand),
	FXMAPFUNC(SEL_KEYPRESS, 0, RenameWin::onKey),
	FXMAPFUNC(SEL_FOCUSOUT, 0, RenameWin::onFocusOut),
};
FXIMPLEMENT(RenameWin, FXTopWindow, RenameWinMap, ARRAYNUMBER(RenameWinMap))

RenameWin::RenameWin(FXApp* a, Desk* d, Item* it, int x, int y, int w)
	: FXTopWindow(a, "", NULL, NULL, DECOR_NONE, x, y, w, 0, 0,0,0,0, 0,0), desk(d), item(it) {
	FXHorizontalFrame* f = new FXHorizontalFrame(this, FRAME_LINE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	f->setBorderColor(FXRGB(0, 0, 0));
	field = new FXTextField(f, 10, this, ID_TEXT, TEXTFIELD_ENTER_ONLY | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 1,1,0,0);
	std::string t = item->kind == Item::FILE ? baseName(item->filePath) : item->caption;
	field->setText(t.c_str());
}

void RenameWin::create() {
	FXTopWindow::create();
	Atom state = XInternAtom(dpy, "_NET_WM_STATE", False);
	Atom states[2] = { XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False),
	                   XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False) };
	XChangeProperty(dpy, id(), state, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 2);
}

void RenameWin::finish(bool commit) {
	if (done) return;
	done = true;
	std::string t = field->getText().text();
	hide();
	desk->renameWin = NULL;
	if (commit) desk->commitRename(item, t);
	getApp()->addChore(this, FXTopWindow::ID_DELETE);
}

long RenameWin::onCommand(FXObject*, FXSelector, void*) { finish(true); return 1; }
long RenameWin::onKey(FXObject* s, FXSelector sel, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	if (ev->code == KEY_Escape) { finish(false); return 1; }
	return FXTopWindow::onKeyPress(s, sel, ptr);
}
long RenameWin::onFocusOut(FXObject* s, FXSelector sel, void* ptr) {
	FXTopWindow::onFocusOut(s, sel, ptr);
	finish(true);
	return 1;
}

// ---------------------------------------------------------------------
// Desk
// ---------------------------------------------------------------------
FXDEFMAP(Desk) DeskMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, Desk::ID_TIMER, Desk::onTimer),
	FXMAPFUNC(SEL_TIMEOUT, Desk::ID_DESKMENU, Desk::onDeskMenu),
	FXMAPFUNC(SEL_TIMEOUT, Desk::ID_ICONMENU, Desk::onIconMenu),
	FXMAPFUNC(SEL_TIMEOUT, Desk::ID_STARTRENAME, Desk::onStartRename),
	FXMAPFUNCS(SEL_COMMAND, Desk::ID_AD_CUSTOMIZE, Desk::ID_ITEMPROPS, Desk::onCmd),
	FXMAPFUNCS(SEL_UPDATE, Desk::ID_AD_CUSTOMIZE, Desk::ID_ITEMPROPS, Desk::onUpdCmd),
};
FXIMPLEMENT(Desk, FXMainWindow, DeskMap, ARRAYNUMBER(DeskMap))

Desk::Desk(FXApp* a) : FXMainWindow(a, "i2kdesk", NULL, NULL, DECOR_NONE, 0, 0, 1, 1) {
	idesktopDir = homeDir() + "/.idesktop";
	FXFont* nf = a->getNormalFont();
	boldFont = new FXFont(a, nf->getName(), nf->getSize() / 10, FXFont::Bold);
	selBack = a->getSelbackColor();
	selFore = a->getSelforeColor();
}

Desk::~Desk() {
	for (auto it : items) { delete it->win; delete it->icon; delete it; }
	delete boldFont;
}

void Desk::create() {
	FXMainWindow::create();
	boldFont->create();
	XGCValues gv;
	gv.function = GXxor;
	gv.foreground = WhitePixel(dpy, DefaultScreen(dpy)) ^ BlackPixel(dpy, DefaultScreen(dpy));
	gv.line_style = LineOnOffDash;
	gv.subwindow_mode = ClipByChildren;
	bandGC = XCreateGC(dpy, rootWin, GCFunction | GCForeground | GCLineStyle | GCSubwindowMode, &gv);
	char dash[2] = { 1, 1 };
	XSetDashes(dpy, bandGC, 0, dash, 2);

	// Änderungen am Root-Fenster (Proxy neu nach "icewm -r") mitbekommen,
	// ohne die Ereignismaske anderer Teile zu überschreiben.
	XWindowAttributes wa;
	XGetWindowAttributes(dpy, rootWin, &wa);
	XSelectInput(dpy, rootWin, wa.your_event_mask | PropertyChangeMask);
	proxyAtom = XInternAtom(dpy, "_WIN_DESKTOP_BUTTON_PROXY", False);
	findProxy();

	reload();
	getApp()->addTimeout(this, ID_TIMER, 2000);
}

void Desk::findProxy() {
	proxy = 0;
	Atom type; int fmt; unsigned long n, after; unsigned char* data = NULL;
	if (XGetWindowProperty(dpy, rootWin, proxyAtom, 0, 1, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success && data) {
		if (n == 1 && fmt == 32) proxy = (Window)((unsigned long*)data)[0];
		XFree(data);
	}
	if (!proxy) {
		// Ältere IceWM ohne die Eigenschaft: Fenster "IceRootProxy" suchen.
		Window r, p, *kids = NULL; unsigned nk = 0;
		if (XQueryTree(dpy, rootWin, &r, &p, &kids, &nk)) {
			for (unsigned i = 0; i < nk && !proxy; i++) {
				char* name = NULL;
				if (XFetchName(dpy, kids[i], &name) && name) {
					if (strcmp(name, "IceRootProxy") == 0) proxy = kids[i];
					XFree(name);
				}
			}
			if (kids) XFree(kids);
		}
	}
	if (proxy) XSelectInput(dpy, proxy, SubstructureNotifyMask);
}

// Rohe X-Ereignisse: weitergereichte Hintergrundklicks, Rahmenauswahl.
bool Desk::handleRaw(XEvent& ev) {
	if (ev.type == PropertyNotify && ev.xproperty.window == rootWin && ev.xproperty.atom == proxyAtom) {
		findProxy();
		return false;
	}
	if (banding) {
		if (ev.type == MotionNotify) {
			XEvent e = ev;
			while (XCheckTypedEvent(dpy, MotionNotify, &e)) {}
			bandMotion(e.xmotion.x_root, e.xmotion.y_root);
			return true;
		}
		if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
			bandMotion(ev.xbutton.x_root, ev.xbutton.y_root);
			bandEnd();
			return true;
		}
	}
	if ((ev.type == ButtonPress || ev.type == ButtonRelease) && ev.xbutton.send_event && ev.xbutton.window == rootWin) {
		XButtonEvent& b = ev.xbutton;
		if (renameWin) renameWin->finish(true);
		if (ev.type == ButtonPress && b.button == Button1) {
			bandStart(b.x_root, b.y_root, b.state);
		} else if (ev.type == ButtonPress && b.button == Button3) {
			if (!(b.state & ControlMask)) deselectAll();
		} else if (ev.type == ButtonRelease && b.button == Button3) {
			menuX = b.x_root; menuY = b.y_root;
			getApp()->addTimeout(this, ID_DESKMENU, 0);
		}
		return true;
	}
	return false;
}

void Desk::drawBand() {
	int x = std::min(bandX0, bandX1), y = std::min(bandY0, bandY1);
	int w = abs(bandX1 - bandX0), h = abs(bandY1 - bandY0);
	XDrawRectangle(dpy, rootWin, bandGC, x, y, w, h);
}

void Desk::bandStart(int x, int y, unsigned state) {
	if (!(state & ControlMask)) deselectAll();
	bandBase.clear();
	for (auto it : items) if (it->selected) bandBase.insert(it);
	bandX0 = bandX1 = x; bandY0 = bandY1 = y;
	bandDrawn = false;
	int rc = GrabNotViewable;
	for (int i = 0; i < 5 && rc != GrabSuccess; i++) {
		rc = XGrabPointer(dpy, rootWin, False, PointerMotionMask | ButtonReleaseMask,
		                  GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
		if (rc != GrabSuccess) usleep(10000);
	}
	banding = (rc == GrabSuccess);
}

void Desk::bandMotion(int x, int y) {
	if (bandDrawn) drawBand();
	bandX1 = x; bandY1 = y;
	int bx0 = std::min(bandX0, bandX1), by0 = std::min(bandY0, bandY1);
	int bx1 = std::max(bandX0, bandX1), by1 = std::max(bandY0, bandY1);
	for (auto it : items) {
		if (!it->win || !it->win->shown()) continue;
		int wx = it->win->getX(), wy = it->win->getY();
		// Treffer: Symbol oder Beschriftung schneidet den Rahmen
		int ix0 = it->cx - ICON / 2, iy0 = it->iy;
		bool hitIcon = !(ix0 + ICON < bx0 || ix0 > bx1 || iy0 + ICON < by0 || iy0 > by1);
		int lx0 = wx + it->win->labelX, ly0 = wy + it->win->labelY;
		bool hitLabel = it->win->labelW > 0 &&
			!(lx0 + it->win->labelW < bx0 || lx0 > bx1 || ly0 + it->win->labelH < by0 || ly0 > by1);
		bool hit = (hitIcon || hitLabel) && (bx1 - bx0 > 1 || by1 - by0 > 1);
		bool want = bandBase.count(it) ? !hit : hit;
		if (want != it->selected) { setSelected(it, want); if (want) focusItem = it; }
	}
	XFlush(dpy);
	drawBand();
	bandDrawn = true;
}

void Desk::bandEnd() {
	if (bandDrawn) drawBand();
	bandDrawn = false;
	banding = false;
	XUngrabPointer(dpy, CurrentTime);
	XFlush(dpy);
}

// --- Konfiguration ----------------------------------------------------
void Desk::readConfig() {
	std::string rc = readFile(homeDir() + "/.ideskrc");
	std::istringstream ss(rc);
	std::string l;
	while (std::getline(ss, l)) {
		std::string t = trim(l);
		size_t c = t.find(':');
		if (c == std::string::npos) continue;
		std::string k = trim(t.substr(0, c)), v = trim(t.substr(c + 1));
		if (k == "FontColor") fontColor = parseColor(v, fontColor);
		else if (k == "ShadowColor") shadowColor = parseColor(v, shadowColor);
		else if (k == "Shadow") shadow = (v == "true" || v == "1");
	}
	iconsOn = readCfg("deskiconson", "1") != "0";
	autoArrange = readCfg("autoarrange", "0") == "1";
	sortKey = readCfg("sortkey", "name");
}

time_t Desk::dirStamp(const std::string& d) {
	struct stat st;
	time_t t = 0;
	if (stat(d.c_str(), &st) == 0) t = st.st_mtime;
	// Inhalt geänderter .lnk-Dateien (sessionlang) ändert die Verzeichniszeit nicht
	DIR* dir = opendir(d.c_str());
	if (dir) {
		while (dirent* e = readdir(dir)) {
			std::string n = e->d_name;
			if (n.size() > 4 && n.substr(n.size() - 4) == ".lnk" && stat((d + "/" + n).c_str(), &st) == 0)
				t = std::max(t, st.st_mtime);
		}
		closedir(dir);
	}
	return t;
}

void Desk::loadLnks(std::vector<Item*>& out) {
	DIR* d = opendir(idesktopDir.c_str());
	if (!d) return;
	std::vector<std::string> names;
	while (dirent* e = readdir(d)) {
		std::string n = e->d_name;
		if (n.size() > 4 && n.substr(n.size() - 4) == ".lnk") names.push_back(n);
	}
	closedir(d);
	std::sort(names.begin(), names.end());
	std::set<std::string> nameSet(names.begin(), names.end());

	static const char* sysNames[] = { "MyDocuments.lnk", "MyComputer.lnk", "MyNetworkPlaces.lnk", "RecycleBin.lnk" };
	for (auto& n : names) {
		Lnk l;
		std::string path = idesktopDir + "/" + n;
		if (!l.load(path)) continue;
		std::string icon = expandHome(l.get("Icon"));
		bool blank = baseName(icon) == "blank.xpm";
		// "X-2.lnk" mit leerem Bild = zweite Beschriftungszeile alter Art
		// (idesk konnte nicht umbrechen) -- wird an X.lnk angehängt.
		std::string stem = n.substr(0, n.size() - 4);
		if (blank) continue;
		Item* it = new Item;
		it->kind = Item::LNK;
		it->id = path;
		it->lnkPath = path;
		it->caption = l.has("Caption") ? l.get("Caption") : "";
		it->iconPath = icon;
		it->openCmd = expandHome(l.get("Command[0]"));
		it->propsCmd = expandHome(l.get("Properties"));
		std::string cont = stem + "-2.lnk";
		if (nameSet.count(cont)) {
			Lnk c;
			if (c.load(idesktopDir + "/" + cont) && baseName(c.get("Icon")) == "blank.xpm") {
				it->contPath = idesktopDir + "/" + cont;
				std::string cc = c.has("Caption") ? c.get("Caption") : "";
				if (!cc.empty()) it->caption += (it->caption.empty() ? "" : " ") + cc;
				if (it->openCmd.empty()) it->openCmd = expandHome(c.get("Command[0]"));
			}
		}
		for (int i = 0; i < 4; i++) if (n == sysNames[i]) it->sysOrder = i;
		if (it->sysOrder >= 0) it->deletable = false;
		if (n == "MyComputer.lnk" && it->propsCmd.empty()) it->propsCmd = "sysdm.cpi";
		if (n == "MyNetworkPlaces.lnk" && it->propsCmd.empty()) it->propsCmd = "ncpa.cpi";
		if (n == "RecycleBin.lnk") {
			it->isTrash = true;
			// leer/voll wie im Original
			std::string tf = homeDir() + "/.local/share/Trash/files";
			bool full = false;
			DIR* td = opendir(tf.c_str());
			if (td) {
				while (dirent* e = readdir(td)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { full = true; break; }
				closedir(td);
			}
			std::string dir = it->iconPath.substr(0, it->iconPath.rfind('/') + 1);
			std::string b = baseName(it->iconPath);
			if (b == "recyclef.png" || b == "recyclee.png") it->iconPath = dir + (full ? "recyclef.png" : "recyclee.png");
		}
		it->type = TR("Shortcut", "Verknüpfung");
		struct stat st;
		if (stat(path.c_str(), &st) == 0) { it->size = st.st_size; it->mtime = st.st_mtime; }
		std::string xs = l.get("X"), ys = l.get("Y");
		if (!xs.empty() && !ys.empty()) { it->cx = atoi(xs.c_str()) + ICON / 2; it->iy = atoi(ys.c_str()); }
		out.push_back(it);
	}
}

// Desktop-Ordner wie unter Windows ("Desktop" im Benutzerprofil).
std::string Desk::ensureDesktopDir() {
	if (!desktopDir.empty()) {
		if (!isDir(desktopDir)) runWait("mkdir -p " + shellQuote(desktopDir));
		return desktopDir;
	}
	std::string d = homeDir() + "/Desktop";
	runWait("mkdir -p " + shellQuote(d));
	desktopDir = d;
	return d;
}

static std::string desktopFileField(const std::string& content, const std::string& key) {
	std::istringstream ss(content);
	std::string l, loc = german ? key + "[de]=" : "";
	std::string plain;
	bool inEntry = false;
	while (std::getline(ss, l)) {
		std::string t = trim(l);
		if (!t.empty() && t[0] == '[') { inEntry = (t == "[Desktop Entry]"); continue; }
		if (!inEntry) continue;
		if (!loc.empty() && t.compare(0, loc.size(), loc) == 0) return t.substr(loc.size());
		if (t.compare(0, key.size() + 1, key + "=") == 0) plain = t.substr(key.size() + 1);
	}
	return plain;
}

void Desk::loadDesktopFolder(std::vector<Item*>& out) {
	std::string d = trim(readCmd("xdg-user-dir DESKTOP 2>/dev/null"));
	std::string home = homeDir();
	while (d.size() > 1 && d.back() == '/') d.pop_back();
	// Ohne eingerichteten Desktop-Ordner liefert xdg-user-dir das
	// Basisverzeichnis -- das zeigen wir nicht auf dem Desktop.
	if (d.empty() || d == home) d = home + "/Desktop";
	desktopDir = d;
	DIR* dir = opendir(d.c_str());
	if (!dir) return;
	while (dirent* e = readdir(dir)) {
		std::string n = e->d_name;
		if (n.empty() || n[0] == '.') continue;
		std::string p = d + "/" + n;
		struct stat st;
		if (stat(p.c_str(), &st) != 0) continue;
		Item* it = new Item;
		it->kind = Item::FILE;
		it->id = p;
		it->filePath = p;
		it->caption = n;
		it->size = st.st_size;
		it->mtime = st.st_mtime;
		it->isDirectory = S_ISDIR(st.st_mode);
		std::string ext;
		size_t dot = n.rfind('.');
		if (dot != std::string::npos && dot > 0) ext = n.substr(dot + 1);
		for (auto& c : ext) c = tolower(c);
		std::string icon;
		if (it->isDirectory) {
			icon = "folder";
			it->type = TR("File Folder", "Dateiordner");
			it->openCmd = "xfe " + shellQuote(p);
		} else if (ext == "desktop") {
			std::string c = readFile(p);
			std::string name = desktopFileField(c, "Name");
			if (!name.empty()) it->caption = name;
			icon = desktopFileField(c, "Icon");
			std::string exec = desktopFileField(c, "Exec");
			// Platzhalter (%f, %U ...) entfernen
			std::string clean;
			for (size_t i = 0; i < exec.size(); i++) {
				if (exec[i] == '%' && i + 1 < exec.size()) { i++; continue; }
				clean += exec[i];
			}
			it->openCmd = trim(clean);
			it->type = TR("Shortcut", "Verknüpfung");
		} else {
			static const std::map<std::string, std::pair<std::string, std::string>> types = {
				{ "txt", { "text-plain", "Textdatei" } },
				{ "log", { "text-plain", "Textdatei" } },
				{ "bmp", { "image-bmp", "Bitmap" } },
				{ "png", { "image-png", "PNG-Bild" } },
				{ "jpg", { "image-x-generic", "JPEG-Bild" } },
				{ "gif", { "image-x-generic", "GIF-Bild" } },
				{ "rtf", { "application-rtf", "RTF-Dokument" } },
				{ "doc", { "application-msword", "WordPad-Dokument" } },
				{ "wav", { "audio-x-wav", "Wavesound" } },
				{ "mp3", { "audio-x-generic", "MP3-Audio" } },
				{ "pdf", { "application-pdf", "PDF-Dokument" } },
				{ "zip", { "package-x-generic", "ZIP-Archiv" } },
				{ "mp4", { "video-x-generic", "Video" } },
			};
			auto f = types.find(ext);
			if (f != types.end()) { icon = f->second.first; it->type = f->second.second; }
			else if (st.st_mode & S_IXUSR) { icon = "application-x-executable"; it->type = TR("Application", "Anwendung"); }
			else { icon = "unknown"; it->type = ext.empty() ? TR("File", "Datei") : ext + "-Datei"; }
			it->openCmd = "xdg-open " + shellQuote(p);
		}
		if (!icon.empty() && icon[0] == '/') it->iconPath = icon;
		else {
			it->iconPath = themeIcon(icon, 32);
			if (it->iconPath.empty()) it->iconPath = themeIcon("unknown", 32);
		}
		out.push_back(it);
	}
	closedir(dir);
}

void Desk::loadPositions(std::map<std::string, std::pair<int, int>>& pos) {
	std::istringstream ss(readFile(cfgDir() + "/positions"));
	std::string l;
	while (std::getline(ss, l)) {
		size_t a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
		if (b == std::string::npos) continue;
		pos[l.substr(0, a)] = std::make_pair(atoi(l.substr(a + 1, b - a - 1).c_str()), atoi(l.substr(b + 1).c_str()));
	}
}

void Desk::savePositions() {
	std::string s;
	for (auto it : items)
		if (it->kind == Item::FILE) {
			char buf[64];
			snprintf(buf, sizeof(buf), "\t%d\t%d\n", it->cx, it->iy);
			s += baseName(it->filePath) + buf;
		}
	runWait("mkdir -p " + shellQuote(cfgDir()));
	writeFile(cfgDir() + "/positions", s);
}

void Desk::saveItemPos(Item* it) {
	if (it->kind == Item::LNK) {
		Lnk l;
		if (!l.load(it->lnkPath)) return;
		l.set("X", std::to_string(it->cx - ICON / 2));
		l.set("Y", std::to_string(it->iy));
		l.save(it->lnkPath);
	}
}

void Desk::reload() {
	readConfig();
	std::map<std::string, bool> wasSelected;
	std::string focusId = focusItem ? focusItem->id : "";
	for (auto it : items) {
		wasSelected[it->id] = it->selected;
		if (it->win) { it->win->hide(); delete it->win; }
		delete it->icon;
		delete it;
	}
	items.clear();
	focusItem = NULL;
	pressItem = NULL;
	dragging = pressed = false;

	std::vector<Item*> loaded;
	loadLnks(loaded);
	loadDesktopFolder(loaded);
	std::map<std::string, std::pair<int, int>> pos;
	loadPositions(pos);
	for (auto it : loaded) {
		if (it->kind == Item::FILE) {
			auto p = pos.find(baseName(it->filePath));
			if (p != pos.end()) { it->cx = p->second.first; it->iy = p->second.second; }
		}
		it->selected = wasSelected.count(it->id) && wasSelected[it->id];
		if (it->id == focusId) focusItem = it;
		it->icon = loadImage(getApp(), it->iconPath, ICON);
		items.push_back(it);
	}
	stampLnk = dirStamp(idesktopDir);
	stampDesk = dirStamp(desktopDir);
	{
		struct stat st;
		stampRc = stat((homeDir() + "/.ideskrc").c_str(), &st) == 0 ? st.st_mtime : 0;
	}

	// Ohne Position: freie Rasterzelle
	for (auto it : items) if (it->cx < 0 || it->iy < 0) placeFree(it);
	// Erste Spalte einheitlich: alte idesk-Positionen (X: 21) liegen so weit
	// links, dass breite Beschriftungen nicht mehr passen und einzelne
	// Symbole aus der Reihe rutschten.
	{
		int ax, ay, aw, ah;
		workArea(ax, ay, aw, ah);
		for (auto it : items) if (it->cx < ax + ORIGIN_CX) it->cx = ax + ORIGIN_CX;
	}
	if (autoArrange) arrange(sortKey);

	if (!iconsOn) return;
	for (auto it : items) {
		it->win = new IconWin(getApp(), this, it);
		it->win->create();
		clampItem(it);
		positionWin(it);
		it->win->show();
	}
}

// --- Anordnung ----------------------------------------------------------
void Desk::workArea(int& x, int& y, int& w, int& h) {
	x = 0; y = 0;
	w = DisplayWidth(dpy, DefaultScreen(dpy));
	h = DisplayHeight(dpy, DefaultScreen(dpy));
	Atom a = XInternAtom(dpy, "_NET_WORKAREA", True);
	if (a == None) return;
	Atom type; int fmt; unsigned long n, after; unsigned char* data = NULL;
	if (XGetWindowProperty(dpy, rootWin, a, 0, 4, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success && data) {
		if (n >= 4 && fmt == 32) {
			long* v = (long*)data;
			x = v[0]; y = v[1]; w = v[2]; h = v[3];
		}
		XFree(data);
	}
}

void Desk::gridCell(int col, int row, int& cx, int& iy) {
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	cx = ax + ORIGIN_CX + col * GRIDX;
	iy = ay + ORIGIN_Y + row * GRIDY;
}

bool Desk::cellTaken(int cx, int iy, Item* except) {
	for (auto it : items)
		if (it != except && it->cx >= 0 && abs(it->cx - cx) < GRIDX / 2 && abs(it->iy - iy) < GRIDY / 2) return true;
	return false;
}

void Desk::placeFree(Item* it) {
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	int rows = std::max(1, (ah - ORIGIN_Y - ICON) / GRIDY + 1);
	for (int col = 0; col < 100; col++)
		for (int row = 0; row < rows; row++) {
			int cx, iy;
			gridCell(col, row, cx, iy);
			if (!cellTaken(cx, iy, it)) { it->cx = cx; it->iy = iy; return; }
		}
	gridCell(0, 0, it->cx, it->iy);
}

// Windows ordnet spaltenweise von oben links; die Systemsymbole
// (Eigene Dateien, Arbeitsplatz, Netzwerkumgebung, Papierkorb) bleiben
// in ihrer Reihenfolge vorn, der Rest nach dem gewählten Schlüssel.
void Desk::arrange(const std::string& key) {
	std::vector<Item*> order = items;
	auto lower = [](std::string s) { for (auto& c : s) c = tolower(c); return s; };
	std::stable_sort(order.begin(), order.end(), [&](Item* a, Item* b) {
		if ((a->sysOrder >= 0) != (b->sysOrder >= 0)) return a->sysOrder >= 0;
		if (a->sysOrder >= 0) return a->sysOrder < b->sysOrder;
		if (a->isDirectory != b->isDirectory) return a->isDirectory;
		if (key == "type" && a->type != b->type) return lower(a->type) < lower(b->type);
		if (key == "size" && a->size != b->size) return a->size < b->size;
		if (key == "date" && a->mtime != b->mtime) return a->mtime > b->mtime;
		return lower(a->caption) < lower(b->caption);
	});
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	int rows = std::max(1, (ah - ORIGIN_Y - ICON) / GRIDY + 1);
	for (size_t i = 0; i < order.size(); i++) {
		gridCell(i / rows, i % rows, order[i]->cx, order[i]->iy);
		if (order[i]->win) positionWin(order[i]);
		saveItemPos(order[i]);
	}
	savePositions();
}

void Desk::lineUp() {
	// Jedes Symbol in die nächstgelegene freie Rasterzelle
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	std::vector<Item*> order = items;
	std::sort(order.begin(), order.end(), [](Item* a, Item* b) { return a->cx != b->cx ? a->cx < b->cx : a->iy < b->iy; });
	for (auto it : order) it->cx = -1000 - it->cx, it->iy = -1000 - it->iy;   // vorübergehend "frei"
	for (auto it : order) {
		int ox = -1000 - it->cx, oy = -1000 - it->iy;
		int bestD = 1 << 30, bx = 0, by = 0;
		for (int col = 0; col < 40; col++)
			for (int row = 0; row < 40; row++) {
				int cx, iy;
				gridCell(col, row, cx, iy);
				if (iy + ICON > ay + ah) break;
				if (cellTaken(cx, iy, it)) continue;
				int d = (cx - ox) * (cx - ox) + (iy - oy) * (iy - oy);
				if (d < bestD) { bestD = d; bx = cx; by = iy; }
			}
		it->cx = bx; it->iy = by;
		if (it->win) positionWin(it);
		saveItemPos(it);
	}
	savePositions();
}

void Desk::clampItem(Item* it) {
	if (!it->win) return;
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	int w = it->win->getWidth();
	int h = it->win->getHeight();
	if (it->cx - w / 2 < ax) it->cx = ax + w / 2;
	if (it->cx + (w + 1) / 2 > ax + aw) it->cx = ax + aw - (w + 1) / 2;
	if (it->iy < ay) it->iy = ay;
	if (it->iy + h > ay + ah) it->iy = std::max(ay, ay + ah - h);
}

void Desk::positionWin(Item* it) {
	if (!it->win) return;
	int w = it->win->getWidth();
	it->win->move(it->cx - (w - 1) / 2, it->iy);
}

// --- Auswahl ------------------------------------------------------------
void Desk::refresh(Item* it) {
	if (!it || !it->win) return;
	int oldW = it->win->getWidth();
	it->win->render(haveFocus && it == focusItem);
	if (it->win->getWidth() != oldW) positionWin(it);
}

void Desk::setSelected(Item* it, bool on) {
	if (it->selected == on) return;
	it->selected = on;
	refresh(it);
}

void Desk::deselectAll() {
	for (auto it : items) setSelected(it, false);
}

void Desk::selectOnly(Item* sel) {
	for (auto it : items) if (it != sel) setSelected(it, false);
	if (sel) setSelected(sel, true);
}

std::vector<Item*> Desk::selection() {
	std::vector<Item*> v;
	for (auto it : items) if (it->selected) v.push_back(it);
	return v;
}

void Desk::setFocusItem(Item* it) {
	Item* old = focusItem;
	focusItem = it;
	if (old && old != it) refresh(old);
	if (it) {
		refresh(it);
		if (it->win) it->win->setFocus();
	}
}

// --- Ereignisse der Symbole ---------------------------------------------
void Desk::iconPress(Item* it, FXEvent* ev) {
	if (renameWin) renameWin->finish(true);
	if (ev->click_count >= 2) {
		pressed = false;
		openItem(it);
		return;
	}
	pressed = true;
	dragging = false;
	pressItem = it;
	pressX = ev->root_x; pressY = ev->root_y;
	pressSelectOnly = false;
	if (ev->state & CONTROLMASK) {
		setSelected(it, !it->selected);
	} else if (!it->selected) {
		selectOnly(it);
	} else {
		// Schon markiert: erst beim Loslassen (ohne Ziehen) allein markieren
		pressSelectOnly = true;
	}
	setFocusItem(it);
}

void Desk::iconMotion(Item* it, FXEvent* ev) {
	if (!pressed) return;
	int dx = ev->root_x - pressX, dy = ev->root_y - pressY;
	if (!dragging) {
		if (abs(dx) < 4 && abs(dy) < 4) return;
		if (!it->selected) return;
		dragging = true;
		dragOrigin.clear();
		for (auto s : selection()) dragOrigin[s] = std::make_pair(s->cx, s->iy);
	}
	for (auto& o : dragOrigin) {
		o.first->cx = o.second.first + dx;
		o.first->iy = o.second.second + dy;
		positionWin(o.first);
	}
}

void Desk::iconRelease(Item* it, FXEvent*) {
	if (!pressed) return;
	pressed = false;
	if (dragging) {
		dragging = false;
		for (auto& o : dragOrigin) { clampItem(o.first); positionWin(o.first); }
		if (autoArrange) arrange(sortKey);
		else {
			for (auto& o : dragOrigin) saveItemPos(o.first);
			savePositions();
		}
		stampLnk = dirStamp(idesktopDir);
		dragOrigin.clear();
		return;
	}
	if (pressSelectOnly) selectOnly(it);
}

void Desk::iconRightPress(Item* it, FXEvent*) {
	if (renameWin) renameWin->finish(true);
	if (!it->selected) selectOnly(it);
	setFocusItem(it);
}

void Desk::iconRightRelease(Item*, FXEvent* ev) {
	menuX = ev->root_x; menuY = ev->root_y;
	getApp()->addTimeout(this, ID_ICONMENU, 0);
}

bool Desk::iconKey(Item* it, FXEvent* ev) {
	Item* cur = focusItem ? focusItem : it;
	switch (ev->code) {
	case KEY_Return:
	case KEY_KP_Enter:
		for (auto s : selection()) openItem(s);
		return true;
	case KEY_Delete:
	case KEY_KP_Delete:
		deleteItems(selection());
		return true;
	case KEY_F2:
		if (cur) startRename(cur);
		return true;
	case KEY_F5:
		reload();
		return true;
	case KEY_Menu:
		if (cur && cur->win) { menuX = cur->win->getX() + cur->win->getWidth() / 2; menuY = cur->win->getY() + ICON; }
		getApp()->addTimeout(this, ID_ICONMENU, 0);
		return true;
	case KEY_F10:
		if (ev->state & SHIFTMASK) {
			if (cur && cur->win) { menuX = cur->win->getX() + cur->win->getWidth() / 2; menuY = cur->win->getY() + ICON; }
			getApp()->addTimeout(this, ID_ICONMENU, 0);
			return true;
		}
		return false;
	case KEY_a:
	case KEY_A:
		if (ev->state & CONTROLMASK) { for (auto i : items) setSelected(i, true); return true; }
		return false;
	case KEY_Left: case KEY_Right: case KEY_Up: case KEY_Down: {
		if (!cur) return true;
		int dxs = ev->code == KEY_Left ? -1 : ev->code == KEY_Right ? 1 : 0;
		int dys = ev->code == KEY_Up ? -1 : ev->code == KEY_Down ? 1 : 0;
		Item* best = NULL;
		long bestD = 1L << 40;
		for (auto o : items) {
			if (o == cur) continue;
			int dx = o->cx - cur->cx, dy = o->iy - cur->iy;
			if (dxs && (dx * dxs <= 0 || abs(dy) > abs(dx))) continue;
			if (dys && (dy * dys <= 0 || abs(dx) > abs(dy))) continue;
			long d = (long)dx * dx + (long)dy * dy;
			if (d < bestD) { bestD = d; best = o; }
		}
		if (best) {
			if (!(ev->state & CONTROLMASK)) selectOnly(best);
			setFocusItem(best);
		}
		return true;
	}
	default:
		return false;
	}
}

// --- Aktionen -------------------------------------------------------------
void Desk::openItem(Item* it) {
	if (it->openCmd.empty()) return;
	spawn(it->openCmd);
}

// Meldungsfenster mit deutscher Beschriftung (FXMessageBox: "Yes"/"No").
bool Desk::askYesNo(const char* title, const std::string& text) {
	return msgBox(title, text, "dialog-warning", true);
}

bool Desk::msgBox(const char* title, const std::string& text, const char* iconName, bool yesNo) {
	FXDialogBox dlg(this, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,0);
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,12);
	FXHorizontalFrame* body = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 16,0);
	FXIcon* ic = loadThemeIconSized(getApp(), iconName, 32);
	if (ic) new FXLabel(body, FXString::null, ic, LAYOUT_CENTER_Y | ICON_BEFORE_TEXT, 0,0,0,0, 0,0,0,0);
	new FXLabel(body, text.c_str(), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 8,0);
	if (yesNo) {
		new FXButton(btns, TR("&Yes", "&Ja"), NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 20,20,3,3);
		new FXButton(btns, TR("&No", "&Nein"), NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 20,20,3,3);
	} else {
		new FXButton(btns, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 20,20,3,3);
	}
	dlg.create();
	setUtf8Title(&dlg, title);
	bool r = dlg.execute(PLACEMENT_SCREEN);
	delete ic;
	return r;
}

void Desk::deleteItems(std::vector<Item*> sel) {
	std::vector<Item*> del;
	for (auto it : sel) if (it->deletable) del.push_back(it);
	if (del.empty()) return;
	std::string text;
	if (del.size() == 1)
		text = del[0]->kind == Item::FILE
			? std::string(TR("Are you sure you want to send \"", "Möchten Sie \"")) + del[0]->caption + TR("\" to the Recycle Bin?", "\" wirklich in den Papierkorb verschieben?")
			: std::string(TR("Are you sure you want to delete \"", "Möchten Sie \"")) + del[0]->caption + TR("\"?", "\" wirklich löschen?");
	else
		text = std::string(TR("Are you sure you want to delete these ", "Möchten Sie diese ")) + std::to_string(del.size()) + TR(" items?", " Elemente wirklich löschen?");
	if (!askYesNo(del.size() == 1 && del[0]->kind == Item::FILE ? TR("Confirm File Delete", "Löschen der Datei bestätigen")
	                                                             : TR("Confirm Delete", "Löschen bestätigen"), text)) return;
	for (auto it : del) {
		if (it->kind == Item::FILE) {
			if (runWait("gio trash -- " + shellQuote(it->filePath) + " 2>/dev/null") != 0)
				runWait("rm -rf -- " + shellQuote(it->filePath));
		} else {
			unlink(it->lnkPath.c_str());
			if (!it->contPath.empty()) unlink(it->contPath.c_str());
		}
	}
	reload();
}

void Desk::startRename(Item* it) {
	if (!it->renamable || !it->win || renameWin) return;
	if (!it->selected) selectOnly(it);
	FXFont* font = getApp()->getNormalFont();
	int w = std::max(it->win->labelW + 8, 80);
	int x = it->cx - w / 2;
	int y = it->win->getY() + it->win->labelY - 1;
	renameWin = new RenameWin(getApp(), this, it, x, y, w);
	renameWin->create();
	renameWin->resize(w, font->getFontHeight() + 4);
	renameWin->show();
	renameWin->field->setFocus();
	renameWin->field->selectAll();
	// Bei Dateien wie im Original nur den Namen ohne Endung markieren
	if (it->kind == Item::FILE && !it->isDirectory) {
		std::string n = baseName(it->filePath);
		size_t dot = n.rfind('.');
		if (dot != std::string::npos && dot > 0) renameWin->field->setSelection(0, dot);
	}
	XSetInputFocus(dpy, renameWin->id(), RevertToParent, CurrentTime);
}

void Desk::commitRename(Item* it, const std::string& text0) {
	std::string text = trim(text0);
	if (text.empty()) return;
	// Item kann inzwischen durch reload() ersetzt sein
	if (std::find(items.begin(), items.end(), it) == items.end()) return;
	if (it->kind == Item::FILE) {
		if (text.find('/') != std::string::npos) {
			msgBox(TR("Rename", "Umbenennen"), TR("A file name cannot contain the character /.", "Ein Dateiname darf das Zeichen / nicht enthalten."), "dialog-error", false);
			return;
		}
		if (text == baseName(it->filePath)) return;
		std::string dir = it->filePath.substr(0, it->filePath.rfind('/'));
		std::string np = dir + "/" + text;
		if (fileExists(np)) {
			msgBox(TR("Error Renaming File", "Fehler beim Umbenennen der Datei"),
				std::string(TR("A file with the name \"", "Eine Datei mit dem Namen \"")) + text +
				TR("\" already exists.", "\" ist bereits vorhanden."), "dialog-error", false);
			return;
		}
		if (rename(it->filePath.c_str(), np.c_str()) != 0) return;
		// Position mitnehmen
		std::string pos = readFile(cfgDir() + "/positions");
		it->filePath = np;
		it->id = np;
		savePositions();
	} else {
		Lnk l;
		if (!l.load(it->lnkPath)) return;
		l.set("Caption", text);
		l.save(it->lnkPath);
		if (!it->contPath.empty()) {
			Lnk c;
			if (c.load(it->contPath)) { c.set("Caption", ""); c.save(it->contPath); }
		}
	}
	std::string keep = it->id;
	reload();
	for (auto i : items) if (i->id == keep) { selectOnly(i); setFocusItem(i); }
}

std::string Desk::uniqueName(const std::string& dir, const std::string& stem, const std::string& ext) {
	std::string n = stem + ext;
	for (int i = 2; fileExists(dir + "/" + n); i++) n = stem + " (" + std::to_string(i) + ")" + ext;
	return n;
}

void Desk::createNew(int which) {
	std::string dir = ensureDesktopDir();
	std::string name;
	bool folder = false;
	std::string content;
	switch (which) {
	case ID_NEW_FOLDER:    name = uniqueName(dir, TR("New Folder", "Neuer Ordner"), ""); folder = true; break;
	case ID_NEW_BRIEFCASE: name = uniqueName(dir, TR("New Briefcase", "Neuer Aktenkoffer"), ""); folder = true; break;
	case ID_NEW_BMP:       name = uniqueName(dir, TR("New Bitmap Image", "Neu Bitmap"), ".bmp"); break;
	case ID_NEW_WORDPAD:   name = uniqueName(dir, TR("New WordPad Document", "Neu WordPad-Dokument"), ".doc"); break;
	case ID_NEW_RTF:       name = uniqueName(dir, TR("New Rich Text Document", "Neu RTF-Dokument"), ".rtf");
	                       content = "{\\rtf1}\n"; break;
	case ID_NEW_TXT:       name = uniqueName(dir, TR("New Text Document", "Neu Textdatei"), ".txt"); break;
	case ID_NEW_WAV: {
		name = uniqueName(dir, TR("New Wave Sound", "Neu Wavesound"), ".wav");
		// leere WAV-Datei (PCM, 22050 Hz, 8 Bit, mono)
		const unsigned char wav[44] = { 'R','I','F','F', 36,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
		                                0x22,0x56,0,0, 0x22,0x56,0,0, 1,0, 8,0, 'd','a','t','a', 0,0,0,0 };
		content.assign((const char*)wav, 44);
		break;
	}
	default: return;
	}
	std::string p = dir + "/" + name;
	if (folder) {
		if (mkdir(p.c_str(), 0755) != 0) return;
	} else {
		std::ofstream out(p.c_str(), std::ios::binary);
		out << content;
	}
	// Neues Symbol an der Stelle des Rechtsklicks (Rasterzelle), dann
	// gleich umbenennen -- wie im Original.
	reload();
	for (auto it : items)
		if (it->filePath == p) {
			if (!autoArrange) {
				int ax, ay, aw, ah;
				workArea(ax, ay, aw, ah);
				int col = std::max(0, (menuX - ax - ORIGIN_CX + GRIDX / 2) / GRIDX);
				int row = std::max(0, (menuY - ay - ORIGIN_Y) / GRIDY);
				int cx, iy;
				gridCell(col, row, cx, iy);
				if (!cellTaken(cx, iy, it)) { it->cx = cx; it->iy = iy; }
				clampItem(it);
				positionWin(it);
				savePositions();
			}
			selectOnly(it);
			setFocusItem(it);
			renameTarget = it;
			getApp()->addTimeout(this, ID_STARTRENAME, 100);
			break;
		}
}

// "Verknüpfung erstellen" (zwei Schritte wie der Assistent des Originals)
class ShortcutDialog : public FXDialogBox {
	FXDECLARE(ShortcutDialog)
protected:
	ShortcutDialog() {}
public:
	enum { ID_BROWSE = FXDialogBox::ID_LAST, ID_NEXT, ID_BACK };
	FXSwitcher* sw = NULL;
	FXTextField* cmd = NULL;
	FXTextField* name = NULL;
	FXButton* back = NULL;
	FXButton* next = NULL;
	ShortcutDialog(FXWindow* owner) : FXDialogBox(owner, TR("Create Shortcut", "Verknüpfung erstellen"),
			DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,440,0, 12,12,12,12, 0,8) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,10);
		sw = new FXSwitcher(main, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		FXVerticalFrame* p1 = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,6);
		new FXLabel(p1, TR("Type the location of the item:", "Geben Sie den Speicherort des Elements ein:"), NULL, JUSTIFY_LEFT);
		FXHorizontalFrame* row = new FXHorizontalFrame(p1, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		cmd = new FXTextField(row, 40, NULL, 0, TEXTFIELD_NORMAL | LAYOUT_FILL_X);
		new FXButton(row, TR("B&rowse...", "D&urchsuchen..."), NULL, this, ID_BROWSE, BUTTON_NORMAL, 0,0,0,0, 8,8,2,2);
		new FXLabel(p1, TR("Click Next to continue.", "Klicken Sie auf \"Weiter\", um den Vorgang fortzusetzen."), NULL, JUSTIFY_LEFT);
		FXVerticalFrame* p2 = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,6);
		new FXLabel(p2, TR("Type a name for this shortcut:", "Geben Sie den Namen für die Verknüpfung ein:"), NULL, JUSTIFY_LEFT);
		name = new FXTextField(p2, 40, NULL, 0, TEXTFIELD_NORMAL | LAYOUT_FILL_X);
		new FXLabel(p2, TR("Click Finish to create the shortcut.", "Klicken Sie auf \"Fertig stellen\", um die Verknüpfung zu erstellen."), NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 4,0);
		back = new FXButton(btns, TR("< &Back", "< &Zurück"), NULL, this, ID_BACK, BUTTON_NORMAL, 0,0,0,0, 12,12,3,3);
		next = new FXButton(btns, TR("&Next >", "&Weiter >"), NULL, this, ID_NEXT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 12,12,3,3);
		new FXButton(btns, TR("Cancel", "Abbrechen"), NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0,0,0,0, 12,12,3,3);
		back->disable();
	}
	long onBrowse(FXObject*, FXSelector, void*) {
		FXString f = FXFileDialog::getOpenFilename(this, TR("Browse", "Durchsuchen"), homeDir().c_str());
		if (!f.empty()) cmd->setText(f);
		return 1;
	}
	long onNext(FXObject*, FXSelector, void*) {
		if (sw->getCurrent() == 0) {
			std::string c = trim(cmd->getText().text());
			if (c.empty()) return 1;
			if (name->getText().empty()) {
				std::string first = c.substr(0, c.find(' '));
				name->setText(baseName(first).c_str());
			}
			sw->setCurrent(1);
			back->enable();
			next->setText(TR("Finish", "Fertig stellen"));
			name->setFocus();
			name->selectAll();
			return 1;
		}
		if (trim(name->getText().text()).empty()) return 1;
		handle(this, FXSEL(SEL_COMMAND, FXDialogBox::ID_ACCEPT), NULL);
		return 1;
	}
	long onBack(FXObject*, FXSelector, void*) {
		sw->setCurrent(0);
		back->disable();
		next->setText(TR("&Next >", "&Weiter >"));
		cmd->setFocus();
		return 1;
	}
};
FXDEFMAP(ShortcutDialog) ShortcutDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ShortcutDialog::ID_BROWSE, ShortcutDialog::onBrowse),
	FXMAPFUNC(SEL_COMMAND, ShortcutDialog::ID_NEXT, ShortcutDialog::onNext),
	FXMAPFUNC(SEL_COMMAND, ShortcutDialog::ID_BACK, ShortcutDialog::onBack),
};
FXIMPLEMENT(ShortcutDialog, FXDialogBox, ShortcutDialogMap, ARRAYNUMBER(ShortcutDialogMap))

void Desk::newShortcut() {
	ShortcutDialog dlg(this);
	dlg.create();
	setUtf8Title(&dlg, TR("Create Shortcut", "Verknüpfung erstellen"));
	bool ok = dlg.execute(PLACEMENT_SCREEN);
	FXTextField* cmd = dlg.cmd;
	FXTextField* name = dlg.name;
	std::string c = trim(cmd->getText().text()), n = trim(name->getText().text());
	if (!ok || c.empty() || n.empty()) return;

	// Symbol: Programmsymbol aus dem Thema, sonst Ordner/Programm allgemein
	std::string first = c.substr(0, c.find(' '));
	std::string icon = themeIcon(baseName(first), 32);
	if (icon.empty()) icon = themeIcon(isDir(first) ? "folder" : "application-x-executable", 32);
	std::string open = isDir(c) ? "xfe " + shellQuote(c) : (fileExists(c) && access(c.c_str(), X_OK) != 0 ? "xdg-open " + shellQuote(c) : c);

	runWait("mkdir -p " + shellQuote(idesktopDir));
	std::string stem;
	for (char ch : n) stem += (isalnum((unsigned char)ch) ? ch : '_');
	std::string file = idesktopDir + "/" + stem + ".lnk";
	for (int i = 2; fileExists(file); i++) file = idesktopDir + "/" + stem + "_" + std::to_string(i) + ".lnk";
	Item tmp;
	int cx, iy;
	int ax, ay, aw, ah;
	workArea(ax, ay, aw, ah);
	int col = std::max(0, (menuX - ax - ORIGIN_CX + GRIDX / 2) / GRIDX);
	int row2 = std::max(0, (menuY - ay - ORIGIN_Y) / GRIDY);
	gridCell(col, row2, cx, iy);
	if (cellTaken(cx, iy, NULL)) { placeFree(&tmp); cx = tmp.cx; iy = tmp.iy; }
	std::string s = "table Icon\n  Caption: " + n + "\n  Icon: " + icon + "\n  X: " + std::to_string(cx - ICON / 2) +
	                "\n  Y: " + std::to_string(iy) + "\n  Command[0]: " + open + "\nend\n";
	writeFile(file, s);
	reload();
}

// --- Menüs ----------------------------------------------------------------
static FXMenuCommand* mcmd(FXComposite* p, const char* text, FXObject* tgt, FXSelector id, FXIcon* ic = NULL) {
	return new FXMenuCommand(p, text, ic, tgt, id);
}

// Ohne Unterstreichungen: Windows 2000 blendet die Zugriffstasten in
// Kontextmenüs aus, solange man mit der Maus arbeitet.
void Desk::popupDeskMenu(int x, int y) {
	FXApp* a = getApp();
	std::vector<FXObject*> trash;
	std::vector<FXIcon*> icons;

	FXMenuPane* adPane = new FXMenuPane(this);
	mcmd(adPane, TR("Customize my Desktop", "Desktop anpassen"), this, ID_AD_CUSTOMIZE);
	mcmd(adPane, TR("New Desktop Item...", "Neues Desktopobjekt..."), this, ID_AD_NEWITEM);
	new FXMenuSeparator(adPane);
	FXMenuCheck* web = new FXMenuCheck(adPane, TR("Show Web Content", "Webinhalt anzeigen"), this, ID_AD_WEB);
	web->setCheck(readCfg("../animdesk/enabled", "0") == "1");

	FXMenuPane* sortPane = new FXMenuPane(this);
	mcmd(sortPane, TR("by Name", "Nach Namen"), this, ID_SORT_NAME);
	mcmd(sortPane, TR("by Type", "Nach Typ"), this, ID_SORT_TYPE);
	mcmd(sortPane, TR("by Size", "Nach Größe"), this, ID_SORT_SIZE);
	mcmd(sortPane, TR("by Date", "Nach Datum"), this, ID_SORT_DATE);
	new FXMenuSeparator(sortPane);
	FXMenuCheck* aa = new FXMenuCheck(sortPane, TR("Auto Arrange", "Automatisch anordnen"), this, ID_AUTOARRANGE);
	aa->setCheck(autoArrange);

	FXMenuPane* newPane = new FXMenuPane(this);
	auto ico = [&](const char* n) { FXIcon* i = loadMenuIcon(a, n); if (i) icons.push_back(i); return i; };
	mcmd(newPane, TR("Folder", "Ordner"), this, ID_NEW_FOLDER, ico("folder"));
	mcmd(newPane, TR("Shortcut", "Verknüpfung"), this, ID_NEW_LINK, ico("emblem-symbolic-link"));
	new FXMenuSeparator(newPane);
	mcmd(newPane, TR("Briefcase", "Aktenkoffer"), this, ID_NEW_BRIEFCASE, ico("folder-documents"));
	mcmd(newPane, TR("Bitmap Image", "Bitmap"), this, ID_NEW_BMP, ico("image-bmp"));
	mcmd(newPane, TR("WordPad Document", "WordPad-Dokument"), this, ID_NEW_WORDPAD, ico("application-msword"));
	mcmd(newPane, TR("Rich Text Document", "RTF-Dokument"), this, ID_NEW_RTF, ico("application-rtf"));
	mcmd(newPane, TR("Text Document", "Textdatei"), this, ID_NEW_TXT, ico("text-plain"));
	mcmd(newPane, TR("Wave Sound", "Wavesound"), this, ID_NEW_WAV, ico("audio-x-wav"));

	FXMenuPane* pane = new FXMenuPane(this);
	new FXMenuCascade(pane, TR("Active Desktop", "Active Desktop"), NULL, adPane);
	new FXMenuSeparator(pane);
	new FXMenuCascade(pane, TR("Arrange Icons", "Symbole anordnen"), NULL, sortPane);
	mcmd(pane, TR("Line Up Icons", "Am Raster ausrichten"), this, ID_LINEUP)->enable();
	mcmd(pane, TR("Refresh", "Aktualisieren"), this, ID_REFRESH);
	new FXMenuSeparator(pane);
	mcmd(pane, TR("Paste", "Einfügen"), this, ID_PASTE)->disable();
	mcmd(pane, TR("Paste Shortcut", "Verknüpfung einfügen"), this, ID_PASTELINK)->disable();
	new FXMenuSeparator(pane);
	new FXMenuCascade(pane, TR("New", "Neu"), NULL, newPane);
	new FXMenuSeparator(pane);
	mcmd(pane, TR("Properties", "Eigenschaften"), this, ID_PROPERTIES);

	pane->create();
	pane->popup(NULL, x, y);
	a->runModalWhileShown(pane);
	delete pane; delete newPane; delete sortPane; delete adPane;
	for (auto i : icons) delete i;
}

void Desk::popupIconMenu(int x, int y) {
	std::vector<Item*> sel = selection();
	if (sel.empty()) return;
	Item* first = focusItem && focusItem->selected ? focusItem : sel[0];
	FXMenuPane* pane = new FXMenuPane(this);
	FXMenuCommand* open = mcmd(pane, TR("Open", "Öffnen"), this, ID_OPEN);
	open->setFont(boldFont);
	if (first->openCmd.empty()) open->disable();
	if (sel.size() == 1 && first->isTrash) {
		new FXMenuSeparator(pane);
		mcmd(pane, TR("Empty Recycle Bin", "Papierkorb leeren"), this, ID_EMPTYTRASH);
	}
	bool anyDel = false;
	for (auto s : sel) if (s->deletable) anyDel = true;
	new FXMenuSeparator(pane);
	FXMenuCommand* del = mcmd(pane, TR("Delete", "Löschen"), this, ID_DELETE);
	if (!anyDel) del->disable();
	FXMenuCommand* ren = mcmd(pane, TR("Rename", "Umbenennen"), this, ID_RENAME);
	if (sel.size() != 1 || !first->renamable) ren->disable();
	new FXMenuSeparator(pane);
	FXMenuCommand* props = mcmd(pane, TR("Properties", "Eigenschaften"), this, ID_ITEMPROPS);
	if (sel.size() != 1 || first->propsCmd.empty()) props->disable();
	pane->create();
	pane->popup(NULL, x, y);
	getApp()->runModalWhileShown(pane);
	delete pane;
}

long Desk::onDeskMenu(FXObject*, FXSelector, void*) { popupDeskMenu(menuX, menuY); return 1; }
long Desk::onIconMenu(FXObject*, FXSelector, void*) { popupIconMenu(menuX, menuY); return 1; }
long Desk::onStartRename(FXObject*, FXSelector, void*) {
	if (renameTarget && std::find(items.begin(), items.end(), renameTarget) != items.end()) startRename(renameTarget);
	renameTarget = NULL;
	return 1;
}

long Desk::onUpdCmd(FXObject*, FXSelector, void*) { return 0; }

long Desk::onCmd(FXObject*, FXSelector sel, void*) {
	int id = FXSELID(sel);
	switch (id) {
	case ID_AD_CUSTOMIZE:
	case ID_AD_NEWITEM:
	case ID_PROPERTIES:
		spawn("desk.cpi");
		break;
	case ID_AD_WEB: {
		// "Webinhalt anzeigen" = animierter/HTML-Hintergrund von ice2k
		std::string f = homeDir() + "/.icewm/cfg/animdesk/enabled";
		bool on = trim(readFile(f)) == "1";
		runWait("mkdir -p " + shellQuote(homeDir() + "/.icewm/cfg/animdesk"));
		writeFile(f, on ? "0\n" : "1\n");
		spawn("$HOME/.icewm/programs/animbg/restartbg");
		break;
	}
	case ID_SORT_NAME: case ID_SORT_TYPE: case ID_SORT_SIZE: case ID_SORT_DATE:
		sortKey = id == ID_SORT_NAME ? "name" : id == ID_SORT_TYPE ? "type" : id == ID_SORT_SIZE ? "size" : "date";
		writeCfg("sortkey", sortKey);
		arrange(sortKey);
		break;
	case ID_AUTOARRANGE:
		autoArrange = !autoArrange;
		writeCfg("autoarrange", autoArrange ? "1" : "0");
		if (autoArrange) arrange(sortKey);
		break;
	case ID_LINEUP:
		lineUp();
		break;
	case ID_REFRESH:
		reload();
		break;
	case ID_NEW_FOLDER: case ID_NEW_BRIEFCASE: case ID_NEW_BMP: case ID_NEW_WORDPAD:
	case ID_NEW_RTF: case ID_NEW_TXT: case ID_NEW_WAV:
		createNew(id);
		break;
	case ID_NEW_LINK:
		newShortcut();
		break;
	case ID_OPEN:
		for (auto s : selection()) openItem(s);
		break;
	case ID_EMPTYTRASH:
		if (askYesNo(TR("Confirm Multiple File Delete", "Löschen mehrerer Dateien bestätigen"),
		             TR("Are you sure you want to delete all of the items in the Recycle Bin?",
		                "Möchten Sie wirklich alle Elemente im Papierkorb löschen?"))) {
			if (runWait("gio trash --empty 2>/dev/null") != 0) {
				std::string t = homeDir() + "/.local/share/Trash";
				runWait("rm -rf -- " + shellQuote(t + "/files") + " " + shellQuote(t + "/info") + " && mkdir -p " +
				        shellQuote(t + "/files") + " " + shellQuote(t + "/info"));
			}
			reload();
		}
		break;
	case ID_DELETE:
		deleteItems(selection());
		break;
	case ID_RENAME: {
		std::vector<Item*> s = selection();
		if (s.size() == 1) startRename(s[0]);
		break;
	}
	case ID_ITEMPROPS: {
		std::vector<Item*> s = selection();
		if (s.size() == 1 && !s[0]->propsCmd.empty()) spawn(s[0]->propsCmd);
		break;
	}
	}
	return 1;
}

// Änderungen von außen (neue Dateien, sessionlang, gendeskicon) erkennen.
long Desk::onTimer(FXObject*, FXSelector, void*) {
	if (!pressed && !banding && !renameWin) {
		bool on = readCfg("deskiconson", "1") != "0";
		struct stat st;
		time_t rc = stat((homeDir() + "/.ideskrc").c_str(), &st) == 0 ? st.st_mtime : 0;
		if (on != iconsOn || rc != stampRc || dirStamp(idesktopDir) != stampLnk || dirStamp(desktopDir) != stampDesk) reload();
	}
	getApp()->addTimeout(this, ID_TIMER, 2000);
	return 1;
}

// ---------------------------------------------------------------------
int main(int argc, char* argv[]) {
	signal(SIGPIPE, SIG_IGN);
	DeskApp app;
	app.init(argc, argv);
	dpy = (Display*)app.getDisplay();
	rootWin = DefaultRootWindow(dpy);

	// Nur eine Instanz je Bildschirm
	char selName[64];
	snprintf(selName, sizeof(selName), "_ICE2K_DESKTOP_S%d", DefaultScreen(dpy));
	Atom selAtom = XInternAtom(dpy, selName, False);
	if (XGetSelectionOwner(dpy, selAtom) != None) {
		fprintf(stderr, "i2kdesk läuft bereits.\n");
		return 0;
	}

	Desk* desk = new Desk(&app);
	app.desk = desk;
	app.create();
	XSetSelectionOwner(dpy, selAtom, desk->id(), CurrentTime);
	return app.run();
}
