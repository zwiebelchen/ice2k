// i2kshortcut -- Dialoge für Verknüpfungen wie unter Windows 2000
//
//   i2kshortcut --delete DATEI       "Löschen der Datei bestätigen", dann
//                                    in den Papierkorb
//   i2kshortcut --rename DATEI       "Umbenennen"
//   i2kshortcut --properties DATEI   "Eigenschaften von ..." mit den
//                                    Registerkarten Allgemein und
//                                    Verknüpfung
//
// Verknüpfungen sind .desktop-Dateien (Name, Exec, Path, Comment, Icon);
// andere Dateien werden nur umbenannt bzw. gelöscht. Benutzt von der
// Schnellstartleiste (IceWM, objbar.cc).

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXXPMImage.h>
#include <FXGIFImage.h>

#include <X11/Xlib.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int main(int argc, char* argv[]) {
	if (argc < 3) {
		fprintf(stderr, "%s", TR("Usage: i2kshortcut --delete|--rename|--properties FILE\n",
		                         "Aufruf: i2kshortcut --delete|--rename|--properties DATEI\n"));
		return 2;
	}
	std::string mode = argv[1];
	char* rp = realpath(argv[2], NULL);
	std::string path = rp ? rp : argv[2];
	free(rp);
	if (!fileExists(path)) {
		fprintf(stderr, "i2kshortcut: %s: %s\n", path.c_str(), TR("not found", "nicht gefunden"));
		return 1;
	}
	FXApp app("i2kshortcut", "Ice2KProj");
	app.init(argc, argv);
	app.create();
	if (mode == "--delete") return cmdDelete(&app, path);
	if (mode == "--rename") return cmdRename(&app, path);
	if (mode == "--properties") return cmdProperties(&app, path);
	fprintf(stderr, "i2kshortcut: %s %s\n", TR("unknown option", "unbekannte Option"), mode.c_str());
	return 2;
}
