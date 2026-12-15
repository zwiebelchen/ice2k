// people.cpp -- "Personen suchen" wie unter Windows 2000 (Start > Suchen >
// Nach Personen..., Link "Personen" in der Leiste "Suchen")
//
// Suchen in:
//  - Active Directory: LDAP mit dem Kerberos-Ticket des angemeldeten
//    Benutzers (ldapsearch -Y GSSAPI gegen den DC aus "net ads info"), also
//    mit seinen Rechten wie unter Windows. Domänenanmeldungen über PAM
//    winbind (krb5_auth, Debian-Standard) hinterlassen das Ticket in
//    /tmp/krb5cc_<uid>. Ohne Ticket (oder ohne GSSAPI-Modul) geht es über
//    winbind weiter -- dann nur Anmeldename und Basisverzeichnis.
//  - Lokale Benutzer: lokale Konten (UID ab 1000).
//
// Reiter "Personen" (Name, E-Mail, Adresse, Telefon, Sonstiges) und
// "Erweitert" (eigene Kriterien: Feld, Bedingung, Wert). Ergebnisse mit
// Name, E-Mail-Adresse, Telefon geschäftlich/privat; "Eigenschaften" zeigt
// die Zusammenfassung wie das Adressbuch.

#include "common.h"

#include <X11/Xlib.h>

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>

#include <algorithm>
#include <map>

namespace {

// ---------------------------------------------------------------------------
// Hilfsfunktionen

// Wert für einen LDAP-Filter maskieren (RFC 4515)
std::string ldapEscape(const std::string& v) {
	std::string r;
	for (unsigned char c : v) {
		switch (c) {
		case '\\': r += "\\5c"; break;
		case '*': r += "\\2a"; break;
		case '(': r += "\\28"; break;
		case ')': r += "\\29"; break;
		case 0: r += "\\00"; break;
		default: r += (char)c;
		}
	}
	return r;
}

std::string base64Decode(const std::string& in) {
	static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	int val = 0, bits = -8;
	for (unsigned char c : in) {
		size_t p = chars.find((char)c);
		if (p == std::string::npos) continue;
		val = (val << 6) + (int)p;
		bits += 6;
		if (bits >= 0) {
			out += (char)((val >> bits) & 0xFF);
			bits -= 8;
		}
	}
	return out;
}

std::vector<std::string> splitLines(const std::string& s) {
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

std::vector<std::string> splitColon(const std::string& l) {
	std::vector<std::string> f;
	size_t a = 0;
	for (;;) {
		size_t b = l.find(':', a);
		f.push_back(l.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		a = b + 1;
	}
	return f;
}

// Realm aus der Samba-Konfiguration (Mitgliedsserver oder DC)
std::string sambaRealm() {
	FILE* f = fopen("/etc/samba/smb.conf", "r");
	if (!f) return "";
	char buf[1024];
	std::string realm;
	while (fgets(buf, sizeof buf, f)) {
		std::string l = trim(buf);
		if (l.empty() || l[0] == '#' || l[0] == ';') continue;
		size_t eq = l.find('=');
		if (eq == std::string::npos) continue;
		if (toLower(trim(l.substr(0, eq))) == "realm") realm = trim(l.substr(eq + 1));
	}
	fclose(f);
	return realm;
}

std::string realmToBase(const std::string& realm) {
	std::string r, part;
	for (char c : realm + ".") {
		if (c == '.') {
			if (!part.empty()) r += (r.empty() ? "DC=" : ",DC=") + part;
			part.clear();
		} else {
			part += c;
		}
	}
	return r;
}

// ---------------------------------------------------------------------------
// Person (Ergebnis)

struct Person {
	std::map<std::string, std::string> a;   // LDAP-Attribute (klein geschrieben)
	bool contact = false;
	std::string get(const char* k) const {
		auto it = a.find(k);
		return it == a.end() ? "" : it->second;
	}
	std::string name() const {
		std::string n = get("displayname");
		if (n.empty()) n = get("cn");
		if (n.empty()) n = trim(get("givenname") + " " + get("sn"));
		if (n.empty()) n = get("samaccountname");
		return n;
	}
};

// ---------------------------------------------------------------------------
// Eigenschaften (Zusammenfassung wie im Adressbuch)

class PersonProps : public FXDialogBox {
	FXDECLARE(PersonProps)
protected:
	PersonProps() {}
	std::string utf8Title;
public:
	// FOX 1.6 übergibt den Titel nicht als UTF-8 (Umlaute in Namen)
	virtual void create() {
		FXDialogBox::create();
		Display* dpy = (Display*)getApp()->getDisplay();
		XChangeProperty(dpy, id(), XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False),
		                8, PropModeReplace, (const unsigned char*)utf8Title.c_str(), utf8Title.size());
	}
	PersonProps(FXWindow* owner, const Person& p)
		: FXDialogBox(owner, FXString(TR("Properties of ", "Eigenschaften von ")) + p.name().c_str(),
		              DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 0, 0, 8, 8, 8, 8, 4, 6) {
		utf8Title = std::string(TR("Properties of ", "Eigenschaften von ")) + p.name();
		FXHorizontalFrame* btns = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0);
		new FXButton(btns, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
			BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 75, 23);

		FXTabBook* tabs = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tabs, TR("Summary", "Zusammenfassung"));
		FXVerticalFrame* page = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 10, 10, 0, 8);
		FXHorizontalFrame* head = new FXHorizontalFrame(page, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
		new FXLabel(head, "", p.contact ? icoPeople : icoUser, LAYOUT_CENTER_Y);
		new FXLabel(head, TR("Summary of information about this contact",
		                     "Zusammenfassung der Informationen über diesen Kontakt"), NULL, LAYOUT_CENTER_Y);
		new FXHorizontalSeparator(page, SEPARATOR_GROOVE | LAYOUT_FILL_X);

		FXMatrix* m = new FXMatrix(page, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 12, 3);
		std::string addr = trim(p.get("streetaddress"));
		std::string city = trim(p.get("postalcode") + " " + p.get("l"));
		if (!city.empty()) addr += (addr.empty() ? "" : ", ") + city;
		if (!p.get("co").empty()) addr += (addr.empty() ? "" : ", ") + p.get("co");
		const std::pair<const char*, std::string> rows[] = {
			{ TR("Name:", "Name:"), p.name() },
			{ TR("E-Mail Address:", "E-Mail-Adresse:"), p.get("mail") },
			{ TR("Home Phone:", "Telefon privat:"), p.get("homephone") },
			{ TR("Pager:", "Pager:"), p.get("pager") },
			{ TR("Mobile:", "Mobiltelefon:"), p.get("mobile") },
			{ TR("Personal Web Page:", "Persönliche Webseite:"), p.get("wwwhomepage") },
			{ TR("Business Phone:", "Telefon geschäftlich:"), p.get("telephonenumber") },
			{ TR("Business Fax:", "Fax geschäftlich:"), p.get("facsimiletelephonenumber") },
			{ TR("Job Title:", "Position:"), p.get("title") },
			{ TR("Department:", "Abteilung:"), p.get("department") },
			{ TR("Office:", "Büro:"), p.get("physicaldeliveryofficename") },
			{ TR("Company Name:", "Firma:"), p.get("company") },
			{ TR("Business Address:", "Adresse geschäftlich:"), addr },
			{ TR("Logon Name:", "Anmeldename:"), p.get("samaccountname") },
		};
		for (auto& r : rows) {
			new FXLabel(m, r.first, NULL, JUSTIFY_LEFT | LAYOUT_LEFT);
			new FXLabel(m, r.second.c_str(), NULL, JUSTIFY_LEFT | LAYOUT_LEFT);
		}
	}
};
FXIMPLEMENT(PersonProps, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------------
// Dialog "Personen suchen"

enum Source { SRC_AD, SRC_LOCAL };

class PeopleWin : public FXMainWindow {
	FXDECLARE(PeopleWin)
protected:
	PeopleWin() {}
public:
	enum {
		ID_START = FXMainWindow::ID_LAST, ID_CLEAR, ID_CLOSEWIN, ID_PROC, ID_LIST,
		ID_PROPS, ID_REMOVE, ID_ADD, ID_DEL, ID_LAST
	};
	PeopleWin(FXApp* a);
	virtual ~PeopleWin();
	virtual void create();

	long onCmdStart(FXObject*, FXSelector, void*);
	long onUpdStart(FXObject*, FXSelector, void*);
	long onCmdClear(FXObject*, FXSelector, void*);
	long onCmdCloseWin(FXObject*, FXSelector, void*);
	long onProcRead(FXObject*, FXSelector, void*);
	long onCmdProps(FXObject*, FXSelector, void*);
	long onCmdRemove(FXObject*, FXSelector, void*);
	long onUpdHaveSel(FXObject*, FXSelector, void*);
	long onListDblClick(FXObject*, FXSelector, void*);
	long onCmdAdd(FXObject*, FXSelector, void*);
	long onCmdDel(FXObject*, FXSelector, void*);
	long onUpdDel(FXObject*, FXSelector, void*);

private:
	std::string realm;
	FXListBox* source;
	std::vector<Source> sources;
	FXTabBook* tabs;
	FXTextField *fName, *fMail, *fAddr, *fPhone, *fOther;
	FXListBox *advField, *advCond;
	FXTextField* advValue;
	FXList* advList;
	struct Crit { int field, cond; std::string value; };
	std::vector<Crit> crits;
	FXVerticalFrame* resultsBox;
	FXIconList* list;
	FXLabel* status;
	std::vector<Person*> people;

	enum Phase { IDLE, PHASE_AD, PHASE_WINBIND, PHASE_LOCAL };
	Phase phase = IDLE;
	int procFd = -1;
	pid_t procPid = -1;
	std::string procOut;
	std::string hint;

	bool startCommand(const std::string& cmd, const std::vector<std::pair<std::string, std::string>>& env = {});
	void stopCommand();
	void clearResults();
	void addPerson(Person* p);
	void showResults();
	bool collectCriteria(std::string& filter, std::string& nameOnly, bool& otherCriteria);
	void parseLdif(const std::string& out);
	void parsePasswd(const std::string& out, bool winbind);
	void startWinbind();
	void finish();
	Person* selected();
};

FXDEFMAP(PeopleWin) PeopleWinMap[] = {
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_START, PeopleWin::onCmdStart),
	FXMAPFUNC(SEL_UPDATE, PeopleWin::ID_START, PeopleWin::onUpdStart),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_CLEAR, PeopleWin::onCmdClear),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_CLOSEWIN, PeopleWin::onCmdCloseWin),
	FXMAPFUNC(SEL_IO_READ, PeopleWin::ID_PROC, PeopleWin::onProcRead),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_PROPS, PeopleWin::onCmdProps),
	FXMAPFUNC(SEL_UPDATE, PeopleWin::ID_PROPS, PeopleWin::onUpdHaveSel),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_REMOVE, PeopleWin::onCmdRemove),
	FXMAPFUNC(SEL_UPDATE, PeopleWin::ID_REMOVE, PeopleWin::onUpdHaveSel),
	FXMAPFUNC(SEL_DOUBLECLICKED, PeopleWin::ID_LIST, PeopleWin::onListDblClick),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_ADD, PeopleWin::onCmdAdd),
	FXMAPFUNC(SEL_COMMAND, PeopleWin::ID_DEL, PeopleWin::onCmdDel),
	FXMAPFUNC(SEL_UPDATE, PeopleWin::ID_DEL, PeopleWin::onUpdDel),
};
FXIMPLEMENT(PeopleWin, FXMainWindow, PeopleWinMap, ARRAYNUMBER(PeopleWinMap))

// Felder und Bedingungen im Reiter "Erweitert"
const char* advFieldNames(int i) {
	switch (i) {
	case 0: return TR("Name", "Name");
	case 1: return TR("E-mail", "E-Mail");
	case 2: return TR("First Name", "Vorname");
	case 3: return TR("Last Name", "Nachname");
	default: return TR("Organization", "Organisation");
	}
}
const char* advFieldAttr[] = { "displayName", "mail", "givenName", "sn", "company" };
const int ADV_FIELDS = 5;

const char* advCondNames(int i) {
	switch (i) {
	case 0: return TR("contains", "enthält");
	case 1: return TR("is", "ist");
	case 2: return TR("starts with", "beginnt mit");
	case 3: return TR("ends with", "endet mit");
	default: return TR("sounds like", "klingt wie");
	}
}
const int ADV_CONDS = 5;

PeopleWin::PeopleWin(FXApp* a)
	: FXMainWindow(a, TR("Find People", "Personen suchen"), icoPeople, icoPeople,
	               DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_MINIMIZE, 0, 0, 0, 0, 8, 8, 8, 8, 4, 6) {
	realm = sambaRealm();

	// Suchen in
	FXHorizontalFrame* top = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 6, 0);
	new FXLabel(top, TR("Look &in:", "Su&chen in:"), NULL, LAYOUT_CENTER_Y);
	source = new FXListBox(top, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0, 0, 230, 0);
	if (!realm.empty()) {
		source->appendItem(TR("Active Directory", "Active Directory"), icoComputer);
		sources.push_back(SRC_AD);
	}
	source->appendItem(TR("Local Users", "Lokale Benutzer"), icoUser);
	sources.push_back(SRC_LOCAL);
	source->setNumVisible(source->getNumItems());

	FXHorizontalFrame* mid = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	tabs = new FXTabBook(mid, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);

	// Reiter "Personen"
	new FXTabItem(tabs, TR("&People", "&Personen"));
	FXVerticalFrame* p1 = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 10, 10);
	FXMatrix* m = new FXMatrix(p1, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 10, 6);
	auto field = [&](const char* label) {
		new FXLabel(m, label, NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		return new FXTextField(m, 30, this, ID_START, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
	};
	fName = field(TR("&Name:", "&Name:"));
	fMail = field(TR("&E-mail:", "&E-Mail:"));
	fAddr = field(TR("Addr&ess:", "A&dresse:"));
	fPhone = field(TR("P&hone:", "&Telefon:"));
	fOther = field(TR("&Other:", "&Sonstiges:"));

	// Reiter "Erweitert"
	new FXTabItem(tabs, TR("&Advanced", "&Erweitert"));
	FXVerticalFrame* p2 = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 10, 10, 10, 10, 0, 6);
	new FXLabel(p2, TR("Define Criteria", "Suchkriterien definieren"), NULL, JUSTIFY_LEFT);
	FXHorizontalFrame* ar = new FXHorizontalFrame(p2, LAYOUT_FILL_X, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0);
	advField = new FXListBox(ar, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
	for (int i = 0; i < ADV_FIELDS; i++) advField->appendItem(advFieldNames(i));
	advField->setNumVisible(ADV_FIELDS);
	advCond = new FXListBox(ar, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
	for (int i = 0; i < ADV_CONDS; i++) advCond->appendItem(advCondNames(i));
	advCond->setNumVisible(ADV_CONDS);
	advValue = new FXTextField(ar, 14, this, ID_ADD, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	new FXButton(ar, TR("&Add", "&Hinzufügen"), NULL, this, ID_ADD, BUTTON_NORMAL | LAYOUT_CENTER_Y, 0, 0, 0, 0, 8, 8, 3, 3);
	FXHorizontalFrame* lr = new FXHorizontalFrame(p2, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0);
	FXVerticalFrame* lf = new FXVerticalFrame(lr, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	advList = new FXList(lf, NULL, 0, LIST_SINGLESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	advList->setNumVisible(4);
	new FXButton(lr, TR("&Remove", "&Entfernen"), NULL, this, ID_DEL, BUTTON_NORMAL | LAYOUT_TOP, 0, 0, 0, 0, 8, 8, 3, 3);

	// Schaltflächen rechts
	FXVerticalFrame* btns = new FXVerticalFrame(mid, LAYOUT_TOP | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 22, 0, 0, 6);
	new FXButton(btns, TR("F&ind Now", "Suche &starten"), NULL, this, ID_START,
		BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23);
	new FXButton(btns, TR("Close", "Beenden"), NULL, this, ID_CLOSEWIN,
		FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23);
	new FXFrame(btns, LAYOUT_FIX_HEIGHT, 0, 0, 0, 10);
	new FXButton(btns, TR("C&lear All", "&Alles löschen"), NULL, this, ID_CLEAR,
		FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23);

	// Ergebnisse (erst nach der ersten Suche sichtbar, das Fenster wächst)
	resultsBox = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 4, 0, 0, 4);
	FXHorizontalFrame* rb = new FXHorizontalFrame(resultsBox, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0);
	FXVerticalFrame* lfr = new FXVerticalFrame(rb, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
	list = new FXIconList(lfr, this, ID_LIST, ICONLIST_DETAILED | ICONLIST_EXTENDEDSELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y | LAYOUT_FIX_HEIGHT, 0, 0, 0, 160);
	list->appendHeader(TR("Name", "Name"), NULL, 160);
	list->appendHeader(TR("E-Mail Address", "E-Mail-Adresse"), NULL, 170);
	list->appendHeader(TR("Business Phone", "Telefon geschäftlich"), NULL, 120);
	list->appendHeader(TR("Home Phone", "Telefon privat"), NULL, 110);
	FXVerticalFrame* rbtn = new FXVerticalFrame(rb, LAYOUT_TOP | PACK_UNIFORM_WIDTH, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6);
	new FXButton(rbtn, TR("&Properties", "Ei&genschaften"), NULL, this, ID_PROPS,
		FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23);
	new FXButton(rbtn, TR("&Delete", "&Löschen"), NULL, this, ID_REMOVE,
		FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0, 0, 100, 23);
	status = new FXLabel(resultsBox, "", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
	resultsBox->hide();
}

PeopleWin::~PeopleWin() {
	stopCommand();
	for (auto p : people) delete p;
}

void PeopleWin::create() {
	FXMainWindow::create();
	resize(FXMAX(getDefaultWidth(), 640), getDefaultHeight());
	show(PLACEMENT_SCREEN);
	fName->setFocus();
}

void PeopleWin::showResults() {
	if (resultsBox->shown()) return;
	resultsBox->show();
	resize(FXMAX(getWidth(), getDefaultWidth()), getDefaultHeight());
	layout();
}

// --- Hilfsprozess (Ausgabe über die Ereignisschleife lesen) ---------------

bool PeopleWin::startCommand(const std::string& cmd, const std::vector<std::pair<std::string, std::string>>& env) {
	int fds[2];
	if (pipe(fds) != 0) return false;
	procPid = fork();
	if (procPid == 0) {
		dup2(fds[1], 1);
		dup2(fds[1], 2);
		int nul = ::open("/dev/null", O_RDONLY);
		if (nul >= 0) dup2(nul, 0);
		::close(fds[0]);
		::close(fds[1]);
		setenv("LC_ALL", "C", 1);
		for (auto& e : env) setenv(e.first.c_str(), e.second.c_str(), 1);
		execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
		_exit(127);
	}
	::close(fds[1]);
	if (procPid < 0) { ::close(fds[0]); return false; }
	procFd = fds[0];
	procOut.clear();
	getApp()->addInput(procFd, INPUT_READ, this, ID_PROC);
	return true;
}

void PeopleWin::stopCommand() {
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

long PeopleWin::onProcRead(FXObject*, FXSelector, void*) {
	char buf[8192];
	ssize_t n = read(procFd, buf, sizeof buf);
	if (n > 0) { procOut.append(buf, n); return 1; }
	getApp()->removeInput(procFd, INPUT_READ);
	::close(procFd);
	procFd = -1;
	if (procPid > 0) { waitpid(procPid, NULL, 0); procPid = -1; }

	if (phase == PHASE_AD) {
		// "== rc N" und danach die Ausgabe von ldapsearch
		int rc = -1;
		size_t p = procOut.find("== rc ");
		if (p != std::string::npos) rc = atoi(procOut.c_str() + p + 6);
		if (procOut.find("== noldapsearch") != std::string::npos) {
			hint = TR("ldapsearch is missing (package ldap-utils) - only logon names via winbind.",
			          "ldapsearch fehlt (Paket ldap-utils) -- nur Anmeldenamen über winbind.");
			startWinbind();
			return 1;
		}
		// 0 = gut, 4 = Größenbeschränkung überschritten (Teilergebnis)
		if (rc == 0 || rc == 4) {
			parseLdif(procOut);
			if (rc == 4) hint = TR("More entries found than can be displayed. Refine your search.",
			                       "Es wurden mehr Einträge gefunden als angezeigt werden können. Schränken Sie die Suche ein.");
			finish();
			return 1;
		}
		std::string o = procOut;
		if (o.find("no mechanism available") != std::string::npos || o.find("SASL(-4)") != std::string::npos)
			hint = TR("The Kerberos module for LDAP is missing (package libsasl2-modules-gssapi-mit) - only logon names via winbind.",
			          "Das Kerberos-Modul für LDAP fehlt (Paket libsasl2-modules-gssapi-mit) -- nur Anmeldenamen über winbind.");
		else if (o.find("credentials") != std::string::npos || o.find("Ticket expired") != std::string::npos ||
		         o.find("krb5_cc") != std::string::npos || o.find("ccache") != std::string::npos)
			hint = TR("No Kerberos ticket (log on with a domain account) - only logon names via winbind.",
			          "Kein Kerberos-Ticket (mit einem Domänenkonto anmelden) -- nur Anmeldenamen über winbind.");
		else if (o.find("Can't contact LDAP server") != std::string::npos)
			hint = TR("The domain controller cannot be reached - only logon names via winbind.",
			          "Der Domänencontroller ist nicht erreichbar -- nur Anmeldenamen über winbind.");
		else
			hint = TR("The directory could not be searched - only logon names via winbind.",
			          "Das Verzeichnis konnte nicht durchsucht werden -- nur Anmeldenamen über winbind.");
		startWinbind();
		return 1;
	}
	if (phase == PHASE_WINBIND) parsePasswd(procOut, true);
	else if (phase == PHASE_LOCAL) parsePasswd(procOut, false);
	finish();
	return 1;
}

void PeopleWin::finish() {
	phase = IDLE;
	getApp()->endWaitCursor();
	FXString s;
	if (people.empty())
		s = TR("No entries were found that match your search criteria.",
		       "Es wurden keine Einträge gefunden, die den Suchkriterien entsprechen.");
	else
		s.format(people.size() == 1 ? TR("%d entry found.", "%d Eintrag gefunden.")
		                            : TR("%d entries found.", "%d Einträge gefunden."), (int)people.size());
	if (!hint.empty()) s = s + "  " + hint.c_str();
	status->setText(s);
}

// --- Suche ----------------------------------------------------------------

// Baut den LDAP-Filter aus dem aktiven Reiter; nameOnly bekommt den Text,
// mit dem ohne LDAP (winbind, lokal) gesucht wird, otherCriteria, ob es
// Kriterien gibt, die ohne LDAP nicht prüfbar sind.
bool PeopleWin::collectCriteria(std::string& filter, std::string& nameOnly, bool& otherCriteria) {
	filter.clear();
	nameOnly.clear();
	otherCriteria = false;
	auto any = [](std::initializer_list<const char*> attrs, const std::string& v) {
		std::string e = ldapEscape(v), r = "(|";
		for (auto a : attrs) r += std::string("(") + a + "=*" + e + "*)";
		return r + ")";
	};
	if (tabs->getCurrent() == 0) {
		std::string name = trim(fName->getText().text());
		std::string mail = trim(fMail->getText().text());
		std::string addr = trim(fAddr->getText().text());
		std::string phone = trim(fPhone->getText().text());
		std::string other = trim(fOther->getText().text());
		// Name: Ambiguous Name Resolution wie Windows (Anzeigename, Vor-,
		// Nachname, Anmeldename, E-Mail ...)
		if (!name.empty()) { filter += "(anr=" + ldapEscape(name) + ")"; nameOnly = name; }
		if (!mail.empty()) { filter += any({"mail", "proxyAddresses"}, mail); otherCriteria = true; }
		if (!addr.empty()) { filter += any({"streetAddress", "l", "postalCode", "st", "co"}, addr); otherCriteria = true; }
		if (!phone.empty()) { filter += any({"telephoneNumber", "homePhone", "mobile", "otherTelephone", "pager"}, phone); otherCriteria = true; }
		if (!other.empty()) { filter += any({"company", "department", "title", "physicalDeliveryOfficeName", "description", "info"}, other); otherCriteria = true; }
	} else {
		for (auto& c : crits) {
			std::string e = ldapEscape(c.value);
			auto cond = [&](const std::string& a) {
				switch (c.cond) {
				case 0: return "(" + a + "=*" + e + "*)";
				case 1: return "(" + a + "=" + e + ")";
				case 2: return "(" + a + "=" + e + "*)";
				case 3: return "(" + a + "=*" + e + ")";
				default: return "(" + a + "~=" + e + ")";
				}
			};
			// Name: Anzeigename oder cn (Kontakte haben oft keinen Anzeigenamen)
			if (c.field == 0) filter += "(|" + cond("displayName") + cond("cn") + ")";
			else filter += cond(advFieldAttr[c.field]);
			if (c.field == 0 || c.field == 2 || c.field == 3) nameOnly = c.value;
			else otherCriteria = true;
		}
	}
	if (filter.empty()) return false;
	filter = "(&(objectCategory=person)(|(objectClass=user)(objectClass=contact))" + filter + ")";
	return true;
}

long PeopleWin::onCmdStart(FXObject*, FXSelector, void*) {
	if (phase != IDLE) return 1;
	std::string filter, name;
	bool other;
	if (!collectCriteria(filter, name, other)) {
		FXMessageBox::information(this, MBOX_OK, getTitle().text(), "%s",
			TR("Please enter the information you want to search for.",
			   "Geben Sie die Informationen ein, nach denen gesucht werden soll."));
		return 1;
	}
	clearResults();
	hint.clear();
	showResults();
	status->setText(TR("Searching...", "Suche läuft..."));
	getApp()->beginWaitCursor();

	int si = source->getCurrentItem();
	Source src = (si >= 0 && si < (int)sources.size()) ? sources[si] : SRC_LOCAL;
	if (src == SRC_AD) {
		// Server und Basis-DN aus "net ads info" (ohne Root); Ticket des
		// angemeldeten Benutzers, notfalls aus /tmp/krb5cc_<uid>
		std::string script =
			"uid=$(id -u)\n"
			"if [ -z \"$KRB5CCNAME\" ] && [ -f /tmp/krb5cc_$uid ]; then export KRB5CCNAME=FILE:/tmp/krb5cc_$uid; fi\n"
			"command -v ldapsearch >/dev/null 2>&1 || { echo '== noldapsearch'; exit 0; }\n"
			"info=$(net ads info 2>/dev/null)\n"
			"srv=$(printf '%s\\n' \"$info\" | sed -n 's/^LDAP server name: //p' | head -n 1)\n"
			"base=$(printf '%s\\n' \"$info\" | sed -n 's/^Bind Path: //p' | head -n 1)\n"
			"[ -n \"$base\" ] || base=\"$I2K_BASE\"\n"
			"if [ -n \"$srv\" ]; then set -- -N -H \"ldap://$srv\"; else set -- -H \"ldap://$I2K_REALM\"; fi\n"
			"out=$(ldapsearch -LLL -Q -Y GSSAPI -o ldif-wrap=no -z 1000 \"$@\" -b \"$base\" \"$I2K_FILTER\" "
			"displayName cn givenName sn sAMAccountName mail telephoneNumber homePhone mobile pager "
			"facsimileTelephoneNumber wWWHomePage title department company physicalDeliveryOfficeName "
			"streetAddress l postalCode co objectClass 2>&1)\n"
			"echo \"== rc $?\"\n"
			"printf '%s\\n' \"$out\"\n";
		phase = PHASE_AD;
		if (!startCommand(script, { {"I2K_FILTER", filter}, {"I2K_BASE", realmToBase(realm)}, {"I2K_REALM", realm} })) finish();
	} else {
		phase = PHASE_LOCAL;
		if (other) hint = TR("Local users can only be searched by name.", "Lokale Benutzer können nur nach dem Namen gesucht werden.");
		if (!startCommand("getent passwd")) finish();
	}
	return 1;
}

void PeopleWin::startWinbind() {
	phase = PHASE_WINBIND;
	if (!startCommand("command -v wbinfo >/dev/null 2>&1 || exit 0\n"
	                  "wbinfo -u 2>/dev/null | head -n 5000 | while IFS= read -r u; do wbinfo -i \"$u\" 2>/dev/null; done"))
		finish();
}

long PeopleWin::onUpdStart(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, phase == IDLE ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

void PeopleWin::parseLdif(const std::string& out) {
	Person* cur = NULL;
	for (auto& l : splitLines(out)) {
		if (l.empty() || l[0] == '#' || l.compare(0, 3, "== ") == 0) {
			if (l.empty() && cur) { addPerson(cur); cur = NULL; }
			continue;
		}
		size_t c = l.find(':');
		if (c == std::string::npos) continue;
		std::string key = toLower(l.substr(0, c));
		std::string val;
		if (c + 1 < l.size() && l[c + 1] == ':') val = base64Decode(trim(l.substr(c + 2)));
		else val = c + 1 < l.size() ? l.substr(l[c + 1] == ' ' ? c + 2 : c + 1) : "";
		if (key == "dn") {
			if (cur) addPerson(cur);
			cur = new Person;
			continue;
		}
		if (!cur) continue;
		if (key == "objectclass") {
			if (toLower(val) == "contact") cur->contact = true;
			continue;
		}
		if (!cur->a.count(key)) cur->a[key] = val;
	}
	if (cur) addPerson(cur);
	// wie im Adressbuch nach Namen sortiert
	list->setSortFunc(FXIconList::ascendingCase);
	list->sortItems();
}

void PeopleWin::parsePasswd(const std::string& out, bool winbind) {
	std::string q1, dummy;
	bool other;
	collectCriteria(dummy, q1, other);
	if (other && q1.empty()) return;   // nur Kriterien, die ohne LDAP nicht gehen
	for (auto& l : splitLines(out)) {
		auto f = splitColon(l);
		if (f.size() < 7) continue;
		if (!winbind) {
			long uid = atol(f[2].c_str());
			if (uid < 1000 || uid == 65534) continue;
		}
		std::string login = f[0];
		std::string shortLogin = login;
		size_t sep = login.find_last_of("\\/+");
		if (winbind && sep != std::string::npos) shortLogin = login.substr(sep + 1);
		std::string full = f[4].substr(0, f[4].find(','));
		if (winbind && (shortLogin == "krbtgt" || shortLogin == "guest" || shortLogin == "Guest")) continue;
		if (!icontains(full, q1) && !icontains(shortLogin, q1)) continue;
		Person* p = new Person;
		p->a["displayname"] = full.empty() ? shortLogin : full;
		p->a["samaccountname"] = login;
		addPerson(p);
	}
	list->setSortFunc(FXIconList::ascendingCase);
	list->sortItems();
}

void PeopleWin::addPerson(Person* p) {
	people.push_back(p);
	FXString t = p->name().c_str();
	t += "\t"; t += p->get("mail").c_str();
	t += "\t"; t += p->get("telephonenumber").c_str();
	t += "\t"; t += p->get("homephone").c_str();
	FXIcon* ic = p->contact ? icoPeople : icoUser;
	list->appendItem(t, ic, ic, p);
}

void PeopleWin::clearResults() {
	list->clearItems();
	for (auto p : people) delete p;
	people.clear();
	status->setText("");
}

long PeopleWin::onCmdClear(FXObject*, FXSelector, void*) {
	stopCommand();
	if (phase != IDLE) { phase = IDLE; getApp()->endWaitCursor(); }
	fName->setText("");
	fMail->setText("");
	fAddr->setText("");
	fPhone->setText("");
	fOther->setText("");
	advValue->setText("");
	advList->clearItems();
	crits.clear();
	clearResults();
	if (resultsBox->shown()) {
		resultsBox->hide();
		resize(getWidth(), getDefaultHeight());
	}
	fName->setFocus();
	return 1;
}

long PeopleWin::onCmdCloseWin(FXObject*, FXSelector, void*) {
	close(TRUE);
	return 1;
}

Person* PeopleWin::selected() {
	int c = list->getCurrentItem();
	if (c >= 0 && list->isItemSelected(c)) return (Person*)list->getItemData(c);
	for (int i = 0; i < list->getNumItems(); i++)
		if (list->isItemSelected(i)) return (Person*)list->getItemData(i);
	return NULL;
}

long PeopleWin::onCmdProps(FXObject*, FXSelector, void*) {
	Person* p = selected();
	if (!p) return 1;
	PersonProps dlg(this, *p);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long PeopleWin::onListDblClick(FXObject*, FXSelector, void* ptr) {
	int i = (int)(FXival)ptr;
	if (i < 0 || i >= list->getNumItems()) return 1;
	PersonProps dlg(this, *(Person*)list->getItemData(i));
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

// "Löschen" nimmt die Einträge nur aus der Ergebnisliste (wie im Original)
long PeopleWin::onCmdRemove(FXObject*, FXSelector, void*) {
	for (int i = list->getNumItems() - 1; i >= 0; i--) {
		if (!list->isItemSelected(i)) continue;
		Person* p = (Person*)list->getItemData(i);
		list->removeItem(i);
		people.erase(std::remove(people.begin(), people.end(), p), people.end());
		delete p;
	}
	return 1;
}

long PeopleWin::onUpdHaveSel(FXObject* s, FXSelector, void*) {
	s->handle(this, FXSEL(SEL_COMMAND, selected() ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

long PeopleWin::onCmdAdd(FXObject*, FXSelector, void*) {
	std::string v = trim(advValue->getText().text());
	if (v.empty()) return 1;
	Crit c{ advField->getCurrentItem(), advCond->getCurrentItem(), v };
	crits.push_back(c);
	FXString t;
	t.format("%s %s \"%s\"", advFieldNames(c.field), advCondNames(c.cond), v.c_str());
	advList->appendItem(t);
	advValue->setText("");
	return 1;
}

long PeopleWin::onCmdDel(FXObject*, FXSelector, void*) {
	int i = advList->getCurrentItem();
	if (i < 0 || i >= (int)crits.size()) return 1;
	advList->removeItem(i);
	crits.erase(crits.begin() + i);
	return 1;
}

long PeopleWin::onUpdDel(FXObject* s, FXSelector, void*) {
	int i = advList->getCurrentItem();
	bool ok = i >= 0 && i < advList->getNumItems() && advList->isItemSelected(i);
	s->handle(this, FXSEL(SEL_COMMAND, ok ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

} // namespace

FXMainWindow* openPeopleSearch(FXApp* a) {
	PeopleWin* w = new PeopleWin(a);
	// aus dem laufenden Programm (Link "Personen") sofort anzeigen; beim
	// Programmstart erledigt das FXApp::create()
	if (a->getRootWindow()->id()) w->create();
	return w;
}
