// i2kshortcut -- Dialoge für Verknüpfungen wie unter Windows 2000
//
//   i2kshortcut --delete DATEI       "Löschen der Datei bestätigen", dann
//                                    in den Papierkorb
//   i2kshortcut --rename DATEI       "Umbenennen"
//   i2kshortcut --properties DATEI   "Eigenschaften von ..." mit den
//                                    Registerkarten Allgemein und
//                                    Verknüpfung
//   i2kshortcut --cut|--copy DATEI   in die Zwischenablage (bleibt im
//                                    Hintergrund, bis sie jemand übernimmt)
//   i2kshortcut --paste ORDNER [NAMEN...]        "Einfügen"
//   i2kshortcut --link DATEI ORDNER [NAMEN...]   "Verknüpfung erstellen"
//   i2kshortcut --send-desktop|--send-documents|--send-mail DATEI
//                                    "Senden an"
//
// NAMEN sind im Ordner schon vergebene Anzeigenamen (Startmenü: auch die
// Einträge der Menüdatei). Mit "--adopted LISTE SCHLÜSSEL" vor dem Befehl
// ist DATEI eine gerade angelegte Kopie eines Eintrags der Menüdatei:
// bleibt sie unverändert (Abbrechen), wird sie samt der Zeile SCHLÜSSEL in
// LISTE wieder entfernt.
//
// Verknüpfungen sind .desktop-Dateien (Name, Exec, Path, Comment, Icon);
// andere Dateien werden nur umbenannt bzw. gelöscht. Benutzt von der
// Schnellstartleiste und vom Startmenü (IceWM, objbar.cc, shellmenu.cc).

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXXPMImage.h>
#include <FXGIFImage.h>

#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

static int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
static const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

#include <ice2k/comctl32.h>

// ---------------------------------------------------------------------------
// Hilfsfunktionen

static std::string homeDir() {
	const char* h = getenv("HOME");
	return h && *h ? h : "/";
}

static bool fileExists(const std::string& p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0;
}

static std::string shellQuote(const std::string& s) {
	std::string r = "'";
	for (char c : s) {
		if (c == '\'') r += "'\\''";
		else r += c;
	}
	return r + "'";
}

static int runWait(const std::string& cmd) {
	int r = system(cmd.c_str());
	return r == -1 ? -1 : WEXITSTATUS(r);
}

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::string dirOf(const std::string& p) {
	size_t i = p.rfind('/');
	if (i == std::string::npos) return ".";
	return i == 0 ? "/" : p.substr(0, i);
}

static std::string baseOf(const std::string& p) {
	size_t i = p.rfind('/');
	return i == std::string::npos ? p : p.substr(i + 1);
}

static bool isDesktopFile(const std::string& p) {
	return p.size() > 8 && p.compare(p.size() - 8, 8, ".desktop") == 0;
}

// FOX 1.6 übergibt den Fenstertitel nicht als UTF-8 (wie i2kdesk)
static void setUtf8Title(FXTopWindow* w, const std::string& title) {
	Display* dpy = (Display*)w->getApp()->getDisplay();
	Atom netName = XInternAtom(dpy, "_NET_WM_NAME", False);
	Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
	XChangeProperty(dpy, w->id(), netName, utf8, 8, PropModeReplace, (const unsigned char*)title.c_str(), title.size());
}

// Symbol nach Name (Themen SE98/LinXP wie i2kdesk und IceWM) oder Pfad
static std::string themeIcon(const std::string& name, int size) {
	if (name.empty()) return "";
	if (name[0] == '/') return fileExists(name) ? name : "";
	static const char* cats[] = { "apps", "places", "mimes", "devices", "status", "actions", "emblems", "categories", "stock" };
	std::string bases[] = { homeDir() + "/.icons/SE98", "/usr/share/icons/SE98",
	                        homeDir() + "/.icons/LinXP", "/usr/share/icons/LinXP" };
	char sz[16];
	snprintf(sz, sizeof(sz), "%d", size);
	for (auto& b : bases)
		for (auto c : cats) {
			std::string p = b + "/" + c + "/" + sz + "/" + name + ".png";
			if (fileExists(p)) return p;
		}
	// Symbole des IceWM-Themas (app, document, iexplore, msimn ...)
	std::string ice = homeDir() + "/.icewm";
	std::string tsz = std::string("_") + sz + "x" + sz;
	for (std::string dir : { ice + "/themes/Win2kmod-xpm/icons/", ice + "/icons/", std::string("/usr/local/share/icewm/icons/") })
		for (std::string ext : { ".png", ".xpm" })
			if (fileExists(dir + name + tsz + ext)) return dir + name + tsz + ext;
	for (std::string p : { "/usr/share/pixmaps/" + name + ".png", "/usr/share/pixmaps/" + name + ".xpm" })
		if (fileExists(p)) return p;
	return "";
}

static FXIcon* loadIcon(FXApp* app, const std::string& name, int size) {
	std::string p = themeIcon(name, size);
	if (p.empty()) p = themeIcon("app", size);
	if (p.empty()) p = themeIcon("application-x-executable", size);
	if (p.empty()) return NULL;
	FXIcon* ic = NULL;
	std::string ext = p.size() > 4 ? p.substr(p.size() - 4) : "";
	if (ext == ".png") ic = new FXPNGIcon(app, NULL, 0, IMAGE_KEEP);
	else if (ext == ".xpm") ic = new FXXPMIcon(app, NULL, 0, IMAGE_KEEP);
	else if (ext == ".gif") ic = new FXGIFIcon(app, NULL, 0, IMAGE_KEEP);
	else return NULL;
	FXFileStream fs;
	if (!fs.open(p.c_str(), FXStreamLoad)) { delete ic; return NULL; }
	bool ok = ic->loadPixels(fs);
	fs.close();
	if (!ok || ic->getWidth() <= 0) { delete ic; return NULL; }
	if (ic->getWidth() != size || ic->getHeight() != size) ic->scale(size, size, 1);
	return ic;
}

// ---------------------------------------------------------------------------
// .desktop-Datei lesen/schreiben (andere Zeilen und Gruppen bleiben)

struct Desktop {
	std::vector<std::string> lines;
	std::string get(const std::string& key) const {
		bool in = false;
		for (auto& l : lines) {
			std::string t = trim(l);
			if (!t.empty() && t[0] == '[') { in = (t == "[Desktop Entry]"); continue; }
			if (!in) continue;
			size_t eq = t.find('=');
			if (eq != std::string::npos && trim(t.substr(0, eq)) == key) return trim(t.substr(eq + 1));
		}
		return "";
	}
	std::string getLoc(const std::string& key) const {
		if (german) {
			std::string v = get(key + "[de]");
			if (v.empty()) v = get(key + "[de_DE]");
			if (!v.empty()) return v;
		}
		return get(key);
	}
	void set(const std::string& key, const std::string& value) {
		bool in = false;
		int entryEnd = -1, entryStart = -1;
		for (size_t i = 0; i < lines.size(); i++) {
			std::string t = trim(lines[i]);
			if (!t.empty() && t[0] == '[') {
				if (in) { entryEnd = (int)i; break; }
				in = (t == "[Desktop Entry]");
				if (in) entryStart = (int)i;
				continue;
			}
			if (!in) continue;
			size_t eq = t.find('=');
			if (eq != std::string::npos && trim(t.substr(0, eq)) == key) {
				lines[i] = key + "=" + value;
				return;
			}
		}
		if (entryStart < 0) {
			lines.insert(lines.begin(), "[Desktop Entry]");
			entryStart = 0;
			entryEnd = -1;
		}
		std::string l = key + "=" + value;
		if (entryEnd < 0) lines.push_back(l);
		else lines.insert(lines.begin() + entryEnd, l);
	}
	// lokalisierten Wert setzen: vorhandenen [de]-Eintrag mitpflegen
	void setLoc(const std::string& key, const std::string& value) {
		if (german && !get(key + "[de]").empty()) set(key + "[de]", value);
		else if (german && !get(key + "[de_DE]").empty()) set(key + "[de_DE]", value);
		else set(key, value);
	}
	bool load(const std::string& p) {
		FILE* f = fopen(p.c_str(), "r");
		if (!f) return false;
		char buf[4096];
		lines.clear();
		while (fgets(buf, sizeof buf, f)) {
			std::string l = buf;
			while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
			lines.push_back(l);
		}
		fclose(f);
		return true;
	}
	bool save(const std::string& p) const {
		std::string tmp = dirOf(p) + "/.~" + baseOf(p);
		FILE* f = fopen(tmp.c_str(), "w");
		if (!f) return false;
		for (auto& l : lines) fprintf(f, "%s\n", l.c_str());
		if (fclose(f) != 0) { unlink(tmp.c_str()); return false; }
		return rename(tmp.c_str(), p.c_str()) == 0;
	}
};

static std::string displayName(const std::string& path) {
	if (isDesktopFile(path)) {
		Desktop d;
		if (d.load(path)) {
			std::string n = d.getLoc("Name");
			if (!n.empty()) return n;
		}
		std::string b = baseOf(path);
		return b.substr(0, b.size() - 8);
	}
	return baseOf(path);
}

// Neuer Dateiname für einen Anzeigenamen (ohne Kollision mit anderen)
static std::string newPathFor(const std::string& oldPath, const std::string& name) {
	std::string clean;
	for (char c : name) clean += (c == '/') ? '_' : c;
	std::string ext = isDesktopFile(oldPath) ? ".desktop" : "";
	std::string dir = dirOf(oldPath);
	std::string p = dir + "/" + clean + ext;
	for (int n = 2; p != oldPath && fileExists(p); n++)
		p = dir + "/" + clean + " (" + std::to_string(n) + ")" + ext;
	return p;
}

static void errorBox(FXWindow* owner, const char* title, const std::string& text) {
	FXMessageBox::error(owner, MBOX_OK, title, "%s", text.c_str());
}

// Umbenennen einer Verknüpfung oder Datei; liefert den neuen Pfad
static std::string doRename(FXWindow* owner, const std::string& path, const std::string& newName) {
	std::string name = trim(newName);
	if (name.empty() || name == displayName(path)) return path;
	if (isDesktopFile(path)) {
		Desktop d;
		if (!d.load(path)) return path;
		d.setLoc("Name", name);
		if (!d.save(path)) {
			errorBox(owner, TR("Error Renaming File", "Fehler beim Umbenennen der Datei"),
			         TR("The shortcut could not be changed.", "Die Verknüpfung konnte nicht geändert werden."));
			return path;
		}
	}
	std::string np = newPathFor(path, name);
	if (np != path && rename(path.c_str(), np.c_str()) != 0) {
		errorBox(owner, TR("Error Renaming File", "Fehler beim Umbenennen der Datei"),
		         std::string(TR("Cannot rename ", "Umbenennen nicht möglich: ")) + baseOf(path));
		return path;
	}
	return np;
}

// ---------------------------------------------------------------------------
// Dialog-Grundlage: deutsche Schaltflächen, UTF-8-Titel

class Dialog : public FXDialogBox {
	FXDECLARE(Dialog)
protected:
	Dialog() {}
	std::string title;
public:
	Dialog(FXApp* a, const std::string& t, FXint pad = 12)
		: FXDialogBox(a, t.c_str(), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 0, 0, pad, pad, pad, pad, 0, 0), title(t) {}
	virtual void create() {
		FXDialogBox::create();
		setUtf8Title(this, title);
	}
};
FXIMPLEMENT(Dialog, FXDialogBox, NULL, 0)

static bool askYesNo(FXApp* app, const char* title, const std::string& text, const std::string& iconName) {
	Dialog dlg(app, title);
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12);
	FXHorizontalFrame* body = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0);
	FXIcon* ic = loadIcon(app, iconName, 32);
	if (ic) new FXLabel(body, FXString::null, ic, LAYOUT_CENTER_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	new FXLabel(body, text.c_str(), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	new FXButton(btns, TR("&Yes", "&Ja"), NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL, 0, 0, 0, 0, 20, 20, 3, 3);
	new FXButton(btns, TR("&No", "&Nein"), NULL, &dlg, FXDialogBox::ID_CANCEL, BUTTON_NORMAL, 0, 0, 0, 0, 20, 20, 3, 3);
	bool r = dlg.execute(PLACEMENT_SCREEN);
	delete ic;
	return r;
}

// ---------------------------------------------------------------------------
// Löschen

static int cmdDelete(FXApp* app, const std::string& path) {
	std::string text = std::string(TR("Are you sure you want to send \"", "Möchten Sie \"")) + displayName(path) +
	                   TR("\" to the Recycle Bin?", "\" wirklich in den Papierkorb verschieben?");
	if (!askYesNo(app, TR("Confirm File Delete", "Löschen der Datei bestätigen"), text, "user-trash-full")) return 1;
	if (runWait("gio trash -- " + shellQuote(path) + " 2>/dev/null") == 0) return 0;
	// ohne gio: Papierkorb nach freedesktop.org (wie Xfe)
	std::string t = homeDir() + "/.local/share/Trash";
	runWait("mkdir -p " + shellQuote(t + "/files") + " " + shellQuote(t + "/info"));
	std::string b = baseOf(path), dst = b;
	for (int n = 2; fileExists(t + "/files/" + dst); n++) dst = b + "." + std::to_string(n);
	if (rename(path.c_str(), (t + "/files/" + dst).c_str()) != 0) {
		errorBox(NULL, TR("Error Deleting File", "Fehler beim Löschen der Datei"),
		         std::string(TR("Cannot delete ", "Löschen nicht möglich: ")) + b);
		return 1;
	}
	FILE* f = fopen((t + "/info/" + dst + ".trashinfo").c_str(), "w");
	if (f) {
		char date[32];
		time_t now = time(NULL);
		strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", localtime(&now));
		std::string enc;
		for (unsigned char c : path) {
			if (isalnum(c) || strchr("/-_.~", c)) enc += (char)c;
			else { char h[4]; snprintf(h, sizeof h, "%%%02X", c); enc += h; }
		}
		fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc.c_str(), date);
		fclose(f);
	}
	return 0;
}

// ---------------------------------------------------------------------------
// Umbenennen

static int cmdRename(FXApp* app, const std::string& path) {
	Dialog dlg(app, TR("Rename", "Umbenennen"));
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6);
	new FXLabel(main, TR("&New name:", "&Neuer Name:"), NULL, JUSTIFY_LEFT);
	FXTextField* tf = new FXTextField(main, 36, &dlg, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
	tf->setText(displayName(path).c_str());
	new FXFrame(main, LAYOUT_FIX_HEIGHT, 0, 0, 0, 6);
	FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 6, 0);
	new FXButton(btns, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT,
		BUTTON_NORMAL | BUTTON_DEFAULT | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);
	new FXButton(btns, TR("Cancel", "Abbrechen"), NULL, &dlg, FXDialogBox::ID_CANCEL,
		BUTTON_NORMAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);
	dlg.create();
	tf->setFocus();
	tf->selectAll();
	if (!dlg.execute(PLACEMENT_SCREEN)) return 1;
	doRename(&dlg, path, tf->getText().text());
	return 0;
}

// ---------------------------------------------------------------------------
// Eigenschaften

class PropsDialog : public Dialog {
	FXDECLARE(PropsDialog)
protected:
	PropsDialog() {}
public:
	enum { ID_APPLY = FXDialogBox::ID_LAST, ID_OK, ID_FINDTARGET, ID_ICON, ID_CHANGED, ID_LAST };
	PropsDialog(FXApp* a, const std::string& path);
	long onCmdApply(FXObject*, FXSelector, void*);
	long onUpdApply(FXObject*, FXSelector, void*);
	long onCmdOk(FXObject*, FXSelector, void*);
	long onCmdFindTarget(FXObject*, FXSelector, void*);
	long onCmdIcon(FXObject*, FXSelector, void*);
	long onChanged(FXObject*, FXSelector, void*);
	bool apply();
private:
	std::string path;
	bool desktop;
	Desktop d;
	std::string iconName;
	bool dirty = false;
	FXTextField *nameField = NULL, *targetField = NULL, *startField = NULL, *commentField = NULL;
	FXLabel *iconGeneral = NULL, *iconShortcut = NULL;
	FXCheckButton* readOnly = NULL;
	std::vector<FXIcon*> icons;
};

FXDEFMAP(PropsDialog) PropsDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, PropsDialog::ID_APPLY, PropsDialog::onCmdApply),
	FXMAPFUNC(SEL_UPDATE, PropsDialog::ID_APPLY, PropsDialog::onUpdApply),
	FXMAPFUNC(SEL_COMMAND, PropsDialog::ID_OK, PropsDialog::onCmdOk),
	FXMAPFUNC(SEL_COMMAND, PropsDialog::ID_FINDTARGET, PropsDialog::onCmdFindTarget),
	FXMAPFUNC(SEL_COMMAND, PropsDialog::ID_ICON, PropsDialog::onCmdIcon),
	FXMAPFUNC(SEL_CHANGED, PropsDialog::ID_CHANGED, PropsDialog::onChanged),
	FXMAPFUNC(SEL_COMMAND, PropsDialog::ID_CHANGED, PropsDialog::onChanged),
};
FXIMPLEMENT(PropsDialog, Dialog, PropsDialogMap, ARRAYNUMBER(PropsDialogMap))

static std::string fmtTime(time_t t) {
	char buf[96];
	struct tm tmv;
	localtime_r(&t, &tmv);
	strftime(buf, sizeof buf, german ? "%A, %e. %B %Y, %H:%M:%S" : "%A, %B %e, %Y, %I:%M:%S %p", &tmv);
	return buf;
}

static std::string fmtBytes(long long n) {
	std::string s = std::to_string(n), r;
	int c = 0;
	for (int i = (int)s.size() - 1; i >= 0; i--) {
		r.insert(r.begin(), s[i]);
		if (++c % 3 == 0 && i > 0) r.insert(r.begin(), german ? '.' : ',');
	}
	return r + " Bytes";
}

// erstes Wort der Befehlszeile (Programm), ggf. mit Pfad aus $PATH
static std::string targetProgram(const std::string& exec) {
	std::string e = trim(exec), prog;
	if (e.empty()) return "";
	if (e[0] == '\'' || e[0] == '"') {
		size_t end = e.find(e[0], 1);
		prog = e.substr(1, end == std::string::npos ? std::string::npos : end - 1);
	} else {
		prog = e.substr(0, e.find(' '));
	}
	// xdg-open/xfe 'datei': das eigentliche Ziel ist das Argument
	if (prog == "xdg-open" || prog == "xfe") {
		std::string rest = trim(e.substr(e.find(' ') == std::string::npos ? e.size() : e.find(' ')));
		if (!rest.empty() && (rest[0] == '\'' || rest[0] == '"')) {
			size_t end = rest.find(rest[0], 1);
			return rest.substr(1, end == std::string::npos ? std::string::npos : end - 1);
		}
		if (!rest.empty()) return rest;
	}
	if (prog.find('/') == std::string::npos) {
		const char* pth = getenv("PATH");
		std::string ps = pth ? pth : "/usr/local/bin:/usr/bin:/bin";
		size_t a = 0;
		while (a <= ps.size()) {
			size_t b = ps.find(':', a);
			if (b == std::string::npos) b = ps.size();
			std::string cand = ps.substr(a, b - a) + "/" + prog;
			if (access(cand.c_str(), X_OK) == 0) return cand;
			a = b + 1;
		}
	}
	return prog;
}

static FXMatrix* infoMatrix(FXComposite* p) {
	return new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 6);
}
static void infoRow(FXMatrix* m, const char* label, const std::string& value) {
	new FXLabel(m, label, NULL, JUSTIFY_LEFT | LAYOUT_LEFT | LAYOUT_CENTER_Y);
	new FXLabel(m, value.c_str(), NULL, JUSTIFY_LEFT | LAYOUT_LEFT | LAYOUT_CENTER_Y);
}

PropsDialog::PropsDialog(FXApp* a, const std::string& p)
	: Dialog(a, std::string(TR("Properties of ", "Eigenschaften von ")) + displayName(p), 8), path(p) {
	desktop = isDesktopFile(path) && d.load(path);
	iconName = desktop ? d.get("Icon") : "document";
	struct stat st;
	bool haveStat = lstat(path.c_str(), &st) == 0;

	FXHorizontalFrame* btns = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 8, 0, 6, 0);
	new FXButton(btns, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);
	new FXButton(btns, TR("Cancel", "Abbrechen"), NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);
	new FXButton(btns, TR("&Apply", "Ü&bernehmen"), NULL, this, ID_APPLY, BUTTON_NORMAL | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);

	FXTabBook* tabs = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXIcon* big = loadIcon(getApp(), iconName, 32);
	if (big) icons.push_back(big);

	// Allgemein
	new FXTabItem(tabs, TR("General", "Allgemein"));
	FXVerticalFrame* g = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 12, 12, 12, 12, 0, 8);
	FXHorizontalFrame* gh = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0);
	iconGeneral = new FXLabel(gh, "", big, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0, 0, 40, 0);
	nameField = new FXTextField(gh, 30, this, ID_CHANGED, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	nameField->setText(displayName(path).c_str());
	new FXHorizontalSeparator(g, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FXMatrix* m = infoMatrix(g);
	infoRow(m, TR("Type:", "Typ:"), desktop ? TR("Shortcut", "Verknüpfung") : TR("File", "Datei"));
	infoRow(m, TR("Location:", "Ort:"), dirOf(path));
	infoRow(m, TR("Size:", "Größe:"), haveStat ? fmtBytes(st.st_size) : "");
	new FXHorizontalSeparator(g, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	m = infoMatrix(g);
	infoRow(m, TR("Modified:", "Geändert:"), haveStat ? fmtTime(st.st_mtime) : "");
	infoRow(m, TR("Accessed:", "Letzter Zugriff:"), haveStat ? fmtTime(st.st_atime) : "");
	new FXHorizontalSeparator(g, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FXHorizontalFrame* attr = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0);
	new FXLabel(attr, TR("Attributes:", "Attribute:"), NULL, LAYOUT_CENTER_Y);
	readOnly = new FXCheckButton(attr, TR("&Read-only", "&Schreibgeschützt"), this, ID_CHANGED, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
	readOnly->setCheck(haveStat && !(st.st_mode & S_IWUSR));
	FXCheckButton* hidden = new FXCheckButton(attr, TR("&Hidden", "&Versteckt"), NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
	hidden->setCheck(baseOf(path)[0] == '.');
	hidden->disable();

	// Verknüpfung
	if (desktop) {
		new FXTabItem(tabs, TR("Shortcut", "Verknüpfung"));
		FXVerticalFrame* s = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 12, 12, 12, 12, 0, 8);
		FXHorizontalFrame* sh = new FXHorizontalFrame(s, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0);
		FXIcon* big2 = loadIcon(getApp(), iconName, 32);
		if (big2) icons.push_back(big2);
		iconShortcut = new FXLabel(sh, "", big2, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0, 0, 40, 0);
		new FXLabel(sh, displayName(path).c_str(), NULL, LAYOUT_CENTER_Y);
		new FXHorizontalSeparator(s, SEPARATOR_GROOVE | LAYOUT_FILL_X);

		std::string exec = d.get("Exec");
		if (d.get("Type") == "Link") exec = "xdg-open " + shellQuote(d.get("URL"));
		std::string target = targetProgram(exec);
		struct stat ts;
		bool targetDir = stat(target.c_str(), &ts) == 0 && S_ISDIR(ts.st_mode);
		m = infoMatrix(s);
		infoRow(m, TR("Target type:", "Zieltyp:"), targetDir ? TR("File Folder", "Dateiordner") : TR("Application", "Anwendung"));
		infoRow(m, TR("Target location:", "Zielort:"), target.find('/') != std::string::npos ? baseOf(dirOf(target)) : "");
		FXMatrix* em = new FXMatrix(s, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 16, 6);
		new FXLabel(em, TR("&Target:", "&Ziel:"), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		targetField = new FXTextField(em, 34, this, ID_CHANGED, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		targetField->setText(exec.c_str());
		new FXLabel(em, TR("&Start in:", "&Ausführen in:"), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		startField = new FXTextField(em, 34, this, ID_CHANGED, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		startField->setText(d.get("Path").c_str());
		new FXLabel(em, TR("Shortcut &key:", "&Tastenkombination:"), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		FXTextField* key = new FXTextField(em, 34, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		key->setText(TR("None", "Keine"));
		key->disable();
		new FXLabel(em, TR("&Run:", "Ausf&ühren:"), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		FXListBox* run = new FXListBox(em, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		run->appendItem(TR("Normal window", "Normales Fenster"));
		run->disable();
		new FXLabel(em, TR("C&omment:", "&Kommentar:"), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		commentField = new FXTextField(em, 34, this, ID_CHANGED, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		commentField->setText(d.getLoc("Comment").c_str());
		FXHorizontalFrame* sb = new FXHorizontalFrame(s, LAYOUT_FILL_X | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 6, 0, 6, 0);
		new FXButton(sb, TR("&Find Target...", "Ziel &suchen..."), NULL, this, ID_FINDTARGET, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
		new FXButton(sb, TR("&Change Icon...", "Anderes S&ymbol..."), NULL, this, ID_ICON, BUTTON_NORMAL, 0, 0, 0, 0, 10, 10, 3, 3);
		tabs->setCurrent(1);
	}
}

long PropsDialog::onChanged(FXObject*, FXSelector, void*) {
	dirty = true;
	return 1;
}

long PropsDialog::onUpdApply(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, dirty ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

bool PropsDialog::apply() {
	if (!dirty) return true;
	if (desktop) {
		d.set("Exec", trim(targetField->getText().text()));
		if (d.get("Type") == "Link") d.set("Type", "Application");
		d.set("Path", trim(startField->getText().text()));
		d.setLoc("Comment", trim(commentField->getText().text()));
		d.set("Icon", iconName);
		if (!d.save(path)) {
			errorBox(this, title.c_str(), TR("The shortcut could not be saved.", "Die Verknüpfung konnte nicht gespeichert werden."));
			return false;
		}
	}
	path = doRename(this, path, nameField->getText().text());
	if (desktop) d.load(path);
	struct stat st;
	if (stat(path.c_str(), &st) == 0) {
		mode_t mode = readOnly->getCheck() ? (st.st_mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) : (st.st_mode | S_IWUSR);
		if (mode != st.st_mode) chmod(path.c_str(), mode);
	}
	dirty = false;
	return true;
}

long PropsDialog::onCmdApply(FXObject*, FXSelector, void*) {
	apply();
	return 1;
}

long PropsDialog::onCmdOk(FXObject*, FXSelector, void*) {
	if (apply()) getApp()->stopModal(this, TRUE), hide();
	return 1;
}

long PropsDialog::onCmdFindTarget(FXObject*, FXSelector, void*) {
	std::string t = targetProgram(targetField->getText().text());
	struct stat st;
	std::string dir = (stat(t.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) ? t : dirOf(t);
	if (!fileExists(dir)) {
		errorBox(this, title.c_str(), TR("The target could not be found.", "Das Ziel wurde nicht gefunden."));
		return 1;
	}
	runWait("xfe " + shellQuote(dir) + " >/dev/null 2>&1 &");
	return 1;
}

long PropsDialog::onCmdIcon(FXObject*, FXSelector, void*) {
	FXFileDialog dlg(this, TR("Change Icon", "Anderes Symbol"));
	dlg.setPatternList(TR("Icons (*.png,*.xpm,*.gif)\nAll Files (*)", "Symbole (*.png,*.xpm,*.gif)\nAlle Dateien (*)"));
	std::string cur = themeIcon(iconName, 32);
	dlg.setDirectory(cur.empty() ? (fileExists(homeDir() + "/.icons") ? (homeDir() + "/.icons").c_str() : "/usr/share/icons")
	                             : dirOf(cur).c_str());
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string f = dlg.getFilename().text();
	FXIcon* ic = loadIcon(getApp(), f, 32);
	if (!ic) {
		errorBox(this, title.c_str(), TR("The file does not contain an icon.", "Die Datei enthält kein Symbol."));
		return 1;
	}
	ic->create();
	icons.push_back(ic);
	iconName = f;
	if (iconGeneral) iconGeneral->setIcon(ic);
	if (iconShortcut) iconShortcut->setIcon(ic);
	dirty = true;
	return 1;
}

static int cmdProperties(FXApp* app, const std::string& path) {
	PropsDialog dlg(app, path);
	dlg.execute(PLACEMENT_SCREEN);
	return 0;
}

// ---------------------------------------------------------------------------
// Verknüpfungen anlegen und kopieren

typedef std::vector<std::string> Names;

static bool contains(const Names& names, const std::string& n) {
	for (auto& x : names) if (x == n) return true;
	return false;
}

// Anzeigenamen der Dateien eines Ordners
static Names namesIn(const std::string& dir) {
	Names names;
	FXString* list = NULL;
	FXint n = FXDir::listFiles(list, dir.c_str(), "*", FXDir::AllFiles | FXDir::AllDirs | FXDir::NoParent);
	for (FXint i = 0; i < n; i++) names.push_back(displayName(dir + "/" + list[i].text()));
	delete[] list;
	return names;
}

static bool nameFree(const std::string& dir, const std::string& name, const std::string& ext, const Names& names) {
	std::string clean;
	for (char c : name) clean += (c == '/') ? '_' : c;
	return !contains(names, name) && !fileExists(dir + "/" + clean + ext);
}

// "Name", "Name (2)", "Name (3)" ...
static std::string numberedName(const std::string& dir, const std::string& name, const std::string& ext, const Names& names) {
	std::string r = name;
	for (int n = 2; !nameFree(dir, r, ext, names); n++) r = name + " (" + std::to_string(n) + ")";
	return r;
}

// "Kopie von Name", "Kopie (2) von Name" ...
static std::string copyName(const std::string& dir, const std::string& name, const std::string& ext, const Names& names) {
	std::string r = TR("Copy of ", "Kopie von ") + name;
	for (int n = 2; !nameFree(dir, r, ext, names); n++)
		r = std::string(TR("Copy (", "Kopie (")) + std::to_string(n) + TR(") of ", ") von ") + name;
	return r;
}

static std::string pathFor(const std::string& dir, const std::string& name, const std::string& ext) {
	std::string clean;
	for (char c : name) clean += (c == '/') ? '_' : c;
	return dir + "/" + clean + ext;
}

// .desktop-Datei unter neuem Namen ablegen (Name in allen Sprachen, in
// denen die Datei einen hat, sonst wäre der neue nicht zu sehen)
static bool saveShortcutAs(Desktop d, const std::string& dst, const std::string& name, bool renamed) {
	if (renamed || d.get("Name").empty()) {
		d.set("Name", name);
		for (const char* k : { "Name[de]", "Name[de_DE]" })
			if (!d.get(k).empty()) d.set(k, name);
	}
	std::vector<std::string> keep;
	for (auto& l : d.lines)
		if (l.compare(0, 17, "X-Ice2k-Replaces=") != 0) keep.push_back(l);
	d.lines = keep;
	return d.save(dst);
}

static int copyFailed(const std::string& path) {
	errorBox(NULL, TR("Error Copying File", "Fehler beim Kopieren der Datei"),
	         std::string(TR("Cannot copy ", "Kopieren nicht möglich: ")) + displayName(path));
	return 1;
}

// Verknüpfung in dir: von einer Verknüpfung eine zweite, sonst eine neue
// auf die Datei
static int makeLink(const std::string& path, const std::string& dir, Names names) {
	runWait("mkdir -p " + shellQuote(dir));
	for (auto& n : namesIn(dir)) names.push_back(n);
	std::string old = displayName(path);
	Desktop d;
	if (isDesktopFile(path)) {
		if (!d.load(path)) return copyFailed(path);
	} else {
		struct stat st;
		bool isDir = stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
		bool exec = !isDir && access(path.c_str(), X_OK) == 0;
		old = TR("Shortcut to ", "Verknüpfung mit ") + old;
		d.set("Type", "Application");
		d.set("Name", old);
		d.set("Exec", (isDir ? "xfe " : exec ? "" : "xdg-open ") + shellQuote(path));
		d.set("Icon", isDir ? "folder" : exec ? "app" : "document");
	}
	std::string name = numberedName(dir, old, ".desktop", names);
	if (!saveShortcutAs(d, pathFor(dir, name, ".desktop"), name, name != old)) return copyFailed(path);
	return 0;
}

// Datei in dir kopieren; gibt es den Namen dort schon: "Kopie von ..."
static int copyTo(const std::string& path, const std::string& dir, Names names) {
	runWait("mkdir -p " + shellQuote(dir));
	for (auto& n : namesIn(dir)) names.push_back(n);
	std::string old = displayName(path);
	bool desktop = isDesktopFile(path);
	std::string ext = desktop ? ".desktop" : "";
	std::string name = nameFree(dir, old, ext, names) ? old : copyName(dir, old, ext, names);
	std::string dst = pathFor(dir, name, ext);
	if (desktop) {
		Desktop d;
		return d.load(path) && saveShortcutAs(d, dst, name, name != old) ? 0 : copyFailed(path);
	}
	return runWait("cp -a -- " + shellQuote(path) + " " + shellQuote(dst)) == 0 ? 0 : copyFailed(path);
}

static int moveTo(const std::string& path, const std::string& dir, Names names) {
	if (dirOf(path) == dir) return 0;
	runWait("mkdir -p " + shellQuote(dir));
	for (auto& n : namesIn(dir)) names.push_back(n);
	std::string old = displayName(path);
	std::string ext = isDesktopFile(path) ? ".desktop" : "";
	std::string name = numberedName(dir, old, ext, names);
	std::string dst = pathFor(dir, name, ext);
	bool ok;
	if (!ext.empty()) {
		Desktop d;
		ok = d.load(path) && saveShortcutAs(d, dst, name, name != old) && unlink(path.c_str()) == 0;
	} else {
		ok = runWait("mv -n -- " + shellQuote(path) + " " + shellQuote(dst)) == 0 && !fileExists(path);
	}
	if (ok) return 0;
	errorBox(NULL, TR("Error Moving File", "Fehler beim Verschieben der Datei"),
	         std::string(TR("Cannot move ", "Verschieben nicht möglich: ")) + old);
	return 1;
}

// ---------------------------------------------------------------------------
// Zwischenablage: dieselben Formate wie Xfe, damit Ausschneiden/Kopieren
// auch mit dem Explorer zusammenspielt

static std::string uriOf(const std::string& path) {
	std::string r = "file://";
	for (unsigned char c : path) {
		if (isalnum(c) || strchr("/-_.~", c)) r += (char)c;
		else { char h[4]; snprintf(h, sizeof h, "%%%02X", c); r += h; }
	}
	return r;
}

static std::string pathOfUri(const std::string& uri) {
	std::string u = trim(uri), r;
	if (u.compare(0, 7, "file://") == 0) u = u.substr(7);
	else if (u.compare(0, 5, "file:") == 0) u = u.substr(5);
	if (!u.empty() && u[0] != '/' && u.find('/') != std::string::npos) u = u.substr(u.find('/'));   // Rechnername
	for (size_t i = 0; i < u.size(); i++) {
		if (u[i] == '%' && i + 2 < u.size() && isxdigit((unsigned char)u[i + 1]) && isxdigit((unsigned char)u[i + 2])) {
			r += (char)strtol(u.substr(i + 1, 2).c_str(), NULL, 16);
			i += 2;
		} else r += u[i];
	}
	return r.empty() || r[0] != '/' ? "" : r;
}

static int cmdClipboard(const std::string& path, bool cut) {
	Display* dpy = XOpenDisplay(NULL);
	if (!dpy) return 1;
	Atom clip = XInternAtom(dpy, "CLIPBOARD", False), targets = XInternAtom(dpy, "TARGETS", False);
	Atom gnome = XInternAtom(dpy, "x-special/gnome-copied-files", False);
	Atom uris = XInternAtom(dpy, "text/uri-list", False);
	Atom kde = XInternAtom(dpy, "application/x-kde-cutselection", False);
	Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, 0);
	XSetSelectionOwner(dpy, clip, win, CurrentTime);
	if (XGetSelectionOwner(dpy, clip) != win) return 1;
	std::string uri = uriOf(path);
	for (;;) {
		// Ist die Datei verschoben oder gelöscht, gibt es nichts mehr einzufügen
		if (!XPending(dpy)) {
			if (!fileExists(path)) break;
			fd_set fds;
			FD_ZERO(&fds);
			FD_SET(ConnectionNumber(dpy), &fds);
			struct timeval tv = { 2, 0 };
			select(ConnectionNumber(dpy) + 1, &fds, NULL, NULL, &tv);
			continue;
		}
		XEvent ev;
		XNextEvent(dpy, &ev);
		if (ev.type == SelectionClear) break;
		if (ev.type != SelectionRequest) continue;
		XSelectionRequestEvent& rq = ev.xselectionrequest;
		XEvent re;
		memset(&re, 0, sizeof re);
		re.xselection.type = SelectionNotify;
		re.xselection.requestor = rq.requestor;
		re.xselection.selection = rq.selection;
		re.xselection.target = rq.target;
		re.xselection.time = rq.time;
		re.xselection.property = rq.property != None ? rq.property : rq.target;
		std::string data;
		if (rq.target == targets) {
			Atom list[] = { targets, gnome, uris, kde };
			XChangeProperty(dpy, rq.requestor, re.xselection.property, XA_ATOM, 32, PropModeReplace, (unsigned char*)list, 4);
		} else if (rq.target == gnome) data = std::string(cut ? "cut\n" : "copy\n") + uri;
		else if (rq.target == uris) data = uri + "\r\n";
		else if (rq.target == kde) data = cut ? "1" : "0";
		else re.xselection.property = None;
		if (!data.empty())
			XChangeProperty(dpy, rq.requestor, re.xselection.property, rq.target, 8, PropModeReplace,
			                (const unsigned char*)data.data(), data.size());
		XSendEvent(dpy, rq.requestor, False, 0, &re);
		XFlush(dpy);
	}
	XCloseDisplay(dpy);
	return 0;
}

static std::string readClipboard(Display* dpy, Window win, const char* format) {
	Atom clip = XInternAtom(dpy, "CLIPBOARD", False), target = XInternAtom(dpy, format, False);
	Atom prop = XInternAtom(dpy, "ICE2K_PASTE", False);
	XConvertSelection(dpy, clip, target, prop, win, CurrentTime);
	XEvent ev;
	for (int i = 0; i < 200; i++, usleep(10000)) {
		if (!XCheckTypedWindowEvent(dpy, win, SelectionNotify, &ev)) continue;
		if (ev.xselection.property == None) return "";
		Atom type;
		int fmt;
		unsigned long count, left;
		unsigned char* data = NULL;
		std::string r;
		if (XGetWindowProperty(dpy, win, prop, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &count, &left, &data) == Success && data) {
			if (fmt == 8) r.assign((char*)data, count);
			XFree(data);
		}
		return r;
	}
	return "";
}

static int cmdPaste(const std::string& dir, const Names& names) {
	Display* dpy = XOpenDisplay(NULL);
	if (!dpy) return 1;
	Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), -10, -10, 1, 1, 0, 0, 0);
	std::string data = readClipboard(dpy, win, "x-special/gnome-copied-files");
	if (data.empty()) data = readClipboard(dpy, win, "text/uri-list");
	bool cut = false;
	int r = 0;
	size_t a = 0;
	while (a < data.size()) {
		size_t b = data.find('\n', a);
		if (b == std::string::npos) b = data.size();
		std::string l = trim(data.substr(a, b - a));
		a = b + 1;
		if (l == "cut" || l == "copy") { cut = l == "cut"; continue; }
		if (l.empty() || l[0] == '#') continue;
		std::string p = pathOfUri(l);
		while (p.size() > 1 && p.back() == '/') p.pop_back();
		if (p.empty() || !fileExists(p)) continue;
		if (dir == p || dir.compare(0, p.size() + 1, p + "/") == 0) {
			errorBox(NULL, TR("Error Copying File", "Fehler beim Kopieren der Datei"),
			         TR("The destination folder is a subfolder of the source folder.",
			            "Der Zielordner ist ein Unterordner des Quellordners."));
			r = 1;
			continue;
		}
		r |= cut ? moveTo(p, dir, names) : copyTo(p, dir, names);
	}
	// Ausgeschnittenes lässt sich nur einmal einfügen
	if (cut && r == 0) XSetSelectionOwner(dpy, XInternAtom(dpy, "CLIPBOARD", False), None, CurrentTime);
	XCloseDisplay(dpy);
	return r;
}

// ---------------------------------------------------------------------------
// Senden an

// wie i2kdesk: Desktop-Ordner, ohne Einrichtung ~/Desktop
static std::string desktopDir() {
	std::string d;
	FILE* p = popen("xdg-user-dir DESKTOP 2>/dev/null", "r");
	if (p) {
		char buf[4096];
		while (fgets(buf, sizeof buf, p)) d += buf;
		pclose(p);
	}
	d = trim(d);
	while (d.size() > 1 && d.back() == '/') d.pop_back();
	return d.empty() || d == homeDir() ? homeDir() + "/Desktop" : d;
}

static bool haveProgram(const char* name) {
	return runWait(std::string("command -v ") + name + " >/dev/null 2>&1") == 0;
}

// Neue Nachricht mit der Datei als Anlage
static int cmdSendMail(const std::string& path) {
	std::string cmd;
	if (haveProgram("thunderbird")) cmd = "thunderbird -compose " + shellQuote("attachment='" + uriOf(path) + "'");
	else if (haveProgram("mutt")) cmd = "xterm -title mutt -e mutt -a " + shellQuote(path) + " --";
	else if (haveProgram("xdg-email")) cmd = "xdg-email --attach " + shellQuote(path);
	else {
		errorBox(NULL, TR("Send To", "Senden an"), TR("There is no e-mail program installed.", "Es ist kein E-Mail-Programm installiert."));
		return 1;
	}
	return runWait(cmd);
}

// ---------------------------------------------------------------------------
// Eintrag der Menüdatei: Kopie zurücknehmen, wenn sie unverändert blieb

struct Adopted {
	std::string list, key, path;
	Desktop before;
	struct stat st;
	void begin(const std::string& p) {
		path = p;
		before.load(p);
		if (stat(p.c_str(), &st) != 0) st.st_mode = 0;
	}
	void end() {
		Desktop now;
		struct stat s;
		if (list.empty() || stat(path.c_str(), &s) != 0 || s.st_mode != st.st_mode ||
		    !now.load(path) || now.lines != before.lines) return;
		Desktop l, keep;   // hier nur als Zeilenliste
		if (!l.load(list)) return;
		for (auto& x : l.lines) if (x != key) keep.lines.push_back(x);
		if (keep.save(list)) unlink(path.c_str());
	}
};

// ---------------------------------------------------------------------------

int main(int argc, char* argv[]) {
	Adopted adopted;
	if (argc > 3 && !strcmp(argv[1], "--adopted")) {
		adopted.list = argv[2];
		adopted.key = argv[3];
		argv[3] = argv[0];
		argv += 3;
		argc -= 3;
	}
	if (argc < 3) {
		fprintf(stderr, "%s", TR("Usage: i2kshortcut --delete|--rename|--properties|--cut|--copy FILE\n"
		                         "       i2kshortcut --send-desktop|--send-documents|--send-mail FILE\n"
		                         "       i2kshortcut --paste FOLDER [NAMES...] | --link FILE FOLDER [NAMES...]\n",
		                         "Aufruf: i2kshortcut --delete|--rename|--properties|--cut|--copy DATEI\n"
		                         "        i2kshortcut --send-desktop|--send-documents|--send-mail DATEI\n"
		                         "        i2kshortcut --paste ORDNER [NAMEN...] | --link DATEI ORDNER [NAMEN...]\n"));
		return 2;
	}
	std::string mode = argv[1];
	// Ordner auflösen, einen Link selbst aber nicht: gelöscht oder umbenannt
	// wird die angegebene Datei, nicht ihr Ziel
	std::string path = argv[2];
	char* rp = realpath(dirOf(path).c_str(), NULL);
	if (rp && baseOf(path) != "" && baseOf(path) != "." && baseOf(path) != "..")
		path = std::string(rp) + (strcmp(rp, "/") ? "/" : "") + baseOf(path);
	free(rp);
	struct stat lst;
	if (lstat(path.c_str(), &lst) != 0) {
		fprintf(stderr, "i2kshortcut: %s: %s\n", path.c_str(), TR("not found", "nicht gefunden"));
		return 1;
	}
	if (mode == "--cut" || mode == "--copy") return cmdClipboard(path, mode == "--cut");
	FXApp app("i2kshortcut", "Ice2KProj");
	int fxArgc = 1;
	char* fxArgv[] = { argv[0], NULL };
	app.init(fxArgc, fxArgv);
	app.create();
	if (mode == "--paste") return cmdPaste(path, Names(argv + 3, argv + argc));
	if (mode == "--link" && argc > 3) return makeLink(path, argv[3], Names(argv + 4, argv + argc));
	if (mode == "--send-desktop") return makeLink(path, desktopDir(), Names());
	if (mode == "--send-documents") return copyTo(path, homeDir(), Names());
	if (mode == "--send-mail") return cmdSendMail(path);
	int r = 2;
	adopted.begin(path);
	if (mode == "--delete") r = cmdDelete(&app, path);
	else if (mode == "--rename") r = cmdRename(&app, path);
	else if (mode == "--properties") r = cmdProperties(&app, path);
	else fprintf(stderr, "i2kshortcut: %s %s\n", TR("unknown option", "unbekannte Option"), mode.c_str());
	adopted.end();
	return r;
}
